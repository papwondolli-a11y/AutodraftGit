#ifndef VIEWEDITS_H
#define VIEWEDITS_H

// ─────────────────────────────────────────────────────────────────────────────
// ViewEdits — 자동으로 그린 정면·투상도 선을 일반 편집 명령(TRIM·FILLET·CHAMFER·EXTEND·ERASE)으로 고친 것을 기억
//   (2026-12-29, 사용자 요청: 고친 선이 측면도가 바뀔 때마다 원래대로 겹쳐 그려짐)
//
//   정면 외형·투상도는 부품 모양에서 모두 새로 그리므로, 고친 구간을 부품 기록("ViewEdits")에 적어 두고
//   다시 그린 뒤 같은 자리 선에서 그 구간을 빼고(지운 선·자른 구간) 편집으로 생긴 선(R 호·모따기·늘인 구간)을 더한다.
//
//   · 기록 자리: 측면도·평면도 = 그 투상도를 가진 부품, 정면 = 정면을 함께 쓰는 묶음의 대표(합친 판 A)
//   · 좌표는 뷰 기준점에 대한 상대값 → 부품·투상도를 옮겨도 따라감
//   · 치수가 바뀌어 선 자리가 달라지면 다른 선으로 보고 원래 선을 그대로 그림 (필요한 선이 몰래 빠지지 않게)
//   · 사용자가 따로 그린 선(파단선·해칭)은 자동 선이 아니므로 건드리지 않음
//   · 2D 표시만 바뀜 — 3D 모양은 그대로
//   · 되돌리기: 오른쪽 클릭 > 편집한 선 원래대로
// ─────────────────────────────────────────────────────────────────────────────

#include <QHash>
#include <QList>
#include <QPointF>
#include <QRectF>
#include <QSet>
#include <QString>

class CadItem;
class IAppContext;
class MyGraphicsScene;
class QAction;
class QGraphicsItem;
class QJsonObject;
class QMenu;

// 선 하나의 모양 (씬 좌표, 기록할 때만 상대 좌표)
struct ViewEditGeo {
    enum Type { None, Line, Arc, Area, Other };
    Type type = None;
    QPointF a, b;            // Line: 양 끝 / Arc: a = 중심
    double r = 0.0;          // Arc 반지름
    double s = 0.0, w = 0.0; // Arc 시작각·펼친각 (도, 반시계, w > 0. 원 = 360)
    QRectF box;              // Area(해칭)·Other(타원·폴리라인 등) = 경계 상자로 비교
    bool center = false;     // 중심선 레이어인가 (외형선과 겹친 자리에서 서로 섞이지 않게)
    QString layer, tag;      // 더하는 선만: 레이어·뷰 태그
    QString from;            // 레이어만 바꾼 선이면 원래 레이어 (빈 값 = 편집으로 생긴 선)

    static ViewEditGeo of(const QGraphicsItem *item);
    static ViewEditGeo fromJson(const QJsonObject &o, const QPointF &origin);
    QJsonObject toJson(const QPointF &origin) const;
    // 이 모양에서 m 과 겹치는 구간을 뺀 나머지 (겹치면 hit = true)
    QList<ViewEditGeo> minus(const ViewEditGeo &m, bool *hit = nullptr) const;
    double distanceTo(const QPointF &p) const;   // Line·Arc 만 (그 밖은 큰 값)
    QList<QPointF> ends() const;                 // Line·Arc 의 양 끝 (원은 없음)
};

class ViewEdits
{
public:
    // 편집으로 더해진 선(R 호 등)의 MECH_EXTRUDE_ID 값 — 저장·다시 열기는 다른 태그와 같은 길
    static bool isAdded(const QGraphicsItem *item);

    // 다시 그린 뒤 고친 것을 적용. 여러 부품을 이어 그리는 동안(Hold)은 모아 두었다가 맨 끝에 한 번
    static void apply(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid);
    class Hold {
    public:
        Hold(IAppContext *ctx, MyGraphicsScene *scene);
        ~Hold();
        Hold(const Hold &) = delete;
        Hold &operator=(const Hold &) = delete;

    private:
        IAppContext *m_ctx;
        MyGraphicsScene *m_scene;
    };

    // ERASE·Delete: 지우기 전에 선 모양을 적고(erasedOf), 형상·뷰 삭제 판정이 끝난 뒤 기록(recordErased)
    static QStringList erasedOf(const QList<QGraphicsItem *> &items);
    static void recordErased(IAppContext *ctx, MyGraphicsScene *scene, const QSet<QString> &touched);

    // 레이어 바꾸기(속성창): 자동으로 그린 선이면 바꾼 레이어를 기억 — undo 매크로 안에서, 바꾼 뒤에 부름
    //   items 와 oldLayers 는 같은 순서. 숨은선을 외형선으로 바꾸면 숨은선 숨기기·다시 그리기에도 남음 (2026-12-29)
    static void recordLayers(IAppContext *ctx, MyGraphicsScene *scene, const QList<QGraphicsItem *> &items,
                             const QStringList &oldLayers);

    // 오른쪽 클릭: 고친 것이 있으면 [편집한 선 원래대로] 를 넣음 (viewId 빈 값 = 정면) / 고른 것이 그것이면 실행
    static void addAction(QMenu &menu, MyGraphicsScene *scene, const QString &partUuid, const QString &viewId);
    static bool execAction(IAppContext *ctx, MyGraphicsScene *scene, QAction *chosen);
    // 고친 것을 모두 잊고 다시 그림
    static bool restore(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid, const QString &viewId);
};

// 편집 한 번의 앞뒤를 비교해 기록 — undo 매크로 안에서: 편집 전에 만들고, 편집 뒤 commit()
class ViewEditScope
{
public:
    ViewEditScope(IAppContext *ctx, MyGraphicsScene *scene, const QList<QGraphicsItem *> &targets);
    void commit();

private:
    struct Target {
        QGraphicsItem *item = nullptr;
        ViewEditGeo before;
        QString tag, extrudeId, partId;
        bool added = false;
    };
    IAppContext *m_ctx;
    MyGraphicsScene *m_scene;
    QList<Target> m_targets;                 // 자동으로 그린 선만
    QSet<QGraphicsItem *> m_before;          // 편집 전 도면의 객체들
};

#endif // VIEWEDITS_H
