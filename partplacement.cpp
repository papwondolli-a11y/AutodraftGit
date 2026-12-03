#include "partplacement.h"

#include <QTransform>
#include "booltool.h"
#include "cylinderpart.h"
#include "extrudefeature.h"
#include "projectionview.h"
#include "abstracttool.h"
#include "cadcommands.h"
#include "caditem.h"
#include "commanddock.h"
#include "deepgroovebearingdata.h"
#include "deepgroovebearingtool.h"
#include "drawingsettingscommand.h"
#include "entityfactory.h"
#include "holeitem.h"
#include "plateview.h"
#include "iappcontext.h"
#include "layer.h"
#include "layermanager.h"
#include "mechmodel3d.h"
#include "mechpartdata.h"
#include "mechparttag.h"
#include "mygraphicsscene.h"
#include "myvector.h"
#include "revolveprofile.h"
#include "scenesymbolregistry.h"
#include "sectionviewtool.h"
#include "shaftbuilder.h"
#include "shaftdata.h"
#include "tooldefaults.h"

#include <QAction>
#include <QCursor>
#include <QGraphicsItem>
#include <QGraphicsView>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QUndoStack>
#include <limits>
#include <QtMath>
#include <algorithm>
#include <cmath>
#include <limits>

namespace {
const char *const kType = "MechPlacement";
const char *const kTagPrefix = "place:";
const char *const kAssemblyLayer = "조립";   // 배치 선 레이어 (없으면 만듦)
const double kAxisTol = 1e-3;                 // 같은 축선으로 보는 Y 차이
const double kEps = 1e-6;

// ── 계산 캐시 (속도) ──────────────────────────────────────────────────────
//   배치 한 번(하우징 갱신)에 하우징 구멍 계산이 투상도·단면 외형 다시 그리기마다 여러 번 불린다.
//   그때마다 하우징 단면 합치기(QPainterPath::united)·모든 배치의 부품 단면 만들기를 반복하면 느리므로,
//   CalcCacheScope 가 살아 있는 동안(그 사이 배치·하우징은 바뀌지 않음)은 처음 계산한 결과를 다시 쓴다.
int g_cacheDepth = 0;                       // 0 이면 캐시를 쓰지 않음
MyGraphicsScene *g_cacheScene = nullptr;    // 캐시를 만든 도면
int g_cacheGen = 0;                         // 범위 번호 (가장 바깥 범위가 시작될 때마다 +1)
void clearCalcCache();                      // 아래(구조체 정의 뒤)에서 정의

// 캐시 범위 (중첩 가능 — 가장 바깥 범위가 끝날 때 캐시를 비움)
class CalcCacheScope {
public:
    explicit CalcCacheScope(MyGraphicsScene *scene)
    {
        if (g_cacheDepth == 0) {
            clearCalcCache();
            g_cacheScene = scene;
            ++g_cacheGen;
        }
        ++g_cacheDepth;
    }
    ~CalcCacheScope()
    {
        if (--g_cacheDepth == 0) {
            clearCalcCache();
            g_cacheScene = nullptr;
        }
    }
};
// 지금 이 도면에 캐시를 써도 되나
bool cacheOn(MyGraphicsScene *scene)
{
    return g_cacheDepth > 0 && g_cacheScene == scene;
}

// 배치할 수 있는 원본 종류인가
bool placeableType(const QString &type)
{
    return type == QLatin1String("MechShaft") || type == QLatin1String("MechDeepGrooveBearing") ||
           type == QLatin1String("MechRevolve");
}

// 원본 축의 파라미터 (없으면 false)
bool shaftParams(MyGraphicsScene *scene, const QString &uuid, ShaftParams &out)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(uuid))
        return false;
    const SymbolInfo info = scene->symbolRegistry()->symbolInfo(uuid);
    if (info.type != QLatin1String("MechShaft"))
        return false;
    out = ShaftParams::fromJsonString(info.props.value(QStringLiteral("Params")).toString(), ShaftParams::sample());
    return out.totalLength() > 1e-9;
}

// ── 판형 부품 틀 (2026-12-02) ─────────────────────────────────────────────
//   단독 돌출 판(합친 부품이면 묶음 A + 합친 판 B 들)을 정면 외곽 상자로 다룬다.

// 판 기록 → 배치 원본 판(합쳐진 판 B 면 묶음 A). 배치할 수 없는 판(돌기·파내기·R 조각)이면 빈 문자열
QString prismSourceOf(MyGraphicsScene *scene, const QString &uuid)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(uuid))
        return QString();
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    QString a = uuid;
    const QString into = reg->symbolInfo(uuid).props.value(QStringLiteral("BoolInto")).toString();
    if (!into.isEmpty() && reg->hasSymbol(into))
        a = into;
    if (reg->symbolInfo(a).type != QLatin1String("MechExtrude"))
        return QString();
    ExtrudeInfo ei;
    if (!ExtrudeFeature::resolve(scene, a, ei) || ei.rings.isEmpty())
        return QString();
    if (!ei.standalone || ei.cut || ei.plateBoss || ei.plateFront || ei.edgeFillet || ei.filletFront || ei.filletPath)
        return QString();
    return a;
}

struct PrismFrame {
    QString a;              // 묶음 A (배치 원본)
    QStringList members;    // A + 합쳐진 판 B 들
    QPainterPath shape;     // 정면 모양 (A + 합침 B)
    QRectF box;             // 정면 외곽 상자 (Y 위 + : top() = 아래 변)
    double z0 = 0.0, z1 = 0.0;   // 묶음 전체 깊이
};

bool prismFrame(MyGraphicsScene *scene, const QString &uuid, PrismFrame &out)
{
    out = PrismFrame();
    out.a = prismSourceOf(scene, uuid);
    if (out.a.isEmpty())
        return false;
    ExtrudeInfo ei;
    if (!ExtrudeFeature::resolve(scene, out.a, ei))
        return false;
    out.members << out.a;
    out.shape = ExtrudeFeature::ringsPath(ei.rings);
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechExtrude") ||
            it.value().props.value(QStringLiteral("BoolInto")).toString() != out.a)
            continue;
        out.members << it.key();
        ExtrudeInfo bi;
        if (ExtrudeFeature::resolve(scene, it.key(), bi) && bi.boolRole == ExtrudeInfo::BoolMerged && !bi.rings.isEmpty())
            out.shape = out.shape.united(ExtrudeFeature::ringsPath(bi.rings));
    }
    out.box = out.shape.boundingRect();
    if (!(out.box.width() > 1e-9 && out.box.height() > 1e-9))
        return false;
    out.z0 = ei.x0;
    out.z1 = ei.x1;
    ExtrudeFeature::groupZRange(scene, out.a, out.z0, out.z1);
    return true;
}

// 원본 판 묶음의 왼쪽 아래 꼭짓점 (부품 틀 기준점)
QPointF prismLeftBottom(const PrismFrame &f)
{
    return QPointF(f.box.left(), f.box.top());
}

// ── 부품 틀 (조립 3단계) ──────────────────────────────────────────────────
//   원본(축·베어링·단면 회전체)의 회전 단면 고리 (x, r) 를 왼쪽 끝 = 0 이 되게 옮긴 것 + 원본 도면의 왼쪽 끝 점 + 길이.
//   MechModel3D::revolveSection 을 그대로 써서 3D·투상도와 같은 단면 (축: 단·모따기, 베어링: 내륜·외륜, 회전체: 해칭 단면).
struct SourceProfile {
    QString type;
    QList<RevolveLoop> loops;   // x ∈ [0, L] (왼쪽 끝 = 0), r ≥ 0
    QPointF left;               // 원본 도면에서 왼쪽 끝 축 위 점
    double L = 0.0;
};

bool sourceProfile(MyGraphicsScene *scene, const QString &uuid, SourceProfile &out, QString *why = nullptr)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(uuid))
        return false;
    out.type = scene->symbolRegistry()->symbolInfo(uuid).type;
    if (!placeableType(out.type)) {
        if (why)
            *why = QStringLiteral("축·베어링·단면 회전체만 배치할 수 있습니다.");
        return false;
    }
    QPointF o;
    double angleDeg = 0.0;
    QString nm;
    if (!MechModel3D::revolveSection(scene, uuid, out.loops, o, angleDeg, nm) || out.loops.isEmpty()) {
        if (why)
            *why = QStringLiteral("부품 단면을 읽지 못했습니다.");
        return false;
    }
    // 수평 축만 (0° 또는 180°): 180° 면 축 방향 x 를 뒤집어 도면 왼쪽 → 오른쪽 순서로
    const double a = qDegreesToRadians(angleDeg);
    if (std::fabs(std::sin(a)) > 1e-3) {
        if (why)
            *why = QStringLiteral("축이 수평인 부품만 배치할 수 있습니다 (지금 %1°).").arg(angleDeg, 0, 'f', 1);
        return false;
    }
    const double sg = std::cos(a) > 0.0 ? 1.0 : -1.0;
    double x0 = std::numeric_limits<double>::max(), x1 = -std::numeric_limits<double>::max();
    for (int i = 0; i < out.loops.size(); ++i)
        for (int k = 0; k < out.loops.at(i).pts.size(); ++k) {
            const double x = sg * out.loops.at(i).pts.at(k).x();
            x0 = std::min(x0, x);
            x1 = std::max(x1, x);
        }
    if (!(x1 - x0 > 1e-9))
        return false;
    for (int i = 0; i < out.loops.size(); ++i)
        for (int k = 0; k < out.loops[i].pts.size(); ++k) {
            QPointF &p = out.loops[i].pts[k];
            p = QPointF(sg * p.x() - x0, std::fabs(p.y()));
        }
    out.left = QPointF(o.x() + x0, o.y());
    out.L = x1 - x0;
    return true;
}

// 부품 단면의 지름 구간 [u, v] (부품 좌표 x) 에서 가장 큰 반지름 (구멍 고리 제외)
double maxRadiusIn(const QList<RevolveLoop> &loops, double u, double v)
{
    double best = 0.0;
    for (int i = 0; i < loops.size(); ++i) {
        if (loops.at(i).hole)
            continue;
        const QPolygonF &g = loops.at(i).pts;
        for (int k = 0; k < g.size(); ++k) {
            const QPointF p = g.at(k), q = g.at((k + 1) % g.size());
            const double lo = std::min(p.x(), q.x()), hi = std::max(p.x(), q.x());
            if (hi - lo < 1e-12) {                       // 세로 변 (턱 면): 구간 안쪽에 있을 때만
                if (p.x() > u + 1e-9 && p.x() < v - 1e-9)
                    best = std::max(best, std::max(p.y(), q.y()));
                continue;
            }
            const double c0 = std::max(lo, u), c1 = std::min(hi, v);
            if (c1 - c0 < 1e-12)
                continue;
            // 변을 [c0, c1] 로 잘라 양 끝 반지름 (직선이라 끝점이 최대)
            for (int e = 0; e < 2; ++e) {
                const double x = e == 0 ? c0 : c1;
                const double t = (x - p.x()) / (q.x() - p.x());
                best = std::max(best, p.y() + t * (q.y() - p.y()));
            }
        }
    }
    return best;
}

// 부품 단면의 턱 면 (세로 변의 x) + 양 끝 — 부품 좌표
QList<double> profileFaces(const SourceProfile &sp)
{
    QList<double> xs;
    xs << 0.0 << sp.L;
    for (int i = 0; i < sp.loops.size(); ++i) {
        const QPolygonF &g = sp.loops.at(i).pts;
        for (int k = 0; k < g.size(); ++k) {
            const QPointF p = g.at(k), q = g.at((k + 1) % g.size());
            if (std::fabs(p.x() - q.x()) < 1e-9 && std::fabs(p.y() - q.y()) > 1e-6)
                xs << p.x();
        }
    }
    std::sort(xs.begin(), xs.end());
    QList<double> out;
    for (int i = 0; i < xs.size(); ++i)
        if (out.isEmpty() || xs.at(i) - out.last() > kEps)
            out << xs.at(i);
    return out;
}

// 부품 좌표 x → 도면 X (뒤집기면 길이 안에서 반전)
double toDrawingX(double x, double ox, double L, bool flip)
{
    return flip ? ox + L - x : ox + x;
}

// 단면 회전체 모양 (위·아래 대칭) — origin = 왼쪽 끝 중심. 구멍 고리는 뺀다
QPainterPath revolveShape(const SourceProfile &sp, const QPointF &origin, bool flip)
{
    QPainterPath solid, holes;
    for (int i = 0; i < sp.loops.size(); ++i) {
        for (int sg = -1; sg <= 1; sg += 2) {
            QPolygonF poly;
            const QPolygonF &g = sp.loops.at(i).pts;
            for (int k = 0; k < g.size(); ++k)
                poly << QPointF(toDrawingX(g.at(k).x(), origin.x(), sp.L, flip), origin.y() + sg * g.at(k).y());
            QPainterPath p;
            p.addPolygon(poly);
            p.closeSubpath();
            if (sp.loops.at(i).hole)
                holes = holes.united(p);
            else
                solid = solid.united(p);
        }
    }
    if (!holes.isEmpty())
        solid = solid.subtracted(holes);
    return solid.simplified();
}

// 축선에서 깊이 dz 떨어진 평면으로 자른 회전체 단면 (부품 좌표 x, 반폭 w = √(r² − dz²)) — 2026-12-03 회전체 배치 합치기.
//   반지름이 변하는 변(모따기·테이퍼)은 잘게 나눠 곡선을 따른다. |dz| 보다 가는 곳은 w = 0 (그 깊이에선 재료 없음)
SourceProfile slicedProfile(const SourceProfile &sp, double dz)
{
    SourceProfile out = sp;
    const double d2 = dz * dz;
    for (int i = 0; i < out.loops.size(); ++i) {
        const QPolygonF &g = sp.loops.at(i).pts;
        QPolygonF ng;
        for (int k = 0; k < g.size(); ++k) {
            const QPointF p = g.at(k), q = g.at((k + 1) % g.size());
            const int n = (std::fabs(p.y() - q.y()) > 1e-9 && std::fabs(dz) > 1e-9) ? 8 : 1;
            for (int t = 0; t < n; ++t) {
                const QPointF m = p + (q - p) * (double(t) / n);
                ng << QPointF(m.x(), std::sqrt(std::max(0.0, m.y() * m.y() - d2)));
            }
        }
        out.loops[i].pts = ng;
    }
    return out;
}

// 좌우 반전 (축 길이 범위 [ox, ox+L] 안에서): x' = 2·cx − x, cx = ox + L/2
struct Mirror {
    bool on = false;
    double cx = 0.0;
    QPointF p(const QPointF &q) const { return on ? QPointF(2.0 * cx - q.x(), q.y()) : q; }
    MyVector v(const MyVector &q) const { return on ? MyVector(2.0 * cx - q.x, q.y) : q; }
    QLineF l(const QLineF &q) const { return QLineF(p(q.p1()), p(q.p2())); }
};

// 배치 선 하나를 도면에 넣는다 (레이어·태그·undo)
void addTagged(IAppContext *ctx, MyGraphicsScene *scene, QGraphicsItem *item, const QString &layer, const QString &tag)
{
    if (!item)
        return;
    if (CadItem *ci = dynamic_cast<CadItem *>(item))
        ci->setLayerName(layer);
    item->setData(MECH_VIEW_ID, tag);   // 자동 생성 선 — 공간 찾기·스케치 판정에서 빠지고, 다시 그릴 때 지워짐
    item->setParentItem(scene->getLayerRoot(layer));
    if (item->scene() == scene)
        scene->removeItem(item);
    if (ctx->undoStack())
        ctx->undoStack()->push(new AddEntityCommand(scene, item));
    else
        scene->addItem(item);
}

// 그리기에 쓰는 레이어·펜
struct DrawKit {
    QString body, center, hatch;
    QPen bodyPen, thinPen, centerPen, hatchPen;
};

