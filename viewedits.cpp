#include "viewedits.h"

#include "abstracttool.h"
#include "cadcommands.h"
#include "caditem.h"
#include "commanddock.h"
#include "drawingsettingscommand.h"
#include "entityfactory.h"
#include "hatchitem.h"
#include "holedata.h"
#include "iappcontext.h"
#include "mechpartdata.h"
#include "myarc.h"
#include "mycircle.h"
#include "mygraphicsscene.h"
#include "myline.h"
#include "partplacement.h"
#include "plateview.h"
#include "projectionview.h"
#include "scenesymbolregistry.h"

#include <QAction>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineF>
#include <QMenu>
#include <QUndoStack>
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace {
const double kTol = 0.01;                                // 같은 자리로 보는 거리 (mm)
const char *const kProp = "ViewEdits";                   // 부품 기록 속성 이름
const char *const kFrontKey = "front";                   // 정면 기록의 이름표 (투상도는 뷰 UUID)
const char *const kAddedId = "vedit@1";                  // 편집으로 더해진 선 표시 ('@' = 돌출 기록이 아님)
const char *const kErasedPrefix = "vedit:";              // 지우기 전에 적어 둔 선 (ProjectionView::viewIdsOf 묶음)
const char *const kActionPrefix = "viewedits|";          // 메뉴 항목 표시

double norm360(double deg)
{
    double v = std::fmod(deg, 360.0);
    if (v < 0.0)
        v += 360.0;
    return v >= 360.0 - 1e-9 ? 0.0 : v;
}

bool isCenterLayer(const QString &layer)
{
    const QString c = DrawingSettingsCommand::s_centerLineLayer;
    return layer == (c.isEmpty() ? QStringLiteral("중심선") : c);
}

// 숨은선 레이어 (ProjectionView 와 같은 이름)
bool isHiddenLayer(const QString &layer)
{
    return layer == QStringLiteral("숨은선");
}

QJsonArray viewsOfPart(const SymbolInfo &info)
{
    return QJsonDocument::fromJson(info.props.value(QStringLiteral("Views")).toString().toUtf8()).array();
}

QJsonObject editsOf(const SymbolInfo &info)
{
    return QJsonDocument::fromJson(info.props.value(QLatin1String(kProp)).toString().toUtf8()).object();
}

// 고친 기록이 있는 부품이 하나라도 있나 (없으면 아무 계산도 하지 않음)
bool anyEdits(MyGraphicsScene *scene)
{
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it)
        if (it.value().props.contains(QLatin1String(kProp)))
            return true;
    return false;
}

// 뷰 태그 → 기록 자리(부품, 이름표). 단면도("sect:")처럼 고친 것을 기억하지 않는 선이면 false
bool ownerOf(MyGraphicsScene *scene, const QString &tag, QString &owner, QString &key)
{
    if (tag.isEmpty())
        return false;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    QString front;                                       // 정면 선이면 그 부품
    if (tag.startsWith(QLatin1String("boolout:"))) {
        front = tag.mid(8);
        if (!reg->hasSymbol(front))
            return false;
    } else if (tag.contains(QLatin1Char(':'))) {
        return false;
    } else {
        const QMap<QString, SymbolInfo> &all = reg->allSymbols();
        for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
            const QJsonArray views = viewsOfPart(it.value());
            for (int i = 0; i < views.size(); ++i) {
                const QJsonObject v = views.at(i).toObject();
                if (v.value(QStringLiteral("id")).toString() != tag)
                    continue;
                if (v.value(QStringLiteral("kind")).toInt() != ProjectionView::Front) {
                    owner = it.key();
                    key = tag;
                    return true;
                }
                front = it.key();
            }
        }
        if (front.isEmpty())
            return false;
    }
    const QStringList owners = ProjectionView::frontOwnerIds(scene, front);
    if (owners.isEmpty())
        return false;
    owner = owners.first();
    key = QLatin1String(kFrontKey);
    return true;
}

// 기록 자리의 선들이 달고 있는 뷰 태그
QSet<QString> tagsOf(MyGraphicsScene *scene, const QString &owner, const QString &key)
{
    QSet<QString> tags;
    if (key != QLatin1String(kFrontKey)) {
        tags.insert(key);
        return tags;
    }
    const QStringList owners = ProjectionView::frontOwnerIds(scene, owner);
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (!owners.contains(it.key()) &&
            !owners.contains(it.value().props.value(QStringLiteral("BoolInto")).toString()))
            continue;
        tags.insert(QStringLiteral("boolout:") + it.key());
        const QJsonArray views = viewsOfPart(it.value());
        for (int i = 0; i < views.size(); ++i)
            if (views.at(i).toObject().value(QStringLiteral("kind")).toInt() == ProjectionView::Front)
                tags.insert(views.at(i).toObject().value(QStringLiteral("id")).toString());
    }
    tags.remove(QString());
    return tags;
}

// 그 뷰의 숨은선을 꺼 두었나 ([숨은선 숨기기], 정면은 [정면 숨은선 숨기기])
bool hiddenOff(MyGraphicsScene *scene, const QString &owner, const QString &key)
{
    if (key == QLatin1String(kFrontKey))
        return ProjectionView::frontHiddenOff(scene, owner);
    const QJsonArray views = viewsOfPart(scene->symbolRegistry()->symbolInfo(owner));
    for (int i = 0; i < views.size(); ++i)
        if (views.at(i).toObject().value(QStringLiteral("id")).toString() == key)
            return !views.at(i).toObject().value(QStringLiteral("hidden")).toBool();
    return false;
}

// 객체 표시(이름표) 바꾸기 — 실행 취소하면 원래 이름표로
class MarkCommand : public QUndoCommand
{
public:
    MarkCommand(QGraphicsItem *item, int key, const QVariant &value)
        : m_item(item), m_key(key), m_old(item->data(key)), m_new(value)
    {
    }
    void undo() override { m_item->setData(m_key, m_old); }
    void redo() override { m_item->setData(m_key, m_new); }

private:
    QGraphicsItem *m_item;
    int m_key;
    QVariant m_old, m_new;
};

