#include "placeparttool.h"
#include "placementholedialog.h"
#include "tooldefaults.h"
#include "commanddock.h"
#include "cylinderpart.h"
#include "iappcontext.h"
#include "inputparser.h"
#include "mygraphicsscene.h"
#include "partplacement.h"
#include "scenesymbolregistry.h"
#include "snapmanager.h"

#include <QApplication>
#include <QGraphicsItem>
#include <QGraphicsView>
#include <QInputDialog>
#include <QKeyEvent>
#include <QTimer>
#include <cmath>

PlacePartTool::PlacePartTool(QObject *parent) : AbstractTool(parent) {}

void PlacePartTool::activate(MyGraphicsScene *scene)
{
    AbstractTool::activate(scene);
    m_state = PickPart;
    m_part.clear();
    m_base = 0;
    m_segCenters.clear();
    m_segDiameters.clear();
    m_flip = false;
    m_isPrism = false;
    m_isCylinder = false;
    m_baseOffsets.clear();
    m_baseNames.clear();
    m_depthAsk = 0;
    if (scene) {
        // 배치 깊이: 도면마다 마지막 설정 (기본 하우징 가운데 0)
        ToolDefaults td("PlaceDepth", scene);
        m_depth.mode = td.getString("Mode", QStringLiteral("mid"));
        m_depth.value = td.getDouble("Value", 0.0);
    }
    IAppContext *ctx = getContext();
    if (ctx && ctx->commandDock()) {
        ctx->commandDock()->setToolActive(true);
        ctx->commandDock()->logMessage(tr("PLACE3D (부품 배치)"), CommandDock::Command);
    }
    showPrompt();
}

void PlacePartTool::deactivate()
{
    if (m_scene) {
        m_scene->setGhostPath(QPainterPath(), false);
        m_scene->clearOverlay();
    }
    AbstractTool::deactivate();
}

QString PlacePartTool::baseName() const
{
    if (usesBoxBase())
        return m_baseNames.value(m_base, m_isPrism ? tr("왼쪽 아래") : tr("가운데"));
    if (m_base < 0 || m_base >= m_segCenters.size())
        return tr("가운데");
    if (m_segCenters.size() == 1 && m_segDiameters.value(0) <= 0.0)
        return tr("가운데");
    QString s = tr("%1구간 중앙").arg(m_base + 1);
    const double d = m_segDiameters.value(m_base);
    if (d > 0.0)
        s += tr(" (Ø%1)").arg(QString::number(d, 'g', 6));
    return s;
}

double PlacePartTool::baseOffset() const
{
    if (m_base < 0 || m_base >= m_segCenters.size())
        return m_length * 0.5;
    const double c = m_segCenters.at(m_base);
    // 뒤집으면 같은 구간이 반대편으로 가므로 오른쪽 끝에서 잰 거리가 된다
    return m_flip ? m_length - c : c;
}

QString PlacePartTool::depthText() const
{
    const QString v = QString::number(m_depth.value, 'g', 6);
    if (m_depth.mode == QLatin1String("abs"))
        return tr("Z %1").arg(v);
    if (m_depth.mode == QLatin1String("front"))
        return tr("앞면에서 %1").arg(v);
    if (m_depth.mode == QLatin1String("back"))
        return tr("뒷면에서 %1").arg(v);
    return tr("가운데에서 %1").arg(v);
}

