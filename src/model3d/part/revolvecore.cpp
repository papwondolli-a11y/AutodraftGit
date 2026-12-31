#include "revolvecore.h"

#include "booltool.h"
#include "cadcommands.h"
#include "commanddock.h"
#include "extrudefeature.h"
#include "halfview.h"
#include "iappcontext.h"
#include "mechmodel3d.h"
#include "mechparttag.h"
#include "mygraphicsscene.h"
#include "outlinekeep.h"
#include "partplacement.h"
#include "plateview.h"
#include "projectionview.h"
#include "revolveprofile.h"
#include "scenesymbolregistry.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUndoStack>
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace {

QString trC(const char *s) { return QCoreApplication::translate("RevolveCore", s); }

struct Span {
    double a = 0.0, b = 0.0;
};

// 반지름 r 에서 재료가 있는 축 방향 구간들 (짝수-홀수 규칙: 구멍 고리도 같은 방법으로 빠짐)
QList<Span> materialSpans(const QList<RevolveLoop> &loops, double r)
{
    QList<double> xs;
    for (int i = 0; i < loops.size(); ++i) {
        const QPolygonF &p = loops.at(i).pts;
        for (int k = 0; k < p.size(); ++k) {
            const QPointF a = p.at(k), b = p.at((k + 1) % p.size());
            if ((a.y() > r) == (b.y() > r))
                continue;
            xs << a.x() + (b.x() - a.x()) * (r - a.y()) / (b.y() - a.y());
        }
    }
    std::sort(xs.begin(), xs.end());
    QList<Span> out;
    for (int i = 0; i + 1 < xs.size(); i += 2)
        if (xs.at(i + 1) - xs.at(i) > 1e-6)
            out << Span{xs.at(i), xs.at(i + 1)};
    return out;
}

// 재료 속에 통째로 드는 막대: 반지름 r ± half, 축 방향 a ~ b
struct Rod {
    double r = 0.0, half = 0.0, a = 0.0, b = 0.0;
};

bool findRod(const QList<RevolveLoop> &loops, Rod &out)
{
    // 단면이 꺾이는 반지름들 사이의 띠마다 가장 긴 재료 구간을 찾고, 가장 긴 것(길이가 비슷하면 두꺼운 띠)을 고름
    QList<double> rs;
    double rMax = 0.0;
    for (int i = 0; i < loops.size(); ++i)
        for (int k = 0; k < loops.at(i).pts.size(); ++k) {
            rs << std::max(0.0, loops.at(i).pts.at(k).y());
            rMax = std::max(rMax, rs.last());
        }
    if (rMax < 1e-6)
        return false;
    rs << 0.0;
    std::sort(rs.begin(), rs.end());
    double best = 0.0;
    for (int i = 0; i + 1 < rs.size(); ++i) {
        const double w = rs.at(i + 1) - rs.at(i);
        if (w < rMax * 1e-3)
            continue;                                   // R 을 나눈 짧은 조각 사이의 얇은 띠
        Rod c;
        c.r = 0.5 * (rs.at(i) + rs.at(i + 1));
        c.half = std::min(0.15 * w, 0.05 * rMax);
        // 경사·둥근 면에서도 막대가 삐져나오지 않게 띠의 아래·가운데·위에서 모두 재료인 구간
        const QList<Span> mid = materialSpans(loops, c.r);
        const QList<Span> lo = materialSpans(loops, c.r - 2.0 * c.half), hi = materialSpans(loops, c.r + 2.0 * c.half);
        for (int m = 0; m < mid.size(); ++m)
            for (int l = 0; l < lo.size(); ++l)
                for (int h = 0; h < hi.size(); ++h) {
                    const double a = std::max(mid.at(m).a, std::max(lo.at(l).a, hi.at(h).a));
                    const double b = std::min(mid.at(m).b, std::min(lo.at(l).b, hi.at(h).b));
                    if (b - a < rMax * 1e-3)
                        continue;
                    const double score = (b - a) + 0.2 * w;
                    if (score <= best)
                        continue;
                    best = score;
                    const double in = 0.02 * (b - a);   // 끝면에서도 조금 안쪽
                    c.a = a + in;
                    c.b = b - in;
                    out = c;
                }
    }
    return best > 0.0;
}

// 가로 축 회전체의 단면·축. 세로·비스듬한 축이면 false
bool horizontalSection(MyGraphicsScene *scene, const QString &uuid, QList<RevolveLoop> &loops, QPointF &a0, double &dir,
                       QPointF *ref = nullptr)
{
    double angleDeg = 0.0;
    QString name;
    if (!scene || !scene->symbolRegistry()->hasSymbol(uuid) ||
        scene->symbolRegistry()->symbolInfo(uuid).type != QLatin1String("MechRevolve") ||
        !MechModel3D::revolveSection(scene, uuid, loops, a0, angleDeg, name, ref) || loops.isEmpty())
        return false;
    const double r = qDegreesToRadians(angleDeg);
    if (std::fabs(std::sin(r)) > 1e-6)
        return false;
    dir = std::cos(r) > 0.0 ? 1.0 : -1.0;               // 축을 오른쪽→왼쪽으로 그렸으면 -1
    return true;
}

QJsonArray viewsArray(const SymbolInfo &info)
{
    return QJsonDocument::fromJson(info.props.value(QStringLiteral("Views")).toString().toUtf8()).array();
}

void setRecord(QUndoStack *undo, SceneSymbolRegistry *reg, const QString &uuid, const SymbolInfo &o, const SymbolInfo &n)
{
    if (undo)
        undo->push(new UpdateRegistryCommand(reg, uuid, o, n));
    else
        reg->registerSymbol(uuid, n);
}

} // namespace

