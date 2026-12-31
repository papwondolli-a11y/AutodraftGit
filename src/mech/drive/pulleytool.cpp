#include "pulleytool.h"
#include "commanddock.h"
#include "entityfactory.h"
#include "geardrawsink.h"
#include "iappcontext.h"
#include "layermanager.h"
#include "mygraphicsscene.h"
#include "pulleydialog.h"
#include "pulleysectiondims.h"
#include "revolveprofile.h"
#include "scenesymbolregistry.h"
#include "tooldefaults.h"

#include <QGraphicsItem>
#include <QMdiArea>
#include <QUndoStack>
#include <algorithm>
#include <cmath>

using namespace pulley;

namespace {

// 로컬 점 → 도면 (기준점 origin, 축 방향 angleDeg)
QPointF toWorld(const QPointF &p, const QPointF &origin, double angleDeg)
{
    const double a = gear::deg2rad(angleDeg);
    return origin + QPointF(p.x() * std::cos(a) - p.y() * std::sin(a), p.x() * std::sin(a) + p.y() * std::cos(a));
}

} // namespace

PulleyTool::PulleyTool(QObject *parent) : AbstractBoltPlacementTool(parent) {}

void PulleyTool::activate(MyGraphicsScene *scene)
{
    AbstractTool::activate(scene);

    // 마지막 값 복원 (도면/템플릿 스코프 우선)
    ToolDefaults d("PulleyTool", scene);
    Spec s;
    s.type        = d.getString("Type", s.type);
    s.dp          = d.getDouble("PitchDia", s.dp);
    s.grooves     = d.getInt("Grooves", s.grooves);
    s.bore        = d.getDouble("Bore", s.bore);
    s.keyway      = d.getBool("Keyway", s.keyway);
    s.body        = BodyMode(std::clamp(d.getInt("Body", 0), 0, 2));
    s.hubLen      = d.getDouble("HubLen", 0.0);
    s.hubDia      = d.getDouble("HubDia", 0.0);
    s.webThk      = d.getDouble("WebThk", 0.0);
    s.rimInnerDia = d.getDouble("RimInner", 0.0);

    s.hubPos      = HubPos(std::clamp(d.getInt("HubPos", 0), 0, int(HubPos::FormV)));
    s.hubOut      = d.getDouble("HubOut", 0.0);
    s.hubFlip     = d.getBool("HubFlip", false);

    IAppContext *ctx = getContext();
    PulleyDialog dlg(ctx ? ctx->layerManager() : nullptr,
                     (ctx && ctx->mdiArea()) ? ctx->mdiArea()->window() : nullptr);
    dlg.setInitial(s, d.getBool("AutoSize", true));
    dlg.setDimensionOptions(d.getBool("Dims", true), d.getDouble("DimGap", 8.0), d.getDouble("DimStep", 7.0));
    DraftLayers layers;
    layers.outline = d.getString("OutlineLayer", QString());
    layers.hatch   = d.getString("HatchLayer", QString());
    layers.dim     = d.getString("DimLayer", QString());
    dlg.setLayers(layers);
    if (dlg.exec() != QDialog::Accepted) {
        cancelActivation();
        return;
    }

    s = dlg.spec();
    d.put("Type", s.type);
    d.put("PitchDia", s.dp);
    d.put("Grooves", s.grooves);
    d.put("Bore", s.bore);
    d.put("Keyway", s.keyway);
    d.put("Body", int(s.body));
    d.put("HubLen", s.hubLen);
    d.put("HubDia", s.hubDia);
    d.put("WebThk", s.webThk);
    d.put("RimInner", s.rimInnerDia);
    d.put("HubPos", int(s.hubPos));
    d.put("HubOut", s.hubOut);
    d.put("HubFlip", s.hubFlip);
    d.put("AutoSize", dlg.autoSize());
    d.put("Dims", dlg.dimensions());
    d.put("DimGap", dlg.dimGap());
    d.put("DimStep", dlg.dimStep());
    layers = dlg.layers();
    d.put("OutlineLayer", layers.outline);
    d.put("HatchLayer", layers.hatch);
    d.put("DimLayer", layers.dim);

    if (!prepare(scene, s, dlg.dimensions(), dlg.dimGap(), dlg.dimStep(), layers))
        cancelActivation();
}

bool PulleyTool::prepare(MyGraphicsScene *scene, const Spec &spec, bool dims, double dimGap, double dimStep,
                         const DraftLayers &layers)
{
    m_scene = scene;
    m_spec  = spec;
    m_shape = buildShape(spec);
    if (!m_shape.ok())
        return false;

    const double scale = (scene && scene->drawingScale() > 1e-9) ? scene->drawingScale() : 1.0;
    m_dims    = dims;
    m_dimGap  = dimGap * scale;
    m_dimStep = dimStep * scale;

    // 설정창에서 고른 레이어 (고르지 않았으면 현재 레이어·해치 레이어·치수 스타일 레이어)
    IAppContext *ctx = getContext();
    const DraftLayers use = layers.resolved(ctx ? ctx->layerManager() : nullptr, scene, currentLayerName());
    m_dimLayer   = use.dim;
    m_hatchLayer = use.hatch;

    m_length            = m_shape.width;
    m_twoPointMode      = false;
    m_outlineLayerName  = use.outline;
    m_threadLayerName   = use.outline;      // 가는 선도 외형선과 같은 레이어 (굵기만 절반)
    m_centerlineEnabled = true;
    m_sideViewEnabled   = false;
    finishActivation(tr("V벨트 풀리 단면 배치 (%1형, 호칭지름 %2, 홈 %3개) — 측면도는 3D 기계용 > 투상도 만들기")
                         .arg(m_spec.type).arg(m_spec.dp).arg(m_shape.centers.size()));
    return true;
}

