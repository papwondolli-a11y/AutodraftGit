#include "partplacement.h"
#include "outlinekeep.h"

#include <QTransform>
#include "booltool.h"
#include "sectionmirrorlinks.h"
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
    // 돌기·파내기·모서리 R 은 모양을 계산하기 전에 기록만 보고 거름 — 둥근 면 위 돌기는 모양을 계산하며 배치 깊이를
    //   다시 묻고, 자동 깊이(가운데) 배치는 여기서 그 돌기를 또 계산해 끝없이 돌다가 꺼졌음 (2026-12-29)
    {
        const QMap<QString, QVariant> ap = reg->symbolInfo(a).props;
        if (!ap.value(QStringLiteral("Standalone")).toBool() || ap.value(QStringLiteral("PlateBoss")).toBool() ||
            ap.value(QStringLiteral("PlateFront")).toBool() || ap.value(QStringLiteral("EdgeFillet")).toBool())
            return QString();
    }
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
    QPointF left;               // 원본 도면에서 왼쪽 끝 축 위 점 (세로 축이면 축 시작 점)
    double L = 0.0;
    // 세로 축 회전체 (2026-12-06, 사용자 요청: 세로 축 회전체도 판에 합치기): 축 방향 각도(도면, 반시계 °).
    //   0 = 수평 (예전과 같음). 90/270 = 세로 — 모양은 수평으로 계산한 뒤 left 를 중심으로 이 각도만큼 돌린다
    double rot = 0.0;
};