QString RevolveCore::coreOf(MyGraphicsScene *scene, const QString &plateUuid)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(plateUuid))
        return QString();
    return scene->symbolRegistry()->symbolInfo(plateUuid).props.value(QStringLiteral("CoreOf")).toString();
}

bool RevolveCore::shape(MyGraphicsScene *scene, const QString &revolveUuid, QPainterPath &area, double &halfZ)
{
    QList<RevolveLoop> loops;
    QPointF a0;
    double dir = 1.0;
    Rod rod;
    if (!horizontalSection(scene, revolveUuid, loops, a0, dir) || !findRod(loops, rod))
        return false;
    // 위·아래 두 개 → 외곽 상자의 가운데가 축선 (판 기준점·대칭 계산이 축을 기준으로 되게)
    area = QPainterPath();
    const double x = a0.x() + (dir > 0.0 ? rod.a : -rod.b);
    for (int s = -1; s <= 1; s += 2)
        area.addRect(QRectF(x, a0.y() + s * rod.r - rod.half, rod.b - rod.a, 2.0 * rod.half));
    halfZ = rod.half;
    return true;
}

QList<RevolveCore::TopView> RevolveCore::topViewsAt(MyGraphicsScene *scene, const QPointF &pos)
{
    QList<TopView> out;
    if (!scene)
        return out;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechRevolve"))
            continue;
        const QJsonArray views = viewsArray(it.value());
        bool any = false;                               // 기록만 보고 먼저 거름 (단면 계산은 느림)
        for (int i = 0; i < views.size() && !any; ++i)
            any = views.at(i).toObject().value(QStringLiteral("kind")).toInt() == ProjectionView::Top;
        if (!any)
            continue;
        // 다른 곳에 배치해 쓰는 원본(부품도)은 제외. 제자리에서 판에 합친 회전체는 그 판에 붙이면 됨
        if (PartPlacement::hasPlacements(scene, it.key())) {
            const QStringList plates = PartPlacement::platesOfRevolve(scene, it.key());
            if (plates.size() != 1 || !PartPlacement::revolvesInPlace(scene, plates.first()).contains(it.key()))
                continue;
        }
        QList<RevolveLoop> loops;
        QPointF a0, ref;
        double dir = 1.0;
        if (!horizontalSection(scene, it.key(), loops, a0, dir, &ref))
            continue;
        double x0 = 1e300, x1 = -1e300, rMax = 0.0;
        for (int i = 0; i < loops.size(); ++i)
            for (int k = 0; k < loops.at(i).pts.size(); ++k) {
                const QPointF &p = loops.at(i).pts.at(k);
                x0 = std::min(x0, a0.x() + dir * p.x());
                x1 = std::max(x1, a0.x() + dir * p.x());
                rMax = std::max(rMax, p.y());
            }
        for (int i = 0; i < views.size(); ++i) {
            const QJsonObject v = views.at(i).toObject();
            if (v.value(QStringLiteral("kind")).toInt() != ProjectionView::Top || v.value(QStringLiteral("concealed")).toBool())
                continue;
            double y = a0.y() + dir * v.value(QStringLiteral("param")).toDouble();
            if (v.contains(QStringLiteral("ay")))
                y = v.value(QStringLiteral("ay")).toDouble() + ref.y() - v.value(QStringLiteral("ry")).toDouble();
            TopView t;
            t.revolve = it.key();
            t.viewId = v.value(QStringLiteral("id")).toString();
            t.rect = QRectF(x0, y - rMax, x1 - x0, 2.0 * rMax);
            t.a0 = a0;
            if (t.rect.contains(pos))
                out << t;
        }
    }
    return out;
}

