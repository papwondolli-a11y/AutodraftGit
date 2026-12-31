#include "borechamfer.h"

#include "caditem.h"
#include "iappcontext.h"
#include "mechpartdata.h"
#include "myarc.h"
#include "mycircle.h"
#include "mygraphicsscene.h"
#include "partplacement.h"
#include "plateview.h"
#include "partsymmetry.h"
#include "projectionview.h"
#include "scenesymbolregistry.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUndoStack>
#include <cmath>

namespace {
// 판 기록 속성 이름
const char *const kPropName = "BoreChamfers";
// 구멍 단면 모서리 R·C 속성 이름
const char *const kCornerProp = "BoreCorners";
// 같은 면·같은 축으로 볼 거리 (mm)
const double kMatchTol = 0.05;

double dot2(const QPointF &a, const QPointF &b)
{
    return a.x() * b.x() + a.y() * b.y();
}
} // namespace

QList<BoreChamfer::Item> BoreChamfer::mirroredFaces(const PartSymmetry::Planes &pl, const QList<Item> &faces)
{
    // 켜진 대칭면마다 지금까지의 면들을 거울로 뒤집어 더함 (X·Y·Z 조합 — 최대 8 곳). 같은 자리는 하나만
    QList<Item> out = faces;
    const bool on[3] = {pl.x, pl.y, pl.z};
    const double ctr[3] = {pl.xc, pl.yc, pl.zc};
    for (int a = 0; a < 3; ++a) {
        if (!on[a])
            continue;
        const int n = out.size();
        for (int i = 0; i < n; ++i) {
            Item m = out.at(i);
            if (a == 0) {                               // 좌우 (도면 X): x' = 2·xc − x, 안쪽 방향 X 뒤집음
                m.at.setX(float(2.0 * ctr[0] - m.at.x()));
                m.inward.setX(-m.inward.x());
            } else if (a == 1) {                        // 상하 (도면 Y)
                m.at.setY(float(2.0 * ctr[1] - m.at.y()));
                m.inward.setY(-m.inward.y());
            } else {                                    // 앞뒤 (깊이 Z) — 구멍 방향은 도면 안이라 그대로
                m.at.setZ(float(2.0 * ctr[2] - m.at.z()));
            }
            bool dup = false;
            for (int k = 0; k < out.size() && !dup; ++k)
                dup = (out.at(k).at - m.at).length() < kMatchTol &&
                      QVector3D::dotProduct(out.at(k).inward, m.inward) > 0.999;
            if (!dup)
                out << m;
        }
    }
    return out;
}

QString BoreChamfer::encodeCorners(const QList<Corner> &items)
{
    // [[x, y, z, ux, uy, r, round(0/1), sT, sR], …]
    QJsonArray arr;
    for (int i = 0; i < items.size(); ++i) {
        const Corner &it = items.at(i);
        QJsonArray e;
        e << double(it.axisAt.x()) << double(it.axisAt.y()) << double(it.axisAt.z()) << double(it.axisDir.x())
          << double(it.axisDir.y()) << it.r << (it.round ? 1 : 0) << it.sT << it.sR;
        arr << e;
    }
    return QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact));
}

QList<BoreChamfer::Corner> BoreChamfer::decodeCorners(const QString &text)
{
    QList<Corner> out;
    if (text.isEmpty())
        return out;
    const QJsonArray arr = QJsonDocument::fromJson(text.toUtf8()).array();
    for (int i = 0; i < arr.size(); ++i) {
        const QJsonArray e = arr.at(i).toArray();
        if (e.size() < 9)
            continue;
        Corner it;
        it.axisAt = QVector3D(float(e.at(0).toDouble()), float(e.at(1).toDouble()), float(e.at(2).toDouble()));
        it.axisDir = QVector3D(float(e.at(3).toDouble()), float(e.at(4).toDouble()), 0.0f);
        it.r = e.at(5).toDouble();
        it.round = e.at(6).toInt() != 0;
        it.sT = e.at(7).toDouble();
        it.sR = e.at(8).toDouble();
        if (it.sT > 1e-9 && it.axisDir.length() > 1e-6) {
            it.axisDir.normalize();
            out << it;
        }
    }
    return out;
}

