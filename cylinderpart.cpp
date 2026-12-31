#include "cylinderpart.h"

#include "abstracttool.h"
#include "sectionmirrorlinks.h"
#include "cadcommands.h"
#include "caditem.h"
#include "commanddock.h"
#include "drawingsettingscommand.h"
#include "entityfactory.h"
#include "extrudefeature.h"
#include "hatchitem.h"
#include "iappcontext.h"
#include "layer.h"
#include "layermanager.h"
#include "mechpartdata.h"
#include "mygraphicsscene.h"
#include "myvector.h"
#include "partplacement.h"
#include "projectionview.h"
#include "revolveprofile.h"
#include "scenesymbolregistry.h"
#include "tooldefaults.h"

#include <QCursor>
#include <QGraphicsItem>
#include <QGraphicsView>
#include <QHash>
#include <QMenu>
#include <QTransform>
#include <QUndoStack>
#include <algorithm>
#include <cmath>
#include <vector>

namespace {

// 축 좌표계: x = 축 방향(u), y = 축에서 떨어진 쪽(n). 가로 = (+X, +Y), 세로 = (+Y, −X) — 세로의 "위쪽" = 왼쪽
struct Frame {
    QPointF a0;
    QPointF u;
    QPointF n;
    QPointF at(double x, double y) const { return a0 + u * x + n * y; }
};

Frame frameOf(const QPointF &a0, bool vertical)
{
    Frame f;
    f.a0 = a0;
    f.u = vertical ? QPointF(0.0, 1.0) : QPointF(1.0, 0.0);
    f.n = vertical ? QPointF(-1.0, 0.0) : QPointF(0.0, 1.0);
    return f;
}

// 축 좌표의 바깥 외형 꼭짓점 (모따기 포함, 반시계)
QList<QPointF> outlineLocal(const CylinderParams &p)
{
    const double r = p.d * 0.5, L = p.l, c = p.c;
    QList<QPointF> pts;
    if (c > 1e-9) {
        pts << QPointF(c, -r) << QPointF(L - c, -r) << QPointF(L, -(r - c)) << QPointF(L, r - c) << QPointF(L - c, r)
            << QPointF(c, r) << QPointF(0.0, r - c) << QPointF(0.0, -(r - c));
    } else {
        pts << QPointF(0.0, -r) << QPointF(L, -r) << QPointF(L, r) << QPointF(0.0, r);
    }
    return pts;
}

// 축 위쪽 반 단면 (축 좌표) — 영역 방식 등록 모양
QPolygonF upperHalfLocal(const CylinderParams &p)
{
    const double r = p.d * 0.5, L = p.l, c = p.c;
    QPolygonF g;
    g << QPointF(0.0, 0.0) << QPointF(L, 0.0);
    if (c > 1e-9)
        g << QPointF(L, r - c) << QPointF(L - c, r) << QPointF(c, r) << QPointF(0.0, r - c);
    else
        g << QPointF(L, r) << QPointF(0.0, r);
    return g;
}

// 도형 하나를 도면에 넣음: 레이어·부품 태그·undo
void addItem(IAppContext *ctx, MyGraphicsScene *scene, QGraphicsItem *item, const QString &layer, const QString &uuidTag,
             QList<QGraphicsItem *> *made)
{
    if (!item)
        return;
    if (CadItem *ci = dynamic_cast<CadItem *>(item))
        ci->setLayerName(layer);
    if (!uuidTag.isEmpty())
        item->setData(MECH_DATA_PART_ID, uuidTag);
    item->setParentItem(scene->getLayerRoot(layer));
    if (item->scene() == scene)
        scene->removeItem(item);
    if (ctx->undoStack())
        ctx->undoStack()->push(new AddEntityCommand(scene, item));
    else
        scene->addItem(item);
    if (made)
        *made << item;
}

// 레이어 이름이 있는가
bool hasLayer(IAppContext *ctx, const QString &name)
{
    return !name.isEmpty() && ctx->layerManager() && ctx->layerManager()->getLayer(name);
}

// 축 좌표 → 도면 좌표 변환 (x' = a0 + u·x + n·y)
QTransform frameTransform(const Frame &f)
{
    return QTransform(f.u.x(), f.u.y(), f.n.x(), f.n.y(), f.a0.x(), f.a0.y());
}

// 구멍 토막(도면 좌표) → 축 좌표 사각 합 (x0~x1 × −r~r). 원기둥 하우징은 가로뿐이라 축 방향 = +X
//   L = 원기둥 길이 — 끝면(0 / L)에 닿는 토막은 원기둥 밖으로 1mm 늘린다 (2026-12-05).
//   토막 끝이 끝면과 정확히 같은 x 면 부동소수점 오차로 끝면에 폭 0 조각이 남아
//   위·아래 단면을 잇는 선(3D 에서는 구멍을 막는 면)이 생기기 때문.
QPainterPath localBorePath(const QList<PlacedBore> &bores, const QPointF &a0, double L)
{
    const double endTol = 1e-3;     // 끝면에 닿았다고 보는 거리
    const double endExt = 1.0;      // 끝면 밖으로 늘리는 길이
    QPainterPath out;
    for (int i = 0; i < bores.size(); ++i) {
        double x0 = bores.at(i).x0 - a0.x();
        double x1 = bores.at(i).x1 - a0.x();
        if (x0 <= endTol)
            x0 = std::min(x0, -endExt);
        if (x1 >= L - endTol)
            x1 = std::max(x1, L + endExt);
        QPainterPath r;
        r.addRect(QRectF(QPointF(x0, -bores.at(i).r), QPointF(x1, bores.at(i).r)));
        out = out.isEmpty() ? r : out.united(r);
    }
    return out.simplified();
}

// 바깥 외형(축 좌표, 모따기 포함) 경로
QPainterPath localOutlinePath(const CylinderParams &p)
{
    const QList<QPointF> loc = outlineLocal(p);
    QPolygonF g;
    for (int i = 0; i < loc.size(); ++i)
        g << loc.at(i);
    QPainterPath path;
    path.addPolygon(g);
    path.closeSubpath();
    return path;
}

// 축 좌표 x 에서 구멍 반지름 (그 x 를 덮는 토막 중 가장 큰 것, 없으면 0)
double boreRadiusAtLocal(const QList<PlacedBore> &bores, const QPointF &a0, double x)
{
    double r = 0.0;
    for (int i = 0; i < bores.size(); ++i)
        if (x >= bores.at(i).x0 - a0.x() - 1e-9 && x <= bores.at(i).x1 - a0.x() + 1e-9)
            r = std::max(r, bores.at(i).r);
    return r;
}

// 원기둥 선 그리기. 반환 = 해칭(단면 표시일 때, 없으면 nullptr). made = 그린 도형 모두
//   bores = 원기둥 하우징 구멍 토막 (도면 좌표, 2026-12-05) — 단면 표시에서만: 해칭에서 구멍 자리를 빼고,
//   외형은 재료 둘레(구멍 벽 선 포함, 구멍 입구의 끝면 선은 끊김)를 닫힌 폴리선으로 — 판 하우징 단면 외형과 같은 모습
// 선분을 inside 안 · outside 밖인 구간만 그림 (짧은 토막으로 나눠 가운데 점으로 판단)
void addClippedLine(IAppContext *ctx, MyGraphicsScene *scene, const QLineF &l, const QPen &pen, const QString &layer,
                    QList<QGraphicsItem *> &made, const QPainterPath &inside, const QPainterPath &outside)
{
    const int n = 64;
    int runStart = -1;
    for (int k = 0; k <= n; ++k) {
        bool ok = false;
        if (k < n) {
            const QPointF m = l.pointAt((k + 0.5) / n);
            ok = inside.contains(m) && (outside.isEmpty() || !outside.contains(m));
        }
        if (ok && runStart < 0)
            runStart = k;
        if (!ok && runStart >= 0) {
            const QLineF seg(l.pointAt(double(runStart) / n), l.pointAt(double(k) / n));
            if (seg.length() > 1e-6)
                addItem(ctx, scene, ctx->entityFactory()->createLine(seg, pen), layer, QString(), &made);
            runStart = -1;
        }
    }
}

// 판 배치 모양 (도면 좌표) — CylinderPart::plateShapes 의 결과 묶음
struct PlateCut {
    QPainterPath add;      // 합친 판 (재료)
    QPainterPath sub;      // 뺀 판 (홈)
    QPainterPath cover;    // 합치기 전 판 (단면을 가림)
    bool isEmpty() const { return add.isEmpty() && sub.isEmpty() && cover.isEmpty(); }
};

QGraphicsItem *drawCylinder(IAppContext *ctx, MyGraphicsScene *scene, const CylinderParams &p, const Frame &f,
                            QList<QGraphicsItem *> &made, const QList<PlacedBore> &bores = QList<PlacedBore>(),
                            const PlateCut &plates = PlateCut(), const QString &bodyHint = QString())
{
    EntityFactory *ef = ctx->entityFactory();
    // 외형선 레이어: 다시 그리기면 이전 외형선 레이어(bodyHint), 처음 만들 때는 현재 레이어
    //   (2026-12-06 사용자 보고: 단면 정면도를 다시 그리면 현재 레이어(Default)로 바뀌었음)
    QString body = QStringLiteral("Default");
    if (hasLayer(ctx, bodyHint))
        body = bodyHint;
    else if (ctx->layerManager() && ctx->layerManager()->getCurrentLayer())
        body = ctx->layerManager()->getCurrentLayer()->name();
    const QString center = hasLayer(ctx, DrawingSettingsCommand::s_centerLineLayer) ? DrawingSettingsCommand::s_centerLineLayer
                                                                                     : body;
    QString hatchLayer = ToolDefaults("Hatch", scene).getString(QStringLiteral("Layer"), QString());
    if (!hasLayer(ctx, hatchLayer))
        hatchLayer = body;
    const QPen bodyPen = AbstractTool::layerPenFor(ctx, body);
    const QPen centerPen = AbstractTool::layerPenFor(ctx, center);
    const QPen hatchPen = AbstractTool::layerPenFor(ctx, hatchLayer);
    const double r = p.d * 0.5, L = p.l, c = p.c;

    // ⓪ 단면 + 하우징 구멍 / 판 배치: 재료 = (외형 − 구멍) ∪ 합친 판 − 뺀 판, 보이는 단면 = 재료 − 앞을 가린 판
    //   (구멍이 관통하면 위·아래 두 조각) — 도면 좌표로 계산
    if (p.section && (!bores.isEmpty() || !plates.isEmpty())) {
        const QTransform tf = frameTransform(f);
        QPainterPath material = tf.map(localOutlinePath(p).subtracted(localBorePath(bores, f.a0, L)).simplified());
        if (!plates.add.isEmpty())
            material = material.united(plates.add);
        if (!plates.sub.isEmpty())
            material = material.subtracted(plates.sub);
        material = material.simplified();
        QPainterPath visible = plates.cover.isEmpty() ? material : material.subtracted(plates.cover).simplified();
        if (visible.isEmpty())
            visible = material;                         // 판이 단면을 모두 가림 — 등록용 해칭은 남김
        if (visible.isEmpty())
            visible = tf.map(localOutlinePath(p));
        const QList<QPolygonF> polys = visible.toSubpathPolygons();
        for (int k = 0; k < polys.size(); ++k) {
            QPolygonF g = polys.at(k);
            if (g.size() > 1 && QLineF(g.first(), g.last()).length() < 1e-9)
                g.removeLast();                         // 닫힘점 중복 없음
            if (g.size() < 3)
                continue;
            std::vector<MyVector> pts;
            for (int i = 0; i < g.size(); ++i)
                pts.push_back(MyVector(g.at(i).x(), g.at(i).y()));
            addItem(ctx, scene, ef->createPolyline(pts, true, bodyPen), body, QString(), &made);
        }
        // 축 위·아래 거울상의 마주보는 꼭짓점 잇기 — 하우징 구멍 입구·턱·끝의 원 모서리 (2026-12-07, 사용자 요청)
        {
            const QList<QLineF> links = SectionMirrorLinks::links(visible, f.a0, f.u);
            for (int i = 0; i < links.size(); ++i)
                addItem(ctx, scene, ef->createLine(links.at(i), bodyPen), body, QString(), &made);
        }
        // 모따기 선: 재료가 있는 부분만 (구멍 반지름 밖 ~ 바깥 반지름), 판이 가린 곳·합친 판 속은 빼고
        if (c > 1e-9) {
            const double xs[2] = {c, L - c};
            for (int s = 0; s < 2; ++s) {
                const double rb = boreRadiusAtLocal(bores, f.a0, xs[s]);
                if (rb >= r - 1e-9)
                    continue;
                addClippedLine(ctx, scene, QLineF(f.at(xs[s], rb), f.at(xs[s], r)), bodyPen, body, made, visible, plates.add);
                addClippedLine(ctx, scene, QLineF(f.at(xs[s], -r), f.at(xs[s], -rb)), bodyPen, body, made, visible,
                               plates.add);
            }
        }
        const double ext = std::max(2.0, L * 0.05);
        addItem(ctx, scene, ef->createLine(QLineF(f.at(-ext, 0.0), f.at(L + ext, 0.0)), centerPen), center, QString(), &made);
        const double hatchScale = ToolDefaults("Hatch", scene).getDouble("Scale", 1.0);
        QGraphicsItem *h = ef->createHatch(visible, QStringLiteral("ANSI31"), hatchScale, 0.0, hatchPen);
        addItem(ctx, scene, h, hatchLayer, QString(), &made);
        return h;
    }

    // ① 바깥 외형 (닫힌 폴리선)
    const QList<QPointF> loc = outlineLocal(p);
    std::vector<MyVector> pts;
    QPainterPath outline;
    for (int i = 0; i < loc.size(); ++i) {
        const QPointF q = f.at(loc.at(i).x(), loc.at(i).y());
        pts.push_back(MyVector(q.x(), q.y()));
        if (i == 0)
            outline.moveTo(q);
        else
            outline.lineTo(q);
    }
    outline.closeSubpath();
    addItem(ctx, scene, ef->createPolyline(pts, true, bodyPen), body, QString(), &made);
    // ② 모따기 선 (양 끝 모따기 시작 자리의 가로선 — 정면에서 보이는 모따기 모서리)
    if (c > 1e-9) {
        addItem(ctx, scene, ef->createLine(QLineF(f.at(c, -r), f.at(c, r)), bodyPen), body, QString(), &made);
        addItem(ctx, scene, ef->createLine(QLineF(f.at(L - c, -r), f.at(L - c, r)), bodyPen), body, QString(), &made);
    }
    // ③ 중심선 (양 끝으로 조금 내밈)
    const double ext = std::max(2.0, L * 0.05);
    addItem(ctx, scene, ef->createLine(QLineF(f.at(-ext, 0.0), f.at(L + ext, 0.0)), centerPen), center, QString(), &made);
    // ④ 단면 표시면 전체 외형 해칭
    if (!p.section)
        return nullptr;
    const double hatchScale = ToolDefaults("Hatch", scene).getDouble("Scale", 1.0);
    QGraphicsItem *h = ef->createHatch(outline, QStringLiteral("ANSI31"), hatchScale, 0.0, hatchPen);
    addItem(ctx, scene, h, hatchLayer, QString(), &made);
    return h;
}

// 그린 원기둥을 회전체로 등록 (새로 / existing 고치기) + 원기둥 props + 부품 태그. 반환 = UUID
QString registerCylinder(IAppContext *ctx, MyGraphicsScene *scene, const CylinderParams &p, const Frame &f,
                         QGraphicsItem *hatch, const QList<QGraphicsItem *> &made, const QString &existing,
                         QString *error, const QString &boreSig = QString())
{
    QUndoStack *undo = ctx->undoStack();
    const QPointF a1 = f.at(p.l, 0.0);
    QMap<QString, QString> fits;
    if (!p.fit.trimmed().isEmpty())
        fits.insert(RevolveCylinder::keyFor(false, p.d), p.fit.trimmed());
    QString uuid;
    if (hatch) {
        uuid = RevolveProfile::registerRevolve(scene, undo, QList<QGraphicsItem *>{hatch}, f.a0, a1, p.name, fits,
                                               RevolveProfile::SideAuto, existing, error);
    } else {
        // 영역 방식: 축 위쪽 반 공간 (모따기 선이 공간을 나누므로 고른 점은 왼쪽 모따기·가운데·오른쪽 모따기)
        const double r = p.d * 0.5, L = p.l, c = p.c;
        QList<QPointF> picks;
        picks << f.at(L * 0.5, r * 0.5);
        if (c > 1e-9) {
            const double yy = (r - c * 0.5) * 0.5;
            picks << f.at(c * 0.5, yy) << f.at(L - c * 0.5, yy);
        }
        QPolygonF half;
        const QPolygonF hl = upperHalfLocal(p);
        for (int i = 0; i < hl.size(); ++i)
            half << f.at(hl.at(i).x(), hl.at(i).y());
        QPainterPath region;
        region.addPolygon(half);
        region.closeSubpath();
        QRectF box;
        for (int i = 0; i < made.size(); ++i) {
            const CadItem *ci = dynamic_cast<const CadItem *>(made.at(i));
            if (!ci)
                continue;
            const QRectF b = made.at(i)->sceneTransform().map(ci->geometryPath()).boundingRect();
            box = box.isNull() ? b : box.united(b);
        }
        box.adjust(-1.0, -1.0, 1.0, 1.0);
        uuid = RevolveProfile::registerRevolveArea(scene, undo, box, picks, region, f.a0, a1, p.name, fits,
                                                   RevolveProfile::SideAuto, existing, error);
    }
    if (uuid.isEmpty())
        return uuid;
    // 원기둥 값 (속성 도크 편집·다시 그리기용)
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const SymbolInfo oldInfo = reg->symbolInfo(uuid);
    SymbolInfo info = oldInfo;
    info.props[QStringLiteral("Cylinder")] = true;
    info.props[QStringLiteral("CylD")] = p.d;
    info.props[QStringLiteral("CylL")] = p.l;
    info.props[QStringLiteral("CylC")] = p.c;
    info.props[QStringLiteral("CylFit")] = p.fit.trimmed();
    info.props[QStringLiteral("CylView")] = p.section ? QStringLiteral("section") : QStringLiteral("outline");
    info.props[QStringLiteral("CylVertical")] = p.vertical;
    info.props[QStringLiteral("CylAx")] = f.a0.x();
    info.props[QStringLiteral("CylAy")] = f.a0.y();
    info.props.remove(QStringLiteral("Mirror"));        // 전체 외형을 그렸으므로 미러 단면 없음
    // 그린 하우징 구멍 (2026-12-05) — PartPlacement::refreshHousings 가 지금 계산과 비교해 바뀌면 다시 그림
    if (boreSig.isEmpty())
        info.props.remove(QStringLiteral("CylBores"));
    else
        info.props[QStringLiteral("CylBores")] = boreSig;
    if (undo)
        undo->push(new UpdateRegistryCommand(reg, uuid, oldInfo, info));
    else
        reg->registerSymbol(uuid, info);
    // 그린 선 모두에 부품 태그 (등록 함수가 해칭 외의 태그를 떼므로 등록 뒤에 붙임)
    for (int i = 0; i < made.size(); ++i)
        made.at(i)->setData(MECH_DATA_PART_ID, uuid);
    return uuid;
}

} // namespace

