#include "angledlinetool.h"
#include "cadcommands.h"
#include "commanddock.h"
#include "entityfactory.h"
#include "iappcontext.h"
#include "inputparser.h"
#include "layermanager.h"
#include "lineitem.h"
#include "linetypemanager.h"
#include "mygraphicsscene.h"
#include "snapmanager.h"
#include <QKeyEvent>
#include <QPainterPath>
#include <QUndoStack>
#include <QtMath>

double AngledLineTool::s_lastAngle = 90.0;

AngledLineTool::AngledLineTool(QObject *parent) : AbstractTool(parent) {}

AngledLineTool::~AngledLineTool() { cancelDrawing(); }

void AngledLineTool::activate(MyGraphicsScene *scene) {
  if (m_scene == scene)
    return;

  AbstractTool::activate(scene);
  m_step = 0;

  IAppContext *ctx = getContext();
  if (ctx && ctx->commandDock()) {
    ctx->commandDock()->setToolActive(true);
    ctx->commandDock()->logMessage(tr("각도선(ANGLE LINE)"), CommandDock::Command);
    ctx->commandDock()->showInteractivePrompt(tr(" 첫 번째 점(1)을 지정하세요 : "), {});
  }
}

void AngledLineTool::deactivate() {
  cancelDrawing();
  AbstractTool::deactivate();
}

bool AngledLineTool::computeApex(const QPointF &p1, const QPointF &p2,
                                 const QPointF &side, double angleDeg,
                                 QPointF &apex) {
  if (angleDeg <= 0.0 || angleDeg >= 180.0)
    return false;
  const QPointF d = p2 - p1;
  const double len = qSqrt(d.x() * d.x() + d.y() * d.y());
  if (len < 1e-6)
    return false;

  // 1-2 의 단위 법선. 점 3 이 있는 쪽을 향하도록 부호를 고른다.
  QPointF n(-d.y() / len, d.x() / len);
  const QPointF mid = (p1 + p2) / 2.0;
  const QPointF s = side - mid;
  if (s.x() * n.x() + s.y() * n.y() < 0.0)
    n = -n;

  const double h = (len / 2.0) / qTan(qDegreesToRadians(angleDeg) / 2.0);
  apex = mid + n * h;
  return true;
}

void AngledLineTool::showAnglePrompt() {
  IAppContext *ctx = getContext();
  if (ctx && ctx->commandDock()) {
    ctx->commandDock()->showInteractivePrompt(
        tr(" 1-3 선과 2-3 선 사이 각도 입력 (0~180) <%1> : ").arg(s_lastAngle), {});
  }
}

bool AngledLineTool::processCommand(const QString &cmd) {
  IAppContext *ctx = getContext();
  if (!ctx)
    return false;
  const QString input = cmd.trimmed();

  if (m_step == 3) {
    if (input.isEmpty()) {          // Enter → 마지막 각도
      finish(s_lastAngle);
      return true;
    }
    bool ok = false;
    const double a = input.toDouble(&ok);
    if (ok && a > 0.0 && a < 180.0) {
      finish(a);
      return true;
    }
    if (ctx->commandDock())
      ctx->commandDock()->logMessage(tr("각도는 0 보다 크고 180 보다 작아야 합니다."),
                                     CommandDock::Info);
    showAnglePrompt();
    return true;
  }

  if (input.isEmpty())
    return false;

  QPointF base;
  if (m_step == 1)
    base = m_p1;
  else if (m_step == 2)
    base = (m_p1 + m_p2) / 2.0;

  QPointF resultPos;
  const bool isOrtho = (ctx->snapManager() && ctx->snapManager()->isOrtho());
  if (ctx->parser() &&
      ctx->parser()->parseCoordinate(input, base, m_currentMousePos, isOrtho,
                                     resultPos)) {
    mousePress(resultPos, Qt::LeftButton);
    return true;
  }
  return false;
}

void AngledLineTool::mousePress(QPointF pos, Qt::MouseButton button) {
  if (!m_scene)
    return;

  if (button == Qt::RightButton) {
    if (m_step == 3) {              // 각도 입력 단계에서 우클릭 = 마지막 각도로 확정
      finish(s_lastAngle);
      return;
    }
    cancelDrawing();
    emit toolFinished();
    return;
  }
  if (button != Qt::LeftButton)
    return;

  IAppContext *ctx = getContext();
  QPointF snapped = pos;
  if (ctx && ctx->snapManager()) {
    QPointF base = (m_step == 1) ? m_p1 : QPointF();
    snapped = ctx->snapManager()->snapPoint(pos, m_scene, base).snappedPos;
  }

  if (m_step == 0) {
    m_p1 = snapped;
    m_step = 1;
    if (ctx && ctx->commandDock())
      ctx->commandDock()->showInteractivePrompt(tr(" 두 번째 점(2)을 지정하세요 : "), {});
  } else if (m_step == 1) {
    if (QLineF(m_p1, snapped).length() < 0.001)
      return;
    m_p2 = snapped;
    m_step = 2;
    if (ctx && ctx->commandDock())
      ctx->commandDock()->showInteractivePrompt(
          tr(" 꼭짓점이 놓일 쪽(1-2 의 위쪽/아래쪽) 점(3)을 지정하세요 : "), {});
  } else if (m_step == 2) {
    // 점 3 이 1-2 선 위에 있으면 방향을 알 수 없다
    const QPointF d = m_p2 - m_p1;
    const QPointF s = snapped - m_p1;
    const double cross = d.x() * s.y() - d.y() * s.x();
    if (qAbs(cross) < 1e-6 * QLineF(m_p1, m_p2).length())
      return;
    m_p3 = snapped;
    m_step = 3;
    updatePreview(m_p3);
    showAnglePrompt();
  }
  // m_step == 3 에서 좌클릭은 무시 (각도 입력 대기)
}

