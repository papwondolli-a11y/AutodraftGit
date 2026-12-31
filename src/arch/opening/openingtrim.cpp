#include "openingtrim.h"

#include "cadcommands.h"
#include "caditem.h"
#include "lineitem.h"
#include "multilinedata.h"
#include "mygraphicsscene.h"
#include "planarchdata.h"

#include <QPointF>
#include <QUndoStack>
#include <algorithm>
#include <cmath>

namespace {

// 이보다 벽과 나란하면(약 18도 이내) 벽선으로 본다. 벽을 조금 비스듬히 찍어도 벽이 끊기도록 여유를 둔 값
const double kParallelDot = 0.95;
// 벽 두께 범위를 판정할 때의 여유 (mm)
const double kDepthTol = 10.0;
const double kEps = 1e-6;

// 개구부 로컬 좌표계
struct Frame {
    double ox, oy, c, s;
    QPointF toLocal(const MyVector &p) const
    {
        const double dx = p.x - ox, dy = p.y - oy;
        return QPointF(dx * c + dy * s, dy * c - dx * s);
    }
    MyVector toWorld(double lx, double ly) const
    {
        return MyVector(ox + lx * c - ly * s, oy + lx * s + ly * c);
    }
};

// 로컬 선분 a → b 위에서 X = x 인 점의 Y (수직선이면 a 의 Y)
double yAt(const QPointF &a, const QPointF &b, double x)
{
    const double span = b.x() - a.x();
    return std::fabs(span) > 1e-9 ? a.y() + (x - a.x()) / span * (b.y() - a.y()) : a.y();
}

// 잘린 조각: 레이어·색·펜은 원래 선 그대로
LineItem *makePiece(const LineItem *src, const MyVector &a, const MyVector &b)
{
    LineItem *piece = new LineItem(a, b);
    piece->setLayerName(src->layerName());
    piece->copyColorFrom(src);
    piece->setPen(src->pen());
    return piece;
}

} // namespace

bool OpeningTrim::isInsideBlock(const QGraphicsItem *item)
{
    // 도면에 직접 놓인 객체의 부모는 레이어 묶음이다. 부모가 CAD 객체면 블록 안이다
    return item && dynamic_cast<const CadItem *>(item->parentItem()) != nullptr;
}

QList<LineItem *> OpeningTrim::generalLines(MyGraphicsScene *scene, const QString &excludeLayer)
{
    QList<LineItem *> out;
    if (!scene)
        return out;
    const QList<QGraphicsItem *> all = scene->items();
    for (int i = 0; i < all.size(); ++i) {
        LineItem *li = dynamic_cast<LineItem *>(all.at(i));
        if (!li || isInsideBlock(li))
            continue;
        if (!li->data(ML_DATA_GROUP_ID).toString().isEmpty())
            continue;                                       // 다중선은 도구가 따로 자른다
        if (!li->data(PD_DATA_GROUP_ID).toString().isEmpty())
            continue;                                       // 다른 문·창의 선
        if (!excludeLayer.isEmpty() && li->layerName() == excludeLayer)
            continue;
        out << li;
    }
    return out;
}

void OpeningTrim::trimGeneralLines(MyGraphicsScene *scene, const QList<LineItem *> &candidates,
                                   double ox, double oy, double c, double s,
                                   double width, double yLow, double yHigh,
                                   QUndoStack *stack)
{
    if (!scene || !stack)
        return;

    const Frame frame = {ox, oy, c, s};
    for (int i = 0; i < candidates.size(); ++i) {
        LineItem *li = candidates.at(i);
        if (!li || !li->scene())
            continue;                                       // 이미 도면에서 빠진 선

        const MyLine ln = li->getLine();
        QPointF a = frame.toLocal(ln.start);
        QPointF b = frame.toLocal(ln.end);
        const bool swapped = a.x() > b.x();                 // a 가 왼쪽이 되게
        if (swapped)
            std::swap(a, b);

        if (b.x() <= kEps || a.x() >= width - kEps)
            continue;                                       // 개구부 너비 밖

        // 개구부 너비 안에 든 부분의 Y 범위 (수직선이면 선 전체)
        double y1 = a.y(), y2 = b.y();
        if (b.x() - a.x() > 1e-9) {
            y1 = yAt(a, b, std::max(a.x(), 0.0));
            y2 = yAt(a, b, std::min(b.x(), width));
        }
        const double yMin = std::min(y1, y2), yMax = std::max(y1, y2);
        if (yMax < yLow - kDepthTol || yMin > yHigh + kDepthTol)
            continue;                                       // 벽 두께 밖의 선

        // 벽과 나란하지 않은 선은 벽 두께 안에 완전히 든 것(벽 끝 마감선 등)만 자른다.
        //   두께 밖으로 나가면 벽을 가로지르는 축선·다른 벽이므로 그대로 둔다
        const double len = std::hypot(b.x() - a.x(), b.y() - a.y());
        if (len < 1e-9)
            continue;
        const bool parallel = (b.x() - a.x()) / len >= kParallelDot;
        const bool inside = yMin >= yLow - kDepthTol && yMax <= yHigh + kDepthTol;
        if (!parallel && !inside)
            continue;

        const bool leftOut = a.x() < -kEps;                 // 개구부 왼쪽으로 남는 부분이 있음
        const bool rightOut = b.x() > width + kEps;         // 오른쪽으로 남는 부분이 있음
        const MyVector left = swapped ? ln.end : ln.start;
        const MyVector right = swapped ? ln.start : ln.end;
        const MyVector cutLeft = frame.toWorld(0.0, yAt(a, b, 0.0));
        const MyVector cutRight = frame.toWorld(width, yAt(a, b, width));

        if (!leftOut && !rightOut) {
            stack->push(new RemoveEntityCommand(scene, li));
        } else if (leftOut && rightOut) {
            LineItem *lp = makePiece(li, left, cutLeft);
            LineItem *rp = makePiece(li, cutRight, right);
            stack->push(new RemoveEntityCommand(scene, li));
            stack->push(new AddEntityCommand(scene, lp));
            stack->push(new AddEntityCommand(scene, rp));
        } else if (leftOut) {
            // 오른쪽 끝만 개구부 안 → 그 끝을 왼쪽 경계로 당긴다
            stack->push(new ExtendEntityCommand(li, right.toPointF(), cutLeft.toPointF(), swapped));
        } else {
            // 왼쪽 끝만 개구부 안 → 그 끝을 오른쪽 경계로 민다
            stack->push(new ExtendEntityCommand(li, left.toPointF(), cutRight.toPointF(), !swapped));
        }
    }
}