QString CylinderPart::validate(const CylinderParams &p)
{
    if (!(p.d > 1e-6))
        return QStringLiteral("지름은 0 보다 커야 합니다.");
    if (!(p.l > 1e-6))
        return QStringLiteral("길이는 0 보다 커야 합니다.");
    if (p.c < 0.0)
        return QStringLiteral("모따기는 0 이상이어야 합니다.");
    if (p.c >= p.d * 0.5 - 1e-6 || p.c >= p.l * 0.5 - 1e-6)
        return QStringLiteral("모따기는 반지름과 길이의 반보다 작아야 합니다.");
    return QString();
}

QString CylinderPart::create(IAppContext *ctx, MyGraphicsScene *scene, const CylinderParams &p, const QPointF &a0,
                             QString *error)
{
    const QString why = validate(p);
    if (!ctx || !scene || !ctx->entityFactory() || !why.isEmpty()) {
        if (error)
            *error = why.isEmpty() ? QStringLiteral("도면이 없습니다.") : why;
        return QString();
    }
    QUndoStack *undo = ctx->undoStack();
    if (undo)
        undo->beginMacro(QStringLiteral("원기둥 만들기"));
    const Frame f = frameOf(a0, p.vertical);
    QList<QGraphicsItem *> made;
    QGraphicsItem *hatch = drawCylinder(ctx, scene, p, f, made);
    const QString uuid = registerCylinder(ctx, scene, p, f, hatch, made, QString(), error);
    if (undo)
        undo->endMacro();
    if (uuid.isEmpty() && undo)
        undo->undo();                                   // 등록 실패 — 그린 선도 거둬 들임
    return uuid;
}