DrawKit drawKit(IAppContext *ctx, MyGraphicsScene *scene)
{
    DrawKit k;
    // 레이어: 외형 = "조립"(없으면 만듦), 중심선 = 도면 설정 중심선 레이어(없으면 "조립"),
    //         해칭 = 해칭 도구 설정 레이어(없으면 "조립")
    if (ctx->layerManager() && !ctx->layerManager()->getLayer(QString::fromUtf8(kAssemblyLayer))) {
        Layer layer(QString::fromUtf8(kAssemblyLayer), QColor(93, 173, 226), 0.35, QStringLiteral("Continuous"),
                    false, true, true, false);
        ctx->layerManager()->addLayer(layer);
    }
    k.body = QString::fromUtf8(kAssemblyLayer);
    k.center = DrawingSettingsCommand::s_centerLineLayer;
    if (k.center.isEmpty() || !ctx->layerManager() || !ctx->layerManager()->getLayer(k.center))
        k.center = k.body;
    k.hatch = ToolDefaults("Hatch", scene).getString(QStringLiteral("Layer"), QString());
    if (k.hatch.isEmpty() || !ctx->layerManager() || !ctx->layerManager()->getLayer(k.hatch))
        k.hatch = k.body;
    k.bodyPen = AbstractTool::layerPenFor(ctx, k.body);
    k.thinPen = k.bodyPen;
    k.thinPen.setWidthF(std::max(0.09, k.bodyPen.widthF() * 0.5));
    k.centerPen = AbstractTool::layerPenFor(ctx, k.center);
    k.hatchPen = AbstractTool::layerPenFor(ctx, k.hatch);
    return k;
}

// 축 배치 선 (외형·단 경계·키홈·나사 골지름·중심선)
void drawShaft(IAppContext *ctx, MyGraphicsScene *scene, const DrawKit &k, const QString &tag,
               const ShaftParams &params, const QPointF &origin, bool flip)
{
    const ShaftGeometry geo = ShaftBuilder::build(params, origin);
    Mirror mr;
    mr.on = flip;
    mr.cx = origin.x() + params.totalLength() * 0.5;
    EntityFactory *ef = ctx->entityFactory();
    std::vector<MyVector> outline;
    for (size_t i = 0; i < geo.outline.size(); ++i)
        outline.push_back(mr.v(geo.outline[i]));
    addTagged(ctx, scene, ef->createPolyline(outline, true, k.bodyPen), k.body, tag);
    for (int i = 0; i < geo.edgeLines.size(); ++i)
        addTagged(ctx, scene, ef->createLine(mr.l(geo.edgeLines.at(i)), k.bodyPen), k.body, tag);
    for (int i = 0; i < geo.keyways.size(); ++i) {
        std::vector<MyVector> pts;
        for (size_t j = 0; j < geo.keyways.at(i).pts.size(); ++j)
            pts.push_back(mr.v(geo.keyways.at(i).pts[j]));
        std::vector<double> bulges = geo.keyways.at(i).bulges;
        if (mr.on)
            for (size_t j = 0; j < bulges.size(); ++j)
                bulges[j] = -bulges[j];             // 좌우 반전하면 호 방향이 뒤집힘
        addTagged(ctx, scene, ef->createPolyline(pts, geo.keyways.at(i).closed, k.bodyPen, bulges), k.body, tag);
    }
    for (int i = 0; i < geo.threadLines.size(); ++i)
        addTagged(ctx, scene, ef->createLine(mr.l(geo.threadLines.at(i)), k.thinPen), k.body, tag);
    // 상단/하단 키홈의 부분 단면 경계 파단선(물결)
    for (int i = 0; i < geo.breakLines.size(); ++i) {
        std::vector<MyVector> pts;
        for (size_t j = 0; j < geo.breakLines.at(i).pts.size(); ++j)
            pts.push_back(mr.v(geo.breakLines.at(i).pts[j]));
        addTagged(ctx, scene, ef->createPolyline(pts, false, k.bodyPen), k.body, tag);
    }
    // 상단/하단 키홈의 부분 단면 해칭 (좌우 반전이면 cx 기준으로 뒤집는다)
    if (!geo.hatchPaths.isEmpty()) {
        QTransform t;
        if (mr.on) t = QTransform(-1.0, 0.0, 0.0, 1.0, 2.0 * mr.cx, 0.0);
        // 해칭 축척: "그리기" 탭 해칭 툴에 설정된 축척을 따른다 (없으면 1.0)
        const double hatchScale = ToolDefaults("Hatch", scene).getDouble("Scale", 1.0);
        for (int i = 0; i < geo.hatchPaths.size(); ++i)
            addTagged(ctx, scene, ef->createHatch(t.map(geo.hatchPaths.at(i)), QStringLiteral("ANSI31"), hatchScale, 0.0,
                                                  k.hatchPen),
                      k.hatch, tag);
    }
    if (geo.hasCenterLine)
        addTagged(ctx, scene, ef->createLine(mr.l(geo.centerLine), k.centerPen), k.center, tag);
}

// 베어링 배치 선 — 베어링 도구와 같은 단면(내륜·외륜 외형, 볼, 볼받침선, 해칭, 좌우 면 연결선, 중심선). 치수는 없음
void drawBearing(IAppContext *ctx, MyGraphicsScene *scene, const DrawKit &k, const QString &tag,
                 const SymbolInfo &src, const QPointF &origin, double L)
{
    DeepGrooveBearingParams p;
    p.name = src.props.value(QStringLiteral("Name")).toString();
    p.d = src.props.value(QStringLiteral("d")).toDouble();
    p.D = src.props.value(QStringLiteral("D")).toDouble();
    p.B = src.props.value(QStringLiteral("B")).toDouble();
    p.r = src.props.value(QStringLiteral("r")).toDouble();
    p.drawDims = false;
    const BearingGeometry g = DeepGrooveBearingTool::build(p, origin + QPointF(L * 0.5, 0.0));   // 베어링 중심
    EntityFactory *ef = ctx->entityFactory();
    const BearingHalfShape *halves[2] = {&g.upper, &g.lower};
    for (int i = 0; i < 2; ++i) {
        const BearingHalfShape &h = *halves[i];
        addTagged(ctx, scene, ef->createPolyline(h.outline, true, k.bodyPen, h.bulges), k.body, tag);
        addTagged(ctx, scene, ef->createCircle(h.ballCenter, h.ballRadius, k.bodyPen), k.body, tag);
        for (int s = 0; s < h.seatLines.size(); ++s)
            addTagged(ctx, scene, ef->createLine(h.seatLines.at(s), k.bodyPen), k.body, tag);
        addTagged(ctx, scene, ef->createLine(h.crossH, k.centerPen), k.center, tag);
        addTagged(ctx, scene, ef->createLine(h.crossV, k.centerPen), k.center, tag);
        addTagged(ctx, scene,
                  ef->createHatch(h.hatchPath, QStringLiteral("ANSI31"),
                                  DeepGrooveBearingTable::autoHatchScale(p.d, p.D), 0.0, k.hatchPen),
                  k.hatch, tag);
    }
    for (int i = 0; i < g.connLines.size(); ++i)
        addTagged(ctx, scene, ef->createLine(g.connLines.at(i), k.bodyPen), k.body, tag);
    if (g.hasCenterLine)
        addTagged(ctx, scene, ef->createLine(g.centerLine, k.centerPen), k.center, tag);
}

// 단면 회전체(커버 등) 배치 선 — 위·아래 대칭 단면 외형 + 해칭(반대 방향 90°, 이웃 부품과 구별) + 중심선
//   chamfer >= 0 이면 원기둥 외형선 표시 (2026-12-03): 축처럼 해칭 없이, 양 끝 모따기 자리에 가로선 (단면에서 자르지 않는 부품)
void drawRevolve(IAppContext *ctx, MyGraphicsScene *scene, const DrawKit &k, const QString &tag,
                 const SourceProfile &sp, const QPointF &origin, bool flip, double chamfer = -1.0)
{
    const QPainterPath shape = revolveShape(sp, origin, flip);
    if (shape.isEmpty())
        return;
    EntityFactory *ef = ctx->entityFactory();
    const QList<QPolygonF> rings = shape.toSubpathPolygons();
    for (int i = 0; i < rings.size(); ++i) {
        std::vector<MyVector> pts;
        QPolygonF g = rings.at(i);
        if (g.size() > 1 && g.first() == g.last())
            g.removeLast();
        for (int j = 0; j < g.size(); ++j)
            pts.push_back(MyVector(g.at(j).x(), g.at(j).y()));
        if (pts.size() >= 3)
            addTagged(ctx, scene, ef->createPolyline(pts, true, k.bodyPen), k.body, tag);
    }
    double rMax = 0.0;
    for (int i = 0; i < sp.loops.size(); ++i)
        for (int j = 0; j < sp.loops.at(i).pts.size(); ++j)
            rMax = std::max(rMax, sp.loops.at(i).pts.at(j).y());
    if (chamfer >= 0.0) {
        // 원기둥 외형선: 모따기 자리 가로선 (모따기 없으면 없음)
        if (chamfer > 1e-9)
            for (int e = 0; e < 2; ++e) {
                const double x = origin.x() + (e == 0 ? chamfer : sp.L - chamfer);
                addTagged(ctx, scene, ef->createLine(QLineF(x, origin.y() - rMax, x, origin.y() + rMax), k.bodyPen), k.body,
                          tag);
            }
    } else {
        addTagged(ctx, scene,
                  ef->createHatch(shape, QStringLiteral("ANSI31"), DeepGrooveBearingTable::autoHatchScale(0.0, rMax * 2.0),
                                  90.0, k.hatchPen),
                  k.hatch, tag);
    }
    const double ext = std::max(2.0, sp.L * 0.1);
    addTagged(ctx, scene,
              ef->createLine(QLineF(origin.x() - ext, origin.y(), origin.x() + sp.L + ext, origin.y()), k.centerPen),
              k.center, tag);
}

// 판 부품 배치가 하우징 단면(절단면)에 잘리는가 — 그러면 배치 선에 해칭 (아래 하우징 계산 뒤에서 정의)
//   zCut = 그 절단면 깊이 (구멍 자리를 해칭에서 뺄 때 씀)
bool prismSectioned(MyGraphicsScene *scene, const PrismFrame &f, const QRectF &placedBox, double *zCut = nullptr);

// 판 부품의 원본 정면 선: 외곽 상자 안에 통째로 들어가는 보이는 도형 (선·원·호·폴리선·스플라인·타원·구멍).
//   해칭·글자·치수는 빼고, 다른 부품의 투상도·배치 선도 뺀다 (스케치선을 끈 합친 부품의 결과 외형 "boolout:<A>" 은 포함)
QList<CadItem *> prismSourceItems(MyGraphicsScene *scene, const PrismFrame &f)
{
    QList<CadItem *> out;
    const double tol = std::max(0.05, 1e-3 * std::max(f.box.width(), f.box.height()));
    const QRectF area = f.box.adjusted(-tol, -tol, tol, tol);
    const QString outTag = QStringLiteral("boolout:") + f.a;
    const QList<QGraphicsItem *> items = scene->items(area, Qt::IntersectsItemBoundingRect);
    for (int i = 0; i < items.size(); ++i) {
        QGraphicsItem *it = items.at(i);
        CadItem *ci = dynamic_cast<CadItem *>(it);
        if (!ci || !it->isVisible() || !ci->getEntityData())
            continue;
        const QString view = it->data(MECH_VIEW_ID).toString();
        if (!view.isEmpty() && view != outTag)
            continue;                                   // 다른 투상도·배치 선
        const QString pid = it->data(MECH_DATA_PART_ID).toString();
        if (!pid.isEmpty() && !f.members.contains(pid))
            continue;                                   // 다른 기계 부품(축 외형 등)
        const EntityType t = ci->getEntityData()->type();
        if (t != EntityType::Line && t != EntityType::Circle && t != EntityType::Arc && t != EntityType::Polyline &&
            t != EntityType::Spline && t != EntityType::Hole && t != EntityType::Ellipse)
            continue;
        if (!area.contains(it->sceneTransform().map(ci->geometryPath()).boundingRect()))
            continue;                                   // 상자 밖으로 나가는 선 (다른 그림)
        out << ci;
    }
    return out;
}

// 판 부품 배치 선 — 원본 정면 선 복제(뒤집기 = 상자 가운데 세로선 기준 대칭) + 옮김. 구멍은 원·중심선으로.
//   레이어: 중심선 레이어 선은 중심선, 나머지는 "조립". 숨은선 등 선 모양(대시)은 원본을 따름
//   mode: 0 = 보통, 1 = 부품 합치기로 판에 합친 배치를 "조립 선으로 남김"(점선, 해칭 없음),
//         2 = 합친 배치를 "하우징 외형에 흡수"(외곽 선 없이 구멍 원·중심선만 — 구멍은 부품 형상)
void drawPrism(IAppContext *ctx, MyGraphicsScene *scene, const DrawKit &k, const QString &tag, const PrismFrame &f,
               const QPointF &origin, bool flip, int mode = 0)
{
    const bool merged = mode != 0;
    const QPointF bl = prismLeftBottom(f);
    const double cx = bl.x() + f.box.width() * 0.5;
    const MyVector delta(origin.x() - bl.x(), origin.y() - bl.y());
    EntityFactory *ef = ctx->entityFactory();
    // 원본 좌표 → 놓은 자리 (점)
    QTransform tr;
    tr.translate(delta.x, delta.y);
    if (flip)
        tr = QTransform(-1.0, 0.0, 0.0, 1.0, 2.0 * cx, 0.0) * tr;
    const QList<CadItem *> src = prismSourceItems(scene, f);
    for (int i = 0; i < src.size(); ++i) {
        const CadItem *s = src.at(i);
        if (const HoleItem *h = dynamic_cast<const HoleItem *>(s)) {
            // 구멍: 원(드릴·카운터보어·카운터싱크) + 나사 바깥지름(가는 선) + 중심선
            const MyHole &d = h->holeData();
            const QPointF c = tr.map(QPointF(d.position.x, d.position.y));
            addTagged(ctx, scene, ef->createCircle(c, d.diameter * 0.5, k.bodyPen), k.body, tag);
            if (d.isThreaded && d.threadMajorRadius() > d.diameter * 0.5 + 1e-9)
                addTagged(ctx, scene, ef->createCircle(c, d.threadMajorRadius(), k.thinPen), k.body, tag);
            if (d.hasCounterbore && d.cbDiameter > d.diameter)
                addTagged(ctx, scene, ef->createCircle(c, d.cbDiameter * 0.5, k.bodyPen), k.body, tag);
            if (d.hasCountersink && d.csDiameter > d.diameter)
                addTagged(ctx, scene, ef->createCircle(c, d.csDiameter * 0.5, k.bodyPen), k.body, tag);
            if (d.showCenterLine) {
                const double e = d.outerRadius() * 1.25;
                addTagged(ctx, scene, ef->createLine(QLineF(c.x() - e, c.y(), c.x() + e, c.y()), k.centerPen), k.center, tag);
                addTagged(ctx, scene, ef->createLine(QLineF(c.x(), c.y() - e, c.x(), c.y() + e), k.centerPen), k.center, tag);
            }
            continue;
        }
        if (mode == 2)
            continue;                                   // 흡수: 외곽·안쪽 선은 하우징 외형이 그림 (구멍만 위에서 그림)
        CadItem *c = s->clone();
        if (!c)
            continue;
        c->setData(MECH_DATA_PART_ID, QVariant());      // 원본 부품 표지·돌출 표지는 옮기지 않음
        c->setData(MECH_EXTRUDE_ID, QVariant());
        if (flip)
            c->mirror(MyVector(cx, 0.0), MyVector(cx, 1.0));
        c->move(delta);
        const bool center = !k.center.isEmpty() && k.center != k.body && s->layerName() == k.center;
        QPen pen = center ? k.centerPen : k.bodyPen;
        if (!center && s->pen().style() != Qt::SolidLine)
            pen.setStyle(s->pen().style());             // 숨은선 등
        if (merged && !center)
            pen.setStyle(Qt::DashLine);                 // 합친 배치의 남긴 선
        c->setPen(pen);
        addTagged(ctx, scene, c, center ? k.center : k.body, tag);
    }
    if (src.isEmpty() && mode != 2) {
        // 원본 선을 못 찾으면(숨긴 레이어 등) 정면 모양 외곽만
        const QList<QPolygonF> rings = tr.map(f.shape).toSubpathPolygons();
        for (int r = 0; r < rings.size(); ++r) {
            QPolygonF g = rings.at(r);
            if (g.size() > 1 && g.first() == g.last())
                g.removeLast();
            std::vector<MyVector> pts;
            for (int j = 0; j < g.size(); ++j)
                pts.push_back(MyVector(g.at(j).x(), g.at(j).y()));
            if (pts.size() >= 3)
                addTagged(ctx, scene, ef->createPolyline(pts, true, k.bodyPen), k.body, tag);
        }
    }
    // 하우징 절단면에 잘리면 단면 해칭 (하우징과 구별되게 반대 방향 90°)
    const QRectF placed(origin.x(), origin.y(), f.box.width(), f.box.height());
    double zCut = 0.0;
    if (!merged && prismSectioned(scene, f, placed, &zCut)) {
        // 절단면에 걸리는 구멍(Z 방향, 앞면 z1 에서 파고듦) 자리는 빈 곳 — 관통·절단면까지 닿는 막힌 구멍·카운터보어
        QPainterPath holes;
        for (int i = 0; i < src.size(); ++i) {
            const HoleItem *h = dynamic_cast<const HoleItem *>(src.at(i));
            if (!h)
                continue;
            const MyHole &d = h->holeData();
            double r = 0.0;
            if (d.throughHole || f.z1 - d.depth < zCut)
                r = d.diameter * 0.5;
            if (d.hasCounterbore && f.z1 - d.cbDepth < zCut)
                r = std::max(r, d.cbDiameter * 0.5);
            if (r > 1e-9) {
                QPainterPath c;
                c.addEllipse(QPointF(d.position.x, d.position.y), r, r);
                holes = holes.united(c);
            }
        }
        QPainterPath shape = f.shape;
        if (!holes.isEmpty())
            shape = shape.subtracted(holes);
        shape = tr.map(shape);
        addTagged(ctx, scene,
                  ef->createHatch(shape, QStringLiteral("ANSI31"),
                                  DeepGrooveBearingTable::autoHatchScale(0.0, std::max(f.box.width(), f.box.height())),
                                  90.0, k.hatchPen),
                  k.hatch, tag);
    }
}

