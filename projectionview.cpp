#include "holesymlink.h"
#include "projectionview.h"
#include "revolvecore.h"
#include "viewedits.h"
#include "cylplateview.h"
#include "halfview.h"
#include "sectionmirrorlinks.h"
#include "holesymlink.h"
#include "sectionviewtool.h"

#include "abstracttool.h"
#include "booltool.h"
#include "cadcommands.h"
#include "caditem.h"
#include "drawingsettingscommand.h"
#include "entityfactory.h"
#include "extrudefeature.h"
#include "partplacement.h"
#include "holedata.h"
#include "hatchitem.h"
#include "holeitem.h"
#include "holesectiongenerator.h"
#include "holesync.h"
#include "iappcontext.h"
#include "layer.h"
#include "layermanager.h"
#include "mechmodel3d.h"
#include "mechpartdata.h"
#include "mygraphicsscene.h"
#include "outlinekeep.h"
#include "plateview.h"
#include "revolveprofile.h"
#include "scenesymbolregistry.h"
#include "extrudetarget.h"

#include "commanddock.h"
#include <QCursor>
#include <QGraphicsView>
#include <QMenu>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QHash>
#include <QSet>
#include <QUndoStack>
#include <QUuid>
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace {

const double kEpsX = 1e-6;
const double kDelta = 1e-4;       // 시선 높이 위·아래로 살짝 (재료 안 판정)
const double kCenterOver = 3.0;   // 중심선을 외형 밖으로 내미는 길이 (mm)

struct Interval {
    double a;
    double b;
};

// 수평선 y 와 단면 고리들이 만나는 x 들 → 재료 구간 (짝홀 규칙)
QList<Interval> materialAtY(const QList<RevolveLoop> &loops, double y)
{
    QList<double> xs;
    for (int i = 0; i < loops.size(); ++i) {
        const QPolygonF &p = loops.at(i).pts;
        for (int k = 0; k < p.size(); ++k) {
            const QPointF a = p.at(k), b = p.at((k + 1) % p.size());
            if ((a.y() > y) == (b.y() > y))
                continue;
            xs << a.x() + (y - a.y()) * (b.x() - a.x()) / (b.y() - a.y());
        }
    }
    std::sort(xs.begin(), xs.end());
    QList<Interval> out;
    for (int i = 0; i + 1 < xs.size(); i += 2)
        out << Interval{xs.at(i), xs.at(i + 1)};
    return out;
}

// 높이 r 의 시선(축과 나란히)이 재료 "속"을 지나는 구간 = r±δ 양쪽 모두 재료인 곳
QList<Interval> solidAtR(const QList<RevolveLoop> &loops, double r)
{
    const QList<Interval> up = materialAtY(loops, r + kDelta);
    const QList<Interval> dn = materialAtY(loops, r - kDelta);
    QList<Interval> out;
    for (int i = 0; i < up.size(); ++i)
        for (int k = 0; k < dn.size(); ++k) {
            const double a = std::max(up.at(i).a, dn.at(k).a);
            const double b = std::min(up.at(i).b, dn.at(k).b);
            if (b - a > 1e-6)
                out << Interval{a, b};
        }
    return out;
}

// 각 x 에서 가장 바깥 반지름 R(x)
double outerR(const QList<RevolveLoop> &loops, double x)
{
    double best = 0.0;
    for (int i = 0; i < loops.size(); ++i) {
        const QPolygonF &p = loops.at(i).pts;
        for (int k = 0; k < p.size(); ++k) {
            const QPointF a = p.at(k), b = p.at((k + 1) % p.size());
            if ((a.x() > x) == (b.x() > x))
                continue;
            best = std::max(best, a.y() + (x - a.x()) * (b.y() - a.y()) / (b.x() - a.x()));
        }
    }
    return best;
}

// 원(모서리)이 생기는 꼭짓점: 꺾임 15° 넘음 또는 반지름 극값(곡면의 윤곽)
bool isEdgeVertex(const QPolygonF &p, int k)
{
    const QPointF prev = p.at((k + p.size() - 1) % p.size()), cur = p.at(k), next = p.at((k + 1) % p.size());
    if (cur.y() < 1e-6)
        return false;
    const QPointF d1 = cur - prev, d2 = next - cur;
    const double l1 = std::hypot(d1.x(), d1.y()), l2 = std::hypot(d2.x(), d2.y());
    if (l1 < 1e-9 || l2 < 1e-9)
        return false;
    const double cosA = (d1.x() * d2.x() + d1.y() * d2.y()) / (l1 * l2);
    if (cosA < std::cos(qDegreesToRadians(15.0)))
        return true;
    return (prev.y() < cur.y() && next.y() < cur.y()) || (prev.y() > cur.y() && next.y() > cur.y());
}

// 반지름이 같은 평탄 구간(축과 나란한 원통면)의 끝 꼭짓점이 반지름 극값인가 (2026-12-04)
//   바깥 모서리가 R(필렛)이면 원통면 양 끝이 호에 접선으로 이어져 꺾임이 거의 없고,
//   이웃 꼭짓점이 같은 반지름이라 isEdgeVertex 의 "엄격한 극값" 판정에도 걸리지 않는다.
//   그래서 같은 반지름 꼭짓점을 앞뒤로 건너뛰어, 그 밖의 첫 꼭짓점 두 개가 모두 더 낮으면(또는 모두 더 높으면)
//   이 평탄 구간이 곡면 윤곽의 극값 → 측면도에서 원으로 보인다 (예: 양쪽 R 바깥 원통면의 최대 지름 원).
bool isPlateauExtremum(const QPolygonF &p, int k)
{
    const int n = p.size();
    if (n < 3)
        return false;
    const double r = p.at(k).y();
    if (r < 1e-6)
        return false;
    const double tol = 1e-6;   // 필렛 끝점 계산 오차는 넘고, 호 분할 첫 조각의 반지름 차이보다는 훨씬 작게
    // 같은 반지름 이웃이 있어야 평탄 구간 (없으면 isEdgeVertex 가 이미 판정)
    const bool flatPrev = std::fabs(p.at((k + n - 1) % n).y() - r) < tol;
    const bool flatNext = std::fabs(p.at((k + 1) % n).y() - r) < tol;
    if (!flatPrev && !flatNext)
        return false;
    // 뒤로: 반지름이 다른 첫 꼭짓점
    double rPrev = r;
    for (int s = 1; s < n; ++s) {
        const double y = p.at((k + n - s) % n).y();
        if (std::fabs(y - r) >= tol) {
            rPrev = y;
            break;
        }
    }
    // 앞으로: 반지름이 다른 첫 꼭짓점
    double rNext = r;
    for (int s = 1; s < n; ++s) {
        const double y = p.at((k + s) % n).y();
        if (std::fabs(y - r) >= tol) {
            rNext = y;
            break;
        }
    }
    if (rPrev == r || rNext == r)
        return false;                                   // 고리 전체가 한 반지름 (퇴화)
    return (rPrev < r && rNext < r) || (rPrev > r && rNext > r);
}

// 측면도(축 방향으로 봄)에 원으로 보이는 꼭짓점 = 꺾인 모서리 + 곡면 윤곽 극값 + 평탄 극값(R 모서리 원통면)
//   정면도 세로선(isEdgeVertex)에는 평탄 극값을 넣지 않는다 — R 접선 자리에 세로선이 생기면 안 됨
// 축과 나란한 변(원통면)의 끝 꼭짓점인가 — 원통면은 축 방향에서 보면 원 (2026-12-17)
//   보스·림 모서리를 양 끝 모두 R 로 다듬으면 꺾임도 극값도 없어 원이 빠지므로 따로 본다
bool isAxialSegmentEnd(const QPolygonF &p, int k)
{
    const int n = p.size();
    if (n < 3 || p.at(k).y() < 1e-6)
        return false;
    const QPointF cur = p.at(k), prev = p.at((k + n - 1) % n), next = p.at((k + 1) % n);
    const double tol = 1e-6, minLen = 1e-3;
    const bool axPrev = std::fabs(prev.y() - cur.y()) < tol && std::fabs(prev.x() - cur.x()) > minLen;
    const bool axNext = std::fabs(next.y() - cur.y()) < tol && std::fabs(next.x() - cur.x()) > minLen;
    return axPrev || axNext;
}

bool isSideCircleVertex(const QPolygonF &p, int k)
{
    return isEdgeVertex(p, k) || isPlateauExtremum(p, k) || isAxialSegmentEnd(p, k);
}

void addUniqueCircle(QList<double> &list, double r)
{
    for (int i = 0; i < list.size(); ++i)
        if (std::fabs(list.at(i) - r) < 1e-4)
            return;
    list << r;
}

// 선분 h 가 실선들 중 하나에 통째로 덮이는가 (같은 직선 위 + h 의 두 끝이 그 실선 구간 안, 오차 1e-4)
bool lineCoveredBy(const QLineF &h, const QList<QLineF> &visible)
{
    const double tol = 1e-4;
    for (int i = 0; i < visible.size(); ++i) {
        const QLineF &v = visible.at(i);
        const double len = v.length();
        if (len < 1e-9)
            continue;
        const QPointF dir = (v.p2() - v.p1()) / len;
        const QPointF nrm(-dir.y(), dir.x());
        // h 의 두 끝: 실선 직선까지 거리, 실선 방향 위치
        const QPointF q1 = h.p1() - v.p1(), q2 = h.p2() - v.p1();
        const double d1 = q1.x() * nrm.x() + q1.y() * nrm.y();
        const double d2 = q2.x() * nrm.x() + q2.y() * nrm.y();
        if (std::fabs(d1) > tol || std::fabs(d2) > tol)
            continue;
        const double t1 = q1.x() * dir.x() + q1.y() * dir.y();
        const double t2 = q2.x() * dir.x() + q2.y() * dir.y();
        if (std::min(t1, t2) >= -tol && std::max(t1, t2) <= len + tol)
            return true;
    }
    return false;
}

// 같은 x 의 세로선: 실선이 덮는 숨은선은 버린다
struct VLine {
    double x;
    double r;   // ±r
    bool visible;
};

// 축 좌표 선분 (y ≥ 0 쪽) — 나중에 ±y 로 그린다
struct ALine {
    QPointF a;
    QPointF b;
    bool visible;
};

bool coveredBy(const ALine &h, const QList<ALine> &vis)
{
    for (int i = 0; i < vis.size(); ++i) {
        const ALine &v = vis.at(i);
        if (!v.visible)
            continue;
        const QPointF dv = v.b - v.a, dh = h.b - h.a;
        const double cross = dv.x() * dh.y() - dv.y() * dh.x();
        if (std::fabs(cross) > 1e-6 * (std::hypot(dv.x(), dv.y()) * std::hypot(dh.x(), dh.y()) + 1e-12))
            continue;
        const QPointF w = h.a - v.a;
        if (std::fabs(dv.x() * w.y() - dv.y() * w.x()) > 1e-6 * std::hypot(dv.x(), dv.y()))
            continue;
        const double L2 = dv.x() * dv.x() + dv.y() * dv.y();
        const double t0 = ((h.a - v.a).x() * dv.x() + (h.a - v.a).y() * dv.y()) / L2;
        const double t1 = ((h.b - v.a).x() * dv.x() + (h.b - v.a).y() * dv.y()) / L2;
        if (std::min(t0, t1) >= -1e-6 && std::max(t0, t1) <= 1.0 + 1e-6)
            return true;
    }
    return false;
}

// 길이 0 조각은 버리고, 한 직선 위에서 맞닿거나 겹치는 조각은 하나로 합친다
double offLine(const QLineF &A, const QPointF &q)
{
    const QPointF d = A.p2() - A.p1();
    const double L = std::hypot(d.x(), d.y());
    const QPointF w = q - A.p1();
    return std::fabs(w.x() * d.y() - w.y() * d.x()) / L;
}

double alongLine(const QLineF &A, const QPointF &q)
{
    const QPointF d = A.p2() - A.p1();
    const double L = std::hypot(d.x(), d.y());
    return ((q - A.p1()).x() * d.x() + (q - A.p1()).y() * d.y()) / L;
}

void mergeCollinear(QList<QLineF> &lines)
{
    QList<QLineF> merged;
    for (int a = 0; a < lines.size(); ++a)
        if (lines.at(a).length() > 1e-6)
            merged << lines.at(a);
    bool changed = true;
    while (changed) {
        changed = false;
        for (int a = 0; a < merged.size() && !changed; ++a)
            for (int b = a + 1; b < merged.size() && !changed; ++b) {
                const QLineF A = merged.at(a), B = merged.at(b);
                if (offLine(A, B.p1()) > 1e-6 || offLine(A, B.p2()) > 1e-6)
                    continue;
                const double LA = A.length();
                const double b0 = std::min(alongLine(A, B.p1()), alongLine(A, B.p2()));
                const double b1 = std::max(alongLine(A, B.p1()), alongLine(A, B.p2()));
                if (b0 > LA + 1e-6 || b1 < -1e-6)
                    continue;                                   // 떨어져 있음
                const QPointF u = (A.p2() - A.p1()) / LA;
                merged[a] = QLineF(A.p1() + u * std::min(0.0, b0), A.p1() + u * std::max(LA, b1));
                merged.removeAt(b);
                changed = true;
            }
    }
    lines = merged;
}

QString hiddenLayer(IAppContext *ctx)
{
    const QString name = QStringLiteral("숨은선");
    if (!ctx->layerManager()->getLayer(name)) {
        Layer layer(name, QColor(255, 255, 0), 0.18, QStringLiteral("DashLine(small)"), false, true, true, false);
        ctx->layerManager()->addLayer(layer);
    }
    return name;
}

QString centerLayer(IAppContext *ctx)
{
    QString name = DrawingSettingsCommand::s_centerLineLayer;
    if (!name.isEmpty() && ctx->layerManager()->getLayer(name))
        return name;
    name = QStringLiteral("중심선");
    if (!ctx->layerManager()->getLayer(name)) {
        Layer layer(name, QColor(255, 0, 0), 0.18, QStringLiteral("CENTER"), false, true, true, false);
        ctx->layerManager()->addLayer(layer);
    }
    return name;
}

// 투상도 외형선 레이어 = 투상도를 만들 부품의 원본 선 레이어 (사용자 요청 2026-12-01)
//   판(단독 돌출)  : 스케치 선 (ExtrudeFeature::sketchItemsOf)
//   회전체         : 단면 영역(partPaths) 안에 놓인 선 — 해칭·투상도 선·숨은선/중심선 레이어는 뺀다
//   여러 레이어가 섞여 있으면 가장 많이 쓰인 레이어. 못 찾으면 현재 레이어
QString partLayer(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid)
{
    QHash<QString, int> count;
    const QString hidName = QStringLiteral("숨은선");
    const QString cenName = centerLayer(ctx);
    // 레이어 하나 세기 (숨은선·중심선 레이어는 외형선 레이어가 아님)
    struct Counter {
        QHash<QString, int> *count;
        QString hid, cen;
        void add(QGraphicsItem *gi) const
        {
            const CadItem *ci = dynamic_cast<const CadItem *>(gi);
            if (!ci || dynamic_cast<const HatchItem *>(gi) || !gi->data(MECH_VIEW_ID).toString().isEmpty())
                return;
            if (!gi->isVisible())
                return;                                 // 숨긴 스케치 선은 화면 레이어가 아님 (2026-12-06)
            const QString l = ci->layerName();
            if (!l.isEmpty() && l != hid && l != cen)
                (*count)[l] += 1;
        }
    };
    const Counter counter{&count, hidName, cenName};

    if (PlateView::isPlate(scene, partUuid)) {
        const QSet<QGraphicsItem *> sketch = ExtrudeFeature::sketchItemsOf(scene, partUuid);
        for (QSet<QGraphicsItem *>::const_iterator it = sketch.constBegin(); it != sketch.constEnd(); ++it)
            counter.add(*it);
    } else {
        QList<QPainterPath> paths;
        QPointF ref;
        if (RevolveProfile::partPaths(scene, partUuid, paths, ref)) {
            QRectF box;
            for (int i = 0; i < paths.size(); ++i)
                box = box.united(paths.at(i).boundingRect());
            const double tol = std::max(1e-3, 1e-4 * std::max(box.width(), box.height()));
            box.adjust(-tol, -tol, tol, tol);
            const QList<QGraphicsItem *> items = scene->items(box, Qt::ContainsItemBoundingRect);
            for (int i = 0; i < items.size(); ++i)
                counter.add(items.at(i));
        }
    }
    QString best;
    int bestN = 0;
    // 스케치를 숨긴 판 묶음이면 이전에 보이던 투상도 선의 레이어를 먼저 (2026-12-06)
    {
        const QString into = scene->symbolRegistry()->symbolInfo(partUuid).props.value(QStringLiteral("BoolInto")).toString();
        const QString grp = (!into.isEmpty() && scene->symbolRegistry()->hasSymbol(into)) ? into : partUuid;
        if (ExtrudeFeature::sketchHidden(scene, grp)) {
            best = BoolMenu::rememberedLayer(ctx, scene, partUuid);
            // 도면을 막 연 뒤에는 기억(g_layerMemo)이 비어 있음 → 지금 도면에 있는 결과 외형선·단면도·
            //   투상도 선의 레이어로 기억을 채운 뒤 다시 읽는다 (처음 만든 투상도가 현재 레이어로
            //   그려지던 문제, 2026-12-08)
            if (best.isEmpty()) {
                BoolMenu::rememberLayer(ctx, scene, partUuid);
                best = BoolMenu::rememberedLayer(ctx, scene, partUuid);
            }
            // 그래도 없으면 숨긴 스케치 선의 레이어라도 쓴다 (현재 레이어보다 원본에 가까움)
            if (best.isEmpty() && count.isEmpty() && PlateView::isPlate(scene, partUuid)) {
                const QSet<QGraphicsItem *> sketch = ExtrudeFeature::sketchItemsOf(scene, partUuid);
                for (QSet<QGraphicsItem *>::const_iterator it = sketch.constBegin(); it != sketch.constEnd(); ++it) {
                    const CadItem *ci = dynamic_cast<const CadItem *>(*it);
                    if (!ci || dynamic_cast<const HatchItem *>(*it) || !(*it)->data(MECH_VIEW_ID).toString().isEmpty())
                        continue;
                    const QString l = ci->layerName();
                    if (!l.isEmpty() && l != hidName && l != cenName)
                        count[l] += 1;
                }
            }
        }
        if (!best.isEmpty())
            return best;
    }
    for (QHash<QString, int>::const_iterator it = count.constBegin(); it != count.constEnd(); ++it)
        // 개수가 같으면 이름순 앞쪽 — QHash 는 도는 순서가 실행마다 달라 같은 도면도 레이어가 바뀌었음
        if ((it.value() > bestN || (it.value() == bestN && !best.isEmpty() && it.key() < best)) &&
            ctx->layerManager()->getLayer(it.key())) {
            best = it.key();
            bestN = it.value();
        }
    if (best.isEmpty())
        best = BoolMenu::rememberedLayer(ctx, scene, partUuid);   // 다시 그리기 전 투상도 선의 레이어 (2026-12-06)
    if (best.isEmpty()) {
        Layer *cur = ctx->layerManager()->getCurrentLayer();
        best = cur ? cur->name() : QStringLiteral("0");
    }
    return best;
}

void addItem(IAppContext *ctx, MyGraphicsScene *scene, QGraphicsItem *item, const QString &layer,
             const QString &viewId, const QString &extrudeId = QString())
{
    if (!item)
        return;
    if (CadItem *cad = dynamic_cast<CadItem *>(item))
        cad->setLayerName(layer);
    item->setData(MECH_VIEW_ID, viewId);
    if (!extrudeId.isEmpty())
        item->setData(MECH_EXTRUDE_ID, extrudeId);      // 돌기 R 호 등 — 지우면 그 기록도
    item->setParentItem(scene->getLayerRoot(layer));
    if (item->scene() == scene)
        scene->removeItem(item);
    if (ctx->undoStack())
        ctx->undoStack()->push(new AddEntityCommand(scene, item));
    else
        scene->addItem(item);
}

// [평행축기어] 측면도 이 모양 (props GearSideTeeth: 1 전체, 2 일부 — GearToothPolar = 이 하나의 [반지름, 각]) (2026-12-17)
//   이 중심선 각 ψ 는 측면도 안의 (u, n) 좌표로 잰다 (n 쪽 = 위). 이끝원(단면 꼭짓점 원)은 빼고 이 모양으로 바꾼다.
//   전체: 이 모양 닫힌 폴리라인. 일부: 위쪽 이 N개 (GearPartialTeeth, 기본 4 — 양 끝은 이웃 이의 중심 = 이끝원 위에서 끊음) + 나머지 이끝원 호.
void addGearSideTeeth(IAppContext *ctx, MyGraphicsScene *scene, const SymbolInfo &info, const QPointF &c,
                      double angleDeg, ProjDrawing &d, const QString &viewId, const QString &visLayer,
                      const QPen &visPen)
{
    const int mode = info.props.value(QStringLiteral("GearSideTeeth")).toInt();
    const int z = info.props.value(QStringLiteral("GearZ")).toInt();
    const double ra = info.props.value(QStringLiteral("GearTipDia")).toDouble() / 2.0;
    if ((mode != 1 && mode != 2) || z < 3 || ra <= 0.0)
        return;
    const QJsonArray arr =
        QJsonDocument::fromJson(info.props.value(QStringLiteral("GearToothPolar")).toString().toUtf8()).array();
    QList<QPointF> tooth;                               // (반지름, 각)
    for (int i = 0; i < arr.size(); ++i)
        tooth << QPointF(arr.at(i).toArray().at(0).toDouble(), arr.at(i).toArray().at(1).toDouble());
    if (tooth.size() < 3)
        return;

    // 이끝원 빼기 (같은 중심·반지름)
    QList<ProjCircle> kept;
    for (int i = 0; i < d.visibleCircles.size(); ++i) {
        const ProjCircle &pc = d.visibleCircles.at(i);
        if (std::fabs(pc.r - ra) < 1e-3 && QLineF(pc.c, c).length() < 1e-4)
            continue;
        kept << pc;
    }
    d.visibleCircles = kept;

    const double ang = qDegreesToRadians(angleDeg);
    const QPointF u(std::cos(ang), std::sin(ang));
    const QPointF n(-std::sin(ang), std::cos(ang));
    const double pitch = 2.0 * M_PI / z;
    const double up = M_PI / 2.0;                       // n 쪽
    EntityFactory *ef = ctx->entityFactory();
    std::vector<MyVector> pts;
    if (mode == 1) {
        for (int j = 0; j < z; ++j) {
            const double psi = up + j * pitch;          // 이 하나가 n 쪽 가운데
            for (int k = 0; k < tooth.size(); ++k) {
                const double r = tooth.at(k).x(), a = psi + tooth.at(k).y();
                pts.push_back(MyVector(c + u * (r * std::cos(a)) + n * (r * std::sin(a))));
            }
        }
        addItem(ctx, scene, ef->createPolyline(pts, true, visPen), visLayer, viewId);
        return;
    }

    // 일부: 이 중심 ψ_j = up + (j − (N−1)/2)·pitch, j = 0..N−1 이 온전한 이 N개. 양 끝(j = −1, N)의 이 중심에서 끊는다.
    // 이 수: 설정창 입력값 (없으면 4) — 잇수에 가까우면 아래에서 전체 표시로 바뀐다
    const int nt = std::max(1, info.props.value(QStringLiteral("GearPartialTeeth"), 4).toInt());
    const double aStart = up + (-1 - (nt - 1) / 2.0) * pitch;
    const double aEnd = up + (nt - (nt - 1) / 2.0) * pitch;
    if (aEnd - aStart >= 2.0 * M_PI - 1e-6) {           // 잇수가 적으면 전체와 같다
        for (int j = 0; j < z; ++j)
            for (int k = 0; k < tooth.size(); ++k) {
                const double r = tooth.at(k).x(), a = up + j * pitch + tooth.at(k).y();
                pts.push_back(MyVector(c + u * (r * std::cos(a)) + n * (r * std::sin(a))));
            }
        addItem(ctx, scene, ef->createPolyline(pts, true, visPen), visLayer, viewId);
        return;
    }
    pts.push_back(MyVector(c + u * (ra * std::cos(aStart)) + n * (ra * std::sin(aStart))));
    for (int j = -1; j <= nt; ++j) {
        const double psi = up + (j - (nt - 1) / 2.0) * pitch;
        for (int k = 0; k < tooth.size(); ++k) {
            const double r = tooth.at(k).x(), a = psi + tooth.at(k).y();
            if (a <= aStart + 1e-9 || a >= aEnd - 1e-9)
                continue;
            pts.push_back(MyVector(c + u * (r * std::cos(a)) + n * (r * std::sin(a))));
        }
    }
    const QPointF pe = c + u * (ra * std::cos(aEnd)) + n * (ra * std::sin(aEnd));
    const QPointF ps = c + u * (ra * std::cos(aStart)) + n * (ra * std::sin(aStart));
    pts.push_back(MyVector(pe));
    addItem(ctx, scene, ef->createPolyline(pts, false, visPen), visLayer, viewId);
    // 나머지 이끝원: 끝 → 시작 (반시계)
    addItem(ctx, scene, ef->createArc(c, pe, ps, visPen), visLayer, viewId);
}

// [평행축기어] 기어 회전체(props GearPitchDia)의 좌·우측면도에 피치원 + 키홈을 더한다 (2026-12-17)
//   투상도는 단면 꼭짓점마다 원을 그리므로 이끝원·림·보스·구멍 원은 이미 있다. 피치원은 단면 꼭짓점이
//   아니라서 따로 그리고, 축 구멍 원은 키홈 자리를 뺀 원호 + 키홈 세 변으로 바꾼다.
//   측면도 안의 방향: 위 = 축의 왼쪽 법선 n (정면 단면의 위쪽), 옆 = 축 방향 u (도면에 놓인 측면도 기준)
void addGearSideDetails(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid, const QString &viewId,
                        int kind, double param, const QPointF &a0, double angleDeg, ProjDrawing &d,
                        const QString &visLayer, const QPen &visPen, const QString &cenLayer, const QPen &cenPen)
{
    const SymbolInfo info = scene->symbolRegistry()->symbolInfo(partUuid);
    const double pitchDia = info.props.value(QStringLiteral("GearPitchDia")).toDouble();
    if (pitchDia <= 0.0)
        return;
    EntityFactory *ef = ctx->entityFactory();
    const QPointF c = ProjectionView::anchorFor(kind, a0, angleDeg, param);
    addItem(ctx, scene, ef->createCircle(c, pitchDia / 2.0, cenPen), cenLayer, viewId);
    addGearSideTeeth(ctx, scene, info, c, angleDeg, d, viewId, visLayer, visPen);

    const double bore = info.props.value(QStringLiteral("GearBore")).toDouble();
    const double kb = info.props.value(QStringLiteral("GearKeyB")).toDouble();
    const double kt = info.props.value(QStringLiteral("GearKeyT2")).toDouble();
    const int side = info.props.value(QStringLiteral("GearKeySide")).toInt() < 0 ? -1 : 1;
    const double r0 = bore / 2.0;
    if (kb <= 0.0 || kt <= 0.0 || r0 <= 0.0 || kb / 2.0 >= r0)
        return;
    // 구멍 원 빼기 (같은 중심, 반지름 r0 또는 r0+t2)
    //   단면에서 키홈을 그린 반쪽을 회전체로 쓰면(모서리 C·R 로 그 반쪽을 고른 경우) 구멍 가장자리가 r0+t2 → 그 원도 구멍 원
    const double rk = r0 + kt;
    QList<ProjCircle> kept;
    bool removed = false;
    for (int i = 0; i < d.visibleCircles.size(); ++i) {
        const ProjCircle &pc = d.visibleCircles.at(i);
        if ((std::fabs(pc.r - r0) < 1e-4 || std::fabs(pc.r - rk) < 1e-4) && QLineF(pc.c, c).length() < 1e-4) {
            removed = true;
            continue;
        }
        kept << pc;
    }
    if (!removed)
        return;                                         // 구멍 원이 없으면(가려짐 등) 손대지 않음
    d.visibleCircles = kept;
    QList<ProjCircle> keptHidden;
    for (int i = 0; i < d.hiddenCircles.size(); ++i) {
        const ProjCircle &pc = d.hiddenCircles.at(i);
        if ((std::fabs(pc.r - r0) < 1e-4 || std::fabs(pc.r - rk) < 1e-4) && QLineF(pc.c, c).length() < 1e-4)
            continue;
        keptHidden << pc;
    }
    d.hiddenCircles = keptHidden;

    const double ang = qDegreesToRadians(angleDeg);
    const QPointF u(std::cos(ang), std::sin(ang));
    const QPointF nk = QPointF(-std::sin(ang), std::cos(ang)) * side;   // 키홈 쪽
    const double hb = kb / 2.0;
    const double yb = std::sqrt(r0 * r0 - hb * hb);
    const QPointF p1 = c - u * hb + nk * yb;            // u 음(−) 쪽 원 위 점
    const QPointF p2 = c - u * hb + nk * (r0 + kt);
    const QPointF p3 = c + u * hb + nk * (r0 + kt);
    const QPointF p4 = c + u * hb + nk * yb;
    addItem(ctx, scene, ef->createLine(QLineF(p1, p2), visPen), visLayer, viewId);
    addItem(ctx, scene, ef->createLine(QLineF(p2, p3), visPen), visLayer, viewId);
    addItem(ctx, scene, ef->createLine(QLineF(p3, p4), visPen), visLayer, viewId);
    // 키홈을 뺀 원호 (반시계): 키홈이 +n 쪽이면 p1 → p4, −n 쪽이면 p4 → p1
    const QPointF s = (side > 0) ? p1 : p4;
    const QPointF e = (side > 0) ? p4 : p1;
    addItem(ctx, scene, ef->createArc(c, s, e, visPen), visLayer, viewId);
}

// 구멍을 받는 회전 부품 (측면도 구멍R·구멍P, 정면 구멍 단면 → 3D·투상도 연동): 단면 회전체·축
bool holeHost(const QString &type)
{
    return type == QLatin1String("MechRevolve") || type == QLatin1String("MechShaft");
}

QJsonArray viewsOf(const SymbolInfo &info)
{
    return QJsonDocument::fromJson(info.props.value(QStringLiteral("Views")).toString().toUtf8()).array();
}

} // namespace

