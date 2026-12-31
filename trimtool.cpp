#include "trimtool.h"
#include "viewedits.h"
#include "appcontext.h"
#include "cadcommands.h"
#include "caditem.h"
#include "commanddock.h"
#include "entityfactory.h"
#include "gripitem.h"
#include "lineitem.h"
#include "multilinedata.h"
#include "myarc.h"
#include "mycircle.h"
#include "myellipse.h"
#include "mygraphicsscene.h"
#include "myline.h"
#include "mymath.h"
#include "mypolyline.h"
#include "myspline.h"
#include <QGraphicsItem>
#include <QKeyEvent>
#include <algorithm>
#include <utility> // std::pair 사용을 위해 추가
#include <cmath>

namespace {
const double kEllTwoPi = 6.283185307179586;

double ellWrap(double t) {
    t = std::fmod(t, kEllTwoPi);
    if (t < 0.0)
        t += kEllTwoPi;
    return t;
}

// [타원 트림] 매개 범위: 전체 타원은 첫 교점에서 한 바퀴(원 트림과 같은 방식), 타원호는 자기 시작~끝
void ellipseRange(const MyEllipse *e, const std::vector<MyVector> &inters, double &start, double &span) {
    if (e->isFull()) {
        start = inters.empty() ? 0.0 : ellWrap(e->paramAt(inters[0]));
        span = kEllTwoPi;
    } else {
        start = e->startParam;
        span = e->span();
    }
}

// 점 p 의 정규화 위치 (0 = start, 1 = start + span). 호 밖이면 가까운 끝(0 또는 1)
double ellipseT(const MyEllipse *e, double start, double span, const MyVector &p) {
    if (span < 1.0e-12)
        return 0.0;
    const double rel = ellWrap(e->paramAt(p) - start);
    if (rel <= span + 1.0e-9)
        return std::min(1.0, rel / span);
    // 호 밖: 끝까지 거리 vs 시작까지 거리
    return (rel - span) < (kEllTwoPi - rel) ? 1.0 : 0.0;
}

// 매개 a0 ~ a1 구간의 타원 경로 (미리보기)
QPainterPath ellipsePath(const MyEllipse *e, double a0, double a1) {
    QPainterPath path;
    const int n = std::max(8, int(std::ceil(180.0 * (a1 - a0) / kEllTwoPi)));
    for (int i = 0; i <= n; ++i) {
        const MyVector p = e->pointAt(a0 + (a1 - a0) * double(i) / double(n));
        if (i == 0)
            path.moveTo(p.toPointF());
        else
            path.lineTo(p.toPointF());
    }
    return path;
}

// ── [폴리라인 트림] bulge(호) 구간을 그대로 살리는 도우미 ──────────────────
//   폴리라인 위치 t(0~1) = (구간 번호 + 구간 안 비율) / 구간 수.
//   호 구간의 비율은 각도 비율(MyPolyline::segmentPoint 와 같음).
//   닫힌 폴리라인은 t2 가 1 을 넘어도 됨(이음매를 지나 처음 구간으로 이어짐).

// 호의 일부(비율 frac)만 남길 때의 bulge: θ' = θ·frac, b' = tan(θ'/4) = tan(atan(b)·frac)
double subBulge(double b, double frac) {
    if (std::fabs(b) < 1e-12)
        return 0.0;
    return std::tan(std::atan(b) * frac);
}

// 점 pt 의 폴리라인 위치 t (가장 가까운 구간 기준)
double polylineParam(const MyPolyline *pl, const MyVector &pt) {
    const size_t n = pl->segmentCount();
    if (n == 0)
        return 0.0;
    double best = 1e300, bestT = 0.0;
    for (size_t i = 0; i < n; ++i) {
        double d = 0.0;
        const double f = pl->segmentProject(i, pt, d);
        if (d < best - 1e-9) {
            best = d;
            bestT = (double(i) + f) / double(n);
        }
    }
    return bestT;
}

// t1 ~ t2 구간을 새 폴리라인 꼭짓점·bulge 로 뽑는다 (bulges[k] = k → k+1 구간)
void extractPolyline(const MyPolyline *pl, double t1, double t2,
                     std::vector<MyVector> &verts, std::vector<double> &bulges) {
    verts.clear();
    bulges.clear();
    const size_t n = pl->segmentCount();
    if (n == 0 || t2 <= t1)
        return;
    const double p1 = t1 * double(n);
    const double p2 = t2 * double(n);
    const double eps = 1e-9;

    long i = long(std::floor(p1 + eps));
    double f1 = p1 - double(i);
    if (f1 < 0.0) f1 = 0.0;
    // 열린 폴리라인 끝을 넘지 않게
    if (!pl->isClosed && i >= long(n)) {
        i = long(n) - 1;
        f1 = 1.0;
    }
    verts.push_back(pl->segmentPoint(size_t(i), f1));

    // 구간을 하나씩 걸어가며 꼭짓점을 쌓는다 (안전장치: 최대 2바퀴)
    for (long guard = 0; guard < long(2 * n + 2); ++guard) {
        const size_t seg = size_t(i % long(n));
        const double b = pl->segmentBulge(seg);
        const double segEnd = double(i + 1);
        if (p2 <= segEnd + eps) {
            // 이 구간 안에서 끝남
            const double f2 = std::min(1.0, p2 - double(i));
            if (f2 - f1 > eps) {
                bulges.push_back(subBulge(b, f2 - f1));
                verts.push_back(pl->segmentPoint(seg, f2));
            }
            break;
        }
        // 구간 끝까지 쓰고 다음 구간으로
        if (1.0 - f1 > eps) {
            bulges.push_back(subBulge(b, 1.0 - f1));
            verts.push_back(pl->segmentPoint(seg, 1.0));
        }
        ++i;
        f1 = 0.0;
        if (!pl->isClosed && i >= long(n))
            break;
    }
    bulges.push_back(0.0);   // 마지막 꼭짓점 (열린 폴리라인이라 다음 구간 없음)
}

// 꼭짓점·bulge → 미리보기 경로 (호는 짧은 직선으로 근사)
QPainterPath polylinePiecePath(const std::vector<MyVector> &verts, const std::vector<double> &bulges) {
    QPainterPath path;
    if (verts.empty())
        return path;
    path.moveTo(verts[0].toPointF());
    for (size_t k = 0; k + 1 < verts.size(); ++k) {
        MyVector c;
        double r = 0.0, a0 = 0.0, sw = 0.0;
        const double b = (k < bulges.size()) ? bulges[k] : 0.0;
        if (MyPolyline::bulgeArc(verts[k], verts[k + 1], b, c, r, a0, sw)) {
            const int steps = std::max(4, int(std::ceil(std::fabs(sw) * 180.0 / 3.14159265358979 / 5.0)));
            for (int s = 1; s <= steps; ++s) {
                const double a = a0 + sw * double(s) / double(steps);
                path.lineTo(QPointF(c.x + r * std::cos(a), c.y + r * std::sin(a)));
            }
        } else {
            path.lineTo(verts[k + 1].toPointF());
        }
    }
    return path;
}
} // namespace