bool sourceProfile(MyGraphicsScene *scene, const QString &uuid, SourceProfile &out, QString *why = nullptr,
                   bool allowVertical = false)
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
    // 세로 축 (2026-12-06): allowVertical 인 곳(부품 합치기로 판에 묶는 경로)만 받음 — 축 시작 점 기준 축 방향 x, 각도 rot
    const bool vertical = std::fabs(std::cos(a)) < 1e-3;
    if (std::fabs(std::sin(a)) > 1e-3 && !(vertical && allowVertical)) {
        if (why)
            *why = vertical ? QStringLiteral("축이 세로인 부품은 배치할 수 없습니다 (부품 합치기로 판에 합치는 것만 됩니다).")
                            : QStringLiteral("축이 수평인 부품만 배치할 수 있습니다 (지금 %1°).").arg(angleDeg, 0, 'f', 1);
        return false;
    }
    if (vertical) {
        double x0 = std::numeric_limits<double>::max(), x1 = -std::numeric_limits<double>::max();
        for (int i = 0; i < out.loops.size(); ++i)
            for (int k = 0; k < out.loops.at(i).pts.size(); ++k) {
                x0 = std::min(x0, out.loops.at(i).pts.at(k).x());
                x1 = std::max(x1, out.loops.at(i).pts.at(k).x());
            }
        if (!(x1 - x0 > 1e-9))
            return false;
        for (int i = 0; i < out.loops.size(); ++i)
            for (int k = 0; k < out.loops[i].pts.size(); ++k) {
                QPointF &p = out.loops[i].pts[k];
                p = QPointF(p.x() - x0, std::fabs(p.y()));
            }
        const QPointF d(std::cos(a), std::sin(a));
        out.left = o + d * x0;
        out.L = x1 - x0;
        out.rot = std::sin(a) > 0.0 ? 90.0 : 270.0;
        return true;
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

// 세로 축 회전체: 수평으로 계산한 모양을 축 시작 점 o 둘레로 sp.rot 만큼 돌리는 변환 (수평이면 그대로)
QTransform rotOf(const SourceProfile &sp, const QPointF &o)
{
    QTransform t;
    if (std::fabs(sp.rot) < 1e-9)
        return t;
    t.translate(o.x(), o.y());
    t.rotate(sp.rot);
    t.translate(-o.x(), -o.y());
    return t;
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
        // 단면: 축 위·아래 거울상의 마주보는 꼭짓점 잇기 — 속 구멍 입구·턱·끝의 원 모서리 (2026-12-07, 사용자 요청)
        const QList<QLineF> links = SectionMirrorLinks::links(shape, origin, QPointF(1.0, 0.0));
        for (int i = 0; i < links.size(); ++i)
            addTagged(ctx, scene, ef->createLine(links.at(i), k.bodyPen), k.body, tag);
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
        int op = ExtrudeFeature::BoolUnion;
        // 원기둥에 합친 판 배치 (2026-12-05): 판에 합친 것과 같은 선 규칙 — 흡수면 선 없음(원기둥 해칭·외형이 그림)
        const bool cylMerged = !PartPlacement::cylinderTargetOf(scene, uuid, &op).isEmpty();
        if (cylMerged) {
            if (!info.props.value(QStringLiteral("BoolKeepLines")).toBool())
                return;
            PrismFrame cf;
            if (prismFrame(scene, srcId, cf))
                drawPrism(ctx, scene, drawKit(ctx, scene), tag, cf, origin, flip, 1);   // 조립 선(점선)으로 남김
            return;
        }
        const bool merged = !into.isEmpty() && reg->hasSymbol(into);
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
        if (!prismFrame(scene, it.key(), f) || f.a != it.key() || PartPlacement::hasPlacements(scene, it.key()) ||
            !it.value().props.value(QStringLiteral("CoreOf")).toString().isEmpty())   // 회전체 심은 하우징이 아님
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
    // 구멍 지름 고치기 (2026-12-08): 이 구멍을 요구한 배치와 그 자리 부품 지름 (기록 HoleDia 의 키)
    QString placement;
    double partD = 0.0;
};

// 배치 기록의 구멍 지름 고침 값 — props "HoleDia" = JSON {"<부품 지름 소수 3자리>": 구멍 지름}
//   (속성 목록에서 하우징 구멍 선을 골라 지름을 바꾸면 남음, 2026-12-08). 같은 부품 지름 자리는 모든 벽에 같이 적용
QString holeDiaKey(double partD)
{
    return QString::number(partD, 'f', 3);
}

bool holeDiaOverride(const QMap<QString, QVariant> &props, double partD, double &out)
{
    const QString js = props.value(QStringLiteral("HoleDia")).toString();
    if (js.isEmpty())
        return false;
    const QJsonObject o = QJsonDocument::fromJson(js.toUtf8()).object();
    const QString k = holeDiaKey(partD);
    if (!o.contains(k))
        return false;
    out = o.value(k).toDouble();
    return out > 1e-9;
}

// 요구 구멍 r 에 고침 값 적용 (값을 바꾸면 공차 표기는 뺌 — 끼워맞춤 지름이 아니게 됨)
void applyHoleOverride(const QMap<QString, QVariant> &props, HoleReq &r)
{
    double ov = 0.0;
    if (!holeDiaOverride(props, r.partD, ov))
        return;
    if (std::fabs(ov - r.d) > 1e-9)
        r.tol.clear();
    r.d = ov;
}

// 배치 기록 + 원본 단면 (구멍 계산용)
struct PlacedProfile {
    QString uuid;
    SourceProfile sp;
    double ox = 0.0, oy = 0.0;
    double oz = 0.0;            // 축선 깊이 Z (배치 깊이, 2026-12-03)
    bool flip = false;
    QMap<QString, QVariant> props;
    QPointF axisDir = QPointF(1.0, 0.0);   // 축 방향 (세로 축 합친 회전체만 (0, ±1), 2026-12-06)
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

// 부품 합치기로 판에 묶은 세로 축 회전체 배치 (2026-12-06) — 하우징 구멍·끼움 계산(placedProfiles)에는 넣지 않고
//   판 투상도 그리기(drawInHousingView)에서만 씀
QList<PlacedProfile> verticalMergedProfiles(MyGraphicsScene *scene)
{
    QList<PlacedProfile> out;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const QStringList ids = PartPlacement::placements(scene);
    for (int i = 0; i < ids.size(); ++i) {
        PlacedProfile pp;
        pp.uuid = ids.at(i);
        pp.props = reg->symbolInfo(ids.at(i)).props;
        if (pp.props.value(QStringLiteral("BoolInto")).toString().isEmpty())
            continue;
        if (!sourceProfile(scene, pp.props.value(QStringLiteral("Source")).toString(), pp.sp, nullptr, true) ||
            std::fabs(pp.sp.rot) < 1e-9)
            continue;
        pp.ox = pp.props.value(QStringLiteral("ox")).toDouble();
        pp.oy = pp.props.value(QStringLiteral("oy")).toDouble();
        pp.oz = PartPlacement::placementZ(scene, pp.uuid);
        pp.flip = pp.props.value(QStringLiteral("Flip")).toBool();
        const double r = qDegreesToRadians(pp.sp.rot);
        pp.axisDir = QPointF(std::round(std::cos(r)), std::round(std::sin(r)));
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
        r.placement = pp.uuid;
        r.partD = d;
        if (mode == QLatin1String("fit")) {
            r.d = d;
            r.tol = pp.props.value(QStringLiteral("HoleTol"), QStringLiteral("H7")).toString();
        } else {
            r.d = d + pp.props.value(QStringLiteral("HoleClear"), 1.0).toDouble();
        }
        applyHoleOverride(pp.props, r);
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
        r.placement = pp.uuid;
        r.partD = r.d;
        applyHoleOverride(pp.props, r);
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
    // 축 배치만 보고, 축선 높이가 맞는 것만 윤곽(길이)을 구함 (2026-12-08)
    //   예전엔 placedProfiles 로 모든 배치의 깊이(placementZ — 하우징 계산)까지 구해 베어링 배치가 1 초 넘게 걸렸음.
    //   끼움 판정에는 깊이가 필요 없음
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const QStringList ids = PartPlacement::placements(scene);
    for (int i = 0; i < ids.size(); ++i) {
        const QMap<QString, QVariant> &props = reg->symbolInfo(ids.at(i)).props;
        const QString src = props.value(QStringLiteral("Source")).toString();
        if (!reg->hasSymbol(src) || reg->symbolInfo(src).type != QLatin1String("MechShaft"))
            continue;
        const double ox = props.value(QStringLiteral("ox")).toDouble();
        const double oy = props.value(QStringLiteral("oy")).toDouble();
        if (std::fabs(oy - origin.y()) > kAxisTol)
            continue;
        SourceProfile sp;
        if (!sourceProfile(scene, src, sp) || sp.type != QLatin1String("MechShaft"))
            continue;
        if (std::min(ox + sp.L, origin.x() + L) - std::max(ox, origin.x()) > kEps)
            return ids.at(i);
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
                // 원기둥 배치 = 하우징 빼기 (boresOf 의 cutter 토막이 부품 모양 그대로 깎음, 2026-12-05) → 축선 구멍 없음
                if (isCylinderCutter(scene, pps.at(i).uuid))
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

bool PartPlacement::housingHoleAtLine(MyGraphicsScene *scene, const QLineF &line, const QString &plateUuid,
                                     HousingHoleRef &out)
{
    out = HousingHoleRef();
    if (!scene || placements(scene).isEmpty())
        return false;
    // 수평 선만 (축선이 수평이라 정면 단면의 구멍 선은 축선 ± 반지름 높이의 수평 선)
    if (std::fabs(line.y1() - line.y2()) > 1e-6 || std::fabs(line.x1() - line.x2()) < 1e-6)
        return false;
    const double ly = line.y1();
    const double lx0 = std::min(line.x1(), line.x2()), lx1 = std::max(line.x1(), line.x2());
    CacheScope cache(scene);                            // 같은 계산(배치 단면·하우징 단면) 한 번만
    const QList<HousingHead> heads = housingHeads(scene);
    const QList<PlacedProfile> pps = placedProfiles(scene);
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    for (int h = 0; h < heads.size(); ++h) {
        const QString plate = heads.at(h).uuid;
        if (!plateUuid.isEmpty() && plate != plateUuid)
            continue;
        // 축선(놓은 높이 y · 깊이 z)마다 — housingHoles 와 같은 순서
        QList<QPointF> axes;
        for (int i = 0; i < pps.size(); ++i) {
            bool seen = false;
            for (int k = 0; k < axes.size() && !seen; ++k)
                seen = std::fabs(axes.at(k).x() - pps.at(i).oy) <= kAxisTol &&
                       std::fabs(axes.at(k).y() - pps.at(i).oz) <= kAxisTol;
            if (!seen)
                axes << QPointF(pps.at(i).oy, pps.at(i).oz);
        }
        for (int ax = 0; ax < axes.size(); ++ax) {
            const double y = axes.at(ax).x(), z = axes.at(ax).y();
            const QPainterPath slice = housingSliceAt(scene, plate, z);
            if (slice.isEmpty())
                continue;
            const QList<QPair<double, double>> spans = insideSpans(slice, y);
            for (int s = 0; s < spans.size(); ++s) {
                const double a = spans.at(s).first, b = spans.at(s).second;
                if (std::min(b, lx1) - std::max(a, lx0) < 1e-6)
                    continue;                           // 이 벽 밖의 선
                QList<HoleReq> reqs;
                for (int i = 0; i < pps.size(); ++i) {
                    if (!(std::fabs(pps.at(i).oy - y) <= kAxisTol && std::fabs(pps.at(i).oz - z) <= kAxisTol))
                        continue;
                    int op = ExtrudeFeature::BoolUnion;
                    const bool mine = boolTargetOf(scene, pps.at(i).uuid, &op) == plate;
                    if (mine && op == ExtrudeFeature::BoolUnion)
                        continue;
                    if (isCylinderCutter(scene, pps.at(i).uuid))
                        continue;
                    reqs << requirements(pps.at(i), a, b, mine && op == ExtrudeFeature::BoolSubtract);
                }
                // 선 높이 = 축선 ± 구멍 반지름 이고 선 X 범위가 그 요구 구간과 겹치는 요구 (같으면 가장 큰 지름 = 실제 구멍)
                int best = -1;
                for (int r = 0; r < reqs.size(); ++r) {
                    const HoleReq &q = reqs.at(r);
                    if (q.placement.isEmpty() || q.d <= 1e-9)
                        continue;                       // 부품 합치기 빼기(공차 없는 모양 구멍)는 고칠 수 없음
                    if (std::fabs(std::fabs(ly - y) - 0.5 * q.d) > 1e-3)
                        continue;
                    if (std::min(q.x1, lx1) - std::max(q.x0, lx0) < -1e-6)
                        continue;
                    if (best < 0 || q.d > reqs.at(best).d)
                        best = r;
                }
                if (best < 0)
                    continue;
                const HoleReq &q = reqs.at(best);
                out.placement = q.placement;
                out.plate = plate;
                out.partDiameter = q.partD;
                out.holeDiameter = q.d;
                out.tolerance = q.tol;
                double ov = 0.0;
                out.overridden = holeDiaOverride(reg->symbolInfo(q.placement).props, q.partD, ov);
                return true;
            }
        }
    }
    return false;
}

bool PartPlacement::setHoleDiameter(IAppContext *ctx, MyGraphicsScene *scene, const QString &placementUuid,
                                    double partDiameter, double holeDiameter)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(placementUuid))
        return false;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const SymbolInfo oldInfo = reg->symbolInfo(placementUuid);
    SymbolInfo info = oldInfo;
    QJsonObject o = QJsonDocument::fromJson(oldInfo.props.value(QStringLiteral("HoleDia")).toString().toUtf8()).object();
    const QString k = holeDiaKey(partDiameter);
    if (holeDiameter > 1e-9)
        o.insert(k, holeDiameter);
    else
        o.remove(k);                                    // 0 이하 = 고침 지움 (원래 규칙 지름으로)
    if (o.isEmpty())
        info.props.remove(QStringLiteral("HoleDia"));
    else
        info.props[QStringLiteral("HoleDia")] = QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
    if (info.props == oldInfo.props)
        return false;
    QUndoStack *undo = ctx ? ctx->undoStack() : nullptr;
    if (undo)
        undo->beginMacro(QObject::tr("하우징 구멍 지름"));
    if (undo)
        undo->push(new UpdateRegistryCommand(reg, placementUuid, oldInfo, info));
    else
        reg->registerSymbol(placementUuid, info);
    refreshHousings(ctx, scene, true);                  // 단면 외형 · 평면·측면 숨은선 (3D 는 그릴 때 구멍 목록을 다시 읽음)
    if (undo)
        undo->endMacro();
    return true;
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
    // 묻기만 하고 도면은 바꾸지 않음 → 판 풀이·하우징 단면을 한 번만 계산 (2026-12-08, 사용자 보고: 부품 배치가 느려짐 —
    //   캐시 없이 판 기록 풀이를 수십 번 되풀이해 디버그에서 2.5 초쯤 걸렸음)
    CalcCacheScope cache(scene);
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
    // 원기둥 하우징 (2026-12-05): 같은 축선(Y, 깊이 Z 0)에서 길이가 겹치면 벽 하나
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (!isCylinderHousing(scene, it.key()))
            continue;
        const QPointF a0 = CylinderPart::axisStart(scene, it.key());
        const double cl = CylinderPart::paramsOf(scene, it.key()).l;
        if (std::fabs(a0.y() - origin.y()) <= kAxisTol && std::fabs(zAt) <= kAxisTol &&
            std::min(a0.x() + cl, origin.x() + L) - std::max(a0.x(), origin.x()) > 1e-6)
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
    // 원기둥 하우징 (2026-12-05): 구멍 토막이 바뀐 원기둥만 다시 그림 (단면 해칭의 구멍 자리·구멍 선, 투상도)
    //   기록한 토막(props CylBores)과 지금 계산이 같으면 건드리지 않음. 다시 그리기(CylinderPart::update)는 이 원기둥에
    //   배치가 없으므로 refreshHousings 를 다시 부르지 않는다 (되돌이 없음)
    QStringList cyls;
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it)
        if (CylinderPart::isCylinder(scene, it.key()))
            cyls << it.key();
    for (int i = 0; i < cyls.size(); ++i) {
        // 구멍 토막 + 판 배치(덮음·합침·뺌) 모양 (2026-12-05) — 판 배치를 옮기거나 지워도 다시 그림
        const QString now = CylinderPart::housingSignature(scene, cyls.at(i));
        const QString was = scene->symbolRegistry()->symbolInfo(cyls.at(i)).props.value(QStringLiteral("CylBores")).toString();
        if (now != was)
            CylinderPart::update(ctx, scene, cyls.at(i), CylinderPart::paramsOf(scene, cyls.at(i)));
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
QPainterPath placedOuter(const PrismFrame &f, const SymbolInfo &pinfo, bool fill = true)
{
    const QPointF bl = prismLeftBottom(f);
    const QPointF origin(pinfo.props.value(QStringLiteral("ox")).toDouble(), pinfo.props.value(QStringLiteral("oy")).toDouble());
    QTransform tr;
    tr.translate(origin.x() - bl.x(), origin.y() - bl.y());
    if (pinfo.props.value(QStringLiteral("Flip")).toBool())
        tr = QTransform(-1.0, 0.0, 0.0, 1.0, 2.0 * (bl.x() + f.box.width() * 0.5), 0.0) * tr;
    if (!fill)
        return tr.map(f.shape);                         // 섬(빈 곳) 그대로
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

QList<ExtrudeInfo> PartPlacement::cylinderPrisms(MyGraphicsScene *scene, const QString &cylinderUuid)
{
    QList<ExtrudeInfo> out;
    if (!CylinderPart::isCylinder(scene, cylinderUuid))
        return out;
    const QStringList ids = placements(scene);
    for (int i = 0; i < ids.size(); ++i) {
        int op = ExtrudeFeature::BoolUnion;
        if (cylinderTargetOf(scene, ids.at(i), &op) != cylinderUuid || isHidden(scene, ids.at(i)))
            continue;
        const SymbolInfo pinfo = scene->symbolRegistry()->symbolInfo(ids.at(i));
        PrismFrame f;
        if (!prismFrame(scene, pinfo.props.value(QStringLiteral("Source")).toString(), f))
            continue;
        for (int m = 0; m < f.members.size(); ++m) {
            ExtrudeInfo ei;
            if (!ExtrudeFeature::resolve(scene, f.members.at(m), ei) || ei.rings.isEmpty() ||
                (m > 0 && ei.boolRole != ExtrudeInfo::BoolMerged))
                continue;                               // A 모양에 이미 계산된 판 · 빼기 판
            PrismFrame one = f;                         // 놓는 기준(상자)은 묶음 전체, 모양만 이 판
            one.shape = ExtrudeFeature::ringsPath(ei.rings);
            ExtrudeInfo c;
            c.uuid = ids.at(i);
            c.name = pinfo.name;
            c.standalone = true;
            c.cut = op == ExtrudeFeature::BoolSubtract;
            c.merge = !c.cut;
            c.x0 = ei.x0;
            c.x1 = ei.x1;
            c.rings = outerRingsOf(placedOuter(one, pinfo, false));
            if (!c.rings.isEmpty())
                out << c;
        }
    }
    return out;
}

namespace {
// 윤곽 남기기로 깎인 합친 회전체 (수평 축, 원본 각도 0°). 아니면 false
struct KeptRevolve {
    QString source;
    double xmin = 0.0;                                  // 원본 로컬 x − 배치 단면 x
    QList<ExtrudeInfo> keeps;
};

bool keptRevolve(MyGraphicsScene *scene, const PlacedProfile &pp, KeptRevolve &out)
{
    out.source = pp.props.value(QStringLiteral("Source")).toString();
    if (std::fabs(pp.axisDir.y()) > 0.5 || pp.sp.type != QLatin1String("MechRevolve"))
        return false;
    out.keeps = OutlineKeep::of(scene, out.source);
    if (out.keeps.isEmpty())
        return false;
    QList<RevolveLoop> loops;
    QPointF o;
    double ang = 0.0;
    QString nm;
    if (!MechModel3D::revolveSection(scene, out.source, loops, o, ang, nm) || std::cos(qDegreesToRadians(ang)) < 0.999)
        return false;
    out.xmin = pp.sp.left.x() - o.x();
    return true;
}

// 제자리 합침: 배치 자리가 원본 단면 자리와 같음 (수평 축, 뒤집지 않음)
bool placedInPlace(const PlacedProfile &pp)
{
    return !pp.flip && std::fabs(pp.axisDir.y()) < 0.5 && std::fabs(pp.oz) < 1e-6 &&
           QLineF(pp.sp.left, QPointF(pp.ox, pp.oy)).length() < 1e-3;
}
} // namespace

QStringList PartPlacement::platesOfRevolve(MyGraphicsScene *scene, const QString &revolveUuid)
{
    QStringList out;
    if (!scene || revolveUuid.isEmpty())
        return out;
    const QStringList ids = placements(scene);
    for (int i = 0; i < ids.size(); ++i) {
        if (scene->symbolRegistry()->symbolInfo(ids.at(i)).props.value(QStringLiteral("Source")).toString() != revolveUuid)
            continue;
        const QString a = boolTargetOf(scene, ids.at(i));
        if (!a.isEmpty() && !out.contains(a))
            out << a;
    }
    return out;
}

QStringList PartPlacement::revolvesInPlace(MyGraphicsScene *scene, const QString &plateUuid)
{
    QStringList out;
    if (!scene || plateUuid.isEmpty())
        return out;
    const QStringList ids = placements(scene);
    bool any = false;                                   // 먼저 기록만 보고 거름 (단면 계산은 느림)
    for (int i = 0; i < ids.size() && !any; ++i)
        any = boolTargetOf(scene, ids.at(i)) == plateUuid;
    if (!any)
        return out;
    const QList<PlacedProfile> pps = placedProfiles(scene);
    for (int p = 0; p < pps.size(); ++p) {
        int op = ExtrudeFeature::BoolUnion;
        const QString src = pps.at(p).props.value(QStringLiteral("Source")).toString();
        if (pps.at(p).sp.type == QLatin1String("MechRevolve") && boolTargetOf(scene, pps.at(p).uuid, &op) == plateUuid &&
            op == ExtrudeFeature::BoolUnion && placedInPlace(pps.at(p)) && !out.contains(src))
            out << src;
    }
    return out;
}

QPainterPath PartPlacement::frontRevolveBody(MyGraphicsScene *scene, const QString &revolveUuid)
{
    QPainterPath body;                                  // 한쪽만 그린 반단면이면 그쪽만
    if (!scene)
        return body;
    QList<RevolveLoop> loops;
    QPointF a0;
    double ang = 0.0;
    QString nm;
    if (!MechModel3D::revolveSection(scene, revolveUuid, loops, a0, ang, nm))
        return body;
    const double rad = qDegreesToRadians(ang);
    const QPointF u(std::cos(rad), std::sin(rad)), n(-u.y(), u.x());
    QList<QPainterPath> paths;
    QPointF ref;
    bool hasUp = true, hasLo = true, sym = true;
    if (RevolveProfile::partPaths(scene, revolveUuid, paths, ref))
        RevolveProfile::sideInfo(paths, a0, a0 + u * 100.0, hasUp, hasLo, sym);
    if (scene->symbolRegistry()->symbolInfo(revolveUuid).props.value(QStringLiteral("Mirror")).toBool())
        hasUp = hasLo = true;
    for (int s = -1; s <= 1; s += 2) {
        if (!(s > 0 ? hasUp : hasLo))
            continue;
        QPainterPath half;
        half.setFillRule(Qt::OddEvenFill);
        for (int k = 0; k < loops.size(); ++k) {
            QPolygonF pg;
            for (int v = 0; v < loops.at(k).pts.size(); ++v)
                pg << a0 + u * loops.at(k).pts.at(v).x() + n * (s * loops.at(k).pts.at(v).y());
            half.addPolygon(pg);
            half.closeSubpath();
        }
        body = body.isEmpty() ? half : body.united(half);
    }
    return body;
}

namespace {
// 측면도·평면도에서 붙인 돌기·파내기를 축선 깊이(Z = 0)에서 자른 면 (도면 좌표). 파고든 방향으로 x0 ~ x1
QPainterPath zeroSection(const ExtrudeInfo &ei, double x0, double x1)
{
    // 둘레 R 이 있는 원형 돌기는 R 까지 넣은 옆모습 (2026-12-28 — 직각 모서리 선이 R 호와 함께 남았음)
    PlateView::RoundBoss rb;
    if ((ei.footR > 0.0 || ei.topR > 0.0) && x0 == ei.x0 && x1 == ei.x1 && PlateView::roundBoss(ei, rb))
        return PlateView::roundSection(rb, -rb.cz);
    QPainterPath out;
    const double r = qDegreesToRadians(ei.angleDeg);
    const QPointF n(std::cos(r), std::sin(r)), u(-n.y(), n.x());
    QList<double> ss;
    for (int g = 0; g < ei.rings.size(); ++g)
        for (int k = 0; k < ei.rings.at(g).size(); ++k) {
            const QPointF p = ei.rings.at(g).at(k), q = ei.rings.at(g).at((k + 1) % ei.rings.at(g).size());
            if ((p.y() > 0.0) != (q.y() > 0.0))
                ss << p.x() - p.y() * (q.x() - p.x()) / (q.y() - p.y());
        }
    std::sort(ss.begin(), ss.end());
    for (int k = 0; k + 1 < ss.size(); k += 2) {
        if (ss.at(k + 1) - ss.at(k) < 1e-6)
            continue;
        QPolygonF q;
        q << ei.a0 + n * x0 + u * ss.at(k) << ei.a0 + n * x1 + u * ss.at(k) << ei.a0 + n * x1 + u * ss.at(k + 1)
          << ei.a0 + n * x0 + u * ss.at(k + 1);
        q << q.first();
        QPainterPath one;
        one.addPolygon(q);
        out = out.isEmpty() ? one : out.united(one);
    }
    return out;
}
} // namespace

QPainterPath PartPlacement::mergedBossArea(MyGraphicsScene *scene, const QString &revolveUuid)
{
    QPainterPath area;
    const QStringList plates = platesOfRevolve(scene, revolveUuid);
    for (int a = 0; a < plates.size(); ++a) {
        // 기록만 보고 먼저 거름 (단면 계산은 느림)
        bool any = false;
        const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
        for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd() && !any; ++it)
            any = it.value().type == QLatin1String("MechExtrude") &&
                  it.value().props.value(QStringLiteral("PlateBoss")).toBool() &&
                  !it.value().props.value(QStringLiteral("Cut")).toBool() &&
                  it.value().props.value(QStringLiteral("Host")).toString() == plates.at(a);
        if (!any || !revolvesInPlace(scene, plates.at(a)).contains(revolveUuid))
            continue;
        QList<ExtrudeInfo> adds, cuts;
        const QList<ExtrudeInfo> bs = PlateView::bosses(scene, plates.at(a));
        for (int i = 0; i < bs.size(); ++i) {
            const ExtrudeInfo &b = bs.at(i);
            if (!b.plateBoss || b.plateFront || b.edgeFillet || b.filletPath || b.filletFront || b.rings.isEmpty())
                continue;
            if (b.cut)
                cuts << b;
            else if (b.merge && !b.fromEnd)
                adds << b;
        }
        if (adds.isEmpty())
            continue;
        // 회전체에 닿은 돌기부터, 그 돌기 위에 올린 돌기까지 이어서
        QPainterPath body = frontRevolveBody(scene, revolveUuid);
        bool grew = !body.isEmpty();
        while (grew) {
            grew = false;
            for (int i = 0; i < adds.size(); ++i) {
                const ExtrudeInfo &b = adds.at(i);
                const double weld = 0.02;
                const QPainterPath face = zeroSection(b, b.x0, b.x1);
                // 뿌리 면이 회전체 겉선과 딱 맞으면(또는 실금만큼 떨어지면) 합쳐지지 않으므로 재료 속으로 조금 내밂
                const double r = qDegreesToRadians(b.angleDeg);
                const QPainterPath root = zeroSection(b, b.x0 - weld, b.x0 + weld)
                    .intersected(body.united(body.translated(std::cos(r) * 0.005, std::sin(r) * 0.005)));
                if (face.isEmpty() || root.isEmpty())
                    continue;
                const QPainterPath one = face.united(root);
                area = area.isEmpty() ? one : area.united(one);
                body = body.united(one);
                adds.removeAt(i--);
                grew = true;
            }
        }
        for (int i = 0; i < cuts.size() && !area.isEmpty(); ++i) {
            const double over = cuts.at(i).through ? 0.01 : 0.0;   // 열린 쪽은 조금 내밂
            const QPainterPath c = zeroSection(cuts.at(i), cuts.at(i).x0 - over, cuts.at(i).x1 + 0.01);
            if (!c.isEmpty())
                area = area.subtracted(c);
        }
    }
    return area;
}

QList<PlateHole> PartPlacement::mergedSectionHoles(MyGraphicsScene *scene, const QString &plateUuid)
{
    QList<PlateHole> out;
    const QStringList revs = revolvesInPlace(scene, plateUuid);
    if (revs.isEmpty())
        return out;
    // 제자리 회전체마다 정면에 그려진 단면 모양 + 거기 붙은 돌기 (돌기 위에서 뚫은 구멍도 단면으로, 2026-12-28)
    QPainterPath body;
    for (int i = 0; i < revs.size(); ++i) {
        body = body.united(frontRevolveBody(scene, revs.at(i)));
        const QPainterPath boss = mergedBossArea(scene, revs.at(i));
        if (!boss.isEmpty())
            body = body.united(boss);
    }
    const QList<PlateHole> holes = PlateView::holes(scene, plateUuid);
    for (int i = 0; i < holes.size(); ++i) {
        const PlateHole &h = holes.at(i);
        if (h.fromSection || h.viewId.isEmpty() || std::fabs(h.dir.z()) > 1e-6 || std::fabs(h.entry.z()) > 1e-3 ||
            h.thickness <= 1e-9)
            continue;
        // 입구 바로 안쪽이 회전체 단면 속
        const double in = std::min(0.05, h.thickness * 0.5);
        if (body.contains(QPointF(h.entry.x() + h.dir.x() * in, h.entry.y() + h.dir.y() * in)))
            out << h;
    }
    return out;
}

QPainterPath PartPlacement::mergedHoleArea(MyGraphicsScene *scene, const QString &revolveUuid)
{
    QPainterPath area;
    const QStringList plates = platesOfRevolve(scene, revolveUuid);
    for (int a = 0; a < plates.size(); ++a) {
        if (!revolvesInPlace(scene, plates.at(a)).contains(revolveUuid))
            continue;
        const QList<PlateHole> holes = mergedSectionHoles(scene, plates.at(a));
        for (int i = 0; i < holes.size(); ++i) {
            const PlateHole &h = holes.at(i);
            HoleFeature hf;
            hf.hole = h.hole;
            const QPointF d(h.dir.x(), h.dir.y());
            // 입구·출구 면과 딱 맞으면 해칭에 두께 0 조각이 남으므로 조금 내밂 (holeCuts 와 같게)
            const QPainterPath p = hf.frontArea(QPointF(h.entry.x(), h.entry.y()) - d * 1e-3, d, h.thickness + 2e-3);
            area = area.isEmpty() ? p : area.united(p);
        }
    }
    return area;
}

QList<ProjectionView::SideViewInfo> PartPlacement::mergedSideViews(MyGraphicsScene *scene, const QString &revolveUuid)
{
    QList<ProjectionView::SideViewInfo> out;
    if (platesOfRevolve(scene, revolveUuid).isEmpty())
        return out;
    const QList<PlacedProfile> pps = placedProfiles(scene);
    for (int p = 0; p < pps.size(); ++p) {
        const PlacedProfile &pp = pps.at(p);
        int op = ExtrudeFeature::BoolUnion;
        if (pp.sp.type != QLatin1String("MechRevolve") || std::fabs(pp.axisDir.y()) > 0.5 ||
            pp.props.value(QStringLiteral("Source")).toString() != revolveUuid || isHidden(scene, pp.uuid))
            continue;
        const QString plate = boolTargetOf(scene, pp.uuid, &op);
        if (plate.isEmpty() || op != ExtrudeFeature::BoolUnion)
            continue;
        ExtrudeInfo ei;
        QPointF a0, ref;
        if (!PlateView::frame(scene, plate, ei, a0, ref))
            continue;
        const QJsonArray vs = QJsonDocument::fromJson(
            scene->symbolRegistry()->symbolInfo(plate).props.value(QStringLiteral("Views")).toString().toUtf8()).array();
        for (int i = 0; i < vs.size(); ++i) {
            const QJsonObject v = vs.at(i).toObject();
            const int kind = v.value(QStringLiteral("kind")).toInt();
            if (kind != ProjectionView::Left && kind != ProjectionView::Right)
                continue;
            double param = v.value(QStringLiteral("param")).toDouble();
            if (v.contains(QStringLiteral("ax")))
                param = ProjectionView::paramFor(
                    kind, a0, 0.0,
                    QPointF(v.value(QStringLiteral("ax")).toDouble() + ref.x() - v.value(QStringLiteral("rx")).toDouble(),
                            v.value(QStringLiteral("ay")).toDouble() + ref.y() - v.value(QStringLiteral("ry")).toDouble()));
            const QPointF c = ProjectionView::anchorFor(kind, a0, 0.0, param);
            const double side = kind == ProjectionView::Right ? 1.0 : -1.0;
            ProjectionView::SideViewInfo sv;
            sv.viewId = v.value(QStringLiteral("id")).toString();
            sv.kind = pp.flip ? (kind == ProjectionView::Right ? ProjectionView::Left : ProjectionView::Right) : kind;
            sv.concealed = v.value(QStringLiteral("concealed")).toBool();
            sv.center = QPointF(c.x() - side * pp.oz, c.y() + pp.oy - a0.y());
            sv.u = QPointF(pp.flip ? -1.0 : 1.0, 0.0);  // 뒤집은 배치는 거울이라 뷰 가로도 뒤집힘
            sv.n = QPointF(0.0, 1.0);
            sv.rMax = maxRadiusIn(pp.sp.loops, 0.0, pp.sp.L);
            out << sv;
        }
    }
    return out;
}

QPointF PartPlacement::revolveAxisDir(MyGraphicsScene *scene, const QString &placementUuid)
{
    SourceProfile sp;
    if (!isRevolvePlacement(scene, placementUuid) ||
        !sourceProfile(scene, scene->symbolRegistry()->symbolInfo(placementUuid).props.value(QStringLiteral("Source")).toString(),
                       sp, nullptr, true))
        return QPointF();
    const double r = qDegreesToRadians(sp.rot);
    return QPointF(std::cos(r), std::sin(r));
}

bool PartPlacement::hasMergedCut(MyGraphicsScene *scene, const QString &revolveUuid)
{
    const QStringList plates = platesOfRevolve(scene, revolveUuid);
    if (plates.isEmpty())
        return false;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QMap<QString, QVariant> &p = it.value().props;
        if (it.value().type == QLatin1String("MechExtrude") && p.value(QStringLiteral("PlateBoss")).toBool() &&
            p.value(QStringLiteral("Cut")).toBool() && !p.value(QStringLiteral("EdgeFillet")).toBool() &&
            plates.contains(p.value(QStringLiteral("Host")).toString()))
            return true;
    }
    return false;
}

QList<QRectF> PartPlacement::mergedCutRects(MyGraphicsScene *scene, const QString &revolveUuid)
{
    QList<QRectF> out;
    if (!hasMergedCut(scene, revolveUuid))
        return out;
    QList<RevolveLoop> loops;
    QPointF o;
    double ang = 0.0;
    QString nm;
    if (!MechModel3D::revolveSection(scene, revolveUuid, loops, o, ang, nm) || std::cos(qDegreesToRadians(ang)) < 0.999)
        return out;
    const QStringList plates = platesOfRevolve(scene, revolveUuid);
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (int a = 0; a < plates.size(); ++a) {
        if (!revolvesInPlace(scene, plates.at(a)).contains(revolveUuid))
            continue;
        for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
            const QMap<QString, QVariant> &p = it.value().props;
            ExtrudeInfo ei;
            if (it.value().type != QLatin1String("MechExtrude") || !p.value(QStringLiteral("PlateBoss")).toBool() ||
                !p.value(QStringLiteral("Cut")).toBool() || p.value(QStringLiteral("EdgeFillet")).toBool() ||
                p.value(QStringLiteral("Host")).toString() != plates.at(a) || !ExtrudeFeature::resolve(scene, it.key(), ei))
                continue;
            const double r = qDegreesToRadians(ei.angleDeg);
            const QPointF n(std::cos(r), std::sin(r)), u(-n.y(), n.x());
            if (std::fabs(n.x()) > 1e-6 && std::fabs(n.y()) > 1e-6)
                continue;                               // 비스듬한 면의 파내기는 사각이 아님
            // 축선 깊이(Z = 0)에서 파내기 단면의 s 구간
            QList<double> ss;
            for (int g = 0; g < ei.rings.size(); ++g)
                for (int k = 0; k < ei.rings.at(g).size(); ++k) {
                    const QPointF q0 = ei.rings.at(g).at(k), q1 = ei.rings.at(g).at((k + 1) % ei.rings.at(g).size());
                    if ((q0.y() > 0.0) != (q1.y() > 0.0))
                        ss << q0.x() - q0.y() * (q1.x() - q0.x()) / (q1.y() - q0.y());
                }
            std::sort(ss.begin(), ss.end());
            for (int k = 0; k + 1 < ss.size(); k += 2) {
                if (ss.at(k + 1) - ss.at(k) < 1e-6)
                    continue;
                const QRectF rc = QRectF(ei.a0 + n * (ei.x0 - (ei.through ? 0.01 : 0.0)) + u * ss.at(k),
                                         ei.a0 + n * (ei.x1 + 0.01) + u * ss.at(k + 1)).normalized();   // 열린 쪽은 조금 내밂 (끝면에 실금 방지)
                out << rc.translated(-o);
            }
        }
    }
    return out;
}

QList<ExtrudeInfo> PartPlacement::revolveOccluders(MyGraphicsScene *scene, const QString &plateUuid)
{
    QList<ExtrudeInfo> out;
    if (!scene || plateUuid.isEmpty())
        return out;
    QList<PlacedProfile> pps = placedProfiles(scene);
    pps << verticalMergedProfiles(scene);
    for (int p = 0; p < pps.size(); ++p) {
        const PlacedProfile &pp = pps.at(p);
        int op = ExtrudeFeature::BoolUnion;
        if (boolTargetOf(scene, pp.uuid, &op) != plateUuid || op != ExtrudeFeature::BoolUnion || isHidden(scene, pp.uuid))
            continue;
        // 단면 꼭짓점마다 나눈 축 방향 토막: 가운데의 바깥·안쪽 반지름
        QList<double> xs;
        for (int i = 0; i < pp.sp.loops.size(); ++i)
            for (int k = 0; k < pp.sp.loops.at(i).pts.size(); ++k)
                xs << pp.sp.loops.at(i).pts.at(k).x();
        // 경사(테이퍼) 구간은 반지름 0.4 mm 쯤마다 더 나눔 — 한 토막의 평균 반지름이면 묻힌 선이 밖에 있는 것으로 나왔음 (2026-12-28)
        for (int i = 0; i < pp.sp.loops.size(); ++i) {
            const QPolygonF &g = pp.sp.loops.at(i).pts;
            for (int k = 0; k < g.size(); ++k) {
                const QPointF a = g.at(k), d = g.at((k + 1) % g.size()) - a;
                const int n = std::fabs(d.x()) < 1e-6 ? 1 : std::min(12, int(std::ceil(std::fabs(d.y()) / 0.4)));
                for (int s = 1; s < n; ++s)
                    xs << a.x() + d.x() * s / n;
            }
        }
        std::sort(xs.begin(), xs.end());
        const double xFirst = xs.isEmpty() ? 0.0 : xs.first(), xLast = xs.isEmpty() ? 0.0 : xs.last();
        KeptRevolve kr;                                 // 윤곽 남기기로 깎인 회전체면 윤곽 안쪽만 가림
        const bool kept = keptRevolve(scene, pp, kr);
        for (int i = 0; kept && i < kr.keeps.size(); ++i) {
            const double e0 = kr.keeps.at(i).x0 - kr.xmin, e1 = kr.keeps.at(i).x1 - kr.xmin;
            if (e0 > 1e-6)
                xs << e0;
            if (e1 < pp.sp.L - 1e-6)
                xs << e1;
        }
        std::sort(xs.begin(), xs.end());
        QList<int> on, pOn;                             // 이 토막에 걸린 윤곽들
        double px0 = 0.0, px1 = -1.0, pOut = 0.0, pIn = 0.0;   // 모으는 중인 토막
        for (int i = 0; i <= xs.size(); ++i) {
            double x0 = 0.0, x1 = 0.0, ro = 0.0, ri = 0.0;
            if (i + 1 < xs.size()) {
                x0 = xs.at(i);
                x1 = xs.at(i + 1);
                if (x1 - x0 < 1e-6)
                    continue;
                const double xm = 0.5 * (x0 + x1);
                on.clear();
                for (int q = 0; kept && q < kr.keeps.size(); ++q)
                    if (xm + kr.xmin > kr.keeps.at(q).x0 && xm + kr.xmin < kr.keeps.at(q).x1)
                        on << q;
                ri = 1e300;
                for (int l = 0; l < pp.sp.loops.size(); ++l) {
                    const QPolygonF &g = pp.sp.loops.at(l).pts;
                    for (int k = 0; k < g.size() && !pp.sp.loops.at(l).hole; ++k) {
                        const QPointF a = g.at(k), b = g.at((k + 1) % g.size());
                        if ((a.x() > xm) == (b.x() > xm))
                            continue;
                        const double r = a.y() + (xm - a.x()) * (b.y() - a.y()) / (b.x() - a.x());
                        ro = std::max(ro, r);
                        ri = std::min(ri, r);
                    }
                }
                if (px1 > px0 && on == pOn && std::fabs(x0 - px1) < 1e-6 && std::fabs(ro - pOut) < 0.02 && std::fabs(ri - pIn) < 0.2) {
                    px1 = x1;                           // 거의 같은 반지름은 한 토막으로 (바깥은 선이 끊기는 자리라 엄격히)
                    continue;
                }
            }
            if (px1 > px0 && pOut > 1e-6) {
                ExtrudeInfo e;
                e.uuid = QStringLiteral("body:%1:%2").arg(pp.uuid).arg(out.size());
                e.occludeOnly = true;
                e.plateBoss = true;
                e.merge = true;
                e.fromEnd = true;                       // 겹침 여유(kBossOverlap) 없이 이 범위 그대로
                e.host = plateUuid;
                const double s0 = toDrawingX(px0, 0.0, pp.sp.L, pp.flip), s1 = toDrawingX(px1, 0.0, pp.sp.L, pp.flip);
                e.a0 = QPointF(pp.ox, pp.oy);
                e.angleDeg = qRadiansToDegrees(std::atan2(pp.axisDir.y(), pp.axisDir.x()));
                e.x0 = std::min(s0, s1);
                e.x1 = std::max(s0, s1);
                // 이웃 토막과 조금 겹치게 (경계면에 딱 놓인 판 모서리도 속으로 판정). 부품의 양 끝은 그대로
                const bool in0 = px0 > xFirst + 1e-6, in1 = px1 < xLast - 1e-6;
                if (pp.flip ? in1 : in0)
                    e.x0 -= 0.01;
                if (pp.flip ? in0 : in1)
                    e.x1 += 0.01;
                for (int w = 0; w < (pIn > 1e-3 ? 2 : 1); ++w) {
                    QPolygonF ring;
                    for (int k = 0; k < 72; ++k) {
                        const double a = (w == 0 ? 2.0 : -2.0) * M_PI * k / 72.0, r = w == 0 ? pOut : pIn;
                        ring << QPointF(r * std::cos(a), pp.oz + r * std::sin(a));
                    }
                    e.rings << ring;
                }
                e.bodyOut = pOut;
                e.bodyIn = pIn > 1e-3 ? pIn : 0.0;
                e.bodyZ = pp.oz;
                if (!pOn.isEmpty()) {
                    QPainterPath body = ExtrudeFeature::ringsPath(e.rings);
                    for (int q = 0; q < pOn.size(); ++q) {
                        QList<QPolygonF> ks, exact;
                        for (int g = 0; g < kr.keeps.at(pOn.at(q)).rings.size(); ++g) {
                            QPolygonF kg = OutlineKeep::simplified(kr.keeps.at(pOn.at(q)).rings.at(g), 0.02);
                            kg.translate(0.0, pp.oz);
                            ks << kg;
                            exact << kr.keeps.at(pOn.at(q)).rings.at(g).translated(0.0, pp.oz);
                        }
                        e.bodyKeeps << exact;
                        body = body.intersected(ExtrudeFeature::ringsPath(ks));
                    }
                    e.rings = ExtrudeFeature::pathRings(body);
                }
                if (!e.rings.isEmpty())
                    out << e;
            }
            px0 = x0;
            px1 = x1;
            pOut = ro;
            pIn = ri;
            pOn = on;
            if (i + 1 >= xs.size())
                break;
        }
    }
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
        // 회전체 배치: 정면 윤곽 (축선 위·아래 대칭, 속 구멍은 메움 — 부품이 차지하는 공간). 세로 축은 돌림
        SourceProfile sp;
        if (!sourceProfile(scene, src, sp, nullptr, true))
            return QPainterPath();
        for (int i = sp.loops.size() - 1; i >= 0; --i)
            if (sp.loops.at(i).hole)
                sp.loops.removeAt(i);
        const QPointF o(pinfo.props.value(QStringLiteral("ox")).toDouble(), pinfo.props.value(QStringLiteral("oy")).toDouble());
        return rotOf(sp, o).map(revolveShape(sp, o, pinfo.props.value(QStringLiteral("Flip")).toBool()));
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
        if (!sourceProfile(scene, src, sp, nullptr, true))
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

namespace {
// 윤곽 안쪽만 남기기로 없어진 자리 (도면 좌표, 2026-12-27) — 부품 합치기 외곽선·판 투상도가 쓰는 회전체 단면에서 뺌
//   dz = 축선에서 잰 깊이. silhouette = true 면 깊이와 상관없이 어느 깊이에서도 재료가 없는 자리만 (정면 외형)
QPainterPath keptAwayAt(MyGraphicsScene *scene, const SymbolInfo &pinfo, const SourceProfile &sp, double dz, bool silhouette)
{
    QPainterPath out;
    const QString src = pinfo.props.value(QStringLiteral("Source")).toString();
    if (sp.type != QLatin1String("MechRevolve") || sp.rot != 0.0)
        return out;
    const QList<ExtrudeInfo> keeps = OutlineKeep::of(scene, src);
    if (keeps.isEmpty())
        return out;
    QList<RevolveLoop> loops;
    QPointF o;
    double ang = 0.0;
    QString nm;
    if (!MechModel3D::revolveSection(scene, src, loops, o, ang, nm) || std::cos(qDegreesToRadians(ang)) < 0.999)
        return out;
    const double xmin = sp.left.x() - o.x(), big = maxRadiusIn(sp.loops, 0.0, sp.L) + 5.0;
    const double ox = pinfo.props.value(QStringLiteral("ox")).toDouble(), oy = pinfo.props.value(QStringLiteral("oy")).toDouble();
    const bool flip = pinfo.props.value(QStringLiteral("Flip")).toBool();
    for (int i = 0; i < keeps.size(); ++i) {
        QList<double> ys;                               // 남는 y 구간의 끝들
        for (int r = 0; r < keeps.at(i).rings.size(); ++r) {
            const QPolygonF &g = keeps.at(i).rings.at(r);
            for (int k = 0; !silhouette && k < g.size(); ++k) {
                const QPointF a = g.at(k), b = g.at((k + 1) % g.size());   // (y, z)
                if ((a.y() > dz) != (b.y() > dz))
                    ys << a.x() + (dz - a.y()) * (b.x() - a.x()) / (b.y() - a.y());
            }
            if (silhouette)
                ys << g.boundingRect().left() << g.boundingRect().right();
        }
        std::sort(ys.begin(), ys.end());
        if (silhouette && ys.size() > 2)
            ys = QList<double>{ys.first(), ys.last()};
        ys.prepend(-big);
        ys << big;
        // 부품 끝에 닿는 쪽은 조금 내밀어 끝면에 실금이 남지 않게
        double x0 = keeps.at(i).x0 - xmin, x1 = keeps.at(i).x1 - xmin;
        x0 -= x0 < 1e-6 ? 0.01 : 0.0;
        x1 += x1 > sp.L - 1e-6 ? 0.01 : 0.0;
        const double d0 = toDrawingX(x0, ox, sp.L, flip), d1 = toDrawingX(x1, ox, sp.L, flip);
        for (int k = 0; k + 1 < ys.size(); k += 2)
            if (ys.at(k + 1) - ys.at(k) > 1e-6)
                out.addRect(QRectF(QPointF(d0, oy + ys.at(k)), QPointF(d1, oy + ys.at(k + 1))).normalized());
    }
    return out;
}
} // namespace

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
        QPainterPath shape = placedShape(scene, ids.at(i));
        SourceProfile sp;
        if (sourceProfile(scene, pinfo.props.value(QStringLiteral("Source")).toString(), sp, nullptr, true)) {
            const QPainterPath gone = keptAwayAt(scene, pinfo, sp, 0.0, true);
            if (!gone.isEmpty())
                shape = shape.subtracted(gone);
        }
        c.rings = outerRingsOf(shape);
        if (!c.rings.isEmpty())
            out << c;
    }
    return out;
}

namespace {
// 변 a-b 위에서 고리들의 변과 같은 줄로 겹치는 구간 [t0, t1] (0~1)들. 이어지는 구간은 합침
QList<QPair<double, double>> sharedSpans(const QPointF &a, const QPointF &b, const QList<QPolygonF> &rings)
{
    QList<QPair<double, double>> out, merged;
    const QPointF d = b - a;
    const double L = std::hypot(d.x(), d.y());
    if (L < 1e-6)
        return out;
    const QPointF u = d / L, n(-u.y(), u.x());
    for (int r = 0; r < rings.size(); ++r)
        for (int k = 0; k < rings.at(r).size(); ++k) {
            const QPointF p = rings.at(r).at(k) - a, q = rings.at(r).at((k + 1) % rings.at(r).size()) - a;
            if (std::fabs(QPointF::dotProduct(p, n)) > 0.01 || std::fabs(QPointF::dotProduct(q, n)) > 0.01)
                continue;
            double t0 = QPointF::dotProduct(p, u) / L, t1 = QPointF::dotProduct(q, u) / L;
            if (t0 > t1)
                std::swap(t0, t1);
            t0 = std::max(t0, 0.0);
            t1 = std::min(t1, 1.0);
            if ((t1 - t0) * L > 1e-3)
                out << qMakePair(t0 * L < 1e-3 ? 0.0 : t0, (1.0 - t1) * L < 1e-3 ? 1.0 : t1);
        }
    std::sort(out.begin(), out.end());
    for (int i = 0; i < out.size(); ++i) {
        if (!merged.isEmpty() && (out.at(i).first - merged.last().second) * L < 1e-3)
            merged.last().second = std::max(merged.last().second, out.at(i).second);
        else
            merged << out.at(i);
    }
    return merged;
}

// 늘린 끝점: 이웃 변(from → end)이 재료 쪽으로 가면 그 변을 그대로 이어서 (옆면이 꺾이지 않게), 아니면 곧게
//   extended = 이웃 변을 이었음 → 원래 꼭짓점은 한 줄 위의 점이라 뺌
QPointF grownEnd(const QPointF &from, const QPointF &end, const QPointF &dir, double depth, bool &extended)
{
    const QPointF v = end - from;
    const double l = std::hypot(v.x(), v.y()), c = l > 1e-9 ? QPointF::dotProduct(v, dir) / l : 0.0;
    extended = c > 0.3;
    return extended ? end + v / l * (depth / c) : end + dir * depth;
}
} // namespace

bool PartPlacement::growIntoRevolves(MyGraphicsScene *scene, const QString &groupUuid, ExtrudeInfo &plate)
{
    if (!scene || !plate.standalone || plate.cut || plate.rings.isEmpty() || plate.x1 - plate.x0 < 1e-6)
        return false;
    bool grown = false;
    const QStringList ids = placements(scene);
    for (int i = 0; i < ids.size(); ++i) {
        int op = ExtrudeFeature::BoolUnion;
        if (boolTargetOf(scene, ids.at(i), &op) != groupUuid || op != ExtrudeFeature::BoolUnion ||
            !isRevolvePlacement(scene, ids.at(i)) || isHidden(scene, ids.at(i)))
            continue;
        const QPainterPath shape = placedShape(scene, ids.at(i));   // 파내기 전 바깥 외형
        const QList<QPolygonF> outline = ExtrudeFeature::pathRings(shape);
        const QPointF axis = revolveAxisDir(scene, ids.at(i)), c = shape.boundingRect().center();
        if (outline.isEmpty() || std::hypot(axis.x(), axis.y()) < 0.5)
            continue;
        const QPointF n(-axis.y(), axis.x());
        const double zc = placementZ(scene, ids.at(i)), thick = plate.x1 - plate.x0;
        const double hz = std::max(std::fabs(plate.x0 - zc), std::fabs(plate.x1 - zc));
        QList<QPainterPath> mats;                       // 판 두께 안 여러 깊이에서 자른 회전체 재료 (필요할 때 만듦)
        for (int r = 0; r < plate.rings.size(); ++r) {
            // 1) 맞닿은 구간의 끝에서 변을 나눔
            QPolygonF pts;
            QList<bool> touch;                          // k → k+1 변이 회전체 외형에 맞닿음 (축과 나란하거나 비스듬한 변)
            const QPolygonF ring = plate.rings.at(r);
            bool any = false;
            for (int k = 0; k < ring.size(); ++k) {
                const QPointF a = ring.at(k), b = ring.at((k + 1) % ring.size());
                const QPointF v = b - a;
                const double l = std::hypot(v.x(), v.y());
                if (l < 1e-9)
                    continue;
                QList<QPair<double, double>> sp;
                if (std::fabs(QPointF::dotProduct(v, axis)) / l > 0.1)
                    sp = sharedSpans(a, b, outline);
                double at = 0.0;
                for (int s = 0; s < sp.size(); ++s) {
                    // 판이 회전체 바깥쪽에 있을 때만 (안쪽 겹침·속 구멍 면은 아님)
                    const QPointF m = a + v * (0.5 * (sp.at(s).first + sp.at(s).second));
                    const QPointF in = QPointF::dotProduct(c - m, n) > 0.0 ? n : -n;
                    const QPainterPath self = ExtrudeFeature::ringsPath(plate.rings);
                    if (!shape.contains(m + in * 0.05) || shape.contains(m - in * 0.05) || self.contains(m + in * 0.05) ||
                        !self.contains(m - in * 0.05))
                        continue;
                    if (sp.at(s).first > at + 1e-12) {
                        pts << a + v * at;
                        touch << false;
                    }
                    pts << a + v * sp.at(s).first;
                    touch << true;
                    any = true;
                    at = sp.at(s).second;
                }
                if (at < 1.0 - 1e-12) {
                    pts << a + v * at;
                    touch << false;
                }
            }
            const int cnt = pts.size();
            int start = -1;                             // 맞닿지 않은 변부터 돌기
            for (int k = 0; k < cnt && start < 0; ++k)
                if (!touch.at(k))
                    start = k;
            if (!any || start < 0)
                continue;
            if (mats.isEmpty())
                for (int s = 0; s <= 8; ++s) {
                    const double e = std::min(1e-4, thick * 0.01);
                    mats << revolveSliceAt(scene, ids.at(i), plate.x0 + e + (thick - 2.0 * e) * s / 8.0);
                }
            // 2) 이어진 맞닿은 변마다 필요한 깊이를 재고 늘림
            QPolygonF out;
            for (int q = 0; q < cnt;) {
                const int k = (start + q) % cnt;
                if (!touch.at(k)) {
                    out << pts.at(k);
                    ++q;
                    continue;
                }
                QPolygonF run;
                run << pts.at(k);
                while (q < cnt && touch.at((start + q) % cnt)) {
                    run << pts.at((start + q + 1) % cnt);
                    ++q;
                }
                const QPointF m = (run.at(0) + run.at(1)) * 0.5;
                const QPointF in = QPointF::dotProduct(c - m, n) > 0.0 ? n : -n;
                double need = 0.0;
                bool ok = true;
                for (int e = 0; e + 1 < run.size() && ok; ++e)
                    for (int s = 0; s <= 6 && ok; ++s) {
                        const QPointF p = run.at(e) + (run.at(e + 1) - run.at(e)) * (0.01 + 0.98 * s / 6.0);
                        const double rad = std::fabs(QPointF::dotProduct(c - p, n));
                        // 판이 회전체에 비해 두꺼워 둥근 면이 크게 휘면(받침판이 한 줄로 닿은 것 등) 늘리지 않음
                        ok = hz < rad && rad - std::sqrt(rad * rad - hz * hz) < 0.2 * thick;
                        double t = 0.02;
                        for (int z = 0; z < mats.size() && ok; ++z)
                            while (ok && !mats.at(z).contains(p + in * t)) {
                                t += 0.02;
                                ok = t < 0.5 * rad;     // 이 깊이에는 닿을 재료가 없음
                            }
                        need = std::max(need, t);
                    }
                // 넉넉히 파고들게 (맞닿기만 하면 합치기가 불안정하고, 투상도에서 묻힌 모서리로 판정되지 않음)
                const double depth = need + 0.5;
                for (int e = 0; e + 1 < run.size() && ok; ++e)
                    for (int s = 0; s <= 4 && ok; ++s)  // 속 구멍까지 뚫고 나가면 늘리지 않음
                        for (int z = 0; z < mats.size() && ok; ++z)
                            ok = mats.at(z).contains(run.at(e) + (run.at(e + 1) - run.at(e)) * (0.01 + 0.98 * s / 4.0) + in * depth);
                const int last = run.size() - 1;
                if (!ok) {
                    for (int e = 0; e < last; ++e)      // 끝점은 다음 변이 넣음
                        out << run.at(e);
                    continue;
                }
                bool ext0 = false, ext1 = false;
                const QPointF prev = out.isEmpty() ? pts.at((k + cnt - 1) % cnt) : out.last();
                const QPointF p0 = grownEnd(prev, run.at(0), in, depth, ext0);
                const QPointF p1 = grownEnd(pts.at((start + q + 1) % cnt), run.at(last), in, depth, ext1);
                if (!ext0)
                    out << run.at(0);
                out << p0;
                for (int e = 1; e < last; ++e)
                    out << run.at(e) + in * depth;
                out << p1;
                if (ext1 && q < cnt)
                    ++q;                                // 원래 끝 꼭짓점은 한 줄 위라 건너뜀 (다음 변은 맞닿지 않은 변)
                else if (ext1)
                    out.removeFirst();
                grown = true;
            }
            plate.rings[r] = out;
        }
    }
    plate.grown = plate.grown || grown;
    return grown;
}

QPainterPath PartPlacement::revolveSliceAt(MyGraphicsScene *scene, const QString &placementUuid, double z)
{
    if (!isRevolvePlacement(scene, placementUuid))
        return QPainterPath();
    const SymbolInfo pinfo = scene->symbolRegistry()->symbolInfo(placementUuid);
    SourceProfile sp;
    if (!sourceProfile(scene, pinfo.props.value(QStringLiteral("Source")).toString(), sp, nullptr, true))
        return QPainterPath();
    const double dz = z - placementZ(scene, placementUuid);
    if (std::fabs(dz) >= maxRadiusIn(sp.loops, 0.0, sp.L) - 1e-9)
        return QPainterPath();                          // 이 깊이는 부품을 지나지 않음
    const QPointF o(pinfo.props.value(QStringLiteral("ox")).toDouble(), pinfo.props.value(QStringLiteral("oy")).toDouble());
    const QPainterPath body = rotOf(sp, o).map(revolveShape(slicedProfile(sp, dz), o, pinfo.props.value(QStringLiteral("Flip")).toBool()));
    const QPainterPath gone = keptAwayAt(scene, pinfo, sp, dz, false);
    return gone.isEmpty() ? body : body.subtracted(gone);
}

QPainterPath PartPlacement::revolveFilledSliceAt(MyGraphicsScene *scene, const QString &placementUuid, double z)
{
    if (!isRevolvePlacement(scene, placementUuid))
        return QPainterPath();
    const SymbolInfo pinfo = scene->symbolRegistry()->symbolInfo(placementUuid);
    SourceProfile sp;
    if (!sourceProfile(scene, pinfo.props.value(QStringLiteral("Source")).toString(), sp, nullptr, true))
        return QPainterPath();
    const double dz = z - placementZ(scene, placementUuid);
    if (std::fabs(dz) >= maxRadiusIn(sp.loops, 0.0, sp.L) - 1e-9)
        return QPainterPath();
    // 바깥 둘레 아래를 축까지 메운 단면 (x, r): 비스듬·가로 변마다 축까지 내린 사각을 합침 → 속 빈 곳 없음
    QPainterPath env;
    for (int i = 0; i < sp.loops.size(); ++i) {
        if (sp.loops.at(i).hole)
            continue;
        const QPolygonF &g = sp.loops.at(i).pts;
        for (int k = 0; k < g.size(); ++k) {
            const QPointF p = g.at(k), q = g.at((k + 1) % g.size());
            if (std::fabs(p.x() - q.x()) < 1e-9)
                continue;                               // 세로 변은 넓이 없음
            QPolygonF quad;
            quad << QPointF(p.x(), 0.0) << p << q << QPointF(q.x(), 0.0);
            QPainterPath qp;
            qp.addPolygon(quad);
            qp.closeSubpath();
            env = env.isEmpty() ? qp : env.united(qp);
        }
    }
    if (env.isEmpty())
        return QPainterPath();
    SourceProfile filled = sp;
    filled.loops.clear();
    const QList<QPolygonF> polys = env.simplified().toFillPolygons();
    for (int i = 0; i < polys.size(); ++i) {
        RevolveLoop lp;
        lp.pts = polys.at(i);
        if (lp.pts.size() > 1 && lp.pts.first() == lp.pts.last())
            lp.pts.removeLast();                        // 닫힘점 중복 없음
        if (lp.pts.size() >= 3)
            filled.loops << lp;
    }
    const QPointF o(pinfo.props.value(QStringLiteral("ox")).toDouble(), pinfo.props.value(QStringLiteral("oy")).toDouble());
    const QPainterPath body = rotOf(sp, o).map(revolveShape(slicedProfile(filled, dz), o, pinfo.props.value(QStringLiteral("Flip")).toBool()));
    const QPainterPath gone = keptAwayAt(scene, pinfo, sp, dz, false);
    return gone.isEmpty() ? body : body.subtracted(gone);
}

namespace {
// 부품 단면(구멍 고리 제외)을 x 에서 세로로 지나는 선이 처음 만나는 재료 높이 = 그 x 의 구멍 반지름.
//   재료가 없으면 -1 (그 x 에는 부품 없음). 재료가 축에 닿으면 0 (속이 찬 축)
double boreRadiusAt(const QList<RevolveLoop> &loops, double x)
{
    double best = -1.0;
    for (int i = 0; i < loops.size(); ++i) {
        if (loops.at(i).hole)
            continue;
        const QPolygonF &g = loops.at(i).pts;
        for (int k = 0; k < g.size(); ++k) {
            const QPointF p = g.at(k), q = g.at((k + 1) % g.size());
            if ((p.x() > x) == (q.x() > x))
                continue;                               // 이 변은 x 를 지나지 않음 (세로 변 포함)
            const double t = (x - p.x()) / (q.x() - p.x());
            const double r = std::max(0.0, p.y() + t * (q.y() - p.y()));
            best = best < 0.0 ? r : std::min(best, r);
        }
    }
    return best;
}

// 구멍 토막 하나를 "측면도 파내기" 기록 모양으로 (축 = 도면 +X, 고리 (s, Z) 원 — s = 도면 Y − 축선 Y)
ExtrudeInfo boreCutInfo(const PlacedBore &b, const QString &plateUuid, double x0, double x1, int no)
{
    ExtrudeInfo e;
    e.uuid = QStringLiteral("bore:%1:%2").arg(b.placement).arg(no);
    e.name = QStringLiteral("구멍");
    e.plateBoss = true;
    e.cut = true;
    e.merge = true;
    e.host = plateUuid;
    e.a0 = QPointF(0.0, b.y);
    e.angleDeg = 0.0;
    e.x0 = x0;
    e.x1 = x1;
    const int n = 72;                                   // 5° 조각 — 투상도에서 매끈한 곡면으로 보임
    QPolygonF ring;
    for (int k = 0; k < n; ++k) {
        const double a = 2.0 * M_PI * k / n;            // 반시계 (바깥 고리)
        ring << QPointF(b.r * std::cos(a), b.z + b.r * std::sin(a));
    }
    e.rings << ring;
    return e;
}
} // namespace

QList<QLineF> PartPlacement::revolvePlanStepLines(MyGraphicsScene *scene, const QString &placementUuid, double y)
{
    QList<QLineF> out;
    if (!isRevolvePlacement(scene, placementUuid))
        return out;
    const SymbolInfo pinfo = scene->symbolRegistry()->symbolInfo(placementUuid);
    SourceProfile sp;
    if (!sourceProfile(scene, pinfo.props.value(QStringLiteral("Source")).toString(), sp))
        return out;
    const double ox = pinfo.props.value(QStringLiteral("ox")).toDouble();
    const double oy = pinfo.props.value(QStringLiteral("oy")).toDouble();
    const bool flip = pinfo.props.value(QStringLiteral("Flip")).toBool();
    const double oz = placementZ(scene, placementUuid);
    const double dy = y - oy, tol = 1e-6 + 1e-6 * sp.L, eps = std::max(1e-4, 1e-5 * sp.L);
    QList<double> done;                                 // 같은 x 에 선 하나
    for (int i = 0; i < sp.loops.size(); ++i) {
        if (sp.loops.at(i).hole)
            continue;
        const QPolygonF &g = sp.loops.at(i).pts;
        for (int k = 0; k < g.size(); ++k) {
            const QPointF p = g.at(k), q = g.at((k + 1) % g.size());
            if (std::fabs(p.x() - q.x()) > 1e-9 || std::fabs(p.y() - q.y()) < 1e-6)
                continue;                               // 세로 변(턱 면)만
            const double x = p.x(), ra = std::min(p.y(), q.y());
            if (ra <= std::fabs(dy) + tol)
                continue;                               // 이 높이에선 작은 쪽 반지름 안이 빈 곳이 아님
            // 양쪽 모두 반지름 ra 안쪽이 비어 있어야 (한쪽은 부품 밖이어도 됨 = 끝면의 구멍 입구)
            const double bl = boreRadiusAt(sp.loops, x - eps), br = boreRadiusAt(sp.loops, x + eps);
            const bool okL = bl < 0.0 || bl >= ra - tol, okR = br < 0.0 || br >= ra - tol;
            if (!okL || !okR || (bl < 0.0 && br < 0.0))
                continue;
            bool dup = false;
            for (int d = 0; d < done.size() && !dup; ++d)
                dup = std::fabs(done.at(d) - x) <= eps;
            if (dup)
                continue;
            done << x;
            const double w = std::sqrt(ra * ra - dy * dy);
            const double xd = toDrawingX(x, ox, sp.L, flip);
            out << QLineF(xd, oz - w, xd, oz + w);
        }
    }
    return out;
}

bool PartPlacement::revolveAxis(MyGraphicsScene *scene, const QString &placementUuid, QPointF &origin, QPointF &dir,
                                double &length, bool &flip)
{
    if (!isRevolvePlacement(scene, placementUuid))
        return false;
    const SymbolInfo pinfo = scene->symbolRegistry()->symbolInfo(placementUuid);
    SourceProfile sp;
    if (!sourceProfile(scene, pinfo.props.value(QStringLiteral("Source")).toString(), sp, nullptr, true))
        return false;
    origin = QPointF(pinfo.props.value(QStringLiteral("ox")).toDouble(), pinfo.props.value(QStringLiteral("oy")).toDouble());
    const double a = qDegreesToRadians(sp.rot);
    dir = QPointF(std::cos(a), std::sin(a));
    length = sp.L;
    flip = pinfo.props.value(QStringLiteral("Flip")).toBool();
    return true;
}

bool PartPlacement::isVerticalRevolve(MyGraphicsScene *scene, const QString &placementUuid)
{
    QPointF o, d;
    double L = 0.0;
    bool flip = false;
    return revolveAxis(scene, placementUuid, o, d, L, flip) && std::fabs(d.y()) > 0.5;
}

namespace {
// 단면 고리들을 축 위치 x 에서 지름 방향으로 지나는 선의 재료 구간 [r0, r1] (짝홀 규칙 — 바깥·구멍 고리 모두)
QList<QPair<double, double>> radialIntervalsAt(const QList<RevolveLoop> &loops, double x)
{
    QList<double> rs;
    for (int i = 0; i < loops.size(); ++i) {
        const QPolygonF &g = loops.at(i).pts;
        for (int k = 0; k < g.size(); ++k) {
            const QPointF p = g.at(k), q = g.at((k + 1) % g.size());
            if ((p.x() > x) == (q.x() > x))
                continue;                               // 이 변은 x 를 지나지 않음 (세로 변 포함)
            const double t = (x - p.x()) / (q.x() - p.x());
            rs << std::max(0.0, p.y() + t * (q.y() - p.y()));
        }
    }
    std::sort(rs.begin(), rs.end());
    QList<QPair<double, double>> out;
    for (int i = 0; i + 1 < rs.size(); i += 2)
        if (rs.at(i + 1) - rs.at(i) > 1e-9)
            out << qMakePair(rs.at(i), rs.at(i + 1));
    return out;
}

// 높이 y → 세로 축 회전체의 부품 좌표 x (축 시작 점 o, 방향 d, 뒤집기). 부품 밖이면 false
bool verticalLocalX(const QPointF &o, const QPointF &d, double L, bool flip, double y, double &x)
{
    const double s = (y - o.y()) / d.y();               // 축 시작 점에서 축 방향 거리
    if (s <= 0.0 || s >= L)
        return false;
    x = flip ? L - s : s;
    return true;
}
} // namespace

QPainterPath PartPlacement::verticalPlanSliceAt(MyGraphicsScene *scene, const QString &placementUuid, double y, bool filled)
{
    QPainterPath out;
    QPointF o, d;
    double L = 0.0;
    bool flip = false;
    if (!revolveAxis(scene, placementUuid, o, d, L, flip) || std::fabs(d.y()) < 0.5)
        return out;
    const SymbolInfo pinfo = scene->symbolRegistry()->symbolInfo(placementUuid);
    SourceProfile sp;
    if (!sourceProfile(scene, pinfo.props.value(QStringLiteral("Source")).toString(), sp, nullptr, true))
        return out;
    double x = 0.0;
    if (!verticalLocalX(o, d, L, flip, y, x))
        return out;
    const QList<QPair<double, double>> iv = radialIntervalsAt(sp.loops, x);
    if (iv.isEmpty())
        return out;
    const QPointF c(o.x(), placementZ(scene, placementUuid));   // 평면 좌표 (X, Z) 의 축 자리
    if (filled) {
        const double r = iv.last().second;
        out.addEllipse(c, r, r);
        return out;
    }
    for (int i = 0; i < iv.size(); ++i) {
        QPainterPath ring;
        ring.addEllipse(c, iv.at(i).second, iv.at(i).second);
        if (iv.at(i).first > 1e-9) {
            QPainterPath hole;
            hole.addEllipse(c, iv.at(i).first, iv.at(i).first);
            ring = ring.subtracted(hole);
        }
        out = out.isEmpty() ? ring : out.united(ring);
    }
    return out;
}

QPainterPath PartPlacement::verticalPlanShadow(MyGraphicsScene *scene, const QString &placementUuid, double y, double &top)
{
    QPainterPath out;
    QPointF o, d;
    double L = 0.0;
    bool flip = false;
    if (!revolveAxis(scene, placementUuid, o, d, L, flip) || std::fabs(d.y()) < 0.5)
        return out;
    const SymbolInfo pinfo = scene->symbolRegistry()->symbolInfo(placementUuid);
    SourceProfile sp;
    if (!sourceProfile(scene, pinfo.props.value(QStringLiteral("Source")).toString(), sp, nullptr, true))
        return out;
    const double yA = o.y(), yB = o.y() + d.y() * L;    // 부품 양 끝 높이
    const double yLo = std::min(yA, yB), yHi = std::max(yA, yB);
    if (y <= yLo)
        return out;                                     // 절단면 아래에 부품 없음
    top = std::min(y, yHi);
    // 높이 yLo ~ top 에 해당하는 부품 좌표 x 구간
    const double s0 = (yLo - o.y()) / d.y(), s1 = (top - o.y()) / d.y();
    double sa = std::min(s0, s1), sb = std::max(s0, s1);
    sa = std::max(0.0, sa);
    sb = std::min(L, sb);
    const double xa = flip ? L - sb : sa, xb = flip ? L - sa : sb;
    const double r = maxRadiusIn(sp.loops, std::min(xa, xb), std::max(xa, xb));
    if (r <= 1e-9)
        return out;
    out.addEllipse(QPointF(o.x(), placementZ(scene, placementUuid)), r, r);
    return out;
}

QList<PlacedBore> PartPlacement::boresOf(MyGraphicsScene *scene, const QString &plateUuid)
{
    QList<PlacedBore> out;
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
        SourceProfile sp;
        if (!sourceProfile(scene, pinfo.props.value(QStringLiteral("Source")).toString(), sp))
            continue;
        const double ox = pinfo.props.value(QStringLiteral("ox")).toDouble();
        const double oy = pinfo.props.value(QStringLiteral("oy")).toDouble();
        const bool flip = pinfo.props.value(QStringLiteral("Flip")).toBool();
        const double zc = placementZ(scene, ids.at(i));
        // 단면 꼭짓점의 x 로 나눈 구간마다 구멍 반지름 (구간 안에서는 아래 경계가 직선 하나)
        QList<double> xs;
        for (int l = 0; l < sp.loops.size(); ++l)
            if (!sp.loops.at(l).hole)
                for (int k = 0; k < sp.loops.at(l).pts.size(); ++k)
                    xs << sp.loops.at(l).pts.at(k).x();
        std::sort(xs.begin(), xs.end());
        QList<double> cuts;                             // 부품 좌표 x 경계
        for (int k = 0; k < xs.size(); ++k)
            if (cuts.isEmpty() || xs.at(k) - cuts.last() > kEps)
                cuts << xs.at(k);
        QList<PlacedBore> mine;                         // 부품 좌표 x 로 (아래에서 도면 X 로 바꿈)
        for (int k = 0; k + 1 < cuts.size(); ++k) {
            const double u = cuts.at(k), v = cuts.at(k + 1);
            const double d = 1e-6 * (v - u);
            const double ra = boreRadiusAt(sp.loops, u + d), rb = boreRadiusAt(sp.loops, v - d);
            if (ra < 0.0 || rb < 0.0)
                continue;                               // 이 구간엔 부품 재료가 없음
            // 반지름이 변하면(모따기·테이퍼) 4 토막으로 나눠 토막마다 짧은 쪽 반지름
            const int steps = std::fabs(ra - rb) < kEps ? 1 : 4;
            for (int s = 0; s < steps; ++s) {
                const double a = u + (v - u) * s / steps, b = u + (v - u) * (s + 1) / steps;
                const double r = std::min(boreRadiusAt(sp.loops, a + d), boreRadiusAt(sp.loops, b - d));
                if (r <= kEps)
                    continue;                           // 속이 찬 곳
                if (!mine.isEmpty() && std::fabs(mine.last().r - r) < kEps && std::fabs(mine.last().x1 - a) < kEps) {
                    mine.last().x1 = b;                 // 같은 반지름이 이어지면 한 토막
                    continue;
                }
                PlacedBore pb;
                pb.placement = ids.at(i);
                pb.x0 = a;
                pb.x1 = b;
                pb.y = oy;
                pb.z = zc;
                pb.r = r;
                mine << pb;
            }
        }
        for (int k = 0; k < mine.size(); ++k) {
            const double xa = toDrawingX(mine.at(k).x0, ox, sp.L, flip), xb = toDrawingX(mine.at(k).x1, ox, sp.L, flip);
            mine[k].x0 = std::min(xa, xb);
            mine[k].x1 = std::max(xa, xb);
            out << mine.at(k);
        }
    }
    // 하우징 빼기 (2026-12-05): 이 묶음을 지나가는 원기둥 배치의 바깥 모양 → 판을 깎는 토막 (cutter)
    //   판형 배치의 하우징 빼기(prismMembers BoolCutter)와 같은 규칙 — 원본 판(배치가 있는 부품도)은 하우징이 아님.
    //   묶음 판을 실제로 지나는 토막만 아래 공통 거르기에서 남는다
    if (!hasPlacements(scene, plateUuid)) {
        for (int i = 0; i < ids.size(); ++i) {
            if (!isCylinderCutter(scene, ids.at(i)))
                continue;
            const SymbolInfo pinfo = reg->symbolInfo(ids.at(i));
            SourceProfile sp;
            if (!sourceProfile(scene, pinfo.props.value(QStringLiteral("Source")).toString(), sp))
                continue;
            const double ox = pinfo.props.value(QStringLiteral("ox")).toDouble();
            const double oy = pinfo.props.value(QStringLiteral("oy")).toDouble();
            const bool flip = pinfo.props.value(QStringLiteral("Flip")).toBool();
            const double zc = placementZ(scene, ids.at(i));
            // 단면 꼭짓점 x 로 나눈 구간마다 바깥 반지름 (모따기처럼 반지름이 변하면 4 토막, 토막마다 큰 쪽 — 부품이 들어갈 자리)
            QList<double> xs;
            for (int l = 0; l < sp.loops.size(); ++l)
                if (!sp.loops.at(l).hole)
                    for (int k = 0; k < sp.loops.at(l).pts.size(); ++k)
                        xs << sp.loops.at(l).pts.at(k).x();
            std::sort(xs.begin(), xs.end());
            QList<double> cuts;
            for (int k = 0; k < xs.size(); ++k)
                if (cuts.isEmpty() || xs.at(k) - cuts.last() > kEps)
                    cuts << xs.at(k);
            QList<PlacedBore> mine;
            for (int k = 0; k + 1 < cuts.size(); ++k) {
                const double u = cuts.at(k), v = cuts.at(k + 1);
                const double d = 1e-4 * (v - u);
                const double ra = maxRadiusIn(sp.loops, u, u + d), rb = maxRadiusIn(sp.loops, v - d, v);
                const int steps = std::fabs(ra - rb) < kEps ? 1 : 4;
                for (int s = 0; s < steps; ++s) {
                    const double a = u + (v - u) * s / steps, b = u + (v - u) * (s + 1) / steps;
                    const double r = maxRadiusIn(sp.loops, a, b);
                    if (r <= kEps)
                        continue;
                    if (!mine.isEmpty() && std::fabs(mine.last().r - r) < kEps && std::fabs(mine.last().x1 - a) < kEps) {
                        mine.last().x1 = b;             // 같은 반지름이 이어지면 한 토막
                        continue;
                    }
                    PlacedBore pb;
                    pb.placement = ids.at(i);
                    pb.x0 = a;
                    pb.x1 = b;
                    pb.y = oy;
                    pb.z = zc;
                    pb.r = r;
                    pb.cutter = true;
                    mine << pb;
                }
            }
            for (int k = 0; k < mine.size(); ++k) {
                const double xa = toDrawingX(mine.at(k).x0, ox, sp.L, flip), xb = toDrawingX(mine.at(k).x1, ox, sp.L, flip);
                mine[k].x0 = std::min(xa, xb);
                mine[k].x1 = std::max(xa, xb);
                out << mine.at(k);
            }
        }
    }
    if (out.isEmpty())
        return out;
    // 묶음의 판(A·합친 판 B)이 실제로 지나는 토막만 남김 (2026-12-04, 점검: 둥근 모서리·모따기가 있는 단면은
    //   꼭짓점마다 토막이 나뉘어 291 개가 되었음 — Blender 커터·화면용 판 나누기가 그만큼 무거워짐)
    QList<ExtrudeInfo> plates;
    {
        ExtrudeInfo ea;
        if (ExtrudeFeature::resolve(scene, plateUuid, ea) && !ea.rings.isEmpty())
            plates << ea;
        const QMap<QString, SymbolInfo> &all = reg->allSymbols();
        for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
            if (it.value().type != QLatin1String("MechExtrude") ||
                it.value().props.value(QStringLiteral("BoolInto")).toString() != plateUuid)
                continue;
            ExtrudeInfo bi;
            if (ExtrudeFeature::resolve(scene, it.key(), bi) && bi.boolRole == ExtrudeInfo::BoolMerged && !bi.rings.isEmpty())
                plates << bi;
        }
    }
    QList<PlacedBore> hit;
    for (int i = 0; i < out.size(); ++i) {
        const PlacedBore &b = out.at(i);
        QPainterPath band;
        band.addRect(QRectF(QPointF(b.x0, b.y - b.r), QPointF(b.x1, b.y + b.r)));
        bool through = false;
        for (int p = 0; p < plates.size() && !through; ++p) {
            const ExtrudeInfo &pl = plates.at(p);
            if (pl.x1 <= b.z - b.r + kEps || pl.x0 >= b.z + b.r - kEps)
                continue;                               // 깊이가 겹치지 않음
            const QRectF r = ExtrudeFeature::ringsPath(pl.rings).intersected(band).boundingRect();
            through = r.width() > kEps && r.height() > kEps;
        }
        if (through)
            hit << b;
    }
    return hit;
}

