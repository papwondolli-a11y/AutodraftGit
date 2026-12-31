#include "chamfertool.h"
#include "viewedits.h"
#include "appcontext.h"
#include "cadcommands.h"
#include "caditem.h"
#include "commanddock.h"
#include "edgefillet.h"
#include "fillettool.h"
#include "revolveprofile.h"
#include "revolvesymmetry.h"
#include "borechamfer.h"
#include "holeitem.h"
#include "plateview.h"
#include "projectionview.h"
#include "partplacement.h"
#include <QUndoStack>
#include "mechpartdata.h"
#include "entityfactory.h"
#include "mygraphicsscene.h"
#include "myline.h"
#include "mymath.h"
#include <QApplication> // Shift 키 상태 확인을 위해 추가
#include <QKeyEvent>
#include <cmath>

double ChamferTool::s_lastDist1 = 10.0;
double ChamferTool::s_lastDist2 = 10.0;

ChamferTool::ChamferTool(QObject *parent)
    : AbstractTool(parent), m_currentState(State_WaitingForFirst),
    m_firstItem(nullptr), m_dist1(s_lastDist1), m_dist2(s_lastDist2),
    m_isBoxSelecting(false) {}

ChamferTool::~ChamferTool() { clearOverlay(); }

void ChamferTool::activate(MyGraphicsScene *scene) {
    if (m_scene == scene)
        return;
    AbstractTool::activate(scene);
    m_currentState = State_WaitingForFirst;
    m_firstItem = nullptr;
    m_dist1 = s_lastDist1;
    m_dist2 = s_lastDist2;
    m_isBoxSelecting = false;
    hideGripsOfSelectedItems();

    IAppContext *ctx = getContext();
    if (ctx && ctx->commandDock()) {
        ctx->commandDock()->setToolActive(true);
        ctx->commandDock()->logMessage("CHAMFER", CommandDock::Command);
    }
    updatePrompt();
}

void ChamferTool::deactivate() {
    if (m_firstItem) {
        m_firstItem->setGripsEnabled(true);
        m_firstItem->setSelected(false);
    }
    clearOverlay();
    clearHoverPreview();
    m_firstItem = nullptr;
    s_lastDist1 = m_dist1;
    s_lastDist2 = m_dist2;
    AbstractTool::deactivate();
}

void ChamferTool::updatePrompt() {
    if (!m_appContext)
        return;
    auto dock = m_appContext->commandDock();
    if (!dock)
        return;

    QString distStr = QString("%1, %2").arg(m_dist1).arg(m_dist2);
    if (m_currentState == State_WaitingForFirst) {
        dock->showInteractivePrompt(
            tr("첫번째 선을 선택 하세요 (구멍 = 입구 모따기) (Distances=%1) [Distance] :").arg(distStr), {"D"});
    } else if (m_currentState == State_WaitingForSecond) {
        // Shift 키 안내 문구 추가
        dock->showInteractivePrompt(tr("두번째 선을 선택하세요 (Shift: 원본 유지) :"), {});
    } else if (m_currentState == State_WaitingForDist1) {
        dock->showInteractivePrompt(tr("첫번째선 모따기 거리를 입력 하세요 <%1>:").arg(m_dist1), {});
    } else if (m_currentState == State_WaitingForDist2) {
        dock->showInteractivePrompt(tr("두번째선 모따기 거리를 입력 하세요 <%1>:").arg(m_dist2), {});
    }
}

