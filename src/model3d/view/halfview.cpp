#include "halfview.h"
#include "viewedits.h"
#include "myellipse.h"
#include "abstracttool.h"
#include "arcitem.h"
#include "cadcommands.h"
#include "caditem.h"
#include "commanddock.h"
#include "entityfactory.h"
#include "holeitem.h"
#include "holedata.h"
#include "holesymlink.h"
#include "drawingsettingscommand.h"
#include "iappcontext.h"
#include "layermanager.h"
#include "lineitem.h"
#include "mechpartdata.h"
#include "myarc.h"
#include "mycircle.h"
#include "mygraphicsscene.h"
#include "myline.h"
#include "outlinekeep.h"
#include "extrudefeature.h"
#include "partplacement.h"
#include "partsymmetry.h"
#include "projectionview.h"
#include "revolveprofile.h"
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

// 회전체 측면도 → 판 뷰와 같은 틀 (center = 축 중심, u = 가로, n = 세로). 없으면 false (2026-12-27)
bool roundViewOf(MyGraphicsScene *scene, const QString &part, const QString &viewId, PlateView::FaceView &fv,
                 double *rMax = nullptr)
{
    const QList<ProjectionView::SideViewInfo> svs = ProjectionView::sideViews(scene, part);
    for (int i = 0; i < svs.size(); ++i) {
        const ProjectionView::SideViewInfo &sv = svs.at(i);
        if (sv.viewId != viewId)
            continue;
        fv = PlateView::FaceView();
        fv.viewId = sv.viewId;
        fv.kind = sv.kind;
        fv.center = sv.center;
        fv.u = sv.u;
        fv.n = sv.n;
        const QPointF a = sv.u * sv.rMax, b = sv.n * sv.rMax;
        fv.poly << sv.center - a - b << sv.center + a - b << sv.center + a + b << sv.center - a + b;
        if (rMax)
            *rMax = sv.rMax;
        return true;
    }
    return false;
}

// 회전체 측면도의 대칭선: 축 중심을 지나는 세로선(앞뒤 대칭 "z")·가로선(상하 대칭 "y")
QList<HalfView::Option> roundOptions(const PlateView::FaceView &fv)
{
    QList<HalfView::Option> out;
    for (int k = 0; k < 2; ++k) {
        HalfView::Option o;
        o.axis = k == 0 ? QStringLiteral("z") : QStringLiteral("y");
        o.p = fv.center;
        o.nrm = k == 0 ? fv.u : fv.n;
        o.dir = QPointF(-o.nrm.y(), o.nrm.x());
        o.vertical = std::fabs(o.nrm.x()) > std::fabs(o.nrm.y());
        const double c = 2.0 * dot2(o.p, o.nrm), nx = o.nrm.x(), ny = o.nrm.y();
        o.mirror = QTransform(1.0 - 2.0 * nx * nx, -2.0 * nx * ny, -2.0 * nx * ny, 1.0 - 2.0 * ny * ny, c * nx, c * ny);
        out << o;
    }
    return out;
}

// 반쪽 보기 중인 투상도 하나 (회전체 측면도, 2026-12-28 부터 판·합친 부품의 측면도·평면도도)
struct RoundHalf {
    QString part, viewId;
    HalfView::Cut cut;
    QPointF center;
    double rMax = 0.0;
    bool plate = false;                                 // 판(합친 부품)의 뷰 — center·rMax 대신 area
    QRectF area;                                        // 뷰가 차지하는 사각 (숨는 쪽까지 전체, 합친 회전체 포함)
    QList<QRectF> fronts;                               // 정면 도형들의 사각 — 비워 둔 반쪽 자리로 정면이 들어와도 건드리지 않게
};

bool faceViewOf(MyGraphicsScene *scene, const QString &plate, const QString &viewId, PlateView::FaceView &fv);   // 아래

