#include "offsetbothgeometry.h"

#include "myarc.h"
#include "mycircle.h"
#include "myline.h"
#include "mypolyline.h"

#include <QRectF>
#include <cmath>

namespace {
// 길이·반지름이 이 값 이하이면 형상이 없어진 것으로 본다
const double kMinSize = 0.001;
// 이 값보다 작은 bulge 는 직선 구간으로 본다
const double kMinBulge = 1e-9;
// 직선-호 연결이 접선인지 판정하는 허용값 (두 법선의 내적, 약 0.8도)
const double kTangentDot = 0.9999;
// 두 법선이 거의 반대(180도 되돌아감)인지 판정하는 값
const double kReverseDot = -0.9999;
// 미리보기에서 호 구간 하나를 나누는 개수
const int kArcSteps = 32;

// 방향 벡터 dir 을 각도 rad 만큼 반시계로 회전
MyVector rotated(const MyVector &dir, double rad) {
  const double c = std::cos(rad), s = std::sin(rad);
  return MyVector(dir.x * c - dir.y * s, dir.x * s + dir.y * c);
}

// 진행 방향의 왼쪽 단위 법선
MyVector leftNormal(const MyVector &dir) { return MyVector(-dir.y, dir.x); }

// 2차원 내적
double dot(const MyVector &a, const MyVector &b) {
  return a.x * b.x + a.y * b.y;
}
} // namespace

OffsetBothGeometry::Result
OffsetBothGeometry::offset(const MyEntity *entity, double signedDist,
                           Shape &out) {
  out = Shape();
  if (!entity)
    return Unsupported;

  out.type = entity->type();

  // ── 선 : 왼쪽 법선 방향으로 평행 이동 ──
  if (entity->type() == EntityType::Line) {
    const MyLine *line = static_cast<const MyLine *>(entity);
    const MyVector start(line->start.x, line->start.y);
    const MyVector end(line->end.x, line->end.y);
    const MyVector delta = end - start;
    const double length = std::hypot(delta.x, delta.y);
    if (length < kMinSize)
      return Unsupported; // 길이가 없는 선은 방향을 알 수 없음

    const MyVector shift = leftNormal(delta / length) * signedDist;
    out.vertices.push_back(start + shift);
    out.vertices.push_back(end + shift);
    return Ok;
  }

  // ── 원 : 중심은 그대로, 반지름만 증감 ──
  if (entity->type() == EntityType::Circle) {
    const MyCircle *circle = static_cast<const MyCircle *>(entity);
    out.center = circle->center;
    out.radius = circle->radius + signedDist;
    return (out.radius > kMinSize) ? Ok : TooLarge;
  }

  // ── 호 : 중심·각도는 그대로, 반지름만 증감 ──
  if (entity->type() == EntityType::Arc) {
    const MyArc *arc = static_cast<const MyArc *>(entity);
    out.center = arc->center;
    out.radius = arc->radius + signedDist;
    out.startAngle = arc->startAngle;
    out.spanAngle = arc->spanAngle;
    return (out.radius > kMinSize) ? Ok : TooLarge;
  }

  // ── 폴리라인 ──
  if (entity->type() == EntityType::Polyline) {
    const MyPolyline *poly = static_cast<const MyPolyline *>(entity);
    return offsetPolyline(poly->vertices, poly->bulges, poly->isClosed,
                          signedDist, out);
  }

  return Unsupported;
}

