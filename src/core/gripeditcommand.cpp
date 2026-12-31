#include "gripeditcommand.h"
#include "caditem.h"
#include "holeitem.h"
#include "holesymlink.h"
#include "leaderitem.h"

#include <QGraphicsScene>
#include <QObject>

GripEditCommand::GripEditCommand(const QList<CadItem *> &items, QUndoCommand *parent)
    : QUndoCommand(parent), m_items(items) {
    setText(QObject::tr("그립 편집"));
    for (int i = 0; i < m_items.size(); ++i)
        m_before.append(m_items.at(i)->clone());
}

GripEditCommand::~GripEditCommand() {
    qDeleteAll(m_before);
    qDeleteAll(m_after);
}

QList<CadItem *> GripEditCommand::affectedItems(CadItem *item) {
    QList<CadItem *> result;
    if (!item)
        return result;
    result.append(item);

    const HoleItem *hole = dynamic_cast<const HoleItem *>(item);
    if (!hole)
        return result;

    // 대칭 짝 구멍과 그 중심선 — HoleSymLink::afterPropertyChange 가 함께 바꾼다
    const QList<HoleItem *> mates = HoleSymLink::partners(hole);
    for (int i = 0; i < mates.size(); ++i) {
        result.append(mates.at(i));
        const QList<QGraphicsItem *> lines = HoleSymLink::centerLines(mates.at(i));
        for (int k = 0; k < lines.size(); ++k) {
            CadItem *line = dynamic_cast<CadItem *>(lines.at(k));
            if (line && !result.contains(line))
                result.append(line);
        }
    }

    // 구멍 콜아웃 — 지름이 바뀌면 글자가 함께 바뀐다
    if (hole->scene()) {
        const QList<QGraphicsItem *> all = hole->scene()->items();
        for (int i = 0; i < all.size(); ++i) {
            LeaderItem *leader = dynamic_cast<LeaderItem *>(all.at(i));
            if (leader && !leader->leaderData().holeIds.isEmpty())
                result.append(leader);
        }
    }
    return result;
}

void GripEditCommand::captureAfter() {
    qDeleteAll(m_after);
    m_after.clear();
    for (int i = 0; i < m_items.size(); ++i)
        m_after.append(m_items.at(i)->clone());
}

void GripEditCommand::apply(const QList<CadItem *> &shapes) {
    for (int i = 0; i < m_items.size() && i < shapes.size(); ++i)
        m_items.at(i)->copyShapeFrom(shapes.at(i));
}

void GripEditCommand::undo() {
    apply(m_before);
}

void GripEditCommand::redo() {
    if (m_firstRedo) {
        m_firstRedo = false;
        return;
    }
    apply(m_after);
}