// 부품 정면(판 윤곽, 회전체 단면과 축 반대쪽)이 차지하는 사각들
QList<QRectF> frontRects(MyGraphicsScene *scene)
{
    QList<QRectF> out;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        QRectF r;
        const QMap<QString, QVariant> &p = it.value().props;
        if (it.value().type == QLatin1String("MechExtrude")) {
            if (p.value(QStringLiteral("Standalone")).toBool())
                r = ExtrudeFeature::currentArea(scene, it.key()).boundingRect();
        } else if (HalfView::isRound(scene, it.key())) {
            QList<QPainterPath> paths;
            QPointF ref, a0;
            double ang = 0.0;
            QString name;
            if (RevolveProfile::partPaths(scene, it.key(), paths, ref))
                for (int i = 0; i < paths.size(); ++i)
                    r = r.united(paths.at(i).boundingRect());
            if (!r.isEmpty() && ProjectionView::partFrame(scene, it.key(), a0, ang, name)) {
                QTransform t;                           // 축에 대한 거울 (단면을 한쪽만 그린 회전체)
                t.translate(a0.x(), a0.y());
                t.rotate(ang);
                t.scale(1.0, -1.0);
                t.rotate(-ang);
                t.translate(-a0.x(), -a0.y());
                r = r.united(t.mapRect(r));
            }
        }
        if (!r.isEmpty())
            out << r.adjusted(-2.0, -2.0, 2.0, 2.0);
    }
    return out;
}

// 반쪽 보기 기록 하나를 풀기 (회전체 측면도 또는 판의 측면도·평면도). 반쪽 보기가 아니면 false
bool halfOf(MyGraphicsScene *scene, const QString &part, const QString &viewId, RoundHalf &r)
{
    r.part = part;
    r.viewId = viewId;
    PlateView::FaceView fv;
    if (HalfView::isRound(scene, part)) {
        if (!roundViewOf(scene, part, viewId, fv, &r.rMax) || !HalfView::cutOf(scene, part, viewId, r.cut))
            return false;
        r.center = fv.center;
        return true;
    }
    if (viewId.startsWith(QLatin1String("sect:")) || !HalfView::cutOf(scene, part, viewId, r.cut))
        return false;
    ExtrudeInfo ei;
    QPointF a0, ref;
    if (!faceViewOf(scene, part, viewId, fv) || !PlateView::frame(scene, part, ei, a0, ref))
        return false;
    r.plate = true;
    r.center = fv.center;
    r.area = fv.poly.boundingRect();
    // 뷰 사각은 판·돌기만 봄 → 합친 회전체의 자리까지
    const QList<ExtrudeInfo> rms = PartPlacement::revolveMembers(scene, part);
    for (int m = 0; m < rms.size(); ++m)
        for (int k = 0; k < rms.at(m).rings.size(); ++k)
            for (int i = 0; i < rms.at(m).rings.at(k).size(); ++i) {
                const QPointF q = rms.at(m).rings.at(k).at(i);
                const QPointF e0 = viewPoint(fv, a0, QVector3D(float(q.x()), float(q.y()), float(rms.at(m).x0)));
                const QPointF e1 = viewPoint(fv, a0, QVector3D(float(q.x()), float(q.y()), float(rms.at(m).x1)));
                r.area = r.area.united(QRectF(e0, e1).normalized());
            }
    return true;
}

QList<RoundHalf> roundHalves(MyGraphicsScene *scene)
{
    QList<RoundHalf> out;
    PartPlacement::CacheScope cache(scene);             // 판 모양 계산을 한 번만
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QString text = it.value().props.value(QStringLiteral("Views")).toString();
        if (!text.contains(QLatin1String("\"half\"")) ||
            (!HalfView::isRound(scene, it.key()) && !PlateView::isPlate(scene, it.key())))
            continue;
        const QJsonArray views = QJsonDocument::fromJson(text.toUtf8()).array();
        for (int i = 0; i < views.size(); ++i) {
            const QJsonObject v = views.at(i).toObject();
            if (!v.contains(QStringLiteral("half")) || v.value(QStringLiteral("concealed")).toBool())
                continue;
            RoundHalf r;
            if (halfOf(scene, it.key(), v.value(QStringLiteral("id")).toString(), r))
                out << r;
        }
    }
    return out;
}

