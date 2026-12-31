#ifndef PULLEYSECTIONDIMS_H
#define PULLEYSECTIONDIMS_H

#include "mydimension.h"
#include "pulleysection.h"

#include <QList>
#include <QPointF>

// 배치한 치수 아이템에 붙이는 표시 — PulleyTool::customLayerFor 가 치수 레이어로 보낸다.
extern const int kPulleyDimDataKey;

// ─────────────────────────────────────────────────────────────────────────
// PulleySectionDims — V벨트 풀리 단면의 치수 (기어·축 도구와 같은 배치 규칙)
//   지름: 단면 오른쪽에 작은 것부터 — 구멍 Ø(H7) → 키홈(구멍 + t2) → 보스 Ø → 림 안지름 Ø → P.C.D Ø → 바깥지름 Ø
//         보스·림 안쪽 단이 왼쪽에만 있으면 그 지름은 단면 왼쪽에 넣는다
//   길이: 단면 위에 끝 두 홈의 e·f → 풀리 폭 B. 보스 끝이 림과 다르면 단면 아래에 돌출·들어감 → 보스 길이.
//         웹 두께는 아래쪽 웹 자리
// ─────────────────────────────────────────────────────────────────────────
class PulleySectionDims {
public:
    // gap = 도형에서 첫 치수선까지, step = 치수선 단 간격 (도면 축척을 곱한 값)
    static QList<MyDimension> build(const pulley::Shape &s, const QPointF &origin, double angleDeg, double gap,
                                    double step);
};

#endif // PULLEYSECTIONDIMS_H
