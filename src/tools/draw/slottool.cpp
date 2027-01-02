#include "slottool.h"
#include "cadcommands.h"
#include "caditem.h"
#include "commanddock.h"
#include "entityfactory.h"
#include "iappcontext.h"
#include "inputparser.h"
#include "mygraphicsscene.h"
#include "polylineitem.h"
#include "slot2tool.h"
#include "slotcut.h"
#include "snapmanager.h"
#include "tooldefaults.h"

#include <QKeyEvent>
#include <QLineF>
#include <QUndoStack>

namespace {
// 도면별 기본값 저장 이름
const char *const kToolNamespace = "SlotTool";
// 이보다 작은 폭·중심 거리는 그리지 않는다 (mm)
const double kMinSize = 0.001;
}

SlotTool::SlotTool(QObject *parent) : AbstractTool(parent) {}

void SlotTool::activate(MyGraphicsScene *scene) {
    if (m_scene == scene) return;
    AbstractTool::activate(scene);

    // 이 도면에서 마지막으로 쓴 폭과 옵션을 기본값으로 쓴다
    ToolDefaults defaults(kToolNamespace, scene);
    m_width = defaults.getDouble("Width", m_width);
    m_centerLine = defaults.getBool("CenterLine", m_centerLine);
    m_dimensions = defaults.getBool("Dimensions", m_dimensions);
    m_state = WaitWidth;

    IAppContext *ctx = getContext();
    if (ctx && ctx->commandDock()) {
        ctx->commandDock()->setToolActive(true);
        ctx->commandDock()->logMessage(tr("장공(SLOT)"), CommandDock::Command);
    }
    showPrompt();
}

void SlotTool::deactivate() {
    clearPreview();
    AbstractTool::deactivate();
}

void SlotTool::showPrompt() {
    IAppContext *ctx = getContext();
    if (!ctx || !ctx->commandDock()) return;

    QString text;
    QStringList options;
    if (m_state == WaitWidth) {
        // 폭은 mm 로 들고 있으므로 도면 단위로 바꿔 보여 준다
        const double unit = ctx->parser() ? ctx->parser()->unitScale() : 1.0;
        const QString on = tr("켬"), off = tr("끔");
        text = tr(" 장공 폭 입력 <%1>  (중심선=%2, 치수선=%3) : ")
                   .arg(QString::number(m_width / unit), m_centerLine ? on : off, m_dimensions ? on : off);
        options << tr("중심선(C)") << tr("치수선(D)");
    } else if (m_state == WaitFirst) {
        text = tr(" 첫 번째 반원 중심 지정 (Enter=종료) : ");
    } else {
        text = tr(" 두 번째 반원 중심 지정 : ");
    }
    ctx->commandDock()->showInteractivePrompt(text, options);
}

bool SlotTool::computeSlot(const QPointF &c1, const QPointF &c2, double width,
                           std::vector<MyVector> &vertices,
                           std::vector<double> &bulges) {
    vertices.clear();
    bulges.clear();

    const double dx = c2.x() - c1.x();
    const double dy = c2.y() - c1.y();
    const double length = QLineF(c1, c2).length();
    if (length < kMinSize || width < kMinSize) return false;

    // 진행 방향(c1 → c2)의 왼쪽 법선 x 반지름
    const double r = width / 2.0;
    const double nx = -dy / length * r;
    const double ny =  dx / length * r;

    // 반시계 방향: 오른쪽 직선 → 끝 반원 → 왼쪽 직선 → 시작 반원
    vertices.push_back(MyVector(c1.x() - nx, c1.y() - ny));
    vertices.push_back(MyVector(c2.x() - nx, c2.y() - ny));
    vertices.push_back(MyVector(c2.x() + nx, c2.y() + ny));
    vertices.push_back(MyVector(c1.x() + nx, c1.y() + ny));

    // bulge = tan(사잇각 / 4). 반원은 tan(45도) = 1, 양수 = 반시계
    bulges.push_back(0.0);
    bulges.push_back(1.0);
    bulges.push_back(0.0);
    bulges.push_back(1.0);
    return true;
}

