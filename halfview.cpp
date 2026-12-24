#include "halfview.h"
#include "myellipse.h"
#include "abstracttool.h"
#include "arcitem.h"
#include "cadcommands.h"
#include "caditem.h"
#include "commanddock.h"
#include "entityfactory.h"
#include "holeitem.h"
#include "holesymlink.h"
#include "iappcontext.h"
#include "layermanager.h"
#include "lineitem.h"
#include "mechpartdata.h"
#include "myarc.h"
#include "mycircle.h"
#include "mygraphicsscene.h"
#include "myline.h"
#include "partplacement.h"
#include "partsymmetry.h"
#include "projectionview.h"
#include "scenesymbolregistry.h"
#include "sectionviewtool.h"
#include "hatchitem.h"

#include <QApplication>
#include <QCoreApplication>
#include <QCursor>
#include <QGraphicsView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QScopedPointer>
#include <QUndoCommand>
#include <QUndoStack>
#include <QtMath>
#include <cmath>

namespace {

const double kEps = 1e-4;          // 대칭선 위로 볼 거리 (mm)
const double kCenterOver = 3.0;    // 중심선을 대칭선 너머로 내미는 길이 (projectionview 의 중심선 내밈과 같음)
const double kSymFirst = 3.0;      // 외형 끝 → 첫 대칭 기호 (mm)
const double kSymGap = 2.0;        // 대칭 기호 두 줄 사이
const double kSymHalf = 3.0;       // 대칭 기호 한 줄의 반 길이 (대칭선 양쪽으로)
const double kCenterEnd = 7.0;     // 외형 끝 → 대칭 중심선 끝

double dot2(const QPointF &a, const QPointF &b)
{
    return a.x() * b.x() + a.y() * b.y();
}

QString tr(const char *s)
{
    return QCoreApplication::translate("HalfView", s);
}

// 3D 판 점 → 판 뷰 도면 점 (PlateView: c + u·((P − a0)·u) − n·Z)
QPointF viewPoint(const PlateView::FaceView &fv, const QPointF &a0, const QVector3D &P)
{
    return fv.center + fv.u * dot2(QPointF(P.x(), P.y()) - a0, fv.u) - fv.n * double(P.z());
}

// 단면 평면 태그 "sect:<A>:<id>" → 묶음 A, 단면 id (2026-12-06)
bool parseSect(const QString &viewId, QString &a, QString &id)
{
    if (!viewId.startsWith(QLatin1String("sect:")))
        return false;
    const QString body = viewId.mid(5);
    const int colon = body.indexOf(QLatin1Char(':'));
    if (colon < 0)
        return false;
    a = body.left(colon);
    id = body.mid(colon + 1);
    return true;
}

// 판 Views 기록에서 viewId 항목 (단면 평면이면 Sections 기록의 그 항목)
bool viewRecord(MyGraphicsScene *scene, const QString &plate, const QString &viewId, QJsonObject &out)
{
    QString sa, sid;
    if (parseSect(viewId, sa, sid)) {
        if (sa != plate)
            return false;
        const QJsonArray secs = QJsonDocument::fromJson(
                                    scene->symbolRegistry()->symbolInfo(plate).props.value(QStringLiteral("Sections")).toString().toUtf8())
                                    .array();
        for (int i = 0; i < secs.size(); ++i) {
            const QJsonObject o = secs.at(i).toObject();
            if (o.value(QStringLiteral("id")).toString() == sid &&
                o.value(QStringLiteral("axis")).toString() == QLatin1String("y")) {
                out = o;
                return true;
            }
        }
        return false;
    }
    const QJsonArray views =
        QJsonDocument::fromJson(scene->symbolRegistry()->symbolInfo(plate).props.value(QStringLiteral("Views")).toString().toUtf8())
            .array();
    for (int i = 0; i < views.size(); ++i) {
        const QJsonObject v = views.at(i).toObject();
        if (v.value(QStringLiteral("id")).toString() == viewId) {
            out = v;
            return true;
        }
    }
    return false;
}

bool faceViewOf(MyGraphicsScene *scene, const QString &plate, const QString &viewId, PlateView::FaceView &fv)
{
    const QList<PlateView::FaceView> fvs = PlateView::views(scene, plate);
    for (int i = 0; i < fvs.size(); ++i)
        // 단면 평면(planCut, "sect:" 태그)도 평면도처럼 반쪽 보기 (2026-12-06)
        if (fvs.at(i).viewId == viewId && (!fvs.at(i).planCut || viewId.startsWith(QLatin1String("sect:")))) {
            fv = fvs.at(i);
            return true;
        }
    return false;
}

// 호(시작 a, 반시계 sweep s, 라디안)와 남는 각도 구간 [k, k + w] 의 겹친 조각들 (시작, sweep)
QList<QPair<double, double>> overlapArc(double a, double s, double k, double w)
{
    QList<QPair<double, double>> out;
    double a0 = std::fmod(a - k, 2.0 * M_PI);
    if (a0 < 0.0)
        a0 += 2.0 * M_PI;
    for (int t = 0; t < 2; ++t) {
        const double lo = std::max(a0, t * 2.0 * M_PI), hi = std::min(a0 + s, t * 2.0 * M_PI + w);
        if (hi - lo > 1e-9)
            out << qMakePair(k + lo, hi - lo);
    }
    return out;
}

// 새 도형을 뷰 도형으로 넣기 (레이어·뷰 태그, undo)
void addViewItem(IAppContext *ctx, MyGraphicsScene *scene, QGraphicsItem *item, const QString &layer,
                 const QString &viewId)
{
    if (!item)
        return;
    if (CadItem *cad = dynamic_cast<CadItem *>(item))
        cad->setLayerName(layer);
    item->setData(MECH_VIEW_ID, viewId);
    item->setParentItem(scene->getLayerRoot(layer));
    if (item->scene() == scene)
        scene->removeItem(item);
    if (ctx->undoStack())
        ctx->undoStack()->push(new AddEntityCommand(scene, item));
    else
        scene->addItem(item);
}

void removeViewItem(IAppContext *ctx, MyGraphicsScene *scene, QGraphicsItem *item)
{
    if (ctx->undoStack())
        ctx->undoStack()->push(new RemoveEntityCommand(scene, item));
    else
        scene->removeItem(item);
}

// 반쪽 보기 기록 바꾸기 + 구멍 숨김 맞추기 (undo 해도 구멍 상태가 기록을 따라가게 한 명령으로)
class HalfViewCommand : public QUndoCommand {
public:
    HalfViewCommand(MyGraphicsScene *scene, const QString &uuid, const SymbolInfo &oldInfo, const SymbolInfo &newInfo)
        : m_scene(scene), m_uuid(uuid), m_old(oldInfo), m_new(newInfo)
    {
        setText(tr("반쪽 보기"));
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

double HalfView::Cut::f(const QPointF &q) const
{
    return dot2(q - opt.p, keepN);
}

QString HalfView::axisLabel(const QString &axis)
{
    if (axis == QLatin1String("x"))
        return tr("좌우 대칭");
    if (axis == QLatin1String("y"))
        return tr("상하 대칭");
    return tr("앞뒤 대칭");
}

QString HalfView::keepLabel(const QString &keep)
{
    if (keep == QLatin1String("left"))
        return tr("왼쪽 반 남기기");
    if (keep == QLatin1String("right"))
        return tr("오른쪽 반 남기기");
    if (keep == QLatin1String("top"))
        return tr("위쪽 반 남기기");
    return tr("아래쪽 반 남기기");
}

QString HalfView::opposite(const QString &keep)
{
    if (keep == QLatin1String("left"))
        return QStringLiteral("right");
    if (keep == QLatin1String("right"))
        return QStringLiteral("left");
    if (keep == QLatin1String("top"))
        return QStringLiteral("bottom");
    return QStringLiteral("top");
}

QList<HalfView::Option> HalfView::options(MyGraphicsScene *scene, const QString &plate, const PlateView::FaceView &fv,
                                            const PartSymmetry::Planes *use)
{
    QList<Option> out;
    if (!scene || (fv.planCut && !fv.viewId.startsWith(QLatin1String("sect:"))))
        return out;
    PartPlacement::CacheScope cache(scene);
    const PartSymmetry::Planes pl = use ? *use : PartSymmetry::planesOf(scene, plate);
    if (!pl.any())
        return out;
    ExtrudeInfo ei;
    QPointF a0, ref;
    if (!PlateView::frame(scene, plate, ei, a0, ref))
        return out;
    const bool on[3] = {pl.x, pl.y, pl.z};
    const char *names[3] = {"x", "y", "z"};
    for (int k = 0; k < 3; ++k) {
        if (!on[k])
            continue;
        // 그 면 하나만 켠 거울
        PartSymmetry::Planes one;
        one.x = k == 0;
        one.y = k == 1;
        one.z = k == 2;
        one.xc = pl.xc;
        one.yc = pl.yc;
        one.zc = pl.zc;
        const QList<PartSymmetry::ViewMirror> ms = PartSymmetry::viewMirrors(one, a0, fv.n, fv.u);
        if (ms.size() != 1)
            continue;
        const QTransform T = PartSymmetry::viewTransform(ms.first(), fv.center, fv.n, fv.u);
        // 뷰 도면에서 반사(행렬식 < 0)여야 대칭선이 있음 — 보는 방향과 수직인 면은 뷰에서 제자리(항등)
        if (T.m11() * T.m22() - T.m12() * T.m21() > -0.5)
            continue;
        const QPointF q = fv.center + QPointF(37.3, 61.9);
        const QPointF tq = T.map(q);
        const QPointF d = q - tq;
        const double len = std::hypot(d.x(), d.y());
        if (len < 1e-9)
            continue;
        Option o;
        o.axis = QString::fromLatin1(names[k]);
        o.p = (q + tq) * 0.5;
        o.nrm = d / len;
        o.dir = QPointF(-o.nrm.y(), o.nrm.x());
        o.vertical = std::fabs(o.nrm.x()) > std::fabs(o.nrm.y());
        o.mirror = T;
        out << o;
    }
    return out;
}

bool HalfView::makeCut(const Option &opt, const QString &keep, Cut &cut)
{
    QPointF want;
    if (keep == QLatin1String("left"))
        want = QPointF(-1.0, 0.0);
    else if (keep == QLatin1String("right"))
        want = QPointF(1.0, 0.0);
    else if (keep == QLatin1String("top"))
        want = QPointF(0.0, 1.0);
    else if (keep == QLatin1String("bottom"))
        want = QPointF(0.0, -1.0);
    else
        return false;
    const double c = dot2(opt.nrm, want);
    if (std::fabs(c) < 0.5)
        return false;                                   // 세로 대칭선에 위/아래 등 — 맞지 않음
    cut.opt = opt;
    cut.keep = keep;
    cut.keepN = c > 0.0 ? opt.nrm : -opt.nrm;
    return true;
}

bool HalfView::cutOf(MyGraphicsScene *scene, const QString &plate, const QString &viewId, Cut &cut)
{
    if (!scene || viewId.isEmpty())
        return false;
    PartPlacement::CacheScope cache(scene);
    QJsonObject v;
    if (!viewRecord(scene, plate, viewId, v))
        return false;
    const QJsonObject h = v.value(QStringLiteral("half")).toObject();
    if (h.isEmpty())
        return false;
    PlateView::FaceView fv;
    if (!faceViewOf(scene, plate, viewId, fv))
        return false;
    const QString axis = h.value(QStringLiteral("axis")).toString();
    const QList<Option> opts = options(scene, plate, fv);
    for (int i = 0; i < opts.size(); ++i)
        if (opts.at(i).axis == axis)
            return makeCut(opts.at(i), h.value(QStringLiteral("keep")).toString(), cut);
    return false;                                       // 대칭면을 껐으면 전체 보기
}

bool HalfView::isSymbolLine(const Cut &cut, const QGraphicsItem *item)
{
    const CadItem *ci = dynamic_cast<const CadItem *>(item);
    const MyEntity *en = ci ? ci->getEntityData() : nullptr;
    if (!en || en->type() != EntityType::Line)
        return false;
    const MyLine *l = static_cast<const MyLine *>(en);
    const QTransform t = ci->sceneTransform();
    const double lim = kSymHalf + 0.05;
    return std::fabs(cut.f(t.map(QPointF(l->start.x, l->start.y)))) <= lim &&
           std::fabs(cut.f(t.map(QPointF(l->end.x, l->end.y)))) <= lim;
}

void HalfView::applyAfterDraw(IAppContext *ctx, MyGraphicsScene *scene, const QString &plate, const QString &viewId,
                              const QString &centerLayer, const QString &fallbackLayer)
{
    if (!ctx || !scene || !ctx->entityFactory())
        return;
    Cut cut;
    if (!cutOf(scene, plate, viewId, cut))
        return;
    const QPointF kn = cut.keepN;
    const double thN = std::atan2(kn.y(), kn.x());
    const QList<QGraphicsItem *> items = scene->items();
    QList<QGraphicsItem *> kept;                        // 외형 범위 재기 (중심선 제외)
    for (int i = 0; i < items.size(); ++i) {
        QGraphicsItem *gi = items.at(i);
        if (gi->data(MECH_VIEW_ID).toString() != viewId)
            continue;
        CadItem *ci = dynamic_cast<CadItem *>(gi);
        const MyEntity *ent = ci ? ci->getEntityData() : nullptr;
        if (!ent)
            continue;
        const bool isCenter = ci->layerName() == centerLayer;
        const double lo = isCenter ? -kCenterOver : 0.0;   // 남길 한계 (f ≥ lo)
        const QTransform toScene = gi->sceneTransform();
        const QTransform toLocal = toScene.inverted();
        if (ent->type() == EntityType::Line) {
            LineItem *li = dynamic_cast<LineItem *>(gi);
            if (!li)
                continue;
            const MyLine ml = li->getLine();
            QPointF p1 = toScene.map(ml.start.toPointF()), p2 = toScene.map(ml.end.toPointF());
            const double f1 = cut.f(p1), f2 = cut.f(p2);
            // 대칭선 위의 중심선은 지우고 새로 그림 (대칭 기호까지 길이를 맞춤)
            if (isCenter && std::fabs(f1) < kEps && std::fabs(f2) < kEps) {
                removeViewItem(ctx, scene, gi);
                continue;
            }
            if (f1 >= lo - kEps && f2 >= lo - kEps) {
                if (!isCenter)
                    kept << gi;
                continue;
            }
            if (f1 <= lo + kEps && f2 <= lo + kEps) {
                removeViewItem(ctx, scene, gi);
                continue;
            }
            const double t = (lo - f1) / (f2 - f1);
            const QPointF x = p1 + (p2 - p1) * t;
            if (f1 < lo)
                p1 = x;
            else
                p2 = x;
            // 방금 만든 뷰 도형이라 제자리에서 바꿔도 undo(이 매크로의 추가 명령)와 맞음
            li->setLine(MyLine(MyVector(toLocal.map(p1)), MyVector(toLocal.map(p2))));
            if (!isCenter)
                kept << gi;
            continue;
        }
        // 해칭 (단면 평면의 잘린 면, 2026-12-06): 남길 쪽 반평면과 겹친 곳만 새 해칭으로
        if (ent->type() == EntityType::Hatch) {
            HatchItem *hi = dynamic_cast<HatchItem *>(gi);
            if (!hi)
                continue;
            const QPainterPath sp = toScene.map(hi->geometryPath());
            const QRectF br = sp.boundingRect();
            const QPointF cs[4] = {br.topLeft(), br.topRight(), br.bottomLeft(), br.bottomRight()};
            double fmin = 1e300, fmax = -1e300;
            for (int k = 0; k < 4; ++k) {
                fmin = std::min(fmin, cut.f(cs[k]));
                fmax = std::max(fmax, cut.f(cs[k]));
            }
            if (fmin >= -kEps)
                continue;                               // 다 남는 쪽
            if (fmax <= kEps) {
                removeViewItem(ctx, scene, gi);
                continue;
            }
            // 남길 쪽 큰 반평면 (대칭선 따라 ±L, 남길 쪽으로 L)
            const double L = 2.0 * (br.width() + br.height()) + 1.0;
            const QPointF P = cut.opt.p, D = cut.opt.dir;
            QPolygonF half;
            half << P - D * L << P + D * L << P + D * L + kn * L << P - D * L + kn * L;
            QPainterPath hp;
            hp.addPolygon(half);
            hp.closeSubpath();
            QPainterPath kept = sp.intersected(hp);
            kept.setFillRule(Qt::OddEvenFill);
            const QMap<QString, QVariant> hpr = hi->getProperties();
            if (!kept.isEmpty()) {
                QGraphicsItem *nh = ctx->entityFactory()->createHatch(kept, hpr.value(QStringLiteral("Pattern")).toString(),
                                                                      hpr.value(QStringLiteral("Scale")).toDouble(),
                                                                      hpr.value(QStringLiteral("Angle")).toDouble(), ci->pen());
                addViewItem(ctx, scene, nh, ci->layerName(), viewId);
            }
            removeViewItem(ctx, scene, gi);
            continue;
        }
        // 타원호 (단면 평면의 기운 모서리 R, 2026-12-24): 모서리 하나의 짧은 호라 대칭선을 넘지 않음 → 가운데 점의 쪽으로 남기거나 지움
        if (ent->type() == EntityType::Ellipse) {
            const MyEllipse *me = static_cast<const MyEllipse *>(ent);
            const QPointF mid = toScene.map(me->pointAt(0.5 * (me->startParam + me->endParam)).toPointF());
            if (cut.f(mid) < lo)
                removeViewItem(ctx, scene, gi);
            else if (!isCenter)
                kept << gi;
            continue;
        }
        if (ent->type() == EntityType::Circle || ent->type() == EntityType::Arc) {
            double r = 0.0, a = 0.0, s = 2.0 * M_PI;
            QPointF cLocal;
            if (ent->type() == EntityType::Circle) {
                const MyCircle *mc = static_cast<const MyCircle *>(ent);
                cLocal = mc->center.toPointF();
                r = mc->radius;
            } else {
                const MyArc *ma = static_cast<const MyArc *>(ent);
                cLocal = ma->center.toPointF();
                r = ma->radius;
                a = qDegreesToRadians(ma->startAngle);
                s = qDegreesToRadians(ma->spanAngle);
            }
            const QPointF cc = toScene.map(cLocal);
            const double g = cut.f(cc) - lo;
            if (g >= r - kEps) {
                if (!isCenter)
                    kept << gi;
                continue;
            }
            if (g <= -r + kEps) {
                removeViewItem(ctx, scene, gi);
                continue;
            }
            const double al = std::acos(std::max(-1.0, std::min(1.0, -g / r)));
            const QList<QPair<double, double>> pcs = overlapArc(a, s, thN - al, 2.0 * al);
            if (pcs.isEmpty()) {
                removeViewItem(ctx, scene, gi);
                continue;
            }
            if (ent->type() == EntityType::Arc && pcs.size() == 1 && std::fabs(pcs.first().second - s) < 1e-9) {
                if (!isCenter)
                    kept << gi;                         // 다 남는 쪽
                continue;
            }
            // 원 → 호, 또는 호를 남는 조각으로: 새 호를 만들고 원래 것은 지움
            for (int k = 0; k < pcs.size(); ++k) {
                QGraphicsItem *arc = ctx->entityFactory()->createArc(cc, r, qRadiansToDegrees(pcs.at(k).first),
                                                                     qRadiansToDegrees(pcs.at(k).second), ci->pen());
                if (!arc)
                    continue;
                if (!gi->data(MECH_EXTRUDE_ID).toString().isEmpty())
                    arc->setData(MECH_EXTRUDE_ID, gi->data(MECH_EXTRUDE_ID));   // 모서리 R 호 표시 유지
                addViewItem(ctx, scene, arc, ci->layerName(), viewId);
                if (!isCenter)
                    kept << arc;
            }
            removeViewItem(ctx, scene, gi);
        }
    }
    // 남은 외형의 대칭선 방향 범위 → 대칭 중심선 + 양 끝 대칭 기호
    double tmin = 1e300, tmax = -1e300;
    for (int i = 0; i < kept.size(); ++i) {
        CadItem *ci = dynamic_cast<CadItem *>(kept.at(i));
        if (!ci)
            continue;
        const QRectF br = kept.at(i)->sceneTransform().map(ci->geometryPath()).boundingRect();
        const QPointF cs[4] = {br.topLeft(), br.topRight(), br.bottomLeft(), br.bottomRight()};
        for (int k = 0; k < 4; ++k) {
            const double t = dot2(cs[k] - cut.opt.p, cut.opt.dir);
            tmin = std::min(tmin, t);
            tmax = std::max(tmax, t);
        }
    }
    if (tmin > tmax)
        return;
    const QPointF P = cut.opt.p, D = cut.opt.dir, N = cut.opt.nrm;
    EntityFactory *ef = ctx->entityFactory();
    const QPen cenPen = AbstractTool::layerPenFor(ctx, centerLayer);
    addViewItem(ctx, scene, ef->createLine(QLineF(P + D * (tmin - kCenterEnd), P + D * (tmax + kCenterEnd)), cenPen),
                centerLayer, viewId);
    // 대칭 기호 = 가는 실선 → 치수선 레이어 (없으면 외형선 레이어)
    QString symLayer = scene->dimensionStyle().dimLineLayer;
    if (symLayer.isEmpty() || !ctx->layerManager() || !ctx->layerManager()->getLayer(symLayer))
        symLayer = fallbackLayer;
    const QPen symPen = AbstractTool::layerPenFor(ctx, symLayer);
    const double ts[4] = {tmax + kSymFirst, tmax + kSymFirst + kSymGap, tmin - kSymFirst, tmin - kSymFirst - kSymGap};
    for (int k = 0; k < 4; ++k) {
        const QPointF m = P + D * ts[k];
        addViewItem(ctx, scene, ef->createLine(QLineF(m - N * kSymHalf, m + N * kSymHalf), symPen), symLayer, viewId);
    }
}

QSet<const QGraphicsItem *> HalfView::concealedHoles(MyGraphicsScene *scene, const QString &plate)
{
    QSet<const QGraphicsItem *> out;
    if (!scene)
        return out;
    PartPlacement::CacheScope cache(scene);             // 판 모양·구멍 계산을 한 번만 (없으면 수 초)
    const QJsonArray views =
        QJsonDocument::fromJson(scene->symbolRegistry()->symbolInfo(plate).props.value(QStringLiteral("Views")).toString().toUtf8())
            .array();
    QList<Cut> cuts;
    QStringList ids;
    for (int i = 0; i < views.size(); ++i) {
        const QJsonObject v = views.at(i).toObject();
        if (!v.contains(QStringLiteral("half")))
            continue;
        Cut c;
        if (cutOf(scene, plate, v.value(QStringLiteral("id")).toString(), c)) {
            cuts << c;
            ids << v.value(QStringLiteral("id")).toString();
        }
    }
    // 단면 평면 반쪽 보기 (2026-12-06) — 그 단면 평면에 넣은 구멍도 숨는 쪽이면 숨김
    const QList<SectionView::Cut> secs = SectionView::cutsOf(scene, plate);
    for (int i = 0; i < secs.size(); ++i) {
        if (!secs.at(i).plan || secs.at(i).halfKeep.isEmpty())
            continue;
        const QString vid = QStringLiteral("sect:%1:%2").arg(plate, secs.at(i).id);
        Cut c;
        if (cutOf(scene, plate, vid, c)) {
            cuts << c;
            ids << vid;
        }
    }
    if (cuts.isEmpty())
        return out;
    const QList<PlateHole> phs = PlateView::holes(scene, plate);
    for (int h = 0; h < phs.size(); ++h) {
        const HoleItem *hi = dynamic_cast<const HoleItem *>(phs.at(h).item);
        if (!hi)
            continue;
        const int k = ids.indexOf(phs.at(h).viewId);
        if (k < 0)
            continue;
        const QPointF p = hi->sceneTransform().map(hi->holeData().position.toPointF());
        if (cuts.at(k).f(p) < -kEps)
            out.insert(hi);
    }
    return out;
}

void HalfView::unpairedHidden(MyGraphicsScene *scene, const QString &plate, const QString &viewId, const Cut &cut,
                              QList<HoleItem *> &holes, int &rCount)
{
    holes.clear();
    rCount = 0;
    if (!scene)
        return;
    PartPlacement::CacheScope cache(scene);             // 판 모양·구멍 계산을 한 번만 (없으면 수 초)
    PlateView::FaceView fv;
    ExtrudeInfo ei;
    QPointF a0, ref;
    if (!faceViewOf(scene, plate, viewId, fv) || !PlateView::frame(scene, plate, ei, a0, ref))
        return;
    // 구멍: 이 뷰에 비친 구멍 축(입구 ~ 끝)이 통째로 숨는 쪽이고, 거울 자리에 같은 지름의 구멍 축이 없으면 짝 없음
    const QList<PlateHole> phs = PlateView::holes(scene, plate);
    QList<QPointF> e0, e1;
    for (int h = 0; h < phs.size(); ++h) {
        const PlateHole &ph = phs.at(h);
        e0 << viewPoint(fv, a0, ph.entry);
        e1 << viewPoint(fv, a0, ph.entry + ph.dir * float(ph.thickness));
    }
    for (int h = 0; h < phs.size(); ++h) {
        HoleItem *hi = const_cast<HoleItem *>(dynamic_cast<const HoleItem *>(phs.at(h).item));
        if (!hi || cut.f(e0.at(h)) >= -kEps || cut.f(e1.at(h)) >= -kEps)
            continue;
        const QPointF m0 = cut.opt.mirror.map(e0.at(h)), m1 = cut.opt.mirror.map(e1.at(h));
        bool found = false;
        for (int g = 0; g < phs.size() && !found; ++g) {
            if (g == h || std::fabs(phs.at(g).hole.diameter - phs.at(h).hole.diameter) > 1e-3)
                continue;
            found = (QLineF(m0, e0.at(g)).length() < 0.05 && QLineF(m1, e1.at(g)).length() < 0.05) ||
                    (QLineF(m0, e1.at(g)).length() < 0.05 && QLineF(m1, e0.at(g)).length() < 0.05);
        }
        if (!found)
            holes << hi;
    }
    // 모서리 R: 이 뷰의 R 호(MECH_EXTRUDE_ID) 중 숨는 쪽인데 거울 자리에 같은 반지름 호가 없는 기록
    struct ArcRef {
        QString rec;
        QPointF c, mid;
        double r = 0.0;
    };
    QList<ArcRef> arcs;
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        QGraphicsItem *gi = items.at(i);
        if (gi->data(MECH_VIEW_ID).toString() != viewId || gi->data(MECH_EXTRUDE_ID).toString().isEmpty())
            continue;
        CadItem *ci = dynamic_cast<CadItem *>(gi);
        const MyEntity *ent = ci ? ci->getEntityData() : nullptr;
        if (!ent || ent->type() != EntityType::Arc)
            continue;
        const MyArc *ma = static_cast<const MyArc *>(ent);
        ArcRef ar;
        ar.rec = gi->data(MECH_EXTRUDE_ID).toString();
        ar.c = gi->sceneTransform().map(ma->center.toPointF());
        ar.r = ma->radius;
        const double am = qDegreesToRadians(ma->startAngle + ma->spanAngle * 0.5);
        ar.mid = ar.c + QPointF(std::cos(am), std::sin(am)) * ar.r;
        arcs << ar;
    }
    QSet<QString> lonely;
    for (int i = 0; i < arcs.size(); ++i) {
        if (cut.f(arcs.at(i).mid) >= -kEps)
            continue;
        const QPointF mc = cut.opt.mirror.map(arcs.at(i).c);
        bool found = false;
        for (int k = 0; k < arcs.size() && !found; ++k)
            found = k != i && std::fabs(arcs.at(k).r - arcs.at(i).r) < 1e-3 && QLineF(arcs.at(k).c, mc).length() < 0.05;
        // 지금 반쪽 보기라 짝 호가 이미 잘려 없을 수 있음 → R 기록의 대칭 짝(SymGroup)이 있으면 짝 있음
        if (!found && PartSymmetry::partners(scene, arcs.at(i).rec).isEmpty())
            lonely.insert(arcs.at(i).rec);
    }
    rCount = int(lonely.size());
}

// 단면 평면 반쪽 보기 켜기·끄기 (2026-12-06): 묶음 A 의 Sections 기록 항목에 "half" — undo 한 단계 + 그 단면만 다시 그리기
static bool setSection(IAppContext *ctx, MyGraphicsScene *scene, const QString &plate, const QString &viewId,
                       const QString &sid, const QString &axis, const QString &keep, QString *why)
{
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const SymbolInfo oldInfo = reg->symbolInfo(plate);
    QJsonArray secs = QJsonDocument::fromJson(oldInfo.props.value(QStringLiteral("Sections")).toString().toUtf8()).array();
    int idx = -1;
    for (int i = 0; i < secs.size() && idx < 0; ++i) {
        const QJsonObject o = secs.at(i).toObject();
        if (o.value(QStringLiteral("id")).toString() == sid && o.value(QStringLiteral("axis")).toString() == QLatin1String("y"))
            idx = i;
    }
    if (idx < 0) {
        if (why)
            *why = tr("단면 평면 기록을 찾지 못했습니다.");
        return false;
    }
    QJsonObject o = secs.at(idx).toObject();
    if (keep.isEmpty()) {
        if (!o.contains(QStringLiteral("half"))) {
            if (why)
                *why = tr("이미 전체 보기입니다.");
            return false;
        }
        o.remove(QStringLiteral("half"));
    } else {
        PlateView::FaceView fv;
        if (!faceViewOf(scene, plate, viewId, fv)) {
            if (why)
                *why = tr("단면 평면을 찾지 못했습니다.");
            return false;
        }
        const QList<HalfView::Option> opts = HalfView::options(scene, plate, fv);
        bool ok = false;
        for (int i = 0; i < opts.size() && !ok; ++i) {
            HalfView::Cut c;
            ok = opts.at(i).axis == axis && HalfView::makeCut(opts.at(i), keep, c);
        }
        if (!ok) {
            if (why)
                *why = tr("이 단면 평면에서 %1 면으로 '%2' 할 수 없습니다 (대칭면이 꺼졌거나 방향이 맞지 않음).")
                           .arg(HalfView::axisLabel(axis), HalfView::keepLabel(keep));
            return false;
        }
        QJsonObject h;
        h.insert(QStringLiteral("axis"), axis);
        h.insert(QStringLiteral("keep"), keep);
        o.insert(QStringLiteral("half"), h);
    }
    secs.replace(idx, o);
    SymbolInfo info = oldInfo;
    info.props[QStringLiteral("Sections")] = QString::fromUtf8(QJsonDocument(secs).toJson(QJsonDocument::Compact));
    HalfViewCommand *cmd = new HalfViewCommand(scene, plate, oldInfo, info);
    if (ctx->undoStack())
        ctx->undoStack()->push(cmd);
    else {
        cmd->redo();
        delete cmd;
    }
    SectionView::redrawCut(ctx, scene, plate, sid);
    return true;
}

bool HalfView::set(IAppContext *ctx, MyGraphicsScene *scene, const QString &plate, const QString &viewId,
                   const QString &axis, const QString &keep, QString *why)
{
    if (!ctx || !scene || !scene->symbolRegistry()->hasSymbol(plate))
        return false;
    // 확인·구멍 숨기기·다시 그리기를 한 캐시로 (판 모양·구멍 계산 한 번). "half" 기록은 모양을 바꾸지 않으므로
    //   기록을 바꾼 뒤에도 캐시가 맞음 — 부르는 쪽은 짝 구멍 만들기 등 모양을 바꾼 뒤에 부를 것 (2026-12-05 속도)
    PartPlacement::CacheScope cache(scene);
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const SymbolInfo oldInfo = reg->symbolInfo(plate);
    QString sa, sid;
    if (parseSect(viewId, sa, sid))
        return setSection(ctx, scene, plate, viewId, sid, axis, keep, why);
    QJsonArray views = QJsonDocument::fromJson(oldInfo.props.value(QStringLiteral("Views")).toString().toUtf8()).array();
    int idx = -1;
    for (int i = 0; i < views.size() && idx < 0; ++i)
        if (views.at(i).toObject().value(QStringLiteral("id")).toString() == viewId)
            idx = i;
    if (idx < 0) {
        if (why)
            *why = tr("투상도 기록을 찾지 못했습니다.");
        return false;
    }
    QJsonObject v = views.at(idx).toObject();
    if (keep.isEmpty()) {
        if (!v.contains(QStringLiteral("half"))) {
            if (why)
                *why = tr("이미 전체 보기입니다.");
            return false;
        }
        v.remove(QStringLiteral("half"));
    } else {
        // 선택지 확인 (대칭면이 켜져 있고 이 뷰에서 대칭선으로 보이는가, 남길 쪽 방향이 맞는가)
        PlateView::FaceView fv;
        if (!faceViewOf(scene, plate, viewId, fv)) {
            if (why)
                *why = tr("측면도·평면도만 반쪽으로 볼 수 있습니다.");
            return false;
        }
        const QList<Option> opts = options(scene, plate, fv);
        bool ok = false;
        for (int i = 0; i < opts.size() && !ok; ++i) {
            Cut c;
            ok = opts.at(i).axis == axis && makeCut(opts.at(i), keep, c);
        }
        if (!ok) {
            if (why)
                *why = tr("이 투상도에서 %1 면으로 '%2' 할 수 없습니다 (대칭면이 꺼졌거나 방향이 맞지 않음).")
                           .arg(axisLabel(axis), keepLabel(keep));
            return false;
        }
        QJsonObject h;
        h.insert(QStringLiteral("axis"), axis);
        h.insert(QStringLiteral("keep"), keep);
        v.insert(QStringLiteral("half"), h);
    }
    views.replace(idx, v);
    SymbolInfo info = oldInfo;
    info.props[QStringLiteral("Views")] = QString::fromUtf8(QJsonDocument(views).toJson(QJsonDocument::Compact));
    HalfViewCommand *cmd = new HalfViewCommand(scene, plate, oldInfo, info);
    if (ctx->undoStack())
        ctx->undoStack()->push(cmd);
    else {
        cmd->redo();
        delete cmd;
    }
    ProjectionView::regeneratePart(ctx, scene, plate);
    return true;
}


bool HalfView::viewAtPos(MyGraphicsScene *scene, const QPointF &pos, QString &plate, PlateView::FaceView &fv)
{
    if (!scene)
        return false;
    // 화면 5픽셀 (뷰 경계 위 클릭·반쪽 대칭선 위 클릭 허용 오차)
    double tol = 5.0;
    if (!scene->views().isEmpty()) {
        const double sc = std::abs(scene->views().constFirst()->viewportTransform().m11());
        if (sc > 0.0001)
            tol = 5.0 / sc;
    }
    // ① 판 투상도 사각 안. 반쪽 보기인 뷰는 남긴 쪽(+ 대칭선 근처)만 그 뷰로 본다 (2026-12-06):
    //    뷰 사각은 전체 폭이라, 숨긴 반쪽 자리가 옆 정면도(단면 정면도)와 겹치면 정면을 눌러도
    //    "우측면도" 메뉴가 떴음 (투상9.cdb — 깊이 118 판의 우측면도를 정면 가까이 둔 경우)
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechExtrude") ||
            !it.value().props.value(QStringLiteral("Standalone")).toBool())
            continue;
        const QList<PlateView::FaceView> fvs = PlateView::views(scene, it.key());
        for (int i = 0; i < fvs.size(); ++i) {
            const PlateView::FaceView &v = fvs.at(i);
            // 단면 평면(planCut, "sect:" 태그)도 반쪽 보기 대상 (2026-12-06)
            if (v.planCut && !v.viewId.startsWith(QLatin1String("sect:")))
                continue;
            if (!v.poly.containsPoint(pos, Qt::OddEvenFill))
                continue;
            Cut cut;
            if (cutOf(scene, it.key(), v.viewId, cut) && cut.f(pos) < -tol)
                continue;                               // 숨긴 반쪽 자리 — 이 뷰가 아님
            plate = it.key();
            fv = v;
            return true;
        }
    }
    // ② 뷰 사각 경계 위 등: 근처의 판 투상도 선 (숨긴 반쪽의 선은 지워져 있으므로 그대로 믿음)
    const QList<QGraphicsItem *> items =
        scene->items(QRectF(pos.x() - tol, pos.y() - tol, 2.0 * tol, 2.0 * tol), Qt::IntersectsItemShape);
    for (int i = 0; i < items.size(); ++i) {
        const QString vid = items.at(i)->data(MECH_VIEW_ID).toString();
        if (vid.isEmpty())
            continue;
        QString sa, sid;
        if (parseSect(vid, sa, sid)) {
            // 단면 평면 선 (정면 단면도 선은 faceViewOf 가 못 찾으므로 빠짐)
            if (scene->symbolRegistry()->hasSymbol(sa) && faceViewOf(scene, sa, vid, fv)) {
                plate = sa;
                return true;
            }
            continue;
        }
        if (PlateView::viewById(scene, vid, plate, fv) && !fv.planCut)
            return true;
    }
    return false;
}