bool CylinderPart::update(IAppContext *ctx, MyGraphicsScene *scene, const QString &uuid, const CylinderParams &p,
                          QString *error)
{
    const QString why = validate(p);
    if (!ctx || !scene || !isCylinder(scene, uuid) || !why.isEmpty()) {
        if (error)
            *error = why.isEmpty() ? QStringLiteral("원기둥 부품이 아닙니다.") : why;
        return false;
    }
    const CylinderParams old = paramsOf(scene, uuid);
    // 지금 축 시작점 (MOVE 로 옮겼으면 옮긴 자리 — 예전엔 CylAx/CylAy 를 써서 옮긴 원기둥을 고치면 원래 자리로 돌아갔음)
    //   옛 선을 지우기 전에 읽어야 함 (선에서 기준점을 찾음)
    const QPointF a0 = axisStart(scene, uuid);
    // 원기둥 하우징 구멍 (새 값 기준, 2026-12-05)
    const QList<PlacedBore> bores = PartPlacement::cylinderHousingBores(scene, uuid, &p, &a0);
    // 판 배치 (덮음·합침·뺌, 2026-12-05) — 단면·가로 원기둥만
    PlateCut plates;
    QString plateSig;
    if (p.section && !p.vertical)
        plateShapes(scene, uuid, p, a0, plates.add, plates.sub, plates.cover, &plateSig);
    // 방향을 바꾸면 축 시작점은 그대로 두고 돌림 (가로 왼쪽 끝 ↔ 세로 아래 끝)
    QUndoStack *undo = ctx->undoStack();
    if (undo)
        undo->beginMacro(QStringLiteral("원기둥 고치기"));
    // 옛 선의 외형선 레이어 (해칭·중심선 레이어 제외, 가장 많이 쓰인 것) — 다시 그려도 같은 레이어로
    QString prevBody;
    {
        QHash<QString, int> votes;
        const QList<QGraphicsItem *> olds = scene->items();
        for (int i = 0; i < olds.size(); ++i) {
            if (olds.at(i)->data(MECH_DATA_PART_ID).toString() != uuid || dynamic_cast<HatchItem *>(olds.at(i)))
                continue;
            const CadItem *ci = dynamic_cast<const CadItem *>(olds.at(i));
            // 설정에 중심선 레이어를 안 정했으면 기본 이름("중심선")으로 그려져 있음 — 그것도 뺀다
            //   (안 빼면 외형선 1개 : 중심선 1개로 비겨, 다시 그릴 때 외형·해칭이 중심선 레이어로 바뀌곤 했음)
            if (!ci || ci->layerName().isEmpty() || ci->layerName() == DrawingSettingsCommand::s_centerLineLayer ||
                ci->layerName() == QStringLiteral("중심선"))
                continue;
            ++votes[ci->layerName()];
        }
        int best = 0;
        for (QHash<QString, int>::const_iterator v = votes.constBegin(); v != votes.constEnd(); ++v)
            if (v.value() > best || (v.value() == best && v.key() < prevBody)) {   // 비기면 이름순 (QHash 순서는 실행마다 다름)
                best = v.value();
                prevBody = v.key();
            }
    }
    // 옛 선·해칭 지우기 (이 부품 태그가 붙은 도형)
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        if (items.at(i)->data(MECH_DATA_PART_ID).toString() != uuid || !dynamic_cast<CadItem *>(items.at(i)))
            continue;
        if (undo)
            undo->push(new RemoveEntityCommand(scene, items.at(i)));
        else
            scene->removeItem(items.at(i));
    }
    Q_UNUSED(old);
    const Frame f = frameOf(a0, p.vertical);
    QList<QGraphicsItem *> made;
    QGraphicsItem *hatch = drawCylinder(ctx, scene, p, f, made, bores, plates, prevBody);
    const QString sig = plateSig.isEmpty() ? boreSignature(bores) : boreSignature(bores) + QLatin1Char('|') + plateSig;
    const QString got = registerCylinder(ctx, scene, p, f, hatch, made, uuid, error, sig);
    if (!got.isEmpty())
        refreshAfterChange(ctx, scene, uuid);
    if (undo)
        undo->endMacro();
    if (got.isEmpty() && undo)
        undo->undo();
    return !got.isEmpty();
}