TrimTool::TrimTool(QObject *parent)
    : AbstractTool(parent), m_currentState(State_SelectingCuttingEdges),
    m_isBoxSelecting(false), m_selectAllMode(false), m_isFenceSelecting(false) {}

TrimTool::~TrimTool() { clearOverlay(); }

void TrimTool::activate(MyGraphicsScene *scene) {
    if (m_scene == scene)
        return;
    AbstractTool::activate(scene);
    m_currentState = State_SelectingCuttingEdges;
    m_cuttingEdges.clear();
    m_replacedEdges.clear();
    m_selectAllMode = false;
    m_isBoxSelecting = false;
    m_isFenceSelecting = false;
    hideGripsOfSelectedItems();

    IAppContext *ctx = getContext();
    if (ctx && ctx->commandDock()) {
        ctx->commandDock()->setToolActive(true);
        ctx->commandDock()->logMessage("TRIM", CommandDock::Command);
    }
    updatePrompt();
}

void TrimTool::deactivate() {
    clearOverlay();
    m_isBoxSelecting = false;
    m_isFenceSelecting = false;

    if (m_scene) {
        for (size_t i = 0; i < m_cuttingEdges.size(); ++i) {
            if (m_cuttingEdges[i])
                m_cuttingEdges[i]->setSelected(false);
        }
        m_scene->clearSelection();
    }
    m_cuttingEdges.clear();
    m_replacedEdges.clear();
    AbstractTool::deactivate();
}

void TrimTool::updatePrompt() {
    if (!m_appContext)
        return;
    auto dock = m_appContext->commandDock();
    if (!dock)
        return;

    if (m_currentState == State_SelectingCuttingEdges ) {
        dock->showInteractivePrompt(tr("절단면 객체를 선택 하세요 ( 엔터시 모든 객체가 절단면으로 선택 ):"), {});
    } else {
        dock->showInteractivePrompt(tr("절단될 객체를 선택 하세요 <종료: 엔터,스페이스> :"), {});
    }
}

void TrimTool::mousePress(QPointF pos, Qt::MouseButton button) {
    if (m_currentState == State_SelectingCuttingEdges) {
        m_appContext->commandDock()->showInteractivePrompt(tr("절단면 객체를 선택 하세요 < 선택 종료: 엔터, 스페이스> :"), {});
        handleSelectionPress(pos, button);
    } else {
        if (button == Qt::RightButton) {
            if (m_isFenceSelecting) {
                m_isFenceSelecting = false;
                clearHoverPreview();
            } else {
                emit toolFinished();
            }
            return;
        }

        if (button != Qt::LeftButton)
            return;

        if (!m_isFenceSelecting) {
            QGraphicsItem *item = itemAtPos(pos);
            CadItem *cadItem = dynamic_cast<CadItem *>(item);
            if (cadItem) {
                clearHoverPreview();
                tryTrim(cadItem, pos);
            } else {
                m_appContext->commandDock()->showInteractivePrompt(tr("가상선택선(종료:우클릭):"), {});
                m_isFenceSelecting = true;
                m_lastFencePoint = pos;
                clearHoverPreview();
            }
        } else {
            processFenceSegment(m_lastFencePoint, pos);
            m_lastFencePoint = pos;
        }
    }
}

