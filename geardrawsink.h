#ifndef GEARDRAWSINK_H
#define GEARDRAWSINK_H

#include "gearprofile.h"

#include <QList>
#include <QPainterPath>

class QGraphicsItem;

// 해칭 아이템에 붙이는 표시 — 값 = 기어 번호(1 = 피니언, 2 = 기어). GearTool::afterPlacement 가
//   이 해칭으로 단면 회전체(MechRevolve)를 등록한다.
extern const int kGearHatchDataKey;

// ─────────────────────────────────────────────────────────────────────────
// 기어 도형을 AutoDraft 엔티티로 만드는 출력기
//   로컬 좌표 p → world = origin + R(angle)·p
//   선 종류는 볼트 툴과 같은 data 키(kBoltCenterlineLayerDataKey / kBoltThreadDiaLayerDataKey)로
//   표시해 두면 AbstractBoltPlacementTool::placeItemAndReset() 이 레이어·펜·undo 를 처리한다.
// ─────────────────────────────────────────────────────────────────────────
class GearItemSink : public gear::IDrawingSink {
public:
    GearItemSink(const QPointF &origin, double angleDeg);

    void line(const QPointF &a, const QPointF &b, gear::LineKind k) override;
    void circle(const QPointF &c, double r, gear::LineKind k) override;
    void polyline(const QPolygonF &pts, bool closed, gear::LineKind k) override;
    void text(const QPointF &pos, const QString &s, double height) override;
    void textCentered(const QPointF &center, const QString &s, double height) override;
    void hatch(const QPainterPath &path) override;

    void arc(const QPointF &c, double r, double startDeg, double spanDeg, gear::LineKind k) override;

    void setHatchTag(int tag) { m_hatchTag = tag; }
    void setHatchScale(double scale) { m_hatchScale = scale; }
    void setHatchPattern(const QString &name) { m_hatchPattern = name; }   // 기본 ANSI31, 검게 채움은 SOLID
    QList<QGraphicsItem *> takeItems();

private:
    QPointF map(const QPointF &p) const;
    void tag(QGraphicsItem *item, gear::LineKind k) const;

    QPointF m_origin;
    double  m_angleDeg;
    double  m_cos, m_sin;
    int     m_hatchTag = 0;
    double  m_hatchScale = 1.0;
    QString m_hatchPattern = QStringLiteral("ANSI31");
    QList<QGraphicsItem *> m_items;
};

// 같은 도형을 고스트 미리보기용 QPainterPath 로 모은다 (글자는 자리 표시 밑줄)
class GearPathSink : public gear::IDrawingSink {
public:
    GearPathSink(const QPointF &origin, double angleDeg);

    void line(const QPointF &a, const QPointF &b, gear::LineKind k) override;
    void circle(const QPointF &c, double r, gear::LineKind k) override;
    void polyline(const QPolygonF &pts, bool closed, gear::LineKind k) override;
    void text(const QPointF &pos, const QString &s, double height) override;

    QPainterPath path() const { return m_path; }

private:
    QPointF map(const QPointF &p) const;

    QPointF      m_origin;
    double       m_cos, m_sin;
    QPainterPath m_path;
};

#endif // GEARDRAWSINK_H