// 배치 선 그리기 (기존 선은 지운 뒤 호출)
void drawPlacement(IAppContext *ctx, MyGraphicsScene *scene, const QString &uuid)
{
    if (!ctx || !scene || !ctx->entityFactory() || !scene->symbolRegistry()->hasSymbol(uuid))
        return;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const SymbolInfo info = reg->symbolInfo(uuid);
    const QString srcId = info.props.value(QStringLiteral("Source")).toString();
    if (!reg->hasSymbol(srcId))
        return;
    const SymbolInfo src = reg->symbolInfo(srcId);
    const QPointF origin(info.props.value(QStringLiteral("ox")).toDouble(), info.props.value(QStringLiteral("oy")).toDouble());
    const bool flip = info.props.value(QStringLiteral("Flip")).toBool();
    const QString tag = PartPlacement::tagOf(uuid);

    if (src.type == QLatin1String("MechExtrude")) {     // 판형 부품
        // 부품 합치기로 판에 합친 배치: 기본은 선 없음(그 판 외형에 흡수), "조립 선으로 남김"이면 점선
        const QString into = info.props.value(QStringLiteral("BoolInto")).toString();
        const bool merged = !into.isEmpty() && reg->hasSymbol(into);
        int op = ExtrudeFeature::BoolUnion;
        if (merged)
            PartPlacement::boolTargetOf(scene, uuid, &op);
        const bool keep = info.props.value(QStringLiteral("BoolKeepLines")).toBool();
        if (merged && !keep && op != ExtrudeFeature::BoolUnion)
            return;                                     // 빼기로 흡수: 빈 자리는 하우징 외형이 그림
        PrismFrame f;
        if (prismFrame(scene, srcId, f))
            drawPrism(ctx, scene, drawKit(ctx, scene), tag, f, origin, flip, merged ? (keep ? 1 : 2) : 0);
        return;
    }
    // 부품 합치기로 판에 합친·뺀 회전체 배치 (2026-12-03): 기본(흡수)은 선 없음 — 합치기는 하우징 외형이, 빼기는 하우징 구멍이 그림.
    //   "조립 선으로 남김"이면 지금처럼 배치 선
    {
        const QString into = info.props.value(QStringLiteral("BoolInto")).toString();
        if (!into.isEmpty() && reg->hasSymbol(into) && !info.props.value(QStringLiteral("BoolKeepLines")).toBool())
            return;
    }
    if (src.type == QLatin1String("MechShaft")) {
        ShaftParams params;
        if (!shaftParams(scene, srcId, params))
            return;
        drawShaft(ctx, scene, drawKit(ctx, scene), tag, params, origin, flip);
        return;
    }
    SourceProfile sp;
    if (!sourceProfile(scene, srcId, sp))
        return;
    const DrawKit k = drawKit(ctx, scene);
    if (src.type == QLatin1String("MechDeepGrooveBearing"))
        drawBearing(ctx, scene, k, tag, src, origin, sp.L);
    else
    {
        // 외형선 표시 원기둥은 축처럼 (해칭 없음 + 모따기 선)
        double chamfer = -1.0;
        if (CylinderPart::isCylinder(scene, srcId) && !CylinderPart::paramsOf(scene, srcId).section)
            chamfer = CylinderPart::paramsOf(scene, srcId).c;
        drawRevolve(ctx, scene, k, tag, sp, origin, flip, chamfer);
    }
}

// ── 하우징 구멍 ─────────────────────────────────────────────────────────

// 단면 하우징 판들 (부품 합치기의 A 이거나 합쳐지지 않은 단독 판 중 Z 범위가 Z = 0 을 사이에 둔 것)
//   각 하우징의 Z = 0 단면 모양 = 그 판 + 거기 합쳐진 판 B(역시 Z = 0 을 사이에 둔 것)의 합
struct Housing {
    QString uuid;
    QPainterPath section;   // 도면 (X, Y) — Z = 0 에서 재료인 곳
};

bool g_housingCached = false;
QList<Housing> g_housingCache;

QList<Housing> computeSectionHousings(MyGraphicsScene *scene);

// 단면 하우징 목록 (캐시 범위 안이면 처음 계산한 것을 다시 씀)
QList<Housing> sectionHousings(MyGraphicsScene *scene)
{
    if (!cacheOn(scene))
        return computeSectionHousings(scene);
    if (!g_housingCached) {
        g_housingCache = computeSectionHousings(scene);
        g_housingCached = true;
    }
    return g_housingCache;
}

QList<Housing> computeSectionHousings(MyGraphicsScene *scene)
{
    QList<Housing> out;
    if (!scene)
        return out;
    const double zTol = 1e-3;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QMap<QString, QVariant> &p = it.value().props;
        if (it.value().type != QLatin1String("MechExtrude") || !p.value(QStringLiteral("Standalone")).toBool() ||
            !p.value(QStringLiteral("BoolInto")).toString().isEmpty())
            continue;                                   // 합쳐진 판 B 는 A 에서 함께 셈
        ExtrudeInfo a;
        if (!ExtrudeFeature::resolve(scene, it.key(), a) || a.rings.isEmpty() || !(a.x0 < -zTol && a.x1 > zTol))
            continue;
        if (PartPlacement::hasPlacements(scene, it.key()))
            continue;                                   // 배치한 판 부품의 원본(부품도) — 하우징이 아님
        Housing h;
        h.uuid = it.key();
        h.section = ExtrudeFeature::ringsPath(a.rings);
        for (QMap<QString, SymbolInfo>::const_iterator jt = all.constBegin(); jt != all.constEnd(); ++jt) {
            if (jt.value().type != QLatin1String("MechExtrude") ||
                jt.value().props.value(QStringLiteral("BoolInto")).toString() != it.key())
                continue;
            ExtrudeInfo b;
            if (ExtrudeFeature::resolve(scene, jt.key(), b) && b.boolRole == ExtrudeInfo::BoolMerged &&
                b.x0 < -zTol && b.x1 > zTol && !b.rings.isEmpty())
                h.section = h.section.united(ExtrudeFeature::ringsPath(b.rings));
        }
        // 빼기(파내기) 판 중 Z 0 (축선 평면)을 지나는 것은 단면에서 뺀다 — 가운데 빈 공간을 벽으로 세지 않게.
        //   (빼지 않으면 양쪽 벽 + 빈 공간이 한 벽이 되어, 양쪽 베어링 자리가 한 벽의 겹친 관통 구멍 두 개로 나오고
        //    Blender 불리언이 깨졌음 — 2026-11-29)
        for (QMap<QString, SymbolInfo>::const_iterator jt = all.constBegin(); jt != all.constEnd(); ++jt) {
            if (jt.value().type != QLatin1String("MechExtrude") ||
                jt.value().props.value(QStringLiteral("BoolInto")).toString() != it.key())
                continue;
            ExtrudeInfo b;
            if (ExtrudeFeature::resolve(scene, jt.key(), b) && b.boolRole == ExtrudeInfo::BoolCutter &&
                b.x0 < -zTol && b.x1 > zTol && !b.rings.isEmpty())
                h.section = h.section.subtracted(ExtrudeFeature::ringsPath(b.rings));
        }
        // 부품 합치기로 합친 판 부품 배치 중 Z 0 을 지나는 것도 하우징 재료 (2026-12-03)
        const QList<ExtrudeInfo> pms = PartPlacement::prismMembers(scene, it.key());
        for (int m = 0; m < pms.size(); ++m)
            if (pms.at(m).boolRole == ExtrudeInfo::BoolMerged && pms.at(m).x0 < -zTol && pms.at(m).x1 > zTol)
                h.section = h.section.united(ExtrudeFeature::ringsPath(pms.at(m).rings));
        out << h;
    }
    return out;
}


// ── 배치 깊이 (2026-12-03) ───────────────────────────────────────────────
QList<QPair<double, double>> insideSpans(const QPainterPath &section, double y);   // 아래에서 정의

// 판 묶음 A 의 깊이 z 에서 재료 (도면 X, Y): A + 합친 판 B + 합친 판 부품 배치 − 빼기 판 − 지나가는 판 부품 배치
QPainterPath housingSliceAt(MyGraphicsScene *scene, const QString &a, double z)
{
    const double zTol = 1e-3;
    QPainterPath m;
    ExtrudeInfo ea;
    if (!ExtrudeFeature::resolve(scene, a, ea))
        return m;
    if (ea.x0 < z - zTol && ea.x1 > z + zTol && !ea.rings.isEmpty())
        m = ExtrudeFeature::ringsPath(ea.rings);
    QList<QPainterPath> cuts;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechExtrude") ||
            it.value().props.value(QStringLiteral("BoolInto")).toString() != a)
            continue;
        ExtrudeInfo b;
        if (!ExtrudeFeature::resolve(scene, it.key(), b) || b.rings.isEmpty() || !(b.x0 < z - zTol && b.x1 > z + zTol))
            continue;
        if (b.boolRole == ExtrudeInfo::BoolMerged)
            m = m.isEmpty() ? ExtrudeFeature::ringsPath(b.rings) : m.united(ExtrudeFeature::ringsPath(b.rings));
        else if (b.boolRole == ExtrudeInfo::BoolCutter)
            cuts << ExtrudeFeature::ringsPath(b.rings);
    }
    const QList<ExtrudeInfo> pms = PartPlacement::prismMembers(scene, a);
    for (int i = 0; i < pms.size(); ++i) {
        if (!(pms.at(i).x0 < z - zTol && pms.at(i).x1 > z + zTol))
            continue;
        if (pms.at(i).boolRole == ExtrudeInfo::BoolMerged)
            m = m.isEmpty() ? ExtrudeFeature::ringsPath(pms.at(i).rings) : m.united(ExtrudeFeature::ringsPath(pms.at(i).rings));
        else
            cuts << ExtrudeFeature::ringsPath(pms.at(i).rings);
    }
    for (int i = 0; i < cuts.size() && !m.isEmpty(); ++i)
        m = m.subtracted(cuts.at(i));
    return m;
}

// 하우징 후보 = 판 묶음 A (배치 원본이 아닌 것): 평면 모양 전체(깊이 무관) + 깊이 범위
struct HousingHead {
    QString uuid;
    QPainterPath shape;
    double z0 = 0.0, z1 = 0.0;
};

bool g_headsCached = false;
QList<HousingHead> g_headsCache;
QHash<QString, double> g_zCache;                    // 배치 → 축선 Z (캐시 범위 안에서만)

QList<HousingHead> computeHousingHeads(MyGraphicsScene *scene)
{
    QList<HousingHead> out;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechExtrude") ||
            !it.value().props.value(QStringLiteral("BoolInto")).toString().isEmpty())
            continue;
        PrismFrame f;
        if (!prismFrame(scene, it.key(), f) || f.a != it.key() || PartPlacement::hasPlacements(scene, it.key()))
            continue;
        HousingHead h;
        h.uuid = it.key();
        h.shape = f.shape;
        h.z0 = f.z0;
        h.z1 = f.z1;
        const QList<ExtrudeInfo> pms = PartPlacement::prismMembers(scene, it.key());
        for (int i = 0; i < pms.size(); ++i)
            if (pms.at(i).boolRole == ExtrudeInfo::BoolMerged) {
                h.shape = h.shape.united(ExtrudeFeature::ringsPath(pms.at(i).rings));
                h.z0 = std::min(h.z0, pms.at(i).x0);
                h.z1 = std::max(h.z1, pms.at(i).x1);
            }
        out << h;
    }
    return out;
}

QList<HousingHead> housingHeads(MyGraphicsScene *scene)
{
    if (!cacheOn(scene))
        return computeHousingHeads(scene);
    if (!g_headsCached) {
        g_headsCache = computeHousingHeads(scene);
        g_headsCached = true;
    }
    return g_headsCache;
}

// 수평 축선 (y, x0 ~ x1) 이 지나가는 하우징 — 평면 모양과 가장 길게 겹치는 판 묶음. 없으면 -1
int hostIndexAt(const QList<HousingHead> &heads, double y, double x0, double x1)
{
    int best = -1;
    double bestLen = 1e-6;
    for (int i = 0; i < heads.size(); ++i) {
        const QList<QPair<double, double>> spans = insideSpans(heads.at(i).shape, y);
        double len = 0.0;
        for (int s = 0; s < spans.size(); ++s)
            len += std::max(0.0, std::min(spans.at(s).second, x1) - std::max(spans.at(s).first, x0));
        if (len > bestLen) {
            bestLen = len;
            best = i;
        }
    }
    return best;
}

// 깊이 설정 → 축선 Z (하우징이 없으면 값을 그대로 Z 로)
double zFromSpec(MyGraphicsScene *scene, const QPointF &origin, double length, const QString &mode, double val)
{
    if (mode == QLatin1String("abs"))
        return val;
    const QList<HousingHead> heads = housingHeads(scene);
    const int h = hostIndexAt(heads, origin.y(), origin.x(), origin.x() + length);
    if (h < 0)
        return val;
    const double z0 = heads.at(h).z0, z1 = heads.at(h).z1;
    if (mode == QLatin1String("front"))
        return z1 - val;
    if (mode == QLatin1String("back"))
        return z0 + val;
    return 0.5 * (z0 + z1) + val;                       // mid
}

double placementZImpl(MyGraphicsScene *scene, const QString &uuid, int guard)
{
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    if (!reg->hasSymbol(uuid))
        return 0.0;
    const QMap<QString, QVariant> pr = reg->symbolInfo(uuid).props;
    // 축에 끼운 베어링·커버는 그 축의 깊이
    const QString mount = pr.value(QStringLiteral("Mount")).toString();
    if (!mount.isEmpty() && reg->hasSymbol(mount) && guard < 4)
        return placementZImpl(scene, mount, guard + 1);
    if (!pr.contains(QStringLiteral("DepthMode")))
        return 0.0;                                     // 깊이 기록 없는 옛 배치 = 절대 Z 0
    QPointF left;
    double L = 0.0;
    const QString src = pr.value(QStringLiteral("Source")).toString();
    if (PartPlacement::isPrism(scene, src) || !PartPlacement::sourceFrame(scene, src, left, L))
        return 0.0;
    const QPointF origin(pr.value(QStringLiteral("ox")).toDouble(), pr.value(QStringLiteral("oy")).toDouble());
    return zFromSpec(scene, origin, L, pr.value(QStringLiteral("DepthMode")).toString(),
                     pr.value(QStringLiteral("DepthVal")).toDouble());
}