void TrimTool::mouseMove(QPointF pos) {
    if (m_isBoxSelecting) {
        handleSelectionMove(pos);
    } else if (m_currentState == State_SelectingTrimSegment) {
        if (m_isFenceSelecting) {
            QPainterPath path;
            path.moveTo(m_lastFencePoint);
            path.lineTo(pos);
            if (m_scene) {
                m_scene->setGhostPath(path, true);
            }
        } else {
            updateHoverPreview(pos);
        }
    }
}

void TrimTool::mouseRelease(QPointF pos, Qt::MouseButton button) {
    Q_UNUSED(pos);
    Q_UNUSED(button);
}

void TrimTool::clearOverlay() {
    if (m_scene) {
        m_scene->clearOverlay();
    }
}

void TrimTool::handleSelectionPress(QPointF pos, Qt::MouseButton button) {
    if (!m_scene || button != Qt::LeftButton)
        return;

    if (!m_isBoxSelecting) {
        QGraphicsItem *item = itemAtPos(pos);
        CadItem *cadItem = dynamic_cast<CadItem *>(item);

        if (cadItem) {
            auto it = std::find(m_cuttingEdges.begin(), m_cuttingEdges.end(), cadItem);
            if (it == m_cuttingEdges.end()) {
                m_cuttingEdges.push_back(cadItem);
                cadItem->setSelected(true);
                hideGripsOfSelectedItems();
            } else {
                m_cuttingEdges.erase(it);
                cadItem->setSelected(false);
            }
        } else {
            m_isBoxSelecting = true;
            m_firstCorner = pos;
            clearOverlay();
        }
    } else {
        processBoxSelection(pos);
    }
}

void TrimTool::handleSelectionMove(QPointF pos) {
    if (!m_isBoxSelecting || !m_scene)
        return;

    bool isCrossing = (pos.x() < m_firstCorner.x());
    MyGraphicsScene::SelectionMode mode = isCrossing
                                              ? MyGraphicsScene::Mode_Crossing
                                              : MyGraphicsScene::Mode_Window;
    m_scene->setSelectionRect(m_firstCorner, pos, mode);
}

void TrimTool::processBoxSelection(QPointF p2) {
    m_isBoxSelecting = false;
    clearOverlay();
    if (!m_scene) return;

    bool isWindow = (p2.x() > m_firstCorner.x());
    QList<CadItem *> topItems = isWindow
                                    ? collectItemsInWindowRect(m_firstCorner, p2)
                                    : collectItemsInCrossingRect(m_firstCorner, p2);

    for (int i = 0; i < topItems.size(); ++i) {
        CadItem *ci = topItems[i];
        auto it = std::find(m_cuttingEdges.begin(), m_cuttingEdges.end(), ci);
        if (it == m_cuttingEdges.end()) {
            m_cuttingEdges.push_back(ci);
            ci->setSelected(true);
        }
    }
    hideGripsOfSelectedItems();
}

void TrimTool::processFenceSegment(const QPointF &p1, const QPointF &p2) {
    if (!m_scene) return;
    MyLine fenceLine((MyVector(p1)), MyVector(p2));

    bool trimmedAny = false;
    do {
        trimmedAny = false;
        QList<QGraphicsItem *> items = m_scene->items();

        for (int i = 0; i < items.size(); ++i) {
            CadItem *cadItem = dynamic_cast<CadItem *>(items[i]);
            if (!cadItem) continue;

            const MyEntity *entity = cadItem->getEntityData();
            if (!entity) continue;

            std::vector<MyVector> intersections = entity->intersect(&fenceLine);
            if (!intersections.empty()) {
                bool trimmedThisItem = false;

                for (size_t k = 0; k < intersections.size(); ++k) {
                    if (tryTrim(cadItem, intersections[k].toPointF())) {
                        trimmedThisItem = true;
                        break;
                    }
                }

                if (trimmedThisItem) {
                    trimmedAny = true;
                    break;
                }
            }
        }
    } while (trimmedAny);
}

