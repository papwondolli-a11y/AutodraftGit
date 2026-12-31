#include "partsymmetry.h"
#include "booltool.h"
#include "extrudefeature.h"
#include "iappcontext.h"
#include "mygraphicsscene.h"
#include "partplacement.h"
#include "plateview.h"
#include "scenesymbolregistry.h"

#include <QCoreApplication>
#include <QLineF>
#include <QPainterPath>
#include <QPolygonF>
#include <QTransform>
#include <QUndoStack>
#include <cmath>

namespace {
// 대칭면 기록 이름 (판 A 의 props)
QString propKey(PartSymmetry::Axis axis)
{
    switch (axis) {
    case PartSymmetry::AxisX:
        return QStringLiteral("SymX");
    case PartSymmetry::AxisY:
        return QStringLiteral("SymY");
    default:
        return QStringLiteral("SymZ");
    }
}

// 판 UUID → 묶음 A (B 판이면 BoolInto 를 따라감)
QString groupOf(MyGraphicsScene *scene, const QString &plate)
{
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    if (!reg->hasSymbol(plate))
        return QString();
    const QString into = reg->symbolInfo(plate).props.value(QStringLiteral("BoolInto")).toString();
    if (!into.isEmpty() && reg->hasSymbol(into))
        return into;
    return plate;
}

// 다각형 넓이 (부호 없음)
double polyArea(const QPolygonF &poly)
{
    double s = 0.0;
    for (int i = 0; i < poly.size(); ++i) {
        const QPointF &p = poly.at(i), &q = poly.at((i + 1) % poly.size());
        s += p.x() * q.y() - q.x() * p.y();
    }
    return std::fabs(0.5 * s);
}

// 경로 넓이 — 조각 고리마다 다른 고리 몇 개 안에 들었는가(짝수 = 재료, 홀수 = 구멍)로 더하고 뺌
//   (불 연산 결과 경로는 구멍 고리 방향이 정해져 있지 않아 부호 있는 넓이를 그냥 더하면 틀림)
double pathArea(const QPainterPath &path)
{
    const QList<QPolygonF> polys = path.toSubpathPolygons();
    double area = 0.0;
    for (int i = 0; i < polys.size(); ++i) {
        const QPolygonF &pi = polys.at(i);
        if (pi.size() < 3)
            continue;
        // 고리 안쪽을 대표하는 점: 첫 변의 가운데 (다른 고리의 꼭짓점과 겹칠 일이 적음)
        const QPointF probe = 0.5 * (pi.at(0) + pi.at(1));
        int depth = 0;
        for (int j = 0; j < polys.size(); ++j) {
            if (j != i && polys.at(j).size() >= 3 && polys.at(j).containsPoint(probe, Qt::OddEvenFill))
                ++depth;
        }
        area += (depth % 2 == 0 ? 1.0 : -1.0) * polyArea(pi);
    }
    return std::fabs(area);
}

// 경로 P 를 거울 m 으로 뒤집어 겹쳤을 때 어긋나는 넓이가 허용 안인가. diff = 어긋난 넓이
bool mirrorMatches(const QPainterPath &p, const QTransform &m, double &diff, double &total)
{
    const QPainterPath mp = m.map(p);
    total = pathArea(p);
    diff = pathArea(p.subtracted(mp));                  // 거울은 넓이를 지키므로 P−M 과 M−P 의 넓이는 같음
    const double tol = 0.5 + 1e-3 * total;              // 곡선을 꺾은선으로 바꾼 오차·반올림 몫
    return diff <= tol;
}
} // namespace

QString PartSymmetry::axisName(Axis axis)
{
    switch (axis) {
    case AxisX:
        return QCoreApplication::translate("PartSymmetry", "좌우");
    case AxisY:
        return QCoreApplication::translate("PartSymmetry", "상하");
    default:
        return QCoreApplication::translate("PartSymmetry", "앞뒤");
    }
}