double RevolveCore::outerRadius(MyGraphicsScene *scene, const QString &revolveUuid, double x0, double x1)
{
    QList<RevolveLoop> loops;
    QPointF a0;
    double dir = 1.0, r = 0.0;
    if (!horizontalSection(scene, revolveUuid, loops, a0, dir))
        return 0.0;
    const double lo = dir > 0.0 ? x0 - a0.x() : a0.x() - x1, hi = dir > 0.0 ? x1 - a0.x() : a0.x() - x0;
    for (int i = 0; i < loops.size(); ++i) {
        const QPolygonF &p = loops.at(i).pts;
        for (int k = 0; k < p.size(); ++k) {
            const QPointF a = p.at(k), b = p.at((k + 1) % p.size());
            const double s0 = std::max(lo, std::min(a.x(), b.x())), s1 = std::min(hi, std::max(a.x(), b.x()));
            if (s1 < s0)
                continue;
            if (std::fabs(b.x() - a.x()) < 1e-9) {
                r = std::max(r, std::max(a.y(), b.y()));
                continue;
            }
            const double m = (b.y() - a.y()) / (b.x() - a.x());
            r = std::max(r, std::max(a.y() + m * (s0 - a.x()), a.y() + m * (s1 - a.x())));
        }
    }
    return r;
}

QString RevolveCore::coreAt(MyGraphicsScene *scene, const QPointF &pos)
{
    if (!scene)
        return QString();
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QString src = it.value().props.value(QStringLiteral("CoreOf")).toString();
        if (!src.isEmpty() && it.value().props.value(QStringLiteral("BoolInto")).toString().isEmpty() &&
            PartPlacement::sourceInPlaceShape(scene, src).contains(pos))
            return it.key();
    }
    return QString();
}

void RevolveCore::dropCoreLines(MyGraphicsScene *scene, const QString &plateUuid, QList<QLineF> &hidden)
{
    ExtrudeInfo ei;
    if (hidden.isEmpty() || coreOf(scene, plateUuid).isEmpty() || !ExtrudeFeature::resolve(scene, plateUuid, ei))
        return;
    for (int k = hidden.size() - 1; k >= 0; --k) {
        for (int r = 0; r < ei.rings.size(); ++r) {
            const QRectF box = ei.rings.at(r).boundingRect().adjusted(-1e-3, -1e-3, 1e-3, 1e-3);
            if (box.contains(hidden.at(k).p1()) && box.contains(hidden.at(k).p2())) {
                hidden.removeAt(k);
                break;
            }
        }
    }
}

