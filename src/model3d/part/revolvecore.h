#ifndef REVOLVECORE_H
#define REVOLVECORE_H

#include <QList>
#include <QMap>
#include <QPainterPath>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QVariant>

class IAppContext;
class MyGraphicsScene;
struct ExtrudeInfo;

// ─────────────────────────────────────────────────────────────────────────────
// RevolveCore — 회전체 하나뿐인 부품의 평면도에도 돌기·파내기를 붙이기 (2026-12-29)
//
//   돌기·파내기·둘레 R·구멍은 모두 "판에 합친 회전체" 위에서 동작한다. 판 없이 회전체만 있으면 평면도에 그린
//   공간이 붙을 곳이 없어 따로 선 판이 되었고 3D 에서 떠 있었다 (사용자 보고 2026-12-29).
//   → 처음 붙일 때 회전체 재료 속에 완전히 묻히는 가느다란 막대(심) 판을 자동으로 만들어 회전체와 합친다.
//     심은 재료 속이라 결과 모양은 회전체 그대로이고, 투상도에는 심의 선을 그리지 않는다.
//   심의 모양은 저장하지 않고 늘 지금 회전체 단면에서 계산 → 회전체를 옮기거나 고쳐도 따라간다.
//   기록: MechExtrude (Standalone) + props "CoreOf" = 회전체 UUID
// ─────────────────────────────────────────────────────────────────────────────
class RevolveCore {
public:
    // 회전체의 평면도 하나 (그린 공간이 붙을 후보)
    struct TopView {
        QString revolve;
        QString viewId;
        QRectF rect;          // 도면에서 평면도가 차지하는 사각
        QPointF a0;           // 축 시작점 (도면)
    };

    static QString coreOf(MyGraphicsScene *scene, const QString &plateUuid);          // 심이면 회전체 UUID, 아니면 빈 글자
    // 심의 정면 모양(축 위·아래 막대 두 개)과 두께의 반. 회전체가 없거나 막대를 넣을 살이 없으면 false
    static bool shape(MyGraphicsScene *scene, const QString &revolveUuid, QPainterPath &area, double &halfZ);
    // 점이 든 회전체 평면도들 (숨긴 뷰, 배치용 원본, 축이 가로가 아닌 회전체 제외)
    static QList<TopView> topViewsAt(MyGraphicsScene *scene, const QPointF &pos);
    // 회전체의 축에서 x 구간(도면 X)까지 가장 큰 바깥 반지름 — 미리보기에서 밑면 높이
    static double outerRadius(MyGraphicsScene *scene, const QString &revolveUuid, double x0, double x1);
    // 돌기를 붙일 판: 이미 제자리에서 합친 판이 있으면 그 판, 없으면 심을 만들어 합침. 회전체의 투상도는 그 판의 것으로 옮김.
    //   실행 취소 묶음 안에서 부를 것. 실패하면 빈 글자 + error
    static QString ensure(IAppContext *ctx, MyGraphicsScene *scene, const QString &revolveUuid, QString *error);
    // 정면에서 이 점(회전체 안)에 심으로 합친 부품이 있으면 그 심 판 — 부품 합치기에서 회전체를 눌러 고르기
    static QString coreAt(MyGraphicsScene *scene, const QPointF &pos);

    // 심으로 합친 회전체의 배치 자리를 지금 회전체 왼쪽 끝에 맞춤 (단면을 고쳐 끝이 달라졌을 때)
    static void syncPlacement(IAppContext *ctx, MyGraphicsScene *scene, const QString &plateUuid);

    // 정면 숨은선 가운데 심 막대 속에 온전히 든 것을 뺌 (파내기가 심을 자른 자리 — 실제 부품에는 없는 모서리)
    static void dropCoreLines(MyGraphicsScene *scene, const QString &plateUuid, QList<QLineF> &hidden);

private:
    static void moveViews(IAppContext *ctx, MyGraphicsScene *scene, const QString &revolveUuid, const QString &plateUuid);
};

#endif // REVOLVECORE_H