void SlotTool::cutThrough(IAppContext *ctx, MyGraphicsScene *scene, QGraphicsItem *slot,
                          const QPointF &c1, const QPointF &c2, double width) {
    PolylineItem *poly = dynamic_cast<PolylineItem *>(slot);
    const double length = QLineF(c1, c2).length();
    if (!poly || length < kMinSize) return;
    // 안쪽 점은 중심선을 비켜 잡는다 (중심선 위면 어느 쪽 공간인지 흔들린다)
    const QPointF u = (c2 - c1) / length;
    const QPointF n(-u.y(), u.x());
    SlotCut::apply(ctx, scene, poly->geometryPath(), (c1 + c2) / 2.0 + n * (width * 0.25));
}

QPainterPath SlotTool::buildGhost(const QPointF &c2) const {
    MyPolyline poly;
    poly.isClosed = true;
    if (!computeSlot(m_first, c2, m_width, poly.vertices, poly.bulges))
        return QPainterPath();
    // 실제 객체와 같은 계산을 써서 미리보기와 결과가 어긋나지 않게 한다
    PolylineItem preview(poly);
    QPainterPath path = preview.geometryPath();
    if (m_centerLine) {
        const QList<QLineF> lines = Slot2Tool::centerLines(markCenters(c2), m_width);
        for (int i = 0; i < lines.size(); ++i) {
            path.moveTo(lines.at(i).p1());
            path.lineTo(lines.at(i).p2());
        }
    }
    return path;
}

QLineF SlotTool::markCenters(const QPointF &c2) const {
    // 오른쪽에서 왼쪽으로 찍어도 치수가 장공 아래와 오른쪽에 놓이게 한다 (세로 장공은 아래 → 위)
    const double dx = c2.x() - m_first.x();
    const bool backward = qAbs(dx) < 1e-9 ? c2.y() < m_first.y() : dx < 0.0;
    return backward ? QLineF(c2, m_first) : QLineF(m_first, c2);
}

bool SlotTool::toggleOption(const QString &cmd) {
    const QString key = cmd.toUpper();
    ToolDefaults defaults(kToolNamespace, m_scene);
    if (key == QLatin1String("C") || key == tr("중심선") || key == tr("중심선(C)")) {
        m_centerLine = !m_centerLine;
        defaults.put("CenterLine", m_centerLine);
    } else if (key == QLatin1String("D") || key == tr("치수선") || key == tr("치수선(D)")) {
        m_dimensions = !m_dimensions;
        defaults.put("Dimensions", m_dimensions);
    } else {
        return false;
    }
    showPrompt();      // 바뀐 상태를 보여 주고 폭을 계속 기다린다
    return true;
}

bool SlotTool::processCommand(const QString &command) {
    const QString cmd = command.trimmed();
    IAppContext *ctx = getContext();
    if (!ctx) return false;

    if (m_state == WaitWidth) {
        if (toggleOption(cmd)) return true;
        if (!cmd.isEmpty()) {
            bool ok = false;
            const double value = cmd.toDouble(&ok);
            const double unit = ctx->parser() ? ctx->parser()->unitScale() : 1.0;
            if (!ok || value * unit < kMinSize) return false;
            m_width = value * unit;   // inch 도면이면 mm 로 환산
            ToolDefaults defaults(kToolNamespace, m_scene);
            defaults.put("Width", m_width);
        }
        m_state = WaitFirst;
        showPrompt();
        return true;
    }

    // 첫 중심을 기다릴 때 Enter 만 누르면 끝낸다
    if (cmd.isEmpty()) {
        if (m_state == WaitFirst) finishTool();
        return true;
    }

    // 두 번째 점은 첫 중심을 기준으로 한 상대 좌표·거리<각도도 받는다
    const QPointF base = (m_state == WaitSecond) ? m_first : QPointF(0, 0);
    QPointF result;
    if (ctx->parser() &&
        ctx->parser()->parseCoordinate(cmd, base, m_currentPos, false, result)) {
        acceptPoint(result);
        return true;
    }
    return false;
}