void PlacePartTool::showPrompt()
{
    IAppContext *ctx = getContext();
    if (!ctx || !ctx->commandDock())
        return;
    if (m_depthAsk == 1) {
        ctx->commandDock()->showInteractivePrompt(tr(" 깊이 기준 [가운데(M)/앞면(F)/뒷면(K)/절대(A)] <%1> : ").arg(depthText()),
                                                  {QStringLiteral("가운데(M)"), QStringLiteral("앞면(F)"),
                                                   QStringLiteral("뒷면(K)"), QStringLiteral("절대(A)")});
        return;
    }
    if (m_depthAsk == 2) {
        const QString what = m_depth.mode == QLatin1String("abs")     ? tr("축선 Z")
                             : m_depth.mode == QLatin1String("front") ? tr("하우징 앞면에서 안쪽 거리")
                             : m_depth.mode == QLatin1String("back")  ? tr("하우징 뒷면에서 안쪽 거리")
                                                                      : tr("하우징 가운데에서 깊이 (앞 +)");
        ctx->commandDock()->showInteractivePrompt(tr(" %1 <%2> : ").arg(what).arg(m_depth.value), {});
        return;
    }
    if (m_state == PickPart) {
        ctx->commandDock()->showInteractivePrompt(tr(" 배치할 부품(축·베어링·단면 회전체·판)을 선택하세요 : "), {});
        return;
    }
    ctx->commandDock()->showInteractivePrompt(
        (m_isPrism ? tr(" %1 놓을 위치 (기준점 %2%3, 면에 붙인 뒤 숫자 = 띄울 거리) [기준점(B)/뒤집기(F)] : ")
                         .arg(m_partName, baseName(), m_flip ? tr(", 뒤집음") : QString())
         : m_isCylinder
             ? tr(" %1 놓을 위치 (기준점 %2%3, 깊이 %4, 판 면·턱에 붙인 뒤 숫자 = 띄울 거리) [기준점(B)/뒤집기(F)/깊이(Z)] : ")
                   .arg(m_partName, baseName(), m_flip ? tr(", 뒤집음") : QString(), depthText())
             : tr(" %1 놓을 위치 (기준점 %2%3, 깊이 %4, 턱에 붙인 뒤 숫자 = 띄울 거리) [기준점(B)/뒤집기(F)/깊이(Z)] : ")
                   .arg(m_partName, baseName(), m_flip ? tr(", 뒤집음") : QString(), depthText())),
        m_isPrism ? QStringList{QStringLiteral("기준점(B)"), QStringLiteral("뒤집기(F)")}
                  : QStringList{QStringLiteral("기준점(B)"), QStringLiteral("뒤집기(F)"), QStringLiteral("깊이(Z)")});
}

void PlacePartTool::finishTool()
{
    if (m_scene) {
        m_scene->setGhostPath(QPainterPath(), false);
        m_scene->clearOverlay();
    }
    IAppContext *ctx = getContext();
    if (ctx && ctx->commandDock())
        ctx->commandDock()->setPrompt(QString::fromUtf8(" Command : "));
    emit toolFinished();
}

QPointF PlacePartTool::snapped(const QPointF &pos) const
{
    IAppContext *ctx = getContext();
    if (ctx && ctx->snapManager() && m_scene)
        return ctx->snapManager()->snapPoint(pos, m_scene, QPointF()).snappedPos;
    return pos;
}

QPointF PlacePartTool::prismOffset() const
{
    return m_baseOffsets.value(m_base, QPointF(0.0, 0.0));
}

QPointF PlacePartTool::originFor(const QPointF &basePos) const
{
    // 판형 부품: 기준점 → 상자 왼쪽 아래 (상자는 뒤집어도 같으므로 기준점 위치도 같음)
    //   원기둥도 같은 식 (기준점 후보가 원점 = 왼쪽 끝 중심에서 잰 값, 원기둥은 좌우 대칭이라 뒤집어도 같음)
    if (usesBoxBase())
        return basePos - prismOffset();
    // 기준점(고른 구간의 중앙, 축선 위) → 왼쪽 끝 중심: 축 방향으로 baseOffset 만큼 왼쪽
    return QPointF(basePos.x() - baseOffset(), basePos.y());
}

QPointF PlacePartTool::baseFor(const QPointF &origin) const
{
    if (usesBoxBase())
        return origin + prismOffset();
    return QPointF(origin.x() + baseOffset(), origin.y());
}

QPointF PlacePartTool::prismSnap(const QPointF &basePos)
{
    m_xSnap = false;
    m_ySnap = false;
    QPointF o = originFor(basePos);
    m_lastOrigin = o;
    if (!m_scene)
        return basePos;
    boxSnap(o, true, true);                             // 판형: 원점 = 상자 왼쪽 아래
    m_lastOrigin = o;
    return baseFor(o);
}

