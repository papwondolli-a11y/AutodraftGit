#include "holesymlink.h"
#include "movetool.h"
#include "outlinekeep.h"
#include "halfview.h"
#include "extrudefeature.h"
#include "partplacement.h"
#include "openingfollow.h"
#include "borechamfer.h"
#include "holesectionfollow.h"
#include "projectionview.h"
#include "sectionviewtool.h"
#include "cadcommands.h"
#include "caditem.h"
#include "commanddock.h"
#include <cmath>
#include <QScopedPointer>
#include "gripitem.h"
#include "iappcontext.h"
#include "inputparser.h"
#include "lineitem.h"
#include "multilinedata.h"
#include "mygraphicsscene.h"
#include "snapmanager.h"
#include <QMap>
#include <QUndoStack>
#include <QUuid>

#include <QDebug>
#include <QKeyEvent>

// MoveTool::MoveTool(QObject* parent)
MoveTool::MoveTool(bool isCopyMode, QObject *parent)
    : AbstractTool(parent), m_currentState(State_Idle)
      //    , m_isCopyMode(false)
      ,
      m_isCopyMode(isCopyMode), m_isBoxSelecting(false) {}

MoveTool::~MoveTool() { clearOverlay(); }

void MoveTool::activate(MyGraphicsScene *scene) {
  // [핵심 가드] 이미 해당 씬에서 활성화된 도구라면 상태 초기화 방지
  if (m_scene == scene)
    return;

  AbstractTool::activate(scene);

  if (m_scene->selectedItems().isEmpty()) {
    // 1. 선택된 게 없음 -> "객체 선택 모드"
    m_currentState = State_Selecting;
    m_isBoxSelecting = false; // 박스 선택 초기화
  } else {
    // 2. 이미 선택됨 -> "기준점 대기 모드"
    m_currentState = State_WaitingForBase;

    // [요구사항 1 해결] Move 툴 진입 시 그립 숨기기
    hideGripsOfSelectedItems();
  }

  // [핵심] 커맨드 라인 프롬프트 초기화
  IAppContext *ctx = getContext();
  if (ctx && ctx->commandDock()) {
    ctx->commandDock()->setToolActive(true);
    ctx->commandDock()->logMessage(m_isCopyMode ? "COPY" : "MOVE",
                                   CommandDock::Command);
    updatePrompt();
  }
}

void MoveTool::deactivate() {
  clearOverlay();
  m_currentState = State_Idle;
  m_isBoxSelecting = false;
  AbstractTool::deactivate();
}

// [신규 헬퍼] 선택된 아이템의 그립(자식)만 찾아서 숨김
void MoveTool::hideGripsOfSelectedItems() {
  if (!m_scene)
    return;

  QList<QGraphicsItem *> selectedItems = m_scene->selectedItems();
  for (int i = 0; i < selectedItems.size(); ++i) {
    QGraphicsItem *item = selectedItems.at(i);
    QList<QGraphicsItem *> children = item->childItems();
    for (int j = 0; j < children.size(); ++j) {
      QGraphicsItem *child = children.at(j);
      if (child->type() == GripItem::Type) {
        child->setVisible(false);
      }
    }
  }
}

void MoveTool::mousePress(QPointF pos, Qt::MouseButton button) {
  if (!m_scene)
    return;

  // [상태 1] 객체 선택 중
  if (m_currentState == State_Selecting) {
    handleSelectionPress(pos, button);
    return;
  }

  // [우클릭] 기준점/목적점 단계에서 우클릭 시 도구 종료
  if (button == Qt::RightButton) {
    m_scene->clearSelection();
    emit toolFinished();
    return;
  }

  if (button != Qt::LeftButton)
    return;

  // 스냅 계산
  QPointF snappedPos = pos;
  IAppContext *ctx = getContext();
  if (ctx && ctx->snapManager()) {
    QPointF base =
        (m_currentState == State_WaitingForSecond) ? m_basePoint : QPointF();
    snappedPos = ctx->snapManager()->snapPoint(pos, m_scene, base).snappedPos;
  }

  // [상태 2] 기준점 찍기
  if (m_currentState == State_WaitingForBase) {
    m_basePoint = snappedPos;
    m_currentState = State_WaitingForSecond;
    m_ghostValid = false;   // 새 기준점 → 미리보기 모양은 첫 마우스 이동 때 한 번 만듦
    updatePrompt();
  }
  // [상태 3] 목적점 찍기
  else if (m_currentState == State_WaitingForSecond) {
    MyVector delta = MyVector(snappedPos) - MyVector(m_basePoint);

    if (m_isCopyMode) {
      // [다중 복사 로직]
      executeMoveOrCopy(delta);
      // 복사 후 종료하지 않고 다음 목적점 대기
      updatePrompt();
    } else {
      // [이동 로직] 기존처럼 종료
      executeMoveOrCopy(delta);
      m_scene->clearSelection();
      emit toolFinished();
    }
  }
}

