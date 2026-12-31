#ifndef STEELSECTIONTOOL_H
#define STEELSECTIONTOOL_H

#include "abstractboltplacementtool.h"
#include "steelsectiondialog.h"

#include <QList>
#include <QPainterPath>
#include <QPointF>
#include <QString>

class QGraphicsItem;

// ─────────────────────────────────────────────────────────────────────────
// SteelSectionTool — 형강 배치 툴 ("기계 Tools" 탭의 "구조형강", 명령 steel)
//   1) 설정창(SteelSectionDialog): 종류·크기·길이·회전·그릴 것·레이어
//   2) 한 번 클릭 → 고른 그림(단면도·정면도·평면도)을 줄 맞춰 한꺼번에 배치
//   놓은 뒤에는 같은 규격을 계속 놓을 수 있다.
// ─────────────────────────────────────────────────────────────────────────
class SteelSectionTool : public AbstractBoltPlacementTool {
    Q_OBJECT
public:
    explicit SteelSectionTool(QObject *parent = nullptr);

    void activate(MyGraphicsScene *scene) override;
    void mousePress(QPointF pos, Qt::MouseButton button) override;
    void mouseMove(QPointF pos) override;

    // 설정창 없이 배치 준비 (시험·자동화용). activate 와 같은 뒷부분을 쓴다
    bool prepare(MyGraphicsScene *scene, const SteelSectionChoice &c);

protected:
    QList<QGraphicsItem *> buildPlacementGeometry(double length, const QPointF &origin,
                                                  double angleDeg) const override;
    QPainterPath buildPlacementPreviewPath(double length, const QPointF &origin, double angleDeg) const override;
    QString positionPromptText() const override;
    QString toolMacroLabel() const override;
    bool customLayerFor(QGraphicsItem *item, QString &layerName) const override;

private:
    double hatchScale() const;

    SteelSectionChoice m_choice;
    steel::Size m_size;
    double  m_unit = 1.0;           // 도면 축척
    QString m_dimLayer, m_hatchLayer, m_hiddenLayer;
};

#endif // STEELSECTIONTOOL_H
