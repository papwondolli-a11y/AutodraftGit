#include "holesectionfollow.h"

#include "cadcommands.h"
#include "caditem.h"
#include "holedata.h"
#include "mechpartdata.h"
#include "mygraphicsscene.h"
#include "mymath.h"

#include <QSet>
#include <QUndoStack>
#include <cmath>

namespace {

double num(const QGraphicsItem *item, int key)
{
    return item->data(key).toDouble();
}

bool isSectionLine(const QGraphicsItem *item)
{
    return !item->data(HOLE_SECTION_GROUP_ID).toString().isEmpty() && item->data(MECH_VIEW_ID).toString().isEmpty();
}

// 같은 구멍의 단면이 여러 곳에 있을 수 있어 자리·방향까지 넣어 단면 하나를 가린다 (HoleSync 와 같은 묶음)
QString sectionKey(const QGraphicsItem *item)
{
    return QStringLiteral("%1|%2|%3|%4|%5")
        .arg(item->data(HOLE_SECTION_GROUP_ID).toString())
        .arg(num(item, HOLE_SECTION_TOP_X), 0, 'f', 4)
        .arg(num(item, HOLE_SECTION_TOP_Y), 0, 'f', 4)
        .arg(num(item, HOLE_SECTION_DIR_X), 0, 'f', 4)
        .arg(num(item, HOLE_SECTION_DIR_Y), 0, 'f', 4);
}

void setTop(ItemDataCommand *cmd, QGraphicsItem *item, const MyVector &top)
{
    cmd->add(item, HOLE_SECTION_TOP_X, top.x);
    cmd->add(item, HOLE_SECTION_TOP_Y, top.y);
}

void setDir(ItemDataCommand *cmd, QGraphicsItem *item, const MyVector &dir)
{
    cmd->add(item, HOLE_SECTION_DIR_X, dir.x);
    cmd->add(item, HOLE_SECTION_DIR_Y, dir.y);
}

MyVector topOf(const QGraphicsItem *item)
{
    return MyVector(num(item, HOLE_SECTION_TOP_X), num(item, HOLE_SECTION_TOP_Y));
}

MyVector dirOf(const QGraphicsItem *item)
{
    return MyVector(num(item, HOLE_SECTION_DIR_X), num(item, HOLE_SECTION_DIR_Y));
}

} // namespace

QList<QGraphicsItem *> HoleSectionFollow::wholeSections(MyGraphicsScene *scene, const QList<CadItem *> &items)
{
    QList<QGraphicsItem *> out;
    if (!scene)
        return out;
    QSet<QString> keys;
    QSet<const QGraphicsItem *> picked;
    for (int i = 0; i < items.size(); ++i) {
        if (!items.at(i))
            continue;
        picked.insert(items.at(i));
        if (isSectionLine(items.at(i)))
            keys.insert(sectionKey(items.at(i)));
    }
    if (keys.isEmpty())
        return out;                     // 구멍 단면이 없으면 도면을 훑지 않는다

    // 고르지 않은 선이 하나라도 보이면 단면을 통째로 고른 것이 아니다
    QList<QGraphicsItem *> lines;
    const QList<QGraphicsItem *> all = scene->items();
    for (int i = 0; i < all.size(); ++i) {
        if (!isSectionLine(all.at(i)))
            continue;
        const QString key = sectionKey(all.at(i));
        if (!keys.contains(key))
            continue;
        if (all.at(i)->isVisible() && !picked.contains(all.at(i)))
            keys.remove(key);
        else
            lines << all.at(i);
    }
    for (int i = 0; i < lines.size(); ++i)
        if (keys.contains(sectionKey(lines.at(i))))
            out << lines.at(i);
    return out;
}

void HoleSectionFollow::moved(const QList<QGraphicsItem *> &lines, const MyVector &delta, QUndoStack *undo)
{
    ItemDataCommand *cmd = new ItemDataCommand();
    for (int i = 0; i < lines.size(); ++i)
        setTop(cmd, lines.at(i), topOf(lines.at(i)) + delta);
    ItemDataCommand::apply(cmd, undo);
}

void HoleSectionFollow::rotated(const QList<QGraphicsItem *> &lines, const MyVector &base, double angleDeg,
                                QUndoStack *undo)
{
    ItemDataCommand *cmd = new ItemDataCommand();
    for (int i = 0; i < lines.size(); ++i) {
        setTop(cmd, lines.at(i), MyMath::rotatePoint(topOf(lines.at(i)), base, angleDeg));
        setDir(cmd, lines.at(i), MyMath::rotatePoint(dirOf(lines.at(i)), MyVector(0.0, 0.0), angleDeg));
    }
    ItemDataCommand::apply(cmd, undo);
}

void HoleSectionFollow::mirrored(const QList<QGraphicsItem *> &lines, const MyVector &p1, const MyVector &p2,
                                 QUndoStack *undo)
{
    if (std::hypot(p2.x - p1.x, p2.y - p1.y) < 1e-9)
        return;
    ItemDataCommand *cmd = new ItemDataCommand();
    for (int i = 0; i < lines.size(); ++i) {
        const MyVector top = topOf(lines.at(i));
        const MyVector newTop = MyMath::reflectPoint(top, p1, p2);
        setTop(cmd, lines.at(i), newTop);
        setDir(cmd, lines.at(i), MyMath::reflectPoint(top + dirOf(lines.at(i)), p1, p2) - newTop);
    }
    ItemDataCommand::apply(cmd, undo);
}

void HoleSectionFollow::scaled(const QList<QGraphicsItem *> &lines, const MyVector &base, double factor, QUndoStack *undo)
{
    if (MyMath::isZero(factor))
        return;
    ItemDataCommand *cmd = new ItemDataCommand();
    for (int i = 0; i < lines.size(); ++i) {
        const MyVector top = topOf(lines.at(i));
        setTop(cmd, lines.at(i), base + (top - base) * factor);
        if (factor < 0.0)               // 음수 배율 = 점대칭 → 깊이 방향도 반대
            setDir(cmd, lines.at(i), dirOf(lines.at(i)) * -1.0);
        cmd->add(lines.at(i), HOLE_SECTION_MATERIAL_THICKNESS,
                 num(lines.at(i), HOLE_SECTION_MATERIAL_THICKNESS) * std::fabs(factor));
    }
    ItemDataCommand::apply(cmd, undo);
}