// 상대 좌표의 기준점. 판 크기를 바꿔도 덜 흔들리게, 제자리에 합친 회전체가 있으면 그 축 위의 점을 씀
bool originOf(MyGraphicsScene *scene, const QString &owner, const QString &key, QPointF &origin)
{
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    if (!reg->hasSymbol(owner))
        return false;
    QPointF a0, ref;
    double angleDeg = 0.0;
    QString name;
    if (!ProjectionView::partFrame(scene, owner, a0, angleDeg, name, &ref))
        return false;
    QPointF base = PlateView::isPlate(scene, owner) ? ref : a0;
    const QStringList inPlace = PartPlacement::revolvesInPlace(scene, owner);
    for (int i = 0; i < inPlace.size(); ++i) {
        QPointF ra;
        double ang = 0.0;
        QString rn;
        if (ProjectionView::partFrame(scene, inPlace.at(i), ra, ang, rn, nullptr)) {
            base = ra;
            break;
        }
    }
    if (key == QLatin1String(kFrontKey)) {
        origin = base;
        return true;
    }
    const QJsonArray views = viewsOfPart(reg->symbolInfo(owner));
    for (int i = 0; i < views.size(); ++i) {
        const QJsonObject v = views.at(i).toObject();
        if (v.value(QStringLiteral("id")).toString() != key)
            continue;
        const int kind = v.value(QStringLiteral("kind")).toInt();
        double param = v.value(QStringLiteral("param")).toDouble();
        if (v.contains(QStringLiteral("ax"))) {
            const QPointF anc(v.value(QStringLiteral("ax")).toDouble() + ref.x() - v.value(QStringLiteral("rx")).toDouble(),
                              v.value(QStringLiteral("ay")).toDouble() + ref.y() - v.value(QStringLiteral("ry")).toDouble());
            param = ProjectionView::paramFor(kind, a0, angleDeg, anc);
        }
        origin = ProjectionView::anchorFor(kind, a0, angleDeg, param);
        // 반듯한 뷰: 정면과 나란한 방향은 정면과 같은 기준점 (측면도 = 높이, 평면도 = 좌우)
        if (std::fabs(angleDeg) < 1e-9 && (kind == ProjectionView::Left || kind == ProjectionView::Right))
            origin.setY(base.y());
        else if (std::fabs(angleDeg) < 1e-9 && kind == ProjectionView::Top)
            origin.setX(base.x());
        return true;
    }
    return false;
}

// 편집 한 번의 기록
struct Entry {
    QList<ViewEditGeo> removed, added;
};

QList<Entry> readEntries(MyGraphicsScene *scene, const QString &owner, const QString &key, const QPointF &origin)
{
    QList<Entry> out;
    const QJsonArray arr = editsOf(scene->symbolRegistry()->symbolInfo(owner)).value(key).toArray();
    for (int i = 0; i < arr.size(); ++i) {
        const QJsonObject o = arr.at(i).toObject();
        const QJsonArray rm = o.value(QStringLiteral("rm")).toArray(), ad = o.value(QStringLiteral("add")).toArray();
        Entry e;
        for (int k = 0; k < rm.size(); ++k)
            e.removed << ViewEditGeo::fromJson(rm.at(k).toObject(), origin);
        for (int k = 0; k < ad.size(); ++k)
            e.added << ViewEditGeo::fromJson(ad.at(k).toObject(), origin);
        out << e;
    }
    return out;
}

// 고친 기록 바꾸기 (빈 목록이면 지움)
void writeEntries(IAppContext *ctx, MyGraphicsScene *scene, const QString &owner, const QString &key,
                  const QList<Entry> &entries, const QPointF &origin)
{
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const SymbolInfo oldInfo = reg->symbolInfo(owner);
    QJsonArray arr;
    for (int i = 0; i < entries.size(); ++i) {
        QJsonArray rm, ad;
        for (int k = 0; k < entries.at(i).removed.size(); ++k)
            rm.append(entries.at(i).removed.at(k).toJson(origin));
        for (int k = 0; k < entries.at(i).added.size(); ++k)
            ad.append(entries.at(i).added.at(k).toJson(origin));
        if (rm.isEmpty() && ad.isEmpty())
            continue;
        QJsonObject o;
        o.insert(QStringLiteral("rm"), rm);
        if (!ad.isEmpty())
            o.insert(QStringLiteral("add"), ad);
        arr.append(o);
    }
    QJsonObject all = editsOf(oldInfo);
    if (arr.isEmpty())
        all.remove(key);
    else
        all.insert(key, arr);
    // 없어진 투상도의 기록은 함께 정리
    const QStringList keys = all.keys();
    const QJsonArray views = viewsOfPart(oldInfo);
    for (int i = 0; i < keys.size(); ++i) {
        bool alive = keys.at(i) == QLatin1String(kFrontKey);
        for (int k = 0; k < views.size() && !alive; ++k)
            alive = views.at(k).toObject().value(QStringLiteral("id")).toString() == keys.at(i);
        if (!alive)
            all.remove(keys.at(i));
    }
    SymbolInfo info = oldInfo;
    if (all.isEmpty())
        info.props.remove(QLatin1String(kProp));
    else
        info.props[QLatin1String(kProp)] = QString::fromUtf8(QJsonDocument(all).toJson(QJsonDocument::Compact));
    if (info.props == oldInfo.props)
        return;
    if (ctx && ctx->undoStack())
        ctx->undoStack()->push(new UpdateRegistryCommand(reg, owner, oldInfo, info));
    else
        reg->registerSymbol(owner, info);
}

// list 의 모든 모양에서 m 을 뺌 (겹친 것이 있었으면 true)
bool subtractFrom(QList<ViewEditGeo> &list, const ViewEditGeo &m)
{
    bool any = false;
    QList<ViewEditGeo> out;
    for (int i = 0; i < list.size(); ++i) {
        bool hit = false;
        const QList<ViewEditGeo> rest = list.at(i).minus(m, &hit);
        any = any || hit;
        if (hit)
            out << rest;
        else
            out << list.at(i);
    }
    list = out;
    return any;
}

// 기록에 더하기: 지운 구간 removed, 새로 생긴 선 added
//   편집으로 더해졌던 선을 다시 지웠으면 그 선만 빼고, 지웠던 구간을 다시 이었으면 지운 기록을 취소한다
void addRecord(IAppContext *ctx, MyGraphicsScene *scene, const QString &owner, const QString &key,
               const QList<ViewEditGeo> &removed, const QList<ViewEditGeo> &removedAdded,
               const QList<ViewEditGeo> &added)
{
    QPointF origin;
    if ((removed.isEmpty() && removedAdded.isEmpty() && added.isEmpty()) || !originOf(scene, owner, key, origin))
        return;
    QList<Entry> entries = readEntries(scene, owner, key, origin);
    for (int e = 0; e < entries.size(); ++e)
        for (int i = 0; i < removedAdded.size(); ++i)
            subtractFrom(entries[e].added, removedAdded.at(i));
    Entry now;
    now.removed = removed;
    for (int i = 0; i < added.size(); ++i) {
        QList<ViewEditGeo> rest;
        rest << added.at(i);
        for (int e = 0; e < entries.size(); ++e) {
            const QList<ViewEditGeo> old = entries.at(e).removed;
            if (!subtractFrom(entries[e].removed, added.at(i)))
                continue;
            for (int k = 0; k < old.size(); ++k)         // 지웠던 자리를 다시 이은 만큼은 더할 필요가 없음
                subtractFrom(rest, old.at(k));
        }
        now.added << rest;
    }
    entries << now;
    writeEntries(ctx, scene, owner, key, entries, origin);
}

