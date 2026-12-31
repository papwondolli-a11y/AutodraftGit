#ifndef HOLEITEM_H
#define HOLEITEM_H

#include "caditem.h"
#include "myhole.h"

class GripItem;

class HoleItem final : public CadItem {
public:
    explicit HoleItem(const MyHole &data, QGraphicsItem *parent = nullptr);
    ~HoleItem();

    QRectF boundingRect() const override;
    void paint(QPainter *painter, const QStyleOptionGraphicsItem *option,
               QWidget *widget) override;
    QPainterPath shape() const override;
    QPainterPath geometryPath() const override;

    QList<SnapPoint> getSnapPoints() const override;
    QList<QPointF> getGripPoints() const override;
    void applyGripMove(int index, const MyVector &pos) override;
    // 복제본에서 자리와 모양을 되돌린다 (그립 편집 실행 취소)
    bool copyShapeFrom(const CadItem *other) override;
    QPainterPath getGhostShape(int index, const MyVector &pos) const override;
    double distanceTo(const MyVector &pos) const override;

    void setGripsVisible(bool visible) override;

    SnapPoint getNearestSnap(const MyVector &pos) const override;
    const MyEntity *getEntityData() const override { return &m_data; }

    void move(const MyVector &delta) override;
    void mirror(const MyVector &p1, const MyVector &p2) override;
    QPainterPath getMovedPath(const MyVector &delta) const override;
    QPainterPath getMirroredPath(const MyVector &p1,
                                 const MyVector &p2) const override;

    void rotate(const MyVector &base, double angle) override;
    QPainterPath getRotatedPath(const MyVector &base,
                                double angle) const override;

    void scale(const MyVector &base, double scaleFactor) override;
    QPainterPath getScaledPath(const MyVector &base,
                               double scaleFactor) const override;

    void stretch(const QList<int> &indices, const MyVector &delta) override;
    QPainterPath getStretchedPath(const QList<int> &indices,
                                  const MyVector &delta) const override;

    CadItem *clone() const override;

    QMap<QString, QVariant> getProperties() const override;
    bool setProperty(const QString &key, const QVariant &value) override;
    void renameLayer(const QString &oldName, const QString &newName) override;

    const MyHole &holeData() const { return m_data; }
    void setHoleData(const MyHole &data);
    // 지금 화면에 보이는 모양을 일반 원·호로 만든다 (DXF/DWG 저장용, 받은 쪽이 지운다)
    QList<CadItem *> plainShapes() const;
    // 반쪽 보기의 대칭선에 걸친 구멍: 남는 쪽만 그림 — 구멍 설정의 "표시 범위"(오른쪽/왼쪽)와 같은 표시를 화면에서만 바꿈
    //   (규격의 표시 범위 값은 그대로, 저장 안 함). f = 구멍 중심에서 대칭선까지 거리(남는 쪽 +), n = 남는 쪽 방향(단위)
    void setHalfClip(bool on, double f = 0.0, const QPointF &n = QPointF());
    bool halfClip() const { return m_halfClip; }

protected:
    QVariant itemChange(GraphicsItemChange change,
                        const QVariant &value) override;

private:
    void updateGrips();
    double maxRadius() const;
    QPainterPath buildPath(const MyVector &center) const;
    // layerOverride 레이어의 색상 + 라인타입(대시 패턴)을 펜에 반영한다.
    QPen resolvePen(const QPen &basePen, const QString &layerOverride) const;
    // m_data.renderMode가 Full이면 완전한 원을, Right/Left면 그 방향의 반원 호만 그린다.
    void drawCircleOrHalf(QPainter *painter, const QPointF &c, double r) const;
    // 반지름 r 인 원에서 그릴 호 (Qt 각도). 반환: 0 = 안 그림, 1 = 호, 2 = 온전한 원
    int visibleArc(double r, double &startDeg, double &spanDeg) const;
    // plainShapes 의 원 하나: layer 가 비면 구멍 자신의 레이어와 색을 쓴다
    void addPlainCircle(QList<CadItem *> &shapes, double r, const QString &layer, bool thread) const;
    void addCircleOrHalf(QPainterPath &path, const QPointF &c, double r) const;

    MyHole m_data;
    bool m_halfClip = false;      // 반쪽 보기 표시 중
    double m_halfF = 0.0;
    QPointF m_halfN;
    QList<GripItem *> m_grips; // 0=Center, 1=반지름 핸들

    mutable QPainterPath m_cachedShape;
    mutable bool m_isShapeValid = false;
};

#endif // HOLEITEM_H