// 측면도에 얹힌 사용자 선·원·호인가 (투상도 선·부품 원본 선·구멍·해칭·단면선 제외, 뷰 둘레 안에 통째로 든 것)
bool isRoundUserItem(const RoundHalf &r, const QGraphicsItem *gi)
{
    const CadItem *ci = dynamic_cast<const CadItem *>(gi);
    const MyEntity *en = ci ? ci->getEntityData() : nullptr;
    if (!en || (en->type() != EntityType::Line && en->type() != EntityType::Circle && en->type() != EntityType::Arc))
        return false;
    if (!gi->data(MECH_VIEW_ID).toString().isEmpty() || !gi->data(MECH_DATA_PART_ID).toString().isEmpty() ||
        !gi->data(HOLE_SECTION_GROUP_ID).toString().isEmpty())
        return false;
    if (!gi->isVisible() && !gi->data(MECH_CONCEALED_HOLE).toBool())
        return false;                                   // 사용자가 끈 레이어 등
    const QRectF b = gi->sceneTransform().map(ci->geometryPath()).boundingRect();
    if (r.plate) {
        // 다른 까닭(관통 파내기 등)으로 이미 숨긴 스케치는 사본도 필요 없음
        if (gi->data(MECH_CONCEALED_HOLE).toBool() && !gi->data(MECH_HALF_SKETCH).toBool() &&
            gi->data(HOLE_DATA_GROUP_ID).toString().isEmpty())
            return false;
        //   이미 반쪽 보기로 숨긴 선은 뷰를 정면 위로 옮겨도 계속 이 뷰의 선 (표시는 .cdb 에도 저장)
        const bool ours = gi->data(MECH_HALF_SKETCH).toBool() || gi->data(MECH_CONCEALED_HOLE).toBool();
        for (int i = 0; i < r.fronts.size() && !ours; ++i)
            if (r.fronts.at(i).contains(b.center()))
                return false;                           // 정면의 도형
        const double mx = r.area.width() * 0.075 + 8.0, my = r.area.height() * 0.075 + 8.0;
        return r.area.adjusted(-mx, -my, mx, my).contains(b.adjusted(-1e-6, -1e-6, 1e-6, 1e-6));
    }
    const double lim = r.rMax * 1.15 + 8.0;             // 중심선은 외형 밖으로 조금 나옴
    return QRectF(r.center.x() - lim, r.center.y() - lim, 2.0 * lim, 2.0 * lim)
        .contains(b.adjusted(-1e-6, -1e-6, 1e-6, 1e-6));
}

// 선·원·호의 대칭선 거리 범위 (남는 쪽 +)
void sideRange(const HalfView::Cut &cut, const QGraphicsItem *gi, double &lo, double &hi)
{
    const CadItem *ci = dynamic_cast<const CadItem *>(gi);
    const QPainterPath p = gi->sceneTransform().map(ci->geometryPath());
    lo = 1e300;
    hi = -1e300;
    const QList<QPolygonF> polys = p.toSubpathPolygons();
    for (int i = 0; i < polys.size(); ++i)
        for (int k = 0; k < polys.at(i).size(); ++k) {
            const double f = cut.f(polys.at(i).at(k));
            lo = std::min(lo, f);
            hi = std::max(hi, f);
        }
}

// 측면도에서 대신 숨길 사용자 선들. 중심선 레이어는 대칭선 너머 kCenterOver 까지는 그대로 둠
QList<QGraphicsItem *> roundCutItems(MyGraphicsScene *scene, const RoundHalf &half, const QString &centerLayer)
{
    QList<QGraphicsItem *> out;
    RoundHalf r = half;
    if (r.plate)
        r.fronts = frontRects(scene);
    QSet<QGraphicsItem *> sketch, section;
    OutlineKeep::hiddenItems(scene, sketch, section);   // 윤곽 남기기의 스케치는 이미 숨긴 것 — 사본도 필요 없음
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        QGraphicsItem *gi = items.at(i);
        if (!isRoundUserItem(r, gi) || sketch.contains(gi) || section.contains(gi))
            continue;
        double lo = 0.0, hi = 0.0;
        sideRange(r.cut, gi, lo, hi);
        const bool center = static_cast<CadItem *>(dynamic_cast<CadItem *>(gi))->layerName() == centerLayer;
        if (lo < -(center ? kCenterOver : 0.0) - 1e-3)
            out << gi;
    }
    return out;
}