void removeSceneItem(IAppContext *ctx, MyGraphicsScene *scene, QGraphicsItem *item)
{
    if (ctx->undoStack())
        ctx->undoStack()->push(new RemoveEntityCommand(scene, item));
    else
        scene->removeItem(item);
}

// 선·호 하나를 그림 (표시 데이터는 넣은 뒤에 붙임)
CadItem *drawGeo(IAppContext *ctx, MyGraphicsScene *scene, const ViewEditGeo &g, const QPen &pen, const QString &layer)
{
    EntityFactory *ef = ctx->entityFactory();
    QGraphicsItem *it = nullptr;
    if (g.type == ViewEditGeo::Line)
        it = ef->createLine(QLineF(g.a, g.b), pen);
    else if (g.type == ViewEditGeo::Arc)
        it = g.w >= 360.0 - 1e-9 ? ef->createCircle(g.a, g.r, pen) : ef->createArc(g.a, g.r, g.s, g.w, pen);
    CadItem *ci = dynamic_cast<CadItem *>(it);
    if (!ci) {
        delete it;
        return nullptr;
    }
    ci->setLayerName(layer);
    if (ctx->undoStack()) {
        ctx->undoStack()->push(new AddEntityCommand(scene, ci));
    } else {
        scene->addItem(ci);
        scene->reparentItemToLayer(ci, ci->layerName());
    }
    return ci;
}

void changeLayer(IAppContext *ctx, MyGraphicsScene *scene, CadItem *ci, const QString &layer)
{
    const QPen pen = AbstractTool::layerPenFor(ctx, layer);
    if (ctx->undoStack()) {
        ctx->undoStack()->push(new ChangeLayerCommand(scene, ci, ci->layerName(), layer, ci->pen(), pen));
    } else {
        ci->setLayerName(layer);
        ci->applyLayerPen(pen);
        scene->reparentItemToLayer(ci, layer);
    }
}

void copyMarks(const QGraphicsItem *from, QGraphicsItem *to)
{
    const int keys[] = {MECH_DATA_PART_ID, MECH_VIEW_ID, MECH_EXTRUDE_ID, MECH_HALF_COPY, HOLE_DATA_GROUP_ID,
                        HOLE_SECTION_GROUP_ID};
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i)
        if (from->data(keys[i]).isValid())
            to->setData(keys[i], from->data(keys[i]));
}

// 한 기록 자리(정면 또는 투상도 하나)에 고친 것을 적용
void applyKey(IAppContext *ctx, MyGraphicsScene *scene, const QString &owner, const QString &key)
{
    QPointF origin;
    if (!originOf(scene, owner, key, origin))
        return;
    const QList<Entry> entries = readEntries(scene, owner, key, origin);
    if (entries.isEmpty())
        return;
    const QSet<QString> tags = tagsOf(scene, owner, key);
    QList<CadItem *> autos;                              // 자동으로 그린 선
    QList<ViewEditGeo> prior;                            // 전에 더해 둔 선 (이번에 새로 그리지 않은 뷰 — 원래 선은 이미 빠져 있음)
    QList<ViewEditGeo> autoGeo, touch;                   // touch = 더하는 선의 끝이 닿을 수 있는 선 (사용자 선 포함)
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        CadItem *ci = dynamic_cast<CadItem *>(items.at(i));
        if (!ci || !ci->getEntityData() || dynamic_cast<CadItem *>(items.at(i)->parentItem()))
            continue;
        const bool mine = tags.contains(items.at(i)->data(MECH_VIEW_ID).toString());
        if (mine && ViewEdits::isAdded(items.at(i))) {
            prior << ViewEditGeo::of(items.at(i));
            removeSceneItem(ctx, scene, items.at(i));    // 더하는 선은 아래에서 다시 그림
            continue;
        }
        if (!mine && !items.at(i)->isVisible())
            continue;
        const ViewEditGeo g = ViewEditGeo::of(items.at(i));
        if (g.type == ViewEditGeo::None)
            continue;
        touch << g;
        if (mine) {
            autos << ci;
            autoGeo << g;
        }
    }
    if (autos.isEmpty())
        return;                                          // 숨긴 투상도 등 — 그린 것이 없음
    // 더하는 선의 두 끝이 지금 선에 닿지 않으면(치수가 바뀜) 그 편집은 통째로 건너뜀
    const bool off = hiddenOff(scene, owner, key);
    QRectF range;                                        // 지금 그려진 뷰의 범위
    for (int i = 0; i < autos.size(); ++i)
        range = range.isNull() ? autos.at(i)->sceneBoundingRect() : range.united(autos.at(i)->sceneBoundingRect());
    QList<ViewEditGeo> removed, added, relayer;
    for (int e = 0; e < entries.size(); ++e) {
        const Entry &en = entries.at(e);
        bool ok = true;
        for (int i = 0; i < en.added.size() && ok; ++i) {
            if (!en.added.at(i).from.isEmpty())
                continue;                                // 레이어만 바꾼 선은 아래에서 원래 선이 있는지로 판단
            const QList<QPointF> ends = en.added.at(i).ends();
            for (int p = 0; p < ends.size() && ok; ++p) {
                bool on = false;
                for (int t = 0; t < touch.size() && !on; ++t)
                    on = touch.at(t).distanceTo(ends.at(p)) < 2.0 * kTol;
                for (int k = 0; k < entries.size() && !on; ++k)
                    for (int t = 0; t < entries.at(k).added.size() && !on; ++t)
                        on = (k != e || t != i) && entries.at(k).added.at(t).distanceTo(ends.at(p)) < 2.0 * kTol;
                ok = on;
            }
        }
        if (!ok)
            continue;
        removed << en.removed;
        for (int i = 0; i < en.added.size(); ++i) {
            const ViewEditGeo &g = en.added.at(i);
            if (g.from.isEmpty()) {
                added << g;
                continue;
            }
            // 레이어만 바꾼 선
            if (off && isHiddenLayer(g.layer))
                continue;                                // 숨은선으로 바꾼 선 = 숨은선을 숨길 때 같이 숨김
            const bool sourceOff =
                off && (isHiddenLayer(g.from) || (key == QLatin1String(kFrontKey) && isCenterLayer(g.from)));
            if (g.type != ViewEditGeo::Line && g.type != ViewEditGeo::Arc) {
                relayer << g;                            // 해칭·타원은 그려진 것의 레이어만 바꿈
                continue;
            }
            if (sourceOff) {
                // 원래 숨은선은 지금 안 그리므로 기록대로 그림 (반쪽 보기로 없어진 쪽이면 그리지 않음)
                const QPointF mid = g.type == ViewEditGeo::Line ? (g.a + g.b) / 2.0
                                                                : g.a + QPointF(std::cos(qDegreesToRadians(g.s + g.w / 2.0)),
                                                                                std::sin(qDegreesToRadians(g.s + g.w / 2.0))) * g.r;
                if (range.adjusted(-kTol, -kTol, kTol, kTol).contains(mid))
                    added << g;
                continue;
            }
            // 지금 그려진 원래 선이 있는 구간만 (치수가 바뀌어 자리가 달라졌으면 원래 선·원래 레이어로)
            ViewEditGeo probe = g;
            probe.center = isCenterLayer(g.from);
            QList<ViewEditGeo> bare;
            bare << probe;
            for (int t = 0; t < autoGeo.size(); ++t)
                subtractFrom(bare, autoGeo.at(t));
            for (int t = 0; t < prior.size(); ++t) {
                ViewEditGeo was = prior.at(t);
                was.center = probe.center;
                if (was.layer == g.layer)
                    subtractFrom(bare, was);
            }
            QList<ViewEditGeo> covered;
            covered << probe;
            for (int t = 0; t < bare.size(); ++t)
                subtractFrom(covered, bare.at(t));
            for (int t = 0; t < covered.size(); ++t) {
                covered[t].center = g.center;
                added << covered.at(t);
            }
        }
    }
    for (int i = 0; i < autos.size(); ++i)
        for (int k = 0; k < relayer.size(); ++k) {
            ViewEditGeo probe = relayer.at(k);
            probe.center = autoGeo.at(i).center;
            bool same = false;
            probe.minus(autoGeo.at(i), &same);
            if (same && autos.at(i)->layerName() == relayer.at(k).from)
                changeLayer(ctx, scene, autos.at(i), relayer.at(k).layer);
        }
    for (int i = 0; i < autos.size(); ++i) {
        QList<ViewEditGeo> rest;
        rest << autoGeo.at(i);
        bool hit = false;
        for (int r = 0; r < removed.size(); ++r)
            hit = subtractFrom(rest, removed.at(r)) || hit;
        if (!hit)
            continue;
        const QPen pen = autos.at(i)->pen();
        const QString layer = autos.at(i)->layerName();
        for (int k = 0; k < rest.size(); ++k) {
            CadItem *ci = drawGeo(ctx, scene, rest.at(k), pen, layer);
            if (ci)
                copyMarks(autos.at(i), ci);
        }
        removeSceneItem(ctx, scene, autos.at(i));
    }
    for (int i = 0; i < added.size(); ++i) {
        CadItem *ci = drawGeo(ctx, scene, added.at(i), AbstractTool::layerPenFor(ctx, added.at(i).layer), added.at(i).layer);
        if (!ci)
            continue;
        ci->setData(MECH_VIEW_ID, tags.contains(added.at(i).tag) ? added.at(i).tag : autos.first()->data(MECH_VIEW_ID).toString());
        ci->setData(MECH_EXTRUDE_ID, QLatin1String(kAddedId));
    }
}

