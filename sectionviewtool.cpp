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
#include "halfview.h"
#include "holedata.h"
#include "holeitem.h"
#include "holesymlink.h"
#include "plateview.h"
#include "partplacement.h"
#include "projectionview.h"
#include "scenesymbolregistry.h"

#include <QBrush>
#include <QFont>
#include <QGraphicsPathItem>
#include <QGraphicsView>
#include <QJsonArray>
#include <QMap>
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
        if (fvs.at(i).kind == ProjectionView::Top && !fvs.at(i).planCut) {   // 단면 평면은 평면도가 아님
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
        // 단면 평면 (정면도 높이 y 가로 절단, 2026-12-04)
        c.plan = o.value(QStringLiteral("axis")).toString() == QLatin1String("y");
        c.y = o.value(QStringLiteral("y")).toDouble();
        c.dx = o.value(QStringLiteral("dx")).toDouble();
        const QJsonObject h = o.value(QStringLiteral("half")).toObject();
        c.halfAxis = h.value(QStringLiteral("axis")).toString();
        c.halfKeep = h.value(QStringLiteral("keep")).toString();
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
            if (cuts.at(i).plan) {
                o.insert(QStringLiteral("axis"), QStringLiteral("y"));
                o.insert(QStringLiteral("y"), cuts.at(i).y);
            }
            // 가로 자리: 단면 평면은 평면도와 맞춤, 정면 단면도는 MOVE 로 옆으로 옮긴 만큼 (옛 기록은 0)
            if (cuts.at(i).plan || std::fabs(cuts.at(i).dx) > 1e-9)
                o.insert(QStringLiteral("dx"), cuts.at(i).dx);
            if (cuts.at(i).plan && !cuts.at(i).halfKeep.isEmpty()) {   // 단면 평면 반쪽 보기
                QJsonObject h;
                h.insert(QStringLiteral("axis"), cuts.at(i).halfAxis);
                h.insert(QStringLiteral("keep"), cuts.at(i).halfKeep);
                o.insert(QStringLiteral("half"), h);
            }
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

bool SectionView::addPlan(IAppContext *ctx, MyGraphicsScene *scene, const QString &a, double y, double dx, double dy,
                          QString *label)
{
    if (!ctx || !scene || !scene->symbolRegistry()->hasSymbol(a))
        return false;
    Cut c;
    c.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    c.plan = true;
    c.y = y;
    c.dx = dx;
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

QTransform SectionView::planMap(MyGraphicsScene *scene, const QString &a, double dx, double dy)
{
    // 기준점 = 정면 기준점 a0 (부품을 옮기면 단면 평면도 따라감). 없으면 원점
    ExtrudeInfo ei;
    QPointF a0, ref;
    if (!PlateView::frame(scene, a, ei, a0, ref))
        a0 = QPointF();
    // (X, Z) → (X + dx, a0.y + dy − Z): 평면도처럼 아래쪽 = 앞(+Z)
    return QTransform(1.0, 0.0, 0.0, -1.0, dx, a0.y() + dy);
}

bool SectionView::planFaceView(MyGraphicsScene *scene, const QString &tag, QString &a, PlateView::FaceView &fv)
{
    if (!scene || !tag.startsWith(QLatin1String("sect:")))
        return false;
    const QString body = tag.mid(5);
    const int colon = body.indexOf(QLatin1Char(':'));
    if (colon < 0)
        return false;
    a = body.left(colon);
    const QString id = body.mid(colon + 1);
    if (!scene->symbolRegistry()->hasSymbol(a))
        return false;
    const QList<Cut> cuts = cutsOf(scene, a);
    for (int i = 0; i < cuts.size(); ++i) {
        if (cuts.at(i).id != id || !cuts.at(i).plan)
            continue;
        ExtrudeInfo ei;
        QPointF a0, ref;
        if (!PlateView::frame(scene, a, ei, a0, ref))
            return false;
        // 평면도와 같은 식: 도면 점 = center + u·s − n·Z, s = (P − a0)·u → X = a0.x + dx + (x − a0.x), Y = a0.y + dy − Z
        fv = PlateView::FaceView();
        fv.viewId = tag;
        fv.kind = ProjectionView::Top;
        fv.center = a0 + QPointF(cuts.at(i).dx, cuts.at(i).dy);
        fv.n = QPointF(0.0, 1.0);
        fv.u = QPointF(-1.0, 0.0);
        fv.planCut = true;                              // 절단 높이 — 기운 모서리 R 은 이 높이에서의 자리로 찾음 (2026-12-24)
        fv.wCut = cuts.at(i).y - a0.y();
        return true;
    }
    return false;
}

void SectionView::regenerate(IAppContext *ctx, MyGraphicsScene *scene, const QString &uuid)
{
    if (!ctx || !scene)
        return;
    PartPlacement::CacheScope cache(scene);             // 외형·단면들이 같은 계산을 다시 쓰게 (속도, 2026-12-03)
    const QString a = groupOf(scene, uuid);
    BoolMenu::rememberLayer(ctx, scene, a);             // 지우기 전 부품 선의 레이어 (다시 그려도 같은 레이어, 2026-12-06)
    // 합친 부품의 결과 외형(정면도)도 지금 Z 로 — 정면도는 어느 판이 앞인지(윗면 Z)에 따라 보이는 모서리가 달라짐
    //   (예: 몸체를 바닥판보다 두껍게 하면 바닥판 윗선이 몸체 뒤로 가려짐)
    //   (holdOutline 중이면 부르는 쪽이 끝에서 외형을 한 번 그림)
    if (g_holdOutline == 0 && ExtrudeFeature::sketchHidden(scene, a))
        BoolMenu::refreshOutline(ctx, scene, a);
    const QList<Cut> cuts = cutsOf(scene, a);
    for (int i = 0; i < cuts.size(); ++i)
        drawOne(ctx, scene, a, cuts.at(i));
}

bool SectionView::redrawCut(IAppContext *ctx, MyGraphicsScene *scene, const QString &a, const QString &id)
{
    if (!ctx || !scene)
        return false;
    const QList<Cut> cuts = cutsOf(scene, a);
    for (int i = 0; i < cuts.size(); ++i)
        if (cuts.at(i).id == id) {
            drawOne(ctx, scene, a, cuts.at(i));
            return true;
        }
    return false;
}

void SectionView::followMove(IAppContext *ctx, MyGraphicsScene *scene, QSet<QGraphicsItem *> &moved,
                             const QPointF &delta, const QStringList &movedParts)
{
    if (!scene || std::hypot(delta.x(), delta.y()) < 1e-9)
        return;
    // 스케치가 함께 옮겨진 부품(묶음 A) — 그 단면도는 부품 기준점이 따라가므로 자리 기록을 바꾸지 않음
    QSet<QString> partGroups;
    for (int i = 0; i < movedParts.size(); ++i)
        partGroups.insert(groupOf(scene, movedParts.at(i)));
    // 단면 평면의 절단 높이는 도면 좌표 → 부품(묶음 A)이 위아래로 옮겨지면 같이 (2026-12-28: 안 옮기면 다음에
    //   다시 그릴 때 다른 높이를 자른 모양이 됐음)
    for (int i = 0; i < movedParts.size() && std::fabs(delta.y()) > 1e-9; ++i) {
        const QString &a = movedParts.at(i);
        if (groupOf(scene, a) != a)
            continue;
        QList<Cut> cuts = cutsOf(scene, a);
        bool changed = false;
        for (int k = 0; k < cuts.size(); ++k)
            if (cuts.at(k).plan) {
                cuts[k].y += delta.y();
                changed = true;
            }
        if (changed)
            writeCuts(ctx, scene, a, cuts);
    }
    // 옮긴 선 중 단면도 선(sect:<A>:<id>) → 옮겨진 단면 목록 (묶음 A → 단면 id 들)
    QMap<QString, QSet<QString>> movedCuts;
    for (QSet<QGraphicsItem *>::const_iterator it = moved.constBegin(); it != moved.constEnd(); ++it) {
        if (!*it)
            continue;
        const QString tag = (*it)->data(MECH_VIEW_ID).toString();
        if (!tag.startsWith(QLatin1String("sect:")))
            continue;
        const QString body = tag.mid(5);
        const int colon = body.indexOf(QLatin1Char(':'));
        if (colon < 0)
            continue;
        const QString a = body.left(colon);
        if (partGroups.contains(a) || !scene->symbolRegistry()->hasSymbol(a))
            continue;
        movedCuts[a].insert(body.mid(colon + 1));
    }
    QUndoStack *undo = ctx ? ctx->undoStack() : nullptr;
    // 단면 기록의 자리(dx, dy)를 옮긴 만큼 — 다시 그려도 옮긴 자리에, FILLET 도 그 자리 기준으로
    for (QMap<QString, QSet<QString>>::const_iterator m = movedCuts.constBegin(); m != movedCuts.constEnd(); ++m) {
        // 이 단면도에 놓은 구멍 중 함께 옮겨지지 않은 것 (반쪽 보기 숨는 쪽에 숨긴 대칭 짝 — 창 선택에 안 잡힘)
        //   단면 기록을 바꾸기 전에 찾음 (옛 자리 기준으로 그 단면도에 속함). 뷰 따라가기(followViewMove)와 같은 규칙
        //   (2026-12-06 사용자 보고: 단면 A-A 를 옮기면 우측면도 구멍 숨은선이 사라짐 — 숨긴 짝이 거울 방향으로 가 겹쳤음)
        // 판 구멍 계산(PlateView::holes)은 판 모양을 다시 풀어 수 초가 걸리므로 쓰지 않고, 숨긴 구멍 중
        //   대칭 짝이 이번에 함께 옮겨진 것만 고름 — 짝은 늘 같은 뷰 안의 거울 자리이므로 이 단면도의 숨긴 짝
        //   (2026-12-06 사용자 보고: 위 수정 뒤 단면 A-A 이동이 10초 가까이 걸렸음)
        // (2026-12-21 사용자 보고: 평면도 "위쪽 반쪽 남기기" 뒤 반쪽만 골라 MOVE 하면 숨은 구멍이 제자리에 남음 —
        //   대칭 짝으로 이어지지 않은 구멍(따로 놓은 구멍)은 위 짝 규칙에 안 걸렸음)
        //   그래서 짝 규칙에 더해, 옮긴 단면 평면의 옛 범위(옮긴 선들의 범위 − delta) 안에 있거나,
        //   반쪽 보기 숨는 쪽이면서 대칭선 거울 자리가 그 범위 안인 숨긴 구멍도 함께 옮긴다.
        //   판 구멍 계산은 쓰지 않음 — 대칭선(HalfView::cutOf)과 선 범위만 씀 (속도)
        QList<QRectF> oldAreas;                         // 단면 id 마다 옛 범위
        QList<HalfView::Cut> halfCuts;                  // 반쪽 보기면 그 자름 (없으면 opt.p 등 기본값)
        QList<bool> halfOn;
        for (QSet<QString>::const_iterator c = m.value().constBegin(); c != m.value().constEnd(); ++c) {
            const QString tag = QStringLiteral("sect:%1:%2").arg(m.key(), *c);
            QRectF area;
            for (QSet<QGraphicsItem *>::const_iterator it = moved.constBegin(); it != moved.constEnd(); ++it) {
                if (!*it || (*it)->data(MECH_VIEW_ID).toString() != tag)
                    continue;
                const QRectF r = (*it)->sceneBoundingRect();
                area = area.isNull() ? r : area.united(r);
            }
            if (area.isNull())
                continue;
            oldAreas << area.translated(-delta).adjusted(-0.5, -0.5, 0.5, 0.5);
            HalfView::Cut hc;
            halfOn << HalfView::cutOf(scene, m.key(), tag, hc);
            halfCuts << hc;
        }
        QSet<QString> gids;
        const QList<QGraphicsItem *> scan = scene->items();
        for (int i = 0; i < scan.size(); ++i) {
            HoleItem *hi = dynamic_cast<HoleItem *>(scan.at(i));
            if (!hi || moved.contains(hi) || (hi->isVisible() && !hi->data(MECH_CONCEALED_HOLE).toBool()))
                continue;                               // 보이는 구멍은 창 선택에 잡혔을 것
            const QList<HoleItem *> mates = HoleSymLink::partners(hi);
            bool follow = false;
            for (int k = 0; k < mates.size() && !follow; ++k)
                follow = moved.contains(mates.at(k)) && mates.at(k)->isVisible();
            // 짝이 없거나 짝이 안 옮겨졌어도: 숨긴 구멍 중심이 옮긴 단면 평면에 속하면 (위 설명)
            if (!follow && hi->data(MECH_CONCEALED_HOLE).toBool()) {
                const QPointF p = hi->sceneTransform().map(hi->holeData().position.toPointF());
                for (int k = 0; k < oldAreas.size() && !follow; ++k) {
                    if (oldAreas.at(k).contains(p))
                        follow = true;          // 보이는 쪽에 숨긴 구멍 (뒷면 짝 등)
                    else if (halfOn.at(k) && halfCuts.at(k).f(p) < 0.0 &&
                             oldAreas.at(k).contains(halfCuts.at(k).opt.mirror.map(p)))
                        follow = true;          // 숨는 쪽 구멍: 거울 자리가 남긴 반쪽 안
                }
            }
            if (!follow)
                continue;
            if (undo)
                undo->push(new MoveEntityCommand(hi, MyVector(delta.x(), delta.y())));
            else
                hi->move(MyVector(delta.x(), delta.y()));
            moved.insert(hi);
            const QString g = hi->data(HOLE_DATA_GROUP_ID).toString();
            if (!g.isEmpty())
                gids.insert(g);
        }
        // 그 구멍과 함께 만든 중심선
        if (!gids.isEmpty()) {
            const QList<QGraphicsItem *> all = scene->items();
            for (int i = 0; i < all.size(); ++i) {
                CadItem *ci = dynamic_cast<CadItem *>(all.at(i));
                if (!ci || dynamic_cast<HoleItem *>(ci) || moved.contains(ci) || !gids.contains(ci->data(HOLE_DATA_GROUP_ID).toString()))
                    continue;
                if (undo)
                    undo->push(new MoveEntityCommand(ci, MyVector(delta.x(), delta.y())));
                else
                    ci->move(MyVector(delta.x(), delta.y()));
                moved.insert(ci);
            }
        }
        QList<Cut> cuts = cutsOf(scene, m.key());
        bool changed = false;
        for (int i = 0; i < cuts.size(); ++i) {
            if (!m.value().contains(cuts.at(i).id))
                continue;
            cuts[i].dx += delta.x();
            cuts[i].dy += delta.y();
            changed = true;
        }
        if (changed)
            writeCuts(ctx, scene, m.key(), cuts);
    }
}

// 단면 평면(태그 sect:<A>:<id>)에서 넣은 모서리 R 기록 + 같은 SymGroup 짝을 지움 (undo). 지운 기록의 주인 판들을 hosts 에
static void removeSectFillets(IAppContext *ctx, MyGraphicsScene *scene, const QSet<QString> &tags, QSet<QString> &hosts)
{
    if (tags.isEmpty())
        return;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const QMap<QString, SymbolInfo> all = reg->allSymbols();   // 복사 (도는 중에 지움)
    QSet<QString> doomed, groups;
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QMap<QString, QVariant> &p = it.value().props;
        if (it.value().type != QLatin1String("MechExtrude") || !p.value(QStringLiteral("EdgeFillet")).toBool() ||
            !tags.contains(p.value(QStringLiteral("ViewId")).toString()))
            continue;
        doomed.insert(it.key());
        const QString g = p.value(QStringLiteral("SymGroup")).toString();
        if (!g.isEmpty())
            groups.insert(g);
    }
    // 대칭 편집으로 함께 만든 짝 R (다른 뷰에서 만든 짝이어도 같은 묶음이면 같이 — ERASE 로 R 호를 지울 때와 같은 규칙)
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd() && !groups.isEmpty(); ++it)
        if (it.value().type == QLatin1String("MechExtrude") && it.value().props.value(QStringLiteral("EdgeFillet")).toBool() &&
            groups.contains(it.value().props.value(QStringLiteral("SymGroup")).toString()))
            doomed.insert(it.key());
    for (QSet<QString>::const_iterator d = doomed.constBegin(); d != doomed.constEnd(); ++d) {
        if (!reg->hasSymbol(*d))
            continue;
        const SymbolInfo info = reg->symbolInfo(*d);
        if (ctx->undoStack())
            ctx->undoStack()->push(new UnregisterSymbolCommand(reg, *d, info));
        else
            reg->unregisterSymbol(*d);
        const QString host = info.props.value(QStringLiteral("Host")).toString();
        if (!host.isEmpty())
            hosts.insert(host);
    }
}

