#include "retainingringtool.h"
#include "entityfactory.h"
#include "geardrawsink.h"
#include "iappcontext.h"
#include "layermanager.h"
#include "mygraphicsscene.h"
#include "retainingringshape.h"
#include "snapmanager.h"
#include "tooldefaults.h"

#include <QGraphicsItem>
#include <QMdiArea>
#include <algorithm>
#include <cmath>

namespace {

const int kRingDimDataKey = 20261231;       // 배치한 치수에 붙이는 표시 → 치수 레이어로 보낸다
const double kGap = 8.0, kStep = 8.0;       // 첫 치수선까지 거리, 단 간격 (축척 1 기준)

} // namespace

RetainingRingTool::RetainingRingTool(QObject *parent) : AbstractBoltPlacementTool(parent)
{
    m_views << SectionView;
}

void RetainingRingTool::activate(MyGraphicsScene *scene)
{
    AbstractTool::activate(scene);

    // 마지막 값 복원 (도면/템플릿 스코프 우선)
    ToolDefaults d("RetainingRingTool", scene);
    RetainingRingOptions o;
    o.shaft     = d.getBool("Shaft", o.shaft);
    o.d         = d.getDouble("Size", o.d);
    o.direction = d.getInt("Direction", o.direction);
    o.origin    = d.getInt("Origin", o.origin);
    o.section   = d.getBool("Section", o.section);
    o.side      = d.getBool("Side", o.side);
    o.part      = d.getBool("Part", o.part);
    o.dims      = d.getBool("Dims", o.dims);
    o.layers.outline = d.getString("OutlineLayer", QString());
    o.layers.hatch   = d.getString("HatchLayer", QString());
    o.layers.dim     = d.getString("DimLayer", QString());

    IAppContext *ctx = getContext();
    RetainingRingDialog dlg(ctx ? ctx->layerManager() : nullptr,
                            (ctx && ctx->mdiArea()) ? ctx->mdiArea()->window() : nullptr);
    dlg.setOptions(o);
    if (dlg.exec() != QDialog::Accepted) {
        cancelActivation();
        return;
    }
    o = dlg.options();
    d.put("Shaft", o.shaft);
    d.put("Size", o.d);
    d.put("Direction", o.direction);
    d.put("Origin", o.origin);
    d.put("Section", o.section);
    d.put("Side", o.side);
    d.put("Part", o.part);
    d.put("Dims", o.dims);
    d.put("OutlineLayer", o.layers.outline);
    d.put("HatchLayer", o.layers.hatch);
    d.put("DimLayer", o.layers.dim);

    if (!prepare(scene, o))
        cancelActivation();
}

bool RetainingRingTool::prepare(MyGraphicsScene *scene, const RetainingRingOptions &o)
{
    m_scene = scene;
    m_opt = o;
    m_ring = retainingRing(o.shaft, o.d);
    QList<View> views;
    if (o.section)
        views << SectionView;
    if (o.side)
        views << SideView;
    if (o.part)
        views << PartView;
    if (!m_ring.isValid() || views.isEmpty() || !retring::buildRing(m_ring, true).ok)
        return false;
    m_views = views;
    m_viewIndex = 0;

    const double scale = (scene && scene->drawingScale() > 1e-9) ? scene->drawingScale() : 1.0;
    m_dimGap  = kGap * scale;
    m_dimStep = kStep * scale;

    // 설정창에서 고른 레이어 (고르지 않았으면 현재 레이어·해치 레이어·치수 스타일 레이어)
    IAppContext *ctx = getContext();
    const DraftLayers layers = o.layers.resolved(ctx ? ctx->layerManager() : nullptr, scene, currentLayerName());
    m_dimLayer   = layers.dim;
    m_hatchLayer = layers.hatch;
    m_length            = m_ring.d;
    m_twoPointMode      = false;
    m_outlineLayerName  = layers.outline;
    m_threadLayerName   = layers.outline;   // 가는 선도 외형선과 같은 레이어 (굵기만 절반)
    m_centerlineEnabled = true;
    m_sideViewEnabled   = o.side;
    finishActivation(tr("멈춤링 배치 (%1 %2, KS B 1336)").arg(o.shaft ? tr("축용") : tr("구멍용")).arg(m_ring.d));
    return true;
}

// ───────────────────────── 입력 ─────────────────────────

bool RetainingRingTool::needsAngle() const
{
    return currentView() == SectionView && m_opt.direction == RetainingRingOptions::Pick;
}

double RetainingRingTool::fixedAngle() const
{
    if (currentView() != SectionView)
        return 0.0;
    switch (m_opt.direction) {
    case RetainingRingOptions::Left: return 180.0;
    case RetainingRingOptions::Up:   return 90.0;
    case RetainingRingOptions::Down: return 270.0;
    default:                         return 0.0;
    }
}

void RetainingRingTool::mousePress(QPointF pos, Qt::MouseButton button)
{
    const bool oneClick = (button == Qt::LeftButton && m_state == WaitPosition && !m_cancelled && !needsAngle());
    AbstractBoltPlacementTool::mousePress(pos, button);        // 스냅한 점을 기준점으로 잡는다
    if (oneClick && m_state == WaitAngle)
        placeItemAndReset(fixedAngle());                       // 방향이 정해져 있으므로 바로 배치
}

