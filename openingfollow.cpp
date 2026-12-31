#include "openingfollow.h"

#include "caditem.h"
#include "mygraphicsscene.h"
#include "mymath.h"
#include "openingheights.h"
#include "planarchdata.h"
#include "plandoortool.h"
#include "scenesymbolregistry.h"

#include <QSet>
#include <QUndoStack>
#include <QtMath>
#include <cmath>

namespace {

double num(const SymbolInfo &info, const char *key)
{
    return info.props.value(QLatin1String(key)).toDouble();
}

double normalizedAngle(double deg)
{
    const double a = std::fmod(deg, 360.0);
    return a < 0.0 ? a + 360.0 : a;
}

void setOrigin(SymbolInfo &info, const MyVector &o)
{
    info.props[QStringLiteral("ox")] = o.x;
    info.props[QStringLiteral("oy")] = o.y;
}

// 처음 놓은 자리를 기억해 둔다. 문만 옮기고 벽은 둔 경우, 지울 때 이 자리의 벽을 이어 준다
void rememberHome(SymbolInfo &info)
{
    if (info.props.contains(QStringLiteral("HomeOx")))
        return;
    info.props[QStringLiteral("HomeOx")] = num(info, "ox");
    info.props[QStringLiteral("HomeOy")] = num(info, "oy");
    info.props[QStringLiteral("HomeAngle")] = num(info, "angleDeg");
    info.props[QStringLiteral("HomeTrimYLow")] = num(info, "trimYLow");
    info.props[QStringLiteral("HomeTrimYHigh")] = num(info, "trimYHigh");
    info.props[QStringLiteral("HomeWidth")] =
        num(info, OpeningHeights::isWindowType(info.type) ? "W" : "H");
}

// 대칭하면 벽 두께 방향이 뒤집힌다: [low, high] → [-high, -low]
void flipRange(SymbolInfo &info, const char *lowKey, const char *highKey)
{
    const double low = num(info, lowKey), high = num(info, highKey);
    info.props[QLatin1String(lowKey)] = -high;
    info.props[QLatin1String(highKey)] = -low;
}

void push(SceneSymbolRegistry *reg, const QString &id, const SymbolInfo &oldInfo, const SymbolInfo &info,
          QUndoStack *undo)
{
    if (undo)
        undo->push(new UpdateRegistryCommand(reg, id, oldInfo, info));
    else
        reg->registerSymbol(id, info);
}

} // namespace

QStringList OpeningFollow::wholeOpenings(MyGraphicsScene *scene, const QList<CadItem *> &items)
{
    QStringList out;
    if (!scene || !scene->symbolRegistry())
        return out;
    SceneSymbolRegistry *reg = scene->symbolRegistry();

    QSet<QString> found;
    QSet<const QGraphicsItem *> picked;
    for (int i = 0; i < items.size(); ++i) {
        if (!items.at(i))
            continue;
        picked.insert(items.at(i));
        const QString id = items.at(i)->data(PD_DATA_GROUP_ID).toString();
        if (!id.isEmpty() && !found.contains(id) && reg->hasSymbol(id) &&
            OpeningHeights::isOpeningType(reg->symbolInfo(id).type))
            found.insert(id);
    }
    if (found.isEmpty())
        return out;                     // 문·창이 없으면 도면을 훑지 않는다

    // 고르지 않은 선이 하나라도 보이면 문을 통째로 고른 것이 아니다
    //   (꺼진 레이어의 선은 고를 수 없으므로 따지지 않는다)
    const QList<QGraphicsItem *> all = scene->items();
    for (int i = 0; i < all.size(); ++i) {
        const QString id = all.at(i)->data(PD_DATA_GROUP_ID).toString();
        if (!id.isEmpty() && found.contains(id) && all.at(i)->isVisible() && !picked.contains(all.at(i)))
            found.remove(id);
    }
    out = found.values();
    out.sort();
    return out;
}

void OpeningFollow::moved(MyGraphicsScene *scene, const QStringList &ids, const MyVector &delta, QUndoStack *undo)
{
    if (!scene)
        return;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    for (int i = 0; i < ids.size(); ++i) {
        const SymbolInfo oldInfo = reg->symbolInfo(ids.at(i));
        SymbolInfo info = oldInfo;
        rememberHome(info);
        setOrigin(info, MyVector(num(oldInfo, "ox") + delta.x, num(oldInfo, "oy") + delta.y));
        push(reg, ids.at(i), oldInfo, info, undo);
    }
}

void OpeningFollow::rotated(MyGraphicsScene *scene, const QStringList &ids, const MyVector &base, double angleDeg,
                            QUndoStack *undo)
{
    if (!scene)
        return;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    for (int i = 0; i < ids.size(); ++i) {
        const SymbolInfo oldInfo = reg->symbolInfo(ids.at(i));
        SymbolInfo info = oldInfo;
        rememberHome(info);
        setOrigin(info, MyMath::rotatePoint(MyVector(num(oldInfo, "ox"), num(oldInfo, "oy")), base, angleDeg));
        info.props[QStringLiteral("angleDeg")] = normalizedAngle(num(oldInfo, "angleDeg") + angleDeg);
        push(reg, ids.at(i), oldInfo, info, undo);
    }
}

