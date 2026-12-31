#include "coilspringpreview.h"
#include "gearpreview.h"

#include <QPainter>
#include <QPen>
#include <QPolygonF>
#include <QTransform>
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace {

const double kMargin = 14.0;
const QColor kDimColor(30, 110, 50);

void drawArrow(QPainter &p, const QPointF &tip, const QPointF &dir)
{
    const QPointF n(-dir.y(), dir.x());
    QPolygonF a;
    a << tip << tip - dir * 8.0 + n * 2.5 << tip - dir * 8.0 - n * 2.5;
    p.setBrush(kDimColor);
    p.drawPolygon(a);
}

} // namespace

CoilSpringPreview::CoilSpringPreview(QWidget *parent) : QWidget(parent)
{
    setMinimumSize(560, 460);
    setAutoFillBackground(true);
    QPalette pal = palette();
    pal.setColor(QPalette::Window, Qt::white);
    setPalette(pal);
}

void CoilSpringPreview::setData(const spring::Spec &s, double unit)
{
    m_spec = s;
    m_unit = unit > 0.0 ? unit : 1.0;
    update();
}

void CoilSpringPreview::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const spring::Result r = spring::calculate(m_spec);
    if (!r.ok) {
        p.setPen(Qt::black);
        p.drawText(rect(), Qt::AlignCenter, tr("이 값으로는 그릴 수 없습니다"));
        return;
    }
    const QRectF box = spring::bounds(m_spec, r, m_unit);
    const double sc = std::min((width() - 2.0 * kMargin) / box.width(), (height() - 2.0 * kMargin) / box.height());
    p.save();
    p.translate(rect().center());
    p.scale(sc, -sc);
    p.translate(-box.center());
    const QTransform toScreen = p.transform();
    GearPainterSink sink(p);
    spring::draft(sink, m_spec, r, m_unit);
    spring::draftTable(sink, m_spec, r, m_unit);
    p.restore();

    // 화면 크기로 그리는 표시. devicePixelRatio 를 뺀 위젯 좌표로 바꾼다
    const QTransform toWidget = toScreen * p.transform().inverted();
    const QList<MyDimension> dims = spring::dimensions(m_spec, r, QPointF(0.0, 0.0), m_unit);
    for (int i = 0; i < dims.size(); ++i)
        drawDimension(p, toWidget, dims.at(i));

    const QPointF pick = toWidget.map(QPointF(0.0, 0.0));
    p.setPen(QPen(QColor(220, 60, 40), 2.0));
    p.drawLine(pick - QPointF(7, 7), pick + QPointF(7, 7));
    p.drawLine(pick - QPointF(7, -7), pick + QPointF(7, -7));
}

// 치수 어림 그림. 도면에는 진짜 치수 객체로 놓인다
void CoilSpringPreview::drawDimension(QPainter &p, const QTransform &toWidget, const MyDimension &d) const
{
    p.setPen(QPen(kDimColor, 1.0));
    const QPointF a = toWidget.map(d.start.toPointF()), b = toWidget.map(d.end.toPointF());
    const QPointF at = toWidget.map(d.dimLine.toPointF());
    if (d.dimensionType == DimensionType::Diametric) {
        // 선 지름은 지시선으로 보여 준다
        const QPointF v = at - a;
        const double l = std::hypot(v.x(), v.y()), radius = std::hypot(b.x() - a.x(), b.y() - a.y());
        const QPointF u = v / std::max(l, 1e-9), edge = a + u * radius;
        p.drawLine(edge, at);
        drawArrow(p, edge, -u);
        p.drawText(at + QPointF(3.0, -3.0), QChar(0x00D8) + QString::number(2.0 * (d.end - d.start).magnitude(), 'g', 6));
        return;
    }
    const bool vertical = std::fabs(d.fixedAngle - 90.0) < 1e-6;
    const QPointF p1 = vertical ? QPointF(at.x(), a.y()) : QPointF(a.x(), at.y());
    const QPointF p2 = vertical ? QPointF(at.x(), b.y()) : QPointF(b.x(), at.y());
    p.drawLine(a, p1);
    p.drawLine(b, p2);
    p.drawLine(p1, p2);
    const QPointF v = p2 - p1;
    const QPointF u = v / std::max(std::hypot(v.x(), v.y()), 1e-9);
    drawArrow(p, p1, -u);
    drawArrow(p, p2, u);
    const MyVector m = d.end - d.start;
    const QString text = d.prefix + QString::number(vertical ? std::fabs(m.y) : std::fabs(m.x), 'g', 6) + d.suffix;
    p.save();
    p.translate((p1 + p2) / 2.0);
    if (vertical)
        p.rotate(-90.0);
    p.drawText(QRectF(-80.0, -20.0, 160.0, 17.0), Qt::AlignCenter, text);
    p.restore();
}
