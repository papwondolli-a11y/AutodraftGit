#include "fillettool.h"
#include "viewedits.h"
#include "partsymmetry.h"
#include "partplacement.h"
#include "iappcontext.h"
#include "plateview.h"
#include "sectionviewtool.h"
#include "extrudefeature.h"
#include "appcontext.h"
#include "arcitem.h"
#include "cadcommands.h"
#include "caditem.h"
#include "commanddock.h"
#include "edgefillet.h"
#include "entityfactory.h"
#include "gripitem.h"
#include "hatchitem.h"
#include "mechpartdata.h"
#include "projectionview.h"
#include "revolveprofile.h"
#include "revolvesymmetry.h"
#include "scenesymbolregistry.h"
#include "myarc.h"
#include "mycircle.h"
#include "mygraphicsscene.h"
#include "myline.h"
#include "mymath.h"
#include <QApplication>
#include <QKeyEvent>
#include <QUndoStack>
#include <QtMath>
#include <cmath>

double FilletTool::s_lastRadius = 0.0;

namespace {
// 정면 R 미리보기의 거울 자리 (PartSymmetry, 2026-12-05): 두 선이 같은 정면 외형("boolout:<A>")이고 A 에 대칭면이 켜져 있으면
//   R 호 path 를 대칭면으로 뒤집은 호들을 더해 돌려줌. 선 좌표 → 장면 좌표(대칭면 기준) → 다시 선 좌표로
// 판 뷰 대칭 거울 변환 캐시 (2026-12-08) — 미리보기는 마우스가 움직일 때마다 불리는데 뷰 찾기·판 틀 계산이
//   판 모양을 매번 다시 읽어 Debug 에서 한 번에 수백 ms 걸렸음. 같은 뷰·같은 도면 상태(undo 스택)면 기억한 변환을 씀
struct ViewMirrorCache {
    MyGraphicsScene *scene = nullptr;
    QString viewId;
    const QUndoStack *stack = nullptr;
    int index = -1;
    int count = -1;
    const QUndoCommand *top = nullptr;
    QList<QTransform> ts;                               // 뷰 좌표 거울 변환 (항등 변환은 뺌)
};
ViewMirrorCache g_viewMirrors;

// 판 뷰 va 의 거울 변환들 (장면 좌표). ctx 가 있으면 도면이 그대로인 동안 다시 계산하지 않음
QList<QTransform> viewMirrorTransforms(MyGraphicsScene *scene, IAppContext *ctx, const QString &va)
{
    const QUndoStack *st = ctx ? ctx->undoStack() : nullptr;
    const int idx = st ? st->index() : -1;
    const int cnt = st ? st->count() : -1;
    const QUndoCommand *top = (st && idx > 0) ? st->command(idx - 1) : nullptr;
    if (st && g_viewMirrors.scene == scene && g_viewMirrors.viewId == va && g_viewMirrors.stack == st &&
        g_viewMirrors.index == idx && g_viewMirrors.count == cnt && g_viewMirrors.top == top)
        return g_viewMirrors.ts;
    QList<QTransform> ts;
    {
        PartPlacement::CacheScope cache(scene);         // 뷰 찾기·판 틀을 같은 판 모양으로
        QString plate;
        PlateView::FaceView fv;
        if (SectionView::planFaceView(scene, va, plate, fv) || PlateView::viewById(scene, va, plate, fv)) {
            const PartSymmetry::Planes pl = PartSymmetry::planesOf(scene, plate);
            ExtrudeInfo pe;
            QPointF a0, ref;
            if (pl.any() && PlateView::frame(scene, plate, pe, a0, ref)) {
                const QList<PartSymmetry::ViewMirror> vms = PartSymmetry::viewMirrors(pl, a0, fv.n, fv.u);
                for (int i = 0; i < vms.size(); ++i) {
                    const QTransform vt = PartSymmetry::viewTransform(vms.at(i), fv.center, fv.n, fv.u);
                    if (!vt.isIdentity())
                        ts << vt;                       // 뷰에서 같은 자리 (모서리 길이 방향만 뒤집힘)는 뺌
                }
            }
        }
    }
    if (st) {
        g_viewMirrors.scene = scene;
        g_viewMirrors.viewId = va;
        g_viewMirrors.stack = st;
        g_viewMirrors.index = idx;
        g_viewMirrors.count = cnt;
        g_viewMirrors.top = top;
        g_viewMirrors.ts = ts;
    }
    return ts;
}

QPainterPath withSymmetryGhost(MyGraphicsScene *scene, IAppContext *ctx, CadItem *a, CadItem *b, const QPainterPath &arc)
{
    if (!scene || !a || !b)
        return arc;
    const QString va = a->data(MECH_VIEW_ID).toString();
    if (va.isEmpty() || va != b->data(MECH_VIEW_ID).toString())
        return arc;
    const QTransform toScene = a->sceneTransform();
    bool invertible = false;
    const QTransform toLocal = toScene.inverted(&invertible);
    if (!invertible)
        return arc;
    QPainterPath out = arc;
    if (!va.startsWith(QLatin1String("boolout:"))) {
        // 측면도·평면도·단면 평면 (3단계): 뷰 좌표 (s, z) 를 켜진 대칭면 조합마다 뒤집은 자리
        const QList<QTransform> vts = viewMirrorTransforms(scene, ctx, va);
        for (int i = 0; i < vts.size(); ++i)
            out.addPath((toScene * vts.at(i) * toLocal).map(arc));
        return out;
    }
    const PartSymmetry::Planes pl = PartSymmetry::planesOf(scene, va.mid(8));
    if (!pl.x && !pl.y)
        return arc;
    const QPointF mid = toScene.map(arc.pointAtPercent(0.5));
    const QList<PartSymmetry::Mirror> mirrors = PartSymmetry::frontMirrors(pl, mid);
    for (int i = 0; i < mirrors.size(); ++i) {
        const PartSymmetry::Mirror &m = mirrors.at(i);
        // 장면 좌표의 거울: x → 2xc − x (sx = −1), y → 2yc − y (sy = −1)
        const QTransform mirror(m.sx, 0, 0, m.sy, m.sx < 0 ? 2.0 * pl.xc : 0.0, m.sy < 0 ? 2.0 * pl.yc : 0.0);
        out.addPath((toScene * mirror * toLocal).map(arc));
    }
    return out;
}
} // namespace

