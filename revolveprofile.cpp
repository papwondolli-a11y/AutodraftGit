#include "revolveprofile.h"
#include "cadcommands.h"

#include "advancedboundaryfinder.h"
#include "caditem.h"
#include "myarc.h"
#include "myline.h"
#include "extrudefeature.h"
#include "drawingsettingscommand.h"
#include "hatchitem.h"
#include "holedata.h"
#include "holefeature.h"
#include "holeitem.h"
#include "mechpartdata.h"
#include "mechparttag.h"
#include "mygraphicsscene.h"
#include "scenesymbolregistry.h"
#include "textitem.h"

#include <QUndoStack>
#include <QHash>
#include <QPainterPathStroker>
#include <QSet>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTransform>
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace {

const double kSnap = 1e-6;   // 좌표 정리 단위 (mm)

double snap(double v)
{
    const double r = std::round(v / kSnap) * kSnap;
    return (std::fabs(r) < kSnap) ? 0.0 : r;
}

double signedArea(const QPolygonF &p)
{
    double a = 0.0;
    for (int i = 0; i < p.size(); ++i) {
        const QPointF &u = p.at(i);
        const QPointF &v = p.at((i + 1) % p.size());
        a += u.x() * v.y() - v.x() * u.y();
    }
    return a * 0.5;
}

double absAreaSum(const QPainterPath &path)
{
    double a = 0.0;
    const QList<QPolygonF> polys = path.toFillPolygons();
    for (int i = 0; i < polys.size(); ++i)
        a += std::fabs(signedArea(polys.at(i)));
    return a;
}

// 닫힘점·연속 중복점 제거 + 좌표 정리
QPolygonF cleanLoop(const QPolygonF &in)
{
    QPolygonF out;
    for (int i = 0; i < in.size(); ++i) {
        const QPointF p(snap(in.at(i).x()), std::max(0.0, snap(in.at(i).y())));
        if (!out.isEmpty() && QLineF(out.last(), p).length() < 1e-5)
            continue;
        out << p;
    }
    while (out.size() > 1 && QLineF(out.first(), out.last()).length() < 1e-5)
        out.removeLast();
    return out;
}

// 도면 좌표 → 축 좌표 (x = 축 방향, y = 축에서 떨어진 쪽, 위쪽 +)
QTransform toAxisFrame(const QPointF &a0, const QPointF &a1)
{
    const double ang = std::atan2(a1.y() - a0.y(), a1.x() - a0.x());
    const double c = std::cos(ang), s = std::sin(ang);
    // x' = c(x-ax) + s(y-ay), y' = -s(x-ax) + c(y-ay)
    return QTransform(c, -s, s, c, -(c * a0.x() + s * a0.y()), s * a0.x() - c * a0.y());
}

// 정렬: 구멍 먼저 → 지름 → 시작 위치
bool cylinderLess(const RevolveCylinder &l, const RevolveCylinder &r)
{
    if (l.hole != r.hole)
        return l.hole;
    if (std::fabs(l.diameter - r.diameter) > 1e-6)
        return l.diameter < r.diameter;
    return l.x0 < r.x0;
}

} // namespace

QString RevolveCylinder::keyFor(bool hole, double diameter)
{
    const double d = std::round(diameter * 1000.0) / 1000.0;
    return QStringLiteral("%1:%2").arg(hole ? QStringLiteral("H") : QStringLiteral("S"), QString::number(d, 'g', 10));
}

QString RevolveCylinder::key() const
{
    return keyFor(hole, diameter);
}

void RevolveProfile::normalizeAxis(QPointF &a0, QPointF &a1)
{
    const double dx = a1.x() - a0.x(), dy = a1.y() - a0.y();
    if (dx < -1e-9 || (std::fabs(dx) <= 1e-9 && dy < 0.0))
        std::swap(a0, a1);
}

namespace {
// 축 좌표의 위쪽 단면, 아래쪽 단면(위로 뒤집은 것)
bool splitHalves(const QList<QPainterPath> &hatchPaths, const QPointF &a0, const QPointF &a1, QPainterPath &up,
                 QPainterPath &loMirrored)
{
    if (hatchPaths.isEmpty() || QLineF(a0, a1).length() < 1e-6)
        return false;
    const QTransform t = toAxisFrame(a0, a1);
    QPainterPath all;
    for (int i = 0; i < hatchPaths.size(); ++i) {
        QPainterPath p = t.map(hatchPaths.at(i));
        p.setFillRule(Qt::OddEvenFill);
        all = all.isEmpty() ? p : all.united(p);
    }
    const QRectF br = all.boundingRect();
    if (br.isEmpty())
        return false;
    const double w = br.width() + 2.0;
    const double h = std::max(std::fabs(br.top()), std::fabs(br.bottom())) + 1.0;
    QPainterPath upper, lower;
    upper.addRect(QRectF(br.left() - 1.0, 0.0, w, h));
    lower.addRect(QRectF(br.left() - 1.0, -h, w, h));
    up = all.intersected(upper);
    QTransform mirror;
    mirror.scale(1.0, -1.0);
    loMirrored = mirror.map(all.intersected(lower));
    return true;
}
} // namespace

void RevolveProfile::sideInfo(const QList<QPainterPath> &hatchPaths, const QPointF &a0, const QPointF &a1,
                              bool &hasUpper, bool &hasLower, bool &symmetric)
{
    hasUpper = hasLower = false;
    symmetric = true;
    QPainterPath up, lo;
    if (!splitHalves(hatchPaths, a0, a1, up, lo))
        return;
    const double au = absAreaSum(up), al = absAreaSum(lo);
    hasUpper = au > 1e-6;
    hasLower = al > 1e-6;
    if (hasUpper && hasLower) {
        const double diff = absAreaSum(up.subtracted(lo)) + absAreaSum(lo.subtracted(up));
        symmetric = diff <= std::max(au, al) * 1e-4 + 1e-3;
    }
}

QList<RevolveLoop> RevolveProfile::sectionLoops(const QList<QPainterPath> &hatchPaths, const QPointF &a0,
                                                const QPointF &a1, int side)
{
    QList<RevolveLoop> loops;
    QPainterPath up, lo;
    if (!splitHalves(hatchPaths, a0, a1, up, lo))
        return loops;
    // 쪽 고르기: 지정이 없으면 넓은 쪽 (전단면이 대칭이면 아무 쪽이나 같다)
    if (side == SideLower || (side == SideAuto && absAreaSum(lo) > absAreaSum(up) * 1.000001))
        up = lo;
    // 변을 맞대고 붙은 공간들을 한 고리로 합침 (2026-12-05): QPainterPath::united 는 변을 공유하는 다각형을
    //   하나로 합치지 않아(시험: 원기둥 모따기 조각 3개 → 고리 3개) 회전체 3D 가 속에 원판 면을 가진 덩어리 여러 개가 됨
    //   → Blender 열린 변 128·불리언 실패. simplified() 는 채움 규칙대로 바깥 윤곽을 다시 만들어 하나로 (구멍 고리는 그대로)
    up = up.simplified();

    const QList<QPolygonF> polys = up.toSubpathPolygons();
    QList<QPolygonF> clean;
    for (int i = 0; i < polys.size(); ++i) {
        const QPolygonF c = cleanLoop(polys.at(i));
        if (c.size() >= 3 && std::fabs(signedArea(c)) > 1e-6)
            clean << c;
    }
    // 안쪽 구멍 판정: 다른 고리 안에 든 횟수(홀수 = 구멍)
    for (int i = 0; i < clean.size(); ++i) {
        const QPolygonF &ci = clean.at(i);
        // 판정점: 첫 변 가운데에서 고리 안쪽으로 아주 조금
        QPointF probe = (ci.at(0) + ci.at(1)) * 0.5;
        int depth = 0;
        for (int j = 0; j < clean.size(); ++j)
            if (j != i && clean.at(j).containsPoint(probe, Qt::OddEvenFill) &&
                std::fabs(signedArea(clean.at(j))) > std::fabs(signedArea(ci)))
                ++depth;
        RevolveLoop lp;
        lp.hole = (depth % 2) == 1;
        lp.pts = ci;
        const double a = signedArea(ci);
        if ((!lp.hole && a < 0.0) || (lp.hole && a > 0.0))   // 바깥 = 반시계, 구멍 = 시계
            std::reverse(lp.pts.begin(), lp.pts.end());
        loops << lp;
    }
    return loops;
}