bool ProjDrawing::isEmpty() const
{
    return visible.isEmpty() && hidden.isEmpty() && visibleCircles.isEmpty() && hiddenCircles.isEmpty()
           && visibleEllipses.isEmpty() && hiddenEllipses.isEmpty() && visibleTagged.isEmpty() && hiddenTagged.isEmpty();
}

QPointF ProjEllipse::pointAt(double t) const
{
    const QPointF minor(-major.y() * ratio, major.x() * ratio);
    return c + major * std::cos(t) + minor * std::sin(t);
}

QPainterPath ProjEllipse::path() const
{
    QPainterPath p;
    const double a0 = full ? 0.0 : t0;
    const double a1 = full ? 6.283185307179586 : t1;
    const int n = std::max(8, int(std::ceil((a1 - a0) / 0.05)));
    p.moveTo(pointAt(a0));
    for (int i = 1; i <= n; ++i)
        p.lineTo(pointAt(a0 + (a1 - a0) * i / n));
    return p;
}

QPainterPath ProjDrawing::path() const
{
    QPainterPath p;
    const QList<QLineF> *lists[3] = {&visible, &hidden, &center};
    for (int l = 0; l < 3; ++l)
        for (int i = 0; i < lists[l]->size(); ++i) {
            p.moveTo(lists[l]->at(i).p1());
            p.lineTo(lists[l]->at(i).p2());
        }
    const QList<ProjCircle> *cl[2] = {&visibleCircles, &hiddenCircles};
    for (int l = 0; l < 2; ++l)
        for (int i = 0; i < cl[l]->size(); ++i)
            p.addEllipse(cl[l]->at(i).c, cl[l]->at(i).r, cl[l]->at(i).r);
    const QList<ProjEllipse> *el[2] = {&visibleEllipses, &hiddenEllipses};
    for (int l = 0; l < 2; ++l)
        for (int i = 0; i < el[l]->size(); ++i)
            p.addPath(el[l]->at(i).path());
    const QList<ProjTaggedLine> *tl[2] = {&visibleTagged, &hiddenTagged};
    for (int l = 0; l < 2; ++l)
        for (int i = 0; i < tl[l]->size(); ++i) {
            p.moveTo(tl[l]->at(i).line.p1());
            p.lineTo(tl[l]->at(i).line.p2());
        }
    return p;
}

int ProjectionView::faceKind(double normalDeg)
{
    double a = std::fmod(normalDeg, 360.0);
    if (a < 0.0)
        a += 360.0;
    int k = int(std::lround(a * 1000.0));
    if (k >= 360000)
        k -= 360000;
    return FaceKindBase + k;
}

bool ProjectionView::isFaceKind(int kind)
{
    return kind >= FaceKindBase && kind < FaceKindBase + 360000;
}

double ProjectionView::faceAngle(int kind)
{
    return (kind - FaceKindBase) / 1000.0;
}

int ProjectionView::revFaceKind(double phiDeg)
{
    double a = std::fmod(phiDeg, 360.0);
    if (a < 0.0)
        a += 360.0;
    int k = int(std::lround(a * 1000.0));
    if (k >= 360000)
        k -= 360000;
    return RevFaceKindBase + k;
}

bool ProjectionView::isRevFaceKind(int kind)
{
    return kind >= RevFaceKindBase && kind < RevFaceKindBase + 360000;
}

double ProjectionView::revFaceAngle(int kind)
{
    return (kind - RevFaceKindBase) / 1000.0;
}

QString ProjectionView::kindName(int kind)
{
    if (isFaceKind(kind) || isRevFaceKind(kind))
        return QStringLiteral("보조 투상도");
    if (kind == Left)
        return QStringLiteral("좌측면도");
    if (kind == Right)
        return QStringLiteral("우측면도");
    if (kind == Front)
        return QStringLiteral("정면 구멍선");
    return QStringLiteral("평면도(외형)");
}

bool ProjectionView::partFrame(MyGraphicsScene *scene, const QString &uuid, QPointF &a0, double &angleDeg,
                               QString &name, QPointF *ref)
{
    if (PlateView::isPlate(scene, uuid)) {
        ExtrudeInfo ei;
        QPointF r;
        if (!PlateView::frame(scene, uuid, ei, a0, r))
            return false;
        angleDeg = 0.0;
        name = ei.name;
        if (ref)
            *ref = r;
        return true;
    }
    QList<RevolveLoop> loops;
    return MechModel3D::revolveSection(scene, uuid, loops, a0, angleDeg, name, ref);
}

// 모따기의 끝면 쪽 모서리 판정 (헤더 설명 참조)
bool ProjectionView::isChamferFaceVertex(const QPolygonF &p, int k, double rMax, double *keepR)
{
    const int m = p.size();
    if (m < 4)
        return false;
    const double same = 1e-6;                           // 같은 점이 겹쳐 있으면 건너뜀
    const QPointF v = p.at(k);
    for (int dir = -1; dir <= 1; dir += 2) {
        // v → w = 모따기 후보, w → e = 그 너머 면, v → f = 반대쪽(끝면이어야 함)
        int i = 1;
        while (i < m && QLineF(v, p.at((k + dir * i + m * 2) % m)).length() < same)
            ++i;
        const QPointF w = p.at((k + dir * i + m * 2) % m);
        int j = i + 1;
        while (j < m && QLineF(w, p.at((k + dir * j + m * 2) % m)).length() < same)
            ++j;
        const QPointF e = p.at((k + dir * j + m * 2) % m);
        int b = 1;
        while (b < m && QLineF(v, p.at((k - dir * b + m * 2) % m)).length() < same)
            ++b;
        const QPointF f = p.at((k - dir * b + m * 2) % m);
        if (i >= m || j >= m || b >= m)
            return false;

        const double dx = std::fabs(w.x() - v.x()), dr = std::fabs(w.y() - v.y());
        if (dx < 1e-4 || dr < 1e-4)
            continue;                                   // 경사가 아님
        if (std::fabs(f.x() - v.x()) > 1e-5)
            continue;                                   // 반대쪽이 축과 직각인 면이 아님
        const bool deg45 = std::fabs(dx - dr) < 0.02 * std::max(dx, dr);
        if (std::max(dx, dr) > rMax * (deg45 ? 0.3 : 0.1) + 1e-6)
            continue;                                   // 큰 경사 = 원뿔 면
        const double beyond = QLineF(w, e).length();
        const bool cylinder = std::fabs(e.y() - w.y()) < 1e-5 && beyond > 1e-3;
        // 테이퍼 축의 끝 모따기. R(짧은 직선 여러 개)은 옆 조각 길이가 비슷하므로 걸리지 않음
        const bool longCone = std::fabs(e.x() - w.x()) > 1e-4 && beyond > 3.0 * std::hypot(dx, dr);
        if (!cylinder && !longCone)
            continue;
        if (keepR)
            *keepR = w.y();
        return true;
    }
    return false;
}

namespace {
// 판 묶음의 판들(A 와 합친 판 B)에서 합친 회전체에 맞닿은 변을 재료 속까지 늘림 (2026-12-28)
void growPlates(MyGraphicsScene *scene, const QString &plateUuid, ExtrudeInfo &ei, QList<ExtrudeInfo> &bosses)
{
    PartPlacement::growIntoRevolves(scene, plateUuid, ei);
    for (int i = 0; i < bosses.size(); ++i)
        if (bosses.at(i).standalone && !bosses.at(i).occludeOnly && !bosses.at(i).plateFront)
            PartPlacement::growIntoRevolves(scene, plateUuid, bosses[i]);
}
} // namespace

ProjDrawing ProjectionView::buildPart(MyGraphicsScene *scene, const QString &uuid, int kind, double param,
                                      bool showHidden, bool noChamfer)
{
    PartPathsCache pathsCache(scene);                   // 이 작업 동안 부품 단면 계산은 한 번만
    PartPlacement::CacheScope plateCache(scene);        // 판 모양(resolve)·판 구멍 계산도 한 번만
    if (PlateView::isPlate(scene, uuid)) {
        ExtrudeInfo ei;
        QPointF a0, ref;
        if (!PlateView::frame(scene, uuid, ei, a0, ref))
            return ProjDrawing();
        // 돌기 + 합친 회전체 구멍이 판을 뚫는 자리 (정면 제외, 2026-12-04)
        QList<ExtrudeInfo> bss = PlateView::viewBosses(scene, uuid, kind);
        if (kind != Front)
            growPlates(scene, uuid, ei, bss);
        ProjDrawing pd = PlateView::build(ei, kind, a0, param, showHidden, PlateView::holes(scene, uuid), QString(), bss);
        PlateView::dropBoreRings(pd, kind, a0, param, bss);
        return pd;
    }
    QList<RevolveLoop> loops;
    QPointF a0;
    double angleDeg = 0.0;
    QString name;
    if (!MechModel3D::revolveSection(scene, uuid, loops, a0, angleDeg, name))
        return ProjDrawing();
    ProjDrawing rd = buildRevolve(scene, uuid, loops, kind, a0, angleDeg, param, showHidden, noChamfer);
    OutlineKeep::applyView(scene, uuid, kind, param, loops, a0, angleDeg, showHidden, rd, noChamfer);   // 윤곽 안쪽만 남기기
    return rd;
}

double ProjectionView::paramFor(int kind, const QPointF &a0, double angleDeg, const QPointF &p)
{
    if (isFaceKind(kind)) {                             // 보조 투상도: 법선 방향 거리
        const double fa = qDegreesToRadians(faceAngle(kind));
        const QPointF d = p - a0;
        return d.x() * std::cos(fa) + d.y() * std::sin(fa);
    }
    const double ang = qDegreesToRadians(angleDeg);
    const QPointF u(std::cos(ang), std::sin(ang)), n(-std::sin(ang), std::cos(ang));
    const QPointF d = p - a0;
    return (kind == Top || kind == Front || isRevFaceKind(kind)) ? (d.x() * n.x() + d.y() * n.y())
                                                                 : (d.x() * u.x() + d.y() * u.y());
}

QPointF ProjectionView::anchorFor(int kind, const QPointF &a0, double angleDeg, double param)
{
    if (isFaceKind(kind)) {
        const double fa = qDegreesToRadians(faceAngle(kind));
        return a0 + QPointF(std::cos(fa), std::sin(fa)) * param;
    }
    const double ang = qDegreesToRadians(angleDeg);
    const QPointF u(std::cos(ang), std::sin(ang)), n(-std::sin(ang), std::cos(ang));
    return a0 + ((kind == Top || kind == Front || isRevFaceKind(kind)) ? n : u) * param;
}

ProjDrawing ProjectionView::buildRevolve(MyGraphicsScene *scene, const QString &uuid, const QList<RevolveLoop> &loops,
                                         int kind, const QPointF &a0, double angleDeg, double param, bool showHidden,
                                         bool noChamfer)
{
    const QList<HoleFeature> hs = holesOf(scene, uuid);
    const QList<SectionHole> shs = sectionHolesOf(scene, uuid, loops, a0, angleDeg);
    if (!CylPlateView::applies(scene, uuid, kind))
        return build(loops, kind, a0, angleDeg, param, showHidden, hs, shs, noChamfer);
    // 판을 합친 원기둥: 몸통 선은 합친 모양으로 새로 만들고, 원기둥에 뚫은 구멍 선(몸통 선 뒤에 덧붙는 부분)만 그대로 씀
    const ProjDrawing body = build(loops, kind, a0, angleDeg, param, true, QList<HoleFeature>(), QList<SectionHole>(), noChamfer);
    const ProjDrawing full = build(loops, kind, a0, angleDeg, param, true, hs, shs, noChamfer);
    ProjDrawing d = CylPlateView::build(scene, uuid, loops, kind, a0, angleDeg, param, noChamfer);
    d.visible << full.visible.mid(body.visible.size());
    d.hidden << full.hidden.mid(body.hidden.size());
    d.visibleCircles << full.visibleCircles.mid(body.visibleCircles.size());
    d.hiddenCircles << full.hiddenCircles.mid(body.hiddenCircles.size());
    d.center = full.center;
    if (!showHidden) {
        d.hidden.clear();
        d.hiddenCircles.clear();
        d.hiddenEllipses.clear();
    }
    return d;
}

QString ProjectionView::hiddenLayerName(IAppContext *ctx)
{
    return hiddenLayer(ctx);
}

QList<ProjectionView::SideRing> ProjectionView::sideRings(const QList<RevolveLoop> &loops, int kind)
{
    QList<SideRing> out;
    if (kind != Left && kind != Right)
        return out;
    for (int i = 0; i < loops.size(); ++i) {
        const QPolygonF &p = loops.at(i).pts;
        for (int k = 0; k < p.size(); ++k) {
            if (!isSideCircleVertex(p, k))
                continue;
            SideRing g;
            g.x = p.at(k).x();
            g.r = p.at(k).y();
            // 보는 쪽 시선이 재료 속을 지나면 가려짐 (buildAll 의 측면도와 같은 규칙)
            const QList<Interval> solid = solidAtR(loops, g.r);
            for (int s = 0; s < solid.size() && g.visible; ++s)
                g.visible = !((kind == Left) ? (solid.at(s).a < g.x - 1e-5) : (solid.at(s).b > g.x + 1e-5));
            out << g;
        }
    }
    return out;
}

ProjDrawing ProjectionView::build(const QList<RevolveLoop> &loops, int kind, const QPointF &a0, double angleDeg,
                                  double param, bool showHidden, const QList<HoleFeature> &holes,
                                  const QList<SectionHole> &secHoles, bool noChamfer)
{
    ProjDrawing d = buildAll(loops, kind, a0, angleDeg, param, holes, secHoles, noChamfer);
    if (!showHidden) {
        d.hidden.clear();
        d.hiddenCircles.clear();
    }
    return d;
}

ProjDrawing ProjectionView::buildAll(const QList<RevolveLoop> &loops, int kind, const QPointF &a0, double angleDeg,
                                     double param, const QList<HoleFeature> &holes,
                                     const QList<SectionHole> &secHoles, bool noChamfer)
{
    ProjDrawing out;
    if (loops.isEmpty())
        return out;
    const double ang = qDegreesToRadians(angleDeg);
    const QPointF u(std::cos(ang), std::sin(ang)), n(-std::sin(ang), std::cos(ang));

    double xMin = 1e300, xMax = -1e300, rMax = 0.0;
    for (int i = 0; i < loops.size(); ++i)
        for (int k = 0; k < loops.at(i).pts.size(); ++k) {
            const QPointF q = loops.at(i).pts.at(k);
            xMin = std::min(xMin, q.x());
            xMax = std::max(xMax, q.x());
            rMax = std::max(rMax, q.y());
        }

    if (kind == Left || kind == Right) {
        // 원마다: 같은 반지름 꼭짓점 중 하나라도 보이면 실선
        QList<double> vis, hid;
        for (int i = 0; i < loops.size(); ++i) {
            const QPolygonF &p = loops.at(i).pts;
            for (int k = 0; k < p.size(); ++k) {
                if (!isSideCircleVertex(p, k))   // R 모서리 원통면(평탄 극값)도 원 (2026-12-04)
                    continue;
                if (noChamfer && isChamferFaceVertex(p, k, rMax))   // 모따기선 끄기 (2026-12-27)
                    continue;
                const double xv = p.at(k).x(), rv = p.at(k).y();
                bool blocked = false;
                const QList<Interval> solid = solidAtR(loops, rv);
                for (int s = 0; s < solid.size() && !blocked; ++s)
                    blocked = (kind == Left) ? (solid.at(s).a < xv - 1e-5) : (solid.at(s).b > xv + 1e-5);
                if (blocked)
                    addUniqueCircle(hid, rv);
                else
                    addUniqueCircle(vis, rv);
            }
        }
        const QPointF c = a0 + u * param;
        for (int i = 0; i < vis.size(); ++i)
            out.visibleCircles << ProjCircle{c, vis.at(i)};
        for (int i = 0; i < hid.size(); ++i) {
            bool dup = false;
            for (int k = 0; k < vis.size() && !dup; ++k)
                dup = std::fabs(vis.at(k) - hid.at(i)) < 1e-4;
            if (!dup)
                out.hiddenCircles << ProjCircle{c, hid.at(i)};
        }
        const double L = rMax + kCenterOver;
        out.center << QLineF(c - u * L, c + u * L) << QLineF(c - n * L, c + n * L);
        // 축 방향 구멍 (다른 측면도에 그린 HoleItem): 좌측면도 오른쪽 = +z, 우측면도 오른쪽 = −z
        const bool leftSide = (kind == Left);
        for (int h = 0; h < holes.size(); ++h) {
            const HoleFeature &hf = holes.at(h);
            if (hf.leftSide == leftSide)
                continue;                                   // 이 쪽 측면도에 사용자가 그린 구멍
            double hx0 = 0.0, hx1 = 0.0;
            if (!hf.xRange(loops, hx0, hx1))
                continue;
            const QPointF hc = c + u * (leftSide ? hf.z : -hf.z) + n * hf.y;
            (hf.openToward(leftSide) ? out.visibleCircles : out.hiddenCircles) << ProjCircle{hc, hf.hole.diameter * 0.5};
        }
        // 정면에 구멍 단면 도구로 그린 구멍 (절단면 z = 0 위)
        for (int h = 0; h < secHoles.size(); ++h) {
            const SectionHole &sh = secHoles.at(h);
            const double r = sh.hole.diameter * 0.5;
            if (sh.axial) {
                // 축 방향: 이 쪽 끝면에서 들어간 구멍이거나 관통이면 실선 원, 아니면 숨은선 원
                const bool open = sh.hole.throughHole || (leftSide ? sh.dirSign > 0.0 : sh.dirSign < 0.0);
                (open ? out.visibleCircles : out.hiddenCircles) << ProjCircle{c + n * sh.s, r};
            } else {
                // 반경 방향: 측면에서는 재료 속 → 숨은선 두 줄 (입구 높이 s 에서 드릴 깊이만큼 축 쪽으로)
                HoleFeature tmp;
                tmp.hole = sh.hole;
                const double depth = std::min(tmp.drillDepth(sh.thickness), std::fabs(sh.s) + rMax);
                const double s1 = sh.s + sh.dirSign * depth;
                for (int sgn = -1; sgn <= 1; sgn += 2)
                    out.hidden << QLineF(c + u * (sgn * r) + n * sh.s, c + u * (sgn * r) + n * s1);
            }
        }
        return out;
    }

    if (kind == Front)
        return out;                                         // 정면 구멍 단면은 drawView 에서 (구멍 단면 생성기)

    // ── 평면(외형): 축과 수직 방향에서 본 모습 ──
    QList<double> breaks;
    for (int i = 0; i < loops.size(); ++i)
        for (int k = 0; k < loops.at(i).pts.size(); ++k)
            breaks << loops.at(i).pts.at(k).x();
    std::sort(breaks.begin(), breaks.end());

    QList<ALine> lines;
    QList<VLine> vlines;
    for (int i = 0; i < loops.size(); ++i) {
        const QPolygonF &p = loops.at(i).pts;
        for (int k = 0; k < p.size(); ++k) {
            const QPointF a = p.at(k), b = p.at((k + 1) % p.size());
            if (a.y() < 1e-6 && b.y() < 1e-6)
                continue;                                        // 축 위의 변
            if (std::fabs(a.x() - b.x()) < kEpsX) {               // 끝면·턱면 (옆에서 보면 세로선)
                const double rt = std::max(a.y(), b.y());
                const double R = std::max(outerR(loops, a.x() - 1e-4), outerR(loops, a.x() + 1e-4));
                vlines << VLine{a.x(), rt, rt >= R - 1e-3};   // R 은 1e-4 옆에서 재므로 모따기 면이면 그만큼 큼
                continue;
            }
            // 기울거나 수평인 변: 꼭짓점 x 마다 잘라 조각별 판정
            const double x0 = std::min(a.x(), b.x()), x1 = std::max(a.x(), b.x());
            QList<double> cuts;
            cuts << x0;
            for (int t = 0; t < breaks.size(); ++t)
                if (breaks.at(t) > x0 + kEpsX && breaks.at(t) < x1 - kEpsX)
                    cuts << breaks.at(t);
            cuts << x1;
            for (int t = 0; t + 1 < cuts.size(); ++t) {
                const double sa = cuts.at(t), sb = cuts.at(t + 1);
                if (sb - sa < kEpsX)
                    continue;
                const double ra = a.y() + (sa - a.x()) * (b.y() - a.y()) / (b.x() - a.x());
                const double rb = a.y() + (sb - a.x()) * (b.y() - a.y()) / (b.x() - a.x());
                const double xm = (sa + sb) * 0.5, rm = (ra + rb) * 0.5;
                lines << ALine{QPointF(sa, ra), QPointF(sb, rb), rm >= outerR(loops, xm) - 1e-6};
            }
        }
        // 각진 꼭짓점의 원 모서리 → 세로선
        for (int k = 0; k < p.size(); ++k) {
            if (!isEdgeVertex(p, k))
                continue;
            const double xv = p.at(k).x(), rv = p.at(k).y();
            const double R = std::max(outerR(loops, xv - 1e-4), outerR(loops, xv + 1e-4));
            vlines << VLine{xv, rv, rv >= R - 1e-3};
        }
    }

    const QPointF base = a0 + n * param;
    // 세로선: 같은 x 에서 가장 긴 실선 하나 + 그보다 긴 숨은선만
    QList<VLine> vfinal;
    for (int i = 0; i < vlines.size(); ++i) {
        const VLine &v = vlines.at(i);
        bool skip = false;
        for (int k = 0; k < vlines.size() && !skip; ++k) {
            if (k == i || std::fabs(vlines.at(k).x - v.x) > 1e-5)
                continue;
            const VLine &o = vlines.at(k);
            if (o.visible && o.r >= v.r - 1e-6 && (!v.visible || o.r > v.r + 1e-6 || k < i))
                skip = true;                                    // 실선이 덮음 (같으면 앞의 것만)
            else if (!o.visible && !v.visible && std::fabs(o.r - v.r) < 1e-6 && k < i)
                skip = true;
        }
        if (!skip)
            vfinal << v;
    }
    for (int i = 0; i < vfinal.size(); ++i) {
        const VLine &v = vfinal.at(i);
        const QLineF ln(base + u * v.x - n * v.r, base + u * v.x + n * v.r);
        (v.visible ? out.visible : out.hidden) << ln;
    }
    for (int i = 0; i < lines.size(); ++i) {
        const ALine &l = lines.at(i);
        if (!l.visible && coveredBy(l, lines))
            continue;
        for (int sgn = -1; sgn <= 1; sgn += 2) {
            const QLineF ln(base + u * l.a.x() + n * (sgn * l.a.y()), base + u * l.b.x() + n * (sgn * l.b.y()));
            (l.visible ? out.visible : out.hidden) << ln;
        }
    }
    out.center << QLineF(base + u * (xMin - kCenterOver), base + u * (xMax + kCenterOver));
    // 뷰 위쪽 방향 e (로컬 y, z) · 보는 쪽 dn: 평면도 = 위(+y)에서 봄 → e = (0, −1) (뷰 위쪽 = 뒤 = −z)
    //   회전체 보조 투상도(φ): dn = (cos φ, sin φ), e = (sin φ, −cos φ)
    double ey = 0.0, ez = -1.0, dny = 1.0;
    if (isRevFaceKind(kind)) {
        const double ph = qDegreesToRadians(revFaceAngle(kind));
        ey = std::sin(ph);
        ez = -std::cos(ph);
        dny = std::cos(ph);
    }
    for (int h = 0; h < holes.size(); ++h) {
        const HoleFeature &hf = holes.at(h);
        double hx0 = 0.0, hx1 = 0.0;
        if (!hf.xRange(loops, hx0, hx1))
            continue;
        const double off = hf.y * ey + hf.z * ez;           // 평면도면 −z
        for (int sgn = -1; sgn <= 1; sgn += 2)
            out.hidden << QLineF(base + u * hx0 + n * (off + sgn * hf.hole.diameter * 0.5),
                                 base + u * hx1 + n * (off + sgn * hf.hole.diameter * 0.5));
    }
    // 정면에 구멍 단면 도구로 그린 구멍: 평면도는 위(정면 +s 쪽)에서 내려다본 모습
    for (int h = 0; h < secHoles.size(); ++h) {
        const SectionHole &sh = secHoles.at(h);
        const double r = sh.hole.diameter * 0.5;
        HoleFeature tmp;
        tmp.hole = sh.hole;
        if (sh.axial) {
            // 축 방향: 재료 속 → 숨은선 두 줄 (입구 x 에서 드릴 깊이만큼). 절단면(z = 0) 위라 뷰 높이 = s·ey
            const double x1 = sh.x + sh.dirSign * tmp.drillDepth(sh.thickness);
            const double s0 = sh.s * ey;
            for (int sgn = -1; sgn <= 1; sgn += 2)
                out.hidden << QLineF(base + u * sh.x + n * (s0 + sgn * r), base + u * x1 + n * (s0 + sgn * r));
        } else if (std::fabs(ey) < 1e-6) {
            // 반경 방향(y 축 방향)을 정면으로 봄: 보는 쪽에서 들어가면 보이는 원, 아니면 숨은선 원 (관통이면 보임)
            const bool open = sh.s * dny > 0.0 || sh.hole.throughHole;
            (open ? out.visibleCircles : out.hiddenCircles) << ProjCircle{base + u * sh.x, r};
        } else {
            // 비스듬히 봄: 재료 속 숨은선 두 줄 (입구 높이 → 드릴 깊이만큼 축 쪽)
            const double s1 = sh.s + sh.dirSign * tmp.drillDepth(sh.thickness);
            for (int sgn = -1; sgn <= 1; sgn += 2)
                out.hidden << QLineF(base + u * (sh.x + sgn * r) + n * (sh.s * ey),
                                     base + u * (sh.x + sgn * r) + n * (s1 * ey));
        }
    }
    return out;
}