bool CylinderPart::isCylinder(MyGraphicsScene *scene, const QString &uuid)
{
    return scene && scene->symbolRegistry()->hasSymbol(uuid) &&
           scene->symbolRegistry()->symbolInfo(uuid).type == QLatin1String("MechRevolve") &&
           scene->symbolRegistry()->symbolInfo(uuid).props.value(QStringLiteral("Cylinder")).toBool();
}

CylinderParams CylinderPart::paramsOf(MyGraphicsScene *scene, const QString &uuid)
{
    CylinderParams p;
    if (!scene || !scene->symbolRegistry()->hasSymbol(uuid))
        return p;
    const QMap<QString, QVariant> pr = scene->symbolRegistry()->symbolInfo(uuid).props;
    p.name = pr.value(QStringLiteral("Name"), p.name).toString();
    p.d = pr.value(QStringLiteral("CylD"), p.d).toDouble();
    p.l = pr.value(QStringLiteral("CylL"), p.l).toDouble();
    p.c = pr.value(QStringLiteral("CylC"), p.c).toDouble();
    p.fit = pr.value(QStringLiteral("CylFit")).toString();
    p.section = pr.value(QStringLiteral("CylView")).toString() == QLatin1String("section");
    p.vertical = pr.value(QStringLiteral("CylVertical")).toBool();
    return p;
}