FilletTool::FilletTool(QObject *parent)
    : AbstractTool(parent), m_currentState(State_WaitingForFirst),
    m_firstItem(nullptr), m_radius(s_lastRadius), m_isBoxSelecting(false) {}

FilletTool::~FilletTool() { clearOverlay(); }

void FilletTool::activate(MyGraphicsScene *scene) {
    if (m_scene == scene)
        return;
    AbstractTool::activate(scene);
    m_currentState = State_WaitingForFirst;
    m_firstItem = nullptr;
    m_radius = s_lastRadius;
    m_isBoxSelecting = false;
    hideGripsOfSelectedItems();

    IAppContext *ctx = getContext();
    if (ctx && ctx->commandDock()) {
        ctx->commandDock()->setToolActive(true);
        ctx->commandDock()->logMessage("FILLET", CommandDock::Command);
    }
    updatePrompt();
}

void FilletTool::deactivate() {
    if (m_firstItem) {
        m_firstItem->setGripsEnabled(true);
        m_firstItem->setSelected(false);
    }
    clearOverlay();
    clearHoverPreview();
    m_firstItem = nullptr;
    s_lastRadius = m_radius;
    AbstractTool::deactivate();
}

void FilletTool::updatePrompt() {
    if (!m_appContext)
        return;
    auto dock = m_appContext->commandDock();
    if (!dock)
        return;

    QString radiusStr = QString::number(m_radius);
    if (m_currentState == State_WaitingForFirst) {
        // 모두(A): 판 투상도의 곡면 윤곽 꼭짓점에서 둘레 R 을 접선으로 이어진 모서리 전체로 (끄면 마주 보는 면 구간만)
        dock->showInteractivePrompt(
            tr(" 첫번째 객체를 선택 하세요 (Radius=%1, 둘레 R=%2) [Radius] [모두(A)]:")
                .arg(radiusStr, EdgeFillet::curveAll() ? tr("모두") : tr("면 구간")),
            {"R", QStringLiteral("모두(A)")});
    } else {
        dock->showInteractivePrompt(tr(" 두번째 객체를 선택 하세요 (Shift: 원본 유지) :"), {});
    }
}

void FilletTool::mousePress(QPointF pos, Qt::MouseButton button) {
    if (button != Qt::LeftButton)
        return;

    if (!m_scene)
        return;

    if (m_isBoxSelecting) {
        processBoxSelection(pos);
        return;
    }

    QGraphicsItem *item = itemAtPos(pos);
    CadItem *cadItem = dynamic_cast<CadItem *>(item);

    // 데이텀은 모깎기 대상이 아니므로 눌러도 아무 일도 하지 않는다
    if (cadItem && !cadItem->getEntityData())
        return;

    if (cadItem) {
        if (m_currentState == State_WaitingForFirst) {
            m_firstItem = cadItem;
            m_firstItem->setGripsEnabled(false);
            m_firstItem->setSelected(true);
            m_firstPickPos = pos;
            m_currentState = State_WaitingForSecond;
            updatePrompt();
        } else {
            if (cadItem != m_firstItem) {
                if (m_firstItem) {
                    m_firstItem->setGripsEnabled(true);
                    m_firstItem->setSelected(false);
                }

                bool trimLines = !(QApplication::keyboardModifiers() & Qt::ShiftModifier);
                tryFillet(m_firstItem, cadItem, m_firstPickPos, pos, trimLines);

                m_currentState = State_WaitingForFirst;
                m_firstItem = nullptr;
                updatePrompt();
            }
        }
    } else {
        m_isBoxSelecting = true;
        m_firstCorner = pos;
        clearOverlay();
    }
}

void FilletTool::mouseMove(QPointF pos) {
    if (m_isBoxSelecting) {
        handleSelectionMove(pos);
    } else if (m_currentState == State_WaitingForSecond) {
        updateHoverPreview(pos);
    }
}

void FilletTool::mouseRelease(QPointF pos, Qt::MouseButton button) {
    Q_UNUSED(pos);
    Q_UNUSED(button);
}

void FilletTool::handleSelectionMove(QPointF pos) {
    if (!m_scene) return;
    m_scene->setSelectionRect(m_firstCorner, pos, MyGraphicsScene::Mode_Crossing);
}

void FilletTool::processBoxSelection(QPointF p2) {
    m_isBoxSelecting = false;
    clearOverlay();

    QRectF rect = QRectF(m_firstCorner, p2).normalized();
    QList<QGraphicsItem *> items = m_scene->items(rect, Qt::IntersectsItemShape);

    std::vector<CadItem *> candidates;
    for (int i = 0; i < items.size(); ++i) {
        QGraphicsItem *item = items[i];
        if (CadItem *ci = dynamic_cast<CadItem *>(item)) {
            candidates.push_back(ci);
        }
    }

    if (candidates.size() >= 2) {
        CadItem *item1 = candidates[0];
        CadItem *item2 = nullptr;
        for (size_t i = 1; i < candidates.size(); ++i) {
            if (candidates[i] != item1) {
                item2 = candidates[i];
                break;
            }
        }

        if (item1 && item2) {
            bool trimLines = !(QApplication::keyboardModifiers() & Qt::ShiftModifier);
            tryFillet(item1, item2, item1->sceneBoundingRect().center(),
                      item2->sceneBoundingRect().center(), trimLines);
            m_currentState = State_WaitingForFirst;
            m_firstItem = nullptr;
        }
    } else if (candidates.size() == 1) {
        m_firstItem = candidates[0];
        m_firstItem->setGripsEnabled(false);
        m_firstItem->setSelected(true);
        m_firstPickPos = candidates[0]->sceneBoundingRect().center();
        m_currentState = State_WaitingForSecond;
    }
    updatePrompt();
}

