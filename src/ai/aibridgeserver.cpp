#include "revolveprofile.h"
#include "sceneextents.h"
#include "cylinderpart.h"
#include <QUuid>
#include "isodrawtool.h"
#include "isodrawing.h"
#include "plateview.h"
#include "rectangletool.h"
#include "movetool.h"
#include "partsymmetry.h"
#include "holesymlink.h"
#include "halfview.h"
#include "holedata.h"
#include "partplacement.h"
#include "booltool.h"
#include "sectionviewtool.h"
#include "mechpartdata.h"
#include "mypolyline.h"
#include "shaftpick.h"
#include "bearinginserttool.h"
#include "projectionview.h"
#include "revolvecore.h"
#include "outlinekeep.h"
#include "drawingsettingscommand.h"
#include "extrudefeature.h"
#include "extrudetarget.h"
#include "depthmovetool.h"
#include "aibridgeserver.h"
#include "borechamfer.h"
#include "edgefillet.h"
#include <QElapsedTimer>
#include <QScopedPointer>
#include "blockitem.h"
#include "cadcommands.h"
#include "caditem.h"
#include "entityfactory.h"
#include "iappcontext.h"
#include "layer.h"
#include "layermanager.h"
#include "linetypemanager.h"
#include "mygraphicsscene.h"
#include "snapmanager.h"
#include "sceneprinter.h"
#include "twolinetool.h"
#include "multilineraycastlcornertool.h"
#include "multilineraycastcornertool.h"
#include "multilineccornertool.h"
#include "myline.h"
#include "stairplantool.h"
#include "elevatortool.h"
#include "bolttool.h"
#include "holetool.h"
#include "holeptool.h"
#include "holesectiontool.h"
#include "holeitem.h"
#include "myhole.h"
#include "mechpartstandards.h"
#include "drawsubwindow.h"
#include "mygraphicsview.h"
#include "abstracttool.h"
#include "filecommands.h"
#include "filemanager.h"
#include "basedimensionitem.h"
#include "lineardimensionitem.h"
#include "radialdimensionitem.h"
#include "circleitem.h"
#include "arcitem.h"
#include "abstracttool.h"
#include "dimlineartool.h"
#include "lineardimensiontool.h"
#include "radialdimensiontool.h"
#include "angulardimensiontool.h"
#include "angulardimensiontoolA.h"
#include "baselinedimensiontool.h"
#include "continuedimensiontool.h"
#include "autocontinuousdimtool.h"
#include "leadertool.h"
#include "holecallouttool.h"
#include "halfdimensiontool.h"
#include "areadimensiontool.h"
#include "dimleadertool.h"
#include "dimmovetexttool.h"
#include "dimmergetool.h"
#include "dimsplittool.h"
#include "gdtitem.h"
#include "datumitem.h"
#include "mymath.h"
#include "textitem.h"
#include "boxtextutil.h"
#include "tooldefaults.h"
#include "cadutils.h"
#include "hatchitem.h"
#include "hatchpatternmanager.h"
#include "advancedboundaryfinder.h"
#include "stylemanager.h"
#include "lineitem.h"
#include "multilinedata.h"
#include "plandoortool.h"
#include "planwindowtool.h"
#include "planarchdata.h"
#include "openingheights.h"
#include "openingfollow.h"
#include "openingheights.h"
#include "buildingmodel3d.h"
#include "model3dview.h"
#include "model3dwindow.h"
#include "model3dexport.h"
#include "mechmodel3d.h"
#include "shafttool.h"
#include "deepgroovebearingtool.h"
#include "deepgroovebearingdata.h"
#include "shaftbuilder.h"
#include "scenesymbolregistry.h"
#include "plandoordoubletool.h"
#include "plandoorbiswingtool.h"
#include "plandoordoublebiswingtool.h"
#include "planrevolvingdoortool.h"
#include "plandoorsimpletool.h"

#include <QCollator>
#include <algorithm>
#include <utility>
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QImage>
#include <QMdiArea>
#include <QMdiSubWindow>
#include <QPainter>
#include <QGraphicsItem>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPen>
#include <QPointer>
#include <QSet>
#include <QUndoStack>

namespace {
const int kAiHandleDataKey = 0x41490001; // QGraphicsItem::data 키 (객체 핸들 ID)
const int kGroupDataKey = 0x41490002;    // QGraphicsItem::data 키 (그룹 이름표)
const int kDefaultEntityLimit = 200;
const int kMaxEntityLimit = 1000;

// [x, y] 점 하나를 JSON 배열에 추가한다 (다중선 points 만들기)
void addPt(QJsonArray &arr, double x, double y) {
  QJsonArray p;
  p.append(x);
  p.append(y);
  arr.append(p);
}

// 코너 도구 인자(clickA, clickB) 만들기
QJsonObject cornerArgs(double ax, double ay, double bx, double by) {
  QJsonArray a;
  a.append(ax);
  a.append(ay);
  QJsonArray b;
  b.append(bx);
  b.append(by);
  QJsonObject o;
  o.insert(QStringLiteral("clickA"), a);
  o.insert(QStringLiteral("clickB"), b);
  return o;
}

// 이름 정렬: ft2 < ft10 처럼 숫자 크기 순서로 비교
bool naturalLess(const QString &a, const QString &b) {
  static QCollator collator;
  static bool ready = false;
  if (!ready) {
    collator.setNumericMode(true);
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    ready = true;
  }
  return collator.compare(a, b) < 0;
}

// 호출 동안만 스냅(객체/그리드/직교 보정)을 꺼서 준 좌표가 그대로 쓰이게 한다
struct SnapSuspender {
  SnapManager *m_snap;
  bool m_prev;
  explicit SnapSuspender(SnapManager *snap) : m_snap(snap), m_prev(false) {
    if (m_snap) {
      m_prev = m_snap->isSuspended();
      m_snap->setSuspended(true);
    }
  }
  ~SnapSuspender() {
    if (m_snap)
      m_snap->setSuspended(m_prev);
  }
};

// 호출 동안만 화면 색상 그대로 그리게 한다 (QImage 렌더링에서 밝은 색이 검정으로 바뀌는 인쇄 규칙 해제)
struct ScreenCaptureGuard {
  ScreenCaptureGuard() { ScenePrinter::setScreenCaptureMode(true); }
  ~ScreenCaptureGuard() { ScenePrinter::setScreenCaptureMode(false); }
};
} // namespace

// 벽 두께를 따로 주지 않았을 때 쓰는 값: 지금 도면의 다중선 간격.
//   TwoLineTool::globalSpacing() 은 마지막에 쓴 도면의 값일 수 있어 직접 읽지 않는다.
static double docWallSpacing(MyGraphicsScene *scene) {
  return ToolDefaults(QStringLiteral("TwoLineTool"), scene).getDouble(QStringLiteral("spacing"), 200.0);
}

AiBridgeServer::AiBridgeServer(IAppContext *ctx, QObject *parent)
    : QObject(parent), m_ctx(ctx), m_server(new QLocalServer(this)) {
  connect(m_server, &QLocalServer::newConnection, this,
          &AiBridgeServer::onNewConnection);
}

bool AiBridgeServer::start(const QString &requestedName) {
  // AUTODRAFT_PIPE 환경 변수로 연결 이름을 바꿀 수 있다 (개발 빌드를 사용 중인 AutoDraft 와 따로 시험할 때)
  const QString envName = qEnvironmentVariable("AUTODRAFT_PIPE").trimmed();
  const QString serverName = envName.isEmpty() ? requestedName : envName;
  m_serverName = serverName;
  // 이전 실행이 비정상 종료되어 남은 소켓 정리
  QLocalServer::removeServer(serverName);
  m_server->setSocketOptions(QLocalServer::UserAccessOption);
  return m_server->listen(serverName);
}

void AiBridgeServer::stop() {
  if (m_server->isListening())
    m_server->close();

  // 이미 연결된 클라이언트를 끊는다. disconnected 시그널이 m_buffers 를 정리하므로
  // 키 목록을 복사해서 순회한다.
  const QList<QLocalSocket *> sockets = m_buffers.keys();
  for (int i = 0; i < sockets.size(); ++i)
    sockets.at(i)->disconnectFromServer();
}

bool AiBridgeServer::isListening() const { return m_server->isListening(); }

void AiBridgeServer::onNewConnection() {
  while (m_server->hasPendingConnections()) {
    QLocalSocket *socket = m_server->nextPendingConnection();
    m_buffers.insert(socket, QByteArray());
    connect(socket, &QLocalSocket::readyRead, this,
            &AiBridgeServer::onReadyRead);
    connect(socket, &QLocalSocket::disconnected, this,
            &AiBridgeServer::onDisconnected);
  }
}

void AiBridgeServer::onDisconnected() {
  QLocalSocket *socket = qobject_cast<QLocalSocket *>(sender());
  if (!socket)
    return;
  m_buffers.remove(socket);
  socket->deleteLater();
}

void AiBridgeServer::onReadyRead() {
  QLocalSocket *socket = qobject_cast<QLocalSocket *>(sender());
  if (!socket || !m_buffers.contains(socket))
    return;

  QByteArray &buffer = m_buffers[socket];
  buffer.append(socket->readAll());

  int newline = buffer.indexOf('\n');
  while (newline >= 0) {
    const QByteArray line = buffer.left(newline).trimmed();
    buffer.remove(0, newline + 1);

    if (!line.isEmpty()) {
      QJsonParseError parseError;
      const QJsonDocument doc = QJsonDocument::fromJson(line, &parseError);
      QJsonObject response;
      if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        response = fail(QStringLiteral("요청이 올바른 JSON 객체가 아닙니다: %1")
                            .arg(parseError.errorString()));
      } else {
        response = handleRequest(doc.object());
        if (doc.object().contains(QStringLiteral("id")))
          response.insert(QStringLiteral("id"),
                          doc.object().value(QStringLiteral("id")));
      }
      socket->write(QJsonDocument(response).toJson(QJsonDocument::Compact) +
                    '\n');
      socket->flush();
    }
    newline = buffer.indexOf('\n');
  }
}

// 요청 처리: create_* / insert_block 은 set_group 으로 켠 그룹 이름표를 자동으로 붙인다
QJsonObject AiBridgeServer::handleRequest(const QJsonObject &req) {
  const QString tool = req.value(QStringLiteral("tool")).toString();
  MyGraphicsScene *scene = m_ctx ? m_ctx->activeScene() : nullptr;
  const bool taggable = !m_activeGroup.isEmpty() && scene &&
                        (tool.startsWith(QLatin1String("create_")) ||
                         tool == QLatin1String("insert_block"));
  QSet<QGraphicsItem *> before;
  if (taggable)
    before = snapshotItems(scene);
  const QJsonObject result = dispatchTool(req);
  if (taggable && result.value(QStringLiteral("ok")).toBool())
    tagNewItems(scene, before, m_activeGroup);
  return result;
}

QJsonObject AiBridgeServer::dispatchTool(const QJsonObject &req) {
  const QString tool = req.value(QStringLiteral("tool")).toString();
  const QJsonObject args = req.value(QStringLiteral("args")).toObject();

  if (tool == QLatin1String("ping"))
    return toolPing();
  if (tool == QLatin1String("get_layers"))
    return toolGetLayers();
  if (tool == QLatin1String("get_entities"))
    return toolGetEntities(args);
  if (tool == QLatin1String("get_context"))
    return toolGetContext(args);
  if (tool == QLatin1String("create_line"))
    return toolCreateLine(args);
  if (tool == QLatin1String("create_circle"))
    return toolCreateCircle(args);
  if (tool == QLatin1String("create_multiline"))
    return toolCreateMultiline(args);
  if (tool == QLatin1String("multiline_lcorner"))
    return toolMultilineCorner(args, 'L');
  if (tool == QLatin1String("multiline_tcorner"))
    return toolMultilineCorner(args, 'T');
  if (tool == QLatin1String("multiline_ccorner"))
    return toolMultilineCorner(args, 'C');
  if (tool == QLatin1String("create_stair"))
    return toolCreateStair(args);
  if (tool == QLatin1String("create_elevator"))
    return toolCreateElevator(args);
  if (tool == QLatin1String("create_bolt"))
    return toolCreateBolt(args);
  if (tool == QLatin1String("create_hole"))
    return toolCreateHole(args);
  if (tool == QLatin1String("create_hole_polar"))
    return toolCreateHolePolar(args);
  if (tool == QLatin1String("create_hole_section"))
    return toolCreateHoleSection(args);
  if (tool == QLatin1String("create_door"))
    return toolCreateDoor(args);
  if (tool == QLatin1String("create_window"))
    return toolCreateWindow(args);
  if (tool == QLatin1String("create_room"))
    return toolCreateRoom(args);
  if (tool == QLatin1String("create_core"))
    return toolCreateCore(args);
  if (tool == QLatin1String("set_drawing_scale"))
    return toolSetDrawingScale(args);
  if (tool == QLatin1String("create_dimension"))
    return toolCreateDimension(args);
  if (tool == QLatin1String("create_circle_dimension"))
    return toolCreateCircleDimension(args);
  if (tool == QLatin1String("run_dimension_tool"))
    return toolRunDimensionTool(args);
  if (tool == QLatin1String("merge_dimensions"))
    return toolMergeDimensions(args);
  if (tool == QLatin1String("split_dimension"))
    return toolSplitDimension(args);
  if (tool == QLatin1String("create_gdt"))
    return toolCreateGdt(args);
  if (tool == QLatin1String("create_datum"))
    return toolCreateDatum(args);
  if (tool == QLatin1String("edit_gdt"))
    return toolEditGdt(args);
  if (tool == QLatin1String("erase_entities"))
    return toolEraseEntities(args);
  if (tool == QLatin1String("get_records"))
    return toolGetRecords(args);
  if (tool == QLatin1String("delete_records"))
    return toolDeleteRecords(args);
  if (tool == QLatin1String("edit_entity"))
    return toolEditEntity(args);
  if (tool == QLatin1String("dimension_style"))
    return toolDimensionStyle(args);
  if (tool == QLatin1String("create_box_text"))
    return toolCreateBoxText(args);
  if (tool == QLatin1String("create_hatch"))
    return toolCreateHatch(args);
  if (tool == QLatin1String("create_layer"))
    return toolCreateLayer(args);
  if (tool == QLatin1String("list_hatch_patterns"))
    return toolListHatchPatterns(args);
  if (tool == QLatin1String("list_blocks"))
    return toolListBlocks(args);
  if (tool == QLatin1String("insert_block"))
    return toolInsertBlock(args);
  if (tool == QLatin1String("screenshot"))
    return toolScreenshot(args);
  if (tool == QLatin1String("build_plan"))
    return toolBuildPlan(args);
  if (tool == QLatin1String("set_group"))
    return toolSetGroup(args);
  if (tool == QLatin1String("delete_group"))
    return toolDeleteGroup(args);
  if (tool == QLatin1String("get_plan"))
    return toolGetPlan(args);
  if (tool == QLatin1String("open_drawing"))
    return toolOpenDrawing(args);
  if (tool == QLatin1String("new_drawing"))
    return toolNewDrawing();
  if (tool == QLatin1String("undo"))
    return toolUndo();
  if (tool == QLatin1String("redo"))
    return toolRedo();
  if (tool == QLatin1String("set_layer_height"))
    return toolSetLayerHeight(args);
  if (tool == QLatin1String("get_model_3d"))
    return toolGetModel3D(args);
  if (tool == QLatin1String("view_3d"))
    return toolView3D(args);
  if (tool == QLatin1String("export_3d_obj"))
    return toolExport3DObj(args);
  if (tool == QLatin1String("edit_shaft"))
    return toolEditShaft(args);
  if (tool == QLatin1String("create_shaft"))
    return toolCreateShaft(args);
  if (tool == QLatin1String("create_bearing"))
    return toolCreateBearing(args);
  if (tool == QLatin1String("create_revolve"))
    return toolCreateRevolve(args);
  if (tool == QLatin1String("create_projection"))
    return toolCreateProjection(args);
  if (tool == QLatin1String("draw_isometric"))
    return toolDrawIsometric(args);
  if (tool == QLatin1String("shaft_info"))
    return toolShaftInfo(args);
  if (tool == QLatin1String("insert_bearing"))
    return toolInsertBearing(args);
  if (tool == QLatin1String("regen_projections"))
    return toolRegenProjections(args);
  if (tool == QLatin1String("create_extrude"))
    return toolCreateExtrude(args);
  if (tool == QLatin1String("depth_move"))
    return toolDepthMove(args);
  if (tool == QLatin1String("bool_parts"))
    return toolBoolParts(args);
  if (tool == QLatin1String("place_part"))
    return toolPlacePart(args);
  if (tool == QLatin1String("create_cylinder"))
    return toolCreateCylinder(args);
  if (tool == QLatin1String("plate_depth"))
    return toolPlateDepth(args);
  if (tool == QLatin1String("section_view"))
    return toolSectionView(args);
  if (tool == QLatin1String("move_entities"))
    return toolMoveEntities(args);
  if (tool == QLatin1String("bool_sketch"))
    return toolBoolSketch(args);
  if (tool == QLatin1String("edge_fillet"))
    return toolEdgeFillet(args);
  if (tool == QLatin1String("part_symmetry"))
    return toolPartSymmetry(args);
  if (tool == QLatin1String("half_view"))
    return toolHalfView(args);
  if (tool == QLatin1String("housing_hole"))
    return toolHousingHole(args);
  if (tool == QLatin1String("create_rectangle"))
    return toolCreateRectangle(args);

  return fail(QStringLiteral("알 수 없는 도구입니다: '%1'. 사용 가능: ping, "
                             "get_layers, get_entities, create_line, "
                             "create_circle, create_multiline, multiline_lcorner, multiline_tcorner, multiline_ccorner, create_stair, create_elevator, create_bolt, create_door, create_window, create_room, create_core, set_drawing_scale, list_blocks, insert_block, create_dimension, build_plan, set_group, delete_group, get_plan, screenshot, new_drawing, open_drawing, undo")
                  .arg(tool));
}

// ─────────────────────────────────────────────────────────────────────────────
// 도구
// ─────────────────────────────────────────────────────────────────────────────

QJsonObject AiBridgeServer::toolPing() {
  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("app"), QStringLiteral("AutoDraft"));
  MyGraphicsScene *scene = m_ctx ? m_ctx->activeScene() : nullptr;
  result.insert(QStringLiteral("hasActiveDrawing"), scene != nullptr);
  if (scene)
    result.insert(QStringLiteral("itemCount"), scene->items().size());
  if (scene)
    result.insert(QStringLiteral("drawingScale"), scene->drawingScale());
  return result;
}

QJsonObject AiBridgeServer::toolGetLayers() {
  if (!m_ctx || !m_ctx->layerManager())
    return fail(QStringLiteral("레이어 관리자를 사용할 수 없습니다."));

  QJsonArray layers;
  const QList<Layer> all = m_ctx->layerManager()->getAllLayers();
  for (int i = 0; i < all.size(); ++i) {
    const Layer &layer = all.at(i);
    QJsonObject o;
    o.insert(QStringLiteral("name"), layer.name());
    o.insert(QStringLiteral("color"), layer.color().name());
    o.insert(QStringLiteral("weight"), layer.weight());
    o.insert(QStringLiteral("linetype"), layer.linetype());
    o.insert(QStringLiteral("on"), layer.isLayerOn());
    o.insert(QStringLiteral("locked"), layer.isLayerLock());
    o.insert(QStringLiteral("current"), layer.isCurrent());
    o.insert(QStringLiteral("elevation"), layer.elevation());
    o.insert(QStringLiteral("height"), layer.height());
    layers.append(o);
  }
  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("layers"), layers);
  return result;
}

QJsonObject AiBridgeServer::toolGetEntities(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;

  const QString layerFilter = args.value(QStringLiteral("layer")).toString();
  const QString typeFilter = args.value(QStringLiteral("type")).toString();
  const QString groupFilter = args.value(QStringLiteral("group")).toString();
  int limit = args.value(QStringLiteral("limit")).toInt(kDefaultEntityLimit);
  if (limit < 1)
    limit = 1;
  if (limit > kMaxEntityLimit)
    limit = kMaxEntityLimit;
  const int offset = qMax(0, args.value(QStringLiteral("offset")).toInt(0));

  QJsonArray entities;
  int matched = 0;
  const QList<QGraphicsItem *> items = scene->items();
  for (int i = 0; i < items.size(); ++i) {
    QGraphicsItem *item = items.at(i);
    if (dynamic_cast<BlockItem *>(item->parentItem()) != nullptr)
      continue;
    CadItem *cad = dynamic_cast<CadItem *>(item);
    if (!cad)
      continue;
    if (!layerFilter.isEmpty() && cad->layerName() != layerFilter)
      continue;
    if (!groupFilter.isEmpty() && item->data(kGroupDataKey).toString() != groupFilter)
      continue;
    if (!typeFilter.isEmpty() &&
        cad->getProperties().value(QStringLiteral("Type")).toString().compare(
            typeFilter, Qt::CaseInsensitive) != 0)
      continue;

    if (matched >= offset && entities.size() < limit) {
      QJsonObject o = describeItem(item);
      // withPart: 이 도형이 속한 기계 부품 (부품 표시 · 영역 방식 회전체 경계 — 속성 도크와 같은 판정, 2026-12-03)
      if (args.value(QStringLiteral("withPart")).toBool(false)) {
        QString pid = item->data(MECH_DATA_PART_ID).toString();
        QString how = QStringLiteral("tag");
        if (pid.isEmpty()) {
          pid = RevolveProfile::areaPartOfItem(scene, item);
          how = QStringLiteral("areaBoundary");
        }
        if (!pid.isEmpty() && scene->symbolRegistry()->hasSymbol(pid)) {
          o.insert(QStringLiteral("part"), scene->symbolRegistry()->symbolInfo(pid).name);
          o.insert(QStringLiteral("partBy"), how);
        }
      }
      entities.append(o);
    }
    ++matched;
  }

  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("total"), matched);
  result.insert(QStringLiteral("returned"), entities.size());
  result.insert(QStringLiteral("offset"), offset);
  result.insert(QStringLiteral("entities"), entities);
  if (matched > offset + entities.size())
    result.insert(QStringLiteral("note"),
                  QStringLiteral("결과가 더 있습니다. offset 을 %1 로 올려 다시 "
                                 "호출하거나 layer/type 으로 좁히세요.")
                      .arg(offset + entities.size()));
  return result;
}

// 사용자가 지금 보고·고른 것: 선택된 객체(get_entities 와 같은 형식), 도면 화면 위의
// 마지막 커서 위치와 마지막 왼쪽 클릭 위치(도면 좌표 mm), 도면 이름, 현재 레이어, 실행 중 도구.
// "이거/선택한 것/여기" 같은 요청을 처리할 때 Claude 가 먼저 부른다. 읽기 전용.
QJsonObject AiBridgeServer::toolGetContext(const QJsonObject &args) {
  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  MyGraphicsScene *scene = m_ctx ? m_ctx->activeScene() : nullptr;
  result.insert(QStringLiteral("hasActiveDrawing"), scene != nullptr);
  if (m_ctx && m_ctx->layerManager() && m_ctx->layerManager()->getCurrentLayer())
    result.insert(QStringLiteral("currentLayer"),
                  m_ctx->layerManager()->getCurrentLayer()->name());
  if (!scene)
    return result;

  auto pt = [](const QPointF &p) {
    return QJsonArray{qRound(p.x() * 10.0) / 10.0, qRound(p.y() * 10.0) / 10.0};
  };

  if (DrawSubWindow *dw = m_ctx->activeDrawWindow()) {
    result.insert(QStringLiteral("drawing"), dw->windowTitle());
    if (AbstractTool *t = dw->tool())
      result.insert(QStringLiteral("activeTool"), QString::fromLatin1(t->metaObject()->className()));
  }
  if (MyGraphicsView *view = m_ctx->activeView()) {
    if (view->hasLastCursor())
      result.insert(QStringLiteral("cursor"), pt(view->lastCursorScenePos()));
    if (view->hasLastClick())
      result.insert(QStringLiteral("lastClick"), pt(view->lastClickScenePos()));
    // 지금 화면에 보이는 도면 범위 [x, y, w, h]
    const QRectF vis = view->mapToScene(view->viewport()->rect()).boundingRect();
    result.insert(QStringLiteral("visibleArea"),
                  QJsonArray{qRound(vis.x()), qRound(vis.y()), qRound(vis.width()),
                             qRound(vis.height())});
  }

  int limit = args.value(QStringLiteral("limit")).toInt(100);
  limit = qBound(1, limit, kMaxEntityLimit);
  QJsonArray selected;
  int total = 0;
  int shaftRefs = 0;
  const QList<QGraphicsItem *> items = scene->selectedItems();
  for (QGraphicsItem *item : items) {
    if (dynamic_cast<BlockItem *>(item->parentItem()) != nullptr)
      continue;
    if (!dynamic_cast<CadItem *>(item))
      continue;
    if (selected.size() < limit) {
      QJsonObject o = describeItem(item);
      // 축(create_shaft)의 외형·치수·선이면 어느 축의 무슨 구간인지 (축을 고칠 때 shaft_info 를 따로 부를 필요 없음)
      if (shaftRefs < 20) {
        const QJsonObject sr = shaftRefForItem(scene, item);
        if (!sr.isEmpty()) {
          o.insert(QStringLiteral("shaft"), sr);
          ++shaftRefs;
        }
      }
      selected.append(o);
    }
    ++total;
  }
  result.insert(QStringLiteral("selectedCount"), total);
  result.insert(QStringLiteral("selected"), selected);
  if (total > selected.size())
    result.insert(QStringLiteral("note"),
                  QStringLiteral("선택이 더 있습니다. limit 을 올려 다시 호출하세요."));
  return result;
}

QString AiBridgeServer::selectionSummary() {
  MyGraphicsScene *scene = m_ctx ? m_ctx->activeScene() : nullptr;
  if (!scene)
    return QString();
  QStringList parts;
  QStringList sel;
  int total = 0;
  for (QGraphicsItem *item : scene->selectedItems()) {
    if (dynamic_cast<BlockItem *>(item->parentItem()) != nullptr)
      continue;
    CadItem *cad = dynamic_cast<CadItem *>(item);
    if (!cad)
      continue;
    ++total;
    if (sel.size() >= 12)
      continue;
    const QMap<QString, QVariant> pr = cad->getProperties();
    QString s = QStringLiteral("id %1 %2").arg(idForItem(item)).arg(pr.value(QStringLiteral("Type")).toString());
    const QString content = pr.value(QStringLiteral("Content")).toString();
    if (!content.isEmpty())
      s += QStringLiteral(" \"%1\"").arg(content.left(30));
    s += QStringLiteral(" [%1]").arg(cad->layerName());
    const QJsonObject sr = shaftRefForItem(scene, item);
    if (!sr.isEmpty()) {
      s += QStringLiteral(" → %1 구간 %2/%3").arg(sr.value(QStringLiteral("part")).toString())
               .arg(sr.value(QStringLiteral("segment")).toInt())
               .arg(sr.value(QStringLiteral("segments")).toArray().size());
      const QJsonObject sg = sr.value(QStringLiteral("segments")).toArray()
                                 .at(sr.value(QStringLiteral("segment")).toInt() - 1).toObject();
      s += QStringLiteral(" (Ø%1 %2 길이 %3)").arg(sg.value(QStringLiteral("diameter")).toDouble())
               .arg(sg.value(QStringLiteral("fit")).toString())
               .arg(sg.value(QStringLiteral("length")).toDouble());
      if (sr.contains(QStringLiteral("measuresText")))
        s += QStringLiteral(" 치수=%1").arg(sr.value(QStringLiteral("measuresText")).toString());
      s += QStringLiteral(" shaftId %1").arg(sr.value(QStringLiteral("shaftOutlineId")).toInt());
    }
    sel << s;
  }
  if (total == 0)
    parts << QStringLiteral("선택: 없음");
  else
    parts << QStringLiteral("선택 %1개: %2%3").arg(total).arg(sel.join(QStringLiteral("; ")))
                 .arg(total > sel.size() ? QStringLiteral(" …") : QString());
  auto fmt = [](const QPointF &p) { return QStringLiteral("(%1, %2)").arg(qRound(p.x())).arg(qRound(p.y())); };
  if (MyGraphicsView *v = m_ctx->activeView()) {
    if (v->hasLastClick())
      parts << QStringLiteral("마지막 클릭 %1").arg(fmt(v->lastClickScenePos()));
    if (v->hasLastCursor())
      parts << QStringLiteral("커서 %1").arg(fmt(v->lastCursorScenePos()));
    const QRectF vis = v->mapToScene(v->viewport()->rect()).boundingRect();
    parts << QStringLiteral("화면 중앙 %1").arg(fmt(vis.center()));
  }
  parts << QStringLiteral("축척 1:%1").arg(scene->drawingScale());
  return parts.join(QStringLiteral(" · "));
}

QJsonObject AiBridgeServer::toolCreateLine(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;

  QPointF p1;
  QPointF p2;
  if (!readPoint(args.value(QStringLiteral("p1")), p1) ||
      !readPoint(args.value(QStringLiteral("p2")), p2))
    return fail(QStringLiteral("p1, p2 는 [x, y] 형식의 숫자 배열이어야 합니다. "
                               "예: {\"p1\":[0,0],\"p2\":[100,50]}"));
  if (QLineF(p1, p2).length() < 0.001)
    return fail(QStringLiteral("p1 과 p2 가 같은 점입니다. 서로 다른 두 점을 "
                               "지정하세요."));

  Layer *layer = resolveLayer(args, err);
  if (!layer)
    return err;

  QGraphicsItem *item =
      m_ctx->entityFactory()->createLine(QLineF(p1, p2), penForLayer(layer));
  return placeItem(scene, item, layer);
}

QJsonObject AiBridgeServer::toolCreateCircle(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;

  QPointF center;
  if (!readPoint(args.value(QStringLiteral("center")), center))
    return fail(QStringLiteral("center 는 [x, y] 형식의 숫자 배열이어야 합니다. "
                               "예: {\"center\":[0,0],\"radius\":50}"));
  const double radius = args.value(QStringLiteral("radius")).toDouble(0.0);
  if (radius <= 0.0)
    return fail(QStringLiteral("radius 는 0 보다 큰 숫자(mm)여야 합니다."));

  Layer *layer = resolveLayer(args, err);
  if (!layer)
    return err;

  QGraphicsItem *item = m_ctx->entityFactory()->createCircle(
      center, radius, penForLayer(layer));
  return placeItem(scene, item, layer);
}

QSet<QGraphicsItem *> AiBridgeServer::snapshotItems(MyGraphicsScene *scene) const {
  QSet<QGraphicsItem *> set;
  const QList<QGraphicsItem *> items = scene->items();
  for (int i = 0; i < items.size(); ++i)
    set.insert(items.at(i));
  return set;
}

// snapshotItems 이후 새로 생긴 CadItem 을 모아 응답 형태로 만든다
QJsonObject AiBridgeServer::newItemsResult(MyGraphicsScene *scene,
                                           const QSet<QGraphicsItem *> &before,
                                           const QString &emptyMessage) {
  QJsonArray created;
  int createdCount = 0;
  QMap<QString, int> perLayer;
  const QList<QGraphicsItem *> after = scene->items();
  for (int i = 0; i < after.size(); ++i) {
    QGraphicsItem *item = after.at(i);
    CadItem *cad = dynamic_cast<CadItem *>(item);
    if (before.contains(item) || !cad)
      continue;
    ++createdCount;
    perLayer[cad->layerName()] += 1;
    if (created.size() < 40)
      created.append(describeItem(item));
  }
  if (createdCount == 0)
    return fail(emptyMessage);

  QJsonObject layers;
  for (QMap<QString, int>::const_iterator it = perLayer.constBegin();
       it != perLayer.constEnd(); ++it)
    layers.insert(it.key(), it.value());

  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("createdCount"), createdCount);
  result.insert(QStringLiteral("countByLayer"), layers);
  result.insert(QStringLiteral("entities"), created);
  if (createdCount > created.size())
    result.insert(QStringLiteral("note"),
                  QStringLiteral("생성 객체가 많아 앞 %1개만 표시했습니다. 전체는 "
                                 "get_entities 로 조회하세요.")
                      .arg(created.size()));
  return result;
}

// 계단평면(StairPlanTool). 설정창 없이 도면에 저장된 기본값을 불러와 넘긴 값만 덮어쓴다.
//   p1(UP), p2(DN) = 계단참 벽선의 두 모서리, toward = 계단이 뻗어 나갈 쪽의 한 점
QJsonObject AiBridgeServer::toolCreateStair(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;

  QPointF p1;
  QPointF p2;
  QPointF toward;
  if (!readPoint(args.value(QStringLiteral("p1")), p1) ||
      !readPoint(args.value(QStringLiteral("p2")), p2) ||
      !readPoint(args.value(QStringLiteral("toward")), toward))
    return fail(QStringLiteral("p1, p2, toward 는 모두 [x, y] 형식이어야 합니다. "
                               "p1/p2 는 계단참 벽선의 두 모서리(UP, DN), toward 는 "
                               "계단이 뻗어 나갈 쪽의 점입니다. 예: "
                               "{\"p1\":[0,0],\"p2\":[2400,0],\"toward\":[1200,-500]}"));
  const QLineF wall(p1, p2);
  if (wall.length() < 1.0)
    return fail(QStringLiteral("p1 과 p2 가 같은 점입니다. 계단참 벽선의 두 모서리를 "
                               "서로 다르게 지정하세요."));
  // toward 가 벽선 위에 놓이면 방향을 정할 수 없다
  const double side = (p2.x() - p1.x()) * (toward.y() - p1.y()) -
                      (p2.y() - p1.y()) * (toward.x() - p1.x());
  if (qAbs(side) / wall.length() < 1.0)
    return fail(QStringLiteral("toward 가 p1-p2 벽선 위에 있어 계단 방향을 정할 수 "
                               "없습니다. 벽선에서 떨어진 쪽의 점을 지정하세요."));

  StairPlanParams params = StairPlanTool::loadParams(scene);
  if (args.contains(QStringLiteral("type")))
    params.type = args.value(QStringLiteral("type")).toInt();
  if (args.contains(QStringLiteral("up")))
    params.up = args.value(QStringLiteral("up")).toInt();
  if (args.contains(QStringLiteral("down")))
    params.down = args.value(QStringLiteral("down")).toInt();
  if (args.contains(QStringLiteral("midSteps")))
    params.midSteps = args.value(QStringLiteral("midSteps")).toInt();
  if (args.contains(QStringLiteral("tread")))
    params.tread = args.value(QStringLiteral("tread")).toDouble();
  if (args.contains(QStringLiteral("treadLen")))
    params.treadLen = args.value(QStringLiteral("treadLen")).toDouble();
  if (args.contains(QStringLiteral("land")))
    params.land = args.value(QStringLiteral("land")).toDouble();
  if (args.contains(QStringLiteral("numbering")))
    params.numbering = args.value(QStringLiteral("numbering")).toBool();
  if (args.contains(QStringLiteral("nonslip")))
    params.nonslip = args.value(QStringLiteral("nonslip")).toBool();
  if (args.contains(QStringLiteral("layer")))
    params.layer = args.value(QStringLiteral("layer")).toString();
  if (args.contains(QStringLiteral("nonslipLayer")))
    params.nonslipLayer = args.value(QStringLiteral("nonslipLayer")).toString();

  if (params.type != 1 && params.type != 2)
    return fail(QStringLiteral("type 은 1(기본) 또는 2(계단참에도 중간계단) 입니다."));
  if (params.up < 0 || params.down < 0 || (params.up == 0 && params.down == 0))
    return fail(QStringLiteral("up/down(계단 수)은 0 이상이고 둘 다 0 일 수는 "
                               "없습니다. 한쪽만 0 이면 직진 단일 계단, 둘 다 1 이상이면 "
                               "꺾임(U자) 계단입니다."));
  if (params.tread <= 0.0 || params.land < 0.0)
    return fail(QStringLiteral("tread(디딤판 폭)는 0 보다 커야 하고 land(계단참 "
                               "길이)는 0 이상이어야 합니다."));
  if (params.layer.isEmpty())
    params.layer = QStringLiteral("st");
  if (params.nonslipLayer.isEmpty())
    params.nonslipLayer = params.layer;

  const QSet<QGraphicsItem *> before = snapshotItems(scene);
  {
    SnapSuspender guard(m_ctx->snapManager());
    StairPlanTool *tool = new StairPlanTool(params);
    tool->setHeadless(true);
    m_ctx->startTool(tool);
    tool->mousePress(p1, Qt::LeftButton);
    tool->mousePress(p2, Qt::LeftButton);
    tool->mousePress(toward, Qt::LeftButton);
  }

  QJsonObject result = newItemsResult(
      scene, before,
      QStringLiteral("계단이 만들어지지 않았습니다. 계단 수·벽선 길이를 확인하세요."));
  if (!result.value(QStringLiteral("ok")).toBool())
    return result;
  QJsonObject used;
  used.insert(QStringLiteral("type"), params.type);
  used.insert(QStringLiteral("up"), params.up);
  used.insert(QStringLiteral("down"), params.down);
  used.insert(QStringLiteral("midSteps"), params.midSteps);
  used.insert(QStringLiteral("tread"), params.tread);
  used.insert(QStringLiteral("treadLen"), params.treadLen);
  used.insert(QStringLiteral("land"), params.land);
  used.insert(QStringLiteral("numbering"), params.numbering);
  used.insert(QStringLiteral("nonslip"), params.nonslip);
  used.insert(QStringLiteral("layer"), params.layer);
  used.insert(QStringLiteral("nonslipLayer"), params.nonslipLayer);
  result.insert(QStringLiteral("paramsUsed"), used);
  return result;
}

// 엘리베이터 평면(ElevatorTool). 설정창 없이 저장된 기본값 + 인승 규격(JSON) 또는 직접 치수.
//   p1 = 승강로 문 쪽 모서리, p2 = 대각 모서리
QJsonObject AiBridgeServer::toolCreateElevator(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;

  QPointF p1;
  QPointF p2;
  if (!readPoint(args.value(QStringLiteral("p1")), p1) ||
      !readPoint(args.value(QStringLiteral("p2")), p2))
    return fail(QStringLiteral("p1, p2 는 승강로의 대각 모서리 [x, y] 입니다. p1 이 있는 "
                               "쪽 벽에 승강기 문이 생깁니다. 예: "
                               "{\"p1\":[0,0],\"p2\":[2100,2300]}"));
  const double shaftW = qAbs(p2.x() - p1.x());
  const double shaftD = qAbs(p2.y() - p1.y());
  if (shaftW < 1.0 || shaftD < 1.0)
    return fail(QStringLiteral("p1 과 p2 는 x, y 가 모두 달라야 합니다(직사각형 "
                               "승강로)."));

  ElevatorParams params = ElevatorTool::loadParams(scene);

  // 1) 인승 규격이 주어지면 규격 JSON 에서 카 치수를 가져온다
  if (!applyElevatorSpec(args, params, nullptr, err))
    return err;

  // 2) 직접 지정한 값이 있으면 덮어쓴다
  if (args.contains(QStringLiteral("carWidth")))
    params.carWidth = args.value(QStringLiteral("carWidth")).toDouble();
  if (args.contains(QStringLiteral("carDepth")))
    params.carDepth = args.value(QStringLiteral("carDepth")).toDouble();
  if (args.contains(QStringLiteral("doorSize")))
    params.doorSize = args.value(QStringLiteral("doorSize")).toDouble();
  if (args.contains(QStringLiteral("drawWalls")))
    params.drawWalls = args.value(QStringLiteral("drawWalls")).toBool();
  if (args.contains(QStringLiteral("drawDims")))
    params.drawDims = args.value(QStringLiteral("drawDims")).toBool();

  if (params.carWidth <= 0.0 || params.carDepth <= 0.0 || params.doorSize <= 0.0)
    return fail(QStringLiteral("carWidth, carDepth, doorSize 는 0 보다 커야 합니다."));

  // 승강로 안에 들어가는지 먼저 검사한다 (도구는 경고만 하고 그려 버리므로)
  const QString fit = ElevatorTool::checkFit(shaftW, shaftD, params);
  if (!fit.isEmpty())
    return fail(QStringLiteral("승강로에 맞지 않습니다: %1 승강로(%2 x %3)를 키우거나 "
                               "더 작은 인승/치수를 선택하세요.")
                    .arg(fit)
                    .arg(shaftW, 0, 'f', 0)
                    .arg(shaftD, 0, 'f', 0));

  const QSet<QGraphicsItem *> before = snapshotItems(scene);
  {
    SnapSuspender guard(m_ctx->snapManager());
    ElevatorTool *tool = new ElevatorTool(params);
    tool->setHeadless(true);
    m_ctx->startTool(tool);
    tool->mousePress(p1, Qt::LeftButton);
    tool->mousePress(p2, Qt::LeftButton);
  }

  QJsonObject result = newItemsResult(
      scene, before,
      QStringLiteral("엘리베이터가 만들어지지 않았습니다. p1, p2 를 확인하세요."));
  if (!result.value(QStringLiteral("ok")).toBool())
    return result;
  QJsonObject used;
  used.insert(QStringLiteral("maker"), params.maker);
  used.insert(QStringLiteral("carWidth"), params.carWidth);
  used.insert(QStringLiteral("carDepth"), params.carDepth);
  used.insert(QStringLiteral("doorSize"), params.doorSize);
  used.insert(QStringLiteral("compactCounterweight"), params.compactCw);
  used.insert(QStringLiteral("drawWalls"), params.drawWalls);
  used.insert(QStringLiteral("drawDims"), params.drawDims);
  used.insert(QStringLiteral("shaftWidth"), shaftW);
  used.insert(QStringLiteral("shaftDepth"), shaftD);
  result.insert(QStringLiteral("paramsUsed"), used);
  return result;
}

// 육각볼트(KS B 1002) 정면도 기호(BoltTool). 기계부품 탭 볼트 툴과 같은 형상 알고리즘을 쓴다.
//   at = 삽입 기준점(머리/몸통 경계선 중앙), angle = 볼트가 뻗어나가는 방향(도, 0 = +X)
QJsonObject AiBridgeServer::toolCreateBolt(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;

  const QString kind =
      args.value(QStringLiteral("kind")).toString(QStringLiteral("hex"));
  if (kind != QLatin1String("hex"))
    return fail(QStringLiteral("kind 는 현재 'hex'(육각볼트)만 지원합니다."));

  QPointF at;
  if (!readPoint(args.value(QStringLiteral("at")), at))
    return fail(QStringLiteral("at 은 볼트 삽입 기준점(머리/몸통 경계선 중앙) [x, y] "
                               "입니다. 예: {\"at\":[0,0],\"diameter\":\"M20\","
                               "\"length\":60,\"angle\":0}"));

  // 호칭경 → 규격
  ToolDefaults bd("BoltTool", scene);
  const QString diameter = args.contains(QStringLiteral("diameter"))
                               ? args.value(QStringLiteral("diameter")).toString().trimmed()
                               : bd.getString("Diameter", "M10");
  const QVector<HexBoltSize> &sizes = kKsB1002HexBolts();
  int found = -1;
  QStringList labels;
  for (int i = 0; i < sizes.size(); ++i) {
    labels << sizes.at(i).label;
    if (found < 0 && sizes.at(i).label.compare(diameter, Qt::CaseInsensitive) == 0)
      found = i;
  }
  if (found < 0)
    return fail(QStringLiteral("호칭경 '%1' 규격이 없습니다. 사용 가능: %2")
                    .arg(diameter, labels.join(QStringLiteral(", "))));
  const HexBoltSize size = sizes.at(found);

  const double length = args.contains(QStringLiteral("length"))
                            ? args.value(QStringLiteral("length")).toDouble()
                            : bd.getDouble("Length", 40.0);
  if (length <= 0.0)
    return fail(QStringLiteral("length(호칭길이 L, mm)는 0 보다 커야 합니다."));

  const double angle = args.value(QStringLiteral("angle")).toDouble(0.0);
  const bool fullThread = args.contains(QStringLiteral("fullThread"))
                              ? args.value(QStringLiteral("fullThread")).toBool()
                              : bd.getBool("FullThread", true);
  const bool centerline = args.contains(QStringLiteral("centerline"))
                              ? args.value(QStringLiteral("centerline")).toBool()
                              : bd.getBool("CenterlineEnabled", true);
  const bool sideView = args.contains(QStringLiteral("sideView"))
                            ? args.value(QStringLiteral("sideView")).toBool()
                            : bd.getBool("SideViewEnabled", true);
  const QString outlineLayer = args.contains(QStringLiteral("outlineLayer"))
                                   ? args.value(QStringLiteral("outlineLayer")).toString()
                                   : bd.getString("OutlineLayer", "");
  const QString threadLayer = args.contains(QStringLiteral("threadLayer"))
                                  ? args.value(QStringLiteral("threadLayer")).toString()
                                  : bd.getString("ThreadLayer", "");

  const QSet<QGraphicsItem *> before = snapshotItems(scene);
  {
    SnapSuspender guard(m_ctx->snapManager());
    BoltTool *tool = new BoltTool();
    tool->setHeadlessParams(size, length, fullThread, centerline, sideView,
                            outlineLayer, threadLayer);
    m_ctx->startTool(tool);
    tool->mousePress(at, Qt::LeftButton);                       // 기준점
    tool->processCommand(QString::number(angle, 'f', 6));        // 방향 각도 → 배치
    tool->mousePress(at, Qt::RightButton);                       // 툴 종료
  }

  QJsonObject result = newItemsResult(
      scene, before,
      QStringLiteral("볼트가 만들어지지 않았습니다. at, diameter, length 를 확인하세요."));
  if (!result.value(QStringLiteral("ok")).toBool())
    return result;
  QJsonObject used;
  used.insert(QStringLiteral("kind"), kind);
  used.insert(QStringLiteral("diameter"), size.label);
  used.insert(QStringLiteral("length"), length);
  used.insert(QStringLiteral("angle"), angle);
  used.insert(QStringLiteral("headAcrossFlats"), size.s);
  used.insert(QStringLiteral("headHeight"), size.k);
  used.insert(QStringLiteral("threadLength"),
              fullThread ? length : hexBoltThreadLength(size.d, length));
  used.insert(QStringLiteral("fullThread"), fullThread);
  used.insert(QStringLiteral("centerline"), centerline);
  used.insert(QStringLiteral("sideView"), sideView);
  used.insert(QStringLiteral("outlineLayer"), outlineLayer);
  used.insert(QStringLiteral("threadLayer"), threadLayer);
  result.insert(QStringLiteral("paramsUsed"), used);
  return result;
}

// ---- 구멍(HoleTool / HolePTool / HoleSectionTool) -------------------------------------
// 구멍 설정창(HoleDialog)과 같은 규칙으로 args 를 MyHole 로 만든다.
//   diameter 생략 + thread 지정 → 탭드릴 지름(호칭지름 - 피치), 카운터보어/싱크 지름 생략 → 기본구멍 x 1.8,
//   막힌 구멍 + 탭 → 탭 깊이 생략 시 depth - 4 x 피치.
// 오류면 errMsg 를 채우고 false.
static bool readHoleSpec(const QJsonObject &args, const QString &ns, MyGraphicsScene *scene,
                         LayerManager *lm, MyHole &out, QString &errMsg) {
  ToolDefaults hd(ns, scene);
  MyHole d;

  const bool threaded = args.contains(QStringLiteral("thread")) &&
                        !args.value(QStringLiteral("thread")).toString().trimmed().isEmpty();
  double pitch = 0.0;
  if (threaded) {
    d.isThreaded = true;
    d.threadSpec = args.value(QStringLiteral("thread")).toString().trimmed();
    double major = 0.0;
    if (!MyHole::parseThreadSpec(d.threadSpec, major, pitch)) {
      errMsg = QStringLiteral("thread '%1' 를 해석할 수 없습니다. 예: \"M10x1.5\"").arg(d.threadSpec);
      return false;
    }
    d.threadClass = args.value(QStringLiteral("threadClass")).toString(QStringLiteral("6H"));
    d.diameter = major - pitch; // 탭드릴 근사식(설정창과 동일)
  }
  if (args.contains(QStringLiteral("diameter")))
    d.diameter = args.value(QStringLiteral("diameter")).toDouble();
  if (d.diameter <= 0.0) {
    errMsg = QStringLiteral("diameter(드릴 지름, mm)를 0 보다 크게 지정하세요. 탭 구멍이면 thread 만 줘도 됩니다.");
    return false;
  }

  d.throughHole = args.value(QStringLiteral("through")).toBool(true);
  if (!d.throughHole) {
    d.depth = args.value(QStringLiteral("depth")).toDouble(0.0);
    if (d.depth <= 0.0) {
      errMsg = QStringLiteral("막힌 구멍(through:false)은 depth(깊이, mm)가 필요합니다.");
      return false;
    }
    if (threaded) {
      const double clearance = 4.0 * pitch;
      d.threadDepth = args.contains(QStringLiteral("threadDepth"))
                          ? args.value(QStringLiteral("threadDepth")).toDouble()
                          : qMax(0.0, d.depth - clearance);
      if (d.threadDepth > d.depth) {
        errMsg = QStringLiteral("threadDepth 는 depth 보다 클 수 없습니다.");
        return false;
      }
    }
  }
  d.toleranceClass = args.value(QStringLiteral("tolerance")).toString();

  const QJsonValue cb = args.value(QStringLiteral("counterbore"));
  if (cb.isObject()) {
    const QJsonObject o = cb.toObject();
    d.hasCounterbore = true;
    d.cbDiameter = o.contains(QStringLiteral("diameter")) ? o.value(QStringLiteral("diameter")).toDouble()
                                                          : d.diameter * 1.8;
    d.cbDepth = o.value(QStringLiteral("depth")).toDouble(6.0);
    if (d.cbDiameter <= d.diameter || d.cbDepth <= 0.0) {
      errMsg = QStringLiteral("counterbore.diameter 는 구멍 지름보다 커야 하고 depth 는 0 보다 커야 합니다.");
      return false;
    }
  }
  const QJsonValue cs = args.value(QStringLiteral("countersink"));
  if (cs.isObject()) {
    const QJsonObject o = cs.toObject();
    d.hasCountersink = true;
    d.csDiameter = o.contains(QStringLiteral("diameter")) ? o.value(QStringLiteral("diameter")).toDouble()
                                                          : d.diameter * 1.8;
    d.csAngle = o.value(QStringLiteral("angle")).toDouble(90.0);
    if (d.csDiameter <= d.diameter || d.csAngle <= 0.0 || d.csAngle >= 180.0) {
      errMsg = QStringLiteral("countersink.diameter 는 구멍 지름보다 커야 하고 angle 은 0~180 사이여야 합니다.");
      return false;
    }
  }

  const QString rm = args.value(QStringLiteral("renderMode")).toString(QStringLiteral("full")).toLower();
  if (rm == QLatin1String("right"))
    d.renderMode = HoleRenderMode::Right;
  else if (rm == QLatin1String("left"))
    d.renderMode = HoleRenderMode::Left;
  else if (rm == QLatin1String("full"))
    d.renderMode = HoleRenderMode::Full;
  else {
    errMsg = QStringLiteral("renderMode 는 full | right | left 중 하나입니다.");
    return false;
  }

  d.showCenterLine = args.contains(QStringLiteral("centerline"))
                         ? args.value(QStringLiteral("centerline")).toBool()
                         : hd.getBool("ShowCenterLine", true);

  // 레이어: 지정하지 않으면 도면에 저장된 구멍 도구 기본값(없으면 현재 레이어)
  const QJsonObject layers = args.value(QStringLiteral("layers")).toObject();
  struct LayerField {
    const char *key;
    const char *dflt;
    QString *dst;
  };
  const LayerField fields[] = {{"base", "BaseLayer", &d.baseLayer},
                               {"thread", "ThreadLayer", &d.threadLayer},
                               {"counterbore", "CbLayer", &d.cbLayer},
                               {"countersink", "CsLayer", &d.csLayer}};
  for (const LayerField &f : fields) {
    const QString name = layers.contains(QLatin1String(f.key))
                             ? layers.value(QLatin1String(f.key)).toString()
                             : hd.getString(f.dflt, QString());
    if (!name.isEmpty() && lm && !lm->getLayer(name)) {
      errMsg = QStringLiteral("layers.%1 '%2' 레이어가 없습니다. get_layers 로 확인하세요.")
                   .arg(QLatin1String(f.key), name);
      return false;
    }
    *f.dst = name;
  }
  out = d;
  return true;
}

static QJsonObject holeSpecJson(const MyHole &d) {
  QJsonObject o;
  o.insert(QStringLiteral("diameter"), d.diameter);
  o.insert(QStringLiteral("through"), d.throughHole);
  if (!d.throughHole)
    o.insert(QStringLiteral("depth"), d.depth);
  if (d.isThreaded) {
    o.insert(QStringLiteral("thread"), d.threadSpec);
    o.insert(QStringLiteral("threadClass"), d.threadClass);
    if (!d.throughHole)
      o.insert(QStringLiteral("threadDepth"), d.threadDepth);
  }
  if (!d.toleranceClass.isEmpty())
    o.insert(QStringLiteral("tolerance"), d.toleranceClass);
  if (d.hasCounterbore) {
    QJsonObject c;
    c.insert(QStringLiteral("diameter"), d.cbDiameter);
    c.insert(QStringLiteral("depth"), d.cbDepth);
    o.insert(QStringLiteral("counterbore"), c);
  }
  if (d.hasCountersink) {
    QJsonObject c;
    c.insert(QStringLiteral("diameter"), d.csDiameter);
    c.insert(QStringLiteral("angle"), d.csAngle);
    o.insert(QStringLiteral("countersink"), c);
  }
  o.insert(QStringLiteral("centerline"), d.showCenterLine);
  return o;
}

// 구멍(HoleTool, "그리기" 탭 구멍). at 한 점(+X/Y 격자 배열) 또는 기준선 2개 + 오프셋으로 배치.

namespace {
// MCP oneSide: 이 호출 동안만 "대칭 짝 구멍 안 만듦" (구멍 도구의 Shift, HoleSymLink)
struct OneSideGuard {
  explicit OneSideGuard(bool on) { HoleSymLink::setForceOneSide(on); }
  ~OneSideGuard() { HoleSymLink::setForceOneSide(false); }
};
} // namespace

QJsonObject AiBridgeServer::toolCreateHole(const QJsonObject &args) {
  const OneSideGuard oneSide(args.value(QStringLiteral("oneSide")).toBool(false));
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;

  MyHole data;
  QString msg;
  if (!readHoleSpec(args, QStringLiteral("HoleTool"), scene, m_ctx->layerManager(), data, msg))
    return fail(msg);

  const bool cornerMode = args.contains(QStringLiteral("refLine1")) ||
                          args.contains(QStringLiteral("refLine2"));
  QPointF at, ref1, ref2;
  double offsetX = 0.0, offsetY = 0.0;
  if (cornerMode) {
    if (!readPoint(args.value(QStringLiteral("refLine1")), ref1) ||
        !readPoint(args.value(QStringLiteral("refLine2")), ref2))
      return fail(QStringLiteral("refLine1, refLine2 는 기준선 위의 점 [x, y] 입니다(그 점을 클릭해 선을 고릅니다). "
                                 "예: {\"refLine1\":[500,0],\"refLine2\":[0,300],\"offsetX\":50,\"offsetY\":40}"));
    offsetX = args.value(QStringLiteral("offsetX")).toDouble(0.0);
    offsetY = args.value(QStringLiteral("offsetY")).toDouble(0.0);
    if (offsetX == 0.0 && offsetY == 0.0)
      return fail(QStringLiteral("기준선 모드는 offsetX 또는 offsetY(교차점에서 안쪽으로 떨어진 거리, mm)가 필요합니다."));
    at = ref1;
  } else if (!readPoint(args.value(QStringLiteral("at")), at)) {
    return fail(QStringLiteral("at 은 구멍 중심 [x, y] 입니다. 예: {\"at\":[100,50],\"diameter\":10} "
                               "또는 기준선 모드 {\"refLine1\":[..],\"refLine2\":[..],\"offsetX\":50,\"offsetY\":40}"));
  }

  const int countX = qMax(1, args.value(QStringLiteral("countX")).toInt(1));
  const int countY = qMax(1, args.value(QStringLiteral("countY")).toInt(1));
  const double spacingX = args.value(QStringLiteral("spacingX")).toDouble(0.0);
  const double spacingY = args.value(QStringLiteral("spacingY")).toDouble(0.0);
  if ((countX > 1 && spacingX == 0.0) || (countY > 1 && spacingY == 0.0))
    return fail(QStringLiteral("countX/countY 가 2 이상이면 spacingX/spacingY(간격, mm)를 0 이 아닌 값으로 주세요."));
  if (countX * countY > 500)
    return fail(QStringLiteral("한 번에 만들 수 있는 구멍은 500개까지입니다."));

  const QSet<QGraphicsItem *> before = snapshotItems(scene);
  {
    SnapSuspender guard(m_ctx->snapManager());
    HoleTool *tool = new HoleTool();
    tool->setHeadlessParams(data, offsetX, offsetY, countX, spacingX, countY, spacingY);
    m_ctx->startTool(tool);
    if (cornerMode) {
      tool->mousePress(ref1, Qt::LeftButton);
      tool->mousePress(ref2, Qt::LeftButton);
    } else {
      tool->mousePress(at, Qt::LeftButton);
    }
    tool->mousePress(at, Qt::RightButton); // 툴 종료
  }

  QJsonObject result = newItemsResult(
      scene, before,
      cornerMode ? QStringLiteral("구멍이 만들어지지 않았습니다. refLine1/refLine2 위치에 선이 있는지, "
                                  "두 선이 평행하지 않은지 확인하세요.")
                 : QStringLiteral("구멍이 만들어지지 않았습니다. at, diameter 를 확인하세요."));
  if (!result.value(QStringLiteral("ok")).toBool())
    return result;
  QJsonObject used = holeSpecJson(data);
  used.insert(QStringLiteral("countX"), countX);
  used.insert(QStringLiteral("countY"), countY);
  if (countX > 1)
    used.insert(QStringLiteral("spacingX"), spacingX);
  if (countY > 1)
    used.insert(QStringLiteral("spacingY"), spacingY);
  if (cornerMode) {
    used.insert(QStringLiteral("offsetX"), offsetX);
    used.insert(QStringLiteral("offsetY"), offsetY);
  }
  result.insert(QStringLiteral("paramsUsed"), used);
  return result;
}

// 구멍 P(HolePTool). anchor 에서 distance 만큼 떨어진 곳에 원형 배열. 또는 원/호 2개 선택(refCircle1/2).
QJsonObject AiBridgeServer::toolCreateHolePolar(const QJsonObject &args) {
  const OneSideGuard oneSide(args.value(QStringLiteral("oneSide")).toBool(false));
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;

  MyHole data;
  QString msg;
  if (!readHoleSpec(args, QStringLiteral("HolePTool"), scene, m_ctx->layerManager(), data, msg))
    return fail(msg);

  const bool pickMode = args.contains(QStringLiteral("refCircle1")) ||
                        args.contains(QStringLiteral("refCircle2"));
  QPointF anchor, ref1, ref2;
  double distance = 0.0;
  if (pickMode) {
    if (!readPoint(args.value(QStringLiteral("refCircle1")), ref1) ||
        !readPoint(args.value(QStringLiteral("refCircle2")), ref2))
      return fail(QStringLiteral("refCircle1, refCircle2 는 기준 원/호 위의 점 [x, y] 입니다(그 점을 클릭해 고릅니다). "
                                 "기준점=두 중심의 중점, 거리=두 반지름의 평균(볼트서클). "
                                 "예: {\"refCircle1\":[100,0],\"refCircle2\":[60,0],\"count\":6,\"diameter\":9}"));
    anchor = ref1;
  } else {
    if (!readPoint(args.value(QStringLiteral("anchor")), anchor))
      return fail(QStringLiteral("anchor 는 원형 배열 중심 [x, y] 입니다. 예: {\"anchor\":[0,0],\"distance\":50,"
                                 "\"count\":6,\"diameter\":9} (또는 refCircle1/refCircle2 로 원 2개 선택)"));
    distance = args.value(QStringLiteral("distance")).toDouble(0.0);
    if (distance < 0.0 || (distance == 0.0 && args.value(QStringLiteral("count")).toInt(1) > 1))
      return fail(QStringLiteral("distance(중심에서 구멍 중심까지 거리, mm)를 0 보다 크게 지정하세요."));
  }

  const double range = args.value(QStringLiteral("range")).toDouble(360.0);
  const int count = qMax(1, args.value(QStringLiteral("count")).toInt(1));
  if (range == 0.0 && count > 1)
    return fail(QStringLiteral("range(배열 각도 범위, 도)는 0 이 아니어야 합니다. 기본 360."));
  if (count > 500)
    return fail(QStringLiteral("한 번에 만들 수 있는 구멍은 500개까지입니다."));

  const QSet<QGraphicsItem *> before = snapshotItems(scene);
  {
    SnapSuspender guard(m_ctx->snapManager());
    HolePTool *tool = new HolePTool();
    tool->setHeadlessParams(data, distance, range, count);
    m_ctx->startTool(tool);
    if (pickMode) {
      tool->processCommand(QStringLiteral("s"));
      tool->mousePress(ref1, Qt::LeftButton);
      tool->mousePress(ref2, Qt::LeftButton);
    } else {
      tool->mousePress(anchor, Qt::LeftButton);
    }
    tool->mousePress(anchor, Qt::RightButton); // 툴 종료
  }

  QJsonObject result = newItemsResult(
      scene, before,
      pickMode ? QStringLiteral("구멍이 만들어지지 않았습니다. refCircle1/refCircle2 위치에 원 또는 호가 있는지 확인하세요.")
               : QStringLiteral("구멍이 만들어지지 않았습니다. anchor, distance, diameter 를 확인하세요."));
  if (!result.value(QStringLiteral("ok")).toBool())
    return result;
  QJsonObject used = holeSpecJson(data);
  used.insert(QStringLiteral("range"), range);
  used.insert(QStringLiteral("count"), count);
  if (!pickMode)
    used.insert(QStringLiteral("distance"), distance);
  result.insert(QStringLiteral("paramsUsed"), used);
  return result;
}

// 구멍 단면(HoleSectionTool). 이미 그려진 구멍(HoleItem)의 규격으로 단면 선들을 일반 선으로 만든다.
QJsonObject AiBridgeServer::toolCreateHoleSection(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;

  QPointF holePt, top;
  if (!readPoint(args.value(QStringLiteral("hole")), holePt) ||
      !readPoint(args.value(QStringLiteral("at")), top))
    return fail(QStringLiteral("hole 은 단면으로 그릴 기존 구멍의 중심 [x, y], at 은 단면의 상단면 기준점 [x, y] 입니다. "
                               "예: {\"hole\":[100,50],\"at\":[300,0],\"direction\":270,\"thickness\":20}"));
  if (!args.contains(QStringLiteral("direction")))
    return fail(QStringLiteral("direction 은 상단면에서 깊이(재료 안쪽) 방향의 각도(도, 0=+X, 90=+Y, 270=아래)입니다. "
                               "예: 구멍이 위에서 아래로 뚫리면 270"));
  const double angle = args.value(QStringLiteral("direction")).toDouble();
  const double value = args.value(QStringLiteral("thickness")).toDouble(0.0);
  const QString hidden = args.value(QStringLiteral("hiddenLayer")).toString();
  if (!hidden.isEmpty() && !m_ctx->layerManager()->getLayer(hidden))
    return fail(QStringLiteral("hiddenLayer '%1' 레이어가 없습니다. get_layers 로 확인하세요.").arg(hidden));

  // 가장 가까운 구멍 찾기
  HoleItem *best = nullptr;
  double bestDist = 1e18;
  int holeCount = 0;
  const QList<QGraphicsItem *> items = scene->items();
  for (int i = 0; i < items.size(); ++i) {
    HoleItem *h = dynamic_cast<HoleItem *>(items.at(i));
    if (!h)
      continue;
    ++holeCount;
    const double dist = QLineF(h->holeData().position.toPointF(), holePt).length();
    if (dist < bestDist) {
      bestDist = dist;
      best = h;
    }
  }
  if (!best)
    return fail(QStringLiteral("도면에 구멍 객체(구멍 도구로 만든 것)가 없습니다. 먼저 create_hole 또는 "
                               "create_hole_polar 로 구멍을 만드세요. 원(create_circle)은 구멍이 아닙니다."));
  const double tol = qMax(1.0, best->holeData().outerRadius() * 1.5);
  if (bestDist > tol)
    return fail(QStringLiteral("hole 위치 근처에 구멍이 없습니다(가장 가까운 구멍까지 %1mm). "
                               "get_entities 로 구멍 중심을 확인하세요. 구멍 수: %2")
                    .arg(bestDist, 0, 'f', 1)
                    .arg(holeCount));

  const QSet<QGraphicsItem *> before = snapshotItems(scene);
  {
    SnapSuspender guard(m_ctx->snapManager());
    HoleSectionTool *tool = new HoleSectionTool();
    m_ctx->startTool(tool);
    if (!tool->selectHoleHeadless(best, value, hidden)) {
      tool->mousePress(top, Qt::RightButton);
      return fail(QStringLiteral("구멍을 선택하지 못했습니다."));
    }
    const double rad = angle * M_PI / 180.0;
    const QPointF dirPt(top.x() + 100.0 * std::cos(rad), top.y() + 100.0 * std::sin(rad));
    tool->mousePress(top, Qt::LeftButton);   // 상단면 기준점
    tool->mousePress(dirPt, Qt::LeftButton); // 깊이 방향 → 단면 생성
    tool->mousePress(top, Qt::RightButton);  // 툴 종료
  }

  QJsonObject result = newItemsResult(
      scene, before, QStringLiteral("단면이 만들어지지 않았습니다. hole, at, direction 을 확인하세요."));
  if (!result.value(QStringLiteral("ok")).toBool())
    return result;
  QJsonObject used = holeSpecJson(best->holeData());
  QJsonArray center;
  center.append(best->holeData().position.x);
  center.append(best->holeData().position.y);
  used.insert(QStringLiteral("holeCenter"), center);
  used.insert(QStringLiteral("direction"), angle);
  used.insert(QStringLiteral("thickness"),
              best->holeData().throughHole ? (value > 0.0 ? value : best->holeData().diameter) : 0.0);
  if (!hidden.isEmpty())
    used.insert(QStringLiteral("hiddenLayer"), hidden);
  result.insert(QStringLiteral("paramsUsed"), used);
  return result;
}

// 문/창문 공통 입력 해석.
//   hinge  = 벽면 위 시작점(P1, 문은 경첩 쪽 끝)
//   toward = 문/창이 진행하는 방향의 점 (hinge 에서 toward 쪽으로 뻗는다)
//   side   = "left"(진행 방향 기준 왼쪽, 기본) | "right" — 벽 두께와 문이 열리는 쪽
//   wallThickness = 벽 두께(mm). 생략하면 다중선 기본 간격
// 도구는 P1(벽면 위) → P2(반대쪽 벽면, 두께+열림 방향) → P3(진행 방향) 세 점을 받는다.
bool AiBridgeServer::readWallOpening(const QJsonObject &args, QPointF &p1,
                                     QPointF &p2, QPointF &p3,
                                     double &thickness, QString &sideUsed,
                                     QJsonObject &errorOut) const {
  QPointF hinge;
  QPointF toward;
  if (!readPoint(args.value(QStringLiteral("hinge")), hinge) ||
      !readPoint(args.value(QStringLiteral("toward")), toward)) {
    errorOut = fail(QStringLiteral(
        "hinge, toward 는 [x, y] 형식이어야 합니다. hinge 는 벽면 위의 시작점, "
        "toward 는 벽을 따라 진행하는 방향의 점입니다. 예: "
        "{\"hinge\":[1000,100],\"toward\":[2000,100]}"));
    return false;
  }
  const QLineF run(hinge, toward);
  if (run.length() < 1.0) {
    errorOut = fail(QStringLiteral("hinge 와 toward 가 같은 점입니다. 벽을 따라 "
                                   "떨어진 점을 지정하세요."));
    return false;
  }
  sideUsed = args.value(QStringLiteral("side")).toString(QStringLiteral("left"));
  if (sideUsed != QLatin1String("left") && sideUsed != QLatin1String("right")) {
    errorOut = fail(QStringLiteral("side 는 \"left\" 또는 \"right\" 입니다."));
    return false;
  }
  thickness = args.contains(QStringLiteral("wallThickness"))
                  ? args.value(QStringLiteral("wallThickness")).toDouble()
                  : docWallSpacing(m_ctx->activeScene());
  if (thickness < 10.0) {
    errorOut = fail(QStringLiteral("wallThickness(벽 두께, mm)는 10 이상이어야 "
                                   "합니다."));
    return false;
  }

  const double ux = (toward.x() - hinge.x()) / run.length();
  const double uy = (toward.y() - hinge.y()) / run.length();
  const double sign = (sideUsed == QLatin1String("left")) ? 1.0 : -1.0;
  // 진행 방향을 90도 반시계 회전한 법선이 "왼쪽"
  p1 = hinge;
  p2 = QPointF(hinge.x() - uy * thickness * sign,
               hinge.y() + ux * thickness * sign);
  p3 = QPointF(hinge.x() + ux * 100.0, hinge.y() + uy * 100.0);
  return true;
}

// 평면도어 탭의 도어 종류. kind 이름 → 도구 계열 · 세부 형상
namespace {
enum DoorFamily {
  FamSingle,
  FamDouble,
  FamBiSwing,
  FamDoubleBiSwing,
  FamRevolving,
  FamSimple,
  FamSliding   // 미서기문: PlanWindowTool variant 5 (2상미서기 형상)
};

struct DoorKindInfo {
  const char *name;
  DoorFamily family;
  int style;                 // PlanDoorTool / PlanDoorDoubleTool 의 doorStyle (1 = door-113 형상)
  SimpleDoorKind simpleKind; // FamSimple 일 때만 의미가 있다
};

const DoorKindInfo kDoorKinds[] = {
    {"single", FamSingle, 0, SimpleSingle},
    {"single113", FamSingle, 1, SimpleSingle},
    {"double", FamDouble, 0, SimpleSingle},
    {"double114", FamDouble, 1, SimpleSingle},
    {"biswing", FamBiSwing, 0, SimpleSingle},
    {"doublebiswing", FamDoubleBiSwing, 0, SimpleSingle},
    {"revolving", FamRevolving, 0, SimpleSingle},
    {"simple", FamSimple, 0, SimpleSingle},
    {"simpledouble", FamSimple, 0, SimpleDouble},
    {"simplebiswing", FamSimple, 0, SimpleBiSwing},
    {"simpledoublebiswing", FamSimple, 0, SimpleDoubleBiSwing},
    {"sliding", FamSliding, 0, SimpleSingle}};

// 도구가 쓰는 정적 설정값 중 이번 호출에서 바꾼 것을 되돌리기 위한 보관소
struct DoorSettingsBackup {
  DoorFamily family = FamSingle;
  bool oldUse = false;
  double oldH = 0.0;
  double oldH1 = 0.0;
  double oldH2 = 0.0;
  int oldWings = 0;
  int oldPreset = 0;   // 미서기문: 벽 위치 미리 지정값
};

const DoorKindInfo *findDoorKind(const QString &kind) {
  const int n = int(sizeof(kDoorKinds) / sizeof(kDoorKinds[0]));
  for (int i = 0; i < n; ++i) {
    if (kind == QLatin1String(kDoorKinds[i].name))
      return &kDoorKinds[i];
  }
  return nullptr;
}
} // namespace

// 평면 도어(평면도어 탭의 11종). 설정창·벽위치창 없이 도면 기본값 + 넘긴 값으로 실행한다.
// 벽(다중선)이 이미 있으면 도구가 개구부 트림과 마감선까지 사람이 그릴 때처럼 처리한다.
QJsonObject AiBridgeServer::toolCreateDoor(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;

  QPointF p1;
  QPointF p2;
  QPointF p3;
  double thickness = 0.0;
  QString side;
  if (!readWallOpening(args, p1, p2, p3, thickness, side, err))
    return err;

  const int style = args.value(QStringLiteral("style")).toInt(0);
  if (style != 0 && style != 1)
    return fail(QStringLiteral("style 은 0(기본 평면도어) 또는 1(30도 열린 문짝 + "
                               "호) 입니다."));

  // kind 가 없으면 기존 방식(style)으로 외여닫이 계열을 고른다
  QString kind = args.value(QStringLiteral("kind")).toString();
  if (kind.isEmpty())
    kind = QStringLiteral("single");
  if (style == 1 && kind == QLatin1String("single"))
    kind = QStringLiteral("single113");
  else if (style == 1 && kind == QLatin1String("double"))
    kind = QStringLiteral("double114");
  const DoorKindInfo *info = findDoorKind(kind);
  if (!info)
    return fail(QStringLiteral(
        "kind 는 single, single113, double, double114, biswing, doublebiswing, "
        "revolving, simple, simpledouble, simplebiswing, simpledoublebiswing, "
        "sliding 중 하나입니다."));
  const DoorFamily family = info->family;
  const bool twoLeaf = (family == FamDouble || family == FamDoubleBiSwing);

  const bool hasWidth = args.contains(QStringLiteral("width"));
  const double width = args.value(QStringLiteral("width")).toDouble();
  if (hasWidth && width < 100.0)
    return fail(QStringLiteral("width(문 폭, mm)는 100 이상이어야 합니다."));
  const bool hasW1 = args.contains(QStringLiteral("width1"));
  const bool hasW2 = args.contains(QStringLiteral("width2"));
  const double width1 = args.value(QStringLiteral("width1")).toDouble();
  const double width2 = args.value(QStringLiteral("width2")).toDouble();
  if ((hasW1 || hasW2) && !twoLeaf)
    return fail(QStringLiteral("width1/width2 는 double, double114, doublebiswing "
                               "에서만 쓸 수 있습니다. 나머지는 width 를 쓰세요."));
  if ((hasW1 && width1 < 100.0) || (hasW2 && width2 < 100.0))
    return fail(QStringLiteral("width1/width2(문1·문2 폭, mm)는 100 이상이어야 "
                               "합니다."));
  if (hasWidth && (hasW1 || hasW2))
    return fail(QStringLiteral("width(전체 폭)와 width1/width2 는 함께 쓰지 "
                               "마세요."));
  const bool hasWings = args.contains(QStringLiteral("wings"));
  const int wings = args.value(QStringLiteral("wings")).toInt(4);
  if (hasWings && family != FamRevolving)
    return fail(QStringLiteral("wings(날개 수)는 kind=revolving 에서만 쓸 수 "
                               "있습니다."));
  if (hasWings && wings != 3 && wings != 4)
    return fail(QStringLiteral("wings(날개 수)는 3 또는 4 입니다."));

  // 미서기문 벽 위치: inner(기본, hinge 쪽 벽면에 붙임) / center / outer(반대쪽 벽면)
  const bool hasPosition = args.contains(QStringLiteral("position"));
  const QString position = args.value(QStringLiteral("position")).toString(QStringLiteral("inner"));
  if (hasPosition && family != FamSliding)
    return fail(QStringLiteral("position(벽 위치)은 kind=sliding(미서기문)에서만 쓸 수 있습니다."));
  int slidingPos = 0;
  if (position == QLatin1String("inner"))
    slidingPos = 1;        // WallPositionDialog::Inner
  else if (position == QLatin1String("center"))
    slidingPos = 2;        // WallPositionDialog::Center
  else if (position == QLatin1String("outer"))
    slidingPos = 3;        // WallPositionDialog::Outer
  else
    return fail(QStringLiteral("position 은 inner, center, outer 중 하나입니다."));

  // [3D] 개구부 높이 (생략하면 도면 기본값: 문 0/2100)
  double sillHeight = 0.0, openingHeight = 0.0;
  bool hasSill = false, hasOpenH = false;
  if (!readOpeningHeights(args, hasSill, sillHeight, hasOpenH, openingHeight, err))
    return err;

  const QSet<QGraphicsItem *> before = snapshotItems(scene);
  const QList<QString> symBefore = scene->symbolRegistry()->allSymbols().keys();
  QJsonObject used;
  {
    SnapSuspender guard(m_ctx->snapManager());
    AbstractTool *tool = nullptr;
    DoorSettingsBackup bk;
    bk.family = family;

    switch (family) {
    case FamSingle: {
      tool = new PlanDoorTool(nullptr, info->style);
      m_ctx->startTool(tool); // 이때 도면 기본값이 로드된다
      bk.oldH = PlanDoorTool::globalH();
      bk.oldUse = PlanDoorTool::useWallThickness();
      if (hasWidth)
        PlanDoorTool::setGlobalH(width);
      // 벽두께 모드: P2 로 두께를 정하므로 벽위치 선택창이 뜨지 않는다
      PlanDoorTool::setUseWallThickness(true);
      used.insert(QStringLiteral("width"), PlanDoorTool::globalH());
      break;
    }
    case FamDouble: {
      tool = new PlanDoorDoubleTool(nullptr, info->style);
      m_ctx->startTool(tool);
      bk.oldH1 = PlanDoorDoubleTool::globalH1();
      bk.oldH2 = PlanDoorDoubleTool::globalH2();
      bk.oldUse = PlanDoorDoubleTool::useWallThickness();
      if (hasWidth) {
        PlanDoorDoubleTool::setGlobalH1(width * 0.5);
        PlanDoorDoubleTool::setGlobalH2(width * 0.5);
      }
      if (hasW1)
        PlanDoorDoubleTool::setGlobalH1(width1);
      if (hasW2)
        PlanDoorDoubleTool::setGlobalH2(width2);
      PlanDoorDoubleTool::setUseWallThickness(true);
      used.insert(QStringLiteral("width1"), PlanDoorDoubleTool::globalH1());
      used.insert(QStringLiteral("width2"), PlanDoorDoubleTool::globalH2());
      used.insert(QStringLiteral("width"),
                  PlanDoorDoubleTool::globalH1() + PlanDoorDoubleTool::globalH2());
      break;
    }
    case FamBiSwing: {
      tool = new PlanDoorBiSwingTool(nullptr);
      m_ctx->startTool(tool);
      bk.oldH = PlanDoorBiSwingTool::globalH();
      bk.oldUse = PlanDoorBiSwingTool::useWallThickness();
      if (hasWidth)
        PlanDoorBiSwingTool::setGlobalH(width);
      PlanDoorBiSwingTool::setUseWallThickness(true);
      used.insert(QStringLiteral("width"), PlanDoorBiSwingTool::globalH());
      break;
    }
    case FamDoubleBiSwing: {
      tool = new PlanDoorDoubleBiSwingTool(nullptr);
      m_ctx->startTool(tool);
      bk.oldH1 = PlanDoorDoubleBiSwingTool::globalH1();
      bk.oldH2 = PlanDoorDoubleBiSwingTool::globalH2();
      bk.oldUse = PlanDoorDoubleBiSwingTool::useWallThickness();
      if (hasWidth) {
        PlanDoorDoubleBiSwingTool::setGlobalH1(width * 0.5);
        PlanDoorDoubleBiSwingTool::setGlobalH2(width * 0.5);
      }
      if (hasW1)
        PlanDoorDoubleBiSwingTool::setGlobalH1(width1);
      if (hasW2)
        PlanDoorDoubleBiSwingTool::setGlobalH2(width2);
      PlanDoorDoubleBiSwingTool::setUseWallThickness(true);
      used.insert(QStringLiteral("width1"), PlanDoorDoubleBiSwingTool::globalH1());
      used.insert(QStringLiteral("width2"), PlanDoorDoubleBiSwingTool::globalH2());
      used.insert(QStringLiteral("width"), PlanDoorDoubleBiSwingTool::globalH1() +
                                               PlanDoorDoubleBiSwingTool::globalH2());
      break;
    }
    case FamRevolving: {
      tool = new PlanRevolvingDoorTool(nullptr);
      m_ctx->startTool(tool);
      bk.oldH = PlanRevolvingDoorTool::globalH();
      bk.oldWings = PlanRevolvingDoorTool::wingCount();
      bk.oldUse = PlanRevolvingDoorTool::useWallThickness();
      if (hasWidth)
        PlanRevolvingDoorTool::setGlobalH(width);
      if (hasWings)
        PlanRevolvingDoorTool::setWingCount(wings);
      PlanRevolvingDoorTool::setUseWallThickness(true);
      used.insert(QStringLiteral("width"), PlanRevolvingDoorTool::globalH());
      used.insert(QStringLiteral("wings"), PlanRevolvingDoorTool::wingCount());
      break;
    }
    case FamSimple: {
      tool = new PlanDoorSimpleTool(info->simpleKind, nullptr);
      m_ctx->startTool(tool);
      bk.oldH = PlanDoorSimpleTool::globalH();
      if (hasWidth)
        PlanDoorSimpleTool::setGlobalH(width);
      used.insert(QStringLiteral("width"), PlanDoorSimpleTool::globalH());
      break;
    }
    case FamSliding: {
      // 미서기문: 평면도어 탭 "미서기문"과 같은 도구(창 도구의 variant 5)
      tool = new PlanWindowTool(nullptr, PlanWindowTool::kVariantSlidingDoor, 2);
      m_ctx->startTool(tool); // 이때 도면 기본값(DoorW 등)과 도어 레이어가 로드된다
      bk.oldH = PlanWindowTool::globalWDoor();
      bk.oldUse = PlanWindowTool::useWallThickness();
      bk.oldPreset = PlanWindowTool::presetWallPosition();
      if (hasWidth)
        PlanWindowTool::setGlobalWDoor(width);
      // 입력값 모드 + 벽 위치 미리 지정: 문틀(Win5)이 벽보다 얇으므로
      // 선택창 없이 position 위치에 놓고, 벽선이 문틀보다 나온 쪽 끝을 마감선으로 막는다.
      PlanWindowTool::setUseWallThickness(false);
      PlanWindowTool::setPresetWallPosition(slidingPos);
      used.insert(QStringLiteral("width"), PlanWindowTool::globalWDoor());
      used.insert(QStringLiteral("position"), position);
      break;
    }
    }

    OpeningHeights::setOverride(hasSill, sillHeight, hasOpenH, openingHeight);
    tool->mousePress(p1, Qt::LeftButton);
    tool->mousePress(p2, Qt::LeftButton);
    tool->mousePress(p3, Qt::LeftButton);
    OpeningHeights::clearOverride();

    // 이번 호출에서 바꾼 도구 설정을 원래대로 되돌린다
    switch (bk.family) {
    case FamSingle:
      PlanDoorTool::setGlobalH(bk.oldH);
      PlanDoorTool::setUseWallThickness(bk.oldUse);
      break;
    case FamDouble:
      PlanDoorDoubleTool::setGlobalH1(bk.oldH1);
      PlanDoorDoubleTool::setGlobalH2(bk.oldH2);
      PlanDoorDoubleTool::setUseWallThickness(bk.oldUse);
      break;
    case FamBiSwing:
      PlanDoorBiSwingTool::setGlobalH(bk.oldH);
      PlanDoorBiSwingTool::setUseWallThickness(bk.oldUse);
      break;
    case FamDoubleBiSwing:
      PlanDoorDoubleBiSwingTool::setGlobalH1(bk.oldH1);
      PlanDoorDoubleBiSwingTool::setGlobalH2(bk.oldH2);
      PlanDoorDoubleBiSwingTool::setUseWallThickness(bk.oldUse);
      break;
    case FamRevolving:
      PlanRevolvingDoorTool::setGlobalH(bk.oldH);
      PlanRevolvingDoorTool::setWingCount(bk.oldWings);
      PlanRevolvingDoorTool::setUseWallThickness(bk.oldUse);
      break;
    case FamSimple:
      PlanDoorSimpleTool::setGlobalH(bk.oldH);
      break;
    case FamSliding:
      PlanWindowTool::setGlobalWDoor(bk.oldH);
      PlanWindowTool::setUseWallThickness(bk.oldUse);
      PlanWindowTool::setPresetWallPosition(bk.oldPreset);
      break;
    }
    m_ctx->finishCurrentTool(); // 도구는 연속 배치 상태로 남으므로 종료
  }

  QJsonObject result = newItemsResult(
      scene, before,
      QStringLiteral("문이 만들어지지 않았습니다. hinge/toward/wallThickness 를 "
                     "확인하세요."));
  if (!result.value(QStringLiteral("ok")).toBool())
    return result;
  used.insert(QStringLiteral("kind"), kind);
  used.insert(QStringLiteral("wallThickness"), thickness);
  used.insert(QStringLiteral("side"), side);
  used.insert(QStringLiteral("style"), info->style);
  insertOpeningHeightsUsed(scene, symBefore, used);
  result.insert(QStringLiteral("paramsUsed"), used);
  return result;
}

// 평면 창문(평면 창문 탭의 7종). 문과 같은 입력.
//   kind="sliding"(기본) 2/3/4미서기 — sashes 로 짝 수, double 로 단창/이중창
//   kind="top"          2/3/4상미서기(상단부만) — sashes 로 짝 수
//   kind="front"        전면창(4짝 상단부 옆 연결형) — 2짝 기준 고정
QJsonObject AiBridgeServer::toolCreateWindow(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;

  QPointF p1;
  QPointF p2;
  QPointF p3;
  double thickness = 0.0;
  QString side;
  if (!readWallOpening(args, p1, p2, p3, thickness, side, err))
    return err;

  const int sashes = args.value(QStringLiteral("sashes")).toInt(2);
  if (sashes < 2 || sashes > 4)
    return fail(QStringLiteral("sashes(창짝 수)는 2, 3, 4 중 하나입니다."));
  const QString kind = args.value(QStringLiteral("kind")).toString(QStringLiteral("sliding"));
  int variant = 1; // 1 = 미서기(단창/이중창은 double 설정이 정한다)
  if (kind == QLatin1String("top"))
    variant = 3;
  else if (kind == QLatin1String("front"))
    variant = 4;
  else if (kind != QLatin1String("sliding"))
    return fail(QStringLiteral("kind 는 sliding(미서기), top(상미서기), front(전면창) 중 "
                               "하나입니다."));
  if (variant == 4 && args.contains(QStringLiteral("sashes")) && sashes != 2)
    return fail(QStringLiteral("kind=front(전면창)는 sashes 를 지정하지 않습니다(2짝 기준)."));
  if (variant != 1 && args.contains(QStringLiteral("double")))
    return fail(QStringLiteral("double(단창/이중창)은 kind=sliding 에서만 쓸 수 있습니다."));
  const bool hasWidth = args.contains(QStringLiteral("width"));
  const double width = args.value(QStringLiteral("width")).toDouble();
  if (hasWidth && width < 100.0)
    return fail(QStringLiteral("width(창 폭, mm)는 100 이상이어야 합니다."));
  const bool hasDouble = args.contains(QStringLiteral("double"));

  // 창 위치: 화면에서 그릴 때와 같은 입력값 모드로 그린다.
  //   창이 벽보다 두꺼우면 도구가 알아서 내벽 기준(Win1 만큼 실내로 돌출),
  //   얇으면(상미서기 등) position 으로 벽 안 위치를 고르고 남는 쪽 벽 끝은 마감선으로 막는다.
  const QString position = args.value(QStringLiteral("position")).toString(QStringLiteral("inner"));
  int presetPos = 0;
  if (position == QLatin1String("inner"))
    presetPos = 1;        // WallPositionDialog::Inner (안쪽 벽면 = hinge 쪽)
  else if (position == QLatin1String("center"))
    presetPos = 2;        // WallPositionDialog::Center
  else if (position == QLatin1String("outer"))
    presetPos = 3;        // WallPositionDialog::Outer
  else
    return fail(QStringLiteral("position 은 inner, center, outer 중 하나입니다."));

  // [3D] 개구부 높이 (생략하면 도면 기본값: 창 900/1200)
  double sillHeight = 0.0, openingHeight = 0.0;
  bool hasSill = false, hasOpenH = false;
  if (!readOpeningHeights(args, hasSill, sillHeight, hasOpenH, openingHeight, err))
    return err;

  const QSet<QGraphicsItem *> before = snapshotItems(scene);
  const QList<QString> symBefore = scene->symbolRegistry()->allSymbols().keys();
  double usedWidth = 0.0;
  bool usedDouble = false;
  {
    SnapSuspender guard(m_ctx->snapManager());
    PlanWindowTool *tool = new PlanWindowTool(nullptr, variant, sashes);
    m_ctx->startTool(tool); // 이때 도면 기본값이 로드된다

    const bool oldUse = PlanWindowTool::useWallThickness();
    const bool oldDouble = PlanWindowTool::sashDouble();
    const int oldPreset = PlanWindowTool::presetWallPosition();
    const double oldW = sashes == 4   ? PlanWindowTool::globalW4()
                        : sashes == 3 ? PlanWindowTool::globalW3()
                                      : PlanWindowTool::globalW();
    if (hasWidth) {
      if (sashes == 4)
        PlanWindowTool::setGlobalW4(width);
      else if (sashes == 3)
        PlanWindowTool::setGlobalW3(width);
      else
        PlanWindowTool::setGlobalW(width);
    }
    if (hasDouble)
      PlanWindowTool::setSashDouble(args.value(QStringLiteral("double")).toBool());
    // 입력값 모드 + 벽 위치 미리 지정 (선택창 없이 사람이 그린 것과 같은 결과)
    PlanWindowTool::setUseWallThickness(false);
    PlanWindowTool::setPresetWallPosition(presetPos);
    tool->refreshVariant();
    usedWidth = hasWidth ? width : oldW;
    usedDouble = PlanWindowTool::sashDouble();

    OpeningHeights::setOverride(hasSill, sillHeight, hasOpenH, openingHeight);
    tool->mousePress(p1, Qt::LeftButton);
    tool->mousePress(p2, Qt::LeftButton);
    tool->mousePress(p3, Qt::LeftButton);
    OpeningHeights::clearOverride();

    PlanWindowTool::setUseWallThickness(oldUse);
    PlanWindowTool::setPresetWallPosition(oldPreset);
    PlanWindowTool::setSashDouble(oldDouble);
    if (hasWidth) {
      if (sashes == 4)
        PlanWindowTool::setGlobalW4(oldW);
      else if (sashes == 3)
        PlanWindowTool::setGlobalW3(oldW);
      else
        PlanWindowTool::setGlobalW(oldW);
    }
    m_ctx->finishCurrentTool();
  }

  QJsonObject result = newItemsResult(
      scene, before,
      QStringLiteral("창문이 만들어지지 않았습니다. hinge/toward/wallThickness 를 "
                     "확인하세요."));
  if (!result.value(QStringLiteral("ok")).toBool())
    return result;
  QJsonObject used;
  used.insert(QStringLiteral("width"), usedWidth);
  used.insert(QStringLiteral("kind"), kind);
  used.insert(QStringLiteral("sashes"), sashes);
  used.insert(QStringLiteral("position"), position);
  if (variant == 1)
    used.insert(QStringLiteral("double"), usedDouble);
  used.insert(QStringLiteral("wallThickness"), thickness);
  used.insert(QStringLiteral("side"), side);
  insertOpeningHeightsUsed(scene, symBefore, used);
  result.insert(QStringLiteral("paramsUsed"), used);
  return result;
}

// [3D] 이번 호출로 새로 등록된 문·창 심볼의 실제 개구부 높이를 paramsUsed 에 넣는다
void AiBridgeServer::insertOpeningHeightsUsed(MyGraphicsScene *scene,
                                              const QList<QString> &symBefore,
                                              QJsonObject &used) {
  const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
  for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
    if (symBefore.contains(it.key()) || !OpeningHeights::isOpeningType(it.value().type))
      continue;
    used.insert(QStringLiteral("sillHeight"),
                OpeningHeights::sillOf(it.value(), m_ctx->layerManager()));
    used.insert(QStringLiteral("openingHeight"),
                OpeningHeights::heightOf(it.value(), m_ctx->layerManager()));
    used.insert(QStringLiteral("heightLayer"),
                it.value().props.value(QStringLiteral("FrameLayer")).toString());
    return;
  }
}

// [3D] 문·창 공용: sillHeight(하단높이, >= 0) / openingHeight(개구부 높이, > 0) 인자 읽기
bool AiBridgeServer::readOpeningHeights(const QJsonObject &args, bool &hasSill, double &sill,
                                        bool &hasHeight, double &height, QJsonObject &err) {
  hasSill = args.contains(QStringLiteral("sillHeight"));
  hasHeight = args.contains(QStringLiteral("openingHeight"));
  sill = args.value(QStringLiteral("sillHeight")).toDouble(0.0);
  height = args.value(QStringLiteral("openingHeight")).toDouble(0.0);
  if (hasSill && sill < 0.0) {
    err = fail(QStringLiteral("sillHeight(개구부 하단높이, mm)는 0 이상이어야 합니다."));
    return false;
  }
  if (hasHeight && height <= 0.0) {
    err = fail(QStringLiteral("openingHeight(개구부 높이, mm)는 0보다 커야 합니다."));
    return false;
  }
  return true;
}

// ─────────────────────────────────────────────────────────────────────────────
// 화면 확인용: 도면(또는 영역)을 PNG 로 저장하고 경로를 돌려준다. Y 위쪽이 +.
// ─────────────────────────────────────────────────────────────────────────────
QJsonObject AiBridgeServer::toolScreenshot(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;

  QRectF source;
  if (args.contains(QStringLiteral("region"))) {
    const QJsonArray r = args.value(QStringLiteral("region")).toArray();
    if (r.size() != 4)
      return fail(QStringLiteral("region 은 [x, y, 폭, 높이] 숫자 4개입니다."));
    source = QRectF(r.at(0).toDouble(), r.at(1).toDouble(), r.at(2).toDouble(),
                    r.at(3).toDouble());
  } else {
    // 내용이 있는 객체만 모아 범위를 계산 (레이어 루트 같은 빈 항목 제외)
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
      if (!dynamic_cast<CadItem *>(items.at(i)))
        continue;
      source = source.isNull() ? items.at(i)->sceneBoundingRect()
                               : source.united(items.at(i)->sceneBoundingRect());
    }
    if (source.isNull())
      return fail(QStringLiteral("도면에 객체가 없습니다."));
    const double pad = qMax(source.width(), source.height()) * 0.05 + 50.0;
    source.adjust(-pad, -pad, pad, pad);
  }
  if (source.width() < 1.0 || source.height() < 1.0)
    return fail(QStringLiteral("region 의 폭과 높이는 0 보다 커야 합니다."));

  int widthPx = args.value(QStringLiteral("widthPx")).toInt(1400);
  widthPx = qBound(200, widthPx, 3000);
  int heightPx = qRound(widthPx * source.height() / source.width());
  heightPx = qBound(100, heightPx, 3000);

  scene->clearOverlay(); // 스냅 마커·고스트 선 등 임시 표시는 제외
  QImage image(widthPx, heightPx, QImage::Format_ARGB32);
  image.fill(QColor(30, 30, 30));
  {
    ScreenCaptureGuard screenColors;
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.translate(0, heightPx);
    painter.scale(1.0, -1.0); // CAD 는 Y 위쪽이 +
    scene->render(&painter, QRectF(0, 0, widthPx, heightPx), source,
                  Qt::IgnoreAspectRatio);
  }

  // 영상·설명용 자막: caption 을 주면 아래(기본) 또는 위쪽에 반투명 띠와 함께 그린다
  const QString caption = args.value(QStringLiteral("caption")).toString();
  if (!caption.isEmpty()) {
    QPainter cp(&image);
    cp.setRenderHint(QPainter::Antialiasing, true);
    QFont font = cp.font();
    font.setPixelSize(qMax(14, widthPx / 38));
    font.setBold(true);
    cp.setFont(font);
    const int barH = qRound(font.pixelSize() * 2.1);
    const bool top = args.value(QStringLiteral("captionPos")).toString() == QLatin1String("top");
    const QRect bar(0, top ? 0 : heightPx - barH, widthPx, barH);
    cp.fillRect(bar, QColor(0, 0, 0, 170));
    cp.setPen(QColor(255, 230, 120));
    cp.drawText(bar.adjusted(font.pixelSize(), 0, -font.pixelSize(), 0),
                Qt::AlignVCenter | Qt::AlignLeft, caption);
  }

  const QString path = QDir::temp().filePath(
      QStringLiteral("autodraft_shot_%1.png").arg(++m_shotCounter));
  if (!image.save(path))
    return fail(QStringLiteral("이미지를 저장하지 못했습니다: %1").arg(path));

  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("path"), path);
  QJsonArray reg;
  reg.append(source.left());
  reg.append(source.top());
  reg.append(source.width());
  reg.append(source.height());
  result.insert(QStringLiteral("region"), reg);
  result.insert(QStringLiteral("sizePx"),
                QStringLiteral("%1x%2").arg(widthPx).arg(heightPx));
  return result;
}

// 지정 위치에 가운데 정렬 문자를 만든다 (문자 레이어, 없으면 현재 레이어)
bool AiBridgeServer::placeText(MyGraphicsScene *scene, const QString &text,
                               const QPointF &center, double height) {
  if (!m_ctx->layerManager() || !m_ctx->entityFactory() || text.isEmpty())
    return false;
  LayerManager *lm = m_ctx->layerManager();
  Layer *layer = lm->getLayer(m_ctx->textLayerName());
  if (!layer || layer->isLayerLock())
    layer = lm->getCurrentLayer();
  if (!layer)
    return false;

  QFont font;
  font.setFamily(m_ctx->currentFontFamily());
  font.setPointSizeF(height);
  const QPen pen = penForLayer(layer);
  QGraphicsItem *item = m_ctx->entityFactory()->createText(
      text, QPointF(center.x(), center.y() - height * 0.36), font, pen.color(),
      0.0, 1);
  return item && placeItem(scene, item, layer).value(QStringLiteral("ok")).toBool();
}

// 점 목록을 다중선(2-Line) 한 묶음으로 그린다. closed 면 마지막에서 처음으로 닫는다.
//   extFirst/extLast: 열린 끝이 이웃 벽의 면에서 멈추도록 벽선을 물렸을 때, 그 끝의 "중심선"만
//   이웃 벽의 중심선(교차점)까지 늘린다 — 중심선 격자가 교차점까지 이어지게 한다.
//   thickness: 벽 두께(두 벽선 사이 간격). 이번 벽에만 쓰고 도면의 다중선 설정은 바꾸지 않는다.
void AiBridgeServer::drawWallChain(const QList<QPointF> &points, bool closed, double thickness,
                                   const QPointF *extFirst, const QPointF *extLast) {
  if (points.size() < 2)
    return;
  MyGraphicsScene *scene = m_ctx->activeScene();
  QSet<QGraphicsItem *> before;
  const bool extend = scene && (extFirst || extLast);
  if (extend)
    before = snapshotItems(scene);

  {
    SnapSuspender guard(m_ctx->snapManager());
    TwoLineTool *tool = new TwoLineTool(false, false, false);
    m_ctx->startTool(tool);
    // startTool 이 도면의 간격을 다시 읽으므로 두께는 그 뒤에 정하고, 그린 다음 되돌린다
    const double docSpacing = TwoLineTool::globalSpacing();
    TwoLineTool::setGlobalSpacing(thickness);
    for (int i = 0; i < points.size(); ++i)
      tool->mousePress(points.at(i), Qt::LeftButton);
    if (closed)
      tool->processCommand(QStringLiteral("c"));
    else
      tool->mousePress(points.last(), Qt::RightButton);
    TwoLineTool::setGlobalSpacing(docSpacing);
  }

  if (!extend)
    return;
  const QList<QGraphicsItem *> after = scene->items();
  for (int i = 0; i < after.size(); ++i) {
    LineItem *li = dynamic_cast<LineItem *>(after.at(i));
    if (!li || before.contains(li) ||
        li->data(ML_DATA_ROLE).toString() != QLatin1String("center"))
      continue;
    const MyLine ln = li->getLine();
    QPointF s(ln.start.x, ln.start.y);
    QPointF e(ln.end.x, ln.end.y);
    bool changed = false;
    if (extFirst && QLineF(s, points.first()).length() < 0.5) { s = *extFirst; changed = true; }
    else if (extFirst && QLineF(e, points.first()).length() < 0.5) { e = *extFirst; changed = true; }
    if (extLast && QLineF(e, points.last()).length() < 0.5) { e = *extLast; changed = true; }
    else if (extLast && QLineF(s, points.last()).length() < 0.5) { s = *extLast; changed = true; }
    if (changed)
      li->setLine(MyLine(MyVector(s), MyVector(e)));
  }
}

// 방(사각형). 벽(다중선) → 문·창(개구부 트림) → 실명 순서로 만들고 전체를 undo 1단계로 묶는다.
//   기준: dimensions "centerline"(벽 중심선 사각형, 기본) | "interior"(내부 유효 치수)
//   walls: 이 방이 직접 그릴 변(S,E,N,W). 이웃 방과 공유하는 벽은 한쪽만 그리도록 뺀다.
//   offset: 변의 서쪽/남쪽 끝(중심선 모서리)에서 개구부 시작점까지의 거리
QJsonObject AiBridgeServer::toolCreateRoom(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;

  QPointF origin;
  if (!readPoint(args.value(QStringLiteral("origin")), origin))
    return fail(QStringLiteral("origin 은 [x, y] (사각형의 남서쪽 모서리) 입니다. 예: "
                               "{\"origin\":[0,0],\"width\":3600,\"depth\":3000}"));
  const double width = args.value(QStringLiteral("width")).toDouble(0.0);
  const double depth = args.value(QStringLiteral("depth")).toDouble(0.0);
  if (width < 500.0 || depth < 500.0)
    return fail(QStringLiteral("width(동서 방향)와 depth(남북 방향)는 500mm 이상이어야 "
                               "합니다."));
  const double t = args.contains(QStringLiteral("wallThickness"))
                       ? args.value(QStringLiteral("wallThickness")).toDouble()
                       : docWallSpacing(m_ctx->activeScene());
  if (t < 10.0)
    return fail(QStringLiteral("wallThickness(벽 두께, mm)는 10 이상이어야 합니다."));
  const QString dimMode =
      args.value(QStringLiteral("dimensions")).toString(QStringLiteral("centerline"));
  if (dimMode != QLatin1String("centerline") && dimMode != QLatin1String("interior"))
    return fail(QStringLiteral("dimensions 는 \"centerline\" 또는 \"interior\" 입니다."));

  // 벽 중심선 사각형
  const double grow = (dimMode == QLatin1String("interior")) ? t * 0.5 : 0.0;
  const double x0 = origin.x() - grow;
  const double y0 = origin.y() - grow;
  const double x1 = origin.x() + width + grow;
  const double y1 = origin.y() + depth + grow;

  // 직접 그릴 변 (S, E, N, W)
  bool drawSide[4] = {true, true, true, true};
  if (args.contains(QStringLiteral("walls"))) {
    const QJsonArray w = args.value(QStringLiteral("walls")).toArray();
    for (int i = 0; i < 4; ++i)
      drawSide[i] = false;
    for (int i = 0; i < w.size(); ++i) {
      const QString s = w.at(i).toString().toUpper();
      if (s == QLatin1String("S"))
        drawSide[0] = true;
      else if (s == QLatin1String("E"))
        drawSide[1] = true;
      else if (s == QLatin1String("N"))
        drawSide[2] = true;
      else if (s == QLatin1String("W"))
        drawSide[3] = true;
      else
        return fail(QStringLiteral("walls 의 값은 \"S\",\"E\",\"N\",\"W\" 중에서 "
                                   "고릅니다(남,동,북,서)."));
    }
  }

  const QSet<QGraphicsItem *> before = snapshotItems(scene);
  QJsonArray warnings;
  int wallChains = 0;
  int doorsMade = 0;
  int windowsMade = 0;

  if (m_ctx->undoStack())
    m_ctx->undoStack()->beginMacro(QStringLiteral("AI: create_room"));

  // ── 1) 벽: 이어지는 변끼리 한 묶음으로 그려야 모서리가 맞는다 ──
  const QPointF corner[4] = {QPointF(x0, y0), QPointF(x1, y0), QPointF(x1, y1),
                             QPointF(x0, y1)};
  bool all = drawSide[0] && drawSide[1] && drawSide[2] && drawSide[3];
  if (all) {
    QList<QPointF> pts;
    for (int i = 0; i < 4; ++i)
      pts.append(corner[i]);
    drawWallChain(pts, true, t);
    wallChains = 1;
  } else {
    for (int i = 0; i < 4; ++i) {
      // 변 i 는 corner[i] → corner[(i+1)%4]. 앞 변이 없을 때만 묶음의 시작점
      if (!drawSide[i] || drawSide[(i + 3) % 4])
        continue;
      QList<QPointF> pts;
      pts.append(corner[i]);
      int k = i;
      while (drawSide[k]) {
        pts.append(corner[(k + 1) % 4]);
        k = (k + 1) % 4;
        if (k == i)
          break;
      }
      // 이웃 벽(중심선이 같은 위치)의 면에서 멈춰 벽 두께 안에 선이 남지 않게 한다
      const QPointF origFirst = pts.first();
      const QPointF origLast = pts.last();
      bool pulled = false;
      if (pts.size() >= 2) {
        const QLineF first(pts.at(0), pts.at(1));
        const QLineF last(pts.at(pts.size() - 1), pts.at(pts.size() - 2));
        if (first.length() > t && last.length() > t) {
          pts[0] = first.pointAt(t * 0.5 / first.length());
          pts[pts.size() - 1] = last.pointAt(t * 0.5 / last.length());
          pulled = true;
        }
      }
      // 중심선은 이웃 벽 중심선(원래 모서리)까지 이어 둔다
      drawWallChain(pts, false, t, pulled ? &origFirst : nullptr, pulled ? &origLast : nullptr);
      ++wallChains;
    }
  }

  // ── 2) 개구부 (문/창): 변마다 벽 중심선 좌표 → 벽면 위 점으로 변환 ──
  struct SideGeo {
    const char *name;
    QPointF start;  // 서/남쪽 끝 중심선 점
    QPointF u;      // 변을 따라 증가하는 방향
    QPointF inward; // 방 안쪽 법선
    double length;
  };
  const SideGeo sides[4] = {
      {"S", QPointF(x0, y0), QPointF(1, 0), QPointF(0, 1), x1 - x0},
      {"E", QPointF(x1, y0), QPointF(0, 1), QPointF(-1, 0), y1 - y0},
      {"N", QPointF(x0, y1), QPointF(1, 0), QPointF(0, -1), x1 - x0},
      {"W", QPointF(x0, y0), QPointF(0, 1), QPointF(1, 0), y1 - y0}};

  // 문·창 항목에서 쓰는 키 (그 밖의 키는 무시되므로 warnings 로 알린다)
  static const char *const kDoorKeys[] = {"side", "offset", "width", "width1", "width2", "swing",
                                          "hingeAt", "style", "kind", "wings", "position"};
  static const char *const kWindowKeys[] = {"side", "offset", "width", "sashes", "double",
                                            "kind", "position"};
  QJsonArray openingsMade;   // 실제로 만들어진 문·창 (이름·종류·벽 위치) — 결과 확인용

  for (int pass = 0; pass < 2; ++pass) {
    const QString key = pass == 0 ? QStringLiteral("doors") : QStringLiteral("windows");
    const QJsonArray list = args.value(key).toArray();
    for (int i = 0; i < list.size(); ++i) {
      const QJsonObject o = list.at(i).toObject();
      const QString label = QStringLiteral("%1[%2]").arg(key).arg(i);
      // 모르는 키 경고 (예: 지원하지 않는 값을 넣고 적용된 줄 아는 일을 막는다)
      {
        const QStringList keys = o.keys();
        for (int k = 0; k < keys.size(); ++k) {
          bool known = false;
          const int n = pass == 0 ? int(sizeof(kDoorKeys) / sizeof(kDoorKeys[0]))
                                  : int(sizeof(kWindowKeys) / sizeof(kWindowKeys[0]));
          for (int j = 0; j < n && !known; ++j)
            known = keys.at(k) == QLatin1String(pass == 0 ? kDoorKeys[j] : kWindowKeys[j]);
          if (!known)
            warnings.append(QStringLiteral("%1: '%2' 는 쓰이지 않는 키입니다(무시됨).")
                                .arg(label, keys.at(k)));
        }
      }
      const QString sideName = o.value(QStringLiteral("side")).toString().toUpper();
      int si = -1;
      for (int k = 0; k < 4; ++k)
        if (sideName == QLatin1String(sides[k].name))
          si = k;
      if (si < 0) {
        warnings.append(QStringLiteral("%1: side 는 S,E,N,W 중 하나여야 합니다.").arg(label));
        continue;
      }
      const SideGeo &sg = sides[si];
      const QString doorKind =
          (pass == 0) ? o.value(QStringLiteral("kind")).toString() : QString();
      const bool kindRevolving = (doorKind == QLatin1String("revolving"));
      const bool kindSliding = (doorKind == QLatin1String("sliding"));   // 미서기문 기본 폭 1800
      const bool hasSplit = (pass == 0) && (o.contains(QStringLiteral("width1")) ||
                                            o.contains(QStringLiteral("width2")));
      double w = o.value(QStringLiteral("width")).toDouble(
          pass == 0 ? (kindRevolving ? 2400.0 : kindSliding ? 1800.0 : 900.0) : 1200.0);
      if (hasSplit && !o.contains(QStringLiteral("width")) &&
          o.contains(QStringLiteral("width1")) && o.contains(QStringLiteral("width2")))
        w = o.value(QStringLiteral("width1")).toDouble() +
            o.value(QStringLiteral("width2")).toDouble();
      const double offset = o.value(QStringLiteral("offset")).toDouble(-1.0);
      if (offset < 0.0 || w < 100.0 || offset + w > sg.length + 0.001) {
        warnings.append(
            QStringLiteral("%1: offset(%2)+width(%3)이 %4 변 길이(%5) 안에 있어야 합니다.")
                .arg(label).arg(offset).arg(w).arg(sideName).arg(sg.length));
        continue;
      }
      const bool swingOut = o.value(QStringLiteral("swing")).toString() == QLatin1String("out");
      const bool hingeEnd = o.value(QStringLiteral("hingeAt")).toString() == QLatin1String("end");

      // 진행 방향과 시작점(벽 중심선 위)
      const double dirSign = (pass == 0 && hingeEnd) ? -1.0 : 1.0;
      const double a = (dirSign > 0) ? offset : offset + w;
      const QPointF centerPt(sg.start.x() + sg.u.x() * a, sg.start.y() + sg.u.y() * a);
      const QPointF run(sg.u.x() * dirSign, sg.u.y() * dirSign);
      // P2 쪽: 문은 열리는 쪽(swing in = 방 안쪽, out = 바깥쪽).
      // 창은 창 도구 규칙(P1 = 안쪽 벽면, P2 = 외벽 두께측정 점)에 맞춰 바깥쪽.
      double inSign = 1.0;
      if (pass == 0 && !kindSliding)
        inSign = swingOut ? -1.0 : 1.0;
      else
        inSign = -1.0;   // 창·미서기문: P2 를 방 바깥 벽면으로 → P1 은 방 안쪽 벽면
                         //   (position inner = 이 방 쪽 벽면, outer = 반대쪽 벽면, center = 벽 두께 가운데)
      const QPointF dir(sg.inward.x() * inSign, sg.inward.y() * inSign);
      // P1 은 P2 의 반대쪽 벽면 위
      const QPointF p1(centerPt.x() - dir.x() * t * 0.5, centerPt.y() - dir.y() * t * 0.5);
      const QPointF left(-run.y(), run.x());
      const bool dirIsLeft = (dir.x() * left.x() + dir.y() * left.y()) > 0.0;

      QJsonObject a2;
      QJsonArray h;
      h.append(p1.x());
      h.append(p1.y());
      QJsonArray tw;
      tw.append(p1.x() + run.x() * 1000.0);
      tw.append(p1.y() + run.y() * 1000.0);
      a2.insert(QStringLiteral("hinge"), h);
      a2.insert(QStringLiteral("toward"), tw);
      a2.insert(QStringLiteral("side"), dirIsLeft ? QStringLiteral("left") : QStringLiteral("right"));
      a2.insert(QStringLiteral("wallThickness"), t);
      // width1/width2 로 문1·문2 폭을 따로 준 경우, 회전문 기본 폭인 경우는 전체 폭을 넘기지 않는다
      if (!hasSplit && !(kindRevolving && !o.contains(QStringLiteral("width"))))
        a2.insert(QStringLiteral("width"), w);
      if (pass == 0) {
        if (o.contains(QStringLiteral("style")))
          a2.insert(QStringLiteral("style"), o.value(QStringLiteral("style")));
        if (o.contains(QStringLiteral("kind")))
          a2.insert(QStringLiteral("kind"), o.value(QStringLiteral("kind")));
        if (o.contains(QStringLiteral("width1")))
          a2.insert(QStringLiteral("width1"), o.value(QStringLiteral("width1")));
        if (o.contains(QStringLiteral("width2")))
          a2.insert(QStringLiteral("width2"), o.value(QStringLiteral("width2")));
        if (o.contains(QStringLiteral("wings")))
          a2.insert(QStringLiteral("wings"), o.value(QStringLiteral("wings")));
        // 벽 두께 안 위치 (미서기문만 지원 — 다른 문이면 create_door 가 오류로 알려 준다)
        if (o.contains(QStringLiteral("position")))
          a2.insert(QStringLiteral("position"), o.value(QStringLiteral("position")));
      } else {
        if (o.contains(QStringLiteral("sashes")))
          a2.insert(QStringLiteral("sashes"), o.value(QStringLiteral("sashes")));
        if (o.contains(QStringLiteral("double")))
          a2.insert(QStringLiteral("double"), o.value(QStringLiteral("double")));
        if (o.contains(QStringLiteral("kind")))
          a2.insert(QStringLiteral("kind"), o.value(QStringLiteral("kind")));
        if (o.contains(QStringLiteral("position")))
          a2.insert(QStringLiteral("position"), o.value(QStringLiteral("position")));
      }
      const QList<QString> symBeforeOpening = scene->symbolRegistry()->allSymbols().keys();
      const QJsonObject r = pass == 0 ? toolCreateDoor(a2) : toolCreateWindow(a2);
      if (r.value(QStringLiteral("ok")).toBool()) {
        if (pass == 0)
          ++doorsMade;
        else
          ++windowsMade;
        // 새로 등록된 심볼의 이름·벽 위치를 결과에 남긴다 (WallPosMode 1=안쪽 2=중앙 3=바깥)
        const QMap<QString, SymbolInfo> &syms = scene->symbolRegistry()->allSymbols();
        for (QMap<QString, SymbolInfo>::const_iterator it = syms.constBegin(); it != syms.constEnd(); ++it) {
          if (symBeforeOpening.contains(it.key()))
            continue;
          QJsonObject op;
          op.insert(QStringLiteral("item"), label);
          op.insert(QStringLiteral("name"), it.value().name);
          op.insert(QStringLiteral("kind"), r.value(QStringLiteral("paramsUsed")).toObject()
                                                .value(QStringLiteral("kind")).toString(
                                                    o.value(QStringLiteral("kind")).toString()));
          const QJsonValue pos = r.value(QStringLiteral("paramsUsed")).toObject()
                                     .value(QStringLiteral("position"));
          if (!pos.isUndefined())
            op.insert(QStringLiteral("position"), pos);
          if (it.value().props.contains(QStringLiteral("WallPosMode")))
            op.insert(QStringLiteral("wallPosMode"),
                      it.value().props.value(QStringLiteral("WallPosMode")).toInt());
          openingsMade.append(op);
        }
      } else {
        warnings.append(label + QStringLiteral(": ") + r.value(QStringLiteral("error")).toString());
      }
    }
  }

  // ── 3) 실명 ──
  const QString name = args.value(QStringLiteral("name")).toString();
  bool labelMade = false;
  if (!name.isEmpty()) {
    const double th = args.value(QStringLiteral("textHeight")).toDouble(200.0);
    QPointF labelPos((x0 + x1) * 0.5, (y0 + y1) * 0.5);
    readPoint(args.value(QStringLiteral("nameAt")), labelPos); // 없으면 방 중앙
    labelMade = placeText(scene, name, labelPos, th);
    if (!labelMade)
      warnings.append(QStringLiteral("실명 문자를 만들지 못했습니다."));
  }

  if (m_ctx->undoStack())
    m_ctx->undoStack()->endMacro();

  QJsonObject result = newItemsResult(scene, before,
                                      QStringLiteral("방이 만들어지지 않았습니다."));
  if (!result.value(QStringLiteral("ok")).toBool())
    return result;
  result.remove(QStringLiteral("entities")); // 개별 객체는 get_entities 로 조회
  QJsonObject room;
  QJsonArray cl;
  cl.append(x0);
  cl.append(y0);
  cl.append(x1 - x0);
  cl.append(y1 - y0);
  room.insert(QStringLiteral("centerlineRect"), cl);
  QJsonArray in;
  in.append(x0 + t * 0.5);
  in.append(y0 + t * 0.5);
  in.append(x1 - x0 - t);
  in.append(y1 - y0 - t);
  room.insert(QStringLiteral("interiorRect"), in);
  room.insert(QStringLiteral("wallThickness"), t);
  room.insert(QStringLiteral("wallChains"), wallChains);
  room.insert(QStringLiteral("doors"), doorsMade);
  room.insert(QStringLiteral("windows"), windowsMade);
  room.insert(QStringLiteral("openings"), openingsMade);
  room.insert(QStringLiteral("label"), labelMade);
  result.insert(QStringLiteral("room"), room);
  if (!warnings.isEmpty())
    result.insert(QStringLiteral("warnings"), warnings);
  return result;
}

// 인승(persons) → 카 치수·균형추 설정. persons 가 없으면 아무것도 하지 않고 true.
bool AiBridgeServer::applyElevatorSpec(const QJsonObject &args,
                                       ElevatorParams &params,
                                       ElevatorSpec *specOut,
                                       QJsonObject &errorOut) const {
  if (!args.contains(QStringLiteral("persons")))
    return true;
  const int persons = args.value(QStringLiteral("persons")).toInt();
  const QVector<ElevatorMaker> makers = ElevatorTool::loadMakers();
  if (makers.isEmpty()) {
    errorOut = fail(QStringLiteral(
        "엘리베이터 규격 데이터(Data/elevator/elevator_specs.json)를 찾을 수 없습니다. "
        "persons 대신 carWidth, carDepth, doorSize 를 직접 지정하세요."));
    return false;
  }

  const QString wantMaker = args.value(QStringLiteral("maker")).toString();
  int makerIndex = -1;
  QStringList makerNames;
  for (int i = 0; i < makers.size(); ++i) {
    makerNames.append(makers.at(i).name);
    if (makerIndex < 0 && !wantMaker.isEmpty() &&
        makers.at(i).name.contains(wantMaker, Qt::CaseInsensitive))
      makerIndex = i;
  }
  if (makerIndex < 0 && wantMaker.isEmpty()) {
    for (int i = 0; i < makers.size(); ++i)
      if (makers.at(i).name == params.maker)
        makerIndex = i;
    if (makerIndex < 0)
      makerIndex = 0;
  }
  if (makerIndex < 0) {
    errorOut = fail(QStringLiteral("maker '%1' 를 찾을 수 없습니다. 사용 가능: %2")
                        .arg(wantMaker, makerNames.join(QStringLiteral(" | "))));
    return false;
  }

  const ElevatorMaker &mk = makers.at(makerIndex);
  int smallest = 0;
  int found = -1;
  QStringList available;
  for (int i = 0; i < mk.specs.size(); ++i) {
    const int pn = mk.specs.at(i).persons;
    available.append(QString::number(pn));
    if (i == 0 || pn < smallest)
      smallest = pn;
    if (pn == persons)
      found = i;
  }
  if (found < 0) {
    errorOut = fail(QStringLiteral("'%1' 에 %2인승 규격이 없습니다. 사용 가능한 인승: %3")
                        .arg(mk.name).arg(persons)
                        .arg(available.join(QStringLiteral(", "))));
    return false;
  }

  const ElevatorSpec &sp = mk.specs.at(found);
  params.carWidth = sp.carWidth;
  params.carDepth = sp.carDepth;
  params.doorSize = sp.doorWidth;
  params.maker = mk.name;
  params.compactCw = persons <= smallest; // 최소 인승 이하는 균형추를 작게
  if (specOut)
    *specOut = sp;
  return true;
}

// 문/창 호출용 인자: centerPt = 벽 중심선 위 시작점, run = 벽을 따라 진행하는 단위벡터,
// dir = 벽 두께와 문이 열리는 쪽의 단위벡터 (P1 은 그 반대쪽 벽면 위)
QJsonObject AiBridgeServer::openingArgs(const QPointF &centerPt, const QPointF &run,
                                        const QPointF &dir, double thickness,
                                        double width) const {
  const QPointF p1(centerPt.x() - dir.x() * thickness * 0.5,
                   centerPt.y() - dir.y() * thickness * 0.5);
  const QPointF left(-run.y(), run.x());
  const bool dirIsLeft = (dir.x() * left.x() + dir.y() * left.y()) > 0.0;
  QJsonArray h;
  h.append(p1.x());
  h.append(p1.y());
  QJsonArray tw;
  tw.append(p1.x() + run.x() * 1000.0);
  tw.append(p1.y() + run.y() * 1000.0);
  QJsonObject o;
  o.insert(QStringLiteral("hinge"), h);
  o.insert(QStringLiteral("toward"), tw);
  o.insert(QStringLiteral("side"),
           dirIsLeft ? QStringLiteral("left") : QStringLiteral("right"));
  o.insert(QStringLiteral("wallThickness"), thickness);
  o.insert(QStringLiteral("width"), width);
  return o;
}

// 도면 축척(분모, 60 = 1:60). 계단 UP/DN 문자 크기 등 축척에 비례하는 값에 쓰인다.
QJsonObject AiBridgeServer::toolSetDrawingScale(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  const double scale = args.value(QStringLiteral("scale")).toDouble(0.0);
  if (scale < 1.0 || scale > 10000.0)
    return fail(QStringLiteral("scale(축척 분모)는 1 이상 10000 이하입니다. 예: 1/60 도면이면 "
                               "60."));
  scene->setDrawingScale(scale);
  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("drawingScale"), scale);
  return result;
}

// 코어(계단실/홀 + 엘리베이터). 서쪽에 U자 계단, 동쪽 북쪽에 승강로, 나머지는 칸막이 없는 한 공간.
//
//        xs0      xs1 xe0      xe1
//   ys1  +--------+--+--------+     북 (승강로 문은 남쪽, 홀 쪽으로 열림)
//        | 계단   |  | 승강로 |
//        |        |  +--  --+-+   <- 승강로 문 개구부 (왼쪽 L 코너, 오른쪽 T 접합)
//        | (U자)  계단실/홀 (한 공간)
//   ys0  +-------------------+     남
//   origin = 계단실 내부 남서쪽 모서리. 모든 치수는 내부 유효 치수, t 는 벽 두께.
//   계단은 기본 디딤판 291, 계단참 700 (UP/DN 연결선이 북쪽 벽에서 약 400 떨어진다).
QJsonObject AiBridgeServer::toolCreateCore(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;

  QPointF origin;
  if (!readPoint(args.value(QStringLiteral("origin")), origin))
    return fail(QStringLiteral("origin 은 [x, y] (계단실 내부의 남서쪽 모서리) 입니다. 예: "
                               "{\"origin\":[0,0],\"persons\":8}"));
  const double t = args.contains(QStringLiteral("wallThickness"))
                       ? args.value(QStringLiteral("wallThickness")).toDouble()
                       : docWallSpacing(m_ctx->activeScene());
  if (t < 10.0)
    return fail(QStringLiteral("wallThickness(벽 두께, mm)는 10 이상이어야 합니다."));
  const double sw = args.value(QStringLiteral("stairWidth")).toDouble(2400.0);
  if (sw < 1500.0)
    return fail(QStringLiteral("stairWidth(계단실 내부 폭)는 1500mm 이상이어야 합니다."));
  const double hallMin = args.value(QStringLiteral("hallDepth")).toDouble(2400.0);
  if (hallMin < 1500.0)
    return fail(QStringLiteral("hallDepth(홀 내부 깊이)는 1500mm 이상이어야 합니다."));
  const double doorW = args.value(QStringLiteral("doorWidth")).toDouble(900.0);
  if (doorW < 600.0)
    return fail(QStringLiteral("doorWidth(문 폭)는 600mm 이상이어야 합니다."));
  const QString hallDoor =
      args.value(QStringLiteral("hallDoor")).toString(QStringLiteral("E")).toUpper();
  if (hallDoor != QLatin1String("E") && hallDoor != QLatin1String("S") &&
      hallDoor != QLatin1String("NONE"))
    return fail(QStringLiteral("hallDoor 는 \"E\"(동쪽 벽), \"S\"(남쪽 벽), \"none\" 입니다."));

  // ── 계단: 도면 기본값 + 덮어쓰기. 계단실 깊이 = 계단참 + 계단 수 x 디딤판 폭 ──
  StairPlanParams sp = StairPlanTool::loadParams(scene);
  sp.type = 1;
  if (args.contains(QStringLiteral("up")))
    sp.up = args.value(QStringLiteral("up")).toInt();
  if (args.contains(QStringLiteral("down")))
    sp.down = args.value(QStringLiteral("down")).toInt();
  // 코어 기본 계단: 디딤판 291, 계단참 700 (도면 기본값을 쓰지 않는다)
  sp.tread = args.contains(QStringLiteral("tread"))
                 ? args.value(QStringLiteral("tread")).toDouble()
                 : 291.0;
  sp.land = args.contains(QStringLiteral("land"))
                ? args.value(QStringLiteral("land")).toDouble()
                : 700.0;
  if (sp.up < 1 || sp.down < 1 || sp.tread <= 0.0 || sp.land < 0.0)
    return fail(QStringLiteral("코어의 계단은 꺾임(U자) 계단입니다. up, down 은 1 이상, "
                               "tread 는 0 보다 큰 값이어야 합니다."));
  const double stairDepth = sp.land + qMax(sp.up, sp.down) * sp.tread;

  // ── 엘리베이터: 인승 규격 → 승강로 내부 크기 (들어가지 않으면 키운다) ──
  ElevatorParams ep = ElevatorTool::loadParams(scene);
  ElevatorSpec spec;
  QJsonObject eargs;
  eargs.insert(QStringLiteral("persons"), args.value(QStringLiteral("persons")).toInt(8));
  if (args.contains(QStringLiteral("maker")))
    eargs.insert(QStringLiteral("maker"), args.value(QStringLiteral("maker")));
  if (!applyElevatorSpec(eargs, ep, &spec, err))
    return err;
  double ew = args.contains(QStringLiteral("shaftWidth"))
                  ? args.value(QStringLiteral("shaftWidth")).toDouble()
                  : (spec.shaftWidth > 0.0 ? spec.shaftWidth : ep.carWidth + 300.0);
  double ed = args.contains(QStringLiteral("shaftDepth"))
                  ? args.value(QStringLiteral("shaftDepth")).toDouble()
                  : (spec.shaftDepth > 0.0 ? spec.shaftDepth : ep.carDepth + 900.0);
  bool fits = false;
  for (int dw = 0; dw <= 2000 && !fits; dw += 50)
    for (int dd = 0; dd <= 3000 && !fits; dd += 50)
      if (ElevatorTool::checkFit(ew + dw, ed + dd, ep).isEmpty()) {
        ew += dw;
        ed += dd;
        fits = true;
      }
  if (!fits)
    return fail(QStringLiteral("승강로 크기를 정하지 못했습니다. shaftWidth/shaftDepth 를 "
                               "직접 지정하세요."));
  const double openW = ep.doorSize + 200.0; // 승강로 문 앞 벽 개구부 폭
  if (ew < openW + 200.0)
    return fail(QStringLiteral("승강로 폭(%1)이 문 개구부(%2)에 비해 너무 좁습니다.")
                    .arg(ew).arg(openW));

  // ── 전체 배치 (내부 치수 기준) ──
  const double D = qMax(stairDepth, hallMin + t + ed); // 동쪽 열의 내부 깊이 = 계단실 깊이
  const double hd = D - t - ed;                         // 홀 내부 깊이
  const double landUsed = sp.land; // 계단참은 지정한 길이 그대로 (남는 깊이는 계단 아래 홀 쪽 공간)
  const double xs0 = origin.x();
  const double xs1 = xs0 + sw;
  const double ys0 = origin.y();
  const double ys1 = ys0 + D;
  const double xe0 = xs1 + t;
  const double xe1 = xe0 + ew;
  const double hy1 = ys0 + hd;   // 홀 북쪽 면
  const double ysh0 = hy1 + t;   // 승강로 남쪽 내부 면
  // 벽 중심선 좌표
  const double xa = xs0 - t * 0.5;
  const double xb = xs1 + t * 0.5;
  const double xc = xe1 + t * 0.5;
  const double ya = ys0 - t * 0.5;
  const double yb = hy1 + t * 0.5;
  const double yc = ys1 + t * 0.5;
  const double cx = (xe0 + xe1) * 0.5;

  const QSet<QGraphicsItem *> before = snapshotItems(scene);
  QJsonArray warnings;
  if (m_ctx->undoStack())
    m_ctx->undoStack()->beginMacro(QStringLiteral("AI: create_core"));

  // 1) 벽 — 계단실과 홀은 칸막이 없이 한 공간이다. 다중선 탭에서 사람이 하는 순서와 같게 그린다:
  //    통과하는 벽(바깥 둘레 4변)과 승강로 벽(입구 벽 왼쪽 조각 + 서쪽 벽), 입구 벽 오른쪽 조각을
  //    각각 끊기지 않는 직선 다중선으로 그린 뒤, 네 모서리는 L-코너, 두 T 접합부는 T-코너(합쳐진 T)로 처리한다.
  //    (T-코너는 통과 벽이 줄기와 별개의 직선 하나일 때만 올바르게 동작한다)
  QJsonObject ma;
  ma.insert(QStringLiteral("spacing"), t);
  QJsonArray walls[6];
  addPt(walls[0], xc, yc); // 북쪽 벽
  addPt(walls[0], xa, yc);
  addPt(walls[1], xa, yc); // 서쪽 벽
  addPt(walls[1], xa, ya);
  addPt(walls[2], xa, ya); // 남쪽 벽
  addPt(walls[2], xc, ya);
  addPt(walls[3], xc, ya); // 동쪽 벽
  addPt(walls[3], xc, yc);
  addPt(walls[4], cx - openW * 0.5, yb); // 승강로 입구 벽 왼쪽 조각 + 승강로 서쪽 벽 (L 코너)
  addPt(walls[4], xb, yb);
  addPt(walls[4], xb, yc);
  addPt(walls[5], cx + openW * 0.5, yb); // 승강로 입구 벽 오른쪽 조각 (동쪽 벽에 T)
  addPt(walls[5], xc, yb);
  QJsonObject r;
  for (int i = 0; i < 6; ++i) {
    ma.insert(QStringLiteral("points"), walls[i]);
    r = toolCreateMultiline(ma);
    if (!r.value(QStringLiteral("ok")).toBool())
      warnings.append(QStringLiteral("벽: ") + r.value(QStringLiteral("error")).toString());
  }

  // 바깥 모서리 4곳 L-코너 (클릭 점은 각 벽 위에서 모서리 가까이)
  const double lc = 250.0;
  const double lClicks[4][4] = {{xa + lc, yc, xa, yc - lc},  // 북서
                                {xa, ya + lc, xa + lc, ya},  // 남서
                                {xc - lc, ya, xc, ya + lc},  // 남동
                                {xc - lc, yc, xc, yc - lc}}; // 북동
  for (int i = 0; i < 4; ++i) {
    r = toolMultilineCorner(
        cornerArgs(lClicks[i][0], lClicks[i][1], lClicks[i][2], lClicks[i][3]), 'L');
    if (!r.value(QStringLiteral("ok")).toBool())
      warnings.append(QStringLiteral("L 코너: ") + r.value(QStringLiteral("error")).toString());
  }

  // T-코너 2곳: clickA = 통과 벽, clickB = 줄기 벽의 자를 끝 쪽(교점을 지난 바깥쪽, 통과 벽 선과 겹치지 않을 만큼 멀리)
  r = toolMultilineCorner(cornerArgs(xc, yb + 900.0, xc + 400.0, yb), 'T');  // 입구 벽 오른쪽 → 동쪽 벽
  if (!r.value(QStringLiteral("ok")).toBool())
    warnings.append(QStringLiteral("T 코너(입구 벽): ") + r.value(QStringLiteral("error")).toString());
  r = toolMultilineCorner(cornerArgs(xb + 800.0, yc, xb - t * 0.5, yc + 435.0), 'T'); // 승강로 서쪽 벽 → 북쪽 벽
  if (!r.value(QStringLiteral("ok")).toBool())
    warnings.append(QStringLiteral("T 코너(승강로): ") + r.value(QStringLiteral("error")).toString());

  // 2) 홀 출입문
  QJsonObject a;
  if (hallDoor == QLatin1String("E")) {
    a = openingArgs(QPointF(xc, ys0 + qMax(0.0, qMin(500.0, hd - doorW))), QPointF(0, 1),
                    QPointF(-1, 0), t, doorW);
    r = toolCreateDoor(a);
  } else if (hallDoor == QLatin1String("S")) {
    a = openingArgs(QPointF(xe0 + (ew - doorW) * 0.5, ya), QPointF(1, 0), QPointF(0, 1), t, doorW);
    r = toolCreateDoor(a);
  } else {
    r = QJsonObject();
    r.insert(QStringLiteral("ok"), true);
  }
  if (!r.value(QStringLiteral("ok")).toBool())
    warnings.append(QStringLiteral("홀 문: ") + r.value(QStringLiteral("error")).toString());

  // 3) 계단 (남쪽으로 뻗는다). UP/DN 을 잇는 연결선은 계단참 중간 높이에 그려지므로,
  //    연결선이 계단실 북쪽 벽 안쪽 면에서 약 400 떨어지도록 기준선 높이를 정한다
  const double stairBaseY = ys1 - 402.0 + sp.land * 0.5 + 1.875;
  const double stairLabelY =
      stairBaseY - sp.land - (qMax(sp.up, sp.down) - 1) * sp.tread; // UP/DN 원의 높이
  QJsonObject sa;
  QJsonArray p1;
  p1.append(xs0);
  p1.append(stairBaseY);
  QJsonArray p2;
  p2.append(xs1);
  p2.append(stairBaseY);
  QJsonArray tw;
  tw.append((xs0 + xs1) * 0.5);
  tw.append(stairBaseY - 1000.0);
  sa.insert(QStringLiteral("p1"), p1);
  sa.insert(QStringLiteral("p2"), p2);
  sa.insert(QStringLiteral("toward"), tw);
  sa.insert(QStringLiteral("type"), 1);
  sa.insert(QStringLiteral("up"), sp.up);
  sa.insert(QStringLiteral("down"), sp.down);
  sa.insert(QStringLiteral("tread"), sp.tread);
  sa.insert(QStringLiteral("land"), landUsed);
  r = toolCreateStair(sa);
  if (!r.value(QStringLiteral("ok")).toBool())
    warnings.append(QStringLiteral("계단: ") + r.value(QStringLiteral("error")).toString());

  // 4) 엘리베이터 (문이 남쪽 = 홀 쪽)
  QJsonObject ea = eargs;
  QJsonArray e1;
  e1.append(xe0);
  e1.append(ysh0);
  QJsonArray e2;
  e2.append(xe1);
  e2.append(ysh0 + ed);
  ea.insert(QStringLiteral("p1"), e1);
  ea.insert(QStringLiteral("p2"), e2);
  ea.insert(QStringLiteral("drawWalls"), false);
  if (args.contains(QStringLiteral("drawDims")))
    ea.insert(QStringLiteral("drawDims"), args.value(QStringLiteral("drawDims")));
  r = toolCreateElevator(ea);
  if (!r.value(QStringLiteral("ok")).toBool())
    warnings.append(QStringLiteral("엘리베이터: ") + r.value(QStringLiteral("error")).toString());

  // 5) 실명
  const double th = args.value(QStringLiteral("textHeight")).toDouble(200.0);
  // 계단실과 홀은 한 공간이므로 실명은 하나이며 UP/DN 글자 아래에 둔다
  const QString stairName =
      args.value(QStringLiteral("stairName")).toString(QStringLiteral("계단실/홀"));
  const QString hallName = args.value(QStringLiteral("hallName")).toString(QString());
  if (!stairName.isEmpty())
    placeText(scene, stairName, QPointF((xs0 + xs1) * 0.5, stairLabelY - 1150.0), th);
  if (!hallName.isEmpty())
    placeText(scene, hallName, QPointF(xe0 + ew * 0.5, hy1 - 420.0), th);

  if (m_ctx->undoStack())
    m_ctx->undoStack()->endMacro();

  QJsonObject result = newItemsResult(scene, before,
                                      QStringLiteral("코어가 만들어지지 않았습니다."));
  if (!result.value(QStringLiteral("ok")).toBool())
    return result;
  result.remove(QStringLiteral("entities"));

  QJsonObject core;
  QJsonArray stairRect;
  stairRect << xs0 << ys0 << sw << D;
  QJsonArray hallRect;
  hallRect << xe0 << ys0 << ew << hd;
  QJsonArray shaftRect;
  shaftRect << xe0 << ysh0 << ew << ed;
  QJsonArray outer;
  outer << (xa - t * 0.5) << (ya - t * 0.5) << (xc - xa + t) << (yc - ya + t);
  core.insert(QStringLiteral("stairRoomInterior"), stairRect);
  core.insert(QStringLiteral("hallInterior"), hallRect);
  core.insert(QStringLiteral("shaftInterior"), shaftRect);
  core.insert(QStringLiteral("outerBounds"), outer);
  core.insert(QStringLiteral("wallThickness"), t);
  core.insert(QStringLiteral("persons"), eargs.value(QStringLiteral("persons")));
  core.insert(QStringLiteral("landUsed"), landUsed);
  result.insert(QStringLiteral("core"), core);
  if (!warnings.isEmpty())
    result.insert(QStringLiteral("warnings"), warnings);
  return result;
}

// ─────────────────────────────────────────────────────────────────────────────
// 블록 라이브러리 (blocks/<분류>/<이름>.cdb)
// ─────────────────────────────────────────────────────────────────────────────

// 실행 파일 위치에서 위로 올라가며 blocks 폴더를 찾는다 (개발/배포 폴더 구조 모두 대응)
QString AiBridgeServer::blocksRoot() const {
  QDir dir(QCoreApplication::applicationDirPath());
  for (int up = 0; up < 7; ++up) {
    if (QDir(dir.filePath(QStringLiteral("blocks"))).exists())
      return QDir::cleanPath(dir.filePath(QStringLiteral("blocks")));
    if (!dir.cdUp())
      break;
  }
  return QString();
}

// 분류 폴더 이름을 대소문자 무시로 찾아 실제 이름을 돌려준다 (없으면 빈 문자열)
QString AiBridgeServer::resolveBlockCategory(const QString &category,
                                             QStringList *allCategories) const {
  const QString root = blocksRoot();
  if (root.isEmpty())
    return QString();
  const QStringList dirs =
      QDir(root).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
  if (allCategories)
    *allCategories = dirs;
  for (int i = 0; i < dirs.size(); ++i)
    if (dirs.at(i).compare(category, Qt::CaseInsensitive) == 0)
      return dirs.at(i);
  return QString();
}

QStringList AiBridgeServer::blockNames(const QString &category) const {
  QStringList names;
  const QStringList files = QDir(blocksRoot() + QLatin1Char('/') + category)
                                .entryList(QStringList() << QStringLiteral("*.cdb"),
                                           QDir::Files);
  for (int i = 0; i < files.size(); ++i)
    names.append(QFileInfo(files.at(i)).completeBaseName());
  std::sort(names.begin(), names.end(), naturalLess);
  return names;
}

// 레이어가 없으면 만든다. 표준 레이어 이름은 정답 도면의 색을 따른다.
Layer *AiBridgeServer::ensureLayer(const QString &name, bool *created) {
  LayerManager *lm = m_ctx->layerManager();
  if (created)
    *created = false;
  if (!lm || name.isEmpty())
    return nullptr;
  Layer *layer = lm->getLayer(name);
  if (layer)
    return layer;
  const QString upper = name.toUpper();
  QColor color(Qt::white);
  if (upper == QLatin1String("FUR") || upper == QLatin1String("DOOR") ||
      upper == QLatin1String("WID") || upper == QLatin1String("COR"))
    color = QColor(0, 255, 255);
  lm->addLayer(Layer(name, color, 0.25, QStringLiteral("Continuous")));
  if (created)
    *created = true;
  return lm->getLayer(name);
}

// 블록 목록: 분류를 주면 이름·크기·미리보기 모음 이미지를, 생략하면 분류 목록을 돌려준다.
// 블록 이름표 (blocks/descriptions.json: 분류 → 블록 이름 → 설명).
//   블록 이름(ft1, tp06 …)만으로는 무엇인지 알 수 없어 미리보기 그림을 잘못 읽는 일이 생기므로
//   설명을 글로 함께 돌려준다. 파일이 없거나 항목이 없으면 빈 객체.
static QJsonObject loadBlockDescriptions(const QString &root, const QString &category)
{
  QFile f(root + QStringLiteral("/descriptions.json"));
  if (!f.open(QIODevice::ReadOnly))
    return QJsonObject();
  const QJsonObject all = QJsonDocument::fromJson(f.readAll()).object();
  // 분류 이름은 대소문자 무시로 찾는다
  const QStringList keys = all.keys();
  for (int i = 0; i < keys.size(); ++i)
    if (keys.at(i).compare(category, Qt::CaseInsensitive) == 0)
      return all.value(keys.at(i)).toObject();
  return QJsonObject();
}

// 미리보기 칸에 넣을 짧은 이름: 설명에서 괄호 앞부분 (예: "더블 침대 (협탁 1)" → "더블 침대")
static QString shortBlockDescription(const QString &desc)
{
  const int p = desc.indexOf(QLatin1Char('('));
  return (p > 0 ? desc.left(p) : desc).trimmed();
}

QJsonObject AiBridgeServer::toolListBlocks(const QJsonObject &args) {
  const QString root = blocksRoot();
  if (root.isEmpty())
    return fail(QStringLiteral("블록 라이브러리 폴더(blocks)를 찾을 수 없습니다."));

  const QString wanted = args.value(QStringLiteral("category")).toString();
  QStringList cats;
  const QString category = wanted.isEmpty() ? QString() : resolveBlockCategory(wanted, &cats);
  if (wanted.isEmpty())
    resolveBlockCategory(QString(), &cats);
  if (!wanted.isEmpty() && category.isEmpty())
    return fail(QStringLiteral("분류 '%1' 가 없습니다. 사용 가능한 분류: %2")
                    .arg(wanted, cats.join(QStringLiteral(", "))));

  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);

  if (wanted.isEmpty()) {
    QJsonArray list;
    for (int i = 0; i < cats.size(); ++i) {
      QJsonObject o;
      o.insert(QStringLiteral("category"), cats.at(i));
      o.insert(QStringLiteral("count"), blockNames(cats.at(i)).size());
      list.append(o);
    }
    result.insert(QStringLiteral("categories"), list);
    result.insert(QStringLiteral("hint"),
                  QStringLiteral("category 를 지정해 다시 호출하면 블록 이름, 크기, "
                                 "미리보기 이미지를 돌려줍니다."));
    return result;
  }

  FileManager *fm = m_ctx->fileManager();
  if (!fm)
    return fail(QStringLiteral("파일 관리자를 사용할 수 없습니다."));

  const QStringList names = blockNames(category);
  const QJsonObject descriptions = loadBlockDescriptions(root, category);
  QJsonArray blocks;
  struct Cell {
    QString label;
    QImage thumb;
  };
  QList<Cell> cells;

  for (int i = 0; i < names.size(); ++i) {
    const QString path = blocksRoot() + QLatin1Char('/') + category + QLatin1Char('/') +
                         names.at(i) + QStringLiteral(".cdb");
    QString origLayer;
    QList<CadItem *> items = fm->importBlock(path, &origLayer);
    QJsonObject o;
    o.insert(QStringLiteral("name"), names.at(i));
    const QString desc = descriptions.value(names.at(i)).toString();
    if (!desc.isEmpty())
      o.insert(QStringLiteral("description"), desc);
    QString sizeText = QStringLiteral("?");
    if (!items.isEmpty()) {
      bool hasAttr = false;
      MyGraphicsScene temp;
      for (int k = 0; k < items.size(); ++k) {
        temp.addItem(items.at(k));
        if (items.at(k)->getProperties().value(QStringLiteral("isAttribute"), false).toBool())
          hasAttr = true;
      }
      const QRectF r = SceneExtents::itemsRect(&temp);
      for (int k = 0; k < items.size(); ++k)
        temp.removeItem(items.at(k));
      QJsonArray size;
      size.append(qRound(r.width()));
      size.append(qRound(r.height()));
      QJsonArray bbox; // 삽입점(블록 원점) 기준 위치 [x, y, 폭, 높이]
      bbox.append(qRound(r.left()));
      bbox.append(qRound(r.top()));
      bbox.append(qRound(r.width()));
      bbox.append(qRound(r.height()));
      o.insert(QStringLiteral("sizeMm"), size);
      o.insert(QStringLiteral("bboxFromInsertPoint"), bbox);
      o.insert(QStringLiteral("entities"), items.size());
      o.insert(QStringLiteral("hasAttributes"), hasAttr);
      o.insert(QStringLiteral("originalLayer"), origLayer);
      sizeText = QStringLiteral("%1 x %2").arg(qRound(r.width())).arg(qRound(r.height()));
      qDeleteAll(items);
    } else {
      o.insert(QStringLiteral("error"), QStringLiteral("블록을 읽지 못했습니다."));
    }
    blocks.append(o);

    Cell cell;
    cell.label = names.at(i) + QStringLiteral("  ") + sizeText;
    if (!desc.isEmpty())
      cell.label += QStringLiteral("  ") + shortBlockDescription(desc);
    cell.thumb = fm->loadThumbnail(path);
    cells.append(cell);
  }
  result.insert(QStringLiteral("category"), category);
  result.insert(QStringLiteral("count"), names.size());
  result.insert(QStringLiteral("blocks"), blocks);

  // 미리보기 모음 이미지
  const int cellW = 240;
  const int cellH = 200;
  const int cols = 5;
  const int rows = qMax(1, (cells.size() + cols - 1) / cols);
  QImage sheet(cols * cellW, rows * cellH, QImage::Format_ARGB32);
  sheet.fill(QColor(30, 30, 30));
  {
    QPainter painter(&sheet);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    QFont font = painter.font();
    font.setPointSize(11);
    painter.setFont(font);
    for (int i = 0; i < cells.size(); ++i) {
      const int cx = (i % cols) * cellW;
      const int cy = (i / cols) * cellH;
      painter.setPen(QColor(70, 70, 70));
      painter.drawRect(cx + 2, cy + 2, cellW - 4, cellH - 4);
      if (!cells.at(i).thumb.isNull()) {
        const QImage scaled = cells.at(i).thumb.scaled(
            cellW - 20, cellH - 50, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        painter.drawImage(cx + (cellW - scaled.width()) / 2,
                          cy + 8 + (cellH - 50 - scaled.height()) / 2, scaled);
      }
      painter.setPen(QColor(255, 220, 0));
      painter.drawText(QRect(cx + 8, cy + cellH - 38, cellW - 16, 30),
                       Qt::AlignLeft | Qt::AlignVCenter, cells.at(i).label);
    }
  }
  const QString sheetPath = QDir::temp().filePath(
      QStringLiteral("autodraft_blocks_%1.png").arg(category));
  if (sheet.save(sheetPath))
    result.insert(QStringLiteral("sheetPath"), sheetPath);
  result.insert(QStringLiteral("note"),
                QStringLiteral("블록은 description(이름표)으로 고르고, 미리보기 이미지는 방향·모양 "
                               "확인용으로만 본다(그림만 보고 종류를 추측하지 말 것). description 이 "
                               "없는 블록은 이미지로 확인한다. sizeMm 는 선 두께가 포함된 근사값입니다."));
  return result;
}

// 블록 삽입: 도구를 거치지 않고 블록 파일을 바로 불러와 BlockItem 으로 넣는다.
QJsonObject AiBridgeServer::toolInsertBlock(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  if (blocksRoot().isEmpty())
    return fail(QStringLiteral("블록 라이브러리 폴더(blocks)를 찾을 수 없습니다."));

  QStringList cats;
  const QString category =
      resolveBlockCategory(args.value(QStringLiteral("category")).toString(), &cats);
  if (category.isEmpty())
    return fail(QStringLiteral("category 가 없거나 잘못되었습니다. 사용 가능한 분류: %1")
                    .arg(cats.join(QStringLiteral(", "))));
  const QStringList names = blockNames(category);
  const QString wantedName = args.value(QStringLiteral("name")).toString();
  QString name;
  for (int i = 0; i < names.size(); ++i)
    if (names.at(i).compare(wantedName, Qt::CaseInsensitive) == 0)
      name = names.at(i);
  if (name.isEmpty())
    return fail(QStringLiteral("'%1' 분류에 블록 '%2' 가 없습니다. 사용 가능: %3")
                    .arg(category, wantedName, names.join(QStringLiteral(", "))));

  QPointF at;
  if (!readPoint(args.value(QStringLiteral("at")), at))
    return fail(QStringLiteral("at 은 삽입점 [x, y] 입니다. 예: "
                               "{\"category\":\"furniture\",\"name\":\"ft1\",\"at\":[1000,500]}"));
  const double rotation = args.value(QStringLiteral("rotation")).toDouble(0.0);
  const double scale = args.value(QStringLiteral("scale")).toDouble(1.0);
  if (scale <= 0.0 || scale > 100.0)
    return fail(QStringLiteral("scale 은 0 보다 크고 100 이하여야 합니다 (1 = 원래 크기)."));

  FileManager *fm = m_ctx->fileManager();
  if (!fm)
    return fail(QStringLiteral("파일 관리자를 사용할 수 없습니다."));
  const QString path = blocksRoot() + QLatin1Char('/') + category + QLatin1Char('/') +
                       name + QStringLiteral(".cdb");
  QString origLayer;
  QList<CadItem *> items = fm->importBlock(path, &origLayer);
  if (items.isEmpty())
    return fail(QStringLiteral("블록 파일을 읽지 못했습니다: %1").arg(name));

  // 레이어: 지정값 > 블록 원래 레이어 > 현재 레이어. 지정한 레이어가 없으면 만든다.
  QString layerName = args.value(QStringLiteral("layer")).toString();
  if (layerName.isEmpty())
    layerName = origLayer;
  bool created = false;
  Layer *layer = layerName.isEmpty() ? m_ctx->layerManager()->getCurrentLayer()
                                     : ensureLayer(layerName, &created);
  if (!layer) {
    qDeleteAll(items);
    return fail(QStringLiteral("레이어를 정하지 못했습니다."));
  }
  if (layer->isLayerLock()) {
    qDeleteAll(items);
    return fail(QStringLiteral("레이어 '%1' 는 잠겨 있습니다. 다른 레이어를 지정하세요.")
                    .arg(layer->name()));
  }

  // 속성 블록은 입력창을 띄우지 않고 블록에 저장된 기본값을 그대로 쓴다
  BlockItem *block = new BlockItem(items, MyVector(at), name, scale, scale, rotation);
  block->setLayerName(layer->name());
  block->setPen(penForLayer(layer));
  if (m_ctx->undoStack())
    m_ctx->undoStack()->push(new AddEntityCommand(scene, block));
  else
    scene->addItem(block);

  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("entity"), describeItem(block));
  result.insert(QStringLiteral("block"),
                QStringLiteral("%1/%2").arg(category, name));
  result.insert(QStringLiteral("layer"), layer->name());
  result.insert(QStringLiteral("layerCreated"), created);
  const QRectF b = block->sceneBoundingRect();
  QJsonArray placed;
  placed.append(qRound(b.left()));
  placed.append(qRound(b.top()));
  placed.append(qRound(b.width()));
  placed.append(qRound(b.height()));
  result.insert(QStringLiteral("placedBounds"), placed);
  return result;
}

// 선형·연속 치수. 점 목록(2점 이상)을 주면 이웃한 점끼리 치수를 만들고(연속 치수), 같은 치수선 위에 놓는다.
//   orientation: horizontal(가로 길이, lineAt = 치수선의 y) | vertical(세로 길이, lineAt = 치수선의 x) |
//                aligned(두 점과 평행, offset = 치수선까지 수직 거리, 부호로 쪽 선택) | auto(점 배열 모양으로 판단)
//   overallAt: 있으면 첫 점~끝 점의 전체 치수를 그 좌표의 치수선에 한 줄 더 만든다
QJsonObject AiBridgeServer::toolCreateDimension(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;

  const QJsonArray arr = args.value(QStringLiteral("points")).toArray();
  QList<QPointF> pts;
  for (int i = 0; i < arr.size(); ++i) {
    QPointF p;
    if (!readPoint(arr.at(i), p))
      return fail(QStringLiteral("points[%1] 이 [x, y] 형식이 아닙니다. 예: "
                                 "{\"points\":[[0,0],[3600,0],[7200,0]],\"orientation\":\"horizontal\","
                                 "\"lineAt\":-600}")
                      .arg(i));
    pts.append(p);
  }
  if (pts.size() < 2)
    return fail(QStringLiteral("points 에 두 점 이상 필요합니다. 3점 이상이면 연속 치수가 "
                               "만들어집니다."));

  // 방향 결정
  QString orient = args.value(QStringLiteral("orientation")).toString(QStringLiteral("auto"));
  if (orient != QLatin1String("horizontal") && orient != QLatin1String("vertical") &&
      orient != QLatin1String("aligned") && orient != QLatin1String("auto"))
    return fail(QStringLiteral("orientation 은 horizontal, vertical, aligned, auto 중 "
                               "하나입니다."));
  double minX = pts.first().x(), maxX = minX, minY = pts.first().y(), maxY = minY;
  for (int i = 1; i < pts.size(); ++i) {
    minX = qMin(minX, pts.at(i).x());
    maxX = qMax(maxX, pts.at(i).x());
    minY = qMin(minY, pts.at(i).y());
    maxY = qMax(maxY, pts.at(i).y());
  }
  if (orient == QLatin1String("auto"))
    orient = (maxX - minX >= maxY - minY) ? QStringLiteral("horizontal")
                                          : QStringLiteral("vertical");

  const bool horizontal = orient == QLatin1String("horizontal");
  const bool vertical = orient == QLatin1String("vertical");
  const bool aligned = orient == QLatin1String("aligned");

  // 치수선 위치
  double lineAt = 0.0;
  double offset = 0.0;
  if (horizontal || vertical) {
    if (!args.contains(QStringLiteral("lineAt")))
      return fail(QStringLiteral("lineAt 이 필요합니다. horizontal 이면 치수선의 y 좌표, "
                                 "vertical 이면 치수선의 x 좌표(mm)입니다."));
    lineAt = args.value(QStringLiteral("lineAt")).toDouble();
  } else {
    offset = args.value(QStringLiteral("offset")).toDouble(600.0);
  }

  // 축 방향으로 정렬하고 겹치는 점은 제거 (연속 치수는 순서대로 이어져야 한다)
  QList<QPointF> sorted = pts;
  if (horizontal) {
    for (int i = 1; i < sorted.size(); ++i)
      for (int j = i; j > 0 && sorted.at(j).x() < sorted.at(j - 1).x(); --j)
        std::swap(sorted[j], sorted[j - 1]);
  } else if (vertical) {
    for (int i = 1; i < sorted.size(); ++i)
      for (int j = i; j > 0 && sorted.at(j).y() < sorted.at(j - 1).y(); --j)
        std::swap(sorted[j], sorted[j - 1]);
  }
  QList<QPointF> chain;
  for (int i = 0; i < sorted.size(); ++i)
    if (chain.isEmpty() || QLineF(chain.last(), sorted.at(i)).length() >= 1.0)
      chain.append(sorted.at(i));
  if (chain.size() < 2)
    return fail(QStringLiteral("서로 1mm 이상 떨어진 점이 두 개 이상 필요합니다."));

  // 레이어: 지정값 > 치수 스타일의 치수선 레이어 > "DIM"(없으면 만든다)
  QString layerName = args.value(QStringLiteral("layer")).toString();
  if (layerName.isEmpty())
    layerName = scene->dimensionStyle().dimLineLayer;
  if (layerName.isEmpty())
    layerName = QStringLiteral("DIM");
  bool created = false;
  Layer *layer = ensureLayer(layerName, &created);
  if (!layer)
    return fail(QStringLiteral("치수 레이어를 정하지 못했습니다."));
  if (layer->isLayerLock())
    return fail(QStringLiteral("레이어 '%1' 는 잠겨 있습니다. 다른 레이어를 지정하세요.")
                    .arg(layer->name()));
  const QPen pen = penForLayer(layer);

  // (시작, 끝, 치수선 좌표) 목록: 연속 치수 + 선택적 전체 치수
  struct Seg {
    QPointF a;
    QPointF b;
    double at;
    bool overall;
  };
  QList<Seg> segs;
  for (int i = 0; i + 1 < chain.size(); ++i) {
    Seg s;
    s.a = chain.at(i);
    s.b = chain.at(i + 1);
    s.at = lineAt;
    s.overall = false;
    segs.append(s);
  }
  if (args.contains(QStringLiteral("overallAt")) && chain.size() >= 3 && !aligned) {
    Seg s;
    s.a = chain.first();
    s.b = chain.last();
    s.at = args.value(QStringLiteral("overallAt")).toDouble();
    s.overall = true;
    segs.append(s);
  }

  QJsonArray made;
  if (m_ctx->undoStack())
    m_ctx->undoStack()->beginMacro(QStringLiteral("AI: create_dimension"));
  for (int i = 0; i < segs.size(); ++i) {
    const Seg &s = segs.at(i);
    MyDimension d{MyVector(s.a), MyVector(s.b), MyVector(), QString()};
    d.dimensionType = DimensionType::Linear;
    double value = 0.0;
    if (horizontal) {
      d.useFixedAngle = true;
      d.fixedAngle = 0.0;
      d.dimLine = MyVector(QPointF((s.a.x() + s.b.x()) * 0.5, s.at));
      value = qAbs(s.b.x() - s.a.x());
    } else if (vertical) {
      d.useFixedAngle = true;
      d.fixedAngle = 90.0;
      d.dimLine = MyVector(QPointF(s.at, (s.a.y() + s.b.y()) * 0.5));
      value = qAbs(s.b.y() - s.a.y());
    } else {
      const QLineF line(s.a, s.b);
      const QPointF mid((s.a.x() + s.b.x()) * 0.5, (s.a.y() + s.b.y()) * 0.5);
      const QPointF normal(-line.dy() / line.length(), line.dx() / line.length());
      d.useFixedAngle = false;
      d.dimLine = MyVector(QPointF(mid.x() + normal.x() * offset, mid.y() + normal.y() * offset));
      value = line.length();
    }
    QGraphicsItem *item = m_ctx->entityFactory()->createDimension(d, pen);
    if (LinearDimensionItem *li = dynamic_cast<LinearDimensionItem *>(item))
      li->setGripsVisible(false);
    const QJsonObject r = placeItem(scene, item, layer);
    QJsonObject o;
    o.insert(QStringLiteral("ok"), r.value(QStringLiteral("ok")));
    o.insert(QStringLiteral("value"), qRound(value * 100.0) / 100.0);
    o.insert(QStringLiteral("overall"), s.overall);
    if (r.contains(QStringLiteral("entity")))
      o.insert(QStringLiteral("id"), r.value(QStringLiteral("entity")).toObject().value(QStringLiteral("id")));
    made.append(o);
  }
  if (m_ctx->undoStack())
    m_ctx->undoStack()->endMacro();

  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("createdCount"), made.size());
  result.insert(QStringLiteral("orientation"), orient);
  result.insert(QStringLiteral("layer"), layer->name());
  result.insert(QStringLiteral("layerCreated"), created);
  result.insert(QStringLiteral("dimensions"), made);
  return result;
}

// 원·호의 지름/반지름 치수.
//   대상: circleId(create_circle·get_entities 가 돌려준 id, 원 또는 호) 또는 center + radius(원으로 취급)
//   kind: diameter(지름, 원의 기본) | radius(반지름, 호의 기본)
//   치수선 위치: at([x,y]) 를 주면 그 점, 아니면 angle(도, 기본 45)과 inside(기본 false = 원 바깥쪽 지시선)
QJsonObject AiBridgeServer::toolCreateCircleDimension(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;

  QPointF center;
  double radius = 0.0;
  bool fullCircle = true;
  if (args.contains(QStringLiteral("circleId"))) {
    const int id = args.value(QStringLiteral("circleId")).toInt(-1);
    QGraphicsItem *found = nullptr;
    const QList<QGraphicsItem *> all = scene->items();
    for (int i = 0; i < all.size(); ++i) {
      const QVariant v = all.at(i)->data(kAiHandleDataKey);
      if (v.isValid() && v.toInt() == id) {
        found = all.at(i);
        break;
      }
    }
    if (!found)
      return fail(QStringLiteral("id %1 인 객체를 찾지 못했습니다. create_circle 응답의 entity.id 나 "
                                 "get_entities(type:\"Circle\") 로 확인하세요.")
                      .arg(id));
    if (CircleItem *c = dynamic_cast<CircleItem *>(found)) {
      center = c->getCircle().center.toPointF();
      radius = c->getCircle().radius;
    } else if (ArcItem *a = dynamic_cast<ArcItem *>(found)) {
      center = a->getArc().center.toPointF();
      radius = a->getArc().radius;
      fullCircle = false;
    } else {
      return fail(QStringLiteral("id %1 은 원이나 호가 아닙니다. 선·다각형 길이는 create_dimension "
                                 "을 쓰세요.")
                      .arg(id));
    }
  } else {
    if (!readPoint(args.value(QStringLiteral("center")), center))
      return fail(QStringLiteral("circleId 또는 center([x, y]) + radius 가 필요합니다. 예: "
                                 "{\"circleId\":12} 또는 {\"center\":[0,0],\"radius\":500}"));
    radius = args.value(QStringLiteral("radius")).toDouble(0.0);
  }
  if (radius <= 0.0)
    return fail(QStringLiteral("radius 는 0 보다 큰 숫자(mm)여야 합니다."));

  const QString kind = args.value(QStringLiteral("kind"))
                           .toString(fullCircle ? QStringLiteral("diameter")
                                                : QStringLiteral("radius"));
  if (kind != QLatin1String("diameter") && kind != QLatin1String("radius"))
    return fail(QStringLiteral("kind 는 diameter(지름) 또는 radius(반지름) 입니다."));
  const bool diametric = kind == QLatin1String("diameter");

  // 치수선이 놓일 점
  QPointF place;
  if (args.contains(QStringLiteral("at"))) {
    if (!readPoint(args.value(QStringLiteral("at")), place))
      return fail(QStringLiteral("at 은 [x, y] 형식이어야 합니다."));
    if (QLineF(center, place).length() < 1.0)
      return fail(QStringLiteral("at 이 원 중심과 같습니다. 중심에서 떨어진 점을 주거나 angle 을 "
                                 "쓰세요."));
  } else {
    const double angle = args.value(QStringLiteral("angle")).toDouble(45.0);
    const bool inside = args.value(QStringLiteral("inside")).toBool(false);
    const double rad = angle * M_PI / 180.0;
    const double gap = args.value(QStringLiteral("gap")).toDouble(qMax(radius * 0.5, 500.0));
    const double dist = inside ? radius * 0.5 : radius + gap;
    place = QPointF(center.x() + qCos(rad) * dist, center.y() + qSin(rad) * dist);
  }

  // 레이어: 지정값 > 치수 스타일의 치수선 레이어 > "DIM"(없으면 만든다)
  QString layerName = args.value(QStringLiteral("layer")).toString();
  if (layerName.isEmpty())
    layerName = scene->dimensionStyle().dimLineLayer;
  if (layerName.isEmpty())
    layerName = QStringLiteral("DIM");
  bool created = false;
  Layer *layer = ensureLayer(layerName, &created);
  if (!layer)
    return fail(QStringLiteral("치수 레이어를 정하지 못했습니다."));
  if (layer->isLayerLock())
    return fail(QStringLiteral("레이어 '%1' 는 잠겨 있습니다. 다른 레이어를 지정하세요.")
                    .arg(layer->name()));

  const DimensionStyle style = scene->dimensionStyle();
  MyDimension d{MyVector(center), MyVector(QPointF(center.x() + radius, center.y())),
                MyVector(place), QString()};
  d.dimensionType = diametric ? DimensionType::Diametric : DimensionType::Radial;
  d.isFullCircle = fullCircle;
  d.precision = style.precision;
  d.suppressTrailingZeros = style.suppressTrailingZeros;
  d.suppressTrailingZerosTol = style.suppressTrailingZerosTol;

  QGraphicsItem *item = m_ctx->entityFactory()->createDimension(d, penForLayer(layer));
  if (RadialDimensionItem *ri = dynamic_cast<RadialDimensionItem *>(item))
    ri->setGripsVisible(false);
  QJsonObject result = placeItem(scene, item, layer);
  if (!result.value(QStringLiteral("ok")).toBool())
    return result;
  result.insert(QStringLiteral("kind"), kind);
  result.insert(QStringLiteral("value"), qRound((diametric ? radius * 2.0 : radius) * 100.0) / 100.0);
  result.insert(QStringLiteral("layer"), layer->name());
  result.insert(QStringLiteral("layerCreated"), created);
  return result;
}

// ─────────────────────────────────────────────────────────────────────────────
// 치수선 탭 도구 구동 (run_dimension_tool / merge_dimensions / split_dimension),
// GD&T·데이텀 직접 생성, 속성 편집
// ─────────────────────────────────────────────────────────────────────────────

QGraphicsItem *AiBridgeServer::itemById(MyGraphicsScene *scene, int id) const {
  const QList<QGraphicsItem *> all = scene->items();
  for (int i = 0; i < all.size(); ++i) {
    const QVariant v = all.at(i)->data(kAiHandleDataKey);
    if (v.isValid() && v.toInt() == id)
      return all.at(i);
  }
  return nullptr;
}

// 객체의 도형 위에서 클릭했을 때 그 객체가 맞는 점을 찾는다 (도구의 객체 선택 단계용)
bool AiBridgeServer::pickPointOnItem(MyGraphicsScene *scene, QGraphicsItem *item,
                                     QPointF &out) const {
  CadItem *cad = dynamic_cast<CadItem *>(item);
  if (!cad)
    return false;
  const QPainterPath path = cad->geometryPath();
  if (path.isEmpty())
    return false;
  static const double fractions[] = {0.5,  0.35, 0.65, 0.2,  0.8, 0.1, 0.9,
                                     0.45, 0.55, 0.3,  0.7,  0.05, 0.95};
  const int count = int(sizeof(fractions) / sizeof(fractions[0]));
  // pass 0~1: 그 점의 맨 위 객체가 item 인 점(도구는 최상위 객체를 고른다), pass 2~4: item 이 겹쳐 있기만 해도 허용
  for (int pass = 0; pass < 5; ++pass) {
    for (int i = 0; i < count; ++i) {
      QPointF p = path.pointAtPercent(fractions[i]);
      if (pass == 1 || pass == 3)
        p = item->mapToScene(p);
      QList<QGraphicsItem *> hit;
      if (pass == 4)
        hit = scene->items(QRectF(p.x() - 1.0, p.y() - 1.0, 2.0, 2.0));
      else
        hit = scene->items(p);
      const bool topmostOnly = pass < 2;
      for (int j = 0; j < hit.size(); ++j) {
        if (!dynamic_cast<CadItem *>(hit.at(j)))
          continue;
        if (hit.at(j) == item) {
          out = p;
          return true;
        }
        if (topmostOnly)
          break;
      }
    }
  }
  return false;
}

// 치수선 탭의 클릭 구동 도구 이름 → 도구 객체
AbstractTool *AiBridgeServer::createDimensionTool(const QString &name) const {
  if (name == QLatin1String("dimlinear_hv"))
    return new DimLinearTool();
  if (name == QLatin1String("linearDim"))
    return new LinearDimensionTool();
  if (name == QLatin1String("radDim"))
    return new RadialDimensionTool();
  if (name == QLatin1String("angDim"))
    return new AngularDimensionTool();
  if (name == QLatin1String("dimangular"))
    return new AngularDimensionToolA();
  if (name == QLatin1String("dimbaseline"))
    return new BaselineDimensionTool();
  if (name == QLatin1String("dimcontinue"))
    return new ContinuedimensionTool();
  if (name == QLatin1String("autocontinuousdim"))
    return new AutoContinuousDimTool();
  if (name == QLatin1String("leader"))
    return new LeaderTool();
  if (name == QLatin1String("holecallout"))
    return new HoleCalloutTool();
  if (name == QLatin1String("halfdim"))
    return new HalfDimensionTool();
  if (name == QLatin1String("areadim"))
    return new AreaDimensionTool();
  if (name == QLatin1String("dimlea"))
    return new DimLeaderTool();
  if (name == QLatin1String("dimMoveText"))
    return new DimMoveTextTool();
  if (name == QLatin1String("dimMerge"))
    return new DimMergeTool();
  if (name == QLatin1String("dimSplit"))
    return new DimSplitTool();
  return nullptr;
}

// steps 를 도구가 바로 실행할 수 있는 형태로 정리한다: pick(객체 id) → click(점)
bool AiBridgeServer::normalizeSteps(MyGraphicsScene *scene, const QJsonArray &in,
                                    QJsonArray &out, QString &error) {
  if (in.isEmpty()) {
    error = QStringLiteral("steps 가 비어 있습니다. 예: [{\"click\":[0,0]},{\"click\":[1000,0]},"
                           "{\"click\":[500,-600]}]");
    return false;
  }
  for (int i = 0; i < in.size(); ++i) {
    const QJsonObject s = in.at(i).toObject();
    const QString button = s.value(QStringLiteral("button")).toString(QStringLiteral("left"));
    if (button != QLatin1String("left") && button != QLatin1String("right")) {
      error = QStringLiteral("steps[%1].button 은 left 또는 right 입니다.").arg(i);
      return false;
    }
    QJsonObject n;
    n.insert(QStringLiteral("button"), button);
    if (s.contains(QStringLiteral("pick"))) {
      const int id = s.value(QStringLiteral("pick")).toInt(-1);
      QGraphicsItem *item = itemById(scene, id);
      if (!item) {
        error = QStringLiteral("steps[%1]: id %2 인 객체를 찾지 못했습니다. get_entities 로 id 를 "
                               "확인하세요.")
                    .arg(i)
                    .arg(id);
        return false;
      }
      QPointF p;
      if (!pickPointOnItem(scene, item, p)) {
        error = QStringLiteral("steps[%1]: id %2 객체 위에서 클릭할 점을 찾지 못했습니다(다른 객체에 "
                               "가려졌을 수 있음). click 으로 직접 점을 주세요.")
                    .arg(i)
                    .arg(id);
        return false;
      }
      n.insert(QStringLiteral("click"), QJsonArray{p.x(), p.y()});
    } else if (s.contains(QStringLiteral("click")) || s.contains(QStringLiteral("move"))) {
      const QString key = s.contains(QStringLiteral("click")) ? QStringLiteral("click")
                                                              : QStringLiteral("move");
      QPointF p;
      if (!readPoint(s.value(key), p)) {
        error = QStringLiteral("steps[%1].%2 는 [x, y] 형식이어야 합니다.").arg(i).arg(key);
        return false;
      }
      n.insert(key, QJsonArray{p.x(), p.y()});
    } else if (s.contains(QStringLiteral("command"))) {
      n.insert(QStringLiteral("command"), s.value(QStringLiteral("command")).toString());
    } else {
      error = QStringLiteral("steps[%1] 은 click([x,y]), pick(객체 id), move([x,y]), "
                             "command(문자) 중 하나를 가져야 합니다.")
                  .arg(i);
      return false;
    }
    out.append(n);
  }
  return true;
}

// 도구를 시작해 steps 를 순서대로 주입한다. 만들어진 객체·지워진 객체·실행 취소 단계 수로 결과를 보고한다.
QJsonObject AiBridgeServer::driveTool(MyGraphicsScene *scene, AbstractTool *rawTool,
                                      const QJsonArray &steps, const QString &label) {
  const QSet<QGraphicsItem *> before = snapshotItems(scene);
  QSet<QGraphicsItem *> beforeCad;
  QHash<QGraphicsItem *, int> knownIds;
  for (QSet<QGraphicsItem *>::const_iterator it = before.constBegin(); it != before.constEnd();
       ++it) {
    if (!dynamic_cast<CadItem *>(*it))
      continue;
    beforeCad.insert(*it);
    const QVariant v = (*it)->data(kAiHandleDataKey);
    if (v.isValid())
      knownIds.insert(*it, v.toInt());
  }
  const int undoBefore = m_ctx->undoStack() ? m_ctx->undoStack()->index() : 0;

  QString stepError;
  int done = 0;
  {
    SnapSuspender guard(m_ctx->snapManager());
    QPointer<AbstractTool> tool(rawTool);
    m_ctx->startTool(rawTool);
    for (int i = 0; i < steps.size(); ++i) {
      if (tool.isNull()) {
        stepError = QStringLiteral("도구가 steps[%1] 전에 스스로 종료되었습니다(보통 앞 단계에서 "
                                   "작업이 끝났거나 취소된 경우).")
                        .arg(i);
        break;
      }
      const QJsonObject s = steps.at(i).toObject();
      if (s.contains(QStringLiteral("command"))) {
        tool->processCommand(s.value(QStringLiteral("command")).toString());
      } else {
        const QString key = s.contains(QStringLiteral("click")) ? QStringLiteral("click")
                                                                : QStringLiteral("move");
        QPointF p;
        readPoint(s.value(key), p);
        const Qt::MouseButton button =
            s.value(QStringLiteral("button")).toString() == QLatin1String("right")
                ? Qt::RightButton
                : Qt::LeftButton;
        tool->mouseMove(p);
        if (key == QLatin1String("click") && !tool.isNull()) {
          tool->mousePress(p, button);
          if (!tool.isNull())
            tool->mouseRelease(p, button);
        }
      }
      ++done;
    }
    m_ctx->finishCurrentTool();
  }

  const QSet<QGraphicsItem *> after = snapshotItems(scene);
  int removedCount = 0;
  QJsonArray removedIds;
  for (QSet<QGraphicsItem *>::const_iterator it = beforeCad.constBegin();
       it != beforeCad.constEnd(); ++it) {
    if (after.contains(*it))
      continue;
    ++removedCount;
    if (knownIds.contains(*it))
      removedIds.append(knownIds.value(*it));
  }
  const int undoSteps = (m_ctx->undoStack() ? m_ctx->undoStack()->index() : 0) - undoBefore;
  QJsonObject created = newItemsResult(scene, before, QString());
  const bool createdAny = created.value(QStringLiteral("ok")).toBool();

  if (!createdAny && removedCount == 0 && undoSteps <= 0) {
    return fail(QStringLiteral("도구 '%1' 가 아무것도 만들거나 바꾸지 않았습니다(실행한 단계 %2/%3). %4"
                               "도구별 클릭 순서(INSTRUCTIONS 의 [치수선 탭 도구])와 점 위치를 확인하고, "
                               "객체를 고르는 단계는 pick(id)으로 주세요.")
                    .arg(label)
                    .arg(done)
                    .arg(steps.size())
                    .arg(stepError.isEmpty() ? QString() : stepError + QStringLiteral(" ")));
  }

  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("tool"), label);
  result.insert(QStringLiteral("stepsDone"), done);
  result.insert(QStringLiteral("undoSteps"), undoSteps);
  if (createdAny) {
    result.insert(QStringLiteral("createdCount"), created.value(QStringLiteral("createdCount")));
    result.insert(QStringLiteral("countByLayer"), created.value(QStringLiteral("countByLayer")));
    result.insert(QStringLiteral("entities"), created.value(QStringLiteral("entities")));
  } else {
    result.insert(QStringLiteral("createdCount"), 0);
  }
  result.insert(QStringLiteral("removedCount"), removedCount);
  if (!removedIds.isEmpty())
    result.insert(QStringLiteral("removedIds"), removedIds);
  if (!stepError.isEmpty())
    result.insert(QStringLiteral("warning"), stepError);
  if (!createdAny && removedCount == 0)
    result.insert(QStringLiteral("note"),
                  QStringLiteral("새 객체 없이 기존 객체만 바뀌었습니다. screenshot 으로 확인하세요."));
  return result;
}

// 치수선 탭의 클릭 구동 도구 하나를 실행한다
QJsonObject AiBridgeServer::toolRunDimensionTool(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  const QString name = args.value(QStringLiteral("tool")).toString();
  AbstractTool *tool = createDimensionTool(name);
  if (!tool)
    return fail(QStringLiteral("tool '%1' 은 지원하지 않습니다. 사용 가능: dimlinear_hv, linearDim, "
                               "radDim, angDim, dimangular, dimbaseline, dimcontinue, "
                               "autocontinuousdim, leader, holecallout, halfdim, areadim, dimlea, "
                               "dimMoveText, dimMerge, dimSplit")
                    .arg(name));
  QJsonArray steps;
  QString error;
  if (!normalizeSteps(scene, args.value(QStringLiteral("steps")).toArray(), steps, error)) {
    delete tool;
    return fail(error);
  }
  return driveTool(scene, tool, steps, name);
}

// 치수병합: 선형 치수 2개를 하나로(merge), 또는 여러 개를 감싸는 토탈 치수 추가(total)
QJsonObject AiBridgeServer::toolMergeDimensions(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  const QString mode = args.value(QStringLiteral("mode")).toString(QStringLiteral("merge"));
  if (mode != QLatin1String("merge") && mode != QLatin1String("total"))
    return fail(QStringLiteral("mode 는 merge(2개를 1개로 합침, 기본) 또는 total(여러 치수를 "
                               "감싸는 전체 치수 추가, 기존 치수 유지) 입니다."));
  const QJsonArray ids = args.value(QStringLiteral("ids")).toArray();
  if (ids.size() < 2)
    return fail(QStringLiteral("ids 에 치수 id 가 2개 이상 필요합니다. 예: {\"ids\":[5,6]}"));
  if (mode == QLatin1String("merge") && ids.size() != 2)
    return fail(QStringLiteral("merge 는 정확히 2개의 치수만 합칠 수 있습니다. 여러 개의 전체 치수는 "
                               "mode:\"total\" 을 쓰세요."));

  QJsonArray steps;
  for (int i = 0; i < ids.size(); ++i) {
    const int id = ids.at(i).toInt(-1);
    QGraphicsItem *item = itemById(scene, id);
    if (!item)
      return fail(QStringLiteral("ids[%1]: id %2 인 객체를 찾지 못했습니다.").arg(i).arg(id));
    if (!dynamic_cast<LinearDimensionItem *>(item))
      return fail(QStringLiteral("ids[%1]: id %2 는 선형 치수(수평/수직/정렬)가 아닙니다. 치수 "
                                 "병합은 선형 치수만 됩니다.")
                      .arg(i)
                      .arg(id));
    QPointF p;
    if (!pickPointOnItem(scene, item, p))
      return fail(QStringLiteral("ids[%1]: id %2 치수 위에서 클릭할 점을 찾지 못했습니다.")
                      .arg(i)
                      .arg(id));
    QJsonObject s;
    s.insert(QStringLiteral("click"), QJsonArray{p.x(), p.y()});
    s.insert(QStringLiteral("button"), QStringLiteral("left"));
    steps.append(s);
  }
  QJsonObject cmd;
  cmd.insert(QStringLiteral("command"),
             mode == QLatin1String("total") ? QStringLiteral("n") : QString());
  steps.append(cmd);
  return driveTool(scene, new DimMergeTool(), steps,
                   mode == QLatin1String("total") ? QStringLiteral("dimMerge(total)")
                                                  : QStringLiteral("dimMerge"));
}

// 치수분리: 선형 치수 하나를 points 위치에서 여러 치수로 쪼갠다 (keepOriginal 이면 원래 치수를 남기고 안쪽에 추가)
QJsonObject AiBridgeServer::toolSplitDimension(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  const int id = args.value(QStringLiteral("id")).toInt(-1);
  QGraphicsItem *item = itemById(scene, id);
  if (!item)
    return fail(QStringLiteral("id %1 인 객체를 찾지 못했습니다. get_entities 로 id 를 확인하세요.")
                    .arg(id));
  LinearDimensionItem *li = dynamic_cast<LinearDimensionItem *>(item);
  const MyDimension *d = li ? dynamic_cast<const MyDimension *>(li->getEntityData()) : nullptr;
  if (!d)
    return fail(QStringLiteral("id %1 는 선형 치수(수평/수직/정렬)가 아닙니다. 치수분리는 선형 "
                               "치수만 됩니다.")
                    .arg(id));

  const QJsonArray pts = args.value(QStringLiteral("points")).toArray();
  if (pts.isEmpty())
    return fail(QStringLiteral("points 에 나눌 위치(치수보조선이 놓일 점 [x,y])가 1개 이상 필요합니다."));

  MyVector dir;
  if (!DimMergeTool::dimDirection(d, dir))
    return fail(QStringLiteral("이 치수의 방향을 알 수 없습니다(두 점이 같음)."));
  if (MyMath::dotProduct(d->end - d->start, dir) < 0)
    dir = dir * -1.0;
  double tStart = MyMath::dotProduct(d->start, dir);
  double tEnd = MyMath::dotProduct(d->end, dir);
  if (tEnd < tStart)
    std::swap(tStart, tEnd);

  QPointF pick;
  if (!pickPointOnItem(scene, item, pick))
    return fail(QStringLiteral("id %1 치수 위에서 클릭할 점을 찾지 못했습니다.").arg(id));

  QJsonArray steps;
  QJsonObject first;
  first.insert(QStringLiteral("click"), QJsonArray{pick.x(), pick.y()});
  first.insert(QStringLiteral("button"), QStringLiteral("left"));
  steps.append(first);
  if (args.value(QStringLiteral("keepOriginal")).toBool(false)) {
    QJsonObject n;
    n.insert(QStringLiteral("command"), QStringLiteral("n"));
    steps.append(n);
  }
  QList<double> seen;
  for (int i = 0; i < pts.size(); ++i) {
    QPointF p;
    if (!readPoint(pts.at(i), p))
      return fail(QStringLiteral("points[%1] 이 [x, y] 형식이 아닙니다.").arg(i));
    const double t = MyMath::dotProduct(MyVector(p), dir);
    if (t <= tStart + 1e-3 || t >= tEnd - 1e-3)
      return fail(QStringLiteral("points[%1] 이 치수 범위 밖입니다. 이 치수는 치수 방향으로 %2 ~ %3 "
                                 "구간이며 나눌 점은 그 안쪽(양 끝 제외)이어야 합니다.")
                      .arg(i)
                      .arg(tStart)
                      .arg(tEnd));
    for (int j = 0; j < seen.size(); ++j)
      if (qAbs(seen.at(j) - t) < 1e-3)
        return fail(QStringLiteral("points[%1] 이 앞의 점과 같은 위치입니다.").arg(i));
    seen.append(t);
    QJsonObject s;
    s.insert(QStringLiteral("click"), QJsonArray{p.x(), p.y()});
    s.insert(QStringLiteral("button"), QStringLiteral("left"));
    steps.append(s);
  }
  QJsonObject fin;
  fin.insert(QStringLiteral("click"), QJsonArray{pick.x(), pick.y()});
  fin.insert(QStringLiteral("button"), QStringLiteral("right"));
  steps.append(fin);
  return driveTool(scene, new DimSplitTool(), steps, QStringLiteral("dimSplit"));
}

namespace {
// GD&T 기호 이름(대소문자 무시, 영문 enum 이름) 또는 0~13 번호
bool parseGdtSymbol(const QJsonValue &v, GdtSymbol &out) {
  static const char *names[] = {"straightness",  "flatness",     "circularity",
                                "cylindricity",  "lineprofile",  "surfaceprofile",
                                "parallelism",   "perpendicularity", "angularity",
                                "position",      "concentricity", "symmetry",
                                "circularrunout", "totalrunout"};
  const int count = int(sizeof(names) / sizeof(names[0]));
  if (v.isDouble()) {
    const int n = v.toInt(-1);
    if (n < 0 || n >= count)
      return false;
    out = static_cast<GdtSymbol>(n);
    return true;
  }
  const QString s = v.toString().trimmed().toLower();
  for (int i = 0; i < count; ++i) {
    if (s == QLatin1String(names[i])) {
      out = static_cast<GdtSymbol>(i);
      return true;
    }
  }
  return false;
}
const char *kGdtSymbolHelp =
    "symbol 은 Straightness(직진도), Flatness(평면도), Circularity(진원도), Cylindricity(원통도), "
    "LineProfile(선의 윤곽도), SurfaceProfile(면의 윤곽도), Parallelism(평행도), "
    "Perpendicularity(직각도), Angularity(경사도), Position(위치도), Concentricity(동축도), "
    "Symmetry(대칭도), CircularRunout(원주 흔들림), TotalRunout(전체 흔들림) 중 하나(또는 0~13).";
} // namespace

// 치수 레이어: 지정값 > 치수 스타일의 치수선 레이어 > DIM
Layer *AiBridgeServer::resolveDimensionLayer(MyGraphicsScene *scene, const QJsonObject &args,
                                             bool *created, QJsonObject &err) {
  QString layerName = args.value(QStringLiteral("layer")).toString();
  if (layerName.isEmpty())
    layerName = scene->dimensionStyle().dimLineLayer;
  if (layerName.isEmpty())
    layerName = QStringLiteral("DIM");
  Layer *layer = ensureLayer(layerName, created);
  if (!layer) {
    err = fail(QStringLiteral("치수 레이어를 정하지 못했습니다."));
    return nullptr;
  }
  if (layer->isLayerLock()) {
    err = fail(QStringLiteral("레이어 '%1' 는 잠겨 있습니다. 다른 레이어를 지정하세요.")
                   .arg(layer->name()));
    return nullptr;
  }
  return layer;
}

// 기하공차(GD&T) 프레임을 창 없이 만든다. points(2점 이상) 이면 지시선 포함, at 이면 프레임만.
QJsonObject AiBridgeServer::toolCreateGdt(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;

  GdtData data;
  if (!parseGdtSymbol(args.value(QStringLiteral("symbol")), data.symbol))
    return fail(QString::fromUtf8(kGdtSymbolHelp));
  data.toleranceValue = args.value(QStringLiteral("tolerance")).toString();
  data.hasDiameter = args.value(QStringLiteral("diameter")).toBool(false);
  const QJsonArray datums = args.value(QStringLiteral("datums")).toArray();
  if (datums.size() > 3)
    return fail(QStringLiteral("datums 는 최대 3개(A, B, C)입니다."));
  for (int i = 0; i < datums.size(); ++i)
    data.datumRefs.append(datums.at(i).toString());
  data.textHeight = args.value(QStringLiteral("textHeight"))
                        .toDouble(scene->dimensionStyle().textSize);
  if (data.textHeight <= 0.0)
    return fail(QStringLiteral("textHeight 는 0 보다 커야 합니다."));

  if (args.contains(QStringLiteral("points"))) {
    const QJsonArray arr = args.value(QStringLiteral("points")).toArray();
    if (arr.size() < 2)
      return fail(QStringLiteral("points(지시선 꼭짓점)는 2점 이상이어야 합니다. 마지막 점에 프레임이 "
                                 "붙습니다. 지시선 없이 프레임만 놓으려면 at 을 쓰세요."));
    for (int i = 0; i < arr.size(); ++i) {
      QPointF p;
      if (!readPoint(arr.at(i), p))
        return fail(QStringLiteral("points[%1] 이 [x, y] 형식이 아닙니다.").arg(i));
      data.leaderPoints.append(MyVector(p));
    }
    data.useLeader = true;
    data.position = data.leaderPoints.last();
    const MyVector dir = data.leaderPoints.last() - data.leaderPoints.at(data.leaderPoints.size() - 2);
    data.rotation = qRadiansToDegrees(qAtan2(dir.y, dir.x));
  } else {
    QPointF at;
    if (!readPoint(args.value(QStringLiteral("at")), at))
      return fail(QStringLiteral("at([x, y], 프레임 왼쪽 중앙) 또는 points(지시선 꼭짓점 목록)가 필요합니다. "
                                 "예: {\"symbol\":\"Position\",\"tolerance\":\"0.05\",\"diameter\":true,"
                                 "\"datums\":[\"A\",\"B\"],\"at\":[1000,500]}"));
    data.useLeader = false;
    data.position = MyVector(at);
    data.rotation = 0.0;
  }

  bool created = false;
  Layer *layer = resolveDimensionLayer(scene, args, &created, err);
  if (!layer)
    return err;
  QGraphicsItem *item = m_ctx->entityFactory()->createGdt(data, penForLayer(layer));
  QJsonObject result = placeItem(scene, item, layer);
  if (result.value(QStringLiteral("ok")).toBool()) {
    result.insert(QStringLiteral("layer"), layer->name());
    result.insert(QStringLiteral("layerCreated"), created);
  }
  return result;
}

// 데이텀 기호(삼각형 + 문자 박스)를 창 없이 만든다
QJsonObject AiBridgeServer::toolCreateDatum(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;

  DatumData data;
  data.text = args.value(QStringLiteral("text")).toString().trimmed();
  if (data.text.isEmpty())
    return fail(QStringLiteral("text(데이텀 문자, 예: A)가 필요합니다."));
  QPointF start;
  QPointF end;
  if (!readPoint(args.value(QStringLiteral("start")), start) ||
      !readPoint(args.value(QStringLiteral("end")), end))
    return fail(QStringLiteral("start(삼각형이 붙는 점)와 end(문자 박스 중심) 는 [x, y] 형식이어야 "
                               "합니다. 예: {\"text\":\"A\",\"start\":[0,0],\"end\":[0,-800]}"));
  if (QLineF(start, end).length() < 1.0)
    return fail(QStringLiteral("start 와 end 가 같은 점입니다."));
  data.startPoint = MyVector(start);
  data.endPoint = MyVector(end);
  data.textHeight = args.value(QStringLiteral("textHeight"))
                        .toDouble(scene->dimensionStyle().textSize);
  if (data.textHeight <= 0.0)
    return fail(QStringLiteral("textHeight 는 0 보다 커야 합니다."));

  bool created = false;
  Layer *layer = resolveDimensionLayer(scene, args, &created, err);
  if (!layer)
    return err;
  QGraphicsItem *item = m_ctx->entityFactory()->createDatum(data, penForLayer(layer));
  QJsonObject result = placeItem(scene, item, layer);
  if (result.value(QStringLiteral("ok")).toBool()) {
    result.insert(QStringLiteral("layer"), layer->name());
    result.insert(QStringLiteral("layerCreated"), created);
  }
  return result;
}

// 기하공차/데이텀 편집(기하편집 도구의 창 없는 버전): 바꿀 값만 주면 나머지는 유지하고 객체를 교체한다
QJsonObject AiBridgeServer::toolEditGdt(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  const int id = args.value(QStringLiteral("id")).toInt(-1);
  QGraphicsItem *item = itemById(scene, id);
  if (!item)
    return fail(QStringLiteral("id %1 인 객체를 찾지 못했습니다. get_entities(type:\"Gdt\") 로 확인하세요.")
                    .arg(id));

  CadItem *newItem = nullptr;
  if (GdtItem *g = dynamic_cast<GdtItem *>(item)) {
    GdtData data = g->gdtData();
    if (args.contains(QStringLiteral("symbol")) &&
        !parseGdtSymbol(args.value(QStringLiteral("symbol")), data.symbol))
      return fail(QString::fromUtf8(kGdtSymbolHelp));
    if (args.contains(QStringLiteral("tolerance")))
      data.toleranceValue = args.value(QStringLiteral("tolerance")).toString();
    if (args.contains(QStringLiteral("diameter")))
      data.hasDiameter = args.value(QStringLiteral("diameter")).toBool();
    if (args.contains(QStringLiteral("datums"))) {
      const QJsonArray datums = args.value(QStringLiteral("datums")).toArray();
      if (datums.size() > 3)
        return fail(QStringLiteral("datums 는 최대 3개(A, B, C)입니다."));
      data.datumRefs.clear();
      for (int i = 0; i < datums.size(); ++i)
        data.datumRefs.append(datums.at(i).toString());
    }
    if (args.contains(QStringLiteral("textHeight")))
      data.textHeight = args.value(QStringLiteral("textHeight")).toDouble(data.textHeight);
    newItem = new GdtItem(data);
  } else if (DatumItem *dt = dynamic_cast<DatumItem *>(item)) {
    DatumData data = dt->datumData();
    if (args.contains(QStringLiteral("text")))
      data.text = args.value(QStringLiteral("text")).toString();
    if (args.contains(QStringLiteral("textHeight")))
      data.textHeight = args.value(QStringLiteral("textHeight")).toDouble(data.textHeight);
    newItem = new DatumItem(data);
  } else {
    return fail(QStringLiteral("id %1 는 기하공차 프레임이나 데이텀이 아닙니다.").arg(id));
  }
  CadItem *oldCad = dynamic_cast<CadItem *>(item);
  newItem->setLayerName(oldCad->layerName());
  newItem->copyColorFrom(oldCad); newItem->setPen(oldCad->pen());
  newItem->setParentItem(item->parentItem());

  if (m_ctx->undoStack()) {
    m_ctx->undoStack()->beginMacro(QStringLiteral("AI: edit_gdt"));
    m_ctx->undoStack()->push(new RemoveEntityCommand(scene, item));
    m_ctx->undoStack()->push(new AddEntityCommand(scene, newItem));
    m_ctx->undoStack()->endMacro();
  } else {
    scene->removeItem(item);
    delete item;
    scene->addItem(newItem);
  }
  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("replacedId"), id);
  result.insert(QStringLiteral("entity"), describeItem(newItem));
  return result;
}

// 객체 속성 편집(치수 문자·공차 등, 치수편집 도구의 창 없는 버전). 키는 get_entities 의 props 이름.
// ERASE 명령과 같은 경로: 객체 지우기(undo 한 단계) + 투상도·돌출·배치 연동(syncAfterErase). ids = get_entities 의 id
// 부품 기록 읽기: type(예 MechExtrude)·name 으로 거름. 속성 값은 문자열로 (길면 maxLen 까지 자름)
//   resolve=true 면 판·돌출의 풀이 결과(고리 점 수·Z 범위·역할)도 함께
QJsonObject AiBridgeServer::toolGetRecords(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  const QString type = args.value(QStringLiteral("type")).toString();
  const QString name = args.value(QStringLiteral("name")).toString();
  const int maxLen = args.value(QStringLiteral("maxLen")).toInt(400);
  const bool doResolve = args.value(QStringLiteral("resolve")).toBool(false);
  QJsonArray out;
  const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
  for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
    if (!type.isEmpty() && it.value().type != type)
      continue;
    if (!name.isEmpty() && !it.value().name.contains(name))
      continue;
    QJsonObject r;
    r.insert(QStringLiteral("uuid"), it.key());
    r.insert(QStringLiteral("type"), it.value().type);
    r.insert(QStringLiteral("name"), it.value().name);
    QJsonObject props;
    for (QMap<QString, QVariant>::const_iterator p = it.value().props.constBegin(); p != it.value().props.constEnd(); ++p) {
      QString v = p.value().toString();
      if (v.size() > maxLen)
        v = v.left(maxLen) + QStringLiteral("…(%1)").arg(v.size());
      props.insert(p.key(), v);
    }
    r.insert(QStringLiteral("props"), props);
    if (doResolve && it.value().type == QLatin1String("MechExtrude")) {
      ExtrudeInfo ei;
      if (ExtrudeFeature::resolve(scene, it.key(), ei)) {
        QJsonArray rings;
        for (int k = 0; k < ei.rings.size(); ++k)
          rings.append(ei.rings.at(k).size());
        r.insert(QStringLiteral("ringPoints"), rings);
        r.insert(QStringLiteral("x0"), ei.x0);
        r.insert(QStringLiteral("x1"), ei.x1);
        r.insert(QStringLiteral("boolRole"), ei.boolRole);
      }
      // 지금 도면에서 다시 찾은 공간(고른 점)과 currentArea 의 고리 점 수 — 저장 모양과 비교 (점검용)
      const QMap<QString, QVariant> &pp = it.value().props;
      if (pp.value(QStringLiteral("Standalone")).toBool()) {
        const QJsonArray b = QJsonDocument::fromJson(pp.value(QStringLiteral("Box")).toString().toUtf8()).array();
        const QRectF box(b.at(0).toDouble(), b.at(1).toDouble(), b.at(2).toDouble(), b.at(3).toDouble());
        QList<QPointF> picks;
        const QJsonArray pj = QJsonDocument::fromJson(pp.value(QStringLiteral("Picks")).toString().toUtf8()).array();
        for (int k = 0; k < pj.size(); ++k)
          picks << QPointF(pj.at(k).toArray().at(0).toDouble(), pj.at(k).toArray().at(1).toDouble());
        const QPainterPath found = RevolveProfile::areaRegion(scene, box, picks, true, true, true, QStringList(), true);
        QJsonArray fa, ca;
        const QList<QPolygonF> fp = found.toSubpathPolygons();
        for (int k = 0; k < fp.size(); ++k)
          fa.append(fp.at(k).size());
        const QList<QPolygonF> cp = ExtrudeFeature::currentArea(scene, it.key()).toSubpathPolygons();
        for (int k = 0; k < cp.size(); ++k)
          ca.append(cp.at(k).size());
        r.insert(QStringLiteral("foundPoints"), fa);
        if (args.value(QStringLiteral("rings")).toBool(false)) {
          QJsonArray fr;                                // 다시 찾은 공간의 고리 좌표 (점검용)
          for (int k = 0; k < fp.size(); ++k) {
            QJsonArray ring;
            for (int q = 0; q < fp.at(k).size(); ++q)
              ring.append(QJsonArray{fp.at(k).at(q).x(), fp.at(k).at(q).y()});
            fr.append(ring);
          }
          r.insert(QStringLiteral("foundRings"), fr);
        }
        r.insert(QStringLiteral("currentAreaPoints"), ca);
        r.insert(QStringLiteral("repickWhy"), ExtrudeFeature::lastRepickWhy());
      }
    }
    out.append(r);
  }
  QJsonObject res;
  res.insert(QStringLiteral("ok"), true);
  res.insert(QStringLiteral("records"), out);
  return res;
}

// 부품 기록 지우기: uuids(앞부분만 줘도 됨)의 MechExtrude 기록을 투상도 선·붙은 돌기·R 과 함께 (ExtrudeTargets::removeRecord)
QJsonObject AiBridgeServer::toolDeleteRecords(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  const QJsonArray want = args.value(QStringLiteral("uuids")).toArray();
  QStringList ids;
  const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
  for (int i = 0; i < want.size(); ++i) {
    const QString w = want.at(i).toString();
    if (w.size() < 6)
      continue;
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it)
      if (it.key().startsWith(w) && it.value().type == QLatin1String("MechExtrude") && !ids.contains(it.key()))
        ids << it.key();
  }
  if (ids.isEmpty())
    return fail(QStringLiteral("uuids 에 맞는 기록이 없습니다 (앞 6자 이상)."));
  QJsonArray names;
  if (m_ctx->undoStack())
    m_ctx->undoStack()->beginMacro(QStringLiteral("AI: delete_records"));
  for (int i = 0; i < ids.size(); ++i) {
    if (!scene->symbolRegistry()->hasSymbol(ids.at(i)))
      continue;
    names.append(scene->symbolRegistry()->symbolInfo(ids.at(i)).name);
    ExtrudeTargets::removeRecord(m_ctx, scene, ids.at(i));
  }
  if (m_ctx->undoStack())
    m_ctx->undoStack()->endMacro();
  QJsonObject res;
  res.insert(QStringLiteral("ok"), true);
  res.insert(QStringLiteral("deleted"), names);
  return res;
}

QJsonObject AiBridgeServer::toolEraseEntities(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  const QJsonArray ids = args.value(QStringLiteral("ids")).toArray();
  QList<QGraphicsItem *> gone;
  for (int i = 0; i < ids.size(); ++i) {
    QGraphicsItem *item = itemById(scene, ids.at(i).toInt(-1));
    if (item && dynamic_cast<CadItem *>(item) && !gone.contains(item))
      gone << item;
  }
  if (gone.isEmpty())
    return fail(QStringLiteral("ids 에 지울 객체가 없습니다. get_entities 로 id 를 확인하세요."));
  QElapsedTimer timer;
  timer.start();
  const QSet<QString> touched = ProjectionView::viewIdsOf(gone);
  if (m_ctx->undoStack()) {
    m_ctx->undoStack()->beginMacro(QStringLiteral("AI: erase_entities"));
    ProjectionView::guardFrontSection(m_ctx->undoStack(), scene);
    for (int i = 0; i < gone.size(); ++i)
      m_ctx->undoStack()->push(new RemoveEntityCommand(scene, gone.at(i)));
  }
  const qint64 tRemove = timer.restart();
  ProjectionView::syncAfterErase(m_ctx, scene, touched);
  const qint64 tSync = timer.restart();
  if (m_ctx->undoStack())
    m_ctx->undoStack()->endMacro();
  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("erased"), gone.size());
  result.insert(QStringLiteral("removeMs"), double(tRemove));
  result.insert(QStringLiteral("syncMs"), double(tSync));
  result.insert(QStringLiteral("finishMs"), double(timer.elapsed()));
  return result;
}

QJsonObject AiBridgeServer::toolEditEntity(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  const int id = args.value(QStringLiteral("id")).toInt(-1);
  QGraphicsItem *item = itemById(scene, id);
  CadItem *cad = item ? dynamic_cast<CadItem *>(item) : nullptr;
  if (!cad)
    return fail(QStringLiteral("id %1 인 객체를 찾지 못했습니다. get_entities 로 id 를 확인하세요.")
                    .arg(id));
  const QJsonObject props = args.value(QStringLiteral("properties")).toObject();
  if (props.isEmpty())
    return fail(QStringLiteral("properties 에 바꿀 속성이 필요합니다. 예: {\"id\":3,\"properties\":"
                               "{\"Prefix\":\"약 \",\"TolType\":1,\"TolUpper\":0.1,\"TolLower\":-0.1}}"));

  const QMap<QString, QVariant> current = cad->getProperties();
  QStringList keys = props.keys();
  for (int i = 0; i < keys.size(); ++i) {
    if (!current.contains(keys.at(i))) {
      QStringList valid = current.keys();
      return fail(QStringLiteral("이 객체에 속성 '%1' 이 없습니다. 사용 가능: %2")
                      .arg(keys.at(i), valid.join(QStringLiteral(", "))));
    }
  }

  if (m_ctx->undoStack())
    m_ctx->undoStack()->beginMacro(QStringLiteral("AI: edit_entity"));
  for (int i = 0; i < keys.size(); ++i) {
    const QString key = keys.at(i);
    const QVariant oldValue = current.value(key);
    const QJsonValue jv = props.value(key);
    QVariant newValue;
    switch (oldValue.typeId()) {
    case QMetaType::Int:
      newValue = jv.toInt();
      break;
    case QMetaType::Double:
      newValue = jv.toDouble();
      break;
    case QMetaType::Bool:
      newValue = jv.toBool();
      break;
    case QMetaType::QString:
      newValue = jv.isString() ? jv.toString() : jv.toVariant().toString();
      break;
    default:
      newValue = jv.toVariant();
      break;
    }
    if (m_ctx->undoStack())
      m_ctx->undoStack()->push(new ChangePropertyCommand(cad, key, oldValue, newValue));
    else
      cad->setProperty(key, newValue);
  }
  // 구멍이면 그 부품의 다른 투상도(단면 정면·평면도 숨은선 등)도 다시 그림 — 속성창 편집과 같은 경로 (2026-12-08)
  if (HoleItem *hole = dynamic_cast<HoleItem *>(cad)) {
    QRectF area = hole->sceneBoundingRect();
    const QList<HoleItem *> mates = HoleSymLink::partners(hole);
    for (int m = 0; m < mates.size(); ++m)
      if (mates.at(m) && mates.at(m)->scene())
        area = area.united(mates.at(m)->sceneBoundingRect());
    ProjectionView::syncHoleLinks(m_ctx, scene, area);
  }
  if (m_ctx->undoStack())
    m_ctx->undoStack()->endMacro();

  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("changed"), QJsonArray::fromStringList(keys));
  result.insert(QStringLiteral("entity"), describeItem(item));
  return result;
}


// 치수 스타일(치수설정 창의 값) 조회/변경. style 을 생략하면 현재 값만 돌려준다.
//   값은 도면 축척 1:1 기준 mm 이며 문자·화살표 실제 크기는 dimScale/도면 축척에 비례한다.
QJsonObject AiBridgeServer::toolDimensionStyle(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  const DimensionStyle oldStyle = scene->dimensionStyle();
  QJsonObject cur = oldStyle.toJson();
  const QJsonObject change = args.value(QStringLiteral("style")).toObject();

  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  if (change.isEmpty()) {
    result.insert(QStringLiteral("style"), cur);
    result.insert(QStringLiteral("note"),
                  QStringLiteral("바꾸려면 style 에 바꿀 항목만 주세요. 예: {\"style\":{\"textSize\":3,"
                                 "\"precision\":0}}"));
    return result;
  }

  static const char *arrowNames[] = {"filled", "open", "filledcircle", "opencircle",
                                     "doublecircle", "hollow"};
  QStringList keys = change.keys();
  for (int i = 0; i < keys.size(); ++i) {
    const QString key = keys.at(i);
    if (!cur.contains(key))
      return fail(QStringLiteral("알 수 없는 스타일 항목 '%1'. 사용 가능: %2")
                      .arg(key, cur.keys().join(QStringLiteral(", "))));
    QJsonValue v = change.value(key);
    if (key == QLatin1String("arrowStyle") && v.isString()) {
      const QString s = v.toString().trimmed().toLower();
      int found = -1;
      for (int k = 0; k < 6; ++k)
        if (s == QLatin1String(arrowNames[k]))
          found = k;
      if (found < 0)
        return fail(QStringLiteral("arrowStyle 은 0~5 또는 filled, open, filledCircle, openCircle, "
                                   "doubleCircle, hollow 입니다."));
      v = found;
    }
    if (key == QLatin1String("arrowStyle") && (v.toInt(-1) < 0 || v.toInt(-1) > 5))
      return fail(QStringLiteral("arrowStyle 은 0~5 입니다."));
    if ((key == QLatin1String("dimLineLayer") || key == QLatin1String("dimTextLayer")) &&
        !v.toString().isEmpty() && m_ctx->layerManager() &&
        !m_ctx->layerManager()->getLayer(v.toString()))
      return fail(QStringLiteral("레이어 '%1' 이 없습니다. get_layers 로 확인하세요.")
                      .arg(v.toString()));
    cur.insert(key, v);
  }
  const DimensionStyle newStyle = DimensionStyle::fromJson(cur);
  if (m_ctx->undoStack())
    m_ctx->undoStack()->push(new ChangeDimStyleCommand(scene, oldStyle, newStyle));
  else
    scene->setDimensionStyle(newStyle);
  result.insert(QStringLiteral("changed"), QJsonArray::fromStringList(keys));
  result.insert(QStringLiteral("style"), newStyle.toJson());
  result.insert(QStringLiteral("note"),
                QStringLiteral("기존 치수에도 바로 적용됩니다. 호출 1회 = 실행 취소 1단계."));
  return result;
}

// ─────────────────────────────────────────────────────────────────────────────
// 박스글자 (글자쓰기 탭 BOXTEXT): 글자를 쓰고 그 글자를 감싸는 박스(닫힌 4점 폴리선)를 함께 만든다.
//   · 새 글자: text + at(글자 시작점) / 기존 글자에 박스만: textId (도구의 [Pick] 옵션)
//   · 레이어: 인자 > 도구 [Setup](ToolDefaults "BoxTextTool") > 앱 글자 레이어/글자와 같은 레이어
//   · 박스 모양은 BoxTextUtil::boxCorners(도구와 같은 계산) — 이후 글자를 편집하면 박스가 따라간다
// ─────────────────────────────────────────────────────────────────────────────
QJsonObject AiBridgeServer::toolCreateBoxText(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  LayerManager *lm = m_ctx->layerManager();
  if (!lm)
    return fail(QStringLiteral("레이어 관리자를 찾을 수 없습니다."));

  ToolDefaults setup(BoxTextUtil::settingsNamespace(), scene);
  const QString setupBox = setup.getString(QStringLiteral("BoxLayer"), QString());
  const QString setupText = setup.getString(QStringLiteral("TextLayer"), QString());

  // ── 검사 단계: 여기서는 아무것도 만들지 않는다 ──
  const QString argText = args.value(QStringLiteral("textLayer")).toString();
  const QString argBox = args.value(QStringLiteral("boxLayer")).toString();
  if (!argText.isEmpty() && !lm->getLayer(argText))
    return fail(QStringLiteral("textLayer '%1' 이 도면에 없습니다. get_layers 로 확인하세요.").arg(argText));
  if (!argBox.isEmpty() && !lm->getLayer(argBox))
    return fail(QStringLiteral("boxLayer '%1' 이 도면에 없습니다. get_layers 로 확인하세요.").arg(argBox));

  const bool existing = args.contains(QStringLiteral("textId"));
  TextItem *textItem = nullptr;
  Layer *textLayer = nullptr;
  QString content;
  QPointF at;
  QFont font;
  double rotation = 0.0;

  if (existing) {
    const int id = args.value(QStringLiteral("textId")).toInt(-1);
    textItem = dynamic_cast<TextItem *>(itemById(scene, id));
    if (!textItem)
      return fail(QStringLiteral("textId %1 은 글자 객체가 아니거나 없습니다. get_entities(type:\"Text\") 로 id 를 "
                                 "확인하세요.")
                      .arg(id));
    textLayer = lm->getLayer(!argText.isEmpty() ? argText : textItem->layerName());
  } else {
    content = args.value(QStringLiteral("text")).toString();
    if (content.trimmed().isEmpty() || !readPoint(args.value(QStringLiteral("at")), at))
      return fail(QStringLiteral("text(내용)와 at(글자 시작점 [x, y])이 필요합니다. 예: "
                                 "{\"text\":\"거실\",\"at\":[1000,2000],\"textHeight\":200}. "
                                 "이미 있는 글자에 박스만 만들려면 textId 를 주세요."));
    const QString textLayerName = !argText.isEmpty() ? argText
                                  : (!setupText.isEmpty() && lm->getLayer(setupText)) ? setupText
                                                                                      : m_ctx->textLayerName();
    textLayer = lm->getLayer(textLayerName);
    if (!textLayer)
      textLayer = lm->getCurrentLayer();
    const double height = args.value(QStringLiteral("textHeight"))
                              .toDouble(double(m_ctx->currentFontSize()) * scene->drawingScale());
    if (height <= 0.0)
      return fail(QStringLiteral("textHeight 는 0 보다 커야 합니다."));
    font.setFamily(args.value(QStringLiteral("font")).toString(m_ctx->currentFontFamily()));
    font.setPointSizeF(height);
    font.setBold(args.value(QStringLiteral("bold")).toBool(m_ctx->currentFontBold()));
    font.setItalic(args.value(QStringLiteral("italic")).toBool(m_ctx->currentFontItalic()));
    rotation = args.value(QStringLiteral("rotation")).toDouble(0.0);
  }
  if (!textLayer || textLayer->isLayerLock())
    return fail(QStringLiteral("글자 레이어를 정하지 못했거나 잠겨 있습니다. textLayer 를 지정하세요."));

  const QString boxLayerName = !argBox.isEmpty() ? argBox
                               : (!setupBox.isEmpty() && lm->getLayer(setupBox)) ? setupBox
                                                                                 : textLayer->name();
  Layer *boxLayer = lm->getLayer(boxLayerName);
  if (!boxLayer || boxLayer->isLayerLock())
    return fail(QStringLiteral("박스 레이어 '%1' 를 쓸 수 없습니다(없거나 잠김). boxLayer 를 지정하세요.")
                    .arg(boxLayerName));

  // ── 실행 단계: 글자(새로 만들기 또는 레이어 이동) + 박스를 한 번의 실행 취소로 ──
  QUndoStack *stack = m_ctx->undoStack();
  if (stack)
    stack->beginMacro(QStringLiteral("AI: 박스글자"));

  if (existing) {
    if (textItem->layerName() != textLayer->name()) {
      const QString oldLayer = textItem->layerName();
      const QPen oldPen = textItem->pen();
      const QPen newPen = penForLayer(textLayer);
      if (stack)
        stack->push(new ChangeLayerCommand(scene, textItem, oldLayer, textLayer->name(), oldPen, newPen));
      else {
        textItem->setLayerName(textLayer->name());
        textItem->setPen(newPen);
        scene->reparentItemToLayer(textItem, textLayer->name());
      }
    }
  } else {
    const QColor color = scene->getLayerStyle(textLayer->name()).color;
    QGraphicsItem *newText =
        m_ctx->entityFactory()->createText(CadUtils::processText(content), at, font, color, rotation);
    const QJsonObject placed = placeItem(scene, newText, textLayer);
    if (!placed.value(QStringLiteral("ok")).toBool()) {
      if (stack) {
        stack->endMacro();
      }
      return placed;
    }
    textItem = dynamic_cast<TextItem *>(newText);
  }

  const std::vector<MyVector> corners = BoxTextUtil::boxCorners(textItem);
  if (corners.size() != 4) {
    if (stack) {
      stack->endMacro();
      stack->undo();
    }
    return fail(QStringLiteral("글자 크기를 계산하지 못해 박스를 만들 수 없습니다. 만든 글자는 취소했습니다."));
  }
  QGraphicsItem *box = m_ctx->entityFactory()->createPolyline(corners, true, penForLayer(boxLayer));
  const QJsonObject boxPlaced = placeItem(scene, box, boxLayer);
  if (stack)
    stack->endMacro();
  if (!boxPlaced.value(QStringLiteral("ok")).toBool())
    return boxPlaced;

  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("text"), describeItem(textItem));
  result.insert(QStringLiteral("box"), boxPlaced.value(QStringLiteral("entity")));
  result.insert(QStringLiteral("textLayer"), textItem->layerName());
  result.insert(QStringLiteral("boxLayer"), boxLayer->name());
  QJsonArray c;
  for (size_t i = 0; i < corners.size(); ++i) {
    QJsonArray p;
    p.append(corners[i].x);
    p.append(corners[i].y);
    c.append(p);
  }
  result.insert(QStringLiteral("boxCorners"), c);
  result.insert(QStringLiteral("note"),
                existing ? QStringLiteral("기존 글자에 박스를 만들었습니다. 호출 1회 = 실행 취소 1단계.")
                         : QStringLiteral("글자와 박스를 함께 만들었습니다(실행 취소 1단계). 글자를 편집하면 박스가 따라갑니다."));
  return result;
}

// ─────────────────────────────────────────────────────────────────────────────
// 해칭 (그리기 탭 HATCH): 닫힌 영역 안쪽 점(inside) 또는 사각 영역(box)을 패턴으로 채운다.
//   · 도구의 설정창 대신 인자로 패턴·배율·각도·레이어를 받고, 생략하면 도구 설정([Hatch] ToolDefaults)을 쓴다
//   · 경계 찾기는 도구와 같은 AdvancedBoundaryFinder (inside = Select 모드, box = Box 모드)
// ─────────────────────────────────────────────────────────────────────────────
QJsonObject AiBridgeServer::toolListHatchPatterns(const QJsonObject &args) {
  Q_UNUSED(args);
  HatchPatternManager *pm = m_ctx->hatchPatternManager();
  if (!pm)
    return fail(QStringLiteral("해치 패턴 목록을 불러오지 못했습니다."));
  const QStringList names = pm->getPatternNames();
  QJsonArray list;
  for (int i = 0; i < names.size(); ++i) {
    QJsonObject o;
    o.insert(QStringLiteral("name"), names.at(i));
    const QString desc = pm->getPattern(names.at(i)).description;
    if (!desc.isEmpty())
      o.insert(QStringLiteral("description"), desc);
    list.append(o);
  }
  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("count"), list.size());
  result.insert(QStringLiteral("patterns"), list);
  result.insert(QStringLiteral("note"),
                QStringLiteral("SOLID 는 색으로 꽉 채움. 기계 단면은 보통 ANSI31(45도 사선), 콘크리트는 AR-CONC 계열."));
  return result;
}

QJsonObject AiBridgeServer::toolCreateHatch(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  HatchPatternManager *pm = m_ctx->hatchPatternManager();
  LayerManager *lm = m_ctx->layerManager();
  if (!pm || !lm)
    return fail(QStringLiteral("해치 패턴 또는 레이어 관리자를 불러오지 못했습니다."));

  ToolDefaults def(QStringLiteral("Hatch"), scene);

  // 패턴 (대소문자 무시)
  QString pattern = args.value(QStringLiteral("pattern")).toString().trimmed();
  if (pattern.isEmpty())
    pattern = def.getString(QStringLiteral("Pattern"), QStringLiteral("ANSI31"));
  const QStringList names = pm->getPatternNames();
  QString matched;
  for (int i = 0; i < names.size(); ++i)
    if (names.at(i).compare(pattern, Qt::CaseInsensitive) == 0)
      matched = names.at(i);
  if (matched.isEmpty())
    return fail(QStringLiteral("패턴 '%1' 을 찾지 못했습니다. list_hatch_patterns 로 이름을 확인하세요(예: ANSI31, SOLID).")
                    .arg(pattern));

  const double scale = args.value(QStringLiteral("scale")).toDouble(def.getDouble(QStringLiteral("Scale"), 1.0));
  const double angle = args.value(QStringLiteral("angle")).toDouble(def.getDouble(QStringLiteral("Angle"), 0.0));
  if (scale <= 0.0)
    return fail(QStringLiteral("scale(패턴 간격 배율)은 0 보다 커야 합니다."));

  // 레이어: 인자 > 도구 설정 > 현재 레이어
  QString layerName = args.value(QStringLiteral("layer")).toString();
  if (layerName.isEmpty())
    layerName = def.getString(QStringLiteral("Layer"), QString());
  Layer *layer = layerName.isEmpty() ? nullptr : lm->getLayer(layerName);
  if (!layer && !args.value(QStringLiteral("layer")).toString().isEmpty())
    return fail(QStringLiteral("레이어 '%1' 이 도면에 없습니다. get_layers 로 확인하세요.").arg(layerName));
  if (!layer)
    layer = lm->getCurrentLayer();
  if (!layer)
    return fail(QStringLiteral("해치 레이어를 정하지 못했습니다."));
  if (layer->isLayerLock())
    return fail(QStringLiteral("레이어 '%1' 는 잠겨 있습니다. 다른 레이어를 지정하세요.").arg(layer->name()));

  // 경계 찾기
  QPainterPath boundary;
  const bool boxMode = args.contains(QStringLiteral("box"));
  if (boxMode == args.contains(QStringLiteral("inside")))
    return fail(QStringLiteral("inside([x,y], 닫힌 영역 안쪽 점) 또는 box([x,y,폭,높이], 사각 영역) 중 하나만 주세요. 예: "
                               "{\"inside\":[5000,3000],\"pattern\":\"ANSI31\",\"scale\":50}"));

  QRectF searchRect;
  QPointF inside;
  if (boxMode) {
    const QJsonArray b = args.value(QStringLiteral("box")).toArray();
    if (b.size() != 4)
      return fail(QStringLiteral("box 는 [x, y, 폭, 높이] 숫자 4개입니다."));
    searchRect = QRectF(b.at(0).toDouble(), b.at(1).toDouble(), b.at(2).toDouble(), b.at(3).toDouble()).normalized();
  } else {
    if (!readPoint(args.value(QStringLiteral("inside")), inside))
      return fail(QStringLiteral("inside 는 [x, y] 형식이어야 합니다."));
    if (args.contains(QStringLiteral("region"))) {
      const QJsonArray r = args.value(QStringLiteral("region")).toArray();
      if (r.size() != 4)
        return fail(QStringLiteral("region 은 [x, y, 폭, 높이] 숫자 4개입니다."));
      searchRect = QRectF(r.at(0).toDouble(), r.at(1).toDouble(), r.at(2).toDouble(), r.at(3).toDouble()).normalized();
    } else {
      const double half = args.value(QStringLiteral("searchRadius")).toDouble(15000.0);
      searchRect = QRectF(inside.x() - half, inside.y() - half, half * 2.0, half * 2.0);
    }
  }
  if (searchRect.width() < 1e-5 || searchRect.height() < 1e-5)
    return fail(QStringLiteral("영역의 폭과 높이는 0 보다 커야 합니다."));

  QList<CadItem *> items;
  const QList<QGraphicsItem *> hit = scene->items(searchRect, Qt::IntersectsItemShape);
  for (int i = 0; i < hit.size(); ++i)
    if (CadItem *ci = dynamic_cast<CadItem *>(hit.at(i)))
      items.append(ci);
  // HATCH 명령과 같은 규칙: 중심선 레이어 객체는 경계가 아님
  items = AdvancedBoundaryFinder::excludeCenterLineItems(items);
  if (items.isEmpty())
    return fail(QStringLiteral("해칭할 영역 안에 객체가 없습니다. 경계가 될 선·도형이 있는 위치를 확인하세요."));

  boundary = boxMode ? AdvancedBoundaryFinder::findBoundaryPathInRect(items, searchRect)
                     : AdvancedBoundaryFinder::findBoundaryPath(items, inside);
  if (boundary.isEmpty())
    return fail(boxMode ? QStringLiteral("사각 영역 안에서 해칭 경계를 만들지 못했습니다.")
                        : QStringLiteral("inside 점을 둘러싸는 닫힌 영역을 찾지 못했습니다. 경계선이 끊겨 있지 않은지, "
                                         "점이 영역 안쪽인지, 경계가 region(기본: 점 주변 ±15000mm) 안에 있는지 "
                                         "확인하세요."));

  HatchItem *hatch = new HatchItem(boundary, matched, scale, angle);
  QPen p;
  p.setColor(layer->color());
  p.setWidthF(layer->weight() > 0 ? layer->weight() : 0.0);
  p.setCosmetic(true);
  hatch->setPen(p);
  QJsonObject result = placeItem(scene, hatch, layer);
  if (!result.value(QStringLiteral("ok")).toBool())
    return result;
  result.insert(QStringLiteral("pattern"), matched);
  result.insert(QStringLiteral("scale"), scale);
  result.insert(QStringLiteral("angle"), angle);
  result.insert(QStringLiteral("layer"), layer->name());
  const QRectF bb = boundary.boundingRect();
  result.insert(QStringLiteral("boundaryBounds"), QJsonArray{bb.x(), bb.y(), bb.width(), bb.height()});
  result.insert(QStringLiteral("note"),
                QStringLiteral("패턴이 너무 촘촘하거나 안 보이면 scale 을 키우세요(도면 축척이 클수록 큰 값). 호출 1회 = 실행 취소 1단계."));
  return result;
}

// ─────────────────────────────────────────────────────────────────────────────
// 레이어 만들기 (레이어 도크의 [만들기] 버튼): 이름·색·선두께·선종류로 새 레이어를 추가한다.
//   · 도크와 같은 규칙: 이름은 비어 있으면 안 되고 이미 있으면 거절, 선두께는 도면 선두께 목록의 값
//   · 레이어 추가는 도크와 마찬가지로 실행 취소(undo) 대상이 아니다
// ─────────────────────────────────────────────────────────────────────────────
QJsonObject AiBridgeServer::toolCreateLayer(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  LayerManager *lm = m_ctx->layerManager();
  if (!lm)
    return fail(QStringLiteral("레이어 관리자를 찾을 수 없습니다."));

  const QString name = args.value(QStringLiteral("name")).toString().trimmed();
  if (name.isEmpty())
    return fail(QStringLiteral("name(레이어 이름)이 필요합니다. 예: {\"name\":\"외벽\",\"color\":\"#ff8000\","
                               "\"weight\":0.35,\"linetype\":\"Continuous\"}"));
  if (Layer *dup = lm->getLayer(name))
    return fail(QStringLiteral("레이어 '%1' 이 이미 있습니다(색 %2, 선두께 %3, 선종류 %4). 다른 이름을 쓰거나 "
                               "그 레이어를 그대로 사용하세요.")
                    .arg(name, dup->color().name())
                    .arg(dup->weight())
                    .arg(dup->linetype()));

  // 색: "#rrggbb" 또는 색 이름(red, yellow ... / 앱 색 목록의 이름)
  QColor color(QStringLiteral("#ffffff"));
  if (args.contains(QStringLiteral("color"))) {
    const QString cs = args.value(QStringLiteral("color")).toString().trimmed();
    QColor c(cs);
    if (!c.isValid() && m_ctx->styleManager()) {
      const QList<SelectColor> colors = m_ctx->styleManager()->getColors();
      for (int i = 0; i < colors.size(); ++i)
        if (colors.at(i).name.compare(cs, Qt::CaseInsensitive) == 0)
          c = colors.at(i).color;
    }
    if (!c.isValid())
      return fail(QStringLiteral("color '%1' 을 알 수 없습니다. \"#rrggbb\" 형식(예: #ff0000)이나 red, yellow, cyan "
                                 "같은 색 이름을 쓰세요.")
                      .arg(cs));
    color = c;
  }

  // 선두께(mm): 도면 선두께 목록의 값
  double weight = 0.25;
  if (args.contains(QStringLiteral("weight"))) {
    weight = args.value(QStringLiteral("weight")).toDouble(-1.0);
    bool listed = false;
    QStringList valid;
    if (m_ctx->styleManager()) {
      const QList<LineWeight> ws = m_ctx->styleManager()->getLineWeights();
      for (int i = 0; i < ws.size(); ++i) {
        valid << QString::number(ws.at(i).weight, 'f', 2);
        if (qAbs(ws.at(i).weight - weight) < 1e-6)
          listed = true;
      }
    }
    if (weight <= 0.0 || (!valid.isEmpty() && !listed))
      return fail(QStringLiteral("weight(선두께 mm)는 목록의 값이어야 합니다: %1").arg(valid.join(QStringLiteral(", "))));
  }

  // 선종류: 도면에 등록된 이름 (대소문자 무시)
  QString linetype = QStringLiteral("Continuous");
  if (args.contains(QStringLiteral("linetype"))) {
    const QString want = args.value(QStringLiteral("linetype")).toString().trimmed();
    QString matched;
    QStringList all;
    if (m_ctx->lineTypeManager()) {
      const QList<LineType> types = m_ctx->lineTypeManager()->getAllLinetypes();
      for (int i = 0; i < types.size(); ++i) {
        all << types.at(i).name;
        if (types.at(i).name.compare(want, Qt::CaseInsensitive) == 0)
          matched = types.at(i).name;
      }
    }
    if (matched.isEmpty() && want.compare(QStringLiteral("Continuous"), Qt::CaseInsensitive) == 0)
      matched = QStringLiteral("Continuous");
    if (matched.isEmpty()) {
      // AutoDraft 고유 선종류를 모두, AutoCAD 호환(S)/ISO 는 개수만 알려준다
      QStringList own;
      int others = 0;
      for (int i = 0; i < all.size(); ++i) {
        if (LineTypeManager::groupOf(all.at(i)) == LineTypeManager::LinetypeGroup::AutoDraft)
          own << all.at(i);
        else
          ++others;
      }
      own.sort();
      return fail(QStringLiteral("linetype '%1' 이 등록돼 있지 않습니다. AutoDraft 선종류: %2 (그 밖에 AutoCAD 호환 이름 %3개: "
                                 "HIDDEN, CENTER, DASHED, ACAD_ISO02W100 등도 쓸 수 있음)")
                      .arg(want)
                      .arg(own.join(QStringLiteral(", ")))
                      .arg(others));
    }
    linetype = matched;
  }

  // 기준 높이 / 높이 (mm, 3D·물량·단면용). 생략하면 0
  const double elevation = args.value(QStringLiteral("elevation")).toDouble(0.0);
  const double height = args.value(QStringLiteral("height")).toDouble(0.0);

  Layer newLayer(name, color, weight, linetype, false, true, true, false);
  newLayer.setElevation(elevation);
  newLayer.setHeight(height);
  if (!lm->addLayer(newLayer))
    return fail(QStringLiteral("레이어 '%1' 을 추가하지 못했습니다.").arg(name));
  bool madeCurrent = false;
  if (args.value(QStringLiteral("makeCurrent")).toBool(false))
    madeCurrent = lm->setCurrentLayer(name);

  QJsonObject layerInfo;
  layerInfo.insert(QStringLiteral("name"), name);
  layerInfo.insert(QStringLiteral("color"), color.name());
  layerInfo.insert(QStringLiteral("weight"), weight);
  layerInfo.insert(QStringLiteral("linetype"), linetype);
  layerInfo.insert(QStringLiteral("current"), madeCurrent);
  layerInfo.insert(QStringLiteral("elevation"), elevation);
  layerInfo.insert(QStringLiteral("height"), height);
  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("layer"), layerInfo);
  result.insert(QStringLiteral("layerCount"), int(lm->getAllLayers().size()));
  result.insert(QStringLiteral("note"),
                QStringLiteral("레이어를 만들었습니다. 이후 create_* 의 layer 인자로 이름을 쓰면 됩니다. 레이어 추가는 undo "
                               "대상이 아닙니다."));
  return result;
}

// ─────────────────────────────────────────────────────────────────────────────
// 그룹 이름표와 레이아웃 스펙 (build_plan)
// ─────────────────────────────────────────────────────────────────────────────

// ── 일반 선(다중선 아님) 벽 조각 도우미 ─────────────────────────────────────
// 문·창 도구는 일반 선 벽을 자를 때 원래 선을 지우고 양쪽 조각을 새로 만든다.
// piece 가 original 과 같은 직선 위에 있고 original 구간 안에 들어 있으면 true (= 잘린 조각).
static bool isPieceOfLine(const MyLine &piece, const MyLine &original)
{
    const double tol = 1.0;   // mm
    const double ox = original.start.x, oy = original.start.y;
    const double dx = original.end.x - ox, dy = original.end.y - oy;
    const double len = std::sqrt(dx * dx + dy * dy);
    if (len < 1e-6)
        return false;
    const double ux = dx / len, uy = dy / len;
    // 조각 두 끝점이 원래 선의 직선 위(수직 거리 tol 이내)이고, 구간 [0, len] 안이어야 한다
    const MyVector ends[2] = { piece.start, piece.end };
    for (int k = 0; k < 2; ++k) {
        const double px = ends[k].x - ox, py = ends[k].y - oy;
        const double along = px * ux + py * uy;
        const double perp  = std::abs(px * uy - py * ux);
        if (perp > tol || along < -tol || along > len + tol)
            return false;
    }
    return true;
}

// 개구부 좌·우 일반 선 벽 조각 한 개 (restoreGeneralWallOpening 용)
struct GeneralWallFrag {
    LineItem *item = nullptr;
    double    ly = 0.0;     // 개구부 쪽 끝점의 로컬 Y
    MyVector  farEnd;       // 개구부 반대쪽 끝점(세계 좌표)
    bool      used = false;
};

// 일반 선(다중선 아님) 벽의 개구부 복원.
//   PlanDoorTool::restoreWallOpening 은 다중선 벽만 합치므로, 같은 규칙으로 일반 선도 합친다.
//   로컬 좌표: x = 문·창 진행 방향(0..openingW), y = 벽 두께 방향. 문·창 심볼 소속 선(PD id)과
//   다중선(ML id)은 건드리지 않는다. 합친 선은 왼쪽 조각의 레이어·펜·그룹 이름표를 이어받는다.
static void restoreGeneralWallOpening(MyGraphicsScene *scene,
                                      double ox, double oy, double c, double s2,
                                      double openingW, double trimYLow, double trimYHigh,
                                      double leftExt, double rightExt, QUndoStack *stack)
{
    const double EPS  = 5.0;
    const double yTol = 15.0;
    QList<GeneralWallFrag> leftFrags, rightFrags;
    const QList<QGraphicsItem *> all = scene->items();
    for (int i = 0; i < all.size(); ++i) {
        LineItem *li = dynamic_cast<LineItem *>(all.at(i));
        if (!li)
            continue;
        if (!li->data(ML_DATA_GROUP_ID).toString().isEmpty())
            continue;   // 다중선은 restoreWallOpening 이 처리
        if (!li->data(PD_DATA_GROUP_ID).toString().isEmpty())
            continue;   // 문·창 심볼의 선
        const MyLine ln = li->getLine();
        const double sdx = ln.end.x - ln.start.x, sdy = ln.end.y - ln.start.y;
        const double slen = std::sqrt(sdx * sdx + sdy * sdy);
        if (slen < 1e-9)
            continue;
        if (std::abs((sdx / slen) * c + (sdy / slen) * s2) < 0.99)
            continue;   // 문·창 진행 방향과 평행한 선만
        // 로컬 좌표
        double lx1 = (ln.start.x - ox) * c + (ln.start.y - oy) * s2;
        double ly1 = (ln.start.y - oy) * c - (ln.start.x - ox) * s2;
        double lx2 = (ln.end.x - ox) * c + (ln.end.y - oy) * s2;
        double ly2 = (ln.end.y - oy) * c - (ln.end.x - ox) * s2;
        MyVector wLo = ln.start, wHi = ln.end;
        if (lx1 > lx2) { qSwap(lx1, lx2); qSwap(ly1, ly2); qSwap(wLo, wHi); }
        const double midLy = (ly1 + ly2) / 2.0;
        if (midLy < trimYLow - yTol || midLy > trimYHigh + yTol)
            continue;
        GeneralWallFrag f;
        f.item = li;
        if (std::abs(lx2) < EPS || (leftExt > 0.0 && std::abs(lx2 + leftExt) < EPS)) {
            f.ly = ly2; f.farEnd = wLo; leftFrags << f;            // 개구부 왼쪽 조각
        } else if (std::abs(lx1 - openingW) < EPS ||
                   (rightExt > 0.0 && std::abs(lx1 - (openingW + rightExt)) < EPS)) {
            f.ly = ly1; f.farEnd = wHi; rightFrags << f;           // 개구부 오른쪽 조각
        }
    }
    for (int i = 0; i < leftFrags.size(); ++i) {
        for (int j = 0; j < rightFrags.size(); ++j) {
            GeneralWallFrag &rf = rightFrags[j];
            if (rf.used || std::abs(leftFrags.at(i).ly - rf.ly) > EPS)
                continue;
            if (rf.item->layerName() != leftFrags.at(i).item->layerName())
                continue;
            LineItem *merged = new LineItem(leftFrags.at(i).farEnd, rf.farEnd);
            merged->setLayerName(leftFrags.at(i).item->layerName());
            merged->setPen(leftFrags.at(i).item->pen());
            merged->setData(kGroupDataKey, leftFrags.at(i).item->data(kGroupDataKey));
            stack->push(new RemoveEntityCommand(scene, leftFrags.at(i).item));
            stack->push(new RemoveEntityCommand(scene, rf.item));
            stack->push(new AddEntityCommand(scene, merged));
            rf.used = true;
            break;
        }
    }
}

// 다중선 그룹 id → 그 벽선에 붙은 AI 그룹 이름표.
//   only 가 있으면 그 집합 안의 객체만 본다(예: 호출 전 스냅샷).
QHash<QString, QString> AiBridgeServer::wallGroupTags(MyGraphicsScene *scene,
                                                      const QSet<QGraphicsItem *> *only) const {
  QHash<QString, QString> tags;
  const QList<QGraphicsItem *> all = scene->items();
  for (int i = 0; i < all.size(); ++i) {
    QGraphicsItem *item = all.at(i);
    if (only && !only->contains(item))
      continue;
    LineItem *li = dynamic_cast<LineItem *>(item);
    if (!li)
      continue;
    const QString mlId = li->data(ML_DATA_GROUP_ID).toString();
    const QString tag = li->data(kGroupDataKey).toString();
    if (!mlId.isEmpty() && !tag.isEmpty() && !tags.contains(mlId))
      tags.insert(mlId, tag);
  }
  return tags;
}

// snapshot 이후 새로 생긴 최상위 객체(블록 내부 자식 제외)에 그룹 이름표를 붙인다.
// 단, 문·창이 "다른 그룹의 벽"(예: aptwalls)을 잘라 생긴 벽 조각은 그 벽의 이름표를
// 이어받는다. 그래야 방 그룹(aptrooms)을 다시 그릴 때 벽 조각이 함께 지워지지 않는다.
int AiBridgeServer::tagNewItems(MyGraphicsScene *scene,
                                const QSet<QGraphicsItem *> &before,
                                const QString &group) {
  // 호출 전부터 있던 벽선(다중선)이 어느 그룹이었는지
  const QHash<QString, QString> wallTags = wallGroupTags(scene, &before);
  const QList<QGraphicsItem *> all = scene->items();

  // 이번 호출 중에 지워진 "다른 그룹"의 일반 선 (문·창이 자르면서 지운 원래 벽선 후보)
  QSet<QGraphicsItem *> alive;
  for (int i = 0; i < all.size(); ++i)
    alive.insert(all.at(i));
  QList<LineItem *> removedOther;
  for (QSet<QGraphicsItem *>::const_iterator it = before.constBegin(); it != before.constEnd(); ++it) {
    if (alive.contains(*it))
      continue;
    LineItem *li = dynamic_cast<LineItem *>(*it);   // 지워진 객체는 실행 취소용으로 살아 있다
    if (!li || !li->data(ML_DATA_GROUP_ID).toString().isEmpty() ||
        !li->data(PD_DATA_GROUP_ID).toString().isEmpty())
      continue;
    const QString tag = li->data(kGroupDataKey).toString();
    if (!tag.isEmpty() && tag != group)
      removedOther << li;
  }

  int count = 0;
  for (int i = 0; i < all.size(); ++i) {
    QGraphicsItem *item = all.at(i);
    if (before.contains(item) || !dynamic_cast<CadItem *>(item))
      continue;
    if (dynamic_cast<BlockItem *>(item->parentItem()) != nullptr)
      continue;
    // 기존 벽의 조각이면 원래 벽 그룹 이름표를 그대로 둔다
    const QString mlId = item->data(ML_DATA_GROUP_ID).toString();
    if (!mlId.isEmpty() && wallTags.contains(mlId) && wallTags.value(mlId) != group) {
      item->setData(kGroupDataKey, wallTags.value(mlId));
      continue;
    }
    // 일반 선 벽의 조각: 지워진 다른 그룹 선의 구간 안에 같은 레이어로 놓였으면 그 이름표
    LineItem *newLine = dynamic_cast<LineItem *>(item);
    if (newLine && mlId.isEmpty() && item->data(PD_DATA_GROUP_ID).toString().isEmpty()) {
      bool inherited = false;
      for (int k = 0; k < removedOther.size(); ++k) {
        if (removedOther.at(k)->layerName() != newLine->layerName())
          continue;
        if (!isPieceOfLine(newLine->getLine(), removedOther.at(k)->getLine()))
          continue;
        item->setData(kGroupDataKey, removedOther.at(k)->data(kGroupDataKey));
        inherited = true;
        break;
      }
      if (inherited)
        continue;
    }
    item->setData(kGroupDataKey, group);
    ++count;
  }
  return count;
}

// 이름표가 group 인 최상위 객체 목록
QList<QGraphicsItem *> AiBridgeServer::collectGroupItems(MyGraphicsScene *scene,
                                                         const QString &group) const {
  QList<QGraphicsItem *> targets;
  const QList<QGraphicsItem *> all = scene->items();
  for (int i = 0; i < all.size(); ++i) {
    QGraphicsItem *item = all.at(i);
    if (!dynamic_cast<CadItem *>(item))
      continue;
    if (dynamic_cast<BlockItem *>(item->parentItem()) != nullptr)
      continue;
    if (item->data(kGroupDataKey).toString() == group)
      targets.append(item);
  }
  return targets;
}

// 그룹 안의 문·창 심볼을 지운다: 마감선 제거 → 벽 개구부 복원 → 심볼 객체 제거 → 레지스트리 해제.
// 속성창의 "문 삭제/창문 삭제"(PropertyDock::onDeleteSymbol)와 같은 순서다.
// 복원으로 새로 생긴 벽선에는 원래 벽 그룹 이름표를 붙여 준다.
int AiBridgeServer::releaseGroupOpenings(MyGraphicsScene *scene, const QString &group) {
  SceneSymbolRegistry *reg = scene->symbolRegistry();
  QUndoStack *stack = m_ctx->undoStack();
  if (!reg || !stack)
    return 0;

  // 1) 이 그룹 객체가 속한 문·창 심볼 uuid 모으기
  QStringList uuids;
  const QList<QGraphicsItem *> targets = collectGroupItems(scene, group);
  for (int i = 0; i < targets.size(); ++i) {
    const QString uuid = targets.at(i)->data(PD_DATA_GROUP_ID).toString();
    if (uuid.isEmpty() || uuids.contains(uuid) || !reg->hasSymbol(uuid))
      continue;
    if (!OpeningHeights::isOpeningType(reg->symbolInfo(uuid).type))
      continue;
    uuids << uuid;
  }
  if (uuids.isEmpty())
    return 0;

  // 복원 전 벽 이름표 지도와 스냅샷 (복원으로 생긴 병합선에 이름표를 이어 주기 위함)
  const QHash<QString, QString> wallTags = wallGroupTags(scene);
  const QSet<QGraphicsItem *> before = snapshotItems(scene);

  for (int u = 0; u < uuids.size(); ++u) {
    const QString uuid = uuids.at(u);
    const SymbolInfo info = reg->symbolInfo(uuid);

    // 심볼 객체와 마감선 분리 수집 (이름표와 무관하게 이 심볼 것은 모두)
    QList<QGraphicsItem *> symbolItems, closingLines;
    const QList<QGraphicsItem *> all = scene->items();
    for (int i = 0; i < all.size(); ++i) {
      QGraphicsItem *it = all.at(i);
      if (it->data(PD_DATA_GROUP_ID).toString() != uuid)
        continue;
      if (!it->data(PD_DATA_CLOSING_LINE).toString().isEmpty())
        closingLines << it;
      else
        symbolItems << it;
    }

    // a. 마감선 제거
    for (int i = 0; i < closingLines.size(); ++i)
      stack->push(new RemoveEntityCommand(scene, closingLines.at(i)));

    // b. 벽 개구부 복원 (좌·우 벽 조각을 한 선으로 합친다)
    //    문은 H, 창(미서기문 포함 PlanWindow)은 W 가 개구부 너비
    OpeningFollow::restoreWall(scene, info,
                               info.props.value(OpeningHeights::isWindowType(info.type) ? QStringLiteral("W")
                                                                                        : QStringLiteral("H")).toDouble(),
                               stack);
    // b-2. 일반 선 벽의 개구부 복원 (기본 배치 aptwalls 처럼 create_line 으로 그린 벽)
    {
      const double ang = qDegreesToRadians(info.props.value(QStringLiteral("angleDeg")).toDouble());
      const bool windowType = OpeningHeights::isWindowType(info.type);
      const double openingW = windowType ? info.props.value(QStringLiteral("W")).toDouble()
                                         : info.props.value(QStringLiteral("H")).toDouble();
      if (openingW > 0.0 && info.props.contains(QStringLiteral("trimYLow")))
        restoreGeneralWallOpening(
            scene,
            info.props.value(QStringLiteral("ox")).toDouble(),
            info.props.value(QStringLiteral("oy")).toDouble(),
            std::cos(ang), std::sin(ang), openingW,
            info.props.value(QStringLiteral("trimYLow")).toDouble(),
            info.props.value(QStringLiteral("trimYHigh")).toDouble(),
            info.props.value(QStringLiteral("SpaceExtL")).toDouble(),
            info.props.value(QStringLiteral("SpaceExtR")).toDouble(),
            stack);
    }

    // c. 심볼 객체 제거  d. 레지스트리 해제
    for (int i = 0; i < symbolItems.size(); ++i)
      stack->push(new RemoveEntityCommand(scene, symbolItems.at(i)));
    stack->push(new UnregisterSymbolCommand(reg, uuid, info));
  }

  // 복원으로 생긴 병합 벽선에 원래 벽 그룹 이름표를 붙인다
  const QList<QGraphicsItem *> after = scene->items();
  for (int i = 0; i < after.size(); ++i) {
    QGraphicsItem *it = after.at(i);
    if (before.contains(it))
      continue;
    const QString mlId = it->data(ML_DATA_GROUP_ID).toString();
    if (!mlId.isEmpty() && wallTags.contains(mlId))
      it->setData(kGroupDataKey, wallTags.value(mlId));
  }
  return uuids.size();
}

// 이름표가 group 인 객체를 모두 지운다(실행 취소 가능). 호출 쪽에서 매크로로 묶는다.
// 문·창 심볼은 먼저 벽 개구부를 메우고 지운다(벽이 끊긴 채 남지 않게).
int AiBridgeServer::removeGroupItems(MyGraphicsScene *scene, const QString &group) {
  const int removedOpenings = releaseGroupOpenings(scene, group);
  Q_UNUSED(removedOpenings);
  const QList<QGraphicsItem *> targets = collectGroupItems(scene, group);
  for (int i = 0; i < targets.size(); ++i) {
    if (m_ctx->undoStack())
      m_ctx->undoStack()->push(new RemoveEntityCommand(scene, targets.at(i)));
    else
      scene->removeItem(targets.at(i));
  }
  return targets.size();
}

// 이후 create_* / insert_block 으로 만드는 객체에 자동으로 이름표를 붙인다 (빈 이름이면 해제)
QJsonObject AiBridgeServer::toolSetGroup(const QJsonObject &args) {
  m_activeGroup = args.value(QStringLiteral("name")).toString().trimmed();
  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("activeGroup"), m_activeGroup);
  result.insert(QStringLiteral("note"),
                m_activeGroup.isEmpty()
                    ? QStringLiteral("그룹 이름표 자동 부착을 껐습니다.")
                    : QStringLiteral("이후 만드는 객체에 '%1' 이름표가 붙습니다. "
                                     "delete_group 으로 이 이름표의 객체만 지울 수 있습니다.")
                          .arg(m_activeGroup));
  return result;
}

QJsonObject AiBridgeServer::toolDeleteGroup(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  const QString group = args.value(QStringLiteral("name")).toString().trimmed();
  if (group.isEmpty())
    return fail(QStringLiteral("name(그룹 이름)이 필요합니다. get_plan 으로 현재 그룹을 "
                               "확인하세요."));
  if (collectGroupItems(scene, group).isEmpty())
    return fail(QStringLiteral("이름표가 '%1' 인 객체가 없습니다. get_plan 으로 그룹 목록을 "
                               "확인하세요.")
                    .arg(group));
  const QSet<QString> touched = ProjectionView::viewIdsOf(collectGroupItems(scene, group));
  if (m_ctx->undoStack())
    m_ctx->undoStack()->beginMacro(QStringLiteral("AI: delete_group %1").arg(group));
  const int removed = removeGroupItems(scene, group);
  ProjectionView::syncAfterErase(m_ctx, scene, touched);   // 투상도·돌기·파내기 연동
  if (m_ctx->undoStack())
    m_ctx->undoStack()->endMacro();
  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("group"), group);
  result.insert(QStringLiteral("removed"), removed);
  result.insert(QStringLiteral("note"),
                QStringLiteral("실행 취소(undo) 1회로 복원됩니다. 저장된 스펙(get_plan)은 그대로 "
                               "남아 있습니다."));
  return result;
}

// 그룹 목록 또는 한 그룹의 마지막 스펙을 돌려준다
QJsonObject AiBridgeServer::toolGetPlan(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  QHash<QString, int> counts;
  const QList<QGraphicsItem *> all = scene->items();
  for (int i = 0; i < all.size(); ++i) {
    QGraphicsItem *item = all.at(i);
    if (!dynamic_cast<CadItem *>(item) ||
        dynamic_cast<BlockItem *>(item->parentItem()) != nullptr)
      continue;
    const QString g = item->data(kGroupDataKey).toString();
    if (!g.isEmpty())
      counts[g] += 1;
  }
  const QString group = args.value(QStringLiteral("group")).toString().trimmed();
  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  if (group.isEmpty()) {
    QJsonArray list;
    QStringList names = counts.keys();
    const QStringList specNames = m_plans.keys();
    for (int i = 0; i < specNames.size(); ++i)
      if (!names.contains(specNames.at(i)))
        names.append(specNames.at(i));
    names.sort();
    for (int i = 0; i < names.size(); ++i) {
      QJsonObject o;
      o.insert(QStringLiteral("name"), names.at(i));
      o.insert(QStringLiteral("objects"), counts.value(names.at(i), 0));
      o.insert(QStringLiteral("hasSpec"), m_plans.contains(names.at(i)));
      list.append(o);
    }
    result.insert(QStringLiteral("groups"), list);
    result.insert(QStringLiteral("activeGroup"), m_activeGroup);
    return result;
  }
  result.insert(QStringLiteral("group"), group);
  result.insert(QStringLiteral("objects"), counts.value(group, 0));
  if (m_plans.contains(group))
    result.insert(QStringLiteral("spec"), m_plans.value(group));
  else
    result.insert(QStringLiteral("note"),
                  QStringLiteral("이 그룹의 저장된 스펙이 없습니다(build_plan 으로 만든 그룹만 "
                                 "스펙이 기억되며, AutoDraft 를 다시 켜면 사라집니다)."));
  return result;
}

// 블록 삽입점 기준 범위(선 두께 포함 근사). 읽지 못하면 빈 사각형.
QRectF AiBridgeServer::blockBounds(const QString &category, const QString &name) const {
  FileManager *fm = m_ctx->fileManager();
  if (!fm)
    return QRectF();
  const QString path = blocksRoot() + QLatin1Char('/') + category + QLatin1Char('/') +
                       name + QStringLiteral(".cdb");
  QString orig;
  QList<CadItem *> items = fm->importBlock(path, &orig);
  if (items.isEmpty())
    return QRectF();
  QRectF r;
  {
    MyGraphicsScene temp;
    for (int i = 0; i < items.size(); ++i)
      temp.addItem(items.at(i));
    r = SceneExtents::itemsRect(&temp);
    for (int i = 0; i < items.size(); ++i)
      temp.removeItem(items.at(i));
  }
  qDeleteAll(items);
  return r;
}

// 가구 한 개: left/right/cx 중 하나, bottom/top/cy 중 하나로 위치를 정한다 (스펙 좌표, 회전 0/90/180/270)
QJsonObject AiBridgeServer::placeFurniture(const QJsonObject &f, double dx, double dy,
                                           const QString &defaultLayer) {
  QStringList cats;
  const QString category =
      resolveBlockCategory(f.value(QStringLiteral("category")).toString(), &cats);
  if (category.isEmpty())
    return fail(QStringLiteral("category 가 없거나 잘못되었습니다. 사용 가능: %1")
                    .arg(cats.join(QStringLiteral(", "))));
  const QString wanted = f.value(QStringLiteral("name")).toString();
  QString name;
  const QStringList names = blockNames(category);
  for (int i = 0; i < names.size(); ++i)
    if (names.at(i).compare(wanted, Qt::CaseInsensitive) == 0)
      name = names.at(i);
  if (name.isEmpty())
    return fail(QStringLiteral("'%1' 분류에 블록 '%2' 가 없습니다.").arg(category, wanted));

  const int rot = f.value(QStringLiteral("rotation")).toInt(0);
  if (rot != 0 && rot != 90 && rot != 180 && rot != 270)
    return fail(QStringLiteral("rotation 은 0, 90, 180, 270 중 하나여야 합니다."));
  const double scale = f.value(QStringLiteral("scale")).toDouble(1.0);
  if (scale <= 0.0 || scale > 100.0)
    return fail(QStringLiteral("scale 은 0 보다 크고 100 이하여야 합니다."));

  const QRectF b0 = blockBounds(category, name);
  if (b0.isNull())
    return fail(QStringLiteral("블록 범위를 읽지 못했습니다: %1/%2").arg(category, name));
  const double x = b0.left() * scale;
  const double y = b0.top() * scale;
  const double w = b0.width() * scale;
  const double h = b0.height() * scale;
  double bx = x, by = y, bw = w, bh = h;
  if (rot == 90) {
    bx = -(y + h); by = x; bw = h; bh = w;
  } else if (rot == 180) {
    bx = -(x + w); by = -(y + h);
  } else if (rot == 270) {
    bx = y; by = -(x + w); bw = h; bh = w;
  }

  double atX = 0.0;
  double atY = 0.0;
  if (f.contains(QStringLiteral("left")))
    atX = f.value(QStringLiteral("left")).toDouble() - bx;
  else if (f.contains(QStringLiteral("right")))
    atX = f.value(QStringLiteral("right")).toDouble() - (bx + bw);
  else if (f.contains(QStringLiteral("cx")))
    atX = f.value(QStringLiteral("cx")).toDouble() - (bx + bw * 0.5);
  else
    return fail(QStringLiteral("가로 위치로 left, right, cx 중 하나가 필요합니다."));
  if (f.contains(QStringLiteral("bottom")))
    atY = f.value(QStringLiteral("bottom")).toDouble() - by;
  else if (f.contains(QStringLiteral("top")))
    atY = f.value(QStringLiteral("top")).toDouble() - (by + bh);
  else if (f.contains(QStringLiteral("cy")))
    atY = f.value(QStringLiteral("cy")).toDouble() - (by + bh * 0.5);
  else
    return fail(QStringLiteral("세로 위치로 bottom, top, cy 중 하나가 필요합니다."));

  QJsonObject a;
  a.insert(QStringLiteral("category"), category);
  a.insert(QStringLiteral("name"), name);
  QJsonArray at;
  at.append(atX + dx);
  at.append(atY + dy);
  a.insert(QStringLiteral("at"), at);
  a.insert(QStringLiteral("rotation"), rot);
  a.insert(QStringLiteral("scale"), scale);
  a.insert(QStringLiteral("layer"), f.contains(QStringLiteral("layer"))
                                        ? f.value(QStringLiteral("layer")).toString()
                                        : defaultLayer);
  return toolInsertBlock(a);
}

namespace {
QJsonArray shiftedPoint(const QJsonValue &v, double dx, double dy) {
  const QJsonArray a = v.toArray();
  if (a.size() != 2)
    return a;
  QJsonArray r;
  r.append(a.at(0).toDouble() + dx);
  r.append(a.at(1).toDouble() + dy);
  return r;
}
} // namespace

// 레이아웃 스펙 한 번에 만들기: [이전 그룹 삭제] → 코어 → 방들(순서대로) → 가구 → 치수. 전체가 undo 1단계.
//   스펙 좌표는 모두 spec.origin 기준 상대 좌표다.
QJsonObject AiBridgeServer::toolBuildPlan(const QJsonObject &spec) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;

  const QString group = spec.value(QStringLiteral("group")).toString(QStringLiteral("plan")).trimmed();
  if (group.isEmpty() || group.size() > 40)
    return fail(QStringLiteral("group 은 1~40자의 이름이어야 합니다."));
  const QJsonArray rooms = spec.value(QStringLiteral("rooms")).toArray();
  const bool hasCore = spec.value(QStringLiteral("core")).isObject();
  if (rooms.isEmpty() && !hasCore)
    return fail(QStringLiteral("spec 에 core 또는 rooms 가 필요합니다. 예: "
                               "{\"group\":\"plan32\",\"origin\":[0,0],\"core\":{...},"
                               "\"rooms\":[{\"name\":\"거실\",\"origin\":[0,0],\"width\":4400,"
                               "\"depth\":4400}]}"));
  QPointF origin(0, 0);
  readPoint(spec.value(QStringLiteral("origin")), origin);
  const double dx = origin.x();
  const double dy = origin.y();
  const bool replace = spec.value(QStringLiteral("replace")).toBool(true);
  const bool hasWallT = spec.contains(QStringLiteral("wallThickness"));
  const double wallT = spec.value(QStringLiteral("wallThickness")).toDouble();
  if (hasWallT && wallT < 10.0)
    return fail(QStringLiteral("wallThickness 는 10 이상이어야 합니다."));
  const QString furnLayer =
      spec.value(QStringLiteral("furnitureLayer")).toString(QStringLiteral("FUR"));

  QJsonArray steps;
  QList<QRectF> centerRects;   // 벽 중심선 사각형 (방 + 코어)
  QList<QRectF> interiorRects; // 내부 유효 사각형
  int removedOld = 0;
  double footprint = 0.0;
  double interiorTotal = 0.0;
  QJsonObject interiorByRoom;

  if (m_ctx->undoStack())
    m_ctx->undoStack()->beginMacro(QStringLiteral("AI: build_plan %1").arg(group));
  if (replace)
    removedOld = removeGroupItems(scene, group);
  const QSet<QGraphicsItem *> before = snapshotItems(scene);

  // 1) 코어
  if (hasCore) {
    QJsonObject c = spec.value(QStringLiteral("core")).toObject();
    if (c.contains(QStringLiteral("origin")))
      c.insert(QStringLiteral("origin"), shiftedPoint(c.value(QStringLiteral("origin")), dx, dy));
    else
      c.insert(QStringLiteral("origin"), shiftedPoint(QJsonArray{0, 0}, dx, dy));
    if (hasWallT && !c.contains(QStringLiteral("wallThickness")))
      c.insert(QStringLiteral("wallThickness"), wallT);
    const QJsonObject r = toolCreateCore(c);
    QJsonObject s;
    s.insert(QStringLiteral("step"), QStringLiteral("core"));
    s.insert(QStringLiteral("ok"), r.value(QStringLiteral("ok")));
    if (r.contains(QStringLiteral("error")))
      s.insert(QStringLiteral("error"), r.value(QStringLiteral("error")));
    if (r.contains(QStringLiteral("warnings")))
      s.insert(QStringLiteral("warnings"), r.value(QStringLiteral("warnings")));
    if (r.contains(QStringLiteral("core")))
      s.insert(QStringLiteral("core"), r.value(QStringLiteral("core")));
    steps.append(s);
    if (r.value(QStringLiteral("ok")).toBool()) {
      const QJsonObject co = r.value(QStringLiteral("core")).toObject();
      const QJsonArray ob = co.value(QStringLiteral("outerBounds")).toArray();
      const double ct = co.value(QStringLiteral("wallThickness")).toDouble(200.0);
      if (ob.size() == 4) {
        footprint += (ob.at(2).toDouble() - ct) * (ob.at(3).toDouble() - ct);
        centerRects.append(QRectF(ob.at(0).toDouble() + ct * 0.5, ob.at(1).toDouble() + ct * 0.5,
                                  ob.at(2).toDouble() - ct, ob.at(3).toDouble() - ct));
      }
      const QString interiors[3] = {QStringLiteral("stairRoomInterior"),
                                    QStringLiteral("hallInterior"),
                                    QStringLiteral("shaftInterior")};
      for (int k = 0; k < 3; ++k) {
        const QJsonArray ia = co.value(interiors[k]).toArray();
        if (ia.size() == 4)
          interiorRects.append(QRectF(ia.at(0).toDouble(), ia.at(1).toDouble(),
                                      ia.at(2).toDouble(), ia.at(3).toDouble()));
      }
    }
  }

  // 2) 방 (앞선 방이 그린 벽을 뒤의 방이 공유하므로 순서가 중요하다)
  for (int i = 0; i < rooms.size(); ++i) {
    QJsonObject a = rooms.at(i).toObject();
    const QString label = a.value(QStringLiteral("name")).toString(QStringLiteral("room%1").arg(i));
    if (a.contains(QStringLiteral("origin")))
      a.insert(QStringLiteral("origin"), shiftedPoint(a.value(QStringLiteral("origin")), dx, dy));
    if (a.contains(QStringLiteral("nameAt")))
      a.insert(QStringLiteral("nameAt"), shiftedPoint(a.value(QStringLiteral("nameAt")), dx, dy));
    if (hasWallT && !a.contains(QStringLiteral("wallThickness")))
      a.insert(QStringLiteral("wallThickness"), wallT);
    if (!a.contains(QStringLiteral("dimensions")))
      a.insert(QStringLiteral("dimensions"), QStringLiteral("interior"));
    const QJsonObject r = toolCreateRoom(a);
    QJsonObject s;
    s.insert(QStringLiteral("step"), QStringLiteral("room"));
    s.insert(QStringLiteral("name"), label);
    s.insert(QStringLiteral("ok"), r.value(QStringLiteral("ok")));
    if (r.contains(QStringLiteral("error")))
      s.insert(QStringLiteral("error"), r.value(QStringLiteral("error")));
    if (r.contains(QStringLiteral("warnings")))
      s.insert(QStringLiteral("warnings"), r.value(QStringLiteral("warnings")));
    {
      // 문·창 결과 (이름·종류·벽 위치) — 사용자가 요청한 값이 실제로 적용됐는지 확인용
      const QJsonArray ops = r.value(QStringLiteral("room")).toObject()
                                 .value(QStringLiteral("openings")).toArray();
      if (!ops.isEmpty())
        s.insert(QStringLiteral("openings"), ops);
    }
    steps.append(s);
    if (r.value(QStringLiteral("ok")).toBool()) {
      const QJsonObject room = r.value(QStringLiteral("room")).toObject();
      const QJsonArray cl = room.value(QStringLiteral("centerlineRect")).toArray();
      const QJsonArray in = room.value(QStringLiteral("interiorRect")).toArray();
      if (cl.size() == 4) {
        footprint += cl.at(2).toDouble() * cl.at(3).toDouble();
        centerRects.append(QRectF(cl.at(0).toDouble(), cl.at(1).toDouble(),
                                  cl.at(2).toDouble(), cl.at(3).toDouble()));
      }
      if (in.size() == 4) {
        interiorRects.append(QRectF(in.at(0).toDouble(), in.at(1).toDouble(),
                                    in.at(2).toDouble(), in.at(3).toDouble()));
        const double area = in.at(2).toDouble() * in.at(3).toDouble() / 1.0e6;
        interiorTotal += area;
        interiorByRoom.insert(label, qRound(area * 10.0) / 10.0);
      }
    }
  }

  // 3) 가구
  const QJsonArray furn = spec.value(QStringLiteral("furniture")).toArray();
  int furnOk = 0;
  QJsonArray furnProblems;
  for (int i = 0; i < furn.size(); ++i) {
    QJsonObject f = furn.at(i).toObject();
    // 스펙 좌표(상대) → 절대 좌표로 옮긴다
    const QJsonObject r = placeFurniture(f, dx, dy, furnLayer);
    if (r.value(QStringLiteral("ok")).toBool()) {
      ++furnOk;
    } else {
      furnProblems.append(QStringLiteral("furniture[%1] %2/%3: %4")
                              .arg(i)
                              .arg(f.value(QStringLiteral("category")).toString(),
                                   f.value(QStringLiteral("name")).toString(),
                                   r.value(QStringLiteral("error")).toString()));
    }
  }
  if (!furn.isEmpty()) {
    QJsonObject s;
    s.insert(QStringLiteral("step"), QStringLiteral("furniture"));
    s.insert(QStringLiteral("ok"), furnProblems.isEmpty());
    s.insert(QStringLiteral("placed"), furnOk);
    if (!furnProblems.isEmpty())
      s.insert(QStringLiteral("warnings"), furnProblems);
    steps.append(s);
  }

  // 3-1) 자동 치수: 방·코어 사각형의 가장자리 좌표로 연속 치수 + 전체 치수 (기본: 벽 중심선 ↔ 중심선)
  if (spec.value(QStringLiteral("autoDimensions")).isObject()) {
    const QJsonObject ad = spec.value(QStringLiteral("autoDimensions")).toObject();
    const QString basis = ad.value(QStringLiteral("basis")).toString(QStringLiteral("centerline"));
    const bool useInterior = basis == QLatin1String("interior");
    const QList<QRectF> &rects = useInterior ? interiorRects : centerRects;
    QStringList sides;
    if (ad.value(QStringLiteral("sides")).isArray()) {
      const QJsonArray sa = ad.value(QStringLiteral("sides")).toArray();
      for (int i = 0; i < sa.size(); ++i)
        sides.append(sa.at(i).toString().toUpper());
    } else {
      sides << QStringLiteral("S") << QStringLiteral("E");
    }
    const double gap = ad.value(QStringLiteral("gap")).toDouble(700.0);
    const double overallGap = ad.value(QStringLiteral("overallGap")).toDouble(600.0);
    const double tt = hasWallT ? wallT : docWallSpacing(m_ctx->activeScene());
    // 기준 선에서 벽 바깥 면까지의 거리: 중심선 기준이면 t/2, 내부 면 기준이면 t
    const double toOuterFace = useInterior ? tt : tt * 0.5;
    if (rects.isEmpty()) {
      QJsonObject s;
      s.insert(QStringLiteral("step"), QStringLiteral("autoDimensions"));
      s.insert(QStringLiteral("ok"), false);
      s.insert(QStringLiteral("error"), QStringLiteral("치수를 만들 방이 없습니다."));
      steps.append(s);
    } else {
      double minX = rects.first().left(), maxX = rects.first().right();
      double minY = rects.first().top(), maxY = rects.first().bottom();
      for (int i = 1; i < rects.size(); ++i) {
        minX = qMin(minX, rects.at(i).left());
        maxX = qMax(maxX, rects.at(i).right());
        minY = qMin(minY, rects.at(i).top());
        maxY = qMax(maxY, rects.at(i).bottom());
      }
      for (int si = 0; si < sides.size(); ++si) {
        const QString side = sides.at(si);
        if (side != QLatin1String("S") && side != QLatin1String("N") &&
            side != QLatin1String("W") && side != QLatin1String("E"))
          continue;
        const bool horizontal = (side == QLatin1String("S") || side == QLatin1String("N"));
        QList<double> edges; // 변을 따라 놓인 가장자리 좌표
        for (int i = 0; i < rects.size(); ++i) {
          const QRectF &rc = rects.at(i);
          bool touches = false;
          if (side == QLatin1String("S"))
            touches = qAbs(rc.top() - minY) < 1.0;
          else if (side == QLatin1String("N"))
            touches = qAbs(rc.bottom() - maxY) < 1.0;
          else if (side == QLatin1String("W"))
            touches = qAbs(rc.left() - minX) < 1.0;
          else
            touches = qAbs(rc.right() - maxX) < 1.0;
          if (!touches)
            continue;
          if (horizontal) {
            edges.append(rc.left());
            edges.append(rc.right());
          } else {
            edges.append(rc.top());
            edges.append(rc.bottom());
          }
        }
        std::sort(edges.begin(), edges.end());
        QList<double> uniq;
        for (int i = 0; i < edges.size(); ++i)
          if (uniq.isEmpty() || edges.at(i) - uniq.last() >= 1.0)
            uniq.append(edges.at(i));
        if (uniq.size() < 2)
          continue;
        QJsonObject da;
        QJsonArray pts;
        double lineAt = 0.0;
        double overallAt = 0.0;
        for (int i = 0; i < uniq.size(); ++i) {
          QJsonArray p;
          if (horizontal) {
            p.append(uniq.at(i));
            p.append(side == QLatin1String("S") ? minY : maxY);
          } else {
            p.append(side == QLatin1String("W") ? minX : maxX);
            p.append(uniq.at(i));
          }
          pts.append(p);
        }
        if (side == QLatin1String("S")) {
          lineAt = minY - (toOuterFace + gap);
          overallAt = lineAt - overallGap;
        } else if (side == QLatin1String("N")) {
          lineAt = maxY + (toOuterFace + gap);
          overallAt = lineAt + overallGap;
        } else if (side == QLatin1String("W")) {
          lineAt = minX - (toOuterFace + gap);
          overallAt = lineAt - overallGap;
        } else {
          lineAt = maxX + (toOuterFace + gap);
          overallAt = lineAt + overallGap;
        }
        da.insert(QStringLiteral("points"), pts);
        da.insert(QStringLiteral("orientation"),
                  horizontal ? QStringLiteral("horizontal") : QStringLiteral("vertical"));
        da.insert(QStringLiteral("lineAt"), lineAt);
        if (uniq.size() >= 3)
          da.insert(QStringLiteral("overallAt"), overallAt);
        if (ad.contains(QStringLiteral("layer")))
          da.insert(QStringLiteral("layer"), ad.value(QStringLiteral("layer")));
        const QJsonObject r = toolCreateDimension(da);
        QJsonObject s;
        s.insert(QStringLiteral("step"), QStringLiteral("autoDimensions"));
        s.insert(QStringLiteral("side"), side);
        s.insert(QStringLiteral("basis"), basis);
        s.insert(QStringLiteral("ok"), r.value(QStringLiteral("ok")));
        if (r.contains(QStringLiteral("error"))) {
          s.insert(QStringLiteral("error"), r.value(QStringLiteral("error")));
        } else {
          s.insert(QStringLiteral("created"), r.value(QStringLiteral("createdCount")));
          QJsonArray values;
          const QJsonArray dl = r.value(QStringLiteral("dimensions")).toArray();
          for (int k = 0; k < dl.size(); ++k)
            values.append(dl.at(k).toObject().value(QStringLiteral("value")));
          s.insert(QStringLiteral("values"), values);
        }
        steps.append(s);
      }
    }
  }

  // 4) 치수
  const QJsonArray dims = spec.value(QStringLiteral("dimensions")).toArray();
  for (int i = 0; i < dims.size(); ++i) {
    QJsonObject a = dims.at(i).toObject();
    const QJsonArray pts = a.value(QStringLiteral("points")).toArray();
    QJsonArray moved;
    for (int k = 0; k < pts.size(); ++k)
      moved.append(shiftedPoint(pts.at(k), dx, dy));
    a.insert(QStringLiteral("points"), moved);
    const QString orient = a.value(QStringLiteral("orientation")).toString();
    const double shift = (orient == QLatin1String("horizontal")) ? dy
                         : (orient == QLatin1String("vertical")) ? dx
                                                                  : 0.0;
    if (a.contains(QStringLiteral("lineAt")))
      a.insert(QStringLiteral("lineAt"), a.value(QStringLiteral("lineAt")).toDouble() + shift);
    if (a.contains(QStringLiteral("overallAt")))
      a.insert(QStringLiteral("overallAt"), a.value(QStringLiteral("overallAt")).toDouble() + shift);
    const QJsonObject r = toolCreateDimension(a);
    QJsonObject s;
    s.insert(QStringLiteral("step"), QStringLiteral("dimension"));
    s.insert(QStringLiteral("ok"), r.value(QStringLiteral("ok")));
    if (r.contains(QStringLiteral("error")))
      s.insert(QStringLiteral("error"), r.value(QStringLiteral("error")));
    else
      s.insert(QStringLiteral("created"), r.value(QStringLiteral("createdCount")));
    steps.append(s);
  }

  const int tagged = tagNewItems(scene, before, group);
  if (m_ctx->undoStack())
    m_ctx->undoStack()->endMacro();
  m_plans.insert(group, spec);

  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("group"), group);
  result.insert(QStringLiteral("objects"), tagged);
  result.insert(QStringLiteral("replacedObjects"), removedOld);
  result.insert(QStringLiteral("steps"), steps);
  QJsonObject areas;
  areas.insert(QStringLiteral("interiorByRoomM2"), interiorByRoom);
  areas.insert(QStringLiteral("interiorTotalM2"), qRound(interiorTotal * 10.0) / 10.0);
  areas.insert(QStringLiteral("footprintM2"), qRound(footprint / 1.0e6 * 10.0) / 10.0);
  areas.insert(QStringLiteral("footprintPyeong"),
               qRound(footprint / 1.0e6 / 3.3058 * 10.0) / 10.0);
  areas.insert(QStringLiteral("note"),
               QStringLiteral("footprint 는 방·코어의 벽 중심선 사각형 면적의 합(벽 포함)입니다. "
                              "방 안내는 내부 유효 면적."));
  result.insert(QStringLiteral("areas"), areas);
  result.insert(QStringLiteral("note"),
                QStringLiteral("undo 1회로 이 호출 전체(이전 그룹 삭제 포함)가 되돌아갑니다. "
                               "스펙을 고쳐 build_plan 을 다시 호출하면 같은 그룹이 교체됩니다."));
  return result;
}

// 다중선(2/4/6-Line)을 기존 TwoLineTool 로 만든다.
//   점 목록을 도구에 "클릭"으로 넣고 우클릭으로 확정하므로 코너 처리·중심선·레이어 등
//   사람이 그릴 때와 같은 규칙이 적용된다. 설정창은 띄우지 않고 도면에 저장된 Setup
//   값(간격·레이어 등)을 그대로 쓰며, spacing 을 주면 이번 호출에만 덮어쓴다.
QJsonObject AiBridgeServer::toolCreateMultiline(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;

  const QJsonArray pts = args.value(QStringLiteral("points")).toArray();
  QList<QPointF> points;
  for (int i = 0; i < pts.size(); ++i) {
    QPointF p;
    if (!readPoint(pts.at(i), p))
      return fail(QStringLiteral("points[%1] 이 [x, y] 형식이 아닙니다. 예: "
                                 "{\"points\":[[0,0],[100,0]]}")
                      .arg(i));
    if (!points.isEmpty() && QLineF(points.last(), p).length() < 0.001)
      return fail(QStringLiteral("points[%1] 이 앞의 점과 같은 위치입니다. 연속된 "
                                 "점은 서로 달라야 합니다.")
                      .arg(i));
    points.append(p);
  }
  if (points.size() < 2)
    return fail(QStringLiteral("points 에 두 점 이상 필요합니다. 예: "
                               "{\"points\":[[0,0],[100,0]]}"));

  const int lines = args.value(QStringLiteral("lines")).toInt(2);
  if (lines != 2 && lines != 4 && lines != 6)
    return fail(QStringLiteral("lines 는 2, 4, 6 중 하나여야 합니다."));

  const bool overrideSpacing = args.contains(QStringLiteral("spacing"));
  const double spacing = overrideSpacing ? args.value(QStringLiteral("spacing")).toDouble(0.0)
                                         : docWallSpacing(scene);
  if (spacing <= 0.0)
    return fail(QStringLiteral("spacing(선 사이 간격, mm)은 0 보다 커야 합니다."));

  // 이미 있던 객체를 기억해 두었다가 새로 생긴 것만 돌려준다
  QSet<QGraphicsItem *> before;
  const QList<QGraphicsItem *> beforeItems = scene->items();
  for (int i = 0; i < beforeItems.size(); ++i)
    before.insert(beforeItems.at(i));

  SnapManager *snap = m_ctx->snapManager();
  if (snap)
    snap->setSuspended(true);

  TwoLineTool *tool = new TwoLineTool(lines == 4, lines == 6, false);
  m_ctx->startTool(tool);
  // 도구가 켜질 때 도면의 간격을 다시 읽으므로, 이번에 쓸 간격은 반드시 그 뒤에 정한다
  const double docSpacing = TwoLineTool::globalSpacing();
  TwoLineTool::setGlobalSpacing(spacing);
  for (int i = 0; i < points.size(); ++i)
    tool->mousePress(points.at(i), Qt::LeftButton);
  tool->mousePress(points.last(), Qt::RightButton); // 확정 (실행 취소 1단위)
  TwoLineTool::setGlobalSpacing(docSpacing); // 사용자의 다음 다중선에는 남기지 않는다

  if (snap)
    snap->setSuspended(false);

  QJsonArray created;
  int createdCount = 0;
  const QList<QGraphicsItem *> afterItems = scene->items();
  for (int i = 0; i < afterItems.size(); ++i) {
    QGraphicsItem *item = afterItems.at(i);
    if (before.contains(item) || !dynamic_cast<CadItem *>(item))
      continue;
    ++createdCount;
    if (created.size() < 40)
      created.append(describeItem(item));
  }
  if (createdCount == 0)
    return fail(QStringLiteral("다중선이 만들어지지 않았습니다. 점 위치를 "
                               "확인하세요."));

  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("createdCount"), createdCount);
  result.insert(QStringLiteral("spacingUsed"), spacing);
  result.insert(QStringLiteral("entities"), created);
  if (createdCount > created.size())
    result.insert(QStringLiteral("note"),
                  QStringLiteral("생성 객체가 많아 앞 %1개만 표시했습니다.")
                      .arg(created.size()));
  return result;
}

// 다중선 탭의 코너 도구(L / T / C). 사람이 두 번 클릭하는 것과 같게 실행한다.
//   clickA = 첫 번째 다중선을 코너 근처에서 클릭하는 점
//            (L-코너는 클릭한 쪽 끝이 잘린다, T-코너는 통과하는 교차선)
//   clickB = 두 번째 다중선을 코너 근처에서 클릭하는 점
//            (T-코너는 끝이 잘리는 줄기선, 자를 끝 쪽을 클릭)
//   클릭 점은 다중선 위(또는 그 근처)여야 하고 서로 다른 다중선 그룹이어야 한다.
QJsonObject AiBridgeServer::toolMultilineCorner(const QJsonObject &args,
                                                char kind) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;

  QPointF clickA;
  QPointF clickB;
  if (!readPoint(args.value(QStringLiteral("clickA")), clickA) ||
      !readPoint(args.value(QStringLiteral("clickB")), clickB))
    return fail(QStringLiteral("clickA, clickB 는 [x, y] 형식이어야 합니다. 두 다중선을 "
                               "코너 근처에서 클릭하는 점입니다. 예: "
                               "{\"clickA\":[900,0],\"clickB\":[0,900]}"));
  if (QLineF(clickA, clickB).length() < 0.001)
    return fail(QStringLiteral("clickA 와 clickB 가 같은 점입니다. 서로 다른 다중선 "
                               "위의 점을 지정하세요."));

  // 클릭 전 다중선 선분 위치를 기억해 두었다가 바뀐/새로 생긴 선을 센다
  QMap<QGraphicsItem *, QLineF> geomBefore;
  const QSet<QGraphicsItem *> before = snapshotItems(scene);
  const QList<QGraphicsItem *> beforeItems = scene->items();
  for (int i = 0; i < beforeItems.size(); ++i) {
    LineItem *li = dynamic_cast<LineItem *>(beforeItems.at(i));
    if (!li || li->data(ML_DATA_GROUP_ID).toString().isEmpty())
      continue;
    const MyLine d = li->getLine();
    geomBefore.insert(li, QLineF(d.start.toPointF(), d.end.toPointF()));
  }

  {
    SnapSuspender guard(m_ctx->snapManager());
    AbstractTool *tool = nullptr;
    if (kind == 'L')
      tool = new MultilineRaycastLCornerTool();
    else if (kind == 'T')
      tool = new MultilineRaycastTCornerTool();
    else
      tool = new MultilineCCornerTool();
    m_ctx->startTool(tool);
    tool->mousePress(clickA, Qt::LeftButton);
    tool->mousePress(clickB, Qt::LeftButton);
    m_ctx->finishCurrentTool(); // 도구는 반복 선택 상태로 남으므로 종료
  }

  int modified = 0;
  QJsonArray changed;
  const QList<QGraphicsItem *> afterItems = scene->items();
  for (int i = 0; i < afterItems.size(); ++i) {
    QGraphicsItem *item = afterItems.at(i);
    if (!dynamic_cast<CadItem *>(item))
      continue;
    if (!before.contains(item)) {
      // 새로 생긴 선(C-코너 분할 조각 등)
      ++modified;
      if (changed.size() < 40)
        changed.append(describeItem(item));
      continue;
    }
    if (!geomBefore.contains(item))
      continue;
    LineItem *li = dynamic_cast<LineItem *>(item);
    if (!li)
      continue;
    const MyLine d = li->getLine();
    const QLineF now(d.start.toPointF(), d.end.toPointF());
    const QLineF old = geomBefore.value(item);
    if (QLineF(now.p1(), old.p1()).length() > 0.001 ||
        QLineF(now.p2(), old.p2()).length() > 0.001) {
      ++modified;
      if (changed.size() < 40)
        changed.append(describeItem(item));
    }
  }

  if (modified == 0)
    return fail(QStringLiteral("코너가 처리되지 않았습니다. clickA/clickB 가 서로 다른 "
                               "다중선(다중선 도구로 만든 선) 위 또는 근처인지, 두 다중선이 "
                               "만나는 방향인지 확인하세요."));

  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("kind"), QString(QChar::fromLatin1(kind)));
  result.insert(QStringLiteral("changedCount"), modified);
  result.insert(QStringLiteral("entities"), changed);
  if (modified > changed.size())
    result.insert(QStringLiteral("note"),
                  QStringLiteral("변경 객체가 많아 앞 %1개만 표시했습니다.")
                      .arg(changed.size()));
  return result;
}

// 기존 도면 파일(.cdb) 또는 템플릿(.cdt)을 연다. 이미 열려 있으면 그 창을 앞으로 가져온다.
// 저장(덮어쓰기)은 일부러 도구로 제공하지 않는다 — 사용자가 직접 저장한다.
QJsonObject AiBridgeServer::toolOpenDrawing(const QJsonObject &args) {
  const QString raw = args.value(QStringLiteral("path")).toString().trimmed();
  if (raw.isEmpty())
    return fail(QStringLiteral("path 가 필요합니다. 예: "
                               "{\"path\":\"C:/Autodraft/data/ai-test.cdb\"}"));
  const QFileInfo fi(raw);
  if (!fi.exists() || !fi.isFile())
    return fail(QStringLiteral("파일이 없습니다: %1").arg(raw));
  const QString suffix = fi.suffix().toLower();
  if (suffix != QLatin1String("cdb") && suffix != QLatin1String("cdt"))
    return fail(QStringLiteral("AutoDraft 도면(.cdb) 또는 템플릿(.cdt) 파일만 열 수 있습니다: %1")
                    .arg(fi.fileName()));
  const QString abs = QDir::cleanPath(fi.absoluteFilePath());

  // 이미 열려 있는 창인지 확인 (같은 파일을 두 번 열지 않는다)
  bool already = false;
  if (m_ctx->mdiArea()) {
    const QList<QMdiSubWindow *> subs = m_ctx->mdiArea()->subWindowList();
    for (int i = 0; i < subs.size(); ++i) {
      DrawSubWindow *dw = dynamic_cast<DrawSubWindow *>(subs.at(i));
      if (!dw)
        continue;
      const QString opened =
          QDir::cleanPath(dw->property("filePath").toString());
      if (!opened.isEmpty() && opened.compare(abs, Qt::CaseInsensitive) == 0) {
        m_ctx->mdiArea()->setActiveSubWindow(dw);
        already = true;
        break;
      }
    }
  }
  if (!already) {
    FileOpenCommand cmd(m_ctx);
    cmd.setFilePath(abs);
    cmd.execute();
  }
  emit drawingOpened();

  DrawSubWindow *active = m_ctx->activeDrawWindow();
  const QString activePath =
      active ? QDir::cleanPath(active->property("filePath").toString()) : QString();
  if (!active || activePath.compare(abs, Qt::CaseInsensitive) != 0)
    return fail(QStringLiteral("파일을 열지 못했습니다(또는 다른 도면이 활성 상태입니다): %1. "
                               "AutoDraft 화면에 오류 창이 떠 있는지 확인하세요.")
                    .arg(abs));

  MyGraphicsScene *scene = active->scene();
  int cadCount = 0;
  const QList<QGraphicsItem *> items = scene->items();
  for (int i = 0; i < items.size(); ++i)
    if (dynamic_cast<CadItem *>(items.at(i)))
      ++cadCount;
  QJsonArray layerNames;
  const QList<Layer> layers = m_ctx->layerManager()->getAllLayers();
  for (int i = 0; i < layers.size(); ++i)
    layerNames.append(layers.at(i).name());

  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("path"), abs);
  result.insert(QStringLiteral("alreadyOpen"), already);
  result.insert(QStringLiteral("entityCount"), cadCount);
  result.insert(QStringLiteral("drawingScale"), scene->drawingScale());
  result.insert(QStringLiteral("layers"), layerNames);
  result.insert(QStringLiteral("dimensionLayer"), scene->dimensionStyle().dimLineLayer);
  result.insert(QStringLiteral("note"),
                QStringLiteral("이 도면에서 계속 작업합니다. 저장은 도구가 없으므로 사용자가 "
                               "직접(Ctrl+S) 해야 하며, 저장하면 이 파일이 덮어써집니다."));
  return result;
}

QJsonObject AiBridgeServer::toolNewDrawing() {
  emit newDrawingRequested();
  MyGraphicsScene *scene = m_ctx ? m_ctx->activeScene() : nullptr;
  if (!scene)
    return fail(QStringLiteral("새 도면을 열지 못했습니다. AutoDraft 화면에서 "
                               "직접 새 도면을 만든 뒤 다시 시도하세요."));
  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("hasActiveDrawing"), true);
  return result;
}

QJsonObject AiBridgeServer::toolUndo() {
  if (!m_ctx || !m_ctx->undoStack())
    return fail(QStringLiteral("실행 취소 스택을 사용할 수 없습니다."));
  if (!m_ctx->undoStack()->canUndo())
    return fail(QStringLiteral("되돌릴 작업이 없습니다."));
  const QString text = m_ctx->undoStack()->undoText();
  m_ctx->undoStack()->undo();
  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("undone"), text);
  return result;
}

// 다시 실행 (Ctrl+Y 와 같음)
QJsonObject AiBridgeServer::toolRedo() {
  if (!m_ctx || !m_ctx->undoStack())
    return fail(QStringLiteral("실행 취소 스택을 사용할 수 없습니다."));
  if (!m_ctx->undoStack()->canRedo())
    return fail(QStringLiteral("다시 실행할 작업이 없습니다."));
  const QString text = m_ctx->undoStack()->redoText();
  m_ctx->undoStack()->redo();
  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("redone"), text);
  return result;
}

// ─────────────────────────────────────────────────────────────────────────────
// 헬퍼
// ─────────────────────────────────────────────────────────────────────────────

QJsonObject AiBridgeServer::fail(const QString &message) {
  QJsonObject o;
  o.insert(QStringLiteral("ok"), false);
  o.insert(QStringLiteral("error"), message);
  return o;
}

bool AiBridgeServer::readPoint(const QJsonValue &v, QPointF &out) {
  if (!v.isArray())
    return false;
  const QJsonArray a = v.toArray();
  if (a.size() != 2 || !a.at(0).isDouble() || !a.at(1).isDouble())
    return false;
  out = QPointF(a.at(0).toDouble(), a.at(1).toDouble());
  return true;
}

MyGraphicsScene *AiBridgeServer::requireScene(QJsonObject &errorOut) const {
  MyGraphicsScene *scene = m_ctx ? m_ctx->activeScene() : nullptr;
  if (!scene)
    errorOut = fail(QStringLiteral("열려 있는 도면이 없습니다. AutoDraft 에서 "
                                   "새 도면을 만들거나 파일을 연 뒤 다시 "
                                   "시도하세요."));
  return scene;
}

Layer *AiBridgeServer::resolveLayer(const QJsonObject &args,
                                    QJsonObject &errorOut) const {
  if (!m_ctx || !m_ctx->layerManager()) {
    errorOut = fail(QStringLiteral("레이어 관리자를 사용할 수 없습니다."));
    return nullptr;
  }
  LayerManager *lm = m_ctx->layerManager();
  const QString name = args.value(QStringLiteral("layer")).toString();
  Layer *layer = name.isEmpty() ? lm->getCurrentLayer() : lm->getLayer(name);
  if (!layer) {
    QStringList names;
    const QList<Layer> all = lm->getAllLayers();
    for (int i = 0; i < all.size(); ++i)
      names.append(all.at(i).name());
    errorOut = fail(QStringLiteral("레이어 '%1' 가 없습니다. 존재하는 레이어: %2")
                        .arg(name, names.join(QStringLiteral(", "))));
    return nullptr;
  }
  if (layer->isLayerLock()) {
    errorOut = fail(QStringLiteral("레이어 '%1' 는 잠겨 있어 객체를 추가할 수 "
                                   "없습니다. 다른 레이어를 지정하세요.")
                        .arg(layer->name()));
    return nullptr;
  }
  return layer;
}

// LineTool::finishLine 과 같은 규칙: 레이어 색·선두께·선종류를 펜에 반영
QPen AiBridgeServer::penForLayer(const Layer *layer) const {
  QPen pen(layer->color());
  pen.setWidthF(layer->weight());

  const QString linetype = layer->linetype();
  if (linetype == QLatin1String("Continuous") ||
      linetype == QLatin1String("Continous") || !m_ctx->lineTypeManager()) {
    pen.setStyle(Qt::SolidLine);
    return pen;
  }
  const QVector<qreal> pattern =
      m_ctx->lineTypeManager()->getQtDashPattern(linetype);
  if (pattern.isEmpty()) {
    pen.setStyle(Qt::SolidLine);
  } else {
    pen.setStyle(Qt::CustomDashLine);
    pen.setDashPattern(pattern);
  }
  return pen;
}

QJsonObject AiBridgeServer::placeItem(MyGraphicsScene *scene,
                                      QGraphicsItem *item, const Layer *layer) {
  if (!item)
    return fail(QStringLiteral("객체를 만들지 못했습니다."));

  if (CadItem *cad = dynamic_cast<CadItem *>(item))
    cad->setLayerName(layer->name());

  item->setParentItem(scene->getLayerRoot(layer->name()));
  // setParentItem 이 씬에 추가했을 수 있으므로 명령으로 관리하기 위해 잠시 제거
  if (item->scene() == scene)
    scene->removeItem(item);

  if (m_ctx->undoStack())
    m_ctx->undoStack()->push(new AddEntityCommand(scene, item));
  else
    scene->addItem(item);

  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("entity"), describeItem(item));
  return result;
}

int AiBridgeServer::idForItem(QGraphicsItem *item) {
  const QVariant existing = item->data(kAiHandleDataKey);
  if (existing.isValid())
    return existing.toInt();
  const int id = m_nextId++;
  item->setData(kAiHandleDataKey, id);
  return id;
}

QJsonObject AiBridgeServer::describeItem(QGraphicsItem *item) {
  QJsonObject o;
  o.insert(QStringLiteral("id"), idForItem(item));
  if (item->data(kGroupDataKey).isValid())
    o.insert(QStringLiteral("group"), item->data(kGroupDataKey).toString());

  CadItem *cad = dynamic_cast<CadItem *>(item);
  if (cad) {
    const QMap<QString, QVariant> props = cad->getProperties();
    o.insert(QStringLiteral("type"),
             props.value(QStringLiteral("Type")).toString());
    o.insert(QStringLiteral("layer"), cad->layerName());
    QJsonObject p;
    for (QMap<QString, QVariant>::const_iterator it = props.constBegin();
         it != props.constEnd(); ++it) {
      if (it.key() == QLatin1String("Type"))
        continue;
      p.insert(it.key(), QJsonValue::fromVariant(it.value()));
    }
    o.insert(QStringLiteral("props"), p);
  }

  // 자동 생성 선의 태그 (투상도·단면 외형·배치 선 등 — 어느 기능이 만든 선인지 확인용)
  const QString vt = item->data(MECH_VIEW_ID).toString();
  if (!vt.isEmpty())
    o.insert(QStringLiteral("viewTag"), vt);
  const QRectF box = item->sceneBoundingRect();
  QJsonArray bbox;
  bbox.append(box.left());
  bbox.append(box.top());
  bbox.append(box.width());
  bbox.append(box.height());
  o.insert(QStringLiteral("bbox"), bbox);
  return o;
}

// ─────────────────────────────────────────────────────────────────────────────
// [3D] 기존 레이어의 기준높이·높이 (3D Layer > 레이어 높이 설정과 같은 값)
// ─────────────────────────────────────────────────────────────────────────────
QJsonObject AiBridgeServer::toolSetLayerHeight(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  LayerManager *lm = m_ctx->layerManager();
  if (!lm)
    return fail(QStringLiteral("레이어 관리자를 찾을 수 없습니다."));
  const QString name = args.value(QStringLiteral("name")).toString().trimmed();
  Layer *layer = lm->getLayer(name);
  if (!layer)
    return fail(QStringLiteral("레이어 '%1' 이 없습니다. get_layers 로 확인하세요.").arg(name));
  if (!args.contains(QStringLiteral("elevation")) && !args.contains(QStringLiteral("height")))
    return fail(QStringLiteral("elevation(기준높이 mm) 또는 height(높이 mm) 중 하나 이상이 필요합니다."));
  if (args.contains(QStringLiteral("height")) &&
      args.value(QStringLiteral("height")).toDouble(-1.0) < 0.0)
    return fail(QStringLiteral("height 는 0 이상이어야 합니다 (0 = 높이 없음)."));
  if (args.contains(QStringLiteral("elevation")))
    layer->setElevation(args.value(QStringLiteral("elevation")).toDouble());
  if (args.contains(QStringLiteral("height")))
    layer->setHeight(args.value(QStringLiteral("height")).toDouble());
  emit lm->layerPropertyChanged(name);

  QJsonObject info;
  info.insert(QStringLiteral("name"), name);
  info.insert(QStringLiteral("elevation"), layer->elevation());
  info.insert(QStringLiteral("height"), layer->height());
  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("layer"), info);
  return result;
}

static QJsonArray ringToJson(const QPolygonF &ring) {
  QJsonArray arr;
  for (int i = 0; i < ring.size(); ++i) {
    QJsonArray p;
    p.append(qRound(ring.at(i).x() * 10.0) / 10.0);
    p.append(qRound(ring.at(i).y() * 10.0) / 10.0);
    arr.append(p);
  }
  return arr;
}

// ─────────────────────────────────────────────────────────────────────────────
// [3D] 2단계 모델 추출: 레이어별 벽 요약·개구부·경고 (+ 선택 시 형상)
// ─────────────────────────────────────────────────────────────────────────────
QJsonObject AiBridgeServer::toolGetModel3D(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  const Model3D model = BuildingModel3D::build(scene, m_ctx->layerManager());
  const bool withGeometry = args.value(QStringLiteral("includeGeometry")).toBool(false);
  const int maxSolids = args.value(QStringLiteral("maxSolids")).toInt(50);

  QJsonObject perLayer;
  QJsonArray solids;
  for (int i = 0; i < model.solids.size(); ++i) {
    const Model3DSolid &s = model.solids.at(i);
    QJsonObject lo = perLayer.value(s.layer).toObject();
    const QString kindKey = s.kind == Model3DSolid::Wall ? QStringLiteral("wall")
                                                          : QStringLiteral("openingFill");
    lo.insert(kindKey + QStringLiteral("Count"), lo.value(kindKey + QStringLiteral("Count")).toInt() + 1);
    lo.insert(kindKey + QStringLiteral("PlanAreaM2"),
              lo.value(kindKey + QStringLiteral("PlanAreaM2")).toDouble() + s.planArea() / 1e6);
    lo.insert(kindKey + QStringLiteral("VolumeM3"),
              lo.value(kindKey + QStringLiteral("VolumeM3")).toDouble() + s.volume() / 1e9);
    perLayer.insert(s.layer, lo);

    if (withGeometry && solids.size() < maxSolids) {
      QJsonObject so;
      so.insert(QStringLiteral("kind"), kindKey);
      so.insert(QStringLiteral("layer"), s.layer);
      so.insert(QStringLiteral("z0"), s.z0);
      so.insert(QStringLiteral("z1"), s.z1);
      so.insert(QStringLiteral("planAreaM2"), s.planArea() / 1e6);
      QJsonArray rings;
      for (int r = 0; r < s.rings.size(); ++r)
        rings.append(ringToJson(s.rings.at(r)));
      so.insert(QStringLiteral("rings"), rings);
      if (!s.openingId.isEmpty())
        so.insert(QStringLiteral("openingId"), s.openingId);
      solids.append(so);
    }
  }

  QJsonArray openings;
  for (int i = 0; i < model.openings.size(); ++i) {
    const Model3DOpening &o = model.openings.at(i);
    QJsonObject oo;
    oo.insert(QStringLiteral("name"), o.name);
    oo.insert(QStringLiteral("type"), o.type);
    oo.insert(QStringLiteral("width"), o.width);
    oo.insert(QStringLiteral("depth"), o.depth);
    oo.insert(QStringLiteral("sillHeight"), o.sill);
    oo.insert(QStringLiteral("openingHeight"), o.height);
    oo.insert(QStringLiteral("hosted"), o.hosted);
    if (o.hosted) {
      oo.insert(QStringLiteral("hostLayer"), o.hostLayer);
      oo.insert(QStringLiteral("hostZ0"), o.hostZ0);
      oo.insert(QStringLiteral("hostZ1"), o.hostZ1);
    }
    if (withGeometry)
      oo.insert(QStringLiteral("footprint"), ringToJson(o.footprint));
    openings.append(oo);
  }

  QJsonArray warnings;
  for (int i = 0; i < model.warnings.size(); ++i) {
    const Model3DWarning &w = model.warnings.at(i);
    QJsonObject wo;
    wo.insert(QStringLiteral("message"), w.message);
    if (!w.at.isNull()) {
      QJsonArray at;
      at.append(qRound(w.at.x()));
      at.append(qRound(w.at.y()));
      wo.insert(QStringLiteral("at"), at);
    }
    warnings.append(wo);
  }

  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("heightLayers"), QJsonArray::fromStringList(model.layers));
  result.insert(QStringLiteral("segmentCount"), model.segmentCount);
  result.insert(QStringLiteral("faceCount"), model.faceCount);
  result.insert(QStringLiteral("openEndCount"), model.openEndCount);
  result.insert(QStringLiteral("autoCapCount"), model.autoCapCount);
  result.insert(QStringLiteral("perLayer"), perLayer);
  result.insert(QStringLiteral("openings"), openings);
  result.insert(QStringLiteral("warnings"), warnings);
  if (withGeometry)
    result.insert(QStringLiteral("solids"), solids);
  result.insert(QStringLiteral("summary"), BuildingModel3D::summaryText(model));
  return result;
}

// ─────────────────────────────────────────────────────────────────────────────
// [3D] 3D 보기 창을 열고(재사용) 현재 화면을 PNG 로 저장한다
//   preset: iso(기본) | top | front | side, 또는 yaw/pitch(도)로 직접 지정
// ─────────────────────────────────────────────────────────────────────────────
QJsonObject AiBridgeServer::toolView3D(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  if (args.contains(QStringLiteral("radialSteps")))
    MechModel3D::setRadialSteps(args.value(QStringLiteral("radialSteps")).toInt(64));
  Model3DWindow *win = Model3DWindow::instance(m_ctx, nullptr);
  win->setMode(args.value(QStringLiteral("mode")).toString() == QLatin1String("mechanical")
                   ? Model3DWindow::Mechanical
                   : Model3DWindow::Architecture);
  if (args.contains(QStringLiteral("standUp")))          // 세우기 설정 (도면에 기억)
    MechModel3D::setStandUp(scene, args.value(QStringLiteral("standUp")).toBool());
  win->showDrawing(m_ctx->activeDrawWindow(), true);
  QStringList unknownParts;
  if (win->mode() == Model3DWindow::Mechanical) {
    // parts = ["축-1", ...] 이면 그 부품만, 없으면 전체
    QStringList names;
    const QJsonArray pa = args.value(QStringLiteral("parts")).toArray();
    for (int i = 0; i < pa.size(); ++i)
      names << pa.at(i).toString();
    if (names.isEmpty())
      win->showOnlyParts(QSet<QString>());
    else
      win->showOnlyPartNames(names, &unknownParts);
  }
  win->show();
  win->raise();

  const QString preset = args.value(QStringLiteral("preset")).toString(QStringLiteral("iso"));
  if (preset == QLatin1String("top"))
    win->view()->setPreset(Model3DView::Top);
  else if (preset == QLatin1String("front"))
    win->view()->setPreset(Model3DView::Front);
  else if (preset == QLatin1String("side"))
    win->view()->setPreset(Model3DView::Side);
  else if (preset == QLatin1String("xy"))   // 도면 축 평면 (세우든 눕히든 xy = 도면과 같은 모습)
    win->view()->setPreset(Model3DView::PlaneXY);
  else if (preset == QLatin1String("xz"))
    win->view()->setPreset(Model3DView::PlaneXZ);
  else if (preset == QLatin1String("yz"))
    win->view()->setPreset(Model3DView::PlaneYZ);
  else
    win->view()->setPreset(Model3DView::Iso);
  if (args.contains(QStringLiteral("yaw")) || args.contains(QStringLiteral("pitch")))
    win->view()->setOrbit(args.value(QStringLiteral("yaw")).toDouble(IsoDrawing::kIsoYawDeg),
                          args.value(QStringLiteral("pitch")).toDouble(IsoDrawing::kIsoPitchDeg));

  QCoreApplication::processEvents();
  const QImage img = win->view()->grabFramebuffer();
  const QString path = QDir::tempPath() + QStringLiteral("/autodraft_3d.png");
  if (img.isNull() || !img.save(path))
    return fail(QStringLiteral("3D 화면을 저장하지 못했습니다."));

  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("path"), QDir::fromNativeSeparators(path));
  result.insert(QStringLiteral("sizePx"), QStringLiteral("%1x%2").arg(img.width()).arg(img.height()));
  if (win->mode() == Model3DWindow::Mechanical) {
    result.insert(QStringLiteral("standUp"), MechModel3D::standUp(scene));
    result.insert(QStringLiteral("visibleParts"), QJsonArray::fromStringList(win->visiblePartNames()));
    if (!unknownParts.isEmpty())
      result.insert(QStringLiteral("unknownParts"), QJsonArray::fromStringList(unknownParts));
  }
  return result;
}

// ─────────────────────────────────────────────────────────────────────────────
// [3D] 3D 모델을 OBJ(+MTL, 단위 m)로 저장하고, 원하면 Blender 로 연다
// ─────────────────────────────────────────────────────────────────────────────
QJsonObject AiBridgeServer::toolExport3DObj(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  const bool mech = args.value(QStringLiteral("mode")).toString() == QLatin1String("mechanical");
  if (args.contains(QStringLiteral("radialSteps")))
    MechModel3D::setRadialSteps(args.value(QStringLiteral("radialSteps")).toInt(64));
  Model3D model = mech ? MechModel3D::build(scene) : BuildingModel3D::build(scene, m_ctx->layerManager());
  // 기계용: parts = ["축-1", ...] 이면 그 부품(커터·합침 포함)만
  QStringList allPartNames, unknownParts;
  if (mech) {
    const QList<MechModel3D::PartEntry> entries = MechModel3D::partList(model);
    for (int i = 0; i < entries.size(); ++i)
      allPartNames << entries.at(i).name;
    const QJsonArray pa = args.value(QStringLiteral("parts")).toArray();
    if (!pa.isEmpty()) {
      QSet<QString> want;
      for (int n = 0; n < pa.size(); ++n) {
        bool found = false;
        for (int i = 0; i < entries.size(); ++i)
          if (entries.at(i).name == pa.at(n).toString()) {
            want.insert(entries.at(i).id);
            found = true;
          }
        if (!found)
          unknownParts << pa.at(n).toString();
      }
      QSet<QString> hidden;
      for (int i = 0; i < entries.size(); ++i)
        if (!want.contains(entries.at(i).id))
          hidden.insert(entries.at(i).id);
      model = MechModel3D::filtered(model, hidden);
    }
  }
  QString path = args.value(QStringLiteral("path")).toString().trimmed();
  if (path.isEmpty())
    path = Model3DExport::tempObjPath(QStringLiteral("autodraft_model"));
  if (!path.endsWith(QStringLiteral(".obj"), Qt::CaseInsensitive))
    path += QStringLiteral(".obj");
  QString error;
  if (!Model3DExport::writeObj(model, path, &error))
    return fail(error);
  QString script;
  if (!Model3DExport::writeBlenderScript(path, &script, &error))
    return fail(error);

  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("objPath"), QDir::fromNativeSeparators(path));
  result.insert(QStringLiteral("blenderScript"), QDir::fromNativeSeparators(script));
  result.insert(QStringLiteral("solidCount"), int(model.solids.size()));
  result.insert(QStringLiteral("openingCount"), int(model.openings.size()));
  QJsonArray partNames;
  for (int i = 0; i < model.meshes.size(); ++i)
    partNames.append(model.meshes.at(i).name);
  result.insert(QStringLiteral("meshParts"), partNames);
  if (mech) {
    result.insert(QStringLiteral("allParts"), QJsonArray::fromStringList(allPartNames));
    if (!unknownParts.isEmpty())
      result.insert(QStringLiteral("unknownParts"), QJsonArray::fromStringList(unknownParts));
  }
  result.insert(QStringLiteral("radialSteps"), MechModel3D::radialSteps());
  const QString exe = Model3DExport::findBlenderExe();
  result.insert(QStringLiteral("blenderExe"), QDir::fromNativeSeparators(exe));
  if (args.value(QStringLiteral("openBlender")).toBool(false)) {
    if (!Model3DExport::openInBlender(path, exe, &error))
      return fail(error);
    result.insert(QStringLiteral("blenderStarted"), true);
  }
  return result;
}

// ─────────────────────────────────────────────────────────────────────────────
// 기계 Tools 의 축(ShaftTool)을 설정창 없이 배치한다. 배치되면 3D 기계용 파라미터도 함께 저장된다.
//   at = 왼쪽 끝면 중심, segments = [{diameter, length, chamferLeft, chamferRight, fit}],
//   segments[i].keyway = {type:"open"|"closed", ref:"center"|"left"|"right", offset, length, width, center, depth, positions:["top"|"center"|"bottom"]}
//     (width·depth 를 빼면 KS 평행키 표준값, 끝 열림의 ref 는 열린 쪽)
//   thread = {side:"none"|"left"|"right"|"both", length, pitch, left:{length,pitch}, right:{length,pitch}}
//   옛 형식 leftEnd/rightEnd = {type:"keyway"|"thread", ...} 도 받는다 (키홈 → 끝 구간 끝 열림, 나사 → 그 끝)
// ─────────────────────────────────────────────────────────────────────────────
static bool readShaftKeyway(const QJsonObject &o, int index, int segCount, double diameter, ShaftKeyway &k,
                            QString &err) {
  k = ShaftKeyway();
  k.enabled = true;
  const QString type = o.value(QStringLiteral("type")).toString(QString());
  const QString ref = o.value(QStringLiteral("ref")).toString(QString());
  if (type.isEmpty())
    k.type = (index == 0 || index == segCount - 1) && !ref.isEmpty() && ref != QLatin1String("center")
                 ? ShaftKeywayType::Open
                 : ShaftKeywayType::Closed;
  else if (type == QLatin1String("open"))
    k.type = ShaftKeywayType::Open;
  else if (type == QLatin1String("closed"))
    k.type = ShaftKeywayType::Closed;
  else {
    err = QStringLiteral("keyway.type 은 open, closed 중 하나입니다.");
    return false;
  }
  if (ref.isEmpty()) {
    if (k.type == ShaftKeywayType::Open)
      k.ref = (index == 0) ? ShaftKeywayRef::Left : ShaftKeywayRef::Right;
    else
      k.ref = ShaftKeywayRef::Center;
  } else if (ref == QLatin1String("center")) {
    k.ref = ShaftKeywayRef::Center;
  } else if (ref == QLatin1String("left")) {
    k.ref = ShaftKeywayRef::Left;
  } else if (ref == QLatin1String("right")) {
    k.ref = ShaftKeywayRef::Right;
  } else {
    err = QStringLiteral("keyway.ref 는 center, left, right 중 하나입니다.");
    return false;
  }
  double stdW = 0.0, stdD = 0.0;
  if (!ShaftKeyway::standardSize(diameter, stdW, stdD)) {
    stdW = 5.0;
    stdD = 3.0;
  }
  const double width = o.value(QStringLiteral("width")).toDouble(stdW);
  k.upper = width * 0.5;
  k.lower = width * 0.5;
  k.center = o.value(QStringLiteral("center")).toDouble(0.0);
  k.offset = o.value(QStringLiteral("offset")).toDouble(0.0);
  k.length = o.value(QStringLiteral("length")).toDouble(14.0);
  k.sectionDepth = o.value(QStringLiteral("depth")).toDouble(stdD);
  // 표시 위치: positions:["top","center","bottom"] (겹쳐 가능). 옛 section:true 는 상단.
  const QJsonValue posV = o.value(QStringLiteral("positions"));
  if (posV.isArray()) {
    k.posTop = k.posCenter = k.posBottom = false;
    const QJsonArray arr = posV.toArray();
    for (int i = 0; i < arr.size(); ++i) {
      const QString ps = arr.at(i).toString();
      if (ps == QLatin1String("top"))
        k.posTop = true;
      else if (ps == QLatin1String("center"))
        k.posCenter = true;
      else if (ps == QLatin1String("bottom"))
        k.posBottom = true;
      else {
        err = QStringLiteral("keyway.positions 는 top, center, bottom 중에서 고릅니다.");
        return false;
      }
    }
  } else if (o.value(QStringLiteral("section")).toBool(false)) {
    k.posTop = true;
    k.posCenter = false;
  }
  return true;
}

static void readThreadSize(const QJsonObject &o, ShaftThread &t) {
  t.length = o.value(QStringLiteral("length")).toDouble(t.length);
  t.pitch = o.value(QStringLiteral("pitch")).toDouble(t.pitch);
}

static bool readShaftThread(const QJsonValue &v, ShaftParams &p, QString &err) {
  if (!v.isObject())
    return true;
  const QJsonObject o = v.toObject();
  const QString side = o.value(QStringLiteral("side")).toString(QStringLiteral("none"));
  if (side == QLatin1String("none"))
    p.threadSide = ShaftThreadSide::None;
  else if (side == QLatin1String("left"))
    p.threadSide = ShaftThreadSide::Left;
  else if (side == QLatin1String("right"))
    p.threadSide = ShaftThreadSide::Right;
  else if (side == QLatin1String("both"))
    p.threadSide = ShaftThreadSide::Both;
  else {
    err = QStringLiteral("thread.side 는 none, left, right, both 중 하나입니다.");
    return false;
  }
  p.leftThread = ShaftThread();
  p.rightThread = ShaftThread();
  readThreadSize(o, p.leftThread);
  readThreadSize(o, p.rightThread);
  readThreadSize(o.value(QStringLiteral("left")).toObject(), p.leftThread);
  readThreadSize(o.value(QStringLiteral("right")).toObject(), p.rightThread);
  return true;
}

// 옛 형식 끝단 {type:"keyway"|"thread"|"none", ...}
static bool readLegacyShaftEnd(const QJsonValue &v, int side, ShaftParams &p, QString &err) {
  if (!v.isObject() || p.segments.isEmpty())
    return true;
  const QJsonObject o = v.toObject();
  const QString type = o.value(QStringLiteral("type")).toString(QStringLiteral("none"));
  if (type == QLatin1String("none"))
    return true;
  if (type == QLatin1String("keyway")) {
    const int idx = (side == 0) ? 0 : int(p.segments.size()) - 1;
    QJsonObject ko = o;
    ko.insert(QStringLiteral("type"), QStringLiteral("open"));
    ko.insert(QStringLiteral("ref"), side == 0 ? QStringLiteral("left") : QStringLiteral("right"));
    return readShaftKeyway(ko, idx, int(p.segments.size()), p.segments.at(idx).diameter, p.segments[idx].keyway,
                           err);
  }
  if (type == QLatin1String("thread")) {
    ShaftThread &t = (side == 0) ? p.leftThread : p.rightThread;
    t = ShaftThread();
    readThreadSize(o, t);
    const bool other = p.hasThread(1 - side);
    p.threadSide = other ? ShaftThreadSide::Both : (side == 0 ? ShaftThreadSide::Left : ShaftThreadSide::Right);
    return true;
  }
  err = QStringLiteral("끝단 type 은 none, keyway, thread 중 하나입니다.");
  return false;
}

QJsonObject AiBridgeServer::toolCreateShaft(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  QPointF at;
  if (!readPoint(args.value(QStringLiteral("at")), at))
    return fail(QStringLiteral("at 은 축 왼쪽 끝면 중심 [x, y] 입니다. 예: {\"at\":[0,0],\"segments\":"
                               "[{\"diameter\":20,\"length\":30},{\"diameter\":25,\"length\":40}]}"));

  ShaftParams p = ShaftParams::sample();
  if (args.contains(QStringLiteral("segments"))) {
    const QJsonArray segs = args.value(QStringLiteral("segments")).toArray();
    if (segs.isEmpty())
      return fail(QStringLiteral("segments 가 비어 있습니다."));
    p.segments.clear();
    for (int i = 0; i < segs.size(); ++i) {
      const QJsonObject o = segs.at(i).toObject();
      ShaftSegment s;
      s.diameter = o.value(QStringLiteral("diameter")).toDouble(20.0);
      s.length = o.value(QStringLiteral("length")).toDouble(20.0);
      s.chamferLeft = o.value(QStringLiteral("chamferLeft")).toDouble(0.0);
      s.chamferRight = o.value(QStringLiteral("chamferRight")).toDouble(0.0);
      s.fit = o.value(QStringLiteral("fit")).toString();
      p.segments << s;
    }
    p.threadSide = ShaftThreadSide::None;
    QString kwErr;
    for (int i = 0; i < segs.size(); ++i) {
      const QJsonValue kv = segs.at(i).toObject().value(QStringLiteral("keyway"));
      if (!kv.isObject())
        continue;
      if (!readShaftKeyway(kv.toObject(), i, int(segs.size()), p.segments.at(i).diameter, p.segments[i].keyway,
                           kwErr))
        return fail(QStringLiteral("구간 %1: %2").arg(i + 1).arg(kwErr));
    }
  }
  QString endErr;
  if (!readShaftThread(args.value(QStringLiteral("thread")), p, endErr) ||
      !readLegacyShaftEnd(args.value(QStringLiteral("leftEnd")), 0, p, endErr) ||
      !readLegacyShaftEnd(args.value(QStringLiteral("rightEnd")), 1, p, endErr))
    return fail(endErr);
  if (args.contains(QStringLiteral("dimensions"))) {
    const bool dims = args.value(QStringLiteral("dimensions")).toBool(true);
    p.diameterDims = dims;
    p.lengthDims = dims;
  }
  const QStringList problems = ShaftBuilder::validate(p);
  if (!problems.isEmpty())
    return fail(QStringLiteral("축 입력 오류: %1").arg(problems.join(QStringLiteral(" / "))));

  const QSet<QGraphicsItem *> before = snapshotItems(scene);
  {
    SnapSuspender guard(m_ctx->snapManager());
    ShaftTool *tool = new ShaftTool();
    ShaftTool::setHeadlessParams(p);
    m_ctx->startTool(tool);
    ShaftTool::clearHeadless();
    tool->mousePress(at, Qt::LeftButton);
    m_ctx->finishCurrentTool();
  }
  QJsonObject result = newItemsResult(scene, before, QStringLiteral("축이 만들어지지 않았습니다."));
  if (!result.value(QStringLiteral("ok")).toBool())
    return result;
  QJsonObject used;
  used.insert(QStringLiteral("segmentCount"), int(p.segments.size()));
  used.insert(QStringLiteral("totalLength"), p.totalLength());
  used.insert(QStringLiteral("maxDiameter"), p.maxDiameter());
  result.insert(QStringLiteral("paramsUsed"), used);
  result.insert(QStringLiteral("note"),
                QStringLiteral("3D 는 view_3d / export_3d_obj 에 mode=\"mechanical\" 로 확인합니다."));
  return result;
}

// ─────────────────────────────────────────────────────────────────────────────
// 기계 Tools 의 깊은 홈 볼베어링을 설정창 없이 배치 (3D 기계용 파라미터도 저장)
//   at = 베어링 중심, angle = 축선 방향(도), name = 호칭번호(69 계열, 예 "6904") 또는 d/D/B/r 직접
// ─────────────────────────────────────────────────────────────────────────────
// ─────────────────────────────────────────────────────────────────────────────
// [3D 기계용] 해칭 단면 + 회전축 → 회전체 (메뉴 "단면 회전체 만들기" 와 같은 등록)
//   hatchAt = 해칭 안쪽 점 목록, axis = [[x,y],[x,y]], name, fits = [{hole, diameter, fit}]
// ─────────────────────────────────────────────────────────────────────────────
QJsonObject AiBridgeServer::toolCreateRevolve(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  const QJsonArray at = args.value(QStringLiteral("hatchAt")).toArray();
  const QJsonArray ax = args.value(QStringLiteral("axis")).toArray();
  QPointF a0, a1;
  // 영역 방식: area = {box:[x,y,w,h], picks:[[x,y],…]} (picks 생략 = 복합모양)
  if (args.contains(QStringLiteral("area"))) {
    const QJsonObject ar = args.value(QStringLiteral("area")).toObject();
    const QJsonArray b = ar.value(QStringLiteral("box")).toArray();
    if (b.size() != 4 || ax.size() != 2 || !readPoint(ax.at(0), a0) || !readPoint(ax.at(1), a1))
      return fail(QStringLiteral("area.box = [x, y, 폭, 높이], axis = 회전축 두 점이 필요합니다."));
    const QRectF box = QRectF(b.at(0).toDouble(), b.at(1).toDouble(), b.at(2).toDouble(), b.at(3).toDouble()).normalized();
    QList<QPointF> picks;
    const QJsonArray pj = ar.value(QStringLiteral("picks")).toArray();
    for (int i = 0; i < pj.size(); ++i) {
      QPointF p;
      if (readPoint(pj.at(i), p))
        picks << p;
    }
    const QPainterPath region = RevolveProfile::areaRegion(scene, box, picks);
    if (region.isEmpty())
      return fail(QStringLiteral("닫힌 공간을 찾지 못했습니다 (box 안 객체·picks 점 확인)."));
    RevolveProfile::normalizeAxis(a0, a1);
    const QString sideStr = args.value(QStringLiteral("side")).toString(QStringLiteral("auto"));
    const int side = sideStr == QLatin1String("upper") ? RevolveProfile::SideUpper
                     : sideStr == QLatin1String("lower") ? RevolveProfile::SideLower
                                                         : RevolveProfile::SideAuto;
    bool hasUp = false, hasLo = false, symmetric = true;
    RevolveProfile::sideInfo(QList<QPainterPath>{region}, a0, a1, hasUp, hasLo, symmetric);
    if (side == RevolveProfile::SideAuto && hasUp && hasLo && !symmetric)
      return fail(QStringLiteral("회전축 위쪽과 아래쪽 단면 모양이 다릅니다. side 를 \"upper\" 또는 \"lower\" 로 지정하세요."));
    QMap<QString, QString> fits;
    const QJsonArray fa = args.value(QStringLiteral("fits")).toArray();
    for (int i = 0; i < fa.size(); ++i) {
      const QJsonObject o = fa.at(i).toObject();
      fits.insert(RevolveCylinder::keyFor(o.value(QStringLiteral("hole")).toBool(),
                                          o.value(QStringLiteral("diameter")).toDouble()),
                  o.value(QStringLiteral("fit")).toString());
    }
    const QString existing = RevolveProfile::findExisting(scene, QList<QGraphicsItem *>(), a0, a1, region);
    QString name = args.value(QStringLiteral("name")).toString().trimmed();
    if (!existing.isEmpty()) {
      const SymbolInfo info = scene->symbolRegistry()->symbolInfo(existing);
      if (name.isEmpty())
        name = info.props.value(QStringLiteral("Name")).toString();
      if (!args.contains(QStringLiteral("fits")))
        fits = RevolveProfile::fitsFromJson(info.props.value(QStringLiteral("Fits")).toString());
    }
    if (name.isEmpty())
      name = QStringLiteral("회전체");
    QUndoStack *undo = m_ctx->undoStack();
    if (undo)
      undo->beginMacro(QStringLiteral("단면 회전체"));
    QString error;
    const QString uuid = RevolveProfile::registerRevolveArea(scene, undo, box, picks, region, a0, a1, name, fits, side,
                                                             existing, &error);
    if (!uuid.isEmpty())
      ProjectionView::setMirror(m_ctx, scene, uuid, args.value(QStringLiteral("mirror")).toBool(true));
    if (undo)
      undo->endMacro();
    if (uuid.isEmpty())
      return fail(error);
    const QList<RevolveCylinder> cyls = RevolveProfile::mergedByKey(
        RevolveProfile::cylinders(RevolveProfile::sectionLoops(QList<QPainterPath>{region}, a0, a1, side)));
    QJsonObject result;
    result.insert(QStringLiteral("ok"), true);
    result.insert(QStringLiteral("source"), QStringLiteral("area"));
    result.insert(QStringLiteral("updated"), !existing.isEmpty());
    result.insert(QStringLiteral("symmetric"), symmetric);
    QJsonArray cj;
    for (int i = 0; i < cyls.size(); ++i) {
      QJsonObject o;
      o.insert(QStringLiteral("hole"), cyls.at(i).hole);
      o.insert(QStringLiteral("diameter"), cyls.at(i).diameter);
      o.insert(QStringLiteral("length"), cyls.at(i).x1 - cyls.at(i).x0);
      o.insert(QStringLiteral("fit"), fits.value(cyls.at(i).key()));
      cj.append(o);
    }
    result.insert(QStringLiteral("cylinders"), cj);
    return result;
  }
  if (at.isEmpty() || ax.size() != 2 || !readPoint(ax.at(0), a0) || !readPoint(ax.at(1), a1))
    return fail(QStringLiteral("hatchAt = 해칭 안쪽 점 [[x,y],…], axis = 회전축 두 점 [[x,y],[x,y]] 이 필요합니다."));

  QList<QGraphicsItem *> hatches;
  for (int i = 0; i < at.size(); ++i) {
    QPointF p;
    if (!readPoint(at.at(i), p))
      return fail(QStringLiteral("hatchAt[%1] 이 점 [x, y] 가 아닙니다.").arg(i));
    const QList<QGraphicsItem *> items = scene->items(QRectF(p.x() - 0.5, p.y() - 0.5, 1.0, 1.0));
    HatchItem *found = nullptr;
    for (int k = 0; k < items.size() && !found; ++k) {
      HatchItem *h = dynamic_cast<HatchItem *>(items.at(k));
      if (h && h->sceneTransform().map(h->geometryPath()).contains(p))
        found = h;
    }
    if (!found)
      return fail(QStringLiteral("hatchAt[%1] (%2, %3) 에 해칭이 없습니다.").arg(i).arg(p.x()).arg(p.y()));
    if (!hatches.contains(found))
      hatches << found;
  }

  QMap<QString, QString> fits;
  const QJsonArray fa = args.value(QStringLiteral("fits")).toArray();
  for (int i = 0; i < fa.size(); ++i) {
    const QJsonObject o = fa.at(i).toObject();
    fits.insert(RevolveCylinder::keyFor(o.value(QStringLiteral("hole")).toBool(),
                                        o.value(QStringLiteral("diameter")).toDouble()),
                o.value(QStringLiteral("fit")).toString());
  }
  QString name = args.value(QStringLiteral("name")).toString().trimmed();

  RevolveProfile::normalizeAxis(a0, a1);
  QList<QPainterPath> paths;
  for (int i = 0; i < hatches.size(); ++i)
    paths << hatches.at(i)->sceneTransform().map(static_cast<HatchItem *>(hatches.at(i))->geometryPath());
  const QString sideStr = args.value(QStringLiteral("side")).toString(QStringLiteral("auto"));
  int side = RevolveProfile::SideAuto;
  if (sideStr == QLatin1String("upper"))
    side = RevolveProfile::SideUpper;
  else if (sideStr == QLatin1String("lower"))
    side = RevolveProfile::SideLower;
  bool hasUp = false, hasLo = false, symmetric = true;
  RevolveProfile::sideInfo(paths, a0, a1, hasUp, hasLo, symmetric);
  if (side == RevolveProfile::SideAuto && hasUp && hasLo && !symmetric)
    return fail(QStringLiteral("회전축 위쪽과 아래쪽 단면 모양이 다릅니다. side 를 \"upper\" 또는 \"lower\" 로 지정하세요."));
  const QList<RevolveCylinder> cyls =
      RevolveProfile::mergedByKey(RevolveProfile::cylinders(RevolveProfile::sectionLoops(paths, a0, a1, side)));
  const QString existing = RevolveProfile::findExisting(scene, hatches, a0, a1);
  if (!existing.isEmpty()) {
    const SymbolInfo info = scene->symbolRegistry()->symbolInfo(existing);
    if (name.isEmpty())
      name = info.props.value(QStringLiteral("Name")).toString();
    if (!args.contains(QStringLiteral("fits")))
      fits = RevolveProfile::fitsFromJson(info.props.value(QStringLiteral("Fits")).toString());
  }
  if (name.isEmpty())
    name = QStringLiteral("회전체");

  QUndoStack *undo = m_ctx->undoStack();
  if (undo)
    undo->beginMacro(QStringLiteral("단면 회전체"));
  QString error;
  const QString uuid = RevolveProfile::registerRevolve(scene, undo, hatches, a0, a1, name, fits, side, existing, &error);
  if (!uuid.isEmpty())
    ProjectionView::setMirror(m_ctx, scene, uuid, args.value(QStringLiteral("mirror")).toBool(true));
  if (undo)
    undo->endMacro();
  if (uuid.isEmpty())
    return fail(error);

  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("hatchCount"), int(hatches.size()));
  result.insert(QStringLiteral("updated"), !existing.isEmpty());
  result.insert(QStringLiteral("symmetric"), symmetric);
  QJsonArray cj;
  for (int i = 0; i < cyls.size(); ++i) {
    QJsonObject o;
    o.insert(QStringLiteral("hole"), cyls.at(i).hole);
    o.insert(QStringLiteral("diameter"), cyls.at(i).diameter);
    o.insert(QStringLiteral("length"), cyls.at(i).x1 - cyls.at(i).x0);
    o.insert(QStringLiteral("fit"), fits.value(cyls.at(i).key()));
    cj.append(o);
  }
  result.insert(QStringLiteral("cylinders"), cj);
  result.insert(QStringLiteral("note"), QStringLiteral("3D 는 view_3d / export_3d_obj 에 mode=\"mechanical\" 로 확인합니다."));
  return result;
}

// ─────────────────────────────────────────────────────────────────────────────
// [3D 기계용] 투상도: part = 부품 이름(예 "하우징-1"), kind = left|right|top, at = 놓을 점
// ─────────────────────────────────────────────────────────────────────────────
// 베어링 넣기: at = 축 구간 위 점(붙일 턱 쪽 끝 가까이), type = deepgroove|angular|selfaligning|cylindrical|spherical|tapered, name(생략 = 첫 "맞음"), k5, dims
QJsonObject AiBridgeServer::toolInsertBearing(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  QPointF at;
  if (!readPoint(args.value(QStringLiteral("at")), at))
    return fail(QStringLiteral("at = 축 구간 위 점 [x, y] 가 필요합니다."));
  BearingInsertPlan pl;
  if (!BearingInsertTool::planAt(scene, at, 2.0, pl))
    return fail(QStringLiteral("그 점 근처에 축 외형이 없습니다."));
  const QString type = args.value(QStringLiteral("type")).toString();
  InsertBearingKind kind = InsertBearingKind::DeepGroove;
  if (type == QLatin1String("tapered"))
    kind = InsertBearingKind::TaperedRoller;
  else if (type == QLatin1String("angular"))
    kind = InsertBearingKind::AngularContact;
  else if (type == QLatin1String("selfaligning"))
    kind = InsertBearingKind::SelfAligning;
  else if (type == QLatin1String("cylindrical"))
    kind = InsertBearingKind::CylindricalRoller;
  else if (type == QLatin1String("spherical"))
    kind = InsertBearingKind::SphericalRoller;
  const QList<BearingFitCheck> cands = BearingInsertTool::candidates(pl, kind);
  QJsonArray list;
  QString name = args.value(QStringLiteral("name")).toString();
  for (int i = 0; i < cands.size(); ++i) {
    list.append(QStringLiteral("%1 %2×%3×%4 %5").arg(cands.at(i).name).arg(cands.at(i).d).arg(cands.at(i).D)
                    .arg(cands.at(i).W).arg(cands.at(i).note));
    if (name.isEmpty() && cands.at(i).ok)
      name = cands.at(i).name;
  }
  if (name.isEmpty() && !cands.isEmpty())
    name = cands.first().name;
  if (name.isEmpty())
    return fail(QStringLiteral("안지름이 맞는 규격이 없습니다."));
  double centerX = qQNaN();
  if (args.contains(QStringLiteral("distance")))
    centerX = BearingInsertTool::centerFor(pl, BearingInsertTool::widthOf(kind, name),
                                           args.value(QStringLiteral("from")).toString() != QLatin1String("end"),
                                           args.value(QStringLiteral("distance")).toDouble());
  const QString placed = BearingInsertTool::insert(m_ctx, scene, pl, kind, name,
                                                   args.value(QStringLiteral("k5")).toBool(false), centerX);
  QJsonObject result;
  result.insert(QStringLiteral("ok"), !placed.isEmpty());
  result.insert(QStringLiteral("placed"), placed);
  result.insert(QStringLiteral("segment"), pl.pick.seg + 1);
  result.insert(QStringLiteral("side"), pl.leftSide ? QStringLiteral("left") : QStringLiteral("right"));
  result.insert(QStringLiteral("shoulderD"), pl.shoulderD);
  result.insert(QStringLiteral("candidates"), list);
  return result;
}

// 축 위 한 점(at)의 구간: 그 점 근처의 축 외형 → ShaftPick (도면 강조·말풍선도 표시)
QJsonObject AiBridgeServer::toolShaftInfo(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  ShaftPickInfo info;
  QJsonObject ref;
  if (args.contains(QStringLiteral("id"))) {
    // 객체 id: 축 외형·축 선·축 치수 어느 것이든 → 그 축과 구간 (좌표가 몇 mm 어긋나도 됨)
    QGraphicsItem *item = itemById(scene, args.value(QStringLiteral("id")).toInt());
    if (!item)
      return fail(QStringLiteral("id %1 객체가 없습니다. get_context / get_entities 로 id 를 확인하세요.")
                      .arg(args.value(QStringLiteral("id")).toInt()));
    ref = shaftRefForItem(scene, item, &info);
    if (!info.ok)
      return fail(QStringLiteral("id %1 객체 근처에 축(create_shaft)이 없습니다.").arg(args.value(QStringLiteral("id")).toInt()));
  } else {
    QPointF at;
    if (!readPoint(args.value(QStringLiteral("at")), at))
      return fail(QStringLiteral("at = 축 위의 점 [x, y] 또는 id = 축·축 치수 객체 id 가 필요합니다."));
    const QList<QGraphicsItem *> near = scene->items(QRectF(at.x() - 2.0, at.y() - 2.0, 4.0, 4.0));
    for (int i = 0; i < near.size() && !info.ok; ++i)
      ShaftPick::pick(scene, near.at(i), at, info);
    if (!info.ok)
      return fail(QStringLiteral("그 점 근처에 축 외형이 없습니다. 축은 옮겨졌을 수 있으니 예전 좌표를 쓰지 말고 "
                                 "get_context 의 selected id 나 get_entities 로 현재 위치를 확인하세요 "
                                 "(shaft_info 는 id 로도 부를 수 있습니다)."));
    ref = shaftRefForItem(scene, nullptr, &info);
  }
  ShaftPick::setLast(info);
  ShaftPick::showOverlay(scene, info);
  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("part"), info.name);
  result.insert(QStringLiteral("segment"), info.seg + 1);
  result.insert(QStringLiteral("headline"), info.headline);
  result.insert(QStringLiteral("details"), QJsonArray::fromStringList(info.details));
  result.insert(QStringLiteral("line"), info.commandLine);
  for (auto it = ref.constBegin(); it != ref.constEnd(); ++it)
    if (!result.contains(it.key()))
      result.insert(it.key(), it.value());
  // 이 축이 만든 객체(외형·선·중심선·치수) id — 축을 다시 그릴 때 erase_entities 로 지운다(undo 대신)
  QJsonArray ids;
  for (QGraphicsItem *it : shaftItems(scene, info.uuid, info.params))
    ids.append(idForItem(it));
  if (!ids.isEmpty())
    result.insert(QStringLiteral("itemIds"), ids);
  return result;
}

namespace {
const double kShaftTol = 0.02;   // 같은 자리로 볼 거리 (mm)

bool nearPt(const MyVector &a, const QPointF &b) {
  return std::fabs(a.x - b.x()) < kShaftTol && std::fabs(a.y - b.y()) < kShaftTol;
}

// 두 점이 같은가 (순서 무관)
bool sameEnds(const MyVector &a, const MyVector &b, const QPointF &p, const QPointF &q) {
  return (nearPt(a, p) && nearPt(b, q)) || (nearPt(a, q) && nearPt(b, p));
}

bool samePoints(const std::vector<MyVector> &a, const std::vector<MyVector> &b) {
  if (a.empty() || a.size() != b.size())
    return false;
  for (size_t i = 0; i < a.size(); ++i)
    if (!nearPt(a[i], b[i].toPointF()))
      return false;
  return true;
}

// 축이 그린 도형 하나와 도면 객체가 같은 것인가
bool isShaftLine(CadItem *cad, const QLineF &l) {
  LineItem *li = dynamic_cast<LineItem *>(cad);
  if (!li)
    return false;
  const MyLine line = li->getLine();
  return sameEnds(line.start, line.end, l.p1(), l.p2());
}

bool isShaftPolyline(CadItem *cad, const std::vector<MyVector> &pts) {
  const MyPolyline *pl = dynamic_cast<const MyPolyline *>(cad->getEntityData());
  return pl && samePoints(pl->vertices, pts);
}

bool isShaftHatch(CadItem *cad, const QPainterPath &path) {
  HatchItem *h = dynamic_cast<HatchItem *>(cad);
  if (!h)
    return false;
  const QRectF a = h->sceneTransform().map(h->geometryPath()).boundingRect(), b = path.boundingRect();
  return std::fabs(a.left() - b.left()) < kShaftTol && std::fabs(a.right() - b.right()) < kShaftTol &&
         std::fabs(a.top() - b.top()) < kShaftTol && std::fabs(a.bottom() - b.bottom()) < kShaftTol;
}

// 치수는 재는 두 점으로 (치수선 자리는 사용자가 옮겼을 수 있음)
bool isShaftDim(CadItem *cad, const MyDimension &d) {
  BaseDimensionItem *di = dynamic_cast<BaseDimensionItem *>(cad);
  return di && sameEnds(di->data().start, di->data().end, d.start.toPointF(), d.end.toPointF());
}
} // namespace

// 축(uuid)이 만든 객체. 예전엔 외형 둘레의 축 레이어 선·치수·해칭을 모두 골라 옆에 있는 다른 부품·투상도·
//   사용자가 그린 선까지 지웠음 → 저장된 값으로 도형을 다시 계산해 자리가 같은 객체만 (도형 하나에 객체 하나)
QList<QGraphicsItem *> AiBridgeServer::shaftItems(MyGraphicsScene *scene, const QString &uuid, const ShaftParams &params,
                                                  QGraphicsItem **outlineOut) {
  QList<QGraphicsItem *> out;
  QPointF a0;
  double ang = 0.0;
  QString nm;
  if (!ProjectionView::partFrame(scene, uuid, a0, ang, nm))
    return out;
  QList<CadItem *> pool;
  const QList<QGraphicsItem *> all = scene->items();
  for (int i = 0; i < all.size(); ++i) {
    CadItem *cad = dynamic_cast<CadItem *>(all.at(i));
    if (!cad || dynamic_cast<BlockItem *>(all.at(i)->parentItem()) != nullptr)
      continue;
    const QString part = all.at(i)->data(MECH_DATA_PART_ID).toString();
    if (part == uuid) {
      if (outlineOut)
        *outlineOut = all.at(i);
      out << all.at(i);                 // 외형은 표시로 (사용자가 다듬었어도 이 축의 외형)
    } else if (part.isEmpty() && all.at(i)->data(MECH_VIEW_ID).toString().isEmpty()) {
      pool << cad;                      // 다른 부품의 선·투상도 선은 후보가 아님
    }
  }
  if (out.isEmpty() || std::abs(ang) > 1e-6)
    return out;                         // 기울어진 축은 자리를 맞춰 볼 수 없으므로 외형만

  const ShaftGeometry geo = ShaftBuilder::build(params, a0);
  QList<QLineF> lines = geo.edgeLines + geo.threadLines;
  if (geo.hasCenterLine)
    lines << geo.centerLine;
  QList<std::vector<MyVector>> polys;
  for (int i = 0; i < geo.keyways.size(); ++i)
    polys << geo.keyways.at(i).pts;
  for (int i = 0; i < geo.breakLines.size(); ++i)
    polys << geo.breakLines.at(i).pts;
  const QList<MyDimension> dims = geo.diameterDims + geo.lengthDims;

  for (int i = 0; i < pool.size(); ++i) {
    CadItem *cad = pool.at(i);
    bool mine = false;
    for (int k = 0; k < lines.size() && !mine; ++k)
      if (isShaftLine(cad, lines.at(k))) {
        lines.removeAt(k);
        mine = true;
      }
    for (int k = 0; k < polys.size() && !mine; ++k)
      if (isShaftPolyline(cad, polys.at(k))) {
        polys.removeAt(k);
        mine = true;
      }
    for (int k = 0; k < geo.hatchPaths.size() && !mine; ++k)
      mine = isShaftHatch(cad, geo.hatchPaths.at(k));
    if (mine)
      out << cad;
  }
  // 치수: 같은 두 점을 재는 것이 여럿이면(사용자가 따로 넣은 치수) 치수선 자리가 가장 가까운 것 하나
  for (int k = 0; k < dims.size(); ++k) {
    CadItem *best = nullptr;
    double bestD = 1e300;
    for (int i = 0; i < pool.size(); ++i) {
      if (out.contains(pool.at(i)) || !isShaftDim(pool.at(i), dims.at(k)))
        continue;
      const MyDimension &d = static_cast<BaseDimensionItem *>(pool.at(i))->data();
      const double dist = std::hypot(d.dimLine.x - dims.at(k).dimLine.x, d.dimLine.y - dims.at(k).dimLine.y);
      if (dist < bestD) {
        bestD = dist;
        best = pool.at(i);
      }
    }
    if (best)
      out << best;
  }
  return out;
}

// 축 한 번에 고치기: id(축 외형·선·치수) 또는 at 으로 축을 찾고, segment(1부터, 생략 = 그 id 가 가리키는 구간)에
// set{length, diameter, fit, chamferLeft, chamferRight, keyway(null = 없앰 | 객체)} 적용,
// removeSegment = 그 구간 삭제, thread = 끝 나사(create_shaft 형식). 기존 키홈·나사는 그대로 두고
// 같은 자리에 다시 그린다 — 지우기+그리기가 실행 취소 한 단계.
QJsonObject AiBridgeServer::toolEditShaft(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  ShaftPickInfo info;
  if (args.contains(QStringLiteral("id"))) {
    QGraphicsItem *item = itemById(scene, args.value(QStringLiteral("id")).toInt());
    if (!item)
      return fail(QStringLiteral("id %1 객체가 없습니다.").arg(args.value(QStringLiteral("id")).toInt()));
    shaftRefForItem(scene, item, &info);
  } else {
    QPointF at;
    if (!readPoint(args.value(QStringLiteral("at")), at))
      return fail(QStringLiteral("id(축 외형·선·치수 id) 또는 at(외형 위 점)이 필요합니다."));
    for (QGraphicsItem *it : scene->items(QRectF(at.x() - 2.0, at.y() - 2.0, 4.0, 4.0)))
      if (ShaftPick::pick(scene, it, at, info))
        break;
  }
  if (!info.ok)
    return fail(QStringLiteral("축(create_shaft)을 찾지 못했습니다."));
  QPointF a0;
  double ang = 0.0;
  QString nm;
  if (!ProjectionView::partFrame(scene, info.uuid, a0, ang, nm))
    return fail(QStringLiteral("축 위치를 읽지 못했습니다."));
  if (std::abs(ang) > 1e-6)
    return fail(QStringLiteral("기울어진 축(%1°)은 고칠 수 없습니다. 수평 축만 됩니다.").arg(ang));

  ShaftParams p = info.params;
  const int n = p.segments.size();
  const int seg = args.value(QStringLiteral("segment")).toInt(info.seg + 1) - 1;
  if (seg < 0 || seg >= n)
    return fail(QStringLiteral("segment 는 1~%1 입니다.").arg(n));
  QStringList changed;
  if (args.value(QStringLiteral("removeSegment")).toBool(false)) {
    if (n <= 1)
      return fail(QStringLiteral("구간이 하나뿐인 축은 구간을 지울 수 없습니다."));
    p.segments.removeAt(seg);
    changed << QStringLiteral("구간 %1 삭제").arg(seg + 1);
  } else if (args.contains(QStringLiteral("set"))) {
    const QJsonObject set = args.value(QStringLiteral("set")).toObject();
    ShaftSegment &sg = p.segments[seg];
    if (set.contains(QStringLiteral("length"))) {
      changed << QStringLiteral("길이 %1→%2").arg(sg.length).arg(set.value(QStringLiteral("length")).toDouble());
      sg.length = set.value(QStringLiteral("length")).toDouble();
    }
    if (set.contains(QStringLiteral("diameter"))) {
      changed << QStringLiteral("지름 %1→%2").arg(sg.diameter).arg(set.value(QStringLiteral("diameter")).toDouble());
      sg.diameter = set.value(QStringLiteral("diameter")).toDouble();
    }
    if (set.contains(QStringLiteral("fit"))) {
      sg.fit = set.value(QStringLiteral("fit")).toString();
      changed << QStringLiteral("공차 %1").arg(sg.fit.isEmpty() ? QStringLiteral("없음") : sg.fit);
    }
    if (set.contains(QStringLiteral("chamferLeft"))) {
      sg.chamferLeft = set.value(QStringLiteral("chamferLeft")).toDouble();
      changed << QStringLiteral("왼쪽 모따기 C%1").arg(sg.chamferLeft);
    }
    if (set.contains(QStringLiteral("chamferRight"))) {
      sg.chamferRight = set.value(QStringLiteral("chamferRight")).toDouble();
      changed << QStringLiteral("오른쪽 모따기 C%1").arg(sg.chamferRight);
    }
    if (set.contains(QStringLiteral("keyway"))) {
      const QJsonValue kv = set.value(QStringLiteral("keyway"));
      if (kv.isObject()) {
        QString kwErr;
        ShaftKeyway kw;
        if (!readShaftKeyway(kv.toObject(), seg, n, sg.diameter, kw, kwErr))
          return fail(QStringLiteral("구간 %1: %2").arg(seg + 1).arg(kwErr));
        sg.keyway = kw;
        changed << QStringLiteral("키홈 설정");
      } else {
        sg.keyway.enabled = false;
        changed << QStringLiteral("키홈 없앰");
      }
    }
  }
  if (args.contains(QStringLiteral("thread"))) {
    QString thErr;
    if (!readShaftThread(args.value(QStringLiteral("thread")), p, thErr))
      return fail(thErr);
    changed << QStringLiteral("나사 설정");
  }
  if (changed.isEmpty())
    return fail(QStringLiteral("바꿀 내용이 없습니다. set{length|diameter|fit|chamferLeft|chamferRight|keyway}, "
                               "removeSegment, thread 중 하나를 주세요."));
  const QStringList problems = ShaftBuilder::validate(p);
  if (!problems.isEmpty())
    return fail(QStringLiteral("축 입력 오류: %1").arg(problems.join(QStringLiteral(" / "))));

  const QList<QGraphicsItem *> gone = shaftItems(scene, info.uuid, info.params);
  ShaftPick::clearOverlay(scene);
  ShaftPick::clearLast();
  QUndoStack *undo = m_ctx->undoStack();
  if (undo)
    undo->beginMacro(QStringLiteral("AI: 축 고치기"));
  const QSet<QString> touched = ProjectionView::viewIdsOf(gone);
  for (QGraphicsItem *it : gone) {
    if (undo)
      undo->push(new RemoveEntityCommand(scene, it));
  }
  const QSet<QGraphicsItem *> before = snapshotItems(scene);
  {
    SnapSuspender guard(m_ctx->snapManager());
    ShaftTool *tool = new ShaftTool();
    ShaftTool::setHeadlessParams(p);
    m_ctx->startTool(tool);
    ShaftTool::clearHeadless();
    tool->mousePress(a0, Qt::LeftButton);
    m_ctx->finishCurrentTool();
  }
  // 새로 그린 축을 원래 부품으로: 이름·투상도·배치가 원래 부품을 가리키므로 새 부품 기록 대신 원래 기록의 값을 고침
  SceneSymbolRegistry *reg = scene->symbolRegistry();
  QGraphicsItem *newOutline = nullptr;
  const QList<QGraphicsItem *> drawn = scene->items();
  for (int i = 0; i < drawn.size() && !newOutline; ++i)
    if (!before.contains(drawn.at(i)) && !drawn.at(i)->data(MECH_DATA_PART_ID).toString().isEmpty())
      newOutline = drawn.at(i);
  const QString newId = newOutline ? newOutline->data(MECH_DATA_PART_ID).toString() : QString();
  if (!newId.isEmpty() && newId != info.uuid && reg->hasSymbol(newId) && reg->hasSymbol(info.uuid)) {
    const SymbolInfo made = reg->symbolInfo(newId), oldInfo = reg->symbolInfo(info.uuid);
    SymbolInfo ni = oldInfo;
    const char *const keys[] = {"Params", "ox", "oy", "angleDeg", "refX", "refY"};
    for (int k = 0; k < int(sizeof(keys) / sizeof(keys[0])); ++k)
      ni.props[QLatin1String(keys[k])] = made.props.value(QLatin1String(keys[k]));
    // 측면도 자리는 부품 기준점에서 잰 값 — 기준점이 달라진 만큼 고쳐 투상도가 제자리에 있게
    QPointF ref0;
    {
      const QPointF oldRef(oldInfo.props.value(QStringLiteral("refX")).toDouble(), oldInfo.props.value(QStringLiteral("refY")).toDouble());
      const QPointF oldOrg(oldInfo.props.value(QStringLiteral("ox")).toDouble(), oldInfo.props.value(QStringLiteral("oy")).toDouble());
      ref0 = oldRef + (a0 - oldOrg);    // 옛 외형의 지금 기준점
    }
    const QPointF ref1(made.props.value(QStringLiteral("refX")).toDouble(), made.props.value(QStringLiteral("refY")).toDouble());
    QJsonArray views = QJsonDocument::fromJson(oldInfo.props.value(QStringLiteral("Views")).toString().toUtf8()).array();
    for (int i = 0; i < views.size(); ++i) {
      QJsonObject v = views.at(i).toObject();
      if (!v.contains(QStringLiteral("rx")))
        continue;
      v.insert(QStringLiteral("rx"), v.value(QStringLiteral("rx")).toDouble() + ref1.x() - ref0.x());
      v.insert(QStringLiteral("ry"), v.value(QStringLiteral("ry")).toDouble() + ref1.y() - ref0.y());
      views[i] = v;
    }
    if (!views.isEmpty())
      ni.props[QStringLiteral("Views")] = QString::fromUtf8(QJsonDocument(views).toJson(QJsonDocument::Compact));
    ItemDataCommand *tag = new ItemDataCommand();
    tag->add(newOutline, MECH_DATA_PART_ID, info.uuid);
    ItemDataCommand::apply(tag, undo);
    if (undo) {
      undo->push(new UpdateRegistryCommand(reg, info.uuid, oldInfo, ni));
      undo->push(new UnregisterSymbolCommand(reg, newId, made));
    } else {
      reg->registerSymbol(info.uuid, ni);
      reg->unregisterSymbol(newId);
    }
  }
  // 지운 선 뒷정리는 새 외형이 원래 부품이 된 뒤에 — 먼저 하면 원본이 없는 배치로 보고 배치를 지웠음
  ProjectionView::syncAfterErase(m_ctx, scene, touched);
  ProjectionView::regeneratePart(m_ctx, scene, info.uuid);
  if (PartPlacement::redrawAll(m_ctx, scene) > 0)
    PartPlacement::refreshHousings(m_ctx, scene, true);
  if (undo)
    undo->endMacro();
  QJsonObject result = newItemsResult(scene, before, QStringLiteral("축을 다시 그리지 못했습니다."));
  result.remove(QStringLiteral("entities"));
  // 다시 그린 축 외형 id (이어서 고칠 때 이 id 를 쓴다)
  for (QGraphicsItem *it : scene->items())
    if (!before.contains(it) && it->data(MECH_DATA_PART_ID).toString() == info.uuid) {
      result.insert(QStringLiteral("shaftId"), idForItem(it));
      break;
    }
  result.insert(QStringLiteral("changed"), QJsonArray::fromStringList(changed));
  result.insert(QStringLiteral("erased"), int(gone.size()));
  QJsonArray segs;
  for (const ShaftSegment &sg : p.segments) {
    QJsonObject so;
    so.insert(QStringLiteral("diameter"), sg.diameter);
    so.insert(QStringLiteral("length"), sg.length);
    if (!sg.fit.isEmpty())
      so.insert(QStringLiteral("fit"), sg.fit);
    if (sg.keyway.enabled)
      so.insert(QStringLiteral("keyway"), true);
    segs.append(so);
  }
  result.insert(QStringLiteral("segments"), segs);
  result.insert(QStringLiteral("totalLength"), p.totalLength());
  result.insert(QStringLiteral("axisStart"), QJsonArray{a0.x(), a0.y()});
  return result;
}

namespace {
// 점 p 를 축(원점 a0, 각 angDeg) 축선 위 거리로
double shaftAxisX(const QPointF &a0, double angDeg, const QPointF &p) {
  const double a = qDegreesToRadians(angDeg);
  return (p.x() - a0.x()) * std::cos(a) + (p.y() - a0.y()) * std::sin(a);
}
} // namespace

// 축 외형이면 그대로, 아니면(축이 만든 치수·선) 가장 가까운 축 외형을 찾는다.
// 치수면 Start/End 를 축선에 투영해 무엇을 재는지(구간 길이 / 지름 / 여러 구간 합) 알려 준다.
QJsonObject AiBridgeServer::shaftRefForItem(MyGraphicsScene *scene, QGraphicsItem *item, ShaftPickInfo *infoOut) {
  ShaftPickInfo local;
  ShaftPickInfo &info = infoOut ? *infoOut : local;
  QJsonObject out;
  if (!scene)
    return out;
  SceneSymbolRegistry *reg = scene->symbolRegistry();

  if (item) {
    const QRectF box = item->sceneBoundingRect();
    const QPointF c = box.center();
    QGraphicsItem *outline = nullptr;
    // 1) 객체 자신이 축 외형
    const QString own = item->data(MECH_DATA_PART_ID).toString();
    if (!own.isEmpty() && reg->hasSymbol(own) && reg->symbolInfo(own).type == QLatin1String("MechShaft"))
      outline = item;
    // 2) 아니면 가까운 축 외형 (치수는 외형에서 수십 mm 바깥에 놓인다).
    //    축이 만드는 종류(치수 / 외형·중심선 레이어의 선)만 — 사용자가 근처에 그린 다른 도형은 제외
    bool shaftLike = false;
    if (!outline) {
      if (CadItem *cad = dynamic_cast<CadItem *>(item)) {
        const QString ty = cad->getProperties().value(QStringLiteral("Type")).toString();
        const QString ly = cad->layerName();
        shaftLike = ty == QLatin1String("Dimension") || ly.startsWith(QLatin1String("SHAFT")) ||
                    ly == QStringLiteral("중심선");
      }
    }
    if (!outline && shaftLike) {
      double best = 1e300;
      for (QGraphicsItem *it : scene->items()) {
        const QString pid = it->data(MECH_DATA_PART_ID).toString();
        if (pid.isEmpty() || !reg->hasSymbol(pid) || reg->symbolInfo(pid).type != QLatin1String("MechShaft"))
          continue;
        const QRectF ob = it->sceneBoundingRect();
        const double margin = qMax(60.0, ob.height() * 2.0);
        if (!ob.adjusted(-margin, -margin, margin, margin).intersects(box))
          continue;
        const double dx = qMax(0.0, qMax(ob.left() - c.x(), c.x() - ob.right()));
        const double dy = qMax(0.0, qMax(ob.top() - c.y(), c.y() - ob.bottom()));
        const double d = dx * dx + dy * dy;
        if (d < best) {
          best = d;
          outline = it;
        }
      }
    }
    if (!outline)
      return out;

    const QString uuid = outline->data(MECH_DATA_PART_ID).toString();
    QPointF a0;
    double ang = 0.0;
    QString nm;
    if (!ProjectionView::partFrame(scene, uuid, a0, ang, nm))
      return out;
    // 외형 자체를 골랐으면 사용자가 클릭한 구간: 앱이 강조한 구간(ShaftPick::last) → 마지막 클릭 위치 → 가운데
    QPointF pickPt = c;
    if (item == outline) {
      const double ar0 = qDegreesToRadians(ang);
      const QPointF ux(std::cos(ar0), std::sin(ar0));
      const ShaftPickInfo &lastPick = ShaftPick::last();
      MyGraphicsView *view = m_ctx ? m_ctx->activeView() : nullptr;
      if (lastPick.ok && lastPick.uuid == uuid)
        pickPt = a0 + ux * ((lastPick.xFrom + lastPick.xTo) / 2.0);
      else if (view && view->hasLastClick() &&
               box.adjusted(-3, -3, 3, 3).contains(view->lastClickScenePos()))
        pickPt = view->lastClickScenePos();
    }
    // 치수면 재는 두 점을 축선에 투영
    double x1 = qQNaN(), x2 = qQNaN();
    double span = 0.0; // 치수가 축선에 수직으로 재는 길이 (지름 치수면 지름)
    if (CadItem *cad = dynamic_cast<CadItem *>(item)) {
      const QMap<QString, QVariant> pr = cad->getProperties();
      if (pr.value(QStringLiteral("Type")).toString() == QLatin1String("Dimension") &&
          pr.contains(QStringLiteral("StartX")) && pr.contains(QStringLiteral("EndX"))) {
        const QPointF s(pr.value(QStringLiteral("StartX")).toDouble(), pr.value(QStringLiteral("StartY")).toDouble());
        const QPointF e(pr.value(QStringLiteral("EndX")).toDouble(), pr.value(QStringLiteral("EndY")).toDouble());
        x1 = shaftAxisX(a0, ang, s);
        x2 = shaftAxisX(a0, ang, e);
        const double ar = qDegreesToRadians(ang);
        span = std::abs(-(e.x() - s.x()) * std::sin(ar) + (e.y() - s.y()) * std::cos(ar));
        if (x1 > x2)
          std::swap(x1, x2);
        pickPt = (s + e) / 2.0;
      }
    }
    if (!ShaftPick::pick(scene, outline, pickPt, info))
      return out;
    // 지름 치수가 구간 경계에 놓이면 양쪽 구간 중 지름이 치수 값과 같은 구간으로
    if (!qIsNaN(x1) && x2 - x1 < 0.6 && span > 0.0) {
      double xs = 0.0;
      for (int i = 0; i < info.params.segments.size(); ++i) {
        const ShaftSegment &sg = info.params.segments.at(i);
        if (x1 >= xs - 0.6 && x1 <= xs + sg.length + 0.6 && std::abs(sg.diameter - span) < 0.05) {
          const double ar = qDegreesToRadians(ang);
          const double xm = xs + sg.length / 2.0;
          ShaftPick::pick(scene, outline, a0 + QPointF(std::cos(ar), std::sin(ar)) * xm, info);
          break;
        }
        xs += sg.length;
      }
    }
    out.insert(QStringLiteral("shaftOutlineId"), idForItem(outline));
    if (!qIsNaN(x1)) {
      // 구간 경계 목록과 비교
      QList<double> edges{0.0};
      for (const ShaftSegment &sg : info.params.segments)
        edges << edges.last() + sg.length;
      auto nearEdge = [&](double x) {
        for (int i = 0; i < edges.size(); ++i)
          if (std::abs(edges.at(i) - x) < 0.6)
            return i;
        return -1;
      };
      const int i1 = nearEdge(x1), i2 = nearEdge(x2);
      if (x2 - x1 < 0.6) {
        out.insert(QStringLiteral("measures"), QStringLiteral("diameter"));
        out.insert(QStringLiteral("measuresText"), QStringLiteral("구간 %1 의 지름").arg(info.seg + 1));
      } else if (i1 >= 0 && i2 == i1 + 1) {
        out.insert(QStringLiteral("measures"), QStringLiteral("segmentLength"));
        out.insert(QStringLiteral("measuresText"), QStringLiteral("구간 %1 의 길이").arg(i1 + 1));
      } else if (i1 >= 0 && i2 > i1 + 1) {
        out.insert(QStringLiteral("measures"), QStringLiteral("multiSegmentLength"));
        out.insert(QStringLiteral("measuresText"), QStringLiteral("구간 %1~%2 길이 합").arg(i1 + 1).arg(i2));
        out.insert(QStringLiteral("segmentFrom"), i1 + 1);
        out.insert(QStringLiteral("segmentTo"), i2);
      }
    }
  } else if (!info.ok) {
    return out;
  }

  // 축 전체 구간 표 (create_shaft segments 형식) — 고쳐 다시 그릴 때 그대로 쓴다
  QJsonArray segs;
  bool hasExtra = false;
  for (const ShaftSegment &sg : info.params.segments) {
    QJsonObject so;
    so.insert(QStringLiteral("diameter"), sg.diameter);
    so.insert(QStringLiteral("length"), sg.length);
    if (!sg.fit.isEmpty())
      so.insert(QStringLiteral("fit"), sg.fit);
    if (sg.chamferLeft > 0.0)
      so.insert(QStringLiteral("chamferLeft"), sg.chamferLeft);
    if (sg.chamferRight > 0.0)
      so.insert(QStringLiteral("chamferRight"), sg.chamferRight);
    if (sg.keyway.enabled)
      hasExtra = true;
    segs.append(so);
  }
  if (hasExtra || info.params.threadSide != ShaftThreadSide::None)
    out.insert(QStringLiteral("segmentsNote"),
               QStringLiteral("이 축에는 키홈·나사가 있습니다. segments 표에는 지름·길이·공차·모따기만 있으니 다시 그릴 때 "
                              "shaft_info 의 details(키홈·나사)를 보고 keyway/thread 를 함께 넣으세요."));
  QPointF a0;
  double ang = 0.0;
  QString nm;
  out.insert(QStringLiteral("part"), info.name);
  out.insert(QStringLiteral("segment"), info.seg + 1);
  out.insert(QStringLiteral("segments"), segs);
  if (ProjectionView::partFrame(scene, info.uuid, a0, ang, nm)) {
    out.insert(QStringLiteral("axisStart"), QJsonArray{qRound(a0.x() * 10.0) / 10.0, qRound(a0.y() * 10.0) / 10.0});
    out.insert(QStringLiteral("axisAngle"), ang);
  }
  return out;
}

// 등각도 그리기: at = 그림 가운데, view = "iso"(KS 등각도) | "window"(3D 창 현재 화면), hidden, visibleOnly
QJsonObject AiBridgeServer::toolDrawIsometric(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  QPointF at;
  if (!readPoint(args.value(QStringLiteral("at")), at))
    return fail(QStringLiteral("at = 놓을 점(그림 가운데) [x, y] 가 필요합니다."));
  const bool viewMode = args.value(QStringLiteral("view")).toString(QStringLiteral("iso")) == QLatin1String("window");
  ProjDrawing d;
  QString error;
  if (!IsoDrawTool::compute(m_ctx, scene, viewMode, args.value(QStringLiteral("visibleOnly")).toBool(false),
                            args.value(QStringLiteral("hidden")).toBool(false), d, &error))
    return fail(error);
  const int n = IsoDrawTool::place(m_ctx, scene, d, at);
  QRectF box;
  for (int i = 0; i < d.visible.size(); ++i)
    box = box.united(QRectF(d.visible.at(i).p1(), d.visible.at(i).p2()).normalized().translated(at));
  for (int i = 0; i < d.visibleEllipses.size(); ++i)
    box = box.united(d.visibleEllipses.at(i).path().boundingRect().translated(at));
  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("visibleLines"), d.visible.size());
  result.insert(QStringLiteral("hiddenLines"), d.hidden.size());
  result.insert(QStringLiteral("ellipses"), d.visibleEllipses.size() + d.hiddenEllipses.size());   // 원·호 모서리 (타원·원)
  result.insert(QStringLiteral("added"), n);
  result.insert(QStringLiteral("bbox"), QJsonArray{box.x(), box.y(), box.width(), box.height()});
  return result;
}

QJsonObject AiBridgeServer::toolCreateProjection(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  const QString partName = args.value(QStringLiteral("part")).toString().trimmed();
  QString uuid;
  QStringList names;
  const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
  for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
    if (!it.value().type.startsWith(QStringLiteral("Mech")))
      continue;
    names << it.value().name;
    if (it.value().name == partName)
      uuid = it.key();
  }
  if (uuid.isEmpty())
    return fail(QStringLiteral("부품 '%1' 이 없습니다. 있는 부품: %2").arg(partName, names.join(QStringLiteral(", "))));
  uuid = SectionView::groupOf(scene, uuid);   // 합친 판 B 이름이면 묶음 A (메뉴 도구와 같음)
  const QString kindStr = args.value(QStringLiteral("kind")).toString(QStringLiteral("left"));
  int kind = kindStr == QLatin1String("right") ? ProjectionView::Right
             : kindStr == QLatin1String("top") ? ProjectionView::Top
                                               : ProjectionView::Left;
  if (kindStr == QLatin1String("face")) {
    // 보조 투상도: face = 판의 변 근처 점 → 그 면의 바깥 법선
    QPointF fp;
    double deg = 0.0;
    if (!readPoint(args.value(QStringLiteral("face")), fp))
      return fail(QStringLiteral("kind=face 는 face = 판의 변(면) 근처 점 [x, y] 가 필요합니다."));
    if (PlateView::isPlate(scene, uuid)) {
      if (!PlateView::faceAt(scene, uuid, fp, deg))
        return fail(QStringLiteral("face 점 근처에서 판의 변을 찾지 못했습니다."));
      kind = ProjectionView::faceKind(deg);
    } else if (ProjectionView::revFaceAt(scene, uuid, fp, deg)) {
      // 회전체에 붙은 돌출(받침대): 측면도의 돌출 변 → 그 면 방향 보조 투상도 (평면도처럼 축과 나란히)
      kind = ProjectionView::revFaceKind(deg);
    } else {
      return fail(QStringLiteral("면 선택(보조 투상도)은 단독 돌출 판, 또는 돌출(받침대)이 붙은 회전체의 측면도 돌출 변에서만 됩니다."));
    }
  }
  QPointF at;
  if (!readPoint(args.value(QStringLiteral("at")), at))
    return fail(QStringLiteral("at = 놓을 점 [x, y] 가 필요합니다."));
  QPointF a0;
  double angle = 0.0;
  QString name;
  if (!ProjectionView::partFrame(scene, uuid, a0, angle, name))
    return fail(QStringLiteral("이 부품은 투상도를 만들 수 있는 부품(회전체·축·베어링·단독 돌출 판)이 아닙니다."));
  const double param = ProjectionView::paramFor(kind, a0, angle, at);
  const QString viewId = QUuid::createUuid().toString(QUuid::WithoutBraces);
  PartPathsCache pathsCache(scene);   // 그리기·기록·결과 계산 동안 부품 단면 계산은 한 번만
  PartPlacement::CacheScope plateCache(scene);   // 판 모양(resolve)·판 구멍 계산도 한 번만
  QUndoStack *undo = m_ctx->undoStack();
  if (undo)
    undo->beginMacro(QStringLiteral("투상도"));
  QString error;
  const bool showHidden = args.value(QStringLiteral("hidden")).toBool(false);
  const bool noChamfer = args.value(QStringLiteral("noChamfer")).toBool(true);   // 모따기선 끄기 (측면도)
  const bool ok = ProjectionView::drawView(m_ctx, scene, uuid, viewId, kind, param, showHidden, &error, noChamfer);
  if (ok)
    ProjectionView::addViewRecord(m_ctx, scene, uuid, viewId, kind, param, showHidden, noChamfer);
  if (undo)
    undo->endMacro();
  if (!ok)
    return fail(error);
  const ProjDrawing d = ProjectionView::buildPart(scene, uuid, kind, param, showHidden, noChamfer);
  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("view"), ProjectionView::kindName(kind));
  result.insert(QStringLiteral("param"), param);
  QJsonArray vc, hc;
  for (int i = 0; i < d.visibleCircles.size(); ++i)
    vc.append(d.visibleCircles.at(i).r * 2.0);
  for (int i = 0; i < d.hiddenCircles.size(); ++i)
    hc.append(d.hiddenCircles.at(i).r * 2.0);
  result.insert(QStringLiteral("visibleCircleDiameters"), vc);
  result.insert(QStringLiteral("hiddenCircleDiameters"), hc);
  result.insert(QStringLiteral("visibleLines"), int(d.visible.size()));
  result.insert(QStringLiteral("hiddenLines"), int(d.hidden.size()));
  return result;
}

// [3D 기계용] 돌출: area = {box, picks}(측면도에 그린 공간, 투상 원도 경계), name, offset, depth, merge
QJsonObject AiBridgeServer::toolCreateExtrude(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  const QJsonObject ar = args.value(QStringLiteral("area")).toObject();
  const QJsonArray b = ar.value(QStringLiteral("box")).toArray();
  if (b.size() != 4)
    return fail(QStringLiteral("area.box = [x, y, 폭, 높이] 가 필요합니다."));
  const QRectF box = QRectF(b.at(0).toDouble(), b.at(1).toDouble(), b.at(2).toDouble(), b.at(3).toDouble()).normalized();
  QList<QPointF> picks;
  const QJsonArray pj = ar.value(QStringLiteral("picks")).toArray();
  for (int i = 0; i < pj.size(); ++i) {
    QPointF p;
    if (readPoint(pj.at(i), p))
      picks << p;
  }
  // 돌출·파내기는 복합모양(picks 생략)을 쓰지 않는다 — box 안 아무 닫힌 선이나 판이 되어
  //   선을 지운 뒤 같은 범위에 새로 그린 선을 옛 판 기록이 다시 잡는다 (화면 도구의 B 옵션도 없앰)
  // 파내기 keep = true: 고른 윤곽 안쪽만 남기기 (OutlineKeep) — box 안에 통째로 든 사용자 선들의 바깥 테두리. picks 없음
  const bool keepInside = args.value(QStringLiteral("cut")).toBool(false) && args.value(QStringLiteral("keep")).toBool(false);
  QList<CadItem *> keepItems;
  if (keepInside) {
    const QList<QGraphicsItem *> all = scene->items(box, Qt::ContainsItemBoundingRect);
    for (int i = 0; i < all.size(); ++i) {
      CadItem *ci = dynamic_cast<CadItem *>(all.at(i));
      if (ci && ci->getEntityData() && ci->isVisible() && !dynamic_cast<HatchItem *>(ci) &&
          ci->data(MECH_VIEW_ID).toString().isEmpty() && ci->data(MECH_DATA_PART_ID).toString().isEmpty() &&
          (DrawingSettingsCommand::s_centerLineLayer.isEmpty() || ci->layerName() != DrawingSettingsCommand::s_centerLineLayer))
        keepItems << ci;
    }
  }
  if (picks.isEmpty() && !keepInside)
    return fail(QStringLiteral("area.picks 가 필요합니다: 돌출할 공간 안쪽 점 [[x,y],…] (여러 곳이면 여러 점)."));
  const QPainterPath region = keepInside ? OutlineKeep::outline(keepItems)
                                         : RevolveProfile::areaRegion(scene, box, picks, true, false, false, QStringList(), true);   // 중심선 레이어 제외
  if (region.isEmpty())
    return fail(QStringLiteral("닫힌 공간을 찾지 못했습니다 (picks 점을 둘러싼 닫힌 선이 box 근처에 있는지 확인)."));
  QString host, viewId;
  int viewKind = 0;
  const bool forceStandalone = args.value(QStringLiteral("standalone")).toBool(false);
  // 파내기 (cut = true): 판 측면·보조 뷰 / 판 정면 / 회전체 측면도
  if (args.value(QStringLiteral("cut")).toBool(false)) {
    const QPointF cc = region.boundingRect().center();
    const bool through = args.value(QStringLiteral("through")).toBool(false);
    const QString cname = args.value(QStringLiteral("name")).toString(QStringLiteral("파내기"));
    const double cdepth = args.value(QStringLiteral("depth")).toDouble(5.0);
    QString chost, cview;
    int ckind = ProjectionView::Left;
    QString where;
    PlateView::FaceView cfv;
    QUndoStack *cundo = m_ctx->undoStack();
    if (cundo)
      cundo->beginMacro(QStringLiteral("파내기"));
    QString cerr, cuuid;
    if (!keepInside && PlateView::viewAt(scene, cc, chost, cfv)) {
      where = ProjectionView::kindName(cfv.kind);
      cuuid = ExtrudeFeature::registerPlateBoss(scene, cundo, chost, cfv.viewId, cfv.kind, box, picks, region, cname,
                                                cdepth, false, &cerr, true, through);
    } else if (!keepInside && !RevolveCore::topViewsAt(scene, cc).isEmpty()) {
      // 회전체 하나뿐인 부품의 평면도 (2026-12-29)
      const RevolveCore::TopView tv = RevolveCore::topViewsAt(scene, cc).first();
      where = ProjectionView::kindName(ProjectionView::Top);
      chost = RevolveCore::ensure(m_ctx, scene, tv.revolve, &cerr);
      if (!chost.isEmpty())
        cuuid = ExtrudeFeature::registerPlateBoss(scene, cundo, chost, tv.viewId, ProjectionView::Top, box, picks, region,
                                                  cname, cdepth, false, &cerr, true, through);
    } else if (!keepInside && !(chost = PlateView::plateAt(scene, cc, true)).isEmpty()) {
      where = QStringLiteral("정면");
      cuuid = ExtrudeFeature::registerPlateFrontCut(scene, cundo, chost, box, picks, region, cname, cdepth, through,
                                                    &cerr);
    } else if (ExtrudeFeature::findHostView(scene, region, chost, cview, ckind, keepInside)) {
      where = ProjectionView::kindName(ckind);
      cuuid = ExtrudeFeature::registerExtrude(scene, cundo, chost, cview, ckind, box, picks, region, cname,
                                              args.value(QStringLiteral("offset")).toDouble(0.0), cdepth, false, &cerr,
                                              true, through, keepInside,
                                              keepInside ? OutlineKeep::sketchJson(keepItems) : QString());
      if (!cuuid.isEmpty())
        ProjectionView::ensureFrontView(m_ctx, scene, chost);
    } else {
      cerr = QStringLiteral("파낼 부품을 찾지 못했습니다 (판의 정면·측면도·보조 투상도, 회전체 측면도 안 공간).");
    }
    if (!cuuid.isEmpty())
      ProjectionView::regeneratePart(m_ctx, scene, chost);
    const QStringList cplates =
        (keepInside && !cuuid.isEmpty()) ? PartPlacement::platesOfRevolve(scene, chost) : QStringList();   // 합친 판의 투상도
    for (int i = 0; i < cplates.size(); ++i)
      ProjectionView::regeneratePart(m_ctx, scene, cplates.at(i));
    if (cundo)
      cundo->endMacro();
    if (cuuid.isEmpty())
      return fail(cerr);
    ExtrudeInfo cei;
    const bool cok = ExtrudeFeature::resolve(scene, cuuid, cei);
    QJsonObject cres;
    cres.insert(QStringLiteral("ok"), true);
    cres.insert(QStringLiteral("cut"), true);
    cres.insert(QStringLiteral("name"), scene->symbolRegistry()->symbolInfo(cuuid).name);
    // 실제로 등록된 주인 (합쳐진 판 B 를 골랐으면 합친 판 A 로 바뀜)
    const QString regHost = scene->symbolRegistry()->symbolInfo(cuuid).props.value(QStringLiteral("Host")).toString();
    cres.insert(QStringLiteral("host"),
                scene->symbolRegistry()->symbolInfo(regHost.isEmpty() ? chost : regHost).name);
    cres.insert(QStringLiteral("where"), where);
    cres.insert(QStringLiteral("resolved"), cok);
    cres.insert(QStringLiteral("x0"), cei.x0);
    cres.insert(QStringLiteral("x1"), cei.x1);
    return cres;
  }
  // 판의 측면도·보조 투상도 안 → 그 면에 붙는 돌기
  {
    QString plate;
    PlateView::FaceView fv;
    const QPointF rc = region.boundingRect().center();
    const bool onPlate = !forceStandalone && PlateView::viewAt(scene, rc, plate, fv);
    const QList<RevolveCore::TopView> tops =
        (forceStandalone || onPlate) ? QList<RevolveCore::TopView>() : RevolveCore::topViewsAt(scene, rc);
    if (onPlate || !tops.isEmpty()) {
      QUndoStack *bundo = m_ctx->undoStack();
      if (bundo)
        bundo->beginMacro(QStringLiteral("돌출"));
      QString berr;
      if (!onPlate) {                                  // 회전체 하나뿐인 부품의 평면도 (2026-12-29)
        plate = RevolveCore::ensure(m_ctx, scene, tops.first().revolve, &berr);
        fv.viewId = tops.first().viewId;
        fv.kind = ProjectionView::Top;
        if (plate.isEmpty()) {
          if (bundo)
            bundo->endMacro();
          return fail(berr);
        }
      }
      const QString buuid = ExtrudeFeature::registerPlateBoss(
          scene, bundo, plate, fv.viewId, fv.kind, box, picks, region,
          args.value(QStringLiteral("name")).toString(QStringLiteral("돌기")),
          args.value(QStringLiteral("depth")).toDouble(10.0), args.value(QStringLiteral("merge")).toBool(true), &berr, false, false,
          args.value(QStringLiteral("inside")).toBool(false), args.value(QStringLiteral("offset")).toDouble(0.0));   // 안쪽에서 시작 (리브)
      if (!buuid.isEmpty())
        ProjectionView::regeneratePart(m_ctx, scene, plate);
      if (bundo)
        bundo->endMacro();
      if (buuid.isEmpty())
        return fail(berr);
      ExtrudeInfo bei;
      const bool bok = ExtrudeFeature::resolve(scene, buuid, bei);
      QJsonObject bres;
      bres.insert(QStringLiteral("ok"), true);
      bres.insert(QStringLiteral("boss"), true);
      bres.insert(QStringLiteral("name"), scene->symbolRegistry()->symbolInfo(buuid).name);
      bres.insert(QStringLiteral("plate"), scene->symbolRegistry()->symbolInfo(plate).name);
      bres.insert(QStringLiteral("view"), ProjectionView::kindName(fv.kind));
      bres.insert(QStringLiteral("resolved"), bok);
      bres.insert(QStringLiteral("normalDeg"), bei.angleDeg);
      bres.insert(QStringLiteral("w0"), bei.x0);
      bres.insert(QStringLiteral("w1"), bei.x1);
      return bres;
    }
  }
  if (forceStandalone || !ExtrudeFeature::findHostView(scene, region, host, viewId, viewKind)) {
    // 단독 돌출 (판·블록): 도면 공간을 Z 로. offset = 시작 Z, symmetric = 가운데 대칭
    QUndoStack *sundo = m_ctx->undoStack();
    if (sundo)
      sundo->beginMacro(QStringLiteral("돌출"));
    QString serr;
    const QString suuid = ExtrudeFeature::registerStandalone(
        scene, sundo, box, picks, region, args.value(QStringLiteral("name")).toString(QStringLiteral("판")),
        args.value(QStringLiteral("offset")).toDouble(0.0), args.value(QStringLiteral("depth")).toDouble(10.0),
        args.value(QStringLiteral("symmetric")).toBool(false), &serr);
    // 깊이 맞춤 (도구의 기준 판 클릭과 같음): alignTo = 기준 판 이름, alignMode = center|front|back|offset, alignDist
    QString aerr;
    const QString alignName = args.value(QStringLiteral("alignTo")).toString().trimmed();
    if (!suuid.isEmpty() && !alignName.isEmpty()) {
      ExtrudeFeature::DepthAlign a;
      const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
      for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd() && a.host.isEmpty(); ++it)
        if (it.value().type == QLatin1String("MechExtrude") && it.value().name == alignName && it.key() != suuid)
          a.host = it.key();
      a.mode = args.value(QStringLiteral("alignMode")).toString(QStringLiteral("center"));
      a.dist = args.value(QStringLiteral("alignDist")).toDouble(0.0);
      if (a.host.isEmpty())
        aerr = QStringLiteral("기준 판 \"%1\" 를 찾지 못했습니다.").arg(alignName);
      else
        ExtrudeFeature::setDepthAlign(m_ctx, scene, suuid, a, &aerr);
    }
    if (sundo)
      sundo->endMacro();
    if (suuid.isEmpty())
      return fail(serr);
    ExtrudeInfo sei;
    const bool sok = ExtrudeFeature::resolve(scene, suuid, sei);
    QJsonObject sres;
    sres.insert(QStringLiteral("ok"), true);
    sres.insert(QStringLiteral("standalone"), true);
    sres.insert(QStringLiteral("name"), scene->symbolRegistry()->symbolInfo(suuid).name);
    sres.insert(QStringLiteral("resolved"), sok);
    sres.insert(QStringLiteral("z0"), sei.x0);
    sres.insert(QStringLiteral("z1"), sei.x1);
    sres.insert(QStringLiteral("rings"), int(sei.rings.size()));
    if (!aerr.isEmpty())
      sres.insert(QStringLiteral("alignError"), aerr);
    return sres;
  }
  QUndoStack *undo = m_ctx->undoStack();
  if (undo)
    undo->beginMacro(QStringLiteral("돌출"));
  QString error;
  const QString uuid = ExtrudeFeature::registerExtrude(
      scene, undo, host, viewId, viewKind, box, picks, region, args.value(QStringLiteral("name")).toString(QStringLiteral("받침대")),
      args.value(QStringLiteral("offset")).toDouble(0.0), args.value(QStringLiteral("depth")).toDouble(10.0),
      args.value(QStringLiteral("merge")).toBool(true), &error);
  if (!uuid.isEmpty()) {
    ProjectionView::ensureFrontView(m_ctx, scene, host);
    ProjectionView::regeneratePart(m_ctx, scene, host);
  }
  if (undo)
    undo->endMacro();
  if (uuid.isEmpty())
    return fail(error);
  ExtrudeInfo ei;
  const bool ok = ExtrudeFeature::resolve(scene, uuid, ei);
  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("host"), scene->symbolRegistry()->symbolInfo(host).name);
  result.insert(QStringLiteral("view"), ProjectionView::kindName(viewKind));
  result.insert(QStringLiteral("resolved"), ok);
  result.insert(QStringLiteral("x0"), ei.x0);
  result.insert(QStringLiteral("x1"), ei.x1);
  result.insert(QStringLiteral("rings"), int(ei.rings.size()));
  return result;
}

// [3D 기계용] 깊이 이동: at = 부품을 고를 점, ref = 기준면 점, depth
QJsonObject AiBridgeServer::toolDepthMove(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  QPointF at, ref;
  if (!readPoint(args.value(QStringLiteral("at")), at) || !readPoint(args.value(QStringLiteral("ref")), ref))
    return fail(QStringLiteral("at = 부품을 고를 점, ref = 기준면 점 [x, y] 가 필요합니다."));
  bool isExtrude = false;
  const QString uuid = DepthMove::partAt(scene, at, isExtrude);
  if (uuid.isEmpty())
    return fail(QStringLiteral("at 에서 단면 회전체나 돌출 부품을 찾지 못했습니다."));
  QUndoStack *undo = m_ctx->undoStack();
  if (undo)
    undo->beginMacro(QStringLiteral("깊이 이동"));
  double delta = 0.0;
  QString error;
  const bool ok = DepthMove::apply(m_ctx, scene, uuid, isExtrude, ref, args.value(QStringLiteral("depth")).toDouble(0.0),
                                   &delta, &error);
  if (undo)
    undo->endMacro();
  if (!ok)
    return fail(error);
  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("part"), scene->symbolRegistry()->symbolInfo(uuid).name);
  result.insert(QStringLiteral("isExtrude"), isExtrude);
  result.insert(QStringLiteral("delta"), delta);
  return result;
}

// 부품 합치기 (메뉴 3D 기계용 > 부품 합치기, bool3d) — 설정창 없이 BoolTool::finish 와 같은 처리
//   a = 남길 판(A) 안의 점, b = 도구 판(B) 안의 점, op = union|subtract|intersect (기본 union), name = A 새 이름(선택)
QJsonObject AiBridgeServer::toolBoolParts(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  QPointF pa, pb;
  if (!readPoint(args.value(QStringLiteral("a")), pa) || !readPoint(args.value(QStringLiteral("b")), pb))
    return fail(QStringLiteral("a = 남길 판 안의 점, b = 도구 판 안의 점 [x, y] 가 필요합니다."));
  // 판 고르기는 BoolTool 과 같은 규칙 (섬도 판으로 봄, 겹치면 가장 앞 판)
  //   A = 합친 부품이면 묶음 A, B = A 묶음의 판은 빼고 찾음 (A 속에 묻힌 빼기용 판도 고를 수 있게)
  QString a = SectionView::groupOf(scene, PlateView::plateAt(scene, pa, true));
  // A 자리에 판이 없고 단면 원기둥이면: 판 배치를 원기둥에 합치기·빼기 (BoolTool 과 같음, 2026-12-05)
  //   unmerge = true 면 그 원기둥에 합친 판 배치를 모두 풂 (원기둥 오른쪽 클릭 [합치기 풀기])
  if (a.isEmpty() && RevolveCore::coreAt(scene, pa).isEmpty()) {
    const QString cyl = CylinderPart::cylinderAt(scene, pa);
    if (!cyl.isEmpty()) {
      if (args.value(QStringLiteral("unmerge")).toBool()) {
        const int n = CylinderPart::unmergePlates(m_ctx, scene, cyl);
        QJsonObject r;
        r.insert(QStringLiteral("ok"), true);
        r.insert(QStringLiteral("cylinder"), scene->symbolRegistry()->symbolInfo(cyl).name);
        r.insert(QStringLiteral("unmerged"), n);
        return r;
      }
      const QString pid = PartPlacement::prismPlacementAt(scene, pb, true);
      if (pid.isEmpty() ||
          !PartPlacement::isPrism(scene, scene->symbolRegistry()->symbolInfo(pid).props.value(QStringLiteral("Source")).toString()))
        return fail(QStringLiteral("원기둥 A 에는 판형 부품 배치만 합칠 수 있습니다 (b = 판 배치 안, 원기둥과 겹치지 않은 점)."));
      const QString opKey = args.value(QStringLiteral("op")).toString(QStringLiteral("union")).trimmed().toLower();
      if (opKey != QLatin1String("union") && opKey != QLatin1String("subtract"))
        return fail(QStringLiteral("원기둥 + 판 배치는 union | subtract 만 됩니다."));
      const int cop = opKey == QLatin1String("subtract") ? ExtrudeFeature::BoolSubtract : ExtrudeFeature::BoolUnion;
      QUndoStack *cundo = m_ctx->undoStack();
      if (cundo)
        cundo->beginMacro(QStringLiteral("부품 합치기"));
      QString cerr;
      const bool cdone = PartPlacement::setCylinderBool(m_ctx, scene, pid, cyl, cop,
                                                        args.value(QStringLiteral("keepLines")).toBool(), &cerr);
      if (cundo)
        cundo->endMacro();
      if (!cdone)
        return fail(cerr);
      QJsonObject r;
        r.insert(QStringLiteral("ok"), true);
      r.insert(QStringLiteral("a"), scene->symbolRegistry()->symbolInfo(cyl).name);
      r.insert(QStringLiteral("aIsCylinder"), true);
      r.insert(QStringLiteral("b"), scene->symbolRegistry()->symbolInfo(pid).name);
      r.insert(QStringLiteral("bIsPlacement"), true);
      r.insert(QStringLiteral("op"), opKey);
      return r;
    }
  }
  // 회전체 심으로 만든 부품(평면도에 돌기를 붙인 회전체)이 끼면 그쪽이 늘 A — 어느 쪽을 a 로 주어도 합쳐짐 (2026-12-29)
  if (args.value(QStringLiteral("op")).toString(QStringLiteral("union")) == QLatin1String("union")) {
    const QString ca = RevolveCore::coreAt(scene, pa), cb = RevolveCore::coreAt(scene, pb);
    if (a.isEmpty() && !ca.isEmpty())
      a = ca;
    else if (!cb.isEmpty() && cb != a && RevolveCore::coreOf(scene, a).isEmpty()) {
      a = cb;
      std::swap(pa, pb);
    }
  }
  QStringList aGroup{a};
  {
    const QMap<QString, SymbolInfo> &recs = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = recs.constBegin(); it != recs.constEnd(); ++it)
      if (it.value().type == QLatin1String("MechExtrude") &&
          it.value().props.value(QStringLiteral("BoolInto")).toString() == a)
        aGroup << it.key();
  }
  // B = 판 부품 배치 안의 점이면 그 배치 (부품 배치 후 합치기, 2026-12-03), 아니면 판
  QString b;
  QString bSource;   // 배치 없이 직접 그린 원본 축·단면 회전체 (그린 자리 그대로 배치해서 합침, 2026-12-04)
  bool bPlacement = false;
  if (!a.isEmpty()) {
    const QString pid = PartPlacement::prismPlacementAt(scene, pb, true);
    if (!pid.isEmpty() && scene->symbolRegistry()->symbolInfo(pid).props.value(QStringLiteral("Source")).toString() != a) {
      b = pid;
      bPlacement = true;
    } else {
      bSource = PartPlacement::mergeableSourceAt(scene, pb);
      if (!bSource.isEmpty())
        bPlacement = true;                           // b 는 합치기 직전에 배치를 만들어 채움
      else
        b = PlateView::plateAt(scene, pb, true, aGroup);
    }
  }
  if (a.isEmpty() || (b.isEmpty() && bSource.isEmpty())) {
    // b 에 회전체가 있는데 못 고르면 그 까닭 (세로 축·배치가 있는 원본, 2026-12-06)
    const QString why = a.isEmpty() ? QString() : PartPlacement::mergeBlockReason(scene, pb);
    return fail(why.isEmpty() ? QStringLiteral("a 또는 b 점에 판(단독 돌출)이 없습니다.") : why);
  }
  if (a == b)
    return fail(QStringLiteral("a 와 b 가 같은 판입니다. 서로 다른 판 안의 점을 주세요."));

  // 방법 문자열 → ExtrudeFeature::BoolOp
  const QString opKey = args.value(QStringLiteral("op")).toString(QStringLiteral("union")).trimmed().toLower();
  int op = ExtrudeFeature::BoolUnion;
  if (opKey == QLatin1String("subtract"))
    op = ExtrudeFeature::BoolSubtract;
  else if (opKey == QLatin1String("intersect"))
    op = ExtrudeFeature::BoolIntersect;
  else if (opKey != QLatin1String("union"))
    return fail(QStringLiteral("op 은 union | subtract | intersect 중 하나입니다."));
  if (bPlacement && op == ExtrudeFeature::BoolIntersect)
    return fail(QStringLiteral("배치한 부품은 합치기(union)·빼기(subtract)만 됩니다."));

  // Z 범위가 같아 평면 모양으로 끝나는지(exact) 미리 알려 준다
  QPainterPath preview;
  double z0 = 0.0, z1 = 0.0;
  bool exact = true;
  if (bPlacement)
    exact = false;                                   // 배치: 3D 는 Blender 불리언 / 화면은 Z 구간 모양
  else
    ExtrudeFeature::previewBool(scene, a, b, op, preview, z0, z1, exact);

  QUndoStack *undo = m_ctx->undoStack();
  if (undo)
    undo->beginMacro(QStringLiteral("부품 합치기"));
  ProjectionView::pushApplyConcealedOnUndo(undo, scene);   // 실행 취소 끝에 숨김 다시 계산 (BoolTool 과 같음)
  QString error;
  // 직접 그린 회전체: 같은 실행 취소 묶음 안에서 그린 자리·Z 0 에 배치를 먼저 만든다 (BoolTool 과 같음)
  if (!bSource.isEmpty()) {
    b = PartPlacement::placeInPlace(m_ctx, scene, bSource, &error);
    if (b.isEmpty() && error.isEmpty())
      error = QStringLiteral("회전체를 그린 자리에 배치하지 못했습니다.");
  }
  const bool done = !b.isEmpty() &&
                    ExtrudeFeature::setBool(scene, undo, a, b, op, args.value(QStringLiteral("name")).toString().trimmed(),
                                            &error);
  bool sectionOutline = false;
  if (done && bPlacement) {
    // 배치 선: keepLines = true 면 조립 선(점선)으로 남김, 아니면 하우징 외형에 흡수 (메뉴 설정창과 같음)
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const SymbolInfo ob = reg->symbolInfo(b);
    SymbolInfo nb = ob;
    if (args.value(QStringLiteral("keepLines")).toBool(false))
      nb.props[QStringLiteral("BoolKeepLines")] = true;
    else
      nb.props.remove(QStringLiteral("BoolKeepLines"));
    if (undo)
      undo->push(new UpdateRegistryCommand(reg, b, ob, nb));
    else
      reg->registerSymbol(b, nb);
    PartPlacement::redraw(m_ctx, scene, b);
  }
  if (done) {
    // B 가 혼자일 때 그린 결과 외형(boolout:<B>)은 지움 — A 묶음 외형이 B 까지 그림 (겹침 방지, BoolTool 과 같음)
    if (!bPlacement)
      BoolMenu::removeOutline(m_ctx, scene, b);
    SectionView::holdOutline(true);                   // 투상도 다시 그리는 동안 외형은 그리지 않음 (끝에서 한 번)
    ProjectionView::regeneratePart(m_ctx, scene, a);   // A 의 투상도는 새 모양으로
    if (!bPlacement)
      ProjectionView::regeneratePart(m_ctx, scene, b);
    SectionView::holdOutline(false);
    // 메뉴 도구와 같이: 단면이면 스케치선 자동 끄기 + 단면 외형
    sectionOutline = BoolMenu::autoSectionOutline(m_ctx, scene, a);
    if (!sectionOutline && ExtrudeFeature::sketchHidden(scene, a))
      BoolMenu::refreshOutline(m_ctx, scene, a);
    else if (!sectionOutline && bPlacement)
      BoolMenu::setSketch(m_ctx, scene, a, true);     // 배치 합치기: 합친 모양을 결과 외형선으로 (메뉴 도구와 같음)
  }
  if (!done && !bSource.isEmpty() && !b.isEmpty())
    PartPlacement::removePlacement(m_ctx, scene, b);  // 실패 → 자동으로 만든 배치는 지움
  if (undo)
    undo->endMacro();
  if (!done)
    return fail(error.isEmpty() ? QStringLiteral("부품 합치기에 실패했습니다.") : error);

  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("a"), scene->symbolRegistry()->symbolInfo(a).name);
  result.insert(QStringLiteral("b"), scene->symbolRegistry()->symbolInfo(b).name);
  result.insert(QStringLiteral("op"), ExtrudeFeature::boolOpKey(op));
  result.insert(QStringLiteral("exact"), exact);   // false = Z 범위가 달라 Blender 불리언으로 처리
  result.insert(QStringLiteral("bIsPlacement"), bPlacement);
  result.insert(QStringLiteral("sectionOutline"), sectionOutline);   // true = 단면이라 스케치선 끄고 단면 외형
  return result;
}

// 합친 판의 스케치선 끄기/켜기 (선택 모드 오른쪽 클릭 메뉴와 같은 처리)
//   at = 합친 판(A 또는 B) 안의 점, hide = true(끄기, 기본) / false(켜기)
// 부품 대칭 편집 (선택 모드 오른쪽 클릭 > 대칭 편집 과 같음, 2026-12-05)
//   at = 정면도에서 부품 안의 점 (또는 plate = 판 UUID), axis = "x"|"y"|"z", on = 켜기(기본 true)/끄기,
//   detect = true 면 판별만 (기록 안 함). 결과 = 켠 대칭면 (X·Y 도면 절대, Z 깊이)
QJsonObject AiBridgeServer::toolPartSymmetry(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  QString plate = args.value(QStringLiteral("plate")).toString();
  if (plate.isEmpty()) {
    QPointF at;
    if (!readPoint(args.value(QStringLiteral("at")), at))
      return fail(QStringLiteral("at(정면도 부품 안의 점) 또는 plate 가 필요합니다."));
    plate = BoolMenu::frontPartAt(scene, at);
    if (plate.isEmpty())
      return fail(QStringLiteral("at 에서 부품을 찾지 못했습니다."));
  }
  QJsonObject res;
  const QString ax = args.value(QStringLiteral("axis")).toString().toLower();
  if (!ax.isEmpty()) {
    const PartSymmetry::Axis axis = ax == QLatin1String("x") ? PartSymmetry::AxisX
                                    : ax == QLatin1String("y") ? PartSymmetry::AxisY
                                                               : PartSymmetry::AxisZ;
    if (ax != QLatin1String("x") && ax != QLatin1String("y") && ax != QLatin1String("z"))
      return fail(QStringLiteral("axis 는 x, y, z 중 하나입니다."));
    QString why;
    bool ok = false;
    if (args.value(QStringLiteral("detect")).toBool(false)) {
      double center = 0.0;
      ok = PartSymmetry::detect(scene, plate, axis, center, &why);
      res.insert(QStringLiteral("center"), center);
    } else {
      ok = PartSymmetry::set(m_ctx, scene, plate, axis, args.value(QStringLiteral("on")).toBool(true), &why);
    }
    res.insert(QStringLiteral("ok"), ok);
    if (!why.isEmpty())
      res.insert(QStringLiteral("message"), why);
  }
  // pairHoles = true: 짝 없는 구멍 짝 만들기 (대칭 편집 메뉴와 같음)
  if (args.value(QStringLiteral("pairHoles")).toBool(false)) {
    const QList<HoleItem *> lonely = HoleSymLink::unpaired(scene, plate);
    if (m_ctx->undoStack())
      m_ctx->undoStack()->beginMacro(QStringLiteral("짝 없는 구멍 짝 만들기"));
    res.insert(QStringLiteral("pairedHoles"), HoleSymLink::mirrorNew(m_ctx, scene, lonely));
    if (m_ctx->undoStack())
      m_ctx->undoStack()->endMacro();
  }
  // 짝 구멍 묶음 (확인용): 묶음마다 구멍 중심들
  {
    QMap<QString, QJsonArray> groups;
    const QList<QGraphicsItem *> all = scene->items();
    for (int i = 0; i < all.size(); ++i) {
      const HoleItem *h = dynamic_cast<const HoleItem *>(all.at(i));
      const QString g = h ? h->data(HOLE_DATA_SYM_GROUP).toString() : QString();
      if (g.isEmpty())
        continue;
      const QPointF c = h->holeData().position.toPointF();
      QJsonObject o;
      o.insert(QStringLiteral("x"), c.x());
      o.insert(QStringLiteral("y"), c.y());
      o.insert(QStringLiteral("d"), h->holeData().diameter);
      groups[g].append(o);
    }
    QJsonObject gj;
    for (QMap<QString, QJsonArray>::const_iterator it = groups.constBegin(); it != groups.constEnd(); ++it)
      gj.insert(it.key(), it.value());
    res.insert(QStringLiteral("holeGroups"), gj);
  }
  const PartSymmetry::Planes pl = PartSymmetry::planesOf(scene, plate);
  QJsonObject planes;
  if (pl.x)
    planes.insert(QStringLiteral("x"), pl.xc);
  if (pl.y)
    planes.insert(QStringLiteral("y"), pl.yc);
  if (pl.z)
    planes.insert(QStringLiteral("z"), pl.zc);
  res.insert(QStringLiteral("plate"), plate);
  res.insert(QStringLiteral("planes"), planes);
  return res;
}

// 대칭 부품 반쪽 보기 (2026-12-05) — 판 측면도·평면도 오른쪽 클릭 [반쪽 보기] 와 같음.
//   at = 그 투상도 안(선 근처)의 점, axis = x|y|z (선택지가 하나면 생략), keep = left|right|top|bottom|off.
//   숨는 쪽에 짝 없는 구멍·R 이 있으면 적용하지 않고 알려 줌 — pairHoles = true(구멍 짝 만들고) 또는 force = true(그대로)
QJsonObject AiBridgeServer::toolHalfView(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  QPointF at;
  if (!readPoint(args.value(QStringLiteral("at")), at))
    return fail(QStringLiteral("at(측면도·평면도 안의 점)이 필요합니다."));
  // 확인(뷰·선택지·짝 없는 형상) 동안 판 계산을 한 번만 — 도면을 바꾸기 전에 끝냄
  QScopedPointer<PartPlacement::CacheScope> cache(new PartPlacement::CacheScope(scene));
  QString plate;
  PlateView::FaceView fv;
  if (!HalfView::viewAtPos(scene, at, plate, fv))
    return fail(QStringLiteral("at 에서 판 측면도·평면도나 회전체 측면도를 찾지 못했습니다."));
  QJsonObject res;
  res.insert(QStringLiteral("plate"), plate);
  res.insert(QStringLiteral("viewId"), fv.viewId);
  res.insert(QStringLiteral("view"), ProjectionView::kindName(fv.kind));
  const QList<HalfView::Option> opts = HalfView::options(scene, plate, fv);
  QJsonArray oj;
  for (int i = 0; i < opts.size(); ++i) {
    QJsonObject o;
    o.insert(QStringLiteral("axis"), opts.at(i).axis);
    o.insert(QStringLiteral("keep"), opts.at(i).vertical ? QJsonArray{QStringLiteral("left"), QStringLiteral("right")}
                                                         : QJsonArray{QStringLiteral("top"), QStringLiteral("bottom")});
    o.insert(QStringLiteral("line"), QJsonArray{opts.at(i).p.x(), opts.at(i).p.y(), opts.at(i).dir.x(), opts.at(i).dir.y()});
    oj.append(o);
  }
  res.insert(QStringLiteral("options"), oj);
  // 오른쪽 클릭 메뉴에 나올 글자 (시험용)
  if (args.value(QStringLiteral("menu")).toBool(false))
    res.insert(QStringLiteral("menu"), QJsonArray::fromStringList(HalfView::menuTexts(scene, at)));
  const QString keep = args.value(QStringLiteral("keep")).toString().toLower();
  if (!keep.isEmpty()) {
    QString why;
    bool ok = false;
    QUndoStack *undo = m_ctx->undoStack();
    if (keep == QLatin1String("off")) {
      if (undo)
        undo->beginMacro(QStringLiteral("전체 보기로"));
      ok = HalfView::set(m_ctx, scene, plate, fv.viewId, QString(), QString(), &why);
      if (undo)
        undo->endMacro();
    } else {
      QString axis = args.value(QStringLiteral("axis")).toString().toLower();
      QStringList off;
      const QList<HalfView::Option> cand = HalfView::menuOptions(scene, plate, fv, off);
      if (axis.isEmpty() && opts.size() == 1)
        axis = opts.first().axis;
      else if (axis.isEmpty() && cand.size() == 1)
        axis = cand.first().axis;
      // 꺼진 대칭면이면 부품이 대칭인지 확인해 함께 켬 (오른쪽 클릭 메뉴와 같음, 2026-12-25)
      HalfView::Cut cut;
      HalfView::Option opt;
      bool turnOn = false;
      const bool found = !axis.isEmpty() && HalfView::resolveAxis(scene, plate, fv, axis, opt, turnOn, &why) &&
                         HalfView::makeCut(opt, keep, cut);
      if (!found && !why.isEmpty())
        return fail(why);
      if (!found)
        return fail(QStringLiteral("이 투상도에서 axis '%1' · keep '%2' 로 반쪽 보기를 할 수 없습니다 (options 참고).").arg(axis, keep));
      QList<HoleItem *> lonely;
      int rCount = 0;
      HalfView::unpairedHidden(scene, plate, fv.viewId, cut, lonely, rCount);
      res.insert(QStringLiteral("unpairedHoles"), int(lonely.size()));
      res.insert(QStringLiteral("unpairedFillets"), rCount);
      const bool pair = args.value(QStringLiteral("pairHoles")).toBool(false) && !HalfView::isRound(scene, plate);
      if ((!lonely.isEmpty() || rCount > 0) && !pair && !args.value(QStringLiteral("force")).toBool(false)) {
        res.insert(QStringLiteral("ok"), false);
        res.insert(QStringLiteral("message"),
                   QStringLiteral("숨는 쪽에 짝 없는 형상이 있습니다 — pairHoles:true(구멍 짝 만들고) 또는 force:true(그대로)."));
        return res;
      }
      if (pair && !lonely.isEmpty())
        cache.reset();                                  // 짝 구멍 = 모양이 바뀜 → 캐시 끝냄 ("half" 기록만이면 그대로)
      if (undo)
        undo->beginMacro(QStringLiteral("반쪽 보기"));
      if (turnOn && PartSymmetry::set(m_ctx, scene, plate, HalfView::axisOf(axis), true, &why))
        res.insert(QStringLiteral("symmetryTurnedOn"), axis);
      if (pair && !lonely.isEmpty())
        res.insert(QStringLiteral("pairedHoles"), HoleSymLink::mirrorNew(m_ctx, scene, lonely));
      ok = HalfView::set(m_ctx, scene, plate, fv.viewId, axis, keep, &why);
      if (undo)
        undo->endMacro();
    }
    res.insert(QStringLiteral("ok"), ok);
    if (!why.isEmpty())
      res.insert(QStringLiteral("message"), why);
  }
  HalfView::Cut cur;
  if (HalfView::cutOf(scene, plate, fv.viewId, cur)) {
    QJsonObject h;
    h.insert(QStringLiteral("axis"), cur.opt.axis);
    h.insert(QStringLiteral("keep"), cur.keep);
    res.insert(QStringLiteral("half"), h);
  }
  return res;
}

// 판 투상도 모서리 R — FILLET 으로 판 투상도 선 두 개를 고른 것과 같음: at = 판 투상도(측면도·평면도·보조)의 꼭짓점 근처, r = 반지름,
//   probe = true 면 모서리만 찾아 돌려줌 (기록 안 함)
QJsonObject AiBridgeServer::toolEdgeFillet(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  // circle = id + chamfer = C: CHAMFER 에서 판 투상도 구멍 원을 고른 것과 같음 — 그 뷰 쪽 구멍 면 모따기 (2026-12-07)
  if (args.contains(QStringLiteral("circle"))) {
    CadItem *ci = dynamic_cast<CadItem *>(itemById(scene, args.value(QStringLiteral("circle")).toInt(-1)));
    if (!ci)
      return fail(QStringLiteral("circle 의 원을 찾지 못했습니다."));
    QString msg;
    bool ok = false;
    const bool handled = BoreChamfer::fromViewCircle(m_ctx, scene, ci, args.value(QStringLiteral("chamfer")).toDouble(1.0),
                                                     msg, ok, args.value(QStringLiteral("oneSide")).toBool(false));
    QJsonObject res;
    res.insert(QStringLiteral("ok"), ok);
    res.insert(QStringLiteral("handled"), handled);
    res.insert(QStringLiteral("message"), msg);
    return res;
  }
  // lines = [id1, id2]: FILLET 도구와 똑같이 두 선으로 (EdgeFillet::fromViewLines — 곧은 모서리 / 둘레 R 자동)
  if (args.value(QStringLiteral("lines")).isArray()) {
    const QJsonArray la = args.value(QStringLiteral("lines")).toArray();
    CadItem *a = la.size() > 0 ? dynamic_cast<CadItem *>(itemById(scene, la.at(0).toInt(-1))) : nullptr;
    CadItem *b = la.size() > 1 ? dynamic_cast<CadItem *>(itemById(scene, la.at(1).toInt(-1))) : nullptr;
    if (!a || !b)
      return fail(QStringLiteral("lines 의 두 선을 찾지 못했습니다."));
    if (args.contains(QStringLiteral("all")))
      EdgeFillet::setCurveAll(args.value(QStringLiteral("all")).toBool());
    QString msg;
    bool ok = false;
    // picks = [[x,y],[x,y]]: 두 선을 클릭한 점 (FILLET 처럼 클릭 쪽 모서리·원호 접점을 고름, 2026-12-05)
    QPointF pk[2];
    bool hasPicks = false;
    if (args.value(QStringLiteral("picks")).isArray()) {
      const QJsonArray pa = args.value(QStringLiteral("picks")).toArray();
      hasPicks = pa.size() == 2 && readPoint(pa.at(0), pk[0]) && readPoint(pa.at(1), pk[1]);
    }
    // chamfer = [d1, d2]: CHAMFER 처럼 모서리 C (d1 = 첫 선 쪽, d2 = 둘째 선 쪽, 2026-12-07)
    double rr = args.value(QStringLiteral("r")).toDouble(5.0);
    if (args.value(QStringLiteral("chamfer")).isArray()) {
      const QJsonArray ca = args.value(QStringLiteral("chamfer")).toArray();
      const double d1 = std::fabs(ca.size() > 0 ? ca.at(0).toDouble() : 0.0);
      const double d2 = std::fabs(ca.size() > 1 ? ca.at(1).toDouble() : d1);
      EdgeFillet::setChamfer(true, d1, d2);
      rr = std::max(d1, d2);
    }
    // oneSide = true: 대칭 편집이 켜진 부품이라도 이번만 한쪽 (FILLET 의 Shift)
    const bool handled = EdgeFillet::fromViewLines(m_ctx, scene, a, b, rr, msg, ok,
                                                   hasPicks ? &pk[0] : nullptr, hasPicks ? &pk[1] : nullptr,
                                                   args.value(QStringLiteral("oneSide")).toBool(false));
    EdgeFillet::setChamfer(false);
    QJsonObject res;
    res.insert(QStringLiteral("ok"), ok);
    res.insert(QStringLiteral("handled"), handled);
    res.insert(QStringLiteral("message"), msg);
    return res;
  }
  QPointF at;
  if (!readPoint(args.value(QStringLiteral("at")), at))
    return fail(QStringLiteral("at = 판 투상도 꼭짓점 근처 점 [x, y] 가 필요합니다."));
  const double r = args.value(QStringLiteral("r")).toDouble(5.0);
  const double tol = args.value(QStringLiteral("tol")).toDouble(2.0);
  // curve = true: 둘레 R (곡면을 따라 휘는 모서리) — all = 접선으로 이어진 전체 / 아니면 마주 보는 면 구간
  if (args.value(QStringLiteral("curve")).toBool(false)) {
    QString plate, why;
    PlateView::FaceView fv;
    QPointF vtx;
    if (!PlateView::edgeVertexAt(scene, at, args.value(QStringLiteral("tol")).toDouble(2.0), plate, fv, vtx, &why))
      return fail(why);
    PlateView::PathFillet pf;
    if (!PlateView::pathFilletOf(scene, plate, fv, vtx, args.value(QStringLiteral("all")).toBool(false), pf, &why))
      return fail(why);
    QJsonObject res;
    res.insert(QStringLiteral("points"), pf.pts.size());
    res.insert(QStringLiteral("closed"), pf.closed);
    res.insert(QStringLiteral("length"), pf.length);
    res.insert(QStringLiteral("top"), pf.top);
    if (args.value(QStringLiteral("probe")).toBool(false)) {
      res.insert(QStringLiteral("ok"), true);
      return res;
    }
    QString e;
    const QString uuid = EdgeFillet::applyPath(m_ctx, scene, fv, pf, args.value(QStringLiteral("r")).toDouble(5.0), &e);
    if (uuid.isEmpty())
      return fail(e);
    res.insert(QStringLiteral("ok"), true);
    res.insert(QStringLiteral("name"), scene->symbolRegistry()->symbolInfo(uuid).name);
    return res;
  }
  PlateView::EdgeCorner c;
  QString why;
  QElapsedTimer timer;                                 // 걸린 시간 (응답 findMs / applyMs)
  timer.start();
  bool found = false;
  {
    PartPlacement::CacheScope cache(scene);
    found = args.value(QStringLiteral("front")).toBool(false)
                ? EdgeFillet::frontCornerAt(scene, at, tol, c, &why, args.value(QStringLiteral("exact")).toBool(false),
                                            r * 0.25)
                : PlateView::edgeCornerAt(scene, at, tol, c, &why);
  }
  const qint64 findMs = timer.restart();
  if (!found)
    return fail(why);
  QJsonObject corner;
  corner.insert(QStringLiteral("plate"), scene->symbolRegistry()->symbolInfo(c.plate).name);
  corner.insert(QStringLiteral("at"), QJsonArray{c.at.x(), c.at.y()});
  corner.insert(QStringLiteral("s"), c.s);
  corner.insert(QStringLiteral("z"), c.z);
  corner.insert(QStringLiteral("quadrant"), QJsonArray{c.ds, c.dz});
  corner.insert(QStringLiteral("kind"), c.concave ? QStringLiteral("concave") : QStringLiteral("convex"));
  corner.insert(QStringLiteral("normalDeg"), c.normalDeg);
  corner.insert(QStringLiteral("w0"), c.w0);
  corner.insert(QStringLiteral("w1"), c.w1);
  corner.insert(QStringLiteral("front"), c.front);
  corner.insert(QStringLiteral("fits"), c.front ? PlateView::frontFilletFits(scene, c, r) : PlateView::filletFits(scene, c, r));
  QJsonObject result;
  result.insert(QStringLiteral("corner"), corner);
  result.insert(QStringLiteral("findMs"), double(findMs));
  if (args.value(QStringLiteral("probe")).toBool(false)) {
    result.insert(QStringLiteral("ok"), true);
    return result;
  }
  QString e;
  timer.restart();
  const QString uuid = EdgeFillet::apply(m_ctx, scene, c, r, &e);
  result.insert(QStringLiteral("applyMs"), double(timer.elapsed()));
  if (uuid.isEmpty())
    return fail(e);
  ExtrudeInfo info;
  if (ExtrudeFeature::resolve(scene, uuid, info)) {
    result.insert(QStringLiteral("x0"), info.x0);
    result.insert(QStringLiteral("x1"), info.x1);
    result.insert(QStringLiteral("cut"), info.cut);
  }
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("name"), scene->symbolRegistry()->symbolInfo(uuid).name);
  return result;
}

QJsonObject AiBridgeServer::toolBoolSketch(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  QPointF at;
  if (!readPoint(args.value(QStringLiteral("at")), at))
    return fail(QStringLiteral("at = 합친 판 안의 점 [x, y] 가 필요합니다."));
  const QString id = PlateView::plateAt(scene, at, true);
  if (id.isEmpty())
    return fail(QStringLiteral("at 에 판(단독 돌출)이 없습니다."));
  // 메뉴와 같이 A(합친 판) 기준
  QString a = id;
  const QString into = scene->symbolRegistry()->symbolInfo(id).props.value(QStringLiteral("BoolInto")).toString();
  if (!into.isEmpty() && scene->symbolRegistry()->hasSymbol(into))
    a = into;
  const bool hide = args.value(QStringLiteral("hide")).toBool(true);
  BoolMenu::setSketch(m_ctx, scene, a, hide);

  // 결과: 숨겨진 스케치 선 수 · 결과 외형선 수
  int concealed = 0, outline = 0;
  const QString tag = QStringLiteral("boolout:") + a;
  const QList<QGraphicsItem *> items = scene->items();
  for (int i = 0; i < items.size(); ++i) {
    if (!dynamic_cast<CadItem *>(items.at(i)))
      continue;
    if (items.at(i)->data(MECH_CONCEALED_HOLE).toBool())
      ++concealed;
    if (items.at(i)->data(MECH_VIEW_ID).toString() == tag)
      ++outline;
  }
  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("part"), scene->symbolRegistry()->symbolInfo(a).name);
  result.insert(QStringLiteral("sketchHidden"), ExtrudeFeature::sketchHidden(scene, a));
  result.insert(QStringLiteral("concealedItems"), concealed);
  result.insert(QStringLiteral("outlineItems"), outline);
  return result;
}

// 그리기 탭 "사각형"과 같은 모양 (설정창 없이): center, sizeX, sizeY, radius,
//   corners = ["tl","tr","br","bl"] 중 필렛할 모서리 (생략 = radius > 0 이면 전체), lines = true 면 LINE+ARC, 아니면 폴리라인
QJsonObject AiBridgeServer::toolCreateRectangle(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  QPointF c;
  if (!readPoint(args.value(QStringLiteral("center")), c))
    return fail(QStringLiteral("center = 사각형 중심 [x, y] 가 필요합니다."));
  const double w = args.value(QStringLiteral("sizeX")).toDouble(0.0);
  const double h = args.value(QStringLiteral("sizeY")).toDouble(0.0);
  if (w <= 0.0 || h <= 0.0)
    return fail(QStringLiteral("sizeX, sizeY 는 0 보다 커야 합니다."));
  double r = std::max(0.0, args.value(QStringLiteral("radius")).toDouble(0.0));
  r = std::min(r, std::min(w, h) * 0.5);
  // 필렛 모서리
  bool tl = r > 0.0, tr = r > 0.0, br = r > 0.0, bl = r > 0.0;
  if (args.value(QStringLiteral("corners")).isArray()) {
    tl = tr = br = bl = false;
    const QJsonArray cs = args.value(QStringLiteral("corners")).toArray();
    for (int i = 0; i < cs.size(); ++i) {
      const QString k = cs.at(i).toString().toLower();
      if (k == QLatin1String("tl")) tl = true;
      else if (k == QLatin1String("tr")) tr = true;
      else if (k == QLatin1String("br")) br = true;
      else if (k == QLatin1String("bl")) bl = true;
    }
  }
  Layer *layer = resolveLayer(args, err);
  if (!layer)
    return err;
  const QPen pen = penForLayer(layer);

  std::vector<double> bulges;
  const std::vector<MyVector> verts = RectangleTool::computeRoundedRect(
      c, w, h, tl ? r : 0.0, tr ? r : 0.0, br ? r : 0.0, bl ? r : 0.0, bulges);
  if (!args.value(QStringLiteral("lines")).toBool(false)) {
    QGraphicsItem *item = m_ctx->entityFactory()->createPolyline(verts, true, pen, bulges);
    return placeItem(scene, item, layer);
  }
  // 라인 방식: 꼭짓점 사이 구간마다 LINE(bulge 0) 또는 ARC(bulge ≠ 0)
  QUndoStack *undo = m_ctx->undoStack();
  if (undo)
    undo->beginMacro(QStringLiteral("사각형"));
  int count = 0;
  for (size_t i = 0; i < verts.size(); ++i) {
    const MyVector &p = verts[i];
    const MyVector &q = verts[(i + 1) % verts.size()];
    MyVector ac;
    double ar = 0.0, a0 = 0.0, sw = 0.0;
    QGraphicsItem *item = nullptr;
    if (MyPolyline::bulgeArc(p, q, bulges[i], ac, ar, a0, sw)) {
      // MyArc = 도 단위 반시계 → 시계 방향 호는 끝점에서 시작
      double startDeg = qRadiansToDegrees(sw > 0.0 ? a0 : a0 + sw);
      startDeg = std::fmod(startDeg + 360.0, 360.0);
      item = m_ctx->entityFactory()->createArc(ac.toPointF(), ar, startDeg, qRadiansToDegrees(std::fabs(sw)), pen);
    } else if (p.distanceTo(q) > 1e-9) {
      item = m_ctx->entityFactory()->createLine(QLineF(p.toPointF(), q.toPointF()), pen);
    }
    if (item) {
      placeItem(scene, item, layer);
      ++count;
    }
  }
  if (undo)
    undo->endMacro();
  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("items"), count);
  return result;
}

// 판 높이·두께·깊이 맞춤 (속성 창의 판 표와 같은 처리)
//   plate = 판 이름. bottom/thickness = 시작 높이·두께 (맞춤 중이면 bottom 무시), alignTo/alignMode/alignDist = 깊이 맞춤,
//   unalign = true 면 맞춤 해제(지금 높이로 고정). 응답 z0/z1 = 지금 깊이 범위, align = 맞춤 글자
// 단면도 만들기 (메뉴 3D 기계용 > 단면도 만들기 와 같은 처리, 창 없이)
//   part = 판(또는 합친 부품) 이름, z = 절단 깊이(정면 기준 Z, + = 앞), dy = 정면 자리에서 세로로 옮길 거리
//   frontSection = true/false 면 결과 외형을 정면 단면/정면도로 (오른쪽 클릭 메뉴와 같음, 단면도는 안 만듦)
QJsonObject AiBridgeServer::toolSectionView(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  const QString name = args.value(QStringLiteral("part")).toString().trimmed();
  QString uuid;
  const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
  for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd() && uuid.isEmpty(); ++it)
    if (it.value().type == QLatin1String("MechExtrude") && it.value().name == name)
      uuid = it.key();
  if (uuid.isEmpty())
    return fail(QStringLiteral("부품 \"%1\" 를 찾지 못했습니다.").arg(name));
  const QString a = SectionView::groupOf(scene, uuid);
  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  if (args.contains(QStringLiteral("frontSection"))) {
    BoolMenu::setFrontSection(m_ctx, scene, a, args.value(QStringLiteral("frontSection")).toBool());
    return result;
  }
  // 단면 평면 (2026-12-04): y 를 주면 정면도 높이 y 가로 절단 → 위에서 본 단면. 가로 = 평면도와 맞춤,
  //   dy = 정면 기준점에서 Z = 0 줄까지 세로 거리 (기본: 평면도 아래 −(평면도 높이 + 여유))
  if (args.contains(QStringLiteral("y"))) {
    const double y = args.value(QStringLiteral("y")).toDouble();
    QPainterPath pc;
    double yLo = 0.0, yHi = 0.0;
    if (!BoolMenu::planCutRegion(scene, a, y, pc, &yLo, &yHi))
      return fail(QStringLiteral("Y = %1 에서는 잘리는 재료가 없습니다 (부품 높이 %2 ~ %3).").arg(y).arg(yLo).arg(yHi));
    ExtrudeInfo fei;
    QPointF a0, ref;
    if (!PlateView::frame(scene, a, fei, a0, ref))
      a0 = QPointF();
    // 평면도가 없으면 정면도 바로 아래 (단면 윗변이 정면 아랫변에서 여유만큼 아래)
    const QRectF pb0 = pc.boundingRect();
    QRectF fbox;
    const double gap0 = std::max(20.0, pb0.height() * 0.5);
    double dx = 0.0, dyDefault = -400.0;
    if (BoolMenu::frontBox(scene, a, fbox))
      dyDefault = fbox.top() - gap0 + pb0.top() - a0.y();
    const QList<PlateView::FaceView> fvs = PlateView::views(scene, a);
    for (int i = 0; i < fvs.size(); ++i)
      if (fvs.at(i).kind == ProjectionView::Top && !fvs.at(i).planCut) {   // 단면 평면은 평면도가 아님
        dx = fvs.at(i).center.x() - a0.x();
        // 평면도 아래에 단면 높이 + 여유만큼 (평면도 Z = 0 줄 기준)
        const QRectF pb = pc.boundingRect();
        dyDefault = fvs.at(i).center.y() - a0.y() - (pb.height() + 2.0 * std::max(20.0, pb.height() * 0.3));
        break;
      }
    QUndoStack *pundo = m_ctx->undoStack();
    if (pundo)
      pundo->beginMacro(QStringLiteral("단면 평면 만들기"));
    QString plabel;
    const bool pok = SectionView::addPlan(m_ctx, scene, a, y, dx, args.value(QStringLiteral("dy")).toDouble(dyDefault), &plabel);
    if (pundo)
      pundo->endMacro();
    if (!pok)
      return fail(QStringLiteral("단면 평면을 만들지 못했습니다."));
    const QRectF pb = pc.boundingRect();
    result.insert(QStringLiteral("label"), plabel);
    result.insert(QStringLiteral("plan"), true);
    result.insert(QStringLiteral("cutBoxXZ"), QJsonArray{pb.left(), pb.top(), pb.right(), pb.bottom()});
    return result;
  }
  const double z = args.value(QStringLiteral("z")).toDouble(0.0);
  QPainterPath cut;
  double zLo = 0.0, zHi = 0.0;
  if (!BoolMenu::cutRegion(scene, a, z, cut, &zLo, &zHi))
    return fail(QStringLiteral("Z = %1 에서는 잘리는 재료가 없습니다 (부품 깊이 %2 ~ %3).").arg(z).arg(zLo).arg(zHi));
  QUndoStack *undo = m_ctx->undoStack();
  if (undo)
    undo->beginMacro(QStringLiteral("단면도 만들기"));
  QString label;
  const bool ok = SectionView::add(m_ctx, scene, a, z, args.value(QStringLiteral("dy")).toDouble(-200.0), &label);
  if (undo)
    undo->endMacro();
  if (!ok)
    return fail(QStringLiteral("단면도를 만들지 못했습니다."));
  const QRectF b = cut.boundingRect();
  result.insert(QStringLiteral("label"), label);
  // 잘린 면적 (고리 넓이 합 — 구멍 고리는 방향이 반대라 빠짐)
  double area = 0.0;
  const QList<QPolygonF> polys = cut.simplified().toSubpathPolygons();
  for (int i = 0; i < polys.size(); ++i) {
    const QPolygonF &pg = polys.at(i);
    double sum = 0.0;
    for (int k = 0; k < pg.size(); ++k)
      sum += pg.at(k).x() * pg.at((k + 1) % pg.size()).y() - pg.at((k + 1) % pg.size()).x() * pg.at(k).y();
    area += sum * 0.5;
  }
  result.insert(QStringLiteral("cutArea"), std::fabs(area));
  result.insert(QStringLiteral("cutBox"), QJsonArray{b.left(), b.top(), b.right(), b.bottom()});
  return result;
}

QJsonObject AiBridgeServer::toolPlateDepth(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
  QString plate, host;
  const QString plateName = args.value(QStringLiteral("plate")).toString().trimmed();
  const QString hostName = args.value(QStringLiteral("alignTo")).toString().trimmed();
  for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
    if (it.value().type != QLatin1String("MechExtrude"))
      continue;
    if (plate.isEmpty() && it.value().name == plateName)
      plate = it.key();
    if (host.isEmpty() && !hostName.isEmpty() && it.value().name == hostName)
      host = it.key();
  }
  if (plate.isEmpty())
    return fail(QStringLiteral("판 \"%1\" 를 찾지 못했습니다.").arg(plateName));
  QString perr;
  if (args.contains(QStringLiteral("unalign")) && args.value(QStringLiteral("unalign")).toBool()) {
    if (!ExtrudeFeature::setDepthAlign(m_ctx, scene, plate, ExtrudeFeature::DepthAlign(), &perr))
      return fail(perr);
  } else if (!hostName.isEmpty()) {
    if (host.isEmpty())
      return fail(QStringLiteral("기준 판 \"%1\" 를 찾지 못했습니다.").arg(hostName));
    ExtrudeFeature::DepthAlign a;
    a.host = host;
    a.mode = args.value(QStringLiteral("alignMode")).toString(QStringLiteral("center"));
    a.dist = args.value(QStringLiteral("alignDist")).toDouble(0.0);
    if (!ExtrudeFeature::setDepthAlign(m_ctx, scene, plate, a, &perr))
      return fail(perr);
  }
  if (args.contains(QStringLiteral("thickness")) || args.contains(QStringLiteral("bottom"))) {
    ExtrudeInfo cur;
    if (!ExtrudeFeature::resolve(scene, plate, cur))
      return fail(QStringLiteral("판의 공간을 찾지 못했습니다."));
    const double bottom = args.value(QStringLiteral("bottom")).toDouble(cur.x0);
    const double thick = args.value(QStringLiteral("thickness")).toDouble(cur.x1 - cur.x0);
    if (!ExtrudeFeature::setPlateHeight(m_ctx, scene, plate, bottom, thick, &perr))
      return fail(perr);
  }
  ExtrudeInfo ei;
  ExtrudeFeature::resolve(scene, plate, ei);
  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("name"), ei.name);
  result.insert(QStringLiteral("z0"), ei.x0);
  result.insert(QStringLiteral("z1"), ei.x1);
  ExtrudeFeature::DepthAlign a;
  if (ExtrudeFeature::depthAlign(scene, plate, a))
    result.insert(QStringLiteral("align"), scene->symbolRegistry()->symbolInfo(a.host).name + QStringLiteral(" · ") +
                                               ExtrudeFeature::alignModeLabel(a.mode, a.dist));
  return result;
}

// 원기둥 만들기 (메뉴 3D 기계용 > 원기둥 만들기 / cyl3d 와 같은 처리, 창 없이, 2026-12-03)
//   at = 기준점, base = start|center|end (기본 start = 가로 왼쪽 끝·세로 아래 끝 중심), diameter, length,
//   chamfer, fit, view = outline|section, vertical, name. part = 기존 원기둥 이름이면 그 원기둥을 새 값으로 고침(at 무시)
QJsonObject AiBridgeServer::toolCreateCylinder(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  QString existing;
  const QString partName = args.value(QStringLiteral("part")).toString().trimmed();
  if (!partName.isEmpty()) {
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd() && existing.isEmpty(); ++it)
      if (it.value().name == partName && CylinderPart::isCylinder(scene, it.key()))
        existing = it.key();
    if (existing.isEmpty())
      return fail(QStringLiteral("이름이 '%1' 인 원기둥이 없습니다.").arg(partName));
  }
  CylinderParams p = existing.isEmpty() ? CylinderParams() : CylinderPart::paramsOf(scene, existing);
  p.name = args.value(QStringLiteral("name")).toString(p.name).trimmed();
  p.d = args.value(QStringLiteral("diameter")).toDouble(p.d);
  p.l = args.value(QStringLiteral("length")).toDouble(p.l);
  p.c = args.value(QStringLiteral("chamfer")).toDouble(p.c);
  if (args.contains(QStringLiteral("fit")))
    p.fit = args.value(QStringLiteral("fit")).toString().trimmed();
  if (args.contains(QStringLiteral("view")))
    p.section = args.value(QStringLiteral("view")).toString() == QLatin1String("section");
  if (args.contains(QStringLiteral("vertical")))
    p.vertical = args.value(QStringLiteral("vertical")).toBool();
  QString error;
  QString uuid = existing;
  if (!existing.isEmpty()) {
    if (!CylinderPart::update(m_ctx, scene, existing, p, &error))
      return fail(error);
  } else {
    QPointF at;
    if (!readPoint(args.value(QStringLiteral("at")), at))
      return fail(QStringLiteral("at = 기준점 [x, y] 가 필요합니다."));
    const QString b = args.value(QStringLiteral("base")).toString(QStringLiteral("start"));
    const int base = b == QLatin1String("center") ? 1 : (b == QLatin1String("end") ? 2 : 0);
    uuid = CylinderPart::create(m_ctx, scene, p, at - CylinderPart::baseOffset(p, base), &error);
    if (uuid.isEmpty())
      return fail(error);
  }
  const QMap<QString, QVariant> pr = scene->symbolRegistry()->symbolInfo(uuid).props;
  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("name"), scene->symbolRegistry()->symbolInfo(uuid).name);
  result.insert(QStringLiteral("updated"), !existing.isEmpty());
  result.insert(QStringLiteral("axisStart"), QJsonArray{pr.value(QStringLiteral("CylAx")).toDouble(), pr.value(QStringLiteral("CylAy")).toDouble()});
  result.insert(QStringLiteral("diameter"), p.d);
  result.insert(QStringLiteral("length"), p.l);
  result.insert(QStringLiteral("chamfer"), p.c);
  result.insert(QStringLiteral("fits"), pr.value(QStringLiteral("Fits")).toString());
  result.insert(QStringLiteral("source"), pr.value(QStringLiteral("Source"), QStringLiteral("hatch")).toString());
  return result;
}

// 부품 배치 (메뉴 3D 기계용 > 부품 배치 / place3d 와 같은 처리, 창 없이)
//   part = 원본 축 이름(예: "축-1") 또는 pick = 축 위의 점, to = 놓을 기준점, base = left|center|right(기본 left), flip
QJsonObject AiBridgeServer::toolPlacePart(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  // 깊이(Z): depthMode = mid|front|back|abs, depth = 값 (회전체 배치, 2026-12-03)
  PartPlacement::DepthSpec depth;
  depth.mode = args.value(QStringLiteral("depthMode")).toString(QStringLiteral("mid"));
  depth.value = args.value(QStringLiteral("depth")).toDouble(0.0);
  // placement = 기존 배치 이름이면 그 배치의 깊이만 바꿈
  const QString placementName = args.value(QStringLiteral("placement")).toString().trimmed();
  if (!placementName.isEmpty()) {
    const QStringList pls = PartPlacement::placements(scene);
    QString pid;
    for (int i = 0; i < pls.size() && pid.isEmpty(); ++i)
      if (scene->symbolRegistry()->symbolInfo(pls.at(i)).name == placementName)
        pid = pls.at(i);
    if (pid.isEmpty())
      return fail(QStringLiteral("이름이 '%1' 인 배치가 없습니다.").arg(placementName));
    // hidden = true/false 면 안보이기·보이기만 (투상도도 다시 그림, 2026-12-08)
    if (args.contains(QStringLiteral("hidden"))) {
      const bool hide = args.value(QStringLiteral("hidden")).toBool();
      const int n = PartPlacement::setHiddenWithViews(m_ctx, scene, QStringList{pid}, hide);
      QJsonObject r;
      r.insert(QStringLiteral("ok"), true);
      r.insert(QStringLiteral("name"), placementName);
      r.insert(QStringLiteral("hidden"), hide);
      r.insert(QStringLiteral("changed"), n);
      return r;
    }
    if (!PartPlacement::setDepth(m_ctx, scene, pid, depth))
      return fail(QStringLiteral("판형 부품 배치는 깊이를 바꿀 수 없습니다 (원본 깊이 그대로)."));
    QJsonObject r;
    r.insert(QStringLiteral("ok"), true);
    r.insert(QStringLiteral("name"), placementName);
    r.insert(QStringLiteral("depthMode"), depth.mode);
    r.insert(QStringLiteral("depth"), depth.value);
    r.insert(QStringLiteral("axisZ"), PartPlacement::placementZ(scene, pid));
    r.insert(QStringLiteral("host"), PartPlacement::depthHostName(scene, pid));
    QJsonArray hs;
    PartPlacement::CacheScope holeCache(scene);   // 읽기만 함 — 계산 한 번만
    const QMap<QString, SymbolInfo> &allr = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = allr.constBegin(); it != allr.constEnd(); ++it) {
      if (it.value().type != QLatin1String("MechExtrude"))
        continue;
      const QList<PlateHole> phs = PartPlacement::housingHoles(scene, it.key());
      for (int i = 0; i < phs.size(); ++i)
        hs.append(QJsonObject{{QStringLiteral("housing"), it.value().name},
                              {QStringLiteral("entry"), QJsonArray{phs.at(i).entry.x(), phs.at(i).entry.y(), phs.at(i).entry.z()}},
                              {QStringLiteral("diameter"), phs.at(i).hole.diameter}});
    }
    r.insert(QStringLiteral("housingHoles"), hs);
    return r;
  }
  QString src;
  const QString partName = args.value(QStringLiteral("part")).toString().trimmed();
  if (!partName.isEmpty()) {
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd() && src.isEmpty(); ++it)
      if ((it.value().type == QLatin1String("MechShaft") || it.value().type == QLatin1String("MechDeepGrooveBearing") ||
           it.value().type == QLatin1String("MechRevolve") ||
           (it.value().type == QLatin1String("MechExtrude") && PartPlacement::isPrism(scene, it.key()))) &&
          it.value().name == partName)
        src = it.key();
  } else {
    QPointF pick;
    if (readPoint(args.value(QStringLiteral("pick")), pick))
      src = PartPlacement::partAt(scene, pick);
  }
  if (src.isEmpty())
    return fail(QStringLiteral("배치할 부품을 찾지 못했습니다. part = 축·베어링·단면 회전체 이름(예: \"축-1\") 또는 pick = 부품 위의 점."));
  QPointF to;
  if (!readPoint(args.value(QStringLiteral("to")), to))
    return fail(QStringLiteral("to = 놓을 기준점 [x, y] 가 필요합니다."));
  const QString base = args.value(QStringLiteral("base")).toString(QStringLiteral("left"));
  const double L = PartPlacement::partLength(scene, src);
  if (L <= 0.0) {
    QPointF lp;
    double ll = 0.0;
    QString why;
    PartPlacement::sourceFrame(scene, src, lp, ll, &why);
    return fail(why.isEmpty() ? QStringLiteral("부품 길이를 읽지 못했습니다.") : why);
  }
  const double off = base == QLatin1String("center") ? L * 0.5 : (base == QLatin1String("right") ? L : 0.0);
  QPointF origin(to.x() - off, to.y());
  const bool prism = PartPlacement::isPrism(scene, src);
  if (prism) {
    // 판형 부품: 기준점 = 외곽 상자의 left(왼쪽 아래)|right(오른쪽 아래)|center|topleft|topright
    QList<QPointF> offs;
    QStringList names;
    PartPlacement::basePoints(scene, src, offs, names);
    const QStringList keys{QStringLiteral("left"), QStringLiteral("right"), QStringLiteral("center"),
                           QStringLiteral("topleft"), QStringLiteral("topright")};
    origin = to - offs.value(std::max(0, int(keys.indexOf(base))), QPointF(0.0, 0.0));
  }
  QString perr;
  PartPlacement::HoleSpec spec;   // 하우징 구멍 (조립 2단계): holeMode clear|fit|none, holeClear, holeTol
  spec.mode = args.value(QStringLiteral("holeMode")).toString(spec.mode);
  spec.clearance = args.value(QStringLiteral("holeClear")).toDouble(spec.clearance);
  spec.tolerance = args.value(QStringLiteral("holeTol")).toString(spec.tolerance);
  const int walls = PartPlacement::wallCount(scene, src, origin, args.value(QStringLiteral("flip")).toBool(false), &depth);
  const QString id = PartPlacement::place(m_ctx, scene, src, origin, args.value(QStringLiteral("flip")).toBool(false), spec, &perr,
                                          true, depth);
  if (id.isEmpty())
    return fail(perr);
  // 여기부터는 읽기만 함 (축선 Z·하우징 구멍) → 판 풀이·하우징 단면을 한 번만 계산
  //   (캐시 없이 판마다 다시 풀어 디버그에서 7 초쯤 걸렸음, 2026-12-08)
  PartPlacement::CacheScope readCache(scene);
  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("name"), scene->symbolRegistry()->symbolInfo(id).name);
  result.insert(QStringLiteral("source"), scene->symbolRegistry()->symbolInfo(src).name);
  result.insert(QStringLiteral("origin"), QJsonArray{origin.x(), origin.y()});
  result.insert(QStringLiteral("length"), L);
  result.insert(QStringLiteral("walls"), walls);
  if (PartPlacement::isRevolvePlacement(scene, id)) {
    result.insert(QStringLiteral("axisZ"), PartPlacement::placementZ(scene, id));
    result.insert(QStringLiteral("depthHost"), PartPlacement::depthHostName(scene, id));
  }
  // 베어링·커버가 끼워진 축 배치 (그 축을 옮기면 따라감)
  const QString mount = scene->symbolRegistry()->symbolInfo(id).props.value(QStringLiteral("Mount")).toString();
  if (!mount.isEmpty())
    result.insert(QStringLiteral("mount"), scene->symbolRegistry()->symbolInfo(mount).name);
  // 하우징 구멍 (축선 높이에서 놓인 모든 구멍: 지름·카운터보어·공차)
  //   읽기만 함 → 판 풀이·하우징 단면을 한 번만 계산 (캐시 없이 판마다 다시 풀어 디버그에서 7 초쯤 걸렸음, 2026-12-08)
  QJsonArray holes;
  const QStringList hids = PartPlacement::placements(scene);
  Q_UNUSED(hids);
  const QMap<QString, SymbolInfo> &all2 = scene->symbolRegistry()->allSymbols();
  for (QMap<QString, SymbolInfo>::const_iterator it = all2.constBegin(); it != all2.constEnd(); ++it) {
    if (it.value().type != QLatin1String("MechExtrude"))
      continue;
    const QList<PlateHole> phs = PartPlacement::housingHoles(scene, it.key());
    for (int i = 0; i < phs.size(); ++i) {
      QJsonObject h;
      h.insert(QStringLiteral("housing"), it.value().name);
      h.insert(QStringLiteral("entry"), QJsonArray{phs.at(i).entry.x(), phs.at(i).entry.y()});
      h.insert(QStringLiteral("dir"), phs.at(i).dir.x());
      h.insert(QStringLiteral("diameter"), phs.at(i).hole.diameter);
      h.insert(QStringLiteral("through"), phs.at(i).hole.throughHole);
      h.insert(QStringLiteral("depth"), phs.at(i).hole.throughHole ? phs.at(i).thickness : phs.at(i).hole.depth);
      if (phs.at(i).hole.hasCounterbore) {
        h.insert(QStringLiteral("cbDiameter"), phs.at(i).hole.cbDiameter);
        h.insert(QStringLiteral("cbDepth"), phs.at(i).hole.cbDepth);
      }
      if (!phs.at(i).hole.toleranceClass.isEmpty())
        h.insert(QStringLiteral("tol"), phs.at(i).hole.toleranceClass);
      holes.append(h);
    }
  }
  result.insert(QStringLiteral("housingHoles"), holes);
  return result;
}

// MOVE (실제 이동 도구를 창 없이): 보이는 최상위 객체 전체를 선택하고
//   기준점 (0,0) → (dx,dy) 두 번 클릭. 돌출·파내기 기록 따라가기 등 MOVE 의 부수 처리가 그대로 일어난다.
QJsonObject AiBridgeServer::toolMoveEntities(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  QPointF delta;
  if (!readPoint(args.value(QStringLiteral("delta")), delta))
    return fail(QStringLiteral("delta = 이동량 [dx, dy] 가 필요합니다."));
  // 선택: 화면에 보이는 CadItem 중 최상위(블록 안 자식 제외) 전체 — 사용자가 전체를 창 선택하는 것과 같음
  //   (숨긴 스케치는 선택되지 않음 — 실제 MOVE 와 같은 조건)
  //   placement = 배치 이름(예 "축-1 배치-1")을 주면 그 배치 선만 선택 (끼워진 베어링·커버 따라가기 시험용)
  QString onlyTag;
  const QString placementName = args.value(QStringLiteral("placement")).toString().trimmed();
  if (!placementName.isEmpty()) {
    const QStringList pids = PartPlacement::placements(scene);
    for (int i = 0; i < pids.size() && onlyTag.isEmpty(); ++i)
      if (scene->symbolRegistry()->symbolInfo(pids.at(i)).name == placementName)
        onlyTag = PartPlacement::tagOf(pids.at(i));
    if (onlyTag.isEmpty())
      return fail(QStringLiteral("배치 \"%1\" 를 찾지 못했습니다.").arg(placementName));
  }
  // window = [x0, y0, x1, y1] 을 주면 창 선택(그 상자 안에 완전히 든 보이는 객체)처럼 고르고,
  //   상자 안의 숨긴 부품 배치도 MOVE 처럼 기억해 같이 옮김 (2026-12-05 시험용)
  QRectF winRect;
  const QJsonArray win = args.value(QStringLiteral("window")).toArray();
  if (win.size() == 4)
    winRect = QRectF(QPointF(win.at(0).toDouble(), win.at(1).toDouble()),
                     QPointF(win.at(2).toDouble(), win.at(3).toDouble())).normalized();
  scene->clearSelection();
  QSet<QGraphicsItem *> boxItems;
  const QList<QGraphicsItem *> items = scene->items();
  for (int i = 0; i < items.size(); ++i) {
    CadItem *ci = dynamic_cast<CadItem *>(items.at(i));
    if (!ci || !items.at(i)->isVisible() || dynamic_cast<CadItem *>(items.at(i)->parentItem()))
      continue;
    if (!onlyTag.isEmpty() && items.at(i)->data(MECH_VIEW_ID).toString() != onlyTag)
      continue;
    if (winRect.isValid()) {
      const QRectF r = items.at(i)->sceneTransform().mapRect(ci->geometryPath().boundingRect());
      const double eps = 1e-6;
      if (!(r.left() >= winRect.left() - eps && r.right() <= winRect.right() + eps &&
            r.top() >= winRect.top() - eps && r.bottom() <= winRect.bottom() + eps))
        continue;
    }
    items.at(i)->setSelected(true);
    boxItems.insert(items.at(i));
  }
  int hiddenInWindow = 0;
  if (winRect.isValid()) {
    const QStringList hid = PartPlacement::hiddenInBox(scene, winRect, true);
    hiddenInWindow = hid.size();
    PartPlacement::rememberBoxHidden(scene, boxItems, hid);
  }
  const int reallySelected = scene->selectedItems().size();
  if (reallySelected == 0)
    return fail(QStringLiteral("옮길 객체가 없습니다."));
  {
    SnapSuspender guard(m_ctx->snapManager());
    MoveTool *tool = new MoveTool(false);
    m_ctx->startTool(tool);
    tool->mousePress(QPointF(0.0, 0.0), Qt::LeftButton);   // 기준점
    // 사용자처럼 마우스를 몇 번 움직임 (이동 미리보기 경로도 함께 시험)
    for (int k = 1; k <= 5; ++k)
      tool->mouseMove(delta * (k / 5.0));
    tool->mousePress(delta, Qt::LeftButton);               // 목표점 → 이동
  }
  scene->clearSelection();
  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("moved"), reallySelected);
  if (winRect.isValid())
    result.insert(QStringLiteral("hiddenPlacementsInWindow"), hiddenInWindow);
  return result;
}

QJsonObject AiBridgeServer::toolRegenProjections(const QJsonObject &args) {
  Q_UNUSED(args);
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  QUndoStack *undo = m_ctx->undoStack();
  if (undo)
    undo->beginMacro(QStringLiteral("투상도 다시 그리기"));
  const int n = ProjectionView::regenerateAll(m_ctx, scene);
  if (undo)
    undo->endMacro();
  QJsonObject result;
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("regenerated"), n);
  return result;
}

QJsonObject AiBridgeServer::toolCreateBearing(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  QPointF at;
  if (!readPoint(args.value(QStringLiteral("at")), at))
    return fail(QStringLiteral("at 은 베어링 중심 [x, y] 입니다. 예: {\"at\":[50,0],\"name\":\"6904\"}"));

  DeepGrooveBearingParams p;
  const QString name = args.value(QStringLiteral("name")).toString().trimmed();
  if (!name.isEmpty()) {
    const DeepGrooveBearingSpec spec = DeepGrooveBearingTable::find(name);
    if (spec.name.isEmpty())
      return fail(QStringLiteral("호칭번호 '%1' 이 규격표(69 계열 693~6940)에 없습니다. d/D/B 로 직접 줄 수도 있습니다.")
                      .arg(name));
    p.name = spec.name;
    p.d = spec.d;
    p.D = spec.D;
    p.B = spec.B;
    p.r = spec.r;
  }
  if (args.contains(QStringLiteral("d"))) p.d = args.value(QStringLiteral("d")).toDouble();
  if (args.contains(QStringLiteral("D"))) p.D = args.value(QStringLiteral("D")).toDouble();
  if (args.contains(QStringLiteral("B"))) p.B = args.value(QStringLiteral("B")).toDouble();
  if (args.contains(QStringLiteral("r"))) p.r = args.value(QStringLiteral("r")).toDouble();
  if (name.isEmpty() && (args.contains(QStringLiteral("d")) || args.contains(QStringLiteral("D"))))
    p.name.clear();
  if (p.d <= 0.0 || p.D <= p.d || p.B <= 0.0)
    return fail(QStringLiteral("치수가 맞지 않습니다: 0 < d < D, B > 0 이어야 합니다."));
  if (args.contains(QStringLiteral("dimensions")))
    p.drawDims = args.value(QStringLiteral("dimensions")).toBool(true);
  const double angle = args.value(QStringLiteral("angle")).toDouble(0.0);

  const QSet<QGraphicsItem *> before = snapshotItems(scene);
  {
    SnapSuspender guard(m_ctx->snapManager());
    DeepGrooveBearingTool *tool = new DeepGrooveBearingTool();
    DeepGrooveBearingTool::setHeadlessParams(p);
    m_ctx->startTool(tool);
    DeepGrooveBearingTool::clearHeadless();
    tool->mousePress(at, Qt::LeftButton);                     // 중심
    tool->processCommand(QString::number(angle, 'f', 6));     // 회전 각도 → 배치
    m_ctx->finishCurrentTool();
  }
  QJsonObject result = newItemsResult(scene, before, QStringLiteral("베어링이 만들어지지 않았습니다."));
  if (!result.value(QStringLiteral("ok")).toBool())
    return result;
  QJsonObject used;
  used.insert(QStringLiteral("name"), p.name);
  used.insert(QStringLiteral("d"), p.d);
  used.insert(QStringLiteral("D"), p.D);
  used.insert(QStringLiteral("B"), p.B);
  used.insert(QStringLiteral("r"), p.r);
  used.insert(QStringLiteral("angle"), angle);
  result.insert(QStringLiteral("paramsUsed"), used);
  return result;
}

// 하우징 구멍 선 → 3D 구멍 지름 읽기·고치기 (속성 목록 "3D 하우징 구멍" 표와 같은 경로, 2026-12-08)
//   id = get_entities 의 선 id, diameter = 새 구멍 지름 (0 = 원래 규칙으로, 생략 = 읽기만)
QJsonObject AiBridgeServer::toolHousingHole(const QJsonObject &args) {
  QJsonObject err;
  MyGraphicsScene *scene = requireScene(err);
  if (!scene)
    return err;
  CadItem *ci = dynamic_cast<CadItem *>(itemById(scene, args.value(QStringLiteral("id")).toInt()));
  if (!ci || ci->getProperties().value(QStringLiteral("Type")).toString() != QLatin1String("Line"))
    return fail(QStringLiteral("id 가 선이 아닙니다."));
  const QString tag = ci->data(MECH_VIEW_ID).toString();
  const QString plate = tag.startsWith(QLatin1String("boolout:")) ? tag.mid(8) : QString();
  const QMap<QString, QVariant> lp = ci->getProperties();
  const QLineF ln(lp.value(QStringLiteral("StartX")).toDouble(), lp.value(QStringLiteral("StartY")).toDouble(),
                  lp.value(QStringLiteral("EndX")).toDouble(), lp.value(QStringLiteral("EndY")).toDouble());
  PartPlacement::HousingHoleRef ref;
  if (PartPlacement::isPlacementTag(tag) || !PartPlacement::housingHoleAtLine(scene, ln, plate, ref))
    return fail(QStringLiteral("이 선은 부품 배치가 낸 하우징 구멍 선이 아닙니다."));
  QJsonObject res;
  res.insert(QStringLiteral("ok"), true);
  SceneSymbolRegistry *reg = scene->symbolRegistry();
  res.insert(QStringLiteral("placement"), reg->symbolInfo(ref.placement).name);
  res.insert(QStringLiteral("housing"), reg->symbolInfo(ref.plate).name);
  res.insert(QStringLiteral("partDiameter"), ref.partDiameter);
  res.insert(QStringLiteral("holeDiameter"), ref.holeDiameter);
  res.insert(QStringLiteral("tolerance"), ref.tolerance);
  res.insert(QStringLiteral("overridden"), ref.overridden);
  if (args.contains(QStringLiteral("diameter"))) {
    const bool changed = PartPlacement::setHoleDiameter(m_ctx, scene, ref.placement, ref.partDiameter,
                                                        args.value(QStringLiteral("diameter")).toDouble());
    res.insert(QStringLiteral("changed"), changed);
  }
  return res;
}