namespace {
// 선 l 에서 모양 area 안에 든 부분을 뺀 조각들 (모양의 변과 만나는 곳마다 끊고, 조각 가운데 점으로 안팎 판정)
QList<QLineF> linePiecesOutside(const QLineF &l, const QPainterPath &area)
{
    QList<double> ts;
    ts << 0.0 << 1.0;
    const QList<QPolygonF> polys = area.toSubpathPolygons();
    for (int p = 0; p < polys.size(); ++p)
        for (int k = 0; k < polys.at(p).size(); ++k) {
            const QLineF e(polys.at(p).at(k), polys.at(p).at((k + 1) % polys.at(p).size()));
            QPointF x;
            if (e.length() > 1e-9 && l.intersects(e, &x) == QLineF::BoundedIntersection)
                ts << QLineF(l.p1(), x).length() / l.length();
        }
    std::sort(ts.begin(), ts.end());
    QList<QLineF> out;
    for (int i = 0; i + 1 < ts.size(); ++i) {
        const QLineF piece(l.pointAt(ts.at(i)), l.pointAt(ts.at(i + 1)));
        if (piece.length() < 1e-6 || area.contains(piece.pointAt(0.5)))
            continue;
        if (!out.isEmpty() && QLineF(out.last().p2(), piece.p1()).length() < 1e-6)
            out.last().setP2(piece.p2());               // 이어진 조각은 한 선으로
        else
            out << piece;
    }
    return out;
}

// 정면도: 안쪽에서 시작하는 돌기(리브)의 선은 합친 회전체(보스) 안에서 지운다 (2026-12-24)
//   합친 회전체는 정면에 축을 지나는 단면(속이 보이는 모양)으로 그려지므로, 그 옆·뒤로 지나가는 리브가 겹쳐 보이면 안 됨
//   표면에서 바깥으로 나온 보통 돌기의 선은 건드리지 않음. 둥근 면까지 밑면을 내린 돌기(roundSeat)는 묻힌 부분이 있어 같이 봄 (2026-12-28)
void clipRibsInRevolves(MyGraphicsScene *scene, const QString &plateUuid, const QList<ExtrudeInfo> &bosses, ProjDrawing &d)
{
    QList<QRectF> ribs;                                 // 리브들의 정면 자리 (도면 사각)
    for (int i = 0; i < bosses.size(); ++i) {
        const ExtrudeInfo &b = bosses.at(i);
        if (!(b.fromEnd || b.roundSeat) || b.rings.isEmpty())
            continue;
        const double a = qDegreesToRadians(b.angleDeg);
        const QPointF n(std::cos(a), std::sin(a)), u(-std::sin(a), std::cos(a));
        QPolygonF q;
        for (int r = 0; r < b.rings.size(); ++r)
            for (int k = 0; k < b.rings.at(r).size(); ++k)
                q << b.a0 + n * b.x0 + u * b.rings.at(r).at(k).x() << b.a0 + n * b.x1 + u * b.rings.at(r).at(k).x();
        ribs << q.boundingRect().adjusted(-1e-3, -1e-3, 1e-3, 1e-3);
    }
    if (ribs.isEmpty())
        return;
    QPainterPath body;                                  // 합친 회전체들의 속을 메운 축 단면
    const QList<ExtrudeInfo> revs = PartPlacement::revolveMembers(scene, plateUuid);
    for (int i = 0; i < revs.size(); ++i)
        body = body.united(PartPlacement::revolveFilledSliceAt(scene, revs.at(i).uuid,
                                                               PartPlacement::placementZ(scene, revs.at(i).uuid)));
    if (body.isEmpty())
        return;
    body = body.simplified();
    QList<QLineF> *lists[2] = {&d.visible, &d.hidden};
    for (int s = 0; s < 2; ++s) {
        QList<QLineF> kept;
        for (int i = 0; i < lists[s]->size(); ++i) {
            const QLineF l = lists[s]->at(i);
            bool ofRib = false;
            for (int r = 0; r < ribs.size() && !ofRib; ++r)
                ofRib = ribs.at(r).contains(l.p1()) && ribs.at(r).contains(l.p2());
            if (ofRib && l.length() > 1e-9)
                kept << linePiecesOutside(l, body);
            else
                kept << l;
        }
        *lists[s] = kept;
    }
    // 둥근 면 위 돌기의 바닥 R 도 회전체 단면 안에서는 그리지 않음 (2026-12-28)
    QList<ProjTaggedLine> *tagged[2] = {&d.visibleTagged, &d.hiddenTagged};
    QList<ProjEllipse> *arcs[2] = {&d.visibleEllipses, &d.hiddenEllipses};
    for (int s = 0; s < 2; ++s) {
        QList<ProjTaggedLine> kept;
        for (int i = 0; i < tagged[s]->size(); ++i) {
            const ProjTaggedLine t = tagged[s]->at(i);
            if (!t.extrudeId.contains(QLatin1Char('@'))) {
                kept << t;
                continue;
            }
            const QList<QLineF> ps = linePiecesOutside(t.line, body);
            for (int k = 0; k < ps.size(); ++k) {
                ProjTaggedLine q;
                q.line = ps.at(k);
                q.extrudeId = t.extrudeId;
                kept << q;
            }
        }
        *tagged[s] = kept;
        for (int i = arcs[s]->size() - 1; i >= 0; --i) {
            const ProjEllipse &e = arcs[s]->at(i);
            if (e.extrudeId.contains(QLatin1Char('@')) && body.contains(e.pointAt(0.5 * (e.t0 + e.t1))))
                arcs[s]->removeAt(i);
        }
    }
}

// 정면도: 돌기(리브) 발치 R — 리브 세로선을 접점에서 끊고 호를 그린다 (2026-12-25)
//   예전엔 세로선이 바닥까지 내려온 채 남아, 그 자리의 R 호와 겹쳐 보였음
void addBossFrontFillets(MyGraphicsScene *scene, const QString &plateUuid, ProjDrawing &d)
{
    const QList<PlateView::BossFrontFillet> fs = PlateView::bossFrontFillets(scene, plateUuid);
    for (int i = 0; i < fs.size(); ++i) {
        const PlateView::BossFrontFillet &f = fs.at(i);
        if (!f.visible)
            continue;
        // 끊을 토막: 꼭짓점 → 접점
        QList<QLineF> cuts;
        if (f.cutWall)
            cuts << QLineF(f.at, f.at + QPointF(0.0, f.dz * f.cz));
        if (f.cutFloor)
            cuts << QLineF(f.at, f.at + QPointF(f.ds * f.cs, 0.0));
        for (int c = 0; c < cuts.size(); ++c) {
            // 토막을 얇은 사각으로 보고 그 안의 선만 뺌 (수직인 선은 두께만큼도 줄지 않게 방향이 같은 선만)
            const QPointF dir = (cuts.at(c).p2() - cuts.at(c).p1()) / cuts.at(c).length();
            QPainterPath area;
            area.addRect(QRectF(cuts.at(c).p1(), cuts.at(c).p2()).normalized().adjusted(
                dir.x() == 0.0 ? -0.005 : 0.0, dir.y() == 0.0 ? -0.005 : 0.0, dir.x() == 0.0 ? 0.005 : 0.0,
                dir.y() == 0.0 ? 0.005 : 0.0));
            // 숨은선도 같이 끊음: 웹 뒤쪽 리브의 선은 앞 리브 실선과 같은 자리의 숨은선이라, 실선만 줄이면 덮이지 않고 되살아남
            QList<QLineF> *lists[2] = {&d.visible, &d.hidden};
            for (int s = 0; s < 2; ++s) {
                QList<QLineF> kept;
                for (int k = 0; k < lists[s]->size(); ++k) {
                    const QLineF l = lists[s]->at(k);
                    const QPointF v = l.p2() - l.p1();
                    if (l.length() > 1e-9 && std::fabs(v.x() * dir.y() - v.y() * dir.x()) < 1e-4 * l.length())
                        kept << linePiecesOutside(l, area);
                    else
                        kept << l;
                }
                *lists[s] = kept;
            }
        }
        if (f.chamfer) {
            ProjTaggedLine t;
            t.line = QLineF(f.at + QPointF(f.ds * f.cs, 0.0), f.at + QPointF(0.0, f.dz * f.cz));
            t.extrudeId = f.uuid;
            d.visibleTagged << t;
            continue;
        }
        ProjEllipse arc;
        arc.c = f.at + QPointF(f.ds * f.r, f.dz * f.r);
        arc.major = QPointF(f.r, 0.0);
        arc.full = false;
        const double aw = f.ds < 0 ? 0.0 : M_PI, af = f.dz < 0 ? M_PI / 2.0 : -M_PI / 2.0;   // 벽·바닥 접점 방향
        double sw = af - aw;
        while (sw > M_PI)
            sw -= 2.0 * M_PI;
        while (sw <= -M_PI)
            sw += 2.0 * M_PI;
        arc.t0 = sw > 0.0 ? aw : af;
        arc.t1 = arc.t0 + std::fabs(sw);
        arc.extrudeId = f.uuid;                         // 호를 지우면 R 기록도 지움
        d.visibleEllipses << arc;
    }
}
} // namespace

bool ProjectionView::drawView(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid,
                              const QString &viewId, int kind, double param, bool showHidden, QString *error,
                              bool noChamfer)
{
    if (!ctx || !scene || !ctx->entityFactory() || !ctx->layerManager())
        return false;
    PartPathsCache pathsCache(scene);                   // 이 작업 동안 부품 단면 계산은 한 번만
    PartPlacement::CacheScope plateCache(scene);        // 판 모양(resolve)·판 구멍 계산도 한 번만
    QList<RevolveLoop> loops;
    QPointF a0;
    double angleDeg = 0.0;
    QString name;
    ProjDrawing d;
    const bool plate = PlateView::isPlate(scene, partUuid);
    if (plate) {
        // 판(단독 돌출): 측면·평면 외형 + 구멍, 정면 = 옆면 구멍 숨은선
        ExtrudeInfo ei;
        QPointF ref;
        if (!PlateView::frame(scene, partUuid, ei, a0, ref)) {
            if (error)
                *error = QStringLiteral("판의 공간을 찾지 못했습니다.");
            return false;
        }
        if (kind == Front)
            showHidden = true;                          // 옆면 구멍은 정면에 숨은선으로 (관례)
        QList<PlateHole> phs = PlateView::holes(scene, partUuid);
        const bool frontOff = kind == Front && frontHiddenOff(scene, partUuid);   // 정면 숨은선 끔 (2026-12-28)
        if (frontOff)
            phs.clear();                                // 옆면 구멍의 숨은선과 그 중심선
        if (kind == Front) {
            // 결과 외형이 구멍 단면 선으로 그리는 구멍은 숨은선을 그리지 않음 (두 겹이 됐음, 2026-12-27)
            const QList<PlateHole> shown = BoolMenu::frontSectionHoles(scene, partUuid);
            for (int i = phs.size() - 1; i >= 0; --i)
                for (int k = 0; k < shown.size(); ++k)
                    if ((phs.at(i).entry - shown.at(k).entry).length() < 1e-6f &&
                        (phs.at(i).dir - shown.at(k).dir).length() < 1e-6f && phs.at(i).viewId == shown.at(k).viewId) {
                        phs.removeAt(i);
                        break;
                    }
        }
        // 돌기 + 합친 회전체 구멍이 판을 뚫는 자리 (정면 제외, 2026-12-04)
        auto bss = PlateView::viewBosses(scene, partUuid, kind);
        if (kind != Front)
            growPlates(scene, partUuid, ei, bss);          // 회전체에 맞닿은 다리는 남은 면까지 이음
        d = PlateView::build(ei, kind, a0, param, showHidden, phs, viewId, bss);
        PlateView::addFootArcs(d, kind, a0, param, showHidden, bss);    // 둥근 면 위 돌기의 바닥 R
        PlateView::addRoundArcs(d, kind, a0, param, showHidden, bss);   // 원형 돌기의 바닥 R·윗변 R 호 (2026-12-28)
        if (kind == Front)
        {
            clipRibsInRevolves(scene, partUuid, bss, d);   // 리브 선은 보스 단면 안에서 지움
            addBossFrontFillets(scene, partUuid, d);       // 리브 발치 R: 세로선을 접점에서 끊고 호
            // 정면 단면에 걸린 돌기는 회전체 단면이 한 덩어리로 그림 — 잘린 면 위의 돌기 외형선은 뺌 (2026-12-28)
            const QStringList revs = PartPlacement::revolvesInPlace(scene, partUuid);
            for (int i = 0; i < revs.size(); ++i) {
                const QPainterPath area = PartPlacement::mergedBossArea(scene, revs.at(i));
                if (area.isEmpty())
                    continue;
                QPainterPathStroker grow;               // 경계 위의 선도 들어가게 조금 넓힘
                grow.setWidth(0.02);
                grow.setJoinStyle(Qt::MiterJoin);
                const QPainterPath wide = area.united(grow.createStroke(area));
                QList<QLineF> kept;
                for (int k = 0; k < d.visible.size(); ++k)
                    kept << linePiecesOutside(d.visible.at(k), wide);
                d.visible = kept;
                // 둘레 R 도 단면 외형이 그림 (가운데가 단면 경계 위)
                QList<ProjEllipse> *arcs[2] = {&d.visibleEllipses, &d.hiddenEllipses};
                for (int s = 0; s < 2; ++s)
                    for (int k = arcs[s]->size() - 1; k >= 0; --k)
                        if (arcs[s]->at(k).extrudeId.contains(QLatin1Char('@')) &&
                            wide.contains(arcs[s]->at(k).pointAt(0.5 * (arcs[s]->at(k).t0 + arcs[s]->at(k).t1))))
                            arcs[s]->removeAt(k);
                // 단면에는 뒤쪽 숨은선을 그리지 않음 — 잘린 면 안에 온전히 든 돌기 옆 모서리
                for (int k = d.hidden.size() - 1; k >= 0; --k)
                    if (linePiecesOutside(d.hidden.at(k), wide).isEmpty())
                        d.hidden.removeAt(k);
            }
        }
        if (frontOff) {                                 // 가려진 돌기 모서리 등
            d.hidden.clear();
            d.hiddenCircles.clear();
            d.hiddenEllipses.clear();
            d.hiddenTagged.clear();
        }
        PlateView::dropBoreRings(d, kind, a0, param, bss);   // 구멍 원은 합친 회전체 원이 참 원으로 그림
        // [정면 단면으로 보기]면 정면은 단면(구멍 자리가 잘려 보임) → 옆면 구멍 숨은선은 그리지 않음
        if (kind == Front &&
            scene->symbolRegistry()->symbolInfo(SectionView::groupOf(scene, partUuid)).props.value(QStringLiteral("FrontSection")).toBool()) {
            d.hidden.clear();
            d.hiddenCircles.clear();
            // 정면 단면이면 돌기·파내기도 단면 외형(절단면 + 뒤 모서리)이 그리므로 정면 돌기 모서리는 그리지 않음
            //   (돌기 위 포켓 입구에 돌기 앞면 선이 겹쳐 남던 것, 2026-12-03)
            d.visible.clear();
            d.visibleCircles.clear();
            d.visibleEllipses.clear();
            d.visibleTagged.clear();
        }
        if (kind == Front)
            RevolveCore::dropCoreLines(scene, partUuid, d.hidden);   // 회전체 속에 묻힌 심이 파내기에 잘린 자리
        if (kind == Front && d.isEmpty())
            return true;
    } else if (!MechModel3D::revolveSection(scene, partUuid, loops, a0, angleDeg, name)) {
        if (error)
            *error = QStringLiteral("이 부품은 투상도를 만들 수 있는 회전체가 아닙니다.");
        return false;
    } else {
        d = buildRevolve(scene, partUuid, loops, kind, a0, angleDeg, param, showHidden, noChamfer);
        // 윤곽 안쪽만 남기기(파내기)로 깎인 회전체 외형 (2026-12-27)
        OutlineKeep::applyView(scene, partUuid, kind, param, loops, a0, angleDeg, showHidden, d, noChamfer);
        if (isRevFaceKind(kind)) {
            // 받침대 등 붙은 돌출에 가려지는 회전체 외형 → 숨은선
            occludeByExtrudes(scene, partUuid, kind, param, loops, a0, angleDeg, d);
            if (!showHidden) {
                d.hidden.clear();
                d.hiddenCircles.clear();
            }
        }
    }
    if (kind == Front && !plate) {
        // 구멍 단면 자리는 해칭에서 뺀다 (원본 해칭·미러 해칭 모두). 3D 단면은 선 영역이라 영향 없음
        const QPainterPath holeArea = frontHoleArea(scene, partUuid, loops, a0, angleDeg);
        drawFrontMirror(ctx, scene, partUuid, viewId, a0, angleDeg, holeArea);
        drawFrontHoles(ctx, scene, partUuid, viewId, loops, a0, angleDeg);
        updatePartHatch(ctx, scene, partUuid, holeArea);
        drawKeptSection(ctx, scene, partUuid, viewId, holeArea);
        const bool frontOff = frontHiddenOff(scene, partUuid);   // 정면 숨은선 끔 (2026-12-28)
        drawExtrudes(ctx, scene, partUuid, viewId, kind, param, showHidden && !frontOff, loops, a0, angleDeg);
        if (!frontOff)                                  // 정면에서 받침대 속 구멍은 모두 숨은선
            drawAuxHoles(ctx, scene, partUuid, viewId, kind, param, showHidden, a0, angleDeg);
        return true;
    }
    // 회전체 심(RevolveCore)은 자기 선이 없음 — 몸통 선은 아래에서 합친 회전체가 그림 (2026-12-29)
    if (d.isEmpty() && d.center.isEmpty() && RevolveCore::coreOf(scene, partUuid).isEmpty()) {
        if (error)
            *error = QStringLiteral("투상도를 만들 선이 없습니다.");
        return false;
    }
    const QString visLayer = partLayer(ctx, scene, partUuid);     // 부품 원본 선의 레이어
    const QString hidLayer = showHidden ? hiddenLayer(ctx) : visLayer;
    const QString cenLayer = centerLayer(ctx);
    const QPen visPen = AbstractTool::layerPenFor(ctx, visLayer);
    const QPen hidPen = AbstractTool::layerPenFor(ctx, hidLayer);
    const QPen cenPen = AbstractTool::layerPenFor(ctx, cenLayer);
    EntityFactory *ef = ctx->entityFactory();
    // 같은 자리 같은 원은 하나만 (예: 양쪽 벽의 같은 축 구멍이 측면도에 겹쳐 두 번 그려졌음). 보이는 원과 겹친 숨은 원도 뺌
    {
        QList<ProjCircle> *cl[2] = {&d.visibleCircles, &d.hiddenCircles};
        QSet<QString> seen;
        for (int l = 0; l < 2; ++l) {
            QList<ProjCircle> uniq;
            for (int i = 0; i < cl[l]->size(); ++i) {
                const ProjCircle &c = cl[l]->at(i);
                const QString key = QStringLiteral("%1,%2,%3").arg(qRound64(c.c.x() * 1e4)).arg(qRound64(c.c.y() * 1e4))
                                        .arg(qRound64(c.r * 1e4));
                if (seen.contains(key))
                    continue;
                seen.insert(key);
                uniq << c;
            }
            *cl[l] = uniq;
        }
    }
    // [평행축기어] 측면도: 피치원(가는 1점 쇄선) + 축 구멍 키홈 (GearTool 이 회전체 props 에 기록, 2026-12-17)
    if (!plate && (kind == Left || kind == Right))
        addGearSideDetails(ctx, scene, partUuid, viewId, kind, param, a0, angleDeg, d, visLayer, visPen,
                           cenLayer, cenPen);
    for (int i = 0; i < d.visibleCircles.size(); ++i)
        addItem(ctx, scene, ef->createCircle(d.visibleCircles.at(i).c, d.visibleCircles.at(i).r, visPen), visLayer, viewId);
    for (int i = 0; i < d.hiddenCircles.size(); ++i)
        addItem(ctx, scene, ef->createCircle(d.hiddenCircles.at(i).c, d.hiddenCircles.at(i).r, hidPen), hidLayer, viewId);
    // 원호 (ratio = 1 인 ProjEllipse 조각 — 판 투상도의 R 윤곽 등). 시작각 = major 방향 + t0, 반시계로 t1 − t0
    {
        const QList<ProjEllipse> *els[2] = {&d.visibleEllipses, &d.hiddenEllipses};
        for (int l = 0; l < 2; ++l)
            for (int i = 0; i < els[l]->size(); ++i) {
                const ProjEllipse &e = els[l]->at(i);
                const double r = std::hypot(e.major.x(), e.major.y());
                if (r < 1e-9 || std::fabs(e.ratio - 1.0) > 1e-6)
                    continue;                           // 투상도에는 원호만 (타원은 등각도 전용)
                const double base = qRadiansToDegrees(std::atan2(e.major.y(), e.major.x()));
                QGraphicsItem *it = e.full ? ef->createCircle(e.c, r, l == 0 ? visPen : hidPen)
                                           : ef->createArc(e.c, r, base + qRadiansToDegrees(e.t0),
                                                           qRadiansToDegrees(e.t1 - e.t0), l == 0 ? visPen : hidPen);
                // 모서리 R 호 → 그 R 기록 표시 (ERASE 로 호를 지우면 syncAfterErase 가 R 기록을 지워 모서리가 원래대로)
                if (it && !e.extrudeId.isEmpty())
                    it->setData(MECH_EXTRUDE_ID, e.extrudeId);
                addItem(ctx, scene, it, l == 0 ? visLayer : hidLayer, viewId);
            }
    }
    // 모서리 C 빗변 (기록 UUID 붙은 직선 — 지우면 syncAfterErase 가 모따기 기록을 지움, 2026-12-07)
    {
        const QList<ProjTaggedLine> *tls[2] = {&d.visibleTagged, &d.hiddenTagged};
        for (int l = 0; l < 2; ++l)
            for (int i = 0; i < tls[l]->size(); ++i) {
                const ProjTaggedLine &t = tls[l]->at(i);
                QGraphicsItem *it = ef->createLine(t.line, l == 0 ? visPen : hidPen);
                if (it && !t.extrudeId.isEmpty())
                    it->setData(MECH_EXTRUDE_ID, t.extrudeId);
                addItem(ctx, scene, it, l == 0 ? visLayer : hidLayer, viewId);
            }
    }
    // 같은 선 두 번 그리지 않기 (예: 평면도에서 겹쳐 보이는 두 구멍)
    {
        QList<QLineF> *lists[3] = {&d.visible, &d.hidden, &d.center};
        for (int l = 0; l < 3; ++l) {
            QList<QLineF> uniq;
            for (int a = 0; a < lists[l]->size(); ++a) {
                const QLineF &ln = lists[l]->at(a);
                bool dup = false;
                for (int b = 0; b < uniq.size() && !dup; ++b) {
                    const QLineF &o = uniq.at(b);
                    dup = (QLineF(o.p1(), ln.p1()).length() < 1e-6 && QLineF(o.p2(), ln.p2()).length() < 1e-6) ||
                          (QLineF(o.p1(), ln.p2()).length() < 1e-6 && QLineF(o.p2(), ln.p1()).length() < 1e-6);
                }
                if (!dup)
                    uniq << ln;
            }
            mergeCollinear(uniq);
            *lists[l] = uniq;
        }
        // 실선이 그대로 덮는 숨은선은 뺀다 — 실선이 이긴다 (2026-12-03: 다른 뷰에서 돌기 위에 올린 돌기의
        //   밑 모서리가 받침 돌기 윗변 실선과 같은 자리에 숨은선으로 한 번 더 그려지던 것)
        QList<QLineF> keptHidden;
        for (int h = 0; h < d.hidden.size(); ++h)
            if (!lineCoveredBy(d.hidden.at(h), d.visible))
                keptHidden << d.hidden.at(h);
        d.hidden = keptHidden;
    }
    for (int i = 0; i < d.visible.size(); ++i)
        addItem(ctx, scene, ef->createLine(d.visible.at(i), visPen), visLayer, viewId);
    for (int i = 0; i < d.hidden.size(); ++i)
        addItem(ctx, scene, ef->createLine(d.hidden.at(i), hidPen), hidLayer, viewId);
    for (int i = 0; i < d.center.size(); ++i)
        addItem(ctx, scene, ef->createLine(d.center.at(i), cenPen), cenLayer, viewId);
    if (!plate) {
        drawExtrudes(ctx, scene, partUuid, viewId, kind, param, showHidden, loops, a0, angleDeg);
        drawAuxHoles(ctx, scene, partUuid, viewId, kind, param, showHidden, a0, angleDeg);
        // 회전체 측면도 반쪽 보기 (2026-12-27)
        if (kind == Left || kind == Right)
            HalfView::applyAfterDraw(ctx, scene, partUuid, viewId, cenLayer, visLayer);
    } else {
        // 하우징을 지나가는 회전체 배치(축·원기둥 등)도 이 뷰에 조립 선으로 (2026-12-03)
        //   부품 합치기로 이 판에 합친 회전체는 이 판 외형선 레이어로 (2026-12-03)
        //   숨은선 켜기/끄기도 따름 (2026-12-27) — d = 판이 이미 그린 선 (같은 자리 숨은선을 두 번 그리지 않게)
        PartPlacement::drawInHousingView(ctx, scene, partUuid, viewId, kind, param, visLayer, nullptr, noChamfer,
                                         showHidden, &d);
        // 원호–직선 R 이 닿는 원(합친 회전체 외형)은 R 조각 속 구간을 빼고 호로 (2026-12-05)
        PlateView::trimFreeFilletCircles(ctx, scene, partUuid, viewId, kind, param);
        // 대칭 부품 반쪽 보기 (2026-12-05): 대칭선에서 자르고 대칭 기호
        HalfView::applyAfterDraw(ctx, scene, partUuid, viewId, cenLayer, visLayer);
    }
    return true;
}

void ProjectionView::addViewRecord(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid,
                                   const QString &viewId, int kind, double param, bool showHidden, bool noChamfer)
{
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    if (!reg->hasSymbol(partUuid))
        return;
    PartPathsCache pathsCache(scene);                   // 이 작업 동안 부품 단면 계산은 한 번만
    PartPlacement::CacheScope plateCache(scene);        // 판 모양(resolve)·판 구멍 계산도 한 번만
    const SymbolInfo oldInfo = reg->symbolInfo(partUuid);
    SymbolInfo info = oldInfo;
    QJsonArray views = viewsOf(oldInfo);
    QPointF a0, ref;
    double angleDeg = 0.0;
    QString name;
    QJsonObject v;
    if (partFrame(scene, partUuid, a0, angleDeg, name, &ref)) {
        const QPointF anc = anchorFor(kind, a0, angleDeg, param);
        v.insert(QStringLiteral("ax"), anc.x());
        v.insert(QStringLiteral("ay"), anc.y());
        v.insert(QStringLiteral("rx"), ref.x());
        v.insert(QStringLiteral("ry"), ref.y());
    }
    v.insert(QStringLiteral("id"), viewId);
    v.insert(QStringLiteral("kind"), kind);
    v.insert(QStringLiteral("param"), param);
    v.insert(QStringLiteral("hidden"), showHidden);
    if (noChamfer)                                      // 모따기선 끄기 — 다시 그리기·저장 뒤에도 유지 (2026-12-27)
        v.insert(QStringLiteral("noChamfer"), true);
    views.append(v);
    info.props[QStringLiteral("Views")] = QString::fromUtf8(QJsonDocument(views).toJson(QJsonDocument::Compact));
    if (ctx && ctx->undoStack())
        ctx->undoStack()->push(new UpdateRegistryCommand(reg, partUuid, oldInfo, info));
    else
        reg->registerSymbol(partUuid, info);
}

int ProjectionView::regeneratePart(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid)
{
    if (!ctx || !scene || !scene->symbolRegistry()->hasSymbol(partUuid))
        return 0;
    // 투상도 선을 경계로 쓰는 돌기(리브)의 스케치를 고쳤으면, 옛 투상 선을 지우기 전에 모양을 기록 (2026-12-24)
    ExtrudeFeature::refreshViewEdgeRegions(scene, ctx->undoStack(), partUuid);
    // 윤곽 안쪽만 남기기가 있으면: 숨긴 스케치를 옮겨진 측면도에 맞추고, 끝에서 숨김을 다시 적용 (실행 취소 때도)
    //   회전체 측면도 반쪽 보기도 같음: 새로 놓거나 옮긴 구멍의 반쪽 표시를 맞춤
    bool kept = !OutlineKeep::of(scene, partUuid).isEmpty();
    // 판에 합친 회전체의 윤곽 기록도 이 판의 측면도를 따라감 / 판 파내기로 깎인(깎였던) 회전체의 정면 단면 숨김 (2026-12-27)
    const QStringList inPlace = PartPlacement::revolvesInPlace(scene, partUuid);
    for (int i = 0; i < inPlace.size() && !kept; ++i)
        kept = !OutlineKeep::of(scene, inPlace.at(i)).isEmpty();
    kept = kept || !PartPlacement::platesOfRevolve(scene, partUuid).isEmpty();
    const bool roundHalf = HalfView::hasRoundHalf(scene, partUuid);
    if (kept || roundHalf)
        pushApplyConcealedOnUndo(ctx->undoStack(), scene);
    RevolveCore::syncPlacement(ctx, scene, partUuid);   // 심으로 합친 회전체를 고쳤으면 배치 자리도 맞춤 (2026-12-29)
    PartPathsCache pathsCache(scene);                   // 이 작업 동안 부품 단면 계산은 한 번만
    PartPlacement::CacheScope plateCache(scene);        // 판 모양(resolve)·판 구멍 계산도 한 번만
    // 다 그린 뒤(이 함수가 끝날 때) 사용자가 고친 선을 다시 적용 (TRIM·FILLET·ERASE 등, 2026-12-29)
    ViewEdits::Hold editHold(ctx, scene);
    ViewEdits::apply(ctx, scene, partUuid);
    // 옛 선을 지우기 전에 그 레이어를 기억 — 스케치를 숨긴 부품도 다시 그린 선이 같은 레이어로 (2026-12-06)
    BoolMenu::rememberLayer(ctx, scene, partUuid);
    const QList<HoleFeature> holes = holesOf(scene, partUuid);
    bool needFront = !holes.isEmpty() || !auxHolesOf(scene, partUuid).isEmpty();
    if (PlateView::isPlate(scene, partUuid)) {
        // 판: 측면·평면도에 놓은 옆면 구멍이 있으면 정면에 숨은선 → 정면 기록 필요
        const QList<PlateHole> phs = PlateView::holes(scene, partUuid);
        for (int i = 0; i < phs.size() && !needFront; ++i)
            needFront = !phs.at(i).fromSection && std::fabs(phs.at(i).dir.z()) < 0.5;
        if (!needFront)
            needFront = !PlateView::bosses(scene, partUuid).isEmpty();   // 돌기 → 정면에 돌기 외형
    } else if (!needFront) {   // 구멍 단면 도구로 정면에 직접 그린 구멍도 정면 뷰(해칭 빼기)가 필요
        QList<RevolveLoop> loops;
        QPointF a0;
        double angleDeg = 0.0;
        QString name;
        if (MechModel3D::revolveSection(scene, partUuid, loops, a0, angleDeg, name))
            needFront = !sectionHolesOf(scene, partUuid, loops, a0, angleDeg).isEmpty();
        if (!needFront)                                 // 합친 판의 측면도에 놓은 구멍 → 해칭에서 뺌 (2026-12-27)
            needFront = !PartPlacement::mergedHoleArea(scene, partUuid).isEmpty();
        if (!needFront)
            needFront = !OutlineKeep::frontCut(scene, partUuid).isEmpty();   // 윤곽으로 깎인 정면 단면
        if (!needFront)
            needFront = !PartPlacement::mergedBossArea(scene, partUuid).isEmpty();   // 단면에 걸린 돌기
    }
    if (needFront)
        ensureFrontView(ctx, scene, partUuid);
    // 이 부품 구멍들의 단면 선(구멍 단면 연동으로 다시 만들어져 뷰 태그가 없는 것 포함)은 정면 뷰가 새로 그린다
    {
        QSet<QString> gids;
        for (int h = 0; h < holes.size(); ++h)
            if (!holes.at(h).groupId.isEmpty())
                gids.insert(holes.at(h).groupId);
        const QList<QGraphicsItem *> items = scene->items();
        for (int k = 0; k < items.size(); ++k) {
            const QString g = items.at(k)->data(HOLE_SECTION_GROUP_ID).toString();
            if (!g.isEmpty() && gids.contains(g) && items.at(k)->data(MECH_VIEW_ID).toString().isEmpty()) {
                if (ctx->undoStack())
                    ctx->undoStack()->push(new RemoveEntityCommand(scene, items.at(k)));
                else
                    scene->removeItem(items.at(k));
            }
        }
    }
    const QJsonArray views = viewsOf(scene->symbolRegistry()->symbolInfo(partUuid));
    int count = 0;
    // 모든 뷰의 옛 선·원을 한 번 훑어서 지우기 (뷰마다 도면 전체를 훑으면 느림)
    {
        QSet<QString> viewIds;
        for (int i = 0; i < views.size(); ++i)
            viewIds.insert(views.at(i).toObject().value(QStringLiteral("id")).toString());
        viewIds.remove(QString());
        const QList<QGraphicsItem *> items = scene->items();
        for (int k = 0; k < items.size(); ++k)
            if (viewIds.contains(items.at(k)->data(MECH_VIEW_ID).toString())) {
                if (ctx->undoStack())
                    ctx->undoStack()->push(new RemoveEntityCommand(scene, items.at(k)));
                else
                    scene->removeItem(items.at(k));
            }
    }
    for (int i = 0; i < views.size(); ++i) {
        const QJsonObject v = views.at(i).toObject();
        const QString viewId = v.value(QStringLiteral("id")).toString();
        // (옛 선·원은 위에서 한 번에 지웠음)
        // 뷰 기준점: 기록된 절대 위치 + 부품이 옮겨진 만큼 → 현재 축 기준 param 으로 다시 계산
        const int kind = v.value(QStringLiteral("kind")).toInt();
        double param = v.value(QStringLiteral("param")).toDouble();
        QPointF a0, ref;
        double angleDeg = 0.0;
        QString name;
        if (v.contains(QStringLiteral("ax")) && partFrame(scene, partUuid, a0, angleDeg, name, &ref)) {
            const QPointF anc(v.value(QStringLiteral("ax")).toDouble() + ref.x() - v.value(QStringLiteral("rx")).toDouble(),
                              v.value(QStringLiteral("ay")).toDouble() + ref.y() - v.value(QStringLiteral("ry")).toDouble());
            param = paramFor(kind, a0, angleDeg, anc);
        }
        if (v.value(QStringLiteral("concealed")).toBool() && kind != Front)
            continue;                                   // 숨긴 투상도: 기록만 남기고 그리지 않음
        if (drawView(ctx, scene, partUuid, viewId, kind, param, v.value(QStringLiteral("hidden")).toBool(), nullptr,
                     v.value(QStringLiteral("noChamfer")).toBool()))
            ++count;
    }
    // 단면도 만들기로 만든 단면도(묶음 A 의 Sections)와 평면도의 절단선도 지금 모양으로
    SectionView::regenerate(ctx, scene, partUuid);
    if (kept)
        OutlineKeep::syncSketch(ctx, scene);
    if (kept || roundHalf)
        pushApplyConcealed(ctx->undoStack(), scene);
    // 판의 투상도에서 파낸 자리가 합친 회전체의 정면 단면(해칭)에도 나오게 — 회전체 쪽은 판을 다시 부르지 않음
    for (int i = 0; i < inPlace.size(); ++i) {
        const QJsonArray rv = viewsOf(scene->symbolRegistry()->symbolInfo(inPlace.at(i)));
        QString front;
        for (int k = 0; k < rv.size(); ++k)
            if (rv.at(k).toObject().value(QStringLiteral("kind")).toInt() == Front)
                front = rv.at(k).toObject().value(QStringLiteral("id")).toString();
        // 정면 기록이 있으면 늘 다시 그림 — 파내기·구멍을 지웠을 때도 원래 단면·해칭으로 되돌아가게
        if (!front.isEmpty() || PartPlacement::hasMergedCut(scene, inPlace.at(i)) ||
            !PartPlacement::mergedHoleArea(scene, inPlace.at(i)).isEmpty() ||
            !PartPlacement::mergedBossArea(scene, inPlace.at(i)).isEmpty())
            regeneratePart(ctx, scene, inPlace.at(i));
    }
    return count;
}

