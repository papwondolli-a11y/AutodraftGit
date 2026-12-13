#include "angularcontactbearingtool.h"
#include "bearinglayer.h"
#include "cadcommands.h"
#include "caditem.h"
#include "commanddock.h"
#include "angularcontactbearingdialog.h"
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

namespace {
const char *const kToolNamespace = "AngularContactBearingTool";
const char *const kLayerCenter = "BEARING-CEN";
const char *const kLayerDim    = "BEARING-DIM";

// 모서리 반지름: 링 두께를 넘지 않게 제한 (후면 쪽 링 두께 = h/3, 정면 쪽 = 약 0.233h)
double backRadius(const AngularContactBearingParams &p) {
    return qMin(p.r, qMin(p.B * 0.4, (p.D - p.d) * 0.5 * 0.3));
}
double frontRadius(const AngularContactBearingParams &p) {
    return qMin(p.r1, qMin(p.B * 0.4, (p.D - p.d) * 0.5 * 0.2));
}

// 모서리마다 반지름이 다른 둥근 사각형: 왼쪽 위 → 오른쪽 위 → 오른쪽 아래 → 왼쪽 아래 (시계 방향).
// 폴리라인 꼭짓점과 bulge(-tan(90°/4)). 반지름 0 이면 직각.
void roundedRect(double x0, double y0, double x1, double y1, const double radius[4],
                 std::vector<MyVector> &verts, std::vector<double> &bulges) {
    const double b = -qTan(M_PI / 8.0);
    const QPointF corner[4] = {QPointF(x0, y1), QPointF(x1, y1), QPointF(x1, y0), QPointF(x0, y0)};
    // 모서리에서 호 시작점·끝점으로 가는 방향
    const QPointF toStart[4] = {QPointF(0, -1), QPointF(-1, 0), QPointF(0, 1), QPointF(1, 0)};
    const QPointF toEnd[4]   = {QPointF(1, 0), QPointF(0, -1), QPointF(-1, 0), QPointF(0, 1)};
    verts.clear();
    bulges.clear();
    for (int i = 0; i < 4; ++i) {
        const double c = radius[i];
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

AngularBearingHalfShape makeHalf(const AngularContactBearingParams &p, const QPointF &o, bool upper) {
    AngularBearingHalfShape h;
    const double rIn   = p.d * 0.5;
    const double rOut  = p.D * 0.5;
    const double ringH = rOut - rIn;
    const double cb = backRadius(p);
    const double cf = frontRadius(p);
    const double xl = o.x() - p.B * 0.5;
    const double xr = o.x() + p.B * 0.5;

    // 외륜: 왼쪽 = 후면(r), 오른쪽 = 정면(r1).  내륜: 오른쪽 = 후면(r), 왼쪽 = 정면(r1)
    if (upper) {
        const double radius[4] = {cb, cf, cb, cf};   // 외륜 왼·오른쪽, 내륜 오른·왼쪽
        roundedRect(xl, o.y() + rIn, xr, o.y() + rOut, radius, h.outline, h.bulges);
    } else {
        const double radius[4] = {cf, cb, cf, cb};   // 내륜 왼·오른쪽, 외륜 오른·왼쪽
        roundedRect(xl, o.y() - rOut, xr, o.y() - rIn, radius, h.outline, h.bulges);
    }

    // BE5.LSP 규칙: 볼 반지름 = h/4, 볼 중심 = 링 높이·폭의 가운데 (h = (D-d)/2)
    const double s  = upper ? 1.0 : -1.0;   // 바깥지름 쪽 방향
    const double cx = o.x();
    const double cy = o.y() + s * (rIn + rOut) * 0.5;
    const double br = ringH * 0.25;
    h.ballCenter = QPointF(cx, cy);
    h.ballRadius = br;

    // 턱선: 높은 턱 = 중심에서 h/6 (수평), 깎인 턱 = 볼의 60° 점에서 면의 (1.3·h/3 - h/6) 높이까지 경사
    const double yLand = ringH / 6.0;
    const double xLand = qSqrt(br * br - yLand * yLand);
    const double yCut  = 1.3 * ringH / 3.0 - yLand;
    const double bx = br * qCos(M_PI / 3.0);
    const double by = br * qSin(M_PI / 3.0);
    const QPointF outLandFace(xl, cy + s * yLand), outLandBall(cx - xLand, cy + s * yLand);
    const QPointF outCutBall(cx + bx, cy + s * by), outCutFace(xr, cy + s * yCut);
    const QPointF inLandFace(xr, cy - s * yLand),  inLandBall(cx + xLand, cy - s * yLand);
    const QPointF inCutBall(cx - bx, cy - s * by),  inCutFace(xl, cy - s * yCut);
    h.seatLines.append(QLineF(outLandFace, outLandBall));
    h.seatLines.append(QLineF(outCutBall, outCutFace));
    h.seatLines.append(QLineF(inLandBall, inLandFace));
    h.seatLines.append(QLineF(inCutFace, inCutBall));

    // 볼 중심 십자선 (BE5.LSP: ±0.6·h/2 = ±1.2 × 볼 반지름)
    h.crossH = QLineF(cx - br * 1.2, cy, cx + br * 1.2, cy);
    h.crossV = QLineF(cx, cy - br * 1.2, cx, cy + br * 1.2);

    // 해칭 영역 = 외륜 + 내륜 단면. QPainterPath::subtracted() 는 작은 치수에서 곡선을 거칠게 직선화해
    // 해칭이 볼 안으로 들어가므로, 볼 중심 기준 (u, v = 바깥지름 쪽) 좌표로 윤곽을 직접 만든다.
    const double hb = p.B * 0.5;
    const double hh = ringH * 0.5;
    QPolygonF ring;   // 외륜
    ring << QPointF(-hb, yLand);
    appendArc(ring, QPointF(-hb + cb, hh - cb), cb, 180.0, 90.0);
    appendArc(ring, QPointF(hb - cf, hh - cf), cf, 90.0, 0.0);
    ring << QPointF(hb, yCut);
    appendArc(ring, QPointF(0.0, 0.0), br, 60.0, 180.0 - qRadiansToDegrees(qAsin(yLand / br)));
    for (int side = 1; side >= -1; side -= 2) {   // 내륜 = 외륜을 볼 중심에 대해 점대칭한 모양
        QPolygonF poly;
        for (int i = 0; i < ring.size(); ++i)
            poly << QPointF(cx + side * ring.at(i).x(), cy + s * side * ring.at(i).y());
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
void rotateGeometry(AngularBearingGeometry &g, const QPointF &o, double deg) {
    if (qAbs(deg) < 1e-9) return;
    BearingRotation::Rot r(o, deg);
    AngularBearingHalfShape *hs[2] = {&g.upper, &g.lower};
    for (int i = 0; i < 2; ++i) {
        BearingRotation::rotVecs(hs[i]->outline, r);
        hs[i]->ballCenter = r.pt(hs[i]->ballCenter);
        BearingRotation::rotLines(hs[i]->seatLines, r);
        BearingRotation::rotLine(hs[i]->crossH, r);
        BearingRotation::rotLine(hs[i]->crossV, r);
        BearingRotation::rotPath(hs[i]->hatchPath, r);
    }
    BearingRotation::rotLine(g.centerLine, r);
    BearingRotation::rotLines(g.connLines, r);
    BearingRotation::rotDims(g.dims, r, deg);
}
}

AngularContactBearingTool::AngularContactBearingTool(QObject *parent)
    : AbstractTool(parent)
{}

AngularBearingGeometry AngularContactBearingTool::build(const AngularContactBearingParams &p, const QPointF &o) {
    AngularBearingGeometry g;
    if (p.d <= 0.0 || p.D <= p.d || p.B <= 0.0) return g;

    g.upper = makeHalf(p, o, true);
    g.lower = makeHalf(p, o, false);

    const double rOut = p.D * 0.5;
    const double rIn  = p.d * 0.5;
    const double xl = o.x() - p.B * 0.5;
    const double xr = o.x() + p.B * 0.5;

    // 전체 그리기: 좌우 면에서 위·아래 단면을 잇는 수직 연결선 (구멍 면)
    // 선 끝은 내륜 안지름 쪽 필렛의 접점이라 필렛 호와 매끄럽게 이어진다 (왼쪽 r1, 오른쪽 r).
    if (p.drawFull) {
        const double cl = frontRadius(p);
        const double cr = backRadius(p);
        g.connLines.append(QLineF(xl, o.y() + rIn + cl, xl, o.y() - rIn - cl));
        g.connLines.append(QLineF(xr, o.y() + rIn + cr, xr, o.y() - rIn - cr));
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

QPainterPath AngularContactBearingTool::buildPath(const AngularContactBearingParams &p, const QPointF &o, double angleDeg) {
    QPainterPath path;
    AngularBearingGeometry g = build(p, o);
    rotateGeometry(g, o, angleDeg);
    if (g.upper.outline.empty()) return path;
    path.addPath(g.upper.hatchPath);
    path.addPath(g.lower.hatchPath);
    path.addEllipse(g.upper.ballCenter, g.upper.ballRadius, g.upper.ballRadius);
    path.addEllipse(g.lower.ballCenter, g.lower.ballRadius, g.lower.ballRadius);
    const AngularBearingHalfShape *hs[2] = {&g.upper, &g.lower};
    for (int i = 0; i < 2; ++i) {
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

void AngularContactBearingTool::activate(MyGraphicsScene *scene) {
    AbstractTool::activate(scene);

    ToolDefaults defaults(kToolNamespace, scene);
    AngularContactBearingParams saved;
    saved.name       = defaults.getString(QStringLiteral("Name"), saved.name);
    saved.d          = defaults.getDouble("D_in",  saved.d);
    saved.D          = defaults.getDouble("D_out", saved.D);
    saved.B          = defaults.getDouble("Width", saved.B);
    saved.r          = defaults.getDouble("R",     saved.r);
    saved.r1         = defaults.getDouble("R_front", saved.r1);
    saved.drawDims   = defaults.getBool("DrawDims",   saved.drawDims);
    saved.drawCenter = defaults.getBool("DrawCenter", saved.drawCenter);
    saved.drawHatch  = defaults.getBool("DrawHatch",  saved.drawHatch);
    saved.hatchScale = defaults.getDouble("HatchScale", 0.0);
    saved.drawFull   = defaults.getBool("DrawFull", saved.drawFull);

    AngularContactBearingDialog dlg(nullptr);
    dlg.setParams(saved);
    if (dlg.exec() != QDialog::Accepted) {
        // 취소: activate 시점에는 아직 toolFinished 시그널이 연결되기 전이라 바로 emit 하면
        // 무시되고 툴이 살아남아 기본값으로 베어링이 그려진다 → 입력을 막고 이벤트 루프로 종료를 미룬다.
        m_cancelled = true;
        QTimer::singleShot(0, this, &AngularContactBearingTool::finishTool);
        return;
    }
    m_params = dlg.params();
    defaults.put(QStringLiteral("Name"), m_params.name);
    defaults.put("D_in",  m_params.d);
    defaults.put("D_out", m_params.D);
    defaults.put("Width", m_params.B);
    defaults.put("R",     m_params.r);
    defaults.put("R_front", m_params.r1);
    defaults.put("DrawDims",   m_params.drawDims);
    defaults.put("DrawCenter", m_params.drawCenter);
    defaults.put("DrawHatch",  m_params.drawHatch);
    defaults.put("HatchScale", m_params.hatchScale);
    defaults.put("DrawFull",   m_params.drawFull);

    IAppContext *ctx = getContext();
    if (ctx && ctx->commandDock()) {
        ctx->commandDock()->logMessage(
            tr("앵귤러 볼베어링 %1 (d=%2, D=%3, B=%4, r=%5, r1=%6)")
                .arg(m_params.name).arg(m_params.d).arg(m_params.D).arg(m_params.B).arg(m_params.r).arg(m_params.r1),
            CommandDock::Command);
    }
    showPositionPrompt();
}

void AngularContactBearingTool::deactivate() {
    if (m_scene) {
        m_scene->setGhostPath(QPainterPath(), false);
        m_scene->clearOverlay();
    }
    AbstractTool::deactivate();
}

void AngularContactBearingTool::showPositionPrompt() {
    IAppContext *ctx = getContext();
    if (ctx && ctx->commandDock()) {
        ctx->commandDock()->showInteractivePrompt(
            tr(" 베어링 중심 위치 지정 (Enter=종료): "), {});
    }
}

void AngularContactBearingTool::finishTool() {
    if (m_scene) {
        m_scene->setGhostPath(QPainterPath(), false);
        m_scene->clearOverlay();
    }
    emit toolFinished();
}

void AngularContactBearingTool::ensureLayer(IAppContext *ctx, const QString &name, const QColor &color,
                                        const QString &linetype) {
    if (!ctx || !ctx->layerManager() || name.isEmpty()) return;
    if (ctx->layerManager()->getLayer(name)) return;
    Layer layer(name, color, 0.25, linetype, false, true, true, false);
    ctx->layerManager()->addLayer(layer);
}

QGraphicsItem *AngularContactBearingTool::finalizeItem(QGraphicsItem *item, const QString &layer) {
    if (!item) return nullptr;
    IAppContext *ctx = getContext();
    if (CadItem *cad = dynamic_cast<CadItem *>(item)) cad->setLayerName(layer);
    item->setParentItem(m_scene->getLayerRoot(layer));
    if (item->scene() == m_scene) m_scene->removeItem(item);
    if (ctx && ctx->undoStack()) ctx->undoStack()->push(new AddEntityCommand(m_scene, item));
    else                         m_scene->addItem(item);
    return item;
}

void AngularContactBearingTool::placeAt(const QPointF &origin) {
    IAppContext *ctx = getContext();
    if (m_cancelled) return;
    if (!m_scene || !ctx || !ctx->entityFactory() || !ctx->layerManager()) return;

    AngularBearingGeometry g = build(m_params, origin);
    rotateGeometry(g, origin, m_angleDeg);
    if (g.upper.outline.empty()) return;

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
    if (undo) undo->beginMacro(tr("앵귤러 볼베어링"));

    const AngularBearingHalfShape *halves[2] = {&g.upper, &g.lower};
    for (int i = 0; i < 2; ++i) {
        const AngularBearingHalfShape &h = *halves[i];
        finalizeItem(ef->createPolyline(h.outline, true, bodyPen, h.bulges), bodyLayer);
        finalizeItem(ef->createCircle(h.ballCenter, h.ballRadius, bodyPen), bodyLayer);
        for (int k = 0; k < h.seatLines.size(); ++k)
            finalizeItem(ef->createLine(h.seatLines.at(k), bodyPen), bodyLayer);
        if (m_params.drawCenter) {
            finalizeItem(ef->createLine(h.crossH, centerPen), centerLayer);
            finalizeItem(ef->createLine(h.crossV, centerPen), centerLayer);
        }
        if (m_params.drawHatch)
            finalizeItem(ef->createHatch(h.hatchPath, QStringLiteral("ANSI31"),
                                      m_params.hatchScale > 0.0 ? m_params.hatchScale
                                          : AngularContactBearingTable::autoHatchScale(m_params.d, m_params.D),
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
        ctx->commandDock()->logMessage(tr("앵귤러 볼베어링 %1 생성 완료.").arg(m_params.name),
                                       CommandDock::Info);
    }
    showPositionPrompt();
}

void AngularContactBearingTool::startAngleStep(const QPointF &origin) {
    m_baseOrigin = origin;
    m_awaitAngle = true;
    IAppContext *ctx = getContext();
    if (ctx && ctx->commandDock()) {
        ctx->commandDock()->showInteractivePrompt(
            tr(" 회전 각도 지정 (클릭=방향, 각도 입력, Enter=0°, F8=직교, Esc=취소): "), {});
    }
}

void AngularContactBearingTool::finishAngleStep(double angleDeg) {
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

void AngularContactBearingTool::cancelAngleStep() {
    m_awaitAngle = false;
    if (m_scene) {
        m_scene->setGhostPath(QPainterPath(), false);
        m_scene->clearOverlay();
    }
    showPositionPrompt();
}

double AngularContactBearingTool::angleFromPoint(const QPointF &p) const {
    const QPointF d = p - m_baseOrigin;
    if (qAbs(d.x()) < 1e-9 && qAbs(d.y()) < 1e-9) return 0.0;
    return qRadiansToDegrees(qAtan2(d.y(), d.x()));
}

bool AngularContactBearingTool::processCommand(const QString &command) {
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

void AngularContactBearingTool::mousePress(QPointF pos, Qt::MouseButton button) {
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

void AngularContactBearingTool::mouseMove(QPointF pos) {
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

void AngularContactBearingTool::keyPress(QKeyEvent *event) {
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

void AngularContactBearingTool::placeDirect(IAppContext *ctx, MyGraphicsScene *scene,
                                            const AngularContactBearingParams &params, const QPointF &origin,
                                            double angleDeg) {
    if (!ctx || !scene) return;
    AngularContactBearingTool t;
    t.setContext(ctx);
    t.m_scene = scene;
    t.m_params = params;
    t.m_angleDeg = angleDeg;
    t.placeAt(origin);
}
