#include "geartool.h"
#include "commanddock.h"
#include "entityfactory.h"
#include "geardialog.h"
#include "geardrawsink.h"
#include "gearprofile.h"
#include "iappcontext.h"
#include "layermanager.h"
#include "mygraphicsscene.h"
#include "revolveprofile.h"
#include "scenesymbolregistry.h"
#include "tooldefaults.h"

#include <QGraphicsItem>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMdiArea>
#include <QTransform>
#include <QUndoStack>
#include <algorithm>
#include <cmath>

using namespace gear;

namespace {
const double kTableGap = 12.0;   // 단면과 요목표 사이 [mm, 글자 3mm 기준]

void putSection(ToolDefaults &d, const QString &k, const SectionParams &p)
{
    d.put(k + "Bore", p.bore);
    d.put(k + "Keyway", p.keyway);
    d.put(k + "HubDia", p.hubDia);
    d.put(k + "HubLen", p.hubLen);
    d.put(k + "WebThk", p.webThk);
    d.put(k + "RimInner", p.rimInnerDia);
}

SectionParams getSection(const ToolDefaults &d, const QString &k, double defBore)
{
    SectionParams p;
    p.bore        = d.getDouble(k + "Bore", defBore);
    p.keyway      = d.getBool(k + "Keyway", true);
    p.hubDia      = d.getDouble(k + "HubDia", 0.0);
    p.hubLen      = d.getDouble(k + "HubLen", 0.0);
    p.webThk      = d.getDouble(k + "WebThk", 0.0);
    p.rimInnerDia = d.getDouble(k + "RimInner", 0.0);
    return p;
}

// 로컬 점 → 도면 (기준점 origin, 축 방향 angleDeg)
QPointF toWorld(const QPointF &p, const QPointF &origin, double angleDeg)
{
    const double a = angleDeg * kPi / 180.0;
    return origin + QPointF(p.x() * std::cos(a) - p.y() * std::sin(a), p.x() * std::sin(a) + p.y() * std::cos(a));
}
} // namespace

GearTool::GearTool(QObject *parent) : AbstractBoltPlacementTool(parent) {}

