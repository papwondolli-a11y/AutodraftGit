#ifndef WASHERTOOL_H
#define WASHERTOOL_H

#include "abstractboltplacementtool.h"
#include "boltgeometry.h"
#include "mechpartstandards.h"

#include <QList>
#include <QPainterPath>
#include <QPointF>
#include <QString>

class QGraphicsItem;

// ─────────────────────────────────────────────────────────────────────────
// WasherTool — 평와셔·스프링 와셔 배치 툴 ("기계 Tools" 탭의 "와셔")
//
// 입면도는 psps.lsp(= BOLTNUT.LSP 의 "U" 옵션)의 pw / sw 를 이식한 것이고, 평면도("측면"
// 체크박스)는 원본에 없어 볼트·너트와 같은 배치로 추가했다.
// 배치 흐름과 레이어·undo 처리는 볼트·너트 툴과 같은 AbstractBoltPlacementTool 이 맡는다.
//
// 와셔에는 나사가 없으므로 베이스의 "골지름선 레이어" 자리를 숨은선(입면도의 구멍 선) 레이어로 쓴다.
//
// 로컬 좌표계(너트와 같음): 원점 = 와셔 아랫면 중심, +v = 두께 방향 = 사용자가 지정하는 방향, u = 폭 방향.
// ─────────────────────────────────────────────────────────────────────────
class WasherTool : public AbstractBoltPlacementTool {
    Q_OBJECT
public:
    explicit WasherTool(QObject *parent = nullptr);

    void activate(MyGraphicsScene *scene) override;

    // 로컬 선분. includeCenterline = 중심선(입면도 + 평면도 십자선), includeSide = 평면도
    static QList<BoltSegment> buildLocalSegments(const WasherSize &size, WasherType type,
                                                 bool includeCenterline, bool includeSide);
    // 기준점(origin)/각도(angleDeg)로 배치한 실제 도형 목록. 레이어와 펜은 베이스 클래스가 정한다.
    static QList<QGraphicsItem *> buildGeometry(const WasherSize &size, WasherType type,
                                                const QPointF &origin, double angleDeg,
                                                bool includeCenterline = true, bool includeSide = true);
    // 같은 형상의 고스트 미리보기
    static QPainterPath buildWorldPath(const WasherSize &size, WasherType type,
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
    WasherSize m_size;                        // 선택된 호칭 규격
    WasherType m_type = WasherType::Plain;    // 평와셔 / 스프링 와셔
};

#endif // WASHERTOOL_H