int g_hold = 0;                                          // 겹친 Hold 수
QStringList g_pending;                                   // Hold 동안 다시 그린 부품들
} // namespace

// ── ViewEditGeo ──
ViewEditGeo ViewEditGeo::of(const QGraphicsItem *item)
{
    ViewEditGeo g;
    const CadItem *ci = dynamic_cast<const CadItem *>(item);
    const MyEntity *ent = ci ? ci->getEntityData() : nullptr;
    if (!ent)
        return g;
    g.layer = ci->layerName();
    g.center = isCenterLayer(g.layer);
    if (dynamic_cast<const HatchItem *>(ci)) {
        g.type = Area;
        g.box = item->sceneTransform().mapRect(ci->geometryPath().boundingRect());
        return g;
    }
    const QTransform t = item->sceneTransform();
    const bool shifted = t.type() <= QTransform::TxTranslate;   // 돌리거나 뒤집힌 항목은 각도가 달라 상자로만 비교
    if (ent->type() == EntityType::Line) {
        const MyLine *l = static_cast<const MyLine *>(ent);
        g.type = Line;
        g.a = t.map(l->start.toPointF());
        g.b = t.map(l->end.toPointF());
    } else if (shifted && ent->type() == EntityType::Circle) {
        const MyCircle *c = static_cast<const MyCircle *>(ent);
        g.type = Arc;
        g.a = t.map(c->center.toPointF());
        g.r = c->radius;
        g.s = 0.0;
        g.w = 360.0;
    } else if (shifted && ent->type() == EntityType::Arc) {
        const MyArc *c = static_cast<const MyArc *>(ent);
        g.type = Arc;
        g.a = t.map(c->center.toPointF());
        g.r = c->radius;
        g.w = std::min(360.0, std::fabs(c->spanAngle));
        g.s = norm360(c->spanAngle >= 0.0 ? c->startAngle : c->startAngle + c->spanAngle);
    } else {
        const QPainterPath p = ci->geometryPath();
        if (p.isEmpty())
            return g;
        g.type = Other;
        g.box = t.mapRect(p.boundingRect());
    }
    return g;
}

ViewEditGeo ViewEditGeo::fromJson(const QJsonObject &o, const QPointF &origin)
{
    ViewEditGeo g;
    const QString t = o.value(QStringLiteral("t")).toString();
    const QJsonArray v = o.value(QStringLiteral("v")).toArray();
    if (t == QLatin1String("L") && v.size() == 4) {
        g.type = Line;
        g.a = QPointF(v.at(0).toDouble(), v.at(1).toDouble()) + origin;
        g.b = QPointF(v.at(2).toDouble(), v.at(3).toDouble()) + origin;
    } else if (t == QLatin1String("A") && v.size() == 5) {
        g.type = Arc;
        g.a = QPointF(v.at(0).toDouble(), v.at(1).toDouble()) + origin;
        g.r = v.at(2).toDouble();
        g.s = v.at(3).toDouble();
        g.w = v.at(4).toDouble();
    } else if ((t == QLatin1String("H") || t == QLatin1String("O")) && v.size() == 4) {
        g.type = t == QLatin1String("H") ? Area : Other;
        g.box = QRectF(v.at(0).toDouble(), v.at(1).toDouble(), v.at(2).toDouble(), v.at(3).toDouble()).translated(origin);
    }
    g.center = o.value(QStringLiteral("c")).toBool();
    g.layer = o.value(QStringLiteral("l")).toString();
    g.tag = o.value(QStringLiteral("g")).toString();
    g.from = o.value(QStringLiteral("f")).toString();
    return g;
}

