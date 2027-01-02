#include "slot2tool.h"
#include "cadcommands.h"
#include "caditem.h"
#include "commanddock.h"
#include "drawingsettingscommand.h"
#include "entityfactory.h"
#include "iappcontext.h"
#include "inputparser.h"
#include "layerselectbox.h"
#include "mygraphicsscene.h"
#include "polylineitem.h"
#include "slottool.h"
#include "snapmanager.h"
#include "tooldefaults.h"

#include <QKeyEvent>
#include <QTimer>
#include <QUndoStack>
#include <QtMath>

#include <cmath>

namespace {
// 도면별 기본값 저장 이름
const char *const kToolNamespace = "Slot2Tool";
// 2점이 이보다 가까우면 잘못 누른 것으로 본다 (mm)
const double kMinPointGap = 0.001;
// 중심선 끝에서 치수선까지 (mm, 축척 1 기준)
const double kDimGap = 8.0;

// 중심에서 중심선 끝까지의 길이. 외형 밖으로 나가는 길이는 구멍 도구와 같다
double centerLineReach(double width) {
    const double r = width / 2.0;
    return r + qMax(2.0, r * 0.1);
}

// 치수선 방향을 -90 초과 90 이하로 맞춘다. 반대로 둔 방향(예: 135도)이면 글자가 거꾸로 선다
double readableAngle(double deg) {
    double a = std::fmod(deg, 180.0);
    if (a > 90.0 + 1e-6) a -= 180.0;
    if (a <= -90.0 + 1e-6) a += 180.0;
    return a;
}
}

Slot2Tool::Slot2Tool(QObject *parent) : AbstractTool(parent) {}

void Slot2Tool::activate(MyGraphicsScene *scene) {
    if (m_scene == scene) return;
    AbstractTool::activate(scene);
    m_state = WaitDialog;
    // toolFinished 는 activate 가 끝난 뒤 연결되므로, 취소가 전달되도록 창을 한 박자 늦게 띄운다
    QTimer::singleShot(0, this, &Slot2Tool::openDialog);
}

void Slot2Tool::openDialog() {
    if (!m_scene || m_state != WaitDialog) return;   // 그 사이 다른 도구로 바뀜
    IAppContext *ctx = getContext();
    ToolDefaults defaults(kToolNamespace, m_scene);

    Slot2Options o;
    o.width = defaults.getDouble("Width", o.width);
    o.length = defaults.getDouble("Length", o.length);
    o.base = defaults.getInt("Base", o.base);
    o.centerLine = defaults.getBool("CenterLine", o.centerLine);
    o.dimensions = defaults.getBool("Dimensions", o.dimensions);
    o.layer = defaults.getString("Layer", o.layer);
    o.dimLayer = defaults.getString("DimLayer", o.dimLayer);

    Slot2Dialog dlg(ctx ? ctx->layerManager() : nullptr);
    dlg.setOptions(o);
    const bool accepted = dlg.exec() == QDialog::Accepted;
    if (!m_scene) return;                            // 창이 떠 있는 동안 도면이 닫힘
    if (!accepted) {
        finishTool();
        return;
    }

    m_options = dlg.options();
    defaults.put("Width", m_options.width);
    defaults.put("Length", m_options.length);
    defaults.put("Base", m_options.base);
    defaults.put("CenterLine", m_options.centerLine);
    defaults.put("Dimensions", m_options.dimensions);
    defaults.put("Layer", m_options.layer);
    defaults.put("DimLayer", m_options.dimLayer);

    if (ctx && ctx->commandDock()) {
        ctx->commandDock()->setToolActive(true);
        ctx->commandDock()->logMessage(tr("장공2(SLOT2)"), CommandDock::Command);
    }
    restart();
}

void Slot2Tool::deactivate() {
    clearPreview();
    AbstractTool::deactivate();
}

void Slot2Tool::restart() {
    clearPreview();
    m_state = (m_options.base == Slot2Options::TwoPoints) ? WaitFirstPoint : WaitBase;
    showPrompt();
}