QPainterPath CylinderPart::ghostPath(const CylinderParams &p)
{
    const Frame f = frameOf(QPointF(0.0, 0.0), p.vertical);
    QPainterPath path;
    const QList<QPointF> loc = outlineLocal(p);
    for (int i = 0; i < loc.size(); ++i) {
        const QPointF q = f.at(loc.at(i).x(), loc.at(i).y());
        if (i == 0)
            path.moveTo(q);
        else
            path.lineTo(q);
    }
    path.closeSubpath();
    const double ext = std::max(2.0, p.l * 0.05);
    path.moveTo(f.at(-ext, 0.0));
    path.lineTo(f.at(p.l + ext, 0.0));
    return path;
}

QPointF CylinderPart::baseOffset(const CylinderParams &p, int base)
{
    const Frame f = frameOf(QPointF(0.0, 0.0), p.vertical);
    const double x = base == 1 ? p.l * 0.5 : (base == 2 ? p.l : 0.0);
    return f.at(x, 0.0);
}

void CylinderPart::refreshAfterChange(IAppContext *ctx, MyGraphicsScene *scene, const QString &uuid)
{
    if (!ctx || !scene)
        return;
    ProjectionView::regeneratePart(ctx, scene, uuid);   // 이 부품의 측면도·평면도
    // 이 부품을 놓은 배치 선 + 하우징 구멍 (지름이 바뀌면 구멍도)
    const QStringList ids = PartPlacement::placements(scene);
    bool any = false;
    for (int i = 0; i < ids.size(); ++i)
        if (scene->symbolRegistry()->symbolInfo(ids.at(i)).props.value(QStringLiteral("Source")).toString() == uuid) {
            PartPlacement::redraw(ctx, scene, ids.at(i));
            any = true;
        }
    if (any)
        PartPlacement::refreshHousings(ctx, scene, true);
}

