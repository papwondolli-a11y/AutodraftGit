#include "gearpreview.h"

#include <QFontMetricsF>
#include <QPainter>
#include <QPen>
#include <QTimer>
#include <cmath>

using namespace gear;

// ───────────────────────── GearPainterSink ─────────────────────────
GearPainterSink::GearPainterSink(QPainter &p) : m_p(p) {}

void GearPainterSink::setPen(LineKind k)
{
    QPen pen;
    pen.setCosmetic(true);                      // 확대/축소와 무관한 선 두께
    switch (k) {
    case LineKind::Outline:
        pen.setColor(QColor(30, 30, 30));
        pen.setWidthF(1.8);
        break;
    case LineKind::Thin:
        pen.setColor(QColor(110, 110, 110));
        pen.setWidthF(1.0);
        break;
    case LineKind::Center:
        pen.setColor(QColor(40, 90, 200));
        pen.setWidthF(1.0);
        pen.setStyle(Qt::DashDotLine);
        break;
    case LineKind::Phantom:
        pen.setColor(QColor(110, 110, 110));
        pen.setWidthF(1.0);
        pen.setStyle(Qt::DashDotDotLine);
        break;
    }
    m_p.setPen(pen);
}

void GearPainterSink::line(const QPointF &a, const QPointF &b, LineKind k)
{
    setPen(k);
    m_p.drawLine(a, b);
}

void GearPainterSink::circle(const QPointF &c, double r, LineKind k)
{
    setPen(k);
    m_p.setBrush(Qt::NoBrush);
    m_p.drawEllipse(c, r, r);
}

void GearPainterSink::polyline(const QPolygonF &pts, bool closed, LineKind k)
{
    setPen(k);
    if (closed) {
        m_p.setBrush(k == LineKind::Outline ? QBrush(QColor(225, 232, 245)) : QBrush(Qt::NoBrush));
        m_p.drawPolygon(pts);
    } else {
        m_p.drawPolyline(pts);
    }
}

void GearPainterSink::text(const QPointF &pos, const QString &s, double h)
{
    // Y 반전 변환 아래에서 글자가 뒤집히지 않도록 장치 좌표에서 그린다
    const QPointF dev = m_p.transform().map(pos);
    const double scale = std::abs(m_p.transform().m11());
    m_p.save();
    m_p.resetTransform();
    QFont f = m_p.font();
    f.setPixelSize(std::max(8, int(h * scale)));
    m_p.setFont(f);
    m_p.setPen(Qt::black);
    m_p.drawText(dev, s);
    m_p.restore();
}

void GearPainterSink::textCentered(const QPointF &center, const QString &s, double h)
{
    const QPointF dev = m_p.transform().map(center);
    const double scale = std::abs(m_p.transform().m11());
    m_p.save();
    m_p.resetTransform();
    QFont f = m_p.font();
    f.setPixelSize(std::max(7, int(h * scale)));
    m_p.setFont(f);
    m_p.setPen(Qt::black);
    QFontMetricsF fm(f);
    m_p.drawText(QPointF(dev.x() - fm.horizontalAdvance(s) / 2.0, dev.y() + (fm.ascent() - fm.descent()) / 2.0), s);
    m_p.restore();
}

void GearPainterSink::hatch(const QPainterPath &path)
{
    // 단면 해칭: 장치 좌표 45° 빗금 (확대와 무관한 간격)
    QBrush br(QColor(120, 120, 120), Qt::BDiagPattern);
    br.setTransform(m_p.transform().inverted());
    m_p.save();
    m_p.setPen(Qt::NoPen);
    m_p.fillPath(path, QColor(236, 240, 248));
    m_p.fillPath(path, br);
    m_p.restore();
}

// ───────────────────────── GearPreview ─────────────────────────
GearPreview::GearPreview(Mode mode, QWidget *parent)
    : QWidget(parent), m_mode(mode), m_timer(new QTimer(this))
{
    setMinimumSize(520, 380);
    setAutoFillBackground(true);
    QPalette pal = palette();
    pal.setColor(QPalette::Window, Qt::white);
    setPalette(pal);
    connect(m_timer, &QTimer::timeout, this, &GearPreview::onTick);
}

void GearPreview::setData(const PairSpec &s, const PairResult &r, bool full)
{
    m_spec = s;
    m_res  = r;
    m_full = full;
    update();
}

void GearPreview::setSections(const SectionShape &s1, const SectionShape &s2, bool show1, bool show2)
{
    m_s1 = s1;
    m_s2 = s2;
    m_show1 = show1;
    m_show2 = show2;
    update();
}

void GearPreview::setAnimating(bool on)
{
    if (on) m_timer->start(30);
    else    m_timer->stop();
}

void GearPreview::onTick()
{
    m_phi += 0.01;
    update();
}

void GearPreview::paintEvent(QPaintEvent *)
{
    if (m_res.g1.z == 0) return;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    if (m_mode == Section)
        paintSection(p);
    else
        paintMesh(p);
}

void GearPreview::paintSection(QPainter &p)
{
    // 피니언 위(원점), 기어 아래(−a_w) — GearTool 배치와 같은 배열
    const bool both = m_show1 && m_s1.ok() && m_show2 && m_s2.ok();
    QRectF box;
    struct Item { const SectionShape *s; QPointF c; };
    QList<Item> items;
    if (m_show1 && m_s1.ok()) items << Item{&m_s1, QPointF(0.0, 0.0)};
    if (m_show2 && m_s2.ok()) items << Item{&m_s2, QPointF(0.0, both ? -m_res.aw : 0.0)};
    if (items.isEmpty()) {
        p.drawText(rect(), Qt::AlignCenter, tr("그릴 단면이 없습니다"));
        return;
    }
    for (int i = 0; i < items.size(); ++i) {
        const SectionShape &s = *items[i].s;
        const QRectF r(QPointF(s.xMin - 6.0, items[i].c.y() - s.ra - 3.0), QPointF(s.xMax + 6.0, items[i].c.y() + s.ra + 3.0));
        box = box.isNull() ? r : box.united(r);
    }
    const double sc = 0.9 * std::min(width() / box.width(), height() / box.height());
    p.translate(width() / 2.0, height() / 2.0);
    p.scale(sc, -sc);
    p.translate(-box.center());
    GearPainterSink sink(p);
    for (int i = 0; i < items.size(); ++i)
        draftSection(sink, *items[i].s, items[i].c, items[i].s == &m_s1 ? m_spec.beta : -m_spec.beta);
}

void GearPreview::paintMesh(QPainter &p)
{
    const double ra1 = m_res.g1.da / 2.0, ra2 = m_res.g2.da / 2.0;
    const double xmin = -ra1 - 5.0, xmax = m_res.aw + ra2 + 5.0;
    const double ymax = std::max(ra1, ra2) + 12.0;
    const double sc = 0.92 * std::min(width() / (xmax - xmin), height() / (2.0 * ymax));

    p.translate(width() / 2.0, height() / 2.0);
    p.scale(sc, -sc);                           // mm, Y 위쪽 +
    p.translate(-(xmin + xmax) / 2.0, 0.0);

    GearPainterSink sink(p);
    DraftOptions o;
    o.fullTeeth = m_full;
    o.textH     = (xmax - xmin) / 40.0;
    o.rotation  = m_phi;
    draftGear(sink, m_res, m_res.g1, tr("피니언"), o);
    o.center   = QPointF(m_res.aw, 0.0);
    o.rotation = matingRotation(m_res.g1, m_res.g2, m_phi);
    draftGear(sink, m_res, m_res.g2, tr("기어"), o);
}