void AngledLineTool::mouseMove(QPointF pos) {
  if (!m_scene)
    return;

  QPointF snapped = pos;
  SnapType snapType = SnapType::None;
  IAppContext *ctx = getContext();
  if (ctx && ctx->snapManager()) {
    QPointF base = (m_step == 1) ? m_p1 : QPointF();
    SnapManager::SnapResult r = ctx->snapManager()->snapPoint(pos, m_scene, base);
    snapped = r.snappedPos;
    snapType = r.type;
  }
  m_currentMousePos = snapped;
  m_scene->setSnapMarker(m_currentMousePos, snapType);

  if (m_step == 1) {
    updateGhostLinePreview(QLineF(m_p1, m_currentMousePos), currentLayerName());
  } else if (m_step == 2) {
    m_scene->setGhostLine(QLineF(), false);
    updatePreview(m_currentMousePos);   // 마지막 각도로 미리보기
  }
}

void AngledLineTool::updatePreview(const QPointF &side) {
  QPointF apex;
  if (!computeApex(m_p1, m_p2, side, s_lastAngle, apex)) {
    m_scene->setGhostPath(QPainterPath(), false);
    return;
  }
  QPainterPath path;
  path.moveTo(m_p1);
  path.lineTo(apex);
  path.lineTo(m_p2);
  updateGhostPreview(path, currentLayerName());
}

void AngledLineTool::finish(double angleDeg) {
  if (!m_scene) {
    cancelDrawing();
    emit toolFinished();
    return;
  }

  QPointF apex;
  IAppContext *ctx = getContext();
  if (computeApex(m_p1, m_p2, m_p3, angleDeg, apex) && ctx &&
      ctx->entityFactory() && ctx->layerManager() && ctx->lineTypeManager()) {
    s_lastAngle = angleDeg;
    Layer *curLayer = ctx->layerManager()->getCurrentLayer();
    if (curLayer) {
      QPen pen(curLayer->color());
      pen.setWidthF(curLayer->weight());
      const QString lt = curLayer->linetype();
      if (lt == "Continuous" || lt == "Continous") {
        pen.setStyle(Qt::SolidLine);
      } else {
        pen.setStyle(Qt::CustomDashLine);
        QVector<qreal> pattern = ctx->lineTypeManager()->getQtDashPattern(lt);
        if (!pattern.isEmpty())
          pen.setDashPattern(pattern);
        else
          pen.setStyle(Qt::SolidLine);
      }

      QUndoStack *undo = ctx->undoStack();
      if (undo)
        undo->beginMacro(tr("각도선"));

      const QLineF lines[2] = {QLineF(m_p1, apex), QLineF(m_p2, apex)};
      for (const QLineF &ln : lines) {
        QGraphicsItem *item = ctx->entityFactory()->createLine(ln, pen);
        if (!item)
          continue;
        if (LineItem *li = dynamic_cast<LineItem *>(item))
          li->setLayerName(curLayer->name());
        item->setParentItem(m_scene->getLayerRoot(curLayer->name()));
        if (item->scene() == m_scene)
          m_scene->removeItem(item);
        if (undo)
          undo->push(new AddEntityCommand(m_scene, item));
        else
          m_scene->addItem(item);
      }

      if (undo)
        undo->endMacro();

      if (ctx->commandDock()) {
        ctx->commandDock()->logMessage(
            tr("각도선 생성: 각도 %1°, 꼭짓점 (%2, %3)")
                .arg(angleDeg)
                .arg(apex.x(), 0, 'f', 3)
                .arg(apex.y(), 0, 'f', 3),
            CommandDock::Info);
        ctx->commandDock()->setPrompt(QStringLiteral(" Command : "));
      }
    }
  }

  cancelDrawing();
  emit toolFinished();
}

void AngledLineTool::cancelDrawing() {
  m_step = 0;
  if (m_scene) {
    m_scene->setGhostLine(QLineF(), false);
    m_scene->setGhostPath(QPainterPath(), false);
    m_scene->clearOverlay();
  }
}

void AngledLineTool::mouseRelease(QPointF, Qt::MouseButton) {}

void AngledLineTool::keyPress(QKeyEvent *event) {
  if (event->key() == Qt::Key_Escape) {
    cancelDrawing();
    emit toolFinished();
  } else {
    AbstractTool::keyPress(event);
  }
}