// ── 오른쪽 클릭 메뉴 ──────────────────────────────────────────────────────

QString CylinderPart::cylinderAt(MyGraphicsScene *scene, const QPointF &pos)
{
    if (!scene)
        return QString();
    // 클릭 여유 = 화면 5 픽셀 (선 위를 눌러도 잡히게)
    double scale = 1.0;
    if (!scene->views().isEmpty())
        scale = std::max(1e-9, std::fabs(scene->views().first()->transform().m11()));
    const double tol = 5.0 / scale;
    QString best;
    double bestArea = 0.0;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechRevolve") || !it.value().props.value(QStringLiteral("Cylinder")).toBool())
            continue;
        const CylinderParams p = paramsOf(scene, it.key());
        const QPointF a0(it.value().props.value(QStringLiteral("CylAx")).toDouble(),
                         it.value().props.value(QStringLiteral("CylAy")).toDouble());
        // 외곽 상자 = 축 시작점에서 축 방향 L, 축에서 양쪽 r (세로면 축 = +Y, 위쪽 = −X)
        const Frame f = frameOf(a0, p.vertical);
        const QPointF c0 = f.at(0.0, -p.d * 0.5), c1 = f.at(p.l, p.d * 0.5);
        const QRectF box = QRectF(c0, c1).normalized().adjusted(-tol, -tol, tol, tol);
        if (!box.contains(pos))
            continue;
        const double area = box.width() * box.height();
        if (best.isEmpty() || area < bestArea) {        // 겹치면 작은 원기둥 (위에 놓인 핀 등)
            best = it.key();
            bestArea = area;
        }
    }
    return best;
}

bool CylinderPart::setSection(IAppContext *ctx, MyGraphicsScene *scene, const QString &uuid, bool on)
{
    if (!isCylinder(scene, uuid))
        return false;
    CylinderParams p = paramsOf(scene, uuid);
    if (p.section == on)
        return true;                                    // 이미 그 표시
    // 판 배치를 합친 원기둥은 단면에서만 합친 모양을 그림 — 외형선으로 바꾸기 전에 합치기를 풀게 함 (2026-12-05)
    if (!on && !mergedPlates(scene, uuid).isEmpty()) {
        if (ctx && ctx->commandDock())
            ctx->commandDock()->logMessage(
                QObject::tr("'%1' 에 합친 판 배치가 있어 외형선으로 바꿀 수 없습니다 — 먼저 오른쪽 클릭 [합치기 풀기].").arg(p.name),
                CommandDock::Warning);
        return false;
    }
    p.section = on;
    QString err;
    const bool ok = update(ctx, scene, uuid, p, &err);  // 다시 그리기 + 재등록(영역 ↔ 해칭 방식) + 투상도·배치 선
    if (ctx && ctx->commandDock()) {
        if (!ok)
            ctx->commandDock()->logMessage(err, CommandDock::Warning);
        else
            ctx->commandDock()->logMessage(
                on ? QObject::tr("'%1' 을(를) 정면 단면(해칭)으로 바꿨습니다 — 배치 선도 함께 바뀝니다 (되돌리기 Ctrl+Z).").arg(p.name)
                   : QObject::tr("'%1' 을(를) 외형선(해칭 없음)으로 바꿨습니다 — 배치 선도 함께 바뀝니다 (되돌리기 Ctrl+Z).").arg(p.name),
                CommandDock::Info);
    }
    return ok;
}

bool CylinderPart::execContextMenu(IAppContext *ctx, MyGraphicsScene *scene, const QPointF &pos)
{
    const QString id = cylinderAt(scene, pos);
    if (id.isEmpty())
        return false;
    const CylinderParams p = paramsOf(scene, id);
    QMenu menu;
    menu.addSection(scene->symbolRegistry()->symbolInfo(id).name);
    // 판 메뉴와 같은 이름·같은 체크 방식: 켜면 단면(전체 외형 해칭), 끄면 외형선(축처럼 해칭 없음 + 모따기 선)
    QAction *frontSec = menu.addAction(QObject::tr("정면 단면으로 보기 (해칭)"));
    frontSec->setCheckable(true);
    frontSec->setChecked(p.section);
    // 판 배치를 합친(뺀) 원기둥이면 [합치기 풀기] (판 합치기 메뉴와 같은 이름, 2026-12-05)
    QAction *split = nullptr;
    const QStringList merged = mergedPlates(scene, id);
    if (!merged.isEmpty()) {
        menu.addSeparator();
        split = menu.addAction(QObject::tr("합치기 풀기 (판 배치 %1개)").arg(merged.size()));
    }
    QAction *chosen = menu.exec(QCursor::pos());
    if (split && chosen == split)
        unmergePlates(ctx, scene, id);
    else if (chosen == frontSec)
        setSection(ctx, scene, id, frontSec->isChecked());
    return true;                                        // 메뉴를 닫음 — 다른 메뉴는 띄우지 않음
}