void RevolveCore::syncPlacement(IAppContext *ctx, MyGraphicsScene *scene, const QString &plateUuid)
{
    const QString src = coreOf(scene, plateUuid);
    QPointF left;
    double length = 0.0;
    if (src.isEmpty() || !ctx || !PartPlacement::sourceFrame(scene, src, left, length))
        return;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const QStringList ids = PartPlacement::placements(scene);
    for (int i = 0; i < ids.size(); ++i) {
        const SymbolInfo o = reg->symbolInfo(ids.at(i));
        if (o.props.value(QStringLiteral("Source")).toString() != src ||
            o.props.value(QStringLiteral("BoolInto")).toString() != plateUuid)
            continue;
        const QPointF at(o.props.value(QStringLiteral("ox")).toDouble(), o.props.value(QStringLiteral("oy")).toDouble());
        if (std::hypot(at.x() - left.x(), at.y() - left.y()) < 1e-6)
            continue;
        SymbolInfo n = o;
        n.props[QStringLiteral("ox")] = n.props[QStringLiteral("refX")] = left.x();
        n.props[QStringLiteral("oy")] = n.props[QStringLiteral("refY")] = left.y();
        setRecord(ctx->undoStack(), reg, ids.at(i), o, n);
    }
}

// 회전체의 투상도 기록을 판의 것으로 옮김 (뷰 UUID·놓인 자리 그대로 → 그린 공간·치수가 제자리에 남음)
void RevolveCore::moveViews(IAppContext *ctx, MyGraphicsScene *scene, const QString &revolveUuid, const QString &plateUuid)
{
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const SymbolInfo ro = reg->symbolInfo(revolveUuid), po = reg->symbolInfo(plateUuid);
    QPointF ra, rref, pa, pref;
    double rang = 0.0, pang = 0.0;
    QString nm;
    if (!ProjectionView::partFrame(scene, revolveUuid, ra, rang, nm, &rref) ||
        !ProjectionView::partFrame(scene, plateUuid, pa, pang, nm, &pref))
        return;
    // 측면도는 회전체에 직접 붙은 것(받침대·끝면 구멍·윤곽 남기기·반쪽 보기)이 없을 때만 — 있으면 그 기록이 뷰를 잃음
    bool side = ExtrudeFeature::attachedTo(scene, revolveUuid).isEmpty() && ProjectionView::holesOf(scene, revolveUuid).isEmpty() &&
                OutlineKeep::of(scene, revolveUuid).isEmpty() && !HalfView::hasRoundHalf(scene, revolveUuid) &&
                std::cos(qDegreesToRadians(rang)) > 0.0;
    const QJsonArray views = viewsArray(ro);
    QJsonArray keep, moved = viewsArray(po);
    int n = 0, left = 0;
    for (int i = 0; i < views.size(); ++i) {
        QJsonObject v = views.at(i).toObject();
        const int kind = v.value(QStringLiteral("kind")).toInt();
        const bool isSide = kind == ProjectionView::Left || kind == ProjectionView::Right;
        if (kind != ProjectionView::Top && !(isSide && side)) {
            keep.append(v);
            left += isSide ? 1 : 0;
            continue;
        }
        QPointF anc = ProjectionView::anchorFor(kind, ra, rang, v.value(QStringLiteral("param")).toDouble());
        if (v.contains(QStringLiteral("ax")))
            anc = QPointF(v.value(QStringLiteral("ax")).toDouble() + rref.x() - v.value(QStringLiteral("rx")).toDouble(),
                          v.value(QStringLiteral("ay")).toDouble() + rref.y() - v.value(QStringLiteral("ry")).toDouble());
        v.insert(QStringLiteral("ax"), anc.x());
        v.insert(QStringLiteral("ay"), anc.y());
        v.insert(QStringLiteral("rx"), pref.x());
        v.insert(QStringLiteral("ry"), pref.y());
        v.insert(QStringLiteral("param"), ProjectionView::paramFor(kind, pa, 0.0, anc));
        moved.append(v);
        ++n;
    }
    if (n == 0)
        return;
    SymbolInfo rn = ro, pn = po;
    rn.props[QStringLiteral("Views")] = QString::fromUtf8(QJsonDocument(keep).toJson(QJsonDocument::Compact));
    pn.props[QStringLiteral("Views")] = QString::fromUtf8(QJsonDocument(moved).toJson(QJsonDocument::Compact));
    setRecord(ctx->undoStack(), reg, revolveUuid, ro, rn);
    setRecord(ctx->undoStack(), reg, plateUuid, po, pn);
    if (left > 0 && ctx->commandDock())
        ctx->commandDock()->logMessage(
            trC("'%1' 의 측면도에는 회전체에 직접 붙은 받침대·구멍이 있어 새 돌기를 그리지 않습니다 (정면도·평면도·3D 에는 나옵니다).").arg(ro.name),
            CommandDock::Warning);
}

