#include "rectangletool.h"
#include "rectangledialog.h"
#include "cadcommands.h"
#include "caditem.h"
#include "commanddock.h"
#include "drawingsettingscommand.h"
#include "entityfactory.h"
#include "iappcontext.h"
#include "inputparser.h"
#include "layermanager.h"
#include "mygraphicsscene.h"
#include "snapmanager.h"
#include "tooldefaults.h"

#include <QUndoStack>
#include <QKeyEvent>
#include <QTimer>
#include <QPen>
#include <QtMath>

namespace {
// ToolDefaults 네임스페이스 (도면/전역에 마지막 사용값 저장)
const char *const kToolNamespace = "RectangleTool";
// 미리보기에서 필렛 호를 몇 조각 직선으로 근사할지
const int kArcPreviewSegments = 12;
}

RectangleTool::RectangleTool(QObject *parent)
    : AbstractTool(parent),
      m_sizeX(100.0), m_sizeY(50.0), m_radius(0.0),
      m_filletTL(false), m_filletBL(false), m_filletTR(false), m_filletBR(false),
      m_centerline(false), m_useLines(false), m_cancelled(false)
{}

RectangleTool::~RectangleTool() {
    if (m_scene) m_scene->clearOverlay();
}

// ─────────────────────────────────────────────
// 활성화: 설정창 → 위치 지정 단계로
// ─────────────────────────────────────────────
void RectangleTool::activate(MyGraphicsScene *scene) {
    AbstractTool::activate(scene);
    m_cancelled = false;

    // 마지막 사용값 불러오기 (도면 설정 → 전역 순)
    ToolDefaults td(kToolNamespace, scene);
    double  savedX      = td.getDouble("SizeX", 100.0);
    double  savedY      = td.getDouble("SizeY", 50.0);
    double  savedR      = td.getDouble("Radius", 0.0);
    bool    savedTL     = td.getBool("FilletTL", false);
    bool    savedBL     = td.getBool("FilletBL", false);
    bool    savedTR     = td.getBool("FilletTR", false);
    bool    savedBR     = td.getBool("FilletBR", false);
    bool    savedCenter = td.getBool("Centerline", false);
    QString savedLayer  = td.getString("Layer", QString());
    bool    savedLines  = td.getBool("UseLines", false);

    IAppContext *ctx = getContext();
    RectangleDialog dlg(ctx);
    dlg.setInitialValues(savedX, savedY, savedR, savedTL, savedBL, savedTR, savedBR,
                         savedCenter, savedLayer, savedLines);

    if (dlg.exec() != QDialog::Accepted) {
        // 취소: 입력을 막고 종료는 이벤트 루프로 미룬다
        m_cancelled = true;
        QTimer::singleShot(0, this, &RectangleTool::finishDeferred);
        return;
    }

    // 설정값 저장
    m_sizeX      = dlg.sizeX();
    m_sizeY      = dlg.sizeY();
    m_radius     = dlg.radius();
    m_filletTL   = dlg.filletTopLeft();
    m_filletBL   = dlg.filletBottomLeft();
    m_filletTR   = dlg.filletTopRight();
    m_filletBR   = dlg.filletBottomRight();
    m_centerline = dlg.centerlineEnabled();
    m_layerName  = dlg.selectedLayer();
    m_useLines   = dlg.useLines();

    td.put("SizeX", m_sizeX);
    td.put("SizeY", m_sizeY);
    td.put("Radius", m_radius);
    td.put("FilletTL", m_filletTL);
    td.put("FilletBL", m_filletBL);
    td.put("FilletTR", m_filletTR);
    td.put("FilletBR", m_filletBR);
    td.put("Centerline", m_centerline);
    td.put("Layer", m_layerName);
    td.put("UseLines", m_useLines);

    if (ctx && ctx->commandDock()) {
        ctx->commandDock()->setToolActive(true);
        QString msg = tr("사각형(RECTANGLE) %1 x %2").arg(m_sizeX).arg(m_sizeY);
        if (m_radius > 0.0 && (m_filletTL || m_filletBL || m_filletTR || m_filletBR))
            msg += tr(", R%1").arg(m_radius);
        ctx->commandDock()->logMessage(msg, CommandDock::Command);
    }
    showPositionPrompt();
}