void TrimTool::updateHoverPreview(const QPointF &pos) {
    if (!m_scene)
        return;

    QGraphicsItem *item = itemAtPos(pos);
    CadItem *cadItem = dynamic_cast<CadItem *>(item);

    if (!cadItem) {
        clearHoverPreview();
        return;
    }

    std::vector<MyVector> intersections = findAllIntersections(cadItem);
    if (intersections.empty()) {
        clearHoverPreview();
        return;
    }

    const MyEntity *entity = cadItem->getEntityData();
    if (!entity)
        return;

    MyVector center;
    double radius = 0.0;
    auto getParamFunc = [&](const MyVector &pt) -> double {
        return getParam(entity, pt);
    };

    std::vector<double> params;
    double clickT = 0.0;
    double targetStartAngle = 0;
    double targetSpanAngle = 360;
    double eStart = 0.0, eSpan = 0.0;   // [타원] 매개 범위 (라디안)

    if (entity->type() == EntityType::Ellipse) {
        const MyEllipse *e = static_cast<const MyEllipse *>(entity);
        ellipseRange(e, intersections, eStart, eSpan);
        params.push_back(0.0);
        params.push_back(1.0);
        for (size_t i = 0; i < intersections.size(); ++i) {
            const double t = ellipseT(e, eStart, eSpan, intersections[i]);
            if (t > 0.001 && t < 0.999)
                params.push_back(t);
        }
        clickT = ellipseT(e, eStart, eSpan, e->getNearestPoint(MyVector(pos)));
    } else if (entity->type() == EntityType::Circle && !intersections.empty()) {
        const MyCircle *c = static_cast<const MyCircle *>(entity);
        center = c->center;
        radius = c->radius;
        double baseAngle = MyMath::rad2deg(std::atan2(
            intersections[0].y - center.y, intersections[0].x - center.x));
        targetStartAngle = MyMath::normalizeAngle(baseAngle);
        targetSpanAngle = 360.0;

        params.push_back(0.0);
        params.push_back(1.0);
        for (size_t i = 0; i < intersections.size(); ++i) {
            const auto &pt = intersections[i];
            double ang =
                MyMath::rad2deg(std::atan2(pt.y - center.y, pt.x - center.x));
            double t = MyMath::normalizeAngle(ang - targetStartAngle) / 360.0;
            if (t > 0.001 && t < 0.999)
                params.push_back(t);
        }
        clickT =
            MyMath::normalizeAngle(MyMath::rad2deg(std::atan2(pos.y() - center.y,
                                                              pos.x() - center.x)) -
                                   targetStartAngle) /
            360.0;
    } else {
        params.push_back(0.0);
        params.push_back(1.0);
        for (size_t i = 0; i < intersections.size(); ++i) {
            double t = getParamFunc(intersections[i]);
            if (t > 0.001 && t < 0.999)
                params.push_back(t);
        }
        clickT = getParamFunc(MyVector(pos));

        if (entity->type() == EntityType::Arc) {
            const MyArc *a = static_cast<const MyArc *>(entity);
            center = a->center;
            radius = a->radius;
            targetStartAngle = a->startAngle;
            targetSpanAngle = a->spanAngle;
        } else if (entity->type() == EntityType::Circle) {
            const MyCircle *c = static_cast<const MyCircle *>(entity);
            center = c->center;
            radius = c->radius;
            targetStartAngle = 0;
            targetSpanAngle = 360;
        }
    }

    std::sort(params.begin(), params.end());
    params.erase(
        std::unique(params.begin(), params.end(),
                    [](double a, double b) { return std::abs(a - b) < 0.001; }),
        params.end());

    if (params.size() < 3) {
        clearHoverPreview();
        return;
    }

    int idx = -1;
    for (size_t i = 0; i < params.size() - 1; ++i) {
        if (clickT >= params[i] && clickT <= params[i + 1]) {
            idx = i;
            break;
        }
    }

    if (idx == -1) {
        clearHoverPreview();
        return;
    }

    QPainterPath path;
    double t1 = params[idx];
    double t2 = params[idx + 1];

    // [닫힌 폴리라인] 위치 0/1 은 실제 끊긴 곳이 아닌 이음매 → 첫·끝 구간은 이어진 한 조각
    //   교점이 하나뿐이면 잘라낼 조각이 없다 (AutoCAD 와 같음)
    if (entity->type() == EntityType::Polyline &&
        static_cast<const MyPolyline *>(entity)->isClosed) {
        if (params.size() < 4) {
            clearHoverPreview();
            return;
        }
        const int last = int(params.size()) - 2;
        if (idx == 0 || idx == last) {
            t1 = params[last];
            t2 = 1.0 + params[1];
        }
    }

    if (entity->type() == EntityType::Line) {
        const MyLine *line = static_cast<const MyLine *>(entity);
        MyVector p1 = line->start + (line->end - line->start) * t1;
        MyVector p2 = line->start + (line->end - line->start) * t2;
        path.moveTo(p1.toPointF());
        path.lineTo(p2.toPointF());
    } else if (entity->type() == EntityType::Arc ||
               entity->type() == EntityType::Circle) {
        double s = targetStartAngle + targetSpanAngle * t1;
        double sp = targetSpanAngle * (t2 - t1);
        QRectF rect(center.x - radius, center.y - radius, radius * 2, radius * 2);
        path.arcMoveTo(rect, -s);
        path.arcTo(rect, -s, -sp);
    } else if (entity->type() == EntityType::Ellipse) {
        path = ellipsePath(static_cast<const MyEllipse *>(entity), eStart + eSpan * t1, eStart + eSpan * t2);
    } else if (entity->type() == EntityType::Polyline) {
        // bulge(호) 구간을 살린 잘릴 조각 미리보기
        const MyPolyline *pline = static_cast<const MyPolyline *>(entity);
        std::vector<MyVector> pv;
        std::vector<double> pb;
        extractPolyline(pline, t1, t2, pv, pb);
        path = polylinePiecePath(pv, pb);
    } else if (entity->type() == EntityType::Spline) {
        const MySpline *spline = static_cast<const MySpline *>(entity);
        std::vector<MyVector> pts = MyMath::approximateSpline(*spline);
        if (pts.size() >= 2) {
            int n = (int)pts.size() - 1;
            double p1 = t1 * n;
            double p2 = t2 * n;

            int idx1 = std::floor(p1 + 0.0001);
            if (idx1 >= n) idx1 = n - 1;
            double localT1 = p1 - idx1;
            MyVector startPt = pts[idx1] + (pts[idx1 + 1] - pts[idx1]) * localT1;
            path.moveTo(startPt.toPointF());

            for (int i = idx1 + 1; i <= std::floor(p2 - 0.0001); ++i) {
                path.lineTo(pts[i].toPointF());
            }

            int idx2 = std::floor(p2 - 0.0001);
            if (idx2 >= n) idx2 = n - 1;
            double localT2 = p2 - idx2;
            MyVector endPt = pts[idx2] + (pts[idx2 + 1] - pts[idx2]) * localT2;
            path.lineTo(endPt.toPointF());
        }
    }

    updateGhostPreview(path, cadItem->layerName());
}

