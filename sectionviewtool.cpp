#include "sectionviewtool.h"

#include "booltool.h"
#include "cadcommands.h"
#include "caditem.h"
#include "commanddock.h"
#include "drawingsettingscommand.h"
#include "entityfactory.h"
#include "extrudefeature.h"
#include "iappcontext.h"
#include "layer.h"
#include "layermanager.h"
#include "mechpartdata.h"
#include "mygraphicsscene.h"
#include "plateview.h"
#include "partplacement.h"
#include "projectionview.h"
#include "scenesymbolregistry.h"

#include <QBrush>
#include <QFont>
#include <QGraphicsPathItem>
#include <QGraphicsView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QPen>
#include <QUndoStack>
#include <QUuid>

#include <algorithm>
#include <cmath>

namespace {
// 선 태그 — 단면도 / 평면도의 절단선
QString sectTag(const QString &a, const QString &id) { return QStringLiteral("sect:") + a + QLatin1Char(':') + id; }
QString lineTag(const QString &a, const QString &id) { return QStringLiteral("sectline:") + a + QLatin1Char(':') + id; }

// 만든 선 하나를 도면에 (레이어·태그, undo)
void addTagged(IAppContext *ctx, MyGraphicsScene *scene, QGraphicsItem *it, const QString &layer, const QString &tag)
{
    if (!it)
        return;
    if (CadItem *cad = dynamic_cast<CadItem *>(it))
        cad->setLayerName(layer);
    it->setData(MECH_VIEW_ID, tag);                     // 사용자 스케치가 아님 (공간 찾기 대상에서 빠짐)
    it->setParentItem(scene->getLayerRoot(layer));
    if (it->scene() == scene)
        scene->removeItem(it);
    if (ctx->undoStack())
        ctx->undoStack()->push(new AddEntityCommand(scene, it));
    else
        scene->addItem(it);
}

// 글자 높이 = 종이 위 3.5 mm × 도면 축척
double textHeight(MyGraphicsScene *scene)
{
    const double s = scene ? scene->drawingScale() : 1.0;
    return 3.5 * (s > 1e-9 ? s : 1.0);
}

// 글자 (가운데 정렬)
void addLabel(IAppContext *ctx, MyGraphicsScene *scene, const QString &text, const QPointF &at, double h,
              const QString &layer, const QString &tag)
{
    QFont font;
    font.setFamily(ctx->currentFontFamily());
    font.setPointSizeF(h);
    const QColor color = AbstractTool::layerPenFor(ctx, layer).color();
    addTagged(ctx, scene, ctx->entityFactory()->createText(text, QPointF(at.x(), at.y() - h * 0.36), font, color, 0.0, 1),
              layer, tag);
}

// 부품의 평면도 (없으면 false)
bool topViewOf(MyGraphicsScene *scene, const QString &a, PlateView::FaceView &fv)
{
    const QList<PlateView::FaceView> fvs = PlateView::views(scene, a);
    for (int i = 0; i < fvs.size(); ++i)
        if (fvs.at(i).kind == ProjectionView::Top) {
            fv = fvs.at(i);
            return true;
        }
    return false;
}

// 평면도 위 절단선 두 끝 (뷰 사각 폭 + 양쪽 margin)
void cuttingEnds(const PlateView::FaceView &fv, double z, double margin, QPointF &p0, QPointF &p1)
{
    double smin = 0.0, smax = 0.0;
    for (int k = 0; k < fv.poly.size(); ++k) {
        const QPointF d = fv.poly.at(k) - fv.center;
        const double s = d.x() * fv.u.x() + d.y() * fv.u.y();
        if (k == 0 || s < smin)
            smin = s;
        if (k == 0 || s > smax)
            smax = s;
    }
    // 뷰 점 = 기준점 + u·s − n·Z (PlateView 좌표계와 같음)
    p0 = fv.center + fv.u * (smin - margin) - fv.n * z;
    p1 = fv.center + fv.u * (smax + margin) - fv.n * z;
}

// 절단선 레이어 = 도면 설정 중심선 레이어 (없으면 fallback)
QString cutLineLayer(IAppContext *ctx, const QString &fallback)
{
    const QString c = DrawingSettingsCommand::s_centerLineLayer;
    if (!c.isEmpty() && ctx->layerManager() && ctx->layerManager()->getLayer(c))
        return c;
    return fallback;
}

// 지금 레이어 이름
QString currentLayer(IAppContext *ctx)
{
    if (ctx->layerManager())
        if (Layer *cl = ctx->layerManager()->getCurrentLayer())
            return cl->name();
    return QString();
}
} // namespace