void RectangleTool::deactivate() {
    if (m_scene) m_scene->clearOverlay();
    AbstractTool::deactivate();
}

void RectangleTool::finishDeferred() {
    endTool();
}

void RectangleTool::endTool() {
    if (m_scene) {
        m_scene->setGhostPath(QPainterPath(), false);
        m_scene->clearOverlay();
    }
    IAppContext *ctx = getContext();
    if (ctx && ctx->commandDock()) {
        ctx->commandDock()->setPrompt(QString::fromUtf8(" Command : "));
    }
    emit toolFinished();
}

void RectangleTool::showPositionPrompt() {
    IAppContext *ctx = getContext();
    if (ctx && ctx->commandDock()) {
        ctx->commandDock()->showInteractivePrompt(
            tr(" 사각형 중심점 지정 (Enter=종료) : "), {});
    }
}

// ─────────────────────────────────────────────
// 입력 처리
// ─────────────────────────────────────────────
bool RectangleTool::processCommand(const QString &command) {
    if (m_cancelled) return true;
    QString cmd = command.trimmed();
    if (cmd.isEmpty()) {
        // Enter 만 입력 → 툴 종료
        endTool();
        return true;
    }

    // 좌표 직접 입력 (예: 100,200) → 그 점을 중심으로 배치
    IAppContext *ctx = getContext();
    if (ctx && ctx->parser()) {
        QPointF resultPos;
        if (ctx->parser()->parseCoordinate(cmd, QPointF(0, 0), QPointF(0, 0), false, resultPos)) {
            placeRectangle(resultPos);
            return true;
        }
    }
    return false;
}

void RectangleTool::mousePress(QPointF pos, Qt::MouseButton button) {
    if (!m_scene || m_cancelled) return;

    if (button == Qt::RightButton) {
        endTool();
        return;
    }
    if (button != Qt::LeftButton) return;

    // 스냅 적용한 점을 사각형 중심으로 사용
    IAppContext *ctx = getContext();
    QPointF snappedPos = pos;
    if (ctx && ctx->snapManager()) {
        snappedPos = ctx->snapManager()->snapPoint(pos, m_scene, QPointF()).snappedPos;
    }
    placeRectangle(snappedPos);
}

void RectangleTool::mouseMove(QPointF pos) {
    if (!m_scene || m_cancelled || m_scene->views().isEmpty()) return;

    IAppContext *ctx = getContext();
    QPointF snappedPos = pos;
    SnapType snapType = SnapType::None;
    if (ctx && ctx->snapManager()) {
        SnapManager::SnapResult sr = ctx->snapManager()->snapPoint(pos, m_scene, QPointF());
        snappedPos = sr.snappedPos;
        snapType = sr.type;
    }
    m_currentPos = snappedPos;

    updateGhost(snappedPos);
    m_scene->setSnapMarker(m_currentPos, snapType);
}

void RectangleTool::keyPress(QKeyEvent *event) {
    if (m_cancelled) return;
    if (event->key() == Qt::Key_Escape) {
        endTool();
        return;
    }
    AbstractTool::keyPress(event);
}

// ─────────────────────────────────────────────
// 기하 계산
// ─────────────────────────────────────────────
void RectangleTool::cornerRadii(double &rTL, double &rTR, double &rBR, double &rBL) const {
    // R은 짧은 변의 절반을 넘지 못하게 한 번 더 제한 (설정창에서도 검사함)
    double r = qMin(m_radius, qMin(m_sizeX, m_sizeY) * 0.5);
    if (r < 0.0) r = 0.0;
    rTL = m_filletTL ? r : 0.0;
    rTR = m_filletTR ? r : 0.0;
    rBR = m_filletBR ? r : 0.0;
    rBL = m_filletBL ? r : 0.0;
}

