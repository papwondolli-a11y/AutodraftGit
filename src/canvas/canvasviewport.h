#ifndef CANVASVIEWPORT_H
#define CANVASVIEWPORT_H

#include <QList>
#include <QPixmap>
#include <QRect>
#include <QWidget>

// 도면이 그려지는 화면(뷰포트) 위젯. 그린 도면을 그림으로 보관할 수 있다.
//   QGraphicsView 는 늘 "뷰포트 위젯"에 그리므로, 그 그림을 얻으려면 그리는 동안만
//   위젯 대신 그림(QPixmap)에 그려지게 방향을 돌려야 한다 (redirected 재정의).
//   화면에 직접 그릴 때와 같은 코드가 그대로 돌아 결과가 같다.
class CanvasViewport : public QWidget
{
    Q_OBJECT
public:
    explicit CanvasViewport(QWidget *parent = nullptr);

    // 보관한 그림을 지금 화면 크기에 맞추고 바탕색으로 채운 뒤, 이 위젯에 그리는 것을 그림 쪽으로 돌린다
    void beginCapture();
    void endCapture();

    // 화면을 끌 때: 보관한 그림을 (dx, dy) 만큼 밀고, 드러난 띠는 한 조각씩 새로 그린다.
    //   shiftStep() 의 배수로만 밀 수 있다. 0 이면 이 화면 배율에서는 밀 수 없다.
    int shiftStep() const;
    void shiftPicture(int dx, int dy);
    QList<QRect> uncoveredStrips(int dx, int dy) const;     // 민 뒤에 비는 자리
    void beginStrip(const QRect &strip);                    // 이 자리에 그리는 것을 조각 그림으로 돌림
    void endStrip();                                        // 조각을 보관 그림에 붙임

    // 보관한 그림이 지금 화면 크기·배율과 맞는가
    bool hasPicture() const;
    void dropPicture();                 // 메모리 돌려주기 (창을 숨길 때)
    const QPixmap &picture() const { return m_picture; }

protected:
    QPaintDevice *redirected(QPoint *offset) const override;
    QPainter *sharedPainter() const override;

private:
    QSize pictureSize() const;          // 지금 화면의 실제 픽셀 수

    QPixmap m_picture;
    QPixmap m_strip;            // 끌 때 드러난 자리의 조각 그림
    QPoint m_stripPos;
    bool m_stripCapturing = false;
    bool m_capturing = false;
};

#endif // CANVASVIEWPORT_H
