#ifndef SELFALIGNINGBEARINGTOOL_H
#define SELFALIGNINGBEARINGTOOL_H

#include "abstracttool.h"
#include "selfaligningbearingdata.h"
#include "mydimension.h"
#include "myvector.h"

#include <QLineF>
#include <QList>
#include <QPainterPath>
#include <QPointF>
#include <vector>

// 베어링 단면 한 쪽(위 또는 아래)의 도형
struct SelfAligningHalfShape {
    std::vector<MyVector> outline;   // 둥근 모서리(필렛 r) 외형 (닫힌 폴리라인)
    std::vector<double>   bulges;    // 꼭짓점별 bulge (모서리 호)
    QPointF               balls[2];           // 왼쪽·오른쪽 열 볼 중심
    double                ballRadius = 0.0;
    double                raceRadius = 0.0;   // 외륜 구면 궤도 반지름 (중심 = 베어링 중심)
    double                raceStart  = 0.0;   // 구면 궤도 호의 시작 각도·벌림 각도 (도, 반시계)
    double                raceSpan   = 0.0;
    QList<QLineF>         seatLines;          // 내륜 턱선 3개 (왼쪽 면~볼~볼~오른쪽 면)
    QList<QLineF>         crossLines;         // 볼 중심선: 두 볼을 잇는 수평선 1개, 수직선 2개
    QPainterPath          hatchPath;  // 외륜 + 내륜 단면
};

struct SelfAligningGeometry {
    SelfAligningHalfShape  upper;
    SelfAligningHalfShape  lower;
    bool              hasCenterLine = false;
    QLineF            centerLine;
    QList<QLineF>     connLines;   // 전체 그리기: 위·아래 단면을 잇는 좌우 면 수직선
    QList<MyDimension> dims;
};

// ─────────────────────────────────────────────────────────────────────────
// SelfAligningBearingTool — 자동조심 볼베어링(복렬, 외륜 구면 궤도) 단면도 (BE6.LSP 이식, "기계 Tools" 탭)
//
//   1) 실행하면 호칭번호(1200~2322) 또는 직접 입력한 d/D/B/r 로 다이얼로그 설정
//   2) 클릭/좌표 입력 : 베어링 중심 지정. 각도까지 정하면 위·아래 단면(해칭+볼), 중심선, B/ød/øD 치수 생성
//   3) 회전 각도 지정
//   4) ESC/Enter/Space/우클릭 : 종료
// 레이어: BEARING(외형) / BEARING-CEN(중심선) / BEARING-DIM(치수). 해칭은 "그리기" 탭 해칭 레이어.
// ─────────────────────────────────────────────────────────────────────────
class SelfAligningBearingTool : public AbstractTool {
    Q_OBJECT
public:
    explicit SelfAligningBearingTool(QObject *parent = nullptr);

    void activate(MyGraphicsScene *scene) override;
    void deactivate() override;

    bool processCommand(const QString &command) override;
    void mousePress(QPointF pos, Qt::MouseButton button) override;
    void mouseMove(QPointF pos) override;
    void keyPress(QKeyEvent *event) override;

    // 씬과 무관한 순수 도형 계산 (origin = 베어링 중심)
    static SelfAligningGeometry build(const SelfAligningBearingParams &params, const QPointF &origin);
    static QPainterPath buildPath(const SelfAligningBearingParams &params, const QPointF &origin, double angleDeg = 0.0);

    // 베어링 넣기(축에 맞춰): 설정창·클릭 없이 origin(기준점)·angleDeg(축 방향) 에 바로 그림 (한 undo 매크로)
    static void placeDirect(IAppContext *ctx, MyGraphicsScene *scene, const SelfAligningBearingParams &params,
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

    SelfAligningBearingParams m_params;
    bool m_awaitAngle = false;   // 기준점 클릭 후 회전 각도 대기 중
    QPointF m_baseOrigin;
    double m_angleDeg = 0.0;
    bool m_cancelled = false;   // 설정창에서 취소됨 → 아무것도 그리지 않고 종료 대기
};

#endif // SELFALIGNINGBEARINGTOOL_H
