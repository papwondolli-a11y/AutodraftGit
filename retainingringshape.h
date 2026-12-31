#ifndef RETAININGRINGSHAPE_H
#define RETAININGRINGSHAPE_H

#include "gearprofile.h"
#include "mydimension.h"
#include "retainingringdata.h"

#include <QList>
#include <QPointF>
#include <QVector>

// ─────────────────────────────────────────────────────────────────────────
// retainingringshape.h — C형 멈춤링 도형 계산 (화면·도면과 무관한 순수 계산)
//
//   링은 편심 원호 두 개 + 귀 두 개다. KS 값: 지름 d3·d2, 폭 b, 귀 높이 a, 구멍 d0.
//   KS 에 치수가 없는 것(귀 너비, 모서리 R, 벌어진 틈, 가장 좁은 폭)은 KS 그림과 비슷하게 정한 추정값이다.
//     가장 좁은 폭은 KS 비고(두께 t 이상)와 d4 = d3 ± (1.4~1.5)b 를 함께 만족하게 0.45b 와 t 중 큰 값.
//
//   로컬 좌표
//     링 그림(측면도·부품도): 원점 = 축선, 귀는 아래(-y)
//     조립 단면: x = 축 방향(+x = 축 끝·구멍 입구 쪽, dir = -1 이면 반대), 원점 = 붙잡을 부품 끝면과 축선의 교점
// ─────────────────────────────────────────────────────────────────────────
namespace retring {

// 외곽선 한 조각 (선분 또는 원호)
struct Edge {
    QPointF a, b;               // 시작·끝점
    bool    arc = false;
    QPointF c;                  // 원호 중심
    double  r = 0.0;
    double  startDeg = 0.0, spanDeg = 0.0;   // 반시계 +
};

struct Ring {
    QVector<Edge>    edges;     // 닫힌 외곽선 (차례대로 이어짐)
    QVector<QPointF> holes;     // 귀 구멍 중심 (오른쪽, 왼쪽)
    double seatR = 0.0;         // 홈에 닿는 쪽 원의 반지름
    double top = 0.0;           // 위쪽 끝 높이
    double bottom = 0.0;        // 아래쪽 끝 (양수)
    double narrow = 0.0;        // 가장 좁은 폭
    double earW = 0.0;          // 귀 너비
    double earDeg = 0.0;        // 구멍용: 귀가 아래 방향에서 벌어진 각
    double gap = 0.0;           // 두 귀 사이 틈
    bool   ok = false;          // 외곽선이 성립함
};

// seated = 홈에 끼운 상태(홈 지름에 닿음), false = 끼우기 전(자유 상태)
Ring buildRing(const RetainingRingSize &s, bool seated);

// ── 그리기 ──
void draftSection(gear::IDrawingSink &sink, const RetainingRingSize &s, int dir, const QPointF &axisPt);
void draftSide(gear::IDrawingSink &sink, const RetainingRingSize &s);   // 끼운 상태
void draftPart(gear::IDrawingSink &sink, const RetainingRingSize &s, double gap);   // 자유 상태 + 옆모습
// 부품도 옆모습의 왼쪽 면 위치 (gap = 치수 간격)
double partSideX(const RetainingRingSize &s, double gap);
// 부품 끝면에서 축 끝까지 그림에 쓰는 길이 (홈 끝 여유 n 보다 조금 길게)
double sectionEndX(const RetainingRingSize &s);
// 붙잡을 부품을 그릴 때의 두께 (치수선이 부품을 피하는 기준)
double heldPartHeight(const RetainingRingSize &s);

// ── 치수 ── gap = 도형에서 첫 치수선까지, step = 치수선 단 간격 (도면 축척을 곱한 값), rotDeg = 그림 회전
QList<MyDimension> sectionDims(const RetainingRingSize &s, int dir, const QPointF &axisPt, const QPointF &origin,
                               double rotDeg, double gap, double step);
QList<MyDimension> partDims(const RetainingRingSize &s, const QPointF &origin, double gap);

} // namespace retring

#endif // RETAININGRINGSHAPE_H