QList<RevolveCylinder> RevolveProfile::cylinders(const QList<RevolveLoop> &loops)
{
    QList<RevolveCylinder> raw;
    for (int i = 0; i < loops.size(); ++i) {
        const QPolygonF &p = loops.at(i).pts;
        for (int k = 0; k < p.size(); ++k) {
            const QPointF a = p.at(k), b = p.at((k + 1) % p.size());
            if (std::fabs(a.y() - b.y()) > 1e-5 || a.y() < 1e-4 || std::fabs(b.x() - a.x()) < 1e-3)
                continue;
            // 재료는 진행 방향 왼쪽: +x 로 가면 재료가 위(r 큰 쪽) → 구멍 면
            RevolveCylinder c;
            c.hole = b.x() > a.x();
            c.diameter = std::round((a.y() + b.y()) * 1e4) / 1e4;   // 지름 = 2r
            c.x0 = std::min(a.x(), b.x());
            c.x1 = std::max(a.x(), b.x());
            raw << c;
        }
    }
    std::sort(raw.begin(), raw.end(), cylinderLess);
    QList<RevolveCylinder> out;
    for (int i = 0; i < raw.size(); ++i) {
        const RevolveCylinder &c = raw.at(i);
        if (!out.isEmpty()) {
            RevolveCylinder &last = out.last();
            if (last.hole == c.hole && std::fabs(last.diameter - c.diameter) < 1e-6 && c.x0 <= last.x1 + 1e-6) {
                last.x1 = std::max(last.x1, c.x1);
                continue;
            }
        }
        out << c;
    }
    return out;
}

QList<RevolveCylinder> RevolveProfile::mergedByKey(const QList<RevolveCylinder> &cyls)
{
    QList<RevolveCylinder> out;
    for (int i = 0; i < cyls.size(); ++i) {
        bool merged = false;
        for (int j = 0; j < out.size(); ++j) {
            if (out.at(j).key() == cyls.at(i).key()) {
                out[j].x1 += cyls.at(i).x1 - cyls.at(i).x0;   // x0..x1 = 0..길이 합
                merged = true;
                break;
            }
        }
        if (!merged) {
            RevolveCylinder c = cyls.at(i);
            c.x1 = c.x1 - c.x0;
            c.x0 = 0.0;
            out << c;
        }
    }
    return out;
}

QString RevolveProfile::fitsToJson(const QMap<QString, QString> &fits)
{
    QJsonObject o;
    for (QMap<QString, QString>::const_iterator it = fits.constBegin(); it != fits.constEnd(); ++it)
        if (!it.value().trimmed().isEmpty())
            o.insert(it.key(), it.value().trimmed());
    return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

QMap<QString, QString> RevolveProfile::fitsFromJson(const QString &json)
{
    QMap<QString, QString> out;
    const QJsonObject o = QJsonDocument::fromJson(json.toUtf8()).object();
    for (QJsonObject::const_iterator it = o.constBegin(); it != o.constEnd(); ++it)
        out.insert(it.key(), it.value().toString());
    return out;
}

bool RevolveProfile::taggedHatches(MyGraphicsScene *scene, const QString &uuid, QList<QPainterPath> &paths,
                                   QPointF &ref)
{
    paths.clear();
    if (!scene || uuid.isEmpty())
        return false;
    QRectF box;
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        const HatchItem *h = dynamic_cast<const HatchItem *>(items.at(i));
        if (!h || h->data(MECH_DATA_PART_ID).toString() != uuid)
            continue;
        const QPainterPath p = h->sceneTransform().map(h->geometryPath());
        paths << p;
        box = box.isNull() ? p.boundingRect() : box.united(p.boundingRect());
    }
    if (paths.isEmpty())
        return false;
    ref = QPointF(box.left(), box.top());
    return true;
}

QPointF RevolveProfile::axisOrigin(const SymbolInfo &info, const QPointF &ref)
{
    const QMap<QString, QVariant> &p = info.props;
    QPointF o(p.value(QStringLiteral("ox")).toDouble(), p.value(QStringLiteral("oy")).toDouble());
    if (p.contains(QStringLiteral("refX")) && p.contains(QStringLiteral("refY")))
        o += ref - QPointF(p.value(QStringLiteral("refX")).toDouble(), p.value(QStringLiteral("refY")).toDouble());
    return o;
}

namespace {
double filledArea(const QPainterPath &p)
{
    double sum = 0.0;
    const QList<QPolygonF> polys = p.simplified().toSubpathPolygons();
    for (int i = 0; i < polys.size(); ++i) {
        const QPolygonF &g = polys.at(i);
        for (int k = 0; k < g.size(); ++k)
            sum += g.at(k).x() * g.at((k + 1) % g.size()).y() - g.at((k + 1) % g.size()).x() * g.at(k).y();
    }
    return std::fabs(sum) * 0.5;                        // 구멍 고리는 방향이 반대라 저절로 빠짐
}

// 단면을 회전축 한쪽(위)으로 모음 — 위 반만 그린 것과 아래 반만 그린 것도 같은 부품으로 보게
QPainterPath foldedSection(const QList<QPainterPath> &paths, const QPointF &o, double ang)
{
    QPainterPath all;
    for (int i = 0; i < paths.size(); ++i) {
        QPainterPath p = paths.at(i);
        p.setFillRule(Qt::OddEvenFill);
        all = all.isEmpty() ? p : all.united(p);
    }
    if (all.isEmpty())
        return all;
    QTransform t;                                       // 축을 X 축으로 (도면 → 축 기준)
    t.rotateRadians(-ang);
    t.translate(-o.x(), -o.y());
    const QPainterPath q = t.map(all);
    const QRectF b = q.boundingRect().adjusted(-1.0, -1.0, 1.0, 1.0);
    const double h = std::max(std::fabs(b.top()), std::fabs(b.bottom())) + 1.0;
    QPainterPath up, lo;
    up.addRect(QRectF(b.left(), 0.0, b.width(), h));
    lo.addRect(QRectF(b.left(), -h, b.width(), h));
    return q.intersected(up).united(QTransform::fromScale(1.0, -1.0).map(q.intersected(lo)));
}
} // namespace

QString RevolveProfile::findExisting(MyGraphicsScene *scene, const QList<QGraphicsItem *> &hatches,
                                     const QPointF &a0, const QPointF &a1, const QPainterPath &area)
{
    if (!scene)
        return QString();
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    QList<QPainterPath> picked;
    if (!area.isEmpty())
        picked << area;
    for (int i = 0; i < hatches.size(); ++i) {
        const QString id = hatches.at(i)->data(MECH_DATA_PART_ID).toString();
        if (!id.isEmpty() && reg->hasSymbol(id) && reg->symbolInfo(id).type == QLatin1String("MechRevolve"))
            return id;
        const HatchItem *h = dynamic_cast<const HatchItem *>(hatches.at(i));
        if (h)
            picked << h->sceneTransform().map(h->geometryPath());
    }
    const double ang = std::atan2(a1.y() - a0.y(), a1.x() - a0.x());
    const QPainterPath sel = foldedSection(picked, a0, ang);
    const double selArea = filledArea(sel);
    if (selArea < 1e-9)
        return QString();
    QString best;
    double bestShare = 0.5;                             // 작은 쪽 넓이의 절반은 겹쳐야 같은 부품
    const QMap<QString, SymbolInfo> &all = reg->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechRevolve"))
            continue;
        QList<QPainterPath> paths;
        QPointF ref;
        if (!partPaths(scene, it.key(), paths, ref))
            continue;
        const QMap<QString, QVariant> &pr = it.value().props;
        const QPointF o = axisOrigin(it.value(), ref);
        const double b = qDegreesToRadians(pr.value(QStringLiteral("angleDeg")).toDouble());
        if (std::fabs(std::sin(ang - b)) > 1e-6)
            continue;                                         // 축 방향이 다름
        const double dist = std::fabs(-(a0.x() - o.x()) * std::sin(b) + (a0.y() - o.y()) * std::cos(b));
        if (dist > 0.01)
            continue;                                         // 같은 축선이 아님
        const QPainterPath old = foldedSection(paths, a0, ang);
        const double oldArea = filledArea(old);
        if (oldArea < 1e-9 || !old.boundingRect().intersects(sel.boundingRect()))
            continue;
        const double share = filledArea(old.intersected(sel)) / std::min(oldArea, selArea);
        if (share >= bestShare) {
            bestShare = share;
            best = it.key();
        }
    }
    return best;
}

