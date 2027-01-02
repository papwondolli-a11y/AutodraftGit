#include "extrudefeature.h"
#include "borechamfer.h"

#include "caditem.h"
#include "commanddock.h"
#include "halfview.h"
#include "hatchitem.h"
#include "holedata.h"
#include "iappcontext.h"

#include "mechmodel3d.h"
#include "mechparttag.h"
#include "mechpartdata.h"
#include "mygraphicsscene.h"
#include "outlinekeep.h"
#include "partplacement.h"
#include "partsymmetry.h"
#include "plateview.h"
#include "projectionview.h"
#include "revolvecore.h"
#include "revolveprofile.h"
#include "scenesymbolregistry.h"

#include <QGraphicsItem>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QStringList>
#include <QUndoStack>
#include <QUuid>
#include <QtMath>
#include <QPainterPathStroker>
#include <algorithm>
#include <cmath>

namespace {
// 깊이 맞춤 (아래 익명 이름공간에 정의) — setPlateHeight·alignedRange 가 앞에서 씀
extern int g_alignDepth;
extern int g_groupExtend;
void zRangeAligned(MyGraphicsScene *scene, const QMap<QString, QVariant> &p, double &z0, double &z1);
}

namespace {

double ringArea(const QPolygonF &p)
{
    double a = 0.0;
    for (int i = 0; i < p.size(); ++i) {
        const QPointF &u = p.at(i), &v = p.at((i + 1) % p.size());
        a += u.x() * v.y() - v.x() * u.y();
    }
    return a * 0.5;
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

// 고리 방향 맞춤: 바깥 = 반시계, 안쪽 구멍 = 시계 (다른 고리 안에 든 횟수)
QList<QPolygonF> orientRings(const QList<QPolygonF> &rings)
{
    QList<QPolygonF> out;
    for (int i = 0; i < rings.size(); ++i) {
        int depthN = 0;
        const QPointF probe = (rings.at(i).at(0) + rings.at(i).at(1)) * 0.5;
        for (int j = 0; j < rings.size(); ++j)
            if (j != i && std::fabs(ringArea(rings.at(j))) > std::fabs(ringArea(rings.at(i))) &&
                rings.at(j).containsPoint(probe, Qt::OddEvenFill))
                ++depthN;
        QPolygonF r = rings.at(i);
        const bool hole = (depthN % 2) == 1;
        if ((!hole && ringArea(r) < 0.0) || (hole && ringArea(r) > 0.0))
            std::reverse(r.begin(), r.end());
        out << r;
    }
    return out;
}

// 경로 → 닫힌 고리들 (겹친 끝점·짧은 변 정리)
QList<QPolygonF> cleanRings(const QPainterPath &region)
{
    QList<QPolygonF> rings;
    const QList<QPolygonF> polys = region.toSubpathPolygons();
    for (int i = 0; i < polys.size(); ++i) {
        QPolygonF r;
        for (int k = 0; k < polys.at(i).size(); ++k) {
            const QPointF q = polys.at(i).at(k);
            if (!r.isEmpty() && QLineF(r.last(), q).length() < 1e-6)
                continue;
            r << q;
        }
        while (r.size() > 1 && QLineF(r.first(), r.last()).length() < 1e-6)
            r.removeLast();
        if (r.size() >= 3 && std::fabs(ringArea(r)) > 1e-6)
            rings << r;
    }
    return rings;
}

// 두 사각이 (거의) 같은가 — 모서리 차이가 tol 이하
bool sameRect(const QRectF &a, const QRectF &b, double tol)
{
    return std::fabs(a.left() - b.left()) < tol && std::fabs(a.top() - b.top()) < tol &&
           std::fabs(a.right() - b.right()) < tol && std::fabs(a.bottom() - b.bottom()) < tol;
}

// 두 사각 모서리 차이의 합 (등록 때 모양과 얼마나 다른가)
double rectDiff(const QRectF &a, const QRectF &b)
{
    return std::fabs(a.left() - b.left()) + std::fabs(a.top() - b.top()) + std::fabs(a.right() - b.right()) +
           std::fabs(a.bottom() - b.bottom());
}

// 공간 다시 찾기 + 고른 점 보정
//   저장된 고른 점(picks)으로 공간을 다시 찾되, 나중에 그 점 위에 다른 닫힌 모양(예: 판 안쪽에 그린 다각형)을
//   그리면 고른 점이 그 작은 모양 안에 들어가 "판 = 안쪽 다각형" 으로 바뀌어 버린다.
//   → 다시 찾은 공간이 등록 때 모양(Region)보다 눈에 띄게 작으면, 등록 모양에서 새 공간을 뺀 나머지 안의 점으로
//     다시 골라 보고, 등록 모양에 더 가까우면 그것을 쓴다 (새 모양은 섬 = 구멍 고리가 됨).
namespace {
// 공간 찾기 (plateFlags = 단독 돌출 규칙: 구멍 단면 선·구멍 객체는 경계가 아님)
QPainterPath findArea(MyGraphicsScene *scene, const QRectF &box, const QList<QPointF> &picks,
                      const QStringList &excludeViewIds, bool plateFlags)
{
    return RevolveProfile::areaRegion(scene, box, picks, true, plateFlags, plateFlags, excludeViewIds, true);   // 중심선 레이어 제외
}

double rectArea(const QRectF &r) { return std::fabs(r.width() * r.height()); }

// 두 공간이 얼마나 겹치나 = 겹친 넓이 / 합친 넓이 (0 ~ 1)
//   두 경로를 덮는 사각을 격자로 나눠 칸 가운데 점이 어느 쪽에 드는지 세어 어림한다 (구멍 고리도 그대로 반영)
double overlapRatio(const QPainterPath &a, const QPainterPath &b)
{
    if (a.isEmpty() || b.isEmpty())
        return 0.0;
    const QRectF bb = a.boundingRect().united(b.boundingRect());
    const int n = 48;
    const double cw = bb.width() / n, ch = bb.height() / n;
    if (cw <= 0.0 || ch <= 0.0)
        return 0.0;
    int both = 0, any = 0;
    for (int iy = 0; iy < n; ++iy)
        for (int ix = 0; ix < n; ++ix) {
            const QPointF p(bb.left() + (ix + 0.5) * cw, bb.top() + (iy + 0.5) * ch);
            const bool ina = a.contains(p), inb = b.contains(p);
            if (ina || inb)
                ++any;
            if (ina && inb)
                ++both;
        }
    return any > 0 ? double(both) / double(any) : 0.0;
}

// 경로 안쪽의 점 하나 (격자 표본, 둘레 여유 = 칸 크기의 1/4). 없으면 false
bool interiorPoint(const QPainterPath &area, QPointF &out)
{
    const QRectF bb = area.boundingRect();
    const int n = 24;
    const double cw = bb.width() / n, ch = bb.height() / n;
    const double m = 0.25 * std::min(cw, ch);
    if (m <= 0.0)
        return false;
    for (int iy = 0; iy < n; ++iy)
        for (int ix = 0; ix < n; ++ix) {
            const QPointF p(bb.left() + (ix + 0.5) * cw, bb.top() + (iy + 0.5) * ch);
            if (area.contains(QRectF(p.x() - m, p.y() - m, 2.0 * m, 2.0 * m))) {
                out = p;
                return true;
            }
        }
    return false;
}
} // namespace

// 가장 큰 고리 (바깥 윤곽)
QPolygonF outerRing(const QPainterPath &region)
{
    QPolygonF best;
    double a = -1.0;
    const QList<QPolygonF> polys = region.toSubpathPolygons();
    for (int i = 0; i < polys.size(); ++i)
        if (std::fabs(ringArea(polys.at(i))) > a) {
            a = std::fabs(ringArea(polys.at(i)));
            best = polys.at(i);
        }
    return best;
}

// 고리 p 의 꼭짓점·변 가운데 점이 모두 고리 q 둘레에서 tol 안인가
bool ringNear(const QPolygonF &p, const QPolygonF &q, double tol)
{
    const int n = p.size(), m = q.size();
    for (int i = 0; i < 2 * n; ++i) {
        const QPointF x = (i % 2 == 0) ? p.at(i / 2) : (p.at(i / 2) + p.at((i / 2 + 1) % n)) * 0.5;
        double best = 1e300;
        for (int k = 0; k < m && best > tol; ++k) {
            const QPointF u = q.at(k), v = q.at((k + 1) % m);
            const QPointF uv = v - u;
            const double L2 = uv.x() * uv.x() + uv.y() * uv.y();
            const double t = L2 > 1e-18 ? std::max(0.0, std::min(1.0, ((x - u).x() * uv.x() + (x - u).y() * uv.y()) / L2)) : 0.0;
            best = std::min(best, QLineF(x, u + uv * t).length());
        }
        if (best > tol)
            return false;
    }
    return true;
}

// 두 고리가 (거의) 같은 모양인가 — 크기의 0.5 % 까지
bool sameRing(const QPolygonF &a, const QPolygonF &b)
{
    if (a.size() < 3 || b.size() < 3)
        return false;
    const QRectF bb = b.boundingRect();
    const double tol = std::max(0.05, 0.005 * std::max(bb.width(), bb.height()));
    // 두 고리 사이 가장 먼 거리(하우스도르프)로 본다: 각 고리의 꼭짓점·변 가운데 점이 다른 고리 둘레에서 tol 안이면 같은 모양.
    //   (예전 경로 빼기 방식은 변이 거의 겹치는 두 다각형에서 결과가 흔들려, 호를 촘촘하게/성기게 나눈 차이만으로도
    //    "다른 모양"이 되어 저장된 거친 모양(R10 이 4 조각)을 계속 썼음 — 2026-12-01)
    return ringNear(a, b, tol) && ringNear(b, a, tol);
}

// 고리 둘레가 모두(97 %) 도면 선 위에 있는가 — 경계에서 빼는 뷰(excludeViewIds)의 선은 치지 않음
bool ringFullyDrawn(MyGraphicsScene *scene, const QPolygonF &ring, const QStringList &excludeViewIds)
{
    QPainterPath one;
    one.addPolygon(ring);
    one.closeSubpath();
    const QRectF bb = ring.boundingRect();
    const double tol = std::max(0.02, 2e-4 * std::max(bb.width(), bb.height()));
    const int n = 60;
    int hit = 0;
    // 반쪽 보기로 숨긴 스케치 선도 그대로 있는 선 (sketchMask 와 같음, 2026-12-28: 안 세면 숨은 쪽 돌기 원이
    //   가운데를 지나는 중심선에 조각난 ¼ 로 읽혔음)
    const QList<QGraphicsItem *> halfHidden = ExtrudeFeature::halfHiddenSketchIn(scene, bb.adjusted(-tol, -tol, tol, tol));
    QList<QPainterPath> hiddenShapes;
    for (int t = 0; t < halfHidden.size(); ++t)
        hiddenShapes << halfHidden.at(t)->mapToScene(halfHidden.at(t)->shape());
    for (int k = 0; k < n; ++k) {
        const QPointF q = one.pointAtPercent((k + 0.5) / n);
        const QRectF qr(q.x() - tol, q.y() - tol, 2.0 * tol, 2.0 * tol);
        bool onHidden = false;
        for (int t = 0; t < hiddenShapes.size() && !onHidden; ++t)
            onHidden = hiddenShapes.at(t).intersects(qr);
        if (onHidden) {
            ++hit;
            continue;
        }
        const QList<QGraphicsItem *> near = scene->items(qr, Qt::IntersectsItemShape);
        for (int t = 0; t < near.size(); ++t) {
            const CadItem *ci = dynamic_cast<const CadItem *>(near.at(t));
            if (!ci || dynamic_cast<const HatchItem *>(ci) ||
                excludeViewIds.contains(ci->data(MECH_VIEW_ID).toString()))
                continue;
            ++hit;
            break;
        }
    }
    return hit * 100 >= n * 97;
}

// 공간 다시 찾기 + 고른 점 보정
//   저장된 고른 점(picks)으로 공간을 다시 찾되,
//   ⓪ 다른 모양의 선이 겹쳐 지나가면(판 두 장을 겹침) 공간이 조각나 일부만 잡힌다
//      → 바깥 윤곽이 등록 때와 다르지만 등록 윤곽 선이 고스란히 남아 있으면 등록 모양을 쓴다
//   ① 나중에 그 점 위에 다른 닫힌 모양(예: 판 안쪽에 그린 다각형)을 그리면 고른 점이 그 작은 모양 안에 들어가
//      "판 = 안쪽 다각형" 으로 바뀌어 버린다.
//   ② 모양을 지우거나 옮겨 고른 점이 빈 곳에 떨어지면 도면틀 안쪽 같은 엉뚱한 큰 공간이 잡힌다
//      (받침대·판이 도면틀만 하게 커지던 문제).
//   → 다시 찾은 공간이 등록 때 모양(Region)과 다르면 등록 모양 안의 점(①은 덮지 않는 부분)으로 다시 골라
//     등록 모양에 더 가까운 쪽을 쓰고, 그래도 등록 모양보다 4배 넘게 크면 그 모양은 없어진 것으로 본다(빈 경로).
//   strict (단독 돌출 = 판): 다시 찾은 공간이 등록 모양과 거의 안 겹치면(겹친 넓이/합친 넓이 < 0.25) 없어진 것으로 봄
//     — 판을 지운 뒤 그 자리에 그린 다른 부품(축 투상선 등) 사이의 작은 공간을 옛 판 기록이 잡아 되살아나던 문제
// [점검] repickRegion 이 어느 판정으로 끝났나 (get_records)
QString g_repickWhy;

// 저장 모양(stored)을 지금 도면 선으로 다시 만들기: 저장 모양 안의 점마다 공간을 찾아 합친다.
//   저장 모양은 만들 때의 꺾은선(예전엔 R10 이 4 조각)이라 3D 둥근 면이 넓적한 띠로 보였음 — 저장 모양을 쓰는 경우
//   (선이 겹쳐 고른 점의 공간이 조각남) 그 조각들을 모두 합치면 같은 모양을 촘촘한 꺾은선으로 얻는다 (2026-12-01).
//   조각 하나라도 저장 모양 밖으로 나가거나, 합친 모양이 저장 모양과 다르면 빈 경로 (저장 모양을 그대로 씀)
QPainterPath refineStored(MyGraphicsScene *scene, const QRectF &box, const QPainterPath &stored,
                          const QStringList &excludeViewIds, bool plateFlags)
{
    const QPolygonF so = outerRing(stored);
    const QRectF sb = stored.boundingRect();
    const double tol = std::max(0.05, 0.005 * std::max(sb.width(), sb.height()));
    QPainterPath uni;
    uni.setFillRule(Qt::WindingFill);
    const int n = 10;
    int calls = 0;
    for (int iy = 0; iy < n; ++iy)
        for (int ix = 0; ix < n; ++ix) {
            const QPointF q(sb.left() + (ix + 0.5) * sb.width() / n, sb.top() + (iy + 0.5) * sb.height() / n);
            if (!stored.contains(q) || (!uni.isEmpty() && uni.contains(q)))
                continue;
            if (++calls > 12)
                return QPainterPath();                  // 조각이 너무 많음 — 그냥 저장 모양
            const QPainterPath f = findArea(scene, box, QList<QPointF>{q}, excludeViewIds, plateFlags);
            if (f.isEmpty())
                return QPainterPath();
            // 조각의 바깥 고리가 저장 모양 안(또는 둘레 가까이)에 있어야 함
            const QPolygonF fo = outerRing(f);
            for (int k = 0; k < fo.size(); ++k)
                if (!stored.contains(fo.at(k)) && !ringNear(QPolygonF{fo.at(k), fo.at(k), fo.at(k)}, so, tol))
                    return QPainterPath();
            uni = uni.isEmpty() ? f : uni.united(f);
        }
    if (uni.isEmpty())
        return QPainterPath();
    uni = uni.simplified();
    if (!sameRing(outerRing(uni), so))
        return QPainterPath();
    return uni;
}


QPainterPath repickRegion(MyGraphicsScene *scene, const QRectF &box, const QList<QPointF> &picks,
                          const QString &storedJson, const QStringList &excludeViewIds, bool plateFlags,
                          bool strict = false)
{
    g_repickWhy = QStringLiteral("other");
    QPainterPath region = findArea(scene, box, picks, excludeViewIds, plateFlags);
    const QPainterPath stored = regionFromJson(storedJson);
    if (stored.isEmpty() || region.isEmpty()) {
        g_repickWhy = QStringLiteral("noStored/empty");
        return region;
    }
    const QRectF sb = stored.boundingRect();
    QRectF rb = region.boundingRect();
    const double tol = std::max(1e-3, 1e-4 * std::max(sb.width(), sb.height()));
    const QPolygonF storedOuter = outerRing(stored);
    if (!sameRing(outerRing(region), storedOuter) && ringFullyDrawn(scene, storedOuter, excludeViewIds))
    {
        // ⓪ 겹친 선에 조각남 — 등록 모양. 단 그 안의 조각들을 지금 선으로 다시 합쳐 같은 모양이면 그것을 씀 (촘촘한 호)
        const QPainterPath refined = refineStored(scene, box, stored, excludeViewIds, plateFlags);
        if (!refined.isEmpty())
            return (g_repickWhy = QStringLiteral("0-refined"), refined);
        return (g_repickWhy = QStringLiteral("0-stored"), stored);
    }
    if (sameRect(sb, rb, tol))
        return (g_repickWhy = QStringLiteral("sameRect"), region);                                  // 등록 때와 같은 바깥 경계 — 그대로
    // 고른 점 없는 옛 기록(복합모양 B, 지금은 없앤 옵션): 사각 안 아무 닫힌 선이나 잡히므로
    //   등록 모양과 절반 이상 겹칠 때만 같은 판으로 본다 (선을 조금 고친 것은 따라가고,
    //   지우고 같은 범위에 새로 그린 다른 모양은 옛 판이 되살아나지 않게)
    if (picks.isEmpty())
        return overlapRatio(stored, region) >= 0.5 ? region : QPainterPath();
    const bool tooBig = rectArea(rb) > 4.0 * rectArea(sb);
    QPainterPath sample = stored.subtracted(region);    // ① 등록 모양 중 지금 공간이 덮지 않는 부분
    if (sample.isEmpty()) {
        if (!tooBig)
            return region;                              // 선을 고쳐 조금 커진 것 — 그대로
        sample = stored;                                // ② 등록 모양 안 아무 점
    }
    QPointF p;
    if (interiorPoint(sample, p)) {
        const QPainterPath alt = findArea(scene, box, QList<QPointF>{p}, excludeViewIds, plateFlags);
        if (!alt.isEmpty() && rectDiff(alt.boundingRect(), sb) < rectDiff(rb, sb)) {
            region = alt;                               // 등록 모양에 더 가까움 → 이 공간
            rb = region.boundingRect();
        }
    }
    if (rectArea(rb) > 4.0 * rectArea(sb))
        return QPainterPath();                          // 등록 모양을 다시 찾지 못함 (지워졌거나 옮겨짐)
    // (0.25 였을 때는 스케치를 지운 판이 고른 점을 둘러싼 더 큰 윤곽(하우징 단면 등)을 잡아 기록이 계속 살아 있었음
    //  — 하우징 속에 숨었다가 근처로 옮긴 다른 스케치를 잡아 3D 에 나타남, 2026-12-01)
    if (strict && overlapRatio(stored, region) < 0.7)
        return QPainterPath();                          // 등록 모양과 딴판인 공간 — 다른 선을 잘못 잡음
    return region;
}

// 부품 host 의 viewId 투상도가 숨겨져 있는가
bool viewConcealed(MyGraphicsScene *scene, const QString &host, const QString &viewId)
{
    if (!scene->symbolRegistry()->hasSymbol(host))
        return false;
    const QJsonArray vj = QJsonDocument::fromJson(
                              scene->symbolRegistry()->symbolInfo(host).props.value(QStringLiteral("Views")).toString().toUtf8())
                              .array();
    for (int i = 0; i < vj.size(); ++i)
        if (vj.at(i).toObject().value(QStringLiteral("id")).toString() == viewId)
            return vj.at(i).toObject().value(QStringLiteral("concealed")).toBool();
    return false;
}

// 합친 판의 스케치 선을 껐는가 (자기 또는 자기가 쓰인 A 의 "SketchHidden")
bool sketchOff(MyGraphicsScene *scene, const QMap<QString, QVariant> &p)
{
    if (p.value(QStringLiteral("SketchHidden")).toBool())
        return true;
    const QString into = p.value(QStringLiteral("BoolInto")).toString();
    return !into.isEmpty() && scene->symbolRegistry()->hasSymbol(into) &&
           scene->symbolRegistry()->symbolInfo(into).props.value(QStringLiteral("SketchHidden")).toBool();
}

// ── 투상도 선을 경계로 함께 쓰는 돌기 공간 (2026-12-24, 리브) ──
//   리브처럼 빗변만 사용자가 그리고 나머지 변은 투상도의 원·베이스 윗선인 공간은, 투상 선을 빼고 찾으면 닫히지 않아
//   등록 직후 돌기가 없어졌다. 투상 선은 다시 그릴 때마다 지워졌다 생기므로 그것으로 찾을 수도 없다.
//   → 등록할 때 둘레 표본마다 "사용자 선 위인가"(1/0)를 props SketchMask 에 적어 두고,
//     그 사용자 선들이 그대로 있으면 등록 모양을 쓴다.
const int kMaskSamples = 60;                            // 고리 하나의 둘레 표본 수

// 모양 둘레의 표본마다 사용자 선(투상도 선·해칭 제외) 위면 '1', 아니면 '0'
QString sketchMask(MyGraphicsScene *scene, const QPainterPath &region)
{
    QString mask;
    const QRectF bb = region.boundingRect();
    const double tol = std::max(0.02, 2e-4 * std::max(bb.width(), bb.height()));
    const QList<QPolygonF> polys = region.toSubpathPolygons();
    // 반쪽 보기로 숨긴 스케치 선도 그대로 있는 선 (2026-12-25)
    const QList<QGraphicsItem *> halfHidden = ExtrudeFeature::halfHiddenSketchIn(scene, bb.adjusted(-tol, -tol, tol, tol));
    for (int i = 0; i < polys.size(); ++i) {
        QPainterPath one;
        one.addPolygon(polys.at(i));
        one.closeSubpath();
        for (int k = 0; k < kMaskSamples; ++k) {
            const QPointF q = one.pointAtPercent((k + 0.5) / kMaskSamples);
            const QRectF qr(q.x() - tol, q.y() - tol, 2.0 * tol, 2.0 * tol);
            const QList<QGraphicsItem *> near = scene->items(qr, Qt::IntersectsItemShape);
            bool hit = false;
            for (int t = 0; t < halfHidden.size() && !hit; ++t)
                hit = halfHidden.at(t)->mapToScene(halfHidden.at(t)->shape()).intersects(qr);
            for (int t = 0; t < near.size() && !hit; ++t) {
                const CadItem *ci = dynamic_cast<const CadItem *>(near.at(t));
                hit = ci && !dynamic_cast<const HatchItem *>(ci) && ci->data(MECH_VIEW_ID).toString().isEmpty();
            }
            mask += QLatin1Char(hit ? '1' : '0');
        }
    }
    return mask;
}

// 등록 때 사용자 선이 있던 표본(mask 의 '1')에 지금도 사용자 선이 있는가 (3 % 까지는 봐줌)
bool sketchIntact(MyGraphicsScene *scene, const QPainterPath &stored, const QString &mask)
{
    const QString now = sketchMask(scene, stored);
    if (now.size() != mask.size())
        return false;
    int total = 0, missing = 0;
    for (int i = 0; i < mask.size(); ++i)
        if (mask.at(i) == QLatin1Char('1')) {
            ++total;
            missing += now.at(i) == QLatin1Char('1') ? 0 : 1;
        }
    return total > 0 && missing * 100 <= total * 3;
}

// 사용자 선을 고친 경우: 그린 뷰의 투상 선도 경계로 넣어 다시 찾음 (다른 뷰 선은 뺌). 등록 모양과 딴판이면 빈 경로
QPainterPath repickWithViewEdges(MyGraphicsScene *scene, const QRectF &box, const QList<QPointF> &picks,
                                 const QPainterPath &stored, const QString &viewId)
{
    // 사각 근처(areaRegion 이 넓혀 보는 범위)의 다른 뷰 태그
    const double grow = std::max(box.width(), box.height());
    const QList<QGraphicsItem *> near = scene->items(box.adjusted(-grow, -grow, grow, grow), Qt::IntersectsItemShape);
    QStringList others;
    for (int i = 0; i < near.size(); ++i) {
        const QString v = near.at(i)->data(MECH_VIEW_ID).toString();
        if (!v.isEmpty() && v != viewId && !others.contains(v))
            others << v;
    }
    const QPainterPath region = repickRegion(scene, box, picks, regionJson(stored), others, true, true);
    return overlapRatio(stored, region) >= 0.7 ? region : QPainterPath();
}

// 판의 측면·보조 뷰에 그린 돌기·파내기의 현재 공간 (그 뷰의 판 투상선은 경계에서 뺌)
//   숨긴 뷰는 스케치 선도 숨으므로 기록 모양을 그대로 씀
QPainterPath bossRegion(MyGraphicsScene *scene, const QMap<QString, QVariant> &pr)
{
    if (pr.value(QStringLiteral("EdgeFillet")).toBool())
        return QPainterPath();                          // 모서리 R: 스케치 공간 없음
    const QString viewId = pr.value(QStringLiteral("ViewId")).toString();
    if (viewConcealed(scene, pr.value(QStringLiteral("Host")).toString(), viewId))
        return pr.value(QStringLiteral("ConcealedGone")).toBool() ? QPainterPath() : regionFromJson(pr.value(QStringLiteral("Region")).toString());
    // 스케치를 숨긴 관통 파내기: 숨긴 선은 공간 찾기에서 빠지므로 등록 모양을 쓴다
    if (pr.value(QStringLiteral("SketchConcealed")).toBool())
        return regionFromJson(pr.value(QStringLiteral("Region")).toString());
    const QJsonArray b = QJsonDocument::fromJson(pr.value(QStringLiteral("Box")).toString().toUtf8()).array();
    const QRectF box(b.at(0).toDouble(), b.at(1).toDouble(), b.at(2).toDouble(), b.at(3).toDouble());
    QList<QPointF> picks;
    const QJsonArray pj = QJsonDocument::fromJson(pr.value(QStringLiteral("Picks")).toString().toUtf8()).array();
    for (int i = 0; i < pj.size(); ++i)
        picks << QPointF(pj.at(i).toArray().at(0).toDouble(), pj.at(i).toArray().at(1).toDouble());
    // 투상도 선을 경계로 함께 쓰는 공간 (리브 등): 사용자 선이 그대로면 등록 모양, 고쳤으면 투상 선까지 넣어 다시 찾음
    const QString mask = pr.value(QStringLiteral("SketchMask")).toString();
    if (!mask.isEmpty()) {
        const QPainterPath stored = regionFromJson(pr.value(QStringLiteral("Region")).toString());
        if (sketchIntact(scene, stored, mask))
            return stored;
        return repickWithViewEdges(scene, box, picks, stored, viewId);
    }
    // 스케치를 옮겨 고른 점이 빈 곳이 되면 도면틀 같은 엉뚱한 큰 공간이 잡히므로 등록 모양과 비교 (repickRegion)
    return repickRegion(scene, box, picks, pr.value(QStringLiteral("Region")).toString(), QStringList{viewId}, true);
}

// 회전체에 붙은 돌출(측면도에 그린 공간)의 현재 공간 (도면 좌표)
//   · 고른 점·사각·등록 모양은 등록 때 절대 좌표 → 등록 때 측면도 중심(ViewCx, ViewCy)에서 지금 중심까지 옮겨서 씀
//     (측면도와 스케치를 함께 옮겨도 따라감. 옛 기록은 중심이 없어 그대로)
//   · 경계 = 그린 측면도의 투상 선 + 사용자 선. 다른 뷰(평면도·보조 투상도·정면 구멍선·다른 부품 뷰) 선은 뺀다
//     — 그리는 중인 새 뷰 선이 아직 기록 전이어도 빠지도록 사각 근처 객체의 뷰 태그로 고름
//   · 다시 못 찾으면(고른 점이 빈 곳) 등록 모양. stale = 다시 못 찾았음
QPainterPath hostExtrudeRegion(MyGraphicsScene *scene, const QMap<QString, QVariant> &pr, const QString &viewId,
                               const QPointF &svCenter, bool *stale)
{
    QPointF shift(0.0, 0.0);
    if (pr.contains(QStringLiteral("ViewCx")))
        shift = svCenter - QPointF(pr.value(QStringLiteral("ViewCx")).toDouble(), pr.value(QStringLiteral("ViewCy")).toDouble());
    const QJsonArray b = QJsonDocument::fromJson(pr.value(QStringLiteral("Box")).toString().toUtf8()).array();
    const QRectF box =
        QRectF(b.at(0).toDouble(), b.at(1).toDouble(), b.at(2).toDouble(), b.at(3).toDouble()).translated(shift);
    QList<QPointF> picks;
    const QJsonArray pj = QJsonDocument::fromJson(pr.value(QStringLiteral("Picks")).toString().toUtf8()).array();
    for (int i = 0; i < pj.size(); ++i)
        picks << QPointF(pj.at(i).toArray().at(0).toDouble(), pj.at(i).toArray().at(1).toDouble()) + shift;
    const QPainterPath stored = regionFromJson(pr.value(QStringLiteral("Region")).toString()).translated(shift);
    // 윤곽 안쪽만 남기기: 스케치를 숨겨 두고 등록한 바깥 테두리를 그대로 씀 (측면도를 따라 옮겨짐)
    if (pr.value(QStringLiteral("KeepInside")).toBool()) {
        if (stale)
            *stale = false;
        return stored;
    }
    // 숨긴 측면도: 투상 원·스케치 선이 없으므로 기록 모양을 그대로 (숨길 때 freezeRegions 로 맞춰 둠)
    if (viewConcealed(scene, pr.value(QStringLiteral("Host")).toString(), viewId)) {
        if (stale)
            *stale = false;
        return pr.value(QStringLiteral("ConcealedGone")).toBool() ? QPainterPath() : stored;
    }
    // 사각 근처(areaRegion 과 같은 넓힘)의 다른 뷰 태그
    QStringList otherViews;
    {
        const double grow = picks.isEmpty() ? 0.0 : std::max(box.width(), box.height());
        const QList<QGraphicsItem *> near =
            scene->items(box.adjusted(-grow, -grow, grow, grow), Qt::IntersectsItemShape);
        QSet<QString> ids;
        for (int i = 0; i < near.size(); ++i) {
            const QString v = near.at(i)->data(MECH_VIEW_ID).toString();
            if (!v.isEmpty() && v != viewId)
                ids.insert(v);
        }
        for (QSet<QString>::const_iterator it = ids.constBegin(); it != ids.constEnd(); ++it)
            otherViews << *it;
    }
    QPainterPath region = repickRegion(scene, box, picks, regionJson(stored), otherViews, false);
    if (stale)
        *stale = region.isEmpty();
    if (region.isEmpty())
        region = stored;
    return region;
}

// 이 모양의 둘레를 따라 도면 선(사용자 선·그린 측면도의 투상 선)이 아직 있는가 — 둘레 표본의 60 % 이상
//   꺼진 레이어의 선도 있는 것으로 본다 (레이어를 껐다고 3D 부품이 사라지지 않게)
bool outlineStillDrawn(MyGraphicsScene *scene, const QPainterPath &region, const QString &viewId)
{
    const QList<QPolygonF> polys = region.toSubpathPolygons();
    const QList<QGraphicsItem *> items = scene->items();
    int total = 0, hit = 0;
    for (int i = 0; i < polys.size(); ++i) {
        QPainterPath one;
        one.addPolygon(polys.at(i));
        const int n = 40;
        for (int k = 0; k < n; ++k) {
            const QPointF q = one.pointAtPercent((k + 0.5) / n);
            const QRectF qr(q.x() - 0.1, q.y() - 0.1, 0.2, 0.2);
            ++total;
            for (int t = 0; t < items.size(); ++t) {
                const CadItem *ci = dynamic_cast<const CadItem *>(items.at(t));
                if (!ci || dynamic_cast<const HatchItem *>(ci))
                    continue;
                const QString v = ci->data(MECH_VIEW_ID).toString();
                if (!v.isEmpty() && v != viewId)
                    continue;                           // 다른 투상도의 선
                if (!ci->sceneBoundingRect().adjusted(-0.2, -0.2, 0.2, 0.2).intersects(qr))
                    continue;
                if (ci->mapToScene(ci->shape()).intersects(qr)) {
                    ++hit;
                    break;
                }
            }
        }
    }
    return total > 0 && hit * 10 >= total * 6;
}

// 회전체 host 의 viewId 측면도 현재 중심. 없으면 false
bool sideViewCenter(MyGraphicsScene *scene, const QString &host, const QString &viewId, QPointF &c)
{
    const QList<ProjectionView::SideViewInfo> svs = OutlineKeep::sideViews(scene, host);   // 합친 판의 측면도 포함
    for (int i = 0; i < svs.size(); ++i)
        if (svs.at(i).viewId == viewId) {
            c = svs.at(i).center;
            return true;
        }
    return false;
}

// 다른 단독 돌출들의 공간 경계 사각 (판 해석 중 부름 — resolve 를 부르지 않아 서로 되부르지 않음)
//   판 안쪽에 그린 모양이 따로 돌출된 것이면 그 섬은 판의 관통 구멍이 아님 (판 위에 올린 돌출)
QList<QRectF> otherStandaloneBoxes(MyGraphicsScene *scene, const QString &selfUuid)
{
    QList<QRectF> out;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QMap<QString, QVariant> &p = it.value().props;
        if (it.key() == selfUuid || it.value().type != QLatin1String("MechExtrude") ||
            !p.value(QStringLiteral("Standalone")).toBool() || p.value(QStringLiteral("PlateFront")).toBool())
            continue;
        const QJsonArray b = QJsonDocument::fromJson(p.value(QStringLiteral("Box")).toString().toUtf8()).array();
        const QRectF box(b.at(0).toDouble(), b.at(1).toDouble(), b.at(2).toDouble(), b.at(3).toDouble());
        QList<QPointF> picks;
        const QJsonArray pj = QJsonDocument::fromJson(p.value(QStringLiteral("Picks")).toString().toUtf8()).array();
        for (int i = 0; i < pj.size(); ++i)
            picks << QPointF(pj.at(i).toArray().at(0).toDouble(), pj.at(i).toArray().at(1).toDouble());
        QStringList views;
        const QJsonArray vj = QJsonDocument::fromJson(p.value(QStringLiteral("Views")).toString().toUtf8()).array();
        for (int i = 0; i < vj.size(); ++i)
            views << vj.at(i).toObject().value(QStringLiteral("id")).toString();
        const QPainterPath region =
            repickRegion(scene, box, picks, p.value(QStringLiteral("Region")).toString(), views, true, true);
        if (!region.isEmpty())
            out << region.boundingRect();
    }
    return out;
}

// 판(단독 돌출)의 투상도 뷰 UUID 들 — 그 선은 판·파내기 공간의 경계가 아님
QStringList plateViewIds(MyGraphicsScene *scene, const QString &plateUuid)
{
    QStringList ids;
    if (!scene || !scene->symbolRegistry()->hasSymbol(plateUuid))
        return ids;
    const QJsonArray vj = QJsonDocument::fromJson(
                              scene->symbolRegistry()->symbolInfo(plateUuid).props.value(QStringLiteral("Views")).toString().toUtf8())
                              .array();
    for (int i = 0; i < vj.size(); ++i)
        ids << vj.at(i).toObject().value(QStringLiteral("id")).toString();
    return ids;
}

// 이 판에 붙은 정면 파내기들의 공간 경계 사각 (판 해석 중 부름 — 판을 다시 해석하지 않음)
// 판 정면 파내기 스케치의 지금 공간 (없으면 빈 경로 = 스케치를 지움)
//   고른 점을 둘러싼 공간을 그대로 쓰되, 스케치를 지워 그 점이 판 전체나 다른 파내기 공간을 찾게 되면 스케치가 없는 것으로
//   본다 (예전엔 원을 지우면 판 전체가 그 깊이만큼 파였음). 사용자가 스케치를 크게 고친 것은 그대로 따라간다
QPainterPath frontCutRegion(MyGraphicsScene *scene, const QString &uuid, const QMap<QString, QVariant> &pr,
                            const QStringList &ownViews)
{
    const QJsonArray b = QJsonDocument::fromJson(pr.value(QStringLiteral("Box")).toString().toUtf8()).array();
    const QRectF box(b.at(0).toDouble(), b.at(1).toDouble(), b.at(2).toDouble(), b.at(3).toDouble());
    QList<QPointF> picks;
    const QJsonArray pj = QJsonDocument::fromJson(pr.value(QStringLiteral("Picks")).toString().toUtf8()).array();
    for (int i = 0; i < pj.size(); ++i)
        picks << QPointF(pj.at(i).toArray().at(0).toDouble(), pj.at(i).toArray().at(1).toDouble());
    const QPainterPath region = RevolveProfile::areaRegion(scene, box, picks, true, true, true, ownViews, true);
    const QString storedJson = pr.value(QStringLiteral("Region")).toString();
    const QPainterPath stored = regionFromJson(storedJson);
    if (region.isEmpty() || stored.isEmpty() || overlapRatio(stored, region) >= 0.7)
        return region;                                  // 등록 때와 거의 같음 (대부분 여기서 끝)
    // 다른 선이 스케치를 가로질러 조각난 것이면 등록 모양 쪽
    const QPainterPath again = repickRegion(scene, box, picks, storedJson, ownViews, true, true);
    if (overlapRatio(stored, again) >= 0.7)
        return again;
    const QPolygonF outer = outerRing(region);
    const QString host = pr.value(QStringLiteral("Host")).toString();
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    const QString into = all.value(host).props.value(QStringLiteral("BoolInto")).toString();
    const QString top = into.isEmpty() ? host : into;
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechExtrude") || it.key() == uuid)
            continue;
        const QMap<QString, QVariant> &p = it.value().props;
        QPainterPath other;
        if (it.key() == host || it.key() == top || p.value(QStringLiteral("BoolInto")).toString() == top)
            other = ExtrudeFeature::currentArea(scene, it.key());                 // 주인 판 묶음의 지금 공간
        else if (p.value(QStringLiteral("PlateFront")).toBool() && p.value(QStringLiteral("Host")).toString() == host)
            other = regionFromJson(p.value(QStringLiteral("Region")).toString());  // 같은 판의 다른 파내기
        if (!other.isEmpty() && sameRing(outer, outerRing(other)))
            return QPainterPath();
    }
    return region;
}