// ── 기록 ──
namespace {
int g_holdOutline = 0;                                  // holdOutline 중첩 수
}

void SectionView::holdOutline(bool hold)
{
    g_holdOutline = std::max(0, g_holdOutline + (hold ? 1 : -1));
}

QString SectionView::groupOf(MyGraphicsScene *scene, const QString &uuid)
{
    if (!scene || uuid.isEmpty())
        return uuid;
    const QString into = scene->symbolRegistry()->symbolInfo(uuid).props.value(QStringLiteral("BoolInto")).toString();
    return (!into.isEmpty() && scene->symbolRegistry()->hasSymbol(into)) ? into : uuid;
}

QList<SectionView::Cut> SectionView::cutsOf(MyGraphicsScene *scene, const QString &a)
{
    QList<Cut> out;
    if (!scene || !scene->symbolRegistry()->hasSymbol(a))
        return out;
    const QJsonArray arr =
        QJsonDocument::fromJson(
            scene->symbolRegistry()->symbolInfo(a).props.value(QStringLiteral("Sections")).toString().toUtf8())
            .array();
    for (int i = 0; i < arr.size(); ++i) {
        const QJsonObject o = arr.at(i).toObject();
        Cut c;
        c.id = o.value(QStringLiteral("id")).toString();
        c.z = o.value(QStringLiteral("z")).toDouble();
        c.dy = o.value(QStringLiteral("dy")).toDouble();
        c.label = o.value(QStringLiteral("label")).toString();
        if (!c.id.isEmpty())
            out << c;
    }
    return out;
}

void SectionView::writeCuts(IAppContext *ctx, MyGraphicsScene *scene, const QString &a, const QList<Cut> &cuts)
{
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const SymbolInfo oldInfo = reg->symbolInfo(a);
    SymbolInfo info = oldInfo;
    if (cuts.isEmpty()) {
        info.props.remove(QStringLiteral("Sections"));
    } else {
        QJsonArray arr;
        for (int i = 0; i < cuts.size(); ++i) {
            QJsonObject o;
            o.insert(QStringLiteral("id"), cuts.at(i).id);
            o.insert(QStringLiteral("z"), cuts.at(i).z);
            o.insert(QStringLiteral("dy"), cuts.at(i).dy);
            o.insert(QStringLiteral("label"), cuts.at(i).label);
            arr.append(o);
        }
        info.props[QStringLiteral("Sections")] = QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact));
    }
    if (ctx && ctx->undoStack())
        ctx->undoStack()->push(new UpdateRegistryCommand(reg, a, oldInfo, info));
    else
        reg->registerSymbol(a, info);
}

QString SectionView::nextLabel(MyGraphicsScene *scene)
{
    QSet<QString> used;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechExtrude"))
            continue;
        // 합친 부품의 정면 단면 기호
        const QString fl = it.value().props.value(QStringLiteral("FrontSectionLabel")).toString();
        if (!fl.isEmpty() && it.value().props.value(QStringLiteral("FrontSection")).toBool())
            used.insert(fl);
        if (!it.value().props.contains(QStringLiteral("Sections")))
            continue;
        const QList<Cut> cuts = cutsOf(scene, it.key());
        for (int i = 0; i < cuts.size(); ++i)
            used.insert(cuts.at(i).label);
    }
    for (char ch = 'A'; ch <= 'Z'; ++ch)
        if (!used.contains(QString(QLatin1Char(ch))))
            return QString(QLatin1Char(ch));
    return QStringLiteral("Z%1").arg(used.size());
}

