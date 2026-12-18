#ifndef GEARPREVIEW_H
#define GEARPREVIEW_H

#include "gearprofile.h"
#include "gearsection.h"

#include <QWidget>

class QPainter;
class QPaintEvent;
class QTimer;

// QPainter 로 IDrawingSink 를 구현 — 설정창 미리보기 전용 (좌표 mm, Y 위쪽 +)
class GearPainterSink : public gear::IDrawingSink {
public:
    explicit GearPainterSink(QPainter &p);
    void line(const QPointF &a, const QPointF &b, gear::LineKind k) override;
    void circle(const QPointF &c, double r, gear::LineKind k) override;
    void polyline(const QPolygonF &pts, bool closed, gear::LineKind k) override;
    void text(const QPointF &pos, const QString &s, double height) override;
    void textCentered(const QPointF &center, const QString &s, double height) override;
    void hatch(const QPainterPath &path) override;

private:
    void setPen(gear::LineKind k);
    QPainter &m_p;
};

// 미리보기 위젯
//   Section : 도면에 그려질 축 방향 단면 (피니언 위, 기어 아래 — 피치선이 맞닿음)
//   Mesh    : 측면에서 본 맞물림 (회전 애니메이션 가능)
class GearPreview : public QWidget {
    Q_OBJECT
public:
    enum Mode { Section, Mesh };

    explicit GearPreview(Mode mode, QWidget *parent = nullptr);
    void setData(const gear::PairSpec &s, const gear::PairResult &r, bool fullTeeth);
    void setSections(const gear::SectionShape &s1, const gear::SectionShape &s2, bool show1, bool show2);

public slots:
    void setAnimating(bool on);

protected:
    void paintEvent(QPaintEvent *event) override;

private slots:
    void onTick();

private:
    void paintMesh(QPainter &p);
    void paintSection(QPainter &p);

    Mode             m_mode;
    gear::PairSpec   m_spec;
    gear::PairResult m_res;
    gear::SectionShape m_s1, m_s2;
    bool             m_show1 = true;
    bool             m_show2 = true;
    bool             m_full = true;
    double           m_phi  = 0.0;
    QTimer          *m_timer;
};

#endif // GEARPREVIEW_H