QPainterPath PartPlacement::boreSliceAt(MyGraphicsScene *scene, const QString &plateUuid, double z)
{
    QPainterPath out;
    const QList<PlacedBore> bs = boresOf(scene, plateUuid);
    for (int i = 0; i < bs.size(); ++i) {
        const double dz = z - bs.at(i).z;
        if (std::fabs(dz) >= bs.at(i).r)
            continue;                                   // 이 깊이는 구멍을 지나지 않음
        const double h = std::sqrt(bs.at(i).r * bs.at(i).r - dz * dz);
        QPainterPath p;
        p.addRect(QRectF(QPointF(bs.at(i).x0, bs.at(i).y - h), QPointF(bs.at(i).x1, bs.at(i).y + h)));
        out = out.isEmpty() ? p : out.united(p);
    }
    return out;
}

QList<ExtrudeInfo> PartPlacement::boreCuts(MyGraphicsScene *scene, const QString &plateUuid)
{
    QList<ExtrudeInfo> out;
    const QList<PlacedBore> bs = boresOf(scene, plateUuid);
    if (bs.isEmpty())
        return out;
    // 묶음의 판: A + 합친 판 B (재료). 돌기·판 배치는 넣지 않음
    QList<ExtrudeInfo> plates;
    {
        ExtrudeInfo ea;
        if (ExtrudeFeature::resolve(scene, plateUuid, ea) && !ea.rings.isEmpty())
            plates << ea;
        const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
        for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
            if (it.value().type != QLatin1String("MechExtrude") ||
                it.value().props.value(QStringLiteral("BoolInto")).toString() != plateUuid)
                continue;
            ExtrudeInfo bi;
            if (ExtrudeFeature::resolve(scene, it.key(), bi) && bi.boolRole == ExtrudeInfo::BoolMerged && !bi.rings.isEmpty())
                plates << bi;
        }
    }
    int no = 0;
    for (int i = 0; i < bs.size(); ++i) {
        const PlacedBore &b = bs.at(i);
        // 구멍 토막을 정면(X, Y)에서 본 띠 — 판이 이 띠 안을 지나고 깊이도 겹쳐야 판을 뚫음
        QPainterPath band;
        band.addRect(QRectF(QPointF(b.x0, b.y - b.r), QPointF(b.x1, b.y + b.r)));
        for (int p = 0; p < plates.size(); ++p) {
            const ExtrudeInfo &pl = plates.at(p);
            if (pl.x1 <= b.z - b.r + kEps || pl.x0 >= b.z + b.r - kEps)
                continue;
            const QRectF hit = ExtrudeFeature::ringsPath(pl.rings).intersected(band).boundingRect();
            if (hit.width() < kEps || hit.height() < kEps)
                continue;
            // 판이 지나는 X 구간만 (조금 내밀어 판 면과 겹치지 않게) — 빈 곳에 파낸 모서리가 그려지지 않게
            const double x0 = std::max(b.x0, hit.left() - 1e-3), x1 = std::min(b.x1, hit.right() + 1e-3);
            if (x1 - x0 > kEps)
                out << boreCutInfo(b, plateUuid, x0, x1, no++);
        }
    }
    return out;
}