PartSymmetry::Planes PartSymmetry::planesOf(MyGraphicsScene *scene, const QString &plate)
{
    Planes pl;
    if (!scene)
        return pl;
    const QString a = groupOf(scene, plate);
    if (a.isEmpty())
        return pl;
    const QMap<QString, QVariant> &p = scene->symbolRegistry()->symbolInfo(a).props;
    const bool hx = p.contains(QStringLiteral("SymX")), hy = p.contains(QStringLiteral("SymY"));
    if (hx || hy) {
        // X·Y 는 판 기준점(a0)에서 잰 값 — 판을 옮기면 대칭면도 따라감
        ExtrudeInfo ei;
        QPointF a0, ref;
        if (PlateView::frame(scene, a, ei, a0, ref)) {
            if (hx) {
                pl.x = true;
                pl.xc = a0.x() + p.value(QStringLiteral("SymX")).toDouble();
            }
            if (hy) {
                pl.y = true;
                pl.yc = a0.y() + p.value(QStringLiteral("SymY")).toDouble();
            }
        }
    }
    if (p.contains(QStringLiteral("SymZ"))) {
        pl.z = true;
        pl.zc = p.value(QStringLiteral("SymZ")).toDouble();
    }
    return pl;
}

bool PartSymmetry::detect(MyGraphicsScene *scene, const QString &plate, Axis axis, double &center, QString *why)
{
    if (!scene)
        return false;
    const QString a = groupOf(scene, plate);
    if (a.isEmpty())
        return false;
    PartPlacement::CacheScope cache(scene);             // 판 모양 읽기를 한 번만
    QRectF box;
    if (!BoolMenu::frontBox(scene, a, box)) {
        if (why)
            *why = QCoreApplication::translate("PartSymmetry", "부품의 정면 범위를 찾지 못했습니다.");
        return false;
    }
    if (axis == AxisX || axis == AxisY) {
        // 정면 대칭면: 깊이 세 곳(앞·가운데·뒤 쪽)에서 자른 재료를 거울로 뒤집어 겹쳐 봄
        center = axis == AxisX ? box.center().x() : box.center().y();
        QTransform m;
        if (axis == AxisX)
            m = QTransform(-1, 0, 0, 1, 2.0 * center, 0);
        else
            m = QTransform(1, 0, 0, -1, 0, 2.0 * center);
        double zLo = 0.0, zHi = 0.0, zMid = 0.0;
        QPainterPath probe;
        if (!BoolMenu::frontSectionDepth(scene, a, zMid) || !BoolMenu::cutRegion(scene, a, zMid, probe, &zLo, &zHi)) {
            if (why)
                *why = QCoreApplication::translate("PartSymmetry", "부품의 정면 재료를 읽지 못했습니다.");
            return false;
        }
        const double zs[3] = {zLo + 0.2 * (zHi - zLo), zMid, zLo + 0.8 * (zHi - zLo)};
        for (int k = 0; k < 3; ++k) {
            QPainterPath region;
            if (!BoolMenu::cutRegion(scene, a, zs[k], region))
                continue;
            double diff = 0.0, total = 0.0;
            if (!mirrorMatches(region, m, diff, total)) {
                if (why)
                    *why = QCoreApplication::translate("PartSymmetry",
                                                       "%1 대칭이 아닙니다 — 정면 모양을 뒤집어 겹치면 %2 mm² 가 어긋납니다 "
                                                       "(깊이 %3).")
                               .arg(axisName(axis))
                               .arg(QString::number(diff, 'f', 1))
                               .arg(QString::number(zs[k], 'f', 1));
                return false;
            }
        }
        return true;
    }
    // 앞뒤(Z): 높이 세 곳에서 자른 평면 모양 (X, Z) 을 깊이 가운데로 뒤집어 겹쳐 봄
    double zMid = 0.0;
    if (!BoolMenu::frontSectionDepth(scene, a, zMid)) {
        if (why)
            *why = QCoreApplication::translate("PartSymmetry", "부품의 깊이 범위를 찾지 못했습니다.");
        return false;
    }
    center = zMid;
    const QTransform m(1, 0, 0, -1, 0, 2.0 * center);
    double yLo = box.top(), yHi = box.bottom();
    const double ys[3] = {yLo + 0.2 * (yHi - yLo), 0.5 * (yLo + yHi), yLo + 0.8 * (yHi - yLo)};
    for (int k = 0; k < 3; ++k) {
        QPainterPath region;
        if (!BoolMenu::planCutRegion(scene, a, ys[k], region))
            continue;
        double diff = 0.0, total = 0.0;
        if (!mirrorMatches(region, m, diff, total)) {
            if (why)
                *why = QCoreApplication::translate("PartSymmetry",
                                                   "앞뒤 대칭이 아닙니다 — 평면 모양을 뒤집어 겹치면 %1 mm² 가 어긋납니다.")
                           .arg(QString::number(diff, 'f', 1));
            return false;
        }
    }
    return true;
}