bool SectionView::add(IAppContext *ctx, MyGraphicsScene *scene, const QString &a, double z, double dy, QString *label)
{
    if (!ctx || !scene || !scene->symbolRegistry()->hasSymbol(a))
        return false;
    Cut c;
    c.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    c.z = z;
    c.dy = dy;
    c.label = nextLabel(scene);
    QList<Cut> cuts = cutsOf(scene, a);
    cuts << c;
    writeCuts(ctx, scene, a, cuts);
    drawOne(ctx, scene, a, c);
    if (label)
        *label = c.label;
    return true;
}

void SectionView::regenerate(IAppContext *ctx, MyGraphicsScene *scene, const QString &uuid)
{
    if (!ctx || !scene)
        return;
    PartPlacement::CacheScope cache(scene);             // 외형·단면들이 같은 계산을 다시 쓰게 (속도, 2026-12-03)
    const QString a = groupOf(scene, uuid);
    // 합친 부품의 결과 외형(정면도)도 지금 Z 로 — 정면도는 어느 판이 앞인지(윗면 Z)에 따라 보이는 모서리가 달라짐
    //   (예: 몸체를 바닥판보다 두껍게 하면 바닥판 윗선이 몸체 뒤로 가려짐)
    //   (holdOutline 중이면 부르는 쪽이 끝에서 외형을 한 번 그림)
    if (g_holdOutline == 0 && ExtrudeFeature::sketchHidden(scene, a))
        BoolMenu::refreshOutline(ctx, scene, a);
    const QList<Cut> cuts = cutsOf(scene, a);
    for (int i = 0; i < cuts.size(); ++i)
        drawOne(ctx, scene, a, cuts.at(i));
}

void SectionView::syncAfterErase(IAppContext *ctx, MyGraphicsScene *scene, const QSet<QString> &touched,
                                 const QSet<QString> &alive)
{
    if (!ctx || !scene)
        return;
    for (QSet<QString>::const_iterator t = touched.constBegin(); t != touched.constEnd(); ++t) {
        if (!t->startsWith(QLatin1String("sect:")) || alive.contains(*t))
            continue;
        // "sect:<A>:<id>" — 단면도 선을 모두 지움 = 그 단면도를 지운 것
        const QString body = t->mid(5);
        const int colon = body.indexOf(QLatin1Char(':'));
        if (colon < 0)
            continue;
        const QString a = body.left(colon), id = body.mid(colon + 1);
        if (!scene->symbolRegistry()->hasSymbol(a))
            continue;
        QList<Cut> cuts = cutsOf(scene, a);
        for (int i = cuts.size() - 1; i >= 0; --i)
            if (cuts.at(i).id == id)
                cuts.removeAt(i);
        writeCuts(ctx, scene, a, cuts);
        removeTagged(ctx, scene, lineTag(a, id));     // 평면도의 절단선도
    }
}

// ── 그리기 ──
void SectionView::removeTagged(IAppContext *ctx, MyGraphicsScene *scene, const QString &tag)
{
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        if (items.at(i)->data(MECH_VIEW_ID).toString() != tag)
            continue;
        if (ctx && ctx->undoStack())
            ctx->undoStack()->push(new RemoveEntityCommand(scene, items.at(i)));
        else
            scene->removeItem(items.at(i));
    }
}

void SectionView::drawOne(IAppContext *ctx, MyGraphicsScene *scene, const QString &a, const Cut &c)
{
    if (!ctx->entityFactory())
        return;
    // 단면 그리기·제목·평면도 절단선 내내 판·돌기 모양(resolve)·뷰·구멍을 한 번만 계산 (속도, 2026-12-03:
    //   돌기가 여럿이면 돌기마다 판 뷰를 풀고, 뷰는 다시 모든 돌기를 풀어 같은 계산이 수없이 반복됐음)
    PartPlacement::CacheScope cache(scene);
    const QString tag = sectTag(a, c.id);
    removeTagged(ctx, scene, tag);
    removeTagged(ctx, scene, lineTag(a, c.id));
    if (!BoolMenu::drawCut(ctx, scene, a, c.z, QPointF(0.0, c.dy), tag))
        return;
    annotate(ctx, scene, a, c.z, c.label, tag, lineTag(a, c.id));
}

