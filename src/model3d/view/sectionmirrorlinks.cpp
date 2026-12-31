#include "sectionmirrorlinks.h"

#include <QPolygonF>
#include <QTransform>
#include <QtMath>

#include <algorithm>
#include <cmath>

namespace {

// 축 좌표의 한 꼭짓점
struct AxisVertex {
    double u = 0.0;   // 축 방향 위치
    double v = 0.0;   // 축에서 떨어진 거리 (부호 = 축의 어느 쪽)
};

// 축 좌표의 세로 변 (u 일정, v0 ~ v1) — 이미 단면 외형으로 그린 선
struct AxisEdge {
    double u = 0.0;
    double v0 = 0.0;
    double v1 = 0.0;
};

// 폴리곤 고리에서 꺾인 모서리 꼭짓점만 (호를 잘게 나눈 점·일직선 중간점·접선 이음은 뺌)
//   꺾임 각 > 10° 를 모서리로 본다
void collectCorners(const QPolygonF &ring, double tol, QList<AxisVertex> &out)
{
    QPolygonF g = ring;
    if (g.size() > 1 && QLineF(g.first(), g.last()).length() <= tol)
        g.removeLast();                                 // 닫힘점 중복 없음
    const int n = g.size();
    if (n < 3)
        return;
    const double minTurn = std::sin(qDegreesToRadians(10.0));
    for (int k = 0; k < n; ++k) {
        const QPointF a = g.at((k + n - 1) % n), b = g.at(k), c = g.at((k + 1) % n);
        const QPointF d1 = b - a, d2 = c - b;
        const double l1 = std::hypot(d1.x(), d1.y()), l2 = std::hypot(d2.x(), d2.y());
        if (l1 <= tol || l2 <= tol)
            continue;
        const double cr = (d1.x() * d2.y() - d1.y() * d2.x()) / (l1 * l2);
        const double dt = (d1.x() * d2.x() + d1.y() * d2.y()) / (l1 * l2);
        // 꺾임이 작으면 (같은 방향으로 거의 이어짐) 모서리가 아님
        if (dt > 0.0 && std::fabs(cr) < minTurn)
            continue;
        AxisVertex av;
        av.u = b.x();
        av.v = b.y();
        out << av;
    }
}

// 폴리곤 고리의 세로 변 (u 일정)
void collectEdges(const QPolygonF &ring, double tol, QList<AxisEdge> &out)
{
    const int n = ring.size();
    for (int k = 0; k < n; ++k) {
        const QPointF p = ring.at(k), q = ring.at((k + 1) % n);
        if (std::fabs(p.x() - q.x()) > tol || std::fabs(p.y() - q.y()) <= tol)
            continue;
        AxisEdge e;
        e.u = 0.5 * (p.x() + q.x());
        e.v0 = std::min(p.y(), q.y());
        e.v1 = std::max(p.y(), q.y());
        out << e;
    }
}

} // namespace

