#include "selfaligningbearingtool.h"
#include "bearinglayer.h"
#include "cadcommands.h"
#include "caditem.h"
#include "commanddock.h"
#include "selfaligningbearingdialog.h"
#include "drawingsettingscommand.h"
#include "entityfactory.h"
#include "iappcontext.h"
#include "inputparser.h"
#include "layer.h"
#include "layermanager.h"
#include "mygraphicsscene.h"
#include "snapmanager.h"
#include "bearingrotation.h"
#include "tooldefaults.h"

#include <QKeyEvent>
#include <QPen>
#include <QPolygonF>
#include <QTimer>
#include <QUndoStack>
#include <QtMath>
#include <cmath>

namespace {
const char *const kToolNamespace = "SelfAligningBearingTool";
const char *const kLayerCenter = "BEARING-CEN";
const char *const kLayerDim    = "BEARING-DIM";

// BE6.LSP 규칙으로 구한 치수
struct Layout {
    double pitch;    // 볼 중심 높이 (축선에서) = (d+D)/4
    double ballR;    // 볼 반지름 = 0.2B
    double ballX;    // 볼 중심의 폭 방향 거리 = 0.25B
    double raceR;    // 외륜 구면 궤도 반지름 = 볼에 바깥쪽으로 접하는 원 (중심 = 베어링 중심)
    double raceFace; // 좌우 면에서 구면 궤도의 높이 (축선에서)
    double land;     // 내륜 턱 높이 (축선에서) = 볼 중심 - 0.8 × 볼 반지름
    double corner;   // 모서리 반지름 (링 두께를 넘지 않게 제한한 r)
};

// 직접 입력한 치수로는 도형이 성립하지 않을 수 있다 (예: 폭이 링 높이에 비해 너무 큼) → false
bool computeLayout(const SelfAligningBearingParams &p, Layout &l) {
    if (p.d <= 0.0 || p.D <= p.d || p.B <= 0.0) return false;
    const double rIn = p.d * 0.5, rOut = p.D * 0.5, hb = p.B * 0.5;
    l.pitch = (rIn + rOut) * 0.5;
    l.ballR = p.B * 0.2;
    l.ballX = p.B * 0.25;
    l.raceR = l.ballR + qSqrt(l.pitch * l.pitch + l.ballX * l.ballX);
    if (l.raceR >= rOut || l.raceR <= hb) return false;
    l.raceFace = qSqrt(l.raceR * l.raceR - hb * hb);
    l.land = l.pitch - l.ballR * 0.8;
    if (l.pitch - l.ballR <= rIn || l.raceFace <= l.land) return false;
    l.corner = qMin(p.r, qMin(p.B * 0.4, qMin(rOut - l.raceFace, l.land - rIn) * 0.9));
    return true;
}

// 둥근 모서리 사각형: 왼쪽 위 → 오른쪽 위 → 오른쪽 아래 → 왼쪽 아래 (시계 방향).
// 폴리라인 꼭짓점과 bulge(-tan(90°/4)). 반지름 0 이면 직각.
void roundedRect(double x0, double y0, double x1, double y1, double radius,
                 std::vector<MyVector> &verts, std::vector<double> &bulges) {
    const double b = -qTan(M_PI / 8.0);
    const QPointF corner[4] = {QPointF(x0, y1), QPointF(x1, y1), QPointF(x1, y0), QPointF(x0, y0)};
    // 모서리에서 호 시작점·끝점으로 가는 방향
    const QPointF toStart[4] = {QPointF(0, -1), QPointF(-1, 0), QPointF(0, 1), QPointF(1, 0)};
    const QPointF toEnd[4]   = {QPointF(1, 0), QPointF(0, -1), QPointF(-1, 0), QPointF(0, 1)};
    verts.clear();
    bulges.clear();
    for (int i = 0; i < 4; ++i) {
        const double c = radius;
        const QPointF s = corner[i] + toStart[i] * c;
        const QPointF e = corner[i] + toEnd[i] * c;
        verts.push_back(MyVector(s.x(), s.y()));
        if (c > 0.0) {
            bulges.push_back(b);
            verts.push_back(MyVector(e.x(), e.y()));
        }
        bulges.push_back(0.0);
    }
}

// 중심 c, 반지름 r 인 호를 a0° → a1° 로 잘게 나눠 다각형에 덧붙인다 (약 4° 간격)
void appendArc(QPolygonF &poly, const QPointF &c, double r, double a0, double a1) {
    const int n = qMax(1, qCeil(qAbs(a1 - a0) / 4.0));
    for (int i = 0; i <= n; ++i) {
        const double a = qDegreesToRadians(a0 + (a1 - a0) * i / n);
        poly << QPointF(c.x() + r * qCos(a), c.y() + r * qSin(a));
    }
}

SelfAligningHalfShape makeHalf(const SelfAligningBearingParams &p, const Layout &l, const QPointF &o, bool upper) {
    SelfAligningHalfShape h;
    const double rIn  = p.d * 0.5;
    const double rOut = p.D * 0.5;
    const double hb   = p.B * 0.5;
    const double c    = l.corner;
    const double s    = upper ? 1.0 : -1.0;   // 바깥지름 쪽 방향
    if (upper) roundedRect(o.x() - hb, o.y() + rIn, o.x() + hb, o.y() + rOut, c, h.outline, h.bulges);
    else       roundedRect(o.x() - hb, o.y() - rOut, o.x() + hb, o.y() - rIn, c, h.outline, h.bulges);

    h.ballRadius = l.ballR;
    h.balls[0] = QPointF(o.x() - l.ballX, o.y() + s * l.pitch);
    h.balls[1] = QPointF(o.x() + l.ballX, o.y() + s * l.pitch);

    // 외륜 구면 궤도: 오른쪽 면 → 왼쪽 면 (아래쪽 단면은 왼쪽 면 → 오른쪽 면)
    const double faceDeg = qRadiansToDegrees(qAtan2(l.raceFace, hb));
    h.raceRadius = l.raceR;
    h.raceStart  = upper ? faceDeg : 180.0 + faceDeg;
    h.raceSpan   = 180.0 - 2.0 * faceDeg;

    // 내륜 턱선: 볼에 닿는 점은 볼 중심에서 ±0.6 × 볼 반지름
    const double y  = o.y() + s * l.land;
    const double dx = l.ballR * 0.6;
    h.seatLines.append(QLineF(o.x() - hb, y, h.balls[0].x() - dx, y));
    h.seatLines.append(QLineF(h.balls[0].x() + dx, y, h.balls[1].x() - dx, y));
    h.seatLines.append(QLineF(h.balls[1].x() + dx, y, o.x() + hb, y));

    // 볼 중심선 (BE6.LSP: 볼 밖으로 1mm)
    const double e = l.ballR + 1.0;
    h.crossLines.append(QLineF(h.balls[0] - QPointF(e, 0.0), h.balls[1] + QPointF(e, 0.0)));
    for (int i = 0; i < 2; ++i)
        h.crossLines.append(QLineF(h.balls[i] - QPointF(0.0, e), h.balls[i] + QPointF(0.0, e)));

    // 해칭 영역 = 외륜 + 내륜 단면. 축선 기준 (u, v = 바깥지름 쪽) 좌표로 윤곽을 직접 만든다
    // (QPainterPath::subtracted() 는 작은 치수에서 곡선을 거칠게 직선화한다).
    QPolygonF rings[2];
    appendArc(rings[0], QPointF(-hb + c, rOut - c), c, 180.0, 90.0);
    appendArc(rings[0], QPointF(hb - c, rOut - c), c, 90.0, 0.0);
    appendArc(rings[0], QPointF(0.0, 0.0), l.raceR, faceDeg, 180.0 - faceDeg);
    const double half = qRadiansToDegrees(qAsin(0.6));   // 볼 아래쪽 호의 반각
    appendArc(rings[1], QPointF(hb - c, rIn + c), c, 0.0, -90.0);
    appendArc(rings[1], QPointF(-hb + c, rIn + c), c, -90.0, -180.0);
    rings[1] << QPointF(-hb, l.land);
    appendArc(rings[1], QPointF(-l.ballX, l.pitch), l.ballR, 270.0 - half, 270.0 + half);
    appendArc(rings[1], QPointF(l.ballX, l.pitch), l.ballR, 270.0 - half, 270.0 + half);
    rings[1] << QPointF(hb, l.land);
    for (int k = 0; k < 2; ++k) {
        QPolygonF poly;
        for (int i = 0; i < rings[k].size(); ++i)
            poly << QPointF(o.x() + rings[k].at(i).x(), o.y() + s * rings[k].at(i).y());
        h.hatchPath.addPolygon(poly);
        h.hatchPath.closeSubpath();
    }
    return h;
}

MyDimension makeVerticalDim(const QPointF &top, const QPointF &bottom, double lineX) {
    MyDimension d{MyVector(top), MyVector(bottom), MyVector(QPointF(lineX, (top.y() + bottom.y()) * 0.5)),
                  QString()};
    d.dimensionType = DimensionType::Linear;
    d.useFixedAngle = true;
    d.fixedAngle    = 90.0;
    return d;
}

MyDimension makeHorizontalDim(const QPointF &a, const QPointF &b, double lineY) {
    MyDimension d{MyVector(a), MyVector(b), MyVector(QPointF((a.x() + b.x()) * 0.5, lineY)), QString()};
    d.dimensionType = DimensionType::Linear;
    d.useFixedAngle = true;
    d.fixedAngle    = 0.0;
    return d;
}

}