void Slot2Tool::showPrompt() {
    IAppContext *ctx = getContext();
    if (!ctx || !ctx->commandDock()) return;

    QString text;
    switch (m_state) {
    case WaitDialog:
        return;
    case WaitBase:
        if (m_options.base == Slot2Options::Left)
            text = tr(" 왼쪽 반원 중심 지정 (Enter=종료) : ");
        else if (m_options.base == Slot2Options::Right)
            text = tr(" 오른쪽 반원 중심 지정 (Enter=종료) : ");
        else
            text = tr(" 장공 중앙 지정 (Enter=종료) : ");
        break;
    case WaitFirstPoint:
        text = tr(" 첫 번째 점 지정 (Enter=종료) : ");
        break;
    case WaitSecondPoint:
        text = tr(" 두 번째 점 지정 (두 점의 중앙에 장공) : ");
        break;
    case WaitAngle:
        text = tr(" 회전값 입력 또는 방향 클릭 <0> : ");
        break;
    }
    ctx->commandDock()->showInteractivePrompt(text, {});
}

QLineF Slot2Tool::arcCenters(const Slot2Options &o, const QPointF &base, double angleDeg) {
    const double rad = qDegreesToRadians(angleDeg);
    const QPointF along(o.length * qCos(rad), o.length * qSin(rad));
    if (o.base == Slot2Options::Left) return QLineF(base, base + along);
    if (o.base == Slot2Options::Right) return QLineF(base - along, base);
    return QLineF(base - along / 2.0, base + along / 2.0);   // 중앙, 2점
}

QList<QLineF> Slot2Tool::centerLines(const QLineF &centers, double width) {
    QList<QLineF> lines;
    const double length = centers.length();
    if (length <= 0.0) return lines;

    const double half = centerLineReach(width);
    const QPointF u((centers.dx() / length) * half, (centers.dy() / length) * half);
    const QPointF n(-u.y(), u.x());

    lines.append(QLineF(centers.p1() - u, centers.p2() + u));
    lines.append(QLineF(centers.p1() - n, centers.p1() + n));
    lines.append(QLineF(centers.p2() - n, centers.p2() + n));
    return lines;
}

QList<MyDimension> Slot2Tool::dimensions(const Slot2Options &o, const QLineF &centers, double scale) {
    QList<MyDimension> dims;
    const double length = centers.length();
    if (length <= 0.0) return dims;

    const QPointF u(centers.dx() / length, centers.dy() / length);   // 장공 오른쪽
    const QPointF down(u.y(), -u.x());                               // 장공 아래쪽
    const double reach = centerLineReach(o.width);
    const double away = reach + kDimGap * (scale > 0.0 ? scale : 1.0);
    const double angle = qRadiansToDegrees(qAtan2(u.y(), u.x()));

    // 중심 거리. 중심선이 있으면 그 아래 끝에서 보조선을 시작해 중심선과 겹치지 않게 한다
    const QPointF from = o.centerLine ? down * reach : QPointF();
    MyDimension pitch{MyVector(centers.p1() + from), MyVector(centers.p2() + from),
                      MyVector(centers.center() + down * away), QString()};
    pitch.fixedAngle = readableAngle(angle);

    // 폭. 오른쪽 반원이 직선과 만나는 위아래 점을 잰다
    const QPointF side = down * (o.width / 2.0);
    MyDimension across{MyVector(centers.p2() + side), MyVector(centers.p2() - side),
                       MyVector(centers.p2() + u * away), QString()};
    across.fixedAngle = readableAngle(angle + 90.0);

    dims << pitch << across;
    for (int i = 0; i < dims.size(); ++i) {
        dims[i].dimensionType = DimensionType::Linear;
        dims[i].useFixedAngle = true;
    }
    return dims;
}

void Slot2Tool::acceptPoint(const QPointF &pos) {
    if (m_state == WaitBase) {
        setBase(pos);
    } else if (m_state == WaitFirstPoint) {
        m_firstPoint = pos;
        m_state = WaitSecondPoint;
        showPrompt();
    } else if (m_state == WaitSecondPoint) {
        if (QLineF(m_firstPoint, pos).length() < kMinPointGap) {
            showPrompt();      // 같은 점이면 다시 받는다
            return;
        }
        setBase((m_firstPoint + pos) / 2.0);
    }
}