bool prismSectioned(MyGraphicsScene *scene, const PrismFrame &f, const QRectF &placedBox, double *zCut)
{
    const double zTol = 1e-3;
    // ① 단면 하우징(가운데 기준 대칭 돌출 — 축선 평면 Z 0 에서 자른 조립 단면)과 겹치고 Z 0 을 지남
    if (f.z0 < -zTol && f.z1 > zTol) {
        const QList<Housing> hs = sectionHousings(scene);
        for (int i = 0; i < hs.size(); ++i)
            if (hs.at(i).uuid != f.a && hs.at(i).section.boundingRect().intersects(placedBox)) {
                if (zCut)
                    *zCut = 0.0;
                return true;
            }
    }
    // ② [정면 단면으로 보기] 판(묶음 A)과 겹치고 그 절단 깊이를 지남
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.key() == f.a || it.value().type != QLatin1String("MechExtrude") ||
            !it.value().props.value(QStringLiteral("FrontSection")).toBool())
            continue;
        double zMid = 0.0;
        if (!BoolMenu::frontSectionDepth(scene, it.key(), zMid) || !(f.z0 < zMid - zTol && f.z1 > zMid + zTol))
            continue;
        PrismFrame hf;
        if (prismFrame(scene, it.key(), hf) && hf.box.intersects(placedBox)) {
            if (zCut)
                *zCut = zMid;
            return true;
        }
    }
    return false;
}

// 수평선 y 위에서 모양(section) 안인 x 구간들 (가로 교차점 사이 가운데가 안인 구간)
QList<QPair<double, double>> insideSpans(const QPainterPath &section, double y)
{
    QList<double> xs;
    const QList<QPolygonF> polys = section.toSubpathPolygons();
    for (int r = 0; r < polys.size(); ++r) {
        const QPolygonF &g = polys.at(r);
        for (int k = 0; k + 1 < g.size(); ++k) {
            const QPointF a = g.at(k), b = g.at(k + 1);
            if ((a.y() > y) == (b.y() > y))
                continue;
            xs << a.x() + (y - a.y()) * (b.x() - a.x()) / (b.y() - a.y());
        }
    }
    std::sort(xs.begin(), xs.end());
    QList<QPair<double, double>> spans;
    for (int i = 0; i + 1 < xs.size(); ++i) {
        if (xs.at(i + 1) - xs.at(i) < 1e-6)
            continue;
        if (section.contains(QPointF(0.5 * (xs.at(i) + xs.at(i + 1)), y)))
            spans << qMakePair(xs.at(i), xs.at(i + 1));
    }
    return spans;
}

// 배치 하나가 벽 구간 [a, b] 에 요구하는 구멍 (도면 X 구간·지름·공차)
struct HoleReq {
    double x0 = 0.0, x1 = 0.0, d = 0.0;
    QString tol;
};

// 배치 기록 + 원본 단면 (구멍 계산용)
struct PlacedProfile {
    QString uuid;
    SourceProfile sp;
    double ox = 0.0, oy = 0.0;
    double oz = 0.0;            // 축선 깊이 Z (배치 깊이, 2026-12-03)
    bool flip = false;
    QMap<QString, QVariant> props;
};

bool g_profileCached = false;
QList<PlacedProfile> g_profileCache;
QHash<QString, QList<ExtrudeInfo>> g_prismCutCache;   // 판 → 지나가는 판 부품 커터 (캐시 범위 안에서만)

QList<PlacedProfile> computePlacedProfiles(MyGraphicsScene *scene);

void clearCalcCache()
{
    g_housingCached = false;
    g_housingCache.clear();
    g_profileCached = false;
    g_profileCache.clear();
    g_prismCutCache.clear();
    g_headsCached = false;
    g_headsCache.clear();
    g_zCache.clear();
}

// 놓인 배치들의 부품 단면 (캐시 범위 안이면 처음 계산한 것을 다시 씀)
QList<PlacedProfile> placedProfiles(MyGraphicsScene *scene)
{
    if (!cacheOn(scene))
        return computePlacedProfiles(scene);
    if (!g_profileCached) {
        g_profileCache = computePlacedProfiles(scene);
        g_profileCached = true;
    }
    return g_profileCache;
}

QList<PlacedProfile> computePlacedProfiles(MyGraphicsScene *scene)
{
    QList<PlacedProfile> out;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const QStringList ids = PartPlacement::placements(scene);
    for (int i = 0; i < ids.size(); ++i) {
        PlacedProfile pp;
        pp.uuid = ids.at(i);
        pp.props = reg->symbolInfo(ids.at(i)).props;
        if (!sourceProfile(scene, pp.props.value(QStringLiteral("Source")).toString(), pp.sp))
            continue;
        pp.ox = pp.props.value(QStringLiteral("ox")).toDouble();
        pp.oy = pp.props.value(QStringLiteral("oy")).toDouble();
        pp.oz = PartPlacement::placementZ(scene, pp.uuid);
        pp.flip = pp.props.value(QStringLiteral("Flip")).toBool();
        out << pp;
    }
    return out;
}

// 도면 X 구간 [u, v] 의 부품 최대 반지름
double maxRadiusAt(const PlacedProfile &pp, double u, double v)
{
    double lu = pp.flip ? pp.ox + pp.sp.L - v : u - pp.ox;
    double lv = pp.flip ? pp.ox + pp.sp.L - u : v - pp.ox;
    if (lu > lv)
        std::swap(lu, lv);
    return maxRadiusIn(pp.sp.loops, lu, lv);
}

//   exact = 부품 합치기 빼기(subtract)로 이 하우징에 뺀 배치 — 여유·공차 없이 부품 지름 그대로 (2026-12-03)
QList<HoleReq> requirements(const PlacedProfile &pp, double a, double b, bool exact = false)
{
    QList<HoleReq> out;
    const double u = std::max(a, pp.ox), v = std::min(b, pp.ox + pp.sp.L);
    if (v - u < kEps)
        return out;
    if (exact) {
        // 턱 면마다 나눠 그 자리 부품 지름 그대로 (계단 구멍)
        QList<double> xs;
        xs << u << v;
        const QList<double> faces = profileFaces(pp.sp);
        for (int i = 0; i < faces.size(); ++i) {
            const double x = toDrawingX(faces.at(i), pp.ox, pp.sp.L, pp.flip);
            if (x > u + kEps && x < v - kEps)
                xs << x;
        }
        std::sort(xs.begin(), xs.end());
        for (int i = 0; i + 1 < xs.size(); ++i) {
            if (xs.at(i + 1) - xs.at(i) < kEps)
                continue;
            HoleReq r;
            r.x0 = xs.at(i);
            r.x1 = xs.at(i + 1);
            r.d = 2.0 * maxRadiusAt(pp, r.x0, r.x1);
            if (r.d <= 1e-9)
                continue;
            if (!out.isEmpty() && std::fabs(out.last().d - r.d) < kEps && std::fabs(out.last().x1 - r.x0) < kEps)
                out.last().x1 = r.x1;
            else
                out << r;
        }
        return out;
    }
    if (pp.sp.type == QLatin1String("MechShaft")) {
        // 축: 벽 구간 전체에 (가장 큰 지름 + 여유) 또는 (지름 + 끼워맞춤 공차)
        const QString mode = pp.props.value(QStringLiteral("HoleMode"), QStringLiteral("clear")).toString();
        if (mode == QLatin1String("none"))
            return out;
        const double d = 2.0 * maxRadiusAt(pp, u, v);
        if (d <= 1e-9)
            return out;
        HoleReq r;
        r.x0 = u;                                       // 축이 지나는 벽 부분 (벽을 다 지나면 관통)
        r.x1 = v;
        if (mode == QLatin1String("fit")) {
            r.d = d;
            r.tol = pp.props.value(QStringLiteral("HoleTol"), QStringLiteral("H7")).toString();
        } else {
            r.d = d + pp.props.value(QStringLiteral("HoleClear"), 1.0).toDouble();
        }
        out << r;
        return out;
    }
    // 베어링·커버: 벽 안에 들어간 부분만, 그 자리 부품 지름 + H7 (턱 면마다 나눠 계단으로)
    QList<double> xs;
    xs << u << v;
    const QList<double> faces = profileFaces(pp.sp);
    for (int i = 0; i < faces.size(); ++i) {
        const double x = toDrawingX(faces.at(i), pp.ox, pp.sp.L, pp.flip);
        if (x > u + kEps && x < v - kEps)
            xs << x;
    }
    std::sort(xs.begin(), xs.end());
    for (int i = 0; i + 1 < xs.size(); ++i) {
        if (xs.at(i + 1) - xs.at(i) < kEps)
            continue;
        HoleReq r;
        r.x0 = xs.at(i);
        r.x1 = xs.at(i + 1);
        r.d = 2.0 * maxRadiusAt(pp, r.x0, r.x1);
        r.tol = QStringLiteral("H7");
        if (r.d <= 1e-9)
            continue;
        if (!out.isEmpty() && std::fabs(out.last().d - r.d) < kEps && std::fabs(out.last().x1 - r.x0) < kEps)
            out.last().x1 = r.x1;                       // 같은 지름이면 이어 붙임
        else
            out << r;
    }
    return out;
}

// 구간들을 합쳐 벽 구간 [a, b] 를 조각으로: 조각마다 가장 큰 요구 지름 (없으면 d = 0)
QList<HoleReq> combine(const QList<HoleReq> &reqs, double a, double b)
{
    QList<double> xs;
    xs << a << b;
    for (int i = 0; i < reqs.size(); ++i) {
        if (reqs.at(i).x0 > a + kEps && reqs.at(i).x0 < b - kEps)
            xs << reqs.at(i).x0;
        if (reqs.at(i).x1 > a + kEps && reqs.at(i).x1 < b - kEps)
            xs << reqs.at(i).x1;
    }
    std::sort(xs.begin(), xs.end());
    QList<HoleReq> out;
    for (int i = 0; i + 1 < xs.size(); ++i) {
        if (xs.at(i + 1) - xs.at(i) < kEps)
            continue;
        const double m = 0.5 * (xs.at(i) + xs.at(i + 1));
        HoleReq piece;
        piece.x0 = xs.at(i);
        piece.x1 = xs.at(i + 1);
        for (int r = 0; r < reqs.size(); ++r)
            if (reqs.at(r).x0 < m && reqs.at(r).x1 > m && reqs.at(r).d > piece.d) {
                piece.d = reqs.at(r).d;
                piece.tol = reqs.at(r).tol;
            }
        if (!out.isEmpty() && std::fabs(out.last().d - piece.d) < kEps && out.last().tol == piece.tol)
            out.last().x1 = piece.x1;
        else
            out << piece;
    }
    return out;
}

PlateHole axisHole(double entryX, double y, double dirSign, double thickness, double z = 0.0)
{
    PlateHole ph;
    ph.entry = QVector3D(float(entryX), float(y), float(z));   // 축선 깊이 (배치 깊이, 옛 배치 = Z 0)
    ph.dir = QVector3D(float(dirSign), 0.0f, 0.0f);
    ph.thickness = thickness;
    ph.fromSection = true;                                   // 단면(정면)에는 단면 외형이 구멍 자리를 끊어 보여 줌
    return ph;
}

// 벽 구간 [a, b] 의 조각들 → 판 구멍
//   · 벽을 꿰뚫는 부분(양쪽 면에 닿음): 가장 가는 지름으로 관통 + 더 굵은 부분(베어링 자리)은 가까운 면에서 카운터보어
//     (커터를 따로 두면 1mm 내민 끝이 가는 구멍 쪽 재료를 더 파므로, 한 구멍의 계단으로 만든다)
//   · 한쪽 면에만 닿는 부분(축 없이 베어링만 등): 그 면에서 막힌 구멍
// 베어링 자리(카운터보어)를 어느 면에서 열지: 면에 닿으면 그 면, 아니면 하우징 바깥 면
//   (outerA/outerB = 그 면이 축선 위에서 하우징의 가장 바깥 면인가 — 안쪽(빈 공간 쪽)에는 베어링을 받치는 턱이 남음,
//    사용자 요청 2026-11-29). 둘 다 바깥(벽 하나)이거나 둘 다 안쪽이면 가까운 면.
bool seatFromA(double x0, double x1, double a, double b, bool outerA, bool outerB)
{
    if (x0 <= a + kEps)
        return true;
    if (x1 >= b - kEps)
        return false;
    if (outerA != outerB)
        return outerA;
    return (x0 - a) <= (b - x1);
}

void emitWallHoles(QList<PlateHole> &out, double a, double b, double y, const QList<HoleReq> &pieces, bool outerA,
                   bool outerB, double z = 0.0)
{
    int i = 0;
    while (i < pieces.size()) {
        if (pieces.at(i).d <= 0.0) {
            ++i;
            continue;
        }
        int j = i;
        while (j + 1 < pieces.size() && pieces.at(j + 1).d > 0.0)
            ++j;
        const double r0 = pieces.at(i).x0, r1 = pieces.at(j).x1;
        const bool touchA = r0 <= a + kEps, touchB = r1 >= b - kEps;
        if (touchA && touchB) {
            int iMin = i;
            for (int k = i; k <= j; ++k)
                if (pieces.at(k).d < pieces.at(iMin).d)
                    iMin = k;
            const double dMin = pieces.at(iMin).d;
            // 더 굵은 연속 부분들
            QList<HoleReq> bigs;
            for (int k = i; k <= j; ++k) {
                if (pieces.at(k).d <= dMin + kEps)
                    continue;
                if (!bigs.isEmpty() && std::fabs(bigs.last().x1 - pieces.at(k).x0) < kEps) {
                    bigs.last().x1 = pieces.at(k).x1;
                    if (pieces.at(k).d > bigs.last().d) {
                        bigs.last().d = pieces.at(k).d;
                        bigs.last().tol = pieces.at(k).tol;
                    }
                } else {
                    bigs << pieces.at(k);
                }
            }
            if (bigs.isEmpty()) {
                PlateHole ph = axisHole(a, y, 1.0, b - a, z);
                ph.hole.diameter = dMin;
                ph.hole.throughHole = true;
                ph.hole.toleranceClass = pieces.at(iMin).tol;
                out << ph;
            }
            for (int k = 0; k < bigs.size(); ++k) {
                const bool fromA = seatFromA(bigs.at(k).x0, bigs.at(k).x1, a, b, outerA, outerB);
                PlateHole ph = axisHole(fromA ? a : b, y, fromA ? 1.0 : -1.0, b - a, z);
                // 두 번째부터는 관통 지름을 아주 조금 줄여 첫 구멍과 같은 원통면이 겹치지 않게
                ph.hole.diameter = k == 0 ? dMin : dMin - 0.02;
                ph.hole.throughHole = true;
                ph.hole.toleranceClass = pieces.at(iMin).tol.isEmpty() ? bigs.at(k).tol : pieces.at(iMin).tol;
                ph.hole.hasCounterbore = true;
                ph.hole.cbDiameter = bigs.at(k).d;
                ph.hole.cbDepth = fromA ? bigs.at(k).x1 - a : b - bigs.at(k).x0;
                out << ph;
            }
        } else {
            const bool fromA = touchA || (!touchB && seatFromA(r0, r1, a, b, outerA, outerB));
            double dMax = 0.0;
            QString tol;
            for (int k = i; k <= j; ++k)
                if (pieces.at(k).d > dMax) {
                    dMax = pieces.at(k).d;
                    tol = pieces.at(k).tol;
                }
            const double depth = fromA ? r1 - a : b - r0;
            PlateHole ph = axisHole(fromA ? a : b, y, fromA ? 1.0 : -1.0, b - a, z);
            ph.hole.diameter = dMax;
            ph.hole.throughHole = false;
            ph.hole.depth = depth;
            ph.hole.toleranceClass = tol;
            out << ph;
        }
        i = j + 1;
    }
}

// 배치 선 지우기
void removePlacementLines(IAppContext *ctx, MyGraphicsScene *scene, const QString &uuid)
{
    const QString tag = PartPlacement::tagOf(uuid);
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        if (items.at(i)->data(MECH_VIEW_ID).toString() != tag || !dynamic_cast<CadItem *>(items.at(i)))
            continue;
        if (ctx && ctx->undoStack())
            ctx->undoStack()->push(new RemoveEntityCommand(scene, items.at(i)));
        else
            scene->removeItem(items.at(i));
    }
}

// 베어링·커버를 놓은 자리에 끼워진 축 배치 (같은 축선 + 축 길이 범위가 겹침). 없으면 빈 문자열
QString mountFor(MyGraphicsScene *scene, const QPointF &origin, double L)
{
    const QList<PlacedProfile> pps = placedProfiles(scene);
    for (int i = 0; i < pps.size(); ++i) {
        const PlacedProfile &pp = pps.at(i);
        if (pp.sp.type != QLatin1String("MechShaft") || std::fabs(pp.oy - origin.y()) > kAxisTol)
            continue;
        if (std::min(pp.ox + pp.sp.L, origin.x() + L) - std::max(pp.ox, origin.x()) > kEps)
            return pp.uuid;
    }
    return QString();
}