void OpeningFollow::mirrored(MyGraphicsScene *scene, const QStringList &ids, const MyVector &p1, const MyVector &p2,
                             QUndoStack *undo)
{
    if (!scene || std::hypot(p2.x - p1.x, p2.y - p1.y) < 1e-9)
        return;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const double axisDeg = qRadiansToDegrees(std::atan2(p2.y - p1.y, p2.x - p1.x));
    for (int i = 0; i < ids.size(); ++i) {
        const SymbolInfo oldInfo = reg->symbolInfo(ids.at(i));
        SymbolInfo info = oldInfo;
        rememberHome(info);
        setOrigin(info, MyMath::reflectPoint(MyVector(num(oldInfo, "ox"), num(oldInfo, "oy")), p1, p2));
        // 벽 방향은 대칭축에 대해 접히고, 두께 방향은 뒤집힌다
        info.props[QStringLiteral("angleDeg")] = normalizedAngle(2.0 * axisDeg - num(oldInfo, "angleDeg"));
        info.props[QStringLiteral("flipY")] = oldInfo.props.value(QStringLiteral("flipY")).toInt() ? 0 : 1;
        flipRange(info, "trimYLow", "trimYHigh");
        // 공간벽 마감 연결선의 두께 방향 자리도 같은 좌표계
        const char *const connKeys[4] = {"SpaceConnLyAL", "SpaceConnLyBL", "SpaceConnLyAR", "SpaceConnLyBR"};
        for (int k = 0; k < 4; ++k)
            if (info.props.contains(QLatin1String(connKeys[k])))
                info.props[QLatin1String(connKeys[k])] = -num(oldInfo, connKeys[k]);
        push(reg, ids.at(i), oldInfo, info, undo);
    }
}

void OpeningFollow::scaled(MyGraphicsScene *scene, const QStringList &ids, const MyVector &base, double factor,
                           QUndoStack *undo)
{
    if (!scene || MyMath::isZero(factor))
        return;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    // 평면 치수로 쓰는 값들 (3D 높이는 평면 축척과 무관하므로 두지 않음)
    const char *const lengthKeys[] = {
        "H", "H1", "H2", "W", "V", "D1", "D2", "SashW",
        "Win1", "Win2", "Win3", "Win4", "Win5", "Win6", "Win7",
        "trimYLow", "trimYHigh", "wallNearLy", "wallFarLy", "SpaceExtL", "SpaceExtR",
        "SpaceConnLyAL", "SpaceConnLyBL", "SpaceConnLyAR", "SpaceConnLyBR"};
    const int keyCount = int(sizeof(lengthKeys) / sizeof(lengthKeys[0]));
    for (int i = 0; i < ids.size(); ++i) {
        const SymbolInfo oldInfo = reg->symbolInfo(ids.at(i));
        SymbolInfo info = oldInfo;
        rememberHome(info);
        setOrigin(info, MyVector(base.x + (num(oldInfo, "ox") - base.x) * factor,
                                 base.y + (num(oldInfo, "oy") - base.y) * factor));
        if (factor < 0.0)               // 음수 배율 = 점대칭 = 180도 회전
            info.props[QStringLiteral("angleDeg")] = normalizedAngle(num(oldInfo, "angleDeg") + 180.0);
        for (int k = 0; k < keyCount; ++k)
            if (info.props.contains(QLatin1String(lengthKeys[k])))
                info.props[QLatin1String(lengthKeys[k])] = num(oldInfo, lengthKeys[k]) * std::fabs(factor);
        push(reg, ids.at(i), oldInfo, info, undo);
    }
}

void OpeningFollow::restoreWall(MyGraphicsScene *scene, const SymbolInfo &info, double width, QUndoStack *undo)
{
    const QString wallId = info.props.value(QStringLiteral("wallGroupId")).toString();
    if (!scene || !undo || wallId.isEmpty())
        return;
    const double extL = num(info, "SpaceExtL"), extR = num(info, "SpaceExtR");
    double a = qDegreesToRadians(num(info, "angleDeg"));
    if (PlanDoorTool::restoreWallOpening(scene, wallId, num(info, "ox"), num(info, "oy"), std::cos(a), std::sin(a),
                                         width, num(info, "trimYLow"), num(info, "trimYHigh"), undo, extL, extR) > 0)
        return;
    if (!info.props.contains(QStringLiteral("HomeOx")))
        return;
    // 지금 자리에 이을 벽이 없으면 문만 옮긴 것 → 처음 놓았던 자리의 벽을 잇는다
    a = qDegreesToRadians(num(info, "HomeAngle"));
    PlanDoorTool::restoreWallOpening(scene, wallId, num(info, "HomeOx"), num(info, "HomeOy"), std::cos(a),
                                     std::sin(a), num(info, "HomeWidth"), num(info, "HomeTrimYLow"),
                                     num(info, "HomeTrimYHigh"), undo, extL, extR);
}