void FilletTool::keyPress(QKeyEvent *event) {
    if (event->key() == Qt::Key_Escape || event->key() == Qt::Key_Return ||
        event->key() == Qt::Key_Enter || event->key() == Qt::Key_Space) {
        emit toolFinished();
    } else {
        AbstractTool::keyPress(event);
    }
}

bool FilletTool::processCommand(const QString &command) {
    QString cmd = command.toUpper().trimmed();
    if (cmd == "A" || cmd.contains(QStringLiteral("(A)")) || cmd == QStringLiteral("모두")) {
        EdgeFillet::setCurveAll(!EdgeFillet::curveAll());
        updatePrompt();
        return true;
    }
    if (cmd == "R" || cmd == "RADIUS") {
        m_appContext->commandDock()->showInteractivePrompt(
            tr("R값을 입력 하세요 <%1>:").arg(m_radius), {});
        return true;
    }

    bool ok;
    double r = cmd.toDouble(&ok);
    if (ok) {
        m_radius = std::abs(r);
        s_lastRadius = m_radius;
        updatePrompt();
        return true;
    }
    return false;
}

void FilletTool::clearOverlay() {
    if (m_scene) m_scene->clearOverlay();
}

void FilletTool::tryFillet(CadItem *item1, CadItem *item2, const QPointF &p1,
                           const QPointF &p2, bool trimLines) {
    if (!item1 || !item2 || item1 == item2) return;
    // 데이텀처럼 선·원·호 자료가 없는 객체는 모깎기할 수 없다
    if (!item1->getEntityData() || !item2->getEntityData()) return;
    // 판(돌출)의 측면도·평면도·보조 투상도 선 두 개 → 선을 자르지 않고 그 모서리에 R 기록
    //   (투상도 선은 다시 그릴 때마다 새로 만들어지므로 직접 자르면 R 이 사라짐 — 기록으로 넣으면 3D·Blender 까지 반영)
    {
        QString msg;
        bool ok = false;
        // 클릭 점도 넘겨 미리보기와 같은 쪽 모서리에 R (2026-12-04)
        // Shift = 대칭 편집이 켜진 부품이라도 이번만 한쪽 (판 투상도 선은 자르지 않으므로 "원본 유지"와 겹치지 않음)
        const bool oneSide = QApplication::keyboardModifiers() & Qt::ShiftModifier;
        if (EdgeFillet::fromViewLines(getContext(), m_scene, item1, item2, m_radius, msg, ok, &p1, &p2, oneSide)) {
            IAppContext *ctx = getContext();
            if (ctx && ctx->commandDock() && !msg.isEmpty())
                ctx->commandDock()->logMessage(msg, ok ? CommandDock::Info : CommandDock::Warning);
            return;
        }
    }
    // 단면도·단면 평면 선(자동 생성, 판이 바뀔 때마다 다시 그림)은 자르지 않는다 (2026-12-04, 사용자 보고:
    //   단면 평면 모서리에 FILLET 을 하자 다시 그릴 때 선은 되돌아오고 R 호만 다른 자리에 떠 남았음)
    {
        const QString t1 = item1->data(MECH_VIEW_ID).toString(), t2 = item2->data(MECH_VIEW_ID).toString();
        const bool sect1 = t1.startsWith(QLatin1String("sect:")) || t1.startsWith(QLatin1String("sectline:"));
        const bool sect2 = t2.startsWith(QLatin1String("sect:")) || t2.startsWith(QLatin1String("sectline:"));
        if (sect1 || sect2) {
            IAppContext *ctx = getContext();
            if (ctx && ctx->commandDock())
                ctx->commandDock()->logMessage(
                    tr("단면도 선은 판이 바뀔 때마다 다시 그려져 FILLET 결과가 남지 않습니다. "
                       "판의 정면 외형이나 측면·평면 투상도 모서리에 R 을 넣으면 단면도에도 반영됩니다."),
                    CommandDock::Warning);
            return;
        }
    }
    // 자동으로 그린 거울 쪽(한쪽만 그린 단면의 반대쪽) 모서리 → 원본 쪽 같은 모서리를 다듬음 (2026-12-27).
    //   거울 쪽 선은 다시 그릴 때 원본에서 새로 만들어져 직접 다듬으면 사라지고 호만 남았음
    {
        QPointF o1, o2;
        CadItem *m1 = RevolveProfile::originalOfMirror(m_scene, item1, p1, o1);
        CadItem *m2 = m1 ? RevolveProfile::originalOfMirror(m_scene, item2, p2, o2) : nullptr;
        if (m1 && m2 && m1 != m2) {
            tryFillet(m1, m2, o1, o2, trimLines);
            return;
        }
    }
    // 회전체 단면 모서리 R: 선을 다듬은 뒤 그 부품의 해칭·투상도도 새 외형을 따르게 (실행 취소 한 단계)
    //   대칭 편집(오른쪽 클릭 > 대칭 편집)이 켜져 있으면 거울 자리 모서리에도 같은 R
    //   두 선이 실제로 단면 외형선인 회전체만 (사이에 낀 상관없는 회전체는 건드리지 않음, 2026-12-27)
    const QMap<QString, QPointF> parts = touchedRevolves(m_scene, item1, item2, p1, p2);
    const QList<QTransform> mirrors = RevolveSymmetry::mirrorsOf(m_scene, parts.keys());
    QUndoStack *stack = m_appContext ? m_appContext->undoStack() : nullptr;
    if (stack) stack->beginMacro(tr("Fillet"));
    ViewEditScope edits(getContext(), m_scene, QList<QGraphicsItem *>() << item1 << item2);   // 자동으로 그린 선이면 기억 (2026-12-29)
    executeFillet(item1, item2, p1, p2, trimLines);
    edits.commit();
    QList<QPointF> done;
    done << p1 << p2;
    for (int i = 0; i < mirrors.size(); ++i) {
        const QPointF q1 = mirrors.at(i).map(p1), q2 = mirrors.at(i).map(p2);
        bool dup = false;                               // 대칭면 위 모서리(거울 자리가 같은 곳)는 한 번만
        for (int k = 0; k + 1 < done.size() && !dup; k += 2)
            dup = QLineF(done.at(k), q1).length() < 1e-6 && QLineF(done.at(k + 1), q2).length() < 1e-6;
        if (dup)
            continue;
        CadItem *m1 = dynamic_cast<CadItem *>(itemAtPos(q1));
        CadItem *m2 = dynamic_cast<CadItem *>(itemAtPos(q2));
        if (!m1 || !m2 || m1 == m2)
            continue;
        // 거울 자리가 자동으로 그린 투상도 선이면 건너뜀 — 원본을 다듬으면 다시 그릴 때 저절로 따라옴
        if (!m1->data(MECH_VIEW_ID).toString().isEmpty() || !m2->data(MECH_VIEW_ID).toString().isEmpty())
            continue;
        executeFillet(m1, m2, q1, q2, trimLines);
        done << q1 << q2;
    }
    refreshRevolveHatches(getContext(), m_scene, parts);
    if (stack) stack->endMacro();
}