namespace {
void rotateGeometry(SelfAligningGeometry &g, const QPointF &o, double deg) {
    if (qAbs(deg) < 1e-9) return;
    BearingRotation::Rot r(o, deg);
    SelfAligningHalfShape *hs[2] = {&g.upper, &g.lower};
    for (int i = 0; i < 2; ++i) {
        BearingRotation::rotVecs(hs[i]->outline, r);
        hs[i]->balls[0] = r.pt(hs[i]->balls[0]);
        hs[i]->balls[1] = r.pt(hs[i]->balls[1]);
        hs[i]->raceStart = std::fmod(std::fmod(hs[i]->raceStart + deg, 360.0) + 360.0, 360.0);
        BearingRotation::rotLines(hs[i]->seatLines, r);
        BearingRotation::rotLines(hs[i]->crossLines, r);
        BearingRotation::rotPath(hs[i]->hatchPath, r);
    }
    BearingRotation::rotLine(g.centerLine, r);
    BearingRotation::rotLines(g.connLines, r);
    BearingRotation::rotDims(g.dims, r, deg);
}
}

SelfAligningBearingTool::SelfAligningBearingTool(QObject *parent)
    : AbstractTool(parent)
{}

SelfAligningGeometry SelfAligningBearingTool::build(const SelfAligningBearingParams &p, const QPointF &o) {
    SelfAligningGeometry g;
    Layout l;
    if (!computeLayout(p, l)) return g;

    g.upper = makeHalf(p, l, o, true);
    g.lower = makeHalf(p, l, o, false);

    const double rOut = p.D * 0.5;
    const double rIn  = p.d * 0.5;
    const double xl = o.x() - p.B * 0.5;
    const double xr = o.x() + p.B * 0.5;

    // 전체 그리기: 좌우 면에서 위·아래 단면을 잇는 수직 연결선 (구멍 면)
    // 선 끝은 내륜 안지름 쪽 필렛의 접점이라 필렛 호와 매끄럽게 이어진다.
    if (p.drawFull) {
        g.connLines.append(QLineF(xl, o.y() + rIn + l.corner, xl, o.y() - rIn - l.corner));
        g.connLines.append(QLineF(xr, o.y() + rIn + l.corner, xr, o.y() - rIn - l.corner));
    }

    if (p.drawCenter) {
        g.hasCenterLine = true;
        const double ext = qMax(p.B * 0.3, 2.0);
        g.centerLine = QLineF(xl - ext, o.y(), xr + ext, o.y());
    }
    if (p.drawDims) {
        const double gap = qMax(p.D * 0.15, 4.0);
        // 폭 B : 위쪽
        g.dims.append(makeHorizontalDim(QPointF(xl, o.y() + rOut), QPointF(xr, o.y() + rOut),
                                        o.y() + rOut + gap));
        // ød : 오른쪽 안쪽 열, øD : 오른쪽 바깥 열
        MyDimension dd = makeVerticalDim(QPointF(xr, o.y() + rIn), QPointF(xr, o.y() - rIn), xr + gap);
        dd.prefix = QStringLiteral("Ø");
        g.dims.append(dd);
        MyDimension dD = makeVerticalDim(QPointF(xr, o.y() + rOut), QPointF(xr, o.y() - rOut), xr + gap * 2.0);
        dD.prefix = QStringLiteral("Ø");
        g.dims.append(dD);
    }
    return g;
}

