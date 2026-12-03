#include "cylinderpart.h"

#include "abstracttool.h"
#include "cadcommands.h"
#include "caditem.h"
#include "drawingsettingscommand.h"
#include "entityfactory.h"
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

#include <QGraphicsItem>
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

// 원기둥 선 그리기. 반환 = 해칭(단면 표시일 때, 없으면 nullptr). made = 그린 도형 모두
QGraphicsItem *drawCylinder(IAppContext *ctx, MyGraphicsScene *scene, const CylinderParams &p, const Frame &f,
                            QList<QGraphicsItem *> &made)
{
    EntityFactory *ef = ctx->entityFactory();
    QString body = QStringLiteral("Default");
    if (ctx->layerManager() && ctx->layerManager()->getCurrentLayer())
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
                         QString *error)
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
    const QMap<QString, QVariant> pr = scene->symbolRegistry()->symbolInfo(uuid).props;
    QPointF a0(pr.value(QStringLiteral("CylAx")).toDouble(), pr.value(QStringLiteral("CylAy")).toDouble());
    // 방향을 바꾸면 축 시작점은 그대로 두고 돌림 (가로 왼쪽 끝 ↔ 세로 아래 끝)
    QUndoStack *undo = ctx->undoStack();
    if (undo)
        undo->beginMacro(QStringLiteral("원기둥 고치기"));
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
    QGraphicsItem *hatch = drawCylinder(ctx, scene, p, f, made);
    const QString got = registerCylinder(ctx, scene, p, f, hatch, made, uuid, error);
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
