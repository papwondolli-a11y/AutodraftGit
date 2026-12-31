#ifndef KEYTOOL_H
#define KEYTOOL_H

#include "abstractboltplacementtool.h"
#include "boltgeometry.h"
#include "mechpartstandards.h"

#include <QList>
#include <QPainterPath>
#include <QPointF>
#include <QString>

class QGraphicsItem;

// ─────────────────────────────────────────────────────────────────────────
// KeyTool — 평행키·반달키 배치 툴 ("기계 Tools" 탭의 "키")
//
// 키 부품 자체를 그린다 (KEY*.LSP 는 키홈을 그리는 프로그램이라 형상은 쓰지 않고, 치수 파일
// KEY.DAT / KE3.DAT 의 호칭과 적용 축지름만 규격표에 썼다). 축의 키홈은 축 도구가 그린다.
// 배치 흐름과 레이어·undo 처리는 볼트·너트·와셔와 같은 AbstractBoltPlacementTool 이 맡는다.
//
// 로컬 좌표계: +v = 키 길이 방향 = 사용자가 지정하는 방향, u = 진행 방향의 오른쪽.
//   윗면(b x L)          원점 = 키 한쪽 끝의 폭 중앙
//   옆면(h x L) 평행키   원점 = 바닥 모서리 끝. 키는 진행 방향의 왼쪽(-u)에 선다 → 오른쪽으로 그으면 위로
//   옆면(h x L) 반달키   원점 = 둥근 바닥의 가장 낮은 점
// ─────────────────────────────────────────────────────────────────────────
class KeyTool : public AbstractBoltPlacementTool {
    Q_OBJECT
public:
    explicit KeyTool(QObject *parent = nullptr);

    void activate(MyGraphicsScene *scene) override;

    // 기준점(origin)/각도(angleDeg)로 배치한 실제 도형 목록. 레이어와 펜은 베이스 클래스가 정한다.
    //   length 는 평행키에만 쓰인다 (반달키 길이는 지름과 높이로 정해진다).
    static QList<QGraphicsItem *> buildGeometry(const KeySize &size, KeyType type, KeyView view, double length,
                                                const QPointF &origin, double angleDeg,
                                                bool includeCenterline = true, bool includeSide = true);
    // 같은 형상의 고스트 미리보기
    static QPainterPath buildWorldPath(const KeySize &size, KeyType type, KeyView view, double length,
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
    KeySize m_size;                          // 선택된 호칭 규격
    KeyType m_type = KeyType::BothRound;     // 키 종류
    KeyView m_view = KeyView::Top;           // 윗면 / 옆면
};

#endif // KEYTOOL_H