QJsonObject ViewEditGeo::toJson(const QPointF &origin) const
{
    QJsonObject o;
    const QPointF p = a - origin, q = b - origin;
    if (type == Line) {
        o.insert(QStringLiteral("t"), QStringLiteral("L"));
        o.insert(QStringLiteral("v"), QJsonArray{p.x(), p.y(), q.x(), q.y()});
    } else if (type == Arc) {
        o.insert(QStringLiteral("t"), QStringLiteral("A"));
        o.insert(QStringLiteral("v"), QJsonArray{p.x(), p.y(), r, s, w});
    } else {
        const QRectF bb = box.translated(-origin);
        o.insert(QStringLiteral("t"), type == Area ? QStringLiteral("H") : QStringLiteral("O"));
        o.insert(QStringLiteral("v"), QJsonArray{bb.x(), bb.y(), bb.width(), bb.height()});
    }
    if (center)
        o.insert(QStringLiteral("c"), true);
    if (!layer.isEmpty())
        o.insert(QStringLiteral("l"), layer);
    if (!tag.isEmpty())
        o.insert(QStringLiteral("g"), tag);
    if (!from.isEmpty())
        o.insert(QStringLiteral("f"), from);
    return o;
}

QList<ViewEditGeo> ViewEditGeo::minus(const ViewEditGeo &m, bool *hit) const
{
    QList<ViewEditGeo> out;
    if (hit)
        *hit = false;
    if (type != m.type || type == None || center != m.center) {
        out << *this;
        return out;
    }
    if (type == Area || type == Other) {
        // 해칭은 구멍이 더 생기면 모양이 조금 달라지므로 상자가 대부분 겹치면 같은 것, 그 밖은 상자가 같아야 함
        bool same = false;
        if (type == Area) {
            const QRectF both = box.intersected(m.box), all = box.united(m.box);
            same = all.width() * all.height() > 1e-9 &&
                   both.width() * both.height() > 0.8 * all.width() * all.height();
        } else {
            same = QLineF(box.topLeft(), m.box.topLeft()).length() < 2.0 * kTol &&
                   QLineF(box.bottomRight(), m.box.bottomRight()).length() < 2.0 * kTol;
        }
        if (same && hit)
            *hit = true;
        if (!same)
            out << *this;
        return out;
    }
    QList<QPair<double, double>> cuts;                   // 빼는 구간 (선 = 길이, 호 = 시작각에서 잰 각도)
    double total = 0.0, tol = kTol;
    if (type == Line) {
        const QLineF ln(a, b);
        total = ln.length();
        if (total < 1e-9) {
            out << *this;
            return out;
        }
        const QPointF d = (b - a) / total;
        const QPointF p = m.a - a, q = m.b - a;
        if (std::fabs(d.x() * p.y() - d.y() * p.x()) > kTol || std::fabs(d.x() * q.y() - d.y() * q.x()) > kTol) {
            out << *this;
            return out;
        }
        const double t0 = QPointF::dotProduct(p, d), t1 = QPointF::dotProduct(q, d);
        cuts << qMakePair(std::min(t0, t1), std::max(t0, t1));
    } else {
        total = w;
        if (r < 1e-9 || QLineF(a, m.a).length() > kTol || std::fabs(r - m.r) > kTol) {
            out << *this;
            return out;
        }
        tol = qRadiansToDegrees(kTol / r);
        const double d = norm360(m.s - s);
        cuts << qMakePair(d, d + m.w) << qMakePair(d - 360.0, d - 360.0 + m.w);
    }
    QList<QPair<double, double>> keep;
    keep << qMakePair(0.0, total);
    bool any = false;
    for (int c = 0; c < cuts.size(); ++c) {
        QList<QPair<double, double>> next;
        for (int k = 0; k < keep.size(); ++k) {
            const double lo = std::max(keep.at(k).first, cuts.at(c).first);
            const double hi = std::min(keep.at(k).second, cuts.at(c).second);
            if (hi - lo <= tol) {
                next << keep.at(k);
                continue;
            }
            any = true;
            if (lo - keep.at(k).first > tol)
                next << qMakePair(keep.at(k).first, lo);
            if (keep.at(k).second - hi > tol)
                next << qMakePair(hi, keep.at(k).second);
        }
        keep = next;
    }
    if (hit)
        *hit = any;
    if (!any) {
        out << *this;
        return out;
    }
    // 원을 자른 나머지가 시작각(0도)을 지나면 한 호로 이음
    if (type == Arc && total >= 360.0 - 1e-9 && keep.size() > 1 && keep.first().first < 1e-9 &&
        keep.last().second > 360.0 - 1e-9) {
        keep.last().second = 360.0 + keep.first().second;
        keep.removeFirst();
    }
    for (int k = 0; k < keep.size(); ++k) {
        ViewEditGeo g = *this;
        if (type == Line) {
            const QPointF d = (b - a) / total;
            g.a = a + d * keep.at(k).first;
            g.b = a + d * keep.at(k).second;
        } else {
            g.s = norm360(s + keep.at(k).first);
            g.w = keep.at(k).second - keep.at(k).first;
        }
        out << g;
    }
    return out;
}

double ViewEditGeo::distanceTo(const QPointF &p) const
{
    if (type == Line) {
        const QPointF d = b - a;
        const double l2 = QPointF::dotProduct(d, d);
        const double t = l2 < 1e-18 ? 0.0 : std::clamp(QPointF::dotProduct(p - a, d) / l2, 0.0, 1.0);
        return QLineF(p, a + d * t).length();
    }
    if (type == Arc) {
        const QPointF d = p - a;
        const double off = norm360(qRadiansToDegrees(std::atan2(d.y(), d.x())) - s);
        if (off <= w || w >= 360.0 - 1e-9)
            return std::fabs(std::hypot(d.x(), d.y()) - r);
        const QList<QPointF> e = ends();
        return std::min(QLineF(p, e.at(0)).length(), QLineF(p, e.at(1)).length());
    }
    return 1e300;
}