PartSymmetry::Axis HalfView::axisOf(const QString &axis)
{
    return axis == QLatin1String("x") ? PartSymmetry::AxisX
                                      : (axis == QLatin1String("y") ? PartSymmetry::AxisY : PartSymmetry::AxisZ);
}

QList<HalfView::Option> HalfView::menuOptions(MyGraphicsScene *scene, const QString &plate,
                                              const PlateView::FaceView &fv, QStringList &off)
{
    off.clear();
    QList<Option> out = options(scene, plate, fv);
    QStringList have;
    for (int i = 0; i < out.size(); ++i)
        have << out.at(i).axis;
    // 꺼진 면: 자리는 아직 모르지만 이 뷰에서 대칭선으로 보이는지·세로인지는 방향만으로 정해짐
    PartSymmetry::Planes all;
    all.x = all.y = all.z = true;
    const QList<Option> cand = options(scene, plate, fv, &all);
    for (int i = 0; i < cand.size(); ++i)
        if (!have.contains(cand.at(i).axis)) {
            out << cand.at(i);
            off << cand.at(i).axis;
        }
    return out;
}

bool HalfView::resolveAxis(MyGraphicsScene *scene, const QString &plate, const PlateView::FaceView &fv,
                           const QString &axis, Option &opt, bool &turnOn, QString *why)
{
    turnOn = false;
    QList<Option> os = options(scene, plate, fv);
    for (int i = 0; i < os.size(); ++i)
        if (os.at(i).axis == axis) {
            opt = os.at(i);
            return true;
        }
    double center = 0.0;
    const PartSymmetry::Axis ax = axisOf(axis);
    if (!PartSymmetry::detect(scene, plate, ax, center, why))
        return false;
    PartSymmetry::Planes one;
    one.x = ax == PartSymmetry::AxisX;
    one.y = ax == PartSymmetry::AxisY;
    one.z = ax == PartSymmetry::AxisZ;
    one.xc = one.yc = one.zc = center;
    os = options(scene, plate, fv, &one);
    if (os.isEmpty())
        return false;
    opt = os.first();
    turnOn = true;
    return true;
}