void SectionView::annotate(IAppContext *ctx, MyGraphicsScene *scene, const QString &a, double z, const QString &label,
                           const QString &sectionTag, const QString &cutLineTag)
{
    if (!ctx || !scene || !ctx->entityFactory())
        return;
    // 제목 "단면 A-A" — 단면 선들 아래 (도면 Y 는 위가 +)
    QRectF box;
    QString layer;
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        if (items.at(i)->data(MECH_VIEW_ID).toString() != sectionTag)
            continue;
        box = box.isNull() ? items.at(i)->sceneBoundingRect() : box.united(items.at(i)->sceneBoundingRect());
        // 제목 글자 레이어 = 외형선 레이어 (해칭 레이어 말고)
        if (layer.isEmpty())
            if (const CadItem *ci = dynamic_cast<const CadItem *>(items.at(i)))
                if (ci->getEntityData() && ci->getEntityData()->type() != EntityType::Hatch)
                    layer = ci->layerName();
    }
    const double h = textHeight(scene);
    if (!box.isNull())
        addLabel(ctx, scene, QObject::tr("단면 %1-%1").arg(label), QPointF(box.center().x(), box.top() - 2.2 * h), h,
                 layer.isEmpty() ? currentLayer(ctx) : layer, sectionTag);
    drawCuttingLine(ctx, scene, a, z, label, cutLineTag);
}

void SectionView::drawCuttingLine(IAppContext *ctx, MyGraphicsScene *scene, const QString &a, double z,
                                  const QString &label, const QString &tag)
{
    PlateView::FaceView fv;
    if (!topViewOf(scene, a, fv))
        return;                                         // 평면도가 없으면 절단선 없이 단면도만
    const double h = textHeight(scene);
    QPointF p0, p1;
    cuttingEnds(fv, z, 2.0 * h, p0, p1);
    // 절단선 (중심선 레이어 = 일점쇄선) — 외형 레이어는 단면도와 같은 규칙(현재 레이어)
    const QString body = currentLayer(ctx);
    const QString lineLayer = cutLineLayer(ctx, body);
    const QPen linePen = AbstractTool::layerPenFor(ctx, lineLayer);
    addTagged(ctx, scene, ctx->entityFactory()->createLine(QLineF(p0, p1), linePen), lineLayer, tag);
    // 양 끝 화살표: 보는 방향 = 뒤쪽(−Z) = 평면도에서 +n 쪽. 화살 끝에 기호
    const QPen arrowPen = AbstractTool::layerPenFor(ctx, body);
    const QPointF ends[2] = {p0, p1};
    const double len = 2.5 * h, head = 0.9 * h, half = 0.35 * h;
    for (int k = 0; k < 2; ++k) {
        const QPointF tip = ends[k] + fv.n * len;
        addTagged(ctx, scene, ctx->entityFactory()->createLine(QLineF(ends[k], tip), arrowPen), body, tag);
        const QPointF back = tip - fv.n * head;
        addTagged(ctx, scene, ctx->entityFactory()->createLine(QLineF(tip, back + fv.u * half), arrowPen), body, tag);
        addTagged(ctx, scene, ctx->entityFactory()->createLine(QLineF(tip, back - fv.u * half), arrowPen), body, tag);
        // 기호: 절단선 끝 바깥쪽(선 방향으로 조금 더)
        const QPointF out = (k == 0 ? -fv.u : fv.u) * (1.2 * h);
        addLabel(ctx, scene, label, ends[k] + out + fv.n * (0.6 * h), h, body, tag);
    }
}

// ── 도구 ──
SectionViewTool::SectionViewTool(QObject *parent) : AbstractTool(parent) {}

void SectionViewTool::activate(MyGraphicsScene *scene)
{
    AbstractTool::activate(scene);
    m_state = PickDepth;
    m_a.clear();
    clearHoverCache();
    IAppContext *ctx = getContext();
    if (ctx && ctx->commandDock()) {
        ctx->commandDock()->setToolActive(true);
        ctx->commandDock()->logMessage(tr("SECTION3D (단면도 만들기 — 평면도 가로 절단 = 정면 단면)"), CommandDock::Command);
    }
    showPrompt();
}

void SectionViewTool::deactivate()
{
    clearPreview();
    AbstractTool::deactivate();
}