void Slot2Tool::setBase(const QPointF &pos) {
    m_base = pos;
    m_state = WaitAngle;
    updateGhostPreview(buildGhost(m_base, 0.0), resolveLayerName(getContext(), m_options.layer));
    showPrompt();
}

QPointF Slot2Tool::snapBase() const {
    if (m_state == WaitAngle) return m_base;
    if (m_state == WaitSecondPoint) return m_firstPoint;
    return QPointF();
}

double Slot2Tool::angleBetween(const QPointF &from, const QPointF &to) {
    const QPointF d = to - from;
    if (qAbs(d.x()) < 1e-9 && qAbs(d.y()) < 1e-9) return 0.0;
    return qRadiansToDegrees(qAtan2(d.y(), d.x()));
}

QPainterPath Slot2Tool::buildGhost(const QPointF &base, double angleDeg) const {
    const QLineF centers = arcCenters(m_options, base, angleDeg);
    MyPolyline poly;
    poly.isClosed = true;
    if (!SlotTool::computeSlot(centers.p1(), centers.p2(), m_options.width,
                               poly.vertices, poly.bulges))
        return QPainterPath();
    PolylineItem preview(poly);
    QPainterPath path = preview.geometryPath();
    if (m_options.centerLine) {
        const QList<QLineF> lines = centerLines(centers, m_options.width);
        for (int i = 0; i < lines.size(); ++i) {
            path.moveTo(lines.at(i).p1());
            path.lineTo(lines.at(i).p2());
        }
    }
    return path;
}

bool Slot2Tool::processCommand(const QString &command) {
    const QString cmd = command.trimmed();
    IAppContext *ctx = getContext();
    if (!ctx || m_state == WaitDialog) return false;

    if (m_state == WaitAngle) {
        bool ok = true;
        const double angle = cmd.isEmpty() ? 0.0 : cmd.toDouble(&ok);
        if (!ok || !qIsFinite(angle)) return false;
        placeSlot(angle);
        return true;
    }

    if (cmd.isEmpty()) {
        if (m_state != WaitSecondPoint) finishTool();
        return true;
    }

    // 2점의 두 번째는 첫 점을 기준으로 한 상대 좌표·거리<각도도 받는다
    QPointF result;
    if (ctx->parser() &&
        ctx->parser()->parseCoordinate(cmd, snapBase(), m_currentPos, false, result)) {
        acceptPoint(result);
        return true;
    }
    return false;
}

void Slot2Tool::mousePress(QPointF pos, Qt::MouseButton button) {
    if (!m_scene || m_state == WaitDialog) return;
    if (button == Qt::RightButton) {
        finishTool();
        return;
    }
    if (button != Qt::LeftButton) return;

    IAppContext *ctx = getContext();
    QPointF snapped = pos;
    if (ctx && ctx->snapManager()) {
        snapped = ctx->snapManager()->snapPoint(pos, m_scene, snapBase()).snappedPos;
    }
    if (m_state == WaitAngle)
        placeSlot(angleBetween(m_base, snapped));
    else
        acceptPoint(snapped);
}

void Slot2Tool::mouseMove(QPointF pos) {
    if (!m_scene || m_state == WaitDialog) return;

    IAppContext *ctx = getContext();
    QPointF snapped = pos;
    SnapType snapType = SnapType::None;
    if (ctx && ctx->snapManager()) {
        const SnapManager::SnapResult res = ctx->snapManager()->snapPoint(pos, m_scene, snapBase());
        snapped = res.snappedPos;
        snapType = res.type;
    }
    m_currentPos = snapped;

    // 2점의 첫 점은 장공 자리가 아니므로 미리보기 없이 스냅 표시만 한다
    QPainterPath ghost;
    if (m_state == WaitAngle) {
        ghost = buildGhost(m_base, angleBetween(m_base, snapped));
    } else if (m_state == WaitSecondPoint) {
        ghost = buildGhost((m_firstPoint + snapped) / 2.0, 0.0);
        ghost.moveTo(m_firstPoint);      // 두 점을 잇는 안내선
        ghost.lineTo(snapped);
    } else if (m_state == WaitBase) {
        ghost = buildGhost(snapped, 0.0);
    }
    updateGhostPreview(ghost, resolveLayerName(ctx, m_options.layer));
    m_scene->setSnapMarker(snapped, snapType);
}