QSet<QString> ProjectionView::viewIdsOf(const QList<QGraphicsItem *> &items)
{
    QSet<QString> ids;
    for (int i = 0; i < items.size(); ++i) {
        if (!items.at(i))
            continue;
        const QString v = items.at(i)->data(MECH_VIEW_ID).toString();
        if (!v.isEmpty())
            ids.insert(v);
        // 투상도에 그린 돌출 선: "ext:<돌출 UUID>|<뷰 UUID>" — 지운 뒤 돌출 기록도 지울지 판단 (syncAfterErase)
        const QString e = items.at(i)->data(MECH_EXTRUDE_ID).toString();
        if (!e.isEmpty())
            ids.insert(QStringLiteral("ext:") + e + QLatin1Char('|') + v);
        // 구멍R·구멍P 객체를 지움 → 부품 투상도(정면 구멍 단면·다른 측면도 원)를 다시 그려야 함
        if (dynamic_cast<const HoleItem *>(items.at(i)))
            ids.insert(QStringLiteral("hole:"));
    }
    // 대칭 짝 구멍을 지움 → 짝도 지움 (syncAfterErase, HoleSymLink)
    {
        const QStringList groups = HoleSymLink::groupsOf(items);
        for (int g = 0; g < groups.size(); ++g)
            ids.insert(QStringLiteral("holesym:") + groups.at(g));
    }
    // 태그 없는(사용자가 그린) 객체들의 범위: "erasebox:x,y,w,h" — 지운 뒤 그 범위에 스케치가 겹치는 판만 다시 그리게
    //   (예전엔 따로 그린 선 하나를 지워도 돌기·모서리 R 이 붙은 하우징 투상도를 모두 다시 그려 1 초쯤 걸렸음, 2026-11-30)
    QRectF box;
    for (int i = 0; i < items.size(); ++i) {
        if (!items.at(i) || !items.at(i)->data(MECH_VIEW_ID).toString().isEmpty() ||
            dynamic_cast<const HoleItem *>(items.at(i)))
            continue;
        const QRectF b = items.at(i)->sceneBoundingRect();
        box = box.isNull() ? b : box.united(b);
    }
    if (!box.isNull())
        ids.insert(QStringLiteral("erasebox:%1,%2,%3,%4").arg(box.x(), 0, 'g', 17).arg(box.y(), 0, 'g', 17)
                       .arg(box.width(), 0, 'g', 17).arg(box.height(), 0, 'g', 17));
    // 자동으로 그린 선을 지움 → 다시 그려도 나오지 않게 모양을 적어 둠 (ViewEdits, 2026-12-29)
    const QStringList erased = ViewEdits::erasedOf(items);
    for (int i = 0; i < erased.size(); ++i)
        ids.insert(erased.at(i));
    return ids;
}

int ProjectionView::syncAfterErase(IAppContext *ctx, MyGraphicsScene *scene, const QSet<QString> &touchedViews)
{
    if (!ctx || !scene)
        return 0;
    // 스케치선을 끈 합친 부품의 결과 외형선("boolout:<A>")을 모두 지움 = 그 부품을 지운 것
    //   → 숨긴 스케치 선·A·B 기록도 삭제 (남겨 두면 저장 모양으로 3D 에 계속 나옴). 일부만 지우면 그대로.
    //   맨 먼저 한다 (2026-12-30, 사용자 보고: 본체 삭제가 몇 초 걸리고 찌꺼기가 남음): 뒤에 두면 곧 지울 부품의
    //   반쪽 보기·구멍·투상도를 모두 다시 풀고 그리며, 숨은 것이 먼저 풀려 이 부품의 것인지 알 수 없음
    {
        QStringList deadParts;
        for (QSet<QString>::const_iterator t = touchedViews.constBegin(); t != touchedViews.constEnd(); ++t)
            if (t->startsWith(QLatin1String("boolout:")))
                deadParts << t->mid(8);
        if (!deadParts.isEmpty()) {
            const QList<QGraphicsItem *> left = scene->items();
            for (int i = 0; i < left.size(); ++i) {
                const QString v = left.at(i)->data(MECH_VIEW_ID).toString();
                if (v.startsWith(QLatin1String("boolout:")))
                    deadParts.removeAll(v.mid(8));      // 외형선이 남음 = 일부만 지움
            }
        }
        for (int i = 0; i < deadParts.size(); ++i)
            if (scene->symbolRegistry()->hasSymbol(deadParts.at(i)))
                BoolMenu::deletePart(ctx, scene, deadParts.at(i));
    }
    // 대칭 짝 구멍: 지운 구멍의 짝(같은 묶음)과 그 중심선도 지움 — 아래 구멍 투상도 갱신("hole:")보다 먼저
    {
        QStringList groups;
        for (QSet<QString>::const_iterator t = touchedViews.constBegin(); t != touchedViews.constEnd(); ++t)
            if (t->startsWith(QLatin1String("holesym:")))
                groups << t->mid(8);
        HoleSymLink::eraseGroups(ctx, scene, groups);
    }
    // 부품 배치 선을 모두 지웠으면 배치 기록도 지움
    if (PartPlacement::syncAfterErase(scene, ctx->undoStack(), touchedViews) > 0)
        PartPlacement::refreshHousings(ctx, scene, true);   // 지운 배치의 하우징 구멍도 없앰
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    // 아직 선이 남아 있는 뷰
    QSet<QString> alive;
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        const QString v = items.at(i)->data(MECH_VIEW_ID).toString();
        if (!v.isEmpty())
            alive.insert(v);
    }
    // 반쪽 보기 측면도(회전체)를 통째로 지웠으면 숨는 쪽에 숨겨 둔 원래 객체(구멍·구멍 중심선·피치원)도 함께 지움 (2026-12-27).
    //   화면에서는 잘린 사본만 골라 지울 수 있어, 숨은 원본이 남았다가 다시 나타나고 구멍은 계속 부품을 뚫고 있었음
    bool hiddenHoleGone = false;
    {
        QStringList goneViews;
        for (QSet<QString>::const_iterator t = touchedViews.constBegin(); t != touchedViews.constEnd(); ++t)
            if (!t->contains(QLatin1Char(':')) && !alive.contains(*t))
                goneViews << *t;
        const QSet<QGraphicsItem *> hid = HalfView::hiddenOf(scene, goneViews, true);
        for (QSet<QGraphicsItem *>::const_iterator h = hid.constBegin(); h != hid.constEnd(); ++h) {
            if (!(*h)->data(MECH_CONCEALED_HOLE).toBool())
                continue;                               // 화면에 보이던 것은 사용자가 고른 것만 지움
            hiddenHoleGone = hiddenHoleGone || dynamic_cast<HoleItem *>(*h);
            if (ctx->undoStack())
                ctx->undoStack()->push(new RemoveEntityCommand(scene, *h));
            else
                scene->removeItem(*h);
        }
    }
    QSet<QString> regen = OutlineKeep::syncAfterErase(ctx, scene, touchedViews);   // 윤곽 안쪽만 남기기 (2026-12-27)
    QSet<QString> frontRegen;                               // 정면 R 기록을 지운 판 (투상도 없어도 다시 그림)
    const QMap<QString, SymbolInfo> all = reg->allSymbols();   // 복사 (도는 중에 기록을 고침)
    if (!touchedViews.isEmpty()) {
        for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
            const QJsonArray views = viewsOf(it.value());
            if (views.isEmpty())
                continue;
            QJsonArray kept;
            bool changed = false;
            bool halfGone = false;                      // 반쪽 보기 뷰를 지움 → 숨겼던 구멍·선을 다시 보이게
            for (int i = 0; i < views.size(); ++i) {
                const QJsonObject v = views.at(i).toObject();
                const QString id = v.value(QStringLiteral("id")).toString();
                if (touchedViews.contains(id) && !alive.contains(id) && v.value(QStringLiteral("kind")).toInt() != Front) {
                    changed = true;                     // 뷰 선을 모두 지움 = 뷰 삭제
                    halfGone = halfGone || v.contains(QStringLiteral("half"));
                    continue;
                }
                kept.append(v);
            }
            if (!changed)
                continue;
            SymbolInfo info = it.value();
            info.props[QStringLiteral("Views")] = QString::fromUtf8(QJsonDocument(kept).toJson(QJsonDocument::Compact));
            if (halfGone)
                pushApplyConcealedOnUndo(ctx->undoStack(), scene);
            if (ctx->undoStack())
                ctx->undoStack()->push(new UpdateRegistryCommand(reg, it.key(), it.value(), info));
            else
                reg->registerSymbol(it.key(), info);
            if (halfGone)
                pushApplyConcealed(ctx->undoStack(), scene);
            regen.insert(it.key());
        }
    }
    // 단면도 선("sect:<A>:<id>")을 모두 지움 = 그 단면도를 지운 것 → 기록·평면도 절단선도 지움
    //   단면 평면이면 그 평면에서 넣은 모서리 R 기록도 지움 → 그 부품의 투상도·정면 외형을 다시 그림 (2026-12-06)
    {
        QSet<QString> rHosts = SectionView::syncAfterErase(ctx, scene, touchedViews, alive);
        rHosts.unite(SectionView::purgeOrphanFillets(ctx, scene));   // 예전에 지운 단면의 남은 R 도 정리
        for (QSet<QString>::const_iterator h = rHosts.constBegin(); h != rHosts.constEnd(); ++h) {
            regen.insert(*h);
            frontRegen.insert(*h);
        }
    }
    // 투상도의 돌출 선을 모두 지움 = 그 돌출을 지운 것 → 돌출 기록도 삭제 (남겨 두면 다시 그릴 때 되살아남)
    //   단, 뷰를 통째로 지운 경우(그 뷰에 남은 선이 없음)는 뷰만 지운 것이므로 돌출은 그대로 둔다
    {
        QHash<QString, QSet<QString>> extViews;         // 돌출 UUID → 지운 선이 있던 뷰들
        for (QSet<QString>::const_iterator t = touchedViews.constBegin(); t != touchedViews.constEnd(); ++t) {
            if (!t->startsWith(QLatin1String("ext:")))
                continue;
            const QString body = t->mid(4);
            const int bar = body.indexOf(QLatin1Char('|'));
            extViews[bar < 0 ? body : body.left(bar)].insert(bar < 0 ? QString() : body.mid(bar + 1));
        }
        if (!extViews.isEmpty()) {
            QSet<QString> extAlive;                     // 아직 선이 남은 돌출
            for (int i = 0; i < items.size(); ++i) {
                const QString e = items.at(i)->data(MECH_EXTRUDE_ID).toString();
                if (!e.isEmpty())
                    extAlive.insert(e);
            }
            for (QHash<QString, QSet<QString>>::const_iterator e = extViews.constBegin(); e != extViews.constEnd(); ++e) {
                // 원형 돌기 R 의 호 ("<돌기 UUID>@FootR" / "@TopR", 2026-12-28): 돌기는 두고 그 R 만 뺌.
                //   한 R 이 뷰마다 좌우 두 호로 보이므로 하나만 지워도 뺀다 (뷰를 통째로 지운 경우는 아래처럼 그대로)
                const int at = e.key().indexOf(QLatin1Char('@'));
                if (at > 0) {
                    const QString boss = e.key().left(at);
                    bool kept = false;
                    for (QSet<QString>::const_iterator v = e.value().constBegin(); v != e.value().constEnd() && !kept; ++v)
                        kept = alive.contains(*v);
                    if (kept && reg->hasSymbol(boss) &&
                        ExtrudeFeature::setRoundR(scene, ctx->undoStack(), boss, e.key().mid(at + 1), 0.0) > 0) {
                        const QString host = reg->symbolInfo(boss).props.value(QStringLiteral("Host")).toString();
                        regen.insert(host);
                        frontRegen.insert(host);
                    }
                    continue;
                }
                if (extAlive.contains(e.key()) || !reg->hasSymbol(e.key()))
                    continue;
                bool viewKept = false;
                for (QSet<QString>::const_iterator v = e.value().constBegin(); v != e.value().constEnd() && !viewKept; ++v)
                    viewKept = alive.contains(*v);
                if (!viewKept)
                    continue;
                const SymbolInfo ei = reg->symbolInfo(e.key());
                if (ei.type != QLatin1String("MechExtrude"))
                    continue;
                if (ctx->undoStack())
                    ctx->undoStack()->push(new UnregisterSymbolCommand(reg, e.key(), ei));
                else
                    reg->unregisterSymbol(e.key());
                regen.insert(ei.props.value(QStringLiteral("Host")).toString());
                // 정면 모서리 R 의 호를 지움 (2026-12-05, 측면도 R 과 같은 방식) — 투상도가 없는 판이어도
                //   정면 외형을 다시 그려야 R 이 빠짐 (아래 다시 그리기는 투상도가 있는 판만 봄)
                if (ei.props.value(QStringLiteral("FilletFront")).toBool())
                    frontRegen.insert(ei.props.value(QStringLiteral("Host")).toString());
                // 대칭 편집으로 함께 만든 짝 R (같은 SymGroup) 도 지움 — 한쪽 호만 지워도 양쪽이 빠짐 (PartSymmetry, 2026-12-05)
                if (!ei.props.value(QStringLiteral("SymGroup")).toString().isEmpty()) {
                    const QString group = ei.props.value(QStringLiteral("SymGroup")).toString();
                    QStringList mates;
                    const QMap<QString, SymbolInfo> &all = reg->allSymbols();
                    for (QMap<QString, SymbolInfo>::const_iterator m = all.constBegin(); m != all.constEnd(); ++m) {
                        if (m.value().type == QLatin1String("MechExtrude") &&
                            m.value().props.value(QStringLiteral("SymGroup")).toString() == group)
                            mates << m.key();
                    }
                    for (int k = 0; k < mates.size(); ++k) {
                        const SymbolInfo mi = reg->symbolInfo(mates.at(k));
                        if (ctx->undoStack())
                            ctx->undoStack()->push(new UnregisterSymbolCommand(reg, mates.at(k), mi));
                        else
                            reg->unregisterSymbol(mates.at(k));
                        const QString mh = mi.props.value(QStringLiteral("Host")).toString();
                        regen.insert(mh);
                        if (mi.props.value(QStringLiteral("FilletFront")).toBool())
                            frontRegen.insert(mh);
                    }
                }
            }
        }
    }
    // 돌기·파내기가 붙은 부품 (스케치·뷰를 지우면 다른 투상도의 선도 바뀜)
    //   지운 것이 사용자 선뿐이면(태그 없음) 그 범위와 스케치 범위(돌기 스케치 Box, 주인 판 Box)가 겹치는 판만
    QRectF eraseBox;
    bool taggedErase = false;
    for (QSet<QString>::const_iterator t = touchedViews.constBegin(); t != touchedViews.constEnd(); ++t) {
        if (t->startsWith(QLatin1String("erasebox:"))) {
            const QStringList v = t->mid(9).split(QLatin1Char(','));
            if (v.size() == 4)
                eraseBox = QRectF(v.at(0).toDouble(), v.at(1).toDouble(), v.at(2).toDouble(), v.at(3).toDouble());
        } else if (!t->isEmpty()) {
            taggedErase = true;
        }
    }
    // 투상도 선(태그 있음)만 지웠으면 돌기 판을 다시 그리지 않는다 — 다시 그리면 방금 지운 선이 되살아나
    //   "같은 객체가 겹쳐 있다가 다시 나오는" 것처럼 보였음 (모서리 R 도 돌기 기록이라 FILLET 뒤부터 그랬음, 2026-12-01).
    //   뷰를 통째로 지운 것·돌출/R 기록을 지운 것은 위에서 이미 regen 에 넣음.
    //   사용자 선(스케치)을 지웠으면 그 범위와 겹치는 판만 (태그 선을 함께 지웠어도 같은 규칙)
    Q_UNUSED(taggedErase);
    const bool onlySketch = !eraseBox.isNull();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd() && onlySketch; ++it) {
        const QMap<QString, QVariant> &p = it.value().props;
        if (it.value().type != QLatin1String("MechExtrude"))
            continue;
        if (!(p.value(QStringLiteral("PlateBoss")).toBool() || p.value(QStringLiteral("PlateFront")).toBool() ||
              p.value(QStringLiteral("Cut")).toBool()))
            continue;
        const QString host = p.value(QStringLiteral("Host")).toString();
        if (onlySketch) {
            const QRectF eb = eraseBox.adjusted(-1.0, -1.0, 1.0, 1.0);
            bool near = false;
            const QJsonArray b = QJsonDocument::fromJson(p.value(QStringLiteral("Box")).toString().toUtf8()).array();
            if (b.size() == 4)
                near = QRectF(b.at(0).toDouble(), b.at(1).toDouble(), b.at(2).toDouble(), b.at(3).toDouble()).intersects(eb);
            if (!near && all.contains(host)) {
                const QJsonArray hb =
                    QJsonDocument::fromJson(all.value(host).props.value(QStringLiteral("Box")).toString().toUtf8()).array();
                if (hb.size() == 4)
                    near = QRectF(hb.at(0).toDouble(), hb.at(1).toDouble(), hb.at(2).toDouble(), hb.at(3).toDouble())
                               .intersects(eb);
            }
            if (!near)
                continue;                               // 이 판과 상관없는 선을 지움 — 다시 그리지 않음
        }
        regen.insert(host);
    }
    // 합친 회전체(하우징) 자리의 사용자 선을 지움: 그 선 위라서 그리지 않았던 판 외형이 드러나야 하므로 외형을 다시 그림
    //   (BoolMenu::drawOutline 의 collectOutlineCover, 2026-12-25)
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd() && onlySketch; ++it) {
        const QMap<QString, QVariant> &p = it.value().props;
        if (it.value().type != QLatin1String("MechExtrude") || !p.value(QStringLiteral("SketchHidden")).toBool() ||
            regen.contains(it.key()))
            continue;
        const QList<ExtrudeInfo> rms = PartPlacement::revolveMembers(scene, it.key());
        for (int i = 0; i < rms.size(); ++i)
            if (ExtrudeFeature::ringsPath(rms.at(i).rings).boundingRect().adjusted(-0.05, -0.05, 0.05, 0.05)
                    .contains(eraseBox.adjusted(-0.01, -0.01, 0.01, 0.01))) {   // 가로·세로선은 폭·높이가 0 이라 조금 넓혀야 contains 가 맞음
                regen.insert(it.key());
                frontRegen.insert(it.key());
                break;
            }
    }
    // 판 스케치 선을 지워 모양을 잃은 판 기록도 지움 (남기면 나중에 같은 자리 다른 선을 잡아 되살아남)
    if (!eraseBox.isNull()) {
        ExtrudeTargets::purgeDeadPlates(ctx, scene, eraseBox, true);
        // 단면 회전체(영역 방식)도 같은 이유로 — 지운 회전체가 저장 모양으로 부품 3D 보기에 계속 나왔음 (2026-12-04)
        ExtrudeTargets::purgeDeadRevolves(ctx, scene, eraseBox);
    }
    // 원본(부품도)을 지운 부품 배치도 지움 — 배치 선이 도면에 남고 3D·하우징 구멍에도 계속 나왔음 (2026-12-08)
    if (PartPlacement::purgeOrphans(ctx, scene) > 0)
        PartPlacement::refreshHousings(ctx, scene, true);   // 지운 배치의 하우징 구멍도 없앰
    ViewEdits::recordErased(ctx, scene, touchedViews);  // 형상·뷰 삭제가 아니라 선만 지운 것 (2026-12-29)
    int n = 0;
    {
        // 기록 정리는 위에서 끝남 — 다시 그리는 동안은 판 모양·구멍 계산을 한 번만 (ERASE 지연 줄이기)
        PartPlacement::CacheScope cache(scene);
        for (QSet<QString>::const_iterator it = regen.constBegin(); it != regen.constEnd(); ++it)
            if (reg->hasSymbol(*it) && (!viewsOf(reg->symbolInfo(*it)).isEmpty() || frontRegen.contains(*it))) {
                regeneratePart(ctx, scene, *it);
                ++n;
            }
    }
    // 구멍을 지웠으면 구멍을 받는 부품들을 다시 그림 — 지운 구멍의 정면 단면 선이 남지 않게
    //   (남아 있으면 구멍이 있는 것처럼 보이다가 나중에 다시 그릴 때 갑자기 사라짐)
    if (hiddenHoleGone || touchedViews.contains(QStringLiteral("hole:")))
        n += syncHoleLinks(ctx, scene);
    return n;
}

int ProjectionView::regenerateAll(IAppContext *ctx, MyGraphicsScene *scene)
{
    if (!ctx || !scene)
        return 0;
    // 정리: 판 돌기·파내기 스케치와 똑같은 공간의 단독 판 기록 = 예전에 투상도 밖으로 잘못 판정돼 따로 생긴 판
    //   (스케치를 돌기·파내기가 함께 써서 선을 지워 없앨 수 없고 3D 에 떠 있는 상자로 남았음, 2026-11-27).
    //   부품 합치기에 쓰인 판은 건드리지 않는다.
    {
        const QMap<QString, SymbolInfo> recs = scene->symbolRegistry()->allSymbols();
        for (QMap<QString, SymbolInfo>::const_iterator it = recs.constBegin(); it != recs.constEnd(); ++it) {
            const QMap<QString, QVariant> &p = it.value().props;
            if (it.value().type != QLatin1String("MechExtrude") ||
                !(p.value(QStringLiteral("PlateBoss")).toBool() || p.value(QStringLiteral("PlateFront")).toBool()))
                continue;
            if (!scene->symbolRegistry()->hasSymbol(it.key()))
                continue;
            const QPainterPath area = ExtrudeFeature::currentArea(scene, it.key());
            if (!area.isEmpty())
                ExtrudeFeature::removeSameStandalone(scene, ctx->undoStack(), area, true,
                                                     QStringList{p.value(QStringLiteral("Host")).toString()});
        }
    }
    // 정리: 지운 단면 평면을 가리키는 모서리 R 기록 (예전 버전에서 단면 평면을 지워도 남았음, 2026-12-06)
    SectionView::purgeOrphanFillets(ctx, scene);
    const QMap<QString, SymbolInfo> all = scene->symbolRegistry()->allSymbols();
    int count = 0;
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it)
        count += regeneratePart(ctx, scene, it.key());
    // 부품 배치 선도 원본의 지금 모양으로 다시 그림 (원본 축을 고치면 배치본이 따라감)
    count += PartPlacement::redrawAll(ctx, scene);
    PartPlacement::refreshHousings(ctx, scene, false);   // 하우징 단면 외형(구멍 자리 끊김·해칭)
    return count;
}


void ProjectionView::ensureFrontView(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(partUuid))
        return;
    const QJsonArray views = viewsOf(scene->symbolRegistry()->symbolInfo(partUuid));
    for (int i = 0; i < views.size(); ++i)
        if (views.at(i).toObject().value(QStringLiteral("kind")).toInt() == Front)
            return;
    addViewRecord(ctx, scene, partUuid, QUuid::createUuid().toString(QUuid::WithoutBraces), Front, 0.0, false);
}

QString ProjectionView::partAt(MyGraphicsScene *scene, const QPointF &pos)
{
    if (!scene)
        return QString();
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const QList<QGraphicsItem *> items = scene->items(QRectF(pos.x() - 1.0, pos.y() - 1.0, 2.0, 2.0));
    for (int i = 0; i < items.size(); ++i) {
        const QString id = items.at(i)->data(MECH_DATA_PART_ID).toString();
        if (!id.isEmpty() && reg->hasSymbol(id))
            return id;
    }
    // 영역 방식 회전체: 고른 공간 안을 클릭
    const QMap<QString, SymbolInfo> &all = reg->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechRevolve") ||
            it.value().props.value(QStringLiteral("Source")).toString() != QLatin1String("area"))
            continue;
        QList<QPainterPath> paths;
        QPointF ref;
        if (!RevolveProfile::partPaths(scene, it.key(), paths, ref))
            continue;
        for (int k = 0; k < paths.size(); ++k)
            if (paths.at(k).contains(pos))
                return it.key();
    }
    // 판(단독 돌출): 공간 안을 클릭
    return PlateView::plateAt(scene, pos);
}

// ─────────────────────────────────────────────────────────────────────────────
// 측면도·구멍 찾기 (그리기 탭 구멍R·구멍P 의 HoleItem)
// ─────────────────────────────────────────────────────────────────────────────
QList<ProjectionView::SideViewInfo> ProjectionView::sideViews(MyGraphicsScene *scene, const QString &partUuid)
{
    QList<SideViewInfo> out;
    if (!scene || !scene->symbolRegistry()->hasSymbol(partUuid))
        return out;
    const SymbolInfo info = scene->symbolRegistry()->symbolInfo(partUuid);
    if (!holeHost(info.type))                           // 단면 회전체·축 (구멍을 받을 수 있는 회전 부품)
        return out;
    const QJsonArray views = viewsOf(info);
    if (views.isEmpty())
        return out;
    QList<RevolveLoop> loops;
    QPointF a0, ref;
    double angleDeg = 0.0;
    QString name;
    if (!MechModel3D::revolveSection(scene, partUuid, loops, a0, angleDeg, name, &ref))
        return out;
    double rMax = 0.0;
    for (int i = 0; i < loops.size(); ++i)
        for (int k = 0; k < loops.at(i).pts.size(); ++k)
            rMax = std::max(rMax, loops.at(i).pts.at(k).y());
    const double ang = qDegreesToRadians(angleDeg);
    const QPointF u(std::cos(ang), std::sin(ang)), n(-std::sin(ang), std::cos(ang));
    for (int i = 0; i < views.size(); ++i) {
        const QJsonObject v = views.at(i).toObject();
        const int kind = v.value(QStringLiteral("kind")).toInt();
        if (kind != Left && kind != Right)
            continue;
        double param = v.value(QStringLiteral("param")).toDouble();
        if (v.contains(QStringLiteral("ax"))) {
            const QPointF anc(v.value(QStringLiteral("ax")).toDouble() + ref.x() - v.value(QStringLiteral("rx")).toDouble(),
                              v.value(QStringLiteral("ay")).toDouble() + ref.y() - v.value(QStringLiteral("ry")).toDouble());
            param = paramFor(kind, a0, angleDeg, anc);
        }
        SideViewInfo sv;
        sv.viewId = v.value(QStringLiteral("id")).toString();
        sv.kind = kind;
        sv.concealed = v.value(QStringLiteral("concealed")).toBool();
        sv.center = anchorFor(kind, a0, angleDeg, param);
        sv.u = u;
        sv.n = n;
        sv.rMax = rMax;
        out << sv;
    }
    return out;
}

