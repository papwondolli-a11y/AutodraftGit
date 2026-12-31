#ifndef COILSPRINGPREVIEW_H
#define COILSPRINGPREVIEW_H

#include "coilspringshape.h"

#include <QWidget>

class QPaintEvent;
class QPainter;
class QTransform;

// 코일 스프링 설정창 미리보기: 도면에 놓일 그림·치수·요목표 (빨간 × = 클릭하는 점)
//   도면 축척을 받아 글자·표의 크기 비율까지 도면과 같게 보여 준다.
class CoilSpringPreview : public QWidget {
    Q_OBJECT
public:
    explicit CoilSpringPreview(QWidget *parent = nullptr);

    void setData(const spring::Spec &s, double unit);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    void drawDimension(QPainter &p, const QTransform &toWidget, const MyDimension &d) const;

    spring::Spec m_spec;
    double m_unit = 1.0;
};

#endif // COILSPRINGPREVIEW_H