QSet<QString> SectionView::purgeOrphanFillets(IAppContext *ctx, MyGraphicsScene *scene)
{
    QSet<QString> hosts;
    if (!ctx || !scene)
        return hosts;
    // 살아 있는 단면 평면 태그
    QSet<QString> live;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechExtrude") || !it.value().props.contains(QStringLiteral("Sections")))
            continue;
        const QList<Cut> cuts = cutsOf(scene, it.key());
        for (int i = 0; i < cuts.size(); ++i)
            live.insert(sectTag(it.key(), cuts.at(i).id));
    }
    QSet<QString> dead;
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QMap<QString, QVariant> &p = it.value().props;
        const QString v = p.value(QStringLiteral("ViewId")).toString();
        if (it.value().type == QLatin1String("MechExtrude") && p.value(QStringLiteral("EdgeFillet")).toBool() &&
            v.startsWith(QLatin1String("sect:")) && !live.contains(v))
            dead.insert(v);
    }
    removeSectFillets(ctx, scene, dead, hosts);
    return hosts;
}

QSet<QString> SectionView::syncAfterErase(IAppContext *ctx, MyGraphicsScene *scene, const QSet<QString> &touched,
                                          const QSet<QString> &alive)
{
    QSet<QString> hosts;
    if (!ctx || !scene)
        return hosts;
    QSet<QString> goneTags;                             // 지운 단면 평면 태그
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
            if (cuts.at(i).id == id) {
                if (cuts.at(i).plan)
                    goneTags.insert(*t);
                cuts.removeAt(i);
            }
        writeCuts(ctx, scene, a, cuts);
        removeTagged(ctx, scene, lineTag(a, id));     // 평면도의 절단선도
    }
    // 단면 평면에서 넣은 모서리 R 기록도 지움 (2026-12-06, 사용자 보고: 단면 평면을 지워도 R 데이터가 남았음)
    removeSectFillets(ctx, scene, goneTags, hosts);
    return hosts;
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
    // 단면 평면을 다시 그릴 때 이전 외형선 레이어를 따라감 (2026-12-06 사용자 요청: 반쪽 남기기를 하면 Default 로 바뀌었음)
    //   = 지우기 전 단면 선(선·호·원, 해칭·글자 제외) 중 가장 많은 레이어 — 대칭 중심선·기호는 몇 개뿐이라 외형선이 이김
    QString prevLayer, prevLineLayer;
    if (c.plan) {
        // 정면도 절단선·화살표·기호의 이전 레이어 (다시 그려도 그대로) — 가장 많은 레이어
        //   (옛 도면은 절단선 하나만 중심선 레이어, 화살표·기호는 다른 레이어 → 화살표·기호 쪽을 따름)
        const QString lt = lineTag(a, c.id);
        QHash<QString, int> lineVotes;
        const QList<QGraphicsItem *> lines = scene->items();
        for (int i = 0; i < lines.size(); ++i)
            if (lines.at(i)->data(MECH_VIEW_ID).toString() == lt)
                if (const CadItem *ci = dynamic_cast<const CadItem *>(lines.at(i)))
                    ++lineVotes[ci->layerName()];
        int lineBest = 0;
        for (QHash<QString, int>::const_iterator v = lineVotes.constBegin(); v != lineVotes.constEnd(); ++v)
            if (v.value() > lineBest) {
                lineBest = v.value();
                prevLineLayer = v.key();
            }
        QHash<QString, int> votes;
        const QList<QGraphicsItem *> olds = scene->items();
        for (int i = 0; i < olds.size(); ++i) {
            if (olds.at(i)->data(MECH_VIEW_ID).toString() != tag)
                continue;
            const CadItem *ci = dynamic_cast<const CadItem *>(olds.at(i));
            const MyEntity *ent = ci ? ci->getEntityData() : nullptr;
            if (!ent || (ent->type() != EntityType::Line && ent->type() != EntityType::Arc &&
                         ent->type() != EntityType::Circle))
                continue;
            ++votes[ci->layerName()];
        }
        int best = 0;
        for (QHash<QString, int>::const_iterator v = votes.constBegin(); v != votes.constEnd(); ++v)
            if (v.value() > best) {
                best = v.value();
                prevLayer = v.key();
            }
    }
    removeTagged(ctx, scene, tag);
    removeTagged(ctx, scene, lineTag(a, c.id));
    if (c.plan) {
        // 단면 평면: 정면도 높이 y 가로 절단을 위에서 본 모양 + 정면도 절단선
        if (!BoolMenu::drawPlanCut(ctx, scene, a, c.y, planMap(scene, a, c.dx, c.dy), tag, prevLayer))
            return;
        // 반쪽 보기 (2026-12-06): 대칭선에서 선·해칭을 자르고 대칭 중심선·기호 — 제목은 남은 반쪽 아래에
        //   (제목 레이어는 외형선 레이어로 — 새로 넣은 대칭 중심선 레이어를 따라가지 않게)
        QString outLayer;
        if (!c.halfKeep.isEmpty()) {
            const QList<QGraphicsItem *> items = scene->items();
            for (int i = 0; i < items.size() && outLayer.isEmpty(); ++i) {
                if (items.at(i)->data(MECH_VIEW_ID).toString() != tag)
                    continue;
                if (const CadItem *ci = dynamic_cast<const CadItem *>(items.at(i)))
                    if (ci->getEntityData() && ci->getEntityData()->type() != EntityType::Hatch)
                        outLayer = ci->layerName();
            }
            if (outLayer.isEmpty())
                outLayer = currentLayer(ctx);
            HalfView::applyAfterDraw(ctx, scene, a, tag, cutLineLayer(ctx, outLayer), outLayer);
        }
        addTitle(ctx, scene, c.label, tag, outLayer);
        drawFrontCuttingLine(ctx, scene, a, c.y, c.label, lineTag(a, c.id), prevLineLayer);
        return;
    }
    if (!BoolMenu::drawCut(ctx, scene, a, c.z, QPointF(c.dx, c.dy), tag))
        return;
    annotate(ctx, scene, a, c.z, c.label, tag, lineTag(a, c.id));
}