QString RevolveProfile::registerRevolve(MyGraphicsScene *scene, QUndoStack *undo,
                                        const QList<QGraphicsItem *> &hatches, const QPointF &a0in,
                                        const QPointF &a1in, const QString &namePrefix,
                                        const QMap<QString, QString> &fits, int side, const QString &existingUuid,
                                        QString *error)
{
    QPointF a0 = a0in, a1 = a1in;
    normalizeAxis(a0, a1);
    if (!scene || hatches.isEmpty()) {
        if (error)
            *error = QStringLiteral("해칭이 없습니다.");
        return QString();
    }
    QList<QPainterPath> paths;
    QRectF box;
    for (int i = 0; i < hatches.size(); ++i) {
        const HatchItem *h = dynamic_cast<const HatchItem *>(hatches.at(i));
        if (!h) {
            if (error)
                *error = QStringLiteral("해칭이 아닌 객체가 섞여 있습니다.");
            return QString();
        }
        const QPainterPath p = h->sceneTransform().map(h->geometryPath());
        paths << p;
        box = box.isNull() ? p.boundingRect() : box.united(p.boundingRect());
    }
    const QList<RevolveLoop> loops = sectionLoops(paths, a0, a1, side);
    if (loops.isEmpty()) {
        if (error)
            *error = QStringLiteral("해칭에서 회전 단면을 만들 수 없습니다. 회전축(중심선)이 해칭 옆을 지나는지 확인하세요.");
        return QString();
    }
    const double angleDeg = std::atan2(a1.y() - a0.y(), a1.x() - a0.x()) * 180.0 / M_PI;
    const QPointF ref(box.left(), box.top());

    // 기존 회전체 고치기: 옛 해칭 태그 떼고 새 해칭에 붙이고, 축·끼워맞춤·쪽 갱신
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    if (!existingUuid.isEmpty() && reg->hasSymbol(existingUuid)) {
        const SymbolInfo oldInfo = reg->symbolInfo(existingUuid);
        SymbolInfo info = oldInfo;
        info.props[QStringLiteral("ox")] = a0.x();
        info.props[QStringLiteral("oy")] = a0.y();
        info.props[QStringLiteral("angleDeg")] = angleDeg;
        info.props[QStringLiteral("refX")] = ref.x();
        info.props[QStringLiteral("refY")] = ref.y();
        info.props[QStringLiteral("Fits")] = fitsToJson(fits);
        info.props[QStringLiteral("Side")] = side;
        info.props.remove(QStringLiteral("Source"));
        info.props.remove(QStringLiteral("Box"));
        info.props.remove(QStringLiteral("Picks"));
        info.props.remove(QStringLiteral("Region"));
        if (namePrefix != oldInfo.props.value(QStringLiteral("Name")).toString()) {
            info.props[QStringLiteral("Name")] = namePrefix;
            info.name = namePrefix + QStringLiteral("-1");
        }
        if (undo)
            undo->push(new UpdateRegistryCommand(reg, existingUuid, oldInfo, info));
        else
            reg->registerSymbol(existingUuid, info);
        // 부품 표시 옮기기도 실행 취소에 담음 (예전엔 되돌려도 옛 해칭의 표시가 돌아오지 않아 회전체가 사라졌음)
        ItemDataCommand *tags = new ItemDataCommand();
        const QList<QGraphicsItem *> items = scene->items();
        for (int i = 0; i < items.size(); ++i)
            if (items.at(i)->data(MECH_DATA_PART_ID).toString() == existingUuid && !hatches.contains(items.at(i)))
                tags->add(items.at(i), MECH_DATA_PART_ID, QVariant());
        for (int i = 0; i < hatches.size(); ++i)
            tags->add(hatches.at(i), MECH_DATA_PART_ID, existingUuid);
        ItemDataCommand::apply(tags, undo);
        return existingUuid;
    }

    QMap<QString, QVariant> props;
    props[QStringLiteral("Name")] = namePrefix;
    props[QStringLiteral("ax1x")] = a1.x();
    props[QStringLiteral("ax1y")] = a1.y();
    props[QStringLiteral("Fits")] = fitsToJson(fits);
    props[QStringLiteral("Side")] = side;
    const QString uuid = MechPartTag::registerPart(scene, undo, hatches.first(), QStringLiteral("MechRevolve"),
                                                   namePrefix, props, a0, angleDeg, &ref);
    if (uuid.isEmpty()) {
        if (error)
            *error = QStringLiteral("부품 등록에 실패했습니다.");
        return QString();
    }
    for (int i = 1; i < hatches.size(); ++i)
        hatches.at(i)->setData(MECH_DATA_PART_ID, uuid);
    return uuid;
}

// ─────────────────────────────────────────────────────────────────────────────
// 영역(Area) 방식
// ─────────────────────────────────────────────────────────────────────────────
namespace {
QJsonArray pointsJson(const QList<QPointF> &pts)
{
    QJsonArray a;
    for (int i = 0; i < pts.size(); ++i)
        a.append(QJsonArray{pts.at(i).x(), pts.at(i).y()});
    return a;
}

QString regionJson(const QPainterPath &path)
{
    QJsonArray polys;
    const QList<QPolygonF> ps = path.toSubpathPolygons();
    for (int i = 0; i < ps.size(); ++i) {
        QJsonArray poly;
        for (int k = 0; k < ps.at(i).size(); ++k)
            poly.append(QJsonArray{ps.at(i).at(k).x(), ps.at(i).at(k).y()});
        polys.append(poly);
    }
    return QString::fromUtf8(QJsonDocument(polys).toJson(QJsonDocument::Compact));
}

QPainterPath regionFromJson(const QString &json)
{
    QPainterPath path;
    path.setFillRule(Qt::OddEvenFill);
    const QJsonArray polys = QJsonDocument::fromJson(json.toUtf8()).array();
    for (int i = 0; i < polys.size(); ++i) {
        const QJsonArray poly = polys.at(i).toArray();
        QPolygonF pg;
        for (int k = 0; k < poly.size(); ++k)
            pg << QPointF(poly.at(k).toArray().at(0).toDouble(), poly.at(k).toArray().at(1).toDouble());
        if (pg.size() >= 3)
            path.addPolygon(pg);
    }
    return path;
}
} // namespace

namespace {
// 다각형 변까지 가장 가까운 거리
double distToEdges(const QPointF &p, const QList<QPolygonF> &polys)
{
    double best = 1e300;
    for (int i = 0; i < polys.size(); ++i) {
        const QPolygonF &pg = polys.at(i);
        for (int k = 0; k + 1 < pg.size(); ++k) {
            const QPointF a = pg.at(k), b = pg.at(k + 1);
            const QPointF ab = b - a;
            const double L2 = ab.x() * ab.x() + ab.y() * ab.y();
            double t = L2 > 1e-18 ? ((p.x() - a.x()) * ab.x() + (p.y() - a.y()) * ab.y()) / L2 : 0.0;
            t = std::clamp(t, 0.0, 1.0);
            const QPointF q = a + ab * t;
            best = std::min(best, std::hypot(p.x() - q.x(), p.y() - q.y()));
        }
    }
    return best;
}
} // namespace