void SectionViewTool::showPrompt()
{
    IAppContext *ctx = getContext();
    if (!ctx || !ctx->commandDock())
        return;
    if (m_state == PickDepth)
        ctx->commandDock()->showInteractivePrompt(
            tr(" 부품의 평면도에서 자를 깊이를 클릭하세요 (가로 절단선, 아래쪽 = 앞) : "), {});
    else
        ctx->commandDock()->showInteractivePrompt(
            tr(" 단면도를 놓을 자리를 클릭하세요 (Z = %1, 정면도와 세로로 정렬) : ").arg(m_z, 0, 'f', 1), {});
}

void SectionViewTool::cancelTool()
{
    clearPreview();
    emit toolFinished();
}

void SectionViewTool::keyPress(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape) {
        if (m_state == Place) {                         // 한 단계 뒤로
            m_state = PickDepth;
            clearPreview();
            showPrompt();
            return;
        }
        cancelTool();
        return;
    }
    AbstractTool::keyPress(event);
}

void SectionViewTool::clearPreview()
{
    for (int i = 0; i < m_preview.size(); ++i) {
        if (m_scene)
            m_scene->removeItem(m_preview.at(i));
        delete m_preview.at(i);
    }
    m_preview.clear();
}

void SectionViewTool::addPreviewPath(const QPainterPath &path, const QColor &color, bool fill)
{
    if (!m_scene || path.isEmpty())
        return;
    QGraphicsPathItem *it = new QGraphicsPathItem(path);
    QPen p(color, fill ? 1.0 : 2.0, fill ? Qt::SolidLine : Qt::DashLine);
    p.setCosmetic(true);
    it->setPen(p);
    if (fill)
        it->setBrush(QBrush(QColor(color.red(), color.green(), color.blue(), 110)));
    it->setZValue(1e9);
    it->setAcceptedMouseButtons(Qt::NoButton);
    m_scene->addItem(it);
    m_preview << it;
}

bool SectionViewTool::depthAt(const QPointF &pos, QString &a, double &z, QPointF &p0, QPointF &p1) const
{
    if (!m_scene)
        return false;
    // 커서가 지난번 평면도 사각 안이면 판·뷰를 다시 찾지 않음 (viewAt 은 모든 판의 뷰를 풀어 느림, 2026-12-03)
    if (m_hoverPlate.isEmpty() || !m_hoverView.poly.containsPoint(pos, Qt::OddEvenFill)) {
        PartPlacement::CacheScope cache(m_scene);
        QString plate;
        PlateView::FaceView fv;
        if (!PlateView::viewAt(m_scene, pos, plate, fv) || fv.kind != ProjectionView::Top)
            return false;
        m_hoverPlate = plate;
        m_hoverView = fv;
        m_hoverA = SectionView::groupOf(m_scene, plate);
        if (!topViewOf(m_scene, m_hoverA, m_hoverTop))
            m_hoverTop = fv;
    }
    a = m_hoverA;
    const PlateView::FaceView &top = m_hoverTop;
    // 화면 8 픽셀 안이면 Z = 0 (가운데 = 정면 스케치 면)에 붙임, 아니면 1 mm 단위
    double scale = 1.0;
    if (!m_scene->views().isEmpty())
        scale = std::max(1e-9, std::fabs(m_scene->views().first()->transform().m11()));
    const QPointF d = pos - top.center;
    z = -(d.x() * top.n.x() + d.y() * top.n.y());
    z = std::fabs(z) <= 8.0 / scale ? 0.0 : std::round(z);
    cuttingEnds(top, z, 2.0 * textHeight(m_scene), p0, p1);
    return true;
}