QList<QRectF> frontCutBoxes(MyGraphicsScene *scene, const QString &plateUuid, const QStringList &ownViews)
{
    QList<QRectF> out;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    // 이 판이 부품 합치기로 다른 판(A)에 합쳐진 판 B 면, A 가 주인인 정면 파내기 스케치도 이 판의 섬에서 뺀다
    //   (블록 윤곽 안 포켓의 주인은 A 인데, 스케치는 블록 공간 안에 있어 블록이 관통 구멍으로 보면 안 됨)
    const QString into = all.value(plateUuid).props.value(QStringLiteral("BoolInto")).toString();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QMap<QString, QVariant> &p = it.value().props;
        const QString host = p.value(QStringLiteral("Host")).toString();
        if (it.value().type != QLatin1String("MechExtrude") || !p.value(QStringLiteral("PlateFront")).toBool() ||
            (host != plateUuid && (into.isEmpty() || host != into)))
            continue;
        const QPainterPath region = frontCutRegion(scene, it.key(), p, ownViews);
        if (!region.isEmpty())
            out << region.boundingRect();
    }
    return out;
}

} // namespace

void ExtrudeFeature::removeSameStandalone(MyGraphicsScene *scene, QUndoStack *undo, const QPainterPath &region,
                                         bool skipBool, const QStringList &keep)
{
    if (!scene || region.isEmpty())
        return;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const QMap<QString, SymbolInfo> all = reg->allSymbols();   // 복사 (도는 중에 지움)
    const double tiny = 1e-3;
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechExtrude") || !it.value().props.value(QStringLiteral("Standalone")).toBool())
            continue;
        if (keep.contains(it.key()))
            continue;
        if (skipBool && (!it.value().props.value(QStringLiteral("Bool")).toString().isEmpty() ||
                         !it.value().props.value(QStringLiteral("BoolInto")).toString().isEmpty()))
            continue;                                   // 합친 판·합쳐진 판은 진짜 부품
        ExtrudeInfo ei;
        if (!resolve(scene, it.key(), ei))
            continue;
        QPainterPath old;
        old.setFillRule(Qt::OddEvenFill);
        for (int i = 0; i < ei.rings.size(); ++i) {
            QPolygonF pg = ei.rings.at(i);
            pg << pg.first();
            old.addPolygon(pg);
        }
        // 두 모양의 차이가 (거의) 없으면 같은 공간
        const QRectF d1 = old.subtracted(region).boundingRect();
        const QRectF d2 = region.subtracted(old).boundingRect();
        if ((d1.width() >= tiny && d1.height() >= tiny) || (d2.width() >= tiny && d2.height() >= tiny))
            continue;
        if (undo)
            undo->push(new UnregisterSymbolCommand(reg, it.key(), it.value()));
        else
            reg->unregisterSymbol(it.key());
    }
}

QString ExtrudeFeature::registerStandalone(MyGraphicsScene *scene, QUndoStack *undo, const QRectF &box,
                                           const QList<QPointF> &picks, const QPainterPath &region,
                                           const QString &name, double zStart, double depth, bool symmetric,
                                           QString *error)
{
    if (!scene || region.isEmpty()) {
        if (error)
            *error = QStringLiteral("돌출할 공간을 찾지 못했습니다.");
        return QString();
    }
    // 같은 자리에 다시 그린 경우: 지운 옛 판의 기록이 새 공간을 똑같이 찾아 겹쳐 보이므로 그 기록은 지운다 (undo 가능)
    //   지우기 전 기록을 복사해 두고, 지운 판이 합치기에 쓰였으면 아래에서 그 연결을 새 판으로 옮긴다
    const QMap<QString, SymbolInfo> before = scene->symbolRegistry()->allSymbols();
    removeSameStandalone(scene, undo, region);
    QStringList removedIds;
    for (QMap<QString, SymbolInfo>::const_iterator it = before.constBegin(); it != before.constEnd(); ++it)
        if (!scene->symbolRegistry()->hasSymbol(it.key()))
            removedIds << it.key();
    QMap<QString, QVariant> props;
    props[QStringLiteral("Name")] = name;
    props[QStringLiteral("Host")] = QString();
    props[QStringLiteral("Standalone")] = true;
    props[QStringLiteral("Box")] = QString::fromUtf8(
        QJsonDocument(QJsonArray{box.x(), box.y(), box.width(), box.height()}).toJson(QJsonDocument::Compact));
    QJsonArray pa;
    for (int i = 0; i < picks.size(); ++i)
        pa.append(QJsonArray{picks.at(i).x(), picks.at(i).y()});
    props[QStringLiteral("Picks")] = QString::fromUtf8(QJsonDocument(pa).toJson(QJsonDocument::Compact));
    props[QStringLiteral("Region")] = regionJson(region);
    props[QStringLiteral("Offset")] = zStart;
    props[QStringLiteral("Depth")] = depth;
    props[QStringLiteral("Symmetric")] = symmetric;
    props[QStringLiteral("Merge")] = false;
    const QPointF ref = region.boundingRect().topLeft();
    const QString uuid = MechPartTag::registerPart(scene, undo, nullptr, QStringLiteral("MechExtrude"), name, props,
                                                   ref, 0.0, &ref);
    if (uuid.isEmpty() && error)
        *error = QStringLiteral("부품 등록에 실패했습니다.");
    if (!uuid.isEmpty() && !removedIds.isEmpty())
        relinkBool(scene, undo, before, removedIds, uuid);
    return uuid;
}

QList<QString> ExtrudeFeature::attachedTo(MyGraphicsScene *scene, const QString &hostUuid)
{
    QList<QString> out;
    if (!scene)
        return out;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it)
        if (it.value().type == QLatin1String("MechExtrude") &&
            it.value().props.value(QStringLiteral("Host")).toString() == hostUuid)
            out << it.key();
    return out;
}

QPainterPath ExtrudeFeature::currentArea(MyGraphicsScene *scene, const QString &uuid)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(uuid))
        return QPainterPath();
    // 판(돌출) 기록만 — 부품 합치기의 B 가 배치(MechPlacement)인 경우 등은 공간이 없음
    if (scene->symbolRegistry()->symbolInfo(uuid).type != QLatin1String("MechExtrude"))
        return QPainterPath();
    const QMap<QString, QVariant> pr = scene->symbolRegistry()->symbolInfo(uuid).props;
    const QString host = pr.value(QStringLiteral("Host")).toString();
    const QString viewId = pr.value(QStringLiteral("ViewId")).toString();
    const bool plateBoss = pr.value(QStringLiteral("PlateBoss")).toBool();
    const bool plateFront = pr.value(QStringLiteral("PlateFront")).toBool();
    const bool standalone = pr.value(QStringLiteral("Standalone")).toBool();
    if (!plateBoss && !plateFront && !standalone) {     // 회전체 측면도
        QPointF c;
        if (!sideViewCenter(scene, host, viewId, c))
            return QPainterPath();
        return hostExtrudeRegion(scene, pr, viewId, c, nullptr);
    }
    const QJsonArray b = QJsonDocument::fromJson(pr.value(QStringLiteral("Box")).toString().toUtf8()).array();
    const QRectF box(b.at(0).toDouble(), b.at(1).toDouble(), b.at(2).toDouble(), b.at(3).toDouble());
    QList<QPointF> picks;
    const QJsonArray pj = QJsonDocument::fromJson(pr.value(QStringLiteral("Picks")).toString().toUtf8()).array();
    for (int i = 0; i < pj.size(); ++i)
        picks << QPointF(pj.at(i).toArray().at(0).toDouble(), pj.at(i).toArray().at(1).toDouble());
    if (plateBoss)
        return bossRegion(scene, pr);                   // (모서리 R 은 빈 공간)
    if (standalone && sketchOff(scene, pr))
        return regionFromJson(pr.value(QStringLiteral("Region")).toString());   // 스케치 선을 끈 합친 판
    // 경계로 치지 않는 뷰 (resolve 와 같은 규칙)
    const QStringList own = plateViewIds(scene, plateFront ? host : uuid);
    if (plateFront)
        return frontCutRegion(scene, uuid, pr, own);
    return repickRegion(scene, box, picks, pr.value(QStringLiteral("Region")).toString(), own, true,
                        standalone && !plateFront);     // 판은 엄격하게 (resolve 와 같은 규칙)
}

void ExtrudeFeature::refreshViewEdgeRegions(MyGraphicsScene *scene, QUndoStack *undo, const QString &host)
{
    if (!scene)
        return;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const QList<QString> ids = attachedTo(scene, host);
    for (int i = 0; i < ids.size(); ++i) {
        const SymbolInfo oldInfo = reg->symbolInfo(ids.at(i));
        const QString mask = oldInfo.props.value(QStringLiteral("SketchMask")).toString();
        if (mask.isEmpty() || viewConcealed(scene, host, oldInfo.props.value(QStringLiteral("ViewId")).toString()))
            continue;
        const QPainterPath stored = regionFromJson(oldInfo.props.value(QStringLiteral("Region")).toString());
        if (sketchIntact(scene, stored, mask))
            continue;                                   // 사용자 선이 그대로 — 등록 모양을 계속 씀
        const QPainterPath region = bossRegion(scene, oldInfo.props);
        if (region.isEmpty())
            continue;                                   // 스케치를 지움 — 돌기도 없어짐 (선을 되살리면 다시 나타남)
        SymbolInfo info = oldInfo;
        info.props[QStringLiteral("Region")] = regionJson(region);
        info.props[QStringLiteral("SketchMask")] = sketchMask(scene, region);
        if (undo)
            undo->push(new UpdateRegistryCommand(reg, ids.at(i), oldInfo, info));
        else
            reg->registerSymbol(ids.at(i), info);
    }
}

void ExtrudeFeature::freezeRegions(MyGraphicsScene *scene, QUndoStack *undo, const QString &host, const QString &viewId)
{
    if (!scene)
        return;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    // 기록(Region)만 바꾸고 도면은 그대로이므로 단면·판 모양 계산은 한 번만 (속도, 2026-12-28)
    PartPathsCache pathsCache(scene);
    PartPlacement::CacheScope plateCache(scene);
    const QList<QString> ids = attachedTo(scene, host);
    for (int i = 0; i < ids.size(); ++i) {
        const SymbolInfo oldInfo = reg->symbolInfo(ids.at(i));
        ExtrudeInfo ei;
        if (oldInfo.props.value(QStringLiteral("ViewId")).toString() != viewId)
            continue;
        // 스케치를 지워 지금 없는 것은 숨긴 동안에도 없는 것으로 표시 (기록 모양으로 되살아나지 않게)
        const bool gone = !resolve(scene, ids.at(i), ei);
        const QPainterPath region = gone ? QPainterPath() : currentArea(scene, ids.at(i));
        SymbolInfo info = oldInfo;
        if (gone)
            info.props[QStringLiteral("ConcealedGone")] = true;
        else
            info.props.remove(QStringLiteral("ConcealedGone"));
        if (!region.isEmpty()) {
            info.props[QStringLiteral("Region")] = regionJson(region);
            if (info.props.contains(QStringLiteral("SketchMask")))   // 둘레 표본은 모양과 짝이므로 함께 다시 만듦
                info.props[QStringLiteral("SketchMask")] = sketchMask(scene, region);
        }
        // 측면도가 옮겨졌으면 사각·고른 점·등록 중심도 지금 자리로
        QPointF c;
        if (!gone && info.props.contains(QStringLiteral("ViewCx")) && sideViewCenter(scene, host, viewId, c)) {
            const QPointF d = c - QPointF(info.props.value(QStringLiteral("ViewCx")).toDouble(),
                                          info.props.value(QStringLiteral("ViewCy")).toDouble());
            const QJsonArray b = QJsonDocument::fromJson(info.props.value(QStringLiteral("Box")).toString().toUtf8()).array();
            info.props[QStringLiteral("Box")] = QString::fromUtf8(
                QJsonDocument(QJsonArray{b.at(0).toDouble() + d.x(), b.at(1).toDouble() + d.y(), b.at(2).toDouble(),
                                         b.at(3).toDouble()})
                    .toJson(QJsonDocument::Compact));
            const QJsonArray pj = QJsonDocument::fromJson(info.props.value(QStringLiteral("Picks")).toString().toUtf8()).array();
            QJsonArray np;
            for (int k = 0; k < pj.size(); ++k)
                np.append(QJsonArray{pj.at(k).toArray().at(0).toDouble() + d.x(), pj.at(k).toArray().at(1).toDouble() + d.y()});
            info.props[QStringLiteral("Picks")] = QString::fromUtf8(QJsonDocument(np).toJson(QJsonDocument::Compact));
            info.props[QStringLiteral("ViewCx")] = c.x();
            info.props[QStringLiteral("ViewCy")] = c.y();
        }
        if (undo)
            undo->push(new UpdateRegistryCommand(reg, ids.at(i), oldInfo, info));
        else
            reg->registerSymbol(ids.at(i), info);
    }
}

