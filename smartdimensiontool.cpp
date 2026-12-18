#include "smartdimensiontool.h"

#include "arcitem.h"
#include "autodimensioner.h"
#include "cadcommands.h"
#include "circleitem.h"
#include "commanddock.h"
#include "entityfactory.h"
#include "iappcontext.h"
#include "layer.h"
#include "layermanager.h"
#include "lineitem.h"
#include "mygraphicsscene.h"
#include "mymath.h"
#include "mypolyline.h"
#include "polylineitem.h"
#include "snapmanager.h"

#include <QGraphicsView>
#include <QKeyEvent>
#include <QLineF>
#include <QPainterPath>
#include <QUndoStack>
#include <QtMath>
#include <cmath>
#include <memory>

namespace {

double dot(const QPointF &a, const QPointF &b) { return a.x() * b.x() + a.y() * b.y(); }
double cross(const QPointF &a, const QPointF &b) { return a.x() * b.y() - a.y() * b.x(); }
double len(const QPointF &a) { return std::hypot(a.x(), a.y()); }
QPointF unit(const QPointF &a)
{
    const double l = len(a);
    return l > 1e-12 ? a / l : QPointF(1.0, 0.0);
}

// 선 위의 가장 가까운 점 (선분 범위로 자름)
QPointF closestOnSegment(const QPointF &a, const QPointF &b, const QPointF &p)
{
    const QPointF d = b - a;
    const double l2 = dot(d, d);
    if (l2 < 1e-18) return a;
    double t = dot(p - a, d) / l2;
    t = std::max(0.0, std::min(1.0, t));
    return a + d * t;
}

// 무한 직선 위로 투영
QPointF projectOnLine(const QPointF &a, const QPointF &b, const QPointF &p)
{
    const QPointF d = b - a;
    const double l2 = dot(d, d);
    if (l2 < 1e-18) return a;
    return a + d * (dot(p - a, d) / l2);
}

// 객체 위를 찍어도 "점"으로 볼 스냅 (끝점·중심·교점). 중점·사분점·수직점은 객체 선택이 우선
bool isPointSnapType(SnapType t)
{
    return t == SnapType::Endpoint || t == SnapType::Center || t == SnapType::Intersection;
}

} // namespace

SmartDimensionTool::SmartDimensionTool(QObject *parent) : AbstractTool(parent) {}

SmartDimensionTool::~SmartDimensionTool()
{
    if (m_scene) m_scene->clearOverlay();
}

void SmartDimensionTool::activate(MyGraphicsScene *scene)
{
    if (m_scene == scene) return;
    AbstractTool::activate(scene);
    IAppContext *ctx = getContext();
    if (ctx && ctx->commandDock()) {
        ctx->commandDock()->setToolActive(true);
        ctx->commandDock()->logMessage("DIM", CommandDock::Command);
    }
    resetToFirst();
}

void SmartDimensionTool::deactivate()
{
    if (m_scene) m_scene->clearOverlay();
    IAppContext *ctx = getContext();
    if (ctx && ctx->commandDock()) ctx->commandDock()->setToolActive(false);
    AbstractTool::deactivate();
}

void SmartDimensionTool::prompt(const QString &text, const QStringList &options)
{
    IAppContext *ctx = getContext();
    if (ctx && ctx->commandDock()) ctx->commandDock()->showInteractivePrompt(text, options);
}

void SmartDimensionTool::promptFirst()
{
    prompt(tr(" 치수 넣을 객체(선·원·호) 선택, 끝점 지정, 또는 빈 곳을 찍어 영역 자동 치수 <종료: 엔터> : "));
}

void SmartDimensionTool::resetToFirst()
{
    m_state = WaitFirst;
    m_mode = ModeAuto;
    m_first = Pick();
    m_fromLine = false;
    m_data = MyDimension();
    if (m_scene) m_scene->clearOverlay();
    promptFirst();
}