void PlacePartTool::boxSnap(QPointF &o, bool allowX, bool allowY)
{
    m_xSnap = false;
    m_ySnap = false;
    if (!m_scene)
        return;
    // 맞춤 거리 = 화면 12 픽셀
    double scale = 1.0;
    if (!m_scene->views().isEmpty())
        scale = std::max(1e-9, std::fabs(m_scene->views().first()->transform().m11()));
    const double tol = 12.0 / scale;
    const double w = m_length, h = m_height;
    // ① 왼쪽·오른쪽 변 ↔ 세로 변 (세로 변이 상자 높이 범위와 겹칠 때만)
    double best = tol;
    for (int i = 0; allowX && i < m_vEdges.size(); ++i) {
        const QLineF &e = m_vEdges.at(i);
        const double lo = std::min(e.y1(), e.y2()), hi = std::max(e.y1(), e.y2());
        if (std::min(hi, o.y() + h) - std::max(lo, o.y()) < -tol)
            continue;
        const double dl = std::fabs(o.x() - e.x1()), dr = std::fabs(o.x() + w - e.x1());
        if (dl <= best) {
            best = dl;
            m_xSnap = true;
            m_xFace = e.x1();
            m_xLeft = true;
        }
        if (dr < best) {
            best = dr;
            m_xSnap = true;
            m_xFace = e.x1();
            m_xLeft = false;
        }
    }
    // ② 아래·위 변 ↔ 가로 변 (가로 변이 상자 폭 범위와 겹칠 때만)
    best = tol;
    for (int i = 0; allowY && i < m_hEdges.size(); ++i) {
        const QLineF &e = m_hEdges.at(i);
        const double lo = std::min(e.x1(), e.x2()), hi = std::max(e.x1(), e.x2());
        if (std::min(hi, o.x() + w) - std::max(lo, o.x()) < -tol)
            continue;
        const double db = std::fabs(o.y() - e.y1()), dt = std::fabs(o.y() + h - e.y1());
        if (db <= best) {
            best = db;
            m_ySnap = true;
            m_yFace = e.y1();
            m_yBottom = true;
        }
        if (dt < best) {
            best = dt;
            m_ySnap = true;
            m_yFace = e.y1();
            m_yBottom = false;
        }
    }
    if (m_xSnap)
        o.setX(m_xLeft ? m_xFace : m_xFace - w);
    if (m_ySnap)
        o.setY(m_yBottom ? m_yFace : m_yFace - h);
}

void PlacePartTool::reloadSnapTargets()
{
    m_axes.clear();
    m_axisFaces.clear();
    m_vEdges.clear();
    m_hEdges.clear();
    if (!m_scene)
        return;
    if (usesBoxBase())   // 판형·원기둥: 다른 판(하우징)의 세로·가로 변
        PartPlacement::prismEdges(m_scene, m_part, m_vEdges, m_hEdges);
    if (m_isPrism)
        return;
    PartPlacement::snapTargets(m_scene, m_axes, m_axisFaces);
}

