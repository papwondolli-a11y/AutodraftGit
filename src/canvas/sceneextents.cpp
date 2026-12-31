#include "sceneextents.h"

#include <QGraphicsScene>

double SceneExtents::margin()
{
    // 예전에는 객체마다 숨어 있던 그립(6x6)이 범위를 3 씩 넓혔다. 전체 보기·인쇄 배율이 달라지지 않게 같은 값을 쓴다.
    return 3.0;
}

QRectF SceneExtents::itemsRect(const QGraphicsScene *scene)
{
    if (!scene)
        return QRectF();
    const QRectF rect = scene->itemsBoundingRect();
    if (rect.isNull())
        return QRectF();                                // 객체 없음
    const double m = margin();
    return rect.adjusted(-m, -m, m, m);
}