namespace {
// 경계 사각 안에 그려진 구멍 단면들이 차지하는 자리 (구멍 단면 선의 태그 → 원본 구멍 스펙으로 다시 계산)
//   해치 방식 부품은 투상도를 만들 때 해칭에서 구멍 자리를 뺀다. 선 영역을 못 찾아 해칭 모양으로 대신할 때
//   이 자리를 다시 채우지 않으면 단면에 구멍 홈이 생겨, 회전체 3D·측면도에 구멍끼리 잇는 고리(원)가 생긴다.
QPainterPath holeSectionArea(MyGraphicsScene *scene, const QRectF &box)
{
    QPainterPath area;
    // 원본 구멍 스펙 (HOLE_DATA_GROUP_ID → HoleItem)
    QHash<QString, MyHole> specs;
    const QList<QGraphicsItem *> all = scene->items();
    for (int i = 0; i < all.size(); ++i) {
        const HoleItem *hi = dynamic_cast<const HoleItem *>(all.at(i));
        if (!hi)
            continue;
        const QString gid = hi->data(HOLE_DATA_GROUP_ID).toString();
        if (!gid.isEmpty() && !specs.contains(gid))
            specs.insert(gid, hi->holeData());
    }
    QSet<QString> seen;
    const QList<QGraphicsItem *> items = scene->items(box, Qt::IntersectsItemShape);
    for (int i = 0; i < items.size(); ++i) {
        const QGraphicsItem *gi = items.at(i);
        const QString gid = gi->data(HOLE_SECTION_GROUP_ID).toString();
        if (gid.isEmpty() || !specs.contains(gid))
            continue;
        const QPointF top(gi->data(HOLE_SECTION_TOP_X).toDouble(), gi->data(HOLE_SECTION_TOP_Y).toDouble());
        QPointF dir(gi->data(HOLE_SECTION_DIR_X).toDouble(), gi->data(HOLE_SECTION_DIR_Y).toDouble());
        const double dl = std::hypot(dir.x(), dir.y());
        if (dl < 1e-9)
            continue;
        dir /= dl;
        // 한 구멍 단면 = 같은 원본·입구·방향의 선 여러 개 → 한 번만
        const QString key = QStringLiteral("%1|%2|%3|%4|%5").arg(gid).arg(top.x(), 0, 'f', 4).arg(top.y(), 0, 'f', 4)
                                .arg(dir.x(), 0, 'f', 4).arg(dir.y(), 0, 'f', 4);
        if (seen.contains(key))
            continue;
        seen.insert(key);
        HoleFeature tmp;
        tmp.hole = specs.value(gid);
        const QPainterPath p = tmp.frontArea(top, dir, gi->data(HOLE_SECTION_MATERIAL_THICKNESS).toDouble());
        if (!p.isEmpty())
            area = area.isEmpty() ? p : area.united(p);
    }
    return area;
}

// 구멍 자리 p 가 해칭에 닿는가 (해칭에서 뺀 자리면 경계가 딱 맞닿음 → 살짝 넓혀서 판정)
bool touchesHatch(const QPainterPath &hatchPath, const QPainterPath &p)
{
    QPainterPathStroker st;
    st.setWidth(0.2);
    return hatchPath.intersects(p.united(st.createStroke(p)));
}

// 선 영역 대신 해칭 모양을 쓸 때: 해칭에서 뺀 구멍 자리를 다시 채운 모양
QPainterPath hatchWithHoles(MyGraphicsScene *scene, const QPainterPath &hatchPath)
{
    const QRectF hb = hatchPath.boundingRect();
    const QPainterPath holes = holeSectionArea(scene, hb);
    if (holes.isEmpty())
        return hatchPath;
    // 해칭에 닿는 구멍 자리만 (다른 부품의 구멍은 제외), 해칭 경계 사각 안으로 자름
    QPainterPath fill;
    const QList<QPolygonF> hp = holes.toFillPolygons();
    for (int i = 0; i < hp.size(); ++i) {
        QPainterPath one;
        one.addPolygon(hp.at(i));
        if (touchesHatch(hatchPath, one))
            fill = fill.isEmpty() ? one : fill.united(one);
    }
    if (fill.isEmpty())
        return hatchPath;
    QPainterPath clip;
    clip.addRect(hb);
    QPainterPath out = hatchPath.united(fill.intersected(clip));
    out.setFillRule(Qt::OddEvenFill);
    return out;
}
} // namespace

namespace {
// 해칭 조각마다 안쪽 점 하나 (변에서 가장 먼 격자점 — 경계 찾기가 안정). minSize 보다 가는 조각은 건너뜀
QList<QPointF> insidePicks(const QPainterPath &path, double minSize)
{
    const QList<QPolygonF> polys = path.toFillPolygons();
    QList<QPointF> picks;
    for (int i = 0; i < polys.size(); ++i) {
        const QRectF pb = polys.at(i).boundingRect();
        if (pb.width() < minSize || pb.height() < minSize)
            continue;
        const int N = 24;
        QPointF bestPt;
        double bestD = -1.0;
        for (int a = 1; a < N; ++a) {
            for (int b = 1; b < N; ++b) {
                const QPointF q(pb.left() + pb.width() * a / N, pb.top() + pb.height() * b / N);
                if (!polys.at(i).containsPoint(q, Qt::OddEvenFill) || !path.contains(q))
                    continue;                                   // 해칭 안쪽만 (구멍·섬 제외)
                const double d = distToEdges(q, polys);
                if (d > bestD) {
                    bestD = d;
                    bestPt = q;
                }
            }
        }
        if (bestD > 0.0)
            picks << bestPt;
    }
    return picks;
}
} // namespace

namespace {
// 선 객체의 두 끝이 모두 목록의 어느 한 직선(무한 연장) 위에 있는가
bool liesOnLines(const CadItem *ci, const QList<QLineF> &lines)
{
    const MyEntity *en = lines.isEmpty() ? nullptr : ci->getEntityData();
    if (!en || en->type() != EntityType::Line)
        return false;
    const MyLine *l = static_cast<const MyLine *>(en);
    const QPointF p1 = ci->sceneTransform().map(QPointF(l->start.x, l->start.y));
    const QPointF p2 = ci->sceneTransform().map(QPointF(l->end.x, l->end.y));
    const double tol = 1e-3;
    for (int i = 0; i < lines.size(); ++i) {
        const QLineF &b = lines.at(i);
        const QPointF n = QPointF(-b.dy(), b.dx()) / b.length();
        if (std::fabs(QPointF::dotProduct(p1 - b.p1(), n)) < tol && std::fabs(QPointF::dotProduct(p2 - b.p1(), n)) < tol)
            return true;
    }
    return false;
}
} // namespace

QList<QLineF> RevolveProfile::pulleyPitchLines(MyGraphicsScene *scene, const QString &uuid, const QPointF &ref)
{
    QList<QLineF> out;
    if (!scene || !scene->symbolRegistry()->hasSymbol(uuid))
        return out;
    const QMap<QString, QVariant> pr = scene->symbolRegistry()->symbolInfo(uuid).props;
    const double rp = pr.value(QStringLiteral("GearPitchDia")).toDouble() / 2.0;
    if (rp <= 0.0 || pr.value(QStringLiteral("PulleyType")).toString().isEmpty())
        return out;
    // 등록 때 축 시작점 + 그 뒤로 해칭이 옮겨진 만큼
    const QPointF a0(pr.value(QStringLiteral("ox")).toDouble() + ref.x() - pr.value(QStringLiteral("refX")).toDouble(),
                     pr.value(QStringLiteral("oy")).toDouble() + ref.y() - pr.value(QStringLiteral("refY")).toDouble());
    const double ang = qDegreesToRadians(pr.value(QStringLiteral("angleDeg")).toDouble());
    const QPointF u(std::cos(ang), std::sin(ang)), n(-std::sin(ang), std::cos(ang));
    out << QLineF(a0 + n * rp, a0 + n * rp + u * 100.0) << QLineF(a0 - n * rp, a0 - n * rp + u * 100.0);
    return out;
}

QPainterPath RevolveProfile::hatchLineRegion(MyGraphicsScene *scene, const QPainterPath &hatchPath,
                                             const QList<QLineF> &ignoreLines)
{
    if (!scene || hatchPath.isEmpty())
        return hatchPath;
    const QRectF hb = hatchPath.boundingRect();
    const QList<QPointF> picks = insidePicks(hatchPath, 1e-6);
    if (picks.isEmpty())
        return hatchWithHoles(scene, hatchPath);
    // 단면을 가로지르는 중심선은 경계가 아님 — 단면이 둘로 쪼개져 선 영역을 못 쓰고, 구멍을 지운 뒤에도
    //   해칭의 구멍 자리가 메워지지 않았음 (2026-12-27, 사용자 보고)
    QPainterPath region = areaRegion(scene, hb, picks, false, true, false, QStringList(), true, ignoreLines);
    // 다른 선이 단면을 쪼갰으면(중심선 레이어 설정이 없거나 다른 레이어의 선) 아직 안 덮인 해칭 조각도 찾아 합침
    for (int round = 0; round < 6 && !region.isEmpty(); ++round) {
        const QList<QPointF> more = insidePicks(hatchPath.subtracted(region), 0.2);
        if (more.isEmpty())
            break;
        const QPainterPath add = areaRegion(scene, hb, more, false, true, false, QStringList(), true, ignoreLines);
        if (add.isEmpty() || insidePicks(add.subtracted(region), 0.2).isEmpty())
            break;                                      // 더 찾아지는 공간이 없음
        region = region.united(add);
    }
    if (region.isEmpty())
        return hatchWithHoles(scene, hatchPath);
    // 선 영역이 해칭과 같은 자리인지 (경계 사각이 거의 같아야 함 — 구멍을 빼도 바깥 경계는 그대로)
    const QRectF rb = region.boundingRect();
    const double tol = std::max(0.5, 0.01 * std::hypot(hb.width(), hb.height()));
    if (std::fabs(rb.left() - hb.left()) > tol || std::fabs(rb.right() - hb.right()) > tol ||
        std::fabs(rb.top() - hb.top()) > tol || std::fabs(rb.bottom() - hb.bottom()) > tol)
        return hatchWithHoles(scene, hatchPath);
    region.setFillRule(Qt::OddEvenFill);
    return region;
}