bool faceViewOf(MyGraphicsScene *scene, const QString &plate, const QString &viewId, PlateView::FaceView &fv)
{
    if (HalfView::isRound(scene, plate))
        return roundViewOf(scene, plate, viewId, fv);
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
    if (isRound(scene, plate))
        return roundOptions(fv);                        // 회전체는 언제나 대칭 — 켜고 끌 대칭면이 없음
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
    // 회전체 측면도: 사용자가 얹은 선(피치원·구멍 중심선 등)은 사본을 만들어 아래에서 함께 자름 (원래 선은 숨김)
    //   판·합친 부품의 측면도·평면도도 같음 (2026-12-28, 사용자 보고: 직접 그린 피치원이 반쪽 보기에서 안 잘림)
    {
        RoundHalf r;
        if (halfOf(scene, plate, viewId, r)) {
            const QList<QGraphicsItem *> src = roundCutItems(scene, r, DrawingSettingsCommand::s_centerLineLayer);   // 숨길 선 고르기와 같은 조건
            for (int i = 0; i < src.size(); ++i) {
                CadItem *ci = dynamic_cast<CadItem *>(src.at(i));
                double lo = 0.0, hi = 0.0;
                sideRange(cut, src.at(i), lo, hi);
                if (hi <= kEps)
                    continue;                           // 통째로 숨는 쪽
                CadItem *copy = ci->clone();
                if (!copy)
                    continue;
                copy->copyColorFrom(ci); copy->setPen(ci->pen());
                copy->setData(HOLE_DATA_GROUP_ID, QVariant());
                copy->setData(MECH_CONCEALED_HOLE, QVariant());
                copy->setData(MECH_HALF_SKETCH, QVariant());
                copy->setData(MECH_HALF_COPY, true);
                copy->setVisible(true);
                addViewItem(ctx, scene, copy, ci->layerName(), viewId);
            }
        }
    }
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
                if (gi->data(MECH_HALF_COPY).toBool())
                    arc->setData(MECH_HALF_COPY, true);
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

QSet<const QGraphicsItem *> HalfView::concealedHoles(MyGraphicsScene *scene, const QString &plate,
                                                     QHash<const QGraphicsItem *, Cut> *clip)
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
        const double f = cuts.at(k).f(p), r = hi->holeData().outerRadius();
        if (clip && !ids.at(k).startsWith(QLatin1String("sect:")) && std::fabs(f) < r - kEps)
            clip->insert(hi, cuts.at(k));               // 대칭선에 걸침 → 남는 쪽 반만 (2026-12-28)
        else if (f < -kEps)
            out.insert(hi);
    }
    return out;
}

