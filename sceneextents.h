#ifndef SCENEEXTENTS_H
#define SCENEEXTENTS_H

#include <QRectF>

class QGraphicsScene;

// 도면에 있는 객체 전체의 범위.
//   QGraphicsScene::itemsBoundingRect() 를 직접 쓰지 않고 이 함수를 쓴다:
//   선 객체의 사각에는 두께가 없어, 가로선·세로선만 있는 도면은 높이(폭)가 0 인 "빈" 범위가 된다.
//   그러면 전체 보기·인쇄·미리보기가 빈 도면으로 알고, 꽉 찬 인쇄에서는 가장자리 선이 반쯤 잘린다.
class SceneExtents
{
public:
    // 객체가 없으면 빈 사각, 있으면 사방으로 margin() 만큼 넓힌 범위
    static QRectF itemsRect(const QGraphicsScene *scene);

    // 범위 둘레의 여유 (도면 단위)
    static double margin();
};

#endif // SCENEEXTENTS_H
