#include "coilspringtool.h"
#include "boltgeometry.h"
#include "entityfactory.h"
#include "geardrawsink.h"
#include "iappcontext.h"
#include "layermanager.h"
#include "mygraphicsscene.h"
#include "snapmanager.h"
#include "tooldefaults.h"

#include <QGraphicsItem>
#include <QMdiArea>
#include <algorithm>
#include <cmath>

using spring::Spec;

namespace {

// 배치한 아이템에 붙이는 표시 → 치수·표 레이어로 보낸다
const int kSpringPartDataKey = 20261233;
enum SpringPart { DimPart = 1, TablePart = 2 };

double drawingScaleOf(MyGraphicsScene *scene)
{
    return (scene && scene->drawingScale() > 1e-9) ? scene->drawingScale() : 1.0;
}

} // namespace

CoilSpringTool::CoilSpringTool(QObject *parent) : AbstractBoltPlacementTool(parent) {}

void CoilSpringTool::activate(MyGraphicsScene *scene)
{
    AbstractTool::activate(scene);

    // 마지막 값 복원 (도면/템플릿 스코프 우선)
    ToolDefaults d("CoilSpringTool", scene);
    CoilSpringChoice c;
    Spec &s = c.spec;
    s.material   = std::clamp(d.getInt("Material", s.material), 0, int(spring::materials().size()) - 1);
    s.g          = d.getDouble("G", s.g);
    s.d          = d.getDouble("Wire", s.d);
    s.base       = d.getInt("Base", s.base);
    s.coilDia    = d.getDouble("Coil", s.coilDia);
    s.active     = d.getDouble("Active", s.active);
    s.seat       = d.getDouble("Seat", s.seat);
    s.freeLen    = d.getDouble("FreeLength", s.freeLen);
    s.end        = d.getInt("End", s.end);
    s.leftHand   = d.getBool("LeftHand", s.leftHand);
    s.len1       = d.getDouble("Length1", s.len1);
    s.len2       = d.getDouble("Length2", s.len2);
    s.view       = d.getInt("View", s.view);
    s.horizontal = d.getBool("Horizontal", s.horizontal);
    s.pick       = d.getInt("Pick", s.pick);
    s.center     = d.getBool("Center", s.center);
    s.shorten    = d.getBool("Shorten", s.shorten);
    s.dims       = d.getBool("Dims", s.dims);
    s.table      = d.getBool("Table", s.table);
    c.layers.outline = d.getString("OutlineLayer", QString());
    c.layers.center  = d.getString("CenterLayer", QString());
    c.layers.hatch   = d.getString("HatchLayer", QString());
    c.layers.dim     = d.getString("DimLayer", QString());
    c.layers.table   = d.getString("TableLayer", QString());

    IAppContext *ctx = getContext();
    CoilSpringDialog dlg(ctx ? ctx->layerManager() : nullptr, drawingScaleOf(scene),
                         (ctx && ctx->mdiArea()) ? ctx->mdiArea()->window() : nullptr);
    dlg.setChoice(c);
    if (dlg.exec() != QDialog::Accepted) {
        cancelActivation();
        return;
    }
    c = dlg.choice();
    d.put("Material", s.material);
    d.put("G", s.g);
    d.put("Wire", s.d);
    d.put("Base", s.base);
    d.put("Coil", s.coilDia);
    d.put("Active", s.active);
    d.put("Seat", s.seat);
    d.put("FreeLength", s.freeLen);
    d.put("End", s.end);
    d.put("LeftHand", s.leftHand);
    d.put("Length1", s.len1);
    d.put("Length2", s.len2);
    d.put("View", s.view);
    d.put("Horizontal", s.horizontal);
    d.put("Pick", s.pick);
    d.put("Center", s.center);
    d.put("Shorten", s.shorten);
    d.put("Dims", s.dims);
    d.put("Table", s.table);
    d.put("OutlineLayer", c.layers.outline);
    d.put("CenterLayer", c.layers.center);
    d.put("HatchLayer", c.layers.hatch);
    d.put("DimLayer", c.layers.dim);
    d.put("TableLayer", c.layers.table);

    if (!prepare(scene, c))
        cancelActivation();
}