void SectionView::annotate(IAppContext *ctx, MyGraphicsScene *scene, const QString &a, double z, const QString &label,
                           const QString &sectionTag, const QString &cutLineTag)
{
    if (!ctx || !scene || !ctx->entityFactory())
        return;
    addTitle(ctx, scene, label, sectionTag);
    drawCuttingLine(ctx, scene, a, z, label, cutLineTag);
}

void SectionView::addTitle(IAppContext *ctx, MyGraphicsScene *scene, const QString &label, const QString &sectionTag,
                           const QString &layerHint)
{
    if (!ctx || !scene || !ctx->entityFactory())
        return;
    // 제목 "단면 A-A" — 단면 선들 아래 (도면 Y 는 위가 +)
    QRectF box;
    QString layer = layerHint;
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
}

void SectionView::drawFrontCuttingLine(IAppContext *ctx, MyGraphicsScene *scene, const QString &a, double y,
                                       const QString &label, const QString &tag, const QString &layerHint)
{
    QRectF box;
    if (!BoolMenu::frontBox(scene, a, box))
        return;
    const double h = textHeight(scene);
    const QPointF p0(box.left() - 2.0 * h, y), p1(box.right() + 2.0 * h, y);
    // 절단선·화살표·기호 모두 현재 레이어 (2026-12-06 사용자 요청: 예전엔 절단선만 중심선 레이어 = 빨간 일점쇄선)
    //   다시 그릴 때(반쪽 보기 바꾸기 등)는 이전 레이어 그대로 (2026-12-06)
    const bool hintOk = !layerHint.isEmpty() && ctx->layerManager() && ctx->layerManager()->getLayer(layerHint);
    const QString body = hintOk ? layerHint : currentLayer(ctx);
    addTagged(ctx, scene, ctx->entityFactory()->createLine(QLineF(p0, p1), AbstractTool::layerPenFor(ctx, body)), body,
              tag);
    // 양 끝 화살표: 보는 방향 = 아래 (위에서 내려다봄, 도면 −Y). 화살 끝 바깥에 기호
    const QPen arrowPen = AbstractTool::layerPenFor(ctx, body);
    const QPointF down(0.0, -1.0), side(1.0, 0.0);
    const QPointF ends[2] = {p0, p1};
    const double len = 2.5 * h, head = 0.9 * h, half = 0.35 * h;
    for (int k = 0; k < 2; ++k) {
        const QPointF tip = ends[k] + down * len;
        addTagged(ctx, scene, ctx->entityFactory()->createLine(QLineF(ends[k], tip), arrowPen), body, tag);
        const QPointF back = tip - down * head;
        addTagged(ctx, scene, ctx->entityFactory()->createLine(QLineF(tip, back + side * half), arrowPen), body, tag);
        addTagged(ctx, scene, ctx->entityFactory()->createLine(QLineF(tip, back - side * half), arrowPen), body, tag);
        const QPointF out = (k == 0 ? -side : side) * (1.2 * h);
        addLabel(ctx, scene, label, ends[k] + out + down * (0.6 * h), h, body, tag);
    }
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
        if (!PlateView::viewAt(m_scene, pos, plate, fv) || fv.kind != ProjectionView::Top || fv.planCut)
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

// ── 단면 평면 만들기 도구 (2026-12-04) ──
SectionPlanTool::SectionPlanTool(QObject *parent) : AbstractTool(parent) {}

void SectionPlanTool::activate(MyGraphicsScene *scene)
{
    AbstractTool::activate(scene);
    m_state = PickHeight;
    m_a.clear();
    m_hoverA.clear();
    m_hoverBox = QRectF();
    m_snapYs.clear();
    m_cutValid = false;
    IAppContext *ctx = getContext();
    if (ctx && ctx->commandDock()) {
        ctx->commandDock()->setToolActive(true);
        ctx->commandDock()->logMessage(tr("SECTION3DPLAN (단면 평면 만들기 — 정면도 가로 절단 = 위에서 본 단면)"),
                                       CommandDock::Command);
    }
    showPrompt();
}

void SectionPlanTool::deactivate()
{
    clearPreview();
    AbstractTool::deactivate();
}

void SectionPlanTool::showPrompt()
{
    IAppContext *ctx = getContext();
    if (!ctx || !ctx->commandDock())
        return;
    if (m_state == PickHeight)
        ctx->commandDock()->showInteractivePrompt(tr(" 부품의 정면도에서 자를 높이를 클릭하세요 (가로 절단선, 위에서 내려다봄) : "), {});
    else
        ctx->commandDock()->showInteractivePrompt(
            tr(" 단면 평면을 놓을 자리를 클릭하세요 (Y = %1, 평면도와 가로 정렬) : ").arg(m_y, 0, 'f', 1), {});
}

void SectionPlanTool::cancelTool()
{
    clearPreview();
    emit toolFinished();
}

void SectionPlanTool::keyPress(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape) {
        if (m_state == Place) {                         // 한 단계 뒤로
            m_state = PickHeight;
            clearPreview();
            showPrompt();
            return;
        }
        cancelTool();
        return;
    }
    AbstractTool::keyPress(event);
}