bool PartSymmetry::set(IAppContext *ctx, MyGraphicsScene *scene, const QString &plate, Axis axis, bool on, QString *why)
{
    if (!scene)
        return false;
    const QString a = groupOf(scene, plate);
    if (a.isEmpty())
        return false;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const SymbolInfo oldInfo = reg->symbolInfo(a);
    SymbolInfo newInfo = oldInfo;
    const QString key = propKey(axis);
    if (on) {
        double center = 0.0;
        if (!detect(scene, a, axis, center, why))
            return false;
        if (axis == AxisZ) {
            newInfo.props[key] = center;
        } else {
            ExtrudeInfo ei;
            QPointF a0, ref;
            if (!PlateView::frame(scene, a, ei, a0, ref)) {
                if (why)
                    *why = QCoreApplication::translate("PartSymmetry", "판 기준점을 찾지 못했습니다.");
                return false;
            }
            newInfo.props[key] = axis == AxisX ? center - a0.x() : center - a0.y();   // 판 기준점에서 잰 값
        }
    } else {
        if (!newInfo.props.contains(key))
            return true;
        newInfo.props.remove(key);
    }
    QUndoStack *undo = ctx ? ctx->undoStack() : nullptr;
    if (undo)
        undo->push(new UpdateRegistryCommand(reg, a, oldInfo, newInfo));
    else
        reg->registerSymbol(a, newInfo);
    return true;
}

QList<PartSymmetry::Mirror> PartSymmetry::frontMirrors(const Planes &pl, const QPointF &pt)
{
    QList<Mirror> out;
    QList<Mirror> cand;
    if (pl.x) {
        Mirror m;
        m.pt = QPointF(2.0 * pl.xc - pt.x(), pt.y());
        m.sx = -1;
        cand << m;
    }
    if (pl.y) {
        Mirror m;
        m.pt = QPointF(pt.x(), 2.0 * pl.yc - pt.y());
        m.sy = -1;
        cand << m;
    }
    if (pl.x && pl.y) {
        Mirror m;
        m.pt = QPointF(2.0 * pl.xc - pt.x(), 2.0 * pl.yc - pt.y());
        m.sx = -1;
        m.sy = -1;
        cand << m;
    }
    for (int i = 0; i < cand.size(); ++i) {
        // 대칭면 위의 꼭짓점은 거울 자리가 자기 자신 — 하나만
        if (QLineF(cand.at(i).pt, pt).length() < 0.05)
            continue;
        bool dup = false;
        for (int j = 0; j < out.size(); ++j)
            dup = dup || QLineF(out.at(j).pt, cand.at(i).pt).length() < 0.05;
        if (!dup)
            out << cand.at(i);
    }
    return out;
}

QStringList PartSymmetry::partners(MyGraphicsScene *scene, const QString &recordUuid)
{
    QStringList out;
    if (!scene)
        return out;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    if (!reg->hasSymbol(recordUuid))
        return out;
    const QString group = reg->symbolInfo(recordUuid).props.value(QStringLiteral("SymGroup")).toString();
    if (group.isEmpty())
        return out;
    const QMap<QString, SymbolInfo> &all = reg->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.key() != recordUuid && it.value().props.value(QStringLiteral("SymGroup")).toString() == group)
            out << it.key();
    }
    return out;
}