namespace {
// 합친 부품 A 의 정면 재료 모양 (A + 합친 판 B, 빼기 판 제외) — 결과 외형선 중 안쪽 단차선 가려내기용
// 저장된 모양(JSON 고리 목록) → 경로
QPainterPath regionPath(const QString &json)
{
    QPainterPath path;
    path.setFillRule(Qt::OddEvenFill);
    const QJsonArray polys = QJsonDocument::fromJson(json.toUtf8()).array();
    for (int i = 0; i < polys.size(); ++i) {
        const QJsonArray poly = polys.at(i).toArray();
        QPolygonF pg;
        for (int k = 0; k < poly.size(); ++k)
            pg << QPointF(poly.at(k).toArray().at(0).toDouble(), poly.at(k).toArray().at(1).toDouble());
        if (pg.size() >= 3) {
            path.addPolygon(pg);
            path.closeSubpath();
        }
    }
    return path;
}

// 합친 부품 A 의 정면 재료 모양 = A 의 저장 모양 ∪ 합치기(union)로 붙은 판들의 저장 모양 — 결과 외형선 중 안쪽 단차선 가려내기용
//   결과 외형선("boolout:")은 스케치선을 끈 부품에만 있고, 끌 때 각 판의 모양(Region)을 기록해 두므로
//   판을 다시 계산(resolve)하지 않고 기록만 읽는다 — resolve 를 부르면 판 고르기 때마다 공간 찾기가 겹겹이 돌아 매우 느려짐
QPainterPath boolGroupShape(MyGraphicsScene *scene, const QString &a)
{
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    if (!reg->hasSymbol(a))
        return QPainterPath();
    const QMap<QString, QVariant> ap = reg->symbolInfo(a).props;
    QPainterPath shape = regionPath(ap.value(QStringLiteral("Region")).toString());
    const QJsonArray entries = QJsonDocument::fromJson(ap.value(QStringLiteral("Bool")).toString().toUtf8()).array();
    for (int i = 0; i < entries.size(); ++i) {
        const QJsonObject e = entries.at(i).toObject();
        if (e.value(QStringLiteral("op")).toString() != QLatin1String("union"))
            continue;                                   // 빼기·겹침 판은 재료를 늘리지 않음
        const QString b = e.value(QStringLiteral("with")).toString();
        if (!reg->hasSymbol(b))
            continue;
        const QPainterPath bp = regionPath(reg->symbolInfo(b).props.value(QStringLiteral("Region")).toString());
        if (!bp.isEmpty())
            shape = shape.isEmpty() ? bp : shape.united(bp);
    }
    return shape;
}

// 선이 모양 안쪽에 있나 (선 가운데 점의 사방 eps 가 모두 재료 안) — 바깥 윤곽 위의 선은 false
//   가운데 점 = 직선은 두 끝 가운데, 호는 호 위 가운데 (경계 사각 가운데는 R 모서리 안쪽이라 쓰면 안 됨). 그 밖은 false
bool insideShape(const QPainterPath &shape, const CadItem *ci)
{
    const MyEntity *en = ci->getEntityData();
    if (!en || shape.isEmpty())
        return false;
    QPointF local;
    if (en->type() == EntityType::Line) {
        const MyLine *l = static_cast<const MyLine *>(en);
        local = QPointF((l->start.x + l->end.x) * 0.5, (l->start.y + l->end.y) * 0.5);
    } else if (en->type() == EntityType::Arc) {
        const MyArc *a = static_cast<const MyArc *>(en);
        const double t = qDegreesToRadians(a->startAngle + a->spanAngle * 0.5);
        local = QPointF(a->center.x + a->radius * std::cos(t), a->center.y + a->radius * std::sin(t));
    } else {
        return false;
    }
    const QPointF m = ci->sceneTransform().map(local);
    const double eps = 0.05;
    return shape.contains(m + QPointF(eps, 0.0)) && shape.contains(m - QPointF(eps, 0.0)) &&
           shape.contains(m + QPointF(0.0, eps)) && shape.contains(m - QPointF(0.0, eps));
}
} // namespace

namespace {
// 주석 도형인가 (글자·치수·지시선·기하공차·표면거칠기) — 부품 공간(판·단면 회전체)의 경계로 쓰지 않음
bool isAnnotationItem(CadItem *ci)
{
    if (dynamic_cast<TextItem *>(ci))
        return true;
    const MyEntity *en = ci->getEntityData();
    if (!en)
        return false;
    const EntityType t = en->type();
    return t == EntityType::Text || t == EntityType::Dimension || t == EntityType::Leader || t == EntityType::Gdt ||
           t == EntityType::SurfaceFinish;
}

// 등록 때 모양(Region)의 테두리 위에 아직 스케치 선이 남아 있는가 (2026-12-04)
//   영역 방식 회전체는 다시 찾지 못하면 저장 모양을 쓴다(스케치선을 끈 합친 부품 등).
//   그런데 선을 ERASE 로 모두 지운 경우에도 저장 모양으로 되살아나 부품 3D 보기에 계속 나왔음.
//   → 테두리 띠에 선이 하나라도 걸쳐 있으면 "남아 있음" (숨긴 선도 도면에 있으면 인정 — 스케치선 끄기)
//   해칭·주석·투상도/배치 선(MECH_VIEW_ID 태그)은 스케치가 아니므로 세지 않는다
bool sketchRemains(MyGraphicsScene *scene, const QPainterPath &region)
{
    if (!scene || region.isEmpty())
        return false;
    const QRectF rb = region.boundingRect();
    const double tol = std::max(0.05, 1e-3 * std::max(rb.width(), rb.height()));
    QPainterPathStroker st;
    st.setWidth(2.0 * tol);
    const QPainterPath band = st.createStroke(region);
    // 사각으로 후보만 고름 (숨긴 도형도 items() 결과에 들어옴)
    const QList<QGraphicsItem *> gi =
        scene->items(rb.adjusted(-tol, -tol, tol, tol), Qt::IntersectsItemBoundingRect);
    const int n = 24;                                   // 선 위 표본 수
    for (int i = 0; i < gi.size(); ++i) {
        CadItem *ci = dynamic_cast<CadItem *>(gi.at(i));
        if (!ci || dynamic_cast<HatchItem *>(ci) || isAnnotationItem(ci))
            continue;
        if (!ci->data(MECH_VIEW_ID).toString().isEmpty())
            continue;
        const QPainterPath ip = gi.at(i)->sceneTransform().map(ci->geometryPath());
        if (ip.isEmpty())
            continue;
        for (int k = 0; k <= n; ++k)
            if (band.contains(ip.pointAtPercent(double(k) / n)))
                return true;
    }
    return false;
}
} // namespace