bool PartPlacement::isCylinderCutter(MyGraphicsScene *scene, const QString &placementUuid)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(placementUuid))
        return false;
    const SymbolInfo info = scene->symbolRegistry()->symbolInfo(placementUuid);
    if (info.type != QLatin1String(kType) ||
        !CylinderPart::isCylinder(scene, info.props.value(QStringLiteral("Source")).toString()))
        return false;
    // 부품 합치기로 어떤 판에 합친(union) 원기둥은 그 판의 재료 → 깎지 않음 (빼기 합치기는 깎음)
    int op = ExtrudeFeature::BoolUnion;
    return placementBoolTarget(scene, placementUuid, &op).isEmpty() || op != ExtrudeFeature::BoolUnion;
}

bool PartPlacement::isCylinderHousing(MyGraphicsScene *scene, const QString &cylinderUuid)
{
    if (!CylinderPart::isCylinder(scene, cylinderUuid))
        return false;
    const CylinderParams p = CylinderPart::paramsOf(scene, cylinderUuid);
    // 단면 표시 · 가로 · 배치가 없는 원본 (배치가 있으면 부품도 — 판형 부품의 원본 판이 하우징이 아닌 것과 같은 규칙)
    return p.section && !p.vertical && !hasPlacements(scene, cylinderUuid);
}