QMap<QString, QPointF> FilletTool::touchedRevolves(MyGraphicsScene *scene, CadItem *item1, CadItem *item2,
                                                   const QPointF &p1, const QPointF &p2)
{
    const QStringList u1 = RevolveProfile::partsOutlinedBy(scene, item1);
    const QStringList u2 = RevolveProfile::partsOutlinedBy(scene, item2);
    QMap<QString, QPointF> out;
    for (int i = 0; i < u1.size(); ++i)
        out.insert(u1.at(i), u2.contains(u1.at(i)) ? (p1 + p2) * 0.5 : p1);
    for (int i = 0; i < u2.size(); ++i)
        if (!out.contains(u2.at(i)))
            out.insert(u2.at(i), p2);
    return out;
}

// 외형선을 다듬은 해칭 방식 회전체(MechRevolve, 평행축기어 포함):
//   해칭을 선 영역대로 다시 만들고(ProjectionView::updatePartHatch) 투상도를 다시 그린다 → 3D·측면도도 R 을 따름
void FilletTool::refreshRevolveHatches(IAppContext *ctx, MyGraphicsScene *scene, const QMap<QString, QPointF> &parts)
{
    if (!ctx || !scene)
        return;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const QStringList uuids = parts.keys();
    for (int i = 0; i < uuids.size(); ++i) {
        if (!reg->hasSymbol(uuids.at(i)))
            continue;
        // 회전체는 단면 위·아래 반쪽 중 하나만 돌린다 (지정 없으면 넓은 쪽) → 모서리를 깎으면(C, 볼록 R)
        //   다듬은 반쪽이 좁아져 손대지 않은 반쪽이 쓰임. 다듬은 반쪽을 쓰도록 "Side" 를 그쪽으로 (실행 취소 묶음 안)
        const SymbolInfo info = reg->symbolInfo(uuids.at(i));
        const double ang = qDegreesToRadians(info.props.value(QStringLiteral("angleDeg")).toDouble());
        QList<QPainterPath> paths;
        QPointF ref;
        if (!RevolveProfile::partPaths(scene, uuids.at(i), paths, ref))
            paths.clear();
        // 축 자리는 옮긴 만큼 고친 값으로 (기록 그대로 쓰면 옮긴 회전체에서 다듬은 쪽을 거꾸로 봄)
        const QPointF a0 = paths.isEmpty() ? QPointF(info.props.value(QStringLiteral("ox")).toDouble(),
                                                     info.props.value(QStringLiteral("oy")).toDouble())
                                           : RevolveProfile::axisOrigin(info, ref);
        const QPointF d = parts.value(uuids.at(i)) - a0;
        const double sAx = -std::sin(ang) * d.x() + std::cos(ang) * d.y();   // 축 왼쪽(+) = 위쪽 반
        //   상하 대칭이 켜져 있으면 두 반쪽을 같이 다듬으므로 그대로 둠
        //   고른 쪽에 단면이 정말 있을 때만 (한쪽만 그린 단면을 빈 쪽으로 바꾸면 회전체가 사라짐)
        bool hasUp = false, hasLo = false, same = true;
        if (!paths.isEmpty())
            RevolveProfile::sideInfo(paths, a0, a0 + QPointF(std::cos(ang), std::sin(ang)) * 100.0, hasUp, hasLo, same);
        if (std::fabs(sAx) > 1e-6 && (sAx > 0.0 ? hasUp : hasLo) && !RevolveSymmetry::isOn(scene, uuids.at(i), RevolveSymmetry::AxisY)) {
            const int side = sAx > 0.0 ? RevolveProfile::SideUpper : RevolveProfile::SideLower;
            if (info.props.value(QStringLiteral("Side")).toInt() != side) {
                SymbolInfo ni = info;
                ni.props[QStringLiteral("Side")] = side;
                if (ctx->undoStack())
                    ctx->undoStack()->push(new UpdateRegistryCommand(reg, uuids.at(i), info, ni));
                else
                    reg->registerSymbol(uuids.at(i), ni);
            }
        }
        ProjectionView::updatePartHatch(ctx, scene, uuids.at(i), QPainterPath());
        ProjectionView::regeneratePart(ctx, scene, uuids.at(i));
    }
}

