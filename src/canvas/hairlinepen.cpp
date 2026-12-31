#include "hairlinepen.h"

#include <QPainter>
#include <QVarLengthArray>

namespace {

// 이 길이(화면 px)보다 짧은 조각은 맞추지 않는다. 짧은 선분을 이어 만든 곡선의 꼭대기가
// 수평으로 판정되어 혼자 옮겨지면 곡선이 꺾여 보이기 때문이다.
constexpr qreal kMinAxisLength = 4.0;

// 양 끝의 어긋남이 이보다 작으면(화면 px) 수평·수직으로 본다. 눈에 보이지 않는 오차만 받아 준다.
constexpr qreal kAxisTolerance = 0.02;

// 픽셀 경계에 정확히 걸린 좌표가 계산 오차 때문에 이쪽저쪽으로 갈리지 않게 하는 여유값
constexpr qreal kEdgeBias = 1e-3;

enum class Axis { None, Horizontal, Vertical };

Axis axisOf(const QPointF &a, const QPointF &b) {
  const qreal dx = std::abs(b.x() - a.x());
  const qreal dy = std::abs(b.y() - a.y());
  if (dy < kAxisTolerance && dx >= kMinAxisLength)
    return Axis::Horizontal;
  if (dx < kAxisTolerance && dy >= kMinAxisLength)
    return Axis::Vertical;
  return Axis::None;
}

// 한 번 그리는 동안 쓰는 변환과 굵기 묶음
struct PixelGrid {
  QTransform toDevice; // 그리는 좌표 → 실제 픽셀
  QTransform toLocal;  // 실제 픽셀 → 그리는 좌표
  qreal deviceScale = 1.0;
  int lineWidth = 1;   // 수평·수직선 굵기(실제 픽셀). 고배율 화면에서는 2 이상이 된다.

  // 선 굵기가 홀수면 픽셀 한가운데, 짝수면 픽셀 경계에 놓아야 번지지 않는다.
  qreal snap(qreal v) const {
    if (lineWidth % 2 != 0)
      return std::floor(v + kEdgeBias) + 0.5;
    return std::floor(v + 0.5 + kEdgeBias);
  }
  QPointF snap(const QPointF &p) const { return QPointF(snap(p.x()), snap(p.y())); }
};

// 가는 선 펜이고 맞출 수 있는 상태면 grid 를 채우고 true
bool prepareGrid(const QPainter *painter, PixelGrid &grid) {
  const QPen &pen = painter->pen();
  if (pen.style() == Qt::NoPen || pen.isCosmetic())
    return false;
  if (!painter->testRenderHint(QPainter::Antialiasing))
    return false; // 계단식으로 그릴 때는 이미 한 줄에 놓인다

  const qreal scale = HairlinePen::scaleOf(painter->transform());
  if (std::abs(pen.widthF() * scale - HairlinePen::kScreenWidth) > 1e-6)
    return false; // apply() 로 만든 펜이 아니다(선가중치 표시·인쇄)

  grid.toDevice = painter->deviceTransform();
  if (grid.toDevice.type() == QTransform::TxProject)
    return false;
  bool ok = false;
  grid.toLocal = grid.toDevice.inverted(&ok);
  grid.deviceScale = HairlinePen::scaleOf(grid.toDevice);
  if (!ok || grid.deviceScale <= 0.0)
    return false;
  grid.lineWidth = qMax(1, qRound(grid.deviceScale / scale));
  return true;
}

// 수평·수직선용 펜: 정확히 lineWidth 픽셀. 점선 간격은 원래 길이를 지킨다(간격의 단위가 펜 굵기라서).
QPen axisPen(const QPen &pen, const PixelGrid &grid) {
  QPen result = pen;
  const qreal width = grid.lineWidth / grid.deviceScale;
  if (pen.style() == Qt::SolidLine) {
    result.setCapStyle(Qt::SquareCap); // 끝 픽셀까지 꽉 차야 모서리가 맞물린다
    result.setJoinStyle(Qt::MiterJoin);
  } else {
    const qreal ratio = pen.widthF() / width;
    QList<qreal> pattern = pen.dashPattern();
    for (int i = 0; i < pattern.size(); ++i)
      pattern[i] *= ratio;
    const qreal offset = pen.dashOffset() * ratio;
    result.setDashPattern(pattern);
    result.setDashOffset(offset);
  }
  result.setWidthF(width);
  return result;
}

// 꼭짓점 하나의 맞춤 상태(실제 픽셀 좌표)
struct Vertex {
  QPointF original;
  QPointF moved;
  bool fixedX = false;
  bool fixedY = false;
  bool touched() const { return fixedX || fixedY; }
};

} // namespace