QPointF PlacePartTool::assemblySnap(const QPointF &basePos)
{
    m_axisSnap = false;
    m_faceSnap = false;
    m_xSnap = false;
    m_ySnap = false;
    if (m_isPrism) {
        // 판형 부품: 면 맞춤 (맞으면 m_axisSnap = true 로 알려 일반 스냅보다 앞서게)
        const QPointF p = prismSnap(basePos);
        m_axisSnap = m_xSnap || m_ySnap;
        return p;
    }
    QPointF o = originFor(basePos);
    m_lastOrigin = o;
    if (!m_scene)
        return basePos;
    // 맞춤 거리 = 화면 12 픽셀
    double scale = 1.0;
    if (!m_scene->views().isEmpty())
        scale = std::max(1e-9, std::fabs(m_scene->views().first()->transform().m11()));
    const double tol = 12.0 / scale;
    // ① 축선 맞춤: 가장 가까운 놓인 축선
    int axis = -1;
    double best = tol;
    for (int i = 0; i < m_axes.size(); ++i) {
        const double dy = std::fabs(o.y() - m_axes.at(i));
        if (dy <= best) {
            best = dy;
            axis = i;
        }
    }
    if (axis >= 0) {
        m_axisSnap = true;
        o.setY(m_axes.at(axis));
    }
    // ② 턱 붙임: 부품 왼쪽·오른쪽 끝면 중 턱 면에 가까운 쪽 (축선에 붙었을 때만)
    static const QList<double> kNoFaces;
    const QList<double> &faces = axis >= 0 ? m_axisFaces.at(axis) : kNoFaces;
    best = tol;
    for (int i = 0; i < faces.size(); ++i) {
        const double dl = std::fabs(o.x() - faces.at(i));
        const double dr = std::fabs(o.x() + m_length - faces.at(i));
        if (dl <= best) {
            best = dl;
            m_faceSnap = true;
            m_face = faces.at(i);
            m_faceLeft = true;
        }
        if (dr < best) {
            best = dr;
            m_faceSnap = true;
            m_face = faces.at(i);
            m_faceLeft = false;
        }
    }
    if (m_faceSnap)
        o.setX(m_faceLeft ? m_face : m_face - m_length);
    // ③ 원기둥: 판형 배치처럼 외곽 상자(길이 × 지름) 변을 다른 판의 세로·가로 변에 붙임
    //    축선에 붙었으면 Y 는 축선이 정했으므로 세로 변(X)만, 턱에 붙었으면 X 는 턱이 정했으므로 가로 변(Y)만
    if (m_isCylinder) {
        QPointF lb = o - cylinderBoxShift();            // 원점(왼쪽 끝 중심) → 상자 왼쪽 아래
        boxSnap(lb, !m_faceSnap, !m_axisSnap);
        o = lb + cylinderBoxShift();
    }
    // 아무 맞춤도 없으면 마우스 그대로 (일반 스냅 유지)
    if (!m_axisSnap && !m_faceSnap && !m_xSnap && !m_ySnap)
        return basePos;
    m_lastOrigin = o;
    return baseFor(o);
}

void PlacePartTool::updateGhost(const QPointF &basePos)
{
    if (!m_scene)
        return;
    const QPointF o = originFor(basePos);
    updateGhostPreview(m_ghost[m_flip ? 1 : 0].translated(o));
}

void PlacePartTool::placeAt(const QPointF &basePos)
{
    IAppContext *ctx = getContext();
    if (!ctx || !m_scene)
        return;
    // 하우징 구멍 설정 (조립 2단계): 마지막 설정을 기억, 벽을 지나는데 아직 "묻지 않기"가 아니면 설정창
    ToolDefaults td("PlacementHole", m_scene);
    PartPlacement::HoleSpec spec;
    spec.mode = td.getString("Mode", spec.mode);
    spec.clearance = td.getDouble("Clearance", spec.clearance);
    spec.tolerance = td.getString("Tolerance", spec.tolerance);
    const QPointF origin = originFor(basePos);
    // 설정창은 축만 (베어링·커버의 하우징 구멍은 부품 지름 + H7 고정)
    const int walls = m_isShaft ? PartPlacement::wallCount(m_scene, m_part, origin, m_flip, &m_depth) : 0;
    if (walls > 0 && !td.getBool("DontAsk", false)) {
        PlacementHoleDialog dlg(spec, walls, QApplication::activeWindow());
        if (dlg.exec() != QDialog::Accepted) {
            showPrompt();
            return;                                     // 취소 → 놓지 않고 계속 위치 고르기
        }
        spec = dlg.spec();
        td.put("Mode", spec.mode);
        td.put("Clearance", spec.clearance);
        td.put("Tolerance", spec.tolerance);
        td.put("DontAsk", dlg.dontAskAgain());
    }
    QString err;
    const QString id = PartPlacement::place(ctx, m_scene, m_part, origin, m_flip, spec, &err, true, m_depth);
    if (ctx->commandDock()) {
        if (id.isEmpty())
            ctx->commandDock()->logMessage(err, CommandDock::Warning);
        else
            ctx->commandDock()->logMessage(
                tr("%1 배치 완료 — 3D 는 부품 3D 보기 [새로고침]. 계속 놓거나 Enter 로 끝냅니다.")
                    .arg(m_scene->symbolRegistry()->symbolInfo(id).name),
                CommandDock::Info);
    }
    m_scene->clearOverlay();
    reloadSnapTargets();                                // 방금 놓은 부품의 축선·턱 면도 맞춤 후보로
    showPrompt();
}

