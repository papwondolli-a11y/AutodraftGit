#ifndef PULLEYTOOL_H
#define PULLEYTOOL_H

#include "abstractboltplacementtool.h"
#include "layerselectbox.h"
#include "pulleysection.h"

#include <QList>
#include <QPainterPath>
#include <QPointF>
#include <QString>

class QGraphicsItem;

// ─────────────────────────────────────────────────────────────────────────
// PulleyTool — V벨트 풀리 배치 툴 ("기계 Tools" 탭의 "V벨트풀리", 명령 pulley)
//
//   1) 설정창(PulleyDialog): 홈 형·호칭지름·홈 수 + 본체 + 치수선
//   2) 클릭 : 풀리 중심 (축선 위, 풀리 폭 가운데)
//   3) 클릭 또는 각도 입력(Enter=0°) : 축 방향 → 전단면 배치
//   4) 해칭을 단면 회전체(MechRevolve, 이름 "V벨트풀리")로 등록
//      → 3D 기계용 > 투상도 만들기 로 측면도, 3D 보기로 입체를 만든다
// ─────────────────────────────────────────────────────────────────────────
class PulleyTool : public AbstractBoltPlacementTool {
    Q_OBJECT
public:
    explicit PulleyTool(QObject *parent = nullptr);

    void activate(MyGraphicsScene *scene) override;

    // 설정창 없이 배치 준비 (시험·자동화용). activate 와 같은 뒷부분을 쓴다
    bool prepare(MyGraphicsScene *scene, const pulley::Spec &spec, bool dims, double dimGap, double dimStep,
                 const DraftLayers &layers = DraftLayers());

protected:
    QList<QGraphicsItem *> buildPlacementGeometry(double length, const QPointF &origin,
                                                  double angleDeg) const override;
    QPainterPath buildPlacementPreviewPath(double length, const QPointF &origin, double angleDeg) const override;
    QString positionPromptText() const override;
    QString toolMacroLabel() const override;
    bool customLayerFor(QGraphicsItem *item, QString &layerName) const override;
    void afterPlacement(const QList<QGraphicsItem *> &items, const QPointF &origin, double angleDeg) override;

private:
    double hatchScale() const;
    void registerPulley(QGraphicsItem *hatch, const QPointF &origin, double angleDeg);

    pulley::Spec  m_spec;
    pulley::Shape m_shape;
    bool    m_dims = true;       // 단면 치수 넣기
    double  m_dimGap = 8.0;      // 도면 축척을 곱한 값
    double  m_dimStep = 7.0;
    QString m_dimLayer;
    QString m_hatchLayer;
};

#endif // PULLEYTOOL_H