// 배치 기록을 delta 만큼 옮김 (undo)
void shiftRecord(SceneSymbolRegistry *reg, QUndoStack *undo, const QString &id, const QPointF &delta)
{
    const SymbolInfo oldInfo = reg->symbolInfo(id);
    SymbolInfo info = oldInfo;
    info.props[QStringLiteral("ox")] = oldInfo.props.value(QStringLiteral("ox")).toDouble() + delta.x();
    info.props[QStringLiteral("oy")] = oldInfo.props.value(QStringLiteral("oy")).toDouble() + delta.y();
    info.props[QStringLiteral("refX")] = oldInfo.props.value(QStringLiteral("refX")).toDouble() + delta.x();
    info.props[QStringLiteral("refY")] = oldInfo.props.value(QStringLiteral("refY")).toDouble() + delta.y();
    if (undo)
        undo->push(new UpdateRegistryCommand(reg, id, oldInfo, info));
    else
        reg->registerSymbol(id, info);
}
} // namespace

QList<PlateHole> PartPlacement::housingHoles(MyGraphicsScene *scene, const QString &plateUuid)
{
    QList<PlateHole> out;
    if (!scene || placements(scene).isEmpty())
        return out;
    // 부품 합치기로 이 판에 합친 판 부품 배치의 원본 구멍 → 놓은 자리로 옮겨 이 판의 구멍으로 (2026-12-03)
    //   (합친 모양은 바깥 외형만이라 원본 구멍이 빠짐 — 단면 빈자리·평면·측면 숨은선·3D 커터가 이 목록으로 나옴)
    {
        const QStringList pids = placements(scene);
        for (int i = 0; i < pids.size(); ++i) {
            int op = ExtrudeFeature::BoolUnion;
            if (boolTargetOf(scene, pids.at(i), &op) != plateUuid || op != ExtrudeFeature::BoolUnion)
                continue;
            const SymbolInfo pinfo = scene->symbolRegistry()->symbolInfo(pids.at(i));
            PrismFrame f;
            if (!prismFrame(scene, pinfo.props.value(QStringLiteral("Source")).toString(), f) || f.a == plateUuid)
                continue;
            const QPointF bl = prismLeftBottom(f);
            const double cx = bl.x() + f.box.width() * 0.5;
            const bool flip = pinfo.props.value(QStringLiteral("Flip")).toBool();
            const double dx = pinfo.props.value(QStringLiteral("ox")).toDouble() - bl.x();
            const double dy = pinfo.props.value(QStringLiteral("oy")).toDouble() - bl.y();
            const QList<PlateHole> sh = PlateView::holes(scene, f.a);
            for (int k = 0; k < sh.size(); ++k) {
                PlateHole ph = sh.at(k);
                double ex = ph.entry.x();
                if (flip) {
                    ex = 2.0 * cx - ex;
                    ph.dir.setX(-ph.dir.x());
                }
                ph.entry = QVector3D(float(ex + dx), float(ph.entry.y() + dy), ph.entry.z());
                ph.item = nullptr;                      // 원본 구멍 객체가 아님 (투상도 숨기기 대상 아님)
                ph.viewId.clear();                      // 이 판의 모든 뷰에 그림
                out << ph;
            }
        }
    }
    // 하우징 = 판 묶음 A (배치 원본이 아닌 것). 대칭 돌출이 아니어도 축선 깊이에서 재료가 있으면 구멍 (2026-12-03)
    const QList<HousingHead> heads = housingHeads(scene);
    bool isHead = false;
    for (int i = 0; i < heads.size() && !isHead; ++i)
        isHead = heads.at(i).uuid == plateUuid;
    if (!isHead)
        return out;
    const QList<PlacedProfile> pps = placedProfiles(scene);
    // 축선(놓은 높이 y · 깊이 z)마다: 그 깊이의 하우징 재료 → 벽 구간 → 그 축선 부품들의 요구 지름을 합쳐 계단 구멍
    QList<QPointF> axes;                                // (y, z)
    for (int i = 0; i < pps.size(); ++i) {
        bool seen = false;
        for (int k = 0; k < axes.size() && !seen; ++k)
            seen = std::fabs(axes.at(k).x() - pps.at(i).oy) <= kAxisTol && std::fabs(axes.at(k).y() - pps.at(i).oz) <= kAxisTol;
        if (!seen)
            axes << QPointF(pps.at(i).oy, pps.at(i).oz);
    }
    for (int ax = 0; ax < axes.size(); ++ax) {
        const double y = axes.at(ax).x(), z = axes.at(ax).y();
        const QPainterPath slice = housingSliceAt(scene, plateUuid, z);
        if (slice.isEmpty())
            continue;
        const QList<QPair<double, double>> spans = insideSpans(slice, y);
        for (int s = 0; s < spans.size(); ++s) {
            const double a = spans.at(s).first, b = spans.at(s).second;
            QList<HoleReq> reqs;
            for (int i = 0; i < pps.size(); ++i) {
                if (!(std::fabs(pps.at(i).oy - y) <= kAxisTol && std::fabs(pps.at(i).oz - z) <= kAxisTol))
                    continue;
                // 부품 합치기로 이 하우징에 합친 회전체 = 재료 → 구멍 없음 / 뺀 회전체 = 공차 없는 부품 모양 구멍 (2026-12-03)
                int op = ExtrudeFeature::BoolUnion;
                const bool mine = boolTargetOf(scene, pps.at(i).uuid, &op) == plateUuid;
                if (mine && op == ExtrudeFeature::BoolUnion)
                    continue;
                reqs << requirements(pps.at(i), a, b, mine && op == ExtrudeFeature::BoolSubtract);
            }
            if (reqs.isEmpty())
                continue;
            // 맨 왼쪽 벽의 왼쪽 면 / 맨 오른쪽 벽의 오른쪽 면 = 하우징 바깥 면
            emitWallHoles(out, a, b, y, combine(reqs, a, b), s == 0, s == spans.size() - 1, z);
        }
    }
    return out;
}

double PartPlacement::placementZ(MyGraphicsScene *scene, const QString &placementUuid)
{
    if (!scene)
        return 0.0;
    if (cacheOn(scene) && g_zCache.contains(placementUuid))
        return g_zCache.value(placementUuid);
    const double z = placementZImpl(scene, placementUuid, 0);
    if (cacheOn(scene))
        g_zCache.insert(placementUuid, z);
    return z;
}

PartPlacement::DepthSpec PartPlacement::depthOf(MyGraphicsScene *scene, const QString &placementUuid)
{
    DepthSpec d;
    if (!scene || !scene->symbolRegistry()->hasSymbol(placementUuid))
        return d;
    const QMap<QString, QVariant> pr = scene->symbolRegistry()->symbolInfo(placementUuid).props;
    if (!pr.contains(QStringLiteral("DepthMode"))) {
        d.mode = QStringLiteral("abs");                 // 옛 배치 = 절대 Z 0
        d.value = 0.0;
        return d;
    }
    d.mode = pr.value(QStringLiteral("DepthMode")).toString();
    d.value = pr.value(QStringLiteral("DepthVal")).toDouble();
    return d;
}

QString PartPlacement::depthHostName(MyGraphicsScene *scene, const QString &placementUuid)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(placementUuid))
        return QString();
    const QMap<QString, QVariant> pr = scene->symbolRegistry()->symbolInfo(placementUuid).props;
    QPointF left;
    double L = 0.0;
    if (!sourceFrame(scene, pr.value(QStringLiteral("Source")).toString(), left, L))
        return QString();
    const QList<HousingHead> heads = housingHeads(scene);
    const double ox = pr.value(QStringLiteral("ox")).toDouble(), oy = pr.value(QStringLiteral("oy")).toDouble();
    const int h = hostIndexAt(heads, oy, ox, ox + L);
    return h < 0 ? QString() : scene->symbolRegistry()->symbolInfo(heads.at(h).uuid).name;
}

double PartPlacement::depthZAt(MyGraphicsScene *scene, const QPointF &origin, double length, const DepthSpec &d)
{
    return scene ? zFromSpec(scene, origin, length, d.mode, d.value) : d.value;
}

bool PartPlacement::isRevolvePlacement(MyGraphicsScene *scene, const QString &placementUuid)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(placementUuid))
        return false;
    const SymbolInfo info = scene->symbolRegistry()->symbolInfo(placementUuid);
    return info.type == QLatin1String(kType) && !isPrism(scene, info.props.value(QStringLiteral("Source")).toString());
}

bool PartPlacement::setDepth(IAppContext *ctx, MyGraphicsScene *scene, const QString &placementUuid, const DepthSpec &d)
{
    if (!ctx || !isRevolvePlacement(scene, placementUuid))
        return false;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const SymbolInfo oldInfo = reg->symbolInfo(placementUuid);
    SymbolInfo info = oldInfo;
    info.props[QStringLiteral("DepthMode")] = d.mode;
    info.props[QStringLiteral("DepthVal")] = d.value;
    QUndoStack *undo = ctx->undoStack();
    if (undo)
        undo->beginMacro(QObject::tr("배치 깊이"));
    if (undo)
        undo->push(new UpdateRegistryCommand(reg, placementUuid, oldInfo, info));
    else
        reg->registerSymbol(placementUuid, info);
    refreshHousings(ctx, scene, true);                  // 하우징 구멍 입구 깊이 · 평면·측면 숨은선
    if (undo)
        undo->endMacro();
    return true;
}

int PartPlacement::wallCount(MyGraphicsScene *scene, const QString &sourceUuid, const QPointF &origin, bool flip,
                             const DepthSpec *depth)
{
    Q_UNUSED(flip);
    QPointF left;
    double L = 0.0;
    if (isPrism(scene, sourceUuid) || !sourceFrame(scene, sourceUuid, left, L))
        return 0;                                       // 판형 부품은 하우징 구멍을 만들지 않음
    int n = 0;
    const QList<HousingHead> heads = housingHeads(scene);
    const double zAt = depth ? zFromSpec(scene, origin, L, depth->mode, depth->value) : 0.0;
    for (int i = 0; i < heads.size(); ++i) {
        const double z = depth ? zAt : 0.5 * (heads.at(i).z0 + heads.at(i).z1);
        const QList<QPair<double, double>> spans = insideSpans(housingSliceAt(scene, heads.at(i).uuid, z), origin.y());
        for (int s = 0; s < spans.size(); ++s)
            if (std::min(spans.at(s).second, origin.x() + L) - std::max(spans.at(s).first, origin.x()) > 1e-6)
                ++n;
    }
    return n;
}

void PartPlacement::refreshHousings(IAppContext *ctx, MyGraphicsScene *scene, bool regenViews)
{
    if (!ctx || !scene)
        return;
    // 이 안에서는 배치·하우징이 바뀌지 않으므로 하우징 구멍 계산 결과를 다시 씀 (속도)
    CalcCacheScope cache(scene);
    // 다시 그릴 판: 단면 하우징 + 판 부품 배치가 지나갈 수 있는 판 묶음 A 전부
    //   (판 부품은 대칭 하우징이 아니어도 빼기로 들어가고, 옮기거나 지우면 전에 뚫렸던 판도 원래대로 다시 그려야 함)
    QStringList targets;
    const QList<Housing> hs = sectionHousings(scene);
    for (int i = 0; i < hs.size(); ++i)
        targets << hs.at(i).uuid;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it)
        if (it.value().type == QLatin1String("MechExtrude") && !targets.contains(it.key()) &&
            it.value().props.value(QStringLiteral("BoolInto")).toString().isEmpty() &&
            prismSourceOf(scene, it.key()) == it.key() && !hasPlacements(scene, it.key()))
            targets << it.key();
    for (int i = 0; i < targets.size(); ++i) {
        // 스케치선을 끈 합친 판: 단면 외형(구멍 자리 끊김·해칭)을 다시 그림
        if (ExtrudeFeature::sketchHidden(scene, targets.at(i)))
            BoolMenu::refreshOutline(ctx, scene, targets.at(i));
        if (regenViews) {
            // 외형은 바로 위에서 그렸으므로 투상도 갱신 끝의 외형 다시 그리기는 건너뜀 (같은 외형을 두 번 그리던 것)
            SectionView::holdOutline(true);
            ProjectionView::regeneratePart(ctx, scene, targets.at(i));   // 평면·측면도의 구멍 숨은선
            SectionView::holdOutline(false);
        }
    }
}

QString PartPlacement::tagOf(const QString &placementUuid)
{
    return QString::fromLatin1(kTagPrefix) + placementUuid;
}

bool PartPlacement::isPlacementTag(const QString &tag)
{
    return tag.startsWith(QLatin1String(kTagPrefix));
}

QString PartPlacement::uuidOfTag(const QString &tag)
{
    return isPlacementTag(tag) ? tag.mid(int(qstrlen(kTagPrefix))) : QString();
}

QString PartPlacement::partAt(MyGraphicsScene *scene, const QPointF &pos)
{
    if (!scene)
        return QString();
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    // ① 부품 태그가 붙은 도형 (축 외형, 베어링 위쪽 단면, 회전체 해칭) 안이나 가까이
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        const QString id = items.at(i)->data(MECH_DATA_PART_ID).toString();
        if (id.isEmpty() || !reg->hasSymbol(id) || !placeableType(reg->symbolInfo(id).type))
            continue;
        const CadItem *ci = dynamic_cast<const CadItem *>(items.at(i));
        if (!ci || !items.at(i)->isVisible())
            continue;
        const QPainterPath p = items.at(i)->sceneTransform().map(ci->geometryPath());
        if (p.contains(pos) || items.at(i)->sceneBoundingRect().adjusted(-1.0, -1.0, 1.0, 1.0).contains(pos))
            return id;
    }
    // ② 태그 도형이 없거나(영역 방식 회전체) 아래쪽 단면(베어링)을 누름 → 부품 틀(길이 × 최대 지름) 안
    const QMap<QString, SymbolInfo> &all = reg->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechRevolve") &&
            it.value().type != QLatin1String("MechDeepGrooveBearing"))
            continue;
        SourceProfile sp;
        if (!sourceProfile(scene, it.key(), sp))
            continue;
        const double rMax = maxRadiusIn(sp.loops, 0.0, sp.L);
        if (pos.x() >= sp.left.x() - 1e-6 && pos.x() <= sp.left.x() + sp.L + 1e-6 &&
            std::fabs(pos.y() - sp.left.y()) <= rMax + 1e-6)
            return it.key();
    }
    // ③ 판형 부품 (단독 돌출 판, 합친 부품이면 묶음 A) — 판 공간 안
    const QString plate = ExtrudeFeature::plateAt(scene, pos, 0.0);
    if (!plate.isEmpty())
        return prismSourceOf(scene, plate);
    return QString();
}

bool PartPlacement::isPrism(MyGraphicsScene *scene, const QString &sourceUuid)
{
    return scene && !sourceUuid.isEmpty() && prismSourceOf(scene, sourceUuid) == sourceUuid;
}

bool PartPlacement::prismBox(MyGraphicsScene *scene, const QString &sourceUuid, QRectF &box, QStringList *members)
{
    PrismFrame f;
    if (!prismFrame(scene, sourceUuid, f) || f.a != sourceUuid)
        return false;
    box = f.box;
    if (members)
        *members = f.members;
    return true;
}

void PartPlacement::basePoints(MyGraphicsScene *scene, const QString &sourceUuid, QList<QPointF> &offsets,
                               QStringList &names)
{
    offsets.clear();
    names.clear();
    QRectF b;
    if (!prismBox(scene, sourceUuid, b))
        return;
    const double w = b.width(), h = b.height();
    offsets << QPointF(0.0, 0.0) << QPointF(w, 0.0) << QPointF(w * 0.5, h * 0.5) << QPointF(0.0, h) << QPointF(w, h);
    names << QObject::tr("왼쪽 아래") << QObject::tr("오른쪽 아래") << QObject::tr("가운데") << QObject::tr("왼쪽 위")
          << QObject::tr("오른쪽 위");
}