namespace {
// 도형 ci 가 공간 윤곽 polys 위에 놓인 선인가 (표본의 절반 이상)
bool liesOnOutline(const CadItem *ci, const QList<QPolygonF> &polys, double tol)
{
    const QPainterPath path = ci->sceneTransform().map(ci->geometryPath());
    if (path.isEmpty() || path.length() < 1e-9)
        return false;
    const int n = 20;
    int hit = 0;
    for (int s = 0; s < n; ++s) {
        const QPointF q = path.pointAtPercent((s + 0.5) / n);
        bool on = false;
        for (int p = 0; p < polys.size() && !on; ++p)
            for (int k = 0; k + 1 < polys.at(p).size() && !on; ++k) {
                const QPointF a = polys.at(p).at(k), d = polys.at(p).at(k + 1) - a;
                const double l2 = d.x() * d.x() + d.y() * d.y();
                const double t = l2 < 1e-12 ? 0.0 : qBound(0.0, ((q - a).x() * d.x() + (q - a).y() * d.y()) / l2, 1.0);
                on = QLineF(q, a + d * t).length() <= tol;
            }
        hit += on ? 1 : 0;
    }
    return hit * 2 >= n;
}

// 윤곽 위에 놓인 사용자 선(투상도 선·해칭·구멍·중심선 제외)을 out 에 모음
void collectSketch(const QList<QGraphicsItem *> &items, const QPainterPath &region, QSet<QGraphicsItem *> &out)
{
    if (region.isEmpty())
        return;
    const QRectF rb = region.boundingRect();
    const double tol = std::max(0.05, 0.002 * std::max(rb.width(), rb.height()));
    const QRectF nearBox = rb.adjusted(-tol, -tol, tol, tol);
    QList<QPolygonF> polys = region.toSubpathPolygons();
    for (int i = 0; i < polys.size(); ++i)
        if (!polys.at(i).isEmpty() && !polys.at(i).isClosed())
            polys[i] << polys.at(i).first();
    for (int i = 0; i < items.size(); ++i) {
        const CadItem *ci = dynamic_cast<const CadItem *>(items.at(i));
        if (!ci || dynamic_cast<const HatchItem *>(ci) || !ci->data(MECH_VIEW_ID).toString().isEmpty() ||
            !ci->data(HOLE_DATA_GROUP_ID).toString().isEmpty() || !ci->data(HOLE_SECTION_GROUP_ID).toString().isEmpty())
            continue;
        if (ci->sceneBoundingRect().adjusted(-tol, -tol, tol, tol).intersects(nearBox) && liesOnOutline(ci, polys, tol))
            out.insert(items.at(i));
    }
}
} // namespace

namespace {
// 기록의 사각·고른 점·모양을 d 만큼 옮김
void shiftRecord(SymbolInfo &info, const QPointF &d)
{
    const QJsonArray b = QJsonDocument::fromJson(info.props.value(QStringLiteral("Box")).toString().toUtf8()).array();
    info.props[QStringLiteral("Box")] = QString::fromUtf8(
        QJsonDocument(QJsonArray{b.at(0).toDouble() + d.x(), b.at(1).toDouble() + d.y(), b.at(2).toDouble(), b.at(3).toDouble()})
            .toJson(QJsonDocument::Compact));
    const QJsonArray pj = QJsonDocument::fromJson(info.props.value(QStringLiteral("Picks")).toString().toUtf8()).array();
    QJsonArray np;
    for (int k = 0; k < pj.size(); ++k)
        np.append(QJsonArray{pj.at(k).toArray().at(0).toDouble() + d.x(), pj.at(k).toArray().at(1).toDouble() + d.y()});
    info.props[QStringLiteral("Picks")] = QString::fromUtf8(QJsonDocument(np).toJson(QJsonDocument::Compact));
    info.props[QStringLiteral("Region")] =
        regionJson(regionFromJson(info.props.value(QStringLiteral("Region")).toString()).translated(d));
    BoreChamfer::shift(info, d);                        // 구멍 면 모따기·구멍 모서리 R·C 의 자리도
}

// 공간(영역) 방식으로 만든 단면 회전체인가
bool isAreaRevolve(const SymbolInfo &info)
{
    return info.type == QLatin1String("MechRevolve") &&
           info.props.value(QStringLiteral("Source")).toString() == QLatin1String("area");
}

// 가장 큰 고리만 (바깥 윤곽)
QPainterPath outerLoop(const QPainterPath &region)
{
    QPainterPath out;
    double best = -1.0;
    const QList<QPolygonF> polys = region.toSubpathPolygons();
    for (int i = 0; i < polys.size(); ++i)
        if (std::fabs(ringArea(polys.at(i))) > best) {
            best = std::fabs(ringArea(polys.at(i)));
            out = QPainterPath();
            out.addPolygon(polys.at(i));
        }
    return out;
}
} // namespace

namespace {
// 돌출 기록이 반쪽 보기 중인 투상도에 그린 것이면 그 자름선
bool halfCutOf(MyGraphicsScene *scene, const SymbolInfo &info, HalfView::Cut &cut)
{
    const QString viewId = info.props.value(QStringLiteral("ViewId")).toString();
    const QString host = info.props.value(QStringLiteral("Host")).toString();
    return info.type == QLatin1String("MechExtrude") && !viewId.isEmpty() && scene->symbolRegistry()->hasSymbol(host) &&
           HalfView::cutOf(scene, host, viewId, cut);
}

// 도형이 대칭선의 숨는 쪽에 통째로 있는가 (선은 두 끝점, 그 밖은 경계 사각의 네 모서리로 판정)
bool onHiddenSide(const HalfView::Cut &cut, const QGraphicsItem *gi)
{
    const CadItem *ci = dynamic_cast<const CadItem *>(gi);
    if (!ci)
        return false;
    const QRectF r = gi->sceneTransform().mapRect(ci->geometryPath().boundingRect());
    const QPointF c[4] = {r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft()};
    double lo = 0.0;
    for (int i = 0; i < 4; ++i) {
        const double f = cut.f(c[i]);
        if (f > 1e-3)
            return false;                               // 남는 쪽으로 나옴
        lo = std::min(lo, f);
    }
    return lo < -1e-3;                                  // 대칭선 위에 놓인 선은 숨기지 않음
}
} // namespace

QMap<QString, QPointF> ExtrudeFeature::sketchesMovedBy(MyGraphicsScene *scene, const QSet<QGraphicsItem *> &moved)
{
    QMap<QString, QPointF> out;
    if (!scene || moved.isEmpty())
        return out;
    const QList<QGraphicsItem *> items = scene->items();
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QMap<QString, QVariant> &p = it.value().props;
        // (예전엔 resolve 로 한 번, currentArea 로 또 한 번 공간을 찾아 기록마다 두 배로 느렸음 — currentArea 하나로 충분:
        //  공간을 못 찾으면 빈 경로라 아래에서 건너뜀)
        if (it.value().type != QLatin1String("MechExtrude"))
            continue;
        const QString host = p.value(QStringLiteral("Host")).toString(), viewId = p.value(QStringLiteral("ViewId")).toString();
        if (viewConcealed(scene, host, viewId))
            continue;                                   // 숨긴 스케치는 선택되지 않음
        if (p.value(QStringLiteral("SketchConcealed")).toBool())
            continue;                                   // 숨긴 스케치 (outlinesMovedBy 가 처리)
        if (p.value(QStringLiteral("KeepInside")).toBool())
            continue;                                   // 윤곽 안쪽만 남기기는 측면도만 따라감 (OutlineKeep::syncSketch)
        // 빠른 거르기: 기록의 고른 사각 근처에 옮긴 객체가 하나도 없으면 스케치가 옮겨졌을 리 없음
        {
            const QJsonArray b = QJsonDocument::fromJson(p.value(QStringLiteral("Box")).toString().toUtf8()).array();
            if (b.size() == 4) {
                const QRectF box = QRectF(b.at(0).toDouble(), b.at(1).toDouble(), b.at(2).toDouble(), b.at(3).toDouble())
                                       .normalized().adjusted(-1.0, -1.0, 1.0, 1.0);
                bool near = false;
                // 수평·수직 선은 경계 사각의 높이·폭이 0 이라 intersects 가 항상 거짓 → 조금 넓혀서 비교
                for (QSet<QGraphicsItem *>::const_iterator m = moved.constBegin(); m != moved.constEnd() && !near; ++m)
                    near = box.intersects((*m)->sceneBoundingRect().adjusted(-0.5, -0.5, 0.5, 0.5));
                if (!near)
                    continue;
            }
        }
        QSet<QGraphicsItem *> sketch;
        collectSketch(items, outerLoop(currentArea(scene, it.key())), sketch);
        if (sketch.isEmpty() || !moved.contains(sketch))
            continue;
        QPointF c;
        sideViewCenter(scene, host, viewId, c);
        out.insert(it.key(), c);
    }
    return out;
}

namespace {
// 돌출·파내기 기록 uuid 의 지금 모양을 담음 (복사용). 고리 중 with 의 선이 놓인 것만 — 안쪽 구멍을 빼고 복사하면 막힌 모양.
//   단독 판·대칭 짝·모서리 R 은 false
bool snapshotSketch(MyGraphicsScene *scene, const QString &uuid, const QSet<QGraphicsItem *> &with,
                    ExtrudeFeature::SketchCopy &out)
{
    const SymbolInfo info = scene->symbolRegistry()->symbolInfo(uuid);
    const QMap<QString, QVariant> &p = info.props;
    if (info.type != QLatin1String("MechExtrude") || p.value(QStringLiteral("Standalone")).toBool() ||
        p.value(QStringLiteral("EdgeFillet")).toBool() || p.value(QStringLiteral("KeepInside")).toBool() ||
        !p.value(QStringLiteral("SymMirror")).toString().isEmpty())
        return false;
    const QPainterPath area = ExtrudeFeature::currentArea(scene, uuid);
    if (area.isEmpty())
        return false;
    const QList<QPolygonF> polys = area.toSubpathPolygons();
    int outer = -1;
    for (int i = 0; i < polys.size(); ++i)
        if (outer < 0 || std::fabs(ringArea(polys.at(i))) > std::fabs(ringArea(polys.at(outer))))
            outer = i;
    const QList<QGraphicsItem *> items = with.values();
    out.region = QPainterPath();
    out.region.setFillRule(area.fillRule());
    for (int i = 0; i < polys.size(); ++i) {
        QPainterPath one;
        one.addPolygon(polys.at(i));
        one.closeSubpath();
        QSet<QGraphicsItem *> sk;
        if (i != outer)
            collectSketch(items, one, sk);
        if (i == outer || !sk.isEmpty())
            out.region.addPath(one);
    }
    // 회전체 측면도 기록의 사각·고른 점은 등록 때 측면도 중심 기준 → 지금 자리로
    QPointF shift(0.0, 0.0), c;
    if (p.contains(QStringLiteral("ViewCx")) &&
        sideViewCenter(scene, p.value(QStringLiteral("Host")).toString(), p.value(QStringLiteral("ViewId")).toString(), c))
        shift = c - QPointF(p.value(QStringLiteral("ViewCx")).toDouble(), p.value(QStringLiteral("ViewCy")).toDouble());
    const QJsonArray b = QJsonDocument::fromJson(p.value(QStringLiteral("Box")).toString().toUtf8()).array();
    out.box = QRectF(b.at(0).toDouble(), b.at(1).toDouble(), b.at(2).toDouble(), b.at(3).toDouble()).translated(shift);
    out.picks.clear();
    const QJsonArray pj = QJsonDocument::fromJson(p.value(QStringLiteral("Picks")).toString().toUtf8()).array();
    for (int i = 0; i < pj.size(); ++i)
        out.picks << QPointF(pj.at(i).toArray().at(0).toDouble(), pj.at(i).toArray().at(1).toDouble()) + shift;
    out.uuid = uuid;
    return true;
}
} // namespace

QSet<QGraphicsItem *> ExtrudeFeature::sketchItemsOf(MyGraphicsScene *scene, const QString &uuid)
{
    QSet<QGraphicsItem *> out;
    if (scene)
        collectSketch(scene->items(), currentArea(scene, uuid), out);
    return out;
}

QSet<QGraphicsItem *> ExtrudeFeature::sharedSketchLines(MyGraphicsScene *scene, const QSet<QGraphicsItem *> &moved)
{
    QSet<QGraphicsItem *> out;
    if (!scene || moved.isEmpty())
        return out;
    // 같이 쓰는 선 = 통째로 옮기는 판의 경계(whole) 이면서 남는 판의 경계(left)인 선
    //   (판 하나의 변 하나만 일부러 옮길 때는 복사본을 남기지 않음)
    QSet<QGraphicsItem *> whole, left;
    const QList<QGraphicsItem *> items = scene->items();
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QMap<QString, QVariant> &p = it.value().props;
        if (it.value().type != QLatin1String("MechExtrude"))
            continue;
        if (viewConcealed(scene, p.value(QStringLiteral("Host")).toString(), p.value(QStringLiteral("ViewId")).toString()))
            continue;                                   // 숨긴 스케치는 선택되지 않음
        if (p.value(QStringLiteral("Standalone")).toBool() && sketchOff(scene, p))
            continue;                                   // 스케치를 끈 판은 기록 모양을 씀 (선과 무관)
        QSet<QGraphicsItem *> sketch;
        collectSketch(items, outerLoop(currentArea(scene, it.key())), sketch);
        if (sketch.isEmpty())
            continue;
        if (moved.contains(sketch)) {
            whole.unite(sketch);                        // 이 판 스케치를 통째로 옮김 → 판이 따라감
            continue;
        }
        for (QSet<QGraphicsItem *>::const_iterator s = sketch.constBegin(); s != sketch.constEnd(); ++s)
            if (moved.contains(*s))
                left.insert(*s);                        // 남는 판의 경계 선인데 옮겨짐
    }
    for (QSet<QGraphicsItem *>::const_iterator s = left.constBegin(); s != left.constEnd(); ++s)
        if (whole.contains(*s))
            out.insert(*s);
    return out;
}

void ExtrudeFeature::outlinesMovedBy(MyGraphicsScene *scene, const QSet<QGraphicsItem *> &moved,
                                     QMap<QString, QPointF> &records, QSet<QGraphicsItem *> &extra)
{
    if (!scene || moved.isEmpty())
        return;
    // 윤곽으로 깎인 정면 단면을 통째로 옮기면 숨긴 원래 단면 선·해칭도 함께 (2026-12-27)
    extra.unite(OutlineKeep::sectionMovedWith(scene, moved));
    // 공간 방식 단면 회전체: 단면 테두리 선을 모두 옮기면(숨긴 단면 포함) 기록(축·고른 공간·기준점)도 따라감 (2026-12-27)
    //   예전엔 선만 옮겨지고 축은 옛 자리에 남아, 측면도 중심과 3D 구멍 위치가 어긋났음. 해칭 방식은 해칭이 기준점이라 저절로 따라감
    {
        const QList<QGraphicsItem *> gis = scene->items();
        const QMap<QString, SymbolInfo> &syms = scene->symbolRegistry()->allSymbols();
        for (QMap<QString, SymbolInfo>::const_iterator it = syms.constBegin(); it != syms.constEnd(); ++it) {
            if (!isAreaRevolve(it.value()))
                continue;
            QList<QPainterPath> paths;
            QPointF ref;
            if (!RevolveProfile::partPaths(scene, it.key(), paths, ref) || paths.isEmpty())
                continue;
            QSet<QGraphicsItem *> sk;
            collectSketch(gis, paths.first(), sk);
            bool all = !sk.isEmpty();
            for (QSet<QGraphicsItem *>::const_iterator s = sk.constBegin(); s != sk.constEnd() && all; ++s)
                all = moved.contains(*s) || extra.contains(*s);
            if (!all)
                continue;
            records.insert(it.key(), QPointF());
            // 측면도도 같은 만큼 따라가므로, 거기 얹은 사용자 선(돌출·파내기 스케치, 피치원) 중 고르지 않은 것도 함께
            extra.unite(HalfView::userItemsOn(scene, it.key()).subtract(moved));
        }
    }
    const QList<QGraphicsItem *> items = scene->items();
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechExtrude") ||
            !it.value().props.value(QStringLiteral("SketchHidden")).toBool())
            continue;
        // 결과 외형선 (BoolMenu::drawOutline 이 붙이는 태그 — booltool.cpp outlineTag 와 같은 규칙)
        const QString tag = QStringLiteral("boolout:") + it.key();
        bool any = false, allMoved = true;
        for (int i = 0; i < items.size() && allMoved; ++i) {
            if (items.at(i)->data(MECH_VIEW_ID).toString() != tag)
                continue;
            any = true;
            allMoved = moved.contains(items.at(i));
        }
        if (!any || !allMoved)
            continue;                                   // 외형선 일부만 옮김 → 판은 그대로
        // A 와 그 B 들 (스케치를 끈 동안은 기록 모양 Region 을 쓰므로 기록을 옮기면 3D·투상도가 따라감)
        QStringList group{it.key()};
        for (QMap<QString, SymbolInfo>::const_iterator jt = all.constBegin(); jt != all.constEnd(); ++jt)
            if (jt.value().type == QLatin1String("MechExtrude") &&
                jt.value().props.value(QStringLiteral("BoolInto")).toString() == it.key())
                group << jt.key();
        for (int g = 0; g < group.size(); ++g) {
            if (!records.contains(group.at(g)))
                records.insert(group.at(g), QPointF());  // 단독 판은 측면도 중심 없음
            // 숨긴 스케치 선 (기록 모양 위의 사용자 선)
            QSet<QGraphicsItem *> sk;
            collectSketch(items, currentArea(scene, group.at(g)), sk);
            for (QSet<QGraphicsItem *>::const_iterator s = sk.constBegin(); s != sk.constEnd(); ++s)
                if (!moved.contains(*s))
                    extra.insert(*s);
        }
    }

    // 반쪽 보기로 숨긴 스케치 선 (2026-12-25): 선택되지 않으므로, 그 투상도를 통째로(보이는 스케치 선까지) 옮기면
    //   숨긴 선과 돌출 기록도 함께 옮긴다. 보이는 선만 조금 고치는 이동은 예전처럼 스케치 고치기로 봄
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        HalfView::Cut cut;
        // 이미 따라가기로 정해진 기록이어도 볼 것 — sketchesMovedBy 는 가장 큰 고리만 봐서, 리브 두 짝 중 보이는 쪽만
        //   옮겨도 기록이 들어온다 (숨긴 짝을 안 옮기면 리브가 없어짐)
        if (!halfCutOf(scene, it.value(), cut))
            continue;
        const QString host = it.value().props.value(QStringLiteral("Host")).toString();
        const QString viewId = it.value().props.value(QStringLiteral("ViewId")).toString();
        bool any = false, allMoved = true;
        for (int i = 0; i < items.size() && allMoved; ++i) {
            if (items.at(i)->data(MECH_VIEW_ID).toString() != viewId)
                continue;
            if (moved.contains(items.at(i)))
                any = true;
            else
                allMoved = HalfView::isSymbolLine(cut, items.at(i));   // 대칭 기호는 창 선택에서 빠질 수 있음
        }
        if (!any || !allMoved)
            continue;
        QSet<QGraphicsItem *> sk, hidden;
        collectSketch(items, currentArea(scene, it.key()), sk);
        for (QSet<QGraphicsItem *>::const_iterator s = sk.constBegin(); s != sk.constEnd() && allMoved; ++s) {
            if ((*s)->data(MECH_HALF_SKETCH).toBool())
                hidden.insert(*s);
            else
                allMoved = moved.contains(*s);
        }
        if (!allMoved || hidden.isEmpty())
            continue;
        QPointF c;
        sideViewCenter(scene, host, viewId, c);
        if (!records.contains(it.key()))
            records.insert(it.key(), c);
        extra.unite(hidden);
    }

    // 스케치를 숨긴 관통 파내기 (SketchConcealed): 숨긴 선은 선택되지 않아 같이 옮겨지지 않으므로,
    //   그 파내기를 그린 투상도의 선이 모두 옮겨지면 기록(사각·고른 점·등록 모양)과 숨긴 스케치 선도 함께 옮긴다
    //   (전체를 MOVE 하면 파내기만 옛 자리에 남아 투상도·3D 가 어긋났음, 2026-11-28)
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QMap<QString, QVariant> &p = it.value().props;
        if (it.value().type != QLatin1String("MechExtrude") || !p.value(QStringLiteral("SketchConcealed")).toBool())
            continue;
        const QString viewId = p.value(QStringLiteral("ViewId")).toString();
        if (viewId.isEmpty() || records.contains(it.key()))
            continue;
        bool any = false, allMoved = true;
        for (int i = 0; i < items.size() && allMoved; ++i) {
            if (items.at(i)->data(MECH_VIEW_ID).toString() != viewId)
                continue;
            any = true;
            allMoved = moved.contains(items.at(i));
        }
        if (!any || !allMoved)
            continue;                                   // 투상도 일부만 옮김 → 파내기는 그대로
        records.insert(it.key(), QPointF());
        QSet<QGraphicsItem *> sk;
        collectSketch(items, currentArea(scene, it.key()), sk);
        for (QSet<QGraphicsItem *>::const_iterator s = sk.constBegin(); s != sk.constEnd(); ++s)
            if (!moved.contains(*s))
                extra.insert(*s);
    }
}

namespace {
// 부품 part 의 기준 도형(단면 해칭 등)이 moved 안에 있는가
bool partRefMoved(const QSet<QGraphicsItem *> &moved, const QString &part)
{
    for (QSet<QGraphicsItem *>::const_iterator it = moved.constBegin(); it != moved.constEnd(); ++it) {
        QPointF ref;
        if ((*it)->data(MECH_DATA_PART_ID).toString() == part && MechPartTag::refPoint(*it, ref))
            return true;
    }
    return false;
}
} // namespace

ExtrudeFeature::ViewFollow ExtrudeFeature::viewFollowers(MyGraphicsScene *scene, const QSet<QGraphicsItem *> &moved,
                                                         QMap<QString, QPointF> &records)
{
    ViewFollow out;
    if (!scene || moved.isEmpty())
        return out;
    PartPlacement::CacheScope cache(scene);             // 읽기만 — 판 모양 계산을 한 번만
    const QList<QGraphicsItem *> items = scene->items();
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();

    // ① 해칭 방식 단면 회전체: 해칭을 옮기면 측면도가 따라감 → 거기 얹은 사용자 선도 (공간 방식은 outlinesMovedBy)
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it)
        if (it.value().type == QLatin1String("MechRevolve") && !isAreaRevolve(it.value()) && partRefMoved(moved, it.key()))
            out.items.unite(HalfView::userItemsOn(scene, it.key()));

    // 회전체 심(RevolveCore): 스케치 선이 없으므로 회전체를 옮기면 심 판을 옮긴 것으로 봄 → 배치·투상도·돌기가 따라감 (2026-12-29)
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QString src = it.value().props.value(QStringLiteral("CoreOf")).toString();
        if (!src.isEmpty() && !records.contains(it.key()) && (records.contains(src) || partRefMoved(moved, src)))
            records.insert(it.key(), QPointF());
    }

    // ② 판·합친 부품: 묶음 A 의 뷰(정면 제외)와 단면 평면
    QStringList plates;
    for (QMap<QString, QPointF>::const_iterator r = records.constBegin(); r != records.constEnd(); ++r) {
        QMap<QString, SymbolInfo>::const_iterator it = all.constFind(r.key());
        if (it != all.constEnd() && it.value().type == QLatin1String("MechExtrude") &&
            it.value().props.value(QStringLiteral("Standalone")).toBool() &&
            it.value().props.value(QStringLiteral("BoolInto")).toString().isEmpty())
            plates << r.key();
    }
    bool rigid = !plates.isEmpty();
    QSet<QString> lineTags;                             // 통째로 평행이동할 때 함께 옮길 자동 선의 태그
    QStringList prefixes;
    for (int p = 0; p < plates.size(); ++p) {
        const QString &a = plates.at(p);
        QStringList ids;
        const QMap<QString, QVariant> &ap = all.constFind(a).value().props;
        const QJsonArray views = QJsonDocument::fromJson(ap.value(QStringLiteral("Views")).toString().toUtf8()).array();
        for (int i = 0; i < views.size(); ++i) {
            const QString id = views.at(i).toObject().value(QStringLiteral("id")).toString();
            if (id.isEmpty())
                continue;
            lineTags.insert(id);
            if (views.at(i).toObject().value(QStringLiteral("kind")).toInt() != ProjectionView::Front)
                ids << id;
        }
        const QJsonArray secs = QJsonDocument::fromJson(ap.value(QStringLiteral("Sections")).toString().toUtf8()).array();
        for (int i = 0; i < secs.size(); ++i)
            ids << QStringLiteral("sect:%1:%2").arg(a, secs.at(i).toObject().value(QStringLiteral("id")).toString());
        out.viewIds << ids;
        out.items.unite(HalfView::itemsOnPlateViews(scene, a, ids));
        // 그 뷰에 그린 돌출·파내기 기록과 스케치 (숨긴 것 포함). 모서리 R 은 부품 기준이라 자리 기록이 없음
        for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
            const QMap<QString, QVariant> &q = it.value().props;
            const QString viewId = q.value(QStringLiteral("ViewId")).toString();
            if (it.value().type != QLatin1String("MechExtrude") || viewId.isEmpty() || !ids.contains(viewId) ||
                !q.contains(QStringLiteral("Box")) || q.value(QStringLiteral("KeepInside")).toBool())
                continue;
            collectSketch(items, currentArea(scene, it.key()), out.items);
            if (records.contains(it.key()))
                continue;
            QPointF c;
            sideViewCenter(scene, q.value(QStringLiteral("Host")).toString(), viewId, c);
            records.insert(it.key(), c);
        }
        lineTags.insert(QStringLiteral("boolout:") + a);
        prefixes << QStringLiteral("sect:%1:").arg(a) << QStringLiteral("sectline:%1:").arg(a);
    }

    // ②' 숨긴 투상도에 놓은 구멍 — 위의 뷰 범위는 그려진 선으로 재므로 숨긴 뷰의 구멍은 빠짐 (2026-12-30)
    {
        QStringList movedParts = records.keys();
        for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it)
            if (it.value().type == QLatin1String("MechRevolve") && !records.contains(it.key()) &&
                partRefMoved(moved, it.key()))
                movedParts << it.key();                 // 해칭 방식 회전체는 기록 없이 해칭을 따라감
        out.items.unite(ProjectionView::concealedViewHoles(scene, movedParts));
    }

    // ③ 묶음의 판과 합친 회전체가 모두 옮겨지고, 다른 배치가 없으면 모양이 그대로 → 자동 선도 옮기기만 한다
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd() && rigid; ++it) {
        const QMap<QString, QVariant> &q = it.value().props;
        const QString into = q.value(QStringLiteral("BoolInto")).toString();
        if (it.value().type == QLatin1String("MechPlacement")) {
            const QString src = q.value(QStringLiteral("Source")).toString();
            rigid = plates.contains(into) && (records.contains(src) || partRefMoved(moved, src));
            lineTags.insert(PartPlacement::tagOf(it.key()));
            const QJsonArray views = QJsonDocument::fromJson(
                scene->symbolRegistry()->symbolInfo(src).props.value(QStringLiteral("Views")).toString().toUtf8()).array();
            for (int i = 0; i < views.size(); ++i)
                lineTags.insert(views.at(i).toObject().value(QStringLiteral("id")).toString());
        } else if (plates.contains(into)) {
            rigid = records.contains(it.key());
        }
    }
    if (rigid) {
        lineTags.remove(QString());
        for (int i = 0; i < items.size(); ++i) {
            const QString tag = items.at(i)->data(MECH_VIEW_ID).toString();
            if (tag.isEmpty() || !dynamic_cast<CadItem *>(items.at(i)))
                continue;
            bool hit = lineTags.contains(tag);
            for (int k = 0; k < prefixes.size() && !hit; ++k)
                hit = tag.startsWith(prefixes.at(k));
            if (hit)
                out.items.insert(items.at(i));
        }
    }
    out.rigid = rigid;
    out.items.subtract(moved);
    return out;
}