void SectionPlanTool::clearPreview()
{
    for (int i = 0; i < m_preview.size(); ++i) {
        if (m_scene)
            m_scene->removeItem(m_preview.at(i));
        delete m_preview.at(i);
    }
    m_preview.clear();
}

void SectionPlanTool::addPreviewPath(const QPainterPath &path, const QColor &color, bool fill)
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

bool SectionPlanTool::heightAt(const QPointF &pos, QString &a, double &y, QPointF &p0, QPointF &p1)
{
    if (!m_scene)
        return false;
    // 커서가 지난번 부품 정면 범위 안이면 다시 찾지 않음 (부품 찾기는 모든 판을 풀어 느림)
    if (m_hoverA.isEmpty() || !m_hoverBox.contains(pos)) {
        PartPlacement::CacheScope cache(m_scene);
        const QString found = BoolMenu::frontPartAt(m_scene, pos);
        QRectF box;
        if (found.isEmpty() || !BoolMenu::frontBox(m_scene, found, box))
            return false;
        m_hoverA = found;
        m_hoverBox = box;
        // 합친 회전체 축선 높이 = 붙는 높이
        m_snapYs.clear();
        const QList<ExtrudeInfo> rms = PartPlacement::revolveMembers(m_scene, found);
        for (int i = 0; i < rms.size(); ++i)
            m_snapYs << m_scene->symbolRegistry()->symbolInfo(rms.at(i).uuid).props.value(QStringLiteral("oy")).toDouble();
    }
    a = m_hoverA;
    // 화면 8 픽셀 안이면 회전체 축선에 붙임, 아니면 1 mm 단위
    double scale = 1.0;
    if (!m_scene->views().isEmpty())
        scale = std::max(1e-9, std::fabs(m_scene->views().first()->transform().m11()));
    y = std::round(pos.y());
    for (int i = 0; i < m_snapYs.size(); ++i)
        if (std::fabs(pos.y() - m_snapYs.at(i)) <= 8.0 / scale)
            y = m_snapYs.at(i);
    const double h = textHeight(m_scene);
    p0 = QPointF(m_hoverBox.left() - 2.0 * h, y);
    p1 = QPointF(m_hoverBox.right() + 2.0 * h, y);
    return true;
}