QPointF SmartDimensionTool::snapped(const QPointF &pos, const QPointF &base, bool *isPointSnap)
{
    IAppContext *ctx = getContext();
    if (isPointSnap) *isPointSnap = false;
    if (!ctx || !ctx->snapManager() || !m_scene) return pos;
    const SnapManager::SnapResult r = ctx->snapManager()->snapPoint(pos, m_scene, base);
    if (isPointSnap) {
        // 원 테두리를 찍어도 중심 스냅이 잡히므로, 스냅 점이 찍은 자리 바로 옆일 때만 "점"으로 본다
        double tol = 8.0;
        if (!m_scene->views().isEmpty()) {
            const double sc = std::fabs(m_scene->views().constFirst()->viewportTransform().m11());
            if (sc > 1e-9) tol = 8.0 / sc;
        }
        *isPointSnap = isPointSnapType(r.type) && QLineF(r.snappedPos, pos).length() <= tol;
    }
    return r.snappedPos;
}

bool SmartDimensionTool::segmentOfPolyline(const QGraphicsItem *item, const QPointF &pos, Pick &out)
{
    const PolylineItem *pl = dynamic_cast<const PolylineItem *>(item);
    if (!pl) return false;
    const MyPolyline poly = pl->getPolyline();
    const size_t n = poly.segmentCount();
    if (n == 0) return false;
    size_t best = 0;
    double bestDist = 1e300;
    for (size_t i = 0; i < n; ++i) {
        double d = 0.0;
        poly.segmentProject(i, MyVector(pos), d);
        if (d < bestDist) {
            bestDist = d;
            best = i;
        }
    }
    const MyVector v1 = poly.segmentPoint(best, 0.0);
    const MyVector v2 = poly.segmentPoint(best, 1.0);
    MyVector c;
    double r = 0.0, s0 = 0.0, sw = 0.0;
    if (MyPolyline::bulgeArc(v1, v2, poly.segmentBulge(best), c, r, s0, sw)) {
        out.kind = Pick::Arc;
        out.center = c.toPointF();
        out.r = r;
    } else {
        out.kind = Pick::Segment;
        out.a = v1.toPointF();
        out.b = v2.toPointF();
    }
    return true;
}

SmartDimensionTool::Pick SmartDimensionTool::pickAt(const QPointF &pos)
{
    Pick pk;
    bool pointSnap = false;
    pk.p = snapped(pos, QPointF(), &pointSnap);
    if (pointSnap) {                       // 끝점·중점·중심·교점 … → 점
        pk.kind = Pick::Point;
        return pk;
    }
    QGraphicsItem *it = itemAtPos(pos);
    pk.item = it;
    if (!it) {                             // 빈 곳 → 영역 지정
        pk.kind = Pick::Point;
        pk.empty = true;
        pk.p = pos;
        return pk;
    }
    if (LineItem *li = dynamic_cast<LineItem *>(it)) {
        const MyLine l = li->getLine();
        pk.kind = Pick::Segment;
        pk.a = l.start.toPointF();
        pk.b = l.end.toPointF();
    } else if (CircleItem *ci = dynamic_cast<CircleItem *>(it)) {
        pk.kind = Pick::Circle;
        pk.center = ci->getCircle().center.toPointF();
        pk.r = ci->getCircle().radius;
    } else if (ArcItem *ai = dynamic_cast<ArcItem *>(it)) {
        pk.kind = Pick::Arc;
        pk.center = ai->getArc().center.toPointF();
        pk.r = ai->getArc().radius;
    } else if (!segmentOfPolyline(it, pos, pk)) {
        pk.kind = Pick::Point;            // 빈 곳(또는 치수를 낼 수 없는 객체) → 점
        pk.item = nullptr;
    }
    if (pk.kind == Pick::Segment && QLineF(pk.a, pk.b).length() < 1e-9) pk.kind = Pick::Point;
    return pk;
}