QString RevolveCore::ensure(IAppContext *ctx, MyGraphicsScene *scene, const QString &revolveUuid, QString *error)
{
    if (!ctx || !scene || !scene->symbolRegistry()->hasSymbol(revolveUuid))
        return QString();
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    QUndoStack *undo = ctx->undoStack();
    // 이미 제자리에서 판에 합친 회전체 → 그 판에 (평면도 기록만 옮김)
    const QStringList plates = PartPlacement::platesOfRevolve(scene, revolveUuid);
    if (!plates.isEmpty()) {
        moveViews(ctx, scene, revolveUuid, plates.first());
        return plates.first();
    }
    QPainterPath area;
    double halfZ = 0.0;
    if (!shape(scene, revolveUuid, area, halfZ)) {
        if (error)
            *error = trC("이 회전체에는 돌기를 붙일 수 없습니다 (축이 가로인 단면 회전체만 됩니다).");
        return QString();
    }
    // 심 판 기록 — 스케치 선이 없으므로 처음부터 스케치 숨김. Region·Box 는 참고용, 모양은 늘 shape() 로 계산
    const QString name = reg->symbolInfo(revolveUuid).name;
    const QRectF b = area.boundingRect();
    QMap<QString, QVariant> props;
    props[QStringLiteral("Name")] = name;
    props[QStringLiteral("Host")] = QString();
    props[QStringLiteral("Standalone")] = true;
    props[QStringLiteral("CoreOf")] = revolveUuid;
    props[QStringLiteral("SketchHidden")] = true;
    props[QStringLiteral("Box")] =
        QString::fromUtf8(QJsonDocument(QJsonArray{b.x(), b.y(), b.width(), b.height()}).toJson(QJsonDocument::Compact));
    props[QStringLiteral("Picks")] = QStringLiteral("[]");
    props[QStringLiteral("Offset")] = 0.0;
    props[QStringLiteral("Depth")] = 2.0 * halfZ;
    props[QStringLiteral("Symmetric")] = true;
    props[QStringLiteral("Merge")] = false;
    const QPointF ref = b.topLeft();
    const QString core = MechPartTag::registerPart(scene, undo, nullptr, QStringLiteral("MechExtrude"),
                                                   trC("%1 몸체").arg(name), props, ref, 0.0, &ref);
    if (core.isEmpty()) {
        if (error)
            *error = trC("부품 등록에 실패했습니다.");
        return QString();
    }
    // 회전체를 그린 자리에 배치해 합침 (부품 합치기와 같은 경로)
    QString err;
    const QString pid = PartPlacement::placeInPlace(ctx, scene, revolveUuid, &err);
    if (pid.isEmpty() || !ExtrudeFeature::setBool(scene, undo, core, pid, ExtrudeFeature::BoolUnion, QString(), &err)) {
        if (!pid.isEmpty())
            PartPlacement::removePlacement(ctx, scene, pid);
        const SymbolInfo ci = reg->symbolInfo(core);
        if (undo)
            undo->push(new UnregisterSymbolCommand(reg, core, ci));
        else
            reg->unregisterSymbol(core);
        if (error)
            *error = err.isEmpty() ? trC("회전체를 합치지 못했습니다.") : err;
        return QString();
    }
    PartPlacement::redraw(ctx, scene, pid);             // 배치 선은 부품 외형에 흡수
    moveViews(ctx, scene, revolveUuid, core);
    return core;
}
