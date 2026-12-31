#ifndef PULLEYPREVIEW_H
#define PULLEYPREVIEW_H

#include "pulleysection.h"

#include <QPixmap>
#include <QSize>
#include <QWidget>

class QPaintEvent;

// V벨트 풀리 설정창 미리보기: 왼쪽 = 도면에 그려질 단면, 오른쪽 = 투상도로 만들 측면도 모양
class PulleyPreview : public QWidget {
    Q_OBJECT
public:
    explicit PulleyPreview(QWidget *parent = nullptr);
    void setShape(const pulley::Shape &s);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    pulley::Shape m_shape;
};

// 보스 위치 고르기 단추에 쓰는 작은 단면 그림 (size = 화면 픽셀, dpr = 화면 배율)
QPixmap pulleySectionThumbnail(const pulley::Shape &s, const QSize &size, double dpr);

#endif // PULLEYPREVIEW_H