std::vector<MyVector> RectangleTool::computeRoundedRect(const QPointF &center, double w, double h,
                                                        double rTL, double rTR, double rBR, double rBL,
                                                        std::vector<double> &bulges) {
    std::vector<MyVector> v;
    bulges.clear();

    // 사각형 범위 (Y 위쪽이 + 인 CAD 좌표계: y1 = 위, y0 = 아래)
    const double x0 = center.x() - w * 0.5;
    const double x1 = center.x() + w * 0.5;
    const double y0 = center.y() - h * 0.5;
    const double y1 = center.y() + h * 0.5;

    // 시계 방향으로 도는 90° 볼록 호의 bulge = -tan(90°/4)
    // (DeepGrooveBearingTool 의 필렛 사각형과 같은 규약)
    const double b = -qTan(M_PI / 8.0);

    // 모서리 정보: 직각일 때의 꼭짓점(cx,cy), 반지름 r,
    //             필렛일 때 호 시작점(sx,sy) → 호 끝점(ex,ey)  — 진행 방향(시계) 순서
    struct Corner { double cx, cy, r, sx, sy, ex, ey; };
    const Corner corners[4] = {
        // 좌상: 왼쪽 변을 올라와서 → 위쪽 변으로
        {x0, y1, rTL, x0,       y1 - rTL, x0 + rTL, y1      },
        // 우상: 위쪽 변을 지나 → 오른쪽 변으로
        {x1, y1, rTR, x1 - rTR, y1,       x1,       y1 - rTR},
        // 우하: 오른쪽 변을 내려와 → 아래쪽 변으로
        {x1, y0, rBR, x1,       y0 + rBR, x1 - rBR, y0      },
        // 좌하: 아래쪽 변을 지나 → 왼쪽 변으로
        {x0, y0, rBL, x0 + rBL, y0,       x0,       y0 + rBL},
    };

    for (int i = 0; i < 4; ++i) {
        const Corner &k = corners[i];
        if (k.r > 1e-9) {
            // 필렛: 호 시작점(다음 구간이 호) + 호 끝점(다음 구간은 직선)
            v.push_back(MyVector(k.sx, k.sy));
            bulges.push_back(b);
            v.push_back(MyVector(k.ex, k.ey));
            bulges.push_back(0.0);
        } else {
            // 직각 모서리: 꼭짓점 하나
            v.push_back(MyVector(k.cx, k.cy));
            bulges.push_back(0.0);
        }
    }
    return v;
}

double RectangleTool::centerlineExtension() const {
    // 중심선은 사각형 밖으로 짧은 변의 10% (최소 2mm) 만큼 튀어나오게 한다
    // (CircleCenterTool 의 원 중심선 연장 규칙과 같은 비율)
    return qMax(2.0, qMin(m_sizeX, m_sizeY) * 0.1);
}

QLineF RectangleTool::horizontalCenterLine(const QPointF &center) const {
    double ext = centerlineExtension();
    double half = m_sizeX * 0.5 + ext;
    return QLineF(center.x() - half, center.y(), center.x() + half, center.y());
}

QLineF RectangleTool::verticalCenterLine(const QPointF &center) const {
    double ext = centerlineExtension();
    double half = m_sizeY * 0.5 + ext;
    return QLineF(center.x(), center.y() - half, center.x(), center.y() + half);
}