namespace {
// 점에서 고리들의 변까지 가장 가까운 거리
double ringDistance(const QList<QPolygonF> &rings, const QPointF &q)
{
    double best = 1e300;
    for (int r = 0; r < rings.size(); ++r)
        for (int k = 0; k < rings.at(r).size(); ++k) {
            const QPointF a = rings.at(r).at(k), d = rings.at(r).at((k + 1) % rings.at(r).size()) - a;
            const double l2 = dot2(d, d);
            const double t = l2 > 1e-12 ? std::max(0.0, std::min(1.0, dot2(q - a, d) / l2)) : 0.0;
            const QPointF e = q - (a + d * t);
            best = std::min(best, std::hypot(e.x(), e.y()));
        }
    return best;
}

// 회전체 측면도의 숨는 쪽 짝 없는 형상: 거울 자리에 같은 규격이 없는 구멍, 거울 모양이 없는 돌출·파내기(count)
void unpairedRound(MyGraphicsScene *scene, const QString &part, const QString &viewId, const HalfView::Cut &cut,
                   QList<HoleItem *> &holes, int &count)
{
    PlateView::FaceView fv;
    double rMax = 0.0;
    if (!roundViewOf(scene, part, viewId, fv, &rMax))
        return;
    QList<HoleItem *> all;
    QList<QPointF> at;
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        HoleItem *hi = dynamic_cast<HoleItem *>(items.at(i));
        if (!hi || (!hi->isVisible() && !hi->data(MECH_CONCEALED_HOLE).toBool()))
            continue;
        const QPointF p = hi->sceneTransform().map(hi->holeData().position.toPointF());
        if (QLineF(p, fv.center).length() > rMax + 1e-6)
            continue;
        all << hi;
        at << p;
    }
    for (int i = 0; i < all.size(); ++i) {
        if (cut.f(at.at(i)) >= -kEps)
            continue;
        const QPointF m = cut.opt.mirror.map(at.at(i));
        bool found = false;
        for (int k = 0; k < all.size() && !found; ++k)
            found = k != i && QLineF(at.at(k), m).length() < 0.05 &&
                    std::fabs(all.at(k)->holeData().diameter - all.at(i)->holeData().diameter) < 1e-3 &&
                    std::fabs(all.at(k)->holeData().outerRadius() - all.at(i)->holeData().outerRadius()) < 1e-3;
        if (!found)
            holes << all.at(i);
    }
    // 돌출·파내기: 숨는 쪽 꼭짓점의 거울 자리가 같은 종류·같은 축 구간의 윤곽 위에 있어야 짝 있음
    QList<ExtrudeInfo> exts;
    const QMap<QString, SymbolInfo> &syms = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = syms.constBegin(); it != syms.constEnd(); ++it) {
        ExtrudeInfo e;
        if (it.value().type == QLatin1String("MechExtrude") &&
            it.value().props.value(QStringLiteral("Host")).toString() == part && ExtrudeFeature::resolve(scene, it.key(), e))
            exts << e;
    }
    const double sz = fv.kind == ProjectionView::Left ? 1.0 : -1.0;
    for (int i = 0; i < exts.size(); ++i) {
        bool lonely = false;
        for (int r = 0; r < exts.at(i).rings.size() && !lonely; ++r)
            for (int k = 0; k < exts.at(i).rings.at(r).size() && !lonely; ++k) {
                const QPointF yz = exts.at(i).rings.at(r).at(k);
                const QPointF p = fv.center + fv.u * (sz * yz.y()) + fv.n * yz.x();
                if (cut.f(p) >= -0.05)
                    continue;
                const QPointF d = cut.opt.mirror.map(p) - fv.center;
                const QPointF q(dot2(d, fv.n), sz * dot2(d, fv.u));
                bool found = false;
                for (int g = 0; g < exts.size() && !found; ++g)
                    found = exts.at(g).cut == exts.at(i).cut && exts.at(g).keepInside == exts.at(i).keepInside &&
                            std::fabs(exts.at(g).x0 - exts.at(i).x0) < 1e-3 &&
                            std::fabs(exts.at(g).x1 - exts.at(i).x1) < 1e-3 && ringDistance(exts.at(g).rings, q) < 0.1;
                lonely = !found;
            }
        if (lonely)
            ++count;
    }
}
} // namespace

bool HalfView::isRound(MyGraphicsScene *scene, const QString &part)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(part))
        return false;
    const QString type = scene->symbolRegistry()->symbolInfo(part).type;
    return type == QLatin1String("MechRevolve") || type == QLatin1String("MechShaft");
}

void HalfView::roundHoles(MyGraphicsScene *scene, QSet<const QGraphicsItem *> &hidden,
                          QHash<const QGraphicsItem *, Cut> &clip)
{
    if (!scene)
        return;
    const QList<RoundHalf> hs = roundHalves(scene);
    if (hs.isEmpty())
        return;
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        const HoleItem *hi = dynamic_cast<const HoleItem *>(items.at(i));
        if (!hi)
            continue;
        const QPointF p = hi->sceneTransform().map(hi->holeData().position.toPointF());
        for (int k = 0; k < hs.size(); ++k) {
            if (hs.at(k).plate || QLineF(p, hs.at(k).center).length() > hs.at(k).rMax + 1e-6)
                continue;                               // 판의 구멍은 concealedHoles 가 정함
            const double f = hs.at(k).cut.f(p), r = hi->holeData().outerRadius();
            if (f <= -r + kEps)
                hidden.insert(hi);
            else if (f < r - kEps)
                clip.insert(hi, hs.at(k).cut);
            break;
        }
    }
}

QSet<QGraphicsItem *> HalfView::roundUserItems(MyGraphicsScene *scene)
{
    QSet<QGraphicsItem *> out;
    if (!scene)
        return out;
    const QList<RoundHalf> hs = roundHalves(scene);
    for (int k = 0; k < hs.size(); ++k) {
        const QList<QGraphicsItem *> cut = roundCutItems(scene, hs.at(k), DrawingSettingsCommand::s_centerLineLayer);
        for (int i = 0; i < cut.size(); ++i)
            out.insert(cut.at(i));
    }
    return out;
}

