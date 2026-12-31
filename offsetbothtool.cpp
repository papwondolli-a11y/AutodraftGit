#include "offsetbothtool.h"

#include "cadcommands.h"
#include "caditem.h"
#include "commanddock.h"
#include "entityfactory.h"
#include "iappcontext.h"
#include "mygraphicsscene.h"
#include "multilinetagutil.h"

#include <QKeyEvent>
#include <QUndoStack>
#include <cmath>

// 처음에는 기억된 거리가 없다
double OffsetBothTool::s_lastDistance = 0.0;

OffsetBothTool::OffsetBothTool(QObject *parent)
    : AbstractTool(parent), m_currentState(State_WaitingForDistance) {}

OffsetBothTool::~OffsetBothTool() {}

void OffsetBothTool::activate(MyGraphicsScene *scene) {
  if (m_scene == scene)
    return;

  AbstractTool::activate(scene);
  m_currentState = State_WaitingForDistance;

  // 이전 선택을 지우고 새로 시작
  if (m_scene) {
    hideGripsOfSelectedItems();
    m_scene->clearSelection();
  }
  updatePrompt();
}

void OffsetBothTool::deactivate() {
  // 남아 있는 미리보기 제거
  if (m_scene)
    m_scene->clearOverlay();

  IAppContext *ctx = getContext();
  if (ctx && ctx->commandDock())
    ctx->commandDock()->setPrompt(" Command : ");

  AbstractTool::deactivate();
}

void OffsetBothTool::mousePress(QPointF pos, Qt::MouseButton button) {
  if (!m_scene)
    return;

  // 우클릭 = 종료
  if (button == Qt::RightButton) {
    emit toolFinished();
    return;
  }
  if (button != Qt::LeftButton)
    return;

  if (m_currentState == State_WaitingForDistance) {
    // 거리를 입력하지 않고 클릭하면 마지막 거리를 그대로 사용
    if (s_lastDistance > 0.0)
      m_currentState = State_SelectingObject;
    else
      warn(tr("옵셋 거리를 먼저 입력하세요."));
    updatePrompt();
    return;
  }

  // 객체 선택 단계 : 선택 즉시 양쪽으로 옵셋하고 다음 객체를 기다린다
  CadItem *item = cadItemAt(pos);
  if (!item)
    return;
  executeOffsetBoth(item);
  updateGhostPreview(QPainterPath(), QString());
  updatePrompt();
}

void OffsetBothTool::mouseMove(QPointF pos) {
  if (!m_scene || m_currentState != State_SelectingObject)
    return;

  // 커서 아래 객체가 있으면 양쪽 옵셋 결과를 미리 보여준다
  QPainterPath preview;
  QString layerName;
  CadItem *item = cadItemAt(pos);
  if (item) {
    const double half = s_lastDistance / 2.0;
    OffsetBothGeometry::Shape shape;
    if (OffsetBothGeometry::offset(item->getEntityData(), half, shape) ==
        OffsetBothGeometry::Ok)
      preview.addPath(OffsetBothGeometry::toPath(shape));
    if (OffsetBothGeometry::offset(item->getEntityData(), -half, shape) ==
        OffsetBothGeometry::Ok)
      preview.addPath(OffsetBothGeometry::toPath(shape));
    layerName = item->layerName();
  }
  updateGhostPreview(preview, layerName);
}

bool OffsetBothTool::processCommand(const QString &command) {
  const QString text = command.trimmed();

  if (m_currentState == State_WaitingForDistance) {
    // 빈 엔터 = 마지막 거리 사용
    if (text.isEmpty()) {
      if (s_lastDistance > 0.0)
        m_currentState = State_SelectingObject;
      else
        warn(tr("옵셋 거리를 먼저 입력하세요."));
      updatePrompt();
      return true;
    }

    // 숫자 입력 = 전체 폭
    bool ok = false;
    const double value = text.toDouble(&ok);
    if (ok) {
      if (std::isfinite(value) && value > 0.0) {
        s_lastDistance = value;
        m_currentState = State_SelectingObject;
      } else {
        warn(tr("옵셋 거리는 0보다 커야 합니다."));
      }
      updatePrompt();
      return true;
    }
  } else if (text.isEmpty()) {
    // 객체 선택 단계에서 빈 엔터 = 종료
    emit toolFinished();
    return true;
  }
  return AbstractTool::processCommand(command);
}

void OffsetBothTool::keyPress(QKeyEvent *event) {
  if (event->key() == Qt::Key_Escape)
    emit toolFinished();
  else
    AbstractTool::keyPress(event);
}

void OffsetBothTool::updatePrompt() {
  IAppContext *ctx = getContext();
  if (!ctx || !ctx->commandDock())
    return;

  ctx->commandDock()->setToolActive(true);

  if (m_currentState == State_WaitingForDistance) {
    if (s_lastDistance > 0.0) {
      ctx->commandDock()->showInteractivePrompt(
          tr(" 양쪽 옵셋 전체 거리를 지정 하세요 <%1> : ")
              .arg(QString::number(s_lastDistance, 'f', 4)),
          {});
    } else {
      ctx->commandDock()->showInteractivePrompt(
          tr(" 양쪽 옵셋 전체 거리를 지정 하세요 : "), {});
    }
    return;
  }

  // 전체 거리와 한쪽 거리를 함께 보여준다
  ctx->commandDock()->showInteractivePrompt(
      tr(" 중심선이 될 객체를 선택 하세요 (전체=%1, 한쪽=%2) or [Exit] <Exit> : ")
          .arg(QString::number(s_lastDistance, 'f', 4),
               QString::number(s_lastDistance / 2.0, 'f', 4)),
      {});
}