// ---------------------------------------------------------------------------------
// [핵심] 선과 원(호) 사이의 기하학적 접점(Fillet)을 도출하는 헬퍼 함수
// ---------------------------------------------------------------------------------
LineCircleFilletResult FilletTool::calcLineCircleFillet(const MyLine *line, const MyVector &cCenter,
                                                        double cRadius, double fRadius,
                                                        const QPointF &pPickLine, const QPointF &pPickCirc) {
    LineCircleFilletResult res;

    MyVector vDir = (line->end - line->start);
    if (vDir.magnitude() < 1e-6) return res;
    vDir = vDir.normalized();
    MyVector vNorm(-vDir.y, vDir.x);

    // 클릭 위치를 기반으로 라인의 오프셋 방향 결정
    MyVector toClick = MyVector(pPickLine) - line->start;
    if (MyMath::dotProduct(toClick, vNorm) < 0) {
        vNorm = MyVector(vDir.y, -vDir.x);
    }

    // 매우 긴 오프셋 가상선 생성 (무한 직선 취급)
    MyVector offsetStart = line->start + vNorm * fRadius - vDir * 100000.0;
    MyVector offsetEnd = line->end + vNorm * fRadius + vDir * 100000.0;
    MyLine offsetLine(offsetStart, offsetEnd);

    // 원의 오프셋 (외접 Fillet 가정)
    MyCircle offsetCirc(cCenter, cRadius + fRadius);
    std::vector<MyVector> centers = MyMath::intersectLineCircle(offsetLine, offsetCirc);

    // 외접 교차점이 없다면 내접(Internal fillet) 시도
    if (centers.empty() && cRadius > fRadius) {
        offsetCirc = MyCircle(cCenter, std::abs(cRadius - fRadius));
        centers = MyMath::intersectLineCircle(offsetLine, offsetCirc);
    }

    if (centers.empty()) return res; // 조건 만족 불가능 시 종료

    // 클릭 지점들과 가장 가까운 중심점(Fillet Arc의 중심) 채택
    MyVector bestCenter = centers[0];
    if (centers.size() > 1) {
        double d1 = centers[0].distanceTo(MyVector(pPickLine)) + centers[0].distanceTo(MyVector(pPickCirc));
        double d2 = centers[1].distanceTo(MyVector(pPickLine)) + centers[1].distanceTo(MyVector(pPickCirc));
        if (d2 < d1) bestCenter = centers[1];
    }

    res.center = bestCenter;
    // 라인 쪽 접점
    res.tLine = MyMath::getPerpendicularPointOnLine(bestCenter, *line);

    // 원 쪽 접점
    MyVector cToF = bestCenter - cCenter;
    double distCtoF = cToF.magnitude();
    if (distCtoF < 1e-6) return res;
    res.tCirc = cCenter + cToF.normalized() * cRadius;

    // 그릴 호(Arc)의 각도 계산
    res.a1 = MyMath::rad2deg(std::atan2(res.tLine.y - bestCenter.y, res.tLine.x - bestCenter.x));
    double a2 = MyMath::rad2deg(std::atan2(res.tCirc.y - bestCenter.y, res.tCirc.x - bestCenter.x));

    // 최단 거리(180도 이하) 방향으로 호를 그림
    res.span = MyMath::normalizeAngle(a2 - res.a1);
    if (res.span > 180) res.span -= 360;
    if (res.span < -180) res.span += 360;

    res.valid = true;
    return res;
}

CircleCircleFilletResult FilletTool::calcCircleCircleFillet(const MyVector &c1Center, double c1Radius,
                                                            const MyVector &c2Center, double c2Radius,
                                                            double fRadius, const QPointF &p1, const QPointF &p2) {
    CircleCircleFilletResult res;
    if (fRadius < 1e-6) return res;

    std::vector<MyVector> candidates;
    double r1_plus = c1Radius + fRadius;
    double r1_minus = std::abs(c1Radius - fRadius);
    double r2_plus = c2Radius + fRadius;
    double r2_minus = std::abs(c2Radius - fRadius);

    auto addInters = [&](double r1, double r2) {
        auto inters = MyMath::intersectCircleCircle(MyCircle(c1Center, r1), MyCircle(c2Center, r2));
        for (const auto &p : inters) candidates.push_back(p);
    };

    addInters(r1_plus, r2_plus);
    addInters(r1_plus, r2_minus);
    addInters(r1_minus, r2_plus);
    if (c1Radius > fRadius && c2Radius > fRadius) addInters(r1_minus, r2_minus);

    if (candidates.empty()) return res;

    MyVector bestCenter = candidates[0];
    auto pick1 = MyVector(p1);
    auto pick2 = MyVector(p2);
    double minDist = bestCenter.distanceTo(pick1) + bestCenter.distanceTo(pick2);

    for (size_t i = 1; i < candidates.size(); ++i) {
        double d = candidates[i].distanceTo(pick1) + candidates[i].distanceTo(pick2);
        if (d < minDist) {
            minDist = d;
            bestCenter = candidates[i];
        }
    }

    res.center = bestCenter;
    // 접점 T1
    MyVector v1 = bestCenter - c1Center;
    if (v1.magnitude() < 1e-6) return res;
    res.t1 = c1Center + v1.normalized() * c1Radius;

    // 접점 T2
    MyVector v2 = bestCenter - c2Center;
    if (v2.magnitude() < 1e-6) return res;
    res.t2 = c2Center + v2.normalized() * c2Radius;

    res.a1 = MyMath::rad2deg(std::atan2(res.t1.y - bestCenter.y, res.t1.x - bestCenter.x));
    double a2 = MyMath::rad2deg(std::atan2(res.t2.y - bestCenter.y, res.t2.x - bestCenter.x));

    res.span = MyMath::normalizeAngle(a2 - res.a1);
    if (res.span > 180) res.span -= 360;
    if (res.span < -180) res.span += 360;

    res.valid = true;
    return res;
}

