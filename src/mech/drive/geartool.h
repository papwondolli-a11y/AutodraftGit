#ifndef GEARTOOL_H
#define GEARTOOL_H

#include "abstractboltplacementtool.h"
#include "gearcalc.h"
#include "gearsection.h"
#include "gearsectiondims.h"

#include <QList>
#include <QPainterPath>
#include <QPointF>
#include <QString>

class QGraphicsItem;

// ─────────────────────────────────────────────────────────────────────────
// GearTool — 평행축 기어(스퍼/헬리컬) 배치 툴 ("기계 Tools" 탭의 "평행축기어")
//
// 흐름 (볼트·너트·와셔와 같은 AbstractBoltPlacementTool 사용):
//   1) 설정창(GearDialog): 모듈·잇수·전위계수 + 단면(구멍·키홈·보스·웹·림) + 요목표
//   2) 클릭 : 기어 중심 (축선 위, 이폭 가운데)
//   3) 클릭 또는 각도 입력(Enter=0°) : 축 방향 → 축 방향 전단면(정면도) 배치
//      피니언·기어 둘 다면 기어는 축과 수직으로 중심거리 a_w 만큼 떨어져 맞물린 위치에 놓인다.
//   4) 각 기어의 해칭을 단면 회전체(MechRevolve, 이름 "피니언"/"기어")로 등록
//      → 메뉴 3D 기계용 > 투상도 만들기 로 측면도(이끝원·피치원·보스·구멍·키홈)를 만든다.
// ─────────────────────────────────────────────────────────────────────────
class GearTool : public AbstractBoltPlacementTool {
    Q_OBJECT
public:
    explicit GearTool(QObject *parent = nullptr);

    void activate(MyGraphicsScene *scene) override;

protected:
    QList<QGraphicsItem *> buildPlacementGeometry(double length, const QPointF &origin,
                                                  double angleDeg) const override;
    QPainterPath buildPlacementPreviewPath(double length, const QPointF &origin,
                                           double angleDeg) const override;
    QString positionPromptText() const override;
    QString toolMacroLabel() const override;
    bool customLayerFor(QGraphicsItem *item, QString &layerName) const override;
    void afterPlacement(const QList<QGraphicsItem *> &items, const QPointF &origin, double angleDeg) override;

private:
    // 배치할 기어 (1 = 피니언, 2 = 기어) 와 로컬 단면 중심
    struct Placed {
        int index;
        QPointF center;
    };
    QList<Placed> placedGears() const;
    const gear::GearGeom &geomOf(int index) const;
    const gear::SectionShape &shapeOf(int index) const;
    double hatchScaleOf(int index) const;
    GearSectionDims::Options dimOptionsOf(int index) const;
    void registerGear(QGraphicsItem *hatch, int index, const QPointF &origin, double angleDeg);

    gear::PairSpec     m_spec;
    gear::PairResult   m_res;
    gear::SectionParams m_sec1, m_sec2;
    gear::SectionShape m_shape1, m_shape2;
    gear::TableOptions m_table;
    bool   m_place1 = true;
    bool   m_place2 = true;
    bool   m_dataTable = true;
    int    m_sideTeeth = 0;   // gear::SideTeeth
    int    m_partialTeeth = gear::kPartialTeeth;   // 일부 표시 이 수
    double m_textH = 3.0;
    QString m_hatchLayer;
    bool    m_dims = false;      // 단면 치수 넣기
    double  m_dimGap = 8.0;      // 도면 축척을 곱한 값
    double  m_dimStep = 7.0;
    QString m_dimLayer;
};

#endif // GEARTOOL_H