void PlacePartTool::mousePress(QPointF pos, Qt::MouseButton button)
{
    if (!m_scene)
        return;
    if (button == Qt::RightButton) {
        finishTool();
        return;
    }
    if (button != Qt::LeftButton)
        return;
    IAppContext *ctx = getContext();
    if (m_state == PickPart) {
        const QString id = PartPlacement::partAt(m_scene, pos);
        if (id.isEmpty()) {
            if (ctx && ctx->commandDock())
                ctx->commandDock()->logMessage(tr("이 점에 배치할 부품(축·베어링·단면 회전체·판)이 없습니다."),
                                               CommandDock::Warning);
            return;
        }
        QPointF left;
        double len = 0.0;
        QString why;
        if (!PartPlacement::sourceFrame(m_scene, id, left, len, &why)) {
            if (ctx && ctx->commandDock())
                ctx->commandDock()->logMessage(why, CommandDock::Warning);
            return;
        }
        m_part = id;
        m_partName = m_scene->symbolRegistry()->symbolInfo(id).name;
        m_length = len;
        m_isShaft = PartPlacement::isShaft(m_scene, id);
        m_isPrism = PartPlacement::isPrism(m_scene, id);
        m_isCylinder = !m_isPrism && CylinderPart::isCylinder(m_scene, id);
        PartPlacement::segmentCenters(m_scene, id, m_segCenters, m_segDiameters);
        m_baseOffsets.clear();
        m_baseNames.clear();
        m_height = 0.0;
        if (m_isPrism) {
            PartPlacement::basePoints(m_scene, id, m_baseOffsets, m_baseNames);
            m_height = m_baseOffsets.isEmpty() ? 0.0 : m_baseOffsets.last().y();   // 오른쪽 위 = (폭, 높이)
        } else if (m_isCylinder) {
            // 원기둥: 판형과 같은 외곽 상자 기준점 (원점 = 왼쪽 끝 중심에서 잰 값, 상자 = 길이 × 지름)
            //   첫째는 예전 기본과 같은 "가운데"(축선 위) — 축선 맞춤과 함께 쓰기 좋음
            const double L = m_length, r = CylinderPart::paramsOf(m_scene, id).d * 0.5;
            m_height = 2.0 * r;
            m_baseOffsets << QPointF(L * 0.5, 0.0) << QPointF(0.0, -r) << QPointF(L, -r) << QPointF(0.0, r)
                          << QPointF(L, r) << QPointF(0.0, 0.0) << QPointF(L, 0.0);
            m_baseNames << tr("가운데") << tr("왼쪽 아래") << tr("오른쪽 아래") << tr("왼쪽 위") << tr("오른쪽 위")
                        << tr("왼쪽 끝 중심") << tr("오른쪽 끝 중심");
        }
        m_base = 0;
        m_ghost[0] = PartPlacement::ghostPath(m_scene, id, false);
        m_ghost[1] = PartPlacement::ghostPath(m_scene, id, true);
        reloadSnapTargets();
        m_state = Place;
        showPrompt();
        return;
    }
    placeAt(assemblySnap(snapped(pos)));
}