void SmartDimensionTool::mousePress(QPointF pos, Qt::MouseButton button)
{
    if (!m_scene) return;
    if (button == Qt::RightButton) {
        if (m_state == WaitFirst) onCancel();
        else resetToFirst();
        return;
    }
    if (button != Qt::LeftButton) return;

    switch (m_state) {
    case WaitFirst: {
        const Pick pk = pickAt(pos);
        m_first = pk;
        if (pk.kind == Pick::Segment) {
            startLinear(pk.a, pk.b, true);
        } else if (pk.kind == Pick::Circle || pk.kind == Pick::Arc) {
            startRadial(pk);
        } else if (pk.empty) {
            m_winStart = pos;
            m_state = WaitWindowCorner;
            prompt(tr(" 영역 반대쪽 모서리 지정 (왼→오른쪽: 완전히 든 객체, 오른→왼쪽: 걸친 객체까지) : "));
        } else {
            m_state = WaitSecondPoint;
            prompt(tr(" 두번째 점 지정 : "));
        }
        break;
    }
    case WaitWindowCorner:
        runAuto(pos);
        resetToFirst();
        break;
    case WaitSecondPoint: {
        const QPointF p2 = snapped(pos, m_first.p);
        if (QLineF(m_first.p, p2).length() < 1e-9) return;
        startLinear(m_first.p, p2, false);
        break;
    }
    case PlaceLinear: {
        if (m_fromLine) {
            // 다른 선을 찍으면 각도 / 두 선 사이 거리로 바꾼다
            bool pointSnap = false;
            snapped(pos, QPointF(), &pointSnap);
            if (!pointSnap) {
                Pick second;
                QGraphicsItem *it = itemAtPos(pos);
                if (it && it != m_first.item) {
                    if (LineItem *li = dynamic_cast<LineItem *>(it)) {
                        second.kind = Pick::Segment;
                        second.a = li->getLine().start.toPointF();
                        second.b = li->getLine().end.toPointF();
                        second.item = it;
                    } else {
                        segmentOfPolyline(it, pos, second);
                        second.item = it;
                    }
                    if (second.kind == Pick::Segment && startFromTwoLines(second)) {
                        m_cursor = pos;
                        updatePreview();
                        return;
                    }
                }
            }
        }
        updateLinear(snapped(pos, m_la));
        commit();
        resetToFirst();
        break;
    }
    case PlaceRadial:
        m_data.dimLine = MyVector(pos);
        commit();
        resetToFirst();
        break;
    case PlaceAngular:
        updateAngular(snapped(pos, m_vertex));
        commit();
        resetToFirst();
        break;
    }
}

void SmartDimensionTool::startLinear(const QPointF &a, const QPointF &b, bool fromLine)
{
    m_la = a;
    m_lb = b;
    m_fromLine = fromLine;
    m_mode = ModeAuto;
    m_data = MyDimension();
    m_data.dimensionType = DimensionType::Linear;
    m_data.start = MyVector(a);
    m_data.end = MyVector(b);
    m_state = PlaceLinear;
    if (fromLine)
        prompt(tr(" 치수선 위치 지정 또는 다른 선 선택(각도·거리) [수평(H)/수직(V)/정렬(A)] : "),
               QStringList() << "h" << "v" << "a");
    else
        prompt(tr(" 치수선 위치 지정 [수평(H)/수직(V)/정렬(A)] : "), QStringList() << "h" << "v" << "a");
    updateLinear(m_cursor);
    updatePreview();
}

void SmartDimensionTool::startRadial(const Pick &pk)
{
    m_data = MyDimension();
    const bool circle = (pk.kind == Pick::Circle);
    m_data.dimensionType = circle ? DimensionType::Diametric : DimensionType::Radial;
    m_data.isFullCircle = circle;
    m_data.start = MyVector(pk.center);
    m_data.end = MyVector(pk.center + QPointF(pk.r, 0.0));
    m_data.dimLine = MyVector(m_cursor);
    m_state = PlaceRadial;
    prompt(circle ? tr(" 치수선 위치 지정 [반지름(R)/지름(D)]<지름> : ")
                  : tr(" 치수선 위치 지정 [반지름(R)/지름(D)]<반지름> : "),
           QStringList() << "r" << "d");
    updatePreview();
}