QSet<QGraphicsItem *> HalfView::userItemsOn(MyGraphicsScene *scene, const QString &part)
{
    QSet<QGraphicsItem *> out;
    if (!scene)
        return out;
    const QList<ProjectionView::SideViewInfo> svs = ProjectionView::sideViews(scene, part);
    if (svs.isEmpty())
        return out;
    QSet<QGraphicsItem *> sketch, section;
    OutlineKeep::hiddenItems(scene, sketch, section);
    const QList<QGraphicsItem *> items = scene->items();
    for (int k = 0; k < svs.size(); ++k) {
        RoundHalf r;
        r.center = svs.at(k).center;
        r.rMax = svs.at(k).rMax;
        for (int i = 0; i < items.size(); ++i) {
            QGraphicsItem *gi = items.at(i);
            // 가운데가 측면도 원 안에 있는 것만 — 옆에 있는 다른 도형은 건드리지 않음
            if (isRoundUserItem(r, gi) && gi->data(HOLE_DATA_GROUP_ID).toString().isEmpty() && !sketch.contains(gi) &&
                !section.contains(gi) && QLineF(gi->sceneBoundingRect().center(), r.center).length() <= r.rMax)
                out.insert(gi);
        }
    }
    return out;
}

QSet<QGraphicsItem *> HalfView::itemsOnPlateViews(MyGraphicsScene *scene, const QString &plate,
                                                  const QStringList &viewIds)
{
    QSet<QGraphicsItem *> out;
    if (!scene || viewIds.isEmpty())
        return out;
    const QList<QGraphicsItem *> items = scene->items();
    // 뷰마다 지금 그려진 선의 범위 (글자 제외), 반쪽 보기면 숨은 쪽까지
    QHash<QString, QRectF> areas;
    for (int i = 0; i < items.size(); ++i) {
        const QString tag = items.at(i)->data(MECH_VIEW_ID).toString();
        if (tag.isEmpty() || !viewIds.contains(tag))
            continue;
        const CadItem *ci = dynamic_cast<const CadItem *>(items.at(i));
        if (!ci || !ci->getEntityData() || ci->getEntityData()->type() == EntityType::Text)
            continue;
        const QRectF b = items.at(i)->sceneTransform().mapRect(ci->geometryPath().boundingRect());
        // 폭·높이 0 인 선도 합쳐지도록 네 끝값으로
        QRectF &a = areas[tag];
        if (a.isNull())
            a = b.adjusted(-1e-6, -1e-6, 1e-6, 1e-6);
        else
            a.setCoords(std::min(a.left(), b.left()), std::min(a.top(), b.top()), std::max(a.right(), b.right()),
                        std::max(a.bottom(), b.bottom()));
    }
    if (areas.isEmpty())
        return out;
    QSet<QGraphicsItem *> sketch, section;
    OutlineKeep::hiddenItems(scene, sketch, section);   // 윤곽 남기기의 스케치는 OutlineKeep::syncSketch 가 옮김
    RoundHalf r;
    r.plate = true;
    r.fronts = frontRects(scene);
    QSet<QString> gids;                                 // 옮길 구멍의 중심선 묶음
    for (QHash<QString, QRectF>::const_iterator a = areas.constBegin(); a != areas.constEnd(); ++a) {
        r.area = a.value();
        Cut cut;
        if (cutOf(scene, plate, a.key(), cut))
            r.area = r.area.united(cut.opt.mirror.mapRect(r.area));
        for (int i = 0; i < items.size(); ++i) {
            QGraphicsItem *gi = items.at(i);
            if (out.contains(gi) || sketch.contains(gi) || section.contains(gi))
                continue;
            if (const HoleItem *h = dynamic_cast<const HoleItem *>(gi)) {
                const QPointF c = gi->sceneTransform().map(h->holeData().position.toPointF());
                bool front = false;
                for (int f = 0; f < r.fronts.size() && !front; ++f)
                    front = r.fronts.at(f).contains(c);
                if (front || !r.area.contains(c))
                    continue;
                out.insert(gi);
                const QString g = gi->data(HOLE_DATA_GROUP_ID).toString();
                if (!g.isEmpty())
                    gids.insert(g);
                continue;
            }
            // 가운데가 뷰 안에 있는 것만 — 옆에 있는 다른 도형은 건드리지 않음
            if (gi->data(HOLE_DATA_GROUP_ID).toString().isEmpty() && isRoundUserItem(r, gi) &&
                r.area.contains(gi->sceneBoundingRect().center()))
                out.insert(gi);
        }
    }
    for (int i = 0; i < items.size() && !gids.isEmpty(); ++i)
        if (gids.contains(items.at(i)->data(HOLE_DATA_GROUP_ID).toString()) && dynamic_cast<CadItem *>(items.at(i)))
            out.insert(items.at(i));
    return out;
}