QList<BoreChamfer::Corner> BoreChamfer::cornersOf(MyGraphicsScene *scene, const QString &plateUuid)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(plateUuid))
        return QList<Corner>();
    return decodeCorners(scene->symbolRegistry()->symbolInfo(plateUuid).props.value(QLatin1String(kCornerProp)).toString());
}

QString BoreChamfer::encode(const QList<Item> &items)
{
    // [[x, y, z, nx, ny, c], …]
    QJsonArray arr;
    for (int i = 0; i < items.size(); ++i) {
        const Item &it = items.at(i);
        QJsonArray e;
        e << double(it.at.x()) << double(it.at.y()) << double(it.at.z()) << double(it.inward.x())
          << double(it.inward.y()) << it.c;
        arr << e;
    }
    return QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact));
}

QList<BoreChamfer::Item> BoreChamfer::decode(const QString &text)
{
    QList<Item> out;
    if (text.isEmpty())
        return out;
    const QJsonArray arr = QJsonDocument::fromJson(text.toUtf8()).array();
    for (int i = 0; i < arr.size(); ++i) {
        const QJsonArray e = arr.at(i).toArray();
        if (e.size() < 6)
            continue;
        Item it;
        it.at = QVector3D(float(e.at(0).toDouble()), float(e.at(1).toDouble()), float(e.at(2).toDouble()));
        it.inward = QVector3D(float(e.at(3).toDouble()), float(e.at(4).toDouble()), 0.0f);
        it.c = e.at(5).toDouble();
        if (it.c > 1e-9 && it.inward.length() > 1e-6) {
            it.inward.normalize();
            out << it;
        }
    }
    return out;
}

QList<BoreChamfer::Item> BoreChamfer::itemsOf(MyGraphicsScene *scene, const QString &plateUuid)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(plateUuid))
        return QList<Item>();
    return decode(scene->symbolRegistry()->symbolInfo(plateUuid).props.value(QLatin1String(kPropName)).toString());
}

void BoreChamfer::apply(MyGraphicsScene *scene, const QString &plateUuid, QList<PlateHole> &holes)
{
    const QList<Item> items = itemsOf(scene, plateUuid);
    for (int k = 0; k < items.size(); ++k) {
        const Item &it = items.at(k);
        for (int i = 0; i < holes.size(); ++i) {
            PlateHole &h = holes[i];
            if (std::fabs(h.dir.z()) > 1e-6)
                continue;                               // 도면 안 방향(옆으로 뚫린) 구멍만
            const double along = QVector3D::dotProduct(h.dir.normalized(), it.inward);
            // 입구 면: 입구 점 = 저장 점, 파고드는 방향 = 재료 안쪽
            if (along > 0.999 && (h.entry - it.at).length() < kMatchTol) {
                h.hole.edgeChamfer = it.c;
                continue;
            }
            // 출구 면 (관통): 입구 + 방향 × 두께 = 저장 점, 파고드는 방향 = 재료 안쪽의 반대
            if (along < -0.999 && h.hole.throughHole && (h.entry + h.dir.normalized() * float(h.thickness) - it.at).length() < kMatchTol)
                h.hole.exitChamfer = it.c;
        }
    }
    // 구멍 단면 모서리 R·C: 같은 축의 구멍에 (t = 입구에서 그 모서리까지 깊이) — 그 구멍 모양에 그 꼭짓점이 있을 때만 쓰임
    const QList<Corner> corners = cornersOf(scene, plateUuid);
    for (int k = 0; k < corners.size(); ++k) {
        const Corner &cn = corners.at(k);
        for (int i = 0; i < holes.size(); ++i) {
            PlateHole &h = holes[i];
            if (std::fabs(h.dir.z()) > 1e-6 || std::fabs(h.entry.z() - cn.axisAt.z()) > kMatchTol)
                continue;
            const QVector3D dU = h.dir.normalized();
            if (std::fabs(QVector3D::dotProduct(dU, cn.axisDir)) < 0.999)
                continue;
            const QVector3D v(cn.axisAt.x() - h.entry.x(), cn.axisAt.y() - h.entry.y(), 0.0f);
            const float t = QVector3D::dotProduct(v, dU);
            if ((v - dU * t).length() > kMatchTol)
                continue;                               // 축선이 다름
            HoleProfileCorner pc;
            pc.t = t;
            pc.r = cn.r;
            pc.round = cn.round;
            pc.sT = cn.sT;
            pc.sR = cn.sR;
            h.hole.profileCorners << pc;
        }
    }
}