bool SmartDimensionTool::startFromTwoLines(const Pick &second)
{
    const QPointF a1 = m_first.a, b1 = m_first.b;
    const QPointF a2 = second.a, b2 = second.b;
    const QPointF d1 = b1 - a1, d2 = b2 - a2;
    const double c = cross(unit(d1), unit(d2));
    if (std::fabs(c) < 1e-6) {
        // 평행 → 두 선 사이 거리: 첫 선을 찍은 자리에서 둘째 선으로 수직
        const QPointF p = closestOnSegment(a1, b1, m_first.p);
        const QPointF q = projectOnLine(a2, b2, p);
        if (QLineF(p, q).length() < 1e-9) return false;   // 한 직선 위
        startLinear(p, q, false);
        m_mode = ModeAligned;
        IAppContext *ctx = getContext();
        if (ctx && ctx->commandDock())
            ctx->commandDock()->logMessage(tr("평행한 두 선 → 사이 거리"), CommandDock::Command);
        return true;
    }
    // 각도: 꼭짓점 = 두 직선의 교점
    const double t = cross(a2 - a1, d2) / cross(d1, d2);
    m_vertex = a1 + d1 * t;
    m_u1 = unit(d1);
    m_u2 = unit(d2);
    m_len1 = std::max(QLineF(m_vertex, a1).length(), QLineF(m_vertex, b1).length());
    m_len2 = std::max(QLineF(m_vertex, a2).length(), QLineF(m_vertex, b2).length());
    m_data = MyDimension();
    m_data.dimensionType = DimensionType::Angular;
    m_data.start = MyVector(m_vertex);
    m_state = PlaceAngular;
    prompt(tr(" 각도 치수선 위치 지정 (커서 쪽 각도) : "));
    updateAngular(m_cursor);
    return true;
}

void SmartDimensionTool::updateLinear(const QPointF &cursor)
{
    m_data.start = MyVector(m_la);
    m_data.end = MyVector(m_lb);
    m_data.dimLine = MyVector(cursor);
    LinearMode mode = m_mode;
    if (mode == ModeAuto) {
        // 두 점이 이루는 상자 기준: 위·아래로 벗어나면 수평, 좌·우로 벗어나면 수직,
        //   모서리 쪽(둘 다 벗어남)이나 상자 안이면 정렬 (기울어진 선에 수직으로 끌면 정렬)
        const QPointF d = m_lb - m_la;
        const bool axisAligned = std::fabs(d.x()) < 1e-9 || std::fabs(d.y()) < 1e-9;
        const double ox = std::max(std::max(std::min(m_la.x(), m_lb.x()) - cursor.x(),
                                            cursor.x() - std::max(m_la.x(), m_lb.x())), 0.0);
        const double oy = std::max(std::max(std::min(m_la.y(), m_lb.y()) - cursor.y(),
                                            cursor.y() - std::max(m_la.y(), m_lb.y())), 0.0);
        if (axisAligned) {
            const double ang = MyMath::linearDimAngle(m_data.start, m_data.end, MyVector(cursor));
            mode = (ang > 45.0) ? ModeVertical : ModeHorizontal;
        } else if (oy > 0.0 && ox <= 0.0) {
            mode = ModeHorizontal;
        } else if (ox > 0.0 && oy <= 0.0) {
            mode = ModeVertical;
        } else {
            mode = ModeAligned;
        }
    }
    if (mode == ModeAligned) {
        m_data.useFixedAngle = false;
    } else {
        m_data.useFixedAngle = true;
        m_data.fixedAngle = (mode == ModeVertical) ? 90.0 : 0.0;
    }
}

void SmartDimensionTool::updateAngular(const QPointF &cursor)
{
    // 커서가 들어 있는 쪽(180° 미만 부채꼴)의 두 반직선을 고른다
    const QPointF c = cursor - m_vertex;
    QPointF r1 = m_u1, r2 = m_u2;
    const double s1[4] = {1.0, 1.0, -1.0, -1.0};
    const double s2[4] = {1.0, -1.0, 1.0, -1.0};
    for (int k = 0; k < 4; ++k) {
        const QPointF a = m_u1 * s1[k], b = m_u2 * s2[k];
        const double ab = cross(a, b);
        if (std::fabs(ab) < 1e-12) continue;
        // c 가 a→b (짧은 쪽) 사이에 있는지: a×c 와 c×b 가 a×b 와 같은 부호
        if (cross(a, c) * ab >= 0.0 && cross(c, b) * ab >= 0.0) {
            r1 = a;
            r2 = b;
            break;
        }
    }
    m_data.start = MyVector(m_vertex);
    m_data.end = MyVector(m_vertex + r1 * std::max(m_len1, 1e-3));
    m_data.end2 = MyVector(m_vertex + r2 * std::max(m_len2, 1e-3));
    m_data.dimLine = MyVector(cursor);
}