// ─────────────────────────────────────────────
// 미리보기
// ─────────────────────────────────────────────
QPainterPath RectangleTool::buildPreviewPath(const QPointF &center) const {
    double rTL, rTR, rBR, rBL;
    cornerRadii(rTL, rTR, rBR, rBL);
    std::vector<double> bulges;
    std::vector<MyVector> verts =
        computeRoundedRect(center, m_sizeX, m_sizeY, rTL, rTR, rBR, rBL, bulges);

    QPainterPath path;
    if (verts.empty()) return path;

    path.moveTo(verts[0].toPointF());
    const size_t n = verts.size();
    for (size_t i = 0; i < n; ++i) {
        const MyVector &a = verts[i];
        const MyVector &c = verts[(i + 1) % n];
        if (qAbs(bulges[i]) < 1e-9) {
            path.lineTo(c.toPointF());
            continue;
        }
        // 90° 필렛 호를 짧은 직선 여러 개로 근사 (미리보기 전용)
        //   호 중심 = 현(시작점→끝점)의 중점에서 진행 방향 오른쪽 법선으로 r·cos45° 만큼 떨어진 점
        double dx = c.x - a.x, dy = c.y - a.y;
        double chord = std::hypot(dx, dy);
        if (chord < 1e-9) continue;
        double r = chord / qSqrt(2.0);            // 90° 호: chord = r·√2
        double mx = (a.x + c.x) * 0.5, my = (a.y + c.y) * 0.5;
        double dist = r / qSqrt(2.0);             // 중점 → 중심 거리 = r·cos45°
        // 시계 방향 진행에서 볼록 호의 중심은 진행 방향 오른쪽 (dy, -dx)
        double nx = dy / chord, ny = -dx / chord;
        double ccx = mx + nx * dist, ccy = my + ny * dist;
        double a0 = qAtan2(a.y - ccy, a.x - ccx);
        for (int s = 1; s <= kArcPreviewSegments; ++s) {
            double t = a0 - (M_PI * 0.5) * s / kArcPreviewSegments; // 시계 방향 = 각도 감소
            path.lineTo(QPointF(ccx + r * qCos(t), ccy + r * qSin(t)));
        }
    }
    path.closeSubpath();

    // 중심선도 미리보기에 같이 보여준다
    if (m_centerline) {
        QLineF hl = horizontalCenterLine(center);
        QLineF vl = verticalCenterLine(center);
        path.moveTo(hl.p1()); path.lineTo(hl.p2());
        path.moveTo(vl.p1()); path.lineTo(vl.p2());
    }
    return path;
}

void RectangleTool::updateGhost(const QPointF &center) {
    QString layer = m_layerName.isEmpty() ? currentLayerName() : m_layerName;
    updateGhostPreview(buildPreviewPath(center), layer);
}

// ─────────────────────────────────────────────
// 실제 생성
// ─────────────────────────────────────────────
void RectangleTool::addToLayer(QGraphicsItem *item, const QString &layerName,
                               QList<QGraphicsItem *> &created) {
    if (!item || !m_scene) return;
    // 레이어 이름 기록 + 레이어 폴더(루트 아이템) 밑으로 넣기
    if (CadItem *ci = dynamic_cast<CadItem *>(item)) ci->setLayerName(layerName);
    if (item->scene() == m_scene) m_scene->removeItem(item);
    item->setParentItem(m_scene->getLayerRoot(layerName));
    created.append(item);
}

void RectangleTool::createOutlineAsPolyline(const QPointF &center, const QString &layerName,
                                            const QPen &pen, QList<QGraphicsItem *> &created) {
    IAppContext *ctx = getContext();
    if (!ctx || !ctx->entityFactory()) return;

    double rTL, rTR, rBR, rBL;
    cornerRadii(rTL, rTR, rBR, rBL);
    std::vector<double> bulges;
    std::vector<MyVector> verts =
        computeRoundedRect(center, m_sizeX, m_sizeY, rTL, rTR, rBR, rBL, bulges);

    // 닫힌 폴리라인 1개 (필렛 모서리는 bulge 호)
    QGraphicsItem *item = ctx->entityFactory()->createPolyline(verts, true, pen, bulges);
    addToLayer(item, layerName, created);
}