// 부품의 투상도 선(Views 기록의 뷰 ID 태그)이 모두 moved 안에 있는가 — 그러면 투상도는 이미 함께 옮겨졌음.
//   그려진 투상도가 하나도 없으면 다시 그릴 것도 없으므로 true.
static bool partViewsAllMoved(MyGraphicsScene *scene, const QString &part, const QSet<QGraphicsItem *> &moved)
{
    if (!scene->symbolRegistry()->hasSymbol(part))
        return false;
    const QJsonArray views = QJsonDocument::fromJson(
        scene->symbolRegistry()->symbolInfo(part).props.value(QStringLiteral("Views")).toString().toUtf8()).array();
    QSet<QString> ids;
    for (int i = 0; i < views.size(); ++i)
        ids.insert(views.at(i).toObject().value(QStringLiteral("id")).toString());
    if (ids.isEmpty())
        return true;
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        const QString v = items.at(i)->data(MECH_VIEW_ID).toString();
        if (!v.isEmpty() && ids.contains(v) && !moved.contains(items.at(i)))
            return false;                               // 이 부품 투상도 선 중 안 옮긴 것이 있음
    }
    return true;
}

void ExtrudeFeature::followMove(IAppContext *ctx, MyGraphicsScene *scene, const QMap<QString, QPointF> &records,
                                const QPointF &delta, const QSet<QGraphicsItem *> *moved)
{
    if (!ctx || !scene || records.isEmpty())
        return;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    QUndoStack *undo = ctx->undoStack();
    QSet<QString> parts;
    // 공간 방식 회전체를 먼저 — 아래 돌출·파내기가 옮겨진 측면도 중심을 보고 따라가므로
    for (QMap<QString, QPointF>::const_iterator it = records.constBegin(); it != records.constEnd(); ++it) {
        if (!reg->hasSymbol(it.key()) || !isAreaRevolve(reg->symbolInfo(it.key())))
            continue;
        const SymbolInfo oldInfo = reg->symbolInfo(it.key());
        SymbolInfo info = oldInfo;
        shiftRecord(info, delta);
        // 축 시작점과 기준점을 같이 옮김 → 측면도·평면도 자리(기준점에서 잰 값)도 함께
        info.props[QStringLiteral("ox")] = oldInfo.props.value(QStringLiteral("ox")).toDouble() + delta.x();
        info.props[QStringLiteral("oy")] = oldInfo.props.value(QStringLiteral("oy")).toDouble() + delta.y();
        info.props[QStringLiteral("refX")] = oldInfo.props.value(QStringLiteral("refX")).toDouble() + delta.x();
        info.props[QStringLiteral("refY")] = oldInfo.props.value(QStringLiteral("refY")).toDouble() + delta.y();
        if (undo)
            undo->push(new UpdateRegistryCommand(reg, it.key(), oldInfo, info));
        else
            reg->registerSymbol(it.key(), info);
        parts.insert(it.key());
    }
    for (QMap<QString, QPointF>::const_iterator it = records.constBegin(); it != records.constEnd(); ++it) {
        if (!reg->hasSymbol(it.key()) || isAreaRevolve(reg->symbolInfo(it.key())))
            continue;
        const SymbolInfo oldInfo = reg->symbolInfo(it.key());
        const QString host = oldInfo.props.value(QStringLiteral("Host")).toString();
        QPointF d = delta, c;
        // 측면도가 함께 옮겨진 만큼은 등록 중심(ViewCx)으로 이미 따라감
        if (oldInfo.props.contains(QStringLiteral("ViewCx")) &&
            sideViewCenter(scene, host, oldInfo.props.value(QStringLiteral("ViewId")).toString(), c))
            d -= c - it.value();
        parts.insert(host.isEmpty() ? it.key() : host);
        if (std::hypot(d.x(), d.y()) < 1e-9)
            continue;
        SymbolInfo info = oldInfo;
        shiftRecord(info, d);
        if (undo)
            undo->push(new UpdateRegistryCommand(reg, it.key(), oldInfo, info));
        else
            reg->registerSymbol(it.key(), info);
    }
    for (QSet<QString>::const_iterator p = parts.constBegin(); p != parts.constEnd(); ++p) {
        // 부품 투상도 선이 전부 같은 만큼 함께 옮겨졌으면 다시 계산할 필요 없음 (모양·상대 위치 그대로)
        if (moved && partViewsAllMoved(scene, *p, *moved))
            continue;
        ProjectionView::regeneratePart(ctx, scene, *p);
    }
}

QString ExtrudeFeature::plateOfItem(MyGraphicsScene *scene, QGraphicsItem *item)
{
    if (!scene || !item)
        return QString();
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    // ① 판 투상도 선: 그 판의 Views 목록에 뷰 ID 가 있음
    const QString vid = item->data(MECH_VIEW_ID).toString();
    if (!vid.isEmpty()) {
        for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
            if (it.value().type != QLatin1String("MechExtrude") ||
                !it.value().props.value(QStringLiteral("Standalone")).toBool())
                continue;
            const QJsonArray vj =
                QJsonDocument::fromJson(it.value().props.value(QStringLiteral("Views")).toString().toUtf8()).array();
            for (int i = 0; i < vj.size(); ++i)
                if (vj.at(i).toObject().value(QStringLiteral("id")).toString() == vid)
                    return it.key();
        }
        return QString();
    }
    // ② 판 경계(바깥 윤곽) 위의 스케치 선 — 이동(MOVE) 따라가기와 같은 판정(collectSketch)
    const QList<QGraphicsItem *> one{item};
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechExtrude") || !it.value().props.value(QStringLiteral("Standalone")).toBool())
            continue;
        QSet<QGraphicsItem *> hit;
        collectSketch(one, outerLoop(currentArea(scene, it.key())), hit);
        if (!hit.isEmpty())
            return it.key();
    }
    return QString();
}

bool ExtrudeFeature::setPlateHeight(IAppContext *ctx, MyGraphicsScene *scene, const QString &uuid, double bottom,
                                    double thickness, QString *error)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(uuid)) {
        if (error)
            *error = QStringLiteral("판을 찾지 못했습니다.");
        return false;
    }
    if (thickness < 0.01) {
        if (error)
            *error = QStringLiteral("두께는 0.01 mm 이상이어야 합니다.");
        return false;
    }
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const SymbolInfo oldInfo = reg->symbolInfo(uuid);
    if (!oldInfo.props.value(QStringLiteral("Standalone")).toBool()) {
        if (error)
            *error = QStringLiteral("판(단독 돌출)이 아닙니다.");
        return false;
    }
    ExtrudeInfo before;
    if (!resolve(scene, uuid, before)) {
        if (error)
            *error = QStringLiteral("판의 공간을 찾지 못했습니다 (경계 선 확인).");
        return false;
    }
    // 같은 부품(부품 합치기 묶음) 안에서 이 판과 Z 범위가 같은 판 = 한 장으로 합쳐진 판 → 높이·두께를 똑같이
    QStringList coplanar;
    {
        const QString into = oldInfo.props.value(QStringLiteral("BoolInto")).toString();
        const QString root = (!into.isEmpty() && reg->hasSymbol(into)) ? into : uuid;
        const QMap<QString, SymbolInfo> &all = reg->allSymbols();
        for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
            if (it.key() == uuid || it.value().type != QLatin1String("MechExtrude") ||
                !it.value().props.value(QStringLiteral("Standalone")).toBool())
                continue;
            const QString in2 = it.value().props.value(QStringLiteral("BoolInto")).toString();
            const QString r2 = (!in2.isEmpty() && reg->hasSymbol(in2)) ? in2 : it.key();
            ExtrudeInfo e2;
            if (r2 == root && resolve(scene, it.key(), e2) && std::fabs(e2.x0 - before.x0) < 1e-3 &&
                std::fabs(e2.x1 - before.x1) < 1e-3)
                coplanar << it.key();
        }
    }
    // 깊이 맞춤 중인 판: 시작 높이는 맞춤이 정함 → 두께만 바꾸고 새 Z 범위는 맞춤으로 계산
    DepthAlign align;
    const bool aligned = depthAlign(scene, uuid, align);
    double newTop = bottom + thickness;
    if (aligned) {
        double z0 = 0.0, z1 = 0.0;
        if (alignedRange(scene, align.host, align.mode, align.dist, thickness, z0, z1)) {
            bottom = z0;
            newTop = z1;
        }
    }
    // 위에 쌓인 판들: 바꾸기 전 모양으로 찾아 둔다 (윗면 변화량만큼 함께 옮김)
    const double delta = newTop - before.x1;
    QStringList stacked;
    if (std::fabs(delta) > 1e-9) {
        const QStringList seeds = QStringList{uuid} + coplanar;
        for (int s = 0; s < seeds.size(); ++s) {
            const QStringList up = platesStackedOn(scene, seeds.at(s));
            for (int k = 0; k < up.size(); ++k)
                if (!seeds.contains(up.at(k)) && !stacked.contains(up.at(k)))
                    stacked << up.at(k);
        }
    }

    QUndoStack *undo = ctx ? ctx->undoStack() : nullptr;
    if (undo)
        undo->beginMacro(QStringLiteral("판 높이"));
    SymbolInfo info = oldInfo;
    info.props[QStringLiteral("Offset")] = bottom;      // 시작 높이 = 밑면
    info.props[QStringLiteral("Depth")] = thickness;
    info.props[QStringLiteral("Symmetric")] = false;    // 가운데 대칭 기록은 밑면 기준으로 바꿔 저장
    if (undo)
        undo->push(new UpdateRegistryCommand(reg, uuid, oldInfo, info));
    else
        reg->registerSymbol(uuid, info);
    // 한 장으로 합쳐진 판: 높이·두께를 똑같이
    for (int i = 0; i < coplanar.size(); ++i) {
        const SymbolInfo co = reg->symbolInfo(coplanar.at(i));
        SymbolInfo cn = co;
        cn.props[QStringLiteral("Offset")] = bottom;
        cn.props[QStringLiteral("Depth")] = thickness;
        cn.props[QStringLiteral("Symmetric")] = false;
        if (undo)
            undo->push(new UpdateRegistryCommand(reg, coplanar.at(i), co, cn));
        else
            reg->registerSymbol(coplanar.at(i), cn);
    }
    // 위에 쌓인 판: 시작 높이(Offset)만 delta 만큼 (두께·대칭 여부 그대로 — 대칭이면 가운데가 옮겨져 같은 결과)
    for (int i = 0; i < stacked.size(); ++i) {
        const SymbolInfo so = reg->symbolInfo(stacked.at(i));
        SymbolInfo sn = so;
        sn.props[QStringLiteral("Offset")] = so.props.value(QStringLiteral("Offset")).toDouble() + delta;
        if (undo)
            undo->push(new UpdateRegistryCommand(reg, stacked.at(i), so, sn));
        else
            reg->registerSymbol(stacked.at(i), sn);
    }
    // 판들의 투상도·붙은 돌기·파내기 다시 만들기
    ProjectionView::regeneratePart(ctx, scene, uuid);
    for (int i = 0; i < coplanar.size(); ++i)
        ProjectionView::regeneratePart(ctx, scene, coplanar.at(i));
    for (int i = 0; i < stacked.size(); ++i)
        ProjectionView::regeneratePart(ctx, scene, stacked.at(i));
    // 이 판(·같이 바뀐 판)에 깊이를 맞춘 판들도 Z 가 바뀜 → 다시 그림
    {
        QStringList done = QStringList{uuid} + coplanar + stacked;
        for (int s = 0; s < done.size(); ++s) {
            const QStringList deps = alignedDependents(scene, done.at(s));
            for (int k = 0; k < deps.size(); ++k)
                if (!done.contains(deps.at(k))) {
                    done << deps.at(k);
                    ProjectionView::regeneratePart(ctx, scene, deps.at(k));
                }
        }
    }
    if (undo)
        undo->endMacro();
    return true;
}

bool ExtrudeFeature::depthAlign(MyGraphicsScene *scene, const QString &uuid, DepthAlign &out)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(uuid))
        return false;
    const QMap<QString, QVariant> &p = scene->symbolRegistry()->symbolInfo(uuid).props;
    out.host = p.value(QStringLiteral("AlignTo")).toString();
    if (out.host.isEmpty() || !scene->symbolRegistry()->hasSymbol(out.host))
        return false;
    out.mode = p.value(QStringLiteral("AlignMode"), QStringLiteral("center")).toString();
    out.dist = p.value(QStringLiteral("AlignDist")).toDouble();
    return true;
}

bool ExtrudeFeature::alignedRange(MyGraphicsScene *scene, const QString &host, const QString &mode, double dist,
                                  double depth, double &z0, double &z1)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(host) || g_alignDepth > 8)
        return false;
    const QMap<QString, QVariant> hp = scene->symbolRegistry()->symbolInfo(host).props;
    if (!hp.value(QStringLiteral("Standalone")).toBool())
        return false;
    double h0 = 0.0, h1 = 0.0;
    ++g_alignDepth;
    zRangeAligned(scene, hp, h0, h1);                   // 기준 판도 맞춤일 수 있음 (사슬)
    // 기준 판이 합친 부품 A 면 합친 판 B 들까지 포함한 전체 깊이 (사용자 요청 2026-11-29: 합친 부품은 한 덩어리)
    if (g_groupExtend == 0) {
        ++g_groupExtend;
        const QMap<QString, SymbolInfo> &recs = scene->symbolRegistry()->allSymbols();
        for (QMap<QString, SymbolInfo>::const_iterator it = recs.constBegin(); it != recs.constEnd(); ++it) {
            if (it.value().type != QLatin1String("MechExtrude") ||
                it.value().props.value(QStringLiteral("BoolInto")).toString() != host)
                continue;
            ExtrudeInfo bi;
            if (resolve(scene, it.key(), bi) && bi.boolRole == ExtrudeInfo::BoolMerged) {
                h0 = std::min(h0, bi.x0);
                h1 = std::max(h1, bi.x1);
            }
        }
        --g_groupExtend;
    }
    --g_alignDepth;
    if (mode == QLatin1String("front")) {               // 앞면(+Z, 보는 쪽) 맞춤
        z1 = h1;
        z0 = h1 - depth;
    } else if (mode == QLatin1String("back")) {         // 뒷면(−Z) 맞춤
        z0 = h0;
        z1 = h0 + depth;
    } else if (mode == QLatin1String("offset")) {       // 앞면에서 안쪽으로 dist
        z1 = h1 - dist;
        z0 = z1 - depth;
    } else {                                            // 가운데 맞춤
        const double c = 0.5 * (h0 + h1);
        z0 = c - depth * 0.5;
        z1 = c + depth * 0.5;
    }
    return true;
}

QStringList ExtrudeFeature::alignedDependents(MyGraphicsScene *scene, const QString &uuid)
{
    QStringList out;
    if (!scene)
        return out;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    QStringList queue{uuid};
    while (!queue.isEmpty() && out.size() < 200) {
        const QString cur = queue.takeFirst();
        for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
            if (it.value().type != QLatin1String("MechExtrude") || it.key() == uuid || out.contains(it.key()))
                continue;
            if (it.value().props.value(QStringLiteral("AlignTo")).toString() == cur) {
                out << it.key();
                queue << it.key();
            }
        }
    }
    return out;
}

QString ExtrudeFeature::alignModeLabel(const QString &mode, double dist)
{
    if (mode == QLatin1String("front"))
        return QStringLiteral("앞면 맞춤");
    if (mode == QLatin1String("back"))
        return QStringLiteral("뒷면 맞춤");
    if (mode == QLatin1String("offset"))
        return QStringLiteral("앞면에서 %1").arg(dist, 0, 'f', 2);
    return QStringLiteral("가운데 맞춤");
}

bool ExtrudeFeature::groupZRange(MyGraphicsScene *scene, const QString &a, double &z0, double &z1)
{
    ExtrudeInfo ei;
    if (!scene || !resolve(scene, a, ei))
        return false;
    z0 = ei.x0;
    z1 = ei.x1;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechExtrude") ||
            it.value().props.value(QStringLiteral("BoolInto")).toString() != a)
            continue;
        ExtrudeInfo bi;
        if (resolve(scene, it.key(), bi) && bi.boolRole == ExtrudeInfo::BoolMerged) {
            z0 = std::min(z0, bi.x0);
            z1 = std::max(z1, bi.x1);
        }
    }
    return true;
}

QString ExtrudeFeature::plateAt(MyGraphicsScene *scene, const QPointF &pos, double tol, const QString &exclude)
{
    if (!scene)
        return QString();
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    // 묶음(합친 부품 = A + 합친 판 B 들, 따로 있는 판 = 자기 자신)별 정면 모양을 합쳐 둠
    QMap<QString, QPainterPath> groups;
    const QMap<QString, SymbolInfo> &all = reg->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechExtrude") ||
            !it.value().props.value(QStringLiteral("Standalone")).toBool() ||
            it.value().props.value(QStringLiteral("Cut")).toBool())
            continue;
        ExtrudeInfo ei;
        if (!resolve(scene, it.key(), ei) || ei.rings.isEmpty())
            continue;
        if (ei.boolRole == ExtrudeInfo::BoolCutter || ei.boolRole == ExtrudeInfo::BoolConsumed)
            continue;                                   // 빼기·A 모양에 이미 들어간 판은 고를 대상이 아님
        const QString into = it.value().props.value(QStringLiteral("BoolInto")).toString();
        const QString g = (!into.isEmpty() && reg->hasSymbol(into)) ? into : it.key();
        if (g == exclude || it.key() == exclude)
            continue;
        const QPainterPath path = ringsPath(ei.rings);
        groups[g] = groups.value(g).isEmpty() ? path : groups.value(g).united(path);
    }
    QString best;
    double bestArea = 1e300;
    for (QMap<QString, QPainterPath>::const_iterator g = groups.constBegin(); g != groups.constEnd(); ++g) {
        // 안쪽이거나 윤곽에서 tol 안 (얇은 판의 선을 눌러도 잡히게)
        bool hit = g.value().contains(pos);
        if (!hit) {
            QPainterPathStroker st;
            st.setWidth(std::max(1e-6, 2.0 * tol));
            hit = st.createStroke(g.value()).contains(pos);
        }
        if (!hit)
            continue;
        const QRectF br = g.value().boundingRect();
        const double area = br.width() * br.height();
        if (area < bestArea) {
            bestArea = area;
            best = g.key();
        }
    }
    return best;
}

bool ExtrudeFeature::setDepthAlign(IAppContext *ctx, MyGraphicsScene *scene, const QString &uuid, const DepthAlign &a,
                                   QString *error)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(uuid)) {
        if (error)
            *error = QStringLiteral("판을 찾지 못했습니다.");
        return false;
    }
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const SymbolInfo oldInfo = reg->symbolInfo(uuid);
    if (!oldInfo.props.value(QStringLiteral("Standalone")).toBool()) {
        if (error)
            *error = QStringLiteral("판(단독 돌출)만 깊이를 맞출 수 있습니다.");
        return false;
    }
    SymbolInfo info = oldInfo;
    if (a.host.isEmpty()) {
        // 맞춤 풀기: 지금 Z 를 시작 높이·두께로 고정 (모양 그대로)
        ExtrudeInfo cur;
        if (resolve(scene, uuid, cur)) {
            info.props[QStringLiteral("Offset")] = cur.x0;
            info.props[QStringLiteral("Depth")] = cur.x1 - cur.x0;
            info.props[QStringLiteral("Symmetric")] = false;
        }
        info.props.remove(QStringLiteral("AlignTo"));
        info.props.remove(QStringLiteral("AlignMode"));
        info.props.remove(QStringLiteral("AlignDist"));
    } else {
        if (a.host == uuid || !reg->hasSymbol(a.host) ||
            !reg->symbolInfo(a.host).props.value(QStringLiteral("Standalone")).toBool()) {
            if (error)
                *error = QStringLiteral("기준으로 고른 것이 다른 판(단독 돌출)이 아닙니다.");
            return false;
        }
        // 고리 막기: 기준 판의 맞춤 사슬에 이 판이 있으면 안 됨
        QString h = a.host;
        for (int guard = 0; !h.isEmpty() && guard < 50; ++guard) {
            if (h == uuid) {
                if (error)
                    *error = QStringLiteral("서로 깊이를 맞추는 고리가 됩니다 (기준 판이 이 판에 맞춰져 있음).");
                return false;
            }
            h = reg->hasSymbol(h) ? reg->symbolInfo(h).props.value(QStringLiteral("AlignTo")).toString() : QString();
        }
        info.props[QStringLiteral("AlignTo")] = a.host;
        info.props[QStringLiteral("AlignMode")] = a.mode;
        info.props[QStringLiteral("AlignDist")] = a.dist;
    }
    QUndoStack *undo = ctx ? ctx->undoStack() : nullptr;
    if (undo)
        undo->beginMacro(QStringLiteral("깊이 맞춤"));
    if (undo)
        undo->push(new UpdateRegistryCommand(reg, uuid, oldInfo, info));
    else
        reg->registerSymbol(uuid, info);
    if (ctx) {
        ProjectionView::regeneratePart(ctx, scene, uuid);
        const QStringList deps = alignedDependents(scene, uuid);
        for (int i = 0; i < deps.size(); ++i)
            ProjectionView::regeneratePart(ctx, scene, deps.at(i));
        // 합친 판이면 묶음의 A 도 (단면 외형·투상)
        const QString into = info.props.value(QStringLiteral("BoolInto")).toString();
        if (!into.isEmpty() && reg->hasSymbol(into))
            ProjectionView::regeneratePart(ctx, scene, into);
    }
    if (undo)
        undo->endMacro();
    return true;
}