void PartPlacement::prismEdges(MyGraphicsScene *scene, const QString &sourceUuid, QList<QLineF> &vEdges,
                               QList<QLineF> &hEdges)
{
    vEdges.clear();
    hEdges.clear();
    if (!scene)
        return;
    CalcCacheScope cache(scene);                        // 판 모양 읽기(resolve)를 한 번만
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.key() == sourceUuid || it.value().type != QLatin1String("MechExtrude") ||
            !it.value().props.value(QStringLiteral("BoolInto")).toString().isEmpty())
            continue;
        PrismFrame f;
        if (!prismFrame(scene, it.key(), f) || f.a != it.key())
            continue;
        // 하우징 모양 = 묶음 모양에서 Z 를 꿰뚫는(Z 0 을 지나는) 빼기 판을 뺀 것 (단면 하우징의 빈 공간 벽 면)
        QPainterPath shape = f.shape;
        for (int m = 1; m < f.members.size(); ++m) {
            ExtrudeInfo bi;
            if (ExtrudeFeature::resolve(scene, f.members.at(m), bi) && bi.boolRole == ExtrudeInfo::BoolCutter &&
                bi.x0 < 1e-3 && bi.x1 > -1e-3 && !bi.rings.isEmpty())
                shape = shape.subtracted(ExtrudeFeature::ringsPath(bi.rings));
        }
        const QList<QPolygonF> polys = shape.toSubpathPolygons();
        for (int r = 0; r < polys.size(); ++r) {
            const QPolygonF &g = polys.at(r);
            for (int k = 0; k + 1 < g.size(); ++k) {
                const QPointF a = g.at(k), b = g.at(k + 1);
                if (QLineF(a, b).length() < 1e-6)
                    continue;
                if (std::fabs(a.x() - b.x()) < 1e-6)
                    vEdges << QLineF(a, b);
                else if (std::fabs(a.y() - b.y()) < 1e-6)
                    hEdges << QLineF(a, b);
            }
        }
    }
}

// 배치가 부품 합치기로 묶인 판 A (없으면 빈 문자열) · 그 방법 (A 의 "Bool" 항목)
QString placementBoolTarget(MyGraphicsScene *scene, const QString &placementUuid, int *op = nullptr)
{
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const QString a = reg->symbolInfo(placementUuid).props.value(QStringLiteral("BoolInto")).toString();
    if (a.isEmpty() || !reg->hasSymbol(a))
        return QString();
    if (op) {
        *op = ExtrudeFeature::BoolUnion;
        const QJsonArray es =
            QJsonDocument::fromJson(reg->symbolInfo(a).props.value(QStringLiteral("Bool")).toString().toUtf8()).array();
        for (int i = 0; i < es.size(); ++i)
            if (es.at(i).toObject().value(QStringLiteral("with")).toString() == placementUuid) {
                const QString k = es.at(i).toObject().value(QStringLiteral("op")).toString();
                if (k == ExtrudeFeature::boolOpKey(ExtrudeFeature::BoolSubtract))
                    *op = ExtrudeFeature::BoolSubtract;
                else if (k == ExtrudeFeature::boolOpKey(ExtrudeFeature::BoolIntersect))
                    *op = ExtrudeFeature::BoolIntersect;
            }
    }
    return a;
}

// 놓은 자리의 바깥 외형 (도면 X, Y) — 부품 속 구멍·빈 곳은 메움 (부품이 차지하는 공간 전체)
QPainterPath placedOuter(const PrismFrame &f, const SymbolInfo &pinfo)
{
    const QPointF bl = prismLeftBottom(f);
    const QPointF origin(pinfo.props.value(QStringLiteral("ox")).toDouble(), pinfo.props.value(QStringLiteral("oy")).toDouble());
    QTransform tr;
    tr.translate(origin.x() - bl.x(), origin.y() - bl.y());
    if (pinfo.props.value(QStringLiteral("Flip")).toBool())
        tr = QTransform(-1.0, 0.0, 0.0, 1.0, 2.0 * (bl.x() + f.box.width() * 0.5), 0.0) * tr;
    const QList<QPolygonF> polys = tr.map(f.shape).toSubpathPolygons();
    QPainterPath solid;
    solid.setFillRule(Qt::WindingFill);
    for (int r = 0; r < polys.size(); ++r) {
        QPolygonF g = polys.at(r);
        double a2 = 0.0;
        for (int k = 0; k < g.size(); ++k)
            a2 += g.at(k).x() * g.at((k + 1) % g.size()).y() - g.at((k + 1) % g.size()).x() * g.at(k).y();
        if (a2 < 0.0)
            std::reverse(g.begin(), g.end());           // 모두 같은 방향 → 섬은 바깥에 덮임
        solid.addPolygon(g);
        solid.closeSubpath();
    }
    return solid.simplified();
}

// 경로 → 단독 돌출 고리 (바깥 = 반시계)
QList<QPolygonF> outerRingsOf(const QPainterPath &path)
{
    QList<QPolygonF> out;
    const QList<QPolygonF> rings = path.toSubpathPolygons();
    for (int r = 0; r < rings.size(); ++r) {
        QPolygonF g = rings.at(r);
        if (g.size() > 1 && g.first() == g.last())
            g.removeLast();
        if (g.size() < 3)
            continue;
        double a2 = 0.0;
        for (int k = 0; k < g.size(); ++k)
            a2 += g.at(k).x() * g.at((k + 1) % g.size()).y() - g.at((k + 1) % g.size()).x() * g.at(k).y();
        if (a2 < 0.0)
            std::reverse(g.begin(), g.end());
        out << g;
    }
    return out;
}

QList<ExtrudeInfo> PartPlacement::prismMembers(MyGraphicsScene *scene, const QString &plateUuid)
{
    QList<ExtrudeInfo> out;
    if (!scene || plateUuid.isEmpty())
        return out;
    if (cacheOn(scene) && g_prismCutCache.contains(plateUuid))
        return g_prismCutCache.value(plateUuid);
    const QStringList ids = placements(scene);
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    PrismFrame h;
    // 판 묶음 A 이고, 그 자신이 배치 원본(부품도)이 아닐 때만 (원본 판은 부품이지 하우징이 아님)
    bool any = false;
    for (int i = 0; i < ids.size() && !any; ++i)
        any = isPrism(scene, reg->symbolInfo(ids.at(i)).props.value(QStringLiteral("Source")).toString());
    if (any && prismFrame(scene, plateUuid, h) && h.a == plateUuid && !hasPlacements(scene, plateUuid)) {
        for (int i = 0; i < ids.size(); ++i) {
            const SymbolInfo pinfo = reg->symbolInfo(ids.at(i));
            const QString src = pinfo.props.value(QStringLiteral("Source")).toString();
            PrismFrame f;
            if (src == plateUuid || !isPrism(scene, src) || !prismFrame(scene, src, f))
                continue;
            int op = ExtrudeFeature::BoolUnion;
            const bool mine = placementBoolTarget(scene, ids.at(i), &op) == plateUuid;
            QPainterPath solid = placedOuter(f, pinfo);
            ExtrudeInfo c;
            c.uuid = ids.at(i);
            c.name = pinfo.name;
            c.standalone = true;
            c.boolTarget = plateUuid;
            c.x0 = f.z0;
            c.x1 = f.z1;
            if (mine && op == ExtrudeFeature::BoolUnion) {
                // 부품 합치기로 이 판에 합친 배치 (2026-12-03) — 합친 판 B 와 같은 처리 (떨어져 있어도 그대로)
                c.boolRole = ExtrudeInfo::BoolMerged;
                c.rings = outerRingsOf(solid);
                if (!c.rings.isEmpty())
                    out << c;
                continue;
            }
            // 빼기: 지나가는 배치 · 부품 합치기로 뺀 배치
            if (!(f.z0 < h.z1 - 1e-6 && f.z1 > h.z0 + 1e-6))
                continue;                               // 깊이가 겹치지 않음
            if (!solid.intersects(h.shape))
                continue;                               // 하우징을 지나가지 않음
            // 하우징 재료와 겹치는 부분만 — 빼기 판의 변이 하우징 면 위에 오게 해야 측면도·평면도에
            //   벽 면에 뚫린 입구 윤곽이 모서리로 그려진다 (하우징 밖으로 나온 부분의 끝면은 허공이라 선이 없음)
            solid = solid.intersected(h.shape).simplified();
            if (solid.isEmpty())
                continue;
            c.boolRole = ExtrudeInfo::BoolCutter;
            c.rings = outerRingsOf(solid);
            if (!c.rings.isEmpty())
                out << c;
        }
    }
    if (cacheOn(scene))
        g_prismCutCache.insert(plateUuid, out);
    return out;
}

QString PartPlacement::boolTargetOf(MyGraphicsScene *scene, const QString &placementUuid, int *op)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(placementUuid))
        return QString();
    return placementBoolTarget(scene, placementUuid, op);
}

QPainterPath PartPlacement::placedShape(MyGraphicsScene *scene, const QString &placementUuid)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(placementUuid))
        return QPainterPath();
    const SymbolInfo pinfo = scene->symbolRegistry()->symbolInfo(placementUuid);
    if (pinfo.type != QLatin1String(kType))
        return QPainterPath();
    const QString src = pinfo.props.value(QStringLiteral("Source")).toString();
    if (!isPrism(scene, src)) {
        // 회전체 배치: 정면 윤곽 (축선 위·아래 대칭, 속 구멍은 메움 — 부품이 차지하는 공간)
        SourceProfile sp;
        if (!sourceProfile(scene, src, sp))
            return QPainterPath();
        for (int i = sp.loops.size() - 1; i >= 0; --i)
            if (sp.loops.at(i).hole)
                sp.loops.removeAt(i);
        return revolveShape(sp, QPointF(pinfo.props.value(QStringLiteral("ox")).toDouble(),
                                        pinfo.props.value(QStringLiteral("oy")).toDouble()),
                            pinfo.props.value(QStringLiteral("Flip")).toBool());
    }
    PrismFrame f;
    if (!prismFrame(scene, src, f))
        return QPainterPath();
    return placedOuter(f, pinfo);
}

bool PartPlacement::placedZRange(MyGraphicsScene *scene, const QString &placementUuid, double &z0, double &z1)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(placementUuid))
        return false;
    const QString src = scene->symbolRegistry()->symbolInfo(placementUuid).props.value(QStringLiteral("Source")).toString();
    if (isRevolvePlacement(scene, placementUuid)) {
        SourceProfile sp;
        if (!sourceProfile(scene, src, sp))
            return false;
        const double zc = placementZ(scene, placementUuid), r = maxRadiusIn(sp.loops, 0.0, sp.L);
        z0 = zc - r;
        z1 = zc + r;
        return true;
    }
    PrismFrame f;
    if (!prismFrame(scene, src, f))
        return false;
    z0 = f.z0;
    z1 = f.z1;
    return true;
}

bool PartPlacement::isMergeableRevolve(MyGraphicsScene *scene, const QString &placementUuid)
{
    if (!isRevolvePlacement(scene, placementUuid))
        return false;
    const QString t = scene->symbolRegistry()
                          ->symbolInfo(scene->symbolRegistry()->symbolInfo(placementUuid).props.value(QStringLiteral("Source")).toString())
                          .type;
    return t == QLatin1String("MechShaft") || t == QLatin1String("MechRevolve");
}

QList<ExtrudeInfo> PartPlacement::revolveMembers(MyGraphicsScene *scene, const QString &plateUuid)
{
    QList<ExtrudeInfo> out;
    if (!scene || plateUuid.isEmpty())
        return out;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const QStringList ids = placements(scene);
    for (int i = 0; i < ids.size(); ++i) {
        int op = ExtrudeFeature::BoolUnion;
        if (placementBoolTarget(scene, ids.at(i), &op) != plateUuid || op != ExtrudeFeature::BoolUnion ||
            !isRevolvePlacement(scene, ids.at(i)))
            continue;
        const SymbolInfo pinfo = reg->symbolInfo(ids.at(i));
        ExtrudeInfo c;
        c.uuid = ids.at(i);
        c.name = pinfo.name;
        c.standalone = true;
        c.boolTarget = plateUuid;
        c.boolRole = ExtrudeInfo::BoolMerged;
        if (!placedZRange(scene, ids.at(i), c.x0, c.x1))
            continue;
        c.rings = outerRingsOf(placedShape(scene, ids.at(i)));
        if (!c.rings.isEmpty())
            out << c;
    }
    return out;
}

QPainterPath PartPlacement::revolveSliceAt(MyGraphicsScene *scene, const QString &placementUuid, double z)
{
    if (!isRevolvePlacement(scene, placementUuid))
        return QPainterPath();
    const SymbolInfo pinfo = scene->symbolRegistry()->symbolInfo(placementUuid);
    SourceProfile sp;
    if (!sourceProfile(scene, pinfo.props.value(QStringLiteral("Source")).toString(), sp))
        return QPainterPath();
    const double dz = z - placementZ(scene, placementUuid);
    if (std::fabs(dz) >= maxRadiusIn(sp.loops, 0.0, sp.L) - 1e-9)
        return QPainterPath();                          // 이 깊이는 부품을 지나지 않음
    return revolveShape(slicedProfile(sp, dz),
                        QPointF(pinfo.props.value(QStringLiteral("ox")).toDouble(), pinfo.props.value(QStringLiteral("oy")).toDouble()),
                        pinfo.props.value(QStringLiteral("Flip")).toBool());
}

QString PartPlacement::prismPlacementAt(MyGraphicsScene *scene, const QPointF &pos, bool freeOnly)
{
    if (!scene)
        return QString();
    const QStringList ids = placements(scene);
    for (int i = 0; i < ids.size(); ++i) {
        if (isHidden(scene, ids.at(i)))
            continue;
        if (freeOnly && !scene->symbolRegistry()->symbolInfo(ids.at(i)).props.value(QStringLiteral("BoolInto")).toString().isEmpty())
            continue;
        if (isRevolvePlacement(scene, ids.at(i)) && !isMergeableRevolve(scene, ids.at(i)))
            continue;                                   // 베어링 배치는 합치기 대상 아님
        if (placedShape(scene, ids.at(i)).contains(pos))
            return ids.at(i);
    }
    return QString();
}

bool PartPlacement::sourceFrame(MyGraphicsScene *scene, const QString &sourceUuid, QPointF &left, double &length,
                                QString *why)
{
    // 판형 부품: 정면 외곽 상자의 왼쪽 아래 + 폭
    PrismFrame f;
    if (scene && scene->symbolRegistry()->hasSymbol(sourceUuid) &&
        scene->symbolRegistry()->symbolInfo(sourceUuid).type == QLatin1String("MechExtrude")) {
        if (!prismFrame(scene, sourceUuid, f) || f.a != sourceUuid) {
            if (why)
                *why = QStringLiteral("배치할 수 없는 판입니다 (돌기·파내기·모서리 R 은 그 판 부품을 고르세요).");
            return false;
        }
        left = prismLeftBottom(f);
        length = f.box.width();
        return true;
    }
    SourceProfile sp;
    if (!sourceProfile(scene, sourceUuid, sp, why))
        return false;
    left = sp.left;
    length = sp.L;
    return true;
}

double PartPlacement::partLength(MyGraphicsScene *scene, const QString &sourceUuid)
{
    QPointF left;
    double L = 0.0;
    return sourceFrame(scene, sourceUuid, left, L) ? L : 0.0;
}

void PartPlacement::segmentCenters(MyGraphicsScene *scene, const QString &sourceUuid, QList<double> &centers,
                                   QList<double> &diameters)
{
    centers.clear();
    diameters.clear();
    ShaftParams params;
    if (shaftParams(scene, sourceUuid, params)) {
        double x = 0.0;
        for (int i = 0; i < params.segments.size(); ++i) {
            const ShaftSegment &sg = params.segments.at(i);
            centers << x + sg.length * 0.5;
            diameters << sg.diameter;
            x += sg.length;
        }
        return;
    }
    // 베어링·단면 회전체: 부품 전체 가운데 하나
    const double L = partLength(scene, sourceUuid);
    centers << L * 0.5;
    diameters << 0.0;
}

bool PartPlacement::isShaft(MyGraphicsScene *scene, const QString &sourceUuid)
{
    return scene && scene->symbolRegistry()->hasSymbol(sourceUuid) &&
           scene->symbolRegistry()->symbolInfo(sourceUuid).type == QLatin1String("MechShaft");
}