QList<PartSymmetry::ViewMirror> PartSymmetry::viewMirrors(const Planes &pl, const QPointF &a0, const QPointF &n,
                                                          const QPointF &u)
{
    QList<ViewMirror> out;
    // 켜진 면의 모든 조합 (X, Y, Z 각각 켜고/끄기 — 모두 끈 것 제외)
    for (int mask = 1; mask < 8; ++mask) {
        const bool fx = (mask & 1) != 0, fy = (mask & 2) != 0, fz = (mask & 4) != 0;
        if ((fx && !pl.x) || (fy && !pl.y) || (fz && !pl.z))
            continue;
        // 정면 도면의 거울 M: 선형 부분 L = diag(sx, sy), M(a0) − a0 = 옮긴 양
        const double sx = fx ? -1.0 : 1.0, sy = fy ? -1.0 : 1.0;
        const QPointF ln(sx * n.x(), sy * n.y()), lu(sx * u.x(), sy * u.y());
        const double cn = ln.x() * n.x() + ln.y() * n.y(), cu = lu.x() * u.x() + lu.y() * u.y();
        // 거울이 n·u 를 ±그대로 두어야 같은 뷰에 보이는 모서리
        if (std::fabs(std::fabs(cn) - 1.0) > 1e-6 || std::fabs(std::fabs(cu) - 1.0) > 1e-6)
            continue;
        const QPointF ma0(fx ? 2.0 * pl.xc - a0.x() : a0.x(), fy ? 2.0 * pl.yc - a0.y() : a0.y());
        const QPointF d = ma0 - a0;
        ViewMirror m;
        m.eu = cu > 0 ? 1 : -1;
        m.en = cn > 0 ? 1 : -1;
        m.ku = d.x() * u.x() + d.y() * u.y();
        m.kn = d.x() * n.x() + d.y() * n.y();
        m.zflip = fz;
        m.zc = pl.zc;
        out << m;
    }
    return out;
}

void PartSymmetry::mirrorView(const ViewMirror &m, double s, double z, double w0, double w1, int ds, int dz, double &s2,
                              double &z2, double &w02, double &w12, int &ds2, int &dz2)
{
    s2 = m.ku + m.eu * s;
    z2 = m.zflip ? 2.0 * m.zc - z : z;
    if (m.en > 0) {
        w02 = m.kn + w0;
        w12 = m.kn + w1;
    } else {
        w02 = m.kn - w1;                                // 모서리 방향이 뒤집힘 — 범위 끝이 바뀜
        w12 = m.kn - w0;
    }
    ds2 = m.eu * ds;
    dz2 = m.zflip ? -dz : dz;
}

QTransform PartSymmetry::viewTransform(const ViewMirror &m, const QPointF &center, const QPointF &n, const QPointF &u)
{
    // 뷰 도면 점 P → (s, z) → 거울 (s', z') → P' = center + u·s' − n·z'. 아핀 변환이라 세 점으로 정함
    QPointF img[3];
    const QPointF src[3] = {center, center + QPointF(1, 0), center + QPointF(0, 1)};
    for (int k = 0; k < 3; ++k) {
        const QPointF d = src[k] - center;
        const double s = d.x() * u.x() + d.y() * u.y(), z = -(d.x() * n.x() + d.y() * n.y());
        double s2 = 0.0, z2 = 0.0, w0 = 0.0, w1 = 0.0;
        int ds = 0, dz = 0;
        mirrorView(m, s, z, 0.0, 0.0, 0, 0, s2, z2, w0, w1, ds, dz);
        img[k] = center + u * s2 - n * z2;
    }
    const QPointF ex = img[1] - img[0], ey = img[2] - img[0];
    // P' = img0 + ex·(Px − cx) + ey·(Py − cy)
    const QPointF t = img[0] - ex * center.x() - ey * center.y();
    return QTransform(ex.x(), ex.y(), ey.x(), ey.y(), t.x(), t.y());
}