void RetainingRingTool::mouseMove(QPointF pos)
{
    AbstractBoltPlacementTool::mouseMove(pos);
    if (!m_scene || m_cancelled || m_state != WaitPosition || needsAngle())
        return;
    // 클릭 한 번으로 놓는 그림은 커서에 붙여 보여 준다
    IAppContext *ctx = getContext();
    const QPointF at = (ctx && ctx->snapManager()) ? ctx->snapManager()->snapPoint(pos, m_scene, QPointF()).snappedPos
                                                   : pos;
    updateGhostPreview(buildPlacementPreviewPath(m_length, at, fixedAngle()), m_outlineLayerName);
}

QString RetainingRingTool::positionPromptText() const
{
    switch (currentView()) {
    case SideView: return tr(" 측면도 중심 위치 지정: ");
    case PartView: return tr(" 부품도 중심 위치 지정: ");
    default:       break;
    }
    return m_opt.origin == RetainingRingOptions::Axis ? tr(" 부품 끝면과 축선의 교점 지정: ")
                                                      : tr(" 부품 끝면의 위쪽 모서리 (축·구멍 표면) 지정: ");
}

QString RetainingRingTool::toolMacroLabel() const
{
    return tr("멈춤링 배치");
}

// ───────────────────────── 도형 ─────────────────────────

void RetainingRingTool::splitAngle(double angleDeg, double &rotDeg, int &dir)
{
    double a = std::fmod(std::fmod(angleDeg, 360.0) + 360.0, 360.0);
    dir = 1;
    if (a > 90.0 + 1e-6 && a < 270.0 + 1e-6) {
        a -= 180.0;
        dir = -1;
    }
    rotDeg = a;
}

QPointF RetainingRingTool::axisPoint() const
{
    return QPointF(0.0, m_opt.origin == RetainingRingOptions::Axis ? 0.0 : -m_ring.d / 2.0);
}

double RetainingRingTool::hatchScale() const
{
    // 링 두께 안에 해칭선 두세 줄 (ANSI31 기본 간격 3.175)
    return std::clamp(std::round(m_ring.t / 2.0 / 3.175 * 100.0) / 100.0, 0.05, 5.0);
}

QList<QGraphicsItem *> RetainingRingTool::buildPlacementGeometry(double, const QPointF &origin, double angleDeg) const
{
    double rot = 0.0;
    int dir = 1;
    splitAngle(angleDeg, rot, dir);
    GearItemSink sink(origin, rot);
    sink.setHatchTag(1);
    sink.setHatchScale(hatchScale());
    QList<MyDimension> dims;
    switch (currentView()) {
    case SectionView:
        retring::draftSection(sink, m_ring, dir, axisPoint());
        dims = retring::sectionDims(m_ring, dir, axisPoint(), origin, rot, m_dimGap, m_dimStep);
        break;
    case SideView:
        retring::draftSide(sink, m_ring);
        break;
    case PartView:
        retring::draftPart(sink, m_ring, m_dimGap);
        dims = retring::partDims(m_ring, origin, m_dimGap);
        break;
    }
    QList<QGraphicsItem *> items = sink.takeItems();

    IAppContext *ctx = getContext();
    EntityFactory *ef = ctx ? ctx->entityFactory() : nullptr;
    if (m_opt.dims && ef) {
        const QPen dimPen = getLayerPen(m_dimLayer);
        for (int i = 0; i < dims.size(); ++i) {
            QGraphicsItem *it = ef->createDimension(dims.at(i), dimPen);
            if (!it)
                continue;
            it->setData(kRingDimDataKey, true);
            items.append(it);
        }
    }
    return items;
}

QPainterPath RetainingRingTool::buildPlacementPreviewPath(double, const QPointF &origin, double angleDeg) const
{
    double rot = 0.0;
    int dir = 1;
    splitAngle(angleDeg, rot, dir);
    GearPathSink sink(origin, rot);
    switch (currentView()) {
    case SectionView: retring::draftSection(sink, m_ring, dir, axisPoint()); break;
    case SideView:    retring::draftSide(sink, m_ring); break;
    case PartView:    retring::draftPart(sink, m_ring, m_dimGap); break;
    }
    return sink.path();
}

bool RetainingRingTool::customLayerFor(QGraphicsItem *item, QString &layerName) const
{
    if (!item)
        return false;
    if (item->data(kRingDimDataKey).toBool())
        layerName = m_dimLayer;
    else if (item->data(kGearHatchDataKey).toInt() > 0)
        layerName = m_hatchLayer;
    else
        return false;
    return !layerName.isEmpty();
}

// 하나를 놓을 때마다 다음 그림으로 넘어간다 (마지막 다음은 처음으로)
void RetainingRingTool::afterPlacement(const QList<QGraphicsItem *> &, const QPointF &, double)
{
    m_viewIndex = (m_viewIndex + 1) % m_views.size();
}