void MoveTool::mouseMove(QPointF pos) {
  if (!m_scene)
    return;

  // [수정] 마우스의 실제 좌표를 최신화 (거리 입력 시 방향 결정에 사용)
  m_currentMousePos = pos;

  // [상태 1] 객체 선택 중 (박스 그리기)
  if (m_currentState == State_Selecting) {
    handleSelectionMove(pos);
    return;
  }

  // [상태 2, 3] 이동 미리보기
  QPointF snappedPos = pos;
  SnapType type = SnapType::None;
  IAppContext *ctx = getContext();
  if (ctx && ctx->snapManager()) {
    QPointF base =
        (m_currentState == State_WaitingForSecond) ? m_basePoint : QPointF();
    auto result = ctx->snapManager()->snapPoint(pos, m_scene, base);
    snappedPos = result.snappedPos;
    type = result.type;
  }
  m_scene->setSnapMarker(snappedPos, type);

  if (m_currentState == State_WaitingForSecond) {
    MyVector delta = MyVector(snappedPos) - MyVector(m_basePoint);

    // 선택 객체 모양은 처음 한 번만 합쳐 두고(이동량 0), 이후엔 평행이동만
    if (!m_ghostValid) {
      m_ghostCache = QPainterPath();
      const MyVector zero(0.0, 0.0);
      QList<QGraphicsItem *> selectedItems = m_scene->selectedItems();
      for (int i = 0; i < selectedItems.size(); ++i) {
        QGraphicsItem *item = selectedItems.at(i);
        if (CadItem *cadItem = dynamic_cast<CadItem *>(item)) {
          QPainterPath itemPath = cadItem->getMovedPath(zero);
          if (!itemPath.isEmpty()) {
            m_ghostCache.addPath(itemPath);
          }
        }
      }
      m_ghostLayer = getCommonLayerName(selectedItems);   // 미리보기 색 = 선택 객체 공통 레이어 (한 번만)
      m_ghostValid = true;
    }
    QPainterPath combinedGhostPath = m_ghostCache.translated(delta.x, delta.y);

    // [중요] 기준점으로부터 현재 마우스 위치까지의 가상선(Rubber-band) 추가
    combinedGhostPath.moveTo(m_basePoint);
    combinedGhostPath.lineTo(snappedPos);

    updateGhostPreview(combinedGhostPath, m_ghostLayer);
  }
}

void MoveTool::mouseRelease(QPointF pos, Qt::MouseButton button) {
  // 클릭-클릭 방식이므로 Release에서는 아무 작업 안 함
  Q_UNUSED(pos);
  Q_UNUSED(button);
}

// ---------------------------------------------------------
// 선택 로직 (클릭-클릭 방식)
// ---------------------------------------------------------
void MoveTool::handleSelectionPress(QPointF pos, Qt::MouseButton button) {
  // 우클릭 -> 선택 확정/종료
  if (button == Qt::RightButton) {
    finishSelectionStep();
    return;
  }
  if (button != Qt::LeftButton)
    return;

  //  클릭-클릭 로직 구현

  if (!m_isBoxSelecting) {
    // [1단계] 첫 번째 클릭

    // 1. 클릭한 곳에 아이템이 있는지 확인 (단일 선택)
    QGraphicsItem *item = itemAtPos(pos);
    if (item && item->type() != GripItem::Type) {
      item->setSelected(!item->isSelected());

      // 선택된 아이템은 즉시 그립 숨기기
      if (item->isSelected()) {
        // CadItem은 선택되면 자동으로 그립을 띄우므로, 강제로 다시 숨겨야 함
        for (auto child : item->childItems()) {
          if (child->type() == GripItem::Type)
            child->setVisible(false);
        }
      }
      return;
    }

    // 2. 빈 곳이면 박스 선택 시작 (Start Box Selection)
    m_isBoxSelecting = true;
    m_firstCorner = pos;
//    qDebug() << "Selection Box Started (Click 1)";
  } else {
    // [2단계] 두 번째 클릭 (Finish Box Selection)
    processBoxSelection(pos);
    m_isBoxSelecting = false; // 박스 선택 종료
    clearOverlay();           // 박스 잔상 지우기
 //   qDebug() << "Selection Box Finished (Click 2)";
  }
}