QString PartPlacement::cylinderTargetOf(MyGraphicsScene *scene, const QString &placementUuid, int *op)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(placementUuid))
        return QString();
    const QMap<QString, QVariant> &pr = scene->symbolRegistry()->symbolInfo(placementUuid).props;
    const QString cyl = pr.value(QStringLiteral("CylInto")).toString();
    if (cyl.isEmpty() || !CylinderPart::isCylinder(scene, cyl))
        return QString();                               // 원기둥을 지웠으면 합치지 않은 것으로 봄
    if (op)
        *op = pr.value(QStringLiteral("CylOp"), int(ExtrudeFeature::BoolUnion)).toInt();
    return cyl;
}

bool PartPlacement::setCylinderBool(IAppContext *ctx, MyGraphicsScene *scene, const QString &placementUuid,
                                    const QString &cylinderUuid, int op, bool keepLines, QString *error)
{
    if (!ctx || !scene || !scene->symbolRegistry()->hasSymbol(placementUuid)) {
        if (error)
            *error = QObject::tr("배치를 찾지 못했습니다.");
        return false;
    }
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const SymbolInfo ob = reg->symbolInfo(placementUuid);
    const QString oldCyl = ob.props.value(QStringLiteral("CylInto")).toString();
    if (!cylinderUuid.isEmpty()) {
        // 판형 배치만, 판에 합친 배치는 안 됨, 단면·가로 원기둥 하우징만
        if (!isPrism(scene, ob.props.value(QStringLiteral("Source")).toString()) ||
            !ob.props.value(QStringLiteral("BoolInto")).toString().isEmpty()) {
            if (error)
                *error = QObject::tr("원기둥에는 판에 합치지 않은 판형 배치만 합칠 수 있습니다.");
            return false;
        }
        if (!isCylinderHousing(scene, cylinderUuid)) {
            if (error)
                *error = QObject::tr("단면(해칭) 표시 · 가로 · 배치하지 않은 원기둥만 A 로 쓸 수 있습니다.");
            return false;
        }
        if (op != ExtrudeFeature::BoolUnion && op != ExtrudeFeature::BoolSubtract) {
            if (error)
                *error = QObject::tr("원기둥과 판 배치는 합치기·빼기만 됩니다.");
            return false;
        }
    }
    SymbolInfo nb = ob;
    if (cylinderUuid.isEmpty()) {
        nb.props.remove(QStringLiteral("CylInto"));
        nb.props.remove(QStringLiteral("CylOp"));
        nb.props.remove(QStringLiteral("BoolKeepLines"));
    } else {
        nb.props[QStringLiteral("CylInto")] = cylinderUuid;
        nb.props[QStringLiteral("CylOp")] = op;
        if (keepLines)
            nb.props[QStringLiteral("BoolKeepLines")] = true;
        else
            nb.props.remove(QStringLiteral("BoolKeepLines"));
    }
    if (ctx->undoStack())
        ctx->undoStack()->push(new UpdateRegistryCommand(reg, placementUuid, ob, nb));
    else
        reg->registerSymbol(placementUuid, nb);
    redraw(ctx, scene, placementUuid);                  // 흡수면 선 없음 · 남김이면 점선 · 풀면 다시 외형선
    // 원기둥 다시 그림 (해칭·외형이 합친/뺀 모양으로) — 예전 원기둥도 (다른 원기둥으로 옮긴 경우)
    QStringList cyls;
    if (!cylinderUuid.isEmpty())
        cyls << cylinderUuid;
    if (!oldCyl.isEmpty() && oldCyl != cylinderUuid && CylinderPart::isCylinder(scene, oldCyl))
        cyls << oldCyl;
    for (int i = 0; i < cyls.size(); ++i)
        CylinderPart::update(ctx, scene, cyls.at(i), CylinderPart::paramsOf(scene, cyls.at(i)));
    return true;
}

QList<PlacedBore> PartPlacement::cylinderHousingBores(MyGraphicsScene *scene, const QString &cylinderUuid,
                                                     const CylinderParams *params, const QPointF *axisStart)
{
    QList<PlacedBore> out;
    if (!CylinderPart::isCylinder(scene, cylinderUuid) || placements(scene).isEmpty())
        return out;
    const CylinderParams cp = params ? *params : CylinderPart::paramsOf(scene, cylinderUuid);
    // 하우징 조건 (isCylinderHousing 과 같음 — 새 값으로 판단)
    if (!cp.section || cp.vertical || hasPlacements(scene, cylinderUuid))
        return out;
    const QPointF a0 = axisStart ? *axisStart : CylinderPart::axisStart(scene, cylinderUuid);   // 지금 축 시작점 (MOVE 반영)
    const double a = a0.x(), b = a0.x() + cp.l, y = a0.y();
    // 원기둥 축선 깊이 = Z 0 (원본 회전체는 Z 0 평면 위의 수평 축)
    const double z = 0.0;
    const QList<PlacedProfile> pps = placedProfiles(scene);
    QList<HoleReq> reqs;
    for (int i = 0; i < pps.size(); ++i) {
        const PlacedProfile &pp = pps.at(i);
        if (std::fabs(pp.oy - y) > kAxisTol || std::fabs(pp.oz - z) > kAxisTol)
            continue;                                   // 같은 축선이 아님 (축이 어긋나면 둥근 축 방향 구멍이 안 됨)
        if (pp.props.value(QStringLiteral("Source")).toString() == cylinderUuid)
            continue;
        // 부품 합치기로 판에 합친(union) 배치는 그 판의 재료 — 이 원기둥은 뚫지 않음
        int op = ExtrudeFeature::BoolUnion;
        if (!placementBoolTarget(scene, pp.uuid, &op).isEmpty() && op == ExtrudeFeature::BoolUnion)
            continue;
        // 판 하우징과 같은 요구 지름 (원기둥 배치 = 하우징 빼기라 공차 없이 모양 그대로)
        reqs << requirements(pp, a, b, isCylinderCutter(scene, pp.uuid));
    }
    if (reqs.isEmpty())
        return out;
    // 벽 하나 = 원기둥 길이 전체 (양쪽 끝면이 바깥 면)
    QList<PlateHole> holes;
    emitWallHoles(holes, a, b, y, combine(reqs, a, b), true, true, z);
    // 판 구멍(입구·방향·관통/깊이·카운터보어) → 축 방향 원통 토막
    for (int i = 0; i < holes.size(); ++i) {
        const PlateHole &h = holes.at(i);
        const double ex = h.entry.x(), sg = h.dir.x() >= 0.0 ? 1.0 : -1.0;
        const double len = h.hole.throughHole ? h.thickness : std::min(h.hole.depth, h.thickness);
        for (int part = 0; part < 2; ++part) {
            double r = h.hole.diameter * 0.5, l = len;
            if (part == 1) {
                if (!h.hole.hasCounterbore || h.hole.cbDiameter <= h.hole.diameter || h.hole.cbDepth <= 0.0)
                    break;
                r = h.hole.cbDiameter * 0.5;
                l = std::min(h.hole.cbDepth, len);
            }
            if (r <= kEps || l <= kEps)
                continue;
            PlacedBore pb;
            pb.placement = cylinderUuid;
            pb.x0 = std::min(ex, ex + sg * l);
            pb.x1 = std::max(ex, ex + sg * l);
            pb.y = y;
            pb.z = z;
            pb.r = r;
            out << pb;
        }
    }
    return out;
}

bool PartPlacement::isBoreCut(const ExtrudeInfo &e)
{
    return e.uuid.startsWith(QLatin1String("bore:"));
}

int PartPlacement::refreshBoreOutlines(IAppContext *ctx, MyGraphicsScene *scene)
{
    if (!ctx || !scene)
        return 0;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    // 다시 그릴 묶음 A: 스케치선을 끈(외형선을 따로 그리는) 합친 판 중 구멍이 판을 지나고 아직 갱신 표시가 없는 것
    QStringList targets;
    const QMap<QString, SymbolInfo> all = reg->allSymbols();   // 복사 (아래에서 기록을 고침)
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QMap<QString, QVariant> &p = it.value().props;
        if (it.value().type != QLatin1String("MechExtrude") || !p.value(QStringLiteral("Standalone")).toBool() ||
            !p.value(QStringLiteral("BoolInto")).toString().isEmpty() || p.value(QStringLiteral("BoreOutline")).toBool())
            continue;
        if (!ExtrudeFeature::sketchHidden(scene, it.key()))
            continue;
        if (boreCuts(scene, it.key()).isEmpty())
            continue;                                   // 구멍이 판을 지나지 않음 — 옛 외형도 그대로 맞음
        targets << it.key();
    }
    if (targets.isEmpty())
        return 0;
    QUndoStack *undo = ctx->undoStack();
    if (undo)
        undo->beginMacro(QObject::tr("합친 회전체 구멍 자리 다시 그리기"));
    for (int i = 0; i < targets.size(); ++i) {
        // 투상도 + 정면 외형(SectionView::regenerate → BoolMenu::refreshOutline)
        ProjectionView::regeneratePart(ctx, scene, targets.at(i));
        const SymbolInfo oldInfo = reg->symbolInfo(targets.at(i));
        SymbolInfo info = oldInfo;
        info.props[QStringLiteral("BoreOutline")] = true;
        if (undo)
            undo->push(new UpdateRegistryCommand(reg, targets.at(i), oldInfo, info));
        else
            reg->registerSymbol(targets.at(i), info);
    }
    if (undo)
        undo->endMacro();
    if (ctx->commandDock())
        ctx->commandDock()->logMessage(QObject::tr("합친 회전체 구멍 안의 판 선을 지웠습니다 (부품 %1개 외형 다시 그림).")
                                           .arg(targets.size()),
                                       CommandDock::Info);
    return targets.size();
}

QString PartPlacement::prismPlacementAt(MyGraphicsScene *scene, const QPointF &pos, bool freeOnly)
{
    if (!scene)
        return QString();
    const QStringList ids = placements(scene);
    for (int i = 0; i < ids.size(); ++i) {
        if (isHidden(scene, ids.at(i)))
            continue;
        if (freeOnly && (!scene->symbolRegistry()->symbolInfo(ids.at(i)).props.value(QStringLiteral("BoolInto")).toString().isEmpty() ||
                         !cylinderTargetOf(scene, ids.at(i)).isEmpty()))   // 원기둥에 합친 판 배치도 (2026-12-05)
            continue;
        if (isRevolvePlacement(scene, ids.at(i)) && !isMergeableRevolve(scene, ids.at(i)))
            continue;                                   // 베어링 배치는 합치기 대상 아님
        if (placedShape(scene, ids.at(i)).contains(pos))
            return ids.at(i);
    }
    return QString();
}

// ── 그린 자리 그대로 합치기 (2026-12-04) ──
QString PartPlacement::mergeableSourceAt(MyGraphicsScene *scene, const QPointF &pos)
{
    if (!scene)
        return QString();
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        // 축·단면 회전체만 (베어링은 합치기 대상 아님 — isMergeableRevolve 와 같은 규칙)
        if (it.value().type != QLatin1String("MechShaft") && it.value().type != QLatin1String("MechRevolve"))
            continue;
        // 배치가 있는 원본 = 부품도 → 배치 쪽을 골라야 함 (부품도를 하우징에 합치면 안 됨)
        if (hasPlacements(scene, it.key()))
            continue;
        if (sourceInPlaceShape(scene, it.key()).contains(pos))
            return it.key();
    }
    return QString();
}

QString PartPlacement::mergeBlockReason(MyGraphicsScene *scene, const QPointF &pos)
{
    if (!scene)
        return QString();
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechShaft") && it.value().type != QLatin1String("MechRevolve"))
            continue;
        // 축 각도와 상관없이 정면 윤곽: 단면 고리 (x, r) → 원점 + 축 방향·x + 법선·(±r)
        QList<RevolveLoop> loops;
        QPointF o;
        double angleDeg = 0.0;
        QString nm;
        if (!MechModel3D::revolveSection(scene, it.key(), loops, o, angleDeg, nm) || loops.isEmpty())
            continue;
        const double a = qDegreesToRadians(angleDeg);
        const QPointF d(std::cos(a), std::sin(a)), n(-std::sin(a), std::cos(a));
        QPainterPath shape;
        for (int i = 0; i < loops.size(); ++i) {
            if (loops.at(i).hole)
                continue;
            for (int side = -1; side <= 1; side += 2) {
                QPolygonF poly;
                for (int k = 0; k < loops.at(i).pts.size(); ++k) {
                    const QPointF &p = loops.at(i).pts.at(k);
                    poly << o + d * p.x() + n * (side * std::fabs(p.y()));
                }
                QPainterPath pp;
                pp.addPolygon(poly);
                pp.closeSubpath();
                shape = shape.united(pp);
            }
        }
        if (!shape.contains(pos))
            continue;
        const QString name = it.value().name.isEmpty() ? nm : it.value().name;
        if (std::fabs(std::sin(a)) > 1e-3 && std::fabs(std::cos(a)) > 1e-3)
            return QStringLiteral("'%1' 은 축이 %2° 로 비스듬해 판에 합칠 수 없습니다. 축이 가로 또는 세로인 회전체만 합칠 수 있습니다.")
                .arg(name)
                .arg(angleDeg, 0, 'f', 1);
        if (hasPlacements(scene, it.key()))
            return QStringLiteral("'%1' 은 배치가 있는 원본(부품도)입니다. 판 옆에 놓은 그 배치 안을 클릭하세요.").arg(name);
    }
    return QString();
}

QPainterPath PartPlacement::sourceInPlaceShape(MyGraphicsScene *scene, const QString &sourceUuid)
{
    SourceProfile sp;
    if (!sourceProfile(scene, sourceUuid, sp, nullptr, true))
        return QPainterPath();                          // 가로·세로 축이 아니거나 못 읽음
    for (int i = sp.loops.size() - 1; i >= 0; --i)      // placedShape 와 같이 속 구멍은 메움
        if (sp.loops.at(i).hole)
            sp.loops.removeAt(i);
    return rotOf(sp, sp.left).map(revolveShape(sp, sp.left, false));   // 원본 왼쪽(축 시작) 끝 = 놓을 자리
}