QList<HoleFeature> ProjectionView::holesOf(MyGraphicsScene *scene, const QString &partUuid)
{
    QList<HoleFeature> out;
    const QList<SideViewInfo> svs = sideViews(scene, partUuid);
    if (svs.isEmpty())
        return out;
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        const HoleItem *hi = dynamic_cast<const HoleItem *>(items.at(i));
        // 숨긴 투상도 안이라 화면에서만 숨긴 구멍은 계속 부품 구멍으로 셈
        if (!hi || (!hi->isVisible() && !hi->data(MECH_CONCEALED_HOLE).toBool()))
            continue;
        const MyHole &mh = hi->holeData();
        const QPointF p = hi->sceneTransform().map(QPointF(mh.position.x, mh.position.y));
        for (int k = 0; k < svs.size(); ++k) {
            const SideViewInfo &sv = svs.at(k);
            const QPointF d = p - sv.center;
            if (std::hypot(d.x(), d.y()) > sv.rMax + 1e-6)
                continue;
            const double du = d.x() * sv.u.x() + d.y() * sv.u.y();
            const double dn = d.x() * sv.n.x() + d.y() * sv.n.y();
            HoleFeature hf;
            hf.hole = mh;
            hf.groupId = hi->data(HOLE_DATA_GROUP_ID).toString();
            hf.viewId = sv.viewId;
            hf.leftSide = (sv.kind == Left);
            hf.y = dn;
            hf.z = hf.leftSide ? du : -du;
            out << hf;
            break;
        }
    }
    return out;
}

bool ProjectionView::drawFrontHoles(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid,
                                    const QString &viewId, const QList<RevolveLoop> &loops, const QPointF &a0,
                                    double angleDeg)
{
    const QString fallback = partLayer(ctx, scene, partUuid);     // 부품 원본 선의 레이어
    const QList<FrontHole> fhs = frontHoles(scene, partUuid, loops, a0, angleDeg);
    for (int h = 0; h < fhs.size(); ++h) {
        const HoleFeature &hf = fhs.at(h).hf;
        const QPointF top = fhs.at(h).top;
        const QPointF dir = fhs.at(h).dir;
        const double thickness = fhs.at(h).thickness;
        const QList<HoleSectionLine> lines = HoleSectionGenerator::buildLines(hf.hole, top, thickness, dir);
        for (int k = 0; k < lines.size(); ++k) {
            const QString layer = HoleSync::layerForSectionRole(hf.hole, lines.at(k).role, fallback);
            QGraphicsItem *item = ctx->entityFactory()->createLine(lines.at(k).line, AbstractTool::layerPenFor(ctx, layer));
            if (!item)
                continue;
            // 구멍 단면 도구와 같은 태그 → 속성창에서 구멍을 고치면 기존 연동으로 단면도 다시 생성
            item->setData(HOLE_SECTION_GROUP_ID, hf.groupId);
            item->setData(HOLE_SECTION_TOP_X, top.x());
            item->setData(HOLE_SECTION_TOP_Y, top.y());
            item->setData(HOLE_SECTION_DIR_X, dir.x());
            item->setData(HOLE_SECTION_DIR_Y, dir.y());
            item->setData(HOLE_SECTION_MATERIAL_THICKNESS, thickness);
            addItem(ctx, scene, item, layer, viewId);
        }
    }
    return true;
}

namespace {
// 회전 투상용: 두 구멍이 같은 무리(같은 측면도·같은 피치원·같은 구멍 모양)인가
bool sameHoleGroup(const HoleFeature &a, const HoleFeature &b)
{
    const MyHole &p = a.hole;
    const MyHole &q = b.hole;
    return a.leftSide == b.leftSide && std::fabs(a.radiusFromAxis() - b.radiusFromAxis()) < 1e-3 &&
           std::fabs(p.diameter - q.diameter) < 1e-6 && p.throughHole == q.throughHole &&
           std::fabs(p.depth - q.depth) < 1e-6 && p.isThreaded == q.isThreaded && p.threadSpec == q.threadSpec &&
           p.hasCounterbore == q.hasCounterbore && std::fabs(p.cbDiameter - q.cbDiameter) < 1e-6 &&
           std::fabs(p.cbDepth - q.cbDepth) < 1e-6 && p.hasCountersink == q.hasCountersink &&
           std::fabs(p.csDiameter - q.csDiameter) < 1e-6;
}

// 회전 투상 (KS·ISO 관례, 2026-12-17 사용자 결정):
//   절단면(z = 0) 밖에 있는 피치원 구멍은 절단면으로 돌려 단면에 그린다.
//   무리(sameHoleGroup)마다 위쪽(+y)·아래쪽(−y) 절단면에 하나씩 — 그 쪽 절단면에 이미 진짜 구멍이 있으면 더하지 않음.
//   돌린 구멍은 원래 구멍의 groupId 를 그대로 써서 속성창 수정·다시 그리기 연동이 그대로 동작한다.
//   (단면 표시만 바꿈 — 3D·측면도·평면도는 실제 위치 그대로)
QList<HoleFeature> withRotatedHoles(const QList<HoleFeature> &holes)
{
    QList<HoleFeature> out;
    QList<bool> used;
    for (int i = 0; i < holes.size(); ++i)
        used << false;
    for (int i = 0; i < holes.size(); ++i) {
        if (used.at(i))
            continue;
        // 이 구멍과 같은 무리를 모음
        QList<int> group;
        for (int j = i; j < holes.size(); ++j)
            if (!used.at(j) && sameHoleGroup(holes.at(i), holes.at(j))) {
                group << j;
                used[j] = true;
            }
        bool upOnPlane = false, loOnPlane = false;          // 그 쪽 절단면에 진짜 구멍이 있는가
        for (int k = 0; k < group.size(); ++k) {
            const HoleFeature &hf = holes.at(group.at(k));
            out << hf;                                      // 진짜 구멍은 그대로 (frontHoles 가 z = 0 인 것만 그림)
            if (std::fabs(hf.z) <= 1e-3) {
                if (hf.y > 1e-6)
                    upOnPlane = true;
                else if (hf.y < -1e-6)
                    loOnPlane = true;
            }
        }
        const HoleFeature &src = holes.at(group.first());
        const double r = src.radiusFromAxis();
        if (r < 1e-6)
            continue;                                       // 축 위 구멍은 돌려도 같은 자리
        if (!upOnPlane) {
            HoleFeature rot = src;
            rot.y = r;
            rot.z = 0.0;
            out << rot;
        }
        if (!loOnPlane) {
            HoleFeature rot = src;
            rot.y = -r;
            rot.z = 0.0;
            out << rot;
        }
    }
    return out;
}
} // namespace

QList<ProjectionView::FrontHole> ProjectionView::frontHoles(MyGraphicsScene *scene, const QString &partUuid,
                                                            const QList<RevolveLoop> &loops, const QPointF &a0,
                                                            double angleDeg)
{
    QList<FrontHole> out;
    // 절단면 밖의 피치원 구멍은 절단면으로 돌려서 함께 (회전 투상)
    const QList<HoleFeature> holes = withRotatedHoles(holesOf(scene, partUuid));
    if (holes.isEmpty())
        return out;
    const double ang = qDegreesToRadians(angleDeg);
    const QPointF u(std::cos(ang), std::sin(ang)), n(-std::sin(ang), std::cos(ang));
    // 정면 단면이 축 한쪽만 그려져 있으면(반단면) 그쪽 구멍만
    QList<QPainterPath> paths;
    QPointF ref;
    bool hasUp = true, hasLo = true, sym = true;
    if (RevolveProfile::partPaths(scene, partUuid, paths, ref))
        RevolveProfile::sideInfo(paths, a0, a0 + u * 100.0, hasUp, hasLo, sym);
    if (scene->symbolRegistry()->symbolInfo(partUuid).props.value(QStringLiteral("Mirror")).toBool())
        hasUp = hasLo = true;                           // 반대쪽은 미러로 그려짐
    for (int h = 0; h < holes.size(); ++h) {
        const HoleFeature &hf = holes.at(h);
        if (std::fabs(hf.z) > 1e-3)
            continue;                                   // 절단면(z = 0)에 걸린 구멍만 단면으로
        if ((hf.y > 1e-6 && !hasUp) || (hf.y < -1e-6 && !hasLo))
            continue;
        // 재료 전체 범위 — 깊이는 생성기가 구멍 스펙(관통/깊이/탭 깊이)으로 정한다
        //   (막힌 탭은 depth 필드가 0 이어도 나사 깊이로 파므로 xRange 로 거르면 안 됨)
        double x0 = 0.0, x1 = 0.0;
        if (!hf.materialRange(loops, x0, x1))
            continue;
        FrontHole fh;
        fh.hf = hf;
        // 구멍 단면 도구와 같은 생성기: 입구(그린 쪽 끝면) 중심에서 축 방향으로 파고듦
        fh.top = a0 + u * (hf.leftSide ? x0 : x1) + n * hf.y;
        fh.dir = hf.leftSide ? u : -u;
        fh.thickness = x1 - x0;
        out << fh;
    }
    return out;
}

QPainterPath ProjectionView::frontHoleArea(MyGraphicsScene *scene, const QString &partUuid,
                                           const QList<RevolveLoop> &loops, const QPointF &a0, double angleDeg)
{
    QPainterPath area;
    const QList<FrontHole> fhs = frontHoles(scene, partUuid, loops, a0, angleDeg);
    for (int i = 0; i < fhs.size(); ++i) {
        const QPainterPath p = fhs.at(i).hf.frontArea(fhs.at(i).top, fhs.at(i).dir, fhs.at(i).thickness);
        area = area.isEmpty() ? p : area.united(p);
    }
    // 구멍 단면 도구로 직접 그린 구멍도 해칭에서 뺀다
    const double ang = qDegreesToRadians(angleDeg);
    const QPointF u(std::cos(ang), std::sin(ang)), n(-std::sin(ang), std::cos(ang));
    const QList<SectionHole> shs = sectionHolesOf(scene, partUuid, loops, a0, angleDeg);
    for (int i = 0; i < shs.size(); ++i) {
        const SectionHole &sh = shs.at(i);
        HoleFeature tmp;
        tmp.hole = sh.hole;
        const QPointF top = a0 + u * sh.x + n * sh.s;
        const QPointF dir = sh.axial ? u * sh.dirSign : n * sh.dirSign;
        const QPainterPath p = tmp.frontArea(top, dir, sh.thickness);
        area = area.isEmpty() ? p : area.united(p);
    }
    // 이 회전체를 합친 판의 측면도·평면도에 놓은 구멍 (판의 구멍이라 위 목록에 없음, 2026-12-27)
    const QPainterPath mh = PartPlacement::mergedHoleArea(scene, partUuid);
    if (!mh.isEmpty())
        area = area.isEmpty() ? mh : area.united(mh);
    return area;
}

QList<SectionHole> ProjectionView::sectionHolesOf(MyGraphicsScene *scene, const QString &partUuid,
                                                  const QList<RevolveLoop> &loops, const QPointF &a0,
                                                  double angleDeg)
{
    Q_UNUSED(partUuid);
    QList<SectionHole> out;
    if (!scene || loops.isEmpty())
        return out;
    const double ang = qDegreesToRadians(angleDeg);
    const QPointF u(std::cos(ang), std::sin(ang)), n(-std::sin(ang), std::cos(ang));
    // 회전 단면 (x = 축 방향, r = 반지름) — 점이 재료 안에 있는지 판정용
    QPainterPath sec;
    sec.setFillRule(Qt::OddEvenFill);
    for (int i = 0; i < loops.size(); ++i) {
        QPolygonF pg = loops.at(i).pts;
        if (!pg.isEmpty())
            pg << pg.first();
        sec.addPolygon(pg);
    }
    const QRectF secBox = sec.boundingRect();
    // 원본 구멍 스펙 (HOLE_DATA_GROUP_ID → HoleItem)
    QHash<QString, MyHole> specs;
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        const HoleItem *hi = dynamic_cast<const HoleItem *>(items.at(i));
        if (!hi)
            continue;
        const QString gid = hi->data(HOLE_DATA_GROUP_ID).toString();
        if (!gid.isEmpty() && !specs.contains(gid))
            specs.insert(gid, hi->holeData());
    }
    QSet<QString> seen;
    for (int i = 0; i < items.size(); ++i) {
        const QGraphicsItem *gi = items.at(i);
        const QString gid = gi->data(HOLE_SECTION_GROUP_ID).toString();
        if (gid.isEmpty() || !gi->data(MECH_VIEW_ID).toString().isEmpty() || !gi->isVisible())
            continue;                                   // 측면도 연동이 그린 단면은 이미 측면 구멍으로 반영됨
        if (!specs.contains(gid))
            continue;
        const QPointF top(gi->data(HOLE_SECTION_TOP_X).toDouble(), gi->data(HOLE_SECTION_TOP_Y).toDouble());
        QPointF dir(gi->data(HOLE_SECTION_DIR_X).toDouble(), gi->data(HOLE_SECTION_DIR_Y).toDouble());
        const double dl = std::hypot(dir.x(), dir.y());
        if (dl < 1e-9)
            continue;
        dir /= dl;
        // 한 구멍 단면 = 같은 원본·같은 입구·같은 방향의 선 여러 개 → 한 번만
        const QString key = QStringLiteral("%1|%2|%3|%4|%5").arg(gid).arg(top.x(), 0, 'f', 4).arg(top.y(), 0, 'f', 4)
                                .arg(dir.x(), 0, 'f', 4).arg(dir.y(), 0, 'f', 4);
        if (seen.contains(key))
            continue;
        seen.insert(key);
        SectionHole sh;
        sh.hole = specs.value(gid);
        sh.groupId = gid;
        sh.thickness = gi->data(HOLE_SECTION_MATERIAL_THICKNESS).toDouble();
        const QPointF d = top - a0;
        sh.x = d.x() * u.x() + d.y() * u.y();
        sh.s = d.x() * n.x() + d.y() * n.y();
        const double du = dir.x() * u.x() + dir.y() * u.y();
        const double dn = dir.x() * n.x() + dir.y() * n.y();
        if (std::fabs(du) > 0.999) {
            sh.axial = true;
            sh.dirSign = du > 0.0 ? 1.0 : -1.0;
        } else if (std::fabs(dn) > 0.999 && std::fabs(sh.s) > 1e-6 && (dn > 0.0) != (sh.s > 0.0)) {
            sh.axial = false;                           // 바깥에서 축 쪽으로
            sh.dirSign = dn > 0.0 ? 1.0 : -1.0;
        } else {
            continue;                                   // 비스듬한 구멍은 아직 지원하지 않음
        }
        // 이 부품의 구멍인가: 입구에서 조금 들어간 점이 단면 재료 안 (축 반대쪽 반단면도 |s| 로)
        const double probe = std::max(0.05, std::min(0.5, sh.thickness * 0.25));
        const double px = sh.x + (sh.axial ? sh.dirSign * probe : 0.0);
        const double ps = sh.s + (sh.axial ? 0.0 : sh.dirSign * probe);
        // 축 위(중심 구멍)는 단면의 축 변 위라 contains 가 흔들림 → 축에서 아주 조금 띄운 점으로 판정
        const QPointF q(px, std::max(std::fabs(ps), 0.01));
        if (!secBox.adjusted(-1e-6, -1e-6, 1e-6, 1e-6).contains(q) || !sec.contains(q))
            continue;
        out << sh;
    }
    return out;
}

namespace {
// 두 경로가 (작은 오차를 빼고) 같은 모양인가
bool samePath(const QPainterPath &a, const QPainterPath &b)
{
    const double tiny = 1e-3;
    const QRectF d1 = a.subtracted(b).boundingRect();
    const QRectF d2 = b.subtracted(a).boundingRect();
    return (d1.width() < tiny || d1.height() < tiny) && (d2.width() < tiny || d2.height() < tiny);
}
} // namespace

void ProjectionView::updatePartHatch(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid,
                                     const QPainterPath &holeArea)
{
    if (!ctx || !scene || !ctx->entityFactory() || !scene->symbolRegistry()->hasSymbol(partUuid))
        return;
    const SymbolInfo info = scene->symbolRegistry()->symbolInfo(partUuid);
    if (info.type != QLatin1String("MechRevolve") ||
        info.props.value(QStringLiteral("Source")).toString() == QLatin1String("area"))
        return;                                         // 해치 방식만 (영역 방식은 해칭이 없음)
    QList<HatchItem *> hatches;
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        HatchItem *h = dynamic_cast<HatchItem *>(items.at(i));
        if (h && h->data(MECH_DATA_PART_ID).toString() == partUuid)
            hatches << h;
    }
    // V벨트 풀리: 피치선이 홈을 막아 홈까지 해칭되지 않게 경계에서 뺀다 (3D 단면과 같은 규칙)
    QList<QLineF> pitchLines;
    QList<QPainterPath> tagged;
    QPointF ref;
    if (RevolveProfile::taggedHatches(scene, partUuid, tagged, ref))
        pitchLines = RevolveProfile::pulleyPitchLines(scene, partUuid, ref);
    for (int i = 0; i < hatches.size(); ++i) {
        HatchItem *old = hatches.at(i);
        const QPainterPath curPath = old->sceneTransform().map(old->geometryPath());
        // 단면 = 해칭이 덮는 선 영역 (이미 구멍을 뺀 해칭이어도 선 영역은 꽉 찬 모양)
        QPainterPath newPath = RevolveProfile::hatchLineRegion(scene, curPath, pitchLines);
        if (!holeArea.isEmpty())
            newPath = newPath.subtracted(holeArea);
        newPath.setFillRule(Qt::OddEvenFill);
        if (newPath.isEmpty() || samePath(newPath, curPath))
            continue;
        // 같은 무늬·축척·각도·레이어로 새 해칭, 부품 태그 유지 → 옛 해칭 삭제 (실행 취소 한 단계 안)
        const QMap<QString, QVariant> hp = old->getProperties();
        const QString layer = old->layerName();
        QGraphicsItem *hi = ctx->entityFactory()->createHatch(newPath, hp.value(QStringLiteral("Pattern")).toString(),
                                                              hp.value(QStringLiteral("Scale"), 1.0).toDouble(),
                                                              hp.value(QStringLiteral("Angle"), 0.0).toDouble(),
                                                              AbstractTool::layerPenFor(ctx, layer));
        if (!hi)
            continue;
        if (CadItem *cad = dynamic_cast<CadItem *>(hi))
            cad->setLayerName(layer);
        hi->setData(MECH_DATA_PART_ID, partUuid);
        hi->setParentItem(scene->getLayerRoot(layer));
        if (hi->scene() == scene)
            scene->removeItem(hi);
        if (ctx->undoStack()) {
            ctx->undoStack()->push(new AddEntityCommand(scene, hi));
            ctx->undoStack()->push(new RemoveEntityCommand(scene, old));
        } else {
            scene->addItem(hi);
            scene->removeItem(old);
        }
    }
}

int ProjectionView::syncHoleLinks(IAppContext *ctx, MyGraphicsScene *scene, const QRectF &area)
{
    if (!ctx || !scene)
        return 0;
    // 투상도 범위: 뷰 태그별 선들의 범위 (한 번 훑기)
    QHash<QString, QRectF> viewBox;
    {
        const QList<QGraphicsItem *> items = scene->items();
        for (int i = 0; i < items.size(); ++i) {
            const QString v = items.at(i)->data(MECH_VIEW_ID).toString();
            if (v.isEmpty() || !dynamic_cast<CadItem *>(items.at(i)))
                continue;
            const QRectF b = items.at(i)->sceneBoundingRect();
            viewBox[v] = viewBox.contains(v) ? viewBox.value(v).united(b) : b;
        }
    }
    const QRectF a = area.adjusted(-1.0, -1.0, 1.0, 1.0);
    int n = 0;
    PartPlacement::CacheScope cache(scene);             // 다시 그리는 동안 판 모양·구멍 계산을 한 번만
    const QMap<QString, SymbolInfo> all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const bool plate = it.value().type == QLatin1String("MechExtrude") &&
                           it.value().props.value(QStringLiteral("Standalone")).toBool();
        if (!holeHost(it.value().type) && !plate)
            continue;
        const QJsonArray views = viewsOf(it.value());
        if (views.isEmpty()) {
            // 투상도 없는 회전 부품: 정면 단면이 구멍 자리와 겹치고 구멍 단면이 있을 때만 (해칭에서 구멍 자리 빼기)
            if (plate)
                continue;
            QList<RevolveLoop> loops;
            QPointF a0;
            double angleDeg = 0.0;
            QString name;
            if (!MechModel3D::revolveSection(scene, it.key(), loops, a0, angleDeg, name))
                continue;
            if (sectionHolesOf(scene, it.key(), loops, a0, angleDeg).isEmpty())
                continue;
            n += regeneratePart(ctx, scene, it.key());
            continue;
        }
        // 이 부품의 투상도 범위 또는 (판) 판 공간이 구멍 자리와 겹치나
        bool near = false;
        for (int v = 0; v < views.size() && !near; ++v) {
            const QString id = views.at(v).toObject().value(QStringLiteral("id")).toString();
            near = viewBox.contains(id) && viewBox.value(id).adjusted(-1.0, -1.0, 1.0, 1.0).intersects(a);
        }
        // 단면도 만들기로 만든 단면 (Sections, 선 태그 "sect:<부품>:<id>") 안에 놓은 구멍도 이 부품의 구멍
        //   (2026-12-05, 사용자 보고: 단면 평면에 구멍을 놓아도 정면·측면도·3D 에 안 생겼음 — 다시 그리기가 안 돌았음)
        if (!near && plate) {
            const QJsonArray secs =
                QJsonDocument::fromJson(it.value().props.value(QStringLiteral("Sections")).toString().toUtf8()).array();
            for (int s = 0; s < secs.size() && !near; ++s) {
                const QString id = QStringLiteral("sect:%1:%2").arg(it.key(), secs.at(s).toObject().value(QStringLiteral("id")).toString());
                near = viewBox.contains(id) && viewBox.value(id).adjusted(-1.0, -1.0, 1.0, 1.0).intersects(a);
            }
        }
        if (!near && plate) {
            const QJsonArray b = QJsonDocument::fromJson(it.value().props.value(QStringLiteral("Box")).toString().toUtf8()).array();
            if (b.size() == 4)
                near = QRectF(b.at(0).toDouble(), b.at(1).toDouble(), b.at(2).toDouble(), b.at(3).toDouble()).intersects(a);
        }
        if (!near)
            continue;
        n += regeneratePart(ctx, scene, it.key());
    }
    return n;
}

int ProjectionView::syncHoleLinks(IAppContext *ctx, MyGraphicsScene *scene)
{
    if (!ctx || !scene)
        return 0;
    int n = 0;
    PartPlacement::CacheScope cache(scene);             // 다시 그리는 동안 판 모양·구멍 계산을 한 번만
    const QMap<QString, SymbolInfo> all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const bool plate = it.value().type == QLatin1String("MechExtrude") &&
                           it.value().props.value(QStringLiteral("Standalone")).toBool();
        if (!holeHost(it.value().type) && !plate)
            continue;
        // 투상도가 있거나, 정면에 구멍 단면 도구로 그린 구멍이 있는 회전 부품 (해칭에서 구멍 자리를 빼야 함)
        //   판(단독 돌출)은 투상도가 있을 때만 (구멍은 3D 가 매번 다시 찾음)
        bool need = !viewsOf(it.value()).isEmpty();
        if (!need && !plate) {
            QList<RevolveLoop> loops;
            QPointF a0;
            double angleDeg = 0.0;
            QString name;
            if (MechModel3D::revolveSection(scene, it.key(), loops, a0, angleDeg, name))
                need = !sectionHolesOf(scene, it.key(), loops, a0, angleDeg).isEmpty();
        }
        if (need)
            n += regeneratePart(ctx, scene, it.key());
    }
    return n;
}