bool SectionPlanTool::cachedCut(const QString &a, double y, QPainterPath &cut)
{
    if (!m_cutValid || m_cutA != a || std::fabs(m_cutY - y) > 1e-9) {
        m_cutA = a;
        m_cutY = y;
        m_cutOk = BoolMenu::planCutRegion(m_scene, a, y, m_cutPath);
        m_cutValid = true;
    }
    cut = m_cutPath;
    return m_cutOk;
}

void SectionPlanTool::mouseMove(QPointF pos)
{
    if (!m_scene)
        return;
    clearPreview();
    if (m_state == PickHeight) {
        QString a;
        double y = 0.0;
        QPointF p0, p1;
        if (!heightAt(pos, a, y, p0, p1))
            return;
        // 절단선 (주황) — 잘린 면은 놓을 때 보여 줌 (정면도와 자리가 다름)
        QPainterPath line;
        line.moveTo(p0);
        line.lineTo(p1);
        addPreviewPath(line, QColor(240, 130, 20), false);
        IAppContext *ctx = getContext();
        if (ctx && ctx->commandDock())
            ctx->commandDock()->showInteractivePrompt(tr(" 자를 높이 Y = %1 (클릭으로 정함) : ").arg(y, 0, 'f', 1), {});
        return;
    }
    // 놓을 자리: 잘린 면 가운데가 커서 높이에 오게 (가로는 평면도와 맞춤)
    QPainterPath cut;
    if (!cachedCut(m_a, m_y, cut))
        return;
    const double zc = cut.boundingRect().center().y();
    const QTransform map(1.0, 0.0, 0.0, -1.0, m_dx, pos.y() + zc);
    addPreviewPath(map.map(cut), QColor(150, 155, 165), true);
}