// ── 원기둥 하우징 ─────────────────────────────────────────────────────────

QPointF CylinderPart::axisStart(MyGraphicsScene *scene, const QString &uuid)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(uuid))
        return QPointF();
    const QMap<QString, QVariant> pr = scene->symbolRegistry()->symbolInfo(uuid).props;
    // 등록 ox/oy = 축 시작점. 선(해칭)이 옮겨졌으면 기준점 이동량만큼 (MechModel3D::revolveSection 과 같은 계산)
    QList<QPainterPath> paths;
    QPointF ref;
    if (RevolveProfile::partPaths(scene, uuid, paths, ref) && pr.contains(QStringLiteral("refX")))
        return QPointF(pr.value(QStringLiteral("ox")).toDouble() + ref.x() - pr.value(QStringLiteral("refX")).toDouble(),
                       pr.value(QStringLiteral("oy")).toDouble() + ref.y() - pr.value(QStringLiteral("refY")).toDouble());
    return QPointF(pr.value(QStringLiteral("CylAx")).toDouble(), pr.value(QStringLiteral("CylAy")).toDouble());
}

QString CylinderPart::boreSignature(const QList<PlacedBore> &bores)
{
    QStringList parts;
    for (int i = 0; i < bores.size(); ++i)
        parts << QStringLiteral("%1,%2,%3,%4")
                     .arg(qRound64(bores.at(i).x0 * 1e4))
                     .arg(qRound64(bores.at(i).x1 * 1e4))
                     .arg(qRound64(bores.at(i).y * 1e4))
                     .arg(qRound64(bores.at(i).r * 1e4));
    // "b2:" = 그리기 방식 판 (2026-12-05 끝면 폭 0 조각 수정) — 옛 방식으로 저장된 도면은 서명이 달라
    //   다음 하우징 갱신(배치 이동·재생성)에서 다시 그려진다
    return parts.isEmpty() ? QString() : QStringLiteral("b2:") + parts.join(QLatin1Char(';'));
}

bool CylinderPart::sectionLoops(MyGraphicsScene *scene, const QString &uuid, const QPointF &origin,
                                QList<RevolveLoop> &loops)
{
    if (!isCylinder(scene, uuid))
        return false;
    const CylinderParams p = paramsOf(scene, uuid);
    if (!validate(p).isEmpty())
        return false;
    // 축 좌표 (x = 0~L, y = 축에서 떨어진 거리) 의 전체 외형 − 하우징 구멍 → 위쪽 반 고리
    QPainterPath material = localOutlinePath(p);
    const QList<PlacedBore> bores = PartPlacement::cylinderHousingBores(scene, uuid, &p, &origin);
    if (!bores.isEmpty())
        material = material.subtracted(localBorePath(bores, origin, p.l));
    material = material.simplified();
    const QList<RevolveLoop> got =
        RevolveProfile::sectionLoops(QList<QPainterPath>{material}, QPointF(0.0, 0.0), QPointF(100.0, 0.0),
                                     RevolveProfile::SideAuto);
    if (got.isEmpty())
        return false;
    loops = got;
    return true;
}

// ── 판 배치와 단면 원기둥 (2026-12-05) ────────────────────────────────────────