QList<QLineF> SectionMirrorLinks::links(const QPainterPath &material, const QPointF &axisP, const QPointF &axisU,
                                        const QPainterPath &holeRegion, double tol)
{
    QList<QLineF> out;
    const double len = std::hypot(axisU.x(), axisU.y());
    if (material.isEmpty() || len < 1e-12)
        return out;
    tol = std::max(tol, 1e-6);
    // 축 좌표 (u = 축 방향, v = 축에 수직) ↔ 도면 좌표
    const QPointF u(axisU.x() / len, axisU.y() / len), n(-u.y(), u.x());
    const QTransform toDrawing(u.x(), u.y(), n.x(), n.y(), axisP.x(), axisP.y());
    bool invertible = false;
    const QTransform toLocal = toDrawing.inverted(&invertible);
    if (!invertible)
        return out;
    const QPainterPath lm = toLocal.map(material).simplified();
    const QPainterPath lh = holeRegion.isEmpty() ? QPainterPath() : toLocal.map(holeRegion);
    const QList<QPolygonF> rings = lm.toSubpathPolygons();

    QList<AxisVertex> corners;
    QList<AxisEdge> edges;
    for (int r = 0; r < rings.size(); ++r) {
        collectCorners(rings.at(r), tol, corners);
        QPolygonF g = rings.at(r);
        if (g.size() > 1 && QLineF(g.first(), g.last()).length() <= tol)
            g.removeLast();
        collectEdges(g, tol, edges);
    }

    // ① 축 위쪽 꼭짓점마다 아래쪽 거울상 꼭짓점을 찾아, 잇는 선이 재료 속을 지나지 않고 구멍을 지나면 후보
    //   같은 u 에서는 가장 큰 폭 하나
    QList<AxisVertex> spans;                            // u, v = 반폭
    const double side = std::max(10.0 * tol, 1e-3);     // 선 양옆을 볼 거리
    const int samples = 48;
    for (int i = 0; i < corners.size(); ++i) {
        const AxisVertex &p = corners.at(i);
        if (p.v <= tol)
            continue;
        bool mirrored = false;
        for (int k = 0; k < corners.size() && !mirrored; ++k)
            mirrored = corners.at(k).v < -tol && std::fabs(corners.at(k).u - p.u) <= tol &&
                       std::fabs(corners.at(k).v + p.v) <= tol;
        if (!mirrored)
            continue;
        // 이미 더 넓은 폭이 있으면 볼 필요 없음
        bool wider = false;
        for (int s = 0; s < spans.size() && !wider; ++s)
            wider = std::fabs(spans.at(s).u - p.u) <= tol && spans.at(s).v >= p.v - tol;
        if (wider)
            continue;
        bool solid = false;
        int empty = 0;
        for (int s = 0; s < samples && !solid; ++s) {
            const double v = -p.v + 2.0 * p.v * (s + 0.5) / samples;
            const bool left = lm.contains(QPointF(p.u - side, v));
            const bool right = lm.contains(QPointF(p.u + side, v));
            if (left && right) {
                solid = true;                           // 재료 속을 지남
            } else if (!left && !right) {
                if (!lh.isEmpty() && !lh.contains(QPointF(p.u, v))) {
                    solid = true;                       // 구멍이 아닌 허공 (부품 밖)
                } else {
                    ++empty;
                }
            }
        }
        if (solid || empty == 0)
            continue;                                   // 재료 속 · 외형 변 위뿐 (빈 곳을 안 지남)
        // 같은 u 의 좁은 후보는 버리고 이것으로
        for (int s = spans.size() - 1; s >= 0; --s)
            if (std::fabs(spans.at(s).u - p.u) <= tol)
                spans.removeAt(s);
        spans << p;
    }

    // ② 이미 단면 외형의 세로 변인 조각은 빼고 남은 조각만
    for (int i = 0; i < spans.size(); ++i) {
        QList<QPair<double, double>> pieces;
        pieces << qMakePair(-spans.at(i).v, spans.at(i).v);
        for (int e = 0; e < edges.size(); ++e) {
            if (std::fabs(edges.at(e).u - spans.at(i).u) > tol)
                continue;
            QList<QPair<double, double>> next;
            for (int k = 0; k < pieces.size(); ++k) {
                const double s0 = pieces.at(k).first, s1 = pieces.at(k).second;
                if (edges.at(e).v1 <= s0 + tol || edges.at(e).v0 >= s1 - tol) {
                    next << pieces.at(k);               // 겹치지 않음
                    continue;
                }
                if (edges.at(e).v0 > s0 + tol)
                    next << qMakePair(s0, edges.at(e).v0);
                if (edges.at(e).v1 < s1 - tol)
                    next << qMakePair(edges.at(e).v1, s1);
            }
            pieces = next;
        }
        for (int k = 0; k < pieces.size(); ++k)
            if (pieces.at(k).second - pieces.at(k).first > tol)
                out << QLineF(toDrawing.map(QPointF(spans.at(i).u, pieces.at(k).first)),
                              toDrawing.map(QPointF(spans.at(i).u, pieces.at(k).second)));
    }
    return out;
}
