#ifndef SLOTCUT_H
#define SLOTCUT_H

#include <QPainterPath>
#include <QPointF>
#include <QString>

class IAppContext;
class MyGraphicsScene;

// ─────────────────────────────────────────────────────────────────────────────
// SlotCut — 그리기 탭 장공·장공2 로 그린 장공을 그 자리의 부품에 관통시킨다 (3D 기계용)
//
//   새 방식을 만들지 않고 돌출 도구의 "파내기 + 관통" 기록으로 넣는다.
//     판 정면 = 앞뒤(Z)로 관통, 판의 측면도·평면도·보조 투상도 = 그 면에서 반대쪽까지,
//     회전체 측면도 = 축 방향으로 관통
//   장공 가운데가 부품 밖이면 아무것도 하지 않는다 (그냥 2D 도형).
//   장공을 먼저 그리고 바깥 공간을 나중에 돌출하면 장공은 돌출 규칙대로 관통 구멍이 된다.
// ─────────────────────────────────────────────────────────────────────────────
class SlotCut {
public:
    // slot = 도면에 이미 넣은 장공 외형, inside = 장공 안쪽의 점.
    //   장공을 넣은 실행 취소 묶음(beginMacro ~ endMacro) 안에서 부른다 → 장공과 함께 취소된다.
    //   반환 = 관통시킨 부품 이름 (없으면 빈 글자)
    static QString apply(IAppContext *ctx, MyGraphicsScene *scene, const QPainterPath &slot, const QPointF &inside);
};

#endif // SLOTCUT_H
