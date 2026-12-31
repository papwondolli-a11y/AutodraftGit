#include "geardrawsink.h"
#include "arcitem.h"
#include "boltgeometry.h"
#include "circleitem.h"
#include "lineitem.h"
#include "mytext.h"
#include "myvector.h"
#include "polylineitem.h"
#include "textitem.h"
#include "hatchitem.h"

#include <QFont>
#include <QFontMetricsF>
#include <QTransform>

#include <QtMath>
#include <vector>

using namespace gear;

const int kGearHatchDataKey = 20261217;

namespace {
const char *kGearFont = "Malgun Gothic";
}

// ───────────────────────── GearItemSink ─────────────────────────
GearItemSink::GearItemSink(const QPointF &origin, double angleDeg)
    : m_origin(origin), m_angleDeg(angleDeg),
      m_cos(qCos(qDegreesToRadians(angleDeg))), m_sin(qSin(qDegreesToRadians(angleDeg)))
{}

QPointF GearItemSink::map(const QPointF &p) const
{
    return m_origin + QPointF(p.x() * m_cos - p.y() * m_sin, p.x() * m_sin + p.y() * m_cos);
}

void GearItemSink::tag(QGraphicsItem *item, LineKind k) const
{
    item->setData(kBoltCenterlineLayerDataKey, k == LineKind::Center);
    item->setData(kBoltThreadDiaLayerDataKey, k == LineKind::Thin);
    item->setData(kBoltPhantomLayerDataKey, k == LineKind::Phantom);
}

void GearItemSink::line(const QPointF &a, const QPointF &b, LineKind k)
{
    LineItem *li = new LineItem(MyVector(map(a)), MyVector(map(b)));
    tag(li, k);
    m_items.append(li);
}

void GearItemSink::circle(const QPointF &c, double r, LineKind k)
{
    CircleItem *ci = new CircleItem(MyVector(map(c)), r);
    tag(ci, k);
    m_items.append(ci);
}

void GearItemSink::arc(const QPointF &c, double r, double startDeg, double spanDeg, LineKind k)
{
    // MyArc 는 시작각 0~360, 벌림각 반시계(+) → 시계 방향이면 끝을 시작으로 바꾼다
    double s = (spanDeg >= 0.0 ? startDeg : startDeg + spanDeg) + m_angleDeg;
    s = std::fmod(std::fmod(s, 360.0) + 360.0, 360.0);
    ArcItem *ai = new ArcItem(MyArc(MyVector(map(c)), r, s, std::fabs(spanDeg)));
    tag(ai, k);
    m_items.append(ai);
}

void GearItemSink::polyline(const QPolygonF &pts, bool closed, LineKind k)
{
    std::vector<MyVector> v;
    v.reserve(pts.size());
    for (int i = 0; i < pts.size(); ++i) v.push_back(MyVector(map(pts[i])));
    PolylineItem *pi = new PolylineItem(v, closed);
    tag(pi, k);
    m_items.append(pi);
}

void GearItemSink::text(const QPointF &pos, const QString &s, double height)
{
    // 글자는 회전 없이 가로로 쓴다 (기준점만 회전)
    MyText td(MyVector(map(pos)), s, QString::fromUtf8(kGearFont), height, 0.0);
    TextItem *ti = new TextItem(td);
    tag(ti, LineKind::Outline);
    m_items.append(ti);
}

void GearItemSink::textCentered(const QPointF &center, const QString &s, double height)
{
    // 칸 가운데: 글꼴 폭·높이로 기준선 왼쪽 점을 구한다 (DatumItem 과 같은 방식)
    QFont f(QString::fromUtf8(kGearFont));
    f.setPointSizeF(height);
    QFontMetricsF fm(f);
    const QPointF c = map(center);
    const QPointF pos(c.x() - fm.horizontalAdvance(s) / 2.0, c.y() - (fm.ascent() - fm.descent()) / 2.0);
    MyText td(MyVector(pos), s, QString::fromUtf8(kGearFont), height, 0.0);
    TextItem *ti = new TextItem(td);
    tag(ti, LineKind::Outline);
    m_items.append(ti);
}

void GearItemSink::hatch(const QPainterPath &path)
{
    QTransform t;
    t.translate(m_origin.x(), m_origin.y());
    t.rotate(m_angleDeg);
    HatchItem *hi = new HatchItem(t.map(path), m_hatchPattern, m_hatchScale, 0.0);
    tag(hi, LineKind::Outline);
    hi->setData(kGearHatchDataKey, m_hatchTag);
    m_items.append(hi);
}

QList<QGraphicsItem *> GearItemSink::takeItems()
{
    QList<QGraphicsItem *> out = m_items;
    m_items.clear();
    return out;
}

// ───────────────────────── GearPathSink ─────────────────────────
GearPathSink::GearPathSink(const QPointF &origin, double angleDeg)
    : m_origin(origin), m_cos(qCos(qDegreesToRadians(angleDeg))), m_sin(qSin(qDegreesToRadians(angleDeg)))
{}

QPointF GearPathSink::map(const QPointF &p) const
{
    return m_origin + QPointF(p.x() * m_cos - p.y() * m_sin, p.x() * m_sin + p.y() * m_cos);
}

void GearPathSink::line(const QPointF &a, const QPointF &b, LineKind)
{
    m_path.moveTo(map(a));
    m_path.lineTo(map(b));
}

void GearPathSink::circle(const QPointF &c, double r, LineKind)
{
    m_path.addEllipse(map(c), r, r);
}

void GearPathSink::polyline(const QPolygonF &pts, bool closed, LineKind)
{
    if (pts.isEmpty()) return;
    m_path.moveTo(map(pts[0]));
    for (int i = 1; i < pts.size(); ++i) m_path.lineTo(map(pts[i]));
    if (closed) m_path.closeSubpath();
}

void GearPathSink::text(const QPointF &pos, const QString &s, double height)
{
    // 미리보기에서는 글자 자리만 밑줄로 표시
    const QPointF p = map(pos);
    m_path.moveTo(p);
    m_path.lineTo(p + QPointF(height * 0.9 * s.size(), 0.0));
}