void SectionPlanTool::mousePress(QPointF pos, Qt::MouseButton button)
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
    if (m_state == PickHeight) {
        QString a;
        double y = 0.0;
        QPointF p0, p1;
        if (!heightAt(pos, a, y, p0, p1)) {
            if (ctx && ctx->commandDock())
                ctx->commandDock()->logMessage(tr("이 점은 부품의 정면도가 아닙니다. 판·합친 부품의 정면 모양 안을 클릭하세요."),
                                               CommandDock::Warning);
            return;
        }
        QPainterPath cut;
        double yLo = 0.0, yHi = 0.0;
        if (!BoolMenu::planCutRegion(m_scene, a, y, cut, &yLo, &yHi)) {
            if (ctx && ctx->commandDock())
                ctx->commandDock()->logMessage(tr("Y = %1 에서는 잘리는 재료가 없습니다 (부품 높이 %2 ~ %3).")
                                                   .arg(y, 0, 'f', 1)
                                                   .arg(yLo, 0, 'f', 1)
                                                   .arg(yHi, 0, 'f', 1),
                                               CommandDock::Warning);
            return;
        }
        ExtrudeInfo ei;
        QPointF ref;
        if (!PlateView::frame(m_scene, a, ei, m_front, ref))
            m_front = QPointF();
        // 가로 자리: 평면도가 있으면 평면도와 맞춤 (평면도 점 = 기준점 + (도면 X − a0.x)), 없으면 정면과 같은 X
        m_dx = 0.0;
        PlateView::FaceView top;
        if (topViewOf(m_scene, a, top))
            m_dx = top.center.x() - m_front.x();
        m_a = a;
        m_y = y;
        m_cutA = a;
        m_cutY = y;
        m_cutPath = cut;
        m_cutOk = true;
        m_cutValid = true;
        m_state = Place;
        showPrompt();
        mouseMove(pos);
        return;
    }
    finish(pos);
}

