#ifndef SECTIONVIEWTOOL_H
#define SECTIONVIEWTOOL_H

#include "abstracttool.h"
#include "plateview.h"

#include <QList>
#include <QPainterPath>
#include <QPointF>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTransform>
#include <QRectF>

class QGraphicsItem;
class QKeyEvent;

// ─────────────────────────────────────────────────────────────────────────────
// 단면도 만들기 (메뉴 "3D 기계용 > 단면도 만들기", 명령 section3d) — C-C 정면 단면
//
//   ① 부품(합친 부품·판)의 평면도 위에서 절단 깊이를 클릭 → 평면도에 가로(X 방향) 절단선
//      평면도에서 아래쪽 = 앞(+Z). 클릭 높이로 Z 가 정해짐 (Z = 0 가까이면 0 에 붙음, 1 mm 단위)
//   ② 단면도를 놓을 자리 클릭 → 정면도와 세로로 정렬된 자리(가로 위치는 정면도와 같음)에 단면도
//      잘린 면 = 외형 + 해칭(ANSI31), 절단면 뒤로 보이는 판 모서리 = 실선 (BoolMenu::drawCut)
//
//   기록 = 묶음 A 의 props "Sections" (JSON [{id, z, dy, label}]) — 판 높이·두께·깊이 맞춤·구멍이 바뀌면
//     ProjectionView::regeneratePart 끝에서 SectionView::regenerate 로 다시 그림
//   선 태그: 단면도 "sect:<A>:<id>", 평면도의 절단선·화살표·글자 "sectline:<A>:<id>"
//     단면도 선을 모두 지우면 기록과 절단선도 지움 (SectionView::syncAfterErase)
// ─────────────────────────────────────────────────────────────────────────────
class SectionView {
public:
    struct Cut {
        QString id;
        double z = 0.0;          // 절단면 깊이 (정면 기준 Z, + = 앞)
        double dy = 0.0;         // 단면도 자리 = 정면 자리에서 세로로 dy
        QString label;           // A, B, C …
        // 단면 평면 (2026-12-04): 정면도 높이 y 의 가로 절단 → 위에서 본 단면. 자리 = 정면 기준점 + (dx, dy) 가 Z = 0
        bool plan = false;
        double y = 0.0;          // 절단 높이 (도면 Y)
        double dx = 0.0;         // 가로 자리 (평면도와 맞춤)
        // 단면 평면 반쪽 보기 (2026-12-06): 대칭면 "x"/"z" + 남길 쪽 "left|right|top|bottom" (빈 값 = 전체)
        QString halfAxis;
        QString halfKeep;
    };