QStringList ExtrudeFeature::platesStackedOn(MyGraphicsScene *scene, const QString &uuid)
{
    QStringList out;
    if (!scene)
        return out;
    // 판 전부의 지금 모양·Z 범위
    QMap<QString, ExtrudeInfo> plates;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechExtrude") || !it.value().props.value(QStringLiteral("Standalone")).toBool())
            continue;
        ExtrudeInfo ei;
        if (resolve(scene, it.key(), ei) && !ei.rings.isEmpty())
            plates.insert(it.key(), ei);
    }
    if (!plates.contains(uuid))
        return out;
    // 부품 합치기(bool3d)로 묶인 같은 부품끼리만 따라감 — 개별 부품은 각자 높이를 가짐
    //   묶음의 기준 = A(남는 판): B 는 props "BoolInto" = A, A 는 자기 자신
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    QMap<QString, QString> rootOf;
    for (QMap<QString, ExtrudeInfo>::const_iterator it = plates.constBegin(); it != plates.constEnd(); ++it) {
        const QString into = reg->symbolInfo(it.key()).props.value(QStringLiteral("BoolInto")).toString();
        rootOf.insert(it.key(), (!into.isEmpty() && reg->hasSymbol(into)) ? into : it.key());
    }
    const QString root = rootOf.value(uuid);
    // 아래 판 윗면 = 위 판 밑면 이고 평면 모양이 겹치면 "쌓임". 위 판 위에 또 쌓인 판도 차례로 (넓이 우선)
    const double zTol = 1e-3;
    QStringList queue{uuid};
    QSet<QString> seen{uuid};
    while (!queue.isEmpty()) {
        const QString cur = queue.takeFirst();
        const ExtrudeInfo &base = plates[cur];
        QPainterPath basePath = ringsPath(base.rings);
        const QRectF bb = basePath.boundingRect();
        const double aTol = std::max(1e-3, 1e-4 * std::max(bb.width(), bb.height()));
        for (QMap<QString, ExtrudeInfo>::const_iterator it = plates.constBegin(); it != plates.constEnd(); ++it) {
            if (seen.contains(it.key()) || rootOf.value(it.key()) != root || std::fabs(it.value().x0 - base.x1) > zTol)
                continue;                               // 이미 고름 · 다른 부품 · 밑면이 윗면에 안 붙음
            const QRectF ov = basePath.intersected(ringsPath(it.value().rings)).boundingRect();
            if (ov.width() < aTol || ov.height() < aTol)
                continue;                               // 모서리만 닿거나 떨어져 있음
            seen.insert(it.key());
            out << it.key();
            queue << it.key();
        }
    }
    return out;
}

QList<QGraphicsItem *> ExtrudeFeature::halfHiddenSketchIn(MyGraphicsScene *scene, const QRectF &box)
{
    QList<QGraphicsItem *> out;
    if (!scene)
        return out;
    const QRectF b = box.adjusted(-0.01, -0.01, 0.01, 0.01);
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i)
        if (isHalfHiddenSketch(items.at(i)) &&
            b.intersects(items.at(i)->sceneBoundingRect().adjusted(-0.01, -0.01, 0.01, 0.01)))
            out << items.at(i);
    return out;
}

QSet<QGraphicsItem *> ExtrudeFeature::concealedSketchItems(MyGraphicsScene *scene, QSet<QGraphicsItem *> *half)
{
    QSet<QGraphicsItem *> hide, keep, byHalf;
    if (half)
        half->clear();
    if (!scene)
        return hide;
    // 읽기만 하므로 판 모양·회전체 단면 계산은 한 번만. 도면을 열 때(refreshHiddenRegions)는 바깥에 캐시가 없어
    //   판·돌기·반쪽 보기를 볼 때마다 다시 풀어 객체 200 개 도면도 여는 데 20 초쯤 걸렸음 (2026-12-28)
    PartPathsCache pathsCache(scene);
    PartPlacement::CacheScope plateCache(scene);
    const QList<QGraphicsItem *> items = scene->items();
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QMap<QString, QVariant> &p = it.value().props;
        if (it.value().type != QLatin1String("MechExtrude") ||
            !viewConcealed(scene, p.value(QStringLiteral("Host")).toString(), p.value(QStringLiteral("ViewId")).toString()))
            continue;
        collectSketch(items, currentArea(scene, it.key()), hide);
    }
    // 스케치 선을 끈 합친 판 (A 와 그 B 들)
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QMap<QString, QVariant> &p = it.value().props;
        if (it.value().type == QLatin1String("MechExtrude") && p.value(QStringLiteral("Standalone")).toBool() &&
            sketchOff(scene, p))
            collectSketch(items, currentArea(scene, it.key()), hide);
    }
    // 바깥면으로 관통한 투상도 파내기의 스케치 (그 뷰에는 열린 변을 뺀 윤곽이 대신 그려짐)
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QMap<QString, QVariant> &p = it.value().props;
        if (it.value().type == QLatin1String("MechExtrude") && p.value(QStringLiteral("SketchConcealed")).toBool())
            collectSketch(items, currentArea(scene, it.key()), hide);
    }
    // 반쪽 보기: 그 투상도에 그린 스케치 선 중 숨는 쪽에 통째로 든 것 (리브 빗변 등, 2026-12-25)
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        HalfView::Cut cut;
        if (!halfCutOf(scene, it.value(), cut))
            continue;
        QSet<QGraphicsItem *> sk;
        collectSketch(items, currentArea(scene, it.key()), sk);
        for (QSet<QGraphicsItem *>::const_iterator s = sk.constBegin(); s != sk.constEnd(); ++s)
            if (!hide.contains(*s) && onHiddenSide(cut, *s))
                byHalf.insert(*s);
    }
    // 윤곽 안쪽만 남기기의 스케치 + 깎여서 다시 그린 정면 단면의 원래 선·해칭 (단면 경계로는 계속 쓰므로 half 표시)
    {
        QSet<QGraphicsItem *> section;
        OutlineKeep::hiddenItems(scene, hide, section);
        byHalf.unite(section);
    }
    // 회전체 측면도 반쪽 보기: 숨는 쪽에 있거나 대칭선에 걸친 사용자 선 (걸친 선은 잘린 사본이 대신 그려짐, 2026-12-27)
    byHalf.unite(HalfView::roundUserItems(scene).subtract(hide));
    hide.unite(byHalf);
    if (hide.isEmpty())
        return hide;
    // 판의 윤곽·정면 파내기에도 쓰는 선은 숨기지 않음 (숨기면 그 판이 없어짐)
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QMap<QString, QVariant> &p = it.value().props;
        if (it.value().type == QLatin1String("MechExtrude") &&
            (p.value(QStringLiteral("Standalone")).toBool() || p.value(QStringLiteral("PlateFront")).toBool()) &&
            !sketchOff(scene, p))
            collectSketch(items, currentArea(scene, it.key()), keep);
    }
    hide.subtract(keep);
    if (half)
        *half = byHalf.subtract(keep);
    return hide;
}

namespace {
// 단독 돌출 기록의 Z 범위 (resolve 와 같은 규칙)
void zRangeOf(const QMap<QString, QVariant> &p, double &z0, double &z1)
{
    const double off = p.value(QStringLiteral("Offset")).toDouble(), d = p.value(QStringLiteral("Depth")).toDouble();
    if (p.value(QStringLiteral("Symmetric")).toBool()) {
        z0 = off - d * 0.5;
        z1 = off + d * 0.5;
    } else {
        z0 = off;
        z1 = off + d;
    }
}

// 깊이 맞춤 되부름 방어 (맞춤 사슬 A→B→C…, 고리는 setDepthAlign 이 막지만 옛 파일 대비)
int g_alignDepth = 0;
// 기준 판이 합친 부품이면 묶음 전체 Z 범위로 넓힘 — 넓히는 중 B 를 풀 때 다시 넓히지 않게 (B 가 A 에 맞춰진 경우 되부름 방지)
int g_groupExtend = 0;

// 단독 돌출 기록의 Z 범위 — 깊이 맞춤(AlignTo)이 있으면 기준 판 기준으로 계산
void zRangeAligned(MyGraphicsScene *scene, const QMap<QString, QVariant> &p, double &z0, double &z1)
{
    zRangeOf(p, z0, z1);
    const QString host = p.value(QStringLiteral("AlignTo")).toString();
    if (host.isEmpty() || !scene)
        return;
    double a0 = 0.0, a1 = 0.0;
    if (ExtrudeFeature::alignedRange(scene, host, p.value(QStringLiteral("AlignMode")).toString(),
                                     p.value(QStringLiteral("AlignDist")).toDouble(),
                                     p.value(QStringLiteral("Depth")).toDouble(), a0, a1)) {
        z0 = a0;
        z1 = a1;
    }
}

int opFromKey(const QString &k)
{
    if (k == QLatin1String("subtract"))
        return ExtrudeFeature::BoolSubtract;
    if (k == QLatin1String("intersect"))
        return ExtrudeFeature::BoolIntersect;
    return ExtrudeFeature::BoolUnion;
}

QJsonArray boolEntries(const QMap<QString, QVariant> &p)
{
    return QJsonDocument::fromJson(p.value(QStringLiteral("Bool")).toString().toUtf8()).array();
}

// A·B Z 범위와 방법 → B 의 역할
int roleFor(int op, double a0, double a1, double b0, double b1)
{
    const double e = 1e-6;
    const bool sameZ = std::fabs(a0 - b0) < e && std::fabs(a1 - b1) < e;
    if (op == ExtrudeFeature::BoolIntersect)
        return ExtrudeInfo::BoolConsumed;
    if (op == ExtrudeFeature::BoolUnion)
        return sameZ ? ExtrudeInfo::BoolConsumed : ExtrudeInfo::BoolMerged;
    if (b0 <= a0 + e && b1 >= a1 - e)
        return ExtrudeInfo::BoolConsumed;              // B 가 A 의 두께를 덮음 → 평면 빼기
    if (b1 <= a0 + e || b0 >= a1 - e)
        return ExtrudeInfo::BoolConsumed;              // Z 가 안 겹침 → 뺄 것 없음 (도구만 숨김)
    return ExtrudeInfo::BoolCutter;
}

// A 의 합치기 목록 앞쪽 count 개 가운데 A 와 Z 가 달라 따로 붙은 판(BoolMerged)이 있나.
//   tool 이 있으면 그 도구(모양 tool, Z t0~t1)와 겹치는 것만 — 그 판까지 파야 하므로 평면 빼기로는 모자람
//   (빼기는 앞서 합친 것에만 듣는다: 뒤에 합친 판은 뚫지 않음)
bool hasMergedBefore(MyGraphicsScene *scene, const QJsonArray &entries, int count, double a0, double a1,
                     const QPainterPath *tool = nullptr, double t0 = 0.0, double t1 = 0.0)
{
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    for (int i = 0; i < count && i < entries.size(); ++i) {
        const QJsonObject e = entries.at(i).toObject();
        const QString w = e.value(QStringLiteral("with")).toString();
        if (opFromKey(e.value(QStringLiteral("op")).toString()) != ExtrudeFeature::BoolUnion || !reg->hasSymbol(w) ||
            reg->symbolInfo(w).type != QLatin1String("MechExtrude"))
            continue;
        double b0 = 0.0, b1 = 0.0;
        zRangeAligned(scene, reg->symbolInfo(w).props, b0, b1);
        if (roleFor(ExtrudeFeature::BoolUnion, a0, a1, b0, b1) != ExtrudeInfo::BoolMerged)
            continue;
        if (!tool)
            return true;
        if (t1 <= b0 + 1e-6 || t0 >= b1 - 1e-6)
            continue;                                   // 깊이가 안 겹침
        // 바깥 윤곽으로 봄: 합친 판 안에 그린 도구 스케치는 그 판의 공간에서 섬(빈 곳)으로 빠져 있음
        QPainterPath body;
        body.addPolygon(outerRing(ExtrudeFeature::currentArea(scene, w)));
        body.closeSubpath();
        const QRectF hit = body.intersected(*tool).boundingRect();
        if (hit.width() > 1e-3 && hit.height() > 1e-3)
            return true;
    }
    return false;
}

// 평면 불리언 결과 → 고리 (바깥 반시계·구멍 시계)
QList<QPolygonF> pathRings(const QPainterPath &p)
{
    QPainterPath q = p.simplified();
    return orientRings(cleanRings(q));
}

int g_boolDepth = 0;                                    // 합치기 사슬 되부름 방어
} // namespace

QString ExtrudeFeature::boolOpKey(int op)
{
    return op == BoolSubtract ? QStringLiteral("subtract") : (op == BoolIntersect ? QStringLiteral("intersect")
                                                                                   : QStringLiteral("union"));
}

QPainterPath ExtrudeFeature::ringsPath(const QList<QPolygonF> &rings)
{
    QPainterPath p;
    p.setFillRule(Qt::OddEvenFill);
    for (int i = 0; i < rings.size(); ++i) {
        p.addPolygon(rings.at(i));
        p.closeSubpath();
    }
    return p;
}

bool ExtrudeFeature::previewBool(MyGraphicsScene *scene, const QString &a, const QString &b, int op,
                                 QPainterPath &result, double &z0, double &z1, bool &exact)
{
    ExtrudeInfo ea, eb;
    if (!scene || !resolve(scene, a, ea) || !resolve(scene, b, eb) || !ea.standalone || !eb.standalone)
        return false;
    const QPainterPath pa = ringsPath(ea.rings), pb = ringsPath(eb.rings);
    z0 = ea.x0;
    z1 = ea.x1;
    const int role = roleFor(op, ea.x0, ea.x1, eb.x0, eb.x1);
    exact = role == ExtrudeInfo::BoolConsumed;
    if (exact && op == BoolSubtract) {
        // 앞서 합친 판까지 파는 도구 — 정면 미리보기는 A 모양만이라 대략
        const QJsonArray entries = boolEntries(scene->symbolRegistry()->symbolInfo(a).props);
        exact = !hasMergedBefore(scene, entries, int(entries.size()), ea.x0, ea.x1, &pb, eb.x0, eb.x1);
    }
    if (op == BoolIntersect) {
        result = pa.intersected(pb);
        z0 = std::max(ea.x0, eb.x0);
        z1 = std::min(ea.x1, eb.x1);
    } else if (op == BoolUnion) {
        result = pa.united(pb);
    } else {
        const bool zOverlap = eb.x1 > ea.x0 + 1e-6 && eb.x0 < ea.x1 - 1e-6;
        result = zOverlap ? pa.subtracted(pb) : pa;
    }
    return true;
}

bool ExtrudeFeature::setBool(MyGraphicsScene *scene, QUndoStack *undo, const QString &a, const QString &b, int op,
                             const QString &newName, QString *error)
{
    SceneSymbolRegistry *reg = scene ? scene->symbolRegistry() : nullptr;
    if (!reg || a == b || !reg->hasSymbol(a) || !reg->hasSymbol(b)) {
        if (error)
            *error = QStringLiteral("판 두 개를 골라야 합니다.");
        return false;
    }
    const SymbolInfo oa = reg->symbolInfo(a), ob = reg->symbolInfo(b);
    if (!ob.props.value(QStringLiteral("BoolInto")).toString().isEmpty() || !boolEntries(ob.props).isEmpty()) {
        if (error)
            *error = QStringLiteral("B 는 이미 다른 합치기에 쓰였거나 합친 판입니다. 먼저 풀기를 하세요.");
        return false;
    }
    if (!oa.props.value(QStringLiteral("BoolInto")).toString().isEmpty()) {
        if (error)
            *error = QStringLiteral("A 는 이미 다른 판의 도구로 쓰였습니다. 먼저 풀기를 하세요.");
        return false;
    }
    SymbolInfo na = oa, nb = ob;
    QJsonArray entries = boolEntries(oa.props);
    if (op == BoolIntersect) {
        // 겹침 남기기는 A 의 평면 모양만 다룸 — 깊이가 다른 판을 합친 뒤에는 그 판이 그대로 남아 틀린 모양이 됨
        double a0 = 0.0, a1 = 0.0;
        zRangeAligned(scene, oa.props, a0, a1);
        if (hasMergedBefore(scene, entries, int(entries.size()), a0, a1)) {
            if (error)
                *error = QStringLiteral("A 에 깊이가 다른 판이 이미 합쳐져 있어 겹치는 부분만 남길 수 없습니다. "
                                        "먼저 겹치는 부분을 남긴 뒤 다른 판을 합치세요.");
            return false;
        }
    }
    QJsonObject e;
    e.insert(QStringLiteral("with"), b);
    e.insert(QStringLiteral("op"), boolOpKey(op));
    entries.append(e);
    na.props[QStringLiteral("Bool")] = QString::fromUtf8(QJsonDocument(entries).toJson(QJsonDocument::Compact));
    if (!newName.trimmed().isEmpty() && newName.trimmed() != oa.name) {
        na.name = newName.trimmed();
        na.props[QStringLiteral("Name")] = newName.trimmed();
    }
    nb.props[QStringLiteral("BoolInto")] = a;
    if (undo) {
        undo->push(new UpdateRegistryCommand(reg, a, oa, na));
        undo->push(new UpdateRegistryCommand(reg, b, ob, nb));
    } else {
        reg->registerSymbol(a, na);
        reg->registerSymbol(b, nb);
    }
    return true;
}

QStringList ExtrudeFeature::clearBool(MyGraphicsScene *scene, QUndoStack *undo, const QString &uuid)
{
    QStringList touched;
    SceneSymbolRegistry *reg = scene ? scene->symbolRegistry() : nullptr;
    if (!reg || !reg->hasSymbol(uuid))
        return touched;
    QString a = uuid;
    QStringList onlyB;                                  // B 를 골랐으면 그 관계만
    const QString into = reg->symbolInfo(uuid).props.value(QStringLiteral("BoolInto")).toString();
    if (!into.isEmpty() && reg->hasSymbol(into)) {
        a = into;
        onlyB << uuid;
    }
    const SymbolInfo oa = reg->symbolInfo(a);
    const QJsonArray entries = boolEntries(oa.props);
    QJsonArray kept;
    QStringList freed;
    for (int i = 0; i < entries.size(); ++i) {
        const QString w = entries.at(i).toObject().value(QStringLiteral("with")).toString();
        // 회전체 심과 그 회전체는 한 몸 — 풀면 돌기·평면도가 몸통을 잃으므로 다른 판만 풂 (RevolveCore, 2026-12-29)
        const QString core = oa.props.value(QStringLiteral("CoreOf")).toString();
        const bool own = !core.isEmpty() && reg->hasSymbol(w) &&
                         reg->symbolInfo(w).props.value(QStringLiteral("Source")).toString() == core;
        if (own)
            kept.append(entries.at(i));
        else if (onlyB.isEmpty() || onlyB.contains(w))
            freed << w;
        else
            kept.append(entries.at(i));
    }
    if (!onlyB.isEmpty() && !freed.contains(onlyB.first()) &&
        (oa.props.value(QStringLiteral("CoreOf")).toString().isEmpty() ||
         reg->symbolInfo(onlyB.first()).props.value(QStringLiteral("Source")) != oa.props.value(QStringLiteral("CoreOf"))))
        freed << onlyB.first();                         // 짝이 끊긴 B 도 풀어 줌
    if (freed.isEmpty())
        return touched;
    SymbolInfo na = oa;
    if (kept.isEmpty()) {
        na.props.remove(QStringLiteral("Bool"));
        na.props.remove(QStringLiteral("SketchHidden"));   // 합친 것이 없으면 스케치 선도 다시 보임
    }
    else
        na.props[QStringLiteral("Bool")] = QString::fromUtf8(QJsonDocument(kept).toJson(QJsonDocument::Compact));
    if (undo)
        undo->push(new UpdateRegistryCommand(reg, a, oa, na));
    else
        reg->registerSymbol(a, na);
    touched << a;
    for (int i = 0; i < freed.size(); ++i) {
        if (!reg->hasSymbol(freed.at(i)))
            continue;
        const SymbolInfo ob = reg->symbolInfo(freed.at(i));
        SymbolInfo nb = ob;
        nb.props.remove(QStringLiteral("BoolInto"));
        if (undo)
            undo->push(new UpdateRegistryCommand(reg, freed.at(i), ob, nb));
        else
            reg->registerSymbol(freed.at(i), nb);
        touched << freed.at(i);
    }
    return touched;
}

bool ExtrudeFeature::sketchHidden(MyGraphicsScene *scene, const QString &uuid)
{
    return scene && scene->symbolRegistry()->hasSymbol(uuid) &&
           sketchOff(scene, scene->symbolRegistry()->symbolInfo(uuid).props);
}

void ExtrudeFeature::setSketchHidden(MyGraphicsScene *scene, QUndoStack *undo, const QString &a, bool hidden)
{
    SceneSymbolRegistry *reg = scene ? scene->symbolRegistry() : nullptr;
    if (!reg || !reg->hasSymbol(a))
        return;
    // 끄기 전에 A·B 의 지금 모양을 기록 (선이 숨으면 다시 찾을 수 없음)
    QStringList ids;
    ids << a;
    const QJsonArray entries = boolEntries(reg->symbolInfo(a).props);
    for (int i = 0; i < entries.size(); ++i)
        ids << entries.at(i).toObject().value(QStringLiteral("with")).toString();
    // 모양은 기록을 바꾸기 전에 모두 구한다 — A 를 먼저 "끔"으로 바꾸면 B 는 이미 끈 것으로 보여
    //   저장된 옛 모양을 그대로 다시 저장했음 (예: 거친 호 분할이 계속 남음, 2026-12-01)
    QHash<QString, QPainterPath> regions;
    if (hidden)
        for (int i = 0; i < ids.size(); ++i)
            if (reg->hasSymbol(ids.at(i)))
                regions.insert(ids.at(i), currentArea(scene, ids.at(i)));
    for (int i = 0; i < ids.size(); ++i) {
        if (!reg->hasSymbol(ids.at(i)))
            continue;
        const SymbolInfo oldInfo = reg->symbolInfo(ids.at(i));
        SymbolInfo info = oldInfo;
        if (i == 0) {
            if (hidden)
                info.props[QStringLiteral("SketchHidden")] = true;
            else
                info.props.remove(QStringLiteral("SketchHidden"));
        }
        if (hidden) {
            const QPainterPath region = regions.value(ids.at(i));
            if (!region.isEmpty())
                info.props[QStringLiteral("Region")] = regionJson(region);
        }
        if (undo)
            undo->push(new UpdateRegistryCommand(reg, ids.at(i), oldInfo, info));
        else
            reg->registerSymbol(ids.at(i), info);
    }
}

namespace {
// resolve 결과 캐시 — PartPlacement 계산 캐시 범위(하우징 갱신 한 번) 동안만 유효
struct ResolveEntry {
    bool ok = false;
    ExtrudeInfo info;
};
int g_resolveGen = -1;
MyGraphicsScene *g_resolveScene = nullptr;
QHash<QString, ResolveEntry> g_resolveCache;
}

namespace {
// 판 고리 중 글자(주석) 윤곽에서 생긴 섬 고리를 뺀다 (사용자 보고 2026-12-04)
//   판 안에 써 넣은 글자 "A"·"B" 의 글꼴 윤곽이 예전 공간 찾기에서 섬(구멍 고리)으로 잡혀 저장된 모양(Region)에 남아 있다.
//   → 고리 사각이 보이는 글자 도형의 사각 안에 통째로 들면 글자 윤곽으로 보고 뺀다 (바깥 고리는 글자보다 커서 남음).
//   새로 찾는 공간은 RevolveProfile::areaRegion 이 글자를 처음부터 빼므로, 이것은 스케치선을 끈 판의 저장 모양용이다.
QPainterPath dropTextIslands(MyGraphicsScene *scene, const QPainterPath &region)
{
    if (!scene || region.isEmpty())
        return region;
    const QRectF rb = region.boundingRect();
    QList<QRectF> textBoxes;
    const QList<QGraphicsItem *> gi = scene->items(rb, Qt::IntersectsItemBoundingRect);
    for (int i = 0; i < gi.size(); ++i) {
        const CadItem *ci = dynamic_cast<const CadItem *>(gi.at(i));
        if (!ci || !gi.at(i)->isVisible())
            continue;
        const MyEntity *en = ci->getEntityData();
        if (en && en->type() == EntityType::Text)
            textBoxes << gi.at(i)->sceneBoundingRect();
    }
    if (textBoxes.isEmpty())
        return region;
    const QList<QPolygonF> polys = region.toSubpathPolygons();
    QPainterPath out;
    out.setFillRule(Qt::OddEvenFill);
    bool changed = false;
    for (int r = 0; r < polys.size(); ++r) {
        const QRectF pb = polys.at(r).boundingRect();
        bool inText = false;
        for (int t = 0; t < textBoxes.size() && !inText; ++t) {
            const QRectF tb = textBoxes.at(t).adjusted(-1e-3, -1e-3, 1e-3, 1e-3);
            inText = tb.contains(pb) && tb.width() * tb.height() < 0.5 * rb.width() * rb.height();
        }
        if (inText) {
            changed = true;
            continue;
        }
        out.addPolygon(polys.at(r));
        out.closeSubpath();
    }
    return changed ? out : region;
}
} // namespace

bool ExtrudeFeature::resolve(MyGraphicsScene *scene, const QString &uuid, ExtrudeInfo &info)
{
    if (!PartPlacement::calcCacheActive(scene))
        return resolveUncached(scene, uuid, info);
    if (g_resolveGen != PartPlacement::calcCacheGeneration() || g_resolveScene != scene) {
        g_resolveCache.clear();
        g_resolveGen = PartPlacement::calcCacheGeneration();
        g_resolveScene = scene;
    }
    QHash<QString, ResolveEntry>::const_iterator it = g_resolveCache.constFind(uuid);
    if (it != g_resolveCache.constEnd()) {
        info = it.value().info;
        return it.value().ok;
    }
    ResolveEntry e;
    e.ok = resolveUncached(scene, uuid, e.info);
    g_resolveCache.insert(uuid, e);
    info = e.info;
    return e.ok;
}