void SectionViewTool::mouseMove(QPointF pos)
{
    if (!m_scene)
        return;
    clearPreview();
    if (m_state == PickDepth) {
        QString a;
        double z = 0.0;
        QPointF p0, p1;
        if (!depthAt(pos, a, z, p0, p1))
            return;
        // 절단선 + 정면도에서 잘리는 면 (주황)
        QPainterPath line;
        line.moveTo(p0);
        line.lineTo(p1);
        addPreviewPath(line, QColor(240, 130, 20), false);
        QPainterPath cut;
        if (cachedCut(a, z, cut))                       // 같은 깊이(1 mm 단위)면 다시 계산하지 않음
            addPreviewPath(cut, QColor(240, 130, 20), true);
        IAppContext *ctx = getContext();
        if (ctx && ctx->commandDock())
            ctx->commandDock()->showInteractivePrompt(tr(" 자를 깊이 Z = %1 (클릭으로 정함, 아래쪽 = 앞) : ").arg(z, 0, 'f', 1), {});
        return;
    }
    // 놓을 자리: 잘린 면을 커서 높이로 옮겨 회색으로 (깊이를 고를 때 구한 잘린 면 그대로)
    QPainterPath cut;
    if (cachedCut(m_a, m_z, cut))
        addPreviewPath(cut.translated(0.0, pos.y() - m_front.y()), QColor(150, 155, 165), true);
}

void SectionViewTool::clearHoverCache()
{
    m_hoverPlate.clear();
    m_hoverA.clear();
    m_hoverView = PlateView::FaceView();
    m_hoverTop = PlateView::FaceView();
    m_cutValid = false;
    m_cutOk = false;
    m_cutPath = QPainterPath();
}

bool SectionViewTool::cachedCut(const QString &a, double z, QPainterPath &cut)
{
    if (!m_cutValid || m_cutA != a || std::fabs(m_cutZ - z) > 1e-9) {
        m_cutA = a;
        m_cutZ = z;
        m_cutOk = BoolMenu::cutRegion(m_scene, a, z, m_cutPath);
        m_cutValid = true;
    }
    cut = m_cutPath;
    return m_cutOk;
}

void SectionViewTool::mousePress(QPointF pos, Qt::MouseButton button)
{
    if (!m_scene)
        return;
    if (button == Qt::RightButton) {
        cancelTool();
        return;
    }
    if (button != Qt::LeftButton)
        return;
    IAppContext *ctx = getContext();
    if (m_state == PickDepth) {
        QString a;
        double z = 0.0;
        QPointF p0, p1;
        if (!depthAt(pos, a, z, p0, p1)) {
            if (ctx && ctx->commandDock())
                ctx->commandDock()->logMessage(
                    tr("이 점은 부품의 평면도가 아닙니다. 먼저 [투상도 만들기]로 평면도를 만든 뒤 평면도 안을 클릭하세요."),
                    CommandDock::Warning);
            return;
        }
        QPainterPath cut;
        double zLo = 0.0, zHi = 0.0;
        if (!BoolMenu::cutRegion(m_scene, a, z, cut, &zLo, &zHi)) {
            if (ctx && ctx->commandDock())
                ctx->commandDock()->logMessage(
                    tr("Z = %1 에서는 잘리는 재료가 없습니다 (부품 깊이 %2 ~ %3).")
                        .arg(z, 0, 'f', 1)
                        .arg(zLo, 0, 'f', 1)
                        .arg(zHi, 0, 'f', 1),
                    CommandDock::Warning);
            return;
        }
        ExtrudeInfo ei;
        QPointF ref;
        if (!PlateView::frame(m_scene, a, ei, m_front, ref))
            m_front = cut.boundingRect().center();
        m_a = a;
        m_z = z;
        m_state = Place;
        showPrompt();
        mouseMove(pos);
        return;
    }
    finish(pos);
}

void SectionViewTool::finish(const QPointF &pos)
{
    IAppContext *ctx = getContext();
    clearPreview();
    QUndoStack *undo = ctx ? ctx->undoStack() : nullptr;
    if (undo)
        undo->beginMacro(tr("단면도 만들기"));
    QString label;
    const bool ok = SectionView::add(ctx, m_scene, m_a, m_z, pos.y() - m_front.y(), &label);
    if (undo)
        undo->endMacro();
    if (ctx && ctx->commandDock())
        ctx->commandDock()->logMessage(
            ok ? tr("단면 %1-%1 (Z = %2) 을 만들었습니다. 판이 바뀌면 함께 다시 그려지고, 단면도 선을 모두 지우면 절단선도 지워집니다.")
                     .arg(label)
                     .arg(m_z, 0, 'f', 1)
               : tr("단면도를 만들지 못했습니다."),
            ok ? CommandDock::Info : CommandDock::Warning);
    cancelTool();
}