void MoveTool::handleSelectionMove(QPointF pos) {
  // 박스 선택 중일 때만 오버레이 그림
  if (m_isBoxSelecting && m_scene) {
    // 선택 박스 영역을 씬 좌표계로 직접 전달
    MyGraphicsScene::SelectionMode mode = (pos.x() > m_firstCorner.x())
                                              ? MyGraphicsScene::Mode_Window
                                              : MyGraphicsScene::Mode_Crossing;

    m_scene->setSelectionRect(m_firstCorner, pos, mode);
  }
}

void MoveTool::processBoxSelection(QPointF p2) {
  bool isWindow = (p2.x() > m_firstCorner.x());

  QList<CadItem *> topItems = isWindow
      ? collectItemsInWindowRect(m_firstCorner, p2)
      : collectItemsInCrossingRect(m_firstCorner, p2);

  // [성능] 대량 setSelected 중 selectionChanged 폭주(O(n^2) + 속성창 재구성) 억제
  m_scene->beginBulkSelectionChange();
  QSet<QGraphicsItem *> boxItems;
  for (int i = 0; i < topItems.size(); ++i) {
    topItems.at(i)->setSelected(true);
    boxItems.insert(topItems.at(i));
  }
  m_scene->endBulkSelectionChange();
  // 영역 안의 숨긴 부품 배치 (선택할 수 없으므로 따로 기억 → 옮길 때 같이, 2026-12-05)
  PartPlacement::rememberBoxHidden(
      m_scene, boxItems,
      PartPlacement::hiddenInBox(m_scene, QRectF(m_firstCorner, p2), isWindow));
  hideGripsOfSelectedItems();
}

void MoveTool::finishSelectionStep() {
  if (m_scene->selectedItems().isEmpty()) {
    emit toolFinished();
  } else {
    m_scene->savePreviousSelection();
    m_currentState = State_WaitingForBase;
    m_isBoxSelecting = false; // 혹시 켜져있었다면 끔
    clearOverlay();
    updatePrompt();
//    qDebug() << "Selection Done -> Goto BasePoint";
  }
}

bool MoveTool::processCommand(const QString &command) {
  QString cmd = command.toLower().trimmed();
  IAppContext *ctx = getContext();
  if (!ctx || !ctx->parser())
    return false;

  // 1. 객체 선택 상태에서 P -> 이전 선택 복원
  if (cmd == "p" && m_currentState == State_Selecting) {
    if (m_scene && m_scene->applyPreviousSelection()) {
      hideGripsOfSelectedItems();
    }
    return true;
  }

  // 2. 객체 선택 상태에서 엔터 -> 선택 확정
  if (cmd.isEmpty()) {
    if (m_currentState == State_Selecting) {
      finishSelectionStep();
      return true;
    }
      // [다중 복사 중 엔터] 복사 모드에서 목적점 대기 중 엔터 -> 도구 종료
    if (m_isCopyMode && m_currentState == State_WaitingForSecond) {
      m_scene->clearSelection();
      emit toolFinished();
      return true;
    }
    return false;
  }

  // 2. 좌표 파싱
  QPointF base =
      (m_currentState == State_WaitingForSecond) ? m_basePoint : QPointF(0, 0);
  QPointF resultPos;
  bool isOrtho = (ctx->snapManager() && ctx->snapManager()->isOrtho());

  if (ctx->parser()->parseCoordinate(cmd, base, m_currentMousePos, isOrtho,
                                     resultPos)) {
    mousePress(resultPos, Qt::LeftButton);
    return true;
  }

  return false;
}