bool PartPlacement::sourceInPlaceZRange(MyGraphicsScene *scene, const QString &sourceUuid, double &z0, double &z1)
{
    SourceProfile sp;
    if (!sourceProfile(scene, sourceUuid, sp, nullptr, true))
        return false;
    const double r = maxRadiusIn(sp.loops, 0.0, sp.L);
    z0 = -r;                                            // 원본 회전체의 3D 위치 = 축선 Z 0
    z1 = r;
    return true;
}

QString PartPlacement::placeInPlace(IAppContext *ctx, MyGraphicsScene *scene, const QString &sourceUuid, QString *error)
{
    QPointF left;
    double L = 0.0;
    QString why;
    if (!sourceFrame(scene, sourceUuid, left, L, &why, true)) {   // 세로 축도 (2026-12-06)
        if (error)
            *error = why;
        return QString();
    }
    HoleSpec holes;
    holes.mode = QStringLiteral("none");                // 합치기 재료가 될 부품 — 하우징 구멍 없음
    DepthSpec depth;
    depth.mode = QStringLiteral("abs");                 // 원본 그대로 Z 0 (하우징 가운데가 0 이 아니어도 원래 자리)
    depth.value = 0.0;
    return place(ctx, scene, sourceUuid, left, false, holes, error, false, depth);
}

QString PartPlacement::mergedPlateAt(MyGraphicsScene *scene, const QString &sourceUuid, const QPointF &pos)
{
    if (!scene || sourceUuid.isEmpty())
        return QString();
    const SceneSymbolRegistry *reg = scene->symbolRegistry();
    const QStringList ids = placements(scene);
    for (int i = 0; i < ids.size(); ++i) {
        const SymbolInfo pinfo = reg->symbolInfo(ids.at(i));
        if (pinfo.props.value(QStringLiteral("Source")).toString() != sourceUuid)
            continue;
        const QString target = boolTargetOf(scene, ids.at(i));
        if (!target.isEmpty() && placedShape(scene, ids.at(i)).contains(pos))
            return target;
    }
    return QString();
}

bool PartPlacement::sourceFrame(MyGraphicsScene *scene, const QString &sourceUuid, QPointF &left, double &length,
                                QString *why, bool allowVertical)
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
    if (!sourceProfile(scene, sourceUuid, sp, why, allowVertical))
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
    // 원기둥 하우징 (2026-12-05): 원기둥 축선 + 양 끝면 (판 하우징의 벽 면처럼 턱 붙임 후보)
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (!isCylinderHousing(scene, it.key()))
            continue;
        const QPointF a0 = CylinderPart::axisStart(scene, it.key());
        const double cl = CylinderPart::paramsOf(scene, it.key()).l;
        int k = -1;
        for (int i = 0; i < axes.size() && k < 0; ++i)
            if (std::fabs(axes.at(i) - a0.y()) <= kAxisTol)
                k = i;
        if (k < 0) {
            axes << a0.y();
            faces << QList<double>();
            k = int(axes.size()) - 1;
        }
        faces[k] << a0.x() << a0.x() + cl;
    }
}

QString PartPlacement::place(IAppContext *ctx, MyGraphicsScene *scene, const QString &sourceUuid, const QPointF &origin,
                             bool flip, const HoleSpec &holes, QString *error, bool regenViews, const DepthSpec &depth)
{
    QPointF left;
    double L = 0.0;
    QString why;
    // 세로 축 원본도 받음 (그린 자리 그대로 합치기 placeInPlace 경로, 2026-12-06) — 끼워진 축(Mount) 찾기는 수평만
    if (!ctx || !scene || !sourceFrame(scene, sourceUuid, left, L, &why, true)) {
        if (error)
            *error = why.isEmpty() ? QStringLiteral("배치할 부품(축·베어링·단면 회전체·판)을 찾지 못했습니다.") : why;
        return QString();
    }
    bool verticalSrc = false;
    {
        SourceProfile vsp;
        verticalSrc = !isPrism(scene, sourceUuid) && sourceProfile(scene, sourceUuid, vsp, nullptr, true) &&
                      std::fabs(vsp.rot) > 1e-9;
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
        const QString mount = verticalSrc ? QString() : mountFor(scene, origin, L);
        if (!mount.isEmpty())
            props[QStringLiteral("Mount")] = mount;
    }
    const QString srcName = scene->symbolRegistry()->symbolInfo(sourceUuid).name;
    // 이름: "<원본> 배치-N" (예: 축-1 배치-1). 기준 도형 없음 → ox/oy 가 곧 놓은 자리
    const QString uuid = MechPartTag::registerPart(scene, undo, nullptr, QString::fromLatin1(kType),
                                                   srcName + QStringLiteral(" 배치"), props, origin, 0.0, &origin);
    if (!uuid.isEmpty()) {
        drawPlacement(ctx, scene, uuid);
        refreshHousings(ctx, scene, regenViews);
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

namespace {
// 배치 안보이기·보이기 한 번 (undo 용) — redo = 새 상태, undo = 옛 상태. 배치 선의 보임도 setHidden 이 맞춤
class SetPlacementHiddenCommand : public QUndoCommand
{
public:
    SetPlacementHiddenCommand(MyGraphicsScene *scene, const QString &uuid, bool hidden)
        : m_scene(scene), m_uuid(uuid), m_hidden(hidden)
    {
        setText(hidden ? QObject::tr("배치 부품 안보이기") : QObject::tr("배치 부품 보이기"));
    }
    void redo() override { PartPlacement::setHidden(m_scene, m_uuid, m_hidden); }
    void undo() override { PartPlacement::setHidden(m_scene, m_uuid, !m_hidden); }

private:
    MyGraphicsScene *m_scene;
    QString m_uuid;
    bool m_hidden;
};
} // namespace

int PartPlacement::setHiddenWithViews(IAppContext *ctx, MyGraphicsScene *scene, const QStringList &placementUuids,
                                      bool hidden)
{
    if (!scene)
        return 0;
    QStringList changed;
    for (int i = 0; i < placementUuids.size(); ++i)
        if (scene->symbolRegistry()->hasSymbol(placementUuids.at(i)) && isHidden(scene, placementUuids.at(i)) != hidden)
            changed << placementUuids.at(i);
    if (changed.isEmpty())
        return 0;
    QUndoStack *undo = ctx ? ctx->undoStack() : nullptr;
    if (undo)
        undo->beginMacro(hidden ? QObject::tr("배치 부품 안보이기") : QObject::tr("배치 부품 보이기"));
    for (int i = 0; i < changed.size(); ++i) {
        if (undo)
            undo->push(new SetPlacementHiddenCommand(scene, changed.at(i), hidden));   // push 가 redo 실행
        else
            setHidden(scene, changed.at(i), hidden);
    }
    // 하우징 판의 투상도를 다시 그림 — drawInHousingView 가 숨긴 배치를 빼고 그림
    refreshHousings(ctx, scene, true);
    if (undo)
        undo->endMacro();
    return changed.size();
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
    // 원기둥 배치: 판 메뉴와 같은 [정면 단면으로 보기 (해칭)] — 원본 원기둥 표시를 바꾸면 모든 배치 선도 따라 바뀜
    QAction *frontSec = nullptr;
    const QString src = scene->symbolRegistry()->symbolInfo(id).props.value(QStringLiteral("Source")).toString();
    if (CylinderPart::isCylinder(scene, src)) {
        menu.addSeparator();
        frontSec = menu.addAction(QObject::tr("정면 단면으로 보기 (해칭)"));
        frontSec->setCheckable(true);
        frontSec->setChecked(CylinderPart::paramsOf(scene, src).section);
    }
    QAction *chosen = menu.exec(QCursor::pos());
    if (frontSec && chosen == frontSec) {
        CylinderPart::setSection(ctx, scene, src, frontSec->isChecked());
        return true;
    }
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
    setHiddenWithViews(ctx, scene, QStringList{id}, true);   // 투상도에서도 빠짐 (2026-12-08)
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
    removeRecords(ctx, scene, targets);
    // 하우징 구멍 다시 계산 → 지운 배치가 낸 구멍이 없어짐 (단면 외형·투상도도 다시 그림)
    refreshHousings(ctx, scene, true);
    if (undo)
        undo->endMacro();
    return true;
}

// 배치 기록들과 그 선을 지움 (합치기 목록에서도 뺌). 하우징 갱신·undo 매크로는 부르는 쪽
void PartPlacement::removeRecords(IAppContext *ctx, MyGraphicsScene *scene, const QStringList &targets)
{
    if (!scene)
        return;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    QUndoStack *undo = ctx ? ctx->undoStack() : nullptr;
    for (int t = 0; t < targets.size(); ++t) {
        const QString id = targets.at(t);
        if (!reg->hasSymbol(id))
            continue;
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
}

// 원본이 살아 있나 — 기록이 있고, 축·베어링·원기둥이면 원본 도면에 부품 태그 도형이 하나라도 남아 있어야 함
//   (축·베어링·원기둥은 ERASE 로 선을 지워도 기록은 남고, 3D·배치는 태그 도형이 있는 것만 원본으로 봄).
//   판(MechExtrude)·단면 회전체(영역 방식)는 선을 지우면 ExtrudeTargets::purgeDeadPlates/purgeDeadRevolves 가 기록을 지움
bool PartPlacement::sourceAlive(MyGraphicsScene *scene, const QString &sourceUuid, const QSet<QString> &taggedParts)
{
    if (!scene || sourceUuid.isEmpty())
        return false;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    if (!reg->hasSymbol(sourceUuid))
        return false;
    const QString type = reg->symbolInfo(sourceUuid).type;
    const bool tagged = type == QLatin1String("MechShaft") || type == QLatin1String("MechDeepGrooveBearing") ||
                        CylinderPart::isCylinder(scene, sourceUuid);
    return !tagged || taggedParts.contains(sourceUuid);
}

int PartPlacement::purgeOrphans(IAppContext *ctx, MyGraphicsScene *scene)
{
    if (!scene)
        return 0;
    const QStringList ids = placements(scene);
    if (ids.isEmpty())
        return 0;
    // 도면에 남은 부품 태그 (한 번만 훑음)
    QSet<QString> taggedParts;
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        const QString id = items.at(i)->data(MECH_DATA_PART_ID).toString();
        if (!id.isEmpty())
            taggedParts.insert(id);
    }
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    QStringList dead;
    for (int i = 0; i < ids.size(); ++i)
        if (!sourceAlive(scene, reg->symbolInfo(ids.at(i)).props.value(QStringLiteral("Source")).toString(), taggedParts))
            dead << ids.at(i);
    // 지운 원본의 배치에 끼워진(Mount) 베어링·커버 배치는 자기 원본이 살아 있으면 남김 (Mount 는 끊긴 채 — 따라가기에서 무시)
    removeRecords(ctx, scene, dead);
    return dead.size();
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

namespace {
// 두 경로가 넓이 있게 겹치나 (변만 맞닿은 것은 아님)
bool overlapsWithArea(const QPainterPath &a, const QPainterPath &b)
{
    if (a.isEmpty() || b.isEmpty() || !a.boundingRect().intersects(b.boundingRect()))
        return false;
    const QRectF r = a.intersected(b).boundingRect();
    return r.width() > 1e-6 && r.height() > 1e-6;
}

// 원기둥 하우징의 지금 선 (MECH_DATA_PART_ID) — 경계 상자, 선이 모두 moved 안에 있나
bool cylinderLines(MyGraphicsScene *scene, const QString &uuid, const QSet<QGraphicsItem *> &moved, QRectF &box,
                   bool &allMoved)
{
    bool any = false;
    allMoved = true;
    box = QRectF();
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        const CadItem *ci = dynamic_cast<const CadItem *>(items.at(i));
        if (!ci || items.at(i)->data(MECH_DATA_PART_ID).toString() != uuid)
            continue;
        const QRectF r = items.at(i)->sceneTransform().mapRect(ci->geometryPath().boundingRect());
        box = any ? box.united(r) : r;
        any = true;
        if (!moved.contains(items.at(i)))
            allMoved = false;
    }
    if (!any)
        allMoved = false;
    return any;
}
} // namespace

int PartPlacement::followMove(IAppContext *ctx, MyGraphicsScene *scene, QUndoStack *undo,
                              const QSet<QGraphicsItem *> &moved, const QPointF &delta, const QStringList &movedPlates,
                              const QStringList &boxHidden)
{
    int count = 0;
    if (!scene || moved.isEmpty() || std::hypot(delta.x(), delta.y()) < 1e-12)
        return count;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const QStringList ids = placements(scene);
    const QList<QGraphicsItem *> items = scene->items();
    QSet<QString> movedIds;
    QStringList redrawIds;                              // 선은 안 옮겨졌는데 기록을 옮긴 배치 → 다시 그림
    // ① 배치 선이 모두 옮겨진 배치 / 옮긴 판에 합친 배치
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
        if (withPlate && any && !allMoved)
            redrawIds << ids.at(p);
        ++count;
    }
    // ② 창(교차) 선택 영역 안에 있던 숨긴 배치 (2026-12-05) — 선이 숨어 선택되지 않았음
    for (int i = 0; i < boxHidden.size(); ++i) {
        const QString id = boxHidden.at(i);
        if (movedIds.contains(id) || !ids.contains(id))
            continue;
        // 축에 끼워진 베어링·커버는 축이 옮겨질 때만 (④) — 혼자 축에서 떨어져 나가지 않게
        const QString mount = reg->symbolInfo(id).props.value(QStringLiteral("Mount")).toString();
        if (!mount.isEmpty() && reg->hasSymbol(mount))
            continue;
        shiftRecord(reg, undo, id, delta);
        movedIds.insert(id);
        redrawIds << id;
        ++count;
    }
    // ③ 하우징 따라가기 (2026-12-05): 옮긴 하우징을 지나가는 배치. 판정은 옮기기 전 자리끼리 —
    //   옮긴 하우징(지금 새 자리)은 배치 모양을 delta 만큼 옮겨 비교, 안 옮긴 하우징은 그대로 비교
    int conflicts = 0;
    {
        // 판정 동안 판 모양 계산을 한 번만 (2026-12-05 속도: 하우징 머리·배치 모양마다 판을 다시 풀었음).
        //   이 블록은 배치 기록만 옮기므로(판 모양 그대로) 캐시가 맞음 — 다시 그리기(redraw)는 블록 밖에서
        CacheScope calcCache(scene);
        // 옮긴 판이 없으면 판 하우징 머리(무거움)는 볼 필요 없음 — 원기둥 하우징만 확인
        const QList<HousingHead> heads = movedPlates.isEmpty() ? QList<HousingHead>() : housingHeads(scene);
        // 원기둥 하우징: 지금 선 상자 · 모두 옮겨졌나 · 지름
        struct CylH {
            QString uuid;
            QRectF box;
            bool moved = false;
            double r = 0.0;
        };
        QList<CylH> cyls;
        const QMap<QString, SymbolInfo> &all = reg->allSymbols();
        for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
            if (it.value().type != QLatin1String("MechRevolve") || !isCylinderHousing(scene, it.key()))
                continue;
            CylH c;
            c.uuid = it.key();
            if (!cylinderLines(scene, it.key(), moved, c.box, c.moved))
                continue;
            c.r = CylinderPart::paramsOf(scene, it.key()).d * 0.5;
            cyls << c;
        }
        bool anyMovedHousing = false;
        for (int h = 0; h < heads.size() && !anyMovedHousing; ++h)
            anyMovedHousing = movedPlates.contains(heads.at(h).uuid);
        for (int c = 0; c < cyls.size() && !anyMovedHousing; ++c)
            anyMovedHousing = cyls.at(c).moved;
        for (int p = 0; p < ids.size() && anyMovedHousing; ++p) {
            const QString id = ids.at(p);
            if (movedIds.contains(id))
                continue;
            const QMap<QString, QVariant> &pp = reg->symbolInfo(id).props;
            if (!pp.value(QStringLiteral("BoolInto")).toString().isEmpty())
                continue;                               // 합친 배치는 ①에서 판과 함께
            const QString mount = pp.value(QStringLiteral("Mount")).toString();
            if (!mount.isEmpty() && reg->hasSymbol(mount))
                continue;                               // 축에 끼워진 베어링·커버는 축을 따라감 (④)
            const QPainterPath shape = placedShape(scene, id);
            double z0 = 0.0, z1 = 0.0;
            if (shape.isEmpty() || !placedZRange(scene, id, z0, z1))
                continue;
            const QPainterPath shifted = shape.translated(delta);
            int movedHit = 0, stayHit = 0;
            for (int h = 0; h < heads.size(); ++h) {
                const HousingHead &hh = heads.at(h);
                if (!(z0 < hh.z1 - 1e-6 && z1 > hh.z0 + 1e-6))
                    continue;
                const bool hm = movedPlates.contains(hh.uuid);
                if (overlapsWithArea(hm ? shifted : shape, hh.shape))
                    ++(hm ? movedHit : stayHit);
            }
            const QString cylInto = pp.value(QStringLiteral("CylInto")).toString();
            for (int c = 0; c < cyls.size(); ++c) {
                const CylH &ch = cyls.at(c);
                if (ch.uuid != cylInto && !(z0 < ch.r && z1 > -ch.r))
                    continue;
                QPainterPath cb;
                cb.addRect(ch.box);
                if (ch.uuid == cylInto || overlapsWithArea(ch.moved ? shifted : shape, cb))
                    ++(ch.moved ? movedHit : stayHit);
            }
            if (movedHit == 0)
                continue;
            if (stayHit > 0) {
                ++conflicts;                            // 옮긴 하우징과 안 옮긴 하우징을 함께 지나감 → 그대로
                continue;
            }
            shiftRecord(reg, undo, id, delta);
            movedIds.insert(id);
            redrawIds << id;
            ++count;
        }
    }
    for (int i = 0; i < redrawIds.size(); ++i)
        if (ctx)
            redraw(ctx, scene, redrawIds.at(i));
    // ④ 옮긴 축 배치에 끼워진 베어링·커버 (선은 안 옮겨졌음) → 기록을 옮기고 선을 다시 그림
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
    if (conflicts > 0 && ctx)
        ctx->showStatusText(QStringLiteral("부품 배치 %1개는 옮긴 하우징과 옮기지 않은 하우징을 함께 지나가 제자리에 두었습니다.")
                                .arg(conflicts));
    return count;
}

// ── 창 선택 안의 숨긴 배치 (2026-12-05) ───────────────────────────────────
namespace {
struct BoxHiddenEntry {
    QSet<QGraphicsItem *> items;    // 그 창 선택에서 고른 보이는 객체 (비교용 — 가리키지 않음)
    QStringList hidden;             // 영역 안 숨긴 배치
};
QHash<const MyGraphicsScene *, QList<BoxHiddenEntry>> g_boxHidden;
} // namespace

QStringList PartPlacement::hiddenInBox(MyGraphicsScene *scene, const QRectF &rect, bool window)
{
    QStringList out;
    if (!scene)
        return out;
    const QRectF sel = rect.normalized();
    const double eps = 1e-6;
    const QStringList ids = placements(scene);
    const QList<QGraphicsItem *> items = scene->items();
    for (int p = 0; p < ids.size(); ++p) {
        if (!isHidden(scene, ids.at(p)))
            continue;
        const QString tag = tagOf(ids.at(p));
        bool any = false, allIn = true, touch = false;
        for (int i = 0; i < items.size(); ++i) {
            if (items.at(i)->data(MECH_VIEW_ID).toString() != tag)
                continue;
            const CadItem *ci = dynamic_cast<const CadItem *>(items.at(i));
            if (!ci)
                continue;
            const QRectF r = items.at(i)->sceneTransform().mapRect(ci->geometryPath().boundingRect());
            any = true;
            if (!(r.left() >= sel.left() - eps && r.right() <= sel.right() + eps && r.top() >= sel.top() - eps &&
                  r.bottom() <= sel.bottom() + eps))
                allIn = false;
            if (r.adjusted(-eps, -eps, eps, eps).intersects(sel))
                touch = true;
        }
        if (any && (window ? allIn : touch))
            out << ids.at(p);
    }
    return out;
}