void PlacePartTool::mouseMove(QPointF pos)
{
    if (!m_scene || m_scene->views().isEmpty())
        return;
    IAppContext *ctx = getContext();
    QPointF sp = pos;
    SnapType type = SnapType::None;
    if (ctx && ctx->snapManager()) {
        const SnapManager::SnapResult r = ctx->snapManager()->snapPoint(pos, m_scene, QPointF());
        sp = r.snappedPos;
        type = r.type;
    }
    if (m_state == Place) {
        // 조립 맞춤 (축선·턱 면)이 일반 스냅보다 먼저
        const QPointF ap = assemblySnap(sp);
        if (m_axisSnap || m_faceSnap || m_xSnap || m_ySnap) {   // 원기둥은 판 면 맞춤(m_xSnap/m_ySnap)만 걸릴 수도
            sp = ap;
            type = (m_faceSnap || (m_xSnap && m_ySnap)) ? SnapType::Endpoint : SnapType::Nearest;
        }
        updateGhost(sp);
    }
    m_lastPos = sp;
    if (m_state == Place && m_isPrism)
        m_scene->setSnapMarker(sp, type);               // 판형: 면에 붙은 기준점 자리
    else if (m_state == Place && m_faceSnap)
        m_scene->setSnapMarker(QPointF(m_face, m_lastOrigin.y()), type);   // 붙은 턱 면 자리에 표시
    else
        m_scene->setSnapMarker(sp, type);
}

bool PlacePartTool::processCommand(const QString &command)
{
    const QString c = command.trimmed();
    if (c.isEmpty()) {
        finishTool();
        return true;
    }
    if (m_state != Place)
        return false;
    const QString u = c.toUpper();
    // 깊이(Z) 묻는 중: ① 기준 ② 값
    if (m_depthAsk == 1) {
        if (u == QLatin1String("M") || u.contains(QLatin1String("(M)")))
            m_depth.mode = QStringLiteral("mid");
        else if (u == QLatin1String("F") || u.contains(QLatin1String("(F)")))
            m_depth.mode = QStringLiteral("front");
        else if (u == QLatin1String("K") || u.contains(QLatin1String("(K)")))
            m_depth.mode = QStringLiteral("back");
        else if (u == QLatin1String("A") || u.contains(QLatin1String("(A)")))
            m_depth.mode = QStringLiteral("abs");
        else
            return true;                                // 모르는 입력 — 다시 물음
        m_depthAsk = 2;
        showPrompt();
        return true;
    }
    if (m_depthAsk == 2) {
        bool ok = false;
        const double v = c.toDouble(&ok);
        if (!ok)
            return true;
        m_depth.value = v;
        m_depthAsk = 0;
        if (m_scene) {
            ToolDefaults td("PlaceDepth", m_scene);
            td.put("Mode", m_depth.mode);
            td.put("Value", m_depth.value);
        }
        showPrompt();
        return true;
    }
    if (!m_isPrism && (u == QLatin1String("Z") || u.contains(QLatin1String("(Z)")))) {
        m_depthAsk = 1;
        showPrompt();
        return true;
    }
    if (u == QLatin1String("B") || u.contains(QLatin1String("(B)"))) {
        if (usesBoxBase())
            m_base = m_baseOffsets.isEmpty() ? 0 : (m_base + 1) % m_baseOffsets.size();
        else
            m_base = m_segCenters.isEmpty() ? 0 : (m_base + 1) % m_segCenters.size();
        updateGhost(m_lastPos);
        showPrompt();
        return true;
    }
    if (u == QLatin1String("F") || u.contains(QLatin1String("(F)"))) {
        m_flip = !m_flip;
        updateGhost(m_lastPos);
        showPrompt();
        return true;
    }
    IAppContext *ctx = getContext();
    // 숫자만: 턱에 붙은 상태면 그 면에서 그만큼 띄워 놓는다 (+ = 턱에서 멀어지는 쪽)
    bool isNumber = false;
    const double dist = c.toDouble(&isNumber);
    if (isNumber && m_isPrism) {
        // 판형: 붙은 면에서 띄우기 (세로 변에 붙었으면 X, 아니면 가로 변에서 Y). + = 면에서 멀어지는 쪽
        if (!m_xSnap && !m_ySnap) {
            if (ctx && ctx->commandDock())
                ctx->commandDock()->logMessage(tr("거리 입력은 부품을 다른 판의 면에 붙인 상태에서 씁니다."),
                                               CommandDock::Warning);
            return true;
        }
        QPointF o = m_lastOrigin;
        if (m_xSnap)
            o.setX(m_xLeft ? m_xFace + dist : m_xFace - m_length - dist);
        else
            o.setY(m_yBottom ? m_yFace + dist : m_yFace - m_height - dist);
        placeAt(baseFor(o));
        return true;
    }
    if (isNumber && m_isCylinder && !m_faceSnap && (m_xSnap || m_ySnap)) {
        // 원기둥이 판 면에 붙은 상태 (턱이 아님): 판형과 같이 그 면에서 띄움. 세로 변이 먼저, 아니면 가로 변
        QPointF lb = m_lastOrigin - cylinderBoxShift();
        if (m_xSnap)
            lb.setX(m_xLeft ? m_xFace + dist : m_xFace - m_length - dist);
        else
            lb.setY(m_yBottom ? m_yFace + dist : m_yFace - m_height - dist);
        placeAt(baseFor(lb + cylinderBoxShift()));
        return true;
    }
    if (isNumber) {
        if (!m_faceSnap) {
            if (ctx && ctx->commandDock())
                ctx->commandDock()->logMessage(tr("거리 입력은 부품을 턱 면(축 단·베어링 옆면·벽 면)에 붙인 상태에서 씁니다."),
                                               CommandDock::Warning);
            return true;
        }
        const QPointF o(m_faceLeft ? m_face + dist : m_face - m_length - dist, m_lastOrigin.y());
        placeAt(baseFor(o));
        return true;
    }
    // 좌표 입력: 그 점이 기준점
    if (ctx && ctx->parser()) {
        QPointF p;
        if (ctx->parser()->parseCoordinate(c, QPointF(0, 0), m_lastPos, false, p)) {
            placeAt(p);
            return true;
        }
    }
    return false;
}

