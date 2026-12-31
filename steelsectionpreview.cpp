#include "steelsectionpreview.h"
#include "gearpreview.h"

#include <QPainter>
#include <QPen>
#include <algorithm>

namespace {

const double kMargin = 40.0;        // 그림 이름이 들어갈 둘레 여백 (화면 픽셀)

// 숨은선(Phantom)을 점선으로, 검게 채움을 그대로 보여 주는 출력기
class SteelPainterSink : public GearPainterSink {
public:
    SteelPainterSink(QPainter &p, bool solid) : GearPainterSink(p), m_painter(p), m_solid(solid) {}

    void line(const QPointF &a, const QPointF &b, gear::LineKind k) override
    {
        if (k != gear::LineKind::Phantom) {
            GearPainterSink::line(a, b, k);
            return;
        }
        QPen pen(QColor(110, 110, 110));
        pen.setCosmetic(true);
        pen.setWidthF(1.0);
        pen.setStyle(Qt::DashLine);
        m_painter.setPen(pen);
        m_painter.drawLine(a, b);
    }

    void hatch(const QPainterPath &path) override
    {
        if (m_solid)
            m_painter.fillPath(path, QColor(70, 70, 70));
        else
            GearPainterSink::hatch(path);
    }

private:
    QPainter &m_painter;
    bool m_solid;
};

void drawTitle(QPainter &p, const QRectF &screenRect, const QString &text, bool above)
{
    const QRectF box(screenRect.center().x() - 120.0, above ? screenRect.top() - 32.0 : screenRect.bottom() + 14.0, 240.0, 18.0);
    p.setPen(QColor(60, 60, 60));
    p.drawText(box, Qt::AlignCenter, text);
}

} // namespace

SteelSectionPreview::SteelSectionPreview(QWidget *parent) : QWidget(parent)
{
    setMinimumSize(560, 420);
    setAutoFillBackground(true);
    QPalette pal = palette();
    pal.setColor(QPalette::Window, Qt::white);
    setPalette(pal);
}

void SteelSectionPreview::setData(const steel::Size &s, const steel::Options &o)
{
    m_size = s;
    m_opt = o;
    m_opt.name = false;                 // 이름은 창의 글로 보이므로 그림에서는 뺀다
    update();
}

void SteelSectionPreview::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    if (!m_size.isValid() || (!m_opt.section && !m_opt.front && !m_opt.plan)) {
        p.setPen(Qt::black);
        p.drawText(rect(), Qt::AlignCenter, tr("그릴 것이 없습니다"));
        return;
    }
    // 도면 축척과 무관하게 보이도록 단면 크기의 1 % 를 단위로 쓴다
    const double unit = 0.01 * std::max(m_size.H, m_size.B);
    const steel::Layout lay = steel::layoutOf(m_size, m_opt, unit);
    const QRectF box = lay.bounds();
    const double sc = std::min((width() - 2.0 * kMargin) / box.width(), (height() - 2.0 * kMargin) / box.height());
    p.save();
    p.translate(rect().center());
    p.scale(sc, -sc);
    p.translate(-box.center());
    const QTransform toScreen = p.transform();
    SteelPainterSink sink(p, m_opt.fill == steel::Options::Solid);
    steel::draft(sink, m_size, m_opt, unit);
    p.restore();

    // 화면 크기로 그리는 표시. devicePixelRatio 를 뺀 위젯 좌표로 바꾼다
    const QTransform toWidget = toScreen * p.transform().inverted();
    if (m_opt.section) {
        drawTitle(p, toWidget.mapRect(lay.sectionRect), tr("단면도"), false);
        if (!steel::centroid(m_size, m_opt).isNull()) {
            const QPointF g = toWidget.map(lay.centroid);
            p.setPen(QPen(QColor(40, 90, 200), 1.4));
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(g, 3.5, 3.5);
            p.drawText(g + QPointF(7.0, -5.0), tr("도심"));
        }
    }
    if (m_opt.front)
        drawTitle(p, toWidget.mapRect(lay.frontRect), tr("정면도 (단면을 오른쪽에서 봄)"), false);
    if (m_opt.plan)
        drawTitle(p, toWidget.mapRect(lay.planRect), tr("평면도 (단면을 위에서 봄)"), true);
    const QPointF pick = toWidget.map(QPointF(0.0, 0.0));
    p.setPen(QPen(QColor(220, 60, 40), 2.0));
    p.drawLine(pick - QPointF(7, 7), pick + QPointF(7, 7));
    p.drawLine(pick - QPointF(7, -7), pick + QPointF(7, -7));
}