    // 판(또는 합친 판 B) → 결과 외형 기준 A (BoolInto 가 있으면 그 판)
    static QString groupOf(MyGraphicsScene *scene, const QString &uuid);
    static QList<Cut> cutsOf(MyGraphicsScene *scene, const QString &a);
    // 도면 전체에서 아직 안 쓴 단면 기호 (A 부터)
    static QString nextLabel(MyGraphicsScene *scene);
    // 기록 추가 + 그리기 (undo 매크로 안에서)
    static bool add(IAppContext *ctx, MyGraphicsScene *scene, const QString &a, double z, double dy, QString *label);
    // 단면 평면 기록 추가 + 그리기 (undo 매크로 안에서) — 평면 좌표 (X, Z) → 도면 (기준점 X + dx + X, 기준점 Y + dy − Z)
    static bool addPlan(IAppContext *ctx, MyGraphicsScene *scene, const QString &a, double y, double dx, double dy,
                        QString *label);
    // 단면 평면 자리 변환 (평면 좌표 → 도면)
    static QTransform planMap(MyGraphicsScene *scene, const QString &a, double dx, double dy);
    // 단면 평면 선 태그 "sect:<A>:<id>" → 묶음 A 와 평면도처럼 쓰는 뷰 (n = +Y, u = −X, kind = Top) — FILLET 이
    //   단면 평면 모서리를 평면도 모서리처럼 R 기록으로 넣을 때 (2026-12-04). 단면 평면이 아니면 false
    static bool planFaceView(MyGraphicsScene *scene, const QString &tag, QString &a, PlateView::FaceView &fv);
    // 결과 외형 다시 그리기 잠시 멈춤 (부품 합치기처럼 투상도를 여러 번 다시 그리고 끝에서 외형을 한 번 그릴 때)
    static void holdOutline(bool hold);
    // 묶음의 결과 외형(스케치를 껐으면)과 단면도를 모두 다시 그림
    static void regenerate(IAppContext *ctx, MyGraphicsScene *scene, const QString &uuid);
    // 단면 하나만 다시 그리기 (반쪽 보기를 바꾼 뒤, 2026-12-06). 없으면 false
    static bool redrawCut(IAppContext *ctx, MyGraphicsScene *scene, const QString &a, const QString &id);
    // 단면 표기: sectionTag 선들 아래 제목 "단면 L-L"(sectionTag 로) + 부품 평면도에 Z = z 절단선·화살표·기호(lineTag 로)
    //   단면도 만들기와 합친 부품의 [정면 단면으로 보기]가 같이 씀. undo 매크로 안에서
    static void annotate(IAppContext *ctx, MyGraphicsScene *scene, const QString &a, double z, const QString &label,
                         const QString &sectionTag, const QString &lineTag);
    // 지운 선 처리: 단면도 선을 모두 지운 단면은 기록·절단선도 지움
    //   단면 평면이면 그 평면에서 넣은 모서리 R 기록(ViewId = 태그, 대칭 짝 포함)도 지움 (2026-12-06)
    //   돌려주는 값 = R 기록을 지운 부품(묶음 A) — 부르는 쪽이 투상도·정면 외형을 다시 그림
    static QSet<QString> syncAfterErase(IAppContext *ctx, MyGraphicsScene *scene, const QSet<QString> &touched,
                                        const QSet<QString> &alive);
    // 없는 단면 평면("sect:<A>:<id>" 기록이 지워짐)을 가리키는 모서리 R 기록을 지움 (예전에 지운 단면의 남은 R 정리)
    //   돌려주는 값 = 기록을 지운 부품
    static QSet<QString> purgeOrphanFillets(IAppContext *ctx, MyGraphicsScene *scene);
    // MOVE 로 단면도 선을 옮겼으면 단면 기록의 자리(dx, dy)도 그만큼 (2026-12-04, 사용자 보고:
    //   단면 평면을 옮긴 뒤 FILLET 이 모서리를 못 찾았고, 다시 그리면 단면도가 옛 자리로 돌아갔음)
    //   movedParts = 이번 MOVE 로 스케치가 함께 옮겨진 판 — 그 부품의 단면은 부품 기준점이 따라가므로 건드리지 않음
    //   단면도와 함께 옮겨지지 않은 그 단면도의 구멍(반쪽 보기 숨는 쪽에 숨긴 대칭 짝 등)과 중심선도 같은 만큼 옮기고
    //   moved 에 넣음 — 아니면 대칭 짝 따라가기(HoleSymLink::followMove)가 거울 방향으로 옮겨 짝이 겹쳤음 (2026-12-06)
    static void followMove(IAppContext *ctx, MyGraphicsScene *scene, QSet<QGraphicsItem *> &moved,
                           const QPointF &delta, const QStringList &movedParts);

private:
    static void drawOne(IAppContext *ctx, MyGraphicsScene *scene, const QString &a, const Cut &c);
    static void removeTagged(IAppContext *ctx, MyGraphicsScene *scene, const QString &tag);
    static void writeCuts(IAppContext *ctx, MyGraphicsScene *scene, const QString &a, const QList<Cut> &cuts);
    // 평면도에 절단선 + 화살표(보는 방향 = 뒤쪽) + 기호
    static void drawCuttingLine(IAppContext *ctx, MyGraphicsScene *scene, const QString &a, double z,
                                const QString &label, const QString &tag);
    // 단면 그림 아래 제목 "단면 L-L"
    //   layerHint = 글자 레이어 (빈 값이면 단면 선 중 해칭 아닌 첫 선의 레이어)
    static void addTitle(IAppContext *ctx, MyGraphicsScene *scene, const QString &label, const QString &sectionTag,
                         const QString &layerHint = QString());
    // 정면도에 높이 y 가로 절단선 + 화살표(보는 방향 = 아래) + 기호
    //   layerHint = 다시 그릴 때 이전 절단선 레이어 (비었거나 없는 레이어면 현재 레이어)
    static void drawFrontCuttingLine(IAppContext *ctx, MyGraphicsScene *scene, const QString &a, double y,
                                     const QString &label, const QString &tag, const QString &layerHint = QString());
};

class SectionViewTool : public AbstractTool {
    Q_OBJECT
public:
    explicit SectionViewTool(QObject *parent = nullptr);

    void activate(MyGraphicsScene *scene) override;
    void deactivate() override;
    void mousePress(QPointF pos, Qt::MouseButton button) override;
    void mouseMove(QPointF pos) override;
    void keyPress(QKeyEvent *event) override;

private:
    enum State { PickDepth, Place };

    void showPrompt();
    void cancelTool();
    void clearPreview();
    // pos 가 어떤 부품의 평면도 안이면 묶음 A·절단 깊이 Z·절단선 두 끝 (도면)
    bool depthAt(const QPointF &pos, QString &a, double &z, QPointF &p0, QPointF &p1) const;
    void addPreviewPath(const QPainterPath &path, const QColor &color, bool fill);
    void finish(const QPointF &pos);