QPainterPath SelfAligningBearingTool::buildPath(const SelfAligningBearingParams &p, const QPointF &o, double angleDeg) {
    QPainterPath path;
    SelfAligningGeometry g = build(p, o);
    rotateGeometry(g, o, angleDeg);
    if (g.upper.outline.empty()) return path;
    path.addPath(g.upper.hatchPath);
    path.addPath(g.lower.hatchPath);
    const SelfAligningHalfShape *hs[2] = {&g.upper, &g.lower};
    for (int i = 0; i < 2; ++i) {
        for (int k = 0; k < 2; ++k)
            path.addEllipse(hs[i]->balls[k], hs[i]->ballRadius, hs[i]->ballRadius);
        for (int k = 0; k < hs[i]->seatLines.size(); ++k) {
            path.moveTo(hs[i]->seatLines.at(k).p1());
            path.lineTo(hs[i]->seatLines.at(k).p2());
        }
    }
    for (int i = 0; i < g.connLines.size(); ++i) {
        path.moveTo(g.connLines.at(i).p1());
        path.lineTo(g.connLines.at(i).p2());
    }
    if (g.hasCenterLine) {
        path.moveTo(g.centerLine.p1());
        path.lineTo(g.centerLine.p2());
    }
    return path;
}

void SelfAligningBearingTool::activate(MyGraphicsScene *scene) {
    AbstractTool::activate(scene);

    ToolDefaults defaults(kToolNamespace, scene);
    SelfAligningBearingParams saved;
    saved.name       = defaults.getString(QStringLiteral("Name"), saved.name);
    saved.d          = defaults.getDouble("D_in",  saved.d);
    saved.D          = defaults.getDouble("D_out", saved.D);
    saved.B          = defaults.getDouble("Width", saved.B);
    saved.r          = defaults.getDouble("R",     saved.r);
    saved.drawDims   = defaults.getBool("DrawDims",   saved.drawDims);
    saved.drawCenter = defaults.getBool("DrawCenter", saved.drawCenter);
    saved.drawHatch  = defaults.getBool("DrawHatch",  saved.drawHatch);
    saved.hatchScale = defaults.getDouble("HatchScale", 0.0);
    saved.drawFull   = defaults.getBool("DrawFull", saved.drawFull);

    SelfAligningBearingDialog dlg(nullptr);
    dlg.setParams(saved);
    if (dlg.exec() != QDialog::Accepted) {
        // 취소: activate 시점에는 아직 toolFinished 시그널이 연결되기 전이라 바로 emit 하면
        // 무시되고 툴이 살아남아 기본값으로 베어링이 그려진다 → 입력을 막고 이벤트 루프로 종료를 미룬다.
        m_cancelled = true;
        QTimer::singleShot(0, this, &SelfAligningBearingTool::finishTool);
        return;
    }
    m_params = dlg.params();
    defaults.put(QStringLiteral("Name"), m_params.name);
    defaults.put("D_in",  m_params.d);
    defaults.put("D_out", m_params.D);
    defaults.put("Width", m_params.B);
    defaults.put("R",     m_params.r);
    defaults.put("DrawDims",   m_params.drawDims);
    defaults.put("DrawCenter", m_params.drawCenter);
    defaults.put("DrawHatch",  m_params.drawHatch);
    defaults.put("HatchScale", m_params.hatchScale);
    defaults.put("DrawFull",   m_params.drawFull);

    IAppContext *ctx = getContext();
    if (ctx && ctx->commandDock()) {
        ctx->commandDock()->logMessage(
            tr("자동조심 볼베어링 %1 (d=%2, D=%3, B=%4, r=%5)")
                .arg(m_params.name).arg(m_params.d).arg(m_params.D).arg(m_params.B).arg(m_params.r),
            CommandDock::Command);
    }
    showPositionPrompt();
}