void BoreChamfer::shift(SymbolInfo &info, const QPointF &d)
{
    const QVector3D v(float(d.x()), float(d.y()), 0.0f);
    if (info.props.contains(QLatin1String(kPropName))) {
        QList<Item> items = decode(info.props.value(QLatin1String(kPropName)).toString());
        for (int i = 0; i < items.size(); ++i)
            items[i].at += v;
        info.props[QLatin1String(kPropName)] = encode(items);
    }
    if (info.props.contains(QLatin1String(kCornerProp))) {
        QList<Corner> corners = decodeCorners(info.props.value(QLatin1String(kCornerProp)).toString());
        for (int i = 0; i < corners.size(); ++i)
            corners[i].axisAt += v;
        info.props[QLatin1String(kCornerProp)] = encodeCorners(corners);
    }
}

namespace {
// 축 위 점 at·방향 dir 의 기록이 지금 있는 구멍에 맞나. face = 구멍 면(입구·출구)에 놓인 기록 (아니면 축선 위면 됨)
bool fitsHole(const QList<PlateHole> &holes, const QVector3D &at, const QVector3D &dir, bool face)
{
    for (int i = 0; i < holes.size(); ++i) {
        const PlateHole &h = holes.at(i);
        if (std::fabs(h.dir.z()) > 1e-6)
            continue;
        const QVector3D u = h.dir.normalized();
        const float along = QVector3D::dotProduct(u, dir);
        if (std::fabs(along) < 0.999f)
            continue;
        const QVector3D v = at - h.entry;
        const float t = QVector3D::dotProduct(v, u);
        if ((v - u * t).length() > kMatchTol)
            continue;                                   // 축선이 다름
        if (!face) {
            if (t > -kMatchTol && t < h.thickness + kMatchTol)
                return true;
            continue;
        }
        if (along > 0.0f && std::fabs(t) < kMatchTol)
            return true;                                // 입구 면
        if (along < 0.0f && h.hole.throughHole && std::fabs(t - h.thickness) < kMatchTol)
            return true;                                // 출구 면
    }
    return false;
}

// 안 맞는 기록의 자리를 옮긴 양만큼(그대로·구멍 축 방향만·축과 직각만, 앞뒤로) 옮겨 보고 맞으면 고침
bool settleAt(const QList<PlateHole> &holes, QVector3D &at, const QVector3D &dir, const QVector3D &delta, bool face)
{
    if (fitsHole(holes, at, dir, face))
        return false;
    const QVector3D along = dir * QVector3D::dotProduct(delta, dir);
    const QVector3D tries[3] = {delta, along, delta - along};
    for (int k = 0; k < 3; ++k)
        for (int s = 1; s >= -1; s -= 2) {
            if (tries[k].length() < 1e-6f)
                continue;
            const QVector3D q = at + tries[k] * float(s);
            if (fitsHole(holes, q, dir, face)) {
                at = q;
                return true;
            }
        }
    return false;                                       // 구멍이 없어진 것 — 그대로 둠
}
} // namespace

int BoreChamfer::settle(IAppContext *ctx, MyGraphicsScene *scene, const QPointF &delta)
{
    if (!ctx || !scene || std::hypot(delta.x(), delta.y()) < 1e-9)
        return 0;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    QStringList plates;
    const QMap<QString, SymbolInfo> &all = reg->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it)
        if (it.value().props.contains(QLatin1String(kPropName)) || it.value().props.contains(QLatin1String(kCornerProp)))
            plates << it.key();
    const QVector3D v(float(delta.x()), float(delta.y()), 0.0f);
    int changed = 0;
    for (int p = 0; p < plates.size(); ++p) {
        QList<PlateHole> holes;
        {
            PartPlacement::CacheScope cache(scene);
            holes = PlateView::holes(scene, plates.at(p));
        }
        const SymbolInfo oldInfo = reg->symbolInfo(plates.at(p));
        SymbolInfo info = oldInfo;
        QList<Item> items = itemsOf(scene, plates.at(p));
        QList<Corner> corners = cornersOf(scene, plates.at(p));
        bool moved = false, movedCorner = false;
        for (int i = 0; i < items.size(); ++i)
            moved = settleAt(holes, items[i].at, items.at(i).inward, v, true) || moved;
        for (int i = 0; i < corners.size(); ++i)
            movedCorner = settleAt(holes, corners[i].axisAt, corners.at(i).axisDir, v, false) || movedCorner;
        if (!moved && !movedCorner)
            continue;
        if (moved)
            info.props[QLatin1String(kPropName)] = encode(items);
        if (movedCorner)
            info.props[QLatin1String(kCornerProp)] = encodeCorners(corners);
        if (ctx->undoStack())
            ctx->undoStack()->push(new UpdateRegistryCommand(reg, plates.at(p), oldInfo, info));
        else
            reg->registerSymbol(plates.at(p), info);
        ProjectionView::regeneratePart(ctx, scene, plates.at(p));
        ++changed;
    }
    return changed;
}

