#include "steelsectiontool.h"
#include "boltgeometry.h"
#include "entityfactory.h"
#include "geardrawsink.h"
#include "iappcontext.h"
#include "layermanager.h"
#include "mygraphicsscene.h"
#include "projectionview.h"
#include "snapmanager.h"
#include "textitem.h"
#include "tooldefaults.h"

#include <QGraphicsItem>
#include <QMdiArea>
#include <algorithm>
#include <cmath>

using steel::Options;

namespace {

const int kSteelDimDataKey = 20261232;      // 배치한 치수·규격 이름에 붙이는 표시 → 치수 레이어로 보낸다

} // namespace

SteelSectionTool::SteelSectionTool(QObject *parent) : AbstractBoltPlacementTool(parent) {}

void SteelSectionTool::activate(MyGraphicsScene *scene)
{
    AbstractTool::activate(scene);

    // 마지막 값 복원 (도면/템플릿 스코프 우선)
    ToolDefaults d("SteelSectionTool", scene);
    SteelSectionChoice c;
    c.kind         = steel::Kind(std::clamp(d.getInt("Kind", int(c.kind)), 0, int(steel::Kind::UnequalAngle)));
    c.sizeKey      = d.getString("Size", c.sizeKey);
    c.draw.length  = d.getDouble("Length", c.draw.length);
    c.draw.pick    = d.getInt("Pick", c.draw.pick);
    c.draw.quarter = d.getInt("Quarter", c.draw.quarter);
    c.draw.fill    = d.getInt("Fill", c.draw.fill);
    c.draw.mirror  = d.getBool("Mirror", c.draw.mirror);
    c.draw.section = d.getBool("Section", c.draw.section);
    c.draw.front   = d.getBool("Front", c.draw.front);
    c.draw.plan    = d.getBool("Plan", c.draw.plan);
    c.draw.hidden  = d.getBool("Hidden", c.draw.hidden);
    c.draw.shorten = d.getBool("Shorten", c.draw.shorten);
    c.draw.dims    = d.getBool("Dims", c.draw.dims);
    c.draw.name    = d.getBool("Name", c.draw.name);
    c.layers.outline = d.getString("OutlineLayer", QString());
    c.layers.hidden  = d.getString("HiddenLayer", QString());
    c.layers.hatch   = d.getString("HatchLayer", QString());
    c.layers.dim     = d.getString("DimLayer", QString());

    IAppContext *ctx = getContext();
    SteelSectionDialog dlg(ctx ? ctx->layerManager() : nullptr,
                           (ctx && ctx->mdiArea()) ? ctx->mdiArea()->window() : nullptr);
    dlg.setChoice(c);
    if (dlg.exec() != QDialog::Accepted) {
        cancelActivation();
        return;
    }
    c = dlg.choice();
    d.put("Kind", int(c.kind));
    d.put("Size", c.sizeKey);
    d.put("Length", c.draw.length);
    d.put("Pick", c.draw.pick);
    d.put("Quarter", c.draw.quarter);
    d.put("Fill", c.draw.fill);
    d.put("Mirror", c.draw.mirror);
    d.put("Section", c.draw.section);
    d.put("Front", c.draw.front);
    d.put("Plan", c.draw.plan);
    d.put("Hidden", c.draw.hidden);
    d.put("Shorten", c.draw.shorten);
    d.put("Dims", c.draw.dims);
    d.put("Name", c.draw.name);
    d.put("OutlineLayer", c.layers.outline);
    d.put("HiddenLayer", c.layers.hidden);
    d.put("HatchLayer", c.layers.hatch);
    d.put("DimLayer", c.layers.dim);

    if (!prepare(scene, c))
        cancelActivation();
}

bool SteelSectionTool::prepare(MyGraphicsScene *scene, const SteelSectionChoice &c)
{
    m_scene = scene;
    m_choice = c;
    m_size = steel::findSize(c.kind, c.sizeKey);
    const Options &o = c.draw;
    if (!m_size.isValid() || (!o.section && !o.front && !o.plan) || o.length <= 0.0 ||
        steel::outline(steel::corners(m_size, o)).isEmpty())
        return false;
    m_unit = (scene && scene->drawingScale() > 1e-9) ? scene->drawingScale() : 1.0;

    // 설정창에서 고른 레이어 (고르지 않았으면 현재 레이어·해치 레이어·치수 스타일 레이어)
    IAppContext *ctx = getContext();
    const DraftLayers layers = c.layers.resolved(ctx ? ctx->layerManager() : nullptr, scene, currentLayerName());
    m_dimLayer    = layers.dim;
    m_hatchLayer  = layers.hatch;
    m_hiddenLayer = layers.hidden;
    // 숨은선 레이어를 고르지 않았으면 투상도와 같은 "숨은선" 레이어 (없으면 점선으로 만든다)
    if (m_hiddenLayer.isEmpty() && o.hidden && (o.front || o.plan) && ctx && ctx->layerManager())
        m_hiddenLayer = ProjectionView::hiddenLayerName(ctx);

    m_length            = o.length;
    m_twoPointMode      = false;
    m_outlineLayerName  = layers.outline;
    m_threadLayerName   = layers.outline;   // 파단선도 외형선과 같은 레이어 (굵기만 절반)
    m_centerlineEnabled = true;
    m_sideViewEnabled   = false;
    finishActivation(tr("형강 배치 (%1, L=%2, KS D 3502)").arg(steel::designation(m_size)).arg(o.length));
    return true;
}