// 끝점 자르기/늘이기 — 지금 끝점을 기억해 ExtendEntityCommand 로 넣음 (CHAMFER 와 같은 방식)
//   선: 시작/끝점, 호: 시작/끝 각도의 점 (ArcItem::updateEndpoint 가 점 → 각도로 되돌림).
//   원 등 끝점이 없는 객체는 updateEndpoint 가 아무것도 안 하므로 기록도 하지 않음
void FilletTool::moveEndpointUndoable(CadItem *item, const QPointF &newPos, bool isFirstEnd) {
    if (!item)
        return;
    const MyEntity *e = item->getEntityData();
    bool known = false;
    QPointF oldPos;
    if (e && e->type() == EntityType::Line) {
        const MyLine *l = static_cast<const MyLine *>(e);
        oldPos = isFirstEnd ? l->start.toPointF() : l->end.toPointF();
        known = true;
    } else if (e && e->type() == EntityType::Arc) {
        const MyArc *a = static_cast<const MyArc *>(e);
        const double ang = qDegreesToRadians(isFirstEnd ? a->startAngle : a->startAngle + a->spanAngle);
        oldPos = QPointF(a->center.x + a->radius * std::cos(ang), a->center.y + a->radius * std::sin(ang));
        known = true;
    }
    QUndoStack *stack = m_appContext ? m_appContext->undoStack() : nullptr;
    if (known && stack)
        stack->push(new ExtendEntityCommand(item, oldPos, newPos, isFirstEnd));   // push 가 redo = 적용
    else
        item->updateEndpoint(newPos, isFirstEnd);
}