void SelfAligningBearingTool::deactivate() {
    if (m_scene) {
        m_scene->setGhostPath(QPainterPath(), false);
        m_scene->clearOverlay();
    }
    AbstractTool::deactivate();
}

void SelfAligningBearingTool::showPositionPrompt() {
    IAppContext *ctx = getContext();
    if (ctx && ctx->commandDock()) {
        ctx->commandDock()->showInteractivePrompt(
            tr(" 베어링 중심 위치 지정 (Enter=종료): "), {});
    }
}

void SelfAligningBearingTool::finishTool() {
    if (m_scene) {
        m_scene->setGhostPath(QPainterPath(), false);
        m_scene->clearOverlay();
    }
    emit toolFinished();
}

void SelfAligningBearingTool::ensureLayer(IAppContext *ctx, const QString &name, const QColor &color,
                                        const QString &linetype) {
    if (!ctx || !ctx->layerManager() || name.isEmpty()) return;
    if (ctx->layerManager()->getLayer(name)) return;
    Layer layer(name, color, 0.25, linetype, false, true, true, false);
    ctx->layerManager()->addLayer(layer);
}

QGraphicsItem *SelfAligningBearingTool::finalizeItem(QGraphicsItem *item, const QString &layer) {
    if (!item) return nullptr;
    IAppContext *ctx = getContext();
    if (CadItem *cad = dynamic_cast<CadItem *>(item)) cad->setLayerName(layer);
    item->setParentItem(m_scene->getLayerRoot(layer));
    if (item->scene() == m_scene) m_scene->removeItem(item);
    if (ctx && ctx->undoStack()) ctx->undoStack()->push(new AddEntityCommand(m_scene, item));
    else                         m_scene->addItem(item);
    return item;
}

