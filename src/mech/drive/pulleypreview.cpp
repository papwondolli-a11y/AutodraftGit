#include "pulleypreview.h"
#include "gearpreview.h"

#include <QPainter>
#include <algorithm>

PulleyPreview::PulleyPreview(QWidget *parent) : QWidget(parent)
{
    setMinimumSize(520, 360);
    setAutoFillBackground(true);
    QPalette pal = palette();
    pal.setColor(QPalette::Window, Qt::white);
    setPalette(pal);
}

void PulleyPreview::setShape(const pulley::Shape &s)
{
    m_shape = s;
    update();
}

void PulleyPreview::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    if (!m_shape.ok()) {
        p.setPen(Qt::black);
        p.drawText(rect(), Qt::AlignCenter, tr("그릴 단면이 없습니다"));
        return;
    }
    // 단면과 측면도를 나란히: 전체 폭 = 단면 길이 + 사이 간격 + 바깥지름
    const double margin = 6.0;
    const double gap = 0.4 * m_shape.re + margin;
    const double sectionW = m_shape.maxX() - m_shape.minX(), sideW = 2.0 * m_shape.re;
    const double totalW = sectionW + gap + sideW + 2.0 * margin, totalH = sideW + 2.0 * margin;
    const double sc = 0.95 * std::min(width() / totalW, height() / totalH);
    p.translate(width() / 2.0, height() / 2.0);
    p.scale(sc, -sc);                                   // mm, Y 위쪽 +
    p.translate(-totalW / 2.0 + margin, 0.0);

    GearPainterSink sink(p);
    pulley::draftSection(sink, m_shape, QPointF(-m_shape.minX(), 0.0));
    pulley::draftSide(sink, m_shape, QPointF(sectionW + gap + sideW / 2.0, 0.0));
}

QPixmap pulleySectionThumbnail(const pulley::Shape &s, const QSize &size, double dpr)
{
    QPixmap pm(size * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    if (!s.ok())
        return pm;
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    // 풀리 폭 가운데를 그림 가운데에 두어 보스가 치우친 방향이 보이게 한다
    const double halfW = std::max(s.maxX(), -s.minX()) + 4.0;
    const double sc = std::min(size.width() / (2.0 * halfW), size.height() / (2.0 * s.re + 4.0));
    p.translate(size.width() / 2.0, size.height() / 2.0);
    p.scale(sc, -sc);
    GearPainterSink sink(p);
    pulley::draftSection(sink, s, QPointF(0.0, 0.0));
    return pm;
}