namespace {
struct MenuPick {
    QAction *act = nullptr;
    QString axis, keep;
};

// 오른쪽 클릭 메뉴 내용 (execContextMenu 와 시험용 menuTexts 가 같이 씀)
struct ViewMenu {
    QString plate;
    PlateView::FaceView fv;
    HalfView::Cut cur;
    bool isHalf = false;
    QList<MenuPick> picks;
    QAction *full = nullptr;
    QAction *hideView = nullptr;
    QString viewPart, viewId;
};

bool fillViewMenu(MyGraphicsScene *scene, const QPointF &pos, QMenu &menu, ViewMenu &m)
{
    if (!HalfView::viewAtPos(scene, pos, m.plate, m.fv))
        return false;
    QString sa, sid;
    const bool sect = parseSect(m.fv.viewId, sa, sid);
    QJsonObject rec;
    if (!sect && viewRecord(scene, m.plate, m.fv.viewId, rec) && rec.value(QStringLiteral("concealed")).toBool())
        return false;                                   // 숨긴 투상도 자리
    // 대칭이 꺼진 판: 뷰 자리가 정면도와 겹치면 예전처럼 정면(합친 판) 메뉴
    if (!PartSymmetry::planesOf(scene, m.plate).any() && !PlateView::plateAt(scene, pos, true).isEmpty())
        return false;
    QStringList off;
    const QList<HalfView::Option> opts = HalfView::menuOptions(scene, m.plate, m.fv, off);
    m.isHalf = HalfView::cutOf(scene, m.plate, m.fv.viewId, m.cur);
    // 제목: 단면 평면이면 "단면 A-A", 아니면 투상도 이름
    QString viewTitle = ProjectionView::kindName(m.fv.kind);
    if (sect) {
        const QList<SectionView::Cut> secs = SectionView::cutsOf(scene, sa);
        for (int i = 0; i < secs.size(); ++i)
            if (secs.at(i).id == sid)
                viewTitle = tr("단면 %1-%1").arg(secs.at(i).label);
    }
    menu.addSection(QStringLiteral("%1 (%2)").arg(viewTitle, scene->symbolRegistry()->symbolInfo(m.plate).name));
    for (int i = 0; i < opts.size(); ++i) {
        const HalfView::Option &o = opts.at(i);
        QMenu *sub = menu.addMenu(tr("반쪽 보기 (%1)").arg(HalfView::axisLabel(o.axis)));
        const QString ks[2] = {o.vertical ? QStringLiteral("left") : QStringLiteral("top"),
                               o.vertical ? QStringLiteral("right") : QStringLiteral("bottom")};
        for (int k = 0; k < 2; ++k) {
            MenuPick p;
            p.act = sub->addAction(HalfView::keepLabel(ks[k]));
            p.act->setCheckable(true);
            p.act->setChecked(m.isHalf && m.cur.opt.axis == o.axis && m.cur.keep == ks[k]);
            p.axis = o.axis;
            p.keep = ks[k];
            m.picks << p;
        }
        if (off.contains(o.axis)) {
            sub->addSeparator();
            QAction *note = sub->addAction(tr("고르면 대칭 편집(%1)도 켜집니다").arg(HalfView::axisLabel(o.axis)));
            note->setEnabled(false);
        }
    }
    if (opts.isEmpty()) {
        QAction *none = menu.addAction(tr("반쪽 보기 — 이 투상도에 대칭선으로 보이는 대칭면이 없습니다"));
        none->setEnabled(false);
    }
    m.full = menu.addAction(tr("전체 보기로"));
    m.full->setEnabled(m.isHalf);
    // 투상도 기록(측면도·평면도·보조 투상도)이면 [투상도 숨기기] (2026-12-17) — 단면 평면(sect:)은 해당 없음
    //   선 위가 아니라 뷰 안쪽 빈 곳이어도 그 뷰를 숨김 (2026-12-25)
    if (ProjectionView::hideableViewAt(scene, pos, m.viewPart, m.viewId)) {
        menu.addSeparator();
        m.hideView = menu.addAction(tr("투상도 숨기기"));
    } else if (!sect && !rec.isEmpty()) {
        m.viewPart = m.plate;
        m.viewId = m.fv.viewId;
        menu.addSeparator();
        m.hideView = menu.addAction(tr("투상도 숨기기"));
    }
    return true;
}
} // namespace