void Slot2Tool::addItem(IAppContext *ctx, MyGraphicsScene *scene, QGraphicsItem *item, const QString &layerName) {
    if (!item) return;
    if (CadItem *cad = dynamic_cast<CadItem *>(item))
        cad->setLayerName(layerName);
    item->setParentItem(scene->getLayerRoot(layerName));
    if (item->scene() == scene) scene->removeItem(item);

    if (ctx && ctx->undoStack())
        ctx->undoStack()->push(new AddEntityCommand(scene, item));
    else
        scene->addItem(item);
}

void Slot2Tool::addMarks(IAppContext *ctx, MyGraphicsScene *scene, const Slot2Options &o, const QLineF &centers) {
    if (!ctx || !scene || !ctx->entityFactory()) return;
    // 고른 레이어가 없으면 현재 레이어
    const QString layer = resolveLayerName(ctx, o.layer);
    if (o.centerLine) {
        // 중심선은 도면 설정의 중심선 레이어 (구멍 도구와 같음)
        const QString centerLayer = resolveLayerName(ctx, DrawingSettingsCommand::s_centerLineLayer);
        const QPen centerPen = layerPenFor(ctx, centerLayer);
        const QList<QLineF> lines = centerLines(centers, o.width);
        for (int i = 0; i < lines.size(); ++i)
            addItem(ctx, scene, ctx->entityFactory()->createLine(lines.at(i), centerPen), centerLayer);
    }
    if (o.dimensions) {
        // 고른 레이어 > 치수 스타일의 레이어 > 장공과 같은 레이어 (기계 도구와 같음)
        DraftLayers pick;
        pick.outline = layer;
        pick.dim = o.dimLayer;
        const QString dimLayer = pick.resolved(ctx->layerManager(), scene, layer).dim;
        const QPen dimPen = layerPenFor(ctx, dimLayer);
        const QList<MyDimension> dims = dimensions(o, centers, scene->drawingScale());
        for (int i = 0; i < dims.size(); ++i) {
            QGraphicsItem *item = ctx->entityFactory()->createDimension(dims.at(i), dimPen);
            if (CadItem *cad = dynamic_cast<CadItem *>(item))
                cad->setGripsVisible(false);
            addItem(ctx, scene, item, dimLayer);
        }
    }
}

void Slot2Tool::placeSlot(double angleDeg) {
    IAppContext *ctx = getContext();
    if (!m_scene || !ctx || !ctx->entityFactory()) return;

    const QLineF centers = arcCenters(m_options, m_base, angleDeg);
    std::vector<MyVector> vertices;
    std::vector<double> bulges;
    if (!SlotTool::computeSlot(centers.p1(), centers.p2(), m_options.width, vertices, bulges))
        return;

    // 고른 레이어가 없으면 현재 레이어
    const QString layer = resolveLayerName(ctx, m_options.layer);
    QUndoStack *undo = ctx->undoStack();
    if (undo) undo->beginMacro(tr("장공2"));
    QGraphicsItem *slot = ctx->entityFactory()->createPolyline(vertices, true, layerPenFor(ctx, layer), bulges);
    addItem(ctx, m_scene, slot, layer);
    addMarks(ctx, m_scene, m_options, centers);
    SlotTool::cutThrough(ctx, m_scene, slot, centers.p1(), centers.p2(), m_options.width);
    if (undo) undo->endMacro();

    if (ctx->commandDock())
        ctx->commandDock()->logMessage(tr("장공 생성 완료."), CommandDock::Info);
    restart();
}

void Slot2Tool::clearPreview() {
    if (!m_scene) return;
    m_scene->setGhostPath(QPainterPath(), false);
    m_scene->clearOverlay();
}

void Slot2Tool::finishTool() {
    clearPreview();
    emit toolFinished();
}

void Slot2Tool::keyPress(QKeyEvent *event) {
    if (event->key() == Qt::Key_Escape) {
        finishTool();
        return;
    }
    AbstractTool::keyPress(event);
}