void SlotTool::acceptPoint(const QPointF &pos) {
    if (m_state == WaitFirst) {
        m_first = pos;
        m_currentPos = pos;
        m_state = WaitSecond;
        showPrompt();
    } else if (m_state == WaitSecond) {
        createSlot(pos);
    }
}

void SlotTool::mousePress(QPointF pos, Qt::MouseButton button) {
    if (!m_scene) return;
    if (button == Qt::RightButton) {
        finishTool();
        return;
    }
    if (button != Qt::LeftButton) return;

    // 폭을 묻는 중에 클릭하면 표시된 기본값으로 정하고 넘어간다
    if (m_state == WaitWidth) {
        m_state = WaitFirst;
        showPrompt();
        return;
    }

    IAppContext *ctx = getContext();
    QPointF snapped = pos;
    if (ctx && ctx->snapManager()) {
        const QPointF base = (m_state == WaitSecond) ? m_first : QPointF();
        snapped = ctx->snapManager()->snapPoint(pos, m_scene, base).snappedPos;
    }
    acceptPoint(snapped);
}

void SlotTool::mouseMove(QPointF pos) {
    if (!m_scene) return;

    IAppContext *ctx = getContext();
    m_currentPos = pos;
    SnapType snapType = SnapType::None;
    if (ctx && ctx->snapManager()) {
        const QPointF base = (m_state == WaitSecond) ? m_first : QPointF();
        const SnapManager::SnapResult res =
            ctx->snapManager()->snapPoint(pos, m_scene, base);
        m_currentPos = res.snappedPos;
        snapType = res.type;
    }
    if (m_state == WaitSecond)
        updateGhostPreview(buildGhost(m_currentPos), currentLayerName());
    m_scene->setSnapMarker(m_currentPos, snapType);
}

void SlotTool::createSlot(const QPointF &c2) {
    IAppContext *ctx = getContext();
    if (!m_scene || !ctx || !ctx->entityFactory()) return;

    std::vector<MyVector> vertices;
    std::vector<double> bulges;
    if (!computeSlot(m_first, c2, m_width, vertices, bulges)) {
        showPrompt();   // 두 중심이 같으면 두 번째 점을 다시 받는다
        return;
    }

    const QString layerName = currentLayerName();
    QGraphicsItem *item = ctx->entityFactory()->createPolyline(
        vertices, true, currentLayerPen(), bulges);
    if (!item) return;

    if (CadItem *cad = dynamic_cast<CadItem *>(item))
        cad->setLayerName(layerName);
    item->setParentItem(m_scene->getLayerRoot(layerName));
    if (item->scene() == m_scene) m_scene->removeItem(item);

    QUndoStack *undo = ctx->undoStack();
    if (undo) {
        undo->beginMacro(tr("장공"));
        undo->push(new AddEntityCommand(m_scene, item));
    } else {
        m_scene->addItem(item);
    }
    // 중심선·치수: 치수 레이어는 치수 스타일을 따르고, 없으면 장공과 같은 레이어
    Slot2Options marks;
    marks.width = m_width;
    marks.centerLine = m_centerLine;
    marks.dimensions = m_dimensions;
    marks.layer = layerName;
    Slot2Tool::addMarks(ctx, m_scene, marks, markCenters(c2));
    cutThrough(ctx, m_scene, item, m_first, c2, m_width);
    if (undo) undo->endMacro();

    if (ctx->commandDock())
        ctx->commandDock()->logMessage(tr("장공 생성 완료."), CommandDock::Info);

    clearPreview();
    m_state = WaitFirst;   // 같은 폭으로 계속 배치
    showPrompt();
}

void SlotTool::clearPreview() {
    if (!m_scene) return;
    m_scene->setGhostPath(QPainterPath(), false);
    m_scene->clearOverlay();
}

void SlotTool::finishTool() {
    clearPreview();
    m_state = WaitWidth;
    emit toolFinished();
}

void SlotTool::keyPress(QKeyEvent *event) {
    if (event->key() == Qt::Key_Escape) {
        finishTool();
        return;
    }
    AbstractTool::keyPress(event);
}