void PartPlacement::rememberBoxHidden(MyGraphicsScene *scene, const QSet<QGraphicsItem *> &boxItems,
                                      const QStringList &hidden)
{
    if (!scene)
        return;
    QList<BoxHiddenEntry> &list = g_boxHidden[scene];
    // 새로 고르기 시작한 창 선택(이 창으로 고른 것 말고는 선택이 없음)이면 예전 기억은 버림
    //   — 예전 창의 객체가 이번 창에도 들어 있으면 예전 숨긴 배치가 잘못 따라오던 문제 방지
    {
        const QList<QGraphicsItem *> sel = scene->selectedItems();
        bool fresh = true;
        for (int i = 0; i < sel.size() && fresh; ++i)
            fresh = boxItems.contains(sel.at(i));
        if (fresh)
            list.clear();
    }
    if (hidden.isEmpty() || boxItems.isEmpty())
        return;
    BoxHiddenEntry e;
    e.items = boxItems;
    e.hidden = hidden;
    list << e;
    while (list.size() > 32)
        list.removeFirst();
}

QStringList PartPlacement::boxHiddenForSelection(MyGraphicsScene *scene)
{
    QStringList out;
    if (!scene || !g_boxHidden.contains(scene))
        return out;
    const QList<QGraphicsItem *> sel = scene->selectedItems();
    const QSet<QGraphicsItem *> selSet(sel.begin(), sel.end());
    QList<BoxHiddenEntry> &list = g_boxHidden[scene];
    for (int i = list.size() - 1; i >= 0; --i) {
        bool valid = true;
        for (QSet<QGraphicsItem *>::const_iterator it = list.at(i).items.constBegin();
             it != list.at(i).items.constEnd() && valid; ++it)
            valid = selSet.contains(*it);
        if (!valid) {
            list.removeAt(i);                           // 선택이 바뀜 → 이 기억은 끝
            continue;
        }
        for (int k = 0; k < list.at(i).hidden.size(); ++k)
            if (!out.contains(list.at(i).hidden.at(k)))
                out << list.at(i).hidden.at(k);
    }
    return out;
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
// 측면도(축을 정면으로 본 뷰)에서 모서리 R·모따기가 만드는 원 가려내기 (2026-12-04, 사용자 요청:
//   합친 회전체의 측면 투상도에서 R·모따기 선은 빼고 그림 — 바깥 원·구멍 원·턱 원만).
//   단면 꼭짓점의 두 변을 축 방향(반지름 일정)·지름 방향(끝면·턱 면, x 일정)·비스듬(모따기·R 조각)으로 나눠,
//   끝면(지름 방향)과 비스듬한 변이 만나는 꼭짓점의 반지름 = 모따기·R 원(drop),
//   그 밖의 꺾인 꼭짓점(축 방향 면과 만나는 쪽 포함)의 반지름 = 남길 원(keep)
void chamferCircleRadii(const QList<RevolveLoop> &loops, QList<double> &drop, QList<double> &keep)
{
    for (int i = 0; i < loops.size(); ++i) {
        const QPolygonF &g = loops.at(i).pts;
        const int m = g.size();
        if (m < 3)
            continue;
        for (int k = 0; k < m; ++k) {
            const QPointF a = g.at((k + m - 1) % m), p = g.at(k), b = g.at((k + 1) % m);
            // 변 종류: 0 = 축 방향, 1 = 지름 방향, 2 = 비스듬
            int t[2];
            const QPointF d[2] = {p - a, b - p};
            for (int e = 0; e < 2; ++e) {
                const double len = std::hypot(d[e].x(), d[e].y());
                const double eps = 1e-9 + 1e-6 * len;
                t[e] = std::fabs(d[e].y()) <= eps ? 0 : (std::fabs(d[e].x()) <= eps ? 1 : 2);
            }
            if (t[0] == 0 && t[1] == 0)
                continue;                               // 원통 면 가운데 꼭짓점 (원 아님)
            // 끝면과 모따기·R 이 만나는 곳, 그리고 R 호(조각이 거칠면 꺾임이 15° 를 넘어 원으로 그려짐)·모따기 사슬의
            //   가운데 꼭짓점 (점검 2026-12-04: R 호 가운데에서 r = 30.35 원이 바깥 원 옆에 겹쳐 나왔음)
            if ((t[0] == 1 && t[1] == 2) || (t[0] == 2 && t[1] == 1) || (t[0] == 2 && t[1] == 2))
                drop << p.y();
            else
                keep << p.y();
        }
    }
}

// r 가 모따기·R 원인가 (drop 에 있고 keep 에 없음)
bool isChamferCircle(double r, const QList<double> &drop, const QList<double> &keep, double tol)
{
    bool inDrop = false;
    for (int i = 0; i < drop.size() && !inDrop; ++i)
        inDrop = std::fabs(drop.at(i) - r) <= tol;
    if (!inDrop)
        return false;
    for (int i = 0; i < keep.size(); ++i)
        if (std::fabs(keep.at(i) - r) <= tol)
            return false;
    return true;
}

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

// 깊이 z 의 하우징 재료 (0.01 mm 단위로 캐시)
const QPainterPath &cachedSlice(MyGraphicsScene *scene, const QString &plateUuid, QHash<int, QPainterPath> &slices, double z)
{
    const int zKey = qRound(z * 100.0);
    QHash<int, QPainterPath>::iterator it = slices.find(zKey);
    if (it == slices.end())
        it = slices.insert(zKey, housingSliceAt(scene, plateUuid, z));
    return it.value();
}

// 투상도에서 모서리 한 점의 상태 (2026-12-27, 사용자 보고: 부품 합치기를 하면 숨은선 켜기/끄기가 안 됨)
enum EdgeState {
    EdgeNone = 0,                                       // 재료 속에 묻힘 = 모서리 아님 (안 그림)
    EdgeSolid,                                          // 보임 = 실선
    EdgeHidden                                          // 가려짐 = 숨은선 (끄면 안 그림)
};

// 단면 점 (x, r) 이 회전체 재료 속인가
bool inRevolveMaterial(const QList<RevolveLoop> &loops, double x, double r)
{
    bool in = false;
    for (int i = 0; i < loops.size(); ++i) {
        if (!loops.at(i).pts.containsPoint(QPointF(x, r), Qt::OddEvenFill))
            continue;
        if (loops.at(i).hole)
            return false;
        in = true;
    }
    return in;
}

// 단면 자리 (x, r) 의 모서리가 회전체 속 빈 곳(구멍)에 닿아 있는가.
//   속 구멍은 합친 판까지 뚫으므로 그 모서리는 판 재료 자리에 있어도 진짜 모서리다. 바깥 면의 모서리는 판 속이면 묻힌 것
bool isInnerEdge(const QList<RevolveLoop> &loops, double x, double r)
{
    const double dl = 1e-3;
    for (int i = -1; i <= 1; i += 2)
        for (int k = -1; k <= 1; k += 2) {
            const double xx = x + i * dl, rr = r + k * dl;
            if (rr > 0.0 && !inRevolveMaterial(loops, xx, rr) && maxRadiusIn(loops, xx - 0.1 * dl, xx + 0.1 * dl) > rr + dl)
                return true;
        }
    return false;
}

// 합친 회전체 모서리의 점 q(도면 X, Y)·깊이 z 의 상태. selfHidden = 회전체 자신에게 가려짐, inner = 속 구멍 모서리
EdgeState mergedEdgeState(const QPainterPath &slice, const QPointF &q, const QPointF &n, bool selfHidden, bool inner,
                          double reach, double tol)
{
    // 보는 쪽으로 조금 민 점으로 봄: 판 면과 같은 평면에서 이쪽을 보는 끝면은 묻힌 것이 아님
    if (!inner && slice.contains(q + n * (2.0 * tol)))
        return EdgeNone;
    if (selfHidden)
        return EdgeHidden;
    return occludedToward(slice, q, n, reach, tol) ? EdgeHidden : EdgeSolid;
}

// 평면도(축이 뷰 가로 방향)에 그릴 부품 선분 하나
struct AlongSeg {
    QLineF sz;                                          // (축 방향 거리 s, 깊이 Z)
    double x0 = 0.0, x1 = 0.0;                          // 부품 좌표 축 방향 자리 (양 끝)
    double r0 = 0.0, r1 = 0.0;                          // 반지름 (양 끝)
    bool cross = false;                                 // 축과 직각인 선 (끝면·턱의 둥근 모서리)
    bool inner = false;                                 // 속 구멍 모서리
};

// 선분 seg 의 t 자리 상태. merged = 이 판에 합친 회전체 (아니면 예전처럼 판에 가려진 곳은 그리지 않음)
EdgeState alongStateAt(MyGraphicsScene *scene, const QString &plateUuid, QHash<int, QPainterPath> &slices,
                       const PlacedProfile &pp, const AlongSeg &seg, double t, const QPointF &n, bool merged,
                       double reach, double tol)
{
    const QPointF m = seg.sz.pointAt(t);
    bool selfHidden = false;
    double lift = 0.0;                                  // 축선에서 보는 쪽으로 올라온 높이 (둥근 모서리의 앞쪽)
    if (seg.cross) {
        const double r = std::max(seg.r0, seg.r1), dl = 1e-3;
        const double R = std::max(maxRadiusIn(pp.sp.loops, seg.x0 - 0.5 * dl, seg.x0 - 0.2 * dl),
                                  maxRadiusIn(pp.sp.loops, seg.x0 + 0.2 * dl, seg.x0 + 0.5 * dl));
        selfHidden = r < R - tol;
        const double dz = m.y() - pp.oz;
        if (merged && !selfHidden)
            lift = std::sqrt(std::max(0.0, r * r - dz * dz));
    } else {
        const double tc = std::max(1e-3, std::min(1.0 - 1e-3, t));   // 턱 바로 위는 이웃 구간 반지름이 섞이므로 조금 안쪽
        const double x = seg.x0 + (seg.x1 - seg.x0) * tc, r = seg.r0 + (seg.r1 - seg.r0) * tc;
        selfHidden = r < maxRadiusIn(pp.sp.loops, x - 1e-6, x + 1e-6) - tol;
    }
    const QPointF q = QPointF(pp.ox, pp.oy) + pp.axisDir * m.x() + n * lift;
    const QPainterPath &slice = cachedSlice(scene, plateUuid, slices, m.y());
    if (merged)
        return mergedEdgeState(slice, q, n, selfHidden, seg.inner, reach, tol);
    if (occludedToward(slice, q, n, reach, tol))
        return EdgeNone;
    return selfHidden ? EdgeHidden : EdgeSolid;
}

bool longerLine(const QLineF &a, const QLineF &b)
{
    return a.length() > b.length();
}

// 선 ln 에서 같은 직선 위의 선 others 와 겹치는 구간을 뺀 나머지
QList<QLineF> uncoveredParts(const QLineF &ln, const QList<QLineF> &others, double eps)
{
    QList<QLineF> out;
    const double L = ln.length();
    if (L <= eps)
        return out;
    const QPointF d = (ln.p2() - ln.p1()) / L;
    QList<QPair<double, double>> cov;
    for (int i = 0; i < others.size(); ++i) {
        double s[2];
        bool on = true;
        for (int e = 0; e < 2 && on; ++e) {
            const QPointF v = (e == 0 ? others.at(i).p1() : others.at(i).p2()) - ln.p1();
            on = std::fabs(v.x() * d.y() - v.y() * d.x()) <= eps;
            s[e] = v.x() * d.x() + v.y() * d.y();
        }
        if (on)
            cov << qMakePair(std::min(s[0], s[1]), std::max(s[0], s[1]));
    }
    std::sort(cov.begin(), cov.end());
    double at = 0.0;
    for (int i = 0; i < cov.size(); ++i) {
        if (cov.at(i).first > at + eps)
            out << QLineF(ln.p1() + d * at, ln.p1() + d * std::min(L, cov.at(i).first));
        at = std::max(at, cov.at(i).second);
        if (at >= L - eps)
            return out;
    }
    if (at < L - eps)
        out << QLineF(ln.p1() + d * at, ln.p2());
    return out;
}

// 측면도(축을 정면으로 봄)에 그릴 합친 회전체의 원 하나 = 단면 꼭짓점
struct MergedRing {
    double s = 0.0;                                     // 축 방향 거리
    double r = 0.0;
    bool selfHidden = false;
    bool inner = false;
};

// 반지름이 같은 원들의 뷰 각도 phi(라디안) 자리 상태: 하나라도 보이면 실선, 아니면 하나라도 가려졌으면 숨은선
EdgeState ringStateAt(MyGraphicsScene *scene, const QString &plateUuid, QHash<int, QPainterPath> &slices,
                      const PlacedProfile &pp, const QList<MergedRing> &rings, double phi, const QPointF &u,
                      const QPointF &n, double reach, double tol)
{
    EdgeState best = EdgeNone;
    for (int i = 0; i < rings.size() && best != EdgeSolid; ++i) {
        const MergedRing &g = rings.at(i);
        // 뷰 좌표 d → 도면 u 방향 이동 + 깊이 −n (housingViewPt 의 역)
        const QPointF d(g.r * std::cos(phi), g.r * std::sin(phi));
        const double du = d.x() * u.x() + d.y() * u.y(), dz = -(d.x() * n.x() + d.y() * n.y());
        const QPointF q = QPointF(pp.ox, pp.oy) + pp.axisDir * g.s + u * du;
        const EdgeState st = mergedEdgeState(cachedSlice(scene, plateUuid, slices, pp.oz + dz), q, n, g.selfHidden,
                                             g.inner, reach, tol);
        if (st == EdgeSolid || best == EdgeNone)
            best = st;
    }
    return best;
}

// 하우징 뷰 선 하나: 미리보기면 경로에 더하고, 아니면 뷰 태그를 붙여 도면에 그림
void emitViewLine(IAppContext *ctx, MyGraphicsScene *scene, QPainterPath *preview, const QLineF &line, const QPen &pen,
                  const QString &layer, const QString &viewId)
{
    if (preview) {
        preview->moveTo(line.p1());
        preview->lineTo(line.p2());
        return;
    }
    addTagged(ctx, scene, ctx->entityFactory()->createLine(line, pen), layer, viewId);
}

// 판 뷰 좌표: 도면 점 P·깊이 z → c + u·((P − a0)·u) − n·z (PlateView 와 같은 식)
QPointF housingViewPt(const QPointF &c, const QPointF &u, const QPointF &n, const QPointF &a0, const QPointF &P, double z)
{
    return c + u * ((P.x() - a0.x()) * u.x() + (P.y() - a0.y()) * u.y()) - n * z;
}

// 하우징 뷰 원 하나 (위와 같은 규칙)
void emitViewCircle(IAppContext *ctx, MyGraphicsScene *scene, QPainterPath *preview, const QPointF &c, double r,
                    const QPen &pen, const QString &layer, const QString &viewId)
{
    if (preview) {
        preview->addEllipse(c, r, r);
        return;
    }
    addTagged(ctx, scene, ctx->entityFactory()->createCircle(c, r, pen), layer, viewId);
}

// 하우징 뷰 호 하나: 뷰 각도 phi0 에서 반시계로 span (라디안)
void emitViewArc(IAppContext *ctx, MyGraphicsScene *scene, QPainterPath *preview, const QPointF &c, double r,
                 double phi0, double span, const QPen &pen, const QString &layer, const QString &viewId)
{
    if (preview) {
        const int k = std::max(2, int(std::ceil(span / 0.1)));
        for (int i = 0; i <= k; ++i) {
            const double a = phi0 + span * i / k;
            const QPointF p = c + QPointF(r * std::cos(a), r * std::sin(a));
            if (i == 0)
                preview->moveTo(p);
            else
                preview->lineTo(p);
        }
        return;
    }
    addTagged(ctx, scene, ctx->entityFactory()->createArc(c, r, qRadiansToDegrees(phi0), qRadiansToDegrees(span), pen),
              layer, viewId);
}

// 깎인 회전체 모서리의 판 가림·묻힘 (OutlineKeep 이 점마다 부름)
class KeptProbe : public OutlineKeep::Probe
{
public:
    KeptProbe(MyGraphicsScene *scene, const QString &plate, QHash<int, QPainterPath> &slices, const PlacedProfile &pp,
              double xmin, const QPointF &n, double reach, double tol)
        : m_scene(scene), m_plate(plate), m_slices(slices), m_pp(pp), m_xmin(xmin), m_n(n), m_reach(reach), m_tol(tol)
    {
    }
    int adjust(double x, const QPointF &yz, bool inner, int st) const override
    {
        const QPointF q(toDrawingX(x - m_xmin, m_pp.ox, m_pp.sp.L, m_pp.flip), m_pp.oy + yz.x());
        const EdgeState e = mergedEdgeState(cachedSlice(m_scene, m_plate, m_slices, m_pp.oz + yz.y()), q, m_n, st == 1,
                                            inner, m_reach, m_tol);
        return e == EdgeNone ? 0 : (e == EdgeHidden ? 1 : 2);
    }

private:
    MyGraphicsScene *m_scene;
    QString m_plate;
    QHash<int, QPainterPath> &m_slices;
    const PlacedProfile &m_pp;
    double m_xmin;
    QPointF m_n;
    double m_reach, m_tol;
};

// 깎인 합친 회전체의 측면도 원·호·선. 윤곽 자리 선에는 그 기록 표시를 달아 둠 (모두 지우면 윤곽이 풀림)
void emitKept(IAppContext *ctx, MyGraphicsScene *scene, QPainterPath *preview, const ProjDrawing &d, const QPen &pen,
              const QString &layer, const QPen &hidPen, const QString &hidLayer, const QString &viewId)
{
    for (int h = 0; h < 2; ++h) {
        const QPen &p = h ? hidPen : pen;
        const QString &l = h ? hidLayer : layer;
        const QList<ProjCircle> &cs = h ? d.hiddenCircles : d.visibleCircles;
        const QList<ProjEllipse> &es = h ? d.hiddenEllipses : d.visibleEllipses;
        const QList<ProjTaggedLine> &ts = h ? d.hiddenTagged : d.visibleTagged;
        for (int i = 0; i < cs.size(); ++i)
            emitViewCircle(ctx, scene, preview, cs.at(i).c, cs.at(i).r, p, l, viewId);
        for (int i = 0; i < es.size(); ++i) {
            const ProjEllipse &e = es.at(i);
            const double r = std::hypot(e.major.x(), e.major.y());
            if (preview) {
                if (e.full)
                    emitViewCircle(ctx, scene, preview, e.c, r, p, l, viewId);
                else
                    emitViewArc(ctx, scene, preview, e.c, r, std::atan2(e.major.y(), e.major.x()), e.t1, p, l, viewId);
                continue;
            }
            QGraphicsItem *it = e.full ? ctx->entityFactory()->createCircle(e.c, r, p)
                                       : ctx->entityFactory()->createArc(e.c, r, qRadiansToDegrees(std::atan2(e.major.y(), e.major.x())),
                                                                         qRadiansToDegrees(e.t1), p);
            if (it && !e.extrudeId.isEmpty())
                it->setData(MECH_EXTRUDE_ID, e.extrudeId);
            addTagged(ctx, scene, it, l, viewId);
        }
        for (int i = 0; i < ts.size(); ++i) {
            if (preview) {
                emitViewLine(ctx, scene, preview, ts.at(i).line, p, l, viewId);
                continue;
            }
            QGraphicsItem *it = ctx->entityFactory()->createLine(ts.at(i).line, p);
            if (it)
                it->setData(MECH_EXTRUDE_ID, ts.at(i).extrudeId);
            addTagged(ctx, scene, it, l, viewId);
        }
    }
}
} // namespace