QPainterPath PartPlacement::ghostPath(MyGraphicsScene *scene, const QString &sourceUuid, bool flip)
{
    QPainterPath path;
    ShaftParams params;
    if (shaftParams(scene, sourceUuid, params)) {
        const ShaftGeometry geo = ShaftBuilder::build(params, QPointF(0.0, 0.0));
        Mirror mr;
        mr.on = flip;
        mr.cx = params.totalLength() * 0.5;
        if (!geo.outline.empty()) {
            path.moveTo(mr.p(geo.outline[0].toPointF()));
            for (size_t i = 1; i < geo.outline.size(); ++i)
                path.lineTo(mr.p(geo.outline[i].toPointF()));
            path.closeSubpath();
        }
        for (int i = 0; i < geo.edgeLines.size(); ++i) {
            const QLineF l = mr.l(geo.edgeLines.at(i));
            path.moveTo(l.p1());
            path.lineTo(l.p2());
        }
        if (geo.hasCenterLine) {
            const QLineF l = mr.l(geo.centerLine);
            path.moveTo(l.p1());
            path.lineTo(l.p2());
        }
        return path;
    }
    // 판형 부품: 정면 모양 (왼쪽 아래 = 0,0, 뒤집기 = 상자 가운데 세로선 기준)
    PrismFrame f;
    if (isPrism(scene, sourceUuid) && prismFrame(scene, sourceUuid, f)) {
        QTransform t;
        t.translate(-f.box.left(), -f.box.top());
        if (flip)
            t = t * QTransform(-1.0, 0.0, 0.0, 1.0, f.box.width(), 0.0);
        return t.map(f.shape);
    }
    // 베어링·회전체: 위·아래 단면 외형 + 중심선
    SourceProfile sp;
    if (!sourceProfile(scene, sourceUuid, sp))
        return path;
    path = revolveShape(sp, QPointF(0.0, 0.0), flip);
    path.moveTo(-2.0, 0.0);
    path.lineTo(sp.L + 2.0, 0.0);
    return path;
}

QList<double> PartPlacement::axisLines(MyGraphicsScene *scene)
{
    QList<double> out;
    if (!scene)
        return out;
    // 회전체 배치만 (판형 부품 배치의 oy 는 상자 아래 변이라 축선이 아님)
    const QList<PlacedProfile> pps = placedProfiles(scene);
    for (int i = 0; i < pps.size(); ++i) {
        const double y = pps.at(i).oy;
        bool seen = false;
        for (int k = 0; k < out.size() && !seen; ++k)
            seen = std::fabs(out.at(k) - y) <= kAxisTol;
        if (!seen)
            out << y;
    }
    return out;
}

QList<double> PartPlacement::shoulderFaces(MyGraphicsScene *scene, double axisY)
{
    QList<double> xs;
    if (!scene)
        return xs;
    // 그 축선에 놓인 부품의 단 경계·끝면
    const QList<PlacedProfile> pps = placedProfiles(scene);
    for (int i = 0; i < pps.size(); ++i) {
        if (std::fabs(pps.at(i).oy - axisY) > kAxisTol)
            continue;
        const QList<double> f = profileFaces(pps.at(i).sp);
        for (int k = 0; k < f.size(); ++k)
            xs << toDrawingX(f.at(k), pps.at(i).ox, pps.at(i).sp.L, pps.at(i).flip);
    }
    // 하우징 벽 면 (축선 높이에서 재료 구간의 양 끝)
    const QList<HousingHead> heads = housingHeads(scene);
    for (int i = 0; i < heads.size(); ++i) {
        const QList<QPair<double, double>> spans =
            insideSpans(housingSliceAt(scene, heads.at(i).uuid, 0.5 * (heads.at(i).z0 + heads.at(i).z1)), axisY);
        for (int s = 0; s < spans.size(); ++s)
            xs << spans.at(s).first << spans.at(s).second;
    }
    std::sort(xs.begin(), xs.end());
    QList<double> out;
    for (int i = 0; i < xs.size(); ++i)
        if (out.isEmpty() || xs.at(i) - out.last() > kEps)
            out << xs.at(i);
    return out;
}

void PartPlacement::snapTargets(MyGraphicsScene *scene, QList<double> &axes, QList<QList<double>> &faces)
{
    axes.clear();
    faces.clear();
    if (!scene)
        return;
    CalcCacheScope cache(scene);                        // 축선마다 하우징·부품 단면을 다시 만들지 않음
    axes = axisLines(scene);
    for (int i = 0; i < axes.size(); ++i)
        faces << shoulderFaces(scene, axes.at(i));
}

QString PartPlacement::place(IAppContext *ctx, MyGraphicsScene *scene, const QString &sourceUuid, const QPointF &origin,
                             bool flip, const HoleSpec &holes, QString *error, bool regenViews, const DepthSpec &depth)
{
    QPointF left;
    double L = 0.0;
    QString why;
    if (!ctx || !scene || !sourceFrame(scene, sourceUuid, left, L, &why)) {
        if (error)
            *error = why.isEmpty() ? QStringLiteral("배치할 부품(축·베어링·단면 회전체·판)을 찾지 못했습니다.") : why;
        return QString();
    }
    QUndoStack *undo = ctx->undoStack();
    if (undo)
        undo->beginMacro(QStringLiteral("부품 배치"));
    QMap<QString, QVariant> props;
    props[QStringLiteral("Source")] = sourceUuid;
    props[QStringLiteral("Flip")] = flip;
    if (!isPrism(scene, sourceUuid)) {
        props[QStringLiteral("DepthMode")] = depth.mode;   // 축선 깊이 (2026-12-03)
        props[QStringLiteral("DepthVal")] = depth.value;
    }
    if (isShaft(scene, sourceUuid)) {
        props[QStringLiteral("HoleMode")] = holes.mode;          // 하우징 구멍 (조립 2단계)
        props[QStringLiteral("HoleClear")] = holes.clearance;
        props[QStringLiteral("HoleTol")] = holes.tolerance;
    } else if (isPrism(scene, sourceUuid)) {
        // 판형 부품: 하우징 구멍·끼워진 축 없음 (ox/oy = 놓은 상자 왼쪽 아래)
    } else {
        // 베어링·커버: 끼워진 축 배치를 기록 (그 축을 옮기면 따라감)
        const QString mount = mountFor(scene, origin, L);
        if (!mount.isEmpty())
            props[QStringLiteral("Mount")] = mount;
    }
    const QString srcName = scene->symbolRegistry()->symbolInfo(sourceUuid).name;
    // 이름: "<원본> 배치-N" (예: 축-1 배치-1). 기준 도형 없음 → ox/oy 가 곧 놓은 자리
    const QString uuid = MechPartTag::registerPart(scene, undo, nullptr, QString::fromLatin1(kType),
                                                   srcName + QStringLiteral(" 배치"), props, origin, 0.0, &origin);
    if (!uuid.isEmpty()) {
        drawPlacement(ctx, scene, uuid);
        refreshHousings(ctx, scene, regenViews);   // 하우징 구멍: 단면 외형 끊기·해칭 (+ 평면도 숨은선)
    }
    if (undo)
        undo->endMacro();
    if (uuid.isEmpty() && error)
        *error = QStringLiteral("배치 기록을 만들지 못했습니다.");
    return uuid;
}

PartPlacement::CacheScope::CacheScope(MyGraphicsScene *scene)
{
    if (g_cacheDepth == 0) {
        clearCalcCache();
        g_cacheScene = scene;
        ++g_cacheGen;
    }
    ++g_cacheDepth;
}

PartPlacement::CacheScope::~CacheScope()
{
    if (--g_cacheDepth == 0) {
        clearCalcCache();
        g_cacheScene = nullptr;
    }
}

bool PartPlacement::calcCacheActive(MyGraphicsScene *scene)
{
    return cacheOn(scene);
}

int PartPlacement::calcCacheGeneration()
{
    return g_cacheGen;
}

void PartPlacement::redraw(IAppContext *ctx, MyGraphicsScene *scene, const QString &placementUuid)
{
    if (!ctx || !scene || !scene->symbolRegistry()->hasSymbol(placementUuid))
        return;
    removePlacementLines(ctx, scene, placementUuid);
    drawPlacement(ctx, scene, placementUuid);
    // 숨긴 배치는 새로 그린 선도 숨김
    if (isHidden(scene, placementUuid))
        setHidden(scene, placementUuid, true);
}

QString PartPlacement::placementOfItem(const QGraphicsItem *item)
{
    if (!item)
        return QString();
    const QString tag = item->data(MECH_VIEW_ID).toString();
    return isPlacementTag(tag) ? uuidOfTag(tag) : QString();
}

bool PartPlacement::isHidden(MyGraphicsScene *scene, const QString &placementUuid)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(placementUuid))
        return false;
    return scene->symbolRegistry()->symbolInfo(placementUuid).props.value(QStringLiteral("Hidden")).toBool();
}

bool PartPlacement::setHidden(MyGraphicsScene *scene, const QString &placementUuid, bool hidden)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(placementUuid))
        return false;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    SymbolInfo info = reg->symbolInfo(placementUuid);
    if (info.type != QLatin1String(kType))
        return false;
    const bool changed = info.props.value(QStringLiteral("Hidden")).toBool() != hidden;
    if (hidden)
        info.props.insert(QStringLiteral("Hidden"), true);
    else
        info.props.remove(QStringLiteral("Hidden"));
    reg->registerSymbol(placementUuid, info);
    // 이 배치의 선(태그가 같은 도형)을 감추거나 보인다. 숨기면 선택도 푼다.
    const QString tag = tagOf(placementUuid);
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        QGraphicsItem *it = items.at(i);
        if (it->data(MECH_VIEW_ID).toString() != tag)
            continue;
        if (hidden)
            it->setSelected(false);
        it->setVisible(!hidden);
    }
    return changed;
}

QString PartPlacement::placementAt(MyGraphicsScene *scene, const QPointF &pos)
{
    if (!scene)
        return QString();
    // 검색 범위 = 화면 5픽셀
    double tol = 5.0;
    if (!scene->views().isEmpty()) {
        const double sc = std::fabs(scene->views().constFirst()->viewportTransform().m11());
        if (sc > 0.0001)
            tol = 5.0 / sc;
    }
    const QRectF box(pos.x() - tol, pos.y() - tol, 2.0 * tol, 2.0 * tol);
    const QList<QGraphicsItem *> items = scene->items(box, Qt::IntersectsItemShape);
    // 가장 가까운 배치 선 (해칭은 영역 안이면 거리 0 으로 봄)
    QString best;
    double bestDist = std::numeric_limits<double>::max();
    for (int i = 0; i < items.size(); ++i) {
        QGraphicsItem *it = items.at(i);
        if (!it->isVisible())
            continue;
        const QString id = placementOfItem(it);
        if (id.isEmpty())
            continue;
        const CadItem *ci = dynamic_cast<const CadItem *>(it);
        double d = 0.0;
        if (ci) {
            const QPainterPath path = it->sceneTransform().map(ci->geometryPath());
            if (!path.contains(pos)) {
                // 경로를 따라 가장 가까운 점까지 거리 (잘게 나눈 점으로 근사)
                d = std::numeric_limits<double>::max();
                const int n = 64;
                for (int k = 0; k <= n; ++k) {
                    const QPointF q = path.pointAtPercent(double(k) / n);
                    d = std::min(d, QLineF(pos, q).length());
                }
            }
        }
        if (d < bestDist) {
            bestDist = d;
            best = id;
        }
    }
    return best;
}

bool PartPlacement::execContextMenu(IAppContext *ctx, MyGraphicsScene *scene, const QPointF &pos)
{
    const QString id = placementAt(scene, pos);
    if (id.isEmpty())
        return false;
    QMenu menu;
    menu.addSection(scene->symbolRegistry()->symbolInfo(id).name);
    QAction *hide = menu.addAction(QObject::tr("안보이기"));
    QAction *remove = menu.addAction(QObject::tr("제거"));
    QAction *chosen = menu.exec(QCursor::pos());
    const QString name = scene->symbolRegistry()->symbolInfo(id).name;
    if (chosen == remove) {
        // 배치에서 제거 (원본 도면 보존, 하우징 구멍 없어짐)
        const int before = placements(scene).size();
        if (removePlacement(ctx, scene, id) && ctx && ctx->commandDock()) {
            const int extra = before - placements(scene).size() - 1;   // 같이 지운 베어링·커버 수
            QString msg = QObject::tr("'%1' 배치를 제거했습니다").arg(name);
            if (extra > 0)
                msg += QObject::tr(" (끼워진 부품 %1개 포함)").arg(extra);
            msg += QObject::tr(" — 원본 도면은 그대로, 하우징 구멍은 원상 복구 (되돌리기 Ctrl+Z).");
            ctx->commandDock()->logMessage(msg, CommandDock::Info);
        }
        return true;
    }
    if (chosen != hide)
        return true;                                    // 메뉴를 닫음 — 다른 메뉴는 띄우지 않음
    setHidden(scene, id, true);
    if (ctx && ctx->commandDock())
        ctx->commandDock()->logMessage(
            QObject::tr("'%1' 을(를) 안보이게 했습니다 — 다시 보려면 3D 기계용 > 배치된 부품 보이기.")
                .arg(scene->symbolRegistry()->symbolInfo(id).name),
            CommandDock::Info);
    return true;
}

bool PartPlacement::removePlacement(IAppContext *ctx, MyGraphicsScene *scene, const QString &placementUuid)
{
    if (!scene || placementUuid.isEmpty())
        return false;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    if (!reg->hasSymbol(placementUuid))
        return false;
    // 지울 배치 = 이 배치 + 여기에 끼워진(Mount) 베어링·커버 배치 (끼워진 것에 또 끼워진 것까지)
    QStringList targets;
    targets << placementUuid;
    const QStringList all = placements(scene);
    for (int t = 0; t < targets.size(); ++t) {
        for (int i = 0; i < all.size(); ++i) {
            const QString mount = reg->symbolInfo(all.at(i)).props.value(QStringLiteral("Mount")).toString();
            if (mount == targets.at(t) && !targets.contains(all.at(i)))
                targets << all.at(i);
        }
    }
    QUndoStack *undo = ctx ? ctx->undoStack() : nullptr;
    if (undo)
        undo->beginMacro(QObject::tr("배치 제거"));
    for (int t = 0; t < targets.size(); ++t) {
        const QString id = targets.at(t);
        // 부품 합치기로 판에 합친 배치면 그 판의 합치기 목록에서도 뺌 (판 외형·투상도는 아래 refreshHousings 가 다시 그림)
        if (!boolTargetOf(scene, id).isEmpty())
            ExtrudeFeature::clearBool(scene, undo, id);
        // 배치 선 지우기 (레이어 뿌리 아래 있는 선 — 숨긴 선 포함)
        removePlacementLines(ctx, scene, id);
        // 배치 기록 지우기
        if (undo)
            undo->push(new UnregisterSymbolCommand(reg, id, reg->symbolInfo(id)));
        else
            reg->unregisterSymbol(id);
    }
    // 하우징 구멍 다시 계산 → 지운 배치가 낸 구멍이 없어짐 (단면 외형·투상도도 다시 그림)
    refreshHousings(ctx, scene, true);
    if (undo)
        undo->endMacro();
    return true;
}

void PartPlacement::applyHidden(MyGraphicsScene *scene)
{
    const QStringList ids = placements(scene);
    for (int i = 0; i < ids.size(); ++i)
        if (isHidden(scene, ids.at(i)))
            setHidden(scene, ids.at(i), true);
}

int PartPlacement::redrawAll(IAppContext *ctx, MyGraphicsScene *scene)
{
    const QStringList ids = placements(scene);
    for (int i = 0; i < ids.size(); ++i)
        redraw(ctx, scene, ids.at(i));
    return ids.size();
}

bool PartPlacement::hasPlacements(MyGraphicsScene *scene, const QString &sourceUuid)
{
    if (!scene)
        return false;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it)
        if (it.value().type == QLatin1String(kType) &&
            it.value().props.value(QStringLiteral("Source")).toString() == sourceUuid)
            return true;
    return false;
}