void ChamferTool::mousePress(QPointF pos, Qt::MouseButton button) {
    if (button == Qt::RightButton) {
        if (m_currentState == State_WaitingForDist1 || m_currentState == State_WaitingForDist2) {
            acceptDefaultDistance();
            return;
        }
        emit toolFinished();
        return;
    }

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

    if (cadItem) {
        const MyEntity *ent = cadItem->getEntityData();
        // 첫 번째로 구멍을 고르면 그 구멍 입구 모따기 (두 번째 선택 없음)
        if (ent && ent->type() == EntityType::Hole && m_currentState == State_WaitingForFirst) {
            applyHoleChamfer(cadItem);
            updatePrompt();
            return;
        }
        // 판 투상도의 구멍 원 (정면 단면에 축을 배치해 생긴 하우징 구멍 등 — 구멍 객체가 없음) → 그 뷰 쪽 구멍 면 모따기
        if (ent && (ent->type() == EntityType::Circle || ent->type() == EntityType::Arc) &&
            m_currentState == State_WaitingForFirst) {
            QString msg;
            bool ok = false;
            const bool oneSide = QApplication::keyboardModifiers() & Qt::ShiftModifier;   // 대칭 부품이라도 이번만 한쪽
            if (BoreChamfer::fromViewCircle(getContext(), m_scene, cadItem, m_dist1, msg, ok, oneSide)) {
                IAppContext *ctx = getContext();
                if (ctx && ctx->commandDock() && !msg.isEmpty())
                    ctx->commandDock()->logMessage(msg, ok ? CommandDock::Info : CommandDock::Warning);
                updatePrompt();
                return;
            }
        }
        if (ent && ent->type() == EntityType::Line) {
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

                    // Shift 키가 눌려있으면 trimLines를 false로 전달
                    bool trimLines = !(QApplication::keyboardModifiers() & Qt::ShiftModifier);
                    tryChamfer(m_firstItem, cadItem, m_firstPickPos, pos, trimLines);

                    m_currentState = State_WaitingForFirst;
                    m_firstItem = nullptr;
                    updatePrompt();
                }
            }
        }
    } else {
        m_isBoxSelecting = true;
        m_firstCorner = pos;
        clearOverlay();
    }
}

void ChamferTool::mouseMove(QPointF pos) {
    if (m_isBoxSelecting) {
        handleSelectionMove(pos);
    } else if (m_currentState == State_WaitingForSecond) {
        updateHoverPreview(pos);
    }
}

void ChamferTool::mouseRelease(QPointF pos, Qt::MouseButton button) {
    Q_UNUSED(pos);
    Q_UNUSED(button);
}

void ChamferTool::handleSelectionMove(QPointF pos) {
    if (!m_scene)
        return;
    m_scene->setSelectionRect(m_firstCorner, pos, MyGraphicsScene::Mode_Crossing);
}

