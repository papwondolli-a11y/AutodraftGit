#ifndef SCENELOOKUP_H
#define SCENELOOKUP_H

#include <QList>
#include <QRectF>
#include <Qt>

class QGraphicsItem;
class QGraphicsScene;

// 작은 영역의 객체 찾기 (스냅·객체 고르기처럼 마우스가 움직일 때마다 부르는 곳용).
//   scene->items(영역) 은 레이어 묶음부터 자식을 하나씩 훑어 객체 수만큼 느려진다.
//   여기서는 Qt 가 객체마다 만들어 둔 위치 색인을 바로 써서 근처 객체만 본다. 결과와 순서는 같다.
//
//   ⚠ 색인은 객체가 prepareGeometryChange() 로 알려야 새로 고쳐진다. 새 객체 종류의 모양·크기를 바꾸는
//     함수는 반드시 먼저 그것을 불러야 한다. 도면 축척처럼 한꺼번에 여러 객체의 크기를 바꾸는 값은
//     refresh() 로 색인을 새로 만들게 한다.
class SceneLookup
{
public:
    // scene->items(rect, mode) 와 같은 결과 (위에 있는 객체부터)
    //   단, 고른 블록의 그립은 드물게 다를 수 있으므로 그립을 찾는 데에는 쓰지 않는다 (SelectTool 은 items() 사용)
    static QList<QGraphicsItem *> itemsIn(QGraphicsScene *scene, const QRectF &rect,
                                          Qt::ItemSelectionMode mode = Qt::IntersectsItemShape);

    // 위치 색인을 버리고 새로 만들게 함
    static void refresh(QGraphicsScene *scene);
};

#endif // SCENELOOKUP_H