    State m_state = PickDepth;
    QString m_a;                 // 고른 묶음 A
    double m_z = 0.0;            // 고른 절단 깊이
    QPointF m_front;             // 정면 기준점 (A 경계 사각 가운데) — 단면도 dy 계산
    QList<QGraphicsItem *> m_preview;
    // 미리보기 캐시 (속도, 2026-12-03) — 마우스가 움직일 때마다 판 모양·잘린 면을 다시 계산하면 끌림.
    //   도구가 켜져 있는 동안 도면은 바뀌지 않으므로 한 번 구한 값을 다시 씀 (activate 에서 비움)
    mutable QString m_hoverPlate;              // 마지막으로 찾은 평면도의 판
    mutable QString m_hoverA;                  // 그 판의 묶음 A
    mutable PlateView::FaceView m_hoverView;   // 커서가 있던 평면도 (이 사각 안이면 다시 찾지 않음)
    mutable PlateView::FaceView m_hoverTop;    // 묶음 A 의 평면도 (절단 깊이 기준)
    QString m_cutA;                            // m_cutPath 를 구한 묶음 A
    double m_cutZ = 0.0;                       // m_cutPath 를 구한 깊이
    bool m_cutOk = false;                      // 그 깊이에 잘리는 재료가 있었나
    bool m_cutValid = false;                   // m_cutA·m_cutZ 결과가 있나
    QPainterPath m_cutPath;                    // 잘린 면 (정면도 자리)
    // 잘린 면 — 같은 A·Z 면 캐시에서
    bool cachedCut(const QString &a, double z, QPainterPath &cut);
    void clearHoverCache();
};

// ─────────────────────────────────────────────────────────────────────────────
// 단면 평면 만들기 (메뉴 "3D 기계용 > 단면 평면 만들기", 명령 section3dplan) — 2026-12-04 사용자 요청
//   ① 부품의 정면도 안을 클릭 → 그 높이 Y 에 가로 절단선 (1 mm 단위, 합친 회전체 축선 가까이면 축선에 붙음)
//      양 끝 화살표 = 아래(위에서 내려다봄), 기호 = 다음 글자
//   ② 단면 평면을 놓을 자리 클릭 → 가로는 평면도와 맞춤(평면도가 없으면 정면과 같은 X), 세로만 고름
//      잘린 면 = 외형 + 해칭(ANSI31), 절단면 아래로 보이는 모서리 = 실선 (BoolMenu::drawPlanCut)
//   기록 = SectionView 의 "Sections" 에 plan 단면으로 (판이 바뀌면 함께 다시 그림, 선을 모두 지우면 절단선도 지움)
// ─────────────────────────────────────────────────────────────────────────────
class SectionPlanTool : public AbstractTool {
    Q_OBJECT
public:
    explicit SectionPlanTool(QObject *parent = nullptr);

    void activate(MyGraphicsScene *scene) override;
    void deactivate() override;
    void mousePress(QPointF pos, Qt::MouseButton button) override;
    void mouseMove(QPointF pos) override;
    void keyPress(QKeyEvent *event) override;

private:
    enum State { PickHeight, Place };

    void showPrompt();
    void cancelTool();
    void clearPreview();
    // pos 가 어떤 부품의 정면도 안이면 묶음 A·절단 높이 y·절단선 두 끝 (도면)
    bool heightAt(const QPointF &pos, QString &a, double &y, QPointF &p0, QPointF &p1);
    void addPreviewPath(const QPainterPath &path, const QColor &color, bool fill);
    // 잘린 면 (같은 A·y 면 캐시에서)
    bool cachedCut(const QString &a, double y, QPainterPath &cut);
    void finish(const QPointF &pos);

    State m_state = PickHeight;
    QString m_a;                 // 고른 묶음 A
    double m_y = 0.0;            // 고른 절단 높이
    QPointF m_front;             // 정면 기준점 (PlateView::frame a0)
    double m_dx = 0.0;           // 가로 자리 (평면도와 맞춤)
    QList<QGraphicsItem *> m_preview;
    // 미리보기 캐시 — 도구가 켜져 있는 동안 도면은 바뀌지 않음
    QString m_hoverA;            // 마지막으로 찾은 묶음
    QRectF m_hoverBox;           // 그 묶음 정면 범위 (이 안이면 다시 찾지 않음)
    QList<double> m_snapYs;      // 붙을 높이 (합친 회전체 축선)
    QString m_cutA;
    double m_cutY = 0.0;
    bool m_cutOk = false;
    bool m_cutValid = false;
    QPainterPath m_cutPath;      // 평면 좌표
};

#endif // SECTIONVIEWTOOL_H