void FilletTool::executeFillet(CadItem *item1, CadItem *item2,
                               const QPointF &p1, const QPointF &p2, bool trimLines) {
    const MyEntity *e1 = item1->getEntityData();
    const MyEntity *e2 = item2->getEntityData();

    bool isL1 = (e1->type() == EntityType::Line);
    bool isL2 = (e2->type() == EntityType::Line);
    bool isC1 = (e1->type() == EntityType::Circle || e1->type() == EntityType::Arc);
    bool isC2 = (e2->type() == EntityType::Circle || e2->type() == EntityType::Arc);

    // 1. 기존 Line vs Line
    if (isL1 && isL2) {
        const MyLine *l1 = static_cast<const MyLine *>(e1);
        const MyLine *l2 = static_cast<const MyLine *>(e2);

        std::vector<MyVector> inters = MyMath::intersectLineLineInfinite(*l1, *l2);
        if (inters.empty()) return;

        MyVector P = inters[0];
        MyVector v1 = l1->end - l1->start;
        MyVector v2 = l2->end - l2->start;
        if (v1.magnitude() < 1e-6 || v2.magnitude() < 1e-6) return;
        v1 = v1.normalized();
        v2 = v2.normalized();

        MyVector clickDir1 = MyVector(p1) - P;
        MyVector d1 = (MyMath::dotProduct(clickDir1, v1) >= 0) ? v1 : MyVector(-v1.x, -v1.y);

        MyVector clickDir2 = MyVector(p2) - P;
        MyVector d2 = (MyMath::dotProduct(clickDir2, v2) >= 0) ? v2 : MyVector(-v2.x, -v2.y);

        if (m_radius < 0.001) {
            if (trimLines) {
                QUndoStack *stack = m_appContext->undoStack();
                if (stack) stack->beginMacro("Fillet (R=0)");

                double dotStart1 = MyMath::dotProduct(l1->start - P, d1);
                double dotEnd1 = MyMath::dotProduct(l1->end - P, d1);
                moveEndpointUndoable(item1, P.toPointF(), dotStart1 < dotEnd1);

                double dotStart2 = MyMath::dotProduct(l2->start - P, d2);
                double dotEnd2 = MyMath::dotProduct(l2->end - P, d2);
                moveEndpointUndoable(item2, P.toPointF(), dotStart2 < dotEnd2);

                if (stack) stack->endMacro();
            }
        } else {
            double dot = MyMath::dotProduct(d1, d2);
            if (std::abs(dot) > 0.999) return;

            double angle = std::acos(dot);
            double dist = m_radius / std::tan(angle / 2.0);

            MyVector T1 = P + d1 * dist;
            MyVector T2 = P + d2 * dist;

            MyVector bisect = (d1 + d2).normalized();
            double distToCenter = m_radius / std::sin(angle / 2.0);
            MyVector C = P + bisect * distToCenter;

            double a1 = MyMath::rad2deg(std::atan2(T1.y - C.y, T1.x - C.x));
            double a2 = MyMath::rad2deg(std::atan2(T2.y - C.y, T2.x - C.x));

            double span = MyMath::normalizeAngle(a2 - a1);
            if (span > 180) span -= 360;
            if (span < -180) span += 360;

            QUndoStack *stack = m_appContext->undoStack();
            if (stack) stack->beginMacro("Fillet");

            if (trimLines) {
                double dotStart1 = MyMath::dotProduct(l1->start - P, d1);
                double dotEnd1 = MyMath::dotProduct(l1->end - P, d1);
                moveEndpointUndoable(item1, T1.toPointF(), dotStart1 < dotEnd1);

                double dotStart2 = MyMath::dotProduct(l2->start - P, d2);
                double dotEnd2 = MyMath::dotProduct(l2->end - P, d2);
                moveEndpointUndoable(item2, T2.toPointF(), dotStart2 < dotEnd2);
            }

            auto arc = m_appContext->entityFactory()->createArc(
                C.toPointF(), m_radius, a1, span, item1->pen());
            if (arc) {
                if (CadItem *ci = dynamic_cast<CadItem *>(arc)) {
                    ci->setLayerName(item1->layerName());
                    ci->copyColorFrom(item1);
                    QGraphicsItem *layerFolder = m_scene->getLayerRoot(item1->layerName());
                    ci->setParentItem(layerFolder);

                    if (ci->scene() == m_scene) {
                        m_scene->removeItem(ci);
                    }

                    if (stack) stack->push(new AddEntityCommand(m_scene, ci));
                    else m_scene->addItem(ci);
                }
            }
            if (stack) stack->endMacro();
        }
    }
    // 2. 추가된 Line vs Circle/Arc 로직
    else if ((isL1 && isC2) || (isC1 && isL2)) {
        CadItem *itemLine = isL1 ? item1 : item2;
        CadItem *itemCirc = isL1 ? item2 : item1;
        QPointF pickLine = isL1 ? p1 : p2;
        QPointF pickCirc = isL1 ? p2 : p1;

        const MyLine *line = static_cast<const MyLine *>(itemLine->getEntityData());
        const MyEntity *circEnt = itemCirc->getEntityData();

        MyVector cCenter;
        double cRadius;
        if (circEnt->type() == EntityType::Circle) {
            cCenter = static_cast<const MyCircle *>(circEnt)->center;
            cRadius = static_cast<const MyCircle *>(circEnt)->radius;
        } else {
            cCenter = static_cast<const MyArc *>(circEnt)->center;
            cRadius = static_cast<const MyArc *>(circEnt)->radius;
        }

        if (m_radius > 0.001) {
            LineCircleFilletResult res = calcLineCircleFillet(line, cCenter, cRadius, m_radius, pickLine, pickCirc);
            if (!res.valid) return;

            QUndoStack *stack = m_appContext->undoStack();
            if (stack) stack->beginMacro("Fillet Line-Circle/Arc");

            if (trimLines) {
                // 선 자르기
                MyVector vDir = line->end - line->start;
                double dotStart = MyMath::dotProduct(line->start - res.tLine, vDir);
                double dotEnd = MyMath::dotProduct(line->end - res.tLine, vDir);
                moveEndpointUndoable(itemLine, res.tLine.toPointF(), dotStart < dotEnd);

                // 원/호 자르기 (객체 내부의 updateEndpoint 의존)
                moveEndpointUndoable(itemCirc, res.tCirc.toPointF(), true);
            }

            auto arc = m_appContext->entityFactory()->createArc(
                res.center.toPointF(), m_radius, res.a1, res.span, itemLine->pen());
            if (arc) {
                if (CadItem *ci = dynamic_cast<CadItem *>(arc)) {
                    ci->setLayerName(itemLine->layerName());
                    ci->copyColorFrom(itemLine);
                    QGraphicsItem *layerFolder = m_scene->getLayerRoot(itemLine->layerName());
                    ci->setParentItem(layerFolder);
                    if (ci->scene() == m_scene) {
                        m_scene->removeItem(ci);
                    }
                    if (stack) stack->push(new AddEntityCommand(m_scene, ci));
                    else m_scene->addItem(ci);
                }
            }

            if (stack) stack->endMacro();
        }
    }
    // 3. 추가된 Circle/Arc vs Circle/Arc 로직
    else if (isC1 && isC2) {
        const MyEntity *ent1 = item1->getEntityData();
        const MyEntity *ent2 = item2->getEntityData();
        MyVector c1, c2;
        double r1, r2;

        if (ent1->type() == EntityType::Circle) {
            c1 = static_cast<const MyCircle *>(ent1)->center;
            r1 = static_cast<const MyCircle *>(ent1)->radius;
        } else {
            c1 = static_cast<const MyArc *>(ent1)->center;
            r1 = static_cast<const MyArc *>(ent1)->radius;
        }

        if (ent2->type() == EntityType::Circle) {
            c2 = static_cast<const MyCircle *>(ent2)->center;
            r2 = static_cast<const MyCircle *>(ent2)->radius;
        } else {
            c2 = static_cast<const MyArc *>(ent2)->center;
            r2 = static_cast<const MyArc *>(ent2)->radius;
        }

        if (m_radius > 0.001) {
            CircleCircleFilletResult res = calcCircleCircleFillet(c1, r1, c2, r2, m_radius, p1, p2);
            if (!res.valid) return;

            QUndoStack *stack = m_appContext->undoStack();
            if (stack) stack->beginMacro("Fillet Circle-Circle");

            if (trimLines) {
                moveEndpointUndoable(item1, res.t1.toPointF(), true);
                moveEndpointUndoable(item2, res.t2.toPointF(), true);
            }

            auto arcEntity = m_appContext->entityFactory()->createArc(
                res.center.toPointF(), m_radius, res.a1, res.span, item1->pen());
            if (arcEntity) {
                if (CadItem *ci = dynamic_cast<CadItem *>(arcEntity)) {
                    ci->setLayerName(item1->layerName());
                    ci->copyColorFrom(item1);
                    QGraphicsItem *layerFolder = m_scene->getLayerRoot(item1->layerName());
                    ci->setParentItem(layerFolder);
                    if (ci->scene() == m_scene) m_scene->removeItem(ci);

                    if (stack) stack->push(new AddEntityCommand(m_scene, ci));
                    else m_scene->addItem(ci);
                }
            }
            if (stack) stack->endMacro();
        }
    }

    // 상태 복구
    if (item1) {
        item1->setGripsEnabled(true);
        item1->setSelected(false);
    }
    if (item2) {
        item2->setGripsEnabled(true);
        item2->setSelected(false);
    }
    clearHoverPreview();
}

