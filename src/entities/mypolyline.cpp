#include "mypolyline.h"
#include "myline.h"
#include "myarc.h"
#include "mymath.h"

#include <cmath>
#include <algorithm>

namespace {
// bulge 가 이보다 작으면 직선 구간으로 본다
const double kBulgeEps = 1e-9;
const double kPi = 3.14159265358979323846;
}

MyPolyline::MyPolyline() : isClosed(false) {}

MyPolyline::MyPolyline(const std::vector<MyVector> &v, bool closed)
    : vertices(v), isClosed(closed) {}

// ─────────────────────────────────────────────
// 구간 도우미
// ─────────────────────────────────────────────
size_t MyPolyline::segmentCount() const {
  if (vertices.size() < 2)
    return 0;
  return isClosed ? vertices.size() : vertices.size() - 1;
}

double MyPolyline::segmentBulge(size_t i) const {
  return (i < bulges.size()) ? bulges[i] : 0.0;
}

bool MyPolyline::bulgeArc(const MyVector &v1, const MyVector &v2, double b, MyVector &center,
                          double &radius, double &startRad, double &sweepRad) {
  if (std::fabs(b) < kBulgeEps)
    return false;
  const double dx = v2.x - v1.x, dy = v2.y - v1.y;
  const double chord = std::hypot(dx, dy);
  if (chord < 1e-12)
    return false;
  // DXF 규약: 사잇각 θ = 4·atan(b), b > 0 = 반시계(중심이 현의 왼쪽)
  sweepRad = 4.0 * std::atan(b);
  radius = chord * (1.0 + b * b) / (4.0 * std::fabs(b));
  // 현의 중점에서 왼쪽 법선(-dy, dx) 방향으로 (chord/2)·(1 - b²)/(2b) 만큼 → 중심
  //   (b 의 부호가 그대로 들어가 b < 0 이면 오른쪽, |b| > 1 이면 반대쪽으로 자동 전환)
  const double k = (1.0 - b * b) / (4.0 * b);   // = (chord/2)·(1-b²)/(2b) / chord
  center = MyVector((v1.x + v2.x) * 0.5 - dy * k, (v1.y + v2.y) * 0.5 + dx * k);
  startRad = std::atan2(v1.y - center.y, v1.x - center.x);
  return true;
}

MyVector MyPolyline::segmentPoint(size_t i, double f) const {
  const size_t n = vertices.size();
  const MyVector &v1 = vertices[i % n];
  const MyVector &v2 = vertices[(i + 1) % n];
  MyVector c;
  double r = 0.0, a0 = 0.0, sw = 0.0;
  if (bulgeArc(v1, v2, segmentBulge(i % n), c, r, a0, sw)) {
    // 끝점은 오차 없이 꼭짓점 그대로
    if (f <= 0.0) return v1;
    if (f >= 1.0) return v2;
    const double a = a0 + sw * f;
    return MyVector(c.x + r * std::cos(a), c.y + r * std::sin(a));
  }
  return MyVector(v1.x + (v2.x - v1.x) * f, v1.y + (v2.y - v1.y) * f);
}

double MyPolyline::segmentProject(size_t i, const MyVector &pos, double &dist) const {
  const size_t n = vertices.size();
  const MyVector &v1 = vertices[i % n];
  const MyVector &v2 = vertices[(i + 1) % n];
  MyVector c;
  double r = 0.0, a0 = 0.0, sw = 0.0;
  if (bulgeArc(v1, v2, segmentBulge(i % n), c, r, a0, sw)) {
    // 호 위 각도 비율: v1 각도에서 진행 방향(sw 부호)으로 잰 각 / |sw|
    const double ap = std::atan2(pos.y - c.y, pos.x - c.x);
    double d = (sw > 0.0) ? (ap - a0) : (a0 - ap);
    while (d < 0.0) d += 2.0 * kPi;
    while (d >= 2.0 * kPi) d -= 2.0 * kPi;
    const double span = std::fabs(sw);
    double f;
    if (d <= span) {
      f = d / span;
    } else {
      // 호 바깥 각도 → 가까운 끝점 쪽으로
      const double toEnd = d - span;           // 끝점을 지나친 각
      const double toStart = 2.0 * kPi - d;    // 시작점 앞쪽 각
      f = (toEnd < toStart) ? 1.0 : 0.0;
    }
    const MyVector p = segmentPoint(i, f);
    dist = std::hypot(p.x - pos.x, p.y - pos.y);
    return f;
  }
  // 직선 구간
  const double ex = v2.x - v1.x, ey = v2.y - v1.y;
  const double l2 = ex * ex + ey * ey;
  double f = (l2 < 1e-18) ? 0.0 : ((pos.x - v1.x) * ex + (pos.y - v1.y) * ey) / l2;
  f = std::max(0.0, std::min(1.0, f));
  const MyVector p(v1.x + ex * f, v1.y + ey * f);
  dist = std::hypot(p.x - pos.x, p.y - pos.y);
  return f;
}

// ─────────────────────────────────────────────
// 교점 / 가장 가까운 점
// ─────────────────────────────────────────────
std::vector<MyVector> MyPolyline::intersect(const MyEntity *other) const {
  std::vector<MyVector> allIntersections;
  if (vertices.size() < 2)
    return allIntersections;

  // 폴리라인을 구간별로 나누어 교점 계산 (직선 = 선분, bulge = 호)
  const size_t count = segmentCount();
  for (size_t i = 0; i < count; ++i) {
    const MyVector &v1 = vertices[i];
    const MyVector &v2 = vertices[(i + 1) % vertices.size()];

    std::vector<MyVector> pts;
    MyVector c;
    double r = 0.0, a0 = 0.0, sw = 0.0;
    if (bulgeArc(v1, v2, segmentBulge(i), c, r, a0, sw)) {
      // MyArc 는 도(degree) 단위·반시계 양수 → 시계 방향 호는 끝점에서 시작하는 반시계 호로 바꾼다
      double startDeg = (sw > 0.0) ? a0 * 180.0 / kPi : (a0 + sw) * 180.0 / kPi;
      startDeg = std::fmod(startDeg, 360.0);
      if (startDeg < 0.0) startDeg += 360.0;
      MyArc arc(c, r, startDeg, std::fabs(sw) * 180.0 / kPi);
      pts = arc.intersect(other);
    } else {
      MyLine segment(v1, v2);
      pts = segment.intersect(other);
    }
    allIntersections.insert(allIntersections.end(), pts.begin(), pts.end());
  }
  return allIntersections;
}

MyVector MyPolyline::getNearestPoint(const MyVector &pos) const {
  if (vertices.empty())
    return pos;
  if (vertices.size() == 1)
    return vertices[0];

  MyVector nearest = vertices[0];
  double minDist = -1.0;
  const size_t count = segmentCount();
  for (size_t i = 0; i < count; ++i) {
    double dist = 0.0;
    const double f = segmentProject(i, pos, dist);
    if (minDist < 0.0 || dist < minDist) {
      minDist = dist;
      nearest = segmentPoint(i, f);
    }
  }
  return nearest;
}