void GearTool::activate(MyGraphicsScene *scene)
{
    AbstractTool::activate(scene);

    // 마지막 값 복원 (도면/템플릿 스코프 우선 — 볼트·와셔 툴과 같은 방식)
    ToolDefaults gd("GearTool", scene);
    PairSpec s;
    s.mn     = gd.getDouble("Module", 2.0);
    s.alphaN = gd.getDouble("PressureAngle", 20.0);
    s.beta   = gd.getDouble("HelixAngle", 0.0);
    s.b      = gd.getDouble("FaceWidth", 20.0);
    s.g1.z   = gd.getInt("Z1", 20);
    s.g2.z   = gd.getInt("Z2", 40);
    s.g1.x   = gd.getDouble("X1", 0.0);
    s.g2.x   = gd.getDouble("X2", 0.0);
    TableOptions tbl;
    tbl.finish = gd.getString("Finish", tbl.finish);
    tbl.grade  = gd.getInt("Grade", tbl.grade);

    IAppContext *ctx = getContext();
    QWidget *parentWidget = (ctx && ctx->mdiArea()) ? ctx->mdiArea()->window() : nullptr;
    GearDialog dlg(ctx ? ctx->layerManager() : nullptr, parentWidget);
    dlg.setInitial(s, getSection(gd, "G1", 12.0), getSection(gd, "G2", 20.0), gd.getBool("AutoSection", true),
                   gd.getBool("Place1", true), gd.getBool("Place2", true), gd.getBool("DataTable", true), tbl,
                   gd.getInt("SideTeeth", 0), gd.getInt("PartialTeeth", kPartialTeeth));
    dlg.setDimensionOptions(gd.getBool("Dims", false), gd.getDouble("DimGap", 8.0), gd.getDouble("DimStep", 7.0));
    DraftLayers layers;
    layers.outline = gd.getString("OutlineLayer", QString());
    layers.hatch   = gd.getString("HatchLayer", QString());
    layers.dim     = gd.getString("DimLayer", QString());
    dlg.setLayers(layers);
    if (dlg.exec() != QDialog::Accepted) {
        cancelActivation();
        return;
    }

    m_spec      = dlg.spec();
    m_res       = dlg.result();
    m_sec1      = dlg.section(1);
    m_sec2      = dlg.section(2);
    m_shape1    = buildSection(m_res.g1, m_spec.mn, m_spec.b, m_sec1);
    m_shape2    = buildSection(m_res.g2, m_spec.mn, m_spec.b, m_sec2);
    m_place1    = dlg.placeGear(1) && m_shape1.ok();
    m_place2    = dlg.placeGear(2) && m_shape2.ok();
    m_dataTable = dlg.dataTable();
    m_table     = dlg.tableOptions();
    m_sideTeeth = dlg.sideTeeth();
    m_partialTeeth = dlg.partialTeeth();
    const double scale = (scene && scene->drawingScale() > 1e-9) ? scene->drawingScale() : 1.0;
    m_textH = 3.0 * scale;
    m_dims    = dlg.dimensions();
    m_dimGap  = dlg.dimGap() * scale;
    m_dimStep = dlg.dimStep() * scale;
    // 레이어: 설정창에서 고른 것 → 없으면 외형선 = 현재 레이어, 해칭 = 해치 명령의 마지막 레이어,
    //         치수 = 치수 스타일의 치수선 레이어 (DraftLayers::resolved 가 정한다)
    layers = dlg.layers();
    const DraftLayers use = layers.resolved(ctx ? ctx->layerManager() : nullptr, scene, currentLayerName());
    m_dimLayer   = use.dim;
    m_hatchLayer = use.hatch;

    m_length            = m_res.aw;
    m_twoPointMode      = false;
    m_outlineLayerName  = use.outline;
    m_threadLayerName   = use.outline;   // 가는 선도 외형선과 같은 레이어
    m_centerlineEnabled = true;
    m_sideViewEnabled   = false;

    gd.put("Module", m_spec.mn);
    gd.put("PressureAngle", m_spec.alphaN);
    gd.put("HelixAngle", m_spec.beta);
    gd.put("FaceWidth", m_spec.b);
    gd.put("Z1", m_spec.g1.z);
    gd.put("Z2", m_spec.g2.z);
    gd.put("X1", m_spec.g1.x);
    gd.put("X2", m_spec.g2.x);
    putSection(gd, "G1", m_sec1);
    putSection(gd, "G2", m_sec2);
    gd.put("AutoSection", dlg.autoSection());
    gd.put("Place1", dlg.placeGear(1));
    gd.put("Place2", dlg.placeGear(2));
    gd.put("DataTable", m_dataTable);
    gd.put("Finish", m_table.finish);
    gd.put("Grade", m_table.grade);
    gd.put("SideTeeth", m_sideTeeth);
    gd.put("PartialTeeth", m_partialTeeth);
    gd.put("Dims", m_dims);
    gd.put("DimGap", dlg.dimGap());
    gd.put("DimStep", dlg.dimStep());
    gd.put("OutlineLayer", layers.outline);
    gd.put("HatchLayer", layers.hatch);
    gd.put("DimLayer", layers.dim);

    if (!m_place1 && !m_place2) {
        if (ctx && ctx->commandDock())
            ctx->commandDock()->logMessage(tr("평행축기어: 배치할 기어가 없습니다 (단면 치수를 확인하세요)."),
                                           CommandDock::Command);
        cancelActivation();
        return;
    }
    finishActivation(tr("평행축기어 단면 배치 (m%1, z%2/%3, 중심거리 %4) — 측면도는 3D 기계용 > 투상도 만들기")
                         .arg(m_spec.mn).arg(m_spec.g1.z).arg(m_spec.g2.z)
                         .arg(m_res.aw, 0, 'f', 3));
}

QString GearTool::positionPromptText() const
{
    return tr(" 기어 중심(축선 위, 이폭 가운데) 지정: ");
}

QString GearTool::toolMacroLabel() const
{
    return tr("평행축기어 배치");
}

QList<GearTool::Placed> GearTool::placedGears() const
{
    // 둘 다면 피니언이 기준점, 기어는 축과 수직(로컬 −y)으로 중심거리만큼 → 피치선이 맞닿음
    QList<Placed> out;
    if (m_place1) out << Placed{1, QPointF(0.0, 0.0)};
    if (m_place2) out << Placed{2, QPointF(0.0, m_place1 ? -m_res.aw : 0.0)};
    return out;
}

const GearGeom &GearTool::geomOf(int index) const { return index == 1 ? m_res.g1 : m_res.g2; }
const SectionShape &GearTool::shapeOf(int index) const { return index == 1 ? m_shape1 : m_shape2; }

double GearTool::hatchScaleOf(int index) const
{
    // 단면 높이(구멍~이끝) 안에 해칭선 약 8줄 (ANSI31 기본 간격 3.175)
    const SectionShape &s = shapeOf(index);
    const double h = s.ra - s.r0;
    const double scale = (h / 8.0) / 3.175;
    return std::round(std::clamp(scale, 0.05, 5.0) * 100.0) / 100.0;
}

GearSectionDims::Options GearTool::dimOptionsOf(int index) const
{
    // 피니언(또는 한 개만)은 오른쪽·위, 둘 다면 아래에 놓인 기어는 왼쪽·아래 → 서로 겹치지 않는다
    GearSectionDims::Options o;
    o.gap  = m_dimGap;
    o.step = m_dimStep;
    const bool lowerGear = (index == 2 && m_place1);
    o.diaSide = lowerGear ? -1 : 1;
    o.lenSide = lowerGear ? -1 : 1;
    return o;
}