QList<QPointF> ViewEditGeo::ends() const
{
    QList<QPointF> out;
    if (type == Line) {
        out << a << b;
    } else if (type == Arc && w < 360.0 - 1e-9) {
        const double t0 = qDegreesToRadians(s), t1 = qDegreesToRadians(s + w);
        out << a + QPointF(std::cos(t0), std::sin(t0)) * r << a + QPointF(std::cos(t1), std::sin(t1)) * r;
    }
    return out;
}

// ── ViewEdits ──
bool ViewEdits::isAdded(const QGraphicsItem *item)
{
    return item && item->data(MECH_EXTRUDE_ID).toString() == QLatin1String(kAddedId);
}

void ViewEdits::apply(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid)
{
    if (!ctx || !scene || !ctx->entityFactory())
        return;
    if (g_hold > 0) {
        if (!g_pending.contains(partUuid))
            g_pending << partUuid;
        return;
    }
    if (!anyEdits(scene) || !scene->symbolRegistry()->hasSymbol(partUuid))
        return;
    // 이 부품의 투상도들 + 이 부품이 속한 정면
    const QStringList keys = editsOf(scene->symbolRegistry()->symbolInfo(partUuid)).keys();
    for (int i = 0; i < keys.size(); ++i)
        if (keys.at(i) != QLatin1String(kFrontKey))
            applyKey(ctx, scene, partUuid, keys.at(i));
    const QStringList owners = ProjectionView::frontOwnerIds(scene, partUuid);
    if (!owners.isEmpty() &&
        editsOf(scene->symbolRegistry()->symbolInfo(owners.first())).contains(QLatin1String(kFrontKey)))
        applyKey(ctx, scene, owners.first(), QLatin1String(kFrontKey));
}

ViewEdits::Hold::Hold(IAppContext *ctx, MyGraphicsScene *scene) : m_ctx(ctx), m_scene(scene) { ++g_hold; }

ViewEdits::Hold::~Hold()
{
    if (--g_hold > 0)
        return;
    const QStringList parts = g_pending;
    g_pending.clear();
    for (int i = 0; i < parts.size(); ++i)
        ViewEdits::apply(m_ctx, m_scene, parts.at(i));
}

QStringList ViewEdits::erasedOf(const QList<QGraphicsItem *> &items)
{
    QStringList out;
    // 함께 지운 모서리 R 호 — R 이 빠지면 이어진 선이 모서리까지 길어지므로 그만큼 늘려서 적는다
    QList<ViewEditGeo> rounds;
    for (int i = 0; i < items.size(); ++i) {
        if (!items.at(i) || items.at(i)->data(MECH_EXTRUDE_ID).toString().isEmpty() || isAdded(items.at(i)))
            continue;
        const ViewEditGeo g = ViewEditGeo::of(items.at(i));
        if (g.type == ViewEditGeo::Arc && g.w < 175.0)
            rounds << g;
    }
    for (int i = 0; i < items.size(); ++i) {
        const QGraphicsItem *it = items.at(i);
        const QString tag = it ? it->data(MECH_VIEW_ID).toString() : QString();
        const QString ext = it ? it->data(MECH_EXTRUDE_ID).toString() : QString();
        // 돌기 R 호("…@FootR")는 지우면 그 R 이 빠지는 것이므로 지운 선으로 적지 않음
        if (tag.isEmpty() || it->data(MECH_HALF_COPY).toBool() || (ext.contains(QLatin1Char('@')) && !isAdded(it)))
            continue;
        if (tag.contains(QLatin1Char(':')) && !tag.startsWith(QLatin1String("boolout:")))
            continue;
        ViewEditGeo g = ViewEditGeo::of(it);
        if (g.type == ViewEditGeo::None)
            continue;
        if (g.type == ViewEditGeo::Line) {
            const ViewEditGeo was = g;
            for (int r = 0; r < rounds.size(); ++r) {
                const double more = rounds.at(r).r * std::tan(qDegreesToRadians(rounds.at(r).w / 2.0));
                const QList<QPointF> ends = rounds.at(r).ends();
                for (int e = 0; e < ends.size(); ++e) {
                    const bool atA = QLineF(ends.at(e), was.a).length() < 2.0 * kTol;
                    if (!atA && QLineF(ends.at(e), was.b).length() >= 2.0 * kTol)
                        continue;
                    const QPointF d = atA ? was.a - was.b : was.b - was.a, rad = ends.at(e) - rounds.at(r).a;
                    const double len = std::hypot(d.x(), d.y());
                    // 호와 매끈하게 이어진 끝만 (반지름과 직각)
                    if (len < 1e-9 || std::fabs(QPointF::dotProduct(d, rad)) > 1e-2 * len * rounds.at(r).r)
                        continue;
                    (atA ? g.a : g.b) = (atA ? was.a : was.b) + d / len * more;
                }
            }
        }
        g.tag = tag;
        QJsonObject o = g.toJson(QPointF());
        o.insert(QStringLiteral("x"), ext);
        out << QLatin1String(kErasedPrefix) + QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
    }
    return out;
}

void ViewEdits::recordErased(IAppContext *ctx, MyGraphicsScene *scene, const QSet<QString> &touched)
{
    if (!ctx || !scene)
        return;
    struct Bucket {
        QString owner, key;
        QList<ViewEditGeo> removed, removedAdded;
    };
    QList<Bucket> buckets;
    QHash<QString, int> byTag;                           // 뷰 태그 → buckets 번호 (−1 = 기억하지 않는 선)
    for (QSet<QString>::const_iterator t = touched.constBegin(); t != touched.constEnd(); ++t) {
        if (!t->startsWith(QLatin1String(kErasedPrefix)))
            continue;
        const QJsonObject o = QJsonDocument::fromJson(t->mid(6).toUtf8()).object();
        ViewEditGeo g = ViewEditGeo::fromJson(o, QPointF());
        const QString ext = o.value(QStringLiteral("x")).toString(), tag = g.tag;
        const bool added = ext == QLatin1String(kAddedId);
        if (!added && !ext.isEmpty() && !scene->symbolRegistry()->hasSymbol(ext))
            continue;                                    // 그 돌출·R 자체를 지운 것
        if (!byTag.contains(tag)) {
            Bucket b;
            int at = -1;
            if (ownerOf(scene, tag, b.owner, b.key)) {
                for (int i = 0; i < buckets.size() && at < 0; ++i)
                    if (buckets.at(i).owner == b.owner && buckets.at(i).key == b.key)
                        at = i;
                if (at < 0) {
                    at = int(buckets.size());
                    buckets << b;
                }
            }
            byTag.insert(tag, at);
        }
        const int at = byTag.value(tag);
        if (at < 0)
            continue;
        g.tag.clear();
        if (added)
            buckets[at].removedAdded << g;
        else
            buckets[at].removed << g;
    }
    int n = 0;
    for (int b = 0; b < buckets.size(); ++b) {
        // 겹쳐 있던 선 중 하나만 지웠으면 남은 선은 그대로 — 지운 구간에서 뺌. 뷰를 통째로 지웠으면 기억하지 않음
        const QSet<QString> tags = tagsOf(scene, buckets.at(b).owner, buckets.at(b).key);
        bool alive = false;
        const QList<QGraphicsItem *> items = scene->items();
        for (int i = 0; i < items.size(); ++i) {
            if (!tags.contains(items.at(i)->data(MECH_VIEW_ID).toString()))
                continue;
            alive = true;
            const ViewEditGeo g = ViewEditGeo::of(items.at(i));
            if (g.type != ViewEditGeo::None && !isAdded(items.at(i)))
                subtractFrom(buckets[b].removed, g);
        }
        if (!alive)
            continue;
        addRecord(ctx, scene, buckets.at(b).owner, buckets.at(b).key, buckets.at(b).removed, buckets.at(b).removedAdded,
                  QList<ViewEditGeo>());
        n += int(buckets.at(b).removed.size() + buckets.at(b).removedAdded.size());
    }
    if (n > 0 && ctx->commandDock())
        ctx->commandDock()->logMessage(
            QObject::tr("지운 선 %1개를 기억합니다 — 다시 그려도 나오지 않습니다 (되돌리기: 오른쪽 클릭 > 편집한 선 원래대로).").arg(n),
            CommandDock::Info);
}