bool BoreChamfer::fromSectionLines(IAppContext *ctx, MyGraphicsScene *scene, const QString &plate, const QLineF &lineA,
                                   const QLineF &lineB, double zSection, bool round, double size1, double size2,
                                   bool oneSide, QString &message, bool &ok)
{
    ok = false;
    if (!ctx || !scene)
        return false;
    QPointF V;
    if (lineA.intersects(lineB, &V) == QLineF::NoIntersection)
        return false;                                   // 나란한 두 선
    QList<PlateHole> holes;
    {
        PartPlacement::CacheScope cache(scene);
        holes = PlateView::holes(scene, plate);
    }
    // 꼭짓점 V 가 어느 구멍 단면 (t, r) 꺾은선의 꼭짓점인가 (이미 넣은 R·C 는 빼고 원래 모양으로 봄)
    const double tol = 0.02;
    bool found = false;
    QVector3D axisAt, axisDir;
    double cr = 0.0;
    bool aAxial = true;
    for (int i = 0; i < holes.size() && !found; ++i) {
        const PlateHole &h = holes.at(i);
        if (std::fabs(h.dir.z()) > 1e-6 || h.thickness <= 1e-9 || std::fabs(h.entry.z() - zSection) > kMatchTol)
            continue;                                   // 단면 평면에 축이 놓인 옆 구멍만
        QPointF d(h.dir.x(), h.dir.y());
        const double dl = std::hypot(d.x(), d.y());
        if (dl < 1e-9)
            continue;
        d /= dl;
        const QPointF w(-d.y(), d.x());
        const QPointF E(h.entry.x(), h.entry.y());
        const double t = dot2(V - E, d), r = std::fabs(dot2(V - E, w));
        MyHole plain = h.hole;
        plain.profileCorners.clear();
        const std::vector<QPointF> prof = HoleFeature::cutProfile(plain, h.thickness, 0.0);
        for (int k = 1; k + 1 < int(prof.size()); ++k) {
            if (prof[k].y() > 1e-6 && std::fabs(prof[k].x() - t) < tol && std::fabs(prof[k].y() - r) < tol) {
                found = true;
                const QPointF q = E + d * prof[k].x();
                axisAt = QVector3D(float(q.x()), float(q.y()), h.entry.z());
                axisDir = QVector3D(float(d.x()), float(d.y()), 0.0f);
                cr = prof[k].y();
                const QPointF la = lineA.p2() - lineA.p1();
                aAxial = std::fabs(dot2(la, d)) >= std::fabs(dot2(la, w));
                break;
            }
        }
    }
    if (!found)
        return false;                                   // 구멍 모서리가 아님 — 판 외형 모서리 쪽으로
    return applyCorner(ctx, scene, plate, axisAt, axisDir, cr, aAxial, round, size1, size2, oneSide, message, ok);
}

bool BoreChamfer::fromViewLines(IAppContext *ctx, MyGraphicsScene *scene, const QString &viewId, const QLineF &lineA,
                                const QLineF &lineB, bool round, double size1, double size2, bool oneSide,
                                QString &message, bool &ok)
{
    ok = false;
    if (!ctx)
        return false;
    ViewCorner vc;
    {
        PartPlacement::CacheScope cache(scene);         // 뷰·판 틀·구멍 목록을 한 번만 계산 (찾기는 도면을 바꾸지 않음)
        if (!viewCornerOf(scene, viewId, lineA, lineB, vc))
            return false;                               // 구멍 모서리가 아님 — 판 모서리 쪽으로
    }
    return applyViewCorner(ctx, scene, vc, round, size1, size2, oneSide, message, ok);
}