QList<QGraphicsItem *> GearTool::buildPlacementGeometry(double, const QPointF &origin, double angleDeg) const
{
    QList<QGraphicsItem *> items;
    const QList<Placed> gears = placedGears();
    // 단면들의 도면상 경계 (요목표 자리 계산)
    double left = 1e300, top = -1e300;
    for (int i = 0; i < gears.size(); ++i) {
        const SectionShape &s = shapeOf(gears[i].index);
        GearItemSink sink(origin, angleDeg);
        sink.setHatchTag(gears[i].index);
        sink.setHatchScale(hatchScaleOf(gears[i].index));
        // 헬리컬 잇줄 방향: 피니언 오른나사(+β), 기어 왼나사(−β) — 3D 보기(GearHelixDeg)와 같은 규칙
        draftSection(sink, s, gears[i].center, gears[i].index == 1 ? m_spec.beta : -m_spec.beta);
        items.append(sink.takeItems());

        const QPointF c = gears[i].center;
        QRectF ext(QPointF(s.xMin, -s.ra), QPointF(s.xMax, s.ra));
        if (m_dims) {
            const GearSectionDims::Options o = dimOptionsOf(gears[i].index);
            const QList<MyDimension> dims = GearSectionDims::build(s, c, origin, angleDeg, o);
            IAppContext *ctx = getContext();
            EntityFactory *ef = ctx ? ctx->entityFactory() : nullptr;
            const QPen dimPen = getLayerPen(m_dimLayer);
            for (int k = 0; ef && k < dims.size(); ++k) {
                QGraphicsItem *it = ef->createDimension(dims.at(k), dimPen);
                if (!it) continue;
                it->setData(kGearDimDataKey, true);
                items.append(it);
            }
            ext = GearSectionDims::localExtent(s, o, m_textH);
        }
        const QPointF corners[4] = {c + ext.topLeft(), c + ext.topRight(), c + ext.bottomLeft(),
                                    c + ext.bottomRight()};
        for (int k = 0; k < 4; ++k) {
            const QPointF w = toWorld(corners[k], origin, angleDeg);
            left = std::min(left, w.x());
            top  = std::max(top, w.y());
        }
    }

    if (m_dataTable && !gears.isEmpty()) {
        // 요목표는 회전 없이 단면 왼쪽에 위에서부터 쌓는다
        GearItemSink tableSink(QPointF(0.0, 0.0), 0.0);
        const double h = m_textH;
        const double gap = kTableGap * h / 3.0;
        double y = top;
        const double x = left - gap - sectionTableWidth(h);
        for (int i = 0; i < gears.size(); ++i) {
            const GearGeom &g = geomOf(gears[i].index);
            draftSectionTable(tableSink, m_spec, g, m_table, QPointF(x, y), h);
            y -= sectionTableHeight(m_spec, g, h) + gap * 0.5;
        }
        items.append(tableSink.takeItems());
    }
    return items;
}

QPainterPath GearTool::buildPlacementPreviewPath(double, const QPointF &origin, double angleDeg) const
{
    GearPathSink sink(origin, angleDeg);
    const QList<Placed> gears = placedGears();
    for (int i = 0; i < gears.size(); ++i)
        draftSection(sink, shapeOf(gears[i].index), gears[i].center,
                     gears[i].index == 1 ? m_spec.beta : -m_spec.beta);
    return sink.path();
}

bool GearTool::customLayerFor(QGraphicsItem *item, QString &layerName) const
{
    if (item && item->data(kGearDimDataKey).toBool()) {
        layerName = m_dimLayer;
        return !layerName.isEmpty();
    }
    if (!item || item->data(kGearHatchDataKey).toInt() <= 0)
        return false;
    layerName = m_hatchLayer;
    return !layerName.isEmpty();
}

void GearTool::afterPlacement(const QList<QGraphicsItem *> &items, const QPointF &origin, double angleDeg)
{
    for (int i = 0; i < items.size(); ++i) {
        const int index = items[i]->data(kGearHatchDataKey).toInt();
        if (index > 0)
            registerGear(items[i], index, origin, angleDeg);
    }
}

