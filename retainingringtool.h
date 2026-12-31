#ifndef RETAININGRINGTOOL_H
#define RETAININGRINGTOOL_H

#include "abstractboltplacementtool.h"
#include "retainingringdialog.h"

#include <QList>
#include <QPainterPath>
#include <QPointF>
#include <QString>

class QGraphicsItem;

// ─────────────────────────────────────────────────────────────────────────
// RetainingRingTool — C형 멈춤링 배치 툴 ("기계 Tools" 탭의 "리테이닝링", 명령 snapring)
//
//   1) 설정창(RetainingRingDialog): 축용/구멍용, 호칭, 축 끝 방향, 그릴 것
//   2) 조립 단면: 붙잡을 부품의 끝면 클릭 → 홈과 링 단면 배치 (방향을 "도면에서 지정"으로 하면 한 번 더 클릭)
//   3) 측면도·부품도: 놓을 자리를 각각 클릭
//   모두 놓으면 처음(조립 단면)으로 돌아가 같은 규격을 계속 놓을 수 있다.
//   이미 그려진 축·구멍의 선은 바꾸지 않는다.
// ─────────────────────────────────────────────────────────────────────────
class RetainingRingTool : public AbstractBoltPlacementTool {
    Q_OBJECT
public:
    explicit RetainingRingTool(QObject *parent = nullptr);

    void activate(MyGraphicsScene *scene) override;
    void mousePress(QPointF pos, Qt::MouseButton button) override;
    void mouseMove(QPointF pos) override;

    // 설정창 없이 배치 준비 (시험·자동화용). activate 와 같은 뒷부분을 쓴다
    bool prepare(MyGraphicsScene *scene, const RetainingRingOptions &o);

protected:
    QList<QGraphicsItem *> buildPlacementGeometry(double length, const QPointF &origin,
                                                  double angleDeg) const override;
    QPainterPath buildPlacementPreviewPath(double length, const QPointF &origin, double angleDeg) const override;
    QString positionPromptText() const override;
    QString toolMacroLabel() const override;
    bool customLayerFor(QGraphicsItem *item, QString &layerName) const override;
    void afterPlacement(const QList<QGraphicsItem *> &items, const QPointF &origin, double angleDeg) override;

private:
    enum View { SectionView, SideView, PartView };

    View   currentView() const { return m_views.at(m_viewIndex); }
    bool   needsAngle() const;                  // 지금 그림이 방향 클릭을 더 받아야 하는지
    double fixedAngle() const;                  // 설정창에서 고른 방향 (needsAngle() 이 false 일 때)
    // 방향 각을 그림 회전과 좌우로 나눈다 — 왼쪽 방향은 돌리지 않고 좌우만 뒤집어 '위쪽 모서리'가 위에 남는다
    static void splitAngle(double angleDeg, double &rotDeg, int &dir);
    QPointF axisPoint() const;                  // 클릭한 점에서 본 축선의 위치 (로컬)
    double  hatchScale() const;

    RetainingRingOptions m_opt;
    RetainingRingSize    m_ring;
    QList<View> m_views;
    int     m_viewIndex = 0;
    double  m_dimGap = 8.0, m_dimStep = 8.0;    // 도면 축척을 곱한 값
    QString m_dimLayer, m_hatchLayer;
};

#endif // RETAININGRINGTOOL_H