bool BoreChamfer::viewCornerOf(MyGraphicsScene *scene, const QString &viewId, const QLineF &lineA, const QLineF &lineB,
                               ViewCorner &out)
{
    out = ViewCorner();
    if (!scene || viewId.isEmpty())
        return false;
    // 계산 캐시 안이 아니면 여기서 한 번 (viewById·frame·holes 가 같은 판 모양을 따로 읽지 않게, 2026-12-08)
    PartPlacement::CacheScope cache(scene);
    QString plate;
    PlateView::FaceView fv;
    if (!PlateView::viewById(scene, viewId, plate, fv))
        return false;
    ExtrudeInfo ei;
    QPointF a0, ref;
    if (!PlateView::frame(scene, plate, ei, a0, ref))
        return false;
    QPointF V;
    if (lineA.intersects(lineB, &V) == QLineF::NoIntersection)
        return false;                                   // 나란한 두 선
    // 꼭짓점의 뷰 좌표: 가로 s = (V − 기준점)·u, 깊이 Z = −(V − 기준점)·n   (viewPt = c + u·s − n·Z 의 역)
    const double sV = dot2(V - fv.center, fv.u), zV = -dot2(V - fv.center, fv.n);
    const QList<PlateHole> holes = PlateView::holes(scene, plate);
    const double tol = 0.02;
    for (int i = 0; i < holes.size(); ++i) {
        const PlateHole &h = holes.at(i);
        if (std::fabs(h.dir.z()) > 1e-6 || h.thickness <= 1e-9)
            continue;                                   // 도면 안 방향(옆) 구멍만 — 이 뷰에서 옆모습(숨은선)으로 보임
        QPointF d(h.dir.x(), h.dir.y());
        const double dl = std::hypot(d.x(), d.y());
        if (dl < 1e-9)
            continue;
        d /= dl;
        const double k = dot2(d, fv.u);                 // 축 1 mm 가 뷰 가로로 몇 mm (뷰와 나란한 구멍 = ±1)
        if (std::fabs(k) < 0.5)
            continue;                                   // 이 뷰에서 원(또는 많이 기운 모양)으로 보이는 구멍
        const QPointF E(h.entry.x(), h.entry.y());
        const double sE = dot2(E - a0, fv.u);
        const double t = (sV - sE) / k, r = std::fabs(zV - double(h.entry.z()));
        MyHole plain = h.hole;
        plain.profileCorners.clear();
        const std::vector<QPointF> prof = HoleFeature::cutProfile(plain, h.thickness, 0.0);
        for (int m = 1; m + 1 < int(prof.size()); ++m) {
            if (prof[m].y() > 1e-6 && std::fabs(prof[m].x() - t) < tol && std::fabs(prof[m].y() - r) < tol) {
                const QPointF q = E + d * prof[m].x();
                out.plate = plate;
                out.axisAt = QVector3D(float(q.x()), float(q.y()), h.entry.z());
                out.axisDir = QVector3D(float(d.x()), float(d.y()), 0.0f);
                out.cr = prof[m].y();
                // 뷰에서 축 방향 = u, 반지름 방향 = n
                const QPointF la = lineA.p2() - lineA.p1();
                out.aAxial = std::fabs(dot2(la, fv.u)) >= std::fabs(dot2(la, fv.n));
                return true;
            }
        }
    }
    return false;
}

bool BoreChamfer::applyViewCorner(IAppContext *ctx, MyGraphicsScene *scene, const ViewCorner &vc, bool round,
                                  double size1, double size2, bool oneSide, QString &message, bool &ok)
{
    ok = false;
    if (!ctx || !scene || vc.plate.isEmpty())
        return false;
    return applyCorner(ctx, scene, vc.plate, vc.axisAt, vc.axisDir, vc.cr, vc.aAxial, round, size1, size2, oneSide,
                       message, ok);
}

