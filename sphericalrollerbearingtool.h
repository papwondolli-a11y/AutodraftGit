#ifndef SPHERICALROLLERBEARINGTOOL_H
#define SPHERICALROLLERBEARINGTOOL_H

#include "abstracttool.h"
#include "sphericalrollerbearingdata.h"
#include "mydimension.h"
#include "myvector.h"

#include <QLineF>
#include <QList>
#include <QPainterPath>
#include <QPointF>
#include <vector>

// 베어링 중심을 중심으로 하는 호 (각도는 도, 반시계)
struct SphericalRollerArc {
    double radius = 0.0;
    double start  = 0.0;
    double span   = 0.0;
};

// 베어링 단면 한 쪽(위 또는 아래)의 도형
struct SphericalRollerHalfShape {
    std::vector<MyVector> outline;   // 둥근 모서리(필렛 r) 외형 (닫힌 폴리라인)
    std::vector<double>   bulges;    // 꼭짓점별 bulge (모서리 호)
    std::vector<MyVector> rollers[2];  // 롤러 (왼쪽·오른쪽 열): 옆면-아래쪽 호-옆면. 위쪽은 외륜 궤도 호가 겸한다
    std::vector<double>   rollerBulges; // 두 롤러 공통
    QList<SphericalRollerArc> arcs;    // 외륜 구면 궤도 1개, 내륜 호 3개 (면~롤러~롤러~면)
    QList<QLineF>         rollerAxes;  // 롤러 중심선 2개
    QPainterPath          hatchPath;  // 외륜 + 내륜 단면
};

struct SphericalRollerGeometry {
    SphericalRollerHalfShape  upper;
    SphericalRollerHalfShape  lower;
    bool              hasCenterLine = false;
    QLineF            centerLine;
    QList<QLineF>     connLines;   // 전체 그리기: 위·아래 단면을 잇는 좌우 면 수직선
    QList<MyDimension> dims;
};

// ─────────────────────────────────────────────────────────────────────────
// SphericalRollerBearingTool — 자동조심 롤러베어링(복렬, 외륜 구면 궤도) 단면도 (BE8.LSP 이식, "기계 Tools" 탭)
//
//   1) 실행하면 호칭번호(21304~232/500) 또는 직접 입력한 d/D/B/r 로 다이얼로그 설정
//   2) 클릭/좌표 입력 : 베어링 중심 지정. 각도까지 정하면 위·아래 단면(해칭+롤러), 중심선, B/ød/øD 치수 생성
//   3) 회전 각도 지정
//   4) ESC/Enter/Space/우클릭 : 종료
// 레이어: BEARING(외형) / BEARING-CEN(중심선) / BEARING-DIM(치수). 해칭은 "그리기" 탭 해칭 레이어.
// ─────────────────────────────────────────────────────────────────────────
class SphericalRollerBearingTool : public AbstractTool {
    Q_OBJECT
public:
    explicit SphericalRollerBearingTool(QObject *parent = nullptr);

    void activate(MyGraphicsScene *scene) override;
    void deactivate() override;

    bool processCommand(const QString &command) override;
    void mousePress(QPointF pos, Qt::MouseButton button) override;
    void mouseMove(QPointF pos) override;
    void keyPress(QKeyEvent *event) override;

    // 씬과 무관한 순수 도형 계산 (origin = 베어링 중심)
    static SphericalRollerGeometry build(const SphericalRollerBearingParams &params, const QPointF &origin);
    static QPainterPath buildPath(const SphericalRollerBearingParams &params, const QPointF &origin, double angleDeg = 0.0);

    // 베어링 넣기(축에 맞춰): 설정창·클릭 없이 origin(기준점)·angleDeg(축 방향) 에 바로 그림 (한 undo 매크로)
    static void placeDirect(IAppContext *ctx, MyGraphicsScene *scene, const SphericalRollerBearingParams &params,
                            const QPointF &origin, double angleDeg);

private:
    void showPositionPrompt();
    void placeAt(const QPointF &origin);
    void finishTool();
    void startAngleStep(const QPointF &origin);   // 기준점 확정 -> 회전 각도 입력 단계
    void finishAngleStep(double angleDeg);
    void cancelAngleStep();
    double angleFromPoint(const QPointF &p) const;
    void ensureLayer(IAppContext *ctx, const QString &name, const QColor &color,
                     const QString &linetype);
    QGraphicsItem *finalizeItem(QGraphicsItem *item, const QString &layer);

    SphericalRollerBearingParams m_params;
    bool m_awaitAngle = false;   // 기준점 클릭 후 회전 각도 대기 중
    QPointF m_baseOrigin;
    double m_angleDeg = 0.0;
    bool m_cancelled = false;   // 설정창에서 취소됨 → 아무것도 그리지 않고 종료 대기
};

#endif // SPHERICALROLLERBEARINGTOOL_H