QStringList HalfView::menuTexts(MyGraphicsScene *scene, const QPointF &pos)
{
    QStringList out;
    QMenu menu;
    ViewMenu m;
    PartPlacement::CacheScope cache(scene);
    if (!scene || !fillViewMenu(scene, pos, menu, m))
        return out;
    const QList<QAction *> acts = menu.actions();
    for (int i = 0; i < acts.size(); ++i) {
        if (acts.at(i)->text().isEmpty())
            continue;
        out << (acts.at(i)->isEnabled() ? QString() : QStringLiteral("×")) + acts.at(i)->text();
        if (const QMenu *sub = acts.at(i)->menu())
            for (int k = 0; k < sub->actions().size(); ++k)
                if (!sub->actions().at(k)->text().isEmpty())
                    out << QStringLiteral("▸") + sub->actions().at(k)->text();
    }
    return out;
}

bool HalfView::execContextMenu(IAppContext *ctx, MyGraphicsScene *scene, const QPointF &pos)
{
    if (!ctx || !scene)
        return false;
    // 메뉴 열기·짝 확인 동안 판 모양·구멍 계산을 한 번만 — 도면을 바꾸기(set) 전에 끝냄
    QScopedPointer<PartPlacement::CacheScope> cache(new PartPlacement::CacheScope(scene));
    QMenu menu;
    ViewMenu vm;
    if (!fillViewMenu(scene, pos, menu, vm))
        return false;
    const QString plate = vm.plate;
    const PlateView::FaceView fv = vm.fv;
    const Cut cur = vm.cur;
    const bool isHalf = vm.isHalf;
    const QList<MenuPick> &picks = vm.picks;
    QAction *full = vm.full, *hideView = vm.hideView;
    const QString viewPart = vm.viewPart, viewId = vm.viewId;
    QAction *chosen = menu.exec(QCursor::pos());
    if (!chosen)
        return true;
    if (hideView && chosen == hideView) {
        cache.reset();                                  // 도면을 바꾸기 전에 캐시를 끝냄 (set 과 같은 규칙)
        ProjectionView::hideViewFromMenu(ctx, scene, viewPart, viewId);
        return true;
    }
    QUndoStack *undo = ctx->undoStack();
    QString why;
    if (chosen == full) {
        if (undo)
            undo->beginMacro(tr("전체 보기로"));
        set(ctx, scene, plate, fv.viewId, QString(), QString(), &why);
        if (undo)
            undo->endMacro();
        if (ctx->commandDock())
            ctx->commandDock()->logMessage(tr("투상도를 전체 보기로 되돌렸습니다."), CommandDock::Info);
        return true;
    }
    for (int i = 0; i < picks.size(); ++i) {
        if (chosen != picks.at(i).act)
            continue;
        QString axis = picks.at(i).axis, keep = picks.at(i).keep;
        if (isHalf && cur.opt.axis == axis && cur.keep == keep)
            return true;                                // 이미 그 상태
        // 대칭이 꺼져 있었으면 부품이 실제 대칭인지 먼저 확인 (켜기는 아래 적용 때 같은 undo 로)
        Option opt;
        bool turnOn = false;
        if (!resolveAxis(scene, plate, fv, axis, opt, turnOn, &why)) {
            if (ctx->commandDock())
                ctx->commandDock()->logMessage(tr("반쪽 보기를 할 수 없습니다 — %1").arg(why), CommandDock::Warning);
            return true;
        }
        // 숨는 쪽에 짝 없는 형상이 있으면 알림
        QList<HoleItem *> lonelyHoles;
        bool pairFirst = false;
        for (int round = 0; round < 2; ++round) {
            Cut c;
            if (!makeCut(opt, keep, c))
                return true;
            int rCount = 0;
            unpairedHidden(scene, plate, fv.viewId, c, lonelyHoles, rCount);
            if (lonelyHoles.isEmpty() && rCount == 0)
                break;
            QStringList parts;
            if (!lonelyHoles.isEmpty())
                parts << tr("구멍 %1개").arg(lonelyHoles.size());
            if (rCount > 0)
                parts << tr("모서리 R %1개").arg(rCount);
            QMessageBox box(QApplication::activeWindow());
            box.setWindowTitle(tr("반쪽 보기"));
            box.setIcon(QMessageBox::Warning);
            box.setText(tr("숨는 쪽에 짝 없는 형상이 있어 반쪽으로 그리면 보이지 않습니다: %1.").arg(parts.join(QStringLiteral(", "))) +
                        (rCount > 0 ? tr("\n모서리 R 짝은 남는 쪽에서 R 을 다시 넣어 만드세요.") : QString()));
            QPushButton *bPair = nullptr;
            if (!lonelyHoles.isEmpty())
                bPair = box.addButton(tr("구멍 짝 만들고 반쪽"), QMessageBox::AcceptRole);
            QPushButton *bOther = round == 0 ? box.addButton(keepLabel(opposite(keep)), QMessageBox::ActionRole) : nullptr;
            QPushButton *bAnyway = box.addButton(tr("그대로 반쪽"), QMessageBox::ActionRole);
            QPushButton *bCancel = box.addButton(tr("취소"), QMessageBox::RejectRole);
            box.setDefaultButton(bPair ? bPair : bCancel);
            box.exec();
            QAbstractButton *clicked = box.clickedButton();
            if (!clicked || clicked == bCancel)
                return true;
            if (clicked == bPair) {
                pairFirst = true;
                break;
            }
            if (clicked == bAnyway)
                break;
            if (clicked == bOther) {
                keep = opposite(keep);                  // 반대쪽도 한 번 더 확인
                lonelyHoles.clear();
                continue;
            }
        }
        // 짝 구멍을 만들면 모양이 바뀌므로 그 전에 캐시를 끝냄. 아니면 set 이 같은 캐시를 그대로 씀 ("half" 는 모양과 무관)
        if (pairFirst && !lonelyHoles.isEmpty())
            cache.reset();
        if (undo)
            undo->beginMacro(tr("반쪽 보기"));
        if (turnOn)
            PartSymmetry::set(ctx, scene, plate, axisOf(axis), true, &why);   // 대칭면 기록만 — 판 모양은 그대로
        int made = 0;
        if (pairFirst && !lonelyHoles.isEmpty())
            made = HoleSymLink::mirrorNew(ctx, scene, lonelyHoles);
        const bool ok = set(ctx, scene, plate, fv.viewId, axis, keep, &why);
        if (undo)
            undo->endMacro();
        if (ctx->commandDock()) {
            if (ok)
                ctx->commandDock()->logMessage(
                    tr("반쪽 보기 (%1, %2)").arg(axisLabel(axis), keepLabel(keep)) +
                        (turnOn ? tr(" · 대칭 편집도 켬 (R·구멍이 거울 자리에도 들어감)") : QString()) +
                        (made > 0 ? tr(" · 짝 구멍 %1개 만듦").arg(made) : QString()) +
                        tr(" — 숨는 쪽 구멍·R 은 화면에서만 숨김 (3D 그대로). 되돌리려면 오른쪽 클릭 [전체 보기로]."),
                    CommandDock::Info);
            else
                ctx->commandDock()->logMessage(why, CommandDock::Warning);
        }
        return true;
    }
    return true;
}
