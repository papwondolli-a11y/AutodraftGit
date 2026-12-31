#include "canvasviewport.h"

#include <QPainter>
#include <QRegion>
#include <QtMath>

CanvasViewport::CanvasViewport(QWidget *parent) : QWidget(parent) {}

QSize CanvasViewport::pictureSize() const
{
    // 화면 배율이 125 % 처럼 딱 떨어지지 않을 때 끝줄이 모자라지 않게 올림
    const double ratio = devicePixelRatioF();
    return QSize(qCeil(width() * ratio), qCeil(height() * ratio));
}

bool CanvasViewport::hasPicture() const
{
    return !m_picture.isNull() && m_picture.size() == pictureSize() &&
           qFuzzyCompare(m_picture.devicePixelRatio(), devicePixelRatioF());
}

void CanvasViewport::dropPicture()
{
    m_picture = QPixmap();
}

void CanvasViewport::beginCapture()
{
    if (!hasPicture()) {
        m_picture = QPixmap(pictureSize());
        m_picture.setDevicePixelRatio(devicePixelRatioF());
    }
    m_picture.fill(palette().color(backgroundRole()));
    m_capturing = true;
}

void CanvasViewport::endCapture()
{
    m_capturing = false;
}

int CanvasViewport::shiftStep() const
{
    // 화면 배율이 125 % 면 4칸(=5픽셀)씩 밀어야 픽셀이 어긋나지 않는다. 100·200 % 는 1칸.
    for (int step = 1; step <= 4; ++step) {
        const double pixels = step * devicePixelRatioF();
        if (qAbs(pixels - qRound(pixels)) < 1e-6)
            return step;
    }
    return 0;
}

void CanvasViewport::shiftPicture(int dx, int dy)
{
    const double ratio = devicePixelRatioF();
    m_picture.scroll(qRound(dx * ratio), qRound(dy * ratio), m_picture.rect());
}

QList<QRect> CanvasViewport::uncoveredStrips(int dx, int dy) const
{
    QList<QRect> strips;
    const int step = qMax(1, shiftStep());
    const QRegion bare = QRegion(rect()).subtracted(QRegion(rect().translated(dx, dy)));
    for (const QRect &r : bare) {
        // 조각의 시작이 픽셀 경계에 놓이게 배수로 넓힘. 경계에 걸친 선이 어긋나지 않게 한 칸 더 겹친다
        const int left = qMax(0, (r.left() / step - 1) * step);
        const int top = qMax(0, (r.top() / step - 1) * step);
        const int right = ((r.right() + 1) / step + 2) * step;
        const int bottom = ((r.bottom() + 1) / step + 2) * step;
        strips.append(QRect(left, top, right - left, bottom - top));
    }
    return strips;
}

void CanvasViewport::beginStrip(const QRect &strip)
{
    const double ratio = devicePixelRatioF();
    m_strip = QPixmap(qRound(strip.width() * ratio), qRound(strip.height() * ratio));
    m_strip.setDevicePixelRatio(ratio);
    m_strip.fill(palette().color(backgroundRole()));
    m_stripPos = strip.topLeft();
    m_stripCapturing = true;
}

void CanvasViewport::endStrip()
{
    m_stripCapturing = false;
    QPainter painter(&m_picture);
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.drawPixmap(m_stripPos, m_strip);
    painter.end();
    m_strip = QPixmap();
}

QPaintDevice *CanvasViewport::redirected(QPoint *offset) const
{
    if (m_stripCapturing) {
        if (offset)
            *offset = m_stripPos;
        return const_cast<QPixmap *>(&m_strip);
    }
    if (!m_capturing)
        return QWidget::redirected(offset);
    if (offset)
        *offset = QPoint(0, 0);
    return const_cast<QPixmap *>(&m_picture);
}

QPainter *CanvasViewport::sharedPainter() const
{
    // 화면을 grab()/render() 로 갈무리할 때 Qt 는 위젯에 그리는 것을 갈무리용 페인터로 모은다.
    //   보관 그림을 그리는 동안만은 그쪽으로 새지 않게 막는다 (안 막으면 보관 그림이 빈 채로 남음).
    return (m_capturing || m_stripCapturing) ? nullptr : QWidget::sharedPainter();
}