void SelfAligningBearingTool::placeAt(const QPointF &origin) {
    IAppContext *ctx = getContext();
    if (m_cancelled) return;
    if (!m_scene || !ctx || !ctx->entityFactory() || !ctx->layerManager()) return;

    SelfAligningGeometry g = build(m_params, origin);
    rotateGeometry(g, origin, m_angleDeg);
    if (g.upper.outline.empty()) {
        if (ctx->commandDock())
            ctx->commandDock()->logMessage(tr("이 치수로는 자동조심 볼베어링을 그릴 수 없습니다 (폭 B 가 링 높이에 비해 너무 큼)."),
                                           CommandDock::Warning);
        return;
    }

    const QString bodyLayer = BearingLayer::bodyLayer(m_scene);
    ensureLayer(ctx, bodyLayer, QColor(255, 255, 255), QStringLiteral("Continuous"));

    QString centerLayer = DrawingSettingsCommand::s_centerLineLayer;
    if (centerLayer.isEmpty() || !ctx->layerManager()->getLayer(centerLayer)) {
        centerLayer = QString::fromLatin1(kLayerCenter);
        ensureLayer(ctx, centerLayer, QColor(255, 0, 0), QStringLiteral("CENTER"));
    }
    QString dimLayer = m_scene->dimensionStyle().dimLineLayer;
    if (dimLayer.isEmpty() || !ctx->layerManager()->getLayer(dimLayer)) {
        dimLayer = QString::fromLatin1(kLayerDim);
        ensureLayer(ctx, dimLayer, QColor(0, 255, 255), QStringLiteral("Continuous"));
    }

    // 해칭 레이어: 해칭 툴 설정 → 현재 레이어 → 외형 레이어
    QString hatchLayer = ToolDefaults("Hatch", m_scene).getString(QStringLiteral("Layer"), QString());
    if (hatchLayer.isEmpty() || !ctx->layerManager()->getLayer(hatchLayer)) {
        Layer *cur = ctx->layerManager()->getCurrentLayer();
        hatchLayer = cur ? cur->name() : bodyLayer;
    }

    const QPen bodyPen   = AbstractTool::layerPenFor(ctx, bodyLayer);
    const QPen centerPen = AbstractTool::layerPenFor(ctx, centerLayer);
    const QPen dimPen    = AbstractTool::layerPenFor(ctx, dimLayer);
    const QPen hatchPen  = AbstractTool::layerPenFor(ctx, hatchLayer);
    EntityFactory *ef = ctx->entityFactory();

    QUndoStack *undo = ctx->undoStack();
    if (undo) undo->beginMacro(tr("자동조심 볼베어링"));

    const SelfAligningHalfShape *halves[2] = {&g.upper, &g.lower};
    for (int i = 0; i < 2; ++i) {
        const SelfAligningHalfShape &h = *halves[i];
        finalizeItem(ef->createPolyline(h.outline, true, bodyPen, h.bulges), bodyLayer);
        for (int k = 0; k < 2; ++k)
            finalizeItem(ef->createCircle(h.balls[k], h.ballRadius, bodyPen), bodyLayer);
        finalizeItem(ef->createArc(origin, h.raceRadius, h.raceStart, h.raceSpan, bodyPen), bodyLayer);
        for (int k = 0; k < h.seatLines.size(); ++k)
            finalizeItem(ef->createLine(h.seatLines.at(k), bodyPen), bodyLayer);
        if (m_params.drawCenter) {
            for (int k = 0; k < h.crossLines.size(); ++k)
                finalizeItem(ef->createLine(h.crossLines.at(k), centerPen), centerLayer);
        }
        if (m_params.drawHatch)
            finalizeItem(ef->createHatch(h.hatchPath, QStringLiteral("ANSI31"),
                                      m_params.hatchScale > 0.0 ? m_params.hatchScale
                                          : SelfAligningBearingTable::autoHatchScale(m_params.d, m_params.D),
                                      0.0, hatchPen),
                         hatchLayer);
    }
    for (int i = 0; i < g.connLines.size(); ++i)
        finalizeItem(ef->createLine(g.connLines.at(i), bodyPen), bodyLayer);
    if (g.hasCenterLine)
        finalizeItem(ef->createLine(g.centerLine, centerPen), centerLayer);
    for (int i = 0; i < g.dims.size(); ++i)
        finalizeItem(ef->createDimension(g.dims.at(i), dimPen), dimLayer);

    if (undo) undo->endMacro();

    if (ctx->commandDock()) {
        ctx->commandDock()->logMessage(tr("자동조심 볼베어링 %1 생성 완료.").arg(m_params.name),
                                       CommandDock::Info);
    }
    showPositionPrompt();
}