OffsetBothGeometry::Result OffsetBothGeometry::offsetPolyline(
    const std::vector<MyVector> &srcVertices,
    const std::vector<double> &srcBulges, bool closed, double signedDist,
    Shape &out) {
  // 1) 겹친 꼭짓점 제거 (길이 0 구간은 방향이 없어 법선을 구할 수 없음)
  std::vector<MyVector> pts;
  std::vector<double> bulges; // bulges[i] = pts[i] → 다음 점 구간의 곡률
  for (size_t i = 0; i < srcVertices.size(); ++i) {
    const MyVector p(srcVertices[i].x, srcVertices[i].y);
    const double b = (i < srcBulges.size()) ? srcBulges[i] : 0.0;
    if (!pts.empty() && p.distanceTo(pts.back()) < kMinSize) {
      bulges.back() = b; // 같은 자리이면 뒤 점의 곡률이 실제 구간의 값
      continue;
    }
    pts.push_back(p);
    bulges.push_back(b);
  }
  // 닫힌 폴리라인의 끝점이 첫 점과 겹치면 끝점을 뺀다
  if (closed && pts.size() > 2 && pts.front().distanceTo(pts.back()) < kMinSize) {
    pts.pop_back();
    bulges.pop_back();
  }

  const size_t count = pts.size();
  if (count < 2)
    return Unsupported;
  const size_t segCount = closed ? count : count - 1;

  // 2) 구간마다 시작·끝에서의 왼쪽 법선을 구한다
  std::vector<MyVector> startNormal(segCount), endNormal(segCount);
  std::vector<bool> isArc(segCount);
  for (size_t i = 0; i < segCount; ++i) {
    const MyVector &p1 = pts[i];
    const MyVector &p2 = pts[(i + 1) % count];
    const MyVector dir = (p2 - p1) / p1.distanceTo(p2); // 현의 방향
    isArc[i] = std::fabs(bulges[i]) > kMinBulge;
    // 호 구간의 접선은 현에서 ±(사잇각/2) 만큼 돌아가 있다 (사잇각 = 4·atan(b))
    const double half = isArc[i] ? 2.0 * std::atan(bulges[i]) : 0.0;
    startNormal[i] = leftNormal(rotated(dir, -half));
    endNormal[i] = leftNormal(rotated(dir, half));
  }

  // 3) 꼭짓점을 옵셋한다
  std::vector<MyVector> moved(count);
  for (size_t i = 0; i < count; ++i) {
    const bool hasPrev = closed || i > 0;
    const bool hasNext = closed || i + 1 < count;

    if (!hasPrev || !hasNext) {
      // 열린 폴리라인의 양 끝 : 자기 구간의 법선으로 그대로 이동
      const MyVector n = hasNext ? startNormal[i] : endNormal[i - 1];
      moved[i] = pts[i] + n * signedDist;
      continue;
    }

    const size_t prev = (i + segCount - 1) % segCount; // 앞 구간 번호
    const MyVector n1 = endNormal[prev];
    const MyVector n2 = startNormal[i];
    const double d = dot(n1, n2);

    // 호가 접선으로 이어지지 않으면 교점 위치가 달라져 같은 곡률을 쓸 수 없다
    if ((isArc[prev] || isArc[i]) && d < kTangentDot)
      return BadCorner;
    // 왔던 길로 되돌아가는 꺾임은 모서리 교점이 무한대가 된다
    if (d < kReverseDot)
      return BadCorner;

    // 두 옵셋선의 교점 = 꼭짓점 + (n1 + n2) / (1 + n1·n2) × 거리
    moved[i] = pts[i] + (n1 + n2) * (signedDist / (1.0 + d));
  }

  // 4) 옵셋 뒤에도 각 구간이 남아 있는지 확인 (방향이 뒤집히면 거리가 너무 큰 것)
  for (size_t i = 0; i < segCount; ++i) {
    const MyVector oldDir = pts[(i + 1) % count] - pts[i];
    const MyVector newDir = moved[(i + 1) % count] - moved[i];
    if (std::hypot(newDir.x, newDir.y) < kMinSize || dot(oldDir, newDir) <= 0.0)
      return TooLarge;
  }

  // 5) 결과 저장. 접선 호는 중심·사잇각이 그대로이므로 곡률(bulge)도 그대로다
  bool anyArc = false;
  for (size_t i = 0; i < segCount; ++i)
    anyArc = anyArc || isArc[i];
  out.vertices = moved;
  out.closed = closed;
  if (anyArc)
    out.bulges = bulges;
  return Ok;
}

QPainterPath OffsetBothGeometry::toPath(const Shape &shape) {
  QPainterPath path;

  if (shape.type == EntityType::Circle) {
    path.addEllipse(shape.center.toPointF(), shape.radius, shape.radius);
  } else if (shape.type == EntityType::Arc) {
    // Qt 는 Y 아래쪽 기준이므로 각도 부호를 반대로 준다 (ArcItem 과 동일)
    const QRectF rect(shape.center.x - shape.radius,
                      shape.center.y - shape.radius, shape.radius * 2.0,
                      shape.radius * 2.0);
    path.arcMoveTo(rect, -shape.startAngle);
    path.arcTo(rect, -shape.startAngle, -shape.spanAngle);
  } else if (shape.vertices.size() >= 2) {
    // 선·폴리라인 : 호 구간은 짧은 직선으로 나누어 표시
    MyPolyline poly(shape.vertices, shape.closed);
    poly.bulges = shape.bulges;
    path.moveTo(shape.vertices.front().toPointF());
    for (size_t i = 0; i < poly.segmentCount(); ++i) {
      const int steps =
          (std::fabs(poly.segmentBulge(i)) > kMinBulge) ? kArcSteps : 1;
      for (int k = 1; k <= steps; ++k)
        path.lineTo(poly.segmentPoint(i, double(k) / steps).toPointF());
    }
  }
  return path;
}