void ViewEdits::recordLayers(IAppContext *ctx, MyGraphicsScene *scene, const QList<QGraphicsItem *> &items,
                             const QStringList &oldLayers)
{
    if (!ctx || !scene || !ctx->undoStack() || items.size() != oldLayers.size())
        return;
    // 뷰마다 모아 한 번에 기록
    struct Bucket {
        QString owner, key;
        QPointF origin;
        QList<Entry> entries;
        Entry now;
    };
    QList<Bucket> buckets;
    QHash<QString, int> byTag;                           // 뷰 태그 → buckets 번호 (−1 = 기억하지 않는 선)
    bool willHide = false;                               // 숨은선을 숨긴 뷰에서 숨은선으로 바꿈
    QList<QGraphicsItem *> marks;                        // "편집으로 더해진 선" 표시를 붙일 선
    for (int i = 0; i < items.size(); ++i) {
        const CadItem *ci = dynamic_cast<const CadItem *>(items.at(i));
        const QString tag = items.at(i)->data(MECH_VIEW_ID).toString(), was = oldLayers.at(i);
        if (!ci || tag.isEmpty() || ci->layerName() == was)
            continue;
        if (!byTag.contains(tag)) {
            Bucket b;
            int at = -1;
            if (ownerOf(scene, tag, b.owner, b.key)) {
                for (int k = 0; k < buckets.size() && at < 0; ++k)
                    if (buckets.at(k).owner == b.owner && buckets.at(k).key == b.key)
                        at = k;
                if (at < 0 && originOf(scene, b.owner, b.key, b.origin)) {
                    b.entries = readEntries(scene, b.owner, b.key, b.origin);
                    at = int(buckets.size());
                    buckets << b;
                }
            }
            byTag.insert(tag, at);
        }
        const int at = byTag.value(tag);
        ViewEditGeo g = ViewEditGeo::of(items.at(i));
        if (at < 0 || g.type == ViewEditGeo::None)
            continue;
        g.tag = tag;
        Bucket &b = buckets[at];
        const bool drawn = g.type == ViewEditGeo::Line || g.type == ViewEditGeo::Arc;
        // 전에 더한 선(R 호·이미 레이어를 바꾼 선)이면 그 기록의 레이어만 바꿈
        willHide = willHide || (isHiddenLayer(g.layer) && hiddenOff(scene, b.owner, b.key));
        ViewEditGeo old = g;
        old.center = isCenterLayer(was);
        bool known = false;
        for (int e = 0; e < b.entries.size(); ++e)
            for (int k = 0; k < b.entries.at(e).added.size(); ++k) {
                const ViewEditGeo rec = b.entries.at(e).added.at(k);
                bool same = false;
                rec.minus(old, &same);
                if (!same || rec.layer != was || (drawn && !isAdded(items.at(i))))
                    continue;
                known = true;
                if (rec.from == g.layer) {               // 원래 레이어로 되돌림 → 기록을 없앰
                    b.entries[e].added.removeAt(k--);
                    ViewEditGeo back = rec;
                    back.center = isCenterLayer(rec.from);
                    if (drawn)
                        for (int r = 0; r < b.entries.size(); ++r)
                            subtractFrom(b.entries[r].removed, back);
                } else {
                    b.entries[e].added[k].layer = g.layer;
                    b.entries[e].added[k].center = g.center;
                }
            }
        if (known)
            continue;
        g.from = was;
        if (drawn) {
            old.layer.clear();
            old.tag.clear();
            b.now.removed << old;
            marks << items.at(i);
        }
        b.now.added << g;
    }
    for (int i = 0; i < marks.size(); ++i)
        ctx->undoStack()->push(new MarkCommand(marks.at(i), MECH_EXTRUDE_ID, QLatin1String(kAddedId)));
    for (int i = 0; i < buckets.size(); ++i) {
        buckets[i].entries << buckets.at(i).now;
        writeEntries(ctx, scene, buckets.at(i).owner, buckets.at(i).key, buckets.at(i).entries, buckets.at(i).origin);
    }
    if (willHide && ctx->commandDock())
        ctx->commandDock()->logMessage(
            QObject::tr("이 뷰는 숨은선을 숨긴 상태입니다 — 숨은선으로 바꾼 선은 다시 그릴 때 숨겨집니다 (숨은선 보이기를 켜면 보임)."),
            CommandDock::Info);
}

void ViewEdits::addAction(QMenu &menu, MyGraphicsScene *scene, const QString &partUuid, const QString &viewId)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(partUuid) || !anyEdits(scene))
        return;
    QString owner = partUuid, key = viewId;
    if (viewId.isEmpty()) {
        const QStringList owners = ProjectionView::frontOwnerIds(scene, partUuid);
        if (owners.isEmpty())
            return;
        owner = owners.first();
        key = QLatin1String(kFrontKey);
    }
    if (!editsOf(scene->symbolRegistry()->symbolInfo(owner)).contains(key))
        return;                                          // 고친 것이 없으면 넣지 않음
    QAction *act = menu.addAction(QObject::tr("편집한 선 원래대로"));
    act->setData(QLatin1String(kActionPrefix) + owner + QLatin1Char('|') + key);
}

