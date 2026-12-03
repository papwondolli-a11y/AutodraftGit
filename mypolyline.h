#ifndef MYPOLYLINE_H
#define MYPOLYLINE_H

#include "myentity.h"
#include <vector>

class MyPolyline : public MyEntity {
public:
  std::vector<MyVector> vertices;
  std::vector<double> bulges; // [추가] 각 정점 사이의 곡률 (0이면 직선)
  bool isClosed;

  MyPolyline();
  MyPolyline(const std::vector<MyVector> &v, bool closed = false);

  EntityType type() const override { return EntityType::Polyline; }
  // 교점: 직선 구간은 선분, bulge 구간은 호로 계산한다
  std::vector<MyVector> intersect(const MyEntity *other) const override;
  // 가장 가까운 점: bulge 구간은 호 위에서 찾는다
  MyVector getNearestPoint(const MyVector &pos) const override;

  // ── 구간(segment) 단위 도우미 (트림·스냅 등에서 bulge 호를 정확히 다루기 위함) ──
  // 구간 개수 (닫힘이면 꼭짓점 수, 열림이면 꼭짓점 수 - 1)
  size_t segmentCount() const;
  // i 번째 구간의 bulge (없으면 0)
  double segmentBulge(size_t i) const;
  // i 번째 구간 위의 점 — f = 0(시작 꼭짓점) ~ 1(끝 꼭짓점). 호 구간은 각도 비율
  MyVector segmentPoint(size_t i, double f) const;
  // pos 를 i 번째 구간에 투영한 위치 f(0~1)와 그 점까지 거리
  double segmentProject(size_t i, const MyVector &pos, double &dist) const;

  // bulge 구간(v1→v2, b)의 호 정보 계산 (Y 위쪽 + 좌표계, b > 0 = 반시계)
  //   center/radius = 호의 중심·반지름, startRad = v1 방향 각도, sweepRad = v1→v2 부호 있는 사잇각
  //   b 가 0 에 가까우면 false (직선 구간)
  static bool bulgeArc(const MyVector &v1, const MyVector &v2, double b, MyVector &center,
                       double &radius, double &startRad, double &sweepRad);
};

#endif // MYPOLYLINE_H