void GearTool::registerGear(QGraphicsItem *hatch, int index, const QPointF &origin, double angleDeg)
{
    IAppContext *ctx = getContext();
    if (!m_scene || !ctx) return;
    const QList<Placed> gears = placedGears();
    QPointF c;
    for (int i = 0; i < gears.size(); ++i)
        if (gears[i].index == index) c = gears[i].center;
    const SectionShape &s = shapeOf(index);
    const GearGeom &g = geomOf(index);
    const SectionParams &sp = (index == 1) ? m_sec1 : m_sec2;

    // 회전축 = 단면 축선 (로컬 x 방향)
    QPointF a0 = toWorld(c + QPointF(s.xMin - 3.0, 0.0), origin, angleDeg);
    QPointF a1 = toWorld(c + QPointF(s.xMax + 3.0, 0.0), origin, angleDeg);

    QMap<QString, QString> fits;
    fits[RevolveCylinder::keyFor(true, sp.bore)] = QStringLiteral("H7");   // 축 구멍 끼워맞춤
    QString err;
    const QString name = (index == 1) ? tr("피니언") : tr("기어");
    QList<QGraphicsItem *> hatches;
    hatches << hatch;
    const QString uuid = RevolveProfile::registerRevolve(m_scene, ctx->undoStack(), hatches, a0, a1, name, fits,
                                                         RevolveProfile::SideAuto, QString(), &err);
    if (uuid.isEmpty()) {
        if (ctx->commandDock())
            ctx->commandDock()->logMessage(tr("%1 회전체 등록 실패: %2").arg(name, err), CommandDock::Command);
        return;
    }

    // 측면도용 기어 정보 (투상도가 피치원·키홈을 그린다).
    //   키홈 쪽: 투상도는 축을 왼→오른쪽으로 정리한 뒤 그 왼쪽(위)을 +n 으로 본다 → 단면 위쪽(+y)이 어느 쪽인지 부호로 저장
    RevolveProfile::normalizeAxis(a0, a1);
    const QPointF axis = a1 - a0;
    const QPointF nNorm(-axis.y(), axis.x());
    const QPointF up = toWorld(QPointF(0.0, 1.0), QPointF(0.0, 0.0), angleDeg);
    const int keySide = (nNorm.x() * up.x() + nNorm.y() * up.y()) >= 0.0 ? 1 : -1;

    SceneSymbolRegistry *reg = m_scene->symbolRegistry();
    const SymbolInfo oldInfo = reg->symbolInfo(uuid);
    SymbolInfo info = oldInfo;
    info.props[QStringLiteral("GearPitchDia")] = g.d;
    info.props[QStringLiteral("GearTipDia")]   = g.da;
    info.props[QStringLiteral("GearRootDia")]  = g.df;
    info.props[QStringLiteral("GearZ")]        = g.z;
    info.props[QStringLiteral("GearModule")]   = m_spec.mn;
    // 비틀림각 (부호 = 나사 방향: 피니언 오른나사 +, 기어 왼나사 −) — 3D 보기가 이를 나선으로 꼰다
    info.props[QStringLiteral("GearHelixDeg")] = (index == 1) ? m_spec.beta : -m_spec.beta;
    info.props[QStringLiteral("GearBore")]     = sp.bore;
    info.props[QStringLiteral("GearKeyB")]     = (sp.keyway && s.key.valid()) ? s.key.b : 0.0;
    info.props[QStringLiteral("GearKeyT2")]    = (sp.keyway && s.key.valid()) ? s.key.t2 : 0.0;
    info.props[QStringLiteral("GearKeySide")]  = keySide;
    // 이 모양: 측면도 표시 방식 + 이 하나의 극좌표 [[r, 각], …] (투상도 측면·3D 보기가 잇수만큼 돌려 그린다)
    info.props[QStringLiteral("GearSideTeeth")] = m_sideTeeth;
    info.props[QStringLiteral("GearPartialTeeth")] = m_partialTeeth;
    {   // 3D 보기는 표시 방식과 상관없이 모든 이를 그리므로 항상 저장
        const QPolygonF tooth = singleToothPolar(m_res, g);
        QJsonArray arr;
        for (int i = 0; i < tooth.size(); ++i)
            arr.append(QJsonArray{tooth.at(i).x(), tooth.at(i).y()});
        info.props[QStringLiteral("GearToothPolar")] = QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact));
    }
    // 해칭하지 않은 잇부분도 회전체 단면에 포함 (측면도 이끝원·3D 가 잇부분까지 나오도록)
    {
        const QPointF ref(oldInfo.props.value(QStringLiteral("refX")).toDouble(),
                          oldInfo.props.value(QStringLiteral("refY")).toDouble());
        QTransform t;
        t.translate(origin.x() - ref.x(), origin.y() - ref.y());
        t.rotate(angleDeg);
        t.translate(c.x(), c.y());
        const QPainterPath band = t.map(toothBand(s));
        if (!band.isEmpty())
            info.props[QStringLiteral("ExtraRegion")] = RevolveProfile::extraRegionJson(band);
    }
    if (ctx->undoStack())
        ctx->undoStack()->push(new UpdateRegistryCommand(reg, uuid, oldInfo, info));
    else
        reg->registerSymbol(uuid, info);
}