void PlacePartTool::keyPress(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape) {
        finishTool();
        return;
    }
    AbstractTool::keyPress(event);
}

// ═════════════════════════════════════════════════════════════════════════════
// 배치된 부품 안보이기
// ═════════════════════════════════════════════════════════════════════════════
PlacePartHideTool::PlacePartHideTool(QObject *parent) : AbstractTool(parent) {}

void PlacePartHideTool::activate(MyGraphicsScene *scene)
{
    AbstractTool::activate(scene);
    IAppContext *ctx = getContext();
    if (ctx && ctx->commandDock()) {
        ctx->commandDock()->setToolActive(true);
        ctx->commandDock()->logMessage(tr("PLACE3DHIDE (배치된 부품 안보이기)"), CommandDock::Command);
    }
    showPrompt();
}

void PlacePartHideTool::deactivate()
{
    if (m_scene)
        m_scene->clearSelection();
    AbstractTool::deactivate();
}

void PlacePartHideTool::showPrompt()
{
    IAppContext *ctx = getContext();
    if (ctx && ctx->commandDock())
        ctx->commandDock()->showInteractivePrompt(tr(" 안보이게 할 배치 부품의 선을 클릭하세요 (Enter/Esc 끝) [모두(A)] : "),
                                                  {QStringLiteral("모두(A)")});
}

void PlacePartHideTool::finishTool()
{
    IAppContext *ctx = getContext();
    if (ctx && ctx->commandDock())
        ctx->commandDock()->setPrompt(QString::fromUtf8(" Command : "));
    emit toolFinished();
}

QString PlacePartHideTool::pickPlacement(const QPointF &pos)
{
    // 오른쪽 클릭 [안보이기] 와 같은 검색 (화면 5픽셀 안의 가장 가까운 배치 선)
    return PartPlacement::placementAt(m_scene, pos);
}