void RectangleTool::createOutlineAsLines(const QPointF &center, const QString &layerName,
                                         const QPen &pen, QList<QGraphicsItem *> &created) {
    IAppContext *ctx = getContext();
    if (!ctx || !ctx->entityFactory()) return;

    double rTL, rTR, rBR, rBL;
    cornerRadii(rTL, rTR, rBR, rBL);

    // 사각형 범위 (Y 위쪽이 + 인 CAD 좌표계: y1 = 위, y0 = 아래)
    const double x0 = center.x() - m_sizeX * 0.5;
    const double x1 = center.x() + m_sizeX * 0.5;
    const double y0 = center.y() - m_sizeY * 0.5;
    const double y1 = center.y() + m_sizeY * 0.5;

    // 네 변: 필렛된 모서리 쪽은 R 만큼 짧아진다
    //   위쪽 변  : 좌상 호 끝 → 우상 호 시작
    //   오른쪽 변: 우상 호 끝 → 우하 호 시작
    //   아래쪽 변: 우하 호 끝 → 좌하 호 시작
    //   왼쪽 변  : 좌하 호 끝 → 좌상 호 시작
    const QLineF edges[4] = {
        QLineF(x0 + rTL, y1,       x1 - rTR, y1      ),
        QLineF(x1,       y1 - rTR, x1,       y0 + rBR),
        QLineF(x1 - rBR, y0,       x0 + rBL, y0      ),
        QLineF(x0,       y0 + rBL, x0,       y1 - rTL),
    };
    for (int i = 0; i < 4; ++i) {
        // R 이 변 길이의 정확히 절반이면 양쪽 호가 맞닿아 길이 0 → 선을 만들지 않는다
        if (edges[i].length() < 1e-9) continue;
        QGraphicsItem *li = ctx->entityFactory()->createLine(edges[i], pen);
        addToLayer(li, layerName, created);
    }

    // 필렛 호: MyArc 는 각도를 도(degree) 단위, 반시계(+) 방향으로 쓴다
    //   좌상 = 90°→180°, 우상 = 0°→90°, 우하 = 270°→360°, 좌하 = 180°→270°
    struct CornerArc { double r, cx, cy, startDeg; };
    const CornerArc arcs[4] = {
        { rTL, x0 + rTL, y1 - rTL,  90.0 },
        { rTR, x1 - rTR, y1 - rTR,   0.0 },
        { rBR, x1 - rBR, y0 + rBR, 270.0 },
        { rBL, x0 + rBL, y0 + rBL, 180.0 },
    };
    for (int i = 0; i < 4; ++i) {
        if (arcs[i].r <= 1e-9) continue; // 필렛 안 하는 모서리는 호 없음
        QGraphicsItem *ai = ctx->entityFactory()->createArc(
            QPointF(arcs[i].cx, arcs[i].cy), arcs[i].r, arcs[i].startDeg, 90.0, pen);
        addToLayer(ai, layerName, created);
    }
}

void RectangleTool::placeRectangle(const QPointF &center) {
    IAppContext *ctx = getContext();
    if (!m_scene || !ctx || !ctx->entityFactory()) return;

    // ── 사각형 외곽선: 설정창에서 고른 방식(폴리라인/라인)으로 생성 ──
    QString rectLayer = resolveLayerName(ctx, m_layerName);
    QPen rectPen = layerPenFor(ctx, rectLayer);

    QList<QGraphicsItem *> created;
    if (m_useLines) {
        createOutlineAsLines(center, rectLayer, rectPen, created);
    } else {
        createOutlineAsPolyline(center, rectLayer, rectPen, created);
    }

    // ── 중심선 (선택) ───────────────────────────────────────
    if (m_centerline) {
        // 도면설정에 등록된 전역 중심선 레이어를 우선 사용 (없으면 현재 레이어)
        QString centerLayer = resolveLayerName(ctx, DrawingSettingsCommand::s_centerLineLayer);
        QPen centerPen = layerPenFor(ctx, centerLayer);

        QLineF lines[2] = { horizontalCenterLine(center), verticalCenterLine(center) };
        for (int i = 0; i < 2; ++i) {
            QGraphicsItem *li = ctx->entityFactory()->createLine(lines[i], centerPen);
            addToLayer(li, centerLayer, created);
        }
    }

    // ── Undo 스택에 한 번에 넣기 (Ctrl+Z 한 번으로 사각형+중심선 같이 취소) ──
    if (ctx->undoStack()) {
        ctx->undoStack()->beginMacro(tr("사각형"));
        for (int i = 0; i < created.size(); ++i) {
            ctx->undoStack()->push(new AddEntityCommand(m_scene, created.at(i)));
        }
        ctx->undoStack()->endMacro();
    } else {
        for (int i = 0; i < created.size(); ++i) m_scene->addItem(created.at(i));
    }

    if (ctx->commandDock()) {
        ctx->commandDock()->logMessage(tr("사각형 생성 완료."), CommandDock::Info);
    }

    // 같은 설정으로 계속 배치할 수 있게 다시 위치 입력 대기
    m_scene->clearOverlay();
    showPositionPrompt();
}