// ─────────────────────────────────────────────────────────────────────────────
// 측면도 돌출 → 다른 투상도 (호스트 뷰와 같은 뷰 UUID 로 태그)
//   평면·정면: 돌출 프리즘 외형(x0~x1 × 단면 s 범위·각진 꼭짓점 높이). 호스트 외형(|s| ≤ R(x)) 안쪽은 가려짐
//   반대쪽 측면도: 단면 고리를 좌우 뒤집어 그림 (호스트 원 안쪽 부분은 뺌)
// ─────────────────────────────────────────────────────────────────────────────
namespace {
bool sharpYZ(const QPolygonF &p, int k)
{
    const QPointF prev = p.at((k + p.size() - 1) % p.size()), cur = p.at(k), next = p.at((k + 1) % p.size());
    const QPointF d1 = cur - prev, d2 = next - cur;
    const double l1 = std::hypot(d1.x(), d1.y()), l2 = std::hypot(d2.x(), d2.y());
    if (l1 < 1e-9 || l2 < 1e-9)
        return false;
    return (d1.x() * d2.x() + d1.y() * d2.y()) / (l1 * l2) < std::cos(qDegreesToRadians(15.0));
}

double hostR(const QList<RevolveLoop> &loops, double x)
{
    return std::max(outerR(loops, x - 1e-4), outerR(loops, x + 1e-4));
}

// ── 회전체 보조 투상도 도우미 (부품 로컬 (y, z) 평면) ──
inline double dot2(const QPointF &a, const QPointF &b) { return a.x() * b.x() + a.y() * b.y(); }
inline double cross2(const QPointF &a, const QPointF &b) { return a.x() * b.y() - a.y() * b.x(); }

// 직선 o + τ·d 가 고리들(짝홀 규칙) 안에 있는 τ 구간들 [a, b]
QList<QPair<double, double>> rayIntervals(const QList<QPolygonF> &rings, const QPointF &o, const QPointF &d)
{
    QList<double> ts;
    for (int r = 0; r < rings.size(); ++r) {
        const QPolygonF &p = rings.at(r);
        for (int k = 0; k < p.size(); ++k) {
            const QPointF a = p.at(k), b = p.at((k + 1) % p.size());
            const QPointF ab = b - a;
            const double den = cross2(d, ab);
            if (std::fabs(den) < 1e-12)
                continue;                               // 나란한 변
            const QPointF ao = a - o;
            const double t = cross2(ao, ab) / den;
            const double lam = cross2(ao, d) / den;
            if (lam >= 0.0 && lam < 1.0)
                ts << t;
        }
    }
    std::sort(ts.begin(), ts.end());
    QList<QPair<double, double>> out;
    for (int i = 0; i + 1 < ts.size(); i += 2)
        if (ts.at(i + 1) - ts.at(i) > 1e-9)
            out << qMakePair(ts.at(i), ts.at(i + 1));
    return out;
}

// 점 q 에서 보는 쪽(+d)으로 나아가는 시선이 고리 재료를 지나는가 (q 바로 앞은 제외)
bool rayBlocked(const QList<QPolygonF> &rings, const QPointF &q, const QPointF &d)
{
    const QList<QPair<double, double>> iv = rayIntervals(rings, q, d);
    for (int i = 0; i < iv.size(); ++i)
        if (iv.at(i).second > std::max(iv.at(i).first, 1e-6) + 1e-6)
            return true;
    return false;
}

// 보는 방향 φ → dn(보는 쪽), e(뷰 위쪽) — 로컬 (y, z)
void revFaceAxes(int kind, QPointF &dn, QPointF &e)
{
    const double ph = qDegreesToRadians(ProjectionView::revFaceAngle(kind));
    dn = QPointF(std::cos(ph), std::sin(ph));
    e = QPointF(std::sin(ph), -std::cos(ph));
}

// 붙은 돌출(파내기 제외) 해석 목록
QList<ExtrudeInfo> solidExtrudes(MyGraphicsScene *scene, const QString &hostUuid, QStringList *ids = nullptr)
{
    QList<ExtrudeInfo> out;
    const QList<QString> all = ExtrudeFeature::attachedTo(scene, hostUuid);
    for (int i = 0; i < all.size(); ++i) {
        ExtrudeInfo ei;
        if (!ExtrudeFeature::resolve(scene, all.at(i), ei) || ei.cut || ei.plateBoss || ei.plateFront || ei.standalone)
            continue;
        out << ei;
        if (ids)
            *ids << all.at(i);
    }
    return out;
}

// 로컬 점 (x, q) 가 보는 쪽(dn)에서 가려지는가: 회전체 바깥 외형(반지름 R(x)) 또는 다른 돌출
bool auxPointHidden(const QList<RevolveLoop> &loops, const QList<ExtrudeInfo> &exts, const QString &selfUuid,
                    double x, const QPointF &q, const QPointF &dn, const QPointF &e)
{
    const double R = hostR(loops, x);
    const double sv = dot2(q, e), tq = dot2(q, dn);
    if (std::fabs(sv) < R - 1e-6 && tq < std::sqrt(std::max(0.0, R * R - sv * sv)) - 1e-6)
        return true;                                    // 회전체 앞면이 더 앞
    for (int i = 0; i < exts.size(); ++i) {
        const ExtrudeInfo &o = exts.at(i);
        if (o.uuid == selfUuid || x <= o.x0 + 1e-6 || x >= o.x1 - 1e-6)
            continue;
        if (rayBlocked(o.rings, q, dn))
            return true;
    }
    return false;
}

// 회전체 보조 투상도의 돌출 외형 (vis/hid) — 각진 꼭짓점의 축 방향 선 + 양 끝면 세로선
void auxExtrudeLines(MyGraphicsScene *scene, const QString &hostUuid, const QString &selfUuid, const ExtrudeInfo &ei,
                     int kind, double param, const QList<RevolveLoop> &loops, const QPointF &a0, double angleDeg,
                     QList<QLineF> &vis, QList<QLineF> &hid)
{
    Q_UNUSED(selfUuid);
    QPointF dn, e;
    revFaceAxes(kind, dn, e);
    const double ang = qDegreesToRadians(angleDeg);
    const QPointF u(std::cos(ang), std::sin(ang)), n(-std::sin(ang), std::cos(ang));
    const QPointF base = a0 + n * param;
    const QList<ExtrudeInfo> exts = solidExtrudes(scene, hostUuid);
    QList<double> xBreaks;                              // 가림이 바뀌는 x (회전체 꼭짓점·다른 돌출 끝)
    for (int i = 0; i < loops.size(); ++i)
        for (int k = 0; k < loops.at(i).pts.size(); ++k)
            xBreaks << loops.at(i).pts.at(k).x();
    for (int i = 0; i < exts.size(); ++i)
        xBreaks << exts.at(i).x0 << exts.at(i).x1;
    std::sort(xBreaks.begin(), xBreaks.end());

    if (ei.cut) {
        // 파내기(홈): 재료(회전체) 속이면 숨은선 — 평면도와 같은 규칙
        for (int r = 0; r < ei.rings.size(); ++r)
            for (int k = 0; k < ei.rings.at(r).size(); ++k) {
                const QPointF v = ei.rings.at(r).at(k);
                const double sv = dot2(v, e);
                if (std::fabs(sv) < hostR(loops, (ei.x0 + ei.x1) * 0.5))
                    hid << QLineF(base + u * ei.x0 + n * sv, base + u * ei.x1 + n * sv);
            }
        return;
    }

    // ① 꼭짓점 선: 같은 높이(s)면 가장 앞(t 큰) 꼭짓점 하나
    double smin = 1e300, smax = -1e300;
    for (int r = 0; r < ei.rings.size(); ++r)
        for (int k = 0; k < ei.rings.at(r).size(); ++k) {
            const double sv = dot2(ei.rings.at(r).at(k), e);
            smin = std::min(smin, sv);
            smax = std::max(smax, sv);
        }
    QList<QPointF> cand;                                // (s, t)
    for (int r = 0; r < ei.rings.size(); ++r) {
        const QPolygonF &p = ei.rings.at(r);
        for (int k = 0; k < p.size(); ++k) {
            const double sv = dot2(p.at(k), e), tv = dot2(p.at(k), dn);
            if (!sharpYZ(p, k) && std::fabs(sv - smin) > 1e-6 && std::fabs(sv - smax) > 1e-6)
                continue;
            bool merged = false;
            for (int c = 0; c < cand.size() && !merged; ++c)
                if (std::fabs(cand.at(c).x() - sv) < 1e-4) {
                    if (tv > cand.at(c).y())
                        cand[c].setY(tv);
                    merged = true;
                }
            if (!merged)
                cand << QPointF(sv, tv);
        }
    }
    for (int c = 0; c < cand.size(); ++c) {
        const double sv = cand.at(c).x(), tv = cand.at(c).y();
        const QPointF q = e * sv + dn * tv;
        const bool self = rayBlocked(ei.rings, q, dn);  // 돌출 자기 몸에 가려짐
        QList<double> cuts;
        cuts << ei.x0;
        for (int t = 0; t < xBreaks.size(); ++t)
            if (xBreaks.at(t) > ei.x0 + 1e-6 && xBreaks.at(t) < ei.x1 - 1e-6)
                cuts << xBreaks.at(t);
        cuts << ei.x1;
        for (int t = 0; t + 1 < cuts.size(); ++t) {
            const double xa = cuts.at(t), xb = cuts.at(t + 1);
            if (xb - xa < 1e-6)
                continue;
            const bool hidden = self || auxPointHidden(loops, exts, ei.uuid, (xa + xb) * 0.5, q, dn, e);
            (hidden ? hid : vis) << QLineF(base + u * xa + n * sv, base + u * xb + n * sv);
        }
    }
    // ② 양 끝면 세로선 (x0, x1): s 구간을 회전체 외형 ±R·꼭짓점 높이로 잘라 조각별 판정
    const double xs[2] = {ei.x0, ei.x1};
    for (int j = 0; j < 2; ++j) {
        const double R = hostR(loops, xs[j]);
        QList<double> cs;
        cs << smin;
        for (int c = 0; c < cand.size(); ++c)
            cs << cand.at(c).x();
        if (-R > smin && -R < smax)
            cs << -R;
        if (R > smin && R < smax)
            cs << R;
        cs << smax;
        std::sort(cs.begin(), cs.end());
        for (int t = 0; t + 1 < cs.size(); ++t) {
            const double sa = cs.at(t), sb = cs.at(t + 1);
            if (sb - sa < 1e-6)
                continue;
            const double sm = (sa + sb) * 0.5;
            // 그 높이의 돌출 앞면 깊이 (가장 앞 구간 끝)
            const QList<QPair<double, double>> iv = rayIntervals(ei.rings, e * sm, dn);
            if (iv.isEmpty())
                continue;                               // 오목한 곳: 재료 없음
            double tf = -1e300;
            for (int i = 0; i < iv.size(); ++i)
                tf = std::max(tf, iv.at(i).second);
            // 끝면 위 점은 그 x 바로 안쪽에서 판정 (끝면과 같은 x 의 회전체 턱은 경계)
            const double xin = (j == 0) ? xs[j] + 1e-4 : xs[j] - 1e-4;
            const bool hidden = auxPointHidden(loops, exts, ei.uuid, xin, e * sm + dn * tf, dn, e);
            (hidden ? hid : vis) << QLineF(base + u * xs[j] + n * sa, base + u * xs[j] + n * sb);
        }
    }
}
} // namespace

void ProjectionView::drawExtrudes(IAppContext *ctx, MyGraphicsScene *scene, const QString &hostUuid,
                                  const QString &viewId, int kind, double param, bool showHidden,
                                  const QList<RevolveLoop> &loops, const QPointF &a0, double angleDeg)
{
    const QList<QString> ids = ExtrudeFeature::attachedTo(scene, hostUuid);
    if (ids.isEmpty())
        return;
    const double ang = qDegreesToRadians(angleDeg);
    const QPointF u(std::cos(ang), std::sin(ang)), n(-std::sin(ang), std::cos(ang));
    const QString visLayer = partLayer(ctx, scene, hostUuid);     // 호스트 부품 원본 선의 레이어
    const QString hidLayer = showHidden ? hiddenLayer(ctx) : visLayer;
    const QPen visPen = AbstractTool::layerPenFor(ctx, visLayer);
    const QPen hidPen = AbstractTool::layerPenFor(ctx, hidLayer);
    QList<double> hostBreaks;
    for (int i = 0; i < loops.size(); ++i)
        for (int k = 0; k < loops.at(i).pts.size(); ++k)
            hostBreaks << loops.at(i).pts.at(k).x();
    std::sort(hostBreaks.begin(), hostBreaks.end());

    for (int e = 0; e < ids.size(); ++e) {
        ExtrudeInfo ei;
        if (!ExtrudeFeature::resolve(scene, ids.at(e), ei) || ei.keepInside)
            continue;                                   // 윤곽 안쪽만 남기기는 회전체 외형 자체를 바꿈 (OutlineKeep)
        QList<QLineF> vis, hid;

        if (isRevFaceKind(kind)) {
            auxExtrudeLines(scene, hostUuid, ids.at(e), ei, kind, param, loops, a0, angleDeg, vis, hid);
        } else if (kind == Left || kind == Right) {
            if (ei.viewKind == kind)
                continue;                                   // 사용자가 그린 측면도
            const QPointF c = anchorFor(kind, a0, angleDeg, param);
            double rCover = 0.0;                            // 이 범위에서 호스트 가장 큰 반지름
            for (double x = ei.x0; x <= ei.x1 + 1e-9; x += std::max(0.1, (ei.x1 - ei.x0) / 20.0))
                rCover = std::max(rCover, hostR(loops, x));
            const bool left = (kind == Left);
            for (int r = 0; r < ei.rings.size(); ++r) {
                const QPolygonF &p = ei.rings.at(r);
                for (int k = 0; k < p.size(); ++k) {
                    const QPointF a = p.at(k), b = p.at((k + 1) % p.size());
                    const QPointF m = (a + b) * 0.5;
                    const bool insideHost = std::hypot(m.x(), m.y()) <= rCover + 1e-3;
                    if (ei.cut) {                           // 파내기(홈): 재료 속이면 숨은선, 밖이면 없음
                        if (insideHost)
                            hid << QLineF(c + u * (left ? a.y() : -a.y()) + n * a.x(), c + u * (left ? b.y() : -b.y()) + n * b.x());
                        continue;
                    }
                    if (insideHost)
                        continue;                           // 호스트 원과 겹치는 부분(투상 원이 이미 있음)
                    vis << QLineF(c + u * (left ? a.y() : -a.y()) + n * a.x(), c + u * (left ? b.y() : -b.y()) + n * b.x());
                }
            }
        } else {
            // 정면: s = y, 평면: s = −z (평면도 위쪽 = 뒤)
            const QPointF base = a0 + n * param;
            double smin = 1e300, smax = -1e300;
            QList<double> svals;
            for (int r = 0; r < ei.rings.size(); ++r) {
                const QPolygonF &p = ei.rings.at(r);
                for (int k = 0; k < p.size(); ++k) {
                    const double sv = (kind == Front) ? p.at(k).x() : -p.at(k).y();
                    smin = std::min(smin, sv);
                    smax = std::max(smax, sv);
                    if (sharpYZ(p, k))
                        svals << sv;
                }
            }
            svals << smin << smax;
            std::sort(svals.begin(), svals.end());
            QList<double> uniq;
            for (int i = 0; i < svals.size(); ++i)
                if (uniq.isEmpty() || std::fabs(svals.at(i) - uniq.last()) > 1e-4)
                    uniq << svals.at(i);
            // 가로선(x0~x1, 높이 s): 호스트 꼭짓점 x 로 잘라 조각별로 가려짐 판정
            for (int i = 0; i < uniq.size(); ++i) {
                const double sv = uniq.at(i);
                QList<double> cuts;
                cuts << ei.x0;
                for (int t = 0; t < hostBreaks.size(); ++t)
                    if (hostBreaks.at(t) > ei.x0 + 1e-6 && hostBreaks.at(t) < ei.x1 - 1e-6)
                        cuts << hostBreaks.at(t);
                cuts << ei.x1;
                for (int t = 0; t + 1 < cuts.size(); ++t) {
                    const double xa = cuts.at(t), xb = cuts.at(t + 1);
                    const double R = outerR(loops, (xa + xb) * 0.5);
                    if (std::fabs(std::fabs(sv) - R) < 1e-4)
                        continue;                       // 호스트 외형선과 겹침 (호스트가 이미 그림)
                    const bool covered = std::fabs(sv) < R;
                    if (ei.cut && !covered)
                        continue;                       // 파내기: 재료 밖은 없음
                    (covered ? hid : vis) << QLineF(base + u * xa + n * sv, base + u * xb + n * sv);
                }
            }
            // 세로선(x0, x1): |s| < R(x) 인 부분은 가려짐
            const double xs[2] = {ei.x0, ei.x1};
            for (int j = 0; j < 2; ++j) {
                const double R = hostR(loops, xs[j]);
                bool onHostFace = false;                // 호스트 끝면·턱면과 같은 x → 가려진 부분은 호스트 선과 겹침
                for (int t = 0; t < hostBreaks.size() && !onHostFace; ++t)
                    onHostFace = std::fabs(hostBreaks.at(t) - xs[j]) < 1e-6;
                QList<double> cs;
                cs << smin;
                if (-R > smin && -R < smax)
                    cs << -R;
                if (R > smin && R < smax)
                    cs << R;
                cs << smax;
                for (int t = 0; t + 1 < cs.size(); ++t) {
                    const double sm = (cs.at(t) + cs.at(t + 1)) * 0.5;
                    const bool covered = std::fabs(sm) < R - 1e-6;
                    if (covered && onHostFace)
                        continue;
                    if (ei.cut && !covered)
                        continue;
                    (covered ? hid : vis) << QLineF(base + u * xs[j] + n * cs.at(t), base + u * xs[j] + n * cs.at(t + 1));
                }
            }
        }
        mergeCollinear(vis);
        mergeCollinear(hid);
        EntityFactory *ef = ctx->entityFactory();
        for (int i = 0; i < vis.size(); ++i) {
            QGraphicsItem *it = ef->createLine(vis.at(i), visPen);
            if (it)
                it->setData(MECH_EXTRUDE_ID, ids.at(e));
            addItem(ctx, scene, it, visLayer, viewId);
        }
        if (showHidden)
            for (int i = 0; i < hid.size(); ++i) {
                QGraphicsItem *it = ef->createLine(hid.at(i), hidPen);
                if (it)
                    it->setData(MECH_EXTRUDE_ID, ids.at(e));
                addItem(ctx, scene, it, hidLayer, viewId);
            }
    }
}

void ProjectionView::setMirror(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid, bool mirror)
{
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    if (!reg->hasSymbol(partUuid))
        return;
    const SymbolInfo oldInfo = reg->symbolInfo(partUuid);
    SymbolInfo info = oldInfo;
    info.props[QStringLiteral("Mirror")] = mirror;
    if (ctx && ctx->undoStack())
        ctx->undoStack()->push(new UpdateRegistryCommand(reg, partUuid, oldInfo, info));
    else
        reg->registerSymbol(partUuid, info);
    if (mirror)
        ensureFrontView(ctx, scene, partUuid);
    regeneratePart(ctx, scene, partUuid);
}

// 윤곽 안쪽만 남기기로 정면 단면이 깎이면(돌출부가 45° 자리 등) 원래 단면 선·해칭은 숨기고 깎인 단면을 대신 그림
void ProjectionView::drawKeptSection(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid,
                                     const QString &viewId, const QPainterPath &holeArea)
{
    ProjDrawing d;
    QPainterPath area;
    if (!OutlineKeep::frontSection(scene, partUuid, d, area))
        return;
    const QString layer = partLayer(ctx, scene, partUuid);
    const QPen pen = AbstractTool::layerPenFor(ctx, layer);
    EntityFactory *ef = ctx->entityFactory();
    mergeCollinear(d.visible);
    for (int i = 0; i < d.visible.size(); ++i)
        addItem(ctx, scene, ef->createLine(d.visible.at(i), pen), layer, viewId);
    for (int i = 0; i < d.visibleEllipses.size(); ++i) {
        const ProjEllipse &e = d.visibleEllipses.at(i);
        const double r = std::hypot(e.major.x(), e.major.y());
        addItem(ctx, scene,
                e.full ? ef->createCircle(e.c, r, pen)
                       : ef->createArc(e.c, r, qRadiansToDegrees(std::atan2(e.major.y(), e.major.x())),
                                       qRadiansToDegrees(e.t1), pen),
                layer, viewId, e.extrudeId);
    }
    if (!holeArea.isEmpty()) {
        area = area.subtracted(holeArea);
        area.setFillRule(Qt::OddEvenFill);
    }
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        const HatchItem *h = dynamic_cast<const HatchItem *>(items.at(i));
        if (!h || h->data(MECH_DATA_PART_ID).toString() != partUuid)
            continue;
        const QMap<QString, QVariant> hp = h->getProperties();
        const QString hl = h->layerName();
        addItem(ctx, scene,
                ef->createHatch(area, hp.value(QStringLiteral("Pattern")).toString(),
                                hp.value(QStringLiteral("Scale"), 1.0).toDouble(),
                                hp.value(QStringLiteral("Angle"), 0.0).toDouble(), AbstractTool::layerPenFor(ctx, hl)),
                hl, viewId);
        break;
    }
}

void ProjectionView::drawFrontMirror(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid,
                                     const QString &viewId, const QPointF &a0, double angleDeg,
                                     const QPainterPath &holeArea)
{
    const SymbolInfo info = scene->symbolRegistry()->symbolInfo(partUuid);
    if (info.type != QLatin1String("MechRevolve") || !info.props.value(QStringLiteral("Mirror")).toBool())
        return;
    QList<QPainterPath> paths;
    QPointF ref;
    if (!RevolveProfile::partPaths(scene, partUuid, paths, ref))
        return;
    const double ang = qDegreesToRadians(angleDeg);
    const QPointF u(std::cos(ang), std::sin(ang)), n(-std::sin(ang), std::cos(ang));
    bool hasUp = false, hasLo = false, sym = true;
    RevolveProfile::sideInfo(paths, a0, a0 + u * 100.0, hasUp, hasLo, sym);
    if (hasUp == hasLo)
        return;                                         // 이미 양쪽이 그려져 있음 (또는 없음)
    const int side = hasUp ? RevolveProfile::SideUpper : RevolveProfile::SideLower;
    const double toward = hasUp ? -1.0 : 1.0;           // 그릴 쪽 (위가 원본이면 아래로)
    // 윤곽 안쪽만 남기기로 깎이는 자리는 뺌
    const QList<RevolveLoop> loops =
        OutlineKeep::clipLoops(scene, partUuid, RevolveProfile::sectionLoops(paths, a0, a0 + u * 100.0, side), toward);

    const QString visLayer = partLayer(ctx, scene, partUuid);     // 부품 원본 선의 레이어
    const QPen visPen = AbstractTool::layerPenFor(ctx, visLayer);
    EntityFactory *ef = ctx->entityFactory();

    // 외형선 (축 위의 변은 대칭 이음매라 생략)
    QList<QLineF> lines;
    QPainterPath hatchPath;
    hatchPath.setFillRule(Qt::OddEvenFill);
    for (int i = 0; i < loops.size(); ++i) {
        const QPolygonF &p = loops.at(i).pts;
        QPolygonF dp;
        for (int k = 0; k < p.size(); ++k)
            dp << a0 + u * p.at(k).x() + n * (toward * p.at(k).y());
        dp << dp.first();
        hatchPath.addPolygon(dp);
        for (int k = 0; k < p.size(); ++k) {
            const QPointF a = p.at(k), b = p.at((k + 1) % p.size());
            if (a.y() < 1e-6 && b.y() < 1e-6)
                continue;
            lines << QLineF(dp.at(k), dp.at(k + 1));
        }
    }
    mergeCollinear(lines);
    for (int i = 0; i < lines.size(); ++i)
        addItem(ctx, scene, ef->createLine(lines.at(i), visPen), visLayer, viewId);

    // 축 위·아래 거울상의 마주보는 꼭짓점 잇기 — 속 구멍 입구·턱·끝의 원 모서리 (2026-12-07, 사용자 요청:
    //   "단면 같은 경우 거울상의 마주보는 꼭지점 끼리 연결 (회전 단면 포함)"). 재료 = 원본 반쪽 + 그린 반쪽
    {
        QPainterPath full;
        full.setFillRule(Qt::OddEvenFill);
        for (int i = 0; i < loops.size(); ++i) {
            const QPolygonF &p = loops.at(i).pts;
            for (int sgn = -1; sgn <= 1; sgn += 2) {
                QPolygonF dp;
                for (int k = 0; k < p.size(); ++k)
                    dp << a0 + u * p.at(k).x() + n * (sgn * p.at(k).y());
                dp << dp.first();
                full.addPolygon(dp);
            }
        }
        const QList<QLineF> links = SectionMirrorLinks::links(full, a0, u);
        for (int i = 0; i < links.size(); ++i)
            addItem(ctx, scene, ef->createLine(links.at(i), visPen), visLayer, viewId);
    }

    // 해칭 방식이면 원래 해칭과 같은 무늬로 (반대쪽 구멍 단면 자리는 뺀다)
    if (!holeArea.isEmpty()) {
        hatchPath = hatchPath.subtracted(holeArea);
        hatchPath.setFillRule(Qt::OddEvenFill);
    }
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        const HatchItem *h = dynamic_cast<const HatchItem *>(items.at(i));
        if (!h || h->data(MECH_DATA_PART_ID).toString() != partUuid)
            continue;
        const QMap<QString, QVariant> hp = h->getProperties();
        const QString layer = h->layerName();
        QGraphicsItem *hi = ef->createHatch(hatchPath, hp.value(QStringLiteral("Pattern")).toString(),
                                            hp.value(QStringLiteral("Scale"), 1.0).toDouble(),
                                            hp.value(QStringLiteral("Angle"), 0.0).toDouble(),
                                            AbstractTool::layerPenFor(ctx, layer));
        addItem(ctx, scene, hi, layer, viewId);
        break;
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// 투상도 숨기기 / 보이기
// ─────────────────────────────────────────────────────────────────────────────
namespace {
// 뷰 기록 "concealed" 바꾸기 + 구멍 보이기 상태 맞추기 (실행 취소해도 구멍 상태가 기록을 따라가게 한 명령으로)
class ConcealViewCommand : public QUndoCommand {
public:
    ConcealViewCommand(MyGraphicsScene *scene, const QString &uuid, const SymbolInfo &oldInfo,
                       const SymbolInfo &newInfo)
        : m_scene(scene), m_uuid(uuid), m_old(oldInfo), m_new(newInfo)
    {
        setText(QObject::tr("투상도 숨기기·보이기"));
    }
    void redo() override { apply(m_new); }
    void undo() override { apply(m_old); }

private:
    void apply(const SymbolInfo &info)
    {
        if (!m_scene)
            return;
        m_scene->symbolRegistry()->registerSymbol(m_uuid, info);
        ProjectionView::applyConcealedHoles(m_scene);
    }
    MyGraphicsScene *m_scene;
    QString m_uuid;
    SymbolInfo m_old;
    SymbolInfo m_new;
};
} // namespace

namespace {
// redo·undo 때마다 숨김 상태를 기록에 맞춤
class ApplyConcealedCommand : public QUndoCommand {
public:
    explicit ApplyConcealedCommand(MyGraphicsScene *scene) : m_scene(scene) {}
    void redo() override { ProjectionView::applyConcealedHoles(m_scene); }
    void undo() override { ProjectionView::applyConcealedHoles(m_scene); }

private:
    MyGraphicsScene *m_scene;
};

// 실행 취소 때만 숨김 상태를 기록에 맞춤 (매크로 맨 앞용 — 다시 실행 때는 뒤의 ApplyConcealedCommand 가 맞춤)
class ApplyConcealedOnUndoCommand : public QUndoCommand {
public:
    explicit ApplyConcealedOnUndoCommand(MyGraphicsScene *scene) : m_scene(scene) {}
    void redo() override {}
    void undo() override { ProjectionView::applyConcealedHoles(m_scene); }

private:
    MyGraphicsScene *m_scene;
};
} // namespace

void ProjectionView::pushApplyConcealedOnUndo(QUndoStack *undo, MyGraphicsScene *scene)
{
    if (undo)
        undo->push(new ApplyConcealedOnUndoCommand(scene));
}

void ProjectionView::guardFrontSection(QUndoStack *undo, MyGraphicsScene *scene)
{
    if (!undo || !scene)
        return;
    const QStringList ids = PartPlacement::placements(scene);
    for (int i = 0; i < ids.size(); ++i)
        if (!PartPlacement::boolTargetOf(scene, ids.at(i)).isEmpty()) {
            pushApplyConcealedOnUndo(undo, scene);
            return;
        }
}

void ProjectionView::pushApplyConcealed(QUndoStack *undo, MyGraphicsScene *scene)
{
    if (undo)
        undo->push(new ApplyConcealedCommand(scene));
    else
        applyConcealedHoles(scene);
}

QStringList ProjectionView::frontViewIds(MyGraphicsScene *scene, const QString &partUuid)
{
    QStringList out;
    if (!scene || !scene->symbolRegistry()->hasSymbol(partUuid))
        return out;
    const QJsonArray views = viewsOf(scene->symbolRegistry()->symbolInfo(partUuid));
    for (int i = 0; i < views.size(); ++i)
        if (views.at(i).toObject().value(QStringLiteral("kind")).toInt() == Front)
            out << views.at(i).toObject().value(QStringLiteral("id")).toString();
    return out;
}

QString ProjectionView::frontPlateOf(MyGraphicsScene *scene, const QString &viewId)
{
    if (!scene || viewId.isEmpty())
        return QString();
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechExtrude"))
            continue;
        const QJsonArray views = viewsOf(it.value());
        for (int i = 0; i < views.size(); ++i) {
            const QJsonObject v = views.at(i).toObject();
            if (v.value(QStringLiteral("id")).toString() == viewId && v.value(QStringLiteral("kind")).toInt() == Front)
                return SectionView::groupOf(scene, it.key());
        }
    }
    return QString();
}

bool ProjectionView::viewOfItem(MyGraphicsScene *scene, const QGraphicsItem *item, QString &partUuid,
                                QString &viewId)
{
    if (!scene || !item)
        return false;
    const QString vid = item->data(MECH_VIEW_ID).toString();
    if (vid.isEmpty())
        return false;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QJsonArray views = viewsOf(it.value());
        for (int i = 0; i < views.size(); ++i) {
            const QJsonObject v = views.at(i).toObject();
            if (v.value(QStringLiteral("id")).toString() != vid)
                continue;
            if (v.value(QStringLiteral("kind")).toInt() == Front)
                return false;                           // 정면 구멍 단면은 숨기지 않음
            partUuid = it.key();
            viewId = vid;
            return true;
        }
    }
    return false;
}

bool ProjectionView::hideableViewAt(MyGraphicsScene *scene, const QPointF &pos, QString &partUuid, QString &viewId)
{
    if (!scene)
        return false;
    // 클릭 위치에서 화면 5픽셀 안의 투상도 선·원을 찾음 (ProjectionHideTool::pickView 와 같은 기준)
    double tol = 5.0;
    if (!scene->views().isEmpty()) {
        const double sc = std::abs(scene->views().constFirst()->viewportTransform().m11());
        if (sc > 0.0001)
            tol = 5.0 / sc;
    }
    const QList<QGraphicsItem *> items =
        scene->items(QRectF(pos.x() - tol, pos.y() - tol, 2.0 * tol, 2.0 * tol), Qt::IntersectsItemShape);
    for (int i = 0; i < items.size(); ++i)
        if (viewOfItem(scene, items.at(i), partUuid, viewId))   // 정면 기록 선은 false (정면은 숨길 수 없음)
            return true;
    return false;
}

bool ProjectionView::hideViewFromMenu(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid,
                                      const QString &viewId)
{
    if (!ctx || !scene)
        return false;
    QUndoStack *undo = ctx->undoStack();
    if (undo)
        undo->beginMacro(QObject::tr("투상도 숨기기"));
    const bool ok = setViewConcealed(ctx, scene, partUuid, viewId, true);
    if (undo)
        undo->endMacro();
    if (ok && ctx->commandDock())
        ctx->commandDock()->logMessage(
            QObject::tr("'%1' 투상도를 숨겼습니다. 측면도의 구멍은 그대로 연결됩니다 — 다시 보려면 3D 기계용 > 투상도 보이기.")
                .arg(scene->symbolRegistry()->symbolInfo(partUuid).name),
            CommandDock::Info);
    return ok;
}

namespace {
const char *const kNoFrontHidden = "NoFrontHidden";

// 정면 숨은선 설정을 함께 쓰는 부품들: 합친 판 A 들 먼저, 그 다음 제자리에 합친 회전체 (안 합친 부품은 자기 하나)
QStringList frontOwners(MyGraphicsScene *scene, const QString &partUuid)
{
    QStringList out;
    if (!scene || !scene->symbolRegistry()->hasSymbol(partUuid))
        return out;
    const QStringList plates = PartPlacement::platesOfRevolve(scene, partUuid);
    for (int i = 0; i < plates.size(); ++i)             // 다른 자리에 놓인 복사본의 판은 뺌
        if (PartPlacement::revolvesInPlace(scene, plates.at(i)).contains(partUuid))
            out << plates.at(i);
    if (out.isEmpty()) {
        const QString into = scene->symbolRegistry()->symbolInfo(partUuid).props.value(QStringLiteral("BoolInto")).toString();
        out << (!into.isEmpty() && scene->symbolRegistry()->hasSymbol(into) ? into : partUuid);
    }
    const int n = out.size();
    for (int i = 0; i < n; ++i)
        out << PartPlacement::revolvesInPlace(scene, out.at(i));
    out.removeDuplicates();
    return out;
}
} // namespace

QStringList ProjectionView::frontOwnerIds(MyGraphicsScene *scene, const QString &partUuid)
{
    return frontOwners(scene, partUuid);
}