void SmartDimensionTool::mouseMove(QPointF pos)
{
    m_cursor = pos;
    if (!m_scene) return;
    QPointF base;
    if (m_state == WaitSecondPoint) base = m_first.p;
    IAppContext *ctx = getContext();
    if (ctx && ctx->snapManager()) {
        const SnapManager::SnapResult r = ctx->snapManager()->snapPoint(pos, m_scene, base);
        m_scene->setSnapMarker(r.snappedPos, r.type);
        pos = r.snappedPos;
    }
    switch (m_state) {
    case WaitFirst:
        return;
    case WaitWindowCorner:
        updateWindowPreview(m_cursor);
        return;
    case WaitSecondPoint:
        m_la = m_first.p;
        m_lb = pos;
        if (QLineF(m_la, m_lb).length() < 1e-9) return;
        m_data = MyDimension();
        m_data.dimensionType = DimensionType::Linear;
        updateLinear(pos);
        break;
    case PlaceLinear:
        updateLinear(pos);
        break;
    case PlaceRadial:
        m_data.dimLine = MyVector(m_cursor);
        break;
    case PlaceAngular:
        updateAngular(pos);
        break;
    }
    updatePreview();
}

void SmartDimensionTool::mouseRelease(QPointF pos, Qt::MouseButton button)
{
    Q_UNUSED(pos);
    Q_UNUSED(button);
}

void SmartDimensionTool::keyPress(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape) {
        if (m_state == WaitFirst) onCancel();
        else resetToFirst();
        return;
    }
    AbstractTool::keyPress(event);
}

bool SmartDimensionTool::processCommand(const QString &command)
{
    const QString cmd = command.trimmed().toLower();
    if (cmd.isEmpty()) {
        if (m_state == PlaceLinear || m_state == PlaceRadial || m_state == PlaceAngular) {
            commit();                      // 현재 미리보기로 확정
            resetToFirst();
            return true;
        }
        if (m_state == WaitSecondPoint || m_state == WaitWindowCorner) {
            resetToFirst();
            return true;
        }
        return false;                      // 대기 중 Enter → 종료
    }
    if (m_state == PlaceRadial && (cmd == "r" || cmd == "d")) {
        m_data.dimensionType = (cmd == "r") ? DimensionType::Radial : DimensionType::Diametric;
        updatePreview();
        return true;
    }
    if (m_state == PlaceLinear && (cmd == "h" || cmd == "v" || cmd == "a")) {
        m_mode = (cmd == "h") ? ModeHorizontal : (cmd == "v") ? ModeVertical : ModeAligned;
        updateLinear(m_cursor);
        updatePreview();
        return true;
    }
    return false;
}

void SmartDimensionTool::onFinish()
{
    if (m_scene) m_scene->clearOverlay();
}

void SmartDimensionTool::onCancel()
{
    if (m_scene) m_scene->clearOverlay();
    m_state = WaitFirst;
    IAppContext *ctx = getContext();
    if (ctx && ctx->commandDock()) ctx->commandDock()->setPrompt(" Command : ");
    emit toolFinished();
}

void SmartDimensionTool::updatePreview()
{
    if (!m_scene) return;
    IAppContext *ctx = getContext();
    if (!ctx || !ctx->entityFactory()) return;
    std::unique_ptr<QGraphicsItem> ghost(ctx->entityFactory()->createDimension(m_data, QPen()));
    CadItem *ci = dynamic_cast<CadItem *>(ghost.get());
    if (!ci) return;
    m_scene->setGhostPath(ci->geometryPath(), true, Qt::yellow, 1.0);
}

