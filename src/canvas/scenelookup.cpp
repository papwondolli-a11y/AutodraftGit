#include "scenelookup.h"
#include "sceneextents.h"

#include <QGraphicsItem>
#include <QGraphicsScene>
#include <QPainterPath>
#include <algorithm>

namespace {

// 색인에서 근처 객체를 받아 오는 도구.
//   QGraphicsScene 에서 객체 하나하나의 색인을 쓰는 공개 함수는 collidingItems() 뿐이다. 그 함수는 근처
//   객체마다 "부딪히는가"를 물어보므로, 물어볼 때 객체를 받아 적기만 하고 아니라고 답한다.
class LookupProbe : public QGraphicsItem
{
public:
    explicit LookupProbe(const QRectF &rect) : m_rect(rect) {}
    QRectF boundingRect() const override { return m_rect; }
    void paint(QPainter *, const QStyleOptionGraphicsItem *, QWidget *) override {}
    bool collidesWithItem(const QGraphicsItem *other, Qt::ItemSelectionMode) const override
    {
        m_found.append(const_cast<QGraphicsItem *>(other));
        return false;
    }
    const QList<QGraphicsItem *> &found() const { return m_found; }

private:
    QRectF m_rect;
    mutable QList<QGraphicsItem *> m_found;     // 위에 있는 객체부터
};

// 객체가 영역에 걸리는가 (QGraphicsScene::items 와 같은 기준)
bool hits(const QGraphicsItem *item, const QRectF &rect, Qt::ItemSelectionMode mode)
{
    QRectF box = item->boundingRect();
    if (!box.width())                           // 폭·높이가 없는 선도 걸리게
        box.adjust(-0.00001, 0, 0.00001, 0);
    if (!box.height())
        box.adjust(0, -0.00001, 0, 0.00001);

    // 그립은 화면 확대와 상관없이 같은 크기라(ItemIgnoresTransformations) 변환을 따로 구한다
    const QTransform transform = item->flags().testFlag(QGraphicsItem::ItemIgnoresTransformations)
                                     ? item->deviceTransform(QTransform())
                                     : item->sceneTransform();
    const QRectF sceneBox = transform.mapRect(box);
    if (mode == Qt::ContainsItemShape || mode == Qt::ContainsItemBoundingRect) {
        if (rect == box || !rect.contains(sceneBox))
            return false;
    } else if (!rect.intersects(sceneBox)) {
        return false;
    }
    if (mode == Qt::ContainsItemBoundingRect || mode == Qt::IntersectsItemBoundingRect)
        return true;

    QPainterPath area;
    area.addRect(rect);
    return item->collidesWithPath(transform.inverted().map(area), mode);
}

bool transparent(const QGraphicsItem *item)
{
    return item->effectiveOpacity() < 0.001;
}

// 부모 안에 다 들어 있다고 표시된 묶음(블록)의 자식은 색인에 없으므로 묶음이 걸렸을 때 직접 본다
bool holdsChildren(const QGraphicsItem *item)
{
    return item->flags().testFlag(QGraphicsItem::ItemContainsChildrenInShape) ||
           item->flags().testFlag(QGraphicsItem::ItemClipsChildrenToShape);
}

bool insideHolder(const QGraphicsItem *item)
{
    for (const QGraphicsItem *p = item->parentItem(); p; p = p->parentItem()) {
        if (holdsChildren(p))
            return true;
    }
    return false;
}

bool behindParent(const QGraphicsItem *item)
{
    return item->flags().testFlag(QGraphicsItem::ItemStacksBehindParent);
}

// 걸린 객체를 아래에 있는 것부터 out 에 담는다
void collect(QGraphicsItem *item, const QRectF &rect, Qt::ItemSelectionMode mode, bool withChildren,
             QList<QGraphicsItem *> *out)
{
    if (!item->isVisible())
        return;
    const bool hit = hits(item, rect, mode);
    const bool closed = holdsChildren(item);
    if (closed && !hit)
        return;

    const QList<QGraphicsItem *> children =
        (closed || withChildren) ? item->childItems() : QList<QGraphicsItem *>();
    int i = 0;
    for (; i < children.size() && behindParent(children.at(i)); ++i)
        collect(children.at(i), rect, mode, true, out);
    if (hit && !transparent(item))
        out->append(item);
    for (; i < children.size(); ++i)
        collect(children.at(i), rect, mode, true, out);
}

// 색인은 장면 범위(기본 0~10,000)를 잘게 나눈 칸으로 되어 있고, 범위 밖의 객체는 가장자리 칸에 몰린다.
//   큰 건축 평면처럼 몰린 객체가 많으면 범위를 실제 도면에 맞춘다. 맞춘 뒤에는 밖에 남는 것이 없어 되풀이되지 않는다.
bool fitIndexToDrawing(QGraphicsScene *scene, const QList<QGraphicsItem *> &near)
{
    const int kCrowded = 100;
    if (near.size() < kCrowded)
        return false;
    const QRectF bounds = scene->sceneRect();
    int outside = 0;
    for (int i = 0; i < near.size() && outside < kCrowded; ++i) {
        if (!bounds.contains(near.at(i)->sceneBoundingRect().center()))
            ++outside;
    }
    if (outside < kCrowded)
        return false;
    scene->setSceneRect(SceneExtents::itemsRect(scene).adjusted(-100.0, -100.0, 100.0, 100.0));
    return true;
}

} // namespace

QList<QGraphicsItem *> SceneLookup::itemsIn(QGraphicsScene *scene, const QRectF &rect,
                                            Qt::ItemSelectionMode mode)
{
    QList<QGraphicsItem *> result;
    if (!scene)
        return result;

    // 색인 칸 경계에 걸친 객체를 놓치지 않게 조금 넓게 받아 온 뒤 정확히 가른다
    const QRectF wide = rect.adjusted(-0.01, -0.01, 0.01, 0.01);
    LookupProbe probe(wide);
    scene->collidingItems(&probe);
    fitIndexToDrawing(scene, probe.found());    // 다음 찾기부터 빨라짐

    const QList<QGraphicsItem *> &near = probe.found();
    for (int i = 0; i < near.size(); ++i) {
        if (insideHolder(near.at(i)))
            continue;                           // 블록의 그립: 아래에서 블록과 함께 담긴다
        const qsizetype first = result.size();
        collect(near.at(i), rect, mode, false, &result);
        std::reverse(result.begin() + first, result.end());     // 블록 안의 객체도 위에 있는 것부터
    }
#ifdef SCENELOOKUP_CHECK
    extern void sceneLookupCheck(const QGraphicsScene *, const QRectF &, Qt::ItemSelectionMode, const QList<QGraphicsItem *> &);
    sceneLookupCheck(scene, rect, mode, result);
#endif
    return result;
}

void SceneLookup::refresh(QGraphicsScene *scene)
{
    if (!scene)
        return;
    const QGraphicsScene::ItemIndexMethod method = scene->itemIndexMethod();
    scene->setItemIndexMethod(QGraphicsScene::NoIndex);
    scene->setItemIndexMethod(method);
}
