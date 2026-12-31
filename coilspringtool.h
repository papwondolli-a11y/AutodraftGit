#ifndef COILSPRINGTOOL_H
#define COILSPRINGTOOL_H

#include "abstractboltplacementtool.h"
#include "coilspringdialog.h"

#include <QList>
#include <QPainterPath>
#include <QPointF>
#include <QString>

class QGraphicsItem;

// ─────────────────────────────────────────────────────────────────────────
// CoilSpringTool — 압축 코일 스프링 배치 툴 ("기계 Tools" 탭의 "스프링", 명령 spring)
//   1) 설정창(CoilSpringDialog): 치수·감김수·끝 모양·그림 종류·레이어
//   2) 한 번 클릭 → 스프링 그림, 치수, 요목표를 한꺼번에 배치
//   놓은 뒤에는 같은 스프링을 계속 놓을 수 있다.
// ─────────────────────────────────────────────────────────────────────────
class CoilSpringTool : public AbstractBoltPlacementTool {
    Q_OBJECT
public:
    explicit CoilSpringTool(QObject *parent = nullptr);

    void activate(MyGraphicsScene *scene) override;
    void mousePress(QPointF pos, Qt::MouseButton button) override;
    void mouseMove(QPointF pos) override;

    // 설정창 없이 배치 준비 (시험·자동화용). activate 와 같은 뒷부분을 쓴다
    bool prepare(MyGraphicsScene *scene, const CoilSpringChoice &c);

protected:
    QList<QGraphicsItem *> buildPlacementGeometry(double length, const QPointF &origin,
                                                  double angleDeg) const override;
    QPainterPath buildPlacementPreviewPath(double length, const QPointF &origin, double angleDeg) const override;
    QString positionPromptText() const override;
    QString toolMacroLabel() const override;
    bool customLayerFor(QGraphicsItem *item, QString &layerName) const override;

private:
    spring::Spec   m_spec;
    spring::Result m_result;
    double  m_unit = 1.0;           // 도면 축척
    QPainterPath m_ghost;           // 클릭한 점이 원점인 미리보기 (움직일 때마다 다시 계산하지 않게)
    QString m_dimLayer, m_hatchLayer, m_centerLayer, m_tableLayer;
};

#endif // COILSPRINGTOOL_H