QPainterPath RevolveProfile::areaRegion(MyGraphicsScene *scene, const QRectF &box, const QList<QPointF> &picks,
                                        bool includeViewLines, bool excludeHoleSections, bool excludeHoles,
                                        const QStringList &excludeViewIds, bool excludeCenterLines,
                                        const QList<QLineF> &ignoreLines)
{
    // 중심선 레이어 (비어 있으면 빼지 않음)
    const QString centerLayer = excludeCenterLines ? DrawingSettingsCommand::s_centerLineLayer : QString();
    QPainterPath out;
    if (!scene || box.isEmpty())
        return out;
    // 해치 명령과 같은 후보: 사각에 걸치는 도형 (해칭·투상도 선은 제외)
    QList<CadItem *> items;
    QHash<QString, QPainterPath> groupShapes;           // 합친 부품 A → 정면 재료 모양 (안쪽 단차선 가려내기)
    // 내부 점 방식은 점을 둘러싼 가장 작은 공간을 찾으므로 후보를 넓게 잡아도 안전하다
    //   → 선을 사각 밖으로 늘려도(고쳐도) 다시 찾을 수 있게 사각 크기만큼 사방으로 넓힌다
    const double grow = picks.isEmpty() ? 0.0 : std::max(box.width(), box.height());
    const QList<QGraphicsItem *> gi =
        scene->items(box.adjusted(-grow, -grow, grow, grow), Qt::IntersectsItemShape) +
        ExtrudeFeature::halfHiddenSketchIn(scene, box.adjusted(-grow, -grow, grow, grow));   // 반쪽 보기로 숨긴 스케치도 경계
    for (int i = 0; i < gi.size(); ++i) {
        CadItem *ci = dynamic_cast<CadItem *>(gi.at(i));
        if (!ci || dynamic_cast<HatchItem *>(ci) || (!ci->isVisible() && !isHalfHiddenSketch(ci)))
            continue;
        const QString vid = ci->data(MECH_VIEW_ID).toString();
        if (!vid.isEmpty() && (!includeViewLines || excludeViewIds.contains(vid)))
            continue;
        if (ci->data(MECH_HALF_COPY).toBool())
            continue;                                   // 반쪽 보기의 잘린 사본 — 숨긴 원래 선이 경계
        // 부품 배치 선("place:<UUID>")은 하우징 안에 그려지므로 언제나 빼야 하우징 공간이 쪼개지지 않음 (PartPlacement)
        if (vid.startsWith(QLatin1String("place:")))
            continue;
        // 합친 부품 결과 외형선("boolout:<A>") 중 모양 안쪽의 단차선(정면도에서 몸체 아래로 지나는 바닥판 윗선 등)은
        //   경계가 아님 — 그 위에 그린 빈 공간 사각이 단차선에서 쪼개져 윗부분만 판이 되던 문제 (사용자 보고 2026-11-29)
        //   바깥 윤곽 선은 그대로 경계 (부품 모서리에 붙여 그린 스케치를 닫아 줌)
        if (vid.startsWith(QLatin1String("boolout:"))) {
            const QString a = vid.mid(8);
            if (!groupShapes.contains(a))
                groupShapes.insert(a, boolGroupShape(scene, a));
            if (insideShape(groupShapes.value(a), ci))
                continue;
        }
        if (excludeHoleSections && !ci->data(HOLE_SECTION_GROUP_ID).toString().isEmpty())
            continue;
        // 구멍 객체와 그 중심선(같은 HOLE_DATA_GROUP_ID 의 독립 선) — 판을 가로질러 공간을 쪼개지 않게
        if (excludeHoles && (dynamic_cast<HoleItem *>(ci) || !ci->data(HOLE_DATA_GROUP_ID).toString().isEmpty()))
            continue;
        // 중심선 레이어의 선 — 공간을 가로질러 쪼개지 않게 (도면틀 설정에서 정한 레이어)
        if (!centerLayer.isEmpty() && ci->layerName() == centerLayer)
            continue;
        if (liesOnLines(ci, ignoreLines))
            continue;
        // 글자·치수·지시선·기하공차·표면거칠기 같은 주석은 부품 모양이 아님 (사용자 보고 2026-12-04:
        //   판 안에 써 넣은 글자 "A"·"B" 의 글꼴 윤곽이 판의 섬(구멍 고리)으로 잡혀, 측면도에 글자 꼭짓점마다 숨은선이 생겼음)
        if (isAnnotationItem(ci))
            continue;
        items.append(ci);
    }
    if (items.isEmpty())
        return out;
    if (picks.isEmpty())
        return AdvancedBoundaryFinder::findBoundaryPathInRect(items, box);   // 복합모양
    for (int i = 0; i < picks.size(); ++i) {
        QPainterPath p = AdvancedBoundaryFinder::findBoundaryPath(items, picks.at(i));
        if (p.isEmpty())
            continue;
        p.setFillRule(Qt::OddEvenFill);
        out = out.isEmpty() ? p : out.united(p);
    }
    return out;
}

// ── PartPathsCache ──
namespace {
// 캐시에 담는 한 부품의 결과
struct PartPathsEntry {
    bool ok = false;
    QList<QPainterPath> paths;
    QPointF ref;
};
int s_cacheDepth = 0;                           // 겹쳐 만든 PartPathsCache 수
MyGraphicsScene *s_cacheScene = nullptr;        // 캐시가 켜진 도면
QHash<QString, PartPathsEntry> s_cacheEntries;  // 부품 UUID → 결과
} // namespace

PartPathsCache::PartPathsCache(MyGraphicsScene *scene)
{
    // 다른 도면의 캐시가 켜져 있으면 손대지 않음 (그 도면 결과가 섞이지 않게)
    if (!scene || (s_cacheDepth > 0 && s_cacheScene != scene))
        return;
    if (s_cacheDepth == 0) {
        s_cacheScene = scene;
        s_cacheEntries.clear();
    }
    ++s_cacheDepth;
    m_active = true;
}

PartPathsCache::~PartPathsCache()
{
    if (!m_active)
        return;
    if (--s_cacheDepth == 0) {
        s_cacheScene = nullptr;
        s_cacheEntries.clear();
    }
}

bool PartPathsCache::lookup(MyGraphicsScene *scene, const QString &uuid, bool &ok, QList<QPainterPath> &paths,
                            QPointF &ref)
{
    if (s_cacheDepth == 0 || scene != s_cacheScene)
        return false;
    QHash<QString, PartPathsEntry>::const_iterator it = s_cacheEntries.constFind(uuid);
    if (it == s_cacheEntries.constEnd())
        return false;
    ok = it.value().ok;
    paths = it.value().paths;
    ref = it.value().ref;
    return true;
}

void PartPathsCache::store(MyGraphicsScene *scene, const QString &uuid, bool ok, const QList<QPainterPath> &paths,
                           const QPointF &ref)
{
    if (s_cacheDepth == 0 || scene != s_cacheScene)
        return;
    PartPathsEntry e;
    e.ok = ok;
    e.paths = paths;
    e.ref = ref;
    s_cacheEntries.insert(uuid, e);
}

QString RevolveProfile::extraRegionJson(const QPainterPath &pathFromRef)
{
    return regionJson(pathFromRef);
}

namespace {
// 단면 경계의 작은 토막(1mm 이하)이 e 위에 겹쳐 놓여 있나 — 양 끝이 e 에 닿고 방향도 같아야 함
//   (가로질러 지나는 선은 한 점에서만 만나므로 아님)
bool liesOnBoundary(const MyEntity *e, const QPainterPath &region)
{
    const double tol = 0.05;
    const QList<QPolygonF> polys = region.toSubpathPolygons();
    for (int i = 0; i < polys.size(); ++i) {
        const QPolygonF &pg = polys.at(i);
        for (int k = 0; k < pg.size(); ++k) {
            const QPointF s = pg.at(k), t = pg.at((k + 1) % pg.size());
            const double len = QLineF(s, t).length();
            if (len < 1e-3)
                continue;
            const int n = std::min(2000, std::max(1, static_cast<int>(std::ceil(len))));
            QPointF prev = s;
            QPointF prevOn = e->getNearestPoint(MyVector(s)).toPointF();
            for (int j = 1; j <= n; ++j) {
                const QPointF cur = s + (t - s) * (static_cast<double>(j) / n);
                const QPointF curOn = e->getNearestPoint(MyVector(cur)).toPointF();
                if (QLineF(prev, prevOn).length() < tol && QLineF(cur, curOn).length() < tol &&
                    QLineF(prevOn, curOn).length() > 0.9 * QLineF(prev, cur).length())
                    return true;
                prev = cur;
                prevOn = curOn;
            }
        }
    }
    return false;
}
} // namespace