bool BoreChamfer::applyCorner(IAppContext *ctx, MyGraphicsScene *scene, const QString &plate, const QVector3D &axisAt,
                              const QVector3D &axisDir, double cr, bool aAxial, bool round, double size1, double size2,
                              bool oneSide, QString &message, bool &ok)
{
    ok = false;
    // 새 기록 (첫 선이 축 방향이면 size1 = 축 방향 쪽)
    Corner nc;
    nc.axisAt = axisAt;
    nc.axisDir = axisDir;
    nc.r = cr;
    nc.round = round;
    nc.sT = round ? size1 : (aAxial ? size1 : size2);
    nc.sR = round ? size1 : (aAxial ? size2 : size1);
    QList<Corner> targets{nc};
    if (!oneSide) {
        // 켜진 대칭면의 거울 자리 (좌우 X·상하 Y·앞뒤 Z)
        const PartSymmetry::Planes pl = PartSymmetry::planesOf(scene, plate);
        const bool on[3] = {pl.x, pl.y, pl.z};
        const double ctr[3] = {pl.xc, pl.yc, pl.zc};
        for (int a = 0; a < 3; ++a) {
            if (!on[a])
                continue;
            const int n = targets.size();
            for (int i = 0; i < n; ++i) {
                Corner m = targets.at(i);
                if (a == 0) {
                    m.axisAt.setX(float(2.0 * ctr[0] - m.axisAt.x()));
                    m.axisDir.setX(-m.axisDir.x());
                } else if (a == 1) {
                    m.axisAt.setY(float(2.0 * ctr[1] - m.axisAt.y()));
                    m.axisDir.setY(-m.axisDir.y());
                } else {
                    m.axisAt.setZ(float(2.0 * ctr[2] - m.axisAt.z()));
                }
                bool dup = false;
                for (int k = 0; k < targets.size() && !dup; ++k)
                    dup = (targets.at(k).axisAt - m.axisAt).length() < kMatchTol && std::fabs(targets.at(k).r - m.r) < kMatchTol;
                if (!dup)
                    targets << m;
            }
        }
    }
    // 판 기록 고치기: 같은 모서리(축 위 점·반지름)의 옛 기록은 바꿈
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const SymbolInfo oldInfo = reg->symbolInfo(plate);
    QList<Corner> items = decodeCorners(oldInfo.props.value(QLatin1String(kCornerProp)).toString());
    bool changed = false;
    for (int f = 0; f < targets.size(); ++f) {
        const Corner &tc = targets.at(f);
        bool same = false;
        for (int i = items.size() - 1; i >= 0; --i) {
            const Corner &o = items.at(i);
            if ((o.axisAt - tc.axisAt).length() < kMatchTol && std::fabs(o.r - tc.r) < kMatchTol &&
                std::fabs(QVector3D::dotProduct(o.axisDir, tc.axisDir)) > 0.999) {
                same = same || (o.round == tc.round && std::fabs(o.sT - tc.sT) < 1e-9 && std::fabs(o.sR - tc.sR) < 1e-9);
                items.removeAt(i);
            }
        }
        if (size1 > 1e-9) {
            items << tc;
            if (!same)
                changed = true;
        } else {
            changed = true;                             // 지우기
        }
    }
    if (!changed) {
        message = QCoreApplication::translate("BoreChamfer", "이 구멍 모서리에는 이미 같은 %1 이 들어가 있습니다.")
                      .arg(round ? QStringLiteral("R%1").arg(size1) : QStringLiteral("C%1").arg(size1));
        return true;
    }
    SymbolInfo newInfo = oldInfo;
    if (items.isEmpty())
        newInfo.props.remove(QLatin1String(kCornerProp));
    else
        newInfo.props[QLatin1String(kCornerProp)] = encodeCorners(items);
    QUndoStack *undo = ctx->undoStack();
    if (undo) {
        undo->beginMacro(round ? QCoreApplication::translate("BoreChamfer", "구멍 모서리 R")
                               : QCoreApplication::translate("BoreChamfer", "구멍 모서리 C"));
        undo->push(new UpdateRegistryCommand(reg, plate, oldInfo, newInfo));
    } else {
        reg->registerSymbol(plate, newInfo);
    }
    {
        PartPlacement::CacheScope cache(scene);
        ProjectionView::regeneratePart(ctx, scene, plate);   // 정면 단면 외형 (측면도 원은 그대로)
    }
    if (undo)
        undo->endMacro();
    ok = true;
    const QString what = round ? QStringLiteral("R%1").arg(size1)
                               : (std::fabs(nc.sT - nc.sR) < 1e-9 ? QStringLiteral("C%1").arg(nc.sT)
                                                                   : QStringLiteral("C%1x%2").arg(nc.sT).arg(nc.sR));
    message = size1 > 1e-9 ? QCoreApplication::translate("BoreChamfer", "구멍 Ø%1 단면 모서리 %2 — 단면·숨은선·3D 에 반영 (구멍 원 뷰 표시 없음)")
                                 .arg(cr * 2.0)
                                 .arg(what)
                           : QCoreApplication::translate("BoreChamfer", "구멍 Ø%1 단면 모서리 처리를 없앴습니다.").arg(cr * 2.0);
    if (targets.size() > 1)
        message += QCoreApplication::translate("BoreChamfer", " · 대칭 적용 %1곳").arg(targets.size() - 1);
    else if (oneSide)
        message += QCoreApplication::translate("BoreChamfer", " · 이번만 한쪽 (Shift)");
    return true;
}