bool HalfView::hasRoundHalf(MyGraphicsScene *scene, const QString &part)
{
    if (!scene)
        return false;
    const QList<RoundHalf> hs = roundHalves(scene);
    for (int i = 0; i < hs.size(); ++i)
        if (part.isEmpty() || hs.at(i).part == part)
            return true;
    return false;
}

void HalfView::refreshMovedHoles(IAppContext *ctx, MyGraphicsScene *scene, const QSet<QGraphicsItem *> &moved,
                                 const QStringList &wholeViewIds, const QPointF &delta)
{
    if (!ctx || !scene)
        return;
    const QList<RoundHalf> hs = roundHalves(scene);
    QStringList parts;
    for (int k = 0; k < hs.size(); ++k) {
        if (wholeViewIds.contains(hs.at(k).viewId) || parts.contains(hs.at(k).part))
            continue;                                   // 뷰째 옮겼으면 구멍과 대칭선의 관계는 그대로
        for (QSet<QGraphicsItem *>::const_iterator it = moved.constBegin(); it != moved.constEnd(); ++it) {
            const HoleItem *hi = dynamic_cast<const HoleItem *>(*it);
            if (!hi)
                continue;
            const QPointF p = hi->sceneTransform().map(hi->holeData().position.toPointF());
            const bool in = hs.at(k).plate ? hs.at(k).area.contains(p) || hs.at(k).area.contains(p - delta)
                                           : QLineF(p, hs.at(k).center).length() <= hs.at(k).rMax ||
                                                 QLineF(p - delta, hs.at(k).center).length() <= hs.at(k).rMax;
            if (in) {
                parts << hs.at(k).part;
                break;
            }
        }
    }
    for (int i = 0; i < parts.size(); ++i)
        ProjectionView::regeneratePart(ctx, scene, parts.at(i));
}