void ChamferTool::processBoxSelection(QPointF p2) {
    m_isBoxSelecting = false;
    clearOverlay();

    QRectF rect = QRectF(m_firstCorner, p2).normalized();
    QList<QGraphicsItem *> items = m_scene->items(rect, Qt::IntersectsItemShape);

    std::vector<CadItem *> candidates;
    // C++11 index-based loop 적용
    for (int i = 0; i < items.size(); ++i) {
        QGraphicsItem *item = items[i];
        if (CadItem *ci = dynamic_cast<CadItem *>(item)) {
            const MyEntity *ent = ci->getEntityData();
            if (ent && ent->type() == EntityType::Line) {
                candidates.push_back(ci);
            }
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
            // Shift 키 확인
            bool trimLines = !(QApplication::keyboardModifiers() & Qt::ShiftModifier);
            tryChamfer(item1, item2, item1->sceneBoundingRect().center(),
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

void ChamferTool::keyPress(QKeyEvent *event) {
    if (event->key() == Qt::Key_Escape) {
        emit toolFinished();
    } else if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter ||
               event->key() == Qt::Key_Space) {
        if (m_currentState == State_WaitingForDist1 || m_currentState == State_WaitingForDist2) {
            acceptDefaultDistance();
        } else {
            emit toolFinished();
        }
    } else {
        AbstractTool::keyPress(event);
    }
}

bool ChamferTool::processCommand(const QString &command) {
    QString cmd = command.toUpper().trimmed();
    if (cmd.isEmpty()) {
        if (m_currentState == State_WaitingForDist1 || m_currentState == State_WaitingForDist2) {
            acceptDefaultDistance();
            return true;
        }
        return false;
    }

    if (cmd == "D" || cmd == "DISTANCE") {
        m_currentState = State_WaitingForDist1;
        updatePrompt();
        return true;
    }

    bool ok;
    double d = cmd.toDouble(&ok);
    if (ok) {
        if (m_currentState == State_WaitingForDist1) {
            m_dist1 = std::abs(d);
            s_lastDist1 = m_dist1;
            m_currentState = State_WaitingForDist2;
            updatePrompt();
        } else if (m_currentState == State_WaitingForDist2) {
            m_dist2 = std::abs(d);
            s_lastDist2 = m_dist2;
            m_currentState = State_WaitingForFirst;
            updatePrompt();
        } else {
            m_dist1 = std::abs(d);
            m_dist2 = m_dist1;
            s_lastDist1 = m_dist1;
            s_lastDist2 = m_dist2;
            updatePrompt();
        }
        return true;
    }

    return false;
}

void ChamferTool::clearOverlay() {
    if (m_scene) {
        m_scene->clearOverlay();
    }
}

void ChamferTool::applyHoleChamfer(CadItem *item) {
    // 구멍 입구 모따기 C (2026-12-07, 사용자 요청): CHAMFER 에서 첫 번째로 구멍(측면도에 놓은 구멍R·구멍P)을 고르면
    //   카운터싱크처럼 처리 — 정면 단면에는 모따기 모양(45° 빗변)으로, 3D 에는 깎인 입구로. 측면도 구멍 원에는 그리지 않음.
    //   크기 = 첫 번째 거리 (45°). 0 을 넣으면 모따기를 없앰
    HoleItem *hole = dynamic_cast<HoleItem *>(item);
    IAppContext *ctx = getContext();
    CommandDock *dock = ctx ? ctx->commandDock() : nullptr;
    if (!hole || !ctx)
        return;
    const MyHole &d = hole->holeData();
    if (d.hasCounterbore || d.hasCountersink) {
        if (dock)
            dock->logMessage(tr("카운터보어·카운터싱크가 있는 구멍에는 입구 모따기를 넣을 수 없습니다 "
                                "(카운터싱크 지름·각도로 조정하세요)."),
                             CommandDock::Warning);
        return;
    }
    const double c = m_dist1;
    if (std::fabs(d.edgeChamfer - c) < 1e-9) {
        if (dock)
            dock->logMessage(tr("이 구멍에는 이미 입구 모따기 C%1 이 들어가 있습니다.").arg(c), CommandDock::Info);
        return;
    }
    // 이 구멍이 놓인 판 (측면도·평면도·보조 투상도) — 그 판의 단면을 다시 그림
    QString plate;
    PlateView::FaceView fv;
    const bool onPlate = PlateView::viewAt(m_scene, item->sceneBoundingRect().center(), plate, fv);
    QUndoStack *undo = ctx->undoStack();
    if (undo) {
        undo->beginMacro(tr("구멍 입구 모따기"));
        // 대칭 짝 구멍도 같은 값 (ChangePropertyCommand → HoleSymLink)
        undo->push(new ChangePropertyCommand(item, QStringLiteral("EdgeChamfer"), d.edgeChamfer, c));
    } else {
        item->setProperty(QStringLiteral("EdgeChamfer"), c);
    }
    if (onPlate) {
        PartPlacement::CacheScope cache(m_scene);
        ProjectionView::regeneratePart(ctx, m_scene, plate);   // 정면 단면에 모따기 빗변
    }
    if (undo)
        undo->endMacro();
    if (dock)
        dock->logMessage(c > 1e-9 ? tr("구멍 Ø%1 입구 모따기 C%2 — 정면 단면·3D 에 반영 (측면도 표시 없음)")
                                        .arg(d.diameter).arg(c)
                                  : tr("구멍 Ø%1 입구 모따기를 없앴습니다.").arg(d.diameter),
                         CommandDock::Info);
}

void ChamferTool::tryChamfer(CadItem *item1, CadItem *item2, const QPointF &p1,
                             const QPointF &p2, bool trimLines) {
    if (!item1 || !item2 || item1 == item2)
        return;
    // 데이텀처럼 선 자료가 없는 객체는 모따기할 수 없다
    if (!item1->getEntityData() || !item2->getEntityData())
        return;
    // 판(돌출)의 측면도·평면도·정면 외형 선 두 개 → 선을 자르지 않고 그 모서리에 모서리 C(모따기) 기록
    //   (FILLET 의 모서리 R 과 같은 경로 — 기록으로 넣어야 3D·Blender·단면까지 반영, 2026-12-07 사용자 보고:
    //    둥근 모따기는 3D 에 들어가는데 직각 모따기는 무시됨)
    {
        QString msg;
        bool ok = false;
        const bool oneSide = QApplication::keyboardModifiers() & Qt::ShiftModifier;
        const double big = std::max(m_dist1, m_dist2);
        EdgeFillet::setChamfer(true, m_dist1, m_dist2);
        Q_UNUSED(big);
        // 거리 0 도 넘김 — 판 단면 구멍 모서리의 C 지우기 (판 외형 모서리면 거리를 먼저 넣으라는 안내)
        const bool handled = EdgeFillet::fromViewLines(getContext(), m_scene, item1, item2, big, msg, ok, &p1, &p2, oneSide);
        EdgeFillet::setChamfer(false);
        if (handled) {
            IAppContext *ctx = getContext();
            if (ctx && ctx->commandDock() && !msg.isEmpty())
                ctx->commandDock()->logMessage(msg, ok ? CommandDock::Info : CommandDock::Warning);
            return;
        }
    }
    // 단면도·단면 평면 선(자동 생성)은 자르지 않는다 — 다시 그릴 때 되돌아옴 (FilletTool 과 같은 규칙)
    {
        const QString t1 = item1->data(MECH_VIEW_ID).toString(), t2 = item2->data(MECH_VIEW_ID).toString();
        const bool sect1 = t1.startsWith(QLatin1String("sect:")) || t1.startsWith(QLatin1String("sectline:"));
        const bool sect2 = t2.startsWith(QLatin1String("sect:")) || t2.startsWith(QLatin1String("sectline:"));
        if (sect1 || sect2) {
            IAppContext *ctx = getContext();
            if (ctx && ctx->commandDock())
                ctx->commandDock()->logMessage(
                    tr("단면도 선은 판이 바뀔 때마다 다시 그려져 CHAMFER 결과가 남지 않습니다. "
                       "판의 정면 외형이나 측면·평면 투상도 모서리에 모따기를 넣으면 단면도에도 반영됩니다."),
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
            tryChamfer(m1, m2, o1, o2, trimLines);
            return;
        }
    }
    // 회전체 단면 모서리 C: 선을 자른 뒤 그 부품의 해칭·투상도도 새 외형을 따르게 (실행 취소 한 단계)
    //   대칭 편집(오른쪽 클릭 > 대칭 편집)이 켜져 있으면 거울 자리 모서리에도 같은 C
    //   두 선이 실제로 단면 외형선인 회전체만 (사이에 낀 상관없는 회전체는 건드리지 않음, 2026-12-27)
    const QMap<QString, QPointF> parts = FilletTool::touchedRevolves(m_scene, item1, item2, p1, p2);
    const QList<QTransform> mirrors = RevolveSymmetry::mirrorsOf(m_scene, parts.keys());
    IAppContext *ctx = getContext();
    QUndoStack *stack = ctx ? ctx->undoStack() : nullptr;
    if (stack) stack->beginMacro(tr("Chamfer"));
    executeChamfer(item1, item2, p1, p2, trimLines);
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
        executeChamfer(m1, m2, q1, q2, trimLines);
        done << q1 << q2;
    }
    FilletTool::refreshRevolveHatches(ctx, m_scene, parts);
    if (stack) stack->endMacro();
}

void ChamferTool::executeChamfer(CadItem *item1, CadItem *item2,
                                 const QPointF &p1, const QPointF &p2, bool trimLines) {
    const MyEntity *e1 = item1->getEntityData();
    const MyEntity *e2 = item2->getEntityData();

    if (e1->type() == EntityType::Line && e2->type() == EntityType::Line) {
        const MyLine *l1 = static_cast<const MyLine *>(e1);
        const MyLine *l2 = static_cast<const MyLine *>(e2);

        std::vector<MyVector> inters = MyMath::intersectLineLineInfinite(*l1, *l2);
        if (inters.empty())
            return;

        MyVector P = inters[0];

        MyVector v1 = (l1->end - l1->start).normalized();
        MyVector v2 = (l2->end - l2->start).normalized();

        MyVector clickDir1 = MyVector(p1) - P;
        MyVector d1 = (MyMath::dotProduct(clickDir1, v1) >= 0) ? v1 : MyVector(-v1.x, -v1.y);

        MyVector clickDir2 = MyVector(p2) - P;
        MyVector d2 = (MyMath::dotProduct(clickDir2, v2) >= 0) ? v2 : MyVector(-v2.x, -v2.y);

        MyVector T1 = P + d1 * m_dist1;
        MyVector T2 = P + d2 * m_dist2;

        QUndoStack *stack = m_appContext->undoStack();
        if (stack)
            stack->beginMacro("Chamfer");
        ViewEditScope edits(m_appContext, m_scene, QList<QGraphicsItem *>() << item1 << item2);   // 자동으로 그린 선이면 기억 (2026-12-29)

        bool isFirstEnd1 = (MyMath::dotProduct(l1->start - P, d1) < MyMath::dotProduct(l1->end - P, d1));
        QPointF oldPos1 = isFirstEnd1 ? l1->start.toPointF() : l1->end.toPointF();

        bool isFirstEnd2 = (MyMath::dotProduct(l2->start - P, d2) < MyMath::dotProduct(l2->end - P, d2));
        QPointF oldPos2 = isFirstEnd2 ? l2->start.toPointF() : l2->end.toPointF();

        // trimLines가 true일 때만 기존 선을 자르거나 연장합니다.
        if (trimLines) {
            if (stack) {
                stack->push(new ExtendEntityCommand(item1, oldPos1, T1.toPointF(), isFirstEnd1));
                stack->push(new ExtendEntityCommand(item2, oldPos2, T2.toPointF(), isFirstEnd2));
            } else {
                item1->updateEndpoint(T1.toPointF(), isFirstEnd1);
                item2->updateEndpoint(T2.toPointF(), isFirstEnd2);
            }
        }

        // 모따기 선(Chamfer Line)은 trim 여부와 관계없이 생성합니다.
        auto line = m_appContext->entityFactory()->createLine(QLineF(T1.toPointF(), T2.toPointF()), item1->pen());
        if (line) {
            if (CadItem *ci = dynamic_cast<CadItem *>(line)) {
                ci->setLayerName(item1->layerName());
                QGraphicsItem *layerFolder = m_scene->getLayerRoot(item1->layerName());
                ci->setParentItem(layerFolder);
                if (ci->scene() == m_scene) m_scene->removeItem(ci);

                if (stack) stack->push(new AddEntityCommand(m_scene, ci));
                else m_scene->addItem(ci);
            }
        }

        edits.commit();
        if (stack) stack->endMacro();

        item1->setGripsEnabled(true);
        item1->setSelected(false);
        item2->setGripsEnabled(true);
        item2->setSelected(false);
        clearHoverPreview();
    }
}

void ChamferTool::updateHoverPreview(const QPointF &pos) {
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

    if (e1->type() == EntityType::Line && e2->type() == EntityType::Line) {
        const MyLine *l1 = static_cast<const MyLine *>(e1);
        const MyLine *l2 = static_cast<const MyLine *>(e2);

        std::vector<MyVector> inters = MyMath::intersectLineLineInfinite(*l1, *l2);
        if (inters.empty()) return;

        MyVector P = inters[0];
        MyVector v1 = (l1->end - l1->start).normalized();
        MyVector v2 = (l2->end - l2->start).normalized();

        MyVector clickDir1 = MyVector(m_firstPickPos) - P;
        MyVector d1 = (MyMath::dotProduct(clickDir1, v1) >= 0) ? v1 : MyVector(-v1.x, -v1.y);

        MyVector clickDir2 = MyVector(pos) - P;
        MyVector d2 = (MyMath::dotProduct(clickDir2, v2) >= 0) ? v2 : MyVector(-v2.x, -v2.y);

        MyVector T1 = P + d1 * m_dist1;
        MyVector T2 = P + d2 * m_dist2;

        QPainterPath path;
        path.moveTo(T1.toPointF());
        path.lineTo(T2.toPointF());
        m_scene->setGhostPath(path, true);
    }
}

void ChamferTool::acceptDefaultDistance() {
    if (m_currentState == State_WaitingForDist1) {
        s_lastDist1 = m_dist1;
        m_currentState = State_WaitingForDist2;
        updatePrompt();
    } else if (m_currentState == State_WaitingForDist2) {
        s_lastDist2 = m_dist2;
        m_currentState = State_WaitingForFirst;
        updatePrompt();
    }
}

void ChamferTool::clearHoverPreview() {
    if (m_scene) {
        m_scene->setGhostPath(QPainterPath(), false);
    }
}


// 고른 객체가 실행 취소로 사라지면 처음부터 다시 고르게 한다 (지워질 객체를 붙들지 않음)
void ChamferTool::onUndoApplied() {
    if (!m_firstItem || m_firstItem->scene())
        return;
    m_firstItem->setGripsEnabled(true);
    m_firstItem = nullptr;
    m_currentState = State_WaitingForFirst;
    clearHoverPreview();
    updatePrompt();
}