void ProjectionView::regenerateFront(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid)
{
    if (!ctx || !scene)
        return;
    // 묶음 A (제자리에 합친 회전체 정면은 그 안에서) + 자기 투상도가 있는 합친 판 B
    const QStringList owners = frontOwners(scene, partUuid);
    QStringList parts;
    for (int i = 0; i < owners.size(); ++i) {
        const QStringList plates = PartPlacement::platesOfRevolve(scene, owners.at(i));
        bool inside = false;
        for (int k = 0; k < plates.size(); ++k)
            inside = inside || owners.contains(plates.at(k));
        if (!inside)
            parts << owners.at(i);
    }
    const QMap<QString, SymbolInfo> all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it)
        if (owners.contains(it.value().props.value(QStringLiteral("BoolInto")).toString()) &&
            !viewsOf(it.value()).isEmpty())
            parts << it.key();
    parts.removeDuplicates();
    ViewEdits::Hold editHold(ctx, scene);               // 고친 선은 모두 그린 뒤 한 번에 적용
    for (int i = 0; i < parts.size(); ++i)
        regeneratePart(ctx, scene, parts.at(i));
}

bool ProjectionView::frontHiddenOff(MyGraphicsScene *scene, const QString &partUuid)
{
    const QStringList ids = frontOwners(scene, partUuid);
    for (int i = 0; i < ids.size(); ++i)
        if (scene->symbolRegistry()->symbolInfo(ids.at(i)).props.value(QLatin1String(kNoFrontHidden)).toBool())
            return true;
    return false;
}

void ProjectionView::addFrontHiddenActions(QMenu &menu, MyGraphicsScene *scene, const QString &partUuid,
                                           QAction *&hideAct, QAction *&showAct)
{
    hideAct = showAct = nullptr;
    if (!scene || !scene->symbolRegistry()->hasSymbol(partUuid))
        return;
    const bool off = frontHiddenOff(scene, partUuid);
    hideAct = menu.addAction(QObject::tr("정면 숨은선 숨기기"));
    showAct = menu.addAction(QObject::tr("정면 숨은선 보이기"));
    hideAct->setEnabled(!off);
    showAct->setEnabled(off);
    ViewEdits::addAction(menu, scene, partUuid, QString());   // 편집한 선 원래대로 (고친 것이 있을 때만)
}

bool ProjectionView::setFrontHidden(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid, bool show)
{
    if (!ctx || !scene || frontHiddenOff(scene, partUuid) == !show)
        return false;                                   // 이미 그 상태 (없는 부품이면 아래에서 고를 것이 없음)
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const QStringList owners = frontOwners(scene, partUuid);
    if (owners.isEmpty())
        return false;
    QUndoStack *undo = ctx->undoStack();
    if (undo)
        undo->beginMacro(show ? QObject::tr("정면 숨은선 보이기") : QObject::tr("정면 숨은선 숨기기"));
    for (int i = 0; i < owners.size(); ++i) {
        const SymbolInfo oldInfo = reg->symbolInfo(owners.at(i));
        if (oldInfo.props.value(QLatin1String(kNoFrontHidden)).toBool() == !show)
            continue;
        SymbolInfo info = oldInfo;
        if (show)
            info.props.remove(QLatin1String(kNoFrontHidden));
        else
            info.props.insert(QLatin1String(kNoFrontHidden), true);
        if (undo)
            undo->push(new UpdateRegistryCommand(reg, owners.at(i), oldInfo, info));
        else
            reg->registerSymbol(owners.at(i), info);
    }
    regenerateFront(ctx, scene, partUuid);
    if (undo)
        undo->endMacro();
    if (ctx->commandDock())
        ctx->commandDock()->logMessage((show ? QObject::tr("'%1' 정면의 숨은선을 보이게 했습니다.")
                                             : QObject::tr("'%1' 정면의 숨은선을 숨겼습니다. 구멍을 더 넣어도 정면에 생기지 않습니다."))
                                           .arg(reg->symbolInfo(owners.first()).name),
                                       CommandDock::Info);
    return true;
}

void ProjectionView::addHiddenLineActions(QMenu &menu, MyGraphicsScene *scene, const QString &partUuid,
                                          const QString &viewId, QAction *&hideAct, QAction *&showAct)
{
    hideAct = showAct = nullptr;
    if (!scene || !scene->symbolRegistry()->hasSymbol(partUuid))
        return;
    const QJsonArray views = viewsOf(scene->symbolRegistry()->symbolInfo(partUuid));
    for (int i = 0; i < views.size(); ++i) {
        const QJsonObject v = views.at(i).toObject();
        if (v.value(QStringLiteral("id")).toString() != viewId || v.value(QStringLiteral("kind")).toInt() == Front)
            continue;
        const bool shown = v.value(QStringLiteral("hidden")).toBool();
        hideAct = menu.addAction(QObject::tr("숨은선 숨기기"));
        showAct = menu.addAction(QObject::tr("숨은선 보이기"));
        hideAct->setEnabled(shown);
        showAct->setEnabled(!shown);
        ViewEdits::addAction(menu, scene, partUuid, viewId);   // 편집한 선 원래대로 (고친 것이 있을 때만)
        return;
    }
}

bool ProjectionView::setHiddenLinesFromMenu(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid,
                                            const QString &viewId, bool show)
{
    if (!ctx || !scene || !scene->symbolRegistry()->hasSymbol(partUuid))
        return false;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const SymbolInfo oldInfo = reg->symbolInfo(partUuid);
    QJsonArray views = viewsOf(oldInfo);
    bool found = false;
    for (int i = 0; i < views.size() && !found; ++i) {
        QJsonObject v = views.at(i).toObject();
        if (v.value(QStringLiteral("id")).toString() != viewId || v.value(QStringLiteral("kind")).toInt() == Front ||
            v.value(QStringLiteral("hidden")).toBool() == show)
            continue;
        v.insert(QStringLiteral("hidden"), show);
        views.replace(i, v);
        found = true;
    }
    if (!found)
        return false;                                   // 이미 그 상태
    SymbolInfo info = oldInfo;
    info.props[QStringLiteral("Views")] = QString::fromUtf8(QJsonDocument(views).toJson(QJsonDocument::Compact));
    QUndoStack *undo = ctx->undoStack();
    if (undo)
        undo->beginMacro(show ? QObject::tr("숨은선 보이기") : QObject::tr("숨은선 숨기기"));
    if (undo)
        undo->push(new UpdateRegistryCommand(reg, partUuid, oldInfo, info));
    else
        reg->registerSymbol(partUuid, info);
    regeneratePart(ctx, scene, partUuid);               // 숨은선을 경계로 쓴 돌기 모양은 이 안에서 먼저 기록해 둠
    if (undo)
        undo->endMacro();
    if (ctx->commandDock())
        ctx->commandDock()->logMessage((show ? QObject::tr("'%1' 투상도의 숨은선을 보이게 했습니다.")
                                             : QObject::tr("'%1' 투상도의 숨은선을 숨겼습니다. 다시 그려도 숨긴 채 유지됩니다."))
                                           .arg(info.name),
                                       CommandDock::Info);
    return true;
}

bool ProjectionView::execContextMenu(IAppContext *ctx, MyGraphicsScene *scene, const QPointF &pos)
{
    if (!ctx || !scene)
        return false;
    QString part, viewId;
    if (!hideableViewAt(scene, pos, part, viewId))
        return false;

    // 제목: "부품 이름 — 좌측면도" 처럼
    int kind = -1;
    const QJsonArray views = viewsOf(scene->symbolRegistry()->symbolInfo(part));
    for (int i = 0; i < views.size(); ++i)
        if (views.at(i).toObject().value(QStringLiteral("id")).toString() == viewId)
            kind = views.at(i).toObject().value(QStringLiteral("kind")).toInt();
    const QString partName = scene->symbolRegistry()->symbolInfo(part).name;
    QMenu menu;
    menu.addSection(kind >= 0 ? QStringLiteral("%1 — %2").arg(partName, kindName(kind)) : partName);
    QAction *lineHide = nullptr, *lineShow = nullptr;
    addHiddenLineActions(menu, scene, part, viewId, lineHide, lineShow);
    QAction *hide = menu.addAction(QObject::tr("투상도 숨기기"));
    QAction *chosen = menu.exec(QCursor::pos());
    if (ViewEdits::execAction(ctx, scene, chosen))
        return true;
    if (chosen && chosen == hide)
        hideViewFromMenu(ctx, scene, part, viewId);
    else if (chosen && (chosen == lineHide || chosen == lineShow))
        setHiddenLinesFromMenu(ctx, scene, part, viewId, chosen == lineShow);
    return true;                                        // 고르지 않고 닫아도 메뉴는 띄웠음
}

bool ProjectionView::setViewConcealed(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid,
                                      const QString &viewId, bool on)
{
    if (!ctx || !scene || !scene->symbolRegistry()->hasSymbol(partUuid))
        return false;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const SymbolInfo oldInfo = reg->symbolInfo(partUuid);
    QJsonArray views = viewsOf(oldInfo);
    bool found = false;
    for (int i = 0; i < views.size(); ++i) {
        QJsonObject v = views.at(i).toObject();
        if (v.value(QStringLiteral("id")).toString() != viewId || v.value(QStringLiteral("kind")).toInt() == Front)
            continue;
        if (v.value(QStringLiteral("concealed")).toBool() == on)
            return false;                               // 이미 그 상태
        if (on)
            v.insert(QStringLiteral("concealed"), true);
        else
            v.remove(QStringLiteral("concealed"));
        views.replace(i, v);
        found = true;
        break;
    }
    if (!found)
        return false;
    SymbolInfo info = oldInfo;
    info.props[QStringLiteral("Views")] = QString::fromUtf8(QJsonDocument(views).toJson(QJsonDocument::Compact));
    // 숨긴 동안은 이 뷰에 그린 돌출·파내기의 기록 모양을 쓰므로 지금 모양으로 맞춰 둠
    if (on) {
        // 실행 취소는 거꾸로 하므로 맨 앞에 넣은 이 명령이 맨 끝에 실행됨 — 돌출 기록까지 되돌린 뒤 숨김을 다시 맞춤.
        //   없으면 반쪽 보기로 숨어 있던 스케치 선(리브 빗변)이 되돌린 뒤 보였음 (2026-12-28)
        pushApplyConcealedOnUndo(ctx->undoStack(), scene);
        ExtrudeFeature::freezeRegions(scene, ctx->undoStack(), partUuid, viewId);
    }
    ConcealViewCommand *cmd = new ConcealViewCommand(scene, partUuid, oldInfo, info);
    if (ctx->undoStack())
        ctx->undoStack()->push(cmd);
    else {
        cmd->redo();
        delete cmd;
    }
    // 숨기기 = 그 뷰 선을 지움 (기록은 숨김이라 다시 그리지 않음) / 보이기 = 다시 그림
    regeneratePart(ctx, scene, partUuid);
    return true;
}

QList<ProjectionView::ConcealedView> ProjectionView::concealedViews(MyGraphicsScene *scene)
{
    QList<ConcealedView> out;
    if (!scene)
        return out;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QJsonArray views = viewsOf(it.value());
        for (int i = 0; i < views.size(); ++i) {
            const QJsonObject v = views.at(i).toObject();
            if (!v.value(QStringLiteral("concealed")).toBool())
                continue;
            ConcealedView cv;
            cv.partUuid = it.key();
            cv.viewId = v.value(QStringLiteral("id")).toString();
            cv.label = QStringLiteral("%1 — %2").arg(it.value().name, kindName(v.value(QStringLiteral("kind")).toInt()));
            out << cv;
        }
    }
    return out;
}

namespace {
// 숨긴 투상도 때문에 숨기는 표시 (원래 사용자가 숨긴 것은 건드리지 않도록 MECH_CONCEALED_HOLE 로 구분)
void setConcealed(QGraphicsItem *gi, bool hide)
{
    const bool was = gi->data(MECH_CONCEALED_HOLE).toBool();
    if (hide && !was) {
        gi->setData(MECH_CONCEALED_HOLE, true);
        gi->setVisible(false);
    } else if (!hide && was) {
        gi->setData(MECH_CONCEALED_HOLE, QVariant());
        gi->setVisible(true);
    }
}
} // namespace

void ProjectionView::applyConcealedHoles(MyGraphicsScene *scene)
{
    if (!scene)
        return;
    // 회전체 단면(해칭이 덮는 영역 찾기)도 한 번만 — 없으면 판·구멍·반쪽 보기를 볼 때마다 다시 찾아 1 초쯤 걸림 (2026-12-28)
    PartPathsCache pathsCache(scene);
    PartPlacement::CacheScope plateCache(scene);        // 판 구멍·뷰 계산을 한 번만 (반쪽 보기, 2026-12-05)
    // 숨긴 측면도들 (회전 부품만 — 구멍 연결이 측면도 기준)
    QList<SideViewInfo> hiddenViews;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QJsonArray views = viewsOf(it.value());
        bool any = false;
        for (int i = 0; i < views.size() && !any; ++i)
            any = views.at(i).toObject().value(QStringLiteral("concealed")).toBool();
        if (!any)
            continue;
        const QList<SideViewInfo> svs = sideViews(scene, it.key());
        for (int k = 0; k < svs.size(); ++k)
            if (svs.at(k).concealed)
                hiddenViews << svs.at(k);
    }
    // 숨긴 회전체 보조 투상도(받침대 면)에 놓은 구멍 — 그 뷰를 숨기면 함께 숨김
    QSet<const QGraphicsItem *> auxHidden;
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QJsonArray views = viewsOf(it.value());
        QSet<QString> hiddenAux;
        for (int i = 0; i < views.size(); ++i) {
            const QJsonObject v = views.at(i).toObject();
            if (v.value(QStringLiteral("concealed")).toBool() && isRevFaceKind(v.value(QStringLiteral("kind")).toInt()))
                hiddenAux.insert(v.value(QStringLiteral("id")).toString());
        }
        if (hiddenAux.isEmpty())
            continue;
        const QList<AuxHole> ahs = auxHolesOf(scene, it.key());
        for (int h = 0; h < ahs.size(); ++h)
            if (ahs.at(h).item && hiddenAux.contains(ahs.at(h).viewId))
                auxHidden.insert(ahs.at(h).item);
    }
    QHash<const QGraphicsItem *, HalfView::Cut> halfClip;   // 반쪽 보기 대칭선에 걸친 구멍 → 남는 쪽 반만
    // 숨긴 판 투상도(측면도·평면도·보조 투상도)에 놓은 판 구멍 — 함께 숨김 (정면 구멍은 정면을 숨길 수 없어 해당 없음)
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (!PlateView::isPlate(scene, it.key()))
            continue;
        const QJsonArray views = viewsOf(it.value());
        QSet<QString> hiddenIds;
        for (int i = 0; i < views.size(); ++i) {
            const QJsonObject v = views.at(i).toObject();
            if (v.value(QStringLiteral("concealed")).toBool() && v.value(QStringLiteral("kind")).toInt() != Front)
                hiddenIds.insert(v.value(QStringLiteral("id")).toString());
        }
        // 반쪽 보기(대칭 생략)의 숨는 쪽에 놓은 구멍도 화면에서만 숨김 (2026-12-05)
        const QSet<const QGraphicsItem *> halfHidden = HalfView::concealedHoles(scene, it.key(), &halfClip);
        for (QSet<const QGraphicsItem *>::const_iterator h = halfHidden.constBegin(); h != halfHidden.constEnd(); ++h)
            auxHidden.insert(*h);
        if (hiddenIds.isEmpty())
            continue;
        const QList<PlateHole> phs = PlateView::holes(scene, it.key());
        for (int h = 0; h < phs.size(); ++h)
            if (phs.at(h).item && hiddenIds.contains(phs.at(h).viewId))
                auxHidden.insert(phs.at(h).item);
    }
    // 회전체 측면도 반쪽 보기: 숨는 쪽 구멍은 숨기고, 대칭선에 걸친 구멍은 남는 쪽 반만 그림 (2026-12-27)
    HalfView::roundHoles(scene, auxHidden, halfClip);
    QSet<QGraphicsItem *> halfSketch;
    const QSet<QGraphicsItem *> sketch = ExtrudeFeature::concealedSketchItems(scene, &halfSketch);
    const QList<QGraphicsItem *> items = scene->items();
    QSet<QString> hiddenGids;
    for (int i = 0; i < items.size(); ++i) {
        HoleItem *hi = dynamic_cast<HoleItem *>(items.at(i));
        if (!hi)
            continue;
        const MyHole &mh = hi->holeData();
        const QPointF p = hi->sceneTransform().map(QPointF(mh.position.x, mh.position.y));
        // 뒷면 구멍(대칭 편집의 앞뒤 거울 짝)은 같은 자리 앞면 구멍과 겹치므로 늘 화면에서만 숨김 (2026-12-07)
        bool inHidden = auxHidden.contains(hi) || hi->data(HOLE_DATA_FAR_FACE).toBool();
        for (int k = 0; k < hiddenViews.size() && !inHidden; ++k) {
            const QPointF d = p - hiddenViews.at(k).center;
            inHidden = std::hypot(d.x(), d.y()) <= hiddenViews.at(k).rMax + 1e-6;
        }
        const QString gid = hi->data(HOLE_DATA_GROUP_ID).toString();
        if (inHidden && !gid.isEmpty())
            hiddenGids.insert(gid);
        setConcealed(hi, inHidden);
        const QHash<const QGraphicsItem *, HalfView::Cut>::const_iterator hc = halfClip.constFind(hi);
        if (hc != halfClip.constEnd())
            hi->setHalfClip(true, hc.value().f(p), hc.value().keepN);
        else
            hi->setHalfClip(false);
    }
    // 구멍과 함께 만들어진 중심선(같은 HOLE_DATA_GROUP_ID 의 독립 선)도 같이 숨김·보이기
    for (int i = 0; i < items.size(); ++i) {
        QGraphicsItem *gi = items.at(i);
        if (dynamic_cast<HoleItem *>(gi))
            continue;
        const QString gid = gi->data(HOLE_DATA_GROUP_ID).toString();
        if (gid.isEmpty())
            continue;
        setConcealed(gi, hiddenGids.contains(gid) || halfSketch.contains(gi));   // 대칭선에 걸친 구멍 중심선은 잘린 사본이 대신
    }
    // 숨긴 뷰에 그린 돌출·파내기 스케치 선도 같이 숨김·보이기
    //   반쪽 보기로 숨기는 선은 표시를 하나 더 붙임 — 돌출 공간을 찾을 때는 있는 선으로 봐야 하므로 (2026-12-25)
    for (int i = 0; i < items.size(); ++i) {
        QGraphicsItem *gi = items.at(i);
        if (dynamic_cast<HoleItem *>(gi) || !gi->data(HOLE_DATA_GROUP_ID).toString().isEmpty())
            continue;                                   // 위에서 처리한 구멍
        if (halfSketch.contains(gi) != gi->data(MECH_HALF_SKETCH).toBool())
            gi->setData(MECH_HALF_SKETCH, halfSketch.contains(gi) ? QVariant(true) : QVariant());
        setConcealed(gi, sketch.contains(gi));
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// 회전체 보조 투상도 (붙은 돌출의 면을 정면으로 봄) — 면 고르기·가림·구멍
// ─────────────────────────────────────────────────────────────────────────────
bool ProjectionView::revFaceAt(MyGraphicsScene *scene, const QString &partUuid, const QPointF &pos, double &phiDeg,
                               QLineF *edge, double maxDist)
{
    if (!scene)
        return false;
    const QList<ExtrudeInfo> exts = solidExtrudes(scene, partUuid);
    if (exts.isEmpty())
        return false;
    const QList<SideViewInfo> svs = sideViews(scene, partUuid);
    double best = 1e300;
    for (int v = 0; v < svs.size(); ++v) {
        const SideViewInfo &sv = svs.at(v);
        if (sv.concealed)
            continue;
        const bool left = (sv.kind == Left);
        for (int i = 0; i < exts.size(); ++i) {
            const QList<QPolygonF> &rings = exts.at(i).rings;
            for (int r = 0; r < rings.size(); ++r) {
                const QPolygonF &p = rings.at(r);
                double area = 0.0;
                for (int k = 0; k < p.size(); ++k)
                    area += cross2(p.at(k), p.at((k + 1) % p.size()));
                for (int k = 0; k < p.size(); ++k) {
                    const QPointF a = p.at(k), b = p.at((k + 1) % p.size());
                    // 측면도 위 점: 중심 + u·(좌 = z, 우 = −z) + n·y
                    const QPointF A = sv.center + sv.u * (left ? a.y() : -a.y()) + sv.n * a.x();
                    const QPointF B = sv.center + sv.u * (left ? b.y() : -b.y()) + sv.n * b.x();
                    const QPointF ab = B - A;
                    const double l2 = dot2(ab, ab);
                    if (l2 < 1e-12)
                        continue;
                    const double t = std::clamp(dot2(pos - A, ab) / l2, 0.0, 1.0);
                    const double dist = std::hypot(pos.x() - (A + ab * t).x(), pos.y() - (A + ab * t).y());
                    if (dist >= best || (maxDist > 0.0 && dist > maxDist))
                        continue;
                    // 바깥 법선 (y, z): 반시계 고리면 변의 오른쪽, 시계(구멍) 고리면 왼쪽
                    const QPointF dd = b - a;
                    QPointF nrm(dd.y(), -dd.x());
                    if (area < 0.0)
                        nrm = -nrm;
                    best = dist;
                    phiDeg = qRadiansToDegrees(std::atan2(nrm.y(), nrm.x()));
                    if (edge)
                        *edge = QLineF(A, B);
                }
            }
        }
    }
    return best < 1e300;
}

QList<ProjectionView::AuxHole> ProjectionView::auxHolesOf(MyGraphicsScene *scene, const QString &hostUuid)
{
    QList<AuxHole> out;
    if (!scene || !scene->symbolRegistry()->hasSymbol(hostUuid))
        return out;
    const SymbolInfo info = scene->symbolRegistry()->symbolInfo(hostUuid);
    if (info.type != QLatin1String("MechRevolve"))
        return out;
    const QJsonArray views = viewsOf(info);
    bool any = false;
    for (int i = 0; i < views.size() && !any; ++i)
        any = isRevFaceKind(views.at(i).toObject().value(QStringLiteral("kind")).toInt());
    if (!any)
        return out;
    QStringList extIds;
    const QList<ExtrudeInfo> exts = solidExtrudes(scene, hostUuid, &extIds);
    if (exts.isEmpty())
        return out;
    QList<RevolveLoop> loops;
    QPointF a0, ref;
    double angleDeg = 0.0;
    QString name;
    if (!MechModel3D::revolveSection(scene, hostUuid, loops, a0, angleDeg, name, &ref))
        return out;
    const double ang = qDegreesToRadians(angleDeg);
    const QPointF u(std::cos(ang), std::sin(ang)), n(-std::sin(ang), std::cos(ang));
    // 뷰의 높이 범위(회전체 반지름·돌출 단면)와 축 방향 범위
    double extent = 0.0, xMin = 1e300, xMax = -1e300;
    for (int i = 0; i < loops.size(); ++i)
        for (int k = 0; k < loops.at(i).pts.size(); ++k) {
            extent = std::max(extent, loops.at(i).pts.at(k).y());
            xMin = std::min(xMin, loops.at(i).pts.at(k).x());
            xMax = std::max(xMax, loops.at(i).pts.at(k).x());
        }
    for (int i = 0; i < exts.size(); ++i) {
        xMin = std::min(xMin, exts.at(i).x0);
        xMax = std::max(xMax, exts.at(i).x1);
        for (int r = 0; r < exts.at(i).rings.size(); ++r)
            for (int k = 0; k < exts.at(i).rings.at(r).size(); ++k) {
                const QPointF v = exts.at(i).rings.at(r).at(k);
                extent = std::max(extent, std::hypot(v.x(), v.y()));
            }
    }
    struct AuxView {
        QString id;
        int kind;
        QPointF base;
    };
    QList<AuxView> avs;
    for (int i = 0; i < views.size(); ++i) {
        const QJsonObject v = views.at(i).toObject();
        const int kind = v.value(QStringLiteral("kind")).toInt();
        if (!isRevFaceKind(kind))
            continue;
        double param = v.value(QStringLiteral("param")).toDouble();
        if (v.contains(QStringLiteral("ax"))) {
            const QPointF anc(v.value(QStringLiteral("ax")).toDouble() + ref.x() - v.value(QStringLiteral("rx")).toDouble(),
                              v.value(QStringLiteral("ay")).toDouble() + ref.y() - v.value(QStringLiteral("ry")).toDouble());
            param = paramFor(kind, a0, angleDeg, anc);
        }
        avs << AuxView{v.value(QStringLiteral("id")).toString(), kind, a0 + n * param};
    }
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        const HoleItem *hi = dynamic_cast<const HoleItem *>(items.at(i));
        if (!hi || (!hi->isVisible() && !hi->data(MECH_CONCEALED_HOLE).toBool()))
            continue;
        const MyHole &mh = hi->holeData();
        const QPointF p = hi->sceneTransform().map(QPointF(mh.position.x, mh.position.y));
        const double x = dot2(p - a0, u);
        if (x < xMin - 1e-6 || x > xMax + 1e-6)
            continue;
        for (int v = 0; v < avs.size(); ++v) {
            const double sv = dot2(p - avs.at(v).base, n);
            if (std::fabs(sv) > extent + 1e-6)
                continue;
            QPointF dn, e;
            revFaceAxes(avs.at(v).kind, dn, e);
            // 보는 쪽에서 가장 앞에 있는 돌출 면 (그 x 를 덮는 돌출만)
            int bestE = -1;
            double bestT = -1e300, bestLen = 0.0;
            for (int k = 0; k < exts.size(); ++k) {
                if (x <= exts.at(k).x0 + 1e-6 || x >= exts.at(k).x1 - 1e-6)
                    continue;
                const QList<QPair<double, double>> iv = rayIntervals(exts.at(k).rings, e * sv, dn);
                for (int j = 0; j < iv.size(); ++j)
                    if (iv.at(j).second > bestT) {
                        bestT = iv.at(j).second;
                        bestLen = iv.at(j).second - iv.at(j).first;
                        bestE = k;
                    }
            }
            if (bestE < 0)
                break;                                  // 이 뷰 안이지만 뚫을 돌출 없음
            // 회전체가 그 면보다 앞이면(가려진 자리) 받침대 구멍이 아님
            const double R = hostR(loops, x);
            if (std::fabs(sv) < R - 1e-6 && std::sqrt(std::max(0.0, R * R - sv * sv)) > bestT + 1e-6)
                break;
            AuxHole ah;
            ah.hole = mh;
            ah.groupId = hi->data(HOLE_DATA_GROUP_ID).toString();
            ah.viewId = avs.at(v).id;
            ah.extrudeUuid = extIds.at(bestE);
            ah.x = x;
            ah.entry = e * sv + dn * bestT;
            ah.dir = -dn;
            ah.thickness = bestLen;
            ah.item = hi;
            out << ah;
            break;
        }
    }
    return out;
}

void ProjectionView::occludeByExtrudes(MyGraphicsScene *scene, const QString &hostUuid, int kind, double param,
                                       const QList<RevolveLoop> &loops, const QPointF &a0, double angleDeg,
                                       ProjDrawing &d)
{
    const QList<ExtrudeInfo> exts = solidExtrudes(scene, hostUuid);
    if (exts.isEmpty() || !isRevFaceKind(kind))
        return;
    QPointF dn, e;
    revFaceAxes(kind, dn, e);
    const double ang = qDegreesToRadians(angleDeg);
    const QPointF u(std::cos(ang), std::sin(ang)), n(-std::sin(ang), std::cos(ang));
    const QPointF base = a0 + n * param;
    // 돌출의 x 끝·높이 끝 (선을 자를 곳)
    QList<double> xCuts, sCuts;
    for (int i = 0; i < exts.size(); ++i) {
        xCuts << exts.at(i).x0 << exts.at(i).x1;
        for (int r = 0; r < exts.at(i).rings.size(); ++r)
            for (int k = 0; k < exts.at(i).rings.at(r).size(); ++k)
                sCuts << dot2(exts.at(i).rings.at(r).at(k), e);
    }
    QList<QLineF> keep, moved;
    for (int i = 0; i < d.visible.size(); ++i) {
        const QLineF ln = d.visible.at(i);
        const double xa = dot2(ln.p1() - a0, u), xb = dot2(ln.p2() - a0, u);
        const double sa = dot2(ln.p1() - base, n), sb = dot2(ln.p2() - base, n);
        const bool horiz = std::fabs(sa - sb) < 1e-6;
        const double rho = std::max(std::fabs(sa), std::fabs(sb));   // 세로선 = 그 원(반지름 rho)의 모서리
        QList<double> ts;                               // 선 위 매개변수 0..1 자를 곳
        ts << 0.0 << 1.0;
        const QList<double> &cuts = horiz ? xCuts : sCuts;
        const double c0 = horiz ? xa : sa, c1 = horiz ? xb : sb;
        if (std::fabs(c1 - c0) > 1e-9)
            for (int k = 0; k < cuts.size(); ++k) {
                const double t = (cuts.at(k) - c0) / (c1 - c0);
                if (t > 1e-6 && t < 1.0 - 1e-6)
                    ts << t;
            }
        std::sort(ts.begin(), ts.end());
        for (int k = 0; k + 1 < ts.size(); ++k) {
            const double ta = ts.at(k), tb = ts.at(k + 1);
            if (tb - ta < 1e-9)
                continue;
            const double tm = (ta + tb) * 0.5;
            const double xm = xa + (xb - xa) * tm, sm = sa + (sb - sa) * tm;
            const double tq = horiz ? 0.0 : std::sqrt(std::max(0.0, rho * rho - sm * sm));   // 외형선의 깊이
            bool hidden = false;
            for (int j = 0; j < exts.size() && !hidden; ++j) {
                if (xm <= exts.at(j).x0 + 1e-6 || xm >= exts.at(j).x1 - 1e-6)
                    continue;
                hidden = rayBlocked(exts.at(j).rings, e * sm + dn * tq, dn);
            }
            (hidden ? moved : keep) << QLineF(ln.pointAt(ta), ln.pointAt(tb));
        }
    }
    d.visible = keep;
    d.hidden << moved;
    Q_UNUSED(loops);
}