void SectionPlanTool::finish(const QPointF &pos)
{
    IAppContext *ctx = getContext();
    clearPreview();
    QPainterPath cut;
    cachedCut(m_a, m_y, cut);
    const double zc = cut.boundingRect().center().y();
    // Z = 0 이 놓이는 도면 Y = 커서 Y + 잘린 면 가운데 Z → 정면 기준점에서 dy
    const double dy = pos.y() + zc - m_front.y();
    QUndoStack *undo = ctx ? ctx->undoStack() : nullptr;
    if (undo)
        undo->beginMacro(tr("단면 평면 만들기"));
    QString label;
    const bool ok = SectionView::addPlan(ctx, m_scene, m_a, m_y, m_dx, dy, &label);
    if (undo)
        undo->endMacro();
    if (ctx && ctx->commandDock())
        ctx->commandDock()->logMessage(
            ok ? tr("단면 %1-%1 (Y = %2) 을 만들었습니다. 판이 바뀌면 함께 다시 그려지고, 단면 선을 모두 지우면 절단선도 지워집니다.")
                     .arg(label)
                     .arg(m_y, 0, 'f', 1)
               : tr("단면 평면을 만들지 못했습니다."),
            ok ? CommandDock::Info : CommandDock::Warning);
    cancelTool();
}