void TrimTool::clearHoverPreview() {
    if (m_scene) {
        m_scene->setGhostPath(QPainterPath(), false);
    }
}

bool TrimTool::processCommand(const QString &command) {
    if (command.isEmpty() && m_currentState == State_SelectingCuttingEdges) {
        if (m_cuttingEdges.empty()) {
            m_selectAllMode = true;
        }
        m_currentState = State_SelectingTrimSegment;
        updatePrompt();
        return true;
    }
    return false;
}

void TrimTool::keyPress(QKeyEvent *event) {
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter ||
        event->key() == Qt::Key_Space) {
        if (m_currentState == State_SelectingCuttingEdges) {
            if (m_cuttingEdges.empty()) {
                m_selectAllMode = true;
            }
            m_currentState = State_SelectingTrimSegment;
            updatePrompt();
        } else {
            if (m_isFenceSelecting) {
                m_isFenceSelecting = false;
                clearHoverPreview();
            } else {
                emit toolFinished();
            }
        }
    } else if (event->key() == Qt::Key_Escape) {
        if (m_isFenceSelecting) {
            m_isFenceSelecting = false;
            clearHoverPreview();
        } else {
            emit toolFinished();
        }
    } else {
        AbstractTool::keyPress(event);
    }
}

std::vector<MyVector> TrimTool::findAllIntersections(CadItem *targetItem) {
    std::vector<MyVector> intersections;
    const MyEntity *targetEntity = targetItem->getEntityData();
    if (!targetEntity)
        return intersections;

    std::vector<CadItem *> edges;
    if (m_selectAllMode) {
        QList<QGraphicsItem *> items = m_scene->items();
        for (int i = 0; i < items.size(); ++i) {
            CadItem *ci = dynamic_cast<CadItem *>(items[i]);
            if (ci && ci != targetItem && ci->scene() != nullptr)
                edges.push_back(ci);
        }
    } else {
        for (size_t i = 0; i < m_cuttingEdges.size(); ++i) {
            CadItem *edge = m_cuttingEdges[i];
            if (edge && edge != targetItem && edge->scene() != nullptr)
                edges.push_back(edge);
        }
    }

    for (size_t i = 0; i < edges.size(); ++i) {
        CadItem *edgeItem = edges[i];
        const MyEntity *edgeEntity = edgeItem->getEntityData();
        if (!edgeEntity)
            continue;

        std::vector<MyVector> pts = targetEntity->intersect(edgeEntity);
        for (size_t j = 0; j < pts.size(); ++j) {
            const auto &pt = pts[j];
            bool exists = false;
            for (size_t k = 0; k < intersections.size(); ++k) {
                if (pt.distanceTo(intersections[k]) < 0.001) {
                    exists = true;
                    break;
                }
            }
            if (!exists)
                intersections.push_back(pt);
        }
    }

    return intersections;
}

bool TrimTool::tryTrim(CadItem *targetItem, const QPointF &clickPos) {
    std::vector<MyVector> intersections = findAllIntersections(targetItem);
    if (intersections.empty())
        return false;

    bool result = executeTrim(targetItem, intersections, clickPos);
    updatePrompt();
    return result;
}