namespace {
// 판 돌기·파내기 기하(ExtrudeInfo: 점 = a0 + n·t + u·s, 깊이 Z = 고리 y)를 대칭면으로 뒤집음 (2026-12-08, 사용자 요청:
//   단면 정면에 좌우 대칭이 켜져 있으면 측면도에서 넣은 파내기를 대칭면에도). mx/my = 도면 X = xc / Y = yc 면,
//   mz = 깊이 Z = zc 면. u = n 반시계 90° 를 지키도록 뒤집은 쪽의 s 부호를 바꿈 (거울은 좌우를 바꾸므로)
void mirrorBossInfo(ExtrudeInfo &info, bool mx, double xc, bool my, double yc, bool mz, double zc)
{
    const double ang = qDegreesToRadians(info.angleDeg);
    QPointF n(std::cos(ang), std::sin(ang));
    if (mx) {
        info.a0.setX(2.0 * xc - info.a0.x());
        n.setX(-n.x());
    }
    if (my) {
        info.a0.setY(2.0 * yc - info.a0.y());
        n.setY(-n.y());
    }
    const double det = (mx ? -1.0 : 1.0) * (my ? -1.0 : 1.0);
    const bool flipOrder = (det < 0.0) != mz;          // 한쪽만 뒤집히면 고리 방향이 바뀜 → 되돌림
    for (int r = 0; r < info.rings.size(); ++r) {
        QPolygonF g = info.rings.at(r);
        for (int k = 0; k < g.size(); ++k)
            g[k] = QPointF(det * g.at(k).x(), mz ? 2.0 * zc - g.at(k).y() : g.at(k).y());
        if (flipOrder)
            std::reverse(g.begin(), g.end());
        info.rings[r] = g;
    }
    info.angleDeg = qRadiansToDegrees(std::atan2(n.y(), n.x()));
}

// 대칭 짝 기록이면 원본 기록 UUID (같은 SymGroup 에서 SymMirror 가 없는 것), 아니면 자기 자신
QString mirrorSourceOf(MyGraphicsScene *scene, const QString &uuid)
{
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    const QMap<QString, QVariant> pr = all.value(uuid).props;
    if (pr.value(QStringLiteral("SymMirror")).toString().isEmpty())
        return uuid;
    const QString group = pr.value(QStringLiteral("SymGroup")).toString();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd() && !group.isEmpty(); ++it)
        if (it.value().props.value(QStringLiteral("SymGroup")).toString() == group &&
            it.value().props.value(QStringLiteral("SymMirror")).toString().isEmpty())
            return it.key();
    return uuid;
}

// 판 돌기·파내기 기하의 도면 발자국 사각과 깊이 범위 (대칭 짝이 원래 자리와 겹치는지 비교용)
void bossFootprint(const ExtrudeInfo &info, QRectF &front, double &z0, double &z1)
{
    const double ang = qDegreesToRadians(info.angleDeg);
    const QPointF n(std::cos(ang), std::sin(ang)), u(-std::sin(ang), std::cos(ang));
    double smin = 1e300, smax = -1e300;
    z0 = 1e300;
    z1 = -1e300;
    for (int r = 0; r < info.rings.size(); ++r)
        for (int k = 0; k < info.rings.at(r).size(); ++k) {
            smin = std::min(smin, info.rings.at(r).at(k).x());
            smax = std::max(smax, info.rings.at(r).at(k).x());
            z0 = std::min(z0, info.rings.at(r).at(k).y());
            z1 = std::max(z1, info.rings.at(r).at(k).y());
        }
    QPolygonF q;
    q << info.a0 + n * info.x0 + u * smin << info.a0 + n * info.x1 + u * smin << info.a0 + n * info.x1 + u * smax
      << info.a0 + n * info.x0 + u * smax;
    front = q.boundingRect();
}

// 두 돌기·파내기가 같은 자리의 같은 입체인가 (종류·발자국·깊이 범위·단면 넓이)
bool sameBoss(const ExtrudeInfo &a, const ExtrudeInfo &b)
{
    if (a.cut != b.cut)
        return false;
    QRectF fa, fb;
    double a0 = 0.0, a1 = 0.0, b0 = 0.0, b1 = 0.0;
    bossFootprint(a, fa, a0, a1);
    bossFootprint(b, fb, b0, b1);
    const double tol = 1e-2;
    if (!sameRect(fa, fb, tol) || std::fabs(a0 - b0) > tol || std::fabs(a1 - b1) > tol)
        return false;
    double sa = 0.0, sb = 0.0;                          // 바깥 반시계 · 안쪽 시계 → 부호 있는 합 = 단면 넓이
    for (int r = 0; r < a.rings.size(); ++r)
        sa += ringArea(a.rings.at(r));
    for (int r = 0; r < b.rings.size(); ++r)
        sb += ringArea(b.rings.at(r));
    return std::fabs(std::fabs(sa) - std::fabs(sb)) <= 0.01 * std::max(1e-6, std::fabs(sa));
}

// 같은 자리에 이미 있는 돌기·파내기인가. skipSketch = 이 뷰·이 공간 스케치로 만든 기록은 치지 않음
//   (같은 스케치를 다시 돌출하면 옛 기록은 곧 지워지므로)
bool bossExists(MyGraphicsScene *scene, const QList<ExtrudeInfo> &have, const ExtrudeInfo &info,
                const QString &skipView = QString(), const QRectF &skipSketch = QRectF())
{
    for (int i = 0; i < have.size(); ++i) {
        const ExtrudeInfo &h = have.at(i);
        if (!h.plateBoss || h.edgeFillet || h.filletPath || h.rings.isEmpty() || !sameBoss(h, info))
            continue;
        if (!skipView.isEmpty() &&
            scene->symbolRegistry()->symbolInfo(h.uuid).props.value(QStringLiteral("ViewId")).toString() == skipView &&
            sameRect(ExtrudeFeature::currentArea(scene, h.uuid).boundingRect(), skipSketch, 0.05))
            continue;
        return true;
    }
    return false;
}
} // namespace

bool ExtrudeFeature::resolveUncached(MyGraphicsScene *scene, const QString &uuid, ExtrudeInfo &info)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(uuid))
        return false;
    const SymbolInfo si = scene->symbolRegistry()->symbolInfo(uuid);
    const QMap<QString, QVariant> &pr = si.props;
    info.uuid = uuid;
    info.name = si.name;
    info.host = pr.value(QStringLiteral("Host")).toString();
    info.viewId = pr.value(QStringLiteral("ViewId")).toString();
    info.viewKind = pr.value(QStringLiteral("ViewKind")).toInt();
    info.offset = pr.value(QStringLiteral("Offset")).toDouble();
    info.depth = pr.value(QStringLiteral("Depth")).toDouble();
    info.merge = pr.value(QStringLiteral("Merge")).toBool();
    info.standalone = pr.value(QStringLiteral("Standalone")).toBool();
    info.symmetric = pr.value(QStringLiteral("Symmetric")).toBool();
    info.plateBoss = pr.value(QStringLiteral("PlateBoss")).toBool();
    info.plateFront = pr.value(QStringLiteral("PlateFront")).toBool();
    info.sketchConcealed = pr.value(QStringLiteral("SketchConcealed")).toBool();
    info.cut = pr.value(QStringLiteral("Cut")).toBool();
    info.through = pr.value(QStringLiteral("Through")).toBool();
    info.keepInside = pr.value(QStringLiteral("KeepInside")).toBool();
    info.fromEnd = info.plateBoss && !info.cut && pr.value(QStringLiteral("FromEnd")).toBool();   // 돌기: 안쪽에서 시작

    if (info.plateFront) {
        // 판 정면 파내기: 판 공간 안의 닫힌 모양 (판 자기 투상선은 경계에서 뺌) → 앞면 z1 에서 −Z
        const QPainterPath region = frontCutRegion(scene, uuid, pr, plateViewIds(scene, info.host));
        if (region.isEmpty())
            return false;
        ExtrudeInfo pe;
        QPointF pa0, pref;
        if (!PlateView::frame(scene, info.host, pe, pa0, pref))
            return false;
        info.standalone = true;                         // 도면 좌표 (X, Y) 그대로 (extrudePart 매핑)
        info.a0 = QPointF(0.0, 0.0);
        info.angleDeg = 0.0;
        info.rings = orientRings(cleanRings(region));
        // 앞면 Z: 주인 판과 거기 합쳐진 판 B 들 중 포켓 자리를 덮는 판의 가장 높은 윗면에서 −Z 로
        //   (블록을 판 위에 쌓아 합친 뒤 블록 윤곽 안에 그린 포켓은 블록 윗면부터 파여야 함)
        double topZ = pe.x1, botZ = pe.x0;
        {
            const QPointF probe = region.boundingRect().center();
            QString a = info.host;
            const QString into = scene->symbolRegistry()->hasSymbol(info.host)
                ? scene->symbolRegistry()->symbolInfo(info.host).props.value(QStringLiteral("BoolInto")).toString()
                : QString();
            if (!into.isEmpty() && scene->symbolRegistry()->hasSymbol(into))
                a = into;                               // 옛 기록: 주인이 합쳐진 판 B
            QStringList group{a};
            const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
            for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it)
                if (it.value().type == QLatin1String("MechExtrude") &&
                    it.value().props.value(QStringLiteral("BoolInto")).toString() == a)
                    group << it.key();
            bool any = false;
            for (int g = 0; g < group.size(); ++g) {
                ExtrudeInfo gi;
                if (!ExtrudeFeature::resolve(scene, group.at(g), gi) || !gi.standalone || gi.rings.isEmpty())
                    continue;
                if (g > 0 && gi.boolRole != ExtrudeInfo::BoolMerged)
                    continue;                           // 빼기 도구 판 등은 받침면 아님
                if (!ringsPath(gi.rings).contains(probe))
                    continue;
                topZ = any ? std::max(topZ, gi.x1) : gi.x1;
                botZ = any ? std::min(botZ, gi.x0) : gi.x0;
                any = true;
            }
        }
        info.x1 = topZ;
        info.x0 = info.through ? botZ : std::max(botZ, topZ - info.depth);
        return !info.rings.isEmpty() && info.x1 - info.x0 > 1e-6;
    }

    if (info.plateBoss && pr.value(QStringLiteral("EdgeFillet")).toBool()) {
        // 모서리 R (FILLET 으로 판 투상도 선): 스케치 없이 기록된 꼭짓점·R·범위로 R 조각 단면을 만든다
        return PlateView::filletSection(scene, info.host, pr, info);
    }
    if (info.plateBoss) {
        // 판 돌기: 그린 뷰 안의 공간 (그 뷰의 판 투상선은 경계에서 뺌 — 돌기 뒤로 숨은선이 되며 공간을 쪼개지 않게)
        QPainterPath region = bossRegion(scene, pr);
        if (region.isEmpty())
            return false;                               // 공간 선을 지우면 돌기도 없어짐
        // 이 돌기 위에 올린 돌기·파내기(OnBosses 에 이 돌기가 있는 기록)의 스케치는 이 공간을 쪼개므로 다시 합침
        //   (안쪽에 그린 사각이 이 돌기에 구멍을 내던 것, 2026-12-03)
        {
            const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
            const QString own = mirrorSourceOf(scene, uuid);   // 대칭 짝은 원본과 스케치가 같음 → 원본 위에 올린 것을 봄
            for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
                const QMap<QString, QVariant> &cp = it.value().props;
                if (it.key() == uuid || it.value().type != QLatin1String("MechExtrude") ||
                    !cp.value(QStringLiteral("PlateBoss")).toBool() ||
                    cp.value(QStringLiteral("ViewId")).toString() != info.viewId ||   // 다른 뷰 스케치는 이 공간을 쪼개지 않음
                    !cp.value(QStringLiteral("OnBosses")).toString().split(QLatin1Char(','), Qt::SkipEmptyParts).contains(own))
                    continue;
                const QPainterPath childRegion = bossRegion(scene, cp);
                if (!childRegion.isEmpty())
                    region = region.united(childRegion);
            }
        }
        const QStringList bases = pr.value(QStringLiteral("OnBosses")).toString().split(QLatin1Char(','), Qt::SkipEmptyParts);
        if (!PlateView::bossSection(scene, info.host, info.viewId, region, info.depth, info.merge, info, bases))
            return false;
        // 대칭 짝 (SymMirror = "x"·"y"·"z" 조합): 같은 스케치로 계산한 기하를 대칭면으로 뒤집음.
        //   대칭면 위치는 등록 때 판 기준점(a0)에서 잰 값 — 판을 옮겨도 따라감
        const QString mir = pr.value(QStringLiteral("SymMirror")).toString();
        if (!mir.isEmpty()) {
            const QPointF a0 = info.a0;
            mirrorBossInfo(info, mir.contains(QLatin1Char('x')), a0.x() + pr.value(QStringLiteral("SymMx")).toDouble(),
                           mir.contains(QLatin1Char('y')), a0.y() + pr.value(QStringLiteral("SymMy")).toDouble(),
                           mir.contains(QLatin1Char('z')), pr.value(QStringLiteral("SymMz")).toDouble());
            info.viewId += QStringLiteral(":sym-") + mir;   // 그린 뷰의 "자기 스케치" 취급(모서리 생략)을 받지 않게
        }
        // 원형 돌기의 둘레 R (2026-12-28). 스케치를 고쳐 원이 아니게 됐거나 높이가 모자라면 그 동안만 없는 것으로
        const double footR = pr.value(QStringLiteral("FootR")).toDouble(), topR = pr.value(QStringLiteral("TopR")).toDouble();
        if (footR > 1e-6 || topR > 1e-6) {
            PlateView::RoundBoss rb;
            if (PlateView::roundBoss(info, rb)) {
                const double h = rb.top - rb.base;
                if (footR > 1e-6 && info.roundSeat) {   // 둥근 회전체 면 위: 방향마다 접점 높이가 다른 R (2026-12-28)
                    QString why;
                    info.foot = PlateView::roundFoot(scene, info.host, rb, footR, why);
                    if (info.foot && info.foot->wTop <= rb.top + 1e-6)
                        info.footR = footR;
                    else
                        info.foot.reset();
                } else if (footR > 1e-6 && footR <= h + 1e-6)
                    info.footR = std::min(footR, h);
                const double footH = info.foot ? info.foot->wTop - rb.base : info.footR;
                if (topR > 1e-6 && footH + topR <= h + 1e-6 && topR < rb.r - rb.inner - 1e-6)
                    info.topR = std::min(topR, h - footH);
            }
        }
        return true;
    }

    if (info.standalone) {
        // 단독 돌출: 도면 공간 그대로 (X, Y), Z 범위 = 시작 Z ~ +깊이 (대칭이면 가운데 기준)
        info.merge = false;
        info.a0 = QPointF(0.0, 0.0);
        info.angleDeg = 0.0;
        if (info.symmetric) {
            info.x0 = info.offset - info.depth * 0.5;
            info.x1 = info.offset + info.depth * 0.5;
        } else {
            info.x0 = info.offset;
            info.x1 = info.offset + info.depth;
        }
        // 깊이 맞춤: 기준 판의 지금 Z 범위로 (기준 판이 바뀌면 따라감)
        zRangeAligned(scene, pr, info.x0, info.x1);
        const QJsonArray b = QJsonDocument::fromJson(pr.value(QStringLiteral("Box")).toString().toUtf8()).array();
        const QRectF box(b.at(0).toDouble(), b.at(1).toDouble(), b.at(2).toDouble(), b.at(3).toDouble());
        // 회전체 심(RevolveCore): 스케치 없이 늘 지금 회전체 단면에서 계산 (2026-12-29)
        const QString coreOf = pr.value(QStringLiteral("CoreOf")).toString();
        QPainterPath coreArea;
        if (!coreOf.isEmpty()) {
            double halfZ = 0.0;
            if (!RevolveCore::shape(scene, coreOf, coreArea, halfZ))
                return false;                           // 회전체가 지워짐
            info.revolveCore = true;
            info.x0 = -halfZ;
            info.x1 = halfZ;
        }
        QList<QPointF> picks;
        const QJsonArray pj = QJsonDocument::fromJson(pr.value(QStringLiteral("Picks")).toString().toUtf8()).array();
        for (int i = 0; i < pj.size(); ++i)
            picks << QPointF(pj.at(i).toArray().at(0).toDouble(), pj.at(i).toArray().at(1).toDouble());
        // 구멍R·구멍P(HoleItem)·구멍 단면 선은 경계가 아님 — 구멍 커터로 따로 판다 (그냥 원은 관통 구멍 섬)
        //   자기 투상도 선(정면 숨은선 등)도 빼서 판 공간이 쪼개지지 않게
        QStringList ownViews;
        const QJsonArray vj = QJsonDocument::fromJson(pr.value(QStringLiteral("Views")).toString().toUtf8()).array();
        for (int i = 0; i < vj.size(); ++i)
            ownViews << vj.at(i).toObject().value(QStringLiteral("id")).toString();
        //   고른 점 위에 나중에 그린 닫힌 모양이 있어도 등록 때 공간을 다시 찾도록 보정 (repickRegion)
        QPainterPath region = !coreOf.isEmpty() ? coreArea
                              : sketchOff(scene, pr)
                                  ? regionFromJson(pr.value(QStringLiteral("Region")).toString())   // 스케치 선을 끔
                                  : repickRegion(scene, box, picks, pr.value(QStringLiteral("Region")).toString(),
                                                 ownViews, true, true);
        // 단독 돌출은 저장된 모양으로 대신하지 않는다: 경계선을 지우면 판도 없어진 것 (3D·투상도에서 빠짐, 선을 되살리면 다시 나타남)
        if (region.isEmpty())
            return false;
        region = dropTextIslands(scene, region);   // 예전에 섬으로 잡혀 저장된 글자 윤곽 고리 빼기 (2026-12-04)
        info.rings = orientRings(cleanRings(region));
        // 정면 파내기 스케치(판 공간 안의 닫힌 모양)는 관통 구멍 섬이 아님 → 판 고리에서 뺌
        //   다른 단독 돌출이 된 섬(판 안쪽에 그려 따로 돌출한 모양)도 판의 관통 구멍이 아님 → 뺌
        QList<QRectF> cutBoxes = frontCutBoxes(scene, uuid, ownViews);
        cutBoxes << otherStandaloneBoxes(scene, uuid);
        if (!cutBoxes.isEmpty()) {
            QList<QPolygonF> kept, dropped;
            for (int r = 0; r < info.rings.size(); ++r) {
                bool drop = false;
                if (ringArea(info.rings.at(r)) < 0.0) {
                    const QRectF rb = info.rings.at(r).boundingRect();
                    for (int c = 0; c < cutBoxes.size() && !drop; ++c) {
                        const QRectF &cb = cutBoxes.at(c);
                        drop = std::fabs(rb.left() - cb.left()) < 1e-3 && std::fabs(rb.top() - cb.top()) < 1e-3 &&
                               std::fabs(rb.right() - cb.right()) < 1e-3 && std::fabs(rb.bottom() - cb.bottom()) < 1e-3;
                    }
                }
                if (!drop)
                    kept << info.rings.at(r);
                else
                    dropped << info.rings.at(r);
            }
            // 뺀 섬 안에 또 든 고리(예: 위 판에 그린 정면 파내기 스케치)도 이 판의 것이 아님 → 함께 뺌
            if (!dropped.isEmpty()) {
                QList<QPolygonF> kept2;
                for (int r = 0; r < kept.size(); ++r) {
                    const QPointF probe = (kept.at(r).at(0) + kept.at(r).at(1)) * 0.5;
                    bool inside = false;
                    for (int d = 0; d < dropped.size() && !inside; ++d)
                        inside = std::fabs(ringArea(dropped.at(d))) > std::fabs(ringArea(kept.at(r))) &&
                                 dropped.at(d).containsPoint(probe, Qt::OddEvenFill);
                    if (!inside)
                        kept2 << kept.at(r);
                }
                kept = kept2;
            }
            info.rings = kept;
        }
        // 부품 합치기: 이 판이 B(도구)면 역할, A 면 B 들을 평면 모양에 계산
        const QString into = pr.value(QStringLiteral("BoolInto")).toString();
        if (!into.isEmpty() && scene->symbolRegistry()->hasSymbol(into)) {
            const QMap<QString, QVariant> pa = scene->symbolRegistry()->symbolInfo(into).props;
            const QJsonArray ae = boolEntries(pa);
            for (int i = 0; i < ae.size(); ++i)
                if (ae.at(i).toObject().value(QStringLiteral("with")).toString() == uuid) {
                    double a0 = 0.0, a1 = 0.0;
                    zRangeAligned(scene, pa, a0, a1);
                    info.boolRole = roleFor(opFromKey(ae.at(i).toObject().value(QStringLiteral("op")).toString()), a0, a1,
                                            info.x0, info.x1);
                    // 도구가 A 두께를 덮어도 앞서 합친 판과 겹치면 그 판까지 파야 함 → 3D 빼기
                    if (info.boolRole == ExtrudeInfo::BoolConsumed &&
                        opFromKey(ae.at(i).toObject().value(QStringLiteral("op")).toString()) == BoolSubtract) {
                        const QPainterPath tool = ringsPath(info.rings);
                        if (hasMergedBefore(scene, ae, i, a0, a1, &tool, info.x0, info.x1))
                            info.boolRole = ExtrudeInfo::BoolCutter;
                    }
                    info.boolTarget = into;
                }
        }
        const QJsonArray entries = boolEntries(pr);
        if (!entries.isEmpty() && g_boolDepth < 4) {
            ++g_boolDepth;
            QPainterPath shape = ringsPath(info.rings);
            bool changed = false;
            for (int i = 0; i < entries.size(); ++i) {
                const QString w = entries.at(i).toObject().value(QStringLiteral("with")).toString();
                ExtrudeInfo bi;
                if (w == uuid || !resolve(scene, w, bi) || !bi.standalone || bi.boolTarget != uuid ||
                    bi.boolRole != ExtrudeInfo::BoolConsumed)
                    continue;                           // Z 가 달라 Blender 에서 처리하는 것은 그대로
                const int op = opFromKey(entries.at(i).toObject().value(QStringLiteral("op")).toString());
                const QPainterPath pb = ringsPath(bi.rings);
                if (op == BoolUnion) {
                    shape = shape.united(pb);
                } else if (op == BoolIntersect) {
                    shape = shape.intersected(pb);
                    info.x0 = std::max(info.x0, bi.x0);
                    info.x1 = std::min(info.x1, bi.x1);
                } else if (bi.x1 > info.x0 + 1e-6 && bi.x0 < info.x1 - 1e-6) {
                    shape = shape.subtracted(pb);
                }
                changed = true;
            }
            --g_boolDepth;
            if (changed)
                info.rings = pathRings(shape);
        }
        return !info.rings.isEmpty() && info.x1 - info.x0 > 1e-6;
    }

    // 호스트 단면·축
    QList<RevolveLoop> loops;
    QString hostName;
    if (!MechModel3D::revolveSection(scene, info.host, loops, info.a0, info.angleDeg, hostName))
        return false;
    double xmin = 1e300, xmax = -1e300;
    for (int i = 0; i < loops.size(); ++i)
        for (int k = 0; k < loops.at(i).pts.size(); ++k) {
            xmin = std::min(xmin, loops.at(i).pts.at(k).x());
            xmax = std::max(xmax, loops.at(i).pts.at(k).x());
        }
    const bool left = (info.viewKind == ProjectionView::Left);
    if (left) {
        info.x0 = xmin + info.offset;
        info.x1 = info.x0 + info.depth;
    } else {
        info.x1 = xmax - info.offset;
        info.x0 = info.x1 - info.depth;
    }
    // 관통 (윤곽 안쪽만 남기기, 장공 2027-01-02) = 시작 거리부터 반대쪽 끝까지 — 회전체 길이를 바꿔도 따라감
    if (info.through)
        (left ? info.x1 : info.x0) = left ? xmax : xmin;
    if (info.keepInside) {
        info.x0 = std::max(info.x0, xmin);
        info.x1 = std::min(info.x1, xmax);
    }

    // 그린 측면도의 현재 중심
    QList<ProjectionView::SideViewInfo> svs =
        info.keepInside ? OutlineKeep::sideViews(scene, info.host) : ProjectionView::sideViews(scene, info.host);
    const ProjectionView::SideViewInfo *sv = nullptr;
    for (int i = 0; i < svs.size() && !sv; ++i)
        if (svs.at(i).viewId == info.viewId)
            sv = &svs.at(i);
    // 합친 판의 측면도에서 만든 윤곽인데 합치기를 풀었음 → 만들 때의 측면도 중심으로 계속 풀이 (깎은 모양 유지)
    ProjectionView::SideViewInfo oldView;
    if (!sv && info.keepInside && pr.contains(QStringLiteral("MergedU"))) {
        oldView.center = QPointF(pr.value(QStringLiteral("KeepSx")).toDouble(), pr.value(QStringLiteral("KeepSy")).toDouble());
        oldView.u = QPointF(pr.value(QStringLiteral("MergedU")).toDouble(), 0.0);
        oldView.n = QPointF(0.0, 1.0);
        sv = &oldView;
    }
    if (!sv)
        return false;

    // 공간 다시 찾기 (투상 원도 경계) — 측면도가 옮겨졌으면 그만큼 옮겨서 (hostExtrudeRegion)
    bool stale = false;
    const QPainterPath region = hostExtrudeRegion(scene, pr, info.viewId, sv->center, &stale);
    if (region.isEmpty())
        return false;
    // 다시 못 찾았을 때: 선이 아직 있으면(살짝 벌어짐 등) 등록 모양을 그대로 쓰고,
    //   그 자리에 선이 남아 있지 않으면 스케치를 지우거나 옮긴 것 → 돌출도 없어진 것 (선을 되살리면 다시 나타남)
    if (stale && !outlineStillDrawn(scene, region, info.viewId))
        return false;

    // 도면 → 로컬 (y, z)
    QList<QPolygonF> rings;
    const QList<QPolygonF> polys = region.toSubpathPolygons();
    for (int i = 0; i < polys.size(); ++i) {
        QPolygonF r;
        for (int k = 0; k < polys.at(i).size(); ++k) {
            const QPointF d = polys.at(i).at(k) - sv->center;
            const double du = d.x() * sv->u.x() + d.y() * sv->u.y();
            const double dn = d.x() * sv->n.x() + d.y() * sv->n.y();
            const QPointF q(dn, left ? du : -du);
            if (!r.isEmpty() && QLineF(r.last(), q).length() < 1e-6)
                continue;
            r << q;
        }
        while (r.size() > 1 && QLineF(r.first(), r.last()).length() < 1e-6)
            r.removeLast();
        if (r.size() >= 3 && std::fabs(ringArea(r)) > 1e-6)
            rings << r;
    }
    // 바깥 = 반시계, 안쪽 구멍 = 시계
    info.rings = orientRings(rings);
    return !info.rings.isEmpty() && info.x1 - info.x0 > 1e-6;
}

