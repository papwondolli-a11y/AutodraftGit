#ifndef GEARSECTIONDIMS_H
#define GEARSECTIONDIMS_H

#include "gearsection.h"
#include "mydimension.h"

#include <QList>
#include <QPointF>

// 배치한 치수 아이템에 붙이는 표시 — GearTool::customLayerFor 가 치수 레이어로 보낸다.
extern const int kGearDimDataKey;

// ─────────────────────────────────────────────────────────────────────────
// GearSectionDims — 평행축 기어 축 방향 단면의 치수 (축 도구 ShaftBuilder 와 같은 배치 규칙)
//
//   지름 치수(Ø, 축과 수직): 단면 옆(diaSide = +1 오른쪽 / −1 왼쪽)에 작은 지름부터 바깥으로 쌓는다.
//     구멍 Ø(H7) → 키홈 (구멍 + t2) → 보스 Ø → 림 안지름 Ø → 이끝원 Ø
//   길이 치수(축 방향): 단면 위(lenSide = +1) 또는 아래(−1)에 이폭 → 보스 길이(이폭보다 길 때) 순으로 쌓는다.
//     웹 두께와 이폭보다 짧은 보스 길이는 림과 보스 사이 빈자리에 넣는다.
//   단면 로컬 좌표(x = 축 방향, y = 반지름 방향)로 계산해 도면 좌표(origin + R(angle)·p)로 바꾼다.
// ─────────────────────────────────────────────────────────────────────────
class GearSectionDims {
public:
    struct Options {
        double gap  = 8.0;   // 도형에서 첫 치수선까지
        double step = 7.0;   // 치수선 단 간격
        int    diaSide = 1;  // +1 오른쪽, −1 왼쪽
        int    lenSide = 1;  // +1 위, −1 아래
    };

    static QList<MyDimension> build(const gear::SectionShape &s, const QPointF &center,
                                    const QPointF &origin, double angleDeg, const Options &o);

    // 치수까지 포함한 단면의 로컬 범위 (center 기준) — 요목표 자리 계산용
    static QRectF localExtent(const gear::SectionShape &s, const Options &o, double textH);

private:
    static int diameterCount(const gear::SectionShape &s);
    static int outerLengthRows(const gear::SectionShape &s);
};

#endif // GEARSECTIONDIMS_H