namespace HairlinePen {

void drawLine(QPainter *painter, const QPointF &a, const QPointF &b) {
  PixelGrid grid;
  if (!prepareGrid(painter, grid)) {
    painter->drawLine(a, b);
    return;
  }

  QPointF da = grid.toDevice.map(a);
  QPointF db = grid.toDevice.map(b);
  const Axis axis = axisOf(da, db);
  if (axis == Axis::None) {
    painter->drawLine(a, b);
    return;
  }

  da = grid.snap(da);
  db = grid.snap(db);
  if (axis == Axis::Horizontal)
    db.setY(da.y());
  else
    db.setX(da.x());

  const QPen original = painter->pen();
  painter->setPen(axisPen(original, grid));
  painter->drawLine(grid.toLocal.map(da), grid.toLocal.map(db));
  painter->setPen(original);
}

void drawPolyline(QPainter *painter, const QPolygonF &points) {
  PixelGrid grid;
  if (points.size() < 2 || !prepareGrid(painter, grid)) {
    painter->drawPolyline(points); // 선가중치 표시·인쇄는 원래 함수 그대로
    return;
  }
  const QBrush brush = painter->brush();
  painter->setBrush(Qt::NoBrush); // 열린 선은 속을 채우지 않는다
  QPainterPath path;
  path.addPolygon(points);
  drawPath(painter, path);
  painter->setBrush(brush);
}

void drawRect(QPainter *painter, const QRectF &rect) {
  PixelGrid grid;
  if (!prepareGrid(painter, grid)) {
    painter->drawRect(rect); // 선가중치 표시·인쇄는 원래 함수 그대로
    return;
  }
  QPainterPath path;
  path.addRect(rect);
  drawPath(painter, path);
}

void drawPath(QPainter *painter, const QPainterPath &path) {
  PixelGrid grid;
  const int count = path.elementCount();
  if (count < 2 || !prepareGrid(painter, grid)) {
    painter->drawPath(path);
    return;
  }

  // 1) 꼭짓점을 실제 픽셀 좌표로 바꾸고, 수평·수직 조각이 닿는 꼭짓점의 자리를 정한다.
  //    이웃 조각이 같은 꼭짓점을 쓰므로 모서리는 벌어지지 않는다.
  QVarLengthArray<Vertex, 64> v(count);
  for (int i = 0; i < count; ++i) {
    const QPainterPath::Element e = path.elementAt(i);
    v[i].original = v[i].moved = grid.toDevice.map(QPointF(e.x, e.y));
  }

  int axisCount = 0;  // 수평·수직 조각 수
  int otherCount = 0; // 사선·곡선 조각 수
  for (int i = 1; i < count; ++i) {
    const QPainterPath::Element e = path.elementAt(i);
    if (e.isCurveTo()) {
      ++otherCount;
      continue;
    }
    if (!e.isLineTo())
      continue;
    const Axis axis = axisOf(v[i - 1].original, v[i].original);
    if (axis == Axis::None) {
      ++otherCount;
      continue;
    }
    ++axisCount;
    if (axis == Axis::Horizontal) {
      if (!v[i - 1].fixedY)
        v[i - 1].moved.setY(grid.snap(v[i - 1].original.y()));
      v[i].moved.setY(v[i - 1].moved.y());
      v[i - 1].fixedY = v[i].fixedY = true;
    } else {
      if (!v[i - 1].fixedX)
        v[i - 1].moved.setX(grid.snap(v[i - 1].original.x()));
      v[i].moved.setX(v[i - 1].moved.x());
      v[i - 1].fixedX = v[i].fixedX = true;
    }
  }
  if (axisCount == 0) {
    painter->drawPath(path);
    return;
  }

  // 한쪽만 정해진 꼭짓점은 나머지도 픽셀에 맞춘다(선 끝이 반 픽셀 튀어나오지 않게).
  for (int i = 0; i < count; ++i) {
    if (!v[i].touched())
      continue;
    if (!v[i].fixedX)
      v[i].moved.setX(grid.snap(v[i].original.x()));
    if (!v[i].fixedY)
      v[i].moved.setY(grid.snap(v[i].original.y()));
  }

  // 닫힌 도형은 처음 점과 끝 점이 같은 자리다. 한쪽만 옮겨졌으면 다른 쪽도 따라간다.
  int first = 0;
  for (int i = 1; i <= count; ++i) {
    if (i < count && !path.elementAt(i).isMoveTo())
      continue;
    const int last = i - 1;
    if (last > first && v[first].touched() != v[last].touched()) {
      const QPointF gap = v[first].original - v[last].original;
      if (std::abs(gap.x()) < kAxisTolerance && std::abs(gap.y()) < kAxisTolerance) {
        if (v[first].touched())
          v[last].moved = v[first].moved;
        else
          v[first].moved = v[last].moved;
      }
    }
    first = i;
  }

  // 2) 옮긴 자리로 길을 다시 만든다. 곡선의 조절점은 붙어 있는 끝점과 같은 만큼 옮긴다.
  QPainterPath whole;  // 전체(속 채우기·점선용)
  QPainterPath axisPart; // 수평·수직 조각만
  QPainterPath otherPart; // 나머지
  const bool solid = painter->pen().style() == Qt::SolidLine;
  const bool split = solid && otherCount > 0; // 굵기가 달라 따로 그려야 하는 경우
  bool otherOpen = false; // otherPart 의 끝이 지금 자리에 이어져 있는가
  whole.setFillRule(path.fillRule());

  for (int i = 0; i < count; ++i) {
    const QPainterPath::Element e = path.elementAt(i);
    const QPointF to = grid.toLocal.map(v[i].moved);
    if (e.isMoveTo()) {
      whole.moveTo(to);
      otherOpen = false;
      continue;
    }
    if (i == 0)
      continue;
    const QPointF from = grid.toLocal.map(v[i - 1].moved);
    if (e.isLineTo()) {
      whole.lineTo(to);
      if (!split)
        continue;
      if (axisOf(v[i - 1].original, v[i].original) != Axis::None) {
        axisPart.moveTo(from);
        axisPart.lineTo(to);
        otherOpen = false;
      } else {
        if (!otherOpen)
          otherPart.moveTo(from);
        otherPart.lineTo(to);
        otherOpen = true;
      }
      continue;
    }
    if (e.isCurveTo() && i + 2 < count) {
      // 곡선은 조절점1, 조절점2, 끝점 세 칸을 쓴다
      const QPointF c1 = v[i].original + (v[i - 1].moved - v[i - 1].original);
      const QPointF c2 = v[i + 1].original + (v[i + 2].moved - v[i + 2].original);
      const QPointF p1 = grid.toLocal.map(c1);
      const QPointF p2 = grid.toLocal.map(c2);
      const QPointF end = grid.toLocal.map(v[i + 2].moved);
      whole.cubicTo(p1, p2, end);
      if (split) {
        if (!otherOpen)
          otherPart.moveTo(from);
        otherPart.cubicTo(p1, p2, end);
        otherOpen = true;
      }
      i += 2;
    }
  }

  // 3) 그린다.
  const QPen original = painter->pen();
  if (!split) {
    // 전부 수평·수직이면 1px 펜으로, 사선이 섞인 점선은 간격이 이어지도록 원래 펜으로 한 번에 그린다.
    if (otherCount == 0)
      painter->setPen(axisPen(original, grid));
    painter->drawPath(whole);
    painter->setPen(original);
    return;
  }

  if (painter->brush().style() != Qt::NoBrush)
    painter->fillPath(whole, painter->brush());
  const QBrush brush = painter->brush();
  painter->setBrush(Qt::NoBrush);
  painter->drawPath(otherPart);
  painter->setPen(axisPen(original, grid));
  painter->drawPath(axisPart);
  painter->setPen(original);
  painter->setBrush(brush);
}

} // namespace HairlinePen