void CylinderPart::plateShapes(MyGraphicsScene *scene, const QString &uuid, const CylinderParams &p, const QPointF &a0,
                               QPainterPath &add, QPainterPath &sub, QPainterPath &cover, QString *sig)
{
    add = QPainterPath();
    sub = QPainterPath();
    cover = QPainterPath();
    if (sig)
        sig->clear();
    if (!scene || p.vertical)
        return;
    const double r = p.d * 0.5;
    const QRectF box(QPointF(a0.x(), a0.y() - r), QPointF(a0.x() + p.l, a0.y() + r));   // 원기둥 정면 상자
    const double tol = 1e-6;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    QStringList parts;
    const QStringList ids = PartPlacement::placements(scene);
    for (int i = 0; i < ids.size(); ++i) {
        const QMap<QString, QVariant> &pr = reg->symbolInfo(ids.at(i)).props;
        if (pr.value(QStringLiteral("Source")).toString() == uuid)
            continue;                                   // 이 원기둥 자신의 배치 (하우징은 배치가 없지만 안전하게)
        if (!pr.value(QStringLiteral("BoolInto")).toString().isEmpty() || PartPlacement::isHidden(scene, ids.at(i)))
            continue;                                   // 다른 판에 합친 배치 · 숨긴 배치
        if (!PartPlacement::isPrism(scene, pr.value(QStringLiteral("Source")).toString())) {
            // 회전체 배치(원기둥·축·베어링·커버, 2026-12-05 사용자 보고: 원기둥 배치 안쪽 해칭이 남음):
            //   같은 축선·Z 0 이면 하우징 구멍(cylinderHousingBores)이 처리하므로 건너뛰고,
            //   축선이 다르거나 깊이가 다른 배치가 절단면 앞으로 나와 있으면 판처럼 단면을 가림
            const double zc = PartPlacement::placementZ(scene, ids.at(i));
            const double oy = pr.value(QStringLiteral("oy")).toDouble();
            if (std::fabs(oy - a0.y()) <= 1e-3 && std::fabs(zc) <= 1e-3)
                continue;
            const QPainterPath rshape = PartPlacement::placedShape(scene, ids.at(i));
            if (rshape.isEmpty() || !rshape.boundingRect().intersects(box))
                continue;
            double rz0 = 0.0, rz1 = 0.0;
            if (!PartPlacement::placedZRange(scene, ids.at(i), rz0, rz1) || rz1 <= tol)
                continue;                               // 절단면 뒤에만 있음 — 단면에 가려 안 보임
            cover = cover.isEmpty() ? rshape : cover.united(rshape);
            const QRectF rb = rshape.boundingRect();
            parts << QStringLiteral("%1:1:%2,%3,%4,%5:%6,%7")
                         .arg(ids.at(i).left(8))
                         .arg(qRound64(rb.left() * 1e4))
                         .arg(qRound64(rb.top() * 1e4))
                         .arg(qRound64(rb.width() * 1e4))
                         .arg(qRound64(rb.height() * 1e4))
                         .arg(qRound64(rz0 * 1e4))
                         .arg(qRound64(rz1 * 1e4));
            continue;
        }
        int op = 0;
        const QString cyl = PartPlacement::cylinderTargetOf(scene, ids.at(i), &op);
        if (!cyl.isEmpty() && cyl != uuid)
            continue;                                   // 다른 원기둥에 합친 판
        const QPainterPath shape = PartPlacement::placedShape(scene, ids.at(i));
        if (shape.isEmpty() || !shape.boundingRect().intersects(box))
            continue;
        double z0 = 0.0, z1 = 0.0;
        if (!PartPlacement::placedZRange(scene, ids.at(i), z0, z1))
            continue;
        const bool crosses = z0 < -tol && z1 > tol;     // 절단면(Z 0)을 지나는가
        int kind = 0;                                   // 1 = 가림, 2 = 합침(재료), 3 = 뺌(홈)
        if (cyl.isEmpty()) {
            if (z1 > tol)
                kind = 1;                               // 절단면 앞으로 나온 판이 단면을 가림 (뒤에만 있으면 안 보임)
        } else if (op == ExtrudeFeature::BoolSubtract) {
            if (crosses)
                kind = 3;
        } else if (crosses) {
            kind = 2;                                   // 절단면 앞쪽 판은 원기둥과 함께 잘려 나감
        }
        if (kind == 0 && cyl.isEmpty())
            continue;
        if (kind == 0)
            kind = 4;                                   // 단면에는 안 보이지만 합친 판 — 바뀌면 투상도를 다시 그려야 함
        if (kind != 4) {
            QPainterPath &dst = kind == 1 ? cover : (kind == 2 ? add : sub);
            dst = dst.isEmpty() ? shape : dst.united(shape);
        }
        const QRectF b = shape.boundingRect();
        parts << QStringLiteral("%1:%2:%3,%4,%5,%6:%7,%8")
                     .arg(ids.at(i).left(8))
                     .arg(kind)
                     .arg(qRound64(b.left() * 1e4))
                     .arg(qRound64(b.top() * 1e4))
                     .arg(qRound64(b.width() * 1e4))
                     .arg(qRound64(b.height() * 1e4))
                     .arg(qRound64(z0 * 1e4))
                     .arg(qRound64(z1 * 1e4));
    }
    if (sig)
        *sig = parts.join(QLatin1Char(';'));
}

QString CylinderPart::housingSignature(MyGraphicsScene *scene, const QString &uuid)
{
    if (!isCylinder(scene, uuid))
        return QString();
    const CylinderParams p = paramsOf(scene, uuid);
    const QPointF a0 = axisStart(scene, uuid);
    QString sig = boreSignature(PartPlacement::cylinderHousingBores(scene, uuid, &p, &a0));
    if (p.section && !p.vertical) {
        QPainterPath add, sub, cover;
        QString ps;
        plateShapes(scene, uuid, p, a0, add, sub, cover, &ps);
        if (!ps.isEmpty())
            sig += QLatin1Char('|') + ps;
    }
    return sig;
}

QStringList CylinderPart::mergedPlates(MyGraphicsScene *scene, const QString &uuid)
{
    QStringList out;
    if (!scene || uuid.isEmpty())
        return out;
    const QStringList ids = PartPlacement::placements(scene);
    for (int i = 0; i < ids.size(); ++i)
        if (PartPlacement::cylinderTargetOf(scene, ids.at(i)) == uuid)
            out << ids.at(i);
    return out;
}

int CylinderPart::unmergePlates(IAppContext *ctx, MyGraphicsScene *scene, const QString &uuid)
{
    const QStringList ids = mergedPlates(scene, uuid);
    if (!ctx || ids.isEmpty())
        return 0;
    QUndoStack *undo = ctx->undoStack();
    if (undo)
        undo->beginMacro(QObject::tr("부품 합치기 풀기"));
    for (int i = 0; i < ids.size(); ++i)
        PartPlacement::setCylinderBool(ctx, scene, ids.at(i), QString(), 0, false);
    if (undo)
        undo->endMacro();
    if (ctx->commandDock())
        ctx->commandDock()->logMessage(QObject::tr("판 배치 %1개를 원기둥에서 풀었습니다.").arg(ids.size()), CommandDock::Info);
    return int(ids.size());
}