void FilletTool::updateHoverPreview(const QPointF &pos) {
    if (!m_scene || !m_firstItem)
        return;

    QGraphicsItem *item = itemAtPos(pos);
    CadItem *cadItem = dynamic_cast<CadItem *>(item);
    if (!cadItem || cadItem == m_firstItem) {
        clearHoverPreview();
        return;
    }

    const MyEntity *e1 = m_firstItem->getEntityData();
    const MyEntity *e2 = cadItem->getEntityData();
    // 데이텀처럼 선·원·호 자료가 없는 객체 위에서는 미리보기를 그리지 않는다
    if (!e1 || !e2) {
        clearHoverPreview();
        return;
    }

    bool isL1 = (e1->type() == EntityType::Line);
    bool isL2 = (e2->type() == EntityType::Line);
    bool isC1 = (e1->type() == EntityType::Circle || e1->type() == EntityType::Arc);
    bool isC2 = (e2->type() == EntityType::Circle || e2->type() == EntityType::Arc);

    if (m_radius <= 0.001) return; // R=0 은 미리보기 불필요

    // 1. Line vs Line Preview
    if (isL1 && isL2) {
        const MyLine *l1 = static_cast<const MyLine *>(e1);
        const MyLine *l2 = static_cast<const MyLine *>(e2);

        std::vector<MyVector> inters = MyMath::intersectLineLineInfinite(*l1, *l2);
        if (inters.empty()) return;

        MyVector P = inters[0];

        MyVector v1 = l1->end - l1->start;
        MyVector v2 = l2->end - l2->start;
        if (v1.magnitude() < 1e-6 || v2.magnitude() < 1e-6) return;
        v1 = v1.normalized();
        v2 = v2.normalized();

        MyVector clickDir1 = MyVector(m_firstPickPos) - P;
        MyVector d1 = (MyMath::dotProduct(clickDir1, v1) >= 0) ? v1 : MyVector(-v1.x, -v1.y);

        MyVector clickDir2 = MyVector(pos) - P;
        MyVector d2 = (MyMath::dotProduct(clickDir2, v2) >= 0) ? v2 : MyVector(-v2.x, -v2.y);

        double dot = MyMath::dotProduct(d1, d2);
        if (dot > 1.0) dot = 1.0;
        if (dot < -1.0) dot = -1.0;

        if (std::abs(dot) > 0.9999) return;

        double angle = std::acos(dot);
        double dist = m_radius / std::tan(angle / 2.0);

        MyVector T1 = P + d1 * dist;
        MyVector T2 = P + d2 * dist;

        MyVector bisect = (d1 + d2).normalized();
        double distToCenter = m_radius / std::sin(angle / 2.0);
        MyVector C = P + bisect * distToCenter;

        double a1 = MyMath::rad2deg(std::atan2(T1.y - C.y, T1.x - C.x));
        double a2 = MyMath::rad2deg(std::atan2(T2.y - C.y, T2.x - C.x));
        double span = MyMath::normalizeAngle(a2 - a1);
        if (span > 180) span -= 360;
        if (span < -180) span += 360;

        QPainterPath path = ArcItem::createQtPath(MyArc(C.toPointF(), m_radius, a1, span));
        // 대칭 편집이 켜진 부품의 정면 외형선이면 거울 자리 R 도 함께 미리 보여 줌 (Shift = 한쪽만)
        if (!(QApplication::keyboardModifiers() & Qt::ShiftModifier))
            path = withSymmetryGhost(m_scene, getContext(), m_firstItem, cadItem, path);
        m_scene->setGhostPath(path, true);
    }
    // 2. Line vs Circle/Arc Preview
    else if ((isL1 && isC2) || (isC1 && isL2)) {
        CadItem *itemLine = isL1 ? m_firstItem : cadItem;
        CadItem *itemCirc = isL1 ? cadItem : m_firstItem;
        QPointF pickLine = isL1 ? m_firstPickPos : pos;
        QPointF pickCirc = isL1 ? pos : m_firstPickPos;

        const MyLine *line = static_cast<const MyLine *>(itemLine->getEntityData());
        const MyEntity *circEnt = itemCirc->getEntityData();

        MyVector cCenter;
        double cRadius;
        if (circEnt->type() == EntityType::Circle) {
            cCenter = static_cast<const MyCircle *>(circEnt)->center;
            cRadius = static_cast<const MyCircle *>(circEnt)->radius;
        } else {
            cCenter = static_cast<const MyArc *>(circEnt)->center;
            cRadius = static_cast<const MyArc *>(circEnt)->radius;
        }

        LineCircleFilletResult res = calcLineCircleFillet(line, cCenter, cRadius, m_radius, pickLine, pickCirc);
        if (res.valid) {
            QPainterPath path = ArcItem::createQtPath(MyArc(res.center.toPointF(), m_radius, res.a1, res.span));
            m_scene->setGhostPath(path, true);
        } else {
            clearHoverPreview();
        }
    }
    // 3. Circle vs Circle Preview
    else if (isC1 && isC2) {
        const MyEntity *ent1 = m_firstItem->getEntityData();
        const MyEntity *ent2 = cadItem->getEntityData();
        MyVector c1, c2;
        double r1, r2;

        if (ent1->type() == EntityType::Circle) {
            c1 = static_cast<const MyCircle *>(ent1)->center;
            r1 = static_cast<const MyCircle *>(ent1)->radius;
        } else {
            c1 = static_cast<const MyArc *>(ent1)->center;
            r1 = static_cast<const MyArc *>(ent1)->radius;
        }

        if (ent2->type() == EntityType::Circle) {
            c2 = static_cast<const MyCircle *>(ent2)->center;
            r2 = static_cast<const MyCircle *>(ent2)->radius;
        } else {
            c2 = static_cast<const MyArc *>(ent2)->center;
            r2 = static_cast<const MyArc *>(ent2)->radius;
        }

        if (m_radius > 0.001) {
            CircleCircleFilletResult res = calcCircleCircleFillet(c1, r1, c2, r2, m_radius, m_firstPickPos, pos);
            if (res.valid) {
                QPainterPath path = ArcItem::createQtPath(MyArc(res.center.toPointF(), m_radius, res.a1, res.span));
                m_scene->setGhostPath(path, true);
            } else {
                clearHoverPreview();
            }
        }
    }
}

void FilletTool::clearHoverPreview() {
    if (m_scene) {
        m_scene->setGhostPath(QPainterPath(), false);
    }
}


// 고른 객체가 실행 취소로 사라지면 처음부터 다시 고르게 한다 (지워질 객체를 붙들지 않음)
void FilletTool::onUndoApplied() {
    if (!m_firstItem || m_firstItem->scene())
        return;
    m_firstItem->setGripsEnabled(true);
    m_firstItem = nullptr;
    m_currentState = State_WaitingForFirst;
    clearHoverPreview();
    updatePrompt();
}