bool ExtrudeFeature::findHostView(MyGraphicsScene *scene, const QPainterPath &region, QString &host,
                                  QString &viewId, int &viewKind, bool keep)
{
    if (!scene || region.isEmpty())
        return false;
    const QPointF c = region.boundingRect().center();
    const double size = std::max(region.boundingRect().width(), region.boundingRect().height());
    double best = 1e300;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechRevolve"))
            continue;
        const QList<ProjectionView::SideViewInfo> svs =
            keep ? OutlineKeep::sideViews(scene, it.key()) : ProjectionView::sideViews(scene, it.key());
        for (int i = 0; i < svs.size(); ++i) {
            const double d = QLineF(svs.at(i).center, c).length();
            if (d <= svs.at(i).rMax + size && d < best) {
                best = d;
                host = it.key();
                viewId = svs.at(i).viewId;
                viewKind = svs.at(i).kind;
            }
        }
    }
    return best < 1e300;
}

QStringList ExtrudeFeature::bossBases(MyGraphicsScene *scene, const QString &plate, const QString &viewId,
                                      const QPainterPath &region)
{
    QStringList out;
    if (!scene || region.isEmpty())
        return out;
    // 새 스케치 안쪽 점: 가장 큰 고리의 무게중심(공간 안이면), 아니면 경계 사각 가운데
    QPointF probe = region.boundingRect().center();
    {
        const QList<QPolygonF> polys = region.toSubpathPolygons();
        double best = 0.0;
        for (int i = 0; i < polys.size(); ++i) {
            const QPolygonF &g = polys.at(i);
            double a2 = 0.0, cx = 0.0, cy = 0.0;
            for (int k = 0; k < g.size(); ++k) {
                const QPointF p = g.at(k), q = g.at((k + 1) % g.size());
                const double cr = p.x() * q.y() - q.x() * p.y();
                a2 += cr;
                cx += (p.x() + q.x()) * cr;
                cy += (p.y() + q.y()) * cr;
            }
            if (std::fabs(a2) > best && std::fabs(a2) > 1e-12) {
                const QPointF c(cx / (3.0 * a2), cy / (3.0 * a2));
                if (region.contains(c)) {
                    best = std::fabs(a2);
                    probe = c;
                }
            }
        }
    }
    // 새 스케치를 그린 뷰의 축 (다른 방향 뷰 돌기 판정용): 뷰 점 = c + u·s − n·Z
    bool newViewOk = false;
    QPointF plateA0, viewU;
    double probeS = 0.0, probeZ = 0.0;
    {
        ExtrudeInfo pe;
        QPointF ref;
        if (PlateView::frame(scene, plate, pe, plateA0, ref)) {
            const QList<PlateView::FaceView> fvs = PlateView::views(scene, plate);
            for (int i = 0; i < fvs.size() && !newViewOk; ++i)
                if (fvs.at(i).viewId == viewId) {
                    viewU = fvs.at(i).u;
                    const QPointF d = probe - fvs.at(i).center;
                    probeS = d.x() * viewU.x() + d.y() * viewU.y();
                    probeZ = -(d.x() * fvs.at(i).n.x() + d.y() * fvs.at(i).n.y());
                    newViewOk = true;
                }
        }
    }
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QMap<QString, QVariant> &pr = it.value().props;
        if (it.value().type != QLatin1String("MechExtrude") || !pr.value(QStringLiteral("PlateBoss")).toBool() ||
            pr.value(QStringLiteral("EdgeFillet")).toBool() || pr.value(QStringLiteral("Cut")).toBool() ||
            pr.value(QStringLiteral("Host")).toString() != plate)
            continue;
        //   대칭 짝(SymMirror)은 스케치가 원본 자리에 있으므로 입체로 판정 (2026-12-28)
        if (pr.value(QStringLiteral("ViewId")).toString() != viewId ||
            !pr.value(QStringLiteral("SymMirror")).toString().isEmpty()) {
            // 다른 방향 뷰에서 만든 돌기 (2026-12-03): 새 뷰의 안쪽 점 (s, Z) 에서 보는 방향(−n)으로 들어가는 선이
            //   그 돌기 입체(깊이 Z 의 단면 구간 × 법선 t)를 지나면 받침
            if (!newViewOk)
                continue;
            ExtrudeInfo b;
            if (!resolve(scene, it.key(), b) || b.rings.isEmpty() || b.filletPath)
                continue;
            // 대칭 짝 자리에 같은(또는 더 큰) 스케치를 그린 것이면 그 위에 쌓지 않음 — 같은 자리에 다시 만든 것
            if (pr.value(QStringLiteral("ViewId")).toString() == viewId) {
                double sb = 0.0, sr = 0.0;
                for (int r = 0; r < b.rings.size(); ++r)
                    sb = std::max(sb, std::fabs(ringArea(b.rings.at(r))));
                const QPolygonF ring = outerRing(region);
                sr = std::fabs(ringArea(ring));
                if (sr > 0.98 * sb)
                    continue;
            }
            // 그 돌기 단면 (s', Z) 를 깊이 Zp 에서 가로로 자른 s' 구간
            QList<double> ss;
            for (int r = 0; r < b.rings.size(); ++r) {
                const QPolygonF &g = b.rings.at(r);
                for (int k = 0; k < g.size(); ++k) {
                    const QPointF p = g.at(k), q = g.at((k + 1) % g.size());
                    if ((p.y() > probeZ) == (q.y() > probeZ))
                        continue;
                    ss << p.x() + (probeZ - p.y()) * (q.x() - p.x()) / (q.y() - p.y());
                }
            }
            std::sort(ss.begin(), ss.end());
            const double ang = qDegreesToRadians(b.angleDeg);
            const QPointF bn(std::cos(ang), std::sin(ang)), bu(-std::sin(ang), std::cos(ang));
            bool hit = false;
            for (int k = 0; k + 1 < ss.size() && !hit; k += 2) {
                // 발자국 사각 꼭짓점을 새 뷰 가로 s 로 → 새 스케치 s 가 그 범위 안이면 선이 지나감 (볼록 사각)
                double lo = 1e300, hi = -1e300;
                const QPointF cs[4] = {b.a0 + bn * b.x0 + bu * ss.at(k), b.a0 + bn * b.x1 + bu * ss.at(k),
                                       b.a0 + bn * b.x1 + bu * ss.at(k + 1), b.a0 + bn * b.x0 + bu * ss.at(k + 1)};
                for (int c = 0; c < 4; ++c) {
                    const double sv = (cs[c].x() - plateA0.x()) * viewU.x() + (cs[c].y() - plateA0.y()) * viewU.y();
                    lo = std::min(lo, sv);
                    hi = std::max(hi, sv);
                }
                hit = probeS > lo + 1e-9 && probeS < hi - 1e-9;
            }
            if (hit)
                out << it.key();
            continue;
        }
        // 기존 돌기 공간의 바깥 윤곽(가장 큰 고리 — 새 스케치가 쪼개 구멍처럼 보여도 바깥 윤곽으로 봄)
        const QList<QPolygonF> polys = bossRegion(scene, pr).toSubpathPolygons();
        int bi = -1;
        double best = 0.0;
        for (int i = 0; i < polys.size(); ++i) {
            double a2 = 0.0;
            const QPolygonF &g = polys.at(i);
            for (int k = 0; k < g.size(); ++k)
                a2 += g.at(k).x() * g.at((k + 1) % g.size()).y() - g.at((k + 1) % g.size()).x() * g.at(k).y();
            if (std::fabs(a2) > best) {
                best = std::fabs(a2);
                bi = i;
            }
        }
        if (bi >= 0 && polys.at(bi).containsPoint(probe, Qt::OddEvenFill))
            out << it.key();
    }
    return out;
}

QString ExtrudeFeature::registerPlateBoss(MyGraphicsScene *scene, QUndoStack *undo, const QString &plate,
                                          const QString &viewId, int viewKind, const QRectF &box,
                                          const QList<QPointF> &picks, const QPainterPath &region, const QString &name,
                                          double depth, bool merge, QString *error, bool cut, bool through,
                                          bool fromEnd, double startOffset)
{
    if (!scene || region.isEmpty() || plate.isEmpty()) {
        if (error)
            *error = QStringLiteral("돌출할 공간 또는 판의 투상도를 찾지 못했습니다.");
        return QString();
    }
    // 같은 스케치로 예전에 (투상도 밖으로 판정되어) 따로 만들어진 단독 판이 있으면 지운다 —
    //   스케치를 돌기·파내기가 함께 쓰게 되면 선을 지워 없앨 수도 없어 3D 에 떠 있는 상자로 남았음 (2026-11-27)
    removeSameStandalone(scene, undo, region, true, QStringList{plate});
    if (scene->symbolRegistry()->hasSymbol(plate) == false) {
        if (error)
            *error = QStringLiteral("판을 찾지 못했습니다.");
        return QString();
    }
    QMap<QString, QVariant> props;
    QStringList bases;
    bool conceal = false;
    // 대칭면·관통 판정 기하는 짝 기록 만들 때 다시 씀 (등록 뒤 캐시 밖에서 다시 계산하면 느림, 2026-12-08)
    PartSymmetry::Planes planes;
    ExtrudeInfo probeGeom;
    bool probeOk = false;
    {
        // 받침 찾기·관통 판정은 판·돌기 모양(resolve)을 여러 번 계산함 → 등록 전까지 한 번만 계산 (속도, 2026-12-08:
        //   측면도 원 관통 파내기 등록에 디버그 2 초 가까이 걸렸음). 등록(registerPart)은 이 블록 밖에서
        PartPlacement::CacheScope cache(scene);
        // 돌기 위 돌기·파내기: 이 스케치를 품은 기존 돌기 = 받침 (등록 때 정해 기록 — 순환 없음, 2026-12-03)
        bases = bossBases(scene, plate, viewId, region);
        if (!bases.isEmpty())
            props[QStringLiteral("OnBosses")] = bases.join(QLatin1Char(','));
        // 파내기 단면 변이 판 덩어리 바깥면과 겹치면(그쪽으로 관통) 스케치 선을 숨긴다 — 그 뷰에는 열린 변을 뺀 윤곽을 자동으로 그림
        //   (사용자 요청 2026-11-27: 판 밑변까지 그린 포켓의 아랫변이 보이지 않게). 숨긴 동안 공간은 등록 모양(Region)을 씀
        if (cut) {
            ExtrudeInfo probe;
            probe.cut = true;
            probe.through = through;
            if (PlateView::bossSection(scene, plate, viewId, region, depth, false, probe, bases)) {
                probeGeom = probe;
                probeOk = true;
                double zLo = 0.0, zHi = 0.0, sLo = 0.0, sHi = 0.0;
                if (PlateView::outerExtents(scene, plate, probe.a0, probe.angleDeg, zLo, zHi, sLo, sHi)) {
                    const double etol = std::max(1e-3, 1e-5 * std::max(sHi - sLo, zHi - zLo));
                    for (int r = 0; r < probe.rings.size() && !conceal; ++r)
                        for (int k = 0; k < probe.rings.at(r).size() && !conceal; ++k)
                            conceal = PlateView::onOuterExtent(probe.rings.at(r).at(k),
                                                               probe.rings.at(r).at((k + 1) % probe.rings.at(r).size()),
                                                               zLo, zHi, sLo, sHi, etol);
                }
            }
        }
        // 대칭 편집: 켜진 대칭면 (판 기준점 계산도 같은 캐시로). 파내기만 보던 것을 돌기도 (2026-12-28, 사용자 보고)
        planes = PartSymmetry::planesOf(scene, plate);
    }
    if (conceal)
        props[QStringLiteral("SketchConcealed")] = true;
    props[QStringLiteral("Name")] = name;
    props[QStringLiteral("Host")] = plate;
    props[QStringLiteral("ViewId")] = viewId;
    props[QStringLiteral("ViewKind")] = viewKind;
    props[QStringLiteral("PlateBoss")] = true;
    props[QStringLiteral("Cut")] = cut;
    props[QStringLiteral("Through")] = through;
    props[QStringLiteral("Box")] = QString::fromUtf8(
        QJsonDocument(QJsonArray{box.x(), box.y(), box.width(), box.height()}).toJson(QJsonDocument::Compact));
    QJsonArray pa;
    for (int i = 0; i < picks.size(); ++i)
        pa.append(QJsonArray{picks.at(i).x(), picks.at(i).y()});
    props[QStringLiteral("Picks")] = QString::fromUtf8(QJsonDocument(pa).toJson(QJsonDocument::Compact));
    props[QStringLiteral("Region")] = regionJson(region);
    // 투상도 선 없이는 같은 공간을 다시 찾을 수 없으면(빗변만 그린 리브 등) 사용자 선의 자리를 적어 둠 (bossRegion)
    if (!conceal) {
        const QPainterPath plain = repickRegion(scene, box, picks, regionJson(region), QStringList{viewId}, true);
        const QRectF nb = region.boundingRect();
        const double tol = std::max(0.05, 0.005 * std::max(nb.width(), nb.height()));
        if (!sameRect(plain.boundingRect(), nb, tol) || !sameRing(outerRing(plain), outerRing(region))) {
            const QString mask = sketchMask(scene, region);
            if (mask.contains(QLatin1Char('1')))
                props[QStringLiteral("SketchMask")] = mask;
        }
    }
    // 안쪽에서 시작 (돌기만): 시작 거리 = 부품의 보는 쪽 끝면에서 안쪽으로
    const bool inside = fromEnd && !cut;
    if (inside)
        props[QStringLiteral("FromEnd")] = true;
    props[QStringLiteral("Offset")] = inside ? startOffset : 0.0;
    props[QStringLiteral("Depth")] = depth;
    props[QStringLiteral("Merge")] = merge;
    const QPointF ref = region.boundingRect().topLeft();
    // 스케치 숨김은 undo 와 함께 다시 계산되도록 등록 앞뒤로 숨김 적용 명령을 넣는다 (BoolMenu::setSketch 와 같은 방식)
    if (conceal)
        ProjectionView::pushApplyConcealed(undo, scene);
    else
        ProjectionView::guardFrontSection(undo, scene);
    // 대칭 편집 (2026-12-08, 사용자 요청: 단면 정면에 좌우 대칭이 켜져 있으면 측면도 파내기를 대칭면에도):
    //   판 묶음에 켜진 대칭면이 있으면 짝 묶음 id 를 붙여 두고, 등록 뒤 거울 자리 기록을 만든다
    if (planes.any())
        props[QStringLiteral("SymGroup")] = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QString uuid = MechPartTag::registerPart(scene, undo, nullptr, QStringLiteral("MechExtrude"), name, props,
                                                   ref, 0.0, &ref);
    if (!uuid.isEmpty() && planes.any())
        registerBossMirrors(scene, undo, uuid, props, planes, name, ref, probeOk ? &probeGeom : nullptr);
    if (conceal)
        ProjectionView::pushApplyConcealed(undo, scene);
    if (uuid.isEmpty() && error)
        *error = QStringLiteral("부품 등록에 실패했습니다.");
    return uuid;
}

void ExtrudeFeature::registerBossMirrors(MyGraphicsScene *scene, QUndoStack *undo, const QString &uuid,
                                         const QMap<QString, QVariant> &props, const PartSymmetry::Planes &planes,
                                         const QString &name, const QPointF &ref, const ExtrudeInfo *geom)
{
    ExtrudeInfo base;
    if (geom)
        base = *geom;                                   // 등록 전 관통 판정에서 계산한 같은 기하
    else if (!ExtrudeFeature::resolve(scene, uuid, base))
        return;
    if (base.rings.isEmpty())
        return;
    // 켜진 대칭면 조합 (x, y, z, xy, xz, yz, xyz) — 원래 자리·이미 만든 짝과 같은 자리면 건너뜀 (대칭면 위 파내기)
    QStringList codes;
    const char axes[3] = {'x', 'y', 'z'};
    const bool on[3] = {planes.x, planes.y, planes.z};
    for (int mask = 1; mask < 8; ++mask) {
        QString c;
        bool ok = true;
        for (int a = 0; a < 3; ++a)
            if (mask & (1 << a)) {
                ok = ok && on[a];
                c += QLatin1Char(axes[a]);
            }
        if (ok)
            codes << c;
    }
    QList<QRectF> fronts;
    QList<QPair<double, double>> zs;
    {
        QRectF f;
        double z0 = 0.0, z1 = 0.0;
        bossFootprint(base, f, z0, z1);
        fronts << f;
        zs << qMakePair(z0, z1);
    }
    const double tol = 1e-3;
    // 거울 자리에 손으로 그려 만든 같은 돌기·파내기가 이미 있으면 짝을 또 만들지 않음 (구멍 짝과 같은 규칙, 2026-12-28)
    PartPlacement::CacheScope cache(scene);
    const QList<ExtrudeInfo> have = PlateView::bosses(scene, base.host.isEmpty() ? props.value(QStringLiteral("Host")).toString() : base.host);
    const QRectF sketchBox = ExtrudeFeature::currentArea(scene, uuid).boundingRect();
    const QString sketchView = props.value(QStringLiteral("ViewId")).toString();
    for (int i = 0; i < codes.size(); ++i) {
        const QString &c = codes.at(i);
        ExtrudeInfo m = base;
        mirrorBossInfo(m, c.contains(QLatin1Char('x')), planes.xc, c.contains(QLatin1Char('y')), planes.yc,
                       c.contains(QLatin1Char('z')), planes.zc);
        QRectF f;
        double z0 = 0.0, z1 = 0.0;
        bossFootprint(m, f, z0, z1);
        bool same = false;
        for (int k = 0; k < fronts.size() && !same; ++k)
            same = std::fabs(f.left() - fronts.at(k).left()) < tol && std::fabs(f.right() - fronts.at(k).right()) < tol &&
                   std::fabs(f.top() - fronts.at(k).top()) < tol && std::fabs(f.bottom() - fronts.at(k).bottom()) < tol &&
                   std::fabs(z0 - zs.at(k).first) < tol && std::fabs(z1 - zs.at(k).second) < tol;
        if (same || bossExists(scene, have, m, sketchView, sketchBox))
            continue;
        fronts << f;
        zs << qMakePair(z0, z1);
        QMap<QString, QVariant> mp = props;
        mp[QStringLiteral("SymMirror")] = c;
        mp[QStringLiteral("SymMx")] = planes.xc - base.a0.x();
        mp[QStringLiteral("SymMy")] = planes.yc - base.a0.y();
        mp[QStringLiteral("SymMz")] = planes.zc;
        QPointF r = ref;
        MechPartTag::registerPart(scene, undo, nullptr, QStringLiteral("MechExtrude"), name, mp, r, 0.0, &r);
    }
}

QList<ExtrudeFeature::SketchCopy> ExtrudeFeature::sketchesCopiedBy(MyGraphicsScene *scene,
                                                                   const QSet<QGraphicsItem *> &copied)
{
    QList<SketchCopy> out;
    // 바깥 윤곽 선이 모두 든 기록 = 옮기면 따라가는 기록과 같은 판정
    const QStringList ids = sketchesMovedBy(scene, copied).keys();
    for (int i = 0; i < ids.size(); ++i) {
        SketchCopy sc;
        if (snapshotSketch(scene, ids.at(i), copied, sc))
            out << sc;
    }
    return out;
}

void ExtrudeFeature::tagPasteSketches(MyGraphicsScene *scene,
                                      const QList<QPair<QGraphicsItem *, QGraphicsItem *>> &pairs)
{
    QSet<QGraphicsItem *> from;
    for (int i = 0; i < pairs.size(); ++i)
        from.insert(pairs.at(i).first);
    const QList<SketchCopy> list = sketchesCopiedBy(scene, from);
    for (int k = 0; k < list.size(); ++k) {
        QSet<QGraphicsItem *> sk;
        collectSketch(from.values(), list.at(k).region, sk);
        for (int i = 0; i < pairs.size(); ++i)
            if (sk.contains(pairs.at(i).first)) {
                QStringList tags = pairs.at(i).second->data(MECH_PASTE_EXTRUDE).toString().split(QLatin1Char(';'), Qt::SkipEmptyParts);
                tags << QStringLiteral("%1#%2").arg(list.at(k).uuid).arg(sk.size());
                pairs.at(i).second->setData(MECH_PASTE_EXTRUDE, tags.join(QLatin1Char(';')));
            }
    }
}

QList<ExtrudeFeature::SketchCopy> ExtrudeFeature::pastedSketchesIn(MyGraphicsScene *scene,
                                                                   const QSet<QGraphicsItem *> &moved,
                                                                   const QStringList &following)
{
    QList<SketchCopy> out;
    if (!scene)
        return out;
    // 표시별로 모음 ("돌출 UUID#선 수" → 옮기는 선들)
    QMap<QString, QSet<QGraphicsItem *>> tagged;
    for (QSet<QGraphicsItem *>::const_iterator m = moved.constBegin(); m != moved.constEnd(); ++m) {
        const QStringList tags = (*m)->data(MECH_PASTE_EXTRUDE).toString().split(QLatin1Char(';'), Qt::SkipEmptyParts);
        for (int t = 0; t < tags.size(); ++t)
            tagged[tags.at(t)].insert(*m);
    }
    for (QMap<QString, QSet<QGraphicsItem *>>::const_iterator it = tagged.constBegin(); it != tagged.constEnd(); ++it) {
        const QString uuid = it.key().section(QLatin1Char('#'), 0, 0);
        if (following.contains(uuid) || !scene->symbolRegistry()->hasSymbol(uuid))
            continue;                                   // 다른 도면에 붙여넣었거나 원본과 함께 옮김
        // 아직 원본과 겹친 자리에 있어야 함 — 한 번 옮긴 뒤에는 새 기록이 따라가므로 다시 만들지 않음
        QSet<QGraphicsItem *> onIt;
        collectSketch(it.value().values(), currentArea(scene, uuid), onIt);
        SketchCopy sc;
        if (onIt.size() >= it.key().section(QLatin1Char('#'), 1).toInt() && snapshotSketch(scene, uuid, onIt, sc))
            out << sc;
    }
    return out;
}

int ExtrudeFeature::setRoundR(MyGraphicsScene *scene, QUndoStack *undo, const QString &uuid, const QString &key,
                              double r, bool onlyThis)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(uuid))
        return 0;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    QStringList ids{uuid};
    if (!onlyThis)
        ids << PartSymmetry::partners(scene, uuid);     // 대칭 짝도 같은 값
    int n = 0;
    for (int i = 0; i < ids.size(); ++i) {
        const SymbolInfo old = reg->symbolInfo(ids.at(i));
        if (!old.props.value(QStringLiteral("PlateBoss")).toBool() ||
            std::fabs(old.props.value(key).toDouble() - r) < 1e-9)
            continue;
        SymbolInfo now = old;
        if (r > 1e-9)
            now.props[key] = r;
        else
            now.props.remove(key);
        if (undo) {
            undo->push(new UnregisterSymbolCommand(reg, ids.at(i), old));
            undo->push(new RegisterSymbolCommand(reg, ids.at(i), now));
        } else {
            reg->unregisterSymbol(ids.at(i));
            reg->registerSymbol(ids.at(i), now);
        }
        ++n;
    }
    return n;
}