bool PartPlacement::onPlacedShaftDrawing(MyGraphicsScene *scene, const QString &sourceUuid)
{
    if (!scene || hasPlacements(scene, sourceUuid))
        return false;                                   // 배치된 원본은 원래 배치본으로 나옴
    QPointF left;
    double L = 0.0;
    if (!sourceFrame(scene, sourceUuid, left, L))
        return false;
    // 원본 축 중 배치가 있는 것: 같은 축선(Y)에 놓이고 길이 범위가 겹치면 그 축에 끼워진 부품
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechShaft") || it.key() == sourceUuid || !hasPlacements(scene, it.key()))
            continue;
        QPointF sl;
        double sL = 0.0;
        if (!sourceFrame(scene, it.key(), sl, sL) || std::fabs(sl.y() - left.y()) > kAxisTol)
            continue;
        if (std::min(sl.x() + sL, left.x() + L) - std::max(sl.x(), left.x()) > kEps)
            return true;
    }
    return false;
}

QStringList PartPlacement::placements(MyGraphicsScene *scene)
{
    QStringList out;
    if (!scene)
        return out;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it)
        if (it.value().type == QLatin1String(kType))
            out << it.key();
    return out;
}

int PartPlacement::followMove(IAppContext *ctx, MyGraphicsScene *scene, QUndoStack *undo,
                              const QSet<QGraphicsItem *> &moved, const QPointF &delta, const QStringList &movedPlates)
{
    int count = 0;
    if (!scene || moved.isEmpty() || std::hypot(delta.x(), delta.y()) < 1e-12)
        return count;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const QStringList ids = placements(scene);
    const QList<QGraphicsItem *> items = scene->items();
    QSet<QString> movedIds;
    for (int p = 0; p < ids.size(); ++p) {
        const QString tag = tagOf(ids.at(p));
        bool any = false, allMoved = true;
        for (int i = 0; i < items.size() && allMoved; ++i) {
            if (items.at(i)->data(MECH_VIEW_ID).toString() != tag)
                continue;
            any = true;
            allMoved = moved.contains(items.at(i));
        }
        // 부품 합치기로 합친 판이 따라갔으면 그 배치도 (배치 선이 없거나 일부만 옮겨졌어도)
        const QString into = reg->symbolInfo(ids.at(p)).props.value(QStringLiteral("BoolInto")).toString();
        const bool withPlate = !into.isEmpty() && movedPlates.contains(into);
        if (!withPlate && (!any || !allMoved))
            continue;                                   // 배치 선 일부만 옮김 → 배치는 그대로
        shiftRecord(reg, undo, ids.at(p), delta);
        movedIds.insert(ids.at(p));
        ++count;
    }
    // 옮긴 축 배치에 끼워진 베어링·커버 (선은 안 옮겨졌음) → 기록을 옮기고 선을 다시 그림
    for (int p = 0; p < ids.size(); ++p) {
        if (movedIds.contains(ids.at(p)))
            continue;
        const QString mount = reg->symbolInfo(ids.at(p)).props.value(QStringLiteral("Mount")).toString();
        if (mount.isEmpty() || !movedIds.contains(mount))
            continue;
        shiftRecord(reg, undo, ids.at(p), delta);
        if (ctx)
            redraw(ctx, scene, ids.at(p));
        ++count;
    }
    return count;
}

int PartPlacement::syncAfterErase(MyGraphicsScene *scene, QUndoStack *undo, const QSet<QString> &touchedTags)
{
    if (!scene || touchedTags.isEmpty())
        return 0;
    // 아직 선이 남은 배치 태그
    QSet<QString> alive;
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        const QString v = items.at(i)->data(MECH_VIEW_ID).toString();
        if (isPlacementTag(v))
            alive.insert(v);
    }
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    int removed = 0;
    for (QSet<QString>::const_iterator t = touchedTags.constBegin(); t != touchedTags.constEnd(); ++t) {
        if (!isPlacementTag(*t) || alive.contains(*t))
            continue;
        const QString id = uuidOfTag(*t);
        if (!reg->hasSymbol(id))
            continue;
        if (undo)
            undo->push(new UnregisterSymbolCommand(reg, id, reg->symbolInfo(id)));
        else
            reg->unregisterSymbol(id);
        ++removed;
    }
    // 축 배치를 지웠으면 거기 끼워진 베어링·커버의 Mount 는 끊긴 채로 남는다 (다음 따라가기에서 무시됨)
    return removed;
}

// ── 하우징 투상도 안의 배치 부품 (2026-12-03) ─────────────────────────────
namespace {
// 하우징 재료가 점 q(도면 X, Y)에서 보는 쪽(+n)으로 가리는가 — 그 깊이의 하우징 재료(slice)로 판정
bool occludedToward(const QPainterPath &slice, const QPointF &q, const QPointF &n, double reach, double tol)
{
    if (slice.isEmpty())
        return false;
    const QPointF w(-n.y(), n.x());
    QPolygonF ray;
    const QPointF a = q + n * tol, b = q + n * reach;
    ray << a + w * (tol * 0.5) << b + w * (tol * 0.5) << b - w * (tol * 0.5) << a - w * (tol * 0.5);
    QPainterPath rp;
    rp.addPolygon(ray);
    rp.closeSubpath();
    return slice.intersects(rp);
}

// 부품 좌표 선분 sgm (도면 X, 깊이 Z) 의 t 자리가 보는 쪽에서 보이는가 (깊이마다 하우징 재료를 캐시)
bool sampleVisible(MyGraphicsScene *scene, const QString &plateUuid, QHash<int, QPainterPath> &slices, const QLineF &sgm,
                   double t, double axisY, const QPointF &n, double reach, double tol)
{
    const QPointF m = sgm.pointAt(t);
    const int zKey = qRound(m.y() * 100.0);
    if (!slices.contains(zKey))
        slices.insert(zKey, housingSliceAt(scene, plateUuid, m.y()));
    return !occludedToward(slices.value(zKey), QPointF(m.x(), axisY), n, reach, tol);
}

// 보이는 쪽 a(보임)와 안 보이는 쪽 b 사이 경계 t (이분 탐색 — 표본 간격만큼 선이 짧게 끊기지 않게)
double visibleBoundary(MyGraphicsScene *scene, const QString &plateUuid, QHash<int, QPainterPath> &slices,
                       const QLineF &sgm, double a, double b, double axisY, const QPointF &n, double reach, double tol)
{
    for (int it = 0; it < 14; ++it) {
        const double mid = 0.5 * (a + b);
        if (sampleVisible(scene, plateUuid, slices, sgm, mid, axisY, n, reach, tol))
            a = mid;
        else
            b = mid;
    }
    return a;
}
} // namespace

void PartPlacement::drawInHousingView(IAppContext *ctx, MyGraphicsScene *scene, const QString &plateUuid,
                                      const QString &viewId, int kind, double param, const QString &partLayer)
{
    if (!ctx || !scene || !ctx->entityFactory() || viewId.isEmpty())
        return;
    // 뷰 축 (PlateView 와 같은 식): 판 점 P·깊이 Z → c + u·((P − a0)·u) − n·Z
    QPointF n;
    if (ProjectionView::isFaceKind(kind))
        return;                                         // 보조 투상도는 아직 (가로·세로 축 뷰만)
    if (kind == ProjectionView::Right)
        n = QPointF(1.0, 0.0);
    else if (kind == ProjectionView::Left)
        n = QPointF(-1.0, 0.0);
    else if (kind == ProjectionView::Top)
        n = QPointF(0.0, 1.0);
    else
        return;
    ExtrudeInfo ei;
    QPointF a0, ref;
    if (!PlateView::frame(scene, plateUuid, ei, a0, ref))
        return;
    const QPointF u(-n.y(), n.x());
    const QPointF c = ProjectionView::anchorFor(kind, a0, 0.0, param);
    const QRectF hb = ExtrudeFeature::ringsPath(ei.rings).boundingRect();
    const double reach = 4.0 * std::max(1.0, std::max(hb.width(), hb.height())) + 1.0;
    const QList<HousingHead> heads = housingHeads(scene);
    const QList<PlacedProfile> pps = placedProfiles(scene);
    DrawKit baseKit;
    bool kitReady = false;
    EntityFactory *ef = ctx->entityFactory();
    for (int p = 0; p < pps.size(); ++p) {
        const PlacedProfile &pp = pps.at(p);
        if (pp.sp.L <= 1e-9)
            continue;
        // 부품 합치기로 이 판에 묶인 회전체 (2026-12-03): 하우징을 지나지 않고 면에 붙어 있어도 이 판의 투상도에 그림
        int op = ExtrudeFeature::BoolUnion;
        const bool mine = boolTargetOf(scene, pp.uuid, &op) == plateUuid;
        const bool keepLines = pp.props.value(QStringLiteral("BoolKeepLines")).toBool();
        if (mine && op != ExtrudeFeature::BoolUnion && !keepLines)
            continue;                                   // 빼기(흡수): 하우징 구멍이 대신 그림
        const int hi = hostIndexAt(heads, pp.oy, pp.ox, pp.ox + pp.sp.L);
        if (!mine && (hi < 0 || heads.at(hi).uuid != plateUuid))
            continue;                                   // 이 하우징을 지나가는 배치만
        if (isHidden(scene, pp.uuid))
            continue;                                   // 숨긴 배치 제외
        if (!kitReady) {
            baseKit = drawKit(ctx, scene);
            kitReady = true;
        }
        DrawKit k = baseKit;
        if (mine && op == ExtrudeFeature::BoolUnion && !keepLines && !partLayer.isEmpty()) {
            k.body = partLayer;                         // 합친(흡수) 회전체 = 하우징 외형선 레이어
            k.bodyPen = AbstractTool::layerPenFor(ctx, partLayer);
        }
        const double tol = std::max(1e-3, 1e-4 * pp.sp.L);
        const double rMax = maxRadiusIn(pp.sp.loops, 0.0, pp.sp.L);
        const bool along = std::fabs(u.x()) > 0.99;     // 평면도: 축이 뷰 가로 방향 → 띠 모양
        if (along) {
            // 깊이 z 마다 하우징 재료 (가림 판정) — 위·아래 윤곽 깊이 두 개와 축선 깊이
            QHash<int, QPainterPath> slices;
            QList<QLineF> segs;                         // 부품 좌표 (도면 X, 깊이 Z) 의 선분
            // ① 바깥 윤곽: 단면 고리를 깊이 위·아래로 (구멍 고리 제외)
            for (int i = 0; i < pp.sp.loops.size(); ++i) {
                if (pp.sp.loops.at(i).hole)
                    continue;
                const QPolygonF &g = pp.sp.loops.at(i).pts;
                for (int kk = 0; kk < g.size(); ++kk) {
                    const QPointF a = g.at(kk), b = g.at((kk + 1) % g.size());
                    if (a.y() < tol && b.y() < tol)
                        continue;                       // 축 위 변 (윤곽 아님)
                    for (int sg = -1; sg <= 1; sg += 2)
                        segs << QLineF(toDrawingX(a.x(), pp.ox, pp.sp.L, pp.flip), pp.oz + sg * a.y(),
                                       toDrawingX(b.x(), pp.ox, pp.sp.L, pp.flip), pp.oz + sg * b.y());
                }
            }
            // ② 꼭짓점마다 가로선 (턱·모따기 시작 = 정면에서 보이는 둘레 모서리), 양 끝 면은 ①에 이미 있음
            for (int i = 0; i < pp.sp.loops.size(); ++i) {
                if (pp.sp.loops.at(i).hole)
                    continue;
                const QPolygonF &g = pp.sp.loops.at(i).pts;
                for (int kk = 0; kk < g.size(); ++kk) {
                    const double xl = g.at(kk).x(), r = g.at(kk).y();
                    if (r < tol || xl < tol || xl > pp.sp.L - tol)
                        continue;
                    const double xd = toDrawingX(xl, pp.ox, pp.sp.L, pp.flip);
                    segs << QLineF(xd, pp.oz - r, xd, pp.oz + r);
                }
            }
            // 선분마다 잘게 나눠 보이는 곳만 그림 (하우징 재료가 보는 쪽에 있으면 가려짐). 경계는 이분 탐색으로 정확히
            QSet<QString> drawn;
            for (int sIdx = 0; sIdx < segs.size(); ++sIdx) {
                const QLineF &sgm = segs.at(sIdx);
                const int nSamp = 24;
                QVector<bool> vis(nSamp + 1);
                for (int t = 0; t <= nSamp; ++t)
                    vis[t] = sampleVisible(scene, plateUuid, slices, sgm, double(t) / nSamp, pp.oy, n, reach, tol);
                int t = 0;
                while (t <= nSamp) {
                    if (!vis.at(t)) {
                        ++t;
                        continue;
                    }
                    const int r0 = t;
                    while (t + 1 <= nSamp && vis.at(t + 1))
                        ++t;
                    const int r1 = t;
                    double ta = double(r0) / nSamp, tb = double(r1) / nSamp;
                    if (r0 > 0)                         // 앞쪽 경계: r0−1(가림) ~ r0(보임)
                        ta = visibleBoundary(scene, plateUuid, slices, sgm, ta, double(r0 - 1) / nSamp, pp.oy, n, reach, tol);
                    if (r1 < nSamp)                     // 뒤쪽 경계: r1(보임) ~ r1+1(가림)
                        tb = visibleBoundary(scene, plateUuid, slices, sgm, tb, double(r1 + 1) / nSamp, pp.oy, n, reach, tol);
                    ++t;
                    const QPointF pa = sgm.pointAt(ta), pb = sgm.pointAt(tb);
                    const QPointF va = c + u * ((pa.x() - a0.x()) * u.x() + (pp.oy - a0.y()) * u.y()) - n * pa.y();
                    const QPointF vb = c + u * ((pb.x() - a0.x()) * u.x() + (pp.oy - a0.y()) * u.y()) - n * pb.y();
                    if (QLineF(va, vb).length() <= tol)
                        continue;
                    const QString key = QStringLiteral("%1,%2,%3,%4").arg(qRound64(va.x() * 1e3)).arg(qRound64(va.y() * 1e3))
                                            .arg(qRound64(vb.x() * 1e3)).arg(qRound64(vb.y() * 1e3));
                    if (drawn.contains(key))
                        continue;
                    drawn.insert(key);
                    addTagged(ctx, scene, ef->createLine(QLineF(va, vb), k.bodyPen), k.body, viewId);
                }
            }
            // 축 중심선 (전체, 양 끝 조금 내밈)
            const double ext = std::max(2.0, pp.sp.L * 0.05);
            const QPointF ca = c + u * ((pp.ox - ext - a0.x()) * u.x() + (pp.oy - a0.y()) * u.y()) - n * pp.oz;
            const QPointF cb = c + u * ((pp.ox + pp.sp.L + ext - a0.x()) * u.x() + (pp.oy - a0.y()) * u.y()) - n * pp.oz;
            addTagged(ctx, scene, ef->createLine(QLineF(ca, cb), k.centerPen), k.center, viewId);
        } else {
            // 측면도: 축을 정면으로 봄 → 원. 보는 쪽 끝면이 하우징 밖으로 나와 있으면 보이는 원 (아니면 하우징 구멍 원이 대신함)
            const bool towardPlus = n.x() > 0.0;
            const double xNear = towardPlus ? pp.ox + pp.sp.L : pp.ox;
            const QPainterPath slice = housingSliceAt(scene, plateUuid, pp.oz);
            if (occludedToward(slice, QPointF(xNear, pp.oy), n, reach, tol))
                continue;
            const QPointF cc = c + u * ((xNear - a0.x()) * u.x() + (pp.oy - a0.y()) * u.y()) - n * pp.oz;
            // 원: 가장 큰 반지름 + 보는 쪽 끝면 반지름(모따기·단이 있으면)
            QList<double> radii;
            radii << rMax;
            const double xl = (towardPlus != pp.flip) ? pp.sp.L : 0.0;   // 부품 좌표의 보는 쪽 끝
            const double band = 10.0 * tol;                                   // 끝면 바로 안쪽 구간의 반지름
            const double rEnd = maxRadiusIn(pp.sp.loops, std::max(0.0, xl - band), std::min(pp.sp.L, xl + band));
            if (rEnd > tol && rEnd < rMax - tol)
                radii << rEnd;
            for (int i = 0; i < radii.size(); ++i)
                addTagged(ctx, scene, ef->createCircle(cc, radii.at(i), k.bodyPen), k.body, viewId);
            const double e = rMax * 1.25;
            addTagged(ctx, scene, ef->createLine(QLineF(cc - u * e, cc + u * e), k.centerPen), k.center, viewId);
            addTagged(ctx, scene, ef->createLine(QLineF(cc - n * e, cc + n * e), k.centerPen), k.center, viewId);
        }
    }
}