QSet<QGraphicsItem *> HalfView::hiddenOf(MyGraphicsScene *scene, const QStringList &viewIds, bool erase)
{
    QSet<QGraphicsItem *> go;
    if (!scene || viewIds.isEmpty())
        return go;
    PartPlacement::CacheScope cache(scene);             // 읽기만 — 판 모양·구멍 계산을 한 번만 (ERASE 지연, 2026-12-30)
    const QList<RoundHalf> hs = roundHalves(scene);
    if (hs.isEmpty())
        return go;
    QSet<const QGraphicsItem *> hidden;
    QHash<const QGraphicsItem *, Cut> clip;
    roundHoles(scene, hidden, clip);
    const QList<QGraphicsItem *> items = scene->items();
    for (int k = 0; k < hs.size(); ++k) {
        if (!viewIds.contains(hs.at(k).viewId))
            continue;
        const QList<QGraphicsItem *> lines = roundCutItems(scene, hs.at(k), DrawingSettingsCommand::s_centerLineLayer);
        if (hs.at(k).plate) {
            QSet<QString> gids;                         // 이 뷰에서 숨은 구멍들의 묶음 (중심선도 같은 묶음)
            const QSet<const QGraphicsItem *> plateHidden = concealedHoles(scene, hs.at(k).part);
            const QList<PlateHole> phs = PlateView::holes(scene, hs.at(k).part);
            for (int h = 0; h < phs.size(); ++h) {
                if (phs.at(h).viewId != hs.at(k).viewId || !plateHidden.contains(phs.at(h).item) ||
                    !phs.at(h).item->data(MECH_CONCEALED_HOLE).toBool())
                    continue;
                gids.insert(phs.at(h).item->data(HOLE_DATA_GROUP_ID).toString());
                if (erase)
                    go.insert(const_cast<QGraphicsItem *>(static_cast<const QGraphicsItem *>(phs.at(h).item)));
            }
            gids.remove(QString());
            for (int i = 0; i < lines.size(); ++i)
                if (erase || !gids.contains(lines.at(i)->data(HOLE_DATA_GROUP_ID).toString()))
                    go.insert(lines.at(i));
            continue;
        }
        for (int i = 0; i < lines.size(); ++i)
            go.insert(lines.at(i));
        for (int i = 0; i < items.size(); ++i) {
            const HoleItem *hi = dynamic_cast<const HoleItem *>(items.at(i));
            if (hi && hidden.contains(hi) &&
                QLineF(hi->sceneTransform().map(hi->holeData().position.toPointF()), hs.at(k).center).length() <=
                    hs.at(k).rMax + 1e-6)
                go.insert(items.at(i));
        }
    }
    return go;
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
    if (isRound(scene, plate)) {
        unpairedRound(scene, plate, viewId, cut, holes, rCount);
        return;
    }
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
        if (gi->data(MECH_VIEW_ID).toString() != viewId || gi->data(MECH_EXTRUDE_ID).toString().isEmpty() ||
            ViewEdits::isAdded(gi))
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
        if (!found && PartSymmetry::partners(scene, arcs.at(i).rec.section(QLatin1Char('@'), 0, 0)).isEmpty())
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
    // ①-2 회전체·축의 측면도 원 안 (2026-12-27). 반쪽 보기면 남긴 쪽만
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (!isRound(scene, it.key()))
            continue;
        const QList<ProjectionView::SideViewInfo> svs = ProjectionView::sideViews(scene, it.key());
        for (int i = 0; i < svs.size(); ++i) {
            if (svs.at(i).concealed || QLineF(pos, svs.at(i).center).length() > svs.at(i).rMax + tol)
                continue;
            Cut cut;
            if (cutOf(scene, it.key(), svs.at(i).viewId, cut) && cut.f(pos) < -tol)
                continue;
            plate = it.key();
            return roundViewOf(scene, plate, svs.at(i).viewId, fv);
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
    QAction *lineHide = nullptr, *lineShow = nullptr;   // 숨은선 숨기기·보이기 (2026-12-28)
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
    const bool round = HalfView::isRound(scene, m.plate);
    if ((round || !PartSymmetry::planesOf(scene, m.plate).any()) && !PlateView::plateAt(scene, pos, true).isEmpty())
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
        ProjectionView::addHiddenLineActions(menu, scene, m.viewPart, m.viewId, m.lineHide, m.lineShow);
        m.hideView = menu.addAction(tr("투상도 숨기기"));
    } else if (!sect && !rec.isEmpty()) {
        m.viewPart = m.plate;
        m.viewId = m.fv.viewId;
        menu.addSeparator();
        ProjectionView::addHiddenLineActions(menu, scene, m.viewPart, m.viewId, m.lineHide, m.lineShow);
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
    if (chosen->data().isValid()) {                     // 편집한 선 원래대로 (2026-12-29)
        cache.reset();
        if (ViewEdits::execAction(ctx, scene, chosen))
            return true;
    }
    if (hideView && chosen == hideView) {
        cache.reset();                                  // 도면을 바꾸기 전에 캐시를 끝냄 (set 과 같은 규칙)
        ProjectionView::hideViewFromMenu(ctx, scene, viewPart, viewId);
        return true;
    }
    if (chosen == vm.lineHide || chosen == vm.lineShow) {
        cache.reset();
        ProjectionView::setHiddenLinesFromMenu(ctx, scene, viewPart, viewId, chosen == vm.lineShow);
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
                parts << (isRound(scene, plate) ? tr("돌출·파내기 %1개") : tr("모서리 R %1개")).arg(rCount);
            QMessageBox box(QApplication::activeWindow());
            box.setWindowTitle(tr("반쪽 보기"));
            box.setIcon(QMessageBox::Warning);
            box.setText(tr("숨는 쪽에 짝 없는 형상이 있어 반쪽으로 그리면 보이지 않습니다: %1.").arg(parts.join(QStringLiteral(", "))) +
                        (rCount > 0 && !isRound(scene, plate) ? tr("\n모서리 R 짝은 남는 쪽에서 R 을 다시 넣어 만드세요.") : QString()));
            QPushButton *bPair = nullptr;
            if (!lonelyHoles.isEmpty() && !isRound(scene, plate))   // 짝 만들기는 판의 대칭 편집 기능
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