bool TrimTool::executeTrim(CadItem *targetItem,
                           const std::vector<MyVector> &intersections,
                           const QPointF &clickPos) {
    const MyEntity *targetEntity = targetItem->getEntityData();
    if (!targetEntity)
        return false;

    std::vector<double> params;
    MyVector clickVec(clickPos.x(), clickPos.y());
    double clickT = -1.0;
    double targetStartAngle = 0;
    double targetSpanAngle = 360;
    double eStart = 0.0, eSpan = 0.0;   // [타원] 매개 범위 (라디안)

    if (targetEntity->type() == EntityType::Ellipse) {
        const MyEllipse *e = static_cast<const MyEllipse *>(targetEntity);
        ellipseRange(e, intersections, eStart, eSpan);
        params.push_back(0.0);
        params.push_back(1.0);
        for (size_t i = 0; i < intersections.size(); ++i) {
            const double t = ellipseT(e, eStart, eSpan, intersections[i]);
            if (t > 0.001 && t < 0.999)
                params.push_back(t);
        }
        clickT = ellipseT(e, eStart, eSpan, e->getNearestPoint(clickVec));
    } else if (targetEntity->type() == EntityType::Circle && !intersections.empty()) {
        const MyCircle *c = static_cast<const MyCircle *>(targetEntity);
        double baseAngle = MyMath::rad2deg(std::atan2(
            intersections[0].y - c->center.y, intersections[0].x - c->center.x));
        targetStartAngle = MyMath::normalizeAngle(baseAngle);
        targetSpanAngle = 360.0;

        params.push_back(0.0);
        params.push_back(1.0);
        for (size_t i = 0; i < intersections.size(); ++i) {
            const auto &pt = intersections[i];
            double ang =
                MyMath::rad2deg(std::atan2(pt.y - c->center.y, pt.x - c->center.x));
            double t = MyMath::normalizeAngle(ang - targetStartAngle) / 360.0;
            if (t > 0.001 && t < 0.999)
                params.push_back(t);
        }
        clickT = MyMath::normalizeAngle(
                     MyMath::rad2deg(std::atan2(clickPos.y() - c->center.y,
                                                clickPos.x() - c->center.x)) -
                     targetStartAngle) /
                 360.0;
    } else {
        params.push_back(0.0);
        params.push_back(1.0);
        auto getParamFunc = [&](const MyVector &pt) -> double {
            return getParam(targetEntity, pt);
        };
        for (size_t i = 0; i < intersections.size(); ++i) {
            double t = getParamFunc(intersections[i]);
            if (t > 0.001 && t < 0.999)
                params.push_back(t);
        }
        clickT = getParamFunc(clickVec);

        if (targetEntity->type() == EntityType::Arc) {
            const MyArc *a = static_cast<const MyArc *>(targetEntity);
            targetStartAngle = a->startAngle;
            targetSpanAngle = a->spanAngle;
        } else if (targetEntity->type() == EntityType::Circle) {
            targetStartAngle = 0;
            targetSpanAngle = 360;
        }
    }

    std::sort(params.begin(), params.end());
    params.erase(
        std::unique(params.begin(), params.end(),
                    [](double a, double b) { return std::abs(a - b) < 0.001; }),
        params.end());

    if (params.size() < 3)
        return false;

    int clickIdx = -1;
    for (size_t i = 0; i < params.size() - 1; ++i) {
        if (clickT >= params[i] && clickT <= params[i + 1]) {
            clickIdx = i;
            break;
        }
    }

    if (clickIdx == -1)
        return false;

    // [닫힌 폴리라인] 위치 0/1 은 이음매일 뿐 → 첫 구간과 끝 구간은 한 조각.
    //   교점이 하나뿐이면 자를 수 없고, 이음매 쪽 조각을 누르면 첫·끝 구간을 함께 지운다.
    const bool closedPolyline = targetEntity->type() == EntityType::Polyline &&
                                static_cast<const MyPolyline *>(targetEntity)->isClosed;
    const int lastIdx = static_cast<int>(params.size()) - 2;
    if (closedPolyline && params.size() < 4)
        return false;
    const bool removeSeamPiece = closedPolyline && (clickIdx == 0 || clickIdx == lastIdx);

    // =========================================================================
    // [핵심 해결 로직] 객체 파편화(Fragmentation) 방지를 위한 인접 구간 병합
    // =========================================================================

    // 1. 클릭된 구간(삭제 대상)을 제외한 나머지 유효한 구간(Spans)을 수집합니다.
    std::vector<std::pair<double, double>> validSpans;
    for (size_t i = 0; i < params.size() - 1; ++i) {
        if (static_cast<int>(i) == clickIdx)
            continue;
        if (removeSeamPiece && (static_cast<int>(i) == 0 || static_cast<int>(i) == lastIdx))
            continue;   // 이음매를 가로지르는 조각의 나머지 절반
        validSpans.push_back({params[i], params[i + 1]});
    }

    // 2. 인접한(연속된) 구간들을 하나로 합칩니다.
    // 이전에는 모든 구간을 개별적인 객체로 나누어 생성했기 때문에 트림 시
    // 선이 여러 조각으로 깨졌고, 이후 교차점 검색 로직이 작동하지 않았습니다.
    std::vector<std::pair<double, double>> mergedSpans;
    if (!validSpans.empty()) {
        mergedSpans.push_back(validSpans[0]);
        for (size_t i = 1; i < validSpans.size(); ++i) {
            // 이전 구간의 끝(second)과 현재 구간의 시작(first)이 맞닿아 있다면 하나로 병합
            if (std::abs(mergedSpans.back().second - validSpans[i].first) < 0.001) {
                mergedSpans.back().second = validSpans[i].second;
            } else {
                mergedSpans.push_back(validSpans[i]);
            }
        }
    }
    // [타원] 전체 타원은 0 과 1 이 같은 점(첫 교점) — 마지막 구간과 첫 구간이 이어지면 한 호로 (1 을 넘어 이어 붙임)
    if (targetEntity->type() == EntityType::Ellipse &&
        static_cast<const MyEllipse *>(targetEntity)->isFull() && mergedSpans.size() > 1 &&
        mergedSpans.front().first < 0.001 && mergedSpans.back().second > 0.999) {
        mergedSpans.back().second = 1.0 + mergedSpans.front().second;
        mergedSpans.erase(mergedSpans.begin());
    }
    // [닫힌 폴리라인] 남은 조각이 이음매(0 = 1)를 지나면 한 폴리라인으로 (1 을 넘어 이어 붙임)
    if (closedPolyline && mergedSpans.size() > 1 &&
        mergedSpans.front().first < 0.001 && mergedSpans.back().second > 0.999) {
        mergedSpans.back().second = 1.0 + mergedSpans.front().second;
        mergedSpans.erase(mergedSpans.begin());
    }

    auto factory = m_appContext->entityFactory();
    auto curPen = targetItem->pen();

    QUndoStack *undoStack = (m_appContext) ? m_appContext->undoStack() : nullptr;
    // 자동으로 그린 투상도·정면 선이면 자른 구간을 기억해 다시 그려도 유지 (2026-12-29)
    ViewEditScope edits(m_appContext, m_scene, QList<QGraphicsItem *>() << targetItem);
    if (undoStack) {
        undoStack->beginMacro(tr("Trim"));
        undoStack->push(new RemoveEntityCommand(m_scene, targetItem));
    }

    std::vector<CadItem*> newlyCreatedItems;

    // 병합된(mergedSpans) 온전한 구간 데이터를 기반으로 새 객체를 생성합니다.
    for (size_t i = 0; i < mergedSpans.size(); ++i) {
        double t1 = mergedSpans[i].first;
        double t2 = mergedSpans[i].second;

        QGraphicsItem *newItem = nullptr;
        if (targetEntity->type() == EntityType::Line) {
            const MyLine *line = static_cast<const MyLine *>(targetEntity);
            MyVector p1 = line->start + (line->end - line->start) * t1;
            MyVector p2 = line->start + (line->end - line->start) * t2;
            newItem =
                factory->createLine(QLineF(p1.toPointF(), p2.toPointF()), curPen);
        } else if (targetEntity->type() == EntityType::Arc ||
                   targetEntity->type() == EntityType::Circle) {
            MyVector center;
            double radius;
            if (targetEntity->type() == EntityType::Circle) {
                center = static_cast<const MyCircle *>(targetEntity)->center;
                radius = static_cast<const MyCircle *>(targetEntity)->radius;
            } else {
                center = static_cast<const MyArc *>(targetEntity)->center;
                radius = static_cast<const MyArc *>(targetEntity)->radius;
            }
            double s = targetStartAngle + targetSpanAngle * t1;
            double sp = targetSpanAngle * (t2 - t1);
            newItem = factory->createArc(center.toPointF(), radius, s, sp, curPen);
        } else if (targetEntity->type() == EntityType::Ellipse) {
            // 남는 구간 = 같은 타원의 타원호 (중심·장축·비율 그대로, 매개 범위만)
            const MyEllipse *e = static_cast<const MyEllipse *>(targetEntity);
            const MyEllipse piece(e->center, e->majorAxis, e->ratio, eStart + eSpan * t1, eStart + eSpan * t2);
            newItem = factory->createEllipse(piece, curPen);
        } else if (targetEntity->type() == EntityType::Polyline) {
            // 남는 조각을 bulge(호)까지 그대로 살려 열린 폴리라인으로 만든다
            //   (예전에는 꼭짓점만 이어 R 호가 모따기 직선으로 바뀌었음)
            const MyPolyline *pline = static_cast<const MyPolyline *>(targetEntity);
            std::vector<MyVector> newVertices;
            std::vector<double> newBulges;
            extractPolyline(pline, t1, t2, newVertices, newBulges);
            if (newVertices.size() >= 2) {
                newItem = factory->createPolyline(newVertices, false, curPen, newBulges);
            }
        } else if (targetEntity->type() == EntityType::Spline) {
            const MySpline *spline = static_cast<const MySpline *>(targetEntity);
            std::vector<MyVector> pts = MyMath::approximateSpline(*spline);
            if (pts.size() >= 2) {
                int n = (int)pts.size() - 1;
                double p1 = t1 * n;
                double p2 = t2 * n;

                std::vector<MyVector> newVertices;
                int idx1 = std::floor(p1 + 0.0001);
                if (idx1 >= n) idx1 = n - 1;
                double localT1 = p1 - idx1;
                newVertices.push_back(pts[idx1] + (pts[idx1+1] - pts[idx1]) * localT1);

                for (int k = idx1 + 1; k <= std::floor(p2 - 0.0001); ++k) {
                    newVertices.push_back(pts[k]);
                }

                int idx2 = std::floor(p2 - 0.0001);
                if (idx2 >= n) idx2 = n - 1;
                double localT2 = p2 - idx2;
                MyVector vend = pts[idx2] + (pts[idx2+1] - pts[idx2]) * localT2;

                if (newVertices.empty() || newVertices.back().distanceTo(vend) > 0.001) {
                    newVertices.push_back(vend);
                }

                if (newVertices.size() >= 2) {
                    newItem = factory->createPolyline(newVertices, false, curPen);
                }
            }
        }

        if (newItem) {
            if (CadItem *ci = dynamic_cast<CadItem *>(newItem)) {
                ci->setLayerName(targetItem->layerName());
                ci->copyColorFrom(targetItem);
                // 트림 후 생성된 새 선분에 ML 태그 복원
                if (LineItem *newLi = dynamic_cast<LineItem *>(ci)) {
                    if (LineItem *origLi = dynamic_cast<LineItem *>(targetItem)) {
                        const QString gid = origLi->data(ML_DATA_GROUP_ID).toString();
                        if (!gid.isEmpty()) {
                            newLi->setData(ML_DATA_GROUP_ID, gid);
                            newLi->setData(ML_DATA_ROLE,     origLi->data(ML_DATA_ROLE));
                            const double sp = origLi->data(ML_DATA_SPACING).toDouble();
                            if (sp > 0.0) newLi->setData(ML_DATA_SPACING, sp);
                        }
                    }
                }
                if (undoStack) {
                    undoStack->push(new AddEntityCommand(m_scene, ci));
                } else {
                    m_scene->addItem(ci);
                    m_scene->reparentItemToLayer(ci, ci->layerName());
                }
                newlyCreatedItems.push_back(ci);
            }
        }
    }

    edits.commit();
    if (undoStack) {
        undoStack->endMacro();
    }

    auto it = std::find(m_cuttingEdges.begin(), m_cuttingEdges.end(), targetItem);
    if (it != m_cuttingEdges.end()) {
        m_cuttingEdges.erase(it);
        for (size_t i = 0; i < newlyCreatedItems.size(); ++i) {
            m_cuttingEdges.push_back(newlyCreatedItems[i]);
        }
        if (undoStack && !newlyCreatedItems.empty()) {
            ReplacedEdge r;
            r.original = targetItem;
            r.piece = newlyCreatedItems.front();
            m_replacedEdges.push_back(r);
        }
    }

    if (!undoStack) {
        m_scene->removeItem(targetItem);
        delete targetItem;
    }

    return true;
}

