#include "retainingringpreview.h"
#include "gearpreview.h"

#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <algorithm>
#include <cmath>

using namespace retring;

namespace {

const double kTitleH = 22.0;      // 그림 이름 자리 (화면 픽셀)

QPen greyPen()
{
    QPen pen(QColor(150, 150, 150));
    pen.setCosmetic(true);
    pen.setWidthF(1.2);
    return pen;
}

// cell 가운데에 로컬 범위 box 가 꽉 차게 좌표계를 맞춘다 (Y 위쪽 +)
void fitTo(QPainter &p, const QRectF &cell, const QRectF &box)
{
    const double sc = std::min(cell.width() / box.width(), cell.height() / box.height());
    p.translate(cell.center());
    p.scale(sc, -sc);
    p.translate(-box.center().x(), -box.center().y());
}

} // namespace

RetainingRingPreview::RetainingRingPreview(QWidget *parent) : QWidget(parent)
{
    setMinimumSize(560, 460);
    setAutoFillBackground(true);
    QPalette pal = palette();
    pal.setColor(QPalette::Window, Qt::white);
    setPalette(pal);
}

void RetainingRingPreview::setData(const RetainingRingSize &s, int dir, const QPointF &pick, bool section, bool side,
                                   bool part)
{
    m_size = s;
    m_dir = dir;
    m_pick = pick;
    m_section = section;
    m_side = side;
    m_part = part;
    update();
}

void RetainingRingPreview::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    if (!m_size.isValid()) {
        p.setPen(Qt::black);
        p.drawText(rect(), Qt::AlignCenter, tr("그릴 것이 없습니다"));
        return;
    }
    const double w = width() / 2.0, h = height() / 2.0;
    if (m_section)
        paintSectionView(p, QRectF(0, 0, w, h), false);
    if (m_side)
        paintSideView(p, QRectF(w, 0, w, h));
    paintSectionView(p, QRectF(0, h, w, h), true);
    if (m_part)
        paintPartView(p, QRectF(w, h, w, h));
}

void RetainingRingPreview::drawTitle(QPainter &p, const QRectF &cell, const QString &text) const
{
    p.setPen(QColor(60, 60, 60));
    p.drawText(QRectF(cell.left(), cell.bottom() - kTitleH, cell.width(), kTitleH), Qt::AlignCenter, text);
}

void RetainingRingPreview::drawContext(QPainter &p) const
{
    const RetainingRingSize &s = m_size;
    const double rd = s.d / 2.0, rg = s.d2 / 2.0, h = heldPartHeight(s);
    const double xi = m_dir * (s.t - s.m), xo = m_dir * s.t, xe = m_dir * sectionEndX(s);
    const double far = -m_dir * std::max(0.55 * s.d, 4.0 * s.m), pw = -m_dir * std::max(0.3 * s.d, 2.2 * s.m);
    // 해칭 무늬가 확대 배율을 따라 커지지 않게 되돌린다
    QBrush hatch(QColor(205, 205, 205), Qt::FDiagPattern);
    hatch.setTransform(p.transform().inverted());
    for (int q = 1; q >= -1; q -= 2) {
        p.setPen(greyPen());
        p.setBrush(hatch);
        // 붙잡을 부품: 축용은 축 바깥, 구멍용은 구멍 안쪽
        const double y0 = q * rd, y1 = q * (s.shaft ? rd + h : rd - h);
        p.drawRect(QRectF(QPointF(pw, y0), QPointF(0, y1)).normalized());
        if (!s.shaft) {                                        // 구멍을 판 몸통 (단면)
            const double yo = q * (rd + h);
            QPolygonF body;
            body << QPointF(far, q * rd) << QPointF(xi, q * rd) << QPointF(xi, q * rg) << QPointF(xo, q * rg)
                 << QPointF(xo, q * rd) << QPointF(xe, q * rd) << QPointF(xe, yo) << QPointF(far, yo);
            p.setPen(Qt::NoPen);
            p.drawPolygon(body);
            p.setPen(greyPen());
            p.drawLine(QPointF(xe, q * rd), QPointF(xe, yo));
            p.drawLine(QPointF(xe, yo), QPointF(far, yo));
        }
        p.setBrush(Qt::NoBrush);
        p.drawLine(QPointF(far, q * rd), QPointF(xi, q * rd));
        p.drawLine(QPointF(xo, q * rd), QPointF(xe, q * rd));
    }
    p.drawLine(QPointF(xe, rd), QPointF(xe, -rd));
}