void SelfAligningBearingTool::startAngleStep(const QPointF &origin) {
    m_baseOrigin = origin;
    m_awaitAngle = true;
    IAppContext *ctx = getContext();
    if (ctx && ctx->commandDock()) {
        ctx->commandDock()->showInteractivePrompt(
            tr(" 회전 각도 지정 (클릭=방향, 각도 입력, Enter=0°, F8=직교, Esc=취소): "), {});
    }
}

void SelfAligningBearingTool::finishAngleStep(double angleDeg) {
    if (!m_awaitAngle) return;
    m_awaitAngle = false;
    m_angleDeg = angleDeg;
    if (m_scene) {
        m_scene->setGhostPath(QPainterPath(), false);
        m_scene->clearOverlay();
    }
    placeAt(m_baseOrigin);
    m_angleDeg = 0.0;
}

void SelfAligningBearingTool::cancelAngleStep() {
    m_awaitAngle = false;
    if (m_scene) {
        m_scene->setGhostPath(QPainterPath(), false);
        m_scene->clearOverlay();
    }
    showPositionPrompt();
}

double SelfAligningBearingTool::angleFromPoint(const QPointF &p) const {
    const QPointF d = p - m_baseOrigin;
    if (qAbs(d.x()) < 1e-9 && qAbs(d.y()) < 1e-9) return 0.0;
    return qRadiansToDegrees(qAtan2(d.y(), d.x()));
}