double TrimTool::getParam(const MyEntity *entity, const MyVector &pt) {
    if (entity->type() == EntityType::Line) {
        const MyLine *line = static_cast<const MyLine *>(entity);
        MyVector ab = line->end - line->start;
        MyVector ap = pt - line->start;
        double lenSq = MyMath::dotProduct(ab, ab);
        if (lenSq < 0.001)
            return 0.0;
        double t = MyMath::dotProduct(ap, ab) / lenSq;
        return std::max(0.0, std::min(1.0, t));
    } else if (entity->type() == EntityType::Arc ||
               entity->type() == EntityType::Circle) {
        MyVector center;
        double startAngle, spanAngle;
        if (entity->type() == EntityType::Circle) {
            const MyCircle *c = static_cast<const MyCircle *>(entity);
            center = c->center;
            startAngle = 0;
            spanAngle = 360;
        } else {
            const MyArc *a = static_cast<const MyArc *>(entity);
            center = a->center;
            startAngle = a->startAngle;
            spanAngle = a->spanAngle;
        }
        double ang = MyMath::normalizeAngle(
            MyMath::rad2deg(std::atan2(pt.y - center.y, pt.x - center.x)));

        double offset;
        if (spanAngle >= 0) {
            offset = MyMath::normalizeAngle(ang - startAngle);
        } else {
            offset = MyMath::normalizeAngle(startAngle - ang);
        }

        if (std::abs(spanAngle) < 0.001)
            return 0.0;
        return offset / std::abs(spanAngle);
    } else if (entity->type() == EntityType::Polyline) {
        // 가장 가까운 구간(호 구간은 각도 비율)으로 위치 계산
        //   (예전에는 직선 기준 + 거리 1.0 안의 첫 구간이라 호 위 점·클릭 점이 틀어졌음)
        return polylineParam(static_cast<const MyPolyline *>(entity), pt);
    } else if (entity->type() == EntityType::Spline) {
        const MySpline *spline = static_cast<const MySpline *>(entity);
        std::vector<MyVector> pts = MyMath::approximateSpline(*spline);
        if (pts.size() < 2) return 0.0;

        double minDist = 1e18;
        double bestParam = 0.0;
        int n = (int)pts.size() - 1;

        for (int i = 0; i < n; ++i) {
            MyLine seg(pts[i], pts[i+1]);
            MyVector nearest = MyMath::getNearestPointOnSegment(pt, seg);
            double d = nearest.distanceTo(pt);
            if (d < minDist) {
                minDist = d;
                MyVector ab = seg.end - seg.start;
                MyVector ap = nearest - seg.start;
                double lenSq = MyMath::dotProduct(ab, ab);
                double localT = (lenSq < 1e-9) ? 0.0 : MyMath::dotProduct(ap, ab) / lenSq;
                bestParam = (double(i) + std::max(0.0, std::min(1.0, localT))) / double(n);
            }
        }
        return bestParam;
    }
    return 0.0;
}

// 자르기를 취소하면 사라진 조각은 절단면에서 빼고, 되살아난 원래 객체를 절단면으로 되돌린다
void TrimTool::onUndoApplied() {
    dropRemovedItems(m_cuttingEdges);
    // 나중에 자른 것부터 되짚는다 (조각을 또 자른 경우 순서대로 되돌아옴)
    while (!m_replacedEdges.empty() && !m_replacedEdges.back().piece->scene()) {
        CadItem *original = m_replacedEdges.back().original;
        m_replacedEdges.pop_back();
        if (original->scene() &&
            std::find(m_cuttingEdges.begin(), m_cuttingEdges.end(), original) == m_cuttingEdges.end())
            m_cuttingEdges.push_back(original);
    }
    clearHoverPreview();
}