void SmartDimensionTool::commit()
{
    if (m_data.dimensionType == DimensionType::Linear && m_data.start.distanceTo(m_data.end) < 1e-3) return;
    commitDim(m_data);
    if (m_scene) m_scene->clearOverlay();
}

bool SmartDimensionTool::commitDim(MyDimension d)
{
    IAppContext *ctx = getContext();
    if (!m_scene || !ctx || !ctx->layerManager() || !ctx->entityFactory()) return false;

    const DimensionStyle style = m_scene->dimensionStyle();
    d.precision = style.precision;
    d.suppressTrailingZeros = style.suppressTrailingZeros;
    d.suppressTrailingZerosTol = style.suppressTrailingZerosTol;

    // 치수 스타일의 치수선 레이어 → 없으면 현재 레이어 (다른 치수 도구와 같은 규칙)
    QString layerName = style.dimLineLayer;
    if (layerName.isEmpty() || !ctx->layerManager()->getLayer(layerName)) {
        Layer *cur = ctx->layerManager()->getCurrentLayer();
        layerName = cur ? cur->name() : QString();
    }
    Layer *layer = ctx->layerManager()->getLayer(layerName);
    if (!layer) return false;
    QPen pen(layer->color());
    pen.setWidthF(layer->weight());

    applyDetailRegionScale(d);
    QGraphicsItem *gi = ctx->entityFactory()->createDimension(d, pen);
    CadItem *item = dynamic_cast<CadItem *>(gi);
    if (!item) {
        delete gi;
        return false;
    }
    item->setLayerName(layer->name());
    item->setPen(pen);
    item->setGripsVisible(false);
    item->setParentItem(m_scene->getLayerRoot(layer->name()));
    if (ctx->undoStack()) ctx->undoStack()->push(new AddEntityCommand(m_scene, item));
    else m_scene->addItem(item);
    return true;
}

void SmartDimensionTool::updateWindowPreview(const QPointF &corner)
{
    if (!m_scene) return;
    QPainterPath path;
    path.addRect(QRectF(m_winStart, corner).normalized());
    // 윈도우(왼→오른쪽) 파랑, 크로싱(오른→왼쪽) 초록 — 선택 도구와 같은 관례
    const QColor col = (corner.x() >= m_winStart.x()) ? QColor(80, 160, 255) : QColor(80, 220, 120);
    m_scene->setGhostPath(path, true, col, 1.0);
}

void SmartDimensionTool::runAuto(const QPointF &corner)
{
    IAppContext *ctx = getContext();
    if (!m_scene || !ctx) return;
    const QRectF rect = QRectF(m_winStart, corner).normalized();
    if (rect.width() < 1e-6 || rect.height() < 1e-6) return;
    const bool crossing = corner.x() < m_winStart.x();
    const QList<QGraphicsItem *> hit =
        m_scene->items(rect, crossing ? Qt::IntersectsItemShape : Qt::ContainsItemBoundingRect);

    const AutoDimensioner::Result res =
        AutoDimensioner::build(hit, m_scene->dimensionStyle(), ctx->layerManager());
    m_scene->clearOverlay();
    if (res.dims.isEmpty()) {
        if (ctx->commandDock())
            ctx->commandDock()->logMessage(tr("영역 안에 치수를 넣을 도형이 없습니다 (실선 선·원·호·폴리선)."),
                                           CommandDock::Command);
        return;
    }
    QUndoStack *undo = ctx->undoStack();
    if (undo) undo->beginMacro(tr("스마트 치수 (영역)"));
    int made = 0;
    for (int i = 0; i < res.dims.size(); ++i)
        if (commitDim(res.dims.at(i))) ++made;
    if (undo) undo->endMacro();
    if (ctx->commandDock())
        ctx->commandDock()->logMessage(
            tr("스마트 치수: 도형 %1개 → 치수 %2개 (가로 %3, 세로 %4, 지름 %5, 반지름 %6)")
                .arg(res.shapes).arg(made).arg(res.chainX).arg(res.chainY).arg(res.diameters).arg(res.radii),
            CommandDock::Command);
}