bool ViewEdits::execAction(IAppContext *ctx, MyGraphicsScene *scene, QAction *chosen)
{
    const QString d = chosen ? chosen->data().toString() : QString();
    if (!d.startsWith(QLatin1String(kActionPrefix)))
        return false;
    const QStringList v = d.split(QLatin1Char('|'));
    if (v.size() == 3)
        restore(ctx, scene, v.at(1), v.at(2) == QLatin1String(kFrontKey) ? QString() : v.at(2));
    return true;
}

bool ViewEdits::restore(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid, const QString &viewId)
{
    if (!ctx || !scene || !scene->symbolRegistry()->hasSymbol(partUuid))
        return false;
    QString owner = partUuid, key = viewId;
    if (viewId.isEmpty()) {
        const QStringList owners = ProjectionView::frontOwnerIds(scene, partUuid);
        if (owners.isEmpty())
            return false;
        owner = owners.first();
        key = QLatin1String(kFrontKey);
    }
    if (!editsOf(scene->symbolRegistry()->symbolInfo(owner)).contains(key))
        return false;
    QUndoStack *undo = ctx->undoStack();
    if (undo)
        undo->beginMacro(QObject::tr("편집한 선 원래대로"));
    // 편집으로 더해진 선(R 호 등) 지우기 — 다른 태그로 그린 것이 남지 않게 먼저
    const QSet<QString> tags = tagsOf(scene, owner, key);
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i)
        if (isAdded(items.at(i)) && tags.contains(items.at(i)->data(MECH_VIEW_ID).toString()))
            removeSceneItem(ctx, scene, items.at(i));
    writeEntries(ctx, scene, owner, key, QList<Entry>(), QPointF());
    if (viewId.isEmpty())
        ProjectionView::regenerateFront(ctx, scene, owner);
    else
        ProjectionView::regeneratePart(ctx, scene, owner);
    if (undo)
        undo->endMacro();
    if (ctx->commandDock())
        ctx->commandDock()->logMessage(
            QObject::tr("편집한 선을 원래대로 되돌렸습니다. 직접 그린 선(파단선·해칭)은 남아 있으니 필요 없으면 지우세요."),
            CommandDock::Info);
    return true;
}

// ── ViewEditScope ──
ViewEditScope::ViewEditScope(IAppContext *ctx, MyGraphicsScene *scene, const QList<QGraphicsItem *> &targets)
    : m_ctx(ctx), m_scene(scene)
{
    if (!ctx || !scene || !ctx->undoStack())
        return;
    for (int i = 0; i < targets.size(); ++i) {
        QGraphicsItem *it = targets.at(i);
        Target t;
        t.tag = it ? it->data(MECH_VIEW_ID).toString() : QString();
        QString owner, key;
        if (!ownerOf(scene, t.tag, owner, key))
            continue;                                    // 사용자가 그린 선·단면도 선
        t.item = it;
        t.before = ViewEditGeo::of(it);
        t.extrudeId = it->data(MECH_EXTRUDE_ID).toString();
        t.partId = it->data(MECH_DATA_PART_ID).toString();
        t.added = ViewEdits::isAdded(it);
        if (t.before.type != ViewEditGeo::None)
            m_targets << t;
    }
    if (m_targets.isEmpty())
        return;
    const QList<QGraphicsItem *> items = scene->items();
    m_before = QSet<QGraphicsItem *>(items.constBegin(), items.constEnd());
}

void ViewEditScope::commit()
{
    if (m_targets.isEmpty())
        return;
    QList<QGraphicsItem *> fresh;                        // 편집으로 새로 생긴 객체
    const QList<QGraphicsItem *> items = m_scene->items();
    for (int i = 0; i < items.size(); ++i)
        if (!m_before.contains(items.at(i)) && dynamic_cast<CadItem *>(items.at(i)) &&
            !dynamic_cast<CadItem *>(items.at(i)->parentItem()))
            fresh << items.at(i);
    QString owner, key;
    if (!ownerOf(m_scene, m_targets.first().tag, owner, key))
        return;
    QList<ViewEditGeo> removed, removedAdded, added;
    bool replaced = false;                               // TRIM 처럼 원래 객체를 지우고 조각으로 바꿨나
    for (int i = 0; i < m_targets.size(); ++i) {
        const Target &t = m_targets.at(i);
        QString o, k;
        if (!ownerOf(m_scene, t.tag, o, k) || o != owner || k != key)
            continue;
        QList<ViewEditGeo> after;
        if (t.item->scene() == m_scene) {
            after << ViewEditGeo::of(t.item);
        } else {
            replaced = true;
            for (int f = 0; f < fresh.size(); ++f) {
                const ViewEditGeo g = ViewEditGeo::of(fresh.at(f));
                if (g.type != ViewEditGeo::Line && g.type != ViewEditGeo::Arc)
                    continue;                            // 타원·폴리라인 조각은 사용자 선으로 남김 (원래 것만 지운 것으로 기억)
                after << g;
                fresh.at(f)->setData(MECH_VIEW_ID, t.tag);
                if (!t.extrudeId.isEmpty())
                    fresh.at(f)->setData(MECH_EXTRUDE_ID, t.extrudeId);
                if (!t.partId.isEmpty())
                    fresh.at(f)->setData(MECH_DATA_PART_ID, t.partId);
            }
        }
        QList<ViewEditGeo> gone;
        gone << t.before;
        for (int a = 0; a < after.size(); ++a)
            subtractFrom(gone, after.at(a));
        if (t.added)
            removedAdded << gone;
        else
            removed << gone;
        for (int a = 0; a < after.size(); ++a) {         // 늘인 구간
            QList<ViewEditGeo> more = after.at(a).minus(t.before);
            for (int m = 0; m < more.size(); ++m) {
                more[m].tag = t.tag;
                added << more.at(m);
            }
        }
    }
    if (!replaced)                                       // R 호·모따기 선
        for (int f = 0; f < fresh.size(); ++f) {
            ViewEditGeo g = ViewEditGeo::of(fresh.at(f));
            if (g.type != ViewEditGeo::Line && g.type != ViewEditGeo::Arc)
                continue;
            g.tag = m_targets.first().tag;
            added << g;
            fresh.at(f)->setData(MECH_VIEW_ID, g.tag);
            fresh.at(f)->setData(MECH_EXTRUDE_ID, QLatin1String(kAddedId));
        }
    for (int i = 0; i < removed.size(); ++i) {
        removed[i].layer.clear();
        removed[i].tag.clear();
    }
    addRecord(m_ctx, m_scene, owner, key, removed, removedAdded, added);
}
