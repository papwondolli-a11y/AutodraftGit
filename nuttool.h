#ifndef NUTTOOL_H
#define NUTTOOL_H

#include "abstractboltplacementtool.h"
#include "boltgeometry.h"
#include "mechpartstandards.h"

#include <QList>
#include <QPainterPath>
#include <QPointF>
#include <QString>

class QGraphicsItem;

// ─────────────────────────────────────────────────────────────────────────
// NutTool — 육각너트 1종·2종 배치 툴 ("기계 Tools" 탭의 "너트")
//
// hnut.lsp(1종: 윗면만 모따기) / hnut2.lsp(2종: 양면 모따기) 를 이식한 것.
// 클릭 → 방향 지정 → 배치 흐름, 외형선/골지름선/중심선 레이어 배치, undo 묶음은
// 볼트 툴과 같은 AbstractBoltPlacementTool 이 처리한다. 여기서는 형상만 계산한다.
//
// 로컬 좌표계: 원점 = 너트 자리면(아랫면) 중심 (Lisp "Pick nut lower center"),
//   +v = 자리면에서 윗면으로 가는 방향 = 사용자가 지정하는 방향(볼트 끝단 쪽), u = 폭 방향.
//   Lisp 의 (X, Y) 가 그대로 (u, v) 다 — 볼트 툴의 fromLisp() 처럼 뒤집지 않는다.
// ─────────────────────────────────────────────────────────────────────────
class NutTool : public AbstractBoltPlacementTool {
    Q_OBJECT
public:
    explicit NutTool(QObject *parent = nullptr);

    void activate(MyGraphicsScene *scene) override;

    // 로컬 형상. includeCenterline = 중심선(입면도 + 평면도 십자선), includeSide = 평면도("측면" 체크박스)
    static QList<BoltSegment>    buildLocalSegments(const HexNutSize &size, HexNutType type,
                                                    bool includeCenterline, bool includeSide);
    static QList<BoltArcSpec>    buildLocalArcs(const HexNutSize &size, HexNutType type);
    static QList<BoltCircleSpec> buildLocalCircles(const HexNutSize &size, bool includeSide);

    // 기준점(origin)/각도(angleDeg)로 배치한 실제 도형 목록. 레이어와 펜은 베이스 클래스가 정한다.
    static QList<QGraphicsItem *> buildGeometry(const HexNutSize &size, HexNutType type,
                                                const QPointF &origin, double angleDeg,
                                                bool includeCenterline = true, bool includeSide = true);
    // 같은 형상의 고스트 미리보기
    static QPainterPath buildWorldPath(const HexNutSize &size, HexNutType type,
                                       const QPointF &origin, double angleDeg,
                                       bool includeCenterline = true, bool includeSide = true);

protected:
    QList<QGraphicsItem *> buildPlacementGeometry(double length, const QPointF &origin,
                                                  double angleDeg) const override;
    QPainterPath buildPlacementPreviewPath(double length, const QPointF &origin,
                                           double angleDeg) const override;
    QString positionPromptText() const override;
    QString toolMacroLabel() const override;

private:
    // 평면도 중심 (Lisp s1)
    static QPointF planCenter(const HexNutSize &size);

    HexNutSize m_size;                      // 선택된 호칭경 규격
    HexNutType m_type = HexNutType::Type1;  // 1종 / 2종
};

#endif // NUTTOOL_H
