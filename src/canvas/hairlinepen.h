#ifndef HAIRLINEPEN_H
#define HAIRLINEPEN_H

#include <QPen>
#include <QPainterPath>
#include <QPointF>
#include <QPolygonF>
#include <QRectF>
#include <QTransform>
#include <cmath>

class QPainter;

// 선가중치 표시를 끈 상태에서 쓰는 "화면 1px 가는 선" 펜 설정.
// 코스메틱 펜은 래스터 엔진 전용 라이너를 타서 방향에 따라 AA 가 고르지 않고,
// 정확히 1px 이면 45° 부근 사선의 최고 밝기가 픽셀 위치에 따라 크게 출렁인다
// (측정 117~230). 화면 1.1px(168~220)의 일반 펜으로 그려 고르게 보이게 한다.
//
// [수평·수직 맞춤] 수평선·수직선은 1.1px 그대로 그리면 픽셀 두 줄에 번져 흐리고 두껍게 보인다.
// 아래 draw… 함수는 수평·수직인 부분만 화면 픽셀 한 줄에 맞춰 정확히 1px 로 그린다(사선·곡선은 1.1px).
//  - 그리는 자리만 최대 반 픽셀 옮긴다. 도면 좌표·스냅·치수·저장 값은 바뀌지 않는다.
//  - 펜이 apply() 로 만든 가는 선일 때만 맞춘다. 선가중치를 켠 화면과 인쇄(선가중치를 켜고 그린다)는
//    보통의 QPainter 함수와 똑같이 그린다.
namespace HairlinePen {
constexpr qreal kScreenWidth = 1.1;

inline qreal scaleOf(const QTransform &t) {
  return std::hypot(t.m11(), t.m12());
}

inline void apply(QPen &pen, const QTransform &painterTransform) {
  const qreal scale = scaleOf(painterTransform);
  if (scale > 0.0) {
    pen.setCosmetic(false);
    pen.setWidthF(kScreenWidth / scale);
  } else {
    pen.setCosmetic(true);
    pen.setWidthF(1.0);
  }
}

// 선택 강조(글로우, 코스메틱 펜)의 화면 픽셀 폭 = 선의 화면상 굵기 + 4px.
// 일반 펜은 폭이 장면 단위라 그대로 더하면 축소 시 글로우가 두꺼워지므로 배율을 곱해 px 로 환산한다.
inline qreal glowWidth(const QPen &pen, const QTransform &painterTransform) {
  const qreal scale = scaleOf(painterTransform);
  const qreal px = pen.isCosmetic() ? pen.widthF() : pen.widthF() * scale;
  return px + 4.0;
}

// painter 의 현재 펜으로 그린다. 가는 선 펜이면 수평·수직인 부분을 화면 픽셀에 맞춘다.
void drawLine(QPainter *painter, const QPointF &a, const QPointF &b);
void drawPolyline(QPainter *painter, const QPolygonF &points);
void drawRect(QPainter *painter, const QRectF &rect);   // 브러시로 속도 채운다
void drawPath(QPainter *painter, const QPainterPath &path); // 브러시로 속도 채운다
} // namespace HairlinePen

#endif // HAIRLINEPEN_H