bool CoilSpringTool::prepare(MyGraphicsScene *scene, const CoilSpringChoice &c)
{
    m_scene = scene;
    m_spec = c.spec;
    m_result = spring::calculate(m_spec);
    if (!m_result.ok)
        return false;
    m_unit = drawingScaleOf(scene);

    // 설정창에서 고른 레이어. 중심선은 고르지 않았으면 도면 설정의 중심선 레이어를 따른다
    IAppContext *ctx = getContext();
    const DraftLayers layers = c.layers.resolved(ctx ? ctx->layerManager() : nullptr, scene, currentLayerName());
    m_dimLayer    = layers.dim;
    m_hatchLayer  = layers.hatch;
    m_centerLayer = layers.center;
    m_tableLayer  = layers.table;

    GearPathSink ghost(QPointF(0.0, 0.0), 0.0);
    spring::draft(ghost, m_spec, m_result, m_unit);
    spring::draftTable(ghost, m_spec, m_result, m_unit);
    m_ghost = ghost.path();

    m_length            = m_spec.freeLen;
    m_twoPointMode      = false;
    m_outlineLayerName  = layers.outline;
    m_threadLayerName   = layers.outline;
    m_centerlineEnabled = true;
    m_sideViewEnabled   = false;
    finishActivation(tr("압축 코일 스프링 배치 (d=%1, D=%2, 자유 길이 %3)")
                         .arg(m_spec.d).arg(m_result.mean).arg(m_spec.freeLen));
    return true;
}

// ───────────────────────── 입력 ─────────────────────────

void CoilSpringTool::mousePress(QPointF pos, Qt::MouseButton button)
{
    const bool place = (button == Qt::LeftButton && m_state == WaitPosition && !m_cancelled);
    AbstractBoltPlacementTool::mousePress(pos, button);        // 스냅한 점을 기준점으로 잡는다
    if (place && m_state == WaitAngle)
        placeItemAndReset(0.0);                                // 방향은 설정창에서 정했으므로 바로 배치
}

void CoilSpringTool::mouseMove(QPointF pos)
{
    AbstractBoltPlacementTool::mouseMove(pos);
    if (!m_scene || m_cancelled || m_state != WaitPosition)
        return;
    IAppContext *ctx = getContext();
    const QPointF at = (ctx && ctx->snapManager()) ? ctx->snapManager()->snapPoint(pos, m_scene, QPointF()).snappedPos
                                                   : pos;
    updateGhostPreview(buildPlacementPreviewPath(m_length, at, 0.0), m_outlineLayerName);
}

QString CoilSpringTool::positionPromptText() const
{
    return tr(" 스프링을 놓을 점 지정: ");
}

QString CoilSpringTool::toolMacroLabel() const
{
    return tr("스프링 배치");
}

// ───────────────────────── 도형 ─────────────────────────

QList<QGraphicsItem *> CoilSpringTool::buildPlacementGeometry(double, const QPointF &origin, double angleDeg) const
{
    GearItemSink sink(origin, angleDeg);
    sink.setHatchTag(1);
    // 선 단면 안에 해칭선 서너 줄 (ANSI31 기본 간격 3.175)
    sink.setHatchScale(std::clamp(std::round(m_spec.d / 4.0 / 3.175 * 100.0) / 100.0, 0.02, 20.0));
    spring::draft(sink, m_spec, m_result, m_unit);
    QList<QGraphicsItem *> items = sink.takeItems();

    spring::draftTable(sink, m_spec, m_result, m_unit);
    const QList<QGraphicsItem *> table = sink.takeItems();
    for (int i = 0; i < table.size(); ++i) {
        table.at(i)->setData(kSpringPartDataKey, int(TablePart));
        items.append(table.at(i));
    }

    IAppContext *ctx = getContext();
    EntityFactory *ef = ctx ? ctx->entityFactory() : nullptr;
    if (ef) {
        const QList<MyDimension> dims = spring::dimensions(m_spec, m_result, origin, m_unit);
        const QPen dimPen = getLayerPen(m_dimLayer);
        for (int i = 0; i < dims.size(); ++i) {
            QGraphicsItem *it = ef->createDimension(dims.at(i), dimPen);
            if (!it)
                continue;
            it->setData(kSpringPartDataKey, int(DimPart));
            items.append(it);
        }
    }
    return items;
}

QPainterPath CoilSpringTool::buildPlacementPreviewPath(double, const QPointF &origin, double) const
{
    return m_ghost.translated(origin);
}

bool CoilSpringTool::customLayerFor(QGraphicsItem *item, QString &layerName) const
{
    if (!item)
        return false;
    const int part = item->data(kSpringPartDataKey).toInt();
    if (part == DimPart)
        layerName = m_dimLayer;
    else if (part == TablePart)
        layerName = m_tableLayer;
    else if (item->data(kGearHatchDataKey).toInt() > 0)
        layerName = m_hatchLayer;
    else if (item->data(kBoltCenterlineLayerDataKey).toBool())
        layerName = m_centerLayer;          // 비어 있으면 도면 설정의 중심선 레이어
    else
        return false;
    return !layerName.isEmpty();
}