void OffsetBothTool::warn(const QString &message) {
  IAppContext *ctx = getContext();
  if (ctx && ctx->commandDock())
    ctx->commandDock()->logMessage(message, CommandDock::Warning);
}

CadItem *OffsetBothTool::cadItemAt(const QPointF &pos) {
  // itemAtPos 는 픽박스 안에서 가장 가까운 객체를 돌려준다
  return dynamic_cast<CadItem *>(itemAtPos(pos));
}

void OffsetBothTool::executeOffsetBoth(CadItem *source) {
  IAppContext *ctx = getContext();
  if (!ctx || !ctx->entityFactory() || !source)
    return;

  // 1) 양쪽 형상을 먼저 계산한다 (전체 거리의 절반씩)
  const double half = s_lastDistance / 2.0;
  OffsetBothGeometry::Shape shapeA, shapeB;
  const OffsetBothGeometry::Result resultA =
      OffsetBothGeometry::offset(source->getEntityData(), half, shapeA);
  const OffsetBothGeometry::Result resultB =
      OffsetBothGeometry::offset(source->getEntityData(), -half, shapeB);

  // 2) 만들 수 없는 경우 이유를 알리고 도면은 건드리지 않는다
  //    (한쪽만 만들면 "중심선"이 되지 않으므로 둘 다 될 때만 실행)
  if (resultA == OffsetBothGeometry::Unsupported ||
      resultB == OffsetBothGeometry::Unsupported) {
    warn(tr("양쪽 옵셋은 선, 원, 호, 폴리라인만 지원합니다."));
    return;
  }
  if (resultA == OffsetBothGeometry::BadCorner ||
      resultB == OffsetBothGeometry::BadCorner) {
    warn(tr("호가 접선으로 이어지지 않거나 되돌아 꺾인 폴리라인은 양쪽 옵셋할 수 "
            "없습니다. 분해한 뒤 실행하세요."));
    return;
  }
  if (resultA == OffsetBothGeometry::TooLarge ||
      resultB == OffsetBothGeometry::TooLarge) {
    warn(tr("옵셋 거리가 객체 크기에 비해 너무 커서 안쪽 형상을 만들 수 없습니다."));
    return;
  }

  // 3) 두 객체를 실행 취소 한 묶음으로 추가
  QUndoStack *stack = ctx->undoStack();
  if (stack)
    stack->beginMacro(tr("양쪽 옵셋"));
  const bool addedA = addShape(shapeA, source);
  const bool addedB = addShape(shapeB, source);
  if (stack)
    stack->endMacro();

  if (addedA && addedB && ctx->commandDock())
    ctx->commandDock()->logMessage(tr("양쪽 옵셋을 만들었습니다."),
                                   CommandDock::Info);
}

bool OffsetBothTool::addShape(const OffsetBothGeometry::Shape &shape,
                              CadItem *source) {
  IAppContext *ctx = getContext();
  EntityFactory *factory = ctx->entityFactory();
  const QPen pen = source->pen(); // 원본의 색·두께·선종류를 그대로 사용

  // 형상 종류에 맞는 객체 생성
  QGraphicsItem *created = nullptr;
  if (shape.type == EntityType::Line) {
    created = factory->createLine(
        QLineF(shape.vertices[0].toPointF(), shape.vertices[1].toPointF()), pen);
  } else if (shape.type == EntityType::Circle) {
    created =
        factory->createCircle(shape.center.toPointF(), shape.radius, pen);
  } else if (shape.type == EntityType::Arc) {
    created = factory->createArc(shape.center.toPointF(), shape.radius,
                                 shape.startAngle, shape.spanAngle, pen);
  } else if (shape.type == EntityType::Polyline) {
    created = factory->createPolyline(shape.vertices, shape.closed, pen,
                                      shape.bulges);
  }

  CadItem *item = dynamic_cast<CadItem *>(created);
  if (!item) {
    delete created;
    return false;
  }

  // 원본과 같은 레이어에 넣는다
  item->setLayerName(source->layerName());
  item->copyColorFrom(source);
  // 다중선 태그는 기존 옵셋과 같은 방식으로 복사 (독립 그룹으로 분리)
  QMap<QString, QString> groupRemap;
  MultilineTagUtil::copyTagsWithNewGroup(source, item, groupRemap);
  item->setParentItem(m_scene->getLayerRoot(source->layerName()));

  // 추가는 실행 취소 명령이 맡으므로 씬에 들어가 있으면 먼저 뺀다
  if (item->scene() == m_scene)
    m_scene->removeItem(item);

  if (ctx->undoStack())
    ctx->undoStack()->push(new AddEntityCommand(m_scene, item));
  else
    m_scene->addItem(item);
  return true;
}