int ExtrudeFeature::copySketches(IAppContext *ctx, MyGraphicsScene *scene, const QList<SketchCopy> &list,
                                 const QTransform &map)
{
    if (!ctx || !scene || list.isEmpty())
        return 0;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    QUndoStack *undo = ctx->undoStack();
    // 받침 돌기부터 (돌기 위 돌기는 새 받침을 찾아야 함)
    QList<SketchCopy> todo = list, ordered;
    while (!todo.isEmpty()) {
        int pick = 0;
        for (int i = 0; i < todo.size(); ++i) {
            const QStringList bases = reg->symbolInfo(todo.at(i).uuid).props.value(QStringLiteral("OnBosses")).toString()
                                          .split(QLatin1Char(','), Qt::SkipEmptyParts);
            bool wait = false;
            for (int k = 0; k < todo.size() && !wait; ++k)
                wait = k != i && bases.contains(todo.at(k).uuid);
            if (!wait) {
                pick = i;
                break;
            }
        }
        ordered << todo.takeAt(pick);
    }
    QSet<QString> hosts;
    int made = 0, there = 0, away = 0, noR = 0;
    for (int i = 0; i < ordered.size(); ++i) {
        const SketchCopy &sc = ordered.at(i);
        if (!reg->hasSymbol(sc.uuid))
            continue;
        const SymbolInfo info = reg->symbolInfo(sc.uuid);
        const QMap<QString, QVariant> &p = info.props;
        const QString host = p.value(QStringLiteral("Host")).toString(), viewId = p.value(QStringLiteral("ViewId")).toString();
        const int kind = p.value(QStringLiteral("ViewKind")).toInt();
        const double depth = p.value(QStringLiteral("Depth")).toDouble(), offset = p.value(QStringLiteral("Offset")).toDouble();
        const bool cut = p.value(QStringLiteral("Cut")).toBool(), through = p.value(QStringLiteral("Through")).toBool();
        const bool merge = p.value(QStringLiteral("Merge")).toBool(), fromEnd = p.value(QStringLiteral("FromEnd")).toBool();
        const QPainterPath region = map.map(sc.region);
        const QRectF box = map.mapRect(sc.box);
        QList<QPointF> picks;
        for (int k = 0; k < sc.picks.size(); ++k)
            picks << map.map(sc.picks.at(k));
        // 이름: 끝 번호를 떼고 등록이 새 번호를 붙임 (돌기-1 → 돌기-2)
        QString name = info.name;
        const int dash = name.lastIndexOf(QLatin1Char('-'));
        bool isNo = false;
        if (dash > 0)
            name.mid(dash + 1).toInt(&isNo);
        if (isNo)
            name.truncate(dash);
        const QPointF c = region.boundingRect().center();
        QString err, uuid;
        if (p.value(QStringLiteral("PlateBoss")).toBool()) {
            // 같은 부품의 같은 뷰 안인가
            bool inView = false;
            const QList<PlateView::FaceView> fvs = PlateView::views(scene, host);
            for (int v = 0; v < fvs.size() && !inView; ++v)
                inView = fvs.at(v).viewId == viewId && fvs.at(v).poly.containsPoint(c, Qt::OddEvenFill);
            if (inView && !p.value(QStringLiteral("SketchMask")).toString().isEmpty()) {
                // 투상도 선을 경계로 함께 쓰는 공간(리브 등)은 새 자리에서도 막혀야 함
                const QPainterPath again = repickWithViewEdges(scene, box, picks, region, viewId);
                inView = sameRing(outerRing(again), outerRing(region)) &&
                         sameRect(again.boundingRect(), region.boundingRect(), 0.05);
            }
            if (!inView) {
                ++away;
                continue;
            }
            // 그 자리에 같은 것이 이미 있으면 (대칭 짝 자리로 복사 등) 또 만들지 않음
            {
                PartPlacement::CacheScope cache(scene);
                ExtrudeInfo probe;
                probe.plateBoss = true;
                probe.cut = cut;
                probe.through = through;
                probe.fromEnd = fromEnd && !cut;
                probe.offset = offset;
                probe.depth = depth;
                if (PlateView::bossSection(scene, host, viewId, region, depth, merge, probe,
                                           bossBases(scene, host, viewId, region)) &&
                    bossExists(scene, PlateView::bosses(scene, host), probe)) {
                    ++there;
                    continue;
                }
            }
            uuid = registerPlateBoss(scene, undo, host, viewId, kind, box, picks, region, name, depth, merge, &err, cut,
                                     through, fromEnd, offset);
        } else if (p.value(QStringLiteral("PlateFront")).toBool()) {
            const QString at = plateAt(scene, c, 1e-3);
            const QString into = reg->symbolInfo(host).props.value(QStringLiteral("BoolInto")).toString();
            if (at.isEmpty() || (at != host && at != into)) {
                ++away;
                continue;
            }
            uuid = registerPlateFrontCut(scene, undo, host, box, picks, region, name, depth, through, &err);
        } else {
            QString h2, v2;                             // 회전체 측면도에 그린 돌출·파내기
            int k2 = 0;
            if (!findHostView(scene, region, h2, v2, k2) || h2 != host || v2 != viewId) {
                ++away;
                continue;
            }
            uuid = registerExtrude(scene, undo, host, viewId, kind, box, picks, region, name, offset, depth, merge, &err,
                                   cut, through);
        }
        if (uuid.isEmpty())
            continue;
        ++made;
        hosts.insert(host);
        // 원형 돌기의 둘레 R 도 같은 값으로 — 새 자리에 맞지 않으면(판 끝·리브에 닿음) 빼고 알림
        const double footR = p.value(QStringLiteral("FootR")).toDouble(), topR = p.value(QStringLiteral("TopR")).toDouble();
        if (footR > 0.0 || topR > 0.0) {
            bool fits = false;
            {
                PartPlacement::CacheScope cache(scene);
                ExtrudeInfo ni;
                PlateView::RoundBoss rb;
                QString why;
                fits = resolve(scene, uuid, ni) && PlateView::roundBoss(ni, rb) &&
                       PlateView::roundFits(scene, host, rb, footR, topR, why);
            }
            if (fits) {
                setRoundR(scene, undo, uuid, QStringLiteral("FootR"), footR);
                setRoundR(scene, undo, uuid, QStringLiteral("TopR"), topR);
            } else {
                ++noR;
            }
        }
    }
    for (QSet<QString>::const_iterator h = hosts.constBegin(); h != hosts.constEnd(); ++h)
        ProjectionView::regeneratePart(ctx, scene, *h);
    if (ctx->commandDock()) {
        if (made > 0)
            ctx->commandDock()->logMessage(QObject::tr("스케치와 함께 돌출·파내기 %1개도 같은 값으로 복사했습니다.").arg(made),
                                           CommandDock::Info);
        if (noR > 0)
            ctx->commandDock()->logMessage(QObject::tr("새 자리에 R 이 맞지 않아(판 끝·옆 돌기에 닿음) 돌기 %1개는 R 없이 복사했습니다.").arg(noR),
                                           CommandDock::Warning);
        if (there > 0)
            ctx->commandDock()->logMessage(QObject::tr("그 자리에 같은 돌출·파내기가 이미 있어 선만 복사했습니다."),
                                           CommandDock::Info);
        if (away > 0)
            ctx->commandDock()->logMessage(QObject::tr("새 자리가 같은 뷰 밖이거나 막힌 공간이 아니어서 돌출·파내기 %1개는 선만 복사했습니다.").arg(away),
                                           CommandDock::Info);
    }
    return made;
}

QString ExtrudeFeature::registerPlateFrontCut(MyGraphicsScene *scene, QUndoStack *undo, const QString &plate,
                                              const QRectF &box, const QList<QPointF> &picks,
                                              const QPainterPath &region, const QString &name, double depth,
                                              bool through, QString *error)
{
    if (!scene || region.isEmpty() || plate.isEmpty()) {
        if (error)
            *error = QStringLiteral("파낼 공간 또는 판을 찾지 못했습니다.");
        return QString();
    }
    // 판을 통째로 없애는 파내기는 막음 (혼자 있는 판의 전체 공간을 두께만큼·관통으로)
    {
        const QMap<QString, QVariant> hp = scene->symbolRegistry()->symbolInfo(plate).props;
        ExtrudeInfo pe;
        if (boolEntries(hp).isEmpty() && hp.value(QStringLiteral("BoolInto")).toString().isEmpty() &&
            attachedTo(scene, plate).isEmpty() && resolve(scene, plate, pe) &&
            (through || depth >= pe.x1 - pe.x0 - 1e-6) && overlapRatio(ringsPath(pe.rings), region) > 0.9999) {
            if (error)
                *error = QStringLiteral("판 전체를 끝까지 파내면 남는 것이 없습니다. 깊이를 판 두께보다 얕게 하거나 판을 지우세요.");
            return QString();
        }
    }
    // 같은 스케치로 예전에 따로 만들어진 단독 판이 있으면 지운다 (합치기에 쓰인 판·주인 판은 남김)
    removeSameStandalone(scene, undo, region, true, QStringList{plate});
    // 고른 판이 부품 합치기로 다른 판(A)에 합쳐진 판 B 면 주인은 A 로 — 투상도·3D 가 A 기준으로 파내기를 모은다
    //   (예전엔 B 가 주인이 되어 투상도 숨은선·3D 표시가 빠졌음, 2026-11-27). 깊이는 resolve 가 덮는 판들의 윗면에서 잼
    QString host = plate;
    const QString into = scene->symbolRegistry()->symbolInfo(plate).props.value(QStringLiteral("BoolInto")).toString();
    if (!into.isEmpty() && scene->symbolRegistry()->hasSymbol(into))
        host = into;
    QMap<QString, QVariant> props;
    props[QStringLiteral("Name")] = name;
    props[QStringLiteral("Host")] = host;
    props[QStringLiteral("PlateFront")] = true;
    props[QStringLiteral("Cut")] = true;
    props[QStringLiteral("Through")] = through;
    props[QStringLiteral("Box")] = QString::fromUtf8(
        QJsonDocument(QJsonArray{box.x(), box.y(), box.width(), box.height()}).toJson(QJsonDocument::Compact));
    QJsonArray pa;
    for (int i = 0; i < picks.size(); ++i)
        pa.append(QJsonArray{picks.at(i).x(), picks.at(i).y()});
    props[QStringLiteral("Picks")] = QString::fromUtf8(QJsonDocument(pa).toJson(QJsonDocument::Compact));
    props[QStringLiteral("Region")] = regionJson(region);
    props[QStringLiteral("Offset")] = 0.0;
    props[QStringLiteral("Depth")] = depth;
    props[QStringLiteral("Merge")] = false;
    const QPointF ref = region.boundingRect().topLeft();
    const QString uuid = MechPartTag::registerPart(scene, undo, nullptr, QStringLiteral("MechExtrude"), name, props,
                                                   ref, 0.0, &ref);
    if (uuid.isEmpty() && error)
        *error = QStringLiteral("부품 등록에 실패했습니다.");
    return uuid;
}

QString ExtrudeFeature::registerExtrude(MyGraphicsScene *scene, QUndoStack *undo, const QString &host,
                                        const QString &viewId, int viewKind, const QRectF &box,
                                        const QList<QPointF> &picks, const QPainterPath &region,
                                        const QString &name, double offset, double depth, bool merge,
                                        QString *error, bool cut, bool through, bool keepInside,
                                        const QString &keepSketch)
{
    if (!scene || region.isEmpty() || host.isEmpty()) {
        if (error)
            *error = QStringLiteral("돌출할 공간 또는 측면도를 찾지 못했습니다.");
        return QString();
    }
    // 같은 측면도의 같은 공간을 다시 돌출(파내기)한 경우: 옛 기록을 지우고 새 값으로 대체 (undo 가능)
    //   — 정면도 선만 지우고 다시 돌출하면 옛 기록이 남아 두 돌출이 겹쳐 그려지던 문제
    {
        SceneSymbolRegistry *reg = scene->symbolRegistry();
        const QMap<QString, SymbolInfo> all = reg->allSymbols();   // 복사 (도는 중에 지움)
        const double tiny = 1e-3;
        QPointF svc;
        const bool hasC = sideViewCenter(scene, host, viewId, svc);
        for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
            const QMap<QString, QVariant> &p = it.value().props;
            if (it.value().type != QLatin1String("MechExtrude") || p.value(QStringLiteral("Standalone")).toBool() ||
                p.value(QStringLiteral("PlateBoss")).toBool() || p.value(QStringLiteral("PlateFront")).toBool() ||
                p.value(QStringLiteral("Host")).toString() != host ||
                p.value(QStringLiteral("ViewKind")).toInt() != viewKind || p.value(QStringLiteral("Cut")).toBool() != cut ||
                p.value(QStringLiteral("KeepInside")).toBool() != keepInside)
                continue;
            // 옛 기록의 지금 공간 — 같은 방향(좌/우)이면 다른(숨긴·지운 뒤 다시 만든) 측면도 기록도 비교:
            //   옛 기록은 자기 측면도 중심 기준 위치를 새 측면도 중심 기준으로 옮겨 비교 (측면도가 옮겨졌으면 따라감, 못 찾으면 stale)
            const QString oldView = p.value(QStringLiteral("ViewId")).toString();
            QPointF oc;
            const bool hasOld = sideViewCenter(scene, host, oldView, oc);
            bool stale = false;
            QPainterPath old, oldAbs;
            if (hasC && hasOld) {
                oldAbs = hostExtrudeRegion(scene, p, oldView, oc, &stale);   // 도면 위 그 공간
                old = oldAbs.translated(svc - oc);                           // 새 측면도 기준으로 옮긴 것
            } else if (oldView == viewId) {
                old = regionFromJson(p.value(QStringLiteral("Region")).toString());
            }
            if (old.isEmpty())
                continue;
            QRectF d1 = old.subtracted(region).boundingRect();
            QRectF d2 = region.subtracted(old).boundingRect();
            bool same = !((d1.width() >= tiny && d1.height() >= tiny) || (d2.width() >= tiny && d2.height() >= tiny));
            if (!same && !stale && !oldAbs.isEmpty()) {
                // 다른 측면도에 묶인 옛 기록이 지금 도면의 같은 스케치(공간)를 찾고 있음 → 같은 돌출을 다시 한 것
                const QRectF nb = region.boundingRect();
                const double tolA = std::max(0.05, 0.005 * std::max(nb.width(), nb.height()));
                d1 = oldAbs.subtracted(region).boundingRect();
                d2 = region.subtracted(oldAbs).boundingRect();
                same = !((d1.width() >= tolA && d1.height() >= tolA) || (d2.width() >= tolA && d2.height() >= tolA));
            }
            if (!same && stale) {
                // 다시 못 찾는 옛 기록(스케치를 옮긴 뒤 고른 점이 빈 곳)이 같은 모양이면 옮겨서 다시 돌출한 것 → 대체
                //   원호가 섞인 윤곽은 다시 찾을 때마다 꼭짓점이 조금씩 달라 넉넉한 허용오차(크기의 0.5 %)로 비교
                const QRectF nb = region.boundingRect(), ob = old.boundingRect();
                const double tolM = std::max(0.05, 0.005 * std::max(nb.width(), nb.height()));
                if (std::fabs(nb.width() - ob.width()) < tolM && std::fabs(nb.height() - ob.height()) < tolM) {
                    const QPainterPath moved = old.translated(nb.center() - ob.center());
                    d1 = moved.subtracted(region).boundingRect();
                    d2 = region.subtracted(moved).boundingRect();
                    same = !((d1.width() >= tolM && d1.height() >= tolM) || (d2.width() >= tolM && d2.height() >= tolM));
                }
            }
            if (!same)
                continue;                               // 다른 공간
            if (keepInside)                             // 옛 자리에 숨겨 둔 스케치도 함께 (안 그러면 다시 나타남)
                OutlineKeep::dropRecords(scene, undo, QStringList{it.key()}, keepSketch);
            else if (undo)
                undo->push(new UnregisterSymbolCommand(reg, it.key(), it.value()));
            else
                reg->unregisterSymbol(it.key());
        }
        // 예전에 측면도를 지워 남은 윤곽 기록과 숨은 스케치 정리 (2026-12-27 전에 만든 도면)
        if (keepInside)
            OutlineKeep::dropRecords(scene, undo, OutlineKeep::orphans(scene, host), keepSketch);
    }
    QMap<QString, QVariant> props;
    props[QStringLiteral("Name")] = name;
    props[QStringLiteral("Host")] = host;
    props[QStringLiteral("ViewId")] = viewId;
    props[QStringLiteral("ViewKind")] = viewKind;
    props[QStringLiteral("Box")] = QString::fromUtf8(
        QJsonDocument(QJsonArray{box.x(), box.y(), box.width(), box.height()}).toJson(QJsonDocument::Compact));
    QJsonArray pa;
    for (int i = 0; i < picks.size(); ++i)
        pa.append(QJsonArray{picks.at(i).x(), picks.at(i).y()});
    props[QStringLiteral("Picks")] = QString::fromUtf8(QJsonDocument(pa).toJson(QJsonDocument::Compact));
    props[QStringLiteral("Region")] = regionJson(region);
    props[QStringLiteral("Offset")] = offset;
    props[QStringLiteral("Depth")] = depth;
    props[QStringLiteral("Merge")] = merge && !cut;
    props[QStringLiteral("Cut")] = cut;
    if (cut && through)
        props[QStringLiteral("Through")] = true;
    // 등록 때 측면도 중심 — 측면도(와 스케치)를 옮기면 고른 점·모양을 그만큼 옮겨 다시 찾는다
    {
        QPointF c;
        if (sideViewCenter(scene, host, viewId, c)) {
            props[QStringLiteral("ViewCx")] = c.x();
            props[QStringLiteral("ViewCy")] = c.y();
        }
        if (keepInside) {                               // 윤곽 안쪽만 남기기 (2026-12-27, OutlineKeep)
            props[QStringLiteral("KeepInside")] = true;
            props[QStringLiteral("Through")] = through;
            props[QStringLiteral("KeepSketch")] = keepSketch;   // 숨길 스케치 선들
            props[QStringLiteral("KeepSx")] = c.x();            // 그 선들이 있는 측면도 중심
            props[QStringLiteral("KeepSy")] = c.y();
            const QList<ProjectionView::SideViewInfo> mv = PartPlacement::mergedSideViews(scene, host);
            for (int i = 0; i < mv.size(); ++i)         // 합친 판의 측면도에서 만든 기록
                if (mv.at(i).viewId == viewId)
                    props[QStringLiteral("MergedU")] = mv.at(i).u.x();
        }
    }
    const QPointF ref = region.boundingRect().topLeft();
    // 스케치 숨김은 실행 취소와 함께 다시 계산되도록 등록 앞뒤로 숨김 적용
    if (keepInside)
        ProjectionView::pushApplyConcealed(undo, scene);
    const QString uuid = MechPartTag::registerPart(scene, undo, nullptr, QStringLiteral("MechExtrude"), name, props,
                                                   ref, 0.0, &ref);
    if (keepInside)
        ProjectionView::pushApplyConcealed(undo, scene);
    if (uuid.isEmpty() && error)
        *error = QStringLiteral("부품 등록에 실패했습니다.");
    return uuid;
}

QList<QPolygonF> ExtrudeFeature::pathRings(const QPainterPath &path)
{
    QList<QPolygonF> rings;
    const QList<QPolygonF> polys = path.toSubpathPolygons();
    for (int i = 0; i < polys.size(); ++i) {
        QPolygonF r;
        for (int k = 0; k < polys.at(i).size(); ++k)
            if (r.isEmpty() || QLineF(r.last(), polys.at(i).at(k)).length() > 1e-6)
                r << polys.at(i).at(k);
        while (r.size() > 1 && QLineF(r.first(), r.last()).length() < 1e-6)
            r.removeLast();
        if (r.size() >= 3 && std::fabs(ringArea(r)) > 1e-6)
            rings << r;
    }
    return orientRings(rings);
}

QString ExtrudeFeature::lastRepickWhy()
{
    return g_repickWhy;
}

int ExtrudeFeature::refreshHiddenRegions(MyGraphicsScene *scene)
{
    if (!scene)
        return 0;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    // 스케치선을 끈 A 와 그 B 들
    QStringList as;
    const QMap<QString, SymbolInfo> all = reg->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it)
        if (it.value().type == QLatin1String("MechExtrude") && it.value().props.value(QStringLiteral("SketchHidden")).toBool())
            as << it.key();
    if (as.isEmpty())
        return 0;
    QStringList ids;
    for (int i = 0; i < as.size(); ++i) {
        ids << as.at(i);
        const QJsonArray entries = boolEntries(all.value(as.at(i)).props);
        for (int k = 0; k < entries.size(); ++k)
            ids << entries.at(k).toObject().value(QStringLiteral("with")).toString();
    }
    // 잠시 스케치를 켠 상태로: 숨긴 스케치 선 보이기 + A 의 "끔" 표시 떼기 → 지금 선으로 공간 다시 찾기
    const QSet<QGraphicsItem *> sketch = concealedSketchItems(scene);
    QHash<QGraphicsItem *, bool> wasVisible;
    for (QSet<QGraphicsItem *>::const_iterator it = sketch.constBegin(); it != sketch.constEnd(); ++it) {
        wasVisible.insert(*it, (*it)->isVisible());
        (*it)->setVisible(true);
    }
    for (int i = 0; i < as.size(); ++i) {
        SymbolInfo info = all.value(as.at(i));
        info.props.remove(QStringLiteral("SketchHidden"));
        reg->registerSymbol(as.at(i), info);
    }
    QHash<QString, QPainterPath> regions;
    for (int i = 0; i < ids.size(); ++i)
        if (reg->hasSymbol(ids.at(i)))
            regions.insert(ids.at(i), currentArea(scene, ids.at(i)));
    // 되돌리기 (표시·보이기) + 새 모양 저장
    for (QHash<QGraphicsItem *, bool>::const_iterator it = wasVisible.constBegin(); it != wasVisible.constEnd(); ++it)
        it.key()->setVisible(it.value());
    int n = 0;
    for (int i = 0; i < ids.size(); ++i) {
        if (!all.contains(ids.at(i)))
            continue;
        SymbolInfo info = all.value(ids.at(i));             // 원래 기록 (A 는 "끔" 표시 그대로)
        const QPainterPath region = regions.value(ids.at(i));
        if (!region.isEmpty()) {
            const QString js = regionJson(region);
            if (js != info.props.value(QStringLiteral("Region")).toString()) {
                info.props[QStringLiteral("Region")] = js;
                ++n;
            }
        }
        reg->registerSymbol(ids.at(i), info);
    }
    return n;
}

// ── 합치기 연결 옮기기·정리 (2026-12-06) ──
void ExtrudeFeature::relinkBool(MyGraphicsScene *scene, QUndoStack *undo, const QMap<QString, SymbolInfo> &before,
                                const QStringList &oldIds, const QString &newId)
{
    if (!scene || oldIds.isEmpty() || newId.isEmpty())
        return;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    // 1) 새 판: 지운 옛 판 중 합치기에 쓰인 것의 Bool(A 쪽 항목)·BoolInto(B 쪽)·SketchHidden 을 물려받음
    {
        const SymbolInfo oldInfo = reg->symbolInfo(newId);
        SymbolInfo info = oldInfo;
        bool changed = false;
        for (int i = 0; i < oldIds.size(); ++i) {
            const QMap<QString, QVariant> &op = before.value(oldIds.at(i)).props;
            const QString into = op.value(QStringLiteral("BoolInto")).toString();
            if (!into.isEmpty() && !oldIds.contains(into) && info.props.value(QStringLiteral("BoolInto")).toString().isEmpty()) {
                info.props[QStringLiteral("BoolInto")] = into;
                changed = true;
            }
            const QJsonArray entries = boolEntries(op);
            if (!entries.isEmpty() && info.props.value(QStringLiteral("Bool")).toString().isEmpty()) {
                QJsonArray kept;
                for (int k = 0; k < entries.size(); ++k) {
                    const QString with = entries.at(k).toObject().value(QStringLiteral("with")).toString();
                    if (!oldIds.contains(with) && with != newId)
                        kept.append(entries.at(k));
                }
                if (!kept.isEmpty()) {
                    info.props[QStringLiteral("Bool")] = QString::fromUtf8(QJsonDocument(kept).toJson(QJsonDocument::Compact));
                    if (op.value(QStringLiteral("SketchHidden")).toBool())
                        info.props[QStringLiteral("SketchHidden")] = true;
                    changed = true;
                }
            }
        }
        if (changed) {
            if (undo)
                undo->push(new UpdateRegistryCommand(reg, newId, oldInfo, info));
            else
                reg->registerSymbol(newId, info);
        }
    }
    // 2) 다른 기록: 옛 판을 가리키던 BoolInto·Bool 항목(with)을 새 판으로
    const QMap<QString, SymbolInfo> all = reg->allSymbols();   // 복사 (도는 중에 고침)
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.key() == newId)
            continue;
        SymbolInfo info = it.value();
        bool changed = false;
        if (oldIds.contains(info.props.value(QStringLiteral("BoolInto")).toString())) {
            info.props[QStringLiteral("BoolInto")] = newId;
            changed = true;
        }
        QJsonArray entries = boolEntries(info.props);
        bool entryChanged = false;
        for (int k = 0; k < entries.size(); ++k) {
            QJsonObject e = entries.at(k).toObject();
            if (oldIds.contains(e.value(QStringLiteral("with")).toString())) {
                e[QStringLiteral("with")] = newId;
                entries[k] = e;
                entryChanged = true;
            }
        }
        if (entryChanged) {
            info.props[QStringLiteral("Bool")] = QString::fromUtf8(QJsonDocument(entries).toJson(QJsonDocument::Compact));
            changed = true;
        }
        if (!changed)
            continue;
        if (undo)
            undo->push(new UpdateRegistryCommand(reg, it.key(), it.value(), info));
        else
            reg->registerSymbol(it.key(), info);
    }
}

int ExtrudeFeature::purgeDanglingBool(MyGraphicsScene *scene, QUndoStack *undo)
{
    if (!scene)
        return 0;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const QMap<QString, SymbolInfo> all = reg->allSymbols();   // 복사 (도는 중에 고침)
    int fixed = 0;
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        SymbolInfo info = it.value();
        bool changed = false;
        // B 쪽: 묶인 A 가 없으면 풀린 부품으로
        const QString into = info.props.value(QStringLiteral("BoolInto")).toString();
        if (!into.isEmpty() && !reg->hasSymbol(into)) {
            info.props.remove(QStringLiteral("BoolInto"));
            changed = true;
        }
        // A 쪽: 없는 B 를 가리키는 항목은 뺌 (다 빠지면 Bool 자체를 지움)
        const QJsonArray entries = boolEntries(info.props);
        if (!entries.isEmpty()) {
            QJsonArray kept;
            for (int k = 0; k < entries.size(); ++k)
                if (reg->hasSymbol(entries.at(k).toObject().value(QStringLiteral("with")).toString()))
                    kept.append(entries.at(k));
            if (kept.size() != entries.size()) {
                if (kept.isEmpty())
                    info.props.remove(QStringLiteral("Bool"));
                else
                    info.props[QStringLiteral("Bool")] = QString::fromUtf8(QJsonDocument(kept).toJson(QJsonDocument::Compact));
                changed = true;
            }
        }
        if (changed) {
            if (undo)
                undo->push(new UpdateRegistryCommand(reg, it.key(), it.value(), info));
            else
                reg->registerSymbol(it.key(), info);
            ++fixed;
        }
    }
    return fixed;
}
