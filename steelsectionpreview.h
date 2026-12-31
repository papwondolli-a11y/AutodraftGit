#ifndef STEELSECTIONPREVIEW_H
#define STEELSECTIONPREVIEW_H

#include "steelsectionshape.h"

#include <QWidget>

class QPaintEvent;

// 형강 설정창 미리보기: 도면에 놓일 단면도·정면도·평면도 (빨간 × = 클릭하는 점, 파란 원 = 도심)
class SteelSectionPreview : public QWidget {
    Q_OBJECT
public:
    explicit SteelSectionPreview(QWidget *parent = nullptr);

    void setData(const steel::Size &s, const steel::Options &o);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    steel::Size    m_size;
    steel::Options m_opt;
};

#endif // STEELSECTIONPREVIEW_H