void ProjectionView::drawAuxHoles(IAppContext *ctx, MyGraphicsScene *scene, const QString &hostUuid,
                                  const QString &viewId, int kind, double param, bool showHidden, const QPointF &a0,
                                  double angleDeg)
{
    const QList<AuxHole> holes = auxHolesOf(scene, hostUuid);
    if (holes.isEmpty())
        return;
    // 받침대 속 구멍은 다른 뷰에서 대개 숨은선 — 정면(단면)은 숨은선 설정과 상관없이 그림 (판 옆면 구멍과 같은 관례)
    if (!showHidden && kind != Front)
        return;
    const double ang = qDegreesToRadians(angleDeg);
    const QPointF u(std::cos(ang), std::sin(ang)), n(-std::sin(ang), std::cos(ang));
    const QPointF anchor = anchorFor(kind, a0, angleDeg, param);
    // 로컬 (x, y, z) → 이 뷰의 도면 점, 보는 쪽 방향 D
    QPointF de, ddn;
    if (isRevFaceKind(kind))
        revFaceAxes(kind, ddn, de);
    double Dx = 0.0, Dy = 0.0, Dz = 1.0;               // 정면 = +z 쪽에서 봄
    if (kind == Top) {
        Dx = 0.0; Dy = 1.0; Dz = 0.0;
    } else if (kind == Left) {
        Dx = -1.0; Dy = 0.0; Dz = 0.0;
    } else if (kind == Right) {
        Dx = 1.0; Dy = 0.0; Dz = 0.0;
    } else if (isRevFaceKind(kind)) {
        Dx = 0.0; Dy = ddn.x(); Dz = ddn.y();
    } else if (kind != Front) {
        return;                                         // 판 보조 투상도 등은 해당 없음
    }
    struct Proj {
        int kind;
        QPointF a0, anchor, u, n, de;
        QPointF at(double x, double y, double z) const
        {
            if (kind == Front)
                return a0 + u * x + n * y;
            if (kind == Top)
                return anchor + u * x + n * (-z);
            if (kind == Left)
                return anchor + u * z + n * y;
            if (kind == Right)
                return anchor + u * (-z) + n * y;
            return anchor + u * x + n * (y * de.x() + z * de.y());   // 회전체 보조 투상도
        }
    };
    const Proj pr{kind, a0, anchor, u, n, de};
    const QString hidLayer = hiddenLayer(ctx);
    const QString visLayer = partLayer(ctx, scene, hostUuid);     // 호스트 부품 원본 선의 레이어
    const QPen hidPen = AbstractTool::layerPenFor(ctx, hidLayer);
    const QPen visPen = AbstractTool::layerPenFor(ctx, visLayer);
    EntityFactory *ef = ctx->entityFactory();
    for (int h = 0; h < holes.size(); ++h) {
        const AuxHole &ah = holes.at(h);
        if (ah.viewId == viewId)
            continue;                                   // 사용자가 구멍을 놓은 뷰
        HoleFeature tmp;
        tmp.hole = ah.hole;
        const double L = tmp.drillDepth(ah.thickness);
        const double r = ah.hole.diameter * 0.5;
        const double ex = ah.x, ey = ah.entry.x(), ez = ah.entry.y();
        const double ay = ah.dir.x(), az = ah.dir.y();   // 축 방향 (x 성분 0)
        const QPointF P0 = pr.at(ex, ey, ez), P1 = pr.at(ex, ey + ay * L, ez + az * L);
        const QPointF a2 = P1 - P0;
        const double al = std::hypot(a2.x(), a2.y());
        const double DA = Dy * ay + Dz * az;            // 보는 방향 · 구멍 방향
        if (al < 1e-6 * std::max(1.0, L)) {
            // 구멍을 정면으로 봄 → 원: 입구가 보는 쪽이면(또는 관통이면 반대쪽도) 실선, 아니면 숨은선
            const bool open = DA < -0.999 || (ah.hole.throughHole && DA > 0.999);
            if (open)
                addItem(ctx, scene, ef->createCircle(P0, r, visPen), visLayer, viewId);
            else
                addItem(ctx, scene, ef->createCircle(P0, r, hidPen), hidLayer, viewId);
            continue;
        }
        const QPointF w = a2 / al, m(-w.y(), w.x());
        for (int sgn = -1; sgn <= 1; sgn += 2)
            addItem(ctx, scene, ef->createLine(QLineF(P0 + m * (sgn * r), P1 + m * (sgn * r)), hidPen), hidLayer, viewId);
    }
    Q_UNUSED(Dx);
}

// ─────────────────────────────────────────────────────────────────────────────
// MOVE 로 투상도 옮기기 (2026-12-05)
// ─────────────────────────────────────────────────────────────────────────────
namespace {
// 뷰 기록의 지금 param (부품을 옮겼으면 ax/ay 를 기준점 따라 옮겨 다시 계산 — regeneratePart 와 같은 식)
double currentParam(const QJsonObject &v, int kind, const QPointF &a0, double angleDeg, const QPointF &ref)
{
    double param = v.value(QStringLiteral("param")).toDouble();
    if (v.contains(QStringLiteral("ax"))) {
        const QPointF anc(v.value(QStringLiteral("ax")).toDouble() + ref.x() - v.value(QStringLiteral("rx")).toDouble(),
                          v.value(QStringLiteral("ay")).toDouble() + ref.y() - v.value(QStringLiteral("ry")).toDouble());
        param = ProjectionView::paramFor(kind, a0, angleDeg, anc);
    }
    return param;
}
} // namespace

QList<ProjectionView::ViewMove> ProjectionView::wholeViewsIn(MyGraphicsScene *scene, const QSet<QGraphicsItem *> &items)
{
    QList<ViewMove> out;
    if (!scene || items.isEmpty())
        return out;
    PartPlacement::CacheScope plateCache(scene);        // 읽기만 — 판 기준점 계산을 한 번만
    // 고른 것 중 투상도 태그 (없으면 볼 것 없음)
    QSet<QString> tags;
    for (QSet<QGraphicsItem *>::const_iterator it = items.constBegin(); it != items.constEnd(); ++it) {
        const QString t = (*it)->data(MECH_VIEW_ID).toString();
        if (!t.isEmpty())
            tags.insert(t);
    }
    if (tags.isEmpty())
        return out;
    // 그 태그의 뷰 선 전부 (한 번 훑기)
    QHash<QString, QList<QGraphicsItem *>> byTag;
    const QList<QGraphicsItem *> all = scene->items();
    for (int i = 0; i < all.size(); ++i) {
        const QString t = all.at(i)->data(MECH_VIEW_ID).toString();
        if (!t.isEmpty() && tags.contains(t))
            byTag[t] << all.at(i);
    }
    const QMap<QString, SymbolInfo> &syms = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = syms.constBegin(); it != syms.constEnd(); ++it) {
        const QJsonArray views = viewsOf(it.value());
        for (int i = 0; i < views.size(); ++i) {
            const QJsonObject v = views.at(i).toObject();
            const QString id = v.value(QStringLiteral("id")).toString();
            const int kind = v.value(QStringLiteral("kind")).toInt();
            if (id.isEmpty() || kind == Front || !tags.contains(id))
                continue;
            const QList<QGraphicsItem *> &lines = byTag[id];
            bool whole = !lines.isEmpty();
            QRectF area;
            QList<QGraphicsItem *> rest;                // 창 선택이 빠뜨린 대칭 기호 (반쪽 밖으로 3 mm 나옴)
            HalfView::Cut half;
            int halfState = -1;                         // -1 = 아직 안 봄, 0 = 반쪽 보기 아님, 1 = 반쪽 보기
            for (int k = 0; k < lines.size() && whole; ++k) {
                whole = items.contains(lines.at(k));
                if (!whole) {
                    // 대칭 기호만 빠졌으면 뷰를 통째로 고른 것으로 봄. 아니면 뷰 자리는 그대로인데 구멍만 옮겨지고 숨은 짝은
                    //   거울 방향(반대)으로 가 판 밖으로 떨어졌음 (2026-12-25)
                    if (halfState < 0)
                        halfState = HalfView::cutOf(scene, it.key(), id, half) ? 1 : 0;
                    if (halfState == 1 && HalfView::isSymbolLine(half, lines.at(k))) {
                        rest << lines.at(k);
                        whole = true;
                    }
                }
                area = area.isNull() ? lines.at(k)->sceneBoundingRect() : area.united(lines.at(k)->sceneBoundingRect());
            }
            if (!whole || rest.size() == lines.size())
                continue;
            QPointF a0, ref;
            double angleDeg = 0.0;
            QString name;
            if (!partFrame(scene, it.key(), a0, angleDeg, name, &ref))
                continue;
            const double param = currentParam(v, kind, a0, angleDeg, ref);
            const QPointF d = anchorFor(kind, a0, angleDeg, param + 1.0) - anchorFor(kind, a0, angleDeg, param);
            const double len = std::hypot(d.x(), d.y());
            if (len < 1e-9)
                continue;
            ViewMove vm;
            vm.part = it.key();
            vm.viewId = id;
            vm.kind = kind;
            vm.ref = ref;
            vm.dir = d / len;
            vm.area = area;
            vm.rest = rest;
            out << vm;
        }
    }
    return out;
}

QPointF ProjectionView::constrainViewMove(const QList<ViewMove> &views, const QSet<QGraphicsItem *> &items,
                                          const QPointF &delta, bool *constrained, bool *viewOnly)
{
    if (constrained)
        *constrained = false;
    if (viewOnly)
        *viewOnly = false;
    if (views.isEmpty())
        return delta;
    const QPointF dir = views.first().dir;
    QSet<QString> ids;
    QList<QRectF> areas;
    for (int i = 0; i < views.size(); ++i) {
        const QPointF d = views.at(i).dir;
        if (std::fabs(d.x() * dir.y() - d.y() * dir.x()) > 1e-6)
            return delta;                               // 정렬 방향이 다른 뷰가 섞임 (측면도 + 평면도)
        ids.insert(views.at(i).viewId);
        // 뷰 밖에 조금 떨어져 놓인 치수·글자도 그 뷰 것으로 봄
        const QRectF a = views.at(i).area;
        const double m = std::max(15.0, 0.2 * std::max(a.width(), a.height()));
        areas << a.adjusted(-m, -m, m, m);
    }
    for (QSet<QGraphicsItem *>::const_iterator it = items.constBegin(); it != items.constEnd(); ++it) {
        const QString t = (*it)->data(MECH_VIEW_ID).toString();
        if (!t.isEmpty()) {
            // 정면 단면의 절단선·화살표(boolcut:<판>)는 그 판의 평면도 위에 자동으로 그린 것 → 뷰와 한 몸으로 봄
            //   (예전엔 평면도를 절단선까지 창으로 골라 비스듬히 옮기면 구멍만 옆으로 어긋났음, 2026-12-25)
            bool ownCut = false;
            for (int k = 0; k < views.size() && !ownCut; ++k)
                ownCut = t == QStringLiteral("boolcut:") + views.at(k).part;
            if (ownCut)
                continue;
            if (!ids.contains(t))
                return delta;                           // 다른 뷰·정면 선도 함께 → 자유 이동
            continue;
        }
        const QPointF c = (*it)->sceneBoundingRect().center();
        bool inside = false;
        for (int k = 0; k < areas.size() && !inside; ++k)
            inside = areas.at(k).contains(c);
        if (!inside)
            return delta;                               // 뷰 밖의 객체(정면 스케치 등)도 함께
    }
    if (viewOnly)
        *viewOnly = true;
    const QPointF out = dir * (delta.x() * dir.x() + delta.y() * dir.y());
    if (constrained)
        *constrained = std::hypot(out.x() - delta.x(), out.y() - delta.y()) > 1e-9;
    return out;
}

int ProjectionView::followViewMove(IAppContext *ctx, MyGraphicsScene *scene, const QList<ViewMove> &views,
                                   QSet<QGraphicsItem *> &moved, const QPointF &delta,
                                   const QStringList &movedParts)
{
    if (!ctx || !scene || views.isEmpty())
        return 0;
    // 판 모양·구멍 계산을 한 번만 (없으면 수 초). 여기서 바꾸는 것은 뷰 자리 기록과 숨긴 구멍 위치뿐 —
    //   구멍 목록은 기록을 바꾼 뒤 처음 계산하고, 판 모양(기준점)은 뷰 자리와 무관
    PartPlacement::CacheScope plateCache(scene);
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    QUndoStack *undo = ctx->undoStack();
    // 부품마다 한 번에 기록을 바꿈
    QMap<QString, QList<ViewMove>> byPart;
    for (int i = 0; i < views.size(); ++i)
        byPart[views.at(i).part] << views.at(i);
    int count = 0;
    for (QMap<QString, QList<ViewMove>>::const_iterator it = byPart.constBegin(); it != byPart.constEnd(); ++it) {
        const QString &part = it.key();
        // 부품째 옮겼으면 뷰는 기준점을 따라 이미 같이 감 (기록을 또 옮기면 두 번)
        if (movedParts.contains(part))
            continue;
        QPointF a0, ref;
        double angleDeg = 0.0;
        QString name;
        if (!partFrame(scene, part, a0, angleDeg, name, &ref))
            continue;
        if (QLineF(ref, it.value().first().ref).length() > 1e-6)
            continue;
        const SymbolInfo oldInfo = reg->symbolInfo(part);
        QJsonArray vj = viewsOf(oldInfo);
        QList<QPair<QString, QPointF>> shifted;          // (뷰, 옮긴 양)
        for (int k = 0; k < vj.size(); ++k) {
            QJsonObject v = vj.at(k).toObject();
            const QString id = v.value(QStringLiteral("id")).toString();
            const ViewMove *vm = nullptr;
            for (int m = 0; m < it.value().size() && !vm; ++m)
                if (it.value().at(m).viewId == id)
                    vm = &it.value().at(m);
            if (!vm)
                continue;
            const QPointF dd = vm->dir * (delta.x() * vm->dir.x() + delta.y() * vm->dir.y());
            if (std::hypot(dd.x(), dd.y()) < 1e-9)
                continue;
            const int kind = v.value(QStringLiteral("kind")).toInt();
            const double param = currentParam(v, kind, a0, angleDeg, ref);
            const QPointF anc = anchorFor(kind, a0, angleDeg, param) + dd;
            v.insert(QStringLiteral("ax"), anc.x());
            v.insert(QStringLiteral("ay"), anc.y());
            v.insert(QStringLiteral("rx"), ref.x());
            v.insert(QStringLiteral("ry"), ref.y());
            v.insert(QStringLiteral("param"), paramFor(kind, a0, angleDeg, anc));
            vj.replace(k, v);
            shifted << qMakePair(id, dd);
        }
        if (shifted.isEmpty())
            continue;
        // 선택되지 않은 숨긴 구멍(반쪽 보기 숨는 쪽 등)은 기록을 바꾸기 **전에** 고른다 (2026-12-21 사용자 보고:
        //   평면도 "위쪽 반쪽 남기기" 뒤 반쪽만 골라 MOVE 하면 숨은 구멍이 제자리에 남음 — 예전엔 기록을 바꾼 뒤
        //   PlateView::holes 로 뷰를 판정해, 이미 새 자리로 간 뷰 밖의 옛 구멍이 그 뷰에 안 속했음.
        //   대칭 짝 구멍은 HoleSymLink::followMove 가 거울 방향(반대)으로 옮겨 버렸음)
        //   판정 = 옛 뷰 범위(ViewMove::area, 옮기기 전) 안이거나, 반쪽 보기 숨는 쪽이면서 대칭선 거울 자리가 그 범위 안
        QList<QPair<CadItem *, QPointF>> hiddenFollow;   // (숨긴 구멍, 옮길 양)
        if (PlateView::isPlate(scene, part)) {
            QList<QRectF> areas;
            QList<QPointF> shifts;
            QList<HalfView::Cut> cuts;
            QList<bool> halfOn;
            for (int s = 0; s < shifted.size(); ++s) {
                for (int m = 0; m < it.value().size(); ++m) {
                    if (it.value().at(m).viewId != shifted.at(s).first)
                        continue;
                    areas << it.value().at(m).area.adjusted(-0.5, -0.5, 0.5, 0.5);
                    shifts << shifted.at(s).second;
                    HalfView::Cut c;
                    halfOn << HalfView::cutOf(scene, part, shifted.at(s).first, c);
                    cuts << c;
                    break;
                }
            }
            const QList<QGraphicsItem *> scan = scene->items();
            for (int i = 0; i < scan.size() && !areas.isEmpty(); ++i) {
                HoleItem *hi = dynamic_cast<HoleItem *>(scan.at(i));
                if (!hi || moved.contains(hi) || !hi->data(MECH_CONCEALED_HOLE).toBool())
                    continue;
                const QPointF p = hi->sceneTransform().map(hi->holeData().position.toPointF());
                for (int k = 0; k < areas.size(); ++k) {
                    const bool inView = areas.at(k).contains(p);
                    const bool mirrorIn = halfOn.at(k) && cuts.at(k).f(p) < 0.0 &&
                                          areas.at(k).contains(cuts.at(k).opt.mirror.map(p));
                    if (inView || mirrorIn) {
                        hiddenFollow << qMakePair(static_cast<CadItem *>(hi), shifts.at(k));
                        break;
                    }
                }
            }
        }
        SymbolInfo info = oldInfo;
        info.props[QStringLiteral("Views")] = QString::fromUtf8(QJsonDocument(vj).toJson(QJsonDocument::Compact));
        if (undo)
            undo->push(new UpdateRegistryCommand(reg, part, oldInfo, info));
        else
            reg->registerSymbol(part, info);
        count += shifted.size();
        // 고르지 않은 대칭 기호도 뷰와 함께
        for (int s = 0; s < shifted.size(); ++s)
            for (int m = 0; m < it.value().size(); ++m) {
                if (it.value().at(m).viewId != shifted.at(s).first)
                    continue;
                const MyVector dv(shifted.at(s).second.x(), shifted.at(s).second.y());
                const QList<QGraphicsItem *> &rest = it.value().at(m).rest;
                for (int k = 0; k < rest.size(); ++k) {
                    CadItem *ci = dynamic_cast<CadItem *>(rest.at(k));
                    if (!ci || moved.contains(ci))
                        continue;
                    if (undo)
                        undo->push(new MoveEntityCommand(ci, dv));
                    else
                        ci->move(dv);
                    moved.insert(ci);
                }
            }
        // 선택되지 않은 숨긴 구멍(위에서 고름)과 그 중심선도 뷰와 함께 — 판 구멍은 뷰 기준 상대 위치
        QSet<QString> gids;
        for (int h = 0; h < hiddenFollow.size(); ++h) {
            CadItem *hi = hiddenFollow.at(h).first;
            const QPointF dd = hiddenFollow.at(h).second;
            if (moved.contains(hi))
                continue;
            if (undo)
                undo->push(new MoveEntityCommand(hi, MyVector(dd.x(), dd.y())));
            else
                hi->move(MyVector(dd.x(), dd.y()));
            moved.insert(hi);
            const QString g = hi->data(HOLE_DATA_GROUP_ID).toString();
            if (!g.isEmpty())
                gids.insert(g + QLatin1Char('|') + QString::number(dd.x(), 'g', 17) + QLatin1Char('|') +
                            QString::number(dd.y(), 'g', 17));
        }
        if (!gids.isEmpty()) {
            const QList<QGraphicsItem *> all = scene->items();
            for (int i = 0; i < all.size(); ++i) {
                CadItem *ci = dynamic_cast<CadItem *>(all.at(i));
                if (!ci || dynamic_cast<HoleItem *>(ci) || moved.contains(ci))
                    continue;
                const QString g = ci->data(HOLE_DATA_GROUP_ID).toString();
                if (g.isEmpty())
                    continue;
                for (QSet<QString>::const_iterator gi = gids.constBegin(); gi != gids.constEnd(); ++gi) {
                    const QStringList parts = gi->split(QLatin1Char('|'));
                    if (parts.size() != 3 || parts.at(0) != g)
                        continue;
                    const MyVector dv(parts.at(1).toDouble(), parts.at(2).toDouble());
                    if (undo)
                        undo->push(new MoveEntityCommand(ci, dv));
                    else
                        ci->move(dv);
                    moved.insert(ci);
                }
            }
        }
    }
    return count;
}

QSet<QGraphicsItem *> ProjectionView::concealedViewHoles(MyGraphicsScene *scene, const QStringList &parts)
{
    // 사용자 보고(2026-12-30): 평면도에 그린 돌기에 구멍을 넣고 그 투상도를 숨긴 뒤 정면·측면도를 옮기면 구멍만 옛 자리에
    //   남음 — 따라갈 구멍을 뷰 선의 범위로 찾는데 숨긴 뷰는 선이 없었음. 숨김 판정(applyConcealedHoles)과 같은 기준으로 찾는다
    QSet<QGraphicsItem *> out;
    if (!scene || parts.isEmpty())
        return out;
    PartPlacement::CacheScope plateCache(scene);        // 읽기만 — 판 모양·구멍 계산을 한 번만
    const QMap<QString, SymbolInfo> &syms = scene->symbolRegistry()->allSymbols();
    QList<QGraphicsItem *> items;                       // 숨긴 뷰가 있을 때만 읽음
    QSet<const QGraphicsItem *> found;
    for (int p = 0; p < parts.size(); ++p) {
        QMap<QString, SymbolInfo>::const_iterator it = syms.constFind(parts.at(p));
        if (it == syms.constEnd())
            continue;
        QSet<QString> ids;                              // 숨긴 뷰 (정면은 숨길 수 없음)
        const QJsonArray views = viewsOf(it.value());
        for (int i = 0; i < views.size(); ++i) {
            const QJsonObject v = views.at(i).toObject();
            if (v.value(QStringLiteral("concealed")).toBool() && v.value(QStringLiteral("kind")).toInt() != Front)
                ids.insert(v.value(QStringLiteral("id")).toString());
        }
        if (ids.isEmpty())
            continue;
        if (items.isEmpty())
            items = scene->items();
        // 판 (합친 부품·회전체 몸체 포함)
        if (PlateView::isPlate(scene, it.key())) {
            const QList<PlateHole> phs = PlateView::holes(scene, it.key());
            for (int h = 0; h < phs.size(); ++h)
                if (phs.at(h).item && ids.contains(phs.at(h).viewId))
                    found.insert(phs.at(h).item);
            continue;
        }
        // 회전체: 측면도 원 안의 구멍 + 보조 투상도(받침대 면)의 구멍
        const QList<SideViewInfo> svs = sideViews(scene, it.key());
        for (int k = 0; k < svs.size(); ++k) {
            if (!svs.at(k).concealed)
                continue;
            for (int i = 0; i < items.size(); ++i) {
                const HoleItem *hi = dynamic_cast<const HoleItem *>(items.at(i));
                if (hi && QLineF(hi->sceneTransform().map(hi->holeData().position.toPointF()), svs.at(k).center).length() <=
                              svs.at(k).rMax + 1e-6)
                    found.insert(hi);
            }
        }
        const QList<AuxHole> ahs = auxHolesOf(scene, it.key());
        for (int h = 0; h < ahs.size(); ++h)
            if (ahs.at(h).item && ids.contains(ahs.at(h).viewId))
                found.insert(ahs.at(h).item);
    }
    if (found.isEmpty())
        return out;
    // 구멍 + 대칭 짝, 그리고 같은 묶음의 중심선
    QSet<QString> gids;
    for (int i = 0; i < items.size(); ++i) {
        HoleItem *hi = dynamic_cast<HoleItem *>(items.at(i));
        if (!hi || !found.contains(hi))
            continue;
        QList<HoleItem *> group = HoleSymLink::partners(hi);
        group << hi;
        for (int g = 0; g < group.size(); ++g) {
            out.insert(group.at(g));
            gids.insert(group.at(g)->data(HOLE_DATA_GROUP_ID).toString());
        }
    }
    gids.remove(QString());
    for (int i = 0; i < items.size() && !gids.isEmpty(); ++i)
        if (gids.contains(items.at(i)->data(HOLE_DATA_GROUP_ID).toString()) && !dynamic_cast<HoleItem *>(items.at(i)) &&
            dynamic_cast<CadItem *>(items.at(i)))
            out.insert(items.at(i));
    return out;
}

int ProjectionView::followPartViewHoles(IAppContext *ctx, MyGraphicsScene *scene, const QStringList &movedParts,
                                        QSet<QGraphicsItem *> &moved, const QPointF &delta)
{
    if (!ctx || !scene || movedParts.isEmpty() || std::hypot(delta.x(), delta.y()) < 1e-12)
        return 0;
    // 옮긴 판의 측면도·평면도 (정면 제외, 숨긴 뷰는 선이 없어 제외) 중 뷰 선이 옮겨지지 않은 것의 범위
    const QMap<QString, SymbolInfo> &syms = scene->symbolRegistry()->allSymbols();
    QSet<QString> ids;
    for (int p = 0; p < movedParts.size(); ++p) {
        QMap<QString, SymbolInfo>::const_iterator it = syms.constFind(movedParts.at(p));
        if (it == syms.constEnd() ||
            (!PlateView::isPlate(scene, it.key()) && it.value().type != QLatin1String("MechRevolve")))
            continue;
        const QJsonArray views = viewsOf(it.value());
        for (int i = 0; i < views.size(); ++i) {
            const QJsonObject v = views.at(i).toObject();
            if (v.value(QStringLiteral("kind")).toInt() != Front)
                ids.insert(v.value(QStringLiteral("id")).toString());
        }
    }
    ids.remove(QString());
    if (ids.isEmpty())
        return 0;
    QHash<QString, QRectF> areas;
    QSet<QString> wholeMoved;                           // 뷰 선까지 함께 옮겼으면 구멍도 사용자가 골랐을 것
    const QList<QGraphicsItem *> all = scene->items();
    for (int i = 0; i < all.size(); ++i) {
        const QString t = all.at(i)->data(MECH_VIEW_ID).toString();
        if (t.isEmpty() || !ids.contains(t))
            continue;
        if (moved.contains(all.at(i)))
            wholeMoved.insert(t);
        const QRectF r = all.at(i)->sceneBoundingRect();
        areas[t] = areas.contains(t) ? areas.value(t).united(r) : r;
    }
    QList<QRectF> boxes;
    for (QHash<QString, QRectF>::const_iterator a = areas.constBegin(); a != areas.constEnd(); ++a)
        if (!wholeMoved.contains(a.key()))
            boxes << a.value().adjusted(-0.5, -0.5, 0.5, 0.5);
    if (boxes.isEmpty())
        return 0;
    // 회전체 측면도 반쪽 보기에서 숨는 쪽 구멍 (뷰 선 범위 밖)
    const QSet<QGraphicsItem *> halfHidden =
        HalfView::hiddenOf(scene, QStringList((ids - wholeMoved).values()));
    // 그 범위 안의 구멍 (숨긴 것 포함) + 대칭 짝 (반쪽 보기 숨는 쪽은 뷰 선 범위 밖)
    QList<HoleItem *> holes;
    QSet<HoleItem *> seen;
    for (int i = 0; i < all.size(); ++i) {
        HoleItem *hi = dynamic_cast<HoleItem *>(all.at(i));
        if (!hi || moved.contains(hi) || seen.contains(hi))
            continue;
        const QPointF c = hi->sceneTransform().map(hi->holeData().position.toPointF());
        bool in = halfHidden.contains(hi);
        for (int b = 0; b < boxes.size() && !in; ++b)
            in = boxes.at(b).contains(c);
        if (!in)
            continue;
        holes << hi;
        seen.insert(hi);
        const QList<HoleItem *> mates = HoleSymLink::partners(hi);
        for (int m = 0; m < mates.size(); ++m)
            if (!moved.contains(mates.at(m)) && !seen.contains(mates.at(m))) {
                holes << mates.at(m);
                seen.insert(mates.at(m));
            }
    }
    if (holes.isEmpty())
        return 0;
    QUndoStack *undo = ctx->undoStack();
    const MyVector dv(delta.x(), delta.y());
    QSet<QString> gids;
    for (int h = 0; h < holes.size(); ++h) {
        if (undo)
            undo->push(new MoveEntityCommand(holes.at(h), dv));
        else
            holes.at(h)->move(dv);
        moved.insert(holes.at(h));
        const QString g = holes.at(h)->data(HOLE_DATA_GROUP_ID).toString();
        if (!g.isEmpty())
            gids.insert(g);
    }
    // 구멍과 함께 만든 중심선
    for (int i = 0; i < all.size(); ++i) {
        CadItem *ci = dynamic_cast<CadItem *>(all.at(i));
        if (!ci || dynamic_cast<HoleItem *>(ci) || moved.contains(ci) || !gids.contains(ci->data(HOLE_DATA_GROUP_ID).toString()))
            continue;
        if (undo)
            undo->push(new MoveEntityCommand(ci, dv));
        else
            ci->move(dv);
        moved.insert(ci);
    }
    return int(holes.size());
}