void MoveTool::updatePrompt() {
  IAppContext *ctx = getContext();
  if (!ctx || !ctx->commandDock())
    return;

  switch (m_currentState) {
  case State_Selecting:
    ctx->commandDock()->showInteractivePrompt(tr(" 객체를 선택 하세요 : "), {});
    break;
  case State_WaitingForBase:
    ctx->commandDock()->showInteractivePrompt(tr(" 기준점을 지정 하세요 : "), {});
    break;
  case State_WaitingForSecond:
    ctx->commandDock()->showInteractivePrompt(tr(" 목표점을 지정 하세요 : "), {});
    break;
  default:
    break;
  }
}

void MoveTool::executeMoveOrCopy(const MyVector &deltaIn) {
  if (!m_scene)
    return;
  QList<QGraphicsItem *> selected = m_scene->selectedItems();
  QList<CadItem *> topItems = getTopLevelCadItems(selected);
  IAppContext *ctx = getContext();
  // 투상도(측면도·평면도)를 통째로 옮기면: 정면도와 정렬을 지키는 방향으로만 옮기고, 뷰 기록도 따라가게 (2026-12-05,
  //   사용자 보고: MOVE 로 측면도를 옮겨도 다음 다시 그리기에서 제자리로 돌아감)
  MyVector delta = deltaIn;
  QList<ProjectionView::ViewMove> wholeViews;
  // 투상도만 옮길 때는 판 모양이 안 바뀌므로 판 계산 캐시를 뷰 기록 갱신까지 이어 씀 (아니면 아래에서 바로 끝냄)
  QScopedPointer<PartPlacement::CacheScope> viewCache;
  if (!m_isCopyMode) {
    viewCache.reset(new PartPlacement::CacheScope(m_scene));
    QSet<QGraphicsItem *> sel;
    for (int i = 0; i < topItems.size(); ++i)
      if (topItems.at(i))
        sel.insert(topItems.at(i));
    wholeViews = ProjectionView::wholeViewsIn(m_scene, sel);
    bool constrained = false;
    bool viewOnly = false;
    const QPointF cd = ProjectionView::constrainViewMove(wholeViews, sel, deltaIn.toPointF(), &constrained, &viewOnly);
    if (!viewOnly)
      viewCache.reset();                // 정면 스케치 등도 함께 → 판 모양이 바뀜
    delta = MyVector(cd.x(), cd.y());
    if (constrained && ctx && ctx->commandDock())
      ctx->commandDock()->logMessage(
          tr("투상도는 정면도와 정렬을 지키도록 %1 방향으로만 옮겼습니다.")
              .arg(std::fabs(wholeViews.first().dir.x()) > std::fabs(wholeViews.first().dir.y()) ? tr("좌우") : tr("위아래")),
          CommandDock::Info);
  }
  // 창 선택 영역 안에 있던 숨긴 부품 배치 (선택이 풀리기 전에 읽음, 2026-12-05)
  const QStringList boxHidden =
      m_isCopyMode ? QStringList() : PartPlacement::boxHiddenForSelection(m_scene);

  // [성능] 아래 루프에서 항목마다 setSelected가 불려 selectionChanged가
  // 폭주(O(n^2) + 속성창 재구성)한다. 구간 전체를 감싸 끝에서 한 번만 갱신.
  m_scene->beginBulkSelectionChange();

  // [수정] 이동 모드일 때만 자동 선택 해제 (복사는 원본 유지를 위해 해제 안 함)
  if (!m_isCopyMode) {
    m_scene->clearSelection();
  }

  if (ctx && ctx->undoStack()) {
    ctx->undoStack()->beginMacro(m_isCopyMode ? "Copy Items" : "Move Items");
    // 반쪽 보기 측면도의 구멍을 옮긴 것을 실행 취소하면 반쪽 표시도 원래대로 (매크로 맨 앞)
    if (!m_isCopyMode && HalfView::hasRoundHalf(m_scene))
      ProjectionView::pushApplyConcealedOnUndo(ctx->undoStack(), m_scene);
    else if (!m_isCopyMode)
      ProjectionView::guardFrontSection(ctx->undoStack(), m_scene);
  }

  // 복사 시 다중선 그룹 ID 재매핑 — 원본과 동일 ID 공유 시 코너 툴 오작동 방지
  QMap<QString, QString> gidRemap;
  if (m_isCopyMode) {
    for (CadItem *ci : topItems) {
      LineItem *li = dynamic_cast<LineItem *>(ci);
      if (!li) continue;
      const QString gid = li->data(ML_DATA_GROUP_ID).toString();
      if (!gid.isEmpty() && !gidRemap.contains(gid))
        gidRemap.insert(gid, QUuid::createUuid().toString(QUuid::WithoutBraces));
    }
  }

  // 복사하는 선이 돌출·파내기 스케치 전체면 값도 함께 복사 (2026-12-28). 이동 모드에서는 붙여넣은 스케치를 처음 옮길 때만
  QList<ExtrudeFeature::SketchCopy> copiedSketches;
  if (m_isCopyMode) {
    QSet<QGraphicsItem *> copiedSet;
    for (int i = 0; i < topItems.size(); ++i)
      if (topItems.at(i))
        copiedSet.insert(topItems.at(i));
    copiedSketches = ExtrudeFeature::sketchesCopiedBy(m_scene, copiedSet);
  }

  QList<QPair<QGraphicsItem *, QGraphicsItem *>> copiedPairs;   // (원본, 복사본) — 복사한 구멍의 대칭 짝용

  // 돌출·파내기 스케치를 옮기는가 (옮기기 전에 확인)
  QMap<QString, QPointF> movedSketches;
  ExtrudeFeature::ViewFollow follow;    // 정면을 따라가는 측면도·평면도·단면 위의 스케치·구멍 (2026-12-28)
  QSet<QGraphicsItem *> hiddenSketch;   // 스케치선을 끈 합친 판: 외형선과 함께 옮길 숨긴 스케치 선
  if (!m_isCopyMode) {
    QSet<QGraphicsItem *> movedSet;
    for (int i = 0; i < topItems.size(); ++i)
      if (topItems.at(i))
        movedSet.insert(topItems.at(i));
    // 옮길 것을 고르는 동안은 읽기만 하므로 판 모양 계산을 한 번만 (2026-12-28 사용자 보고: 이동 대기 — 기록마다 다시 풀어 8초)
    QScopedPointer<PartPlacement::CacheScope> pickCache(new PartPlacement::CacheScope(m_scene));
    // 판 따라가기 판정은 복사본을 넣기 전에 (복사본이 옮기는 판의 경계로 잡히면 판이 안 따라감)
    movedSketches = ExtrudeFeature::sketchesMovedBy(m_scene, movedSet);
    copiedPairs = HoleSymLink::pastedHolesIn(m_scene, movedSet);
    copiedSketches = ExtrudeFeature::pastedSketchesIn(m_scene, movedSet, movedSketches.keys());
    ExtrudeFeature::outlinesMovedBy(m_scene, movedSet, movedSketches, hiddenSketch);
    // 결과 외형이 대신 보여 숨은 원본 선·해칭도 함께 옮기는 것으로 넘김 — 안 넘기면 회전체 위에 돌기를 합친 부품은
    //   "해칭이 안 옮겨짐"으로 보아 모두 다시 계산했음 (2026-12-28, 이동 8초)
    follow = ExtrudeFeature::viewFollowers(m_scene, QSet<QGraphicsItem *>(movedSet).unite(hiddenSketch), movedSketches);
    hiddenSketch.unite(follow.items);
    // 회전체 측면도 반쪽 보기: 숨어서 못 고른 구멍·선도 함께 (부품이 옮겨지기 전에 골라야 숨는 쪽 판정이 맞음)
    QStringList viewIds;
    for (int i = 0; i < wholeViews.size(); ++i)
      viewIds << wholeViews.at(i).viewId;
    hiddenSketch.unite(HalfView::hiddenOf(m_scene, viewIds).subtract(movedSet));
    // 두 판이 같이 쓰는 경계 선: 한 판만 옮기면 남는 판의 경계가 끊기므로 제자리에 복사본을 남김
    const QSet<QGraphicsItem *> shared = ExtrudeFeature::sharedSketchLines(m_scene, movedSet);
    pickCache.reset();                  // 아래부터는 도면을 바꿈
    for (QSet<QGraphicsItem *>::const_iterator it = shared.constBegin(); it != shared.constEnd(); ++it) {
      CadItem *src = dynamic_cast<CadItem *>(*it);
      CadItem *copy = src ? src->clone() : nullptr;
      if (!copy)
        continue;
      if (ctx && ctx->undoStack())
        ctx->undoStack()->push(new AddEntityCommand(m_scene, copy));
      else
        m_scene->addItem(copy);
      copy->setSelected(false);
    }
  }

  // 통째로 옮기는 문·창: 놓인 자리 기록도 따라가게 (속성창에서 고칠 때 옛 자리로 돌아가지 않게, 2026-12-31)
  if (!m_isCopyMode)
    OpeningFollow::moved(m_scene, OpeningFollow::wholeOpenings(m_scene, topItems), delta,
                         ctx ? ctx->undoStack() : nullptr);
  // 통째로 옮기는 구멍 단면: 자리 표시도 (단면을 다시 그릴 때·3D 가 구멍을 뚫을 때 읽는 값)
  QList<QGraphicsItem *> movedSections;
  if (!m_isCopyMode) {
    QList<CadItem *> movers = topItems;
    for (QSet<QGraphicsItem *>::const_iterator it = hiddenSketch.constBegin(); it != hiddenSketch.constEnd(); ++it)
      if (CadItem *ci = dynamic_cast<CadItem *>(*it))
        movers << ci;
    movedSections = HoleSectionFollow::wholeSections(m_scene, movers);
    HoleSectionFollow::moved(movedSections, delta, ctx ? ctx->undoStack() : nullptr);
  }

  for (int i = 0; i < topItems.size(); ++i) {
    CadItem *cadItem = topItems.at(i);
    if (!cadItem)
      continue;

    if (m_isCopyMode) {
      // [복사 모드]
      CadItem *newItem = cadItem->clone();
      if (newItem) {
        newItem->move(delta);
        // 다중선 그룹 ID 재매핑 적용 (복사본은 새 UUID 사용)
        if (LineItem *li = dynamic_cast<LineItem *>(newItem)) {
          const QString gid = li->data(ML_DATA_GROUP_ID).toString();
          if (!gid.isEmpty() && gidRemap.contains(gid))
            li->setData(ML_DATA_GROUP_ID, gidRemap.value(gid));
        }
        if (ctx && ctx->undoStack()) {
          ctx->undoStack()->push(new AddEntityCommand(m_scene, newItem));
        } else {
          m_scene->addItem(newItem);
        }
        copiedPairs.append(qMakePair(static_cast<QGraphicsItem *>(cadItem), static_cast<QGraphicsItem *>(newItem)));
        // 다중 복사 시 원본 선택 유지를 위해 새 객체는 선택하지 않음
        newItem->setSelected(false);
      }
    } else {
      // [이동 모드]
      if (ctx && ctx->undoStack()) {
        ctx->undoStack()->push(new MoveEntityCommand(cadItem, delta));
      } else {
        cadItem->move(delta);
      }
      cadItem->setSelected(true);
    }
  }

  // 숨긴 스케치 선도 같은 만큼 (선택은 하지 않음 — 숨긴 선)
  for (QSet<QGraphicsItem *>::const_iterator it = hiddenSketch.constBegin(); it != hiddenSketch.constEnd(); ++it) {
    CadItem *ci = dynamic_cast<CadItem *>(*it);
    if (!ci)
      continue;
    if (ctx && ctx->undoStack())
      ctx->undoStack()->push(new MoveEntityCommand(ci, delta));
    else
      ci->move(delta);
  }

  // 스케치를 옮긴 돌출·파내기가 따라가게 (같은 undo 매크로).
  //   함께 옮긴 객체 목록을 넘겨, 투상도 선까지 다 옮겨진 부품은 투상도를 다시 계산하지 않게 한다
  QSet<QGraphicsItem *> movedAll;
  for (int i = 0; i < topItems.size(); ++i)
    if (topItems.at(i))
      movedAll.insert(topItems.at(i));
  movedAll.unite(follow.items);         // 이미 함께 옮겼으므로 아래에서 또 옮기거나 다시 계산하지 않게
  // 단면도(단면 A-A·단면 평면)를 옮겼으면 단면 기록의 자리도 따라감 — 부품 다시 그리기(아래)보다 먼저
  // 통째로 옮긴 투상도의 기록(자리)도 — 돌출 따라가기·다시 그리기보다 먼저 (그래야 제자리로 돌아가지 않음)
  if (!m_isCopyMode)
  {
    ProjectionView::followViewMove(ctx, m_scene, wholeViews, movedAll, delta.toPointF(), movedSketches.keys());
    // 판을 옮겨 측면도·평면도가 따라가면 그 뷰에 놓은 구멍도 같이 (돌출 따라가기·다시 그리기보다 먼저)
    ProjectionView::followPartViewHoles(ctx, m_scene, movedSketches.keys(), movedAll, delta.toPointF());
  }
  viewCache.reset();                    // 이후 돌출 따라가기·다시 그리기는 새로 계산
  if (!m_isCopyMode)
    SectionView::followMove(ctx, m_scene, movedAll, delta.toPointF(), movedSketches.keys());
  // 윤곽 안쪽만 남기기(파내기)의 숨긴 스케치는 측면도가 실제로 옮겨진 만큼 따라감
  if (!m_isCopyMode)
    OutlineKeep::syncSketch(ctx, m_scene);
  ExtrudeFeature::followMove(ctx, m_scene, movedSketches, delta.toPointF(), m_isCopyMode ? nullptr : &movedAll);
  // 공간 방식 회전체는 위에서 축이 옮겨진 뒤에야 측면도 중심이 바뀜 → 남기기 스케치를 한 번 더 맞춤
  if (!m_isCopyMode)
    OutlineKeep::syncSketch(ctx, m_scene);
  // 부품 배치 선을 통째로 옮겼으면 배치 기록(놓은 자리)도 따라감 → 3D 위치도 따라감
  // 하우징 구멍(조립 2단계)도 새 자리로: 배치를 옮겼으면 단면 외형·투상도를 다시 그림
  if (!m_isCopyMode &&
      PartPlacement::followMove(ctx, m_scene, ctx ? ctx->undoStack() : nullptr, movedAll, delta.toPointF(),
                                movedSketches.keys(), boxHidden) > 0) {
    // 합친 회전체의 측면도 높이는 배치 기록이 옮겨진 뒤에야 바뀜 → 남기기 스케치를 위아래로도 맞춤 (2026-12-28)
    OutlineKeep::syncSketch(ctx, m_scene);
    if (!follow.rigid)                  // 부품 전체가 평행이동했으면 구멍·단면 모양이 그대로 → 다시 그릴 것 없음
      PartPlacement::refreshHousings(ctx, m_scene, true);
  }
  // 대칭 짝 구멍: 함께 옮기지 않은 짝은 거울 방향으로 따라감 (2026-12-05)
  if (!m_isCopyMode)
    HoleSymLink::followMove(ctx, m_scene, movedAll, delta.toPointF());
  // 회전체 측면도 반쪽 보기에서 구멍만 옮겼으면 대칭선에 걸치는지 다시 맞춤
  if (!m_isCopyMode) {
    QStringList wholeIds;
    for (int i = 0; i < wholeViews.size(); ++i)
      wholeIds << wholeViews.at(i).viewId;
    wholeIds << follow.viewIds;
    HalfView::refreshMovedHoles(ctx, m_scene, movedAll, wholeIds, delta.toPointF());
  }
  // 구멍 단면을 옮겼으면 부품 해칭의 구멍 자리·투상도 숨은선도 새 자리로 (부품째 옮긴 것이면 모양이 그대로)
  if (!movedSections.isEmpty() && !follow.rigid)
    ProjectionView::syncHoleLinks(ctx, m_scene);
  // 구멍 면 모따기·구멍 모서리 R·C: 판과 구멍을 따로 옮겨 어긋난 기록을 맞춤
  if (!m_isCopyMode)
    BoreChamfer::settle(ctx, m_scene, delta.toPointF());

  // 복사한 스케치 자리에 같은 값의 돌출·파내기
  ExtrudeFeature::copySketches(ctx, m_scene, copiedSketches,
                               QTransform::fromTranslate(delta.x, delta.y));
  // 복사한 구멍: 대칭이 켜져 있으면 거울 자리에도 짝 구멍, 투상도 갱신 (2026-12-28)
  if (ctx && ctx->undoStack())
    HoleSymLink::finishCopies(ctx, m_scene, copiedPairs);

  if (ctx && ctx->undoStack()) {
    ctx->undoStack()->endMacro();
  }
  m_scene->endBulkSelectionChange();
}

void MoveTool::clearOverlay() {
  if (m_scene) {
    m_scene->clearOverlay();
  }
}

void MoveTool::keyPress(QKeyEvent *event) {
  if (event->key() == Qt::Key_Escape) {
    m_scene->clearSelection();
    emit toolFinished();
  } else {
    AbstractTool::keyPress(event);
  }
}
