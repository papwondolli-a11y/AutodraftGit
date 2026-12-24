#ifndef EDGEFILLET_H
#define EDGEFILLET_H

#include "plateview.h"

#include <QString>

class CadItem;
class IAppContext;
class MyGraphicsScene;

// ─────────────────────────────────────────────────────────────────────────────
// EdgeFillet — 판 모서리 R (그리기 탭 FILLET 연동, 2026-11-30)
//
//   FILLET 으로 고른 두 선이 판(단독 돌출·부품 합치기 묶음)의 측면도·평면도·보조 투상도 선이면,
//   선을 직접 자르지 않고 그 꼭짓점(= 뷰 방향으로 뻗은 모서리)에 R 기록을 넣는다.
//   · 안쪽 모서리 = R 조각 붙이기, 바깥 모서리 = R 조각 깎기 (자동 판정), 길이 = 모서리가 이어진 범위 (자동)
//   · 기록 = 판 돌기·파내기(MechExtrude PlateBoss) + EdgeFillet → 투상도·3D·Blender 는 돌기·파내기 경로를 그대로 탄다
//   · 투상도를 다시 그려도 R 은 기록에서 다시 만들어지므로 사라지지 않는다
//   · 다른 뷰에는 R 자리 접선 선을 그리지 않는다 (사용자 선택 B안)
// ─────────────────────────────────────────────────────────────────────────────
class EdgeFillet {
public:
    // 둘레 R(곡면을 따라 휘는 모서리) 범위: false = 마주 보는 곧은 면 구간만(기본), true = 접선으로 이어진 전체 (FILLET 모두(A))
    static bool curveAll();
    static void setCurveAll(bool all);
    // 모서리 C (모따기, CHAMFER 연동 2026-12-07): 켜 두면 fromViewLines·apply 가 R 대신 모따기 기록을 넣는다.
    //   d1 = 첫 선(A) 쪽 거리, d2 = 둘째 선(B) 쪽 거리. 부른 쪽(ChamferTool)이 끝나면 꺼야 한다
    static void setChamfer(bool on, double d1 = 0.0, double d2 = 0.0);
    static bool chamferOn();
    // 둘레 R 기록을 넣고 판 투상도를 다시 그림 (undo 한 단계). 반환 = 기록 UUID
    static QString applyPath(IAppContext *ctx, MyGraphicsScene *scene, const PlateView::FaceView &view,
                             const PlateView::PathFillet &pf, double r, QString *error = nullptr);
    // 옛 정면 R 기록(도면 절대 좌표)을 판 기준 상대 좌표로 (파일을 연 직후 부름). 반환 = 바꾼 기록 수
    static int migrate(MyGraphicsScene *scene);
    // 모서리 c 에 반지름 r 의 R 기록을 넣고 판 투상도를 다시 그림 (undo 한 단계). 반환 = 기록 UUID (실패 = 빈 문자열)
    //   symGroup = 대칭 편집으로 함께 만든 기록 묶음 이름 (props SymGroup — 한쪽 호를 지우면 짝도 지움, PartSymmetry)
    //   fitted = true: 부른 쪽이 이미 R 크기 확인(filletFits)·깎기 연장(extendCut)을 했음 (FILLET — 계산 캐시 한 번으로)
    static QString apply(IAppContext *ctx, MyGraphicsScene *scene, const PlateView::EdgeCorner &c, double r,
                         QString *error = nullptr, bool fitted = false, const QString &symGroup = QString(),
                         bool regen = true);
    //   regen = false: 투상도를 다시 그리지 않음 — 대칭 짝 R 을 여러 개 넣을 때 부른 쪽이 마지막에 한 번만 다시 그림

    // FILLET 의 두 선이 같은 판 투상도의 선이면 모서리 R 로 처리.
    //   반환 = 판 투상도 선이라 여기서 처리했나 (true 면 FILLET 은 선을 자르지 않는다).
    //   message = 명령창에 보일 결과 (성공 / 실패 이유), ok = R 을 넣었나
    //   oneSide = 대칭 편집이 켜진 부품이라도 이번만 이 모서리 하나에 (FILLET 의 Shift)
    //   pickA/pickB = 두 선을 클릭한 점 (있으면 FILLET 미리보기처럼 클릭 쪽 사분면의 모서리를 고름, 2026-12-04)
    static bool fromViewLines(IAppContext *ctx, MyGraphicsScene *scene, CadItem *a, CadItem *b, double r,
                              QString &message, bool &ok, const QPointF *pickA = nullptr, const QPointF *pickB = nullptr,
                              bool oneSide = false);
    // 정면도(스케치선을 끈 판의 정면 외형·단면 A-A) 꼭짓점 pos 가까이(tol)의 앞뒤(Z)로 뻗은 모서리 (MCP 용)
    static bool frontCornerAt(MyGraphicsScene *scene, const QPointF &pos, double tol, PlateView::EdgeCorner &c,
                              QString *why = nullptr, bool exact = false, double probe = 0.02);
    // 원호–직선 R 기록을 넣고 판 투상도를 다시 그림 (undo 한 단계, 2026-12-05). 반환 = 기록 UUID
    static QString applyFree(IAppContext *ctx, MyGraphicsScene *scene, const PlateView::FreeFillet &ff,
                             QString *error = nullptr);

    // 정면도(단면 아님)에서 리브 발치 R 자리에 겹친 사용자 스케치 선·호 정리 — [정면 단면으로 보기]를 끌 때 (undo 매크로 안에서)
    static void tidyBossFeet(IAppContext *ctx, MyGraphicsScene *scene, const QString &plate);

private:
    // fromViewLines 의 원호–직선 경우: lineItem = 판 뷰 직선, roundItem = 같은 뷰의 원·호 (viewId = 그 뷰 태그)
    static bool fromLineAndArc(IAppContext *ctx, MyGraphicsScene *scene, const QString &viewId, CadItem *lineItem,
                               CadItem *roundItem, double r, QString &message, bool &ok, const QPointF *pickLine,
                               const QPointF *pickRound);
};

#endif // EDGEFILLET_H