void PartPlacement::drawInHousingView(IAppContext *ctx, MyGraphicsScene *scene, const QString &plateUuid,
                                      const QString &viewId, int kind, double param, const QString &partLayer,
                                      QPainterPath *preview, bool noChamfer, bool showHidden,
                                      const ProjDrawing *plateLines)
{
    if (!scene)
        return;
    // 미리보기(preview)면 도형을 만들지 않고 경로에만 모은다 (ctx·viewId 없어도 됨)
    if (!preview && (!ctx || !ctx->entityFactory() || viewId.isEmpty()))
        return;
    // 판 모양(resolve)·하우징 단면 계산을 이 그리기 동안 한 번만 (2026-12-04, 사용자 보고: 평면도가 멈춘 듯 느림 —
    //   평면도는 선분마다 하우징 단면을 깊이별로 다시 구하는데, 미리보기에서는 캐시가 꺼져 있어 매번 판을 다시 찾았음)
    CacheScope calcCache(scene);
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
    QList<PlacedProfile> pps = placedProfiles(scene);
    pps << verticalMergedProfiles(scene);              // 판에 합친 세로 축 회전체 (2026-12-06)
    DrawKit baseKit;
    bool kitReady = preview != nullptr;                 // 미리보기는 레이어·펜이 필요 없음 (레이어를 만들지 않게)
    // 숨은선 레이어·펜 (숨은선 켜기일 때만)
    QString hidLayer;
    QPen hidPen;
    if (!preview && showHidden) {
        hidLayer = ProjectionView::hiddenLayerName(ctx);
        hidPen = AbstractTool::layerPenFor(ctx, hidLayer);
    }
    QHash<int, QPainterPath> slices;                    // 깊이 z 마다 하우징 재료 (가림 판정, 부품들이 같이 씀)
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
        // 축: 시작 점 axO + 방향 axD · s (s = 축 방향 거리, 수평이면 도면 X − ox)
        const QPointF axO(pp.ox, pp.oy), axD = pp.axisDir;
        const bool vertAxis = std::fabs(axD.y()) > 0.5;
        const int hi = vertAxis ? -1 : hostIndexAt(heads, pp.oy, pp.ox, pp.ox + pp.sp.L);
        if (!mine && (hi < 0 || heads.at(hi).uuid != plateUuid))
            continue;                                   // 이 하우징을 지나가는 배치만
        if (isHidden(scene, pp.uuid))
            continue;                                   // 숨긴 배치 제외
        if (!kitReady) {
            baseKit = drawKit(ctx, scene);
            kitReady = true;
        }
        DrawKit k = baseKit;
        if (!preview && mine && op == ExtrudeFeature::BoolUnion && !keepLines && !partLayer.isEmpty()) {
            k.body = partLayer;                         // 합친(흡수) 회전체 = 하우징 외형선 레이어
            k.bodyPen = AbstractTool::layerPenFor(ctx, partLayer);
        }
        const double tol = std::max(1e-3, 1e-4 * pp.sp.L);
        const double rMax = maxRadiusIn(pp.sp.loops, 0.0, pp.sp.L);
        // 축이 뷰 가로 방향 → 띠 모양 (수평 축은 평면도, 세로 축은 측면도)
        const bool along = std::fabs(u.x() * axD.x() + u.y() * axD.y()) > 0.99;
        // 윤곽 남기기로 깎인 합친 회전체 (2026-12-27): 깎인 모양의 선을 OutlineKeep 이 만들고 판 가림·묻힘만 여기서 봄
        ProjDrawing keptLines;
        bool keptDrawn = false;
        if (mine && op == ExtrudeFeature::BoolUnion) {
            KeptRevolve kr;
            if (keptRevolve(scene, pp, kr)) {
                const KeptProbe probe(scene, plateUuid, slices, pp, kr.xmin, n, reach, tol);
                const int look = along ? ProjectionView::Top
                                       : ((n.x() > 0.0) != pp.flip ? ProjectionView::Right : ProjectionView::Left);
                // 로컬 x = 0 의 축 점 (측면도는 축 방향 자리가 뷰에 안 나타남)
                const QPointF ax0(toDrawingX(-kr.xmin, pp.ox, pp.sp.L, pp.flip), pp.oy);
                keptDrawn = OutlineKeep::mergedView(scene, kr.source, look, housingViewPt(c, u, n, a0, ax0, pp.oz), pp.flip,
                                                    probe, showHidden, keptLines);
            }
        }
        if (along) {
            const bool mergedAlong = mine && op == ExtrudeFeature::BoolUnion;
            QList<AlongSeg> segs;                       // 부품 좌표 (도면 X, 깊이 Z) 의 선분
            double endR[2] = {0.0, 0.0};                // 양 끝 면의 가장 큰 반지름
            // ① 바깥 윤곽: 단면 고리를 깊이 위·아래로 (구멍 고리 제외)
            for (int i = 0; i < pp.sp.loops.size(); ++i) {
                if (pp.sp.loops.at(i).hole)
                    continue;
                const QPolygonF &g = pp.sp.loops.at(i).pts;
                for (int kk = 0; kk < g.size(); ++kk) {
                    const QPointF a = g.at(kk), b = g.at((kk + 1) % g.size());
                    if (a.y() < tol && b.y() < tol)
                        continue;                       // 축 위 변 (윤곽 아님)
                    AlongSeg as;
                    as.x0 = a.x();
                    as.x1 = b.x();
                    as.r0 = a.y();
                    as.r1 = b.y();
                    as.cross = std::fabs(a.x() - b.x()) <= 1e-9;
                    as.inner = isInnerEdge(pp.sp.loops, 0.5 * (a.x() + b.x()), 0.5 * (a.y() + b.y()));
                    for (int sg = -1; sg <= 1; sg += 2) {
                        as.sz = QLineF(toDrawingX(a.x(), 0.0, pp.sp.L, pp.flip), pp.oz + sg * a.y(),
                                       toDrawingX(b.x(), 0.0, pp.sp.L, pp.flip), pp.oz + sg * b.y());
                        segs << as;
                    }
                    if (as.cross && (a.x() < tol || a.x() > pp.sp.L - tol)) {
                        double &er = endR[a.x() < tol ? 0 : 1];
                        er = std::max(er, std::max(a.y(), b.y()));
                    }
                }
            }
            // 양 끝 면의 둥근 모서리: 속이 빈 부품은 ①의 끝면 변이 구멍만큼 끊겨 있으므로 가로선 전체를 하나 더
            for (int e = 0; e < 2; ++e)
                if (endR[e] > tol) {
                    AlongSeg as;
                    as.x0 = as.x1 = e == 0 ? 0.0 : pp.sp.L;
                    as.r0 = as.r1 = endR[e];
                    as.cross = true;
                    const double xd = toDrawingX(as.x0, 0.0, pp.sp.L, pp.flip);
                    as.sz = QLineF(xd, pp.oz - endR[e], xd, pp.oz + endR[e]);
                    segs << as;
                }
            // ② 꼭짓점마다 가로선 (턱·모따기 시작 = 정면에서 보이는 둘레 모서리), 양 끝 면은 ①에 이미 있음
            //   R 호 가운데 꼭짓점(호를 잘게 나눈 점 — 매끈한 곡면이라 모서리 아님)은 뺀다. 합친 회전체는
            //   끝면·턱 면과 모따기·R 이 만나는 꼭짓점도 뺀다 (측면도와 같은 규칙, 2026-12-04)
            //   (예전엔 R 호 조각 꼭짓점마다 선이 생겨 선분 수가 크게 늘고, 선분마다 가림 판정을 해서 평면도가 매우 느렸음)
            for (int i = 0; i < pp.sp.loops.size(); ++i) {
                if (pp.sp.loops.at(i).hole)
                    continue;
                const QPolygonF &g = pp.sp.loops.at(i).pts;
                const int gm = g.size();
                for (int kk = 0; kk < g.size(); ++kk) {
                    const double xl = g.at(kk).x(), r = g.at(kk).y();
                    if (r < tol || xl < tol || xl > pp.sp.L - tol)
                        continue;
                    // 두 변 종류: 0 = 축 방향, 1 = 지름 방향(면), 2 = 비스듬(모따기·R 조각)
                    int et[2];
                    const QPointF dv[2] = {g.at(kk) - g.at((kk + gm - 1) % gm), g.at((kk + 1) % gm) - g.at(kk)};
                    for (int e = 0; e < 2; ++e) {
                        const double len = std::hypot(dv[e].x(), dv[e].y());
                        const double eps = 1e-9 + 1e-6 * len;
                        et[e] = std::fabs(dv[e].y()) <= eps ? 0 : (std::fabs(dv[e].x()) <= eps ? 1 : 2);
                    }
                    if (et[0] == 0 && et[1] == 0)
                        continue;                       // 원통 면 가운데 (모서리 아님)
                    if (et[0] == 2 && et[1] == 2) {
                        // 비스듬한 두 변: 꺾임이 작으면 R 호 가운데(매끈) → 선 없음. 합친 회전체는 꺾여도 뺌
                        const double c0 = (dv[0].x() * dv[1].x() + dv[0].y() * dv[1].y()) /
                                          std::max(1e-18, std::hypot(dv[0].x(), dv[0].y()) * std::hypot(dv[1].x(), dv[1].y()));
                        if (mergedAlong || c0 > std::cos(qDegreesToRadians(30.0)))
                            continue;
                    }
                    if (mergedAlong && ((et[0] == 1 && et[1] == 2) || (et[0] == 2 && et[1] == 1)))
                        continue;                       // 면과 모따기·R 이 만나는 곳
                    const double xd = toDrawingX(xl, 0.0, pp.sp.L, pp.flip);   // 축 시작 점에서 축 방향 거리
                    AlongSeg as;
                    as.x0 = as.x1 = xl;
                    as.r0 = as.r1 = r;
                    as.cross = true;
                    as.inner = isInnerEdge(pp.sp.loops, xl, r);
                    as.sz = QLineF(xd, pp.oz - r, xd, pp.oz + r);
                    segs << as;
                }
            }
            // 선분마다 잘게 나눠 상태(보임·가려짐·묻힘)가 같은 구간으로. 경계는 이분 탐색으로 정확히
            QList<QLineF> solid = keptLines.visible, hid = keptLines.hidden;   // 뷰 좌표
            for (int sIdx = 0; !keptDrawn && sIdx < segs.size(); ++sIdx) {
                const AlongSeg &seg = segs.at(sIdx);
                const QLineF &sgm = seg.sz;
                // 표본 수: 짧은 선분(R 호 조각 등)은 적게 (긴 선분 24 개) — 가림 판정이 선분 수 × 표본 수만큼 돌아서
                const int nSamp = std::max(2, std::min(24, int(std::ceil(sgm.length() / std::max(0.5, 50.0 * tol)))));
                QVector<int> st(nSamp + 1);
                for (int t = 0; t <= nSamp; ++t)
                    st[t] = alongStateAt(scene, plateUuid, slices, pp, seg, double(t) / nSamp, n, mergedAlong, reach, tol);
                double ta = 0.0;                        // 지금 구간의 시작
                for (int t = 0; t <= nSamp; ++t) {
                    double tb = 1.0;
                    if (t < nSamp) {
                        if (st.at(t + 1) == st.at(t))
                            continue;
                        double a = double(t) / nSamp, b = double(t + 1) / nSamp;
                        for (int it = 0; it < 14; ++it) {
                            const double mid = 0.5 * (a + b);
                            if (alongStateAt(scene, plateUuid, slices, pp, seg, mid, n, mergedAlong, reach, tol) == st.at(t))
                                a = mid;
                            else
                                b = mid;
                        }
                        tb = a;
                    }
                    const QPointF pa = sgm.pointAt(ta), pb = sgm.pointAt(tb);
                    const QLineF ln(housingViewPt(c, u, n, a0, axO + axD * pa.x(), pa.y()),
                                    housingViewPt(c, u, n, a0, axO + axD * pb.x(), pb.y()));
                    if (ln.length() > tol && st.at(t) != EdgeNone)
                        (st.at(t) == EdgeSolid ? solid : hid) << ln;
                    ta = tb;
                }
            }
            // 같은 자리 선은 한 번만 (긴 것부터). 숨은선은 이 부품의 실선·판이 그린 선과 겹치는 곳도 뺌 (실선이 우선)
            const double eps = std::max(5e-3, tol);
            std::sort(solid.begin(), solid.end(), longerLine);
            std::sort(hid.begin(), hid.end(), longerLine);
            QList<QLineF> drawn;
            for (int i = 0; i < solid.size(); ++i) {
                const QList<QLineF> rest = uncoveredParts(solid.at(i), drawn, eps);
                for (int k2 = 0; k2 < rest.size(); ++k2)
                    emitViewLine(ctx, scene, preview, rest.at(k2), k.bodyPen, k.body, viewId);
                drawn << rest;
            }
            if (plateLines)
                drawn << plateLines->visible << plateLines->hidden;
            for (int i = 0; showHidden && i < hid.size(); ++i) {
                const QList<QLineF> rest = uncoveredParts(hid.at(i), drawn, eps);
                for (int k2 = 0; k2 < rest.size(); ++k2)
                    emitViewLine(ctx, scene, preview, rest.at(k2), hidPen, hidLayer, viewId);
                drawn << rest;
            }
            // 축 중심선 (전체, 양 끝 조금 내밈)
            const double ext = std::max(2.0, pp.sp.L * 0.05);
            const QPointF ca = housingViewPt(c, u, n, a0, axO - axD * ext, pp.oz);
            const QPointF cb = housingViewPt(c, u, n, a0, axO + axD * (pp.sp.L + ext), pp.oz);
            emitViewLine(ctx, scene, preview, QLineF(ca, cb), k.centerPen, k.center, viewId);
        } else {
            // 측면도: 축을 정면으로 봄 → 원. 보는 쪽 끝면이 하우징 밖으로 나와 있으면 보이는 원 (아니면 하우징 구멍 원이 대신함)
            //   (세로 축 합친 회전체는 평면도에서 이쪽 — 위에서 축을 정면으로 봄, 2026-12-06)
            const bool towardPlus = n.x() * axD.x() + n.y() * axD.y() > 0.0;
            const QPointF pNear = axO + axD * (towardPlus ? pp.sp.L : 0.0);
            const QPointF cc = housingViewPt(c, u, n, a0, pNear, pp.oz);
            if (mine && op == ExtrudeFeature::BoolUnion) {
                // 이 판에 합친 회전체 (2026-12-04 사용자 보고: 속 구멍·턱 원까지 모두, 모따기·R 원은 빼고).
                //   2026-12-27: 원마다 보임·가려짐·묻힘을 따로 판정 — 가려진 원은 숨은선 켜기일 때만 숨은선으로,
                //   판 밖으로 나온 부분만 보이는 원은 호로 나눠 그림 (예전에는 보는 쪽 끝이 판 속이면 원을 모두 뺐음).
                //   보는 쪽 = 부품 좌표 +x 쪽이면 Right, 아니면 Left (뒤집은 배치는 반대)
                const int localKind = (towardPlus != pp.flip) ? ProjectionView::Right : ProjectionView::Left;
                const QList<ProjectionView::SideRing> sr = ProjectionView::sideRings(pp.sp.loops, localKind);
                QList<double> dropR, keepR;
                chamferCircleRadii(pp.sp.loops, dropR, keepR);
                QList<QList<MergedRing>> groups;        // 반지름이 같은 원끼리
                for (int i = 0; i < sr.size(); ++i) {
                    if (sr.at(i).r <= tol || isChamferCircle(sr.at(i).r, dropR, keepR, tol))
                        continue;
                    MergedRing g;
                    g.s = toDrawingX(sr.at(i).x, 0.0, pp.sp.L, pp.flip);
                    g.r = sr.at(i).r;
                    g.selfHidden = !sr.at(i).visible;
                    g.inner = isInnerEdge(pp.sp.loops, sr.at(i).x, sr.at(i).r);
                    int at = -1;
                    for (int k2 = 0; k2 < groups.size() && at < 0; ++k2)
                        if (std::fabs(groups.at(k2).first().r - g.r) <= tol)
                            at = k2;
                    if (at < 0) {
                        groups << QList<MergedRing>();
                        at = groups.size() - 1;
                    }
                    groups[at] << g;
                }
                bool any = keptDrawn;
                if (keptDrawn) {
                    groups.clear();
                    emitKept(ctx, scene, preview, keptLines, k.bodyPen, k.body, hidPen, hidLayer, viewId);
                }
                const int nSamp = 72;
                const double step = 2.0 * M_PI / nSamp, off = 0.37 * step;   // off = 표본이 모서리 위에 딱 놓이지 않게
                for (int gi = 0; gi < groups.size(); ++gi) {
                    const QList<MergedRing> &gr = groups.at(gi);
                    const double r = gr.first().r;
                    QVector<int> st(nSamp);
                    int first = -1;                     // 상태가 바뀌는 첫 자리 (t → t+1)
                    for (int t = 0; t < nSamp; ++t)
                        st[t] = ringStateAt(scene, plateUuid, slices, pp, gr, off + t * step, u, n, reach, tol);
                    for (int t = 0; t < nSamp && first < 0; ++t)
                        if (st.at(t) != st.at((t + 1) % nSamp))
                            first = t;
                    if (first < 0) {                    // 원 전체가 같은 상태
                        if (st.at(0) == EdgeNone || (st.at(0) == EdgeHidden && !showHidden))
                            continue;
                        const bool h = st.at(0) == EdgeHidden;
                        emitViewCircle(ctx, scene, preview, cc, r, h ? hidPen : k.bodyPen, h ? hidLayer : k.body, viewId);
                        any = true;
                        continue;
                    }
                    // 상태가 바뀌는 각도마다 끊어 호로
                    QList<double> cuts;
                    QList<int> states;                  // cuts[i] 에서 시작하는 구간의 상태
                    for (int j = 0; j < nSamp; ++j) {
                        const int t = first + j;
                        const int s0 = st.at(t % nSamp), s1 = st.at((t + 1) % nSamp);
                        if (s0 == s1)
                            continue;
                        double a = off + t * step, b = a + step;
                        for (int it = 0; it < 14; ++it) {
                            const double mid = 0.5 * (a + b);
                            if (ringStateAt(scene, plateUuid, slices, pp, gr, mid, u, n, reach, tol) == s0)
                                a = mid;
                            else
                                b = mid;
                        }
                        cuts << 0.5 * (a + b);
                        states << s1;
                    }
                    for (int q = 0; q < cuts.size(); ++q) {
                        const double span = (q + 1 < cuts.size() ? cuts.at(q + 1) : cuts.first() + 2.0 * M_PI) - cuts.at(q);
                        if (states.at(q) == EdgeNone || (states.at(q) == EdgeHidden && !showHidden) || span * r <= tol)
                            continue;
                        const bool h = states.at(q) == EdgeHidden;
                        emitViewArc(ctx, scene, preview, cc, r, cuts.at(q), span, h ? hidPen : k.bodyPen,
                                    h ? hidLayer : k.body, viewId);
                        any = true;
                    }
                }
                if (any) {
                    const double e = rMax * 1.25;
                    emitViewLine(ctx, scene, preview, QLineF(cc - u * e, cc + u * e), k.centerPen, k.center, viewId);
                    emitViewLine(ctx, scene, preview, QLineF(cc - n * e, cc + n * e), k.centerPen, k.center, viewId);
                }
                continue;
            }
            const QPainterPath slice = housingSliceAt(scene, plateUuid, pp.oz);
            if (occludedToward(slice, pNear, n, reach, tol))
                continue;
            // 원: 가장 큰 반지름 + 보는 쪽 끝면 반지름(모따기·단이 있으면)
            QList<double> radii;
            radii << rMax;
            const double xl = (towardPlus != pp.flip) ? pp.sp.L : 0.0;   // 부품 좌표의 보는 쪽 끝
            const double band = 10.0 * tol;                                   // 끝면 바로 안쪽 구간의 반지름
            const double rEnd = maxRadiusIn(pp.sp.loops, std::max(0.0, xl - band), std::min(pp.sp.L, xl + band));
            // 모따기선 끄기 (2026-12-27): 보는 쪽 끝이 모따기면 끝면 원 대신 모따기 너머 원통 원 (가장 큰 원과 같으면 하나만)
            double rEndDraw = rEnd;
            for (int l = 0; noChamfer && l < pp.sp.loops.size(); ++l) {
                const QPolygonF &g = pp.sp.loops.at(l).pts;
                double rk = 0.0;
                for (int v = 0; v < g.size(); ++v)
                    if (std::fabs(g.at(v).x() - xl) <= tol && std::fabs(g.at(v).y() - rEnd) <= 2.0 * band &&
                        ProjectionView::isChamferFaceVertex(g, v, rMax, &rk) && rk > g.at(v).y())
                        rEndDraw = rk;
            }
            // 끝면 반지름 원 (가장 큰 원과 다를 때만)
            if (rEndDraw > tol && rEndDraw < rMax - tol)
                radii << rEndDraw;
            for (int i = 0; i < radii.size(); ++i)
                emitViewCircle(ctx, scene, preview, cc, radii.at(i), k.bodyPen, k.body, viewId);
            const double e = rMax * 1.25;
            emitViewLine(ctx, scene, preview, QLineF(cc - u * e, cc + u * e), k.centerPen, k.center, viewId);
            emitViewLine(ctx, scene, preview, QLineF(cc - n * e, cc + n * e), k.centerPen, k.center, viewId);
        }
    }
}