void PlacePartHideTool::mousePress(QPointF pos, Qt::MouseButton button)
{
    if (!m_scene)
        return;
    if (button == Qt::RightButton) {
        finishTool();
        return;
    }
    if (button != Qt::LeftButton)
        return;
    IAppContext *ctx = getContext();
    const QString id = pickPlacement(pos);
    if (id.isEmpty()) {
        if (ctx && ctx->commandDock())
            ctx->commandDock()->logMessage(tr("배치된 부품의 선이 아닙니다."), CommandDock::Warning);
        return;
    }
    PartPlacement::setHidden(m_scene, id, true);
    if (ctx && ctx->commandDock())
        ctx->commandDock()->logMessage(
            tr("'%1' 을(를) 안보이게 했습니다 — 다시 보려면 3D 기계용 > 배치된 부품 보이기.")
                .arg(m_scene->symbolRegistry()->symbolInfo(id).name),
            CommandDock::Info);
    showPrompt();
}

bool PlacePartHideTool::processCommand(const QString &command)
{
    const QString c = command.trimmed();
    if (c.isEmpty()) {
        finishTool();
        return true;
    }
    const QString u = c.toUpper();
    if (u == QLatin1String("A") || u.contains(QLatin1String("(A)"))) {
        // 모두 안보이기
        int count = 0;
        const QStringList ids = PartPlacement::placements(m_scene);
        for (int i = 0; i < ids.size(); ++i)
            if (PartPlacement::setHidden(m_scene, ids.at(i), true))
                ++count;
        IAppContext *ctx = getContext();
        if (ctx && ctx->commandDock())
            ctx->commandDock()->logMessage(tr("배치된 부품 %1개를 안보이게 했습니다.").arg(count), CommandDock::Info);
        finishTool();
        return true;
    }
    return false;
}

void PlacePartHideTool::keyPress(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape) {
        finishTool();
        return;
    }
    AbstractTool::keyPress(event);
}

// ═════════════════════════════════════════════════════════════════════════════
// 배치된 부품 보이기
// ═════════════════════════════════════════════════════════════════════════════
PlacePartShowTool::PlacePartShowTool(QObject *parent) : AbstractTool(parent) {}

void PlacePartShowTool::activate(MyGraphicsScene *scene)
{
    AbstractTool::activate(scene);
    // 목록 창은 도구 활성화가 끝난 뒤에 띄움 (활성화 중 모달 창 금지)
    QTimer::singleShot(0, this, &PlacePartShowTool::runNow);
}

void PlacePartShowTool::runNow()
{
    IAppContext *ctx = getContext();
    if (!ctx || !m_scene) {
        emit toolFinished();
        return;
    }
    QStringList hidden;
    const QStringList ids = PartPlacement::placements(m_scene);
    for (int i = 0; i < ids.size(); ++i)
        if (PartPlacement::isHidden(m_scene, ids.at(i)))
            hidden << ids.at(i);
    if (hidden.isEmpty()) {
        if (ctx->commandDock())
            ctx->commandDock()->logMessage(tr("안보이게 한 배치 부품이 없습니다."), CommandDock::Info);
        emit toolFinished();
        return;
    }
    // 하나뿐이면 바로, 여러 개면 목록 ("모두" + 하나씩)
    QStringList pick;
    if (hidden.size() == 1) {
        pick = hidden;
    } else {
        QStringList labels;
        labels << tr("모두 보이기 (%1개)").arg(hidden.size());
        for (int i = 0; i < hidden.size(); ++i)
            labels << m_scene->symbolRegistry()->symbolInfo(hidden.at(i)).name;
        bool ok = false;
        const QString sel = QInputDialog::getItem(QApplication::activeWindow(), tr("배치된 부품 보이기"),
                                                  tr("다시 보일 배치 부품:"), labels, 0, false, &ok);
        if (!ok) {
            emit toolFinished();
            return;
        }
        const int idx = labels.indexOf(sel);
        if (idx <= 0) pick = hidden;
        else          pick << hidden.at(idx - 1);
    }
    for (int i = 0; i < pick.size(); ++i)
        PartPlacement::setHidden(m_scene, pick.at(i), false);
    if (ctx->commandDock())
        ctx->commandDock()->logMessage(tr("배치된 부품 %1개를 다시 보이게 했습니다.").arg(pick.size()), CommandDock::Info);
    emit toolFinished();
}