bool BoreChamfer::fromViewCircle(IAppContext *ctx, MyGraphicsScene *scene, CadItem *circle, double c, QString &message,
                                 bool &ok, bool oneSide)
{
    ok = false;
    if (!ctx || !scene || !circle)
        return false;
    const QString viewId = circle->data(MECH_VIEW_ID).toString();
    if (viewId.isEmpty())
        return false;
    // 원(호) 중심·반지름 (도면 좌표 — 레이어 뿌리 아래라 장면 변환 적용)
    const MyEntity *ent = circle->getEntityData();
    QPointF cc;
    double cr = 0.0;
    if (ent && ent->type() == EntityType::Circle) {
        const MyCircle *mc = static_cast<const MyCircle *>(ent);
        cc = circle->sceneTransform().map(QPointF(mc->center.x, mc->center.y));
        cr = mc->radius;
    } else if (ent && ent->type() == EntityType::Arc) {
        const MyArc *ma = static_cast<const MyArc *>(ent);
        cc = circle->sceneTransform().map(QPointF(ma->center.x, ma->center.y));
        cr = ma->radius;
    } else {
        return false;
    }
    QString plate;
    PlateView::FaceView fv;
    if (!PlateView::viewById(scene, viewId, plate, fv))
        return false;
    ExtrudeInfo ei;
    QPointF a0, ref;
    if (!PlateView::frame(scene, plate, ei, a0, ref))
        return false;

    // 이 뷰 방향(법선 n)으로 뚫린 구멍 중 원 중심에 축이 투상되는 것 → 보는 쪽(+n)에 가장 가까운 구멍 면
    QList<PlateHole> holes;
    {
        PartPlacement::CacheScope cache(scene);
        holes = PlateView::holes(scene, plate);
    }
    bool found = false;
    double bestW = -1e300, faceR = 0.0, minR = 1e300, maxR = 0.0;
    QVector3D faceAt, faceIn;
    for (int i = 0; i < holes.size(); ++i) {
        const PlateHole &h = holes.at(i);
        if (std::fabs(h.dir.z()) > 1e-6 || h.thickness <= 1e-9)
            continue;
        const QPointF d(h.dir.x(), h.dir.y());
        const double dl = std::hypot(d.x(), d.y());
        if (dl < 1e-9 || std::fabs(std::fabs(dot2(d / dl, fv.n)) - 1.0) > 1e-6)
            continue;                                   // 이 뷰에서 원으로 보이는 구멍이 아님
        // 축 위 점의 뷰 위치 = 뷰 기준점 + u·(가로 s) − n·(깊이 Z)
        const QPointF exy(h.entry.x(), h.entry.y());
        const QPointF pv = fv.center + fv.u * dot2(exy - a0, fv.u) - fv.n * double(h.entry.z());
        if (QLineF(pv, cc).length() > std::max(kMatchTol, cr * 1e-3))
            continue;
        const double rDrill = h.hole.diameter * 0.5;
        const double rCb = h.hole.hasCounterbore ? h.hole.cbDiameter * 0.5 : rDrill;
        minR = std::min(minR, rDrill);
        maxR = std::max(maxR, std::max(rCb, h.hole.hasCountersink ? h.hole.csDiameter * 0.5 : 0.0));
        // 후보 면: 입구 (재료 안쪽 = dir) / 출구 (관통이면, 재료 안쪽 = −dir)
        const QVector3D dirU = h.dir.normalized();
        const QVector3D faces[2] = {h.entry, h.entry + dirU * float(h.thickness)};
        const QVector3D ins[2] = {dirU, -dirU};
        const double rs[2] = {rCb, rDrill};
        for (int f = 0; f < 2; ++f) {
            if (f == 1 && !h.hole.throughHole)
                continue;
            const QPointF inXY(ins[f].x(), ins[f].y());
            if (dot2(inXY, fv.n) > -0.999)
                continue;                               // 보는 쪽(+n)을 향한 면만 (재료 안쪽 = −n)
            const double w = dot2(QPointF(faces[f].x(), faces[f].y()) - a0, fv.n);
            if (w > bestW + 1e-6) {
                bestW = w;
                faceAt = faces[f];
                faceIn = ins[f];
                faceR = rs[f];
                found = true;
            }
        }
    }
    if (!found || cr < minR - 0.1 || cr > maxR + 0.1)
        return false;                                   // 판 구멍 원이 아님 — 다른 원
    if (c >= faceR) {
        message = QCoreApplication::translate("BoreChamfer", "모따기 C%1 이 구멍 반지름(%2)보다 큽니다.")
                      .arg(c)
                      .arg(faceR);
        return true;
    }

    // 판 기록의 목록 고치기 (같은 면은 바꿈, c = 0 이면 뺌)
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const SymbolInfo oldInfo = reg->symbolInfo(plate);
    QList<Item> items = decode(oldInfo.props.value(QLatin1String(kPropName)).toString());
    // 고칠 면들: 고른 면 + 켜진 대칭면(좌우 X·상하 Y·앞뒤 Z)의 거울 자리 (2026-12-08, 사용자 요청: 단면 정면도가
    //   좌우 대칭이면 반대쪽 구멍 면에도 모따기). oneSide = Shift — 이번만 고른 면 하나
    QList<Item> faces;
    {
        Item f0;
        f0.at = faceAt;
        f0.inward = faceIn;
        f0.c = c;
        faces << f0;
    }
    if (!oneSide)
        faces = mirroredFaces(PartSymmetry::planesOf(scene, plate), faces);
    bool changed = false;
    for (int f = 0; f < faces.size(); ++f) {
        const Item &fc = faces.at(f);
        double before = 0.0;
        for (int i = items.size() - 1; i >= 0; --i) {
            if ((items.at(i).at - fc.at).length() < kMatchTol && QVector3D::dotProduct(items.at(i).inward, fc.inward) > 0.999) {
                before = items.at(i).c;
                items.removeAt(i);
            }
        }
        if (std::fabs(before - c) > 1e-9)
            changed = true;
        if (c > 1e-9)
            items << fc;
    }
    if (!changed) {
        message = c > 1e-9 ? QCoreApplication::translate("BoreChamfer", "이 구멍 면에는 이미 모따기 C%1 이 있습니다.").arg(c)
                           : QCoreApplication::translate("BoreChamfer", "이 구멍 면에는 모따기가 없습니다.");
        return true;
    }
    SymbolInfo newInfo = oldInfo;
    if (items.isEmpty())
        newInfo.props.remove(QLatin1String(kPropName));
    else
        newInfo.props[QLatin1String(kPropName)] = encode(items);

    QUndoStack *undo = ctx->undoStack();
    if (undo) {
        undo->beginMacro(QCoreApplication::translate("BoreChamfer", "구멍 면 모따기"));
        undo->push(new UpdateRegistryCommand(reg, plate, oldInfo, newInfo));
    } else {
        reg->registerSymbol(plate, newInfo);
    }
    {
        PartPlacement::CacheScope cache(scene);
        ProjectionView::regeneratePart(ctx, scene, plate);   // 정면 단면에 모따기 (측면도 원은 그대로)
    }
    if (undo)
        undo->endMacro();
    ok = true;
    message = c > 1e-9 ? QCoreApplication::translate("BoreChamfer", "구멍 Ø%1 면 모따기 C%2 — 정면 단면·3D 에 반영 (측면도 표시 없음)")
                             .arg(faceR * 2.0)
                             .arg(c)
                       : QCoreApplication::translate("BoreChamfer", "구멍 Ø%1 면 모따기를 없앴습니다.").arg(faceR * 2.0);
    if (faces.size() > 1)
        message += QCoreApplication::translate("BoreChamfer", " · 대칭 적용 %1곳").arg(faces.size() - 1);
    else if (oneSide)
        message += QCoreApplication::translate("BoreChamfer", " · 이번만 한쪽 (Shift)");
    return true;
}