bool SelfAligningBearingTool::processCommand(const QString &command) {
    if (m_cancelled) return true;
    const QString cmd = command.trimmed();
    IAppContext *ctx = getContext();
    if (!ctx) return false;

    if (m_awaitAngle) {
        if (cmd.isEmpty()) {
            finishAngleStep(0.0);
            return true;
        }
        bool ok = false;
        const double ang = cmd.toDouble(&ok);
        if (ok) {
            finishAngleStep(ang);
            return true;
        }
        if (ctx->parser()) {
            QPointF resultPos;
            const bool ortho = ctx->snapManager() && ctx->snapManager()->isOrtho();
            if (ctx->parser()->parseCoordinate(cmd, m_baseOrigin, m_baseOrigin, ortho, resultPos)) {
                finishAngleStep(angleFromPoint(resultPos));
                return true;
            }
        }
        return false;
    }

    if (cmd.isEmpty()) {
        finishTool();
        return true;
    }
    if (ctx->parser()) {
        QPointF resultPos;
        if (ctx->parser()->parseCoordinate(cmd, QPointF(0, 0), QPointF(0, 0), false, resultPos)) {
            startAngleStep(resultPos);
            return true;
        }
    }
    return false;
}

void SelfAligningBearingTool::mousePress(QPointF pos, Qt::MouseButton button) {
    if (!m_scene || m_cancelled) return;
    if (button == Qt::RightButton) {
        if (m_awaitAngle) cancelAngleStep();
        else              finishTool();
        return;
    }
    if (button != Qt::LeftButton) return;

    IAppContext *ctx = getContext();
    QPointF snappedPos = pos;
    if (m_awaitAngle) {
        if (ctx && ctx->snapManager())
            snappedPos = ctx->snapManager()->snapPoint(pos, m_scene, m_baseOrigin).snappedPos;
        finishAngleStep(angleFromPoint(snappedPos));
        return;
    }
    if (ctx && ctx->snapManager()) {
        snappedPos = ctx->snapManager()->snapPoint(pos, m_scene, QPointF()).snappedPos;
    }
    startAngleStep(snappedPos);
}

void SelfAligningBearingTool::mouseMove(QPointF pos) {
    if (!m_scene || m_cancelled) return;

    IAppContext *ctx = getContext();
    QPointF snappedPos = pos;
    SnapType snapType = SnapType::None;
    if (m_awaitAngle) {
        // 기준점에서 커서 방향으로 회전한 모양을 미리 보여 준다 (F8 직교 적용).
        if (ctx && ctx->snapManager()) {
            const SnapManager::SnapResult res = ctx->snapManager()->snapPoint(pos, m_scene, m_baseOrigin);
            snappedPos = res.snappedPos;
            snapType = res.type;
        }
        m_scene->setSnapMarker(snappedPos, snapType);
        updateGhostPreview(buildPath(m_params, m_baseOrigin, angleFromPoint(snappedPos)),
                           currentLayerName());
        return;
    }
    if (ctx && ctx->snapManager()) {
        const SnapManager::SnapResult res = ctx->snapManager()->snapPoint(pos, m_scene, QPointF());
        snappedPos = res.snappedPos;
        snapType = res.type;
    }
    m_scene->setSnapMarker(snappedPos, snapType);
    updateGhostPreview(buildPath(m_params, snappedPos), currentLayerName());
}

void SelfAligningBearingTool::keyPress(QKeyEvent *event) {
    if (m_cancelled) return;
    if (m_awaitAngle) {
        if (event->key() == Qt::Key_Escape) {
            cancelAngleStep();
            return;
        }
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter ||
            event->key() == Qt::Key_Space) {
            finishAngleStep(0.0);
            return;
        }
        AbstractTool::keyPress(event);   // F8 등
        return;
    }
    if (event->key() == Qt::Key_Escape || event->key() == Qt::Key_Return ||
        event->key() == Qt::Key_Enter || event->key() == Qt::Key_Space) {
        finishTool();
        return;
    }
    AbstractTool::keyPress(event);
}

void SelfAligningBearingTool::placeDirect(IAppContext *ctx, MyGraphicsScene *scene,
                                            const SelfAligningBearingParams &params, const QPointF &origin,
                                            double angleDeg) {
    if (!ctx || !scene) return;
    SelfAligningBearingTool t;
    t.setContext(ctx);
    t.m_scene = scene;
    t.m_params = params;
    t.m_angleDeg = angleDeg;
    t.placeAt(origin);
}