QStringList RevolveProfile::partsOutlinedBy(MyGraphicsScene *scene, CadItem *item)
{
    QStringList out;
    const MyEntity *e = item ? item->getEntityData() : nullptr;
    if (!scene || !e)
        return out;
    const QRectF ib = item->sceneBoundingRect().adjusted(-0.5, -0.5, 0.5, 0.5);
    const QMap<QString, SymbolInfo> all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechRevolve") ||
            it.value().props.value(QStringLiteral("Source")).toString() == QLatin1String("area"))
            continue;
        QList<QPainterPath> paths;
        QPointF ref;
        // 단면 다시 찾기는 느리므로 해칭이 선에서 멀면 먼저 건너뜀 (기어 잇부분은 해칭이 없어 그대로 계산)
        if (it.value().props.value(QStringLiteral("ExtraRegion")).toString().isEmpty()) {
            bool near = false;
            if (taggedHatches(scene, it.key(), paths, ref))
                for (int i = 0; i < paths.size() && !near; ++i)
                    near = paths.at(i).boundingRect().adjusted(-1.0, -1.0, 1.0, 1.0).intersects(ib);
            if (!near)
                continue;
        }
        if (!partPaths(scene, it.key(), paths, ref))
            continue;
        for (int i = 0; i < paths.size(); ++i) {
            // 가로·세로선은 두께가 0 인 사각이라 위에서 넓힌 사각으로 겹침을 봄
            if (!paths.at(i).boundingRect().adjusted(-0.5, -0.5, 0.5, 0.5).intersects(ib) ||
                !liesOnBoundary(e, paths.at(i)))
                continue;
            out << it.key();
            break;
        }
    }
    return out;
}

CadItem *RevolveProfile::originalOfMirror(MyGraphicsScene *scene, CadItem *item, const QPointF &pos,
                                          QPointF &originalPos)
{
    const MyEntity *e = item ? item->getEntityData() : nullptr;
    const QString viewId = item ? item->data(MECH_VIEW_ID).toString() : QString();
    if (!scene || !e || viewId.isEmpty())
        return nullptr;
    // 이 선을 그린 정면 투상도(kind 3)의 부품
    QString uuid;
    SymbolInfo info;
    const QMap<QString, SymbolInfo> all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd() && uuid.isEmpty(); ++it) {
        if (it.value().type != QLatin1String("MechRevolve") || !it.value().props.value(QStringLiteral("Mirror")).toBool() ||
            it.value().props.value(QStringLiteral("Source")).toString() == QLatin1String("area"))
            continue;
        const QJsonArray views =
            QJsonDocument::fromJson(it.value().props.value(QStringLiteral("Views")).toString().toUtf8()).array();
        for (int i = 0; i < views.size(); ++i) {
            const QJsonObject v = views.at(i).toObject();
            if (v.value(QStringLiteral("id")).toString() == viewId && v.value(QStringLiteral("kind")).toInt() == 3) {
                uuid = it.key();
                info = it.value();
                break;
            }
        }
    }
    QList<QPainterPath> paths;
    QPointF ref;
    if (uuid.isEmpty() || !partPaths(scene, uuid, paths, ref))
        return nullptr;
    // 회전축에 대한 거울 (부품을 옮긴 만큼 축도 옮김)
    const QPointF a0(info.props.value(QStringLiteral("ox")).toDouble() + ref.x() - info.props.value(QStringLiteral("refX")).toDouble(),
                     info.props.value(QStringLiteral("oy")).toDouble() + ref.y() - info.props.value(QStringLiteral("refY")).toDouble());
    const double ang = qDegreesToRadians(info.props.value(QStringLiteral("angleDeg")).toDouble());
    const QPointF u(std::cos(ang), std::sin(ang)), n(-std::sin(ang), std::cos(ang));
    bool hasUp = false, hasLo = false, same = true;
    sideInfo(paths, a0, a0 + u * 100.0, hasUp, hasLo, same);
    if (hasUp == hasLo)
        return nullptr;                                 // 양쪽 다 원본
    QTransform mirror;
    {
        const double k = 2.0 * QPointF::dotProduct(a0, n);
        mirror = QTransform(1.0 - 2.0 * n.x() * n.x(), -2.0 * n.x() * n.y(), -2.0 * n.x() * n.y(),
                            1.0 - 2.0 * n.y() * n.y(), k * n.x(), k * n.y());
    }
    // 거울 쪽 외형선인지 (위·아래 꼭짓점을 잇는 세로선 등은 아님)
    bool onMirror = false;
    for (int i = 0; i < paths.size() && !onMirror; ++i)
        onMirror = liesOnBoundary(e, mirror.map(paths.at(i)));
    if (!onMirror)
        return nullptr;
    // 고른 점을 선 위로 내리고(끝점이면 옆 선과 헷갈리지 않게 가운데로 조금 당김) 뒤집어 그 자리의 원본 외형선을 찾음
    const QPointF on = e->getNearestPoint(MyVector(pos)).toPointF();
    const QPointF mid = e->getNearestPoint(MyVector(item->sceneBoundingRect().center())).toPointF();
    const QPointF q = mirror.map(on + (mid - on) * 0.02);
    CadItem *best = nullptr;
    double bestD = 0.1;
    const QList<QGraphicsItem *> near = scene->items(QRectF(q.x() - 0.5, q.y() - 0.5, 1.0, 1.0), Qt::IntersectsItemBoundingRect);
    for (int i = 0; i < near.size(); ++i) {
        CadItem *c = dynamic_cast<CadItem *>(near.at(i));
        if (!c || !c->isVisible() || !c->getEntityData() || dynamic_cast<HatchItem *>(c) ||
            !c->data(MECH_VIEW_ID).toString().isEmpty())
            continue;
        const double d = QLineF(q, c->getEntityData()->getNearestPoint(MyVector(q)).toPointF()).length();
        if (d < bestD && partsOutlinedBy(scene, c).contains(uuid)) {
            bestD = d;
            best = c;
        }
    }
    if (best)
        originalPos = mirror.map(pos);
    return best;
}

bool RevolveProfile::partPaths(MyGraphicsScene *scene, const QString &uuid, QList<QPainterPath> &paths, QPointF &ref)
{
    // 작업 중 캐시에 있으면 그대로 (실패 결과도 기억)
    bool cachedOk = false;
    if (PartPathsCache::lookup(scene, uuid, cachedOk, paths, ref))
        return cachedOk;
    const bool ok = computePartPaths(scene, uuid, paths, ref);
    PartPathsCache::store(scene, uuid, ok, paths, ref);
    return ok;
}

// 실제 계산 (partPaths 의 캐시 없는 본체)
bool RevolveProfile::computePartPaths(MyGraphicsScene *scene, const QString &uuid, QList<QPainterPath> &paths,
                                      QPointF &ref)
{
    paths.clear();
    if (!scene || !scene->symbolRegistry()->hasSymbol(uuid))
        return false;
    const SymbolInfo info = scene->symbolRegistry()->symbolInfo(uuid);
    if (info.props.value(QStringLiteral("Source")).toString() != QLatin1String("area")) {
        // 해치 방식: 해칭은 위치(기준점)만, 단면은 해칭이 덮는 선 영역 → 해칭에서 구멍 자리를 빼도 3D 단면은 그대로
        if (!taggedHatches(scene, uuid, paths, ref))
            return false;
        for (int i = 0; i < paths.size(); ++i)
            paths[i] = hatchLineRegion(scene, paths.at(i), pulleyPitchLines(scene, uuid, ref));
        // 해칭 없이 더하는 단면 (기어 잇부분 등) — 해칭 기준점을 따라 옮긴다
        const QString extra = info.props.value(QStringLiteral("ExtraRegion")).toString();
        if (!extra.isEmpty()) {
            QPainterPath ep = regionFromJson(extra);
            ep.translate(ref);
            if (!ep.isEmpty())
                paths << ep;
        }
        return true;
    }

    const QMap<QString, QVariant> &pr = info.props;
    const QJsonArray b = QJsonDocument::fromJson(pr.value(QStringLiteral("Box")).toString().toUtf8()).array();
    const QRectF box(b.at(0).toDouble(), b.at(1).toDouble(), b.at(2).toDouble(), b.at(3).toDouble());
    QList<QPointF> picks;
    const QJsonArray pj = QJsonDocument::fromJson(pr.value(QStringLiteral("Picks")).toString().toUtf8()).array();
    for (int i = 0; i < pj.size(); ++i)
        picks << QPointF(pj.at(i).toArray().at(0).toDouble(), pj.at(i).toArray().at(1).toDouble());
    // 구멍 단면 선(측면도 구멍 연동·구멍 단면 도구)은 경계가 아님 — 구멍은 커터로 따로 판다.
    //   경계로 잡히면 단면에 홈이 생기고, 회전하면 끝면이 고리 모양으로 뚫린다 (해치 방식 hatchLineRegion 과 같은 규칙)
    QPainterPath region = areaRegion(scene, box, picks, false, true);
    if (region.isEmpty()) {
        region = regionFromJson(pr.value(QStringLiteral("Region")).toString());   // 못 찾으면 등록 때 모양
        // 단, 그 테두리의 스케치 선을 모두 지웠으면 부품이 없어진 것 (저장 모양으로 되살리지 않음, 2026-12-04)
        if (!sketchRemains(scene, region))
            return false;
    }
    if (region.isEmpty())
        return false;
    paths << region;
    ref = QPointF(pr.value(QStringLiteral("refX")).toDouble(), pr.value(QStringLiteral("refY")).toDouble());
    return true;
}