void RetainingRingPreview::paintSectionView(QPainter &p, const QRectF &cell, bool zoom)
{
    const RetainingRingSize &s = m_size;
    const QRectF area = cell.adjusted(12, 10, -12, -kTitleH - 4);
    p.save();
    p.setClipRect(area);
    if (zoom) {
        // 위쪽 홈 둘레: 링 폭의 약 1.7배 높이
        const double rg = s.d2 / 2.0, mid = s.shaft ? rg + 0.4 * s.b : rg - 0.4 * s.b;
        const double hh = 1.7 * s.b, ww = hh * area.width() / area.height();
        fitTo(p, area, QRectF(m_dir * s.t / 2.0 - ww / 2.0, mid - hh / 2.0, ww, hh));
    } else {
        const double hy = s.d / 2.0 + heldPartHeight(s) + 0.03 * s.d;
        const double left = std::max(0.55 * s.d, 4.0 * s.m), right = sectionEndX(s) + 0.05 * s.d;
        const double x0 = m_dir > 0 ? -left : -right;
        fitTo(p, area, QRectF(x0, -hy, left + right, 2.0 * hy));
    }
    drawContext(p);
    GearPainterSink sink(p);
    draftSection(sink, s, m_dir, QPointF(0, 0));
    // 클릭하는 점 (확대와 무관한 크기)
    const QTransform toDevice = p.transform();
    p.resetTransform();
    const QPointF pick = toDevice.map(m_pick);
    p.setPen(QPen(QColor(220, 60, 40), 2.0));
    p.drawLine(pick - QPointF(7, 7), pick + QPointF(7, 7));
    p.drawLine(pick - QPointF(7, -7), pick + QPointF(7, -7));
    p.restore();
    if (zoom) {
        p.setPen(QColor(205, 205, 205));
        p.setBrush(Qt::NoBrush);
        p.drawRect(area);
    }
    drawTitle(p, cell, zoom ? tr("홈 부분 확대 (빨간 × = 클릭하는 점)") : tr("조립 단면 (회색 = 이미 그려진 축·부품)"));
}

void RetainingRingPreview::paintSideView(QPainter &p, const QRectF &cell)
{
    const Ring g = buildRing(m_size, true);
    const double r = std::max(g.top, g.bottom) + 0.1 * m_size.d + 1.0;
    p.save();
    fitTo(p, cell.adjusted(8, 8, -8, -kTitleH), QRectF(-r, -r, 2.0 * r, 2.0 * r));
    GearPainterSink sink(p);
    draftSide(sink, m_size);
    p.restore();
    drawTitle(p, cell, tr("측면도 (끼운 상태)"));
}

void RetainingRingPreview::paintPartView(QPainter &p, const QRectF &cell)
{
    const Ring g = buildRing(m_size, false);
    const double r = std::max(g.top, g.bottom) + 0.1 * m_size.d + 1.0, gap = 0.1 * m_size.d;
    p.save();
    fitTo(p, cell.adjusted(8, 8, -8, -kTitleH), QRectF(-r, -r, r + partSideX(m_size, gap) + m_size.t + gap, 2.0 * r));
    GearPainterSink sink(p);
    draftPart(sink, m_size, gap);
    p.restore();
    drawTitle(p, cell, tr("부품도 (끼우기 전)"));
}