QString PulleyTool::positionPromptText() const
{
    return tr(" 풀리 중심(축선 위, 풀리 폭 가운데) 지정: ");
}

QString PulleyTool::toolMacroLabel() const
{
    return tr("V벨트 풀리 배치");
}

double PulleyTool::hatchScale() const
{
    // 림(또는 몸통) 살 두께 안에 해칭선 약 7줄 (ANSI31 기본 간격 3.175)
    const double h = m_shape.re - (m_shape.web ? m_shape.rimInnerR : m_shape.r0);
    return std::round(std::clamp(h / 7.0 / 3.175, 0.05, 5.0) * 100.0) / 100.0;
}

QList<QGraphicsItem *> PulleyTool::buildPlacementGeometry(double, const QPointF &origin, double angleDeg) const
{
    GearItemSink sink(origin, angleDeg);
    sink.setHatchTag(1);
    sink.setHatchScale(hatchScale());
    draftSection(sink, m_shape, QPointF(0.0, 0.0));
    QList<QGraphicsItem *> items = sink.takeItems();

    IAppContext *ctx = getContext();
    EntityFactory *ef = ctx ? ctx->entityFactory() : nullptr;
    if (m_dims && ef) {
        const QList<MyDimension> dims = PulleySectionDims::build(m_shape, origin, angleDeg, m_dimGap, m_dimStep);
        const QPen dimPen = getLayerPen(m_dimLayer);
        for (int i = 0; i < dims.size(); ++i) {
            QGraphicsItem *it = ef->createDimension(dims.at(i), dimPen);
            if (!it)
                continue;
            it->setData(kPulleyDimDataKey, true);
            items.append(it);
        }
    }
    return items;
}

QPainterPath PulleyTool::buildPlacementPreviewPath(double, const QPointF &origin, double angleDeg) const
{
    GearPathSink sink(origin, angleDeg);
    draftSection(sink, m_shape, QPointF(0.0, 0.0));
    return sink.path();
}

bool PulleyTool::customLayerFor(QGraphicsItem *item, QString &layerName) const
{
    if (!item)
        return false;
    if (item->data(kPulleyDimDataKey).toBool())
        layerName = m_dimLayer;
    else if (item->data(kGearHatchDataKey).toInt() > 0)
        layerName = m_hatchLayer;
    else
        return false;
    return !layerName.isEmpty();
}

void PulleyTool::afterPlacement(const QList<QGraphicsItem *> &items, const QPointF &origin, double angleDeg)
{
    for (int i = 0; i < items.size(); ++i)
        if (items.at(i)->data(kGearHatchDataKey).toInt() > 0)
            registerPulley(items.at(i), origin, angleDeg);
}

void PulleyTool::registerPulley(QGraphicsItem *hatch, const QPointF &origin, double angleDeg)
{
    IAppContext *ctx = getContext();
    if (!m_scene || !ctx)
        return;
    // 회전축 = 단면 축선 (로컬 x 방향)
    QPointF a0 = toWorld(QPointF(m_shape.minX() - 3.0, 0.0), origin, angleDeg);
    QPointF a1 = toWorld(QPointF(m_shape.maxX() + 3.0, 0.0), origin, angleDeg);
    QMap<QString, QString> fits;
    fits[RevolveCylinder::keyFor(true, m_spec.bore)] = QStringLiteral("H7");   // 축 구멍 끼워맞춤
    QString err;
    QList<QGraphicsItem *> hatches;
    hatches << hatch;
    const QString uuid = RevolveProfile::registerRevolve(m_scene, ctx->undoStack(), hatches, a0, a1,
                                                         tr("V벨트풀리"), fits, RevolveProfile::SideAuto, QString(),
                                                         &err);
    if (uuid.isEmpty()) {
        if (ctx->commandDock())
            ctx->commandDock()->logMessage(tr("V벨트 풀리 회전체 등록 실패: %1").arg(err), CommandDock::Command);
        return;
    }

    // 키홈 쪽: 투상도는 축을 왼→오른쪽으로 정리한 뒤 그 왼쪽(위)을 + 로 본다 → 단면 위쪽(+y)이 어느 쪽인지 부호로 저장
    RevolveProfile::normalizeAxis(a0, a1);
    const QPointF axis = a1 - a0;
    const QPointF up = toWorld(QPointF(0.0, 1.0), QPointF(0.0, 0.0), angleDeg);
    const int keySide = (-axis.y() * up.x() + axis.x() * up.y()) >= 0.0 ? 1 : -1;

    // 피치원·키홈은 기어와 같은 속성 이름을 쓴다 — 측면도(projectionview)와 3D(mechmodel3d)의 피치원·키홈 처리를
    //   그대로 공유한다. 이 모양 속성(GearToothPolar 등)이 없으므로 이는 그려지지 않는다.
    SceneSymbolRegistry *reg = m_scene->symbolRegistry();
    const SymbolInfo oldInfo = reg->symbolInfo(uuid);
    SymbolInfo info = oldInfo;
    info.props[QStringLiteral("GearPitchDia")] = m_spec.dp;
    info.props[QStringLiteral("GearBore")]     = m_spec.bore;
    info.props[QStringLiteral("GearKeyB")]     = m_shape.key.b;
    info.props[QStringLiteral("GearKeyT2")]    = m_shape.key.t2;
    info.props[QStringLiteral("GearKeySide")]  = keySide;
    info.props[QStringLiteral("PulleyType")]    = m_spec.type;
    info.props[QStringLiteral("PulleyGrooves")] = int(m_shape.centers.size());
    if (ctx->undoStack())
        ctx->undoStack()->push(new UpdateRegistryCommand(reg, uuid, oldInfo, info));
    else
        reg->registerSymbol(uuid, info);
}
