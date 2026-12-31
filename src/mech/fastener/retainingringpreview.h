#ifndef RETAININGRINGPREVIEW_H
#define RETAININGRINGPREVIEW_H

#include "retainingringshape.h"

#include <QRectF>
#include <QWidget>

class QPainter;
class QPaintEvent;

// 멈춤링 설정창 미리보기: 위 = 조립 단면·측면도, 아래 = 홈 확대·부품도
//   검은 선 = 도면에 그려지는 것, 회색 = 이미 그려져 있다고 보는 축·구멍·부품
class RetainingRingPreview : public QWidget {
    Q_OBJECT
public:
    explicit RetainingRingPreview(QWidget *parent = nullptr);

    // dir = +1 축 끝이 오른쪽, -1 왼쪽. pick = 도면에서 클릭하는 점 (단면 로컬 좌표)
    void setData(const RetainingRingSize &s, int dir, const QPointF &pick, bool section, bool side, bool part);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    void paintSectionView(QPainter &p, const QRectF &cell, bool zoom);
    void paintSideView(QPainter &p, const QRectF &cell);
    void paintPartView(QPainter &p, const QRectF &cell);
    void drawContext(QPainter &p) const;                       // 회색 축·구멍·부품
    void drawTitle(QPainter &p, const QRectF &cell, const QString &text) const;

    RetainingRingSize m_size;
    int     m_dir = 1;
    QPointF m_pick;
    bool    m_section = true, m_side = true, m_part = false;
};

#endif // RETAININGRINGPREVIEW_H