// ───────────────────────── 입력 ─────────────────────────

void SteelSectionTool::mousePress(QPointF pos, Qt::MouseButton button)
{
    const bool place = (button == Qt::LeftButton && m_state == WaitPosition && !m_cancelled);
    AbstractBoltPlacementTool::mousePress(pos, button);        // 스냅한 점을 기준점으로 잡는다
    if (place && m_state == WaitAngle)
        placeItemAndReset(0.0);                                // 방향은 설정창에서 정했으므로 바로 배치
}

void SteelSectionTool::mouseMove(QPointF pos)
{
    AbstractBoltPlacementTool::mouseMove(pos);
    if (!m_scene || m_cancelled || m_state != WaitPosition)
        return;
    IAppContext *ctx = getContext();
    const QPointF at = (ctx && ctx->snapManager()) ? ctx->snapManager()->snapPoint(pos, m_scene, QPointF()).snappedPos
                                                   : pos;
    updateGhostPreview(buildPlacementPreviewPath(m_length, at, 0.0), m_outlineLayerName);
}

QString SteelSectionTool::positionPromptText() const
{
    return tr(" 형강을 놓을 점 지정: ");
}

QString SteelSectionTool::toolMacroLabel() const
{
    return tr("형강 배치");
}

// ───────────────────────── 도형 ─────────────────────────

double SteelSectionTool::hatchScale() const
{
    // 얇은 쪽 두께 안에 해칭선 두 줄쯤 (ANSI31 기본 간격 3.175)
    const double t = std::min(m_size.t1, m_size.t2);
    return std::clamp(std::round(t / 2.0 / 3.175 * 100.0) / 100.0, 0.05, 20.0);
}

QList<QGraphicsItem *> SteelSectionTool::buildPlacementGeometry(double, const QPointF &origin, double angleDeg) const
{
    GearItemSink sink(origin, angleDeg);
    sink.setHatchTag(1);
    const bool solid = m_choice.draw.fill == Options::Solid;
    sink.setHatchPattern(solid ? QStringLiteral("SOLID") : QStringLiteral("ANSI31"));
    sink.setHatchScale(solid ? 1.0 : hatchScale());
    steel::draft(sink, m_size, m_choice.draw, m_unit);
    QList<QGraphicsItem *> items = sink.takeItems();
    for (int i = 0; i < items.size(); ++i)
        if (dynamic_cast<TextItem *>(items.at(i)))
            items.at(i)->setData(kSteelDimDataKey, true);

    IAppContext *ctx = getContext();
    EntityFactory *ef = ctx ? ctx->entityFactory() : nullptr;
    if (m_choice.draw.dims && ef) {
        const QList<MyDimension> dims = steel::dimensions(m_size, m_choice.draw, origin, m_unit);
        const QPen dimPen = getLayerPen(m_dimLayer);
        for (int i = 0; i < dims.size(); ++i) {
            QGraphicsItem *it = ef->createDimension(dims.at(i), dimPen);
            if (!it)
                continue;
            it->setData(kSteelDimDataKey, true);
            items.append(it);
        }
    }
    return items;
}

QPainterPath SteelSectionTool::buildPlacementPreviewPath(double, const QPointF &origin, double angleDeg) const
{
    GearPathSink sink(origin, angleDeg);
    steel::draft(sink, m_size, m_choice.draw, m_unit);
    return sink.path();
}

bool SteelSectionTool::customLayerFor(QGraphicsItem *item, QString &layerName) const
{
    if (!item)
        return false;
    if (item->data(kSteelDimDataKey).toBool())
        layerName = m_dimLayer;
    else if (item->data(kGearHatchDataKey).toInt() > 0)
        layerName = m_hatchLayer;
    else if (item->data(kBoltPhantomLayerDataKey).toBool())     // 형강 그림의 가상선 = 숨은선
        layerName = m_hiddenLayer;
    else
        return false;
    return !layerName.isEmpty();
}
