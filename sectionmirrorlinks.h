#ifndef SECTIONMIRRORLINKS_H
#define SECTIONMIRRORLINKS_H

#include <QLineF>
#include <QList>
#include <QPainterPath>
#include <QPointF>

// ─────────────────────────────────────────────────────────────────────────────
// SectionMirrorLinks — 단면의 거울상 꼭짓점 잇기 (2026-12-07, 사용자 요청:
//   "단면 같은 경우 거울상의 마주보는 꼭지점 끼리 연결 되도록 수정 (회전 단면 포함)")
//
//   구멍·회전체 축을 지나는 단면은 축 위·아래(거울상)로 재료가 나뉘고, 그 사이 구멍은 비어 보인다.
//   실제로는 절단면 뒤에 남은 구멍 반쪽의 원 모서리(구멍 입구·턱·끝)가 축에 수직인 선으로 보이므로
//   축을 사이에 두고 마주보는 꼭짓점 쌍을 선으로 잇는다.
//
//   잇는 조건 (축 좌표 u = 축 방향, v = 축에서 떨어진 거리):
//     · 두 꼭짓점이 축 거울상 (u 같고 v 가 부호만 반대), 둘 다 꺾인 모서리 (호를 잘게 나눈 점·접선 이음은 아님)
//     · 잇는 선이 재료 속을 지나지 않음 (선 양옆이 모두 재료인 곳이 없음)
//     · 선이 빈 곳(구멍)을 지남. holeRegion 을 주면 그 빈 곳은 holeRegion 안이어야 함 (부품 밖 허공을 잇지 않게)
//   같은 u 에서는 가장 바깥 쌍 하나 (턱이면 큰 반지름 폭 전체). 이미 단면 외형의 변인 부분은 빼고 남은 조각만 돌려줌.
// ─────────────────────────────────────────────────────────────────────────────
class SectionMirrorLinks {
public:
    // material = 단면 재료 영역 (도면 좌표), axisP·axisU = 축 위의 한 점·축 방향(단위 벡터 아니어도 됨)
    //   holeRegion = 구멍 자리 (도면 좌표, 없으면 거르지 않음), tol = 같은 점으로 보는 거리
    //   반환 = 그을 선분들 (도면 좌표)
    static QList<QLineF> links(const QPainterPath &material, const QPointF &axisP, const QPointF &axisU,
                               const QPainterPath &holeRegion = QPainterPath(), double tol = 1e-3);
};

#endif // SECTIONMIRRORLINKS_H