bool RevolveProfile::isDeadAreaRevolve(MyGraphicsScene *scene, const QString &uuid)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(uuid))
        return false;
    const SymbolInfo info = scene->symbolRegistry()->symbolInfo(uuid);
    if (info.type != QLatin1String("MechRevolve") ||
        info.props.value(QStringLiteral("Source")).toString() != QLatin1String("area"))
        return false;
    QList<QPainterPath> paths;
    QPointF ref;
    return !computePartPaths(scene, uuid, paths, ref);  // 다시 찾지도 못하고 테두리 선도 없음
}

QString RevolveProfile::areaPartOfItem(MyGraphicsScene *scene, const QGraphicsItem *item)
{
    const CadItem *ci = dynamic_cast<const CadItem *>(item);
    if (!scene || !ci || dynamic_cast<const HatchItem *>(ci))
        return QString();
    const QPainterPath ip = item->sceneTransform().map(ci->geometryPath());
    const QRectF ib = ip.boundingRect();
    if (ip.isEmpty())
        return QString();
    // 선 위 고른 점들 (경계 위에 있는지 볼 표본)
    const int n = 24;
    QList<QPointF> samples;
    for (int k = 0; k <= n; ++k)
        samples << ip.pointAtPercent(double(k) / n);
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QMap<QString, QVariant> &pr = it.value().props;
        if (it.value().type != QLatin1String("MechRevolve") || pr.value(QStringLiteral("Source")).toString() != QLatin1String("area"))
            continue;
        // 먼저 가볍게: 기록된 사각(경계 후보를 고른 사각)을 그 크기만큼 넓힌 범위 안의 선만 (다시 찾기는 무거움)
        const QJsonArray b = QJsonDocument::fromJson(pr.value(QStringLiteral("Box")).toString().toUtf8()).array();
        QRectF box(b.at(0).toDouble(), b.at(1).toDouble(), b.at(2).toDouble(), b.at(3).toDouble());
        const double grow = std::max(box.width(), box.height());
        if (!box.adjusted(-grow, -grow, grow, grow).intersects(ib.adjusted(-1e-6, -1e-6, 1e-6, 1e-6)))
            continue;
        QList<QPainterPath> paths;
        QPointF ref;
        if (!partPaths(scene, it.key(), paths, ref) || paths.isEmpty())
            continue;
        const QPainterPath region = paths.first();
        const QRectF rb = region.boundingRect();
        const double tol = std::max(0.05, 1e-3 * std::max(rb.width(), rb.height()));
        // 경계 띠 = 단면 공간 테두리 + 축 반대쪽 미러 테두리 (미러 단면을 그린 경우 반대쪽 선도)
        QPainterPathStroker st;
        st.setWidth(2.0 * tol);
        QPainterPath band = st.createStroke(region);
        {
            const QPointF a0(pr.value(QStringLiteral("ox")).toDouble(), pr.value(QStringLiteral("oy")).toDouble());
            const double ang = pr.value(QStringLiteral("angleDeg")).toDouble();
            QTransform t;                               // 축(a0, ang) 에 대한 대칭
            t.translate(a0.x(), a0.y());
            t.rotate(ang);
            t.scale(1.0, -1.0);
            t.rotate(-ang);
            t.translate(-a0.x(), -a0.y());
            band = band.united(st.createStroke(t.map(region)));
        }
        int on = 0;
        for (int k = 0; k < samples.size(); ++k)
            if (band.contains(samples.at(k)))
                ++on;
        if (on >= int(0.75 * samples.size()))           // 중심선처럼 양 끝이 조금 나간 선도 인정
            return it.key();
    }
    return QString();
}

QString RevolveProfile::registerRevolveArea(MyGraphicsScene *scene, QUndoStack *undo, const QRectF &box,
                                            const QList<QPointF> &picks, const QPainterPath &region,
                                            const QPointF &a0in, const QPointF &a1in, const QString &namePrefix,
                                            const QMap<QString, QString> &fits, int side,
                                            const QString &existingUuid, QString *error)
{
    QPointF a0 = a0in, a1 = a1in;
    normalizeAxis(a0, a1);
    if (!scene || region.isEmpty()) {
        if (error)
            *error = QStringLiteral("닫힌 공간을 찾지 못했습니다.");
        return QString();
    }
    if (sectionLoops(QList<QPainterPath>{region}, a0, a1, side).isEmpty()) {
        if (error)
            *error = QStringLiteral("고른 공간에서 회전 단면을 만들 수 없습니다. 회전축(중심선)이 공간 옆을 지나는지 확인하세요.");
        return QString();
    }
    const double angleDeg = std::atan2(a1.y() - a0.y(), a1.x() - a0.x()) * 180.0 / M_PI;
    const QPointF ref = region.boundingRect().topLeft();   // 이동(MOVE)하면 ExtrudeFeature::followMove 가 축·공간과 함께 옮김

    QMap<QString, QVariant> props;
    props[QStringLiteral("Name")] = namePrefix;
    props[QStringLiteral("Fits")] = fitsToJson(fits);
    props[QStringLiteral("Side")] = side;
    props[QStringLiteral("Source")] = QStringLiteral("area");
    props[QStringLiteral("Box")] = QString::fromUtf8(
        QJsonDocument(QJsonArray{box.x(), box.y(), box.width(), box.height()}).toJson(QJsonDocument::Compact));
    props[QStringLiteral("Picks")] = QString::fromUtf8(QJsonDocument(pointsJson(picks)).toJson(QJsonDocument::Compact));
    props[QStringLiteral("Region")] = regionJson(region);

    SceneSymbolRegistry *reg = scene->symbolRegistry();
    if (!existingUuid.isEmpty() && reg->hasSymbol(existingUuid)) {
        const SymbolInfo oldInfo = reg->symbolInfo(existingUuid);
        SymbolInfo info = oldInfo;
        for (QMap<QString, QVariant>::const_iterator it = props.constBegin(); it != props.constEnd(); ++it)
            info.props[it.key()] = it.value();
        info.props[QStringLiteral("ox")] = a0.x();
        info.props[QStringLiteral("oy")] = a0.y();
        info.props[QStringLiteral("angleDeg")] = angleDeg;
        info.props[QStringLiteral("refX")] = ref.x();
        info.props[QStringLiteral("refY")] = ref.y();
        if (namePrefix != oldInfo.props.value(QStringLiteral("Name")).toString())
            info.name = namePrefix + QStringLiteral("-1");
        if (undo)
            undo->push(new UpdateRegistryCommand(reg, existingUuid, oldInfo, info));
        else
            reg->registerSymbol(existingUuid, info);
        // 해칭 방식이었다면 옛 해칭 태그를 뗀다
        ItemDataCommand *tags = new ItemDataCommand();
        const QList<QGraphicsItem *> items = scene->items();
        for (int i = 0; i < items.size(); ++i)
            if (items.at(i)->data(MECH_DATA_PART_ID).toString() == existingUuid)
                tags->add(items.at(i), MECH_DATA_PART_ID, QVariant());
        ItemDataCommand::apply(tags, undo);
        return existingUuid;
    }
    const QString uuid = MechPartTag::registerPart(scene, undo, nullptr, QStringLiteral("MechRevolve"), namePrefix,
                                                   props, a0, angleDeg, &ref);
    if (uuid.isEmpty() && error)
        *error = QStringLiteral("부품 등록에 실패했습니다.");
    return uuid;
}
