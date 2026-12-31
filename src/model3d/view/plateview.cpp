#include "borechamfer.h"
#include "booltool.h"
#include "plateview.h"
#include "revolveprofile.h"
#include "mechmodel3d.h"
#include "revolvecore.h"
#include "partplacement.h"

#include "caditem.h"
#include "cadcommands.h"
#include "entityfactory.h"
#include "iappcontext.h"
#include "mycircle.h"
#include "holedata.h"
#include "holeitem.h"
#include "holesectiongenerator.h"
#include "mechpartdata.h"
#include "mygraphicsscene.h"
#include "scenesymbolregistry.h"

#include <QGraphicsItem>
#include <QDataStream>
#include <QIODevice>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QUndoStack>
#include <QtMath>
#include <QVector3D>
#include <algorithm>
#include <cmath>

namespace {

QPainterPath ringsPath(const QList<QPolygonF> &rings)
{
    QPainterPath p;
    p.setFillRule(Qt::OddEvenFill);
    for (int i = 0; i < rings.size(); ++i) {
        QPolygonF pg = rings.at(i);
        if (!pg.isEmpty())
            pg << pg.first();
        p.addPolygon(pg);
    }
    return p;
}

QRectF ringsBox(const QList<QPolygonF> &rings)
{
    QRectF b;
    for (int i = 0; i < rings.size(); ++i)
        b = b.isNull() ? rings.at(i).boundingRect() : b.united(rings.at(i).boundingRect());
    return b;
}

// 뷰 축: n = 판에서 뷰 쪽 바깥 법선(보는 방향 = −n), u = n 을 반시계 90°, c = 뷰 기준점
//   판 점 P(도면 2D), 두께 Z → 뷰 점 = c + u·((P − a0)·u) − n·Z  (좌·우·평면도도 이 식의 특수한 경우)
struct ViewAxes {
    QPointF c;
    QPointF n;
    QPointF u;
};

bool viewAxes(int kind, const QPointF &a0, double param, ViewAxes &ax)
{
    if (ProjectionView::isFaceKind(kind)) {
        const double fa = qDegreesToRadians(ProjectionView::faceAngle(kind));
        ax.n = QPointF(std::cos(fa), std::sin(fa));
    } else if (kind == ProjectionView::Right) {
        ax.n = QPointF(1.0, 0.0);
    } else if (kind == ProjectionView::Left) {
        ax.n = QPointF(-1.0, 0.0);
    } else if (kind == ProjectionView::Top) {
        ax.n = QPointF(0.0, 1.0);
    } else {
        return false;
    }
    ax.u = QPointF(-ax.n.y(), ax.n.x());
    ax.c = ProjectionView::anchorFor(kind, a0, 0.0, param);
    return true;
}

double dot2(const QPointF &a, const QPointF &b)
{
    return a.x() * b.x() + a.y() * b.y();
}

// 뷰 좌표 (s = u 방향, Z = 두께) → 도면
QPointF viewPt(const ViewAxes &ax, double s, double Z)
{
    return ax.c + ax.u * s - ax.n * Z;
}

// 단면 모서리 R·C 가 들어간 옆 구멍의 옆모습 선 (2026-12-08, 사용자 요청: 평면도 숨은선에도 구멍 모서리 R)
//   HoleSectionGenerator::buildLines 와 같은 로컬 좌표 (입구 원점, 깊이 +x, 폭 y). 구멍 빼기 모양(cutProfile)의
//   윤곽 꺾은선을 축 양쪽(±y)에 그리고, 꺾인 꼭짓점(R 호의 매끈한 이음 빼고)마다 축에 수직인 원 모서리 선을 긋는다.
//   판 면 위(t = 0 · 두께)의 꼭짓점은 판 외형과 겹치므로 빼고, 축 중심선 한 줄을 더함
QList<HoleSectionLine> profileSideLines(const MyHole &hole, double thickness)
{
    QList<HoleSectionLine> out;
    const std::vector<QPointF> p = HoleFeature::cutProfile(hole, thickness, 0.0);
    const int n = int(p.size());
    if (n < 3)
        return out;
    // 윤곽: 첫·끝 점은 축 위(r = 0) — 그 사이 꺾은선
    for (int k = 1; k + 2 < n; ++k) {
        const QPointF a = p[size_t(k)], b = p[size_t(k + 1)];
        if (QLineF(a, b).length() < 1e-9)
            continue;
        for (int sg = -1; sg <= 1; sg += 2)
            out << HoleSectionLine{QLineF(QPointF(a.x(), sg * a.y()), QPointF(b.x(), sg * b.y())),
                                   HoleSectionLineRole::Base};
    }
    // 막힌 구멍 끝(드릴 끝 원뿔)의 축 위 점까지
    if (!hole.throughHole && n >= 3) {
        const QPointF a = p[size_t(n - 2)], b = p[size_t(n - 1)];
        if (QLineF(a, b).length() > 1e-9)
            for (int sg = -1; sg <= 1; sg += 2)
                out << HoleSectionLine{QLineF(QPointF(a.x(), sg * a.y()), QPointF(b.x(), sg * b.y())),
                                       HoleSectionLineRole::Base};
    }
    // 꺾인 꼭짓점의 원 모서리 선 (이웃 두 변 방향이 20° 넘게 꺾임 — 호를 쪼갠 점은 7.5° 라 빠짐)
    for (int k = 1; k + 1 < n; ++k) {
        const QPointF c = p[size_t(k)];
        if (c.y() <= 1e-6 || c.x() <= 1e-6 || c.x() >= thickness - 1e-6)
            continue;
        const QPointF d1 = c - p[size_t(k - 1)], d2 = p[size_t(k + 1)] - c;
        const double l1 = std::hypot(d1.x(), d1.y()), l2 = std::hypot(d2.x(), d2.y());
        if (l1 < 1e-9 || l2 < 1e-9)
            continue;
        const double cosA = (d1.x() * d2.x() + d1.y() * d2.y()) / (l1 * l2);
        if (cosA > std::cos(qDegreesToRadians(20.0)))
            continue;
        if (std::fabs(p[size_t(k + 1)].y()) <= 1e-6)
            continue;                                   // 다음 점이 축 위 (드릴 끝) — 선 없음
        out << HoleSectionLine{QLineF(QPointF(c.x(), c.y()), QPointF(c.x(), -c.y())), HoleSectionLineRole::Base};
    }
    // 축 중심선 (buildLines 의 중심선을 씀)
    const QList<HoleSectionLine> base = HoleSectionGenerator::buildLines(hole, QPointF(0.0, 0.0), thickness, QPointF(1.0, 0.0));
    for (int i = 0; i < base.size(); ++i)
        if (base.at(i).role == HoleSectionLineRole::Center)
            out << base.at(i);
    return out;
}

// 판 위 직선 {P : (P − a0)·u = s} 와 판 경계가 만나는 곳의 법선 방향 좌표 w = (P − a0)·n (정렬, 큰 쪽 = 보는 쪽 앞)
// 단면 평면용 (2026-12-05): 정렬된 경계 위치 ws(재료 구간 = [ws0, ws1], [ws2, ws3] …) 중 절단 높이 wCut 아래에서
//   시작하는 가장 위 재료 구간. top = 그 윗면 (절단 높이가 재료 속이면 wCut — 잘린 면), bottom = 그 아랫면
bool segmentBelowCut(const QList<double> &ws, double wCut, double &top, double &bottom)
{
    bool found = false;
    for (int k = 0; k + 1 < ws.size(); k += 2) {
        if (ws.at(k) >= wCut - 1e-9)
            continue;
        const double t = std::min(ws.at(k + 1), wCut);
        if (!found || t > top) {
            top = t;
            bottom = ws.at(k);
            found = true;
        }
    }
    return found;
}

QList<double> crossingsW(const QList<QPolygonF> &rings, const QPointF &a0, const ViewAxes &ax, double s)
{
    QList<double> ws;
    for (int r = 0; r < rings.size(); ++r) {
        const QPolygonF &p = rings.at(r);
        for (int k = 0; k < p.size(); ++k) {
            const QPointF a = p.at(k) - a0, b = p.at((k + 1) % p.size()) - a0;
            const double sa = dot2(a, ax.u), sb = dot2(b, ax.u);
            if ((sa > s) == (sb > s))
                continue;
            const double t = (s - sa) / (sb - sa);
            ws << dot2(a, ax.n) + t * (dot2(b, ax.n) - dot2(a, ax.n));
        }
    }
    std::sort(ws.begin(), ws.end());
    return ws;
}

// 판 꼭짓점들의 뷰 좌표 s 범위
void sRange(const QList<QPolygonF> &rings, const QPointF &a0, const ViewAxes &ax, double &smin, double &smax)
{
    smin = 1e300;
    smax = -1e300;
    for (int r = 0; r < rings.size(); ++r)
        for (int k = 0; k < rings.at(r).size(); ++k) {
            const double sv = dot2(rings.at(r).at(k) - a0, ax.u);
            smin = std::min(smin, sv);
            smax = std::max(smax, sv);
        }
}

// 판 돌기를 합칠 때 판 속으로 넣는 길이 (Blender Union 이 맞닿은 면에서 흔들리지 않게). 투상에서는 다시 뺀다
const double kBossOverlap = 0.05;

// ── 돌기·판의 3D 입체 (투상도 가림 판정용) ──
//   입체 = 단면 고리(e1, e2 평면) × 축(ax) 방향 t0~t1. 판 = (X, Y) × Z, 돌기 = (s, Z) × 법선 w
struct Solid {
    QVector3D o;
    QVector3D ax;
    QVector3D e1;
    QVector3D e2;
    QList<QPolygonF> rings;
    double t0 = 0.0;
    double t1 = 0.0;
    bool merge = true;
    bool cut = false;      // 파내기 (재료에서 뺌)
    double bodyOut = 0.0, bodyIn = 0.0, bodyZ = 0.0;   // 회전체 토막의 정확한 반지름·축 Z (ExtrudeInfo 와 같음)
    QList<QList<QPolygonF>> bodyKeeps;
    bool grown = false;    // 회전체까지 늘린 판 — 선 끝까지 판정 (classifyRuns ends)
    // 고리 사각 (e1, e2 좌표) — 점·시선이 사각 밖이면 고리 검사를 건너뜀 (속도, 2026-12-08: 원 파내기가 여럿이면
    //   투상도 하나에 가림 판정이 1 초 넘게 걸렸음). hasBox = false 면 사각을 쓰지 않음
    QRectF box;
    bool hasBox = false;
};

// 고리 사각 채우기 (rings 를 정한 뒤 부름)
void setSolidBox(Solid &s)
{
    QRectF b;
    for (int r = 0; r < s.rings.size(); ++r)
        b = b.isNull() ? s.rings.at(r).boundingRect() : b.united(s.rings.at(r).boundingRect());
    s.box = b;
    s.hasBox = !s.rings.isEmpty();
}

Solid plateSolid(const ExtrudeInfo &ei)
{
    Solid s;
    s.o = QVector3D(0.0f, 0.0f, 0.0f);
    s.ax = QVector3D(0.0f, 0.0f, 1.0f);
    s.e1 = QVector3D(1.0f, 0.0f, 0.0f);
    s.e2 = QVector3D(0.0f, 1.0f, 0.0f);
    s.rings = ei.rings;
    setSolidBox(s);
    s.t0 = ei.x0;
    s.t1 = ei.x1;
    return s;
}

Solid bossSolid(const ExtrudeInfo &b)
{
    Solid s;
    if (b.plateFront || b.standalone) {
        // 정면 파내기 · 부품 합치기로 붙은 판 B(단독 돌출): 도면 (X, Y) × Z
        s.o = QVector3D(0.0f, 0.0f, 0.0f);
        s.ax = QVector3D(0.0f, 0.0f, 1.0f);
        s.e1 = QVector3D(1.0f, 0.0f, 0.0f);
        s.e2 = QVector3D(0.0f, 1.0f, 0.0f);
    } else {
        const double a = qDegreesToRadians(b.angleDeg);
        s.o = QVector3D(float(b.a0.x()), float(b.a0.y()), 0.0f);
        s.ax = QVector3D(float(std::cos(a)), float(std::sin(a)), 0.0f);
        s.e1 = QVector3D(float(-std::sin(a)), float(std::cos(a)), 0.0f);
        s.e2 = QVector3D(0.0f, 0.0f, 1.0f);
    }
    s.rings = b.rings;
    setSolidBox(s);
    // 투상은 실제 판 표면부터 (돌기 합치기 겹침 빼고). 합친 판 B 는 겹침 없이 제 Z 범위 그대로
    s.t0 = b.x0 + ((b.merge && !b.cut && !b.standalone && !b.fromEnd) ? kBossOverlap : 0.0);
    s.t1 = b.x1;
    s.merge = b.merge || b.cut;
    s.cut = b.cut;
    s.grown = b.grown;
    s.bodyOut = b.bodyOut;
    s.bodyIn = b.bodyIn;
    s.bodyZ = b.bodyZ;
    s.bodyKeeps = b.bodyKeeps;
    return s;
}

QVector3D solidPt(const Solid &s, double t, const QPointF &p)
{
    return s.o + s.ax * float(t) + s.e1 * float(p.x()) + s.e2 * float(p.y());
}

bool ringsContain(const QList<QPolygonF> &rings, const QPointF &q)
{
    bool in = false;
    for (int r = 0; r < rings.size(); ++r)
        if (rings.at(r).containsPoint(q, Qt::OddEvenFill))
            in = !in;
    return in;
}

double ringsDist(const QList<QPolygonF> &rings, const QPointF &q)
{
    double best = 1e300;
    for (int r = 0; r < rings.size(); ++r) {
        const QPolygonF &p = rings.at(r);
        for (int k = 0; k < p.size(); ++k) {
            const QPointF a = p.at(k), b = p.at((k + 1) % p.size());
            const QPointF d = b - a;
            const double l2 = dot2(d, d);
            const double t = l2 > 1e-18 ? std::max(0.0, std::min(1.0, dot2(q - a, d) / l2)) : 0.0;
            const QPointF c = a + d * t;
            best = std::min(best, std::hypot(q.x() - c.x(), q.y() - c.y()));
        }
    }
    return best;
}

// 점이 입체 속(경계에서 tol 이상 안쪽)인가
bool insideStrict(const Solid &s, const QVector3D &P, double tol)
{
    const QVector3D d = P - s.o;
    const double t = QVector3D::dotProduct(d, s.ax);
    if (t <= s.t0 + tol || t >= s.t1 - tol)
        return false;
    const QPointF q(QVector3D::dotProduct(d, s.e1), QVector3D::dotProduct(d, s.e2));
    if (s.hasBox && !s.box.contains(q))
        return false;                                   // 사각 밖 = 고리 밖
    return ringsContain(s.rings, q) && ringsDist(s.rings, q) > tol;
}

// P 에서 V 방향(보는 사람 쪽) 시선이 입체 속(경계에서 tol 이상 안쪽)을 지나는가 — 면을 스치기만 하면 가리지 않음
bool rayHits(const Solid &s, const QVector3D &P, const QVector3D &V, double tol)
{
    const QVector3D d = P - s.o;
    const double tP = QVector3D::dotProduct(d, s.ax), vt = QVector3D::dotProduct(V, s.ax);
    double la = tol, lb = 1e7;
    if (std::fabs(vt) < 1e-12) {
        if (tP <= s.t0 + tol || tP >= s.t1 - tol)
            return false;
    } else {
        double a = (s.t0 + tol - tP) / vt, b = (s.t1 - tol - tP) / vt;
        if (a > b)
            std::swap(a, b);
        la = std::max(la, a);
        lb = std::min(lb, b);
    }
    if (la >= lb)
        return false;
    const QPointF p0(QVector3D::dotProduct(d, s.e1), QVector3D::dotProduct(d, s.e2));
    const QPointF vp(QVector3D::dotProduct(V, s.e1), QVector3D::dotProduct(V, s.e2));
    const QPointF qa = p0 + vp * la, qb = p0 + vp * lb;
    if (s.hasBox && !QRectF(qa, qb).normalized().adjusted(-1e-9, -1e-9, 1e-9, 1e-9).intersects(s.box))
        return false;                                   // 시선 조각이 고리 사각을 지나지 않음
    // 2D 선분 qa→qb 와 고리 변의 교차 매개변수로 구간을 나눠 가운데 점 검사
    QList<double> mu;
    mu << 0.0 << 1.0;
    const QPointF sd = qb - qa;
    if (dot2(sd, sd) > 1e-18) {
        for (int r = 0; r < s.rings.size(); ++r) {
            const QPolygonF &p = s.rings.at(r);
            for (int k = 0; k < p.size(); ++k) {
                const QPointF a = p.at(k), e = p.at((k + 1) % p.size()) - a;
                const double den = sd.x() * e.y() - sd.y() * e.x();
                if (std::fabs(den) < 1e-18)
                    continue;
                const QPointF w = a - qa;
                const double m = (w.x() * e.y() - w.y() * e.x()) / den;
                const double n = (w.x() * sd.y() - w.y() * sd.x()) / den;
                if (m > 0.0 && m < 1.0 && n >= 0.0 && n <= 1.0)
                    mu << m;
            }
        }
    }
    std::sort(mu.begin(), mu.end());
    for (int i = 0; i + 1 < mu.size(); ++i) {
        const QPointF q = qa + sd * ((mu.at(i) + mu.at(i + 1)) * 0.5);
        if (ringsContain(s.rings, q) && ringsDist(s.rings, q) > tol)
            return true;
    }
    return false;
}

// 입체 속인가 — m > 0 이면 경계에서 m 이상 안쪽만, m < 0 이면 경계에서 |m| 까지 넓혀서
bool insideMargin(const Solid &s, const QVector3D &P, double m)
{
    if (m >= 0.0)
        return insideStrict(s, P, m);
    const QVector3D d = P - s.o;
    const double t = QVector3D::dotProduct(d, s.ax);
    if (t < s.t0 + m || t > s.t1 - m)
        return false;
    const QPointF q(QVector3D::dotProduct(d, s.e1), QVector3D::dotProduct(d, s.e2));
    if (s.hasBox && !s.box.adjusted(m, m, -m, -m).contains(q))
        return false;                                   // 사각(여유 −m 만큼 넓힘) 밖
    return ringsContain(s.rings, q) || ringsDist(s.rings, q) < -m;
}

// 재료 속 = 판·돌기 중 하나의 속(tol 안쪽)이고 어느 파내기에도(경계 포함) 들지 않음
bool inMaterial(const QList<Solid> &solids, const QVector3D &P, double tol)
{
    bool in = false;
    for (int j = 0; j < solids.size() && !in; ++j)
        if (!solids.at(j).cut && insideStrict(solids.at(j), P, tol))
            in = true;
    if (!in)
        return false;
    for (int j = 0; j < solids.size(); ++j)
        if (solids.at(j).cut && insideMargin(solids.at(j), P, -tol))
            return false;
    return true;
}

// 합친 재료 속인가 — 합치기(merge) 입체들의 합집합에서 파내기를 뺀 것 (따로인 돌기는 빼고 봄)
bool inMergedMaterial(const QList<Solid> &solids, const QVector3D &P, double tol)
{
    bool in = false;
    for (int j = 0; j < solids.size() && !in; ++j)
        if (!solids.at(j).cut && solids.at(j).merge && insideStrict(solids.at(j), P, tol))
            in = true;
    if (!in)
        return false;
    for (int j = 0; j < solids.size(); ++j)
        if (solids.at(j).cut && insideMargin(solids.at(j), P, -tol))
            return false;
    return true;
}

// 합친 입체에서 점 M 의 (방향 dir) 모서리가 진짜 모서리인가.
//   모서리에 수직인 평면에서 M 둘레 8 방향(22.5° 엇갈림)의 재료 유무를 본다.
//   · 모두 재료 / 모두 빈 곳 → 입체 속·밖 (모서리 아님)
//   · 정확히 반쪽(연속 4개, 마주 보는 쪽은 반대) → 두 입체의 면이 한 평면으로 이어진 이음매 (모서리 아님)
//   · 그 밖(볼록 2개·오목 6개 등) → 진짜 모서리
//   (부품 합치기에서 판 앞면과 블록 앞면이 같은 평면이면 그 사이 선이 투상도에 남던 문제, 2026-11-27)
//   self = 이 선이 속한 입체. 반쪽 모양이어도 재료가 모두 self 의 것이면(곡면 윤곽·옆면 윤곽) 그대로 둔다 —
//   이음매는 다른 입체가 맞닿을 때만 생긴다.
bool realEdgeAt(const QList<Solid> &solids, int self, const QVector3D &M, const QVector3D &dir, double probe, double tol)
{
    const QVector3D d = dir.normalized();
    if (d.lengthSquared() < 1e-12)
        return true;
    const QVector3D ref = std::fabs(d.z()) < 0.9f ? QVector3D(0.0f, 0.0f, 1.0f) : QVector3D(1.0f, 0.0f, 0.0f);
    const QVector3D p = QVector3D::crossProduct(d, ref).normalized();
    const QVector3D q = QVector3D::crossProduct(d, p).normalized();
    bool occ[8];
    int cnt = 0;
    bool otherMaterial = false;   // self 밖인데 재료인 점이 있는가 (= 다른 입체가 맞닿음)
    for (int i = 0; i < 8; ++i) {
        const double a = (i + 0.5) * M_PI / 4.0;
        const QVector3D P = M + (p * float(std::cos(a)) + q * float(std::sin(a))) * float(probe);
        occ[i] = inMergedMaterial(solids, P, tol);
        cnt += occ[i] ? 1 : 0;
        if (occ[i] && !insideStrict(solids.at(self), P, tol))
            otherMaterial = true;
    }
    // 둘레에 재료가 없음: 파내기 자리면 모서리가 파여 없어진 것 → 버림
    //   (판+블록에 걸친 포켓 안에 원래 판 외곽선·이음매가 남던 문제, 2026-11-27)
    //   그 밖은 점이 모양에서 살짝 벗어난 것(판정 불가) → 예전처럼 그림
    if (cnt == 0) {
        for (int j = 0; j < solids.size(); ++j)
            if (solids.at(j).cut && insideMargin(solids.at(j), M, -2.0 * tol))
                return false;
        return true;
    }
    // 둘레가 모두 재료: 다른 입체 속에 묻힌 선이면 버림
    if (cnt == 8)
        return !otherMaterial;
    if (cnt == 4 && otherMaterial) {
        bool flat = true;
        int changes = 0;
        for (int i = 0; i < 8; ++i) {
            if (i < 4 && occ[i] == occ[i + 4])
                flat = false;
            if (occ[i] != occ[(i + 1) % 8])
                ++changes;
        }
        if (flat && changes == 2)
            return false;
    }
    return true;
}

// 시선 P + V·λ (λ = lmin ~ lmax) 가 입체 s 의 "경계 포함 안쪽"을 지나는 λ 구간들을 out 에 더한다.
//   insideStrict(경계에서 tol 안쪽)이 참인 점은 반드시 이 구간 안에 있다 (= 구간은 그 점들을 모두 덮는 상위 집합).
//   rayInMaterial 이 600 점을 다 보지 않고 이 구간 안의 점만 보게 하는 데 쓴다 (결과는 같음, 2026-12-02)
void solidRayIntervals(const Solid &s, const QVector3D &P, const QVector3D &V, double lmin, double lmax,
                       QList<QPair<double, double>> &out)
{
    const QVector3D d = P - s.o;
    const double tP = QVector3D::dotProduct(d, s.ax), vt = QVector3D::dotProduct(V, s.ax);
    // 축 방향 (두께) 범위
    double la = lmin, lb = lmax;
    if (std::fabs(vt) < 1e-12) {
        if (tP < s.t0 || tP > s.t1)
            return;
    } else {
        double a = (s.t0 - tP) / vt, b = (s.t1 - tP) / vt;
        if (a > b)
            std::swap(a, b);
        la = std::max(la, a);
        lb = std::min(lb, b);
    }
    if (la > lb)
        return;
    // 단면(고리) 안 범위: 2D 선분 qa→qb 를 고리 변과의 교차점으로 나누고 가운데 점이 안쪽인 조각만
    const QPointF p0(QVector3D::dotProduct(d, s.e1), QVector3D::dotProduct(d, s.e2));
    const QPointF vp(QVector3D::dotProduct(V, s.e1), QVector3D::dotProduct(V, s.e2));
    const QPointF qa = p0 + vp * la, qb = p0 + vp * lb;
    if (s.hasBox && !QRectF(qa, qb).normalized().adjusted(-1e-9, -1e-9, 1e-9, 1e-9).intersects(s.box))
        return;                                         // 시선 조각이 고리 사각을 지나지 않음
    const QPointF sd = qb - qa;
    if (dot2(sd, sd) < 1e-18) {                         // 시선이 축과 나란함 → 단면 위 한 점
        if (ringsContain(s.rings, qa))
            out << qMakePair(la, lb);
        return;
    }
    QList<double> mu;
    mu << 0.0 << 1.0;
    for (int r = 0; r < s.rings.size(); ++r) {
        const QPolygonF &p = s.rings.at(r);
        for (int k = 0; k < p.size(); ++k) {
            const QPointF a = p.at(k), e = p.at((k + 1) % p.size()) - a;
            const double den = sd.x() * e.y() - sd.y() * e.x();
            if (std::fabs(den) < 1e-18)
                continue;
            const QPointF w = a - qa;
            const double m = (w.x() * e.y() - w.y() * e.x()) / den;
            const double n = (w.x() * sd.y() - w.y() * sd.x()) / den;
            if (m > 0.0 && m < 1.0 && n >= 0.0 && n <= 1.0)
                mu << m;
        }
    }
    std::sort(mu.begin(), mu.end());
    for (int i = 0; i + 1 < mu.size(); ++i) {
        if (mu.at(i + 1) - mu.at(i) < 1e-15)
            continue;
        const QPointF q = qa + sd * ((mu.at(i) + mu.at(i + 1)) * 0.5);
        if (ringsContain(s.rings, q))
            out << qMakePair(la + (lb - la) * mu.at(i), la + (lb - la) * mu.at(i + 1));
    }
}

// P 에서 보는 쪽(V)으로 시선이 재료를 지나는가. 파내기가 없으면 입체별 해석식, 있으면 시선을 따라가며 검사
// 시선 한 줄이 재료를 지나는가 (occluded 의 본체)
bool rayInMaterial(const QList<Solid> &solids, const QVector3D &P, const QVector3D &V, double tol, double reach,
                   bool anyCut)
{
    if (!anyCut) {
        for (int j = 0; j < solids.size(); ++j)
            if (rayHits(solids.at(j), P + V * float(tol), V, tol))
                return true;
        return false;
    }
    // 파내기가 있으면 시선 위 N 점을 재료 판정(inMaterial)으로 본다.
    //   재료 속 점은 반드시 파내기 아닌 입체 속이므로, 그 입체들을 지나는 구간 안의 점만 본다 —
    //   보는 점만 줄었을 뿐 판정은 예전과 같다 (구간 밖 점은 inMaterial 이 언제나 거짓).
    //   예: 합친 판 + 빼기 판 부품의 측면도 — 시선 600 점 × 모서리 수백 개로 0.9 초 걸리던 것 (2026-12-02)
    const int N = 600;
    const double step = reach / N;
    const double base = tol * 2.0;                      // 점 i 의 λ = base + step·i (i = 1 ~ N)
    QList<QPair<double, double>> iv;
    for (int j = 0; j < solids.size(); ++j)
        if (!solids.at(j).cut)
            solidRayIntervals(solids.at(j), P, V, base + step, base + step * N, iv);
    if (iv.isEmpty())
        return false;
    // 구간을 정렬·병합하고, 경계 점을 빠뜨리지 않게 한 걸음씩 넓힌다 (float 계산 차이 대비)
    std::sort(iv.begin(), iv.end());
    int lastDone = 0;                                   // 이미 본 마지막 점 번호
    for (int k = 0; k < iv.size(); ++k) {
        const int i0 = std::max(std::max(1, lastDone + 1), int(std::floor((iv.at(k).first - base) / step)) - 1);
        const int i1 = std::min(N, int(std::ceil((iv.at(k).second - base) / step)) + 1);
        for (int i = i0; i <= i1; ++i)
            if (inMaterial(solids, P + V * float(base + step * i), tol))
                return true;
        lastDone = std::max(lastDone, i1);
    }
    return false;
}

bool occluded(const QList<Solid> &solids, const QVector3D &P, const QVector3D &V, double tol, double reach)
{
    bool anyCut = false;
    for (int j = 0; j < solids.size() && !anyCut; ++j)
        anyCut = solids.at(j).cut;
    if (rayInMaterial(solids, P, V, tol, reach, anyCut))
        return true;
    // 시선이 두 입체가 맞닿은 평면을 따라 지나가면 각 입체는 "면을 스치기만" 해서 안 가린 것으로 나온다
    //   (예: 판 Z=10 위에 블록을 쌓으면 블록 밑면 안쪽 모서리가 밑에서 보이는 것으로 그려졌음, 2026-11-27).
    //   시선을 맞닿은 면 양쪽으로 조금씩 옮겨 양쪽 모두 재료를 지나면 가려진 것으로 본다
    //   (바깥 면을 스치는 시선은 한쪽만 재료라 그대로 보임).
    const QVector3D v = V.normalized();
    const QVector3D ref = std::fabs(v.z()) < 0.9f ? QVector3D(0.0f, 0.0f, 1.0f) : QVector3D(1.0f, 0.0f, 0.0f);
    const QVector3D e1 = QVector3D::crossProduct(v, ref).normalized();
    const QVector3D e2 = QVector3D::crossProduct(v, e1).normalized();
    const float delta = float(5.0 * tol);
    const QVector3D es[2] = {e1, e2};
    for (int i = 0; i < 2; ++i)
        if (rayInMaterial(solids, P + es[i] * delta, V, tol, reach, anyCut) &&
            rayInMaterial(solids, P - es[i] * delta, V, tol, reach, anyCut))
            return true;
    return false;
}

// 투상: 측면·보조 = ViewAxes, 정면 = (X, Y). toward = 보는 사람 쪽 방향
struct ViewProj {
    bool front = false;
    ViewAxes ax;
    QPointF a0;
    QVector3D toward;
    QPointF map(const QVector3D &P) const
    {
        if (front)
            return QPointF(P.x(), P.y());
        const QPointF q(P.x(), P.y());
        return viewPt(ax, dot2(q - a0, ax.u), P.z());
    }
};

// 3D 선분을 조각내 보임/숨음/버림 판정 후 투상해 넣는다.
//   self = 이 선분이 속한 입체 번호. 다른 입체 속 조각: 합치기면 버림(한 덩어리), 아니면 숨은선.
//   onPlateEdge = 정면에서 판 외곽선 위에 겹치는 조각은 버림(사용자 선이 있음)
// 선분 위치 t(0~1)의 판정값(0 버림·1 실선·2 숨은선)이 바뀌는 곳을 찾아 구간 목록으로 나눈다.
//   24 점을 먼저 보고, 판정이 바뀌는 이웃 두 점 사이는 이분 탐색(14 번)으로 경계를 정확히 찾는다.
//   (예전엔 24 조각 단위로만 끊어 판·블록 경계에서 선이 조각 하나(길이의 1/24)만큼 삐져나왔음, 2026-11-27)
//   C = int status(double t) const 를 가진 판정 구조체 (람다 대신)
struct StatusRun {
    double t0;
    double t1;
    int st;
};

template <class C>
//   ends = 양 끝 점도 봄: 긴 선의 끝이 다른 입체 속으로 조금만 들어간 것도 찾아 자름 (회전체까지 늘린 판, 2026-12-28)
QList<StatusRun> classifyRuns(const C &cls, int K = 24, bool ends = false)
{
    K = std::clamp(K, 2, 24);
    int s[24];
    for (int k = 0; k < K; ++k)
        s[k] = cls.status((k + 0.5) / K);
    QList<StatusRun> runs;
    double start = 0.0;
    for (int k = 0; k + 1 < K; ++k) {
        if (s[k + 1] == s[k])
            continue;
        double lo = (k + 0.5) / K, hi = (k + 1.5) / K;
        for (int it = 0; it < 14; ++it) {
            const double mid = 0.5 * (lo + hi);
            if (cls.status(mid) == s[k])
                lo = mid;
            else
                hi = mid;
        }
        const double b = 0.5 * (lo + hi);
        runs << StatusRun{start, b, s[k]};
        start = b;
    }
    runs << StatusRun{start, 1.0, s[K - 1]};
    for (int e = 0; ends && e < 2; ++e) {
        const double edge = e == 0 ? 1e-3 : 1.0 - 1e-3;
        const int old = e == 0 ? s[0] : s[K - 1], st = cls.status(edge);
        if (st == old)
            continue;
        double lo = edge, hi = e == 0 ? 0.5 / K : (K - 0.5) / K;   // lo = 끝쪽 판정, hi = 안쪽 판정
        for (int it = 0; it < 14; ++it) {
            const double mid = 0.5 * (lo + hi);
            if (cls.status(mid) == old)
                hi = mid;
            else
                lo = mid;
        }
        if (e == 0) {
            runs.first().t0 = hi;
            runs.prepend(StatusRun{0.0, hi, st});
        } else {
            runs.last().t1 = hi;
            runs << StatusRun{hi, 1.0, st};
        }
    }
    return runs;
}

// 점이 윤곽 고리 속인가. 꺾은선으로 나눈 호 가까이에서는 꼭짓점들을 지나는 실제 원으로 판정
bool insideArcRing(const QPolygonF &p, const QPointF &q)
{
    const int nv = p.size();
    const bool in = p.containsPoint(q, Qt::OddEvenFill);
    int near = -1;
    double best = 0.02;
    for (int k = 0; k < nv; ++k) {
        const QPointF a = p.at(k), d = p.at((k + 1) % nv) - a;
        const double l2 = dot2(d, d);
        if (l2 < 1e-12)
            continue;
        const QPointF c = a + d * std::max(0.0, std::min(1.0, dot2(q - a, d) / l2));
        const double h = std::hypot(q.x() - c.x(), q.y() - c.y());
        if (h < best) {
            best = h;
            near = k;
        }
    }
    if (near < 0 || nv < 5)
        return in;
    for (int e = 0; e < 2; ++e) {
        const int k = (near + e) % nv;                  // 변의 두 끝 가운데 호 속 꼭짓점인 쪽
        const QPointF b = p.at(k), u = p.at((k + nv - 1) % nv) - b, v = p.at((k + 1) % nv) - b;
        const double d = 2.0 * (u.x() * v.y() - u.y() * v.x()), uu = dot2(u, u), vv = dot2(v, v);
        if (std::fabs(d) < 1e-12)
            continue;
        const QPointF o((v.y() * uu - u.y() * vv) / d, (u.x() * vv - v.x() * uu) / d);   // b 에서 잰 원 중심
        const double r = std::hypot(o.x(), o.y());
        const QPointF m = (p.at(near) + p.at((near + 1) % nv)) * 0.5, c = b + o;
        // 바깥 이웃(앞앞 또는 뒤뒤)도 같은 원 위여야 호 (촘촘히 나눈 호도 보므로 간격 조건 없음)
        const double r0 = QLineF(p.at((k + nv - 2) % nv), c).length(), r1 = QLineF(p.at((k + 2) % nv), c).length();
        if (std::fabs(r0 - r) > 1e-3 && std::fabs(r1 - r) > 1e-3)
            continue;
        const double half = 0.5 * QLineF(p.at(near), p.at((near + 1) % nv)).length();
        if (r < half || r - std::sqrt(r * r - half * half) > 0.02)
            continue;                                   // 호를 나눈 변이 아님
        const QPointF side = m + (c - m) * (0.01 / std::max(1e-9, QLineF(c, m).length()));
        const bool centerIn = p.containsPoint(side, Qt::OddEvenFill);
        return (std::hypot(q.x() - c.x(), q.y() - c.y()) < r) == centerIn;
    }
    return in;
}

// 단면 위 점 (e1, e2 좌표)이 회전체 토막의 실제 단면 속인가
bool insideExactSection(const Solid &s, const QPointF &q)
{
    const double r = std::hypot(q.x(), q.y() - s.bodyZ);
    if (r >= s.bodyOut || r <= s.bodyIn)
        return false;
    for (int k = 0; k < s.bodyKeeps.size(); ++k) {
        bool in = false;
        for (int g = 0; g < s.bodyKeeps.at(k).size(); ++g)
            if (insideArcRing(s.bodyKeeps.at(k).at(g), q))
                in = !in;
        if (!in)
            return false;
    }
    return true;
}

// 점이 회전체 토막의 실제 모양(원·윤곽) 속인가 — 어느 한 토막이라도.
//   ahead 가 있으면: 점에서 그 방향(축과 나란한 시선)에 토막이 있어 가려지는가
bool insideExactBody(const QList<Solid> &solids, const QVector3D &P, const QVector3D *ahead = nullptr)
{
    for (int j = 0; j < solids.size(); ++j) {
        const Solid &s = solids.at(j);
        if (s.bodyOut <= 0.0)
            continue;
        const QVector3D d = P - s.o;
        const double t = QVector3D::dotProduct(d, s.ax);
        if (ahead) {
            const double along = QVector3D::dotProduct(*ahead, s.ax);
            if (std::fabs(along) < 0.999 || (along > 0.0 ? t >= s.t1 : t <= s.t0))
                continue;
        } else if (t < s.t0 || t > s.t1) {
            continue;
        }
        if (insideExactSection(s, QPointF(QVector3D::dotProduct(d, s.e1), QVector3D::dotProduct(d, s.e2))))
            return true;
    }
    return false;
}

// 선이 회전체 속으로 사라지는 끝(판정 0 과 아닌 구간의 경계)을 실제 원·윤곽 위로 옮김.
//   가림 입체는 72각형이라 선이 원 안으로 0.04 mm 쯤 튀어나왔음 (사용자 보고 2026-12-28)
//   실선 ↔ 숨은선 경계(앞쪽 토막에 가려지기 시작하는 곳)도 같은 방법. toward = 보는 사람 쪽
//   C = bool point(double t, QVector3D &P) const, len = 선 길이(mm)
template <class C>
void refineAtBodies(const C &cls, QList<StatusRun> &runs, const QList<Solid> &solids, double len,
                    const QVector3D &toward)
{
    if (len < 1e-6)
        return;
    for (int i = 0; i + 1 < runs.size(); ++i) {
        if (runs.at(i).st == runs.at(i + 1).st)
            continue;
        const bool buried = runs.at(i).st == 0 || runs.at(i + 1).st == 0;
        const QVector3D *ahead = buried ? nullptr : &toward;
        const double dir = runs.at(i).st == (buried ? 0 : 2) ? 1.0 : -1.0;   // 재료 속(또는 가려진 쪽) → 밖 방향
        const double b = runs.at(i).t1;
        const double lo = runs.at(i).t0, hi = runs.at(i + 1).t1;
        double in = std::max(lo, std::min(hi, b - dir * 0.06 / len)), out = in;
        QVector3D P;
        if (!cls.point(in, P) || !insideExactBody(solids, P, ahead))
            continue;                                   // 회전체 때문에 끊긴 곳이 아님
        bool found = false;
        for (int s = 1; s <= 20 && !found; ++s) {
            out = std::max(lo, std::min(hi, b + dir * (-0.06 + 0.03 * s) / len));
            found = cls.point(out, P) && !insideExactBody(solids, P, ahead);
            if (!found)
                in = out;
        }
        if (!found)
            continue;
        for (int it = 0; it < 24; ++it) {
            const double mid = 0.5 * (in + out);
            if (cls.point(mid, P) && insideExactBody(solids, P, ahead))
                in = mid;
            else
                out = mid;
        }
        runs[i].t1 = out;
        runs[i + 1].t0 = out;
    }
}

// 3D 선분의 한 점 판정 (addClassified 본체)
struct EdgeClassifier {
    QVector3D A;
    QVector3D B;
    const ViewProj *vp;
    const QList<Solid> *solids;
    int self;
    double tol;
    const QList<QPolygonF> *dropOn;
    double reach;
    int status(double t) const;
    bool point(double t, QVector3D &P) const
    {
        P = A + (B - A) * float(t);
        return true;
    }
};

void addClassified(ProjDrawing &out, const QVector3D &A, const QVector3D &B, const ViewProj &vp,
                   const QList<Solid> &solids, int self, double tol, const QList<QPolygonF> *dropOn, double reach)
{
    const QPointF a2 = vp.map(A), b2 = vp.map(B);
    if (QLineF(a2, b2).length() < tol)
        return;
    EdgeClassifier cls{A, B, &vp, &solids, self, tol, dropOn, reach};
    // 짧은 선분(원을 나눈 조각 등)은 표본을 줄임 — 판정이 바뀌는 곳은 이분 탐색이 그대로 찾음 (속도, 2026-12-08)
    //   tol = 크기 × 1e-5 → 2000·tol = 부품 크기의 2 %
    const double len3 = (B - A).length();
    QList<StatusRun> runs = classifyRuns(cls, len3 < 2000.0 * tol ? 6 : 24, solids.at(self).grown);
    refineAtBodies(cls, runs, solids, len3, vp.toward);
    for (int i = 0; i < runs.size(); ++i) {
        if (runs.at(i).st == 0)
            continue;
        const QVector3D P0 = A + (B - A) * float(runs.at(i).t0), P1 = A + (B - A) * float(runs.at(i).t1);
        const QLineF ln(vp.map(P0), vp.map(P1));
        if (ln.length() > tol)
            (runs.at(i).st == 1 ? out.visible : out.hidden) << ln;
    }
}

int EdgeClassifier::status(double t) const
{
    const QList<Solid> &solids = *this->solids;
    const ViewProj &vp = *this->vp;
    {
        const QVector3D M = A + (B - A) * float(t);
        int st = 1;
        if (solids.at(self).cut) {
            // 파낸 모서리: 재료(판·돌기) 속이나 겉에 있어야 진짜 모서리, 다른 파내기 속이면 없음
            bool onMat = false;
            for (int j = 0; j < solids.size() && !onMat; ++j)
                if (j != self && !solids.at(j).cut && insideMargin(solids.at(j), M, -tol))
                    onMat = true;
            if (!onMat)
                st = 0;
            for (int j = 0; j < solids.size() && st == 1; ++j)
                if (j != self && solids.at(j).cut && insideStrict(solids.at(j), M, tol))
                    st = 0;
        } else {
            for (int j = 0; j < solids.size() && st == 1; ++j) {
                if (j == self)
                    continue;
                if (solids.at(j).cut) {
                    if (insideStrict(solids.at(j), M, tol))
                        st = 0;                         // 파낸 자리
                } else if (insideStrict(solids.at(j), M, tol)) {
                    st = solids.at(self).merge ? 0 : 2;
                }
            }
            // 합친 입체: 다른 입체 면과 한 평면으로 이어진 이음매면 모서리가 아님 → 버림
            if (st == 1 && solids.at(self).merge && !realEdgeAt(solids, self, M, B - A, 30.0 * tol, tol))
                st = 0;
        }
        if (st == 1 && dropOn && ringsDist(*dropOn, QPointF(M.x(), M.y())) < tol)
            st = 0;
        if (st == 1 && occluded(solids, M, vp.toward, tol, reach))
            st = 2;
        return st;
    }
}

double ds2(double size);   // 아래 정의 (외형 끝에서 살짝 안쪽)

// 판 외형선(측면·평면·보조 뷰의 판 사각) 한 점 판정 — 뷰 점을 판 표면 3D 점으로 되돌려 이음매·가림을 본다
struct PlateLineClassifier {
    QLineF ln;                          // 뷰 위의 판 선
    const ViewAxes *ax;
    QPointF a0;
    double smin;
    double smax;
    double size;
    double tol;
    const QList<QPolygonF> *rings;      // 판 A 고리
    const QList<Solid> *solids;         // 0 = 판, 1.. = 돌기·합친 판·파내기
    const QList<Solid> *bossOnly;       // 판 선을 가리는 입체 (파내기 제외)
    QVector3D edgeDir;                  // 이 선의 3D 방향
    QVector3D toward;                   // 보는 사람 쪽
    // 뷰 점 → 판 표면의 3D 점. 판을 벗어나면 false
    bool point(double t, QVector3D &P) const
    {
        const QPointF q = ln.pointAt(t);
        // 뷰 점 → 판 표면의 3D 점 (그 s 에서 보는 쪽 가장 앞)
        const QPointF d = q - ax->c;
        const double sv = std::max(smin + ds2(size), std::min(smax - ds2(size), dot2(d, ax->u)));
        const double Z = -dot2(d, ax->n);
        const QList<double> ws = crossingsW(*rings, a0, *ax, sv);
        if (ws.isEmpty())
            return false;
        const QPointF xy = a0 + ax->u * sv + ax->n * ws.last();
        P = QVector3D(float(xy.x()), float(xy.y()), float(Z));
        return true;
    }
    int status(double t) const
    {
        QVector3D P;
        if (!point(t, P))
            return 1;
        // 합친 판 B 의 면과 한 평면으로 이어진 이음매·파낸 자리 → 모서리 아님 (버림)
        if (!realEdgeAt(*solids, 0, P, edgeDir, 30.0 * tol, tol))
            return 0;
        for (int j = 0; j < bossOnly->size(); ++j)
            if (rayHits(bossOnly->at(j), P + toward * float(tol), toward, tol))
                return 2;
        return 1;
    }
};

// 꼭짓점 k 에서 고리가 꺾이는 각(도)과 방향(+1 반시계, -1 시계). 변 길이가 0 이면 false
bool vertexTurn(const QPolygonF &p, int k, double &deg, int &sign, double &l1, double &l2)
{
    const int nv = p.size();
    const QPointF prev = p.at((k + nv - 1) % nv), cur = p.at(k), next = p.at((k + 1) % nv);
    const QPointF d1 = cur - prev, d2 = next - cur;
    l1 = std::hypot(d1.x(), d1.y());
    l2 = std::hypot(d2.x(), d2.y());
    if (l1 < 1e-9 || l2 < 1e-9)
        return false;
    const double c = std::max(-1.0, std::min(1.0, dot2(d1, d2) / (l1 * l2)));
    deg = qRadiansToDegrees(std::acos(c));
    sign = (d1.x() * d2.y() - d1.y() * d2.x()) >= 0.0 ? 1 : -1;
    return true;
}

// 꼭짓점 k 와 앞뒤 꼭짓점을 지나는 원 위에 앞앞 또는 뒤뒤 꼭짓점도 놓이는가 (반지름의 1% 이내)
bool onCommonCircle(const QPolygonF &p, int k)
{
    const int nv = p.size();
    if (nv < 5)
        return false;
    const QPointF a = p.at((k + nv - 1) % nv), b = p.at(k), c = p.at((k + 1) % nv);
    const double d = 2.0 * (a.x() * (b.y() - c.y()) + b.x() * (c.y() - a.y()) + c.x() * (a.y() - b.y()));
    if (std::fabs(d) < 1e-12)
        return false;                                   // 일직선
    const double a2 = a.x() * a.x() + a.y() * a.y(), b2 = b.x() * b.x() + b.y() * b.y(), c2 = c.x() * c.x() + c.y() * c.y();
    const QPointF ctr((a2 * (b.y() - c.y()) + b2 * (c.y() - a.y()) + c2 * (a.y() - b.y())) / d,
                      (a2 * (c.x() - b.x()) + b2 * (a.x() - c.x()) + c2 * (b.x() - a.x())) / d);
    const double r = std::hypot(b.x() - ctr.x(), b.y() - ctr.y());
    const double tol = std::max(1e-4, 0.01 * r);
    // 바깥 이웃이 바로 옆 점과 겹치면(닫는 중복점) 증거가 못 되므로 뺌
    const QPointF pp = p.at((k + nv - 2) % nv), nn = p.at((k + 2) % nv);
    const double minGap = std::max(1e-6, 0.05 * r);
    const bool ppOk = std::hypot(pp.x() - a.x(), pp.y() - a.y()) > minGap &&
                      std::fabs(std::hypot(pp.x() - ctr.x(), pp.y() - ctr.y()) - r) <= tol;
    const bool nnOk = std::hypot(nn.x() - c.x(), nn.y() - c.y()) > minGap &&
                      std::fabs(std::hypot(nn.x() - ctr.x(), nn.y() - ctr.y()) - r) <= tol;
    return ppOk || nnOk;
}

// 꼭짓점 k 가 R(원호)과 직선이 접하는 접점인가: 한쪽 세 점(k, k±1, k±2)이 한 원 위이고,
//   반대쪽 변(k → k∓1)이 그 원의 k 에서의 접선 방향 (반지름과 거의 직각, 3° 이내)
bool tangentToArc(const QPolygonF &p, int k)
{
    const int nv = p.size();
    if (nv < 4)
        return false;
    for (int o = -1; o <= 1; o += 2) {
        const QPointF b = p.at(k), c = p.at((k + o + nv) % nv), e = p.at((k + 2 * o + 2 * nv) % nv);
        const QPointF other = p.at((k - o + nv) % nv);
        const double d = 2.0 * (b.x() * (c.y() - e.y()) + c.x() * (e.y() - b.y()) + e.x() * (b.y() - c.y()));
        if (std::fabs(d) < 1e-12)
            continue;
        const double b2 = b.x() * b.x() + b.y() * b.y(), c2 = c.x() * c.x() + c.y() * c.y(), e2 = e.x() * e.x() + e.y() * e.y();
        const QPointF ctr((b2 * (c.y() - e.y()) + c2 * (e.y() - b.y()) + e2 * (b.y() - c.y())) / d,
                          (b2 * (e.x() - c.x()) + c2 * (b.x() - e.x()) + e2 * (c.x() - b.x())) / d);
        const QPointF rad = b - ctr, seg = other - b;
        const double lr = std::hypot(rad.x(), rad.y()), ls = std::hypot(seg.x(), seg.y());
        if (lr < 1e-9 || ls < 1e-9)
            continue;
        // 원호 쪽 조각이 반지름에 비해 짧아야 (큰 각으로 꺾인 두 직선이 우연히 원을 이루는 경우 제외)
        if (std::hypot(c.x() - b.x(), c.y() - b.y()) > 1.2 * lr)
            continue;
        if (std::fabs(dot2(rad, seg)) / (lr * ls) < std::sin(qDegreesToRadians(3.0)))
            return true;
    }
    return false;
}

// 꼭짓점 k 가 면과 면이 만나는 진짜 모서리(꺾인 곳)인가.
//   20° 이상 꺾이면 모서리. 단, 호(R)를 짧은 직선으로 쪼갠 꼭짓점은 빼낸다 —
//   비슷한 길이의 조각이 같은 방향으로 조금씩(35° 이하) 연달아 꺾이면 매끈한 곡면의 일부다.
//   (사각형 도구의 R10 은 4조각 × 22.5° 로 쪼개져 R 자리에 접선 선이 여러 줄 그려졌음, 2026-11-27)
//   육각형(60°)·팔각형(45°)·모따기처럼 크게 꺾이거나, 한 번만 꺾이는 곳은 그대로 모서리.
bool isCrease(const QPolygonF &p, int k)
{
    const int nv = p.size();
    double deg = 0.0, l1 = 0.0, l2 = 0.0;
    int sign = 0;
    if (!vertexTurn(p, k, deg, sign, l1, l2) || deg < 20.0)
        return false;
    // 이웃 꼭짓점의 꺾임 (같은 방향일 때만, 아니면 0)
    double nb[2] = {0.0, 0.0};
    for (int o = 0; o < 2; ++o) {
        double dn = 0.0, m1 = 0.0, m2 = 0.0;
        int sn = 0;
        if (vertexTurn(p, (k + (o == 0 ? -1 : 1) + nv) % nv, dn, sn, m1, m2) && sn == sign)
            nb[o] = dn;
    }
    // 거칠게 쪼갠 작은 R (예: R1 을 45° 두 조각) — 사용자 보고 2026-11-29: 투상도에 R 가운데 선이 하나 더 생김
    //   · 가운데 꼭짓점: 35°~60° 꺾이고 양옆 접점이 같은 방향으로 절반쯤(0.35~0.65배) 꺾임
    //   · 접점: 이웃 하나가 같은 방향으로 두 배쯤(1.6~2.4배, 60° 이하) 꺾임 (그 이웃이 위 가운데 꼭짓점)
    //   모따기·팔각형은 이웃도 같은 각으로 꺾이므로 그대로 모서리
    if (deg <= 60.0 && nb[0] >= 0.35 * deg && nb[0] <= 0.65 * deg && nb[1] >= 0.35 * deg && nb[1] <= 0.65 * deg)
        return false;
    for (int o = 0; o < 2; ++o)
        if (nb[o] >= 1.6 * deg && nb[o] <= 2.4 * deg && nb[o] <= 60.0)
            return false;
    // R 과 직선이 매끈하게 만나는 접점: R 쪽 세 점(이 점 포함)이 한 원 위이고 직선이 그 원에 접함(반지름과 직각)
    //   (사용자 보고 2026-11-29: 측면도에 R 시작 자리가 숨은선으로 나옴 — R 쪽 조각이 거칠어 길이 규칙이 모서리로 봤음)
    if (deg <= 60.0 && tangentToArc(p, k))
        return false;
    if (deg > 35.0)
        return true;
    // 한 원 위에 이어진 점들인가: (앞, 이 점, 뒤) 를 지나는 원 위에 그 바깥 이웃(앞앞 또는 뒤뒤)도 놓이면 곡면(R)의 일부
    //   (R 이 한쪽은 잘게·한쪽은 거칠게 섞여 쪼개지면 조각 길이가 달라 아래 길이 규칙이 모서리로 잘못 봄 — 사용자 보고 2026-11-29)
    if (onCommonCircle(p, k))
        return false;
    // 앞뒤 조각 길이가 비슷한가 (쪼갠 호는 같은 길이의 현)
    if (std::max(l1, l2) > 1.6 * std::min(l1, l2))
        return true;
    // 앞뒤 꼭짓점도 같은 방향으로 조금씩 꺾이는가 (호의 다른 꼭짓점 또는 호 끝의 반쯤 꺾인 접점)
    int smooth = 0;
    for (int o = -1; o <= 1; o += 2) {
        double dn = 0.0, m1 = 0.0, m2 = 0.0;
        int sn = 0;
        if (vertexTurn(p, (k + o + nv) % nv, dn, sn, m1, m2) && sn == sign && dn > 2.0 && dn <= 35.0)
            ++smooth;
    }
    return smooth < 2;
}

// 세 점을 지나는 원호 → ProjEllipse (ratio 1). p0 에서 pm 을 지나 p1 까지. 일직선이면 false
bool arcThrough(const QPointF &p0, const QPointF &pm, const QPointF &p1, ProjEllipse &arc)
{
    const double ax = p0.x(), ay = p0.y(), bx = pm.x(), by = pm.y(), cx = p1.x(), cy = p1.y();
    const double d = 2.0 * (ax * (by - cy) + bx * (cy - ay) + cx * (ay - by));
    if (std::fabs(d) < 1e-12)
        return false;
    const double a2 = ax * ax + ay * ay, b2 = bx * bx + by * by, c2 = cx * cx + cy * cy;
    const QPointF c((a2 * (by - cy) + b2 * (cy - ay) + c2 * (ay - by)) / d,
                    (a2 * (cx - bx) + b2 * (ax - cx) + c2 * (bx - ax)) / d);
    // 진행 방향: p0→pm→p1 이 반시계면 p0 에서 시작, 시계면 p1 에서 시작 (원호는 반시계로 표현)
    const double turn = (pm.x() - p0.x()) * (p1.y() - pm.y()) - (pm.y() - p0.y()) * (p1.x() - pm.x());
    const QPointF s = (turn > 0.0 ? p0 : p1) - c, e = (turn > 0.0 ? p1 : p0) - c;
    double span = std::atan2(e.y(), e.x()) - std::atan2(s.y(), s.x());
    while (span <= 0.0)
        span += 2.0 * M_PI;
    arc.c = c;
    arc.major = s;
    arc.ratio = 1.0;
    arc.t0 = 0.0;
    arc.t1 = span;
    arc.full = false;
    return true;
}

// 꼭짓점 k 가 쪼갠 호(R)의 안쪽 꼭짓점인가: 조금(0.5°~35°) 꺾이고 앞뒤 조각 길이가 비슷함 (모서리가 아님)
bool arcJoint(const QPolygonF &g, int k)
{
    double deg = 0.0, l1 = 0.0, l2 = 0.0;
    int sign = 0;
    if (!vertexTurn(g, k, deg, sign, l1, l2))
        return false;
    return deg > 0.5 && deg <= 35.0 && std::max(l1, l2) <= 1.6 * std::min(l1, l2) && !isCrease(g, k);
}

// 고리(뷰 좌표)를 외형선으로: 쪼갠 호 구간은 원호 하나로, 나머지는 선. skip[k] = 변 k→k+1 을 그리지 않음
void emitRingOutline(ProjDrawing &out, const QPolygonF &g, const QVector<bool> &skip)
{
    const int n = g.size();
    if (n < 2)
        return;
    // 호 구간이 끊기는 꼭짓점(모서리·그리지 않는 변 경계)에서 시작
    int start = -1;
    for (int k = 0; k < n && start < 0; ++k)
        if (!arcJoint(g, k) || skip[k] || skip[(k + n - 1) % n])
            start = k;
    if (start < 0) {
        // 고리 전체가 한 원
        ProjEllipse c;
        if (arcThrough(g.at(0), g.at(n / 3), g.at((2 * n) / 3), c)) {
            c.t1 = 2.0 * M_PI;
            c.full = true;
            out.visibleEllipses << c;
        }
        return;
    }
    int m = 0;
    while (m < n) {
        const int k = (start + m) % n;
        if (skip[k]) {
            ++m;
            continue;
        }
        // k 에서 시작해 호 꼭짓점으로 이어지는 변들을 묶음
        int len = 1;
        while (m + len < n && !skip[(k + len) % n] && arcJoint(g, (k + len) % n))
            ++len;
        const QPointF p0 = g.at(k), p1 = g.at((k + len) % n);
        ProjEllipse arc;
        if (len >= 2 && arcThrough(p0, g.at((k + (len + 1) / 2) % n), p1, arc))
            out.visibleEllipses << arc;
        else
            for (int e = 0; e < len; ++e)
                out.visible << QLineF(g.at((k + e) % n), g.at((k + e + 1) % n));
        m += len;
    }
}

// 점 q 가 선분 ln 위(거리 tol 이내)인가
bool onSegment(const QPointF &q, const QLineF &ln, double tol)
{
    const QPointF a = ln.p1(), d = ln.p2() - ln.p1();
    const double l2 = dot2(d, d);
    const double t = l2 > 1e-18 ? std::max(0.0, std::min(1.0, dot2(q - a, d) / l2)) : 0.0;
    const QPointF c = a + d * t;
    return std::hypot(q.x() - c.x(), q.y() - c.y()) <= tol;
}

// 숨은 호 중 보이는 호와 같은 자리(중심·반지름·양 끝점이 같음)인 것을 뺀다 — 실선이 우선
QList<ProjEllipse> dropHiddenArcOnVisible(const QList<ProjEllipse> &hidden, const QList<ProjEllipse> &visible, double tol)
{
    QList<ProjEllipse> kept;
    for (int i = 0; i < hidden.size(); ++i) {
        const ProjEllipse &h = hidden.at(i);
        bool same = false;
        for (int j = 0; j < visible.size() && !same; ++j) {
            const ProjEllipse &v = visible.at(j);
            if (h.full != v.full || std::fabs(h.ratio - v.ratio) > 1e-6)
                continue;
            if (QLineF(h.c, v.c).length() > tol ||
                std::fabs(std::hypot(h.major.x(), h.major.y()) - std::hypot(v.major.x(), v.major.y())) > tol)
                continue;
            if (h.full) {
                same = true;
                continue;
            }
            // 양 끝점이 (순서 무관) 같으면 같은 호
            const QPointF h0 = h.pointAt(h.t0), h1 = h.pointAt(h.t1), v0 = v.pointAt(v.t0), v1 = v.pointAt(v.t1);
            same = (QLineF(h0, v0).length() < tol && QLineF(h1, v1).length() < tol) ||
                   (QLineF(h0, v1).length() < tol && QLineF(h1, v0).length() < tol);
        }
        if (!same)
            kept << h;
    }
    return kept;
}

// 숨은선 중 보이는 선 위에 겹친 부분을 잘라 낸다 (24 조각으로 나눠 겹친 조각만 버림)
QList<QLineF> dropHiddenOnVisible(const QList<QLineF> &hidden, const QList<QLineF> &visible, double tol)
{
    QList<QLineF> out;
    for (int i = 0; i < hidden.size(); ++i) {
        const QLineF &h = hidden.at(i);
        const int K = 24;
        bool keep[K];
        for (int k = 0; k < K; ++k) {
            const QPointF q = h.pointAt((k + 0.5) / K);
            bool on = false;
            for (int j = 0; j < visible.size() && !on; ++j)
                on = onSegment(q, visible.at(j), tol);
            keep[k] = !on;
        }
        int k0 = 0;
        while (k0 < K) {
            int k1 = k0;
            while (k1 + 1 < K && keep[k1 + 1] == keep[k0])
                ++k1;
            if (keep[k0])
                out << QLineF(h.pointAt(double(k0) / K), h.pointAt(double(k1 + 1) / K));
            k0 = k1 + 1;
        }
    }
    return out;
}

// 돌기 모서리: 양 끝 뚜껑 고리 변 + 옆 모서리(꺾인 곳·이 뷰에서 윤곽인 곳)
void addBossEdges(ProjDrawing &out, const QList<Solid> &solids, int idx, const ViewProj &vp, double tol,
                  const QList<QPolygonF> *dropOn, double reach)
{
    const Solid &s = solids.at(idx);
    for (int r = 0; r < s.rings.size(); ++r) {
        const QPolygonF &p = s.rings.at(r);
        const int nv = p.size();
        if (nv < 3)
            continue;
        for (int k = 0; k < nv; ++k) {
            const QPointF a = p.at(k), b = p.at((k + 1) % nv);
            addClassified(out, solidPt(s, s.t0, a), solidPt(s, s.t0, b), vp, solids, idx, tol, dropOn, reach);
            addClassified(out, solidPt(s, s.t1, a), solidPt(s, s.t1, b), vp, solids, idx, tol, dropOn, reach);
        }
        // 옆 모서리 방향이 뷰에서 점으로 줄면(그 면을 정면으로 보는 뷰) 옆 모서리 없음
        const QPointF L = vp.map(solidPt(s, s.t1, p.at(0))) - vp.map(solidPt(s, s.t0, p.at(0)));
        const double Ll = std::hypot(L.x(), L.y());
        if (Ll < tol)
            continue;
        const QPointF Lh = L / Ll;
        for (int k = 0; k < nv; ++k) {
            const QPointF prev = p.at((k + nv - 1) % nv), cur = p.at(k), next = p.at((k + 1) % nv);
            const QPointF d1 = cur - prev, d2 = next - cur;
            const double l1 = std::hypot(d1.x(), d1.y()), l2 = std::hypot(d2.x(), d2.y());
            if (l1 < 1e-9 || l2 < 1e-9)
                continue;
            const bool crease = isCrease(p, k);          // 쪼갠 호(R)의 꼭짓점은 모서리 아님
            const QPointF qp = vp.map(solidPt(s, s.t0, prev)), qc = vp.map(solidPt(s, s.t0, cur)),
                          qn = vp.map(solidPt(s, s.t0, next));
            const double cp = Lh.x() * qp.y() - Lh.y() * qp.x(), cc = Lh.x() * qc.y() - Lh.y() * qc.x(),
                         cn = Lh.x() * qn.y() - Lh.y() * qn.x();
            // 윤곽 끝: 이웃 두 꼭짓점이 모두 한쪽(같거나)에 있음. 평평한 윗변(호와 매끈하게 이어진 R 사각형 윗변)의
            //   양 끝도 윤곽이므로 "같음"을 허용한다 (예전엔 엄격히 한쪽만 → R 블록 윗선이 측면도에서 빠졌음)
            const bool sideUp = cp > cc + tol || cn > cc + tol;
            const bool sideDown = cp < cc - tol || cn < cc - tol;
            const bool extreme = (sideUp != sideDown);
            if (crease || extreme)
                addClassified(out, solidPt(s, s.t0, cur), solidPt(s, s.t1, cur), vp, solids, idx, tol, dropOn, reach);
        }
    }
}

// 외형 끝에서 살짝 안쪽 (교차 계산이 꼭짓점에 걸리지 않게)
double ds2(double size)
{
    return std::max(1e-9, size * 1e-6);
}

double ringSigned(const QPolygonF &p)
{
    double a = 0.0;
    for (int i = 0; i < p.size(); ++i) {
        const QPointF &u = p.at(i), &v = p.at((i + 1) % p.size());
        a += u.x() * v.y() - v.x() * u.y();
    }
    return a * 0.5;
}


void addUnique(QList<double> &list, double v)
{
    for (int i = 0; i < list.size(); ++i)
        if (std::fabs(list.at(i) - v) < 1e-6)
            return;
    list << v;
}

// 구멍이 그 방향으로 차지하는 길이 (관통 = 두께, 막힘 = 드릴 깊이)
double holeLength(const PlateHole &h)
{
    if (h.hole.throughHole)
        return h.thickness;
    HoleFeature tmp;
    tmp.hole = h.hole;
    return std::min(tmp.drillDepth(h.thickness), h.thickness);
}

} // namespace

bool PlateView::isPlate(MyGraphicsScene *scene, const QString &uuid)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(uuid))
        return false;
    const SymbolInfo info = scene->symbolRegistry()->symbolInfo(uuid);
    return info.type == QLatin1String("MechExtrude") && info.props.value(QStringLiteral("Standalone")).toBool();
}

bool PlateView::frame(MyGraphicsScene *scene, const QString &uuid, ExtrudeInfo &ei, QPointF &a0, QPointF &ref)
{
    if (!isPlate(scene, uuid) || !ExtrudeFeature::resolve(scene, uuid, ei) || !ei.standalone)
        return false;
    const QRectF b = ringsBox(ei.rings);
    if (b.isNull())
        return false;
    a0 = b.center();
    ref = b.topLeft();
    // 회전체 심: 단면을 고쳐 심의 자리가 달라져도 투상도가 움직이지 않게 회전체의 기준점을 씀 (RevolveCore)
    const QString core = RevolveCore::coreOf(scene, uuid);
    if (!core.isEmpty()) {
        QList<RevolveLoop> loops;
        QPointF ra, rref;
        double ang = 0.0;
        QString nm;
        if (MechModel3D::revolveSection(scene, core, loops, ra, ang, nm, &rref))
            ref = rref;
    }
    return true;
}

// 부품 합치기(bool3d)로 이 판(A)에 Union 으로 붙은 판 B 들 (Z 범위가 달라 A 모양에 계산되지 않은 것만).
//   투상도 영역·돌기 받침면을 A 하나가 아니라 합친 덩어리 전체로 보기 위해 쓴다.
static QList<ExtrudeInfo> mergedPlatesOf(MyGraphicsScene *scene, const QString &plateUuid)
{
    QList<ExtrudeInfo> out;
    if (!scene)
        return out;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QMap<QString, QVariant> &pp = it.value().props;
        if (it.value().type != QLatin1String("MechExtrude") || !pp.value(QStringLiteral("Standalone")).toBool() ||
            pp.value(QStringLiteral("BoolInto")).toString() != plateUuid || it.key() == plateUuid)
            continue;
        ExtrudeInfo bi;
        if (ExtrudeFeature::resolve(scene, it.key(), bi) && bi.boolTarget == plateUuid &&
            bi.boolRole == ExtrudeInfo::BoolMerged && !bi.rings.isEmpty())
            out << bi;
    }
    // 부품 합치기로 합친 판 부품 배치 (2026-12-03)
    const QList<ExtrudeInfo> pcs = PartPlacement::prismMembers(scene, plateUuid);
    for (int i = 0; i < pcs.size(); ++i)
        if (pcs.at(i).boolRole == ExtrudeInfo::BoolMerged)
            out << pcs.at(i);
    // 부품 합치기로 합친 회전체 배치 (원기둥 등, 2026-12-03) — 판 밖으로 나온 부분도 뷰 영역으로
    out << PartPlacement::revolveMembers(scene, plateUuid);
    return out;
}

bool PlateView::outerExtents(MyGraphicsScene *scene, const QString &plateUuid, const QPointF &a0, double normalDeg,
                             double &zLo, double &zHi, double &sLo, double &sHi)
{
    QList<ExtrudeInfo> group;
    ExtrudeInfo host;
    if (ExtrudeFeature::resolve(scene, plateUuid, host) && host.standalone && !host.rings.isEmpty())
        group << host;
    group << mergedPlatesOf(scene, plateUuid);
    if (group.isEmpty())
        return false;
    // 뷰 가로 방향 u = 법선을 반시계 90° (bossSection 의 s 와 같은 기준: s = (도면 점 − a0)·u)
    const double a = qDegreesToRadians(normalDeg);
    const QPointF u(-std::sin(a), std::cos(a));
    zLo = 1e300;
    zHi = -1e300;
    sLo = 1e300;
    sHi = -1e300;
    for (int g = 0; g < group.size(); ++g) {
        zLo = std::min(zLo, group.at(g).x0);
        zHi = std::max(zHi, group.at(g).x1);
        for (int r = 0; r < group.at(g).rings.size(); ++r)
            for (int k = 0; k < group.at(g).rings.at(r).size(); ++k) {
                const double s = dot2(group.at(g).rings.at(r).at(k) - a0, u);
                sLo = std::min(sLo, s);
                sHi = std::max(sHi, s);
            }
    }
    return true;
}

bool PlateView::onOuterExtent(const QPointF &p, const QPointF &q, double zLo, double zHi, double sLo, double sHi,
                              double tol)
{
    // 두 끝이 같은 바깥 끝(아래 Z·위 Z·왼쪽 s·오른쪽 s) 위에 있으면 그 변은 바깥면과 겹침
    return (std::fabs(p.y() - zLo) <= tol && std::fabs(q.y() - zLo) <= tol) ||
           (std::fabs(p.y() - zHi) <= tol && std::fabs(q.y() - zHi) <= tol) ||
           (std::fabs(p.x() - sLo) <= tol && std::fabs(q.x() - sLo) <= tol) ||
           (std::fabs(p.x() - sHi) <= tol && std::fabs(q.x() - sHi) <= tol);
}

QList<PlateView::FaceView> PlateView::views(MyGraphicsScene *scene, const QString &uuid)
{
    QList<FaceView> out;
    ExtrudeInfo ei;
    QPointF a0, ref;
    if (!frame(scene, uuid, ei, a0, ref))
        return out;
    const QJsonArray views =
        QJsonDocument::fromJson(scene->symbolRegistry()->symbolInfo(uuid).props.value(QStringLiteral("Views")).toString().toUtf8())
            .array();
    // 판에 붙은 돌기(합치기, 파내기 제외)의 도면 발자국 + 깊이 범위 — 뷰 영역을 넓혀, 판 밖으로 나온 돌기 위에
    //   다른 방향 뷰(평면도 등)로 그린 스케치도 "이 뷰 안"으로 봄 (돌기 위 돌기, 2026-12-03).
    //   돌기를 풀면(resolve) 다시 views() 를 부르므로 그 안에서는 넓히지 않음 (재귀 막기)
    struct BossFoot {
        QPolygonF xy;
        double z0 = 0.0, z1 = 0.0;
    };
    QList<BossFoot> feet;
    {
        static int s_viewsGuard = 0;
        if (s_viewsGuard == 0) {
            ++s_viewsGuard;
            const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
            for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
                const QMap<QString, QVariant> &bp = it.value().props;
                if (it.value().type != QLatin1String("MechExtrude") || !bp.value(QStringLiteral("PlateBoss")).toBool() ||
                    bp.value(QStringLiteral("Host")).toString() != uuid || bp.value(QStringLiteral("Cut")).toBool() ||
                    bp.value(QStringLiteral("EdgeFillet")).toBool())
                    continue;
                ExtrudeInfo b;
                if (!ExtrudeFeature::resolve(scene, it.key(), b) || b.rings.isEmpty() || b.filletPath)
                    continue;
                const QRectF rb = ringsPath(b.rings).boundingRect();   // (s, Z)
                const double ang = qDegreesToRadians(b.angleDeg);
                const QPointF n(std::cos(ang), std::sin(ang)), u(-std::sin(ang), std::cos(ang));
                BossFoot f;
                f.xy << b.a0 + n * b.x0 + u * rb.left() << b.a0 + n * b.x1 + u * rb.left()
                     << b.a0 + n * b.x1 + u * rb.right() << b.a0 + n * b.x0 + u * rb.right();
                f.z0 = rb.top();
                f.z1 = rb.bottom();
                feet << f;
            }
            --s_viewsGuard;
        }
    }
    // 단면 평면 (Sections 의 axis = "y") — 평면도와 같은 방향 뷰 + 절단 높이 (2026-12-05)
    const QJsonArray secs =
        QJsonDocument::fromJson(scene->symbolRegistry()->symbolInfo(uuid).props.value(QStringLiteral("Sections")).toString().toUtf8())
            .array();
    const int nViews = views.size();
    for (int i = 0; i < nViews + secs.size(); ++i) {
        FaceView fv;
        ViewAxes ax;
        if (i < nViews) {
            const QJsonObject v = views.at(i).toObject();
            const int kind = v.value(QStringLiteral("kind")).toInt();
            if (kind != ProjectionView::Left && kind != ProjectionView::Right && kind != ProjectionView::Top &&
                !ProjectionView::isFaceKind(kind))
                continue;
            double param = v.value(QStringLiteral("param")).toDouble();
            if (v.contains(QStringLiteral("ax"))) {
                const QPointF anc(v.value(QStringLiteral("ax")).toDouble() + ref.x() - v.value(QStringLiteral("rx")).toDouble(),
                                  v.value(QStringLiteral("ay")).toDouble() + ref.y() - v.value(QStringLiteral("ry")).toDouble());
                param = ProjectionView::paramFor(kind, a0, 0.0, anc);
            }
            fv.viewId = v.value(QStringLiteral("id")).toString();
            fv.kind = kind;
            if (!viewAxes(kind, a0, param, ax))
                continue;
        } else {
            // 단면 평면: 도면 점 = (X + dx, a0.y + dy − Z) — 기준점 a0 + (dx, dy), n = +Y, u = −X (SectionView::planMap 과 같음)
            const QJsonObject o = secs.at(i - nViews).toObject();
            if (o.value(QStringLiteral("axis")).toString() != QLatin1String("y"))
                continue;
            fv.viewId = QStringLiteral("sect:%1:%2").arg(uuid, o.value(QStringLiteral("id")).toString());
            fv.kind = ProjectionView::Top;
            fv.planCut = true;
            fv.wCut = o.value(QStringLiteral("y")).toDouble() - a0.y();
            ax.n = QPointF(0.0, 1.0);
            ax.u = QPointF(-1.0, 0.0);
            ax.c = a0 + QPointF(o.value(QStringLiteral("dx")).toDouble(), o.value(QStringLiteral("dy")).toDouble());
        }
        fv.center = ax.c;
        fv.n = ax.n;
        fv.u = ax.u;
        // 뷰가 차지하는 (기울어질 수 있는) 사각: s 범위 × 두께
        //   합친 판 B 가 있으면 그 폭·Z 범위까지 넓힌다 — 투상도의 블록 쪽에 그린 스케치도 "이 뷰 안"으로 보아
        //   돌기가 그 면에 붙게 (예전엔 판 A 두께 띠만 뷰로 봐서 블록 쪽 스케치가 따로 선 단독 판이 됐음, 2026-11-27)
        double smin = 0.0, smax = 0.0;
        sRange(ei.rings, a0, ax, smin, smax);
        double z0 = ei.x0, z1 = ei.x1;
        const QList<ExtrudeInfo> merged = mergedPlatesOf(scene, uuid);
        for (int m = 0; m < merged.size(); ++m) {
            double bs0 = 0.0, bs1 = 0.0;
            sRange(merged.at(m).rings, a0, ax, bs0, bs1);
            smin = std::min(smin, bs0);
            smax = std::max(smax, bs1);
            z0 = std::min(z0, merged.at(m).x0);
            z1 = std::max(z1, merged.at(m).x1);
        }
        for (int f = 0; f < feet.size(); ++f) {        // 판에 붙은 돌기까지
            for (int k = 0; k < feet.at(f).xy.size(); ++k) {
                const double sv = dot2(feet.at(f).xy.at(k) - a0, ax.u);
                smin = std::min(smin, sv);
                smax = std::max(smax, sv);
            }
            z0 = std::min(z0, feet.at(f).z0);
            z1 = std::max(z1, feet.at(f).z1);
        }
        fv.poly << viewPt(ax, smin, z0) << viewPt(ax, smax, z0) << viewPt(ax, smax, z1) << viewPt(ax, smin, z1);
        out << fv;
    }
    return out;
}

// 판(합친 부품이면 묶음 전체)의 Z 깊이 재료 단면 고리 — 측면·평면도 구멍의 입구·두께 계산용
//   A 와 합친 판 B(Union) 중 Z 를 지나는 것의 합, 빼기 판(Cutter) 중 Z 를 지나는 것은 뺌. 재료가 없으면 false
static bool groupRingsAtZ(MyGraphicsScene *scene, const QString &uuid, const ExtrudeInfo &ei, double Z,
                          QList<QPolygonF> &out)
{
    const double e = 1e-6;
    QPainterPath m;
    if (Z > ei.x0 + e && Z < ei.x1 - e)
        m = ringsPath(ei.rings);
    QList<QPainterPath> cutters;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechExtrude") ||
            it.value().props.value(QStringLiteral("BoolInto")).toString() != uuid)
            continue;
        ExtrudeInfo bi;
        if (!ExtrudeFeature::resolve(scene, it.key(), bi) || bi.rings.isEmpty() || !(Z > bi.x0 + e && Z < bi.x1 - e))
            continue;
        if (bi.boolRole == ExtrudeInfo::BoolMerged)
            m = m.isEmpty() ? ringsPath(bi.rings) : m.united(ringsPath(bi.rings));
        else if (bi.boolRole == ExtrudeInfo::BoolCutter)
            cutters << ringsPath(bi.rings);
    }
    // 합친 회전체의 구멍은 판 재료도 뚫음 (2026-12-04) — 회전체 자기 단면은 아래에서 더함
    if (!m.isEmpty()) {
        const QPainterPath bore = PartPlacement::boreSliceAt(scene, uuid, Z);
        if (!bore.isEmpty())
            m = m.subtracted(bore);
    }
    // 부품 합치기로 합친 회전체 배치 (2026-12-03) — 깊이 Z 에서 자른 모양이 재료
    {
        const QList<ExtrudeInfo> rms = PartPlacement::revolveMembers(scene, uuid);
        for (int i = 0; i < rms.size(); ++i) {
            const QPainterPath rp = PartPlacement::revolveSliceAt(scene, rms.at(i).uuid, Z);
            if (!rp.isEmpty())
                m = m.isEmpty() ? rp : m.united(rp);
        }
    }
    // 이 판을 지나가는 판 부품 배치도 빼기
    const QList<ExtrudeInfo> pcs = PartPlacement::prismMembers(scene, uuid);
    for (int i = 0; i < pcs.size(); ++i)
        if (Z > pcs.at(i).x0 + e && Z < pcs.at(i).x1 - e) {
            if (pcs.at(i).boolRole == ExtrudeInfo::BoolMerged)
                m = m.isEmpty() ? ringsPath(pcs.at(i).rings) : m.united(ringsPath(pcs.at(i).rings));
            else
                cutters << ringsPath(pcs.at(i).rings);
        }
    // 측면도·보조 투상도에서 붙인 판 돌기(합치기 = 재료, 파내기 = 빼기)와 판 정면 파내기 (2026-12-03, 사용자 보고:
    //   돌기 쪽 측면도에 놓은 관통 구멍의 입구가 돌기 바깥 면이 아니라 하우징 면이 되어 돌기가 안 뚫렸음).
    //   돌기 점 = a0 + n·t + u·s (t = x0 ~ x1), 깊이 = 고리 y → 깊이 Z 의 고리 가로 구간 s 마다 도면 사각.
    //   합치기를 끈 돌기(다른 부품)·모서리 R 조각은 넣지 않음
    {
        QStringList group;
        group << uuid;
        for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it)
            if (it.value().type == QLatin1String("MechExtrude") &&
                it.value().props.value(QStringLiteral("BoolInto")).toString() == uuid)
                group << it.key();
        for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
            const QMap<QString, QVariant> &bp = it.value().props;
            if (it.value().type != QLatin1String("MechExtrude") ||
                !(bp.value(QStringLiteral("PlateBoss")).toBool() || bp.value(QStringLiteral("PlateFront")).toBool()) ||
                !group.contains(bp.value(QStringLiteral("Host")).toString()))
                continue;
            ExtrudeInfo bi;
            if (!ExtrudeFeature::resolve(scene, it.key(), bi) || bi.rings.isEmpty() || bi.edgeFillet || bi.filletPath ||
                bi.filletFront)
                continue;
            if (bi.plateFront) {                        // 정면 파내기: 도면 (X, Y) × Z
                if (bi.cut && Z > bi.x0 + e && Z < bi.x1 - e)
                    cutters << ringsPath(bi.rings);
                continue;
            }
            if (!bi.merge && !bi.cut)
                continue;                               // 합치기를 끈 돌기 = 다른 부품
            // 깊이 Z 에서 돌기 단면 고리 (s, Z) 의 가로 구간
            QList<double> ss;
            for (int r = 0; r < bi.rings.size(); ++r) {
                const QPolygonF &g = bi.rings.at(r);
                for (int k = 0; k < g.size(); ++k) {
                    const QPointF p = g.at(k), q = g.at((k + 1) % g.size());
                    if ((p.y() > Z) == (q.y() > Z))
                        continue;
                    ss << p.x() + (Z - p.y()) * (q.x() - p.x()) / (q.y() - p.y());
                }
            }
            std::sort(ss.begin(), ss.end());
            const double ang = qDegreesToRadians(bi.angleDeg);
            const QPointF n(std::cos(ang), std::sin(ang)), u(-std::sin(ang), std::cos(ang));
            for (int k = 0; k + 1 < ss.size(); k += 2) {
                if (ss.at(k + 1) - ss.at(k) < 1e-9)
                    continue;
                QPolygonF poly;
                poly << bi.a0 + n * bi.x0 + u * ss.at(k) << bi.a0 + n * bi.x1 + u * ss.at(k)
                     << bi.a0 + n * bi.x1 + u * ss.at(k + 1) << bi.a0 + n * bi.x0 + u * ss.at(k + 1);
                QPainterPath pp;
                pp.addPolygon(poly);
                pp.closeSubpath();
                if (bi.cut)
                    cutters << pp;
                else
                    m = m.isEmpty() ? pp : m.united(pp);
            }
        }
    }
    for (int i = 0; i < cutters.size() && !m.isEmpty(); ++i)
        m = m.subtracted(cutters.at(i));
    if (m.isEmpty())
        return false;
    out = m.simplified().toSubpathPolygons();
    return !out.isEmpty();
}

namespace {
// ─── 이미 뚫린 구멍에 덮인 배치 구멍 빼기 (2026-12-08) ──────────────────────────
//   카운터보어 구멍(Ø33·Ø40) 안으로 축을 배치하면 축 하우징 구멍(축 지름 + 틈, 예 Ø29)이 사용자 구멍 속 빈자리에
//   생겨 재료를 깎지 않는데도 측면도에 원(외형선)으로 그려졌음 — 부품 안보이기를 하면 축 외형처럼 드러남.
//   배치 구멍의 전체 길이에서 같은 축선의 기존 구멍 반지름이 배치 구멍 반지름 이상이면 그 배치 구멍은 뺀다.

// 구멍 입구에서 t 만큼 들어간 곳의 빈자리 반지름 (구멍 밖 = -1)
double holeRadiusAt(const PlateHole &h, double t)
{
    const MyHole &m = h.hole;
    const double len = m.throughHole ? h.thickness : std::min(h.thickness, m.depth);
    if (t < -1e-6 || t > len + 1e-6)
        return -1.0;
    double r = 0.5 * m.diameter;
    if (m.hasCounterbore && t <= m.cbDepth + 1e-6)
        r = std::max(r, 0.5 * m.cbDiameter);
    if (m.hasCountersink) {
        const double half = qDegreesToRadians(0.5 * m.csAngle);
        r = std::max(r, 0.5 * m.csDiameter - t * std::tan(half));
    }
    return r;
}

// 축 방향(도면 X)으로 놓인 구멍인가 — 배치 구멍은 모두 ±X
bool alongX(const PlateHole &h)
{
    return std::fabs(std::fabs(h.dir.x()) - 1.0f) < 1e-4f && std::fabs(h.dir.y()) < 1e-4f && std::fabs(h.dir.z()) < 1e-4f;
}

// 배치 구멍 ph 가 기존 구멍들(others)에 길이 전체가 덮이는가
bool coveredByHoles(const PlateHole &ph, const QList<PlateHole> &others)
{
    if (!alongX(ph))
        return false;
    const double tol = 1e-3;
    QList<const PlateHole *> same;                      // 같은 축선의 기존 구멍
    for (int i = 0; i < others.size(); ++i) {
        const PlateHole &o = others.at(i);
        if (alongX(o) && std::fabs(o.entry.y() - ph.entry.y()) < 0.01 && std::fabs(o.entry.z() - ph.entry.z()) < 0.01)
            same << &o;
    }
    if (same.isEmpty())
        return false;
    const double len = ph.hole.throughHole ? ph.thickness : std::min(ph.thickness, ph.hole.depth);
    if (len <= 1e-9)
        return false;
    // 배치 구멍 길이를 따라 나눠 재봄 (구멍마다 단 끝을 나눔점으로, 사이도 고르게 몇 점 — 접시머리 원뿔용)
    QList<double> cuts{0.0, len};
    if (ph.hole.hasCounterbore && ph.hole.cbDepth > 0.0 && ph.hole.cbDepth < len)
        cuts << ph.hole.cbDepth;
    const double px0 = ph.entry.x(), pd = ph.dir.x();
    for (int i = 0; i < same.size(); ++i) {
        const PlateHole &o = *same.at(i);
        const double olen = o.hole.throughHole ? o.thickness : std::min(o.thickness, o.hole.depth);
        QList<double> ots{0.0, olen};
        if (o.hole.hasCounterbore)
            ots << o.hole.cbDepth;
        for (int k = 0; k < ots.size(); ++k) {
            const double x = o.entry.x() + o.dir.x() * ots.at(k);
            const double t = (x - px0) * pd;            // 배치 구멍 입구에서 잰 거리
            if (t > 0.0 && t < len)
                cuts << t;
        }
    }
    std::sort(cuts.begin(), cuts.end());
    for (int c = 0; c + 1 < cuts.size(); ++c) {
        const double t0 = cuts.at(c), t1 = cuts.at(c + 1);
        if (t1 - t0 < 1e-6)
            continue;
        for (int k = 1; k <= 4; ++k) {
            const double t = t0 + (t1 - t0) * k / 5.0;
            const double need = holeRadiusAt(ph, t);
            const double x = px0 + pd * t;
            double have = -1.0;
            for (int i = 0; i < same.size(); ++i) {
                const PlateHole &o = *same.at(i);
                have = std::max(have, holeRadiusAt(o, (x - o.entry.x()) * o.dir.x()));
            }
            if (have < need - tol)
                return false;
        }
    }
    return true;
}

// 판 구멍 목록 캐시 — 하우징 갱신 한 번(PartPlacement 계산 캐시 범위) 동안만 유효.
//   투상도 준비·뷰마다·단면 외형마다 같은 판의 구멍을 다시 찾으며 도면 전체를 훑던 것을 한 번으로 (속도)
int g_holeCacheGen = -1;
MyGraphicsScene *g_holeCacheScene = nullptr;
QHash<QString, QList<PlateHole>> g_holeCache;
}

QList<PlateHole> PlateView::holes(MyGraphicsScene *scene, const QString &uuid)
{
    if (!PartPlacement::calcCacheActive(scene))
        return computeHoles(scene, uuid);
    if (g_holeCacheGen != PartPlacement::calcCacheGeneration() || g_holeCacheScene != scene) {
        g_holeCache.clear();
        g_holeCacheGen = PartPlacement::calcCacheGeneration();
        g_holeCacheScene = scene;
    }
    QHash<QString, QList<PlateHole>>::const_iterator it = g_holeCache.constFind(uuid);
    if (it != g_holeCache.constEnd())
        return it.value();
    const QList<PlateHole> out = computeHoles(scene, uuid);
    g_holeCache.insert(uuid, out);
    return out;
}

QList<PlateHole> PlateView::computeHoles(MyGraphicsScene *scene, const QString &uuid)
{
    QList<PlateHole> out;
    ExtrudeInfo ei;
    QPointF a0, ref;
    if (!frame(scene, uuid, ei, a0, ref))
        return out;
    const QPainterPath plate = ringsPath(ei.rings);
    const double z0 = ei.x0, z1 = ei.x1;
    const QList<FaceView> fvs = views(scene, uuid);
    const QList<QGraphicsItem *> items = scene->items();

    // 구멍R·구멍P — 정면(판 공간 안) 또는 측면·평면도 안
    QHash<QString, MyHole> specs;
    for (int i = 0; i < items.size(); ++i) {
        const HoleItem *hi = dynamic_cast<const HoleItem *>(items.at(i));
        // 숨긴 투상도 안이라 화면에서만 숨긴 구멍은 계속 판 구멍으로 셈
        if (!hi || (!hi->isVisible() && !hi->data(MECH_CONCEALED_HOLE).toBool()))
            continue;
        const MyHole &mh = hi->holeData();
        const QString gid = hi->data(HOLE_DATA_GROUP_ID).toString();
        if (!gid.isEmpty() && !specs.contains(gid))
            specs.insert(gid, mh);
        const QPointF p = hi->sceneTransform().map(QPointF(mh.position.x, mh.position.y));
        bool placed = false;
        for (int v = 0; v < fvs.size() && !placed; ++v) {
            const FaceView &fv = fvs.at(v);
            if (!fv.poly.containsPoint(p, Qt::OddEvenFill))
                continue;
            // 그 면에서 판 안쪽(−n)으로: 입구 = 그 직선에서 보는 쪽 가장 앞 경계, 두께 = 그 재료 구간
            ViewAxes ax;
            ax.c = fv.center;
            ax.n = fv.n;
            ax.u = fv.u;
            const QPointF d = p - fv.center;
            const double sv = dot2(d, ax.u), Z = -dot2(d, ax.n);
            // 이 깊이 Z 의 재료 모양: 합친 부품이면 Z 를 지나는 판들의 합 − Z 를 지나는 빼기 판
            //   (예전에는 판 A 모양만 봐서 합친 몸체 높이에 놓은 측면 구멍이 판을 못 만나 빠졌음, 2026-11-29)
            QList<QPolygonF> zRings;
            if (!groupRingsAtZ(scene, uuid, ei, Z, zRings))
                continue;
            const QList<double> ws = crossingsW(zRings, a0, ax, sv);
            if (ws.size() < 2)
                continue;
            // 입구 = 보는 쪽 가장 앞 경계. 단면 평면이면 절단 높이 아래 첫 재료 윗면 (보이는 면, 2026-12-05)
            double wTop = ws.last(), wBot = ws.at(ws.size() - 2);
            if (fv.planCut && !segmentBelowCut(ws, fv.wCut, wTop, wBot))
                continue;
            // 뒷면 구멍(대칭 편집의 앞뒤 거울 짝, 2026-12-07): 입구 = 보는 쪽 반대 가장 뒤 경계, 방향 = +n
            const bool far = hi->data(HOLE_DATA_FAR_FACE).toBool();
            const double wIn = far ? ws.first() : wTop;
            const QPointF e2 = a0 + ax.u * sv + ax.n * wIn;
            PlateHole h;
            h.hole = mh;
            h.viewId = fv.viewId;
            h.entry = QVector3D(float(e2.x()), float(e2.y()), float(Z));
            h.dir = far ? QVector3D(float(ax.n.x()), float(ax.n.y()), 0.0f)
                        : QVector3D(float(-ax.n.x()), float(-ax.n.y()), 0.0f);
            h.thickness = far ? ws.at(1) - ws.first() : wTop - wBot;
            h.item = hi;
            out << h;
            placed = true;
        }
        if (placed || !plate.contains(p))
            continue;
        PlateHole h;                                    // 정면(앞면)에서 −Z
        h.hole = mh;
        h.entry = QVector3D(float(p.x()), float(p.y()), float(z1));
        h.dir = QVector3D(0.0f, 0.0f, -1.0f);
        h.thickness = z1 - z0;
        out << h;
    }

    // 정면에 구멍 단면 도구로 그린 옆면 구멍 (방향이 도면 안) → Z = 두께 가운데
    QSet<QString> seen;
    for (int i = 0; i < items.size(); ++i) {
        const QGraphicsItem *gi = items.at(i);
        const QString gid = gi->data(HOLE_SECTION_GROUP_ID).toString();
        if (gid.isEmpty() || !gi->data(MECH_VIEW_ID).toString().isEmpty() || !gi->isVisible() || !specs.contains(gid))
            continue;
        const QPointF top(gi->data(HOLE_SECTION_TOP_X).toDouble(), gi->data(HOLE_SECTION_TOP_Y).toDouble());
        QPointF dir(gi->data(HOLE_SECTION_DIR_X).toDouble(), gi->data(HOLE_SECTION_DIR_Y).toDouble());
        const double dl = std::hypot(dir.x(), dir.y());
        if (dl < 1e-9)
            continue;
        dir /= dl;
        const QString key = QStringLiteral("%1|%2|%3|%4|%5").arg(gid).arg(top.x(), 0, 'f', 4).arg(top.y(), 0, 'f', 4)
                                .arg(dir.x(), 0, 'f', 4).arg(dir.y(), 0, 'f', 4);
        if (seen.contains(key))
            continue;
        seen.insert(key);
        const double thick = gi->data(HOLE_SECTION_MATERIAL_THICKNESS).toDouble();
        const QPointF probe = top + dir * std::max(0.05, std::min(0.5, thick * 0.25));
        if (!plate.contains(probe))
            continue;                                   // 이 판의 재료 안으로 들어가는 구멍만
        // 재료 두께 = 입구에서 구멍 방향으로 다음 판 경계까지 (구멍 단면 태그의 두께는 막힌 탭이면 0·탭 깊이라 쓰지 않음)
        ViewAxes dax;
        dax.n = dir;
        dax.u = QPointF(-dir.y(), dir.x());
        const double wTop = dot2(top - a0, dir);
        const QList<double> ws = crossingsW(ei.rings, a0, dax, dot2(top - a0, dax.u));
        double matLen = 0.0;
        for (int k = 0; k < ws.size() && matLen <= 0.0; ++k)
            if (ws.at(k) > wTop + 1e-6)
                matLen = ws.at(k) - wTop;
        if (matLen <= 0.0)
            matLen = thick;
        if (matLen <= 0.0)
            continue;
        PlateHole h;
        h.hole = specs.value(gid);
        h.entry = QVector3D(float(top.x()), float(top.y()), float((z0 + z1) * 0.5));
        h.dir = QVector3D(float(dir.x()), float(dir.y()), 0.0f);
        h.thickness = matLen;
        h.fromSection = true;
        out << h;
    }
    // 조립 2단계: 배치한 축이 이 단면 하우징의 벽을 지나는 곳의 구멍 (3D 커터·투상도 숨은선이 같은 경로로 나옴)
    //   이미 뚫린 구멍(사용자 구멍) 속 빈자리에만 생기는 배치 구멍은 뺌 — 깎을 재료가 없음 (2026-12-08)
    {
        const QList<PlateHole> existing = out;
        const QList<PlateHole> hh = PartPlacement::housingHoles(scene, uuid);
        for (int i = 0; i < hh.size(); ++i)
            if (!coveredByHoles(hh.at(i), existing))
                out << hh.at(i);
    }
    // CHAMFER 로 넣은 구멍 면 모따기 (판 기록 BoreChamfers — 배치로 생긴 구멍처럼 구멍 객체가 없는 구멍, 2026-12-07)
    BoreChamfer::apply(scene, uuid, out);
    return out;
}

namespace {
// 안쪽 모서리 R 조각의 한 면(alongS = 조각의 s 방향 변이 놓인 면, 아니면 Z 방향 변이 놓인 면)이
//   R 범위(w0~w1) 밖으로도 이어지나 — 이어지면 그 변 위의 선은 앞쪽의 다른 모서리(예: 바닥판 끝 윗모서리)일 수 있어 남김
bool filletFaceGoesOn(const ExtrudeInfo &plate, const QList<ExtrudeInfo> &parts, const ExtrudeInfo &fb, bool alongS);
// 점 p 와 선분 a–b 의 거리
double segDist(const QPointF &p, const QPointF &a, const QPointF &b)
{
    const QPointF ab = b - a;
    const double L2 = ab.x() * ab.x() + ab.y() * ab.y();
    const double t = L2 > 1e-18 ? std::max(0.0, std::min(1.0, ((p - a).x() * ab.x() + (p - a).y() * ab.y()) / L2)) : 0.0;
    return QLineF(p, a + ab * t).length();
}
} // namespace

namespace {
// PlateView::build 의 구멍 앞 단계(판 모서리·돌기 가림) 결과 캐시. 키 = 판·돌기 기록 전부 + 뷰 종류
//   뷰 위치(param)는 키에 넣지 않는다 — param 은 뷰 기준점(ax.c)만 옮기므로, 다른 위치에서 계산한 결과를
//   기준점 차이만큼 평행이동해서 그대로 쓴다 (미리보기 위치와 클릭 위치가 달라도 다시 계산하지 않음, 2026-12-02)
struct BuildCacheEntry {
    ProjDrawing drawing;   // 계산 결과
    QPointF anchor;        // 계산할 때의 뷰 기준점 (ax.c)
};
QHash<QByteArray, BuildCacheEntry> g_buildCache;

// 투상 결과 전체를 d 만큼 평행이동
void translateDrawing(ProjDrawing &pd, const QPointF &d)
{
    QList<QLineF> *lines[3] = {&pd.visible, &pd.hidden, &pd.center};
    for (int l = 0; l < 3; ++l)
        for (int i = 0; i < lines[l]->size(); ++i)
            (*lines[l])[i].translate(d);
    QList<ProjCircle> *circles[2] = {&pd.visibleCircles, &pd.hiddenCircles};
    for (int l = 0; l < 2; ++l)
        for (int i = 0; i < circles[l]->size(); ++i)
            (*circles[l])[i].c += d;
    QList<ProjEllipse> *ellipses[2] = {&pd.visibleEllipses, &pd.hiddenEllipses};
    for (int l = 0; l < 2; ++l)
        for (int i = 0; i < ellipses[l]->size(); ++i)
            (*ellipses[l])[i].c += d;
    QList<ProjTaggedLine> *tagged[2] = {&pd.visibleTagged, &pd.hiddenTagged};
    for (int l = 0; l < 2; ++l)
        for (int i = 0; i < tagged[l]->size(); ++i)
            (*tagged[l])[i].line.translate(d);
}

void keyRings(QDataStream &ds, const QList<QPolygonF> &rings)
{
    ds << qint32(rings.size());
    for (int r = 0; r < rings.size(); ++r) {
        ds << qint32(rings.at(r).size());
        for (int k = 0; k < rings.at(r).size(); ++k)
            ds << rings.at(r).at(k).x() << rings.at(r).at(k).y();
    }
}

void keyInfo(QDataStream &ds, const ExtrudeInfo &e)
{
    ds << e.uuid << e.standalone << e.plateBoss << e.edgeFillet << e.filletS << e.filletZ << e.filletR
       << qint32(e.filletDs) << qint32(e.filletDz) << e.filletPath << e.filletPathClosed << e.filletFront << e.plateFront
       << e.sketchConcealed << e.cut << e.through << e.symmetric << e.host << e.viewId << qint32(e.viewKind) << e.merge
       << e.fromEnd << e.offset << e.depth << e.x0 << e.x1 << e.a0.x() << e.a0.y() << e.angleDeg << qint32(e.boolRole) << e.boolTarget;
    ds << e.occludeOnly << e.filletChamfer << e.chamferS << e.chamferZ;  // 모따기 C (같은 꼭짓점의 R ↔ C 를 구별)
    ds << qint32(e.filletPathPts.size());
    for (int k = 0; k < e.filletPathPts.size(); ++k)
        ds << e.filletPathPts.at(k).x() << e.filletPathPts.at(k).y();
    keyRings(ds, e.rings);
}

QByteArray buildCacheKey(const ExtrudeInfo &ei, int kind, const QPointF &a0, double param, const QString &viewId,
                         const QList<ExtrudeInfo> &bosses)
{
    QByteArray key;
    QDataStream ds(&key, QIODevice::WriteOnly);
    Q_UNUSED(param)                                     // 뷰 위치는 키에 넣지 않음 (평행이동으로 처리)
    ds << qint32(kind) << a0.x() << a0.y() << viewId;
    keyInfo(ds, ei);
    ds << qint32(bosses.size());
    for (int i = 0; i < bosses.size(); ++i)
        keyInfo(ds, bosses.at(i));
    return key;
}

// a0 에서 a1 로 가는 짧은 쪽 각도 차 (−π, π]
double shortSweep(double a0, double a1)
{
    double s = a1 - a0;
    while (s > M_PI)
        s -= 2.0 * M_PI;
    while (s <= -M_PI)
        s += 2.0 * M_PI;
    return s;
}

// 원호–직선 R 을 이 뷰에 그림 (2026-12-05): 조각 자리 안의 선(직선 면의 접점 위쪽 등)을 지우고 R 호 하나를 그림.
//   닿는 원은 하우징 쪽 코드가 따로 그리므로 trimFreeFilletCircles 가 나중에 끊는다
void drawFreeFilletInView(ProjDrawing &out, const ViewAxes &ax, const ExtrudeInfo &fb, double sgn, double tol)
{
    if (fb.rings.isEmpty())
        return;
    QPolygonF vp;
    for (int k = 0; k < fb.rings.first().size(); ++k)
        vp << viewPt(ax, sgn * fb.rings.first().at(k).x(), fb.rings.first().at(k).y());
    const double r = fb.filletR;
    const QPointF ov = viewPt(ax, sgn * fb.filletS, fb.filletZ);
    const QPointF t1 = viewPt(ax, sgn * fb.filletT1.x(), fb.filletT1.y());
    const QPointF t2 = viewPt(ax, sgn * fb.filletT2.x(), fb.filletT2.y());
    const double snapD = std::max(0.1, r * 0.01);
    QList<QLineF> *lists[2] = {&out.visible, &out.hidden};
    for (int l = 0; l < 2; ++l) {
        QList<QLineF> kept;
        for (int k = 0; k < lists[l]->size(); ++k) {
            const QLineF &ln = lists[l]->at(k);
            const double L2 = dot2(ln.p2() - ln.p1(), ln.p2() - ln.p1());
            if (L2 <= 1e-18) {
                kept << ln;
                continue;
            }
            // 조각 변과 만나는 곳 + 접점 T1 에서 나눔
            QList<double> ts{0.0, 1.0};
            for (int q = 0; q < vp.size(); ++q) {
                QPointF hit;
                if (ln.intersects(QLineF(vp.at(q), vp.at((q + 1) % vp.size())), &hit) == QLineF::BoundedIntersection)
                    ts << std::max(0.0, std::min(1.0, dot2(hit - ln.p1(), ln.p2() - ln.p1()) / L2));
            }
            {
                const double t = dot2(t1 - ln.p1(), ln.p2() - ln.p1()) / L2;
                if (t > 0.0 && t < 1.0 && QLineF(ln.pointAt(t), t1).length() < snapD)
                    ts << t;
            }
            std::sort(ts.begin(), ts.end());
            for (int q = 0; q + 1 < ts.size(); ++q) {
                if (ts.at(q + 1) - ts.at(q) < 1e-9)
                    continue;
                QLineF piece(ln.pointAt(ts.at(q)), ln.pointAt(ts.at(q + 1)));
                const QPointF m = piece.center();
                double edgeD = 1e300;
                for (int e = 0; e < vp.size(); ++e)
                    edgeD = std::min(edgeD, segDist(m, vp.at(e), vp.at((e + 1) % vp.size())));
                // 조각 속(호 바깥쪽) = 살이 붙은 자리 → 지움
                const bool inPiece = (vp.containsPoint(m, Qt::OddEvenFill) || edgeD < 0.1) &&
                                     QLineF(m, ov).length() > r + std::max(tol, 1e-6);
                if (inPiece || piece.length() <= tol)
                    continue;
                if (QLineF(piece.p1(), t1).length() < snapD)
                    piece.setP1(t1);
                if (QLineF(piece.p2(), t1).length() < snapD)
                    piece.setP2(t1);
                if (piece.length() > tol)
                    kept << piece;
            }
        }
        *lists[l] = kept;
    }
    // R 호: T1 → T2 짧은 쪽
    double a0 = std::atan2(t1.y() - ov.y(), t1.x() - ov.x());
    double sweep = shortSweep(a0, std::atan2(t2.y() - ov.y(), t2.x() - ov.x()));
    if (sweep < 0.0) {
        a0 += sweep;
        sweep = -sweep;
    }
    ProjEllipse arc;
    arc.c = ov;
    arc.major = QPointF(r, 0.0);
    arc.ratio = 1.0;
    arc.t0 = a0;
    arc.t1 = a0 + sweep;
    arc.full = false;
    arc.extrudeId = fb.uuid;                            // 호를 지우면 이 R 기록도 지움
    out.visibleEllipses << arc;
}
} // namespace

bool PlateView::isCreaseVertex(const QPolygonF &ring, int k)
{
    return isCrease(ring, k);
}

ProjDrawing PlateView::build(const ExtrudeInfo &ei, int kind, const QPointF &a0, double param, bool showHidden,
                             const QList<PlateHole> &holes, const QString &viewId, const QList<ExtrudeInfo> &bossesIn)
{
    ProjDrawing out;
    // 모서리 R 조각은 R 이 호로 보이는 뷰(보는 방향이 R 모서리와 나란한 뷰)에만 그린다.
    //   다른 뷰(평면도 등)에는 R 자리 접선 선·조각 끝선을 그리지 않는다 (제도 관례, 사용자 요청 2026-11-30)
    QList<ExtrudeInfo> bosses;
    QList<ExtrudeInfo> occluders;                       // 가림 판정에만 쓰는 입체 (합친 회전체 몸통)
    QList<ExtrudeInfo> pathFs;                          // 둘레 R (곡면을 따라 휘는 모서리)
    // 이 뷰와 나란한 모서리 R 조각: 가림 판정(느림·캐시)에는 넣지 않고 아래 R 호 단계에서만 씀
    //   (R 호 단계가 조각 자리 선을 자르고 호를 직접 그리므로 결과가 같고, FILLET 할 때마다 뷰 전체를
    //    다시 판정하지 않아도 됨 — 2026-12-01)
    QList<ExtrudeInfo> filletBs;
    {
        ViewAxes vx;
        const bool hasAxes = viewAxes(kind, a0, param, vx);
        for (int i = 0; i < bossesIn.size(); ++i) {
            const ExtrudeInfo &b = bossesIn.at(i);
            if (b.occludeOnly) {
                occluders << b;
                continue;
            }
            if (b.filletPath) {
                pathFs << b;                            // 둘레 R: 아래에서 이 뷰 양 끝 꼭짓점의 R 호로
                continue;
            }
            if (b.edgeFillet && b.filletFront)
                continue;                               // 정면 R: 정면도에서만 호로 보임
            if (b.edgeFillet) {
                const double fa = qDegreesToRadians(b.angleDeg);
                const double along = hasAxes ? dot2(QPointF(std::cos(fa), std::sin(fa)), vx.n) : 0.0;
                if (std::fabs(std::fabs(along) - 1.0) > 1e-6)
                    continue;
                filletBs << b;
                continue;
            }
            bosses << b;
        }
    }
    if (ei.rings.isEmpty())
        return out;
    const QRectF b = ringsBox(ei.rings);
    const double z0 = ei.x0, z1 = ei.x1;
    const double size = std::max(b.width(), b.height());
    const double eps = std::max(1e-9, size * 1e-6);

    // 가림 판정용 입체: 0 = 판, 1.. = 돌기
    QList<Solid> solids;
    solids << plateSolid(ei);
    for (int i = 0; i < bosses.size(); ++i)
        solids << bossSolid(bosses.at(i));
    for (int i = 0; i < occluders.size(); ++i)
        solids << bossSolid(occluders.at(i));           // 돌기 번호(1..) 뒤에 — 모서리는 그리지 않음
    const double tol = std::max(1e-6, size * 1e-5);
    // 가림 판정 시선 길이 — 돌기·합친 판 B 가 판보다 훨씬 두꺼울 수 있어 그 Z 범위까지 포함
    double zLo = z0, zHi = z1;
    for (int i = 0; i < bosses.size(); ++i) {
        zLo = std::min(zLo, bosses.at(i).x0);
        zHi = std::max(zHi, bosses.at(i).x1);
    }
    const double reach = 3.0 * (size + (zHi - zLo));

    if (kind == ProjectionView::Front) {
        // 정면: 돌기 모서리 (판 외곽선과 겹치는 곳은 사용자 선이 있으므로 뺌)
        ViewProj fp;
        fp.front = true;
        fp.toward = QVector3D(0.0f, 0.0f, 1.0f);
        for (int i = 0; i < bosses.size(); ++i)
            if (!bosses.at(i).plateFront && !bosses.at(i).standalone)   // 정면 파내기·합친 판은 사용자가 그린 선이 있음
                addBossEdges(out, solids, i + 1, fp, tol, &ei.rings, reach);
        // 정면: 옆면 구멍(구멍R·구멍P 를 측면·평면도에 놓은 것)을 숨은선 두 줄로 (구멍 단면으로 그린 것은 사용자 선이 있음)
        for (int i = 0; i < holes.size(); ++i) {
            const PlateHole &h = holes.at(i);
            if (h.fromSection || std::fabs(h.dir.z()) > 0.5)
                continue;
            // 회전체 구멍과 같은 모양 (사용자 요청 2026-12-02): 드릴·드릴 끝·탭 나사산·카운터보어 = 숨은선, 축 = 중심선
            //   (예전엔 드릴 지름 숨은선 두 줄만 그려 탭·막힌 구멍 끝이 정면도에 나타나지 않았음)
            const QPointF e(h.entry.x(), h.entry.y());
            const QPointF d(h.dir.x(), h.dir.y());
            // 단면 모서리 R·C 가 있으면 구멍 빼기 모양 그대로 (2026-12-08)
            QList<HoleSectionLine> lines;
            if (h.hole.profileCorners.isEmpty()) {
                lines = HoleSectionGenerator::buildLines(h.hole, e, h.thickness, d);
            } else {
                const double dl = std::hypot(d.x(), d.y());
                const QPointF du = dl > 1e-12 ? d / dl : QPointF(1.0, 0.0), wv(-du.y(), du.x());
                lines = profileSideLines(h.hole, h.thickness);
                for (int k = 0; k < lines.size(); ++k) {
                    const QLineF l = lines.at(k).line;
                    lines[k].line = QLineF(e + du * l.p1().x() + wv * l.p1().y(), e + du * l.p2().x() + wv * l.p2().y());
                }
            }
            for (int k = 0; k < lines.size(); ++k) {
                if (lines.at(k).line.length() < 1e-9)
                    continue;
                if (lines.at(k).role == HoleSectionLineRole::Center)
                    out.center << lines.at(k).line;
                else
                    out.hidden << lines.at(k).line;
            }
        }
        return out;
    }

    ViewAxes ax;
    if (!viewAxes(kind, a0, param, ax))
        return out;
    // 꼭짓점의 뷰 좌표 s 범위 = 외형 사각
    double smin = 0.0, smax = 0.0;
    sRange(ei.rings, a0, ax, smin, smax);
    out.visible << QLineF(viewPt(ax, smin, z0), viewPt(ax, smax, z0)) << QLineF(viewPt(ax, smax, z0), viewPt(ax, smax, z1))
                << QLineF(viewPt(ax, smax, z1), viewPt(ax, smin, z1)) << QLineF(viewPt(ax, smin, z1), viewPt(ax, smin, z0));
    if (ei.revolveCore)
        out.visible.clear();                            // 회전체 재료 속에 묻힌 심 — 선을 그리지 않음 (RevolveCore)

    // 판 모서리·돌기 가림 판정은 구멍과 무관하고 느림(돌기·R 이 많으면 뷰 하나에 수백 ms) →
    //   판·돌기 모양과 뷰가 같으면 지난 결과를 다시 씀 (구멍R·구멍P 를 놓을 때마다 다시 그리는 시간 단축, 2026-12-01)
    //   키는 이 뷰에 쓰는 돌기만(걸러진 bosses) — 이 뷰와 나란하지 않은 모서리 R 을 넣어도 이 뷰 결과는 그대로 씀
    //   viewId 는 이 뷰에 그린 돌기·파내기(b.viewId == viewId)가 있을 때만 결과를 바꾼다 (아래 모서리 생략·열린 변 윤곽).
    //   없으면 빈 viewId 와 결과가 같으므로 키에서 빼서, 미리보기·결과 보고(viewId 없음)와 실제 그리기(새 viewId)가
    //   같은 계산을 나눠 쓰게 한다 — 투상도 하나에 판 투상 계산(~0.9초)을 두 번 하던 것을 한 번으로 (2026-12-02)
    bool viewOwnsBoss = false;
    for (int i = 0; i < bosses.size() && !viewOwnsBoss; ++i)
        viewOwnsBoss = !viewId.isEmpty() && bosses.at(i).viewId == viewId;
    const QByteArray cacheKey = buildCacheKey(ei, kind, a0, param, viewOwnsBoss ? viewId : QString(), bosses + occluders);
    if (g_buildCache.contains(cacheKey)) {
        const BuildCacheEntry &hit = g_buildCache[cacheKey];
        out = hit.drawing;
        translateDrawing(out, ax.c - hit.anchor);       // 계산했던 위치 → 지금 위치
    } else {
        // 꼭짓점마다 두께 방향 선 하나: 꺾인 곳(면과 면의 모서리) 또는 곡선의 s 극값(원통면 윤곽).
        //   그 s 에서 보는 쪽 가장 앞(w 최대)이면 실선, 뒤에 가려지면 숨은선. 오목한 모양·섬도 같은 규칙. (tol = 위 입체 판정과 같음)
        const double ds = std::max(1e-9, size * 1e-6);
        QList<double> visS, hidS;
        for (int r = 0; r < ei.rings.size() && !ei.revolveCore; ++r) {
            const QPolygonF &p = ei.rings.at(r);
            const int nv = p.size();
            if (nv < 3)
                continue;
            for (int k = 0; k < nv; ++k) {
                const QPointF prev = p.at((k + nv - 1) % nv), cur = p.at(k), next = p.at((k + 1) % nv);
                const double sv = dot2(cur - a0, ax.u);
                if (sv <= smin + eps || sv >= smax - eps)
                    continue;                               // 외형선과 겹침
                const QPointF d1 = cur - prev, d2 = next - cur;
                const double l1 = std::hypot(d1.x(), d1.y()), l2 = std::hypot(d2.x(), d2.y());
                if (l1 < eps || l2 < eps)
                    continue;
                const bool crease = isCrease(p, k);          // 쪼갠 호(R)의 꼭짓점은 모서리 아님
                const double sp = dot2(prev - a0, ax.u), sn = dot2(next - a0, ax.u);
                const bool extreme = (sp - sv) * (sn - sv) > 0.0;
                if (!crease && !extreme)
                    continue;
                double front = -1e300;
                for (int sg = -1; sg <= 1; sg += 2) {
                    const QList<double> ws = crossingsW(ei.rings, a0, ax, sv + sg * ds);
                    if (!ws.isEmpty())
                        front = std::max(front, ws.last());
                }
                const bool vis = dot2(cur - a0, ax.n) >= front - tol;
                addUnique(vis ? visS : hidS, sv);
            }
        }
        for (int i = 0; i < visS.size(); ++i)
            out.visible << QLineF(viewPt(ax, visS.at(i), z0), viewPt(ax, visS.at(i), z1));
        for (int i = 0; i < hidS.size(); ++i) {
            bool dup = false;
            for (int j = 0; j < visS.size() && !dup; ++j)
                dup = std::fabs(visS.at(j) - hidS.at(i)) < 1e-6;
            if (!dup)
                out.hidden << QLineF(viewPt(ax, hidS.at(i), z0), viewPt(ax, hidS.at(i), z1));
        }

        // 돌기: 판 실선 중 돌기 뒤에 가려지는 곳은 숨은선으로, 돌기 모서리 추가 (이 뷰에 그린 돌기는 사용자 선이 있어 모서리 생략)
        if (!bosses.isEmpty() || !occluders.isEmpty()) {
            ViewProj vp;
            vp.ax = ax;
            vp.a0 = a0;
            vp.toward = QVector3D(float(ax.n.x()), float(ax.n.y()), 0.0f);
            QList<Solid> bossOnly;                          // 판 선을 가리는 것 = 돌기 (파내기는 가리지 않음)
            for (int j = 1; j < solids.size(); ++j)
                if (!solids.at(j).cut)
                    bossOnly << solids.at(j);
            const QList<QLineF> plateVis = out.visible;
            out.visible.clear();
            // 뷰 가로(u) 방향의 화면 벡터 — 판 선이 u 방향(가로)인지 두께(Z) 방향인지 가르는 데 씀
            const QPointF uScreen = viewPt(ax, 1.0, 0.0) - viewPt(ax, 0.0, 0.0);
            for (int i = 0; i < plateVis.size(); ++i) {
                const QLineF &ln = plateVis.at(i);
                // 이 선의 3D 방향: 화면에서 u 와 나란하면 판 면 위 가로선(u), 아니면 두께 방향(Z)
                const QPointF lv = ln.p2() - ln.p1();
                const double lvl = std::hypot(lv.x(), lv.y()), uvl = std::hypot(uScreen.x(), uScreen.y());
                const bool alongU = lvl > 1e-12 && uvl > 1e-12 && std::fabs(dot2(lv, uScreen)) / (lvl * uvl) > 0.9;
                const QVector3D edgeDir = alongU ? QVector3D(float(ax.u.x()), float(ax.u.y()), 0.0f) : QVector3D(0.0f, 0.0f, 1.0f);
                // 판정이 바뀌는 곳을 이분 탐색으로 정확히 끊는다 (classifyRuns)
                PlateLineClassifier cls{ln, &ax, a0, smin, smax, size, tol, &ei.rings, &solids, &bossOnly, edgeDir, vp.toward};
                QList<StatusRun> runs = classifyRuns(cls, 24, ei.grown);
                refineAtBodies(cls, runs, solids, lvl, vp.toward);
                for (int r = 0; r < runs.size(); ++r) {
                    if (runs.at(r).st == 0)
                        continue;
                    const QLineF piece(ln.pointAt(runs.at(r).t0), ln.pointAt(runs.at(r).t1));
                    if (piece.length() > tol)
                        (runs.at(r).st == 1 ? out.visible : out.hidden) << piece;
                }
            }
            for (int i = 0; i < bosses.size(); ++i)
                if (bosses.at(i).plateFront || viewId.isEmpty() || bosses.at(i).viewId != viewId)
                    addBossEdges(out, solids, i + 1, vp, tol, nullptr, reach);

            // 스케치를 숨긴 관통 파내기: 그린 뷰에는 스케치 윤곽 대신 "열린 변(바깥면과 겹친 변)을 뺀 윤곽"을 그린다
            //   (사용자 요청 2026-11-27 — 판 밑변까지 그린 포켓의 아랫변이 보이지 않게)
            if (!viewId.isEmpty()) {
                // 판 덩어리 바깥 끝 (판 A + 합친 판 B) — 이 뷰의 s, Z
                double zLo = ei.x0, zHi = ei.x1, sLo = smin, sHi = smax;
                for (int j = 0; j < bosses.size(); ++j) {
                    const ExtrudeInfo &m = bosses.at(j);
                    if (!m.standalone || m.cut || m.plateFront)
                        continue;                           // 합친 판 B 만
                    zLo = std::min(zLo, m.x0);
                    zHi = std::max(zHi, m.x1);
                    double ms0 = 0.0, ms1 = 0.0;
                    sRange(m.rings, a0, ax, ms0, ms1);
                    sLo = std::min(sLo, ms0);
                    sHi = std::max(sHi, ms1);
                }
                const double etol = std::max(1e-3, 1e-5 * std::max(sHi - sLo, zHi - zLo));
                for (int i = 0; i < bosses.size(); ++i) {
                    const ExtrudeInfo &b = bosses.at(i);
                    if (!b.cut || !b.sketchConcealed || b.viewId != viewId)
                        continue;
                    for (int r = 0; r < b.rings.size(); ++r) {
                        const QPolygonF &g = b.rings.at(r);
                        // 관통한 쪽(바깥면과 겹친 변)은 선 없음
                        QVector<bool> skip(g.size(), false);
                        for (int k = 0; k < g.size(); ++k)
                            skip[k] = onOuterExtent(g.at(k), g.at((k + 1) % g.size()), zLo, zHi, sLo, sHi, etol);
                        // 뷰 좌표 고리 (viewPt 는 회전·대칭뿐이라 원호는 원호로 남음)
                        QPolygonF vg;
                        for (int k = 0; k < g.size(); ++k)
                            vg << viewPt(ax, g.at(k).x(), g.at(k).y());
                        emitRingOutline(out, vg, skip);
                    }
                }
            }
        }
        if (g_buildCache.size() > 64)
            g_buildCache.clear();                   // 오래된 모양이 쌓이지 않게
        BuildCacheEntry entry;
        entry.drawing = out;
        entry.anchor = ax.c;
        g_buildCache.insert(cacheKey, entry);
    }

    // 구멍
    for (int i = 0; i < holes.size(); ++i) {
        const PlateHole &h = holes.at(i);
        if (!viewId.isEmpty() && h.viewId == viewId)
            continue;                                   // 이 뷰에 사용자가 놓은 구멍
        const double r = h.hole.diameter * 0.5, L = holeLength(h);
        const QVector3D e = h.entry, d = h.dir;
        const QVector3D f = e + d * float(L);
        const QPointF e2(e.x(), e.y()), f2(f.x(), f.y()), d2(d.x(), d.y());
        const double se = dot2(e2 - a0, ax.u), sf = dot2(f2 - a0, ax.u);
        const double dn = dot2(d2, ax.n);
        if (std::fabs(dn) > 0.9) {                      // 보는 방향과 나란함 → 원 (그 면에서 들어가면 실선)
            const bool open = h.hole.throughHole || dn < 0.0;
            (open ? out.visibleCircles : out.hiddenCircles) << ProjCircle{viewPt(ax, se, e.z()), r};
            // 카운터보어: 입구 쪽에서 보면 실선, 반대쪽에서 보면 숨은선
            if (h.hole.hasCounterbore && h.hole.cbDiameter > h.hole.diameter)
                (dn < 0.0 ? out.visibleCircles : out.hiddenCircles)
                    << ProjCircle{viewPt(ax, se, e.z()), h.hole.cbDiameter * 0.5};
        } else if (std::fabs(d.z()) > 0.9) {            // 앞면 구멍 (Z 방향) → s ± r 숨은선
            for (int sg = -1; sg <= 1; sg += 2)
                out.hidden << QLineF(viewPt(ax, se + sg * r, e.z()), viewPt(ax, se + sg * r, f.z()));
        } else if (std::fabs(sf - se) > 1e-6) {          // 도면 안 방향(비스듬해도) → 옆에서 본 구멍 모양 숨은선
            // 회전체 구멍과 같은 모양 (사용자 요청 2026-12-02): 드릴·드릴 끝·탭 나사산·카운터보어 = 숨은선, 축 = 중심선.
            //   구멍 단면 선(로컬: 입구 원점, 깊이 +x, 폭 y)을 이 뷰 좌표 (s, Z) 로 옮김 — 깊이는 뷰에 투영된 비율로 줄임
            const double k = (sf - se) / std::max(1e-12, std::fabs(L) > 1e-12 ? L : 1.0);
            // 단면 모서리 R·C 가 있으면 구멍 빼기 모양 그대로 — 평면도 숨은선에도 R (2026-12-08)
            const QList<HoleSectionLine> lines =
                (h.hole.profileCorners.isEmpty() &&
                 !(h.fromSection && (h.hole.edgeChamfer > 0.0 || h.hole.exitChamfer > 0.0)))   // 배치 구멍 모따기 C 도
                    ? HoleSectionGenerator::buildLines(h.hole, QPointF(0.0, 0.0), h.thickness, QPointF(1.0, 0.0))
                    : profileSideLines(h.hole, h.thickness);
            for (int i2 = 0; i2 < lines.size(); ++i2) {
                const QLineF &ln = lines.at(i2).line;
                const QLineF v(viewPt(ax, se + ln.p1().x() * k, e.z() + ln.p1().y()),
                               viewPt(ax, se + ln.p2().x() * k, e.z() + ln.p2().y()));
                if (v.length() < 1e-9)
                    continue;
                if (lines.at(i2).role == HoleSectionLineRole::Center)
                    out.center << v;
                else
                    out.hidden << v;
            }
            (void)r;
        }
    }
    // 안쪽 모서리 R 조각(살 붙이기)은 판과 한 덩어리 — 조각 속에 묻힌 판 선은 숨은선이 아니라 없앤다
    //   (R 방향과 나란히 보는 뷰: 조각 단면이 그대로 보이는 측면도 등. 예전엔 몸체 옆선 끝이 짧은 점선으로 남았음)
    //   바깥 모서리 R(깎기)은 이 뷰에서 R 호 전체를 직접 그리고, 조각 자리 안·호 위에 남은 선은 지운다
    //   (깎는 조각의 끝면 윤곽만 그리면 끝 부분 윗면이 낮을 때 호 윗부분이 잘려 보였고,
    //    깎이지 않은 얇은 끝 조각의 뾰족한 모서리 선도 남았음 — 2026-11-30)
    QList<ExtrudeInfo> arcFs = filletBs;
    // 둘레 R: 경로가 이 뷰의 가로(s) 양 끝(판 윤곽 끝)을 지나면 그 꼭짓점(윗면/아랫면)이 R 호로 보임
    if (!pathFs.isEmpty()) {
        double psMin = 1e300, psMax = -1e300;           // 판 윤곽의 s 범위 (판 A + 합친 판)
        {
            double a = 0.0, b = 0.0;
            sRange(ei.rings, a0, ax, a, b);
            psMin = std::min(psMin, a);
            psMax = std::max(psMax, b);
            for (int i = 0; i < bosses.size(); ++i)
                if (bosses.at(i).standalone && !bosses.at(i).cut) {
                    sRange(bosses.at(i).rings, a0, ax, a, b);
                    psMin = std::min(psMin, a);
                    psMax = std::max(psMax, b);
                }
        }
        for (int i = 0; i < pathFs.size(); ++i) {
            const ExtrudeInfo &pf = pathFs.at(i);
            const int n = pf.filletPathPts.size();
            int kMin = -1, kMax = -1;
            double sMin = 1e300, sMax = -1e300;
            for (int k = 0; k < n; ++k) {
                const double sv = dot2(pf.filletPathPts.at(k) - a0, ax.u);
                if (sv < sMin) { sMin = sv; kMin = k; }
                if (sv > sMax) { sMax = sv; kMax = k; }
            }
            const int ks[2] = {kMin, kMax};
            const double svs[2] = {sMin, sMax}, ps[2] = {psMin, psMax};
            for (int e = 0; e < 2; ++e) {
                const int k = ks[e];
                if (k < 0 || std::fabs(svs[e] - ps[e]) > 0.05)
                    continue;                           // 경로 끝이 판 윤곽 끝이 아님
                if (!pf.filletPathClosed && (k == 0 || k == n - 1))
                    continue;                           // 열린 경로의 끝점 = 곡면 앞에서 끝남 — 꼭짓점 R 아님
                ExtrudeInfo f2;
                f2.edgeFillet = true;
                f2.uuid = pf.uuid;                      // 호를 지우면 이 둘레 R 기록을 지움
                f2.cut = true;
                f2.filletR = pf.filletR;
                f2.filletS = svs[e];
                f2.filletZ = pf.filletZ;
                f2.filletDs = e == 1 ? -1 : 1;          // 재료 쪽 (윤곽 끝에서 안쪽)
                f2.filletDz = pf.filletDz;
                f2.angleDeg = qRadiansToDegrees(std::atan2(ax.n.y(), ax.n.x()));   // 이 뷰와 나란함
                f2.rings = QList<QPolygonF>{PlateView::filletRing(f2.filletS, f2.filletZ, f2.filletDs, f2.filletDz,
                                                                  f2.filletR, 0.05)};
                arcFs << f2;
            }
        }
    }
    // R 가림 판정용 입체: 판·돌기 + 깎는 모서리 R 조각 (깎인 자리는 빈 곳 — 빠뜨리면 바깥 R 바로 밖 점이 재료로 보여
    //   받침판 테두리 R 까지 숨은선이 됐음, 2026-12-05 사용자 보고)
    QList<Solid> occSolids = solids;
    for (int i = 0; i < arcFs.size(); ++i) {
        const ExtrudeInfo &fc = arcFs.at(i);
        if (fc.edgeFillet && fc.cut && !fc.filletFront && !fc.filletPath && !fc.filletFree && !fc.rings.isEmpty() && fc.x1 - fc.x0 > 1e-6)
            occSolids << bossSolid(fc);
    }
    for (int i = 0; i < arcFs.size(); ++i) {
        const ExtrudeInfo &fb = arcFs.at(i);
        if (!fb.edgeFillet || fb.rings.isEmpty())
            continue;
        const double fa = qDegreesToRadians(fb.angleDeg);
        const double along = dot2(QPointF(std::cos(fa), std::sin(fa)), ax.n);
        if (std::fabs(std::fabs(along) - 1.0) > 1e-6)
            continue;
        const double sgn = along > 0.0 ? 1.0 : -1.0;     // 반대쪽에서 보면 가로 방향 s 가 뒤집힘
        if (fb.filletFree) {
            drawFreeFilletInView(out, ax, fb, sgn, tol);  // 원호–직선 R (사분면 R 이 아님)
            continue;
        }
        QPolygonF vp;
        for (int k = 0; k < fb.rings.first().size(); ++k)
            vp << viewPt(ax, sgn * fb.rings.first().at(k).x(), fb.rings.first().at(k).y());
        // R 호 (뷰 좌표): 중심 cv, 반지름 r. 안쪽·바깥 R 모두 이 뷰에서는 호 하나로 그린다
        //   (조각 고리의 꺾은선을 그대로 그리면 짧은 직선 16 개라 TRIM 이 그 사이에서 잘렸음 — 2026-11-30)
        const double r = fb.filletR;
        const QPointF cc(fb.filletS + fb.filletDs * r, fb.filletZ + fb.filletDz * r);   // 호 중심 (s, Z)
        const QPointF cv = viewPt(ax, sgn * cc.x(), cc.y());
        const double tolA = std::max(tol * 20.0, r * 1e-3);
        // 접점 두 개 (s 쪽 면 / Z 쪽 면)
        //   모따기 C (2026-12-07): 빗변 두 끝 — Z 쪽 면 위 (s + ds·a, z) · s 쪽 면 위 (s, z + dz·b)
        const bool chamfer = fb.filletChamfer;
        const QPointF q0 = chamfer ? viewPt(ax, sgn * (fb.filletS + fb.filletDs * fb.chamferS), fb.filletZ)
                                   : viewPt(ax, sgn * cc.x(), cc.y() - fb.filletDz * r);
        const QPointF q1 = chamfer ? viewPt(ax, sgn * fb.filletS, fb.filletZ + fb.filletDz * fb.chamferZ)
                                   : viewPt(ax, sgn * (cc.x() - fb.filletDs * r), cc.y());
        // 모따기: 꼭짓점 쪽 판정용 빗변 (뷰 좌표) — 빗변에서 꼭짓점 쪽이 조각 자리
        const QPointF cornerPt = viewPt(ax, sgn * fb.filletS, fb.filletZ);
        const QLineF hyp(q0, q1);
        double cornerSide = 0.0;                        // 꼭짓점이 빗변의 어느 쪽인가 (부호)
        if (chamfer && hyp.length() > 1e-12) {
            const QPointF hd = q1 - q0;
            cornerSide = (hd.x() * (cornerPt.y() - q0.y()) - hd.y() * (cornerPt.x() - q0.x())) > 0.0 ? 1.0 : -1.0;
        }
        const double snapD = std::max(0.1, r * 0.01);   // 이 안의 선 끝은 접점에 정확히 맞춤
        // 호가 이어 줄 면 선(접점에 닿는 선)이 숨은선뿐이면 호도 숨은선 (예: 평면도에서 속 빈 공간 모서리에 넣은 R)
        bool arcHidden = false;
        {
            bool nearVis = false, nearHid = false;
            const QList<QLineF> *src[2] = {&out.visible, &out.hidden};
            for (int l = 0; l < 2; ++l)
                for (int k = 0; k < src[l]->size(); ++k) {
                    const QLineF &ln = src[l]->at(k);
                    if (segDist(q0, ln.p1(), ln.p2()) < snapD || segDist(q1, ln.p1(), ln.p2()) < snapD)
                        (l == 0 ? nearVis : nearHid) = true;
                }
            arcHidden = nearHid && !nearVis;
        }
        // 앞쪽 재료에 가려진 R (2026-12-05, 사용자 보고: 오른쪽 측면도에서 넣은 리브 아래 R 이 왼쪽 측면도에도 실선 R 로
        //   그려졌음 — 3D 에서는 가운데 리브 너머에만 R 이 있어 왼쪽에서는 보이지 않음).
        //   R 면 바로 바깥(빈 곳) 점에서 보는 쪽으로 시선을 쏴 R 범위 여러 곳에서 모두 재료에 막히면 가려진 R:
        //   호는 숨은선으로, 앞쪽 모서리 선(가린 재료의 선)은 지우지 않는다
        bool occl = false;
        if (!fb.filletFront && fb.x1 - fb.x0 > 1e-6) {
            const QPointF nf(std::cos(fa), std::sin(fa)), uf(-nf.y(), nf.x());
            // 호 가운데 방향 (중심 → 꼭짓점) 으로 r ∓ δ: 안쪽 R 은 중심 쪽(빈 곳), 바깥 R 은 꼭짓점 쪽(빈 곳)
            const QPointF dm = QPointF(fb.filletS, fb.filletZ) - cc;
            const double dl = std::hypot(dm.x(), dm.y());
            if (dl > 1e-9) {
                const double rr = fb.cut ? r + std::max(0.05, r * 0.02) : r - std::max(0.05, r * 0.02);
                QPointF pm = cc + dm / dl * rr;         // (s, Z)
                if (chamfer) {
                    // 모따기: 빗변 가운데에서 빈 곳 쪽으로 조금 (깎기 = 꼭짓점 쪽, 살 붙이기 = 반대쪽)
                    const QPointF hm(fb.filletS + fb.filletDs * fb.chamferS * 0.5, fb.filletZ + fb.filletDz * fb.chamferZ * 0.5);
                    const QPointF toCorner = QPointF(fb.filletS, fb.filletZ) - hm;
                    const double tl = std::hypot(toCorner.x(), toCorner.y());
                    const double dd = std::max(0.05, r * 0.02);
                    pm = tl > 1e-9 ? hm + toCorner / tl * (fb.cut ? dd : -dd) : hm;
                }
                const QVector3D toward(float(ax.n.x()), float(ax.n.y()), 0.0f);
                bool anyClear = false;
                const int nS = 5;
                for (int k = 0; k < nS && !anyClear; ++k) {
                    const double w = fb.x0 + (fb.x1 - fb.x0) * (k + 0.5) / nS;
                    const QPointF xy = fb.a0 + uf * pm.x() + nf * w;
                    if (!occluded(occSolids, QVector3D(float(xy.x()), float(xy.y()), float(pm.y())), toward, tol, reach))
                        anyClear = true;
                }
                occl = !anyClear;
            }
        }
        if (occl)
            arcHidden = true;
        // 안쪽 R: 조각의 두 직선 변 중 R 범위 밖으로 이어지는 면 위의 변 (그 위 선은 앞쪽 다른 모서리일 수 있어 남김)
        const QPointF cornerV = viewPt(ax, sgn * fb.filletS, fb.filletZ);
        const bool keepS = !fb.cut && filletFaceGoesOn(ei, bosses, fb, true);
        const bool keepZ = !fb.cut && filletFaceGoesOn(ei, bosses, fb, false);
        QList<QLineF> *lists[2] = {&out.visible, &out.hidden};
        for (int l = occl ? 1 : 0; l < 2; ++l) {         // 가려진 R: 실선(앞쪽 재료의 모서리)은 그대로
            QList<QLineF> kept;
            for (int k = 0; k < lists[l]->size(); ++k) {
                const QLineF &ln = lists[l]->at(k);
                // 호 위의 꺾은선 조각 (조각 외형) → 아래에서 호 하나로 다시 그림
                const QPointF m0 = ln.center();
                if (!chamfer && std::fabs(QLineF(ln.p1(), cv).length() - r) < tolA && std::fabs(QLineF(ln.p2(), cv).length() - r) < tolA &&
                    QLineF(m0, cv).length() <= r + tolA && vp.boundingRect().adjusted(-tolA, -tolA, tolA, tolA).contains(m0))
                    continue;
                // 조각 경계에서 선을 나눠, 조각 자리 안(호 바깥쪽) 부분만 버림 — 면 선이 접점에서 정확히 끝나게
                QList<double> ts{0.0, 1.0};
                for (int q = 0; q < vp.size(); ++q) {
                    QPointF hit;
                    if (ln.intersects(QLineF(vp.at(q), vp.at((q + 1) % vp.size())), &hit) == QLineF::BoundedIntersection) {
                        const double L2 = dot2(ln.p2() - ln.p1(), ln.p2() - ln.p1());
                        if (L2 > 1e-18)
                            ts << std::max(0.0, std::min(1.0, dot2(hit - ln.p1(), ln.p2() - ln.p1()) / L2));
                    }
                }
                // 접점이 선 위(가까이)에 있으면 거기서도 나눔 (면 선은 원에 접하므로 교점 계산으로는 잘 안 잡힘)
                {
                    const QPointF tp[2] = {q0, q1};
                    const double L2 = dot2(ln.p2() - ln.p1(), ln.p2() - ln.p1());
                    for (int e = 0; e < 2 && L2 > 1e-18; ++e) {
                        const double t = dot2(tp[e] - ln.p1(), ln.p2() - ln.p1()) / L2;
                        if (t > 0.0 && t < 1.0 && QLineF(ln.pointAt(t), tp[e]).length() < snapD)
                            ts << t;
                    }
                }
                std::sort(ts.begin(), ts.end());
                for (int q = 0; q + 1 < ts.size(); ++q) {
                    if (ts.at(q + 1) - ts.at(q) < 1e-9)
                        continue;
                    const QLineF piece(ln.pointAt(ts.at(q)), ln.pointAt(ts.at(q + 1)));
                    const QPointF m = piece.center();
                    // 조각 변은 면 밖으로 조금 내밀어져 있어(불리언용) 그 변 위 선도 안으로 봄
                    double edgeD = 1e300;
                    for (int e = 0; e < vp.size(); ++e) {
                        const QPointF pa = vp.at(e), ab = vp.at((e + 1) % vp.size()) - pa;
                        const double L2 = dot2(ab, ab);
                        const double t = L2 > 1e-18 ? std::max(0.0, std::min(1.0, dot2(m - pa, ab) / L2)) : 0.0;
                        edgeD = std::min(edgeD, QLineF(m, pa + ab * t).length());
                    }
                    // 호 바깥쪽이면 조각 자리 (원에 아주 가까운 조각도 — 접점 위로 남던 0.66 mm 선)
                    bool inPiece = (vp.containsPoint(m, Qt::OddEvenFill) || edgeD < 0.1) &&
                                   QLineF(m, cv).length() > r + std::max(tol, 1e-6);
                    if (chamfer) {
                        // 모따기: 빗변에서 꼭짓점 쪽 (삼각형 조각 자리) 이면 버림
                        const QPointF hd = q1 - q0;
                        const double hl = std::hypot(hd.x(), hd.y());
                        const double side = hl > 1e-12 ? (hd.x() * (m.y() - q0.y()) - hd.y() * (m.x() - q0.x())) / hl : 0.0;
                        inPiece = (vp.containsPoint(m, Qt::OddEvenFill) || edgeD < 0.1) &&
                                  side * cornerSide > std::max(tol, 1e-6);
                    }
                    if (inPiece && (keepS || keepZ)) {
                        const double near = std::max(0.1, tol * 10.0);
                        if ((keepS && segDist(piece.p1(), cornerV, q0) < near && segDist(piece.p2(), cornerV, q0) < near) ||
                            (keepZ && segDist(piece.p1(), cornerV, q1) < near && segDist(piece.p2(), cornerV, q1) < near))
                            inPiece = false;                    // 이어지는 면 위의 선 — 남김
                    }
                    if (inPiece || piece.length() <= tol)
                        continue;
                    // 선 끝이 접점 가까이면 접점에 정확히 (윗선이 접점 0.024 mm 앞에서 끝나던 틈)
                    QLineF fixed = piece;
                    const QPointF tp[2] = {q0, q1};
                    for (int e = 0; e < 2; ++e) {
                        if (QLineF(fixed.p1(), tp[e]).length() < snapD)
                            fixed.setP1(tp[e]);
                        if (QLineF(fixed.p2(), tp[e]).length() < snapD)
                            fixed.setP2(tp[e]);
                    }
                    if (fixed.length() > tol)
                        kept << fixed;
                }
            }
            *lists[l] = kept;
        }
        if (chamfer) {
            // 모서리 C: 빗변 직선 하나 (지우면 이 모따기 기록도 지움)
            if (hyp.length() > tol) {
                ProjTaggedLine tl;
                tl.line = hyp;
                tl.extrudeId = fb.uuid;
                (arcHidden ? out.hiddenTagged : out.visibleTagged) << tl;
            }
            continue;
        }
        // 호 하나: 시작 = 접점 (s 쪽 면), 끝 = 접점 (Z 쪽 면), 반시계로 90°
        double a0 = std::atan2(q0.y() - cv.y(), q0.x() - cv.x()), a1 = std::atan2(q1.y() - cv.y(), q1.x() - cv.x());
        double sweep = a1 - a0;
        while (sweep > M_PI)
            sweep -= 2.0 * M_PI;
        while (sweep <= -M_PI)
            sweep += 2.0 * M_PI;
        if (sweep < 0.0) {
            a0 = a1;
            sweep = -sweep;
        }
        ProjEllipse arc;
        arc.c = cv;
        arc.major = QPointF(r, 0.0);
        arc.ratio = 1.0;
        arc.t0 = a0;
        arc.t1 = a0 + sweep;
        arc.full = false;
        arc.extrudeId = fb.uuid;                        // 호를 지우면 이 R 기록도 지움 (ProjectionView::syncAfterErase)
        (arcHidden ? out.hiddenEllipses : out.visibleEllipses) << arc;
    }
    if (!showHidden) {
        out.hidden.clear();
        out.hiddenCircles.clear();
        out.hiddenEllipses.clear();
        out.hiddenTagged.clear();
    } else {
        // 보이는 선과 같은 자리에 겹친 숨은선은 뺀다 (제도 관례: 실선이 우선).
        //   예: 좌측면도에서 판 윗선 위에 반대편 블록 모서리 숨은선이 겹쳐 점선이 함께 보였음
        out.hidden = dropHiddenOnVisible(out.hidden, out.visible, tol * 10.0);
        // 보이는 호와 같은 자리의 숨은 호도 뺀다 (2026-12-05 사용자 보고: 리브 한 면에 앞·뒤 R 이 둘 다 있으면
        //   앞 R 은 실선, 뒤 R 은 가려져 숨은선 — 둘이 같은 자리에 겹쳐 실선 R 이 숨은선 색으로 보였음)
        out.hiddenEllipses = dropHiddenArcOnVisible(out.hiddenEllipses, out.visibleEllipses, tol * 10.0);
    }
    // 다른 보이는 선에 완전히 포함되는 보이는 선은 뺀다 (같은 자리에 선이 두 번 — 예: 측면도 몸체 아래 바닥판 윗선)
    {
        const double ct = std::max(tol * 10.0, 1e-4);
        QList<QLineF> kept;
        for (int i = 0; i < out.visible.size(); ++i) {
            const QLineF &a = out.visible.at(i);
            bool covered = false;
            for (int j = 0; j < out.visible.size() && !covered; ++j) {
                if (j == i)
                    continue;
                const QLineF &b = out.visible.at(j);
                if (b.length() + 1e-12 < a.length() || (b.length() - a.length() < 1e-12 && j > i))
                    continue;                           // 같은 길이 둘이면 하나는 남김
                covered = segDist(a.p1(), b.p1(), b.p2()) < ct && segDist(a.p2(), b.p1(), b.p2()) < ct;
            }
            if (!covered)
                kept << a;
        }
        out.visible = kept;
    }
    return out;
}

bool PlateView::faceAt(MyGraphicsScene *scene, const QString &uuid, const QPointF &pos, double &normalDeg,
                       QLineF *edge, double maxDist)
{
    ExtrudeInfo ei;
    QPointF a0, ref;
    if (!frame(scene, uuid, ei, a0, ref))
        return false;
    double best = 1e300;
    QLineF bestEdge;
    for (int r = 0; r < ei.rings.size(); ++r) {
        const QPolygonF &p = ei.rings.at(r);
        for (int k = 0; k < p.size(); ++k) {
            const QPointF a = p.at(k), b = p.at((k + 1) % p.size());
            const QPointF d = b - a;
            const double len2 = dot2(d, d);
            if (len2 < 1e-12)
                continue;
            const double t = std::max(0.0, std::min(1.0, dot2(pos - a, d) / len2));
            const QPointF q = a + d * t;
            const double dist = std::hypot(pos.x() - q.x(), pos.y() - q.y());
            if (dist < best) {
                best = dist;
                bestEdge = QLineF(a, b);
            }
        }
    }
    if (best > 1e299 || (maxDist > 0.0 && best > maxDist))
        return false;
    // 고리 방향 정리됨 (바깥 = 반시계, 섬 = 시계) → 변 a→b 의 오른쪽이 늘 재료 바깥
    const QPointF d = bestEdge.p2() - bestEdge.p1();
    normalDeg = qRadiansToDegrees(std::atan2(-d.x(), d.y()));
    if (edge)
        *edge = bestEdge;
    return true;
}

bool PlateView::viewAt(MyGraphicsScene *scene, const QPointF &pos, QString &plateUuid, FaceView &view)
{
    if (!scene)
        return false;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechExtrude") || !it.value().props.value(QStringLiteral("Standalone")).toBool())
            continue;
        const QList<FaceView> fvs = views(scene, it.key());
        for (int i = 0; i < fvs.size(); ++i)
            if (fvs.at(i).poly.containsPoint(pos, Qt::OddEvenFill)) {
                plateUuid = it.key();
                view = fvs.at(i);
                return true;
            }
    }
    return false;
}

namespace {
// 돌기 밑면을 둥근 회전체 면까지 내리기 (2026-12-28, 사용자 보고: 회전체 위 돌기가 중심에서 멀어질수록 뜸).
//   받침 면 계산은 회전체를 가운데 단면(가장 높은 자리)으로만 보므로, 스케치 안 점마다 그 깊이(Z)의 실제 단면을 다시 잰다.
//   revs = 합친 회전체, rings = 스케치 (s, Z), solids = 회전체 아닌 받침(판·받침 돌기)과 그 Z 범위. 반환 = 가장 낮은 면의 w, 해당 없으면 wCrest 그대로.
//   속 구멍을 메우지 않게 맨 위 재료(벽)의 아랫면보다 더 내려가지는 않는다 (벽보다 많이 떨어지는 큰 돌기는 거기까지)
struct FlatSupport {
    QList<QPolygonF> rings;
    double z0 = 0.0, z1 = 0.0;
};

double roundSeat(MyGraphicsScene *scene, const QList<ExtrudeInfo> &revs, const QList<QPolygonF> &rings, const QPointF &a0,
                 const ViewAxes &ax, const PlateView::FaceView &fv, const QList<FlatSupport> &solids, double wCrest, bool &onRound)
{
    onRound = false;                                    // 회전체 둥근 면에 얹혔는가
    double wLow = wCrest, wallMax = -1e300;
    double smin = 1e300, smax = -1e300, zmin = 1e300, zmax = -1e300;
    for (int r = 0; r < rings.size(); ++r)
        for (int k = 0; k < rings.at(r).size(); ++k) {
            smin = std::min(smin, rings.at(r).at(k).x());
            smax = std::max(smax, rings.at(r).at(k).x());
            zmin = std::min(zmin, rings.at(r).at(k).y());
            zmax = std::max(zmax, rings.at(r).at(k).y());
        }
    for (int m = 0; m < revs.size(); ++m) {
        // 축 방향에서 보는 뷰(측면도)면 끝면이 평평함 → 내릴 것 없음
        if (std::fabs(dot2(PartPlacement::revolveAxisDir(scene, revs.at(m).uuid), ax.n)) > 0.999)
            continue;
        const double z0 = std::max(zmin, revs.at(m).x0), z1 = std::min(zmax, revs.at(m).x1);
        if (z1 - z0 < 1e-6)
            continue;
        // 스케치와 안 겹치거나 절단면 위로 지나가는 회전체는 볼 것 없음 (단면 A-A 의 받침 돌기마다 재던 시간을 아낌)
        double rs0 = 1e300, rs1 = -1e300, rw0 = 1e300;
        for (int r = 0; r < revs.at(m).rings.size(); ++r)
            for (int k = 0; k < revs.at(m).rings.at(r).size(); ++k) {
                const QPointF d = revs.at(m).rings.at(r).at(k) - a0;
                rs0 = std::min(rs0, dot2(d, ax.u));
                rs1 = std::max(rs1, dot2(d, ax.u));
                rw0 = std::min(rw0, dot2(d, ax.n));
            }
        if (rs1 < smin + 1e-6 || rs0 > smax - 1e-6 || (fv.planCut && rw0 > fv.wCut - 1e-6))
            continue;
        PartPlacement::CacheScope cache(scene);         // 층마다 원본 단면·윤곽 기록을 다시 풀지 않게 (읽기만 함)
        // 깊이 층: 둥근 면은 가장자리에서 가장 많이 내려가므로 양 끝을 촘촘히 (끝 자리 포함)
        const int NZ = 16, NS = 8;
        const double in = std::min(1e-5, 0.01 * (z1 - z0));
        for (int a = 0; a <= NZ; ++a) {
            const double z = std::min(z1 - in, std::max(z0 + in, 0.5 * (z0 + z1) - 0.5 * (z1 - z0) * std::cos(M_PI * a / NZ)));
            // 이 깊이에서 스케치가 차지하는 s 구간들 (고리와 만나는 곳을 둘씩)
            QList<double> ss;
            for (int r = 0; r < rings.size(); ++r)
                for (int k = 0; k < rings.at(r).size(); ++k) {
                    const QPointF p = rings.at(r).at(k), q = rings.at(r).at((k + 1) % rings.at(r).size());
                    if ((p.y() > z) != (q.y() > z))
                        ss << p.x() + (z - p.y()) / (q.y() - p.y()) * (q.x() - p.x());
                }
            std::sort(ss.begin(), ss.end());
            if (ss.size() < 2)
                continue;
            const QList<QPolygonF> sl = PartPlacement::revolveSliceAt(scene, revs.at(m).uuid, z).toSubpathPolygons();
            for (int g = 0; g + 1 < ss.size() && !sl.isEmpty(); g += 2)
                for (int k = 0; k <= NS; ++k) {
                    const double e = std::min(1e-5, 0.01 * (ss.at(g + 1) - ss.at(g)));
                    const double s = ss.at(g) + e + (ss.at(g + 1) - ss.at(g) - 2.0 * e) * k / NS;
                    const QList<double> ws = crossingsW(sl, a0, ax, s);
                    if (ws.size() < 2)
                        continue;                       // 회전체 밖으로 나간 자리
                    double top = ws.last(), bottom = ws.at(ws.size() - 2);
                    if (fv.planCut) {
                        if (!segmentBelowCut(ws, fv.wCut, top, bottom))
                            continue;
                        if (top > fv.wCut - 1e-6) {
                            onRound = false;
                            return wCrest;              // 절단면이 회전체를 자름 → 평평한 잘린 면
                        }
                    }
                    // 그 자리를 더 높은 판·받침 돌기가 덮고 있으면 거기에 붙음
                    bool covered = false;
                    for (int f = 0; f < solids.size() && !covered; ++f) {
                        if (z < solids.at(f).z0 || z > solids.at(f).z1)
                            continue;
                        const QList<double> fs = crossingsW(solids.at(f).rings, a0, ax, s);
                        double ft = fs.isEmpty() ? -1e300 : fs.last(), fb = 0.0;
                        if (fv.planCut && !segmentBelowCut(fs, fv.wCut, ft, fb))
                            ft = -1e300;
                        covered = ft >= top - 1e-9;
                    }
                    if (covered)
                        continue;
                    onRound = true;
                    wLow = std::min(wLow, top);
                    wallMax = std::max(wallMax, bottom);
                }
        }
    }
    return std::min(wCrest, std::max(wLow, wallMax + 2.0 * kBossOverlap));
}
} // namespace

bool PlateView::bossSection(MyGraphicsScene *scene, const QString &plateUuid, const QString &viewId,
                            const QPainterPath &region, double depth, bool merge, ExtrudeInfo &info,
                            const QStringList &bases)
{
    ExtrudeInfo pe;
    QPointF a0, ref;
    if (!frame(scene, plateUuid, pe, a0, ref))
        return false;
    const QList<FaceView> fvs = views(scene, plateUuid);
    const FaceView *fv = nullptr;
    for (int i = 0; i < fvs.size() && !fv; ++i)
        if (fvs.at(i).viewId == viewId)
            fv = &fvs.at(i);
    if (!fv)
        return false;
    ViewAxes ax;
    ax.c = fv->center;
    ax.n = fv->n;
    ax.u = fv->u;
    // 도면 → (s, Z)
    QList<QPolygonF> rings;
    const QList<QPolygonF> polys = region.toSubpathPolygons();
    for (int i = 0; i < polys.size(); ++i) {
        QPolygonF r;
        for (int k = 0; k < polys.at(i).size(); ++k) {
            const QPointF d = polys.at(i).at(k) - ax.c;
            const QPointF q(dot2(d, ax.u), -dot2(d, ax.n));
            if (!r.isEmpty() && QLineF(r.last(), q).length() < 1e-6)
                continue;
            r << q;
        }
        while (r.size() > 1 && QLineF(r.first(), r.last()).length() < 1e-6)
            r.removeLast();
        if (r.size() >= 3 && std::fabs(ringSigned(r)) > 1e-6)
            rings << r;
    }
    if (rings.isEmpty())
        return false;
    // 고리 방향: 바깥 반시계, 안쪽 구멍 시계 (다른 고리 안에 든 횟수)
    QList<QPolygonF> oriented;
    for (int i = 0; i < rings.size(); ++i) {
        int depthN = 0;
        const QPointF probe = (rings.at(i).at(0) + rings.at(i).at(1)) * 0.5;
        for (int j = 0; j < rings.size(); ++j)
            if (j != i && std::fabs(ringSigned(rings.at(j))) > std::fabs(ringSigned(rings.at(i))) &&
                rings.at(j).containsPoint(probe, Qt::OddEvenFill))
                ++depthN;
        QPolygonF r = rings.at(i);
        const bool hole = (depthN % 2) == 1;
        if ((!hole && ringSigned(r) < 0.0) || (hole && ringSigned(r) > 0.0))
            std::reverse(r.begin(), r.end());
        oriented << r;
    }
    // 안쪽에서 시작 (리브 등, 2026-12-24): 받침 표면과 상관없이 부품 덩어리(판 + 합친 판·회전체)의
    //   보는 쪽 끝면(법선 방향 가장 앞)에서 offset 들어간 곳 ~ 거기서 안쪽으로 depth.
    //   이웃 재료(보스·베이스)에는 단면 둘레로 붙으므로 표면 돌기의 겹침(kBossOverlap)은 두지 않는다 — 두께가 정확히 depth
    if (info.fromEnd && !info.cut) {
        QList<ExtrudeInfo> group = mergedPlatesOf(scene, plateUuid);
        group << pe;
        double wEnd = -1e300;
        for (int g = 0; g < group.size(); ++g)
            for (int r = 0; r < group.at(g).rings.size(); ++r)
                for (int k = 0; k < group.at(g).rings.at(r).size(); ++k)
                    wEnd = std::max(wEnd, dot2(group.at(g).rings.at(r).at(k) - a0, ax.n));
        if (wEnd < -1e299)
            return false;
        info.rings = oriented;
        info.a0 = a0;
        info.angleDeg = qRadiansToDegrees(std::atan2(ax.n.y(), ax.n.x()));
        info.x1 = wEnd - info.offset;
        info.x0 = info.x1 - depth;
        info.plateBoss = true;
        return info.x1 - info.x0 > 1e-6;
    }
    // 단면 s 범위 안의 판 표면(보는 쪽 가장 앞) — 가장 깊은 곳·가장 앞
    double smin = 1e300, smax = -1e300;
    for (int i = 0; i < oriented.size(); ++i)
        for (int k = 0; k < oriented.at(i).size(); ++k) {
            smin = std::min(smin, oriented.at(i).at(k).x());
            smax = std::max(smax, oriented.at(i).at(k).x());
        }
    // 받침이 되는 판들: 판 A + 합친 판 B 중 스케치의 Z 범위와 겹치는 것
    //   (블록 쪽에 그린 돌기는 블록 면에 붙어야 함 — 예전엔 판 A 면만 봤음)
    double zmin = 1e300, zmax = -1e300;
    for (int i = 0; i < oriented.size(); ++i)
        for (int k = 0; k < oriented.at(i).size(); ++k) {
            zmin = std::min(zmin, oriented.at(i).at(k).y());
            zmax = std::max(zmax, oriented.at(i).at(k).y());
        }
    QList<QList<QPolygonF>> supports;
    QList<FlatSupport> solids;                          // 회전체 아닌 받침 (roundSeat 용)
    QList<ExtrudeInfo> rounds;                          // 회전체 받침
    if (pe.x1 > zmin + 1e-9 && pe.x0 < zmax - 1e-9) {
        supports << pe.rings;
        solids << FlatSupport{pe.rings, pe.x0, pe.x1};
    }
    const QList<ExtrudeInfo> merged = mergedPlatesOf(scene, plateUuid);
    for (int m = 0; m < merged.size(); ++m)
        if (merged.at(m).x1 > zmin + 1e-9 && merged.at(m).x0 < zmax - 1e-9) {
            supports << merged.at(m).rings;
            if (PartPlacement::isRevolvePlacement(scene, merged.at(m).uuid))
                rounds << merged.at(m);
            else
                solids << FlatSupport{merged.at(m).rings, merged.at(m).x0, merged.at(m).x1};
        }
    // 파내기: 판에 합친 회전체도 재료 (2026-12-27) — 스케치 안 점마다 회전체의 앞·뒷면을 봄.
    //   예전엔 판(리브) 면만 보아 깊이 10 이 회전체 앞면에서 29.5 까지 들어갔음
    double revFront = -1e300, revDeep = 1e300, revBack = 1e300;
    bool revAxial = false;                              // 축 방향에서 본 회전체 (끝면이 평평함)
    if (info.cut && !fv->planCut) {
        const QPainterPath body = ringsPath(oriented);
        const QList<ExtrudeInfo> revs = PartPlacement::revolveMembers(scene, plateUuid);
        for (int m = 0; m < revs.size(); ++m) {
            const double z0 = std::max(zmin, revs.at(m).x0), z1 = std::min(zmax, revs.at(m).x1);
            if (z1 - z0 < 1e-6)
                continue;
            bool hit = false;
            const int NZ = 24, NS = 48;
            for (int a = 0; a < NZ; ++a) {
                const double z = z0 + (z1 - z0) * (a + 0.5) / NZ;
                const QList<QPolygonF> sl = PartPlacement::revolveSliceAt(scene, revs.at(m).uuid, z).toSubpathPolygons();
                for (int k = 0; k < NS && !sl.isEmpty(); ++k) {
                    const double s = smin + (smax - smin) * (k + 0.5) / NS;
                    if (!body.contains(QPointF(s, z)))
                        continue;
                    const QList<double> ws = crossingsW(sl, a0, ax, s);
                    if (ws.isEmpty())
                        continue;
                    hit = true;
                    revFront = std::max(revFront, ws.last());
                    revDeep = std::min(revDeep, ws.last());
                    revBack = std::min(revBack, ws.first());
                }
            }
            // 축이 보는 방향과 나란한가: 회전체의 가로(s) 폭이 Z 폭(지름)과 같고 축선이 법선 방향
            const QPointF axisDir = PartPlacement::revolveAxisDir(scene, revs.at(m).uuid);
            revAxial = revAxial || (hit && std::fabs(dot2(axisDir, ax.n)) > 0.999);
        }
    }
    if (supports.isEmpty())
        supports << pe.rings;                           // 어느 판과도 Z 가 안 겹침 → 예전처럼 판 A 기준
    // 받침 돌기 (돌기 위에 올린 돌기·파내기, 2026-12-03): 그 돌기의 도면 발자국(법선 t × 스케치 깊이 띠의 s 구간)도 받침 면.
    //   돌기 점 = a0 + n·t + u·s. 받침은 등록 때 정해 기록(OnBosses)하므로 서로를 받침으로 삼는 순환이 없음 (깊이 제한도 둠)
    {
        static int s_baseDepth = 0;
        if (s_baseDepth < 6) {
            ++s_baseDepth;
            for (int i = 0; i < bases.size(); ++i) {
                ExtrudeInfo b;
                if (!ExtrudeFeature::resolve(scene, bases.at(i), b) || !b.plateBoss || b.cut || b.rings.isEmpty())
                    continue;
                QPainterPath band;
                band.addRect(QRectF(-1e9, zmin, 2e9, std::max(1e-9, zmax - zmin)));
                const QRectF sr = ringsPath(b.rings).intersected(band).boundingRect();
                if (sr.isEmpty())
                    continue;
                const double ang = qDegreesToRadians(b.angleDeg);
                const QPointF n(std::cos(ang), std::sin(ang)), u(-std::sin(ang), std::cos(ang));
                QPolygonF foot;
                foot << b.a0 + n * b.x0 + u * sr.left() << b.a0 + n * b.x1 + u * sr.left()
                     << b.a0 + n * b.x1 + u * sr.right() << b.a0 + n * b.x0 + u * sr.right();
                if (ringSigned(foot) < 0.0)
                    std::reverse(foot.begin(), foot.end());
                supports << QList<QPolygonF>{foot};
                const QRectF zr = ringsPath(b.rings).boundingRect();
                solids << FlatSupport{QList<QPolygonF>{foot}, zr.top(), zr.bottom()};
            }
            --s_baseDepth;
        }
    }

    QList<double> samples;
    const int N = 64;
    for (int k = 0; k <= N; ++k)
        samples << smin + (smax - smin) * (double(k) / N);
    for (int g = 0; g < supports.size(); ++g)
        for (int r = 0; r < supports.at(g).size(); ++r)
            for (int k = 0; k < supports.at(g).at(r).size(); ++k) {
                const double sv = dot2(supports.at(g).at(r).at(k) - a0, ax.u);
                if (sv > smin && sv < smax) {
                    samples << sv - 1e-6 << sv + 1e-6;
                }
            }
    double wMin = 1e300, wMax = -1e300, backMin = 1e300;
    for (int i = 0; i < samples.size(); ++i) {
        // 그 s 에서 받침 판들 중 보는 쪽 가장 앞 표면 / 가장 뒤 면
        double front = -1e300, back = 1e300;
        for (int g = 0; g < supports.size(); ++g) {
            const QList<double> ws = crossingsW(supports.at(g), a0, ax, samples.at(i));
            if (ws.isEmpty())
                continue;
            if (fv->planCut) {
                // 단면 평면: 절단 높이 아래 첫 재료 윗면에 붙음 (관통 파내기 = 그 재료 구간 아랫면까지)
                double t = 0.0, b = 0.0;
                if (!segmentBelowCut(ws, fv->wCut, t, b))
                    continue;
                if (t > front) {
                    front = t;
                    back = b;
                }
                continue;
            }
            front = std::max(front, ws.last());
            back = std::min(back, ws.first());
        }
        if (front < -1e299)
            continue;
        wMin = std::min(wMin, front);
        wMax = std::max(wMax, front);
        backMin = std::min(backMin, back);
    }
    if (revFront > -1e299) {
        // 끝면이 평평하면 가장 앞면에서 깊이를 잼 (속 구멍 턱에 조금 걸려도 깊이가 거기서 시작하지 않게)
        wMax = std::max(wMax, revFront);
        wMin = revAxial ? wMax : std::min(wMin, revDeep);
        backMin = std::min(backMin, revBack);
    }
    if (wMin > 1e299)
        return false;                                   // 판 위가 아님
    info.rings = oriented;
    info.a0 = a0;
    info.angleDeg = qRadiansToDegrees(std::atan2(ax.n.y(), ax.n.x()));
    if (info.cut) {
        // 파내기: 표면 가장 앞 ~ (가장 깊은 표면 − 깊이, 관통이면 반대쪽 면) — 3D 커터는 밖으로 더 내밈
        info.x1 = wMax;
        info.x0 = info.through ? backMin : wMin - depth;
    } else {
        // 합치는 돌기: 둥근 회전체 면까지 밑면을 내림 (윗면은 그대로 가장 높은 곳 + 깊이)
        bool onRound = false;
        const double seat = merge ? roundSeat(scene, rounds, oriented, a0, ax, *fv, solids, wMin, onRound) : wMin;
        info.roundSeat = seat < wMin - 1e-6 || (onRound && seat < wMax - 1e-6);   // 경사면은 가운데 단면에서도 높이가 다름
        info.x0 = seat - (merge ? kBossOverlap : 0.0);  // 합치기: 판 속으로 살짝 (Union 안정)
        info.x1 = wMax + depth;
    }
    info.plateBoss = true;
    return info.x1 - info.x0 > 1e-6;
}

QList<ExtrudeInfo> PlateView::bosses(MyGraphicsScene *scene, const QString &plateUuid)
{
    QList<ExtrudeInfo> out;
    if (!scene)
        return out;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QMap<QString, QVariant> &pp = it.value().props;
        if (it.value().type != QLatin1String("MechExtrude") ||
            !(pp.value(QStringLiteral("PlateBoss")).toBool() || pp.value(QStringLiteral("PlateFront")).toBool()))
            continue;
        // 주인 = 이 판, 또는 (옛 기록) 이 판에 합쳐진 판 B 가 주인인 정면 파내기
        const QString host = pp.value(QStringLiteral("Host")).toString();
        const bool ownHost = host == plateUuid;
        const bool viaMerged = !ownHost && pp.value(QStringLiteral("PlateFront")).toBool() &&
                               all.value(host).props.value(QStringLiteral("BoolInto")).toString() == plateUuid;
        if (!ownHost && !viaMerged)
            continue;
        ExtrudeInfo bi;
        if (ExtrudeFeature::resolve(scene, it.key(), bi))
            out << bi;
    }

    // 부품 합치기(bool3d)로 이 판(A)에 붙은 판 B 중 Z 범위가 달라 평면 모양에 계산되지 않은 것
    //   (합침 = Blender Union, 커터 = Blender Difference) 도 투상 입체로 넣는다.
    //   빠뜨리면 투상도에 A 만 그려지고 B 가 통째로 없어진다 (2026-11-27 사용자 보고).
    //   평면 모양에 계산된 것(BoolConsumed)은 이미 A 의 고리에 들어 있으므로 넣지 않는다.
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QMap<QString, QVariant> &pp = it.value().props;
        if (it.value().type != QLatin1String("MechExtrude") || !pp.value(QStringLiteral("Standalone")).toBool() ||
            pp.value(QStringLiteral("BoolInto")).toString() != plateUuid || it.key() == plateUuid)
            continue;
        ExtrudeInfo bi;
        if (!ExtrudeFeature::resolve(scene, it.key(), bi) || bi.boolTarget != plateUuid)
            continue;
        if (bi.boolRole == ExtrudeInfo::BoolMerged) {
            bi.merge = true;                            // A 와 한 덩어리 → 서로 속에 든 모서리는 버림
            bi.cut = false;
        } else if (bi.boolRole == ExtrudeInfo::BoolCutter) {
            bi.merge = true;
            bi.cut = true;                              // A 에서 빼는 판 → 파내기와 같은 처리
        } else {
            continue;
        }
        out << bi;
    }
    // 이 판을 지나가는 판 부품 배치 (조립, 2026-12-03) — 빼기 판과 같은 처리 (평면·측면도에 지나간 자리)
    const QList<ExtrudeInfo> pcs = PartPlacement::prismMembers(scene, plateUuid);
    for (int i = 0; i < pcs.size(); ++i) {
        ExtrudeInfo c = pcs.at(i);
        c.merge = true;
        c.cut = c.boolRole == ExtrudeInfo::BoolCutter;   // 합친 배치 = 합친 판 B 처럼 (한 덩어리)
        out << c;
    }
    return out;
}

QList<ExtrudeInfo> PlateView::viewBosses(MyGraphicsScene *scene, const QString &plateUuid, int kind)
{
    QList<ExtrudeInfo> out = bosses(scene, plateUuid);
    if (kind != ProjectionView::Front) {
        out << PartPlacement::boreCuts(scene, plateUuid);
        // 합친 회전체 몸통에 가려지거나 묻히는 판 선 (2026-12-27)
        if (!ProjectionView::isFaceKind(kind))
            out << PartPlacement::revolveOccluders(scene, plateUuid);
    }
    return out;
}

void PlateView::dropBoreRings(ProjDrawing &d, int kind, const QPointF &a0, double param, const QList<ExtrudeInfo> &bossList)
{
    ViewAxes ax;
    if (!viewAxes(kind, a0, param, ax))
        return;
    for (int i = 0; i < bossList.size(); ++i) {
        const ExtrudeInfo &b = bossList.at(i);
        if (!PartPlacement::isBoreCut(b) || b.rings.isEmpty())
            continue;
        // 구멍 축(도면 +X)이 보는 방향과 나란한 뷰(측면도)에서만 원으로 보임
        if (std::fabs(std::fabs(ax.n.x()) - 1.0) > 1e-6)
            continue;
        // 고리 (s, Z) 의 중심·반지름 → 뷰 좌표 (s = 도면 Y − 축선 Y, 축선 위 점 = (아무 X, a0.y))
        const QRectF rb = b.rings.first().boundingRect();
        const double r = 0.5 * rb.width();
        const double zc = rb.center().y();
        const double sv = dot2(QPointF(0.0, b.a0.y()) - a0, ax.u);
        const QPointF c = viewPt(ax, sv, zc);
        const double tol = std::max(1e-3, r * 2e-3);
        QList<QLineF> *lists[2] = {&d.visible, &d.hidden};
        for (int l = 0; l < 2; ++l)
            for (int k = lists[l]->size() - 1; k >= 0; --k) {
                const QLineF &ln = lists[l]->at(k);
                const QPointF m = 0.5 * (ln.p1() + ln.p2());
                // 72 조각 꺾은선의 변: 끝점은 원 위, 가운데는 원보다 조금 안쪽 (r(1 − cos 2.5°) ≈ 0.001 r)
                if (std::fabs(QLineF(c, ln.p1()).length() - r) < tol && std::fabs(QLineF(c, ln.p2()).length() - r) < tol &&
                    std::fabs(QLineF(c, m).length() - r) < tol)
                    lists[l]->removeAt(k);
            }
    }
}

QString PlateView::plateAt(MyGraphicsScene *scene, const QPointF &pos, bool outerOnly, const QStringList &skip)
{
    if (!scene)
        return QString();
    // 판이 여러 겹 쌓여 있으면(판 위에 올린 돌출) 그 점에서 가장 앞(Z 가 큰) 판을 고른다
    //   — 돌출 시작 Z 자동·정면 파내기가 맨 위 면에서 시작하도록
    QString best;
    double bestTop = -1e300;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechExtrude") || !it.value().props.value(QStringLiteral("Standalone")).toBool())
            continue;
        if (skip.contains(it.key()))
            continue;                                   // 부르는 쪽이 뺀 판
        ExtrudeInfo ei;
        QPointF a0, ref;
        if (!frame(scene, it.key(), ei, a0, ref))
            continue;
        QList<QPolygonF> rs;
        for (int r = 0; r < ei.rings.size(); ++r)
            if (!outerOnly || ringSigned(ei.rings.at(r)) > 0.0)
                rs << ei.rings.at(r);
        if (ei.boolRole == ExtrudeInfo::BoolConsumed || ei.boolRole == ExtrudeInfo::BoolCutter)
            continue;                                   // 부품 합치기의 도구 판 (A 에 들어감)
        if (ringsPath(rs).contains(pos) && ei.x1 > bestTop) {
            bestTop = ei.x1;
            best = it.key();
        }
    }
    return best;
}

// ═════════════════════════════════════════════════════════════════════════════
// 모서리 R (그리기 탭 FILLET 으로 판 투상도 선 두 개 — EdgeFillet) : 판의 측면도·평면도·보조 투상도에서 꼭짓점으로 보이는 모서리
//   모서리 = 뷰 법선 n 방향으로 뻗은 선. 뷰 좌표 (s, Z) 의 꼭짓점 (s*, Z*) 둘레 네 사분면 중
//   재료가 3 곳 = 안쪽 모서리(빈 사분면에 R 조각을 붙임), 1 곳 = 바깥 모서리(재료 사분면에서 R 조각을 깎음).
//   R 조각 = (s, Z) 단면 × w 구간 — 기존 판 돌기·파내기(PlateBoss) 기록으로 넣어 투상도·3D·Blender 가 그대로 처리.
// ═════════════════════════════════════════════════════════════════════════════
namespace {

// R 조각을 판 속(안쪽 R)·바깥(바깥 R)으로 조금 내미는 길이 — 맞닿은 면에서 불리언·투상이 흔들리지 않게
const double kFilletOver = 0.05;

// 판 덩어리(판 A + 합친 판 B + 돌기·파내기)의 점 판정용 입체 목록
// 부품 합치기로 합친 회전체 (2026-12-04, 사용자 보고: 하우징 밑면과 다리 판이 만나는 안쪽 모서리에 FILLET 을 하면
//   회전체가 입체 판정에 없어 다리 판 모서리를 깎는 바깥 R 로 들어갔음).
//   축 대칭: 점 (x, y, z) 가 재료인가 = (x, oy + √((y − oy)² + (z − oz)²)) 가 축선 깊이 단면(front) 안인가
struct FilletRevolve {
    QPainterPath front;             // 축선 깊이에서 자른 단면 (도면 X, Y — 속 빈 곳 뺌)
    double oy = 0.0;                // 축선 도면 Y
    double oz = 0.0;                // 축선 깊이
    QPointF axO;                    // 축 시작 점 (도면) — 세로 축 합친 회전체도 (2026-12-06)
    QPointF axD = QPointF(1.0, 0.0);   // 축 방향 (단위)
};

struct FilletSolids {
    ExtrudeInfo a;                  // 판 A (도면 X, Y × Z)
    QList<ExtrudeInfo> parts;       // 합친 판 B·빼기 판 B (standalone) / 돌기·파내기 (판 뷰 좌표)
    QList<FilletRevolve> revolves;  // 합친 회전체 (재료)
};

bool ringsHave(const QList<QPolygonF> &rings, const QPointF &p)
{
    int n = 0;
    for (int r = 0; r < rings.size(); ++r)
        if (rings.at(r).containsPoint(p, Qt::OddEvenFill))
            ++n;
    return (n % 2) == 1;
}

// 입체 하나에 든 점인가: standalone = (X, Y) 고리 × Z, 그 밖(돌기) = (s, Z) 고리 × w (뷰 법선 angleDeg)
bool partHas(const ExtrudeInfo &e, const QPointF &xy, double z)
{
    if (e.standalone)
        return z >= e.x0 && z <= e.x1 && ringsHave(e.rings, xy);
    const double ang = qDegreesToRadians(e.angleDeg);
    const QPointF n(std::cos(ang), std::sin(ang)), u(-n.y(), n.x());
    const QPointF d = xy - e.a0;
    const double w = dot2(d, n);
    PlateView::RoundBoss rb;
    if ((e.footR > 0.0 || e.topR > 0.0) && PlateView::roundBoss(e, rb)) {
        // 둘레 R 이 있는 원형 돌기: 높이 w 의 반지름으로 판정
        if ((w < rb.x0 && !rb.foot) || w > rb.top)
            return false;
        const double rho = std::hypot(dot2(d, u) - rb.cs, z - rb.cz);
        if (rho < rb.inner)
            return false;
        double lo = 0.0, hi = 0.0;
        if (rb.foot && rho > rb.r)                      // 둥근 면 위의 바닥 R 살
            return PlateView::footSpan(*rb.foot, dot2(d, u) - rb.cs, z - rb.cz, lo, hi) && w >= lo && w <= hi;
        double rw = rb.r;
        if (rb.footR > 0.0 && !rb.foot && w < rb.base + rb.footR) {
            const double t = std::min(rb.footR, rb.base + rb.footR - w);
            rw = rb.r + rb.footR - std::sqrt(std::max(0.0, rb.footR * rb.footR - t * t));
        } else if (rb.topR > 0.0 && w > rb.top - rb.topR) {
            const double t = w - (rb.top - rb.topR);
            rw = rb.r - rb.topR + std::sqrt(std::max(0.0, rb.topR * rb.topR - t * t));
        }
        return rho <= rw;
    }
    return w >= e.x0 && w <= e.x1 && ringsHave(e.rings, QPointF(dot2(d, u), z));
}

bool solidsHave(const FilletSolids &so, const QPointF &xy, double z)
{
    bool in = z >= so.a.x0 && z <= so.a.x1 && ringsHave(so.a.rings, xy);
    for (int i = 0; i < so.revolves.size() && !in; ++i) {
        const FilletRevolve &rv = so.revolves.at(i);
        // 축에서 거리 ρ (도면 안 수직 거리 + 깊이) → 축선 깊이 단면에서 축 수직 방향 ρ 자리가 재료인가
        const QPointF d = xy - rv.axO;
        const double s = d.x() * rv.axD.x() + d.y() * rv.axD.y();
        const QPointF nrm(-rv.axD.y(), rv.axD.x());
        const double h = d.x() * nrm.x() + d.y() * nrm.y();
        const double rho = std::hypot(h, z - rv.oz);
        if (rv.front.contains(rv.axO + rv.axD * s + nrm * rho))
            in = true;
    }
    for (int i = 0; i < so.parts.size(); ++i) {
        const ExtrudeInfo &e = so.parts.at(i);
        if (e.cut)
            continue;
        if (!in && partHas(e, xy, z))
            in = true;
    }
    for (int i = 0; i < so.parts.size() && in; ++i) {
        const ExtrudeInfo &e = so.parts.at(i);
        if (e.cut && partHas(e, xy, z))
            in = false;
    }
    return in;
}

bool filletFaceGoesOn(const ExtrudeInfo &plate, const QList<ExtrudeInfo> &parts, const ExtrudeInfo &fb, bool alongS)
{
    FilletSolids so;
    so.a = plate;
    for (int i = 0; i < parts.size(); ++i)
        if (!parts.at(i).edgeFillet)
            so.parts << parts.at(i);
    const double fa = qDegreesToRadians(fb.angleDeg);
    const QPointF n(std::cos(fa), std::sin(fa)), u(-n.y(), n.x());
    const double r = fb.filletR, e = 0.05;
    // 그 변의 재료 쪽 (조각 반대쪽) 가운데 점
    const double sp = alongS ? fb.filletS + fb.filletDs * r * 0.5 : fb.filletS - fb.filletDs * e;
    const double zp = alongS ? fb.filletZ - fb.filletDz * e : fb.filletZ + fb.filletDz * r * 0.5;
    // 조각 쪽(면 바로 앞 빈 곳) 점
    const double sv = alongS ? sp : fb.filletS + fb.filletDs * e;
    const double zv = alongS ? fb.filletZ + fb.filletDz * e : zp;
    // R 범위 바깥은 R 의 1.5 배 떨어져 본다 — 바로 옆(0.5)은 이어지는 다른 R 조각(예: 속 빈 공간 천장 R) 자리라
    //   조각을 뺀 판정에서는 각진 면이 계속되는 것처럼 보여 숨은선 한쪽이 접점에서 안 잘렸음 (2026-12-01)
    const double dw = std::max(0.5, 1.5 * r);
    const double ws[2] = {fb.x0 - dw, fb.x1 + dw};
    for (int k = 0; k < 2; ++k)
        if (solidsHave(so, fb.a0 + u * sp + n * ws[k], zp) && !solidsHave(so, fb.a0 + u * sv + n * ws[k], zv))
            return true;
    return false;
}

// 판 덩어리 입체 모으기 (모서리 R 조각 자신은 빼고 — 원래 모양의 모서리를 찾음)
bool collectSolids(MyGraphicsScene *scene, const QString &plate, FilletSolids &so)
{
    QPointF a0, ref;
    if (!PlateView::frame(scene, plate, so.a, a0, ref))
        return false;
    const QList<ExtrudeInfo> bs = PlateView::bosses(scene, plate);
    for (int i = 0; i < bs.size(); ++i) {
        if (scene->symbolRegistry()->symbolInfo(bs.at(i).uuid).props.value(QStringLiteral("EdgeFillet")).toBool())
            continue;
        so.parts << bs.at(i);
    }
    // 합친 회전체 (재료)
    const QList<ExtrudeInfo> rms = PartPlacement::revolveMembers(scene, plate);
    for (int i = 0; i < rms.size(); ++i) {
        FilletRevolve rv;
        rv.oz = 0.5 * (rms.at(i).x0 + rms.at(i).x1);
        rv.oy = scene->symbolRegistry()->symbolInfo(rms.at(i).uuid).props.value(QStringLiteral("oy")).toDouble();
        {
            double len = 0.0;
            bool fl = false;
            if (!PartPlacement::revolveAxis(scene, rms.at(i).uuid, rv.axO, rv.axD, len, fl))
                rv.axO = QPointF(0.0, rv.oy);
        }
        rv.front = PartPlacement::revolveSliceAt(scene, rms.at(i).uuid, rv.oz);
        if (!rv.front.isEmpty())
            so.revolves << rv;
    }
    return true;
}

// (s, Z) 를 뷰 법선 위치 w 에서 도면 점으로: P = a0 + u·s + n·w
QPointF planePoint(const QPointF &a0, const QPointF &n, const QPointF &u, double s, double w)
{
    return a0 + u * s + n * w;
}

// 꼭짓점 둘레 사분면 판정: 재료가 홀로 다른 사분면 (ds, dz). 반환 1 = 안쪽(빈 곳 하나), 2 = 바깥(재료 하나), 0 = 모서리 아님
int cornerKind(const FilletSolids &so, const QPointF &a0, const QPointF &n, const QPointF &u, double s, double z,
               double w, double e, int &ds, int &dz)
{
    const QPointF xyLo = planePoint(a0, n, u, s - e, w), xyHi = planePoint(a0, n, u, s + e, w);
    const bool q[4] = {solidsHave(so, xyHi, z + e), solidsHave(so, xyLo, z + e), solidsHave(so, xyLo, z - e),
                       solidsHave(so, xyHi, z - e)};
    const int qs[4] = {1, -1, -1, 1}, qz[4] = {1, 1, -1, -1};
    int cnt = 0;
    for (int k = 0; k < 4; ++k)
        cnt += q[k] ? 1 : 0;
    if (cnt != 1 && cnt != 3)
        return 0;
    for (int k = 0; k < 4; ++k)
        if (q[k] == (cnt == 1)) {
            ds = qs[k];
            dz = qz[k];
        }
    return cnt == 3 ? 1 : 2;
}


// 법선 방향 w 의 끊는 점 (정렬·중복 제거): 판·합친 판 꼭짓점, 돌기 범위
QList<double> wBreaks(const FilletSolids &so, const QPointF &a0, const QPointF &n)
{
    QList<double> ws;
    for (int r = 0; r < so.a.rings.size(); ++r)
        for (int k = 0; k < so.a.rings.at(r).size(); ++k)
            ws << dot2(so.a.rings.at(r).at(k) - a0, n);
    for (int i = 0; i < so.parts.size(); ++i) {
        const ExtrudeInfo &e = so.parts.at(i);
        if (e.standalone) {
            for (int r = 0; r < e.rings.size(); ++r)
                for (int k = 0; k < e.rings.at(r).size(); ++k)
                    ws << dot2(e.rings.at(r).at(k) - a0, n);
        } else {
            const double ang = qDegreesToRadians(e.angleDeg);
            const QPointF en(std::cos(ang), std::sin(ang));
            const double off = dot2(e.a0 - a0, n);
            if (std::fabs(dot2(en, n) - 1.0) < 1e-6) {
                ws << off + e.x0 << off + e.x1;
            } else {
                // 다른 방향 돌기: 단면 꼭짓점을 이 법선에 투영 (대략)
                const QPointF eu(-en.y(), en.x());
                for (int r = 0; r < e.rings.size(); ++r)
                    for (int k = 0; k < e.rings.at(r).size(); ++k) {
                        ws << dot2(e.a0 + eu * e.rings.at(r).at(k).x() + en * e.x0 - a0, n)
                           << dot2(e.a0 + eu * e.rings.at(r).at(k).x() + en * e.x1 - a0, n);
                    }
            }
        }
    }
    std::sort(ws.begin(), ws.end());
    QList<double> uw;
    for (int i = 0; i < ws.size(); ++i)
        if (uw.isEmpty() || ws.at(i) - uw.last() > 1e-6)
            uw << ws.at(i);
    return uw;
}

// 꼭짓점 둘레에서 깎는 사분면 (ds, dz) 밖 세 사분면이 모두 비었나 — 깎는 구간 늘리기는 여기까지만
//   (바닥판처럼 꼭짓점 둘레를 채운 다른 재료가 나오면 멈춤 — 예전엔 바닥판에 R 홈을 팠음)
bool othersEmpty(const FilletSolids &so, const QPointF &a0, const QPointF &n, const QPointF &u, double s, double z,
                 int ds, int dz, double e, double w)
{
    const int qs[4] = {1, -1, -1, 1}, qz[4] = {1, 1, -1, -1};
    for (int k = 0; k < 4; ++k) {
        if (qs[k] == ds && qz[k] == dz)
            continue;
        if (solidsHave(so, planePoint(a0, n, u, s + qs[k] * e, w), z + qz[k] * e))
            return false;
    }
    return true;
}

// 바깥 R(깎기) 조각 단면 안에 재료가 있나 (그 w 에서) — 깎는 구간을 늘릴지 판단
bool cutPieceHasMaterial(const FilletSolids &so, const QPointF &a0, const QPointF &n, const QPointF &u,
                         double s, double z, int ds, int dz, double r, double w)
{
    // 조각 = 꼭짓점 쪽 R×R 사각 − 반지름 R 원 → 꼭짓점에 가까운 쪽 점들로 검사
    const double f[4] = {0.05, 0.15, 0.25, 0.4};
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
            const double ps = s + ds * r * f[i], pz = z + dz * r * f[j];
            // 원 밖(조각 안)인 점만
            const double cs = s + ds * r, cz = z + dz * r;
            if ((ps - cs) * (ps - cs) + (pz - cz) * (pz - cz) <= r * r)
                continue;
            if (solidsHave(so, planePoint(a0, n, u, ps, w), pz))
                return true;
        }
    return false;
}


// ── 기운 모서리 찾기 (2026-12-24, 사용자 보고: 단면 A-A 에서 리브 모서리 하나에만 R 이 들어감) ──
//   리브·웹의 빗변처럼 비스듬한 면은 앞뒤(또는 좌우) 면과 만나는 모서리가 위아래로 곧지 않고 빗변을 따라 기울어 뻗는다.
//   곧은 모서리 찾기는 같은 (s, z) 자리만 위아래로 보므로 이런 모서리를 놓쳤음 → 판·돌기 고리의 변에서 직접 찾는다.
struct LeanEdge {
    double wa = 0.0, wb = 0.0;       // 변의 법선 방향 범위 (wa < wb)
    double sa = 0.0, za = 0.0;       // wa 에서의 자리
    double ks = 0.0, kz = 0.0;       // 기울기 (ds/dw, dz/dw)
    double sAt(double w) const { return sa + ks * (w - wa); }
    double zAt(double w) const { return za + kz * (w - wa); }
};

// 고리의 비스듬한 변들을 기운 모서리 후보로 모음
void collectLeanEdges(const FilletSolids &so, const QPointF &a0, const QPointF &n, const QPointF &u, QList<LeanEdge> &out)
{
    QList<ExtrudeInfo> es;
    es << so.a;
    for (int i = 0; i < so.parts.size(); ++i)
        if (!so.parts.at(i).cut)
            es << so.parts.at(i);
    for (int i = 0; i < es.size(); ++i) {
        const ExtrudeInfo &e = es.at(i);
        const bool flat = i == 0 || e.standalone;       // 고리 = 도면 X, Y (판) / 아니면 (s, Z) (판 뷰 돌기)
        const double ang = qDegreesToRadians(e.angleDeg);
        const QPointF en(std::cos(ang), std::sin(ang)), eu(-en.y(), en.x());
        if (!flat && std::fabs(dot2(en, n)) > 1e-6)
            continue;                                   // 보는 방향으로 뻗은 돌기 = 옆면이 곧음
        const double ends[2] = {e.x0, e.x1};            // 두 끝면 (앞·뒤 또는 좌·우)
        for (int r = 0; r < e.rings.size(); ++r) {
            const QPolygonF &g = e.rings.at(r);
            const int nv = g.size();
            for (int k = 0; k < nv && nv >= 3; ++k) {
                const QPointF p = g.at(k), q = g.at((k + 1) % nv);
                if (!isCrease(g, k) && !isCrease(g, (k + 1) % nv))
                    continue;                           // 곡면(호)을 쪼갠 변
                for (int t = 0; t < 2; ++t) {
                    const QPointF pp = flat ? p : e.a0 + eu * p.x() + en * ends[t];
                    const QPointF qq = flat ? q : e.a0 + eu * q.x() + en * ends[t];
                    double w0 = dot2(pp - a0, n), w1 = dot2(qq - a0, n);
                    double s0 = dot2(pp - a0, u), s1 = dot2(qq - a0, u);
                    double z0 = flat ? ends[t] : p.y(), z1 = flat ? ends[t] : q.y();
                    if (w0 > w1) {
                        std::swap(w0, w1);
                        std::swap(s0, s1);
                        std::swap(z0, z1);
                    }
                    if (w1 - w0 < 1.0)
                        continue;                       // 거의 수평이거나 짧은 변
                    LeanEdge le;
                    le.wa = w0;
                    le.wb = w1;
                    le.sa = s0;
                    le.za = z0;
                    le.ks = (s1 - s0) / (w1 - w0);
                    le.kz = (z1 - z0) / (w1 - w0);
                    if (std::fabs(le.ks) < 1e-6)
                        le.ks = 0.0;
                    if (std::fabs(le.kz) < 1e-6)
                        le.kz = 0.0;
                    if ((le.ks != 0.0) == (le.kz != 0.0))
                        continue;                       // 곧은 변
                    out << le;
                }
            }
        }
    }
}

// 뷰 꼭짓점 (s, z) 의 기운 바깥 모서리. atCut = true: 절단 높이 wc 에서 그 자리를 지나는 변 /
//   false: 절단면 아래로 보이는 아래 끝이 그 자리인 변
bool leanCornerOf(const FilletSolids &so, const QPointF &a0, const QPointF &n, const QPointF &u, double s, double z,
                  double wc, bool atCut, PlateView::EdgeCorner &out)
{
    const double e = 0.02, tol = 0.02;
    QList<LeanEdge> les;
    collectLeanEdges(so, a0, n, u, les);
    for (int i = 0; i < les.size(); ++i) {
        const LeanEdge &le = les.at(i);
        const double wRef = atCut ? wc : le.wa;
        if (atCut ? (wc <= le.wa + e || wc >= le.wb - e) : le.wa >= wc)
            continue;
        if (std::fabs(le.sAt(wRef) - s) > tol || std::fabs(le.zAt(wRef) - z) > tol)
            continue;
        const double wStart = atCut ? wc : le.wa + std::min(0.5, 0.5 * (le.wb - le.wa));
        int ds = 0, dz = 0;
        if (cornerKind(so, a0, n, u, le.sAt(wStart), le.zAt(wStart), wStart, e, ds, dz) != 2)
            continue;                                   // 바깥 모서리만 (안쪽 기운 모서리는 아직 없음)
        // 변을 따라 아래·위로 같은 바깥 모서리가 이어진 곳까지 (다른 재료에 묻히면 멈춤, 끝은 반씩 좁혀 찾음)
        double lim[2] = {wStart, wStart};
        const double endW[2] = {le.wa, le.wb};
        const double step = (le.wb - le.wa) / 200.0;
        for (int d = 0; d < 2; ++d) {
            const double sg = d == 0 ? -1.0 : 1.0;
            double good = wStart;
            bool open = true;
            while (open && std::fabs(endW[d] - good) > 1e-9) {
                const double next = std::fabs(endW[d] - good) <= step ? endW[d] : good + sg * step;
                const double probe = next == endW[d] ? next - sg * 1e-6 : next;
                int d2 = 0, z2 = 0;
                if (cornerKind(so, a0, n, u, le.sAt(probe), le.zAt(probe), probe, e, d2, z2) == 2 && d2 == ds && z2 == dz) {
                    good = next;
                    continue;
                }
                double bad = next;
                for (int b = 0; b < 30; ++b) {
                    const double m = 0.5 * (good + bad);
                    if (cornerKind(so, a0, n, u, le.sAt(m), le.zAt(m), m, e, d2, z2) == 2 && d2 == ds && z2 == dz)
                        good = m;
                    else
                        bad = m;
                }
                open = false;
            }
            lim[d] = good;
        }
        if (lim[1] - lim[0] < 0.5)
            continue;
        // 빗변 아래의 짧은 세로 발 (예: 리브 끝이 바닥판 위 0.1 에서 빗변 시작): 모서리 자리가 0.1 안에서만 어긋나면
        //   같은 R 로 받침 재료 윗면까지 깎아 각진 턱이 남지 않게. 발이 길면 그대로 두고 표시(leanFoot)만
        bool foot = false;
        if (lim[0] <= le.wa + 1e-6) {
            const double lean = std::max(std::fabs(le.ks), std::fabs(le.kz));
            const double fe = 0.15, h = 0.005;
            const double wv = le.wa - h;
            const bool below = solidsHave(so, planePoint(a0, n, u, le.sa + ds * fe, wv), le.za + dz * fe);
            if (below && othersEmpty(so, a0, n, u, le.sa, le.za, ds, dz, fe, wv)) {
                foot = true;
                for (double w = wv; (le.wa - w) * lean <= 0.1 && le.wa - w <= 5.0; w -= h)
                    if (!othersEmpty(so, a0, n, u, le.sAt(w), le.zAt(w), ds, dz, fe, w)) {
                        double hi = w + h, lo = w;       // 받침 재료 윗면을 반씩 좁혀 찾음
                        for (int b = 0; b < 30; ++b) {
                            const double m = 0.5 * (hi + lo);
                            if (othersEmpty(so, a0, n, u, le.sAt(m), le.zAt(m), ds, dz, fe, m))
                                hi = m;
                            else
                                lo = m;
                        }
                        lim[0] = hi;
                        foot = false;
                        break;
                    }
            }
        }
        out.w0 = lim[0];
        out.w1 = lim[1];
        out.s = le.sAt(lim[0]);
        out.z = le.zAt(lim[0]);
        out.leanS = le.ks;
        out.leanZ = le.kz;
        out.leanFoot = foot;
        out.ds = ds;
        out.dz = dz;
        out.concave = false;
        return true;
    }
    return false;
}


// 바닥 R 이 끝나는 꼭짓점 → 그 R 을 타고 올라간 벽의 자리 (2026-12-24, 사용자 보고: 단면 A-A 의 웹 오른쪽 끝에서 바깥 선을 고르면
//   R 이 안 들어감) — 벽 아래가 R 로 퍼진 모양(판·돌기 고리의 호)이면 단면 평면에 벽 끝 선과 R 끝 선이 나란히 두 줄로 보인다.
//   바깥(R 끝) 선의 꼭짓점을 고른 것은 그 벽의 모서리를 고른 것으로 본다. (s2, z2) = 절단 높이 wc 에서의 벽 자리
bool flareWallAt(const FilletSolids &so, const QPointF &a0, const QPointF &n, const QPointF &u, double s, double z,
                 double wc, double &s2, double &z2)
{
    QList<ExtrudeInfo> es;
    es << so.a;
    for (int i = 0; i < so.parts.size(); ++i)
        if (!so.parts.at(i).cut)
            es << so.parts.at(i);
    for (int i = 0; i < es.size(); ++i) {
        const ExtrudeInfo &e = es.at(i);
        const bool flat = i == 0 || e.standalone;       // 고리 = 도면 X, Y / 아니면 (s, Z)
        const double ang = qDegreesToRadians(e.angleDeg);
        const QPointF en(std::cos(ang), std::sin(ang)), eu(-en.y(), en.x());
        if (!flat && std::fabs(dot2(en, n)) > 1e-6)
            continue;
        const double ends[2] = {e.x0, e.x1};
        for (int r = 0; r < e.rings.size(); ++r) {
            const QPolygonF &g = e.rings.at(r);
            const int nv = g.size();
            if (nv < 4)
                continue;
            for (int t = 0; t < 2; ++t) {
                QList<QVector3D> p;                     // 꼭짓점마다 (s, z, w)
                for (int k = 0; k < nv; ++k) {
                    const QPointF xy = flat ? g.at(k) : e.a0 + eu * g.at(k).x() + en * ends[t];
                    p << QVector3D(float(dot2(xy - a0, u)), float(flat ? ends[t] : g.at(k).y()), float(dot2(xy - a0, n)));
                }
                for (int k = 0; k < nv; ++k) {
                    if (std::fabs(p.at(k).x() - s) > 0.02 || std::fabs(p.at(k).y() - z) > 0.02 || p.at(k).z() >= wc)
                        continue;
                    for (int dir = -1; dir <= 1; dir += 2) {
                        // 완만하게 꺾이며(35° 미만) 계속 올라가는 변만 따라감 — 절단 높이를 지나는 변이 벽
                        QVector3D prev;
                        int j = k;
                        for (int step = 0; step < nv; ++step) {
                            const int j2 = (j + dir + nv) % nv;
                            const QVector3D d = p.at(j2) - p.at(j);
                            if (d.length() < 1e-6f) {
                                j = j2;
                                continue;
                            }
                            const QVector3D dn = d.normalized();
                            if (d.z() <= 1e-6f ||
                                (!prev.isNull() && QVector3D::dotProduct(prev, dn) < std::cos(qDegreesToRadians(35.0))))
                                break;
                            if (p.at(j2).z() > wc) {
                                if (prev.isNull())
                                    break;              // 호 없이 바로 벽 (기운 모서리 찾기가 맡음)
                                const double f = (wc - p.at(j).z()) / d.z();
                                const double ss = p.at(j).x() + f * d.x(), zz = p.at(j).y() + f * d.y();
                                int ds = 0, dz = 0;
                                if (cornerKind(so, a0, n, u, ss, zz, wc, 0.02, ds, dz) != 2)
                                    break;
                                s2 = ss;
                                z2 = zz;
                                return true;
                            }
                            prev = dn;
                            j = j2;
                        }
                    }
                }
            }
        }
    }
    return false;
}
} // namespace

bool PlateView::flareWrapOf(MyGraphicsScene *scene, const ExtrudeInfo &v, FlareWrap &out)
{
    if (!scene || !v.edgeFillet || !v.cut || v.filletPath || v.filletFront || v.filletFree || v.filletChamfer ||
        v.filletR <= 1e-9)
        return false;
    // 판 고리는 도면 X, Y 라 모서리가 도면 평면 안(위아래)으로 뻗은 R 만
    const double va = qDegreesToRadians(v.angleDeg);
    const QPointF n(std::cos(va), std::sin(va)), u(-n.y(), n.x());
    FilletSolids so;
    if (!collectSolids(scene, v.host, so))
        return false;
    QList<ExtrudeInfo> es;
    es << so.a;
    for (int i = 0; i < so.parts.size(); ++i)
        if (!so.parts.at(i).cut && so.parts.at(i).standalone)
            es << so.parts.at(i);
    bool found = false;
    for (int i = 0; i < es.size() && !found; ++i) {
        const ExtrudeInfo &e = es.at(i);
        if (std::fabs(v.filletZ - (v.filletDz < 0 ? e.x1 : e.x0)) > 0.02)
            continue;                                   // 이 판의 앞·뒤 면 모서리가 아님
        for (int r = 0; r < e.rings.size() && !found; ++r) {
            const QPolygonF &g = e.rings.at(r);
            const int nv = g.size();
            for (int k = 0; k < nv && nv >= 4 && !found; ++k) {
                for (int dir = -1; dir <= 1 && !found; dir += 2) {
                    // 벽 변: p(위) → q(아래), 모서리 자리에 곧게 서 있음
                    const QPointF p = g.at(k) - v.a0, q = g.at((k + dir + nv) % nv) - v.a0;
                    const double wp = dot2(p, n), wq = dot2(q, n);
                    if (std::fabs(dot2(p, u) - v.filletS) > 0.02 || std::fabs(dot2(q, u) - v.filletS) > 0.02 || wp - wq < 0.5 ||
                        wq > v.x1 || wp < v.x0)
                        continue;
                    // 아래 끝에서 바깥으로 완만하게 꺾이며 내려가는 호
                    int j = (k + dir + nv) % nv;
                    QPointF prev = q - p;
                    prev /= std::hypot(prev.x(), prev.y());
                    const QPointF first = prev;
                    QPointF end = q;
                    for (int step = 0; step < nv; ++step) {
                        const int j2 = (j + dir + nv) % nv;
                        QPointF d = g.at(j2) - g.at(j);
                        const double L = std::hypot(d.x(), d.y());
                        if (L < 1e-9) {
                            j = j2;
                            continue;
                        }
                        d /= L;
                        if (dot2(d, n) >= -1e-6 || dot2(d, u) * v.filletDs > 1e-6 ||
                            dot2(d, prev) < std::cos(qDegreesToRadians(35.0)))
                            break;                      // 더 내려가지 않음 (받침 윗면에 닿음)
                        prev = d;
                        end = g.at(j2) - v.a0;
                        j = j2;
                    }
                    const double fl = std::fabs(dot2(end, u) - v.filletS), drop = wq - dot2(end, n);
                    // 사분원인가: 퍼진 길이 = 내려간 높이, 거의 90° 꺾임
                    if (fl < 0.05 || std::fabs(fl - drop) > 0.05 * std::max(fl, drop) || dot2(first, prev) > 0.5)
                        continue;
                    if (v.x0 < dot2(end, n) - 0.05 || v.x0 > wq + 0.05)
                        continue;                       // 세로 R 이 바닥 R 까지 내려오지 않음
                    out.flare = fl;
                    out.base = dot2(end, n);
                    out.top = wq;
                    out.z0 = e.x0;
                    out.z1 = e.x1;
                    found = true;
                }
            }
        }
    }
    if (!found)
        return false;
    // 옆면 바닥의 안쪽 R 기록: 같은 면·같은 높이·같은 크기로 이 모서리까지 뻗음
    const QList<ExtrudeInfo> bs = bosses(scene, v.host);
    for (int i = 0; i < bs.size(); ++i) {
        const ExtrudeInfo &b = bs.at(i);
        if (!b.edgeFillet || b.cut || b.filletPath || b.filletFront || b.filletFree || b.filletChamfer)
            continue;
        const double ba = qDegreesToRadians(b.angleDeg);
        const QPointF bn(std::cos(ba), std::sin(ba)), bu(-bn.y(), bn.x());
        if (std::fabs(dot2(bn, n)) > 1e-6 || std::fabs(b.filletR - out.flare) > 0.02 ||
            std::fabs(b.filletZ - v.filletZ) > 0.02 || b.filletDz == v.filletDz || dot2(bu, n) * b.filletDs <= 0.0 ||
            std::fabs(dot2(b.a0 + bu * b.filletS - v.a0, n) - out.base) > 0.05)
            continue;
        const double t = dot2(v.a0 + u * v.filletS - b.a0, bn);   // 모서리 자리 (b 가 뻗은 방향)
        if (t >= b.x0 - 0.2 && t <= b.x1 + 0.2 && std::min(std::fabs(t - b.x0), std::fabs(t - b.x1)) <= out.flare + 0.2)
            return true;
    }
    return false;
}

QPolygonF PlateView::leanRing(double s, double z, int ds, int dz, double rs, double rz, double over)
{
    // filletRing 을 s·Z 방향으로 따로 늘인 것 — 두 직선 변은 바깥으로 over 만큼 내밂
    QPolygonF p;
    p << QPointF(s - ds * over, z - dz * over) << QPointF(s + ds * rs, z - dz * over);
    const int steps = 16;
    for (int k = 0; k <= steps; ++k) {
        const double t = (M_PI / 2.0) * double(k) / steps;
        p << QPointF(s + ds * rs * (1.0 - std::sin(t)), z + dz * rz * (1.0 - std::cos(t)));
    }
    p << QPointF(s - ds * over, z + dz * rz);
    if (ringSigned(p) < 0.0)
        std::reverse(p.begin(), p.end());               // 바깥 고리 = 반시계
    return p;
}

QPolygonF PlateView::filletRing(double s, double z, int ds, int dz, double r, double over)
{
    // 꼭짓점 (s, z) 에서 사분면 (ds, dz) 쪽 R×R 사각 − 중심 (s + ds·R, z + dz·R) 반지름 R 원 = 꼭짓점 쪽 조각
    //   두 직선 변은 반대쪽으로 over 만큼 내밀어 맞닿은 면에 얇은 막·틈이 생기지 않게
    QPolygonF p;
    p << QPointF(s - ds * over, z - dz * over) << QPointF(s + ds * r, z - dz * over);
    const QPointF c(s + ds * r, z + dz * r);
    const int steps = 16;
    for (int k = 0; k <= steps; ++k) {
        const double t = (M_PI / 2.0) * double(k) / steps;
        p << QPointF(c.x() - ds * r * std::sin(t), c.y() - dz * r * std::cos(t));
    }
    p << QPointF(s - ds * over, z + dz * r);
    if (ringSigned(p) < 0.0)
        std::reverse(p.begin(), p.end());               // 바깥 고리 = 반시계
    return p;
}

QPolygonF PlateView::chamferRing(double s, double z, int ds, int dz, double a, double b, double over)
{
    // 빗변 두 끝: Z 쪽 면 위 (s + ds·a, z) · s 쪽 면 위 (s, z + dz·b). filletRing 의 두 접점 자리와 같은 짜임
    //   (R 호 대신 곧은 빗변) — 두 직선 변은 반대쪽으로 over 만큼 내밀어 맞닿은 면에 얇은 막·틈이 생기지 않게
    QPolygonF p;
    p << QPointF(s - ds * over, z - dz * over) << QPointF(s + ds * a, z - dz * over) << QPointF(s + ds * a, z)
      << QPointF(s, z + dz * b) << QPointF(s - ds * over, z + dz * b);
    if (ringSigned(p) < 0.0)
        std::reverse(p.begin(), p.end());               // 바깥 고리 = 반시계
    return p;
}

bool PlateView::edgeCornerAt(MyGraphicsScene *scene, const QPointF &pos, double tol, EdgeCorner &out, QString *why)
{
    QString plate;
    FaceView fv;
    QPointF vertex;
    if (!edgeVertexAt(scene, pos, tol, plate, fv, vertex, why))
        return false;
    return edgeCornerOf(scene, plate, fv, vertex, out, why);
}

bool PlateView::edgeVertexAt(MyGraphicsScene *scene, const QPointF &pos, double tol, QString &plate, FaceView &fv,
                             QPointF &vertex, QString *why)
{
    if (!scene)
        return false;
    // 먼저 가까운 투상도 선 꼭짓점 (뷰 태그가 있는 선만) — 가벼운 검색
    QPointF best;
    QString bestView;
    double bestD = tol;
    bool any = false;
    const QList<QGraphicsItem *> items =
        scene->items(QRectF(pos.x() - tol, pos.y() - tol, 2.0 * tol, 2.0 * tol), Qt::IntersectsItemShape);
    for (int i = 0; i < items.size(); ++i) {
        const QString vid = items.at(i)->data(MECH_VIEW_ID).toString();
        if (vid.isEmpty() || !items.at(i)->isVisible())
            continue;
        const CadItem *ci = dynamic_cast<const CadItem *>(items.at(i));
        if (!ci)
            continue;
        const QPainterPath path = items.at(i)->sceneTransform().map(ci->geometryPath());
        for (int k = 0; k < path.elementCount(); ++k) {
            const QPainterPath::Element el = path.elementAt(k);
            if (!el.isMoveTo() && !el.isLineTo())
                continue;
            const double d = QLineF(pos, QPointF(el.x, el.y)).length();
            if (d <= bestD) {
                bestD = d;
                best = QPointF(el.x, el.y);
                bestView = vid;
                any = true;
            }
        }
    }
    if (!any) {
        if (why)
            *why = QStringLiteral("클릭한 곳 가까이에 판 투상도(측면도·평면도·보조 투상도) 꼭짓점이 없습니다.");
        return false;
    }
    // 그 선의 뷰가 판 뷰인가 (꼭짓점이 든 판 뷰 사각 → 뷰 UUID 비교)
    bool found = false;
    QPointF probe = best;
    for (int k = 0; k < 9 && !found; ++k) {
        if (k > 0) {
            const double a = M_PI / 4.0 * (k - 1);
            probe = best + QPointF(std::cos(a), std::sin(a)) * tol;
        }
        found = PlateView::viewAt(scene, probe, plate, fv) && fv.viewId == bestView;
    }
    if (!found) {
        if (why)
            *why = QStringLiteral("판의 측면도·평면도·보조 투상도 안의 모서리를 클릭하세요.");
        return false;
    }
    vertex = best;
    return true;
}

bool PlateView::viewById(MyGraphicsScene *scene, const QString &viewId, QString &plate, FaceView &view)
{
    if (!scene || viewId.isEmpty())
        return false;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechExtrude") || !it.value().props.value(QStringLiteral("Standalone")).toBool())
            continue;
        const QList<FaceView> fvs = views(scene, it.key());
        for (int i = 0; i < fvs.size(); ++i)
            if (fvs.at(i).viewId == viewId) {
                plate = it.key();
                view = fvs.at(i);
                return true;
            }
    }
    return false;
}

namespace {
// 모서리의 뷰 쪽 정보 채우기 (자리·범위는 부른 쪽이)
void fillCorner(PlateView::EdgeCorner &out, const QString &plate, const PlateView::FaceView &fv, const QPointF &at)
{
    out.plate = plate;
    out.viewId = fv.viewId;
    out.viewKind = fv.kind;
    out.normalDeg = qRadiansToDegrees(std::atan2(fv.n.y(), fv.n.x()));
    out.viewCenter = fv.center;
    out.n = fv.n;
    out.u = fv.u;
    out.at = at;
}
} // namespace

bool PlateView::edgeCornerOf(MyGraphicsScene *scene, const QString &plate, const FaceView &fv, const QPointF &best,
                             EdgeCorner &out, QString *why, double probe, int wantDs, int wantDz)
{
    if (!scene)
        return false;
    FilletSolids so;
    if (!collectSolids(scene, plate, so))
        return false;
    QPointF a0, ref;
    ExtrudeInfo pe;
    if (!frame(scene, plate, pe, a0, ref))
        return false;
    const QPointF n = fv.n, u = fv.u;
    const double s = dot2(best - fv.center, u), z = -dot2(best - fv.center, n);
    // 단면 평면: 절단 높이에서 이 꼭짓점을 지나는 기운 모서리가 먼저 (2026-12-24)
    //   (곧은 모서리 찾기는 같은 자리의 짧은 세로 발 같은 엉뚱한 모서리를 잡을 수 있음)
    if (fv.planCut && leanCornerOf(so, a0, n, u, s, z, fv.wCut, true, out)) {
        fillCorner(out, plate, fv, best);
        return true;
    }
    // 단면 평면: 벽 아래 바닥 R 이 끝나는 선의 꼭짓점 → 그 벽의 모서리 (2026-12-24)
    if (fv.planCut) {
        int cds = 0, cdz = 0;
        double fs = 0.0, fz = 0.0;
        if (cornerKind(so, a0, n, u, s, z, fv.wCut, 0.02, cds, cdz) == 0 && flareWallAt(so, a0, n, u, s, z, fv.wCut, fs, fz) &&
            (std::fabs(fs - s) > 0.02 || std::fabs(fz - z) > 0.02))
            return edgeCornerOf(scene, plate, fv, fv.center + u * fs - n * fz, out, why, probe, wantDs, wantDz);
    }
    const QList<double> uw = wBreaks(so, a0, n);
    // 구간마다 모서리 판정 → 같은 종류·같은 사분면이 이어진 가장 긴 구간
    const double e = std::max(0.02, probe);
    int bestKind = 0, bestDs = 0, bestDz = 0;
    double bestW0 = 0.0, bestW1 = 0.0;
    // 첫 번째는 원하는 사분면(클릭한 쪽)만, 없으면 두 번째에 모든 사분면
    const bool want = wantDs != 0 || wantDz != 0;
    for (int pass = want ? 0 : 1; pass < 2 && bestKind == 0; ++pass) {
        int runKind = 0, runDs = 0, runDz = 0;
        double runW0 = 0.0, runW1 = 0.0;
        for (int i = 0; i + 1 < uw.size(); ++i) {
            const double w0 = uw.at(i), w1 = uw.at(i + 1);
            int ds = 0, dz = 0;
            int kind = cornerKind(so, a0, n, u, s, z, (w0 + w1) * 0.5, e, ds, dz);
            if (pass == 0 && kind != 0 && ((wantDs != 0 && ds != wantDs) || (wantDz != 0 && dz != wantDz)))
                kind = 0;                                   // 클릭한 쪽이 아닌 사분면
            // 안쪽 R 구간 사이에 꼭짓점이 재료 속에 묻힌 구간(네 사분면 모두 재료 — 예: 리브를 가로지르는 가운데 리브)이
            //   있으면 끊지 않고 이어 감 (2026-12-05, 사용자 보고: 오른쪽 측면도에서 리브 아래에 R 을 주었더니
            //   가운데 리브에 막혀 한쪽 절반에만 R 이 들어갔음). 묻힌 곳의 R 조각은 재료 속이라 모양을 바꾸지 않음.
            //   끝은 마지막 R 구간 (묻힌 구간으로 끝나면 다음 R 구간이 없으므로 늘리지 않음)
            if (kind == 0 && runKind == 1 && std::fabs(w0 - runW1) < 1e-6) {
                const double wm = (w0 + w1) * 0.5;
                const bool buried = solidsHave(so, planePoint(a0, n, u, s + e, wm), z + e) &&
                                    solidsHave(so, planePoint(a0, n, u, s - e, wm), z + e) &&
                                    solidsHave(so, planePoint(a0, n, u, s + e, wm), z - e) &&
                                    solidsHave(so, planePoint(a0, n, u, s - e, wm), z - e);
                if (buried) {
                    // 다음에 같은 종류·사분면 R 구간이 이어지면 그때 runW1 을 늘림 — 여기서는 끝 위치만 미뤄 둠
                    int k = i + 1;
                    bool joined = false;
                    double joinW1 = w1;
                    for (; k + 1 < uw.size(); ++k) {
                        const double v0 = uw.at(k), v1 = uw.at(k + 1);
                        int ds2 = 0, dz2 = 0;
                        const int kind2 = cornerKind(so, a0, n, u, s, z, (v0 + v1) * 0.5, e, ds2, dz2);
                        if (kind2 == runKind && ds2 == runDs && dz2 == runDz) {
                            joined = true;
                            joinW1 = v1;
                            break;
                        }
                        const double vm = (v0 + v1) * 0.5;
                        const bool b2 = solidsHave(so, planePoint(a0, n, u, s + e, vm), z + e) &&
                                        solidsHave(so, planePoint(a0, n, u, s - e, vm), z + e) &&
                                        solidsHave(so, planePoint(a0, n, u, s + e, vm), z - e) &&
                                        solidsHave(so, planePoint(a0, n, u, s - e, vm), z - e);
                        if (!b2)
                            break;
                    }
                    if (joined) {
                        runW1 = joinW1;                     // 묻힌 구간 + 다음 R 구간까지 한 구간
                        i = k;                              // 그 R 구간까지 건너뜀 (루프의 ++i 로 다음 구간)
                        if (runW1 - runW0 > bestW1 - bestW0) {
                            bestKind = runKind;
                            bestDs = runDs;
                            bestDz = runDz;
                            bestW0 = runW0;
                            bestW1 = runW1;
                        }
                        continue;
                    }
                }
            }
            if (kind != 0 && kind == runKind && ds == runDs && dz == runDz && std::fabs(w0 - runW1) < 1e-6) {
                runW1 = w1;
            } else {
                runKind = kind;
                runDs = ds;
                runDz = dz;
                runW0 = w0;
                runW1 = w1;
            }
            if (runKind != 0 && runW1 - runW0 > bestW1 - bestW0) {
                bestKind = runKind;
                bestDs = runDs;
                bestDz = runDz;
                bestW0 = runW0;
                bestW1 = runW1;
            }
        }
    }
    // 단면 평면: 절단면 아래로 보이는 빗변의 아래 끝을 고름 → 그 빗변 모서리.
    //   단, 빗변 바로 아래에 1 이상 긴 곧은 모서리(높은 발)가 이어져 있으면 보이는 그 모서리가 먼저
    EdgeCorner low;
    if (fv.planCut && leanCornerOf(so, a0, n, u, s, z, fv.wCut, false, low) &&
        !(bestKind != 0 && bestW1 - bestW0 >= 1.0 && std::fabs(bestW1 - low.w0) < 1e-3)) {
        out = low;
        fillCorner(out, plate, fv, best);
        return true;
    }
    if (bestKind == 0) {
        if (why)
            *why = QStringLiteral("이 꼭짓점은 R 을 넣을 수 있는 모서리가 아닙니다 (안쪽·바깥 모서리만).");
        return false;
    }
    fillCorner(out, plate, fv, best);
    out.leanS = 0.0;
    out.leanZ = 0.0;
    out.leanFoot = false;
    out.s = s;
    out.z = z;
    out.ds = bestDs;
    out.dz = bestDz;
    out.concave = (bestKind == 1);
    out.w0 = bestW0;
    out.w1 = bestW1;
    return true;
}

bool PlateView::filletFits(MyGraphicsScene *scene, const EdgeCorner &c, double r)
{
    if (r <= 1e-6)
        return false;
    FilletSolids so;
    if (!collectSolids(scene, c.plate, so))
        return false;
    QPointF a0, ref;
    ExtrudeInfo pe;
    if (!frame(scene, c.plate, pe, a0, ref))
        return false;
    const double e = 0.02;
    const double len = c.w1 - c.w0;
    // 구간 1/4·1/2·3/4 지점에서 확인 (끝은 다른 모서리 R 로 이미 깎였을 수 있음 — 끝은 extendCut 이 처리)
    const double wsamp[3] = {c.w0 + len * 0.25, (c.w0 + c.w1) * 0.5, c.w1 - len * 0.25};
    for (int i = 0; i < 3; ++i) {
        const double w = wsamp[i];
        // 두 면이 R 만큼 이어지나: 안쪽 = 빈 사분면 옆 재료 면, 바깥 = 재료 사분면의 두 면
        const double sgn = c.concave ? -1.0 : 1.0;
        // 기운 모서리: 자리가 w 를 따라 옮겨 가고, 단면에서 R 이 기운 방향으로 늘어남 (곧은 모서리는 기울기 0 이라 그대로)
        const double cs = c.s + c.leanS * (w - c.w0), cz = c.z + c.leanZ * (w - c.w0);
        const double rs = r * std::sqrt(1.0 + c.leanS * c.leanS), rz = r * std::sqrt(1.0 + c.leanZ * c.leanZ);
        const bool f1 = solidsHave(so, planePoint(a0, c.n, c.u, cs + c.ds * rs * 0.999, w), cz + sgn * c.dz * e);
        const bool f2 = solidsHave(so, planePoint(a0, c.n, c.u, cs + sgn * c.ds * e, w), cz + c.dz * rz * 0.999);
        if (!f1 || !f2)
            return false;
    }
    return true;
}

void PlateView::stampFilletSize(const ExtrudeInfo &plate, QMap<QString, QVariant> &pr)
{
    const QRectF b = ringsBox(plate.rings);
    pr[QStringLiteral("FilletPw")] = b.width();
    pr[QStringLiteral("FilletPh")] = b.height();
    pr[QStringLiteral("FilletPz0")] = plate.x0;
    pr[QStringLiteral("FilletPz1")] = plate.x1;
}

namespace {
// 판 바깥 끝(±옛 반폭)에 있던 값은 새 반폭으로. 아니면 그대로 (over = 끝보다 조금 내민 값까지 끝으로 봄)
bool followEdge(double &v, double oldHalf, double newHalf, double over)
{
    if (v > oldHalf - 0.01 && v < oldHalf + over) {
        v += newHalf - oldHalf;
        return true;
    }
    if (v < -oldHalf + 0.01 && v > -oldHalf - over) {
        v -= newHalf - oldHalf;
        return true;
    }
    return false;
}

// 앞뒤 Z: 판 앞면·뒷면에 있던 값은 새 앞면·뒷면으로
void followZ(double &z, double o0, double o1, double n0, double n1)
{
    if (std::fabs(z - o1) < 0.01)
        z = n1;
    else if (std::fabs(z - o0) < 0.01)
        z = n0;
}
} // namespace

void PlateView::filletPlace(MyGraphicsScene *scene, const QString &plateUuid, const ExtrudeInfo &plate,
                            const QMap<QString, QVariant> &pr, double &s, double &z, double &w0, double &w1)
{
    s = pr.value(QStringLiteral("FilletS")).toDouble();
    z = pr.value(QStringLiteral("FilletZ")).toDouble();
    w0 = pr.value(QStringLiteral("FilletW0")).toDouble();
    w1 = pr.value(QStringLiteral("FilletW1")).toDouble();
    if (!pr.contains(QStringLiteral("FilletPw")))
        return;                                         // 크기를 남기지 않은 기록
    const QRectF nb = ringsBox(plate.rings);
    const double ow = pr.value(QStringLiteral("FilletPw")).toDouble() / 2.0, oh = pr.value(QStringLiteral("FilletPh")).toDouble() / 2.0;
    const double nw = nb.width() / 2.0, nh = nb.height() / 2.0;
    const double o0 = pr.value(QStringLiteral("FilletPz0")).toDouble(), o1 = pr.value(QStringLiteral("FilletPz1")).toDouble();
    const bool sizeXy = std::fabs(ow - nw) > 1e-6 || std::fabs(oh - nh) > 1e-6;
    const bool sizeZ = std::fabs(o0 - plate.x0) > 1e-6 || std::fabs(o1 - plate.x1) > 1e-6;
    if (!sizeXy && !sizeZ)
        return;
    const bool front = pr.value(QStringLiteral("FilletFront")).toBool();
    if (sizeZ) {
        if (front) {
            followZ(w0, o0, o1, plate.x0, plate.x1);
            followZ(w1, o0, o1, plate.x0, plate.x1);
        } else {
            followZ(z, o0, o1, plate.x0, plate.x1);
        }
    }
    if (!sizeXy)
        return;
    // 안쪽 단 모서리: 판 가운데(기준점)가 옮겨진 만큼 도면에서는 제자리 → 지금 고리에 그 꼭짓점이 있는 쪽을 고름
    const QPointF c = nb.center();
    QList<QPointF> verts;                               // 판·합친 판 고리 꼭짓점 (판 가운데에서 잰 값)
    {
        QList<QPolygonF> rings = plate.rings;
        const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
        for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
            ExtrudeInfo bi;
            if (it.value().type == QLatin1String("MechExtrude") &&
                it.value().props.value(QStringLiteral("BoolInto")).toString() == plateUuid &&
                ExtrudeFeature::resolve(scene, it.key(), bi) && bi.boolRole == ExtrudeInfo::BoolMerged)
                rings << bi.rings;
        }
        for (int r = 0; r < rings.size(); ++r)
            for (int k = 0; k < rings.at(r).size(); ++k)
                verts << rings.at(r).at(k) - c;
    }
    const double tol = 0.02;
    if (front) {
        const double dx = nw - ow, dy = nh - oh;
        double fx = s, fy = z;
        const bool ex = followEdge(fx, ow, nw, 0.01), ey = followEdge(fy, oh, nh, 0.01);
        QList<QPointF> tries;                           // 앞에 있는 것부터 맞는지 봄
        const double xs[4] = {fx, s, s + dx, s - dx}, ys[4] = {fy, z, z + dy, z - dy};
        for (int i = 0; i < 4; ++i)
            for (int k = 0; k < 4; ++k)
                tries << QPointF(xs[i], ys[k]);
        for (int t = 0; t < tries.size(); ++t)
            for (int k = 0; k < verts.size(); ++k)
                if (QLineF(tries.at(t), verts.at(k)).length() < tol) {
                    s = tries.at(t).x();
                    z = tries.at(t).y();
                    return;
                }
        if (ex)
            s = fx;
        if (ey)
            z = fy;
        return;
    }
    const double ang = qDegreesToRadians(pr.value(QStringLiteral("FilletAngle")).toDouble());
    const QPointF n(std::cos(ang), std::sin(ang)), u(-n.y(), n.x());
    // 비스듬한 뷰는 사각의 반폭으로 끝을 알 수 없음 → 가로·세로 방향 뷰만
    if (std::fabs(n.x() * n.y()) > 1e-6)
        return;
    const double ou = std::fabs(u.x()) * ow + std::fabs(u.y()) * oh, nu = std::fabs(u.x()) * nw + std::fabs(u.y()) * nh;
    const double on = std::fabs(n.x()) * ow + std::fabs(n.y()) * oh, nn = std::fabs(n.x()) * nw + std::fabs(n.y()) * nh;
    if (!followEdge(s, ou, nu, 0.01)) {
        const double tries[3] = {s, s + (nu - ou), s - (nu - ou)};
        bool found = false;
        for (int t = 0; t < 3 && !found; ++t)
            for (int k = 0; k < verts.size() && !found; ++k)
                if (std::fabs(verts.at(k).x() * u.x() + verts.at(k).y() * u.y() - tries[t]) < tol) {
                    s = tries[t];
                    found = true;
                }
    }
    // 모서리 길이: 판 끝까지 가던 쪽은 새 끝까지 (깎기는 끝보다 조금 내밀기도 함)
    followEdge(w0, on, nn, 1.0);
    followEdge(w1, on, nn, 1.0);
}

bool PlateView::filletSection(MyGraphicsScene *scene, const QString &plateUuid, const QMap<QString, QVariant> &pr,
                              ExtrudeInfo &info)
{
    ExtrudeInfo pe;
    QPointF a0, ref;
    if (!frame(scene, plateUuid, pe, a0, ref))
        return false;
    const double r = pr.value(QStringLiteral("FilletR")).toDouble();
    if (pr.value(QStringLiteral("FilletLean")).toBool()) {
        // 기운 모서리 R (2026-12-24): 모서리 시작 자리(w0) + 기울기. 고리는 비워 둠 — 높이마다 자리가 달라
        //   쓰는 쪽(단면 평면·3D 커터)이 leanRing 으로 만든다
        const double lw0 = pr.value(QStringLiteral("FilletW0")).toDouble(), lw1 = pr.value(QStringLiteral("FilletW1")).toDouble();
        if (r <= 1e-6 || lw1 - lw0 <= 1e-6)
            return false;
        info.edgeFillet = true;
        info.filletPath = true;
        info.filletLean = true;
        info.cut = true;
        info.plateBoss = true;
        info.filletR = r;
        info.filletS = pr.value(QStringLiteral("FilletS")).toDouble();
        info.filletZ = pr.value(QStringLiteral("FilletZ")).toDouble();
        info.filletDs = pr.value(QStringLiteral("FilletDs")).toInt();
        info.filletDz = pr.value(QStringLiteral("FilletDz")).toInt();
        info.leanS = pr.value(QStringLiteral("LeanS")).toDouble();
        info.leanZ = pr.value(QStringLiteral("LeanZ")).toDouble();
        info.leanFoot = pr.value(QStringLiteral("LeanFoot")).toBool();
        info.angleDeg = pr.value(QStringLiteral("FilletAngle")).toDouble();
        info.x0 = lw0;
        info.x1 = lw1;
        info.a0 = a0;
        info.viewId.clear();
        return true;
    }
    if (pr.value(QStringLiteral("FilletPath")).toBool()) {
        // 둘레 R: 경로(판 기준 a0 에서 잰 값) + 놓인 판의 윗면/아랫면 Z
        ExtrudeInfo slab;
        const QString slabId = pr.value(QStringLiteral("Slab")).toString();
        if (r <= 1e-6 || !ExtrudeFeature::resolve(scene, slabId.isEmpty() ? plateUuid : slabId, slab))
            return false;
        const bool top = pr.value(QStringLiteral("PathTop")).toBool();
        const QJsonArray pj = QJsonDocument::fromJson(pr.value(QStringLiteral("PathRel")).toString().toUtf8()).array();
        QList<QPointF> pts;
        for (int i = 0; i < pj.size(); ++i)
            pts << a0 + QPointF(pj.at(i).toArray().at(0).toDouble(), pj.at(i).toArray().at(1).toDouble());
        if (pts.size() < 2)
            return false;
        info.edgeFillet = true;
        info.filletPath = true;
        info.cut = true;
        info.plateBoss = true;
        info.filletR = r;
        info.filletZ = top ? slab.x1 : slab.x0;
        info.filletDz = top ? -1 : 1;
        info.filletPathPts = pts;
        info.filletPathClosed = pr.value(QStringLiteral("PathClosed")).toBool();
        info.a0 = a0;
        info.viewId.clear();
        return true;
    }
    if (r <= 1e-6)
        return false;
    if (pr.value(QStringLiteral("FilletFree")).toBool()) {
        const double w0 = pr.value(QStringLiteral("FilletW0")).toDouble(), w1 = pr.value(QStringLiteral("FilletW1")).toDouble();
        if (w1 - w0 <= 1e-6)
            return false;
        // 원호–직선 R: 조각 고리(뷰 s, Z)를 그대로 (2026-12-05). 살 붙이기 조각 — 모서리 방향 n 으로 w0~w1
        const QJsonArray rj = QJsonDocument::fromJson(pr.value(QStringLiteral("FilletRing")).toString().toUtf8()).array();
        QPolygonF ring;
        for (int i = 0; i < rj.size(); ++i)
            ring << QPointF(rj.at(i).toArray().at(0).toDouble(), rj.at(i).toArray().at(1).toDouble());
        if (ring.size() < 3)
            return false;
        info.rings = QList<QPolygonF>{ring};
        info.a0 = a0;
        info.angleDeg = pr.value(QStringLiteral("FilletAngle")).toDouble();
        info.x0 = w0;
        info.x1 = w1;
        info.plateBoss = true;
        info.edgeFillet = true;
        info.filletFree = true;
        info.filletR = r;
        info.filletS = pr.value(QStringLiteral("FilletS")).toDouble();   // R 호 중심
        info.filletZ = pr.value(QStringLiteral("FilletZ")).toDouble();
        info.filletDs = 0;
        info.filletDz = 0;
        info.filletT1 = QPointF(pr.value(QStringLiteral("FilletT1s")).toDouble(), pr.value(QStringLiteral("FilletT1z")).toDouble());
        info.filletT2 = QPointF(pr.value(QStringLiteral("FilletT2s")).toDouble(), pr.value(QStringLiteral("FilletT2z")).toDouble());
        info.filletCc = QPointF(pr.value(QStringLiteral("FilletCs")).toDouble(), pr.value(QStringLiteral("FilletCz")).toDouble());
        info.filletCr = pr.value(QStringLiteral("FilletCr")).toDouble();
        info.filletP = QPointF(pr.value(QStringLiteral("FilletPs")).toDouble(), pr.value(QStringLiteral("FilletPz")).toDouble());
        info.viewId.clear();
        return true;
    }
    // 꼭짓점: 측면·평면 R = 판 기준 (s, Z). 정면 R 은 도면 X, Y — FilletRel 이면 판 기준점 a0 에서 잰 값
    //   (판을 MOVE 로 옮기면 a0 가 따라가므로 R 도 따라감. 옛 기록은 절대 좌표 — 파일 열 때 EdgeFillet::migrate 가 바꿈)
    //   판 크기를 바꾼 뒤에는 그 모서리를 따라 고친 자리
    double fs = 0.0, fz = 0.0, w0 = 0.0, w1 = 0.0;
    filletPlace(scene, plateUuid, pe, pr, fs, fz, w0, w1);
    if (w1 - w0 <= 1e-6)
        return false;
    const bool front = pr.value(QStringLiteral("FilletFront")).toBool();
    if (front && pr.value(QStringLiteral("FilletRel")).toBool()) {
        fs += a0.x();
        fz += a0.y();
    }
    // 모따기 C (2026-12-07): 같은 사분면 조각이지만 빗변 — r = 두 거리 중 큰 값, ChamferS·ChamferZ = 두 거리
    const bool chamfer = pr.value(QStringLiteral("Chamfer")).toBool();
    const double ca = chamfer ? pr.value(QStringLiteral("ChamferS"), r).toDouble() : 0.0;
    const double cb = chamfer ? pr.value(QStringLiteral("ChamferZ"), r).toDouble() : 0.0;
    if (chamfer && (ca <= 1e-6 || cb <= 1e-6))
        return false;
    const int fds = pr.value(QStringLiteral("FilletDs")).toInt(), fdz = pr.value(QStringLiteral("FilletDz")).toInt();
    info.rings = QList<QPolygonF>{chamfer ? chamferRing(fs, fz, fds, fdz, ca, cb, kFilletOver)
                                          : filletRing(fs, fz, fds, fdz, r, kFilletOver)};
    info.filletChamfer = chamfer;
    info.chamferS = ca;
    info.chamferZ = cb;
    info.a0 = a0;
    info.angleDeg = pr.value(QStringLiteral("FilletAngle")).toDouble();
    info.x0 = w0;
    info.x1 = w1;
    info.plateBoss = true;
    info.edgeFillet = true;
    if (front) {
        // 정면 R: 단면 = 도면 X, Y (정면 파내기·합친 판과 같은 좌표), Z 범위 = w0~w1
        info.filletFront = true;
        info.standalone = true;
        info.plateFront = true;
        info.plateBoss = false;
        info.a0 = QPointF(0.0, 0.0);
        info.angleDeg = 0.0;
    }
    info.filletS = fs;                                  // 정면 R 은 도면 절대 좌표로 풀어 둠 (3D·단면 계산용)
    info.filletZ = fz;
    info.filletR = r;
    info.filletDs = pr.value(QStringLiteral("FilletDs")).toInt();
    info.filletDz = pr.value(QStringLiteral("FilletDz")).toInt();
    info.viewId.clear();                                // 그린 뷰에도 R 조각 외형을 그림 (사용자가 그린 스케치 선이 없음)
    return true;
}

bool PlateView::straightRingEdge(MyGraphicsScene *scene, const EdgeCorner &c)
{
    if (c.isLean())
        return true;                                    // 기운 모서리는 고리의 곧은 변에서 찾은 것
    if (!scene || c.front)
        return false;
    FilletSolids so;
    if (!collectSolids(scene, c.plate, so))
        return false;
    QPointF a0, ref;
    ExtrudeInfo pe;
    if (!frame(scene, c.plate, pe, a0, ref))
        return false;
    // 판 A 와 합친·빼기 판 B(도면 X, Y 고리)만 본다 — 돌기·파내기는 뷰 좌표 고리라 여기서는 제외
    QList<QList<QPolygonF>> ringSets;
    ringSets << so.a.rings;
    for (int i = 0; i < so.parts.size(); ++i)
        if (so.parts.at(i).standalone)
            ringSets << so.parts.at(i).rings;
    const double sTol = 1e-3;
    for (int g = 0; g < ringSets.size(); ++g) {
        const QList<QPolygonF> &rings = ringSets.at(g);
        for (int r = 0; r < rings.size(); ++r) {
            const QPolygonF &p = rings.at(r);
            const int nv = p.size();
            if (nv < 3)
                continue;
            for (int k = 0; k < nv; ++k) {
                const QPointF pa = p.at(k), pb = p.at((k + 1) % nv);
                // 두 끝이 모두 모서리 자리(s)에 있음 = 보는 방향(w)과 나란한 변
                if (std::fabs(dot2(pa - a0, c.u) - c.s) > sTol || std::fabs(dot2(pb - a0, c.u) - c.s) > sTol)
                    continue;
                double wa = dot2(pa - a0, c.n), wb = dot2(pb - a0, c.n);
                if (wa > wb)
                    std::swap(wa, wb);
                if (wb - wa < 1.0)
                    continue;                           // 호를 쪼갠 짧은 변일 수 있음
                if (std::min(wb, c.w1) - std::max(wa, c.w0) < 0.5)
                    continue;                           // 모서리 구간과 안 겹침
                if (isCrease(p, k) || isCrease(p, (k + 1) % nv))
                    return true;                        // 한쪽 끝이라도 꺾임 → 곧은 모서리
            }
        }
    }
    return false;
}

void PlateView::extendCut(MyGraphicsScene *scene, EdgeCorner &c, double r)
{
    // 바깥 R(깎기): 모서리로 판정된 구간 양 끝에 이어진 "모서리 아님" 구간(꼭짓점 둘레에 재료 없음 — 예: 정면도의 작은 R 로
    //   윗면이 조금 낮아진 끝 부분)이라도 R 조각 자리에 재료가 남아 있으면 그곳까지 깎는다.
    //   (그대로 두면 깎이지 않은 얇은 끝 조각이 측면도에서 뾰족한 모서리 선으로 남았음, 2026-11-30)
    if (!scene || c.concave || r <= 1e-6 || c.isLean())  // 기운 모서리는 찾을 때 이미 끝까지 잡음
        return;
    FilletSolids so;
    if (!collectSolids(scene, c.plate, so))
        return;
    QPointF a0, ref;
    ExtrudeInfo pe;
    if (!frame(scene, c.plate, pe, a0, ref))
        return;
    const QList<double> uw = wBreaks(so, a0, c.n);
    const double e = 0.02;
    // 오른쪽(+w)으로
    for (int i = 0; i + 1 < uw.size(); ++i) {
        const double w0 = uw.at(i), w1 = uw.at(i + 1);
        if (w0 < c.w1 - 1e-6)
            continue;
        if (std::fabs(w0 - c.w1) > 1e-6)
            break;                                      // 끊긴 곳
        const double wm = (w0 + w1) * 0.5;
        if (!othersEmpty(so, a0, c.n, c.u, c.s, c.z, c.ds, c.dz, e, wm) ||
            !cutPieceHasMaterial(so, a0, c.n, c.u, c.s, c.z, c.ds, c.dz, r, wm))
            break;
        c.w1 = w1;
    }
    // 왼쪽(−w)으로
    for (int i = uw.size() - 1; i >= 1; --i) {
        const double w0 = uw.at(i - 1), w1 = uw.at(i);
        if (w1 > c.w0 + 1e-6)
            continue;
        if (std::fabs(w1 - c.w0) > 1e-6)
            break;
        const double wm = (w0 + w1) * 0.5;
        if (!othersEmpty(so, a0, c.n, c.u, c.s, c.z, c.ds, c.dz, e, wm) ||
            !cutPieceHasMaterial(so, a0, c.n, c.u, c.s, c.z, c.ds, c.dz, r, wm))
            break;
        c.w0 = w0;
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// 정면도(단면 외형)에서 넣는 모서리 R — 앞뒤(Z)로 뻗은 모서리 (2026-11-30)
//   꼭짓점 (x*, y*) 둘레 네 사분면을 Z 구간마다 판정 (측면도 모서리와 같은 규칙, 좌표만 도면 X, Y × Z)
// ─────────────────────────────────────────────────────────────────────────────
namespace {

int frontCornerKind(const FilletSolids &so, double x, double y, double z, double e, int &dx, int &dy)
{
    const bool q[4] = {solidsHave(so, QPointF(x + e, y + e), z), solidsHave(so, QPointF(x - e, y + e), z),
                       solidsHave(so, QPointF(x - e, y - e), z), solidsHave(so, QPointF(x + e, y - e), z)};
    const int qx[4] = {1, -1, -1, 1}, qy[4] = {1, 1, -1, -1};
    int cnt = 0;
    for (int k = 0; k < 4; ++k)
        cnt += q[k] ? 1 : 0;
    if (cnt != 1 && cnt != 3)
        return 0;
    for (int k = 0; k < 4; ++k)
        if (q[k] == (cnt == 1)) {
            dx = qx[k];
            dy = qy[k];
        }
    return cnt == 3 ? 1 : 2;
}

// 꼭짓점 (x, y) 가 깊이 z 에서 재료 속에 묻혔나 (네 사분면 모두 재료)
//   이미 넣은 안쪽 R 조각(feet)도 재료로 봄 (2026-12-25): 웹 발치에 R 을 넣은 자리는 리브 모양에 그만큼
//   오목한 자리가 생겨, 웹을 사이에 둔 앞뒤 리브 발치가 이어지지 않은 것으로 판정됐음
bool frontBuriedWith(const FilletSolids &so, const QList<ExtrudeInfo> &feet, double x, double y, double z, double e)
{
    const int qx[4] = {1, -1, -1, 1}, qy[4] = {1, 1, -1, -1};
    for (int k = 0; k < 4; ++k) {
        const QPointF p(x + qx[k] * e, y + qy[k] * e);
        bool in = solidsHave(so, p, z);
        for (int i = 0; i < feet.size() && !in; ++i)
            in = partHas(feet.at(i), p, z);
        if (!in)
            return false;
    }
    return true;
}

// 판에 넣은 안쪽 R 조각 (정면 R·둘레 R 제외 — (s, Z) 고리로 재료 판정이 되는 것만)
QList<ExtrudeInfo> concaveFeet(MyGraphicsScene *scene, const QString &plate)
{
    QList<ExtrudeInfo> out;
    const QList<ExtrudeInfo> bs = PlateView::bosses(scene, plate);
    for (int i = 0; i < bs.size(); ++i)
        if (bs.at(i).edgeFillet && !bs.at(i).cut && !bs.at(i).filletFront && !bs.at(i).filletPath && !bs.at(i).rings.isEmpty())
            out << bs.at(i);
    return out;
}

// Z 끊는 점: 판·합친 판 두께 범위, 돌기 단면의 Z
QList<double> zBreaks(const FilletSolids &so)
{
    QList<double> zs;
    zs << so.a.x0 << so.a.x1;
    // 합친 회전체 깊이 범위
    for (int i = 0; i < so.revolves.size(); ++i) {
        const double h = so.revolves.at(i).front.boundingRect().height() * 0.5;
        zs << so.revolves.at(i).oz - h << so.revolves.at(i).oz + h;
    }
    for (int i = 0; i < so.parts.size(); ++i) {
        const ExtrudeInfo &e = so.parts.at(i);
        if (e.standalone) {
            zs << e.x0 << e.x1;
        } else {
            for (int r = 0; r < e.rings.size(); ++r)
                for (int k = 0; k < e.rings.at(r).size(); ++k)
                    zs << e.rings.at(r).at(k).y();
        }
    }
    std::sort(zs.begin(), zs.end());
    QList<double> uz;
    for (int i = 0; i < zs.size(); ++i)
        if (uz.isEmpty() || zs.at(i) - uz.last() > 1e-6)
            uz << zs.at(i);
    return uz;
}

bool frontOthersEmpty(const FilletSolids &so, double x, double y, int dx, int dy, double e, double z)
{
    const int qx[4] = {1, -1, -1, 1}, qy[4] = {1, 1, -1, -1};
    for (int k = 0; k < 4; ++k) {
        if (qx[k] == dx && qy[k] == dy)
            continue;
        if (solidsHave(so, QPointF(x + qx[k] * e, y + qy[k] * e), z))
            return false;
    }
    return true;
}

bool frontPieceHasMaterial(const FilletSolids &so, double x, double y, int dx, int dy, double r, double z)
{
    const double f[4] = {0.05, 0.15, 0.25, 0.4};
    const double cx = x + dx * r, cy = y + dy * r;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
            const double px = x + dx * r * f[i], py = y + dy * r * f[j];
            if ((px - cx) * (px - cx) + (py - cy) * (py - cy) <= r * r)
                continue;
            if (solidsHave(so, QPointF(px, py), z))
                return true;
        }
    return false;
}

} // namespace

bool PlateView::frontCornerOf(MyGraphicsScene *scene, const QString &plate, const QPointF &vertex, EdgeCorner &out,
                              const double *preferZ, QString *why, double probe, int wantDx, int wantDy)
{
    FilletSolids so;
    if (!scene || !collectSolids(scene, plate, so))
        return false;
    const QList<double> uz = zBreaks(so);
    const QList<ExtrudeInfo> feet = concaveFeet(scene, plate);
    const double e = std::max(0.02, probe);
    const double x = vertex.x(), y = vertex.y();
    // 같은 종류·사분면이 이어진 구간들
    struct Run {
        int kind, dx, dy;
        double z0, z1;
    };
    QList<Run> runs;
    for (int i = 0; i + 1 < uz.size(); ++i) {
        int dx = 0, dy = 0;
        const double zm = (uz.at(i) + uz.at(i + 1)) * 0.5;
        const int kind = frontCornerKind(so, x, y, zm, e, dx, dy);
        if (kind == 0) {
            // 안쪽 R 구간 뒤에 꼭짓점이 재료 속에 묻힌 구간(네 사분면 모두 재료 — 예: 가운데 리브를 가로지르는 리브)이
            //   오고, 그 너머에 같은 사분면 안쪽 R 구간이 다시 이어지면 한 구간으로 이어 감
            //   (2026-12-05, 사용자 보고: 정면도에서 리브 아래에 R 을 주었더니 리브 뒤쪽 절반에만 R 이 들어가
            //   앞에서는 숨은선 R 만 보였음 — 측면 edgeCornerOf 와 같은 규칙). 묻힌 곳의 R 조각은 재료 속이라 모양을 안 바꿈
            if (!runs.isEmpty() && runs.last().kind == 1 && std::fabs(runs.last().z1 - uz.at(i)) < 1e-6 &&
                frontBuriedWith(so, feet, x, y, zm, e)) {
                int k = i + 1;
                bool joined = false;
                for (; k + 1 < uz.size(); ++k) {
                    const double vm = (uz.at(k) + uz.at(k + 1)) * 0.5;
                    int dx2 = 0, dy2 = 0;
                    const int kind2 = frontCornerKind(so, x, y, vm, e, dx2, dy2);
                    if (kind2 == 1 && dx2 == runs.last().dx && dy2 == runs.last().dy) {
                        joined = true;
                        break;
                    }
                    if (kind2 != 0 || !frontBuriedWith(so, feet, x, y, vm, e))
                        break;
                }
                if (joined) {
                    runs.last().z1 = uz.at(k + 1);     // 묻힌 구간 + 다음 R 구간까지
                    i = k;                             // 그 R 구간까지 건너뜀 (루프의 ++i 로 다음 구간)
                }
            }
            continue;
        }
        if (!runs.isEmpty() && runs.last().kind == kind && runs.last().dx == dx && runs.last().dy == dy &&
            std::fabs(runs.last().z1 - uz.at(i)) < 1e-6)
            runs.last().z1 = uz.at(i + 1);
        else
            runs << Run{kind, dx, dy, uz.at(i), uz.at(i + 1)};
    }
    // 원하는 사분면(R 중심 쪽 = 안쪽 모서리는 빈 사분면, 바깥 모서리는 재료 사분면)이 있으면 그 구간들만 후보
    if (wantDx != 0 || wantDy != 0) {
        QList<Run> want;
        for (int i = 0; i < runs.size(); ++i)
            if ((wantDx == 0 || runs.at(i).dx == wantDx) && (wantDy == 0 || runs.at(i).dy == wantDy))
                want << runs.at(i);
        if (!want.isEmpty())
            runs = want;
    }
    int pick = -1;
    for (int i = 0; i < runs.size(); ++i) {
        if (preferZ && runs.at(i).z0 <= *preferZ + 1e-6 && runs.at(i).z1 >= *preferZ - 1e-6) {
            pick = i;
            break;
        }
        if (pick < 0 || runs.at(i).z1 - runs.at(i).z0 > runs.at(pick).z1 - runs.at(pick).z0)
            pick = i;
    }
    if (pick < 0) {
        if (why)
            *why = QStringLiteral("이 꼭짓점은 R 을 넣을 수 있는 모서리가 아닙니다 (안쪽·바깥 모서리만).");
        return false;
    }
    out = EdgeCorner();
    out.plate = plate;
    out.front = true;
    out.at = vertex;
    out.s = x;
    out.z = y;
    out.ds = runs.at(pick).dx;
    out.dz = runs.at(pick).dy;
    out.concave = runs.at(pick).kind == 1;
    out.w0 = runs.at(pick).z0;
    out.w1 = runs.at(pick).z1;
    return true;
}

QList<PlateView::BossFrontFillet> PlateView::bossFrontFillets(MyGraphicsScene *scene, const QString &plate)
{
    QList<BossFrontFillet> out;
    if (!scene)
        return out;
    QList<ExtrudeInfo> recs;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QMap<QString, QVariant> &p = it.value().props;
        if (it.value().type != QLatin1String("MechExtrude") || !p.value(QStringLiteral("FilletFront")).toBool() ||
            p.value(QStringLiteral("Host")).toString() != plate)
            continue;
        ExtrudeInfo fi;
        if (ExtrudeFeature::resolve(scene, it.key(), fi) && !fi.cut && fi.edgeFillet && !fi.rings.isEmpty())
            recs << fi;
    }
    FilletSolids so;
    if (recs.isEmpty() || !collectSolids(scene, plate, so))
        return out;                                     // 정면 R 이 없는 판은 여기서 끝 (판 모양을 읽지 않음)
    FilletSolids base = so;                             // 돌기를 뺀 몸통 (판·합친 판·회전체)
    base.parts.clear();
    for (int i = 0; i < so.parts.size(); ++i)
        if (so.parts.at(i).standalone)
            base.parts << so.parts.at(i);
    const QList<double> uz = zBreaks(so);
    const double e = 0.02;
    for (int i = 0; i < recs.size(); ++i) {
        const ExtrudeInfo &fi = recs.at(i);
        const QPointF at(fi.filletS, fi.filletZ);
        const QPointF wall(at.x() - fi.filletDs * e, at.y() + fi.filletDz * e);    // 벽 쪽 재료
        const QPointF floor(at.x() + fi.filletDs * e, at.y() - fi.filletDz * e);   // 바닥 쪽 재료
        bool onBoss = false;
        const double f[5] = {0.03, 0.25, 0.5, 0.75, 0.97};
        for (int k = 0; k < 5 && !onBoss; ++k) {
            const double z = fi.x0 + (fi.x1 - fi.x0) * f[k];
            onBoss = (solidsHave(so, wall, z) && !solidsHave(base, wall, z)) ||
                     (solidsHave(so, floor, z) && !solidsHave(base, floor, z));
        }
        if (!onBoss)
            continue;                                   // 판 외형 모서리 — boolout 이 그림
        BossFrontFillet b;
        b.uuid = fi.uuid;
        b.at = at;
        b.ds = fi.filletDs;
        b.dz = fi.filletDz;
        b.r = fi.filletR;
        b.chamfer = fi.filletChamfer;
        b.cs = fi.filletChamfer ? fi.chamferS : fi.filletR;
        b.cz = fi.filletChamfer ? fi.chamferZ : fi.filletR;
        // 앞쪽(+Z)에 이 자리를 가리는 재료가 있나 — 호 바로 바깥 점
        const QPointF m(at.x() + b.ds * b.cs * 0.35, at.y() + b.dz * b.cz * 0.35);
        for (int k = 0; k + 1 < uz.size() && b.visible; ++k)
            if (uz.at(k + 1) > fi.x1 + 1e-6)
                b.visible = !solidsHave(so, m, 0.5 * (std::max(uz.at(k), fi.x1) + uz.at(k + 1)));
        b.cutWall = !solidsHave(so, wall, fi.x1 + e);
        b.cutFloor = !solidsHave(so, floor, fi.x1 + e);
        out << b;
    }
    return out;
}

bool PlateView::frontFilletFits(MyGraphicsScene *scene, const EdgeCorner &c, double r)
{
    FilletSolids so;
    if (r <= 1e-6 || !scene || !collectSolids(scene, c.plate, so))
        return false;
    const double e = 0.02, len = c.w1 - c.w0;
    // 구간 1/4·1/2·3/4 지점에서 확인 (끝은 다른 모서리 R 로 이미 깎였을 수 있음)
    const double zs[3] = {c.w0 + len * 0.25, (c.w0 + c.w1) * 0.5, c.w1 - len * 0.25};
    const double sgn = c.concave ? -1.0 : 1.0;
    // 합친 회전체가 있으면 가운데만 확인: 둥근 회전체 면은 앞뒤로 갈수록 물러나 1/4 지점에서는 R 자리가
    //   조금 비어 보임 (그래도 R 조각은 회전체와 합쳐져 문제없음, 2026-12-04)
    const int i0 = so.revolves.isEmpty() ? 0 : 1, i1 = so.revolves.isEmpty() ? 3 : 2;
    for (int i = i0; i < i1; ++i) {
        if (!solidsHave(so, QPointF(c.s + c.ds * r * 0.999, c.z + sgn * c.dz * e), zs[i]) ||
            !solidsHave(so, QPointF(c.s + sgn * c.ds * e, c.z + c.dz * r * 0.999), zs[i]))
            return false;
    }
    return true;
}

void PlateView::frontExtendCut(MyGraphicsScene *scene, EdgeCorner &c, double r)
{
    if (!scene || c.concave || r <= 1e-6)
        return;
    FilletSolids so;
    if (!collectSolids(scene, c.plate, so))
        return;
    const QList<double> uz = zBreaks(so);
    const double e = 0.02;
    for (int i = 0; i + 1 < uz.size(); ++i) {
        if (uz.at(i) < c.w1 - 1e-6)
            continue;
        if (std::fabs(uz.at(i) - c.w1) > 1e-6)
            break;
        const double zm = (uz.at(i) + uz.at(i + 1)) * 0.5;
        if (!frontOthersEmpty(so, c.s, c.z, c.ds, c.dz, e, zm) ||
            !frontPieceHasMaterial(so, c.s, c.z, c.ds, c.dz, r, zm))
            break;
        c.w1 = uz.at(i + 1);
    }
    for (int i = uz.size() - 1; i >= 1; --i) {
        if (uz.at(i) > c.w0 + 1e-6)
            continue;
        if (std::fabs(uz.at(i) - c.w0) > 1e-6)
            break;
        const double zm = (uz.at(i - 1) + uz.at(i)) * 0.5;
        if (!frontOthersEmpty(so, c.s, c.z, c.ds, c.dz, e, zm) ||
            !frontPieceHasMaterial(so, c.s, c.z, c.ds, c.dz, r, zm))
            break;
        c.w0 = uz.at(i - 1);
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// 둘레 R 경로 찾기 (2026-12-01)
// ─────────────────────────────────────────────────────────────────────────────
bool PlateView::pathFilletOf(MyGraphicsScene *scene, const QString &plate, const FaceView &fv, const QPointF &vertex,
                             bool all, PathFillet &out, QString *why)
{
    ExtrudeInfo pe;
    QPointF a0, ref;
    if (!scene || !frame(scene, plate, pe, a0, ref))
        return false;
    const double sv = dot2(vertex - fv.center, fv.u), zv = -dot2(vertex - fv.center, fv.n);
    ViewAxes ax;
    ax.c = fv.center;
    ax.n = fv.n;
    ax.u = fv.u;
    // 후보 판: 판 A + 합친 판 B (꼭짓점 Z 가 윗면/아랫면이고 s 가 그 판 윤곽 끝)
    QList<ExtrudeInfo> slabs;
    pe.uuid = plate;
    slabs << pe;
    slabs << mergedPlatesOf(scene, plate);
    for (int si = 0; si < slabs.size(); ++si) {
        const ExtrudeInfo &S = slabs.at(si);
        const bool top = std::fabs(zv - S.x1) < 0.05, bottom = std::fabs(zv - S.x0) < 0.05;
        if ((!top && !bottom) || S.rings.isEmpty())
            continue;
        // 바깥 고리 (가장 큰), 반시계로
        int best = -1;
        double bestA = 0.0;
        for (int r = 0; r < S.rings.size(); ++r)
            if (std::fabs(ringSigned(S.rings.at(r))) > bestA) {
                bestA = std::fabs(ringSigned(S.rings.at(r)));
                best = r;
            }
        if (best < 0)
            continue;
        QPolygonF g = S.rings.at(best);
        if (g.size() > 1 && QLineF(g.first(), g.last()).length() < 1e-9)
            g.removeLast();
        if (ringSigned(g) < 0.0)
            std::reverse(g.begin(), g.end());
        const int n = g.size();
        if (n < 3)
            continue;
        int kMin = 0, kMax = 0;
        for (int k = 1; k < n; ++k) {
            if (dot2(g.at(k) - a0, ax.u) < dot2(g.at(kMin) - a0, ax.u))
                kMin = k;
            if (dot2(g.at(k) - a0, ax.u) > dot2(g.at(kMax) - a0, ax.u))
                kMax = k;
        }
        int kExt = -1;
        if (std::fabs(dot2(g.at(kMax) - a0, ax.u) - sv) < 0.05)
            kExt = kMax;
        else if (std::fabs(dot2(g.at(kMin) - a0, ax.u) - sv) < 0.05)
            kExt = kMin;
        if (kExt < 0)
            continue;
        out = PathFillet();
        out.plate = plate;
        out.slab = S.uuid.isEmpty() ? plate : S.uuid;
        out.top = top;
        out.thickness = S.x1 - S.x0;
        if (!all) {
            // 이 뷰가 마주 보는 곧은 면 (바깥 법선 ≈ 뷰 법선) — 여럿이면 가장 앞
            int e = -1;
            double front = -1e300;
            for (int k = 0; k < n; ++k) {
                const QPointF p = g.at(k), q = g.at((k + 1) % n);
                const QPointF d = q - p;
                const double L = std::hypot(d.x(), d.y());
                if (L < 1e-6)
                    continue;
                const QPointF nn(d.y() / L, -d.x() / L);   // 반시계 고리의 바깥 법선
                if (dot2(nn, ax.n) < 0.999)
                    continue;
                const double w = dot2((p + q) * 0.5 - a0, ax.n);
                if (fv.planCut && w > fv.wCut)
                    continue;                           // 절단면 위 = 잘려 나간 쪽 (단면에 안 보이는 윗변에 R 이 들어갔음, 2026-12-24)
                if (w > front) {
                    front = w;
                    e = k;
                }
            }
            if (e < 0) {
                if (why)
                    *why = QStringLiteral("이 뷰가 마주 보는 곧은 면이 없습니다. 둘레 전체는 FILLET 의 모두(A) 옵션을 켜세요.");
                return false;
            }
            out.pts << g.at(e) << g.at((e + 1) % n);
            out.closed = false;
        } else {
            // 접선으로 이어진 모서리: 꼭짓점의 꺾임이 25° 미만이면 이어진 것으로 봄
            QVector<bool> smooth(n, false);
            for (int k = 0; k < n; ++k) {
                const QPointF a = g.at(k) - g.at((k + n - 1) % n), b = g.at((k + 1) % n) - g.at(k);
                const double la = std::hypot(a.x(), a.y()), lb = std::hypot(b.x(), b.y());
                if (la < 1e-9 || lb < 1e-9)
                    continue;
                const double c = std::max(-1.0, std::min(1.0, dot2(a, b) / (la * lb)));
                smooth[k] = std::acos(c) < qDegreesToRadians(25.0);
            }
            bool allSmooth = true;
            for (int k = 0; k < n && allSmooth; ++k)
                allSmooth = smooth.at(k);
            if (allSmooth) {
                for (int k = 0; k < n; ++k)
                    out.pts << g.at(k);
                out.closed = true;
            } else {
                int b = kExt, f = kExt;
                while (smooth.at(b))
                    b = (b + n - 1) % n;                // 뒤로 꺾인 꼭짓점까지
                while (smooth.at(f))
                    f = (f + 1) % n;                    // 앞으로 꺾인 꼭짓점까지
                for (int k = b;; k = (k + 1) % n) {
                    out.pts << g.at(k);
                    if (k == f)
                        break;
                }
                out.closed = false;
            }
        }
        for (int k = 0; k + 1 < out.pts.size(); ++k)
            out.length += QLineF(out.pts.at(k), out.pts.at(k + 1)).length();
        if (out.closed && out.pts.size() > 1)
            out.length += QLineF(out.pts.last(), out.pts.first()).length();
        return true;
    }
    if (why)
        *why = QStringLiteral("이 꼭짓점은 판 윗면·아랫면 둘레의 끝이 아닙니다.");
    return false;
}

// ─────────────────────────────────────────────────────────────────────────────
// 원호–직선 R (2026-12-05, 사용자 요청: 측면도에서 하우징 원호와 수직판 사이 R, 3D 에도 반영)
// ─────────────────────────────────────────────────────────────────────────────
namespace {
// 도면 점 → 뷰 좌표 (s, Z): s = (P − c)·u, Z = −(P − c)·n
QPointF viewCoordOf(const PlateView::FaceView &fv, const QPointF &p)
{
    return QPointF(dot2(p - fv.center, fv.u), -dot2(p - fv.center, fv.n));
}

// 직선 p0 + d·t (d 단위) 과 원 (c, R) 의 교점 매개변수 (작은 쪽, 큰 쪽). 안 만나면 false
bool lineCircleParams(const QPointF &p0, const QPointF &d, const QPointF &c, double R, double &ta, double &tb)
{
    const QPointF f = p0 - c;
    const double b = dot2(f, d), cc = dot2(f, f) - R * R;
    const double disc = b * b - cc;
    if (disc < 0.0)
        return false;
    const double sq = std::sqrt(disc);
    ta = -b - sq;
    tb = -b + sq;
    return true;
}

// 원호–직선 R 후보 하나: R 호 중심 o, 접점 t1(직선)·t2(원), 직선의 빈 쪽 방향 부호 side (o 가 있는 쪽 = side·m)
struct FreeCand {
    QPointF o, t1, t2;
    double side = 1.0;
    double score = 0.0;
};

// 후보 점수 오름차순 (클릭 점에 가까운 접점)
bool freeCandLess(const FreeCand &a, const FreeCand &b)
{
    return a.score < b.score;
}
} // namespace

bool PlateView::lineArcFilletOf(MyGraphicsScene *scene, const QString &plate, const FaceView &fv, const QLineF &line,
                                const QPointF &circC, double circR, double r, const QPointF *pickLine,
                                const QPointF *pickArc, FreeFillet &out, QString *why)
{
    if (!scene || r <= 1e-6 || circR <= 1e-6)
        return false;
    FilletSolids so;
    if (!collectSolids(scene, plate, so))
        return false;
    QPointF a0, ref;
    ExtrudeInfo pe;
    if (!frame(scene, plate, pe, a0, ref))
        return false;
    const QPointF n = fv.n, u = fv.u;
    // 뷰 좌표로: 직선 L0 + d·t, 법선 m, 원 (c, R)
    const QPointF L0 = viewCoordOf(fv, line.p1()), L1 = viewCoordOf(fv, line.p2());
    QPointF d = L1 - L0;
    const double len = std::hypot(d.x(), d.y());
    if (len < 1e-9)
        return false;
    d /= len;
    const QPointF m(-d.y(), d.x());
    const QPointF c = viewCoordOf(fv, circC);
    const double R = circR;
    // 클릭 점 (없으면 직선 가운데 / 원에서 직선에 가장 가까운 점)
    const QPointF pl = pickLine ? viewCoordOf(fv, *pickLine) : (L0 + L1) * 0.5;
    QPointF pa;
    if (pickArc) {
        pa = viewCoordOf(fv, *pickArc);
    } else {
        const QPointF foot = L0 + d * dot2(c - L0, d);
        const double fl = std::hypot(foot.x() - c.x(), foot.y() - c.y());
        pa = fl > 1e-9 ? c + (foot - c) * (R / fl) : c + m * R;
    }
    // 후보: 직선 양쪽 × 원 바깥 (R + r 원과 직선을 r 만큼 옮긴 선의 교점) — 안쪽 모서리 R 은 원 바깥에 중심
    QList<FreeCand> cands;
    for (int sg = -1; sg <= 1; sg += 2) {
        const QPointF q0 = L0 + m * (sg * r);
        double ta = 0.0, tb = 0.0;
        if (!lineCircleParams(q0, d, c, R + r, ta, tb))
            continue;
        const double ts[2] = {ta, tb};
        for (int k = 0; k < 2; ++k) {
            FreeCand fc;
            fc.side = sg;
            fc.o = q0 + d * ts[k];
            fc.t1 = fc.o - m * (sg * r);
            fc.t2 = c + (fc.o - c) * (R / (R + r));
            fc.score = std::hypot(fc.t1.x() - pl.x(), fc.t1.y() - pl.y()) + std::hypot(fc.t2.x() - pa.x(), fc.t2.y() - pa.y());
            cands << fc;
        }
    }
    std::sort(cands.begin(), cands.end(), freeCandLess);
    // 클릭에 가까운 후보부터: 직선 면 재료 쪽·원 안쪽은 재료, R 중심은 빈 곳인 모서리 구간(w)이 있어야 함
    const QList<double> uw = wBreaks(so, a0, n);
    const double e = 0.02;
    for (int ci = 0; ci < cands.size(); ++ci) {
        const FreeCand &fc = cands.at(ci);
        const QPointF inLine = fc.t1 - m * (fc.side * e);                 // 직선 면 재료 쪽
        const QPointF inCirc = c + (fc.t2 - c) * ((R - e) / R);          // 원 안쪽
        // 구간 판정: 1 = R 자리 (면·원 재료, 중심 빈 곳), 2 = 조각이 재료 속에 묻힘 (중심 자리도 재료 —
        //   예: 십자 다리 가운데를 가로지르는 다른 리브), 0 = 아님. 묻힌 구간은 앞뒤 R 자리를 이어 한 기록으로
        //   (예전엔 가운데 리브에서 끊겨 한쪽 팔 길이만 들어갔음 — 2026-12-05)
        double bestW0 = 0.0, bestW1 = 0.0, bestOk = 0.0;
        double runW0 = 0.0, runW1 = 0.0, runOk = 0.0;
        bool run = false;
        for (int i = 0; i + 1 < uw.size(); ++i) {
            const double w = 0.5 * (uw.at(i) + uw.at(i + 1));
            const bool lineMat = solidsHave(so, planePoint(a0, n, u, inLine.x(), w), inLine.y());
            const bool circMat = solidsHave(so, planePoint(a0, n, u, inCirc.x(), w), inCirc.y());
            const bool centerMat = solidsHave(so, planePoint(a0, n, u, fc.o.x(), w), fc.o.y());
            const int st = (lineMat && circMat) ? (centerMat ? 2 : 1) : 0;
            if (st == 0) {
                run = false;
                continue;
            }
            if (st == 1) {
                if (!run) {
                    run = true;
                    runW0 = uw.at(i);
                    runOk = 0.0;
                }
                runW1 = uw.at(i + 1);                   // 끝은 마지막 R 자리 구간 (묻힌 구간으로 끝나지 않게)
                runOk += uw.at(i + 1) - uw.at(i);
            }
            // st == 2: 진행 중인 구간은 이어 감 (시작은 하지 않음)
            if (run && runOk > bestOk) {
                bestOk = runOk;
                bestW0 = runW0;
                bestW1 = runW1;
            }
        }
        if (bestW1 - bestW0 < 1e-6)
            continue;
        // 직선과 원의 교점 P (원래 각진 꼭짓점) — 접점 T1 에 가까운 쪽
        double pa0 = 0.0, pb0 = 0.0;
        if (!lineCircleParams(L0, d, c, R, pa0, pb0))
            continue;
        const double tT1 = dot2(fc.t1 - L0, d);
        const QPointF P = L0 + d * (std::fabs(pa0 - tT1) < std::fabs(pb0 - tT1) ? pa0 : pb0);
        // 조각 고리: T1 → (재료 쪽으로 조금) → P 근처 → 원호(조금 안쪽) → T2 → R 호 → T1
        //   직선 면·원 쪽 변은 재료 속으로 0.05 내밀어 Blender 합치기가 맞닿은 면에 걸리지 않게
        const double eo = 0.05;
        const QPointF inward = m * (-fc.side * eo);
        const QPointF toC = (c - P) * (eo / std::max(1e-9, std::hypot(c.x() - P.x(), c.y() - P.y())));
        QPolygonF ring;
        ring << fc.t1 << fc.t1 + inward << P + inward + toC;
        {
            const double aP = std::atan2(P.y() - c.y(), P.x() - c.x());
            const double sw = shortSweep(aP, std::atan2(fc.t2.y() - c.y(), fc.t2.x() - c.x()));
            const int steps = 12;
            for (int k = 1; k < steps; ++k) {
                const double a = aP + sw * k / steps;
                ring << c + QPointF(std::cos(a), std::sin(a)) * (R - eo);
            }
        }
        ring << c + (fc.t2 - c) * ((R - eo) / R) << fc.t2;
        {
            const double aA = std::atan2(fc.t2.y() - fc.o.y(), fc.t2.x() - fc.o.x());
            const double sw = shortSweep(aA, std::atan2(fc.t1.y() - fc.o.y(), fc.t1.x() - fc.o.x()));
            const int steps = 16;
            for (int k = 1; k < steps; ++k) {
                const double a = aA + sw * k / steps;
                ring << fc.o + QPointF(std::cos(a), std::sin(a)) * r;
            }
        }
        // 반시계로 (extrudePart·뷰 그리기와 같은 기준)
        double area = 0.0;
        for (int k = 0; k < ring.size(); ++k)
            area += ring.at(k).x() * ring.at((k + 1) % ring.size()).y() - ring.at((k + 1) % ring.size()).x() * ring.at(k).y();
        if (area < 0.0)
            std::reverse(ring.begin(), ring.end());
        out.plate = plate;
        out.viewId = fv.viewId;
        out.viewKind = fv.kind;
        out.normalDeg = qRadiansToDegrees(std::atan2(n.y(), n.x()));
        out.r = r;
        out.o = fc.o;
        out.t1 = fc.t1;
        out.t2 = fc.t2;
        out.p = P;
        out.cc = c;
        out.cr = R;
        out.ring = ring;
        out.w0 = bestW0;
        out.w1 = bestW1;
        out.at = fv.center + u * fc.t1.x() - n * fc.t1.y();
        return true;
    }
    if (why)
        *why = QStringLiteral("원호와 직선이 만나는 안쪽 모서리를 찾지 못했습니다 (R 중심 자리가 빈 곳이고 양쪽이 재료여야 함).");
    return false;
}

void PlateView::trimFreeFilletCircles(IAppContext *ctx, MyGraphicsScene *scene, const QString &plate,
                                      const QString &viewId, int kind, double param)
{
    if (!ctx || !scene || viewId.isEmpty() || !ctx->entityFactory())
        return;
    ExtrudeInfo pe;
    QPointF a0, ref;
    if (!frame(scene, plate, pe, a0, ref))
        return;
    ViewAxes ax;
    if (!viewAxes(kind, a0, param, ax))
        return;
    // 이 뷰와 나란한 원호–직선 R → 원(도면)과 조각 속 각도 구간 (T2 ~ P, 반시계 a0 → a1)
    struct Gap {
        QPointF c;
        double r = 0.0;
        double a0 = 0.0, a1 = 0.0;
    };
    QList<Gap> gaps;
    const QList<ExtrudeInfo> bs = bosses(scene, plate);
    for (int i = 0; i < bs.size(); ++i) {
        const ExtrudeInfo &b = bs.at(i);
        if (!b.edgeFillet || !b.filletFree || b.filletCr <= 1e-9)
            continue;
        const double fa = qDegreesToRadians(b.angleDeg);
        const double along = dot2(QPointF(std::cos(fa), std::sin(fa)), ax.n);
        if (std::fabs(std::fabs(along) - 1.0) > 1e-6)
            continue;
        const double sgn = along > 0.0 ? 1.0 : -1.0;
        Gap g;
        g.c = viewPt(ax, sgn * b.filletCc.x(), b.filletCc.y());
        g.r = b.filletCr;
        const QPointF t2 = viewPt(ax, sgn * b.filletT2.x(), b.filletT2.y());
        const QPointF p = viewPt(ax, sgn * b.filletP.x(), b.filletP.y());
        const double aT = std::atan2(t2.y() - g.c.y(), t2.x() - g.c.x());
        const double sw = shortSweep(aT, std::atan2(p.y() - g.c.y(), p.x() - g.c.x()));
        g.a0 = sw >= 0.0 ? aT : aT + sw;
        g.a1 = g.a0 + std::fabs(sw);
        gaps << g;
    }
    if (gaps.isEmpty())
        return;
    // 이 뷰의 원 중 같은 자리·같은 반지름 → 구간을 뺀 호들로 바꿈
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        if (items.at(i)->data(MECH_VIEW_ID).toString() != viewId)
            continue;
        CadItem *ci = dynamic_cast<CadItem *>(items.at(i));
        const MyEntity *ent = ci ? ci->getEntityData() : nullptr;
        if (!ent || ent->type() != EntityType::Circle)
            continue;
        const MyCircle *mc = static_cast<const MyCircle *>(ent);
        const QPointF cc = ci->sceneTransform().map(QPointF(mc->center.x, mc->center.y));
        QList<QPair<double, double>> iv;
        for (int g = 0; g < gaps.size(); ++g) {
            if (QLineF(cc, gaps.at(g).c).length() > 1e-3 || std::fabs(mc->radius - gaps.at(g).r) > 1e-3)
                continue;
            double s0 = std::fmod(gaps.at(g).a0, 2.0 * M_PI);
            if (s0 < 0.0)
                s0 += 2.0 * M_PI;
            iv << qMakePair(s0, s0 + (gaps.at(g).a1 - gaps.at(g).a0));
        }
        if (iv.isEmpty())
            continue;
        // 구간 합치기 (0 ~ 2π, 2π 를 넘는 끝은 그대로 — 남는 호는 끝 → 다음 시작, 마지막 → 첫 시작 + 2π)
        std::sort(iv.begin(), iv.end());
        QList<QPair<double, double>> mg;
        for (int k = 0; k < iv.size(); ++k) {
            if (!mg.isEmpty() && iv.at(k).first <= mg.last().second + 1e-9)
                mg.last().second = std::max(mg.last().second, iv.at(k).second);
            else
                mg << iv.at(k);
        }
        const QString layer = ci->layerName();
        const QPen pen = ci->pen();
        QUndoStack *undo = ctx->undoStack();
        for (int k = 0; k < mg.size(); ++k) {
            const double start = mg.at(k).second;
            const double end = (k + 1 < mg.size()) ? mg.at(k + 1).first : mg.first().first + 2.0 * M_PI;
            const double span = end - start;
            if (span <= 1e-6)
                continue;
            QGraphicsItem *arc = ctx->entityFactory()->createArc(cc, mc->radius, qRadiansToDegrees(start),
                                                                 qRadiansToDegrees(span), pen);
            if (!arc)
                continue;
            if (CadItem *ac = dynamic_cast<CadItem *>(arc))
                ac->setLayerName(layer);
            arc->setData(MECH_VIEW_ID, viewId);
            arc->setParentItem(scene->getLayerRoot(layer));
            if (arc->scene() == scene)
                scene->removeItem(arc);
            if (undo)
                undo->push(new AddEntityCommand(scene, arc));
            else
                scene->addItem(arc);
        }
        if (undo)
            undo->push(new RemoveEntityCommand(scene, items.at(i)));
        else
            scene->removeItem(items.at(i));
    }
}

// ── 원형 돌기의 둘레 R (2026-12-28) ─────────────────────────────────────────────────────────────
//   사용자 요청: 원기둥 형태로 돌출된 둘레면과 바닥면 사이의 R. 돌기 기록의 FootR·TopR 값으로 옆모습(반지름이
//   높이마다 다른 회전 모양)을 정하고, 투상도 호·정면 단면·3D 가 모두 같은 옆모습을 쓴다.

bool PlateView::roundBoss(const ExtrudeInfo &b, RoundBoss &out)
{
    if (!b.plateBoss || b.cut || b.fromEnd || b.standalone || b.plateFront || b.edgeFillet || b.filletPath ||
        b.occludeOnly || b.rings.isEmpty() || b.rings.size() > 2)
        return false;
    // 가장 큰 고리 = 바깥
    int outer = 0;
    if (b.rings.size() == 2 && b.rings.at(1).boundingRect().width() > b.rings.at(0).boundingRect().width())
        outer = 1;
    double r[2] = {0.0, 0.0};
    QPointF c[2];
    for (int k = 0; k < b.rings.size(); ++k) {
        const QPolygonF &g = b.rings.at(k);
        const QRectF box = g.boundingRect();
        c[k] = box.center();
        r[k] = 0.5 * box.width();
        if (g.size() < 16 || r[k] < 1e-6 || std::fabs(box.width() - box.height()) > 0.002 * box.width())
            return false;
        for (int i = 0; i < g.size(); ++i)
            if (std::fabs(QLineF(g.at(i), c[k]).length() - r[k]) > std::max(2e-3, 1e-3 * r[k]))
                return false;
    }
    if (b.rings.size() == 2 && QLineF(c[0], c[1]).length() > 1e-3)
        return false;                                   // 안쪽 원의 중심이 다름
    const double ang = qDegreesToRadians(b.angleDeg);
    out = RoundBoss();
    out.uuid = b.uuid;
    out.name = b.name;
    out.a0 = b.a0;
    out.n = QPointF(std::cos(ang), std::sin(ang));
    out.u = QPointF(-out.n.y(), out.n.x());
    out.cs = c[outer].x();
    out.cz = c[outer].y();
    out.r = r[outer];
    out.inner = b.rings.size() == 2 ? r[1 - outer] : 0.0;
    out.x0 = b.x0;
    out.top = b.x1;
    out.base = std::max(b.x0, b.x1 - b.depth);
    out.footR = b.footR;
    out.topR = b.topR;
    out.roundSeat = b.roundSeat;
    out.foot = b.foot;
    return out.top - out.base > 1e-6;
}

QList<QPointF> PlateView::roundProfile(const RoundBoss &b, int steps)
{
    QList<QPointF> out;
    out << QPointF(b.x0, b.r + b.footR);
    if (b.footR > 0.0) {
        if (b.base - b.x0 > 1e-9)
            out << QPointF(b.base, b.r + b.footR);
        for (int i = 1; i <= steps; ++i) {              // 오목한 호: 중심 (base + R, r + R)
            const double t = M_PI_2 * i / steps;
            out << QPointF(b.base + b.footR * (1.0 - std::cos(t)), b.r + b.footR * (1.0 - std::sin(t)));
        }
    }
    if (b.topR > 0.0) {
        if (b.top - b.topR - out.last().x() > 1e-9)
            out << QPointF(b.top - b.topR, b.r);
        for (int i = 1; i <= steps; ++i) {              // 볼록한 호: 중심 (top − R, r − R)
            const double t = M_PI_2 * i / steps;
            out << QPointF(b.top - b.topR * (1.0 - std::sin(t)), b.r - b.topR * (1.0 - std::cos(t)));
        }
    } else if (b.top - out.last().x() > 1e-9) {
        out << QPointF(b.top, b.r);
    }
    return out;
}

// ── 둥근 회전체 면 위 돌기의 바닥 R (2026-12-28, 사용자 요청) ──────────────────────────────────────
//   반지름 R 인 공이 돌기 옆면과 회전체 면에 함께 닿은 채 돌기를 한 바퀴 돈다. 공의 중심은
//     · 돌기 축에서 (r + R) 떨어진 자리 (각 φ)
//     · 회전체 면에서 R 떨어진 높이 = 회전체 윤곽(축 방향 a, 반지름 ρ)을 R 만큼 부풀린 윤곽 위
//   중심에서 돌기 쪽 접점 → 회전체 쪽 접점으로 도는 호가 그 각의 R 모양이다. 원기둥·경사면·단이 진 축에 모두 맞다.
namespace {
struct FootBody {                                       // 회전체 하나: 돌기 좌표로 옮긴 축과 윤곽
    double a = 0.0;                                     // 돌기 축(s = cs)의 축 방향 위치
    double da = 0.0;                                    // s 가 1 늘 때 축 방향 위치의 변화 (±1)
    double h0 = 0.0;                                    // 회전체 축에서 w = 0 까지 높이
    double oz = 0.0;                                    // 회전체 축의 Z
    QString uuid;
    QList<QLineF> prof;                                 // 윤곽 변 (a, ρ)
};

// 윤곽을 r 만큼 부풀린 윗면 높이 (r = 0 이면 윤곽 그대로). hit = 그 자리에서 닿는 윤곽 점. 없으면 false
bool profileTop(const QList<QLineF> &prof, double a, double r, double &rho, QPointF &hit)
{
    bool found = false;
    for (int i = 0; i < prof.size(); ++i) {
        const QPointF p = prof.at(i).p1(), q = prof.at(i).p2();
        // 꼭짓점의 둥근 자리
        for (int e = 0; e < 2; ++e) {
            const QPointF v = e ? q : p;
            const double d = std::fabs(a - v.x());
            if (d > r + 1e-9)
                continue;
            const double y = v.y() + std::sqrt(std::max(0.0, r * r - d * d));
            if (!found || y > rho) {
                rho = y;
                hit = v;
                found = true;
            }
        }
        // 변을 바깥(축 반대쪽)으로 r 만큼 옮긴 선
        const double dx = q.x() - p.x(), dy = q.y() - p.y(), len = std::hypot(dx, dy);
        if (std::fabs(dx) < 1e-9 || len < 1e-9)
            continue;
        const double sg = dx > 0.0 ? 1.0 : -1.0;
        const QPointF nr(-sg * dy / len, sg * dx / len);    // 위(ρ+)를 보는 법선
        const double t = (a - nr.x() * r - p.x()) / dx;     // 접점 (변의 어디)
        if (t < -1e-9 || t > 1.0 + 1e-9)
            continue;
        const QPointF f = p + QPointF(dx, dy) * t;
        const double y = f.y() + nr.y() * r;
        if (!found || y > rho) {
            rho = y;
            hit = f;
            found = true;
        }
    }
    return found;
}

// 돌기 좌표 (s, z) 에서 회전체들의 면(r = 0) 또는 r 만큼 부풀린 면의 높이 w. contact = 닿는 점
bool bodyTop(const QList<FootBody> &bodies, double s, double z, double absZ, double r, double &w, RoundFoot::P &contact)
{
    bool found = false;
    for (int i = 0; i < bodies.size(); ++i) {
        const FootBody &b = bodies.at(i);
        double rho = 0.0;
        QPointF hit;
        if (!profileTop(b.prof, b.a + b.da * s, r, rho, hit))
            continue;
        const double dz = absZ + z - b.oz;
        if (rho <= std::fabs(dz) + 1e-9)
            continue;
        const double h = std::sqrt(rho * rho - dz * dz), wi = h - b.h0;
        if (found && wi <= w)
            continue;
        found = true;
        w = wi;
        // 접점은 공의 중심과 같은 자오면(축을 지나는 면) 위
        contact.s = (hit.x() - b.a) * b.da;
        contact.z = b.oz + dz * hit.y() / rho - absZ;
        contact.w = h * hit.y() / rho - b.h0;
    }
    return found;
}
} // namespace

QSharedPointer<const RoundFoot> PlateView::roundFoot(MyGraphicsScene *scene, const QString &plate, const RoundBoss &b,
                                                     double r, QString &why)
{
    const QSharedPointer<const RoundFoot> none;
    if (!scene || r <= 1e-6)
        return none;
    // 돌기 축과 직각인 합친 회전체들의 바깥 윤곽
    QList<FootBody> bodies;
    const QList<ExtrudeInfo> rms = PartPlacement::revolveMembers(scene, plate);
    for (int i = 0; i < rms.size(); ++i) {
        QPointF o, dir;
        double len = 0.0;
        bool flip = false;
        if (!PartPlacement::revolveAxis(scene, rms.at(i).uuid, o, dir, len, flip) || std::fabs(dot2(dir, b.n)) > 1e-6)
            continue;
        FootBody fb;
        fb.uuid = rms.at(i).uuid;
        fb.oz = 0.5 * (rms.at(i).x0 + rms.at(i).x1);
        fb.a = dot2(b.a0 + b.u * b.cs - o, dir);
        fb.da = dot2(b.u, dir);
        fb.h0 = dot2(b.a0 + b.u * b.cs - o, b.n);
        const QList<QPolygonF> polys = PartPlacement::revolveFilledSliceAt(scene, fb.uuid, fb.oz).toSubpathPolygons();
        for (int g = 0; g < polys.size(); ++g)
            for (int k = 0; k < polys.at(g).size(); ++k) {
                const QPointF p0 = polys.at(g).at(k) - o, q0 = polys.at(g).at((k + 1) % polys.at(g).size()) - o;
                QPointF p(dot2(p0, dir), dot2(p0, b.n)), q(dot2(q0, dir), dot2(q0, b.n));
                if (p.y() < 1e-6 && q.y() < 1e-6)
                    continue;                           // 축 반대쪽
                if (p.y() < 0.0)
                    p = p + (q - p) * (-p.y() / (q.y() - p.y()));
                if (q.y() < 0.0)
                    q = q + (p - q) * (-q.y() / (p.y() - q.y()));
                if (QLineF(p, q).length() > 1e-7)
                    fb.prof << QLineF(p, q);
            }
        if (!fb.prof.isEmpty())
            bodies << fb;
    }
    const QString off = QObject::tr("바닥 R 이 회전체의 둥근 면 밖으로 나갑니다 (돌기 둘레에 R 만큼의 면이 있어야 함)");
    if (bodies.isEmpty()) {
        why = off;
        return none;
    }
    QSharedPointer<RoundFoot> f(new RoundFoot);
    f->nu = 96;                                         // 4 의 배수 — 앞뒤·좌우 옆모습 자리에 정확한 호가 있게
    f->nv = 12;
    f->r = r;
    f->wTop = -1e300;
    f->wLow = 1e300;
    const double over = 0.05;                           // 살을 둥근 면 속으로 조금 넣음 (합치기 안정)
    for (int k = 0; k < f->nu; ++k) {
        const double t = 2.0 * M_PI * k / f->nu;
        double cs = std::cos(t), sn = std::sin(t);
        if (k % (f->nu / 4) == 0) {
            cs = std::round(cs);
            sn = std::round(sn);
        }
        RoundFoot::P c, hit;
        c.s = (b.r + r) * cs;
        c.z = (b.r + r) * sn;
        if (!bodyTop(bodies, c.s, c.z, b.cz, r, c.w, hit)) {
            why = off;
            return none;
        }
        // 중심 → 돌기 접점(d1), 중심 → 회전체 접점(d2). 둘 사이를 도는 호
        const double d1[3] = {-cs, -sn, 0.0};
        const double d2[3] = {(hit.s - c.s) / r, (hit.z - c.z) / r, (hit.w - c.w) / r};
        const double dot = std::clamp(d1[0] * d2[0] + d1[1] * d2[1] + d1[2] * d2[2], -1.0, 1.0), th = std::acos(dot);
        if (th < qDegreesToRadians(3.0) || th > qDegreesToRadians(165.0)) {
            why = QObject::tr("돌기 옆면과 둥근 면이 너무 비스듬히 만나 바닥 R 을 넣을 수 없습니다");
            return none;
        }
        f->centers << c;
        for (int j = 0; j <= f->nv; ++j) {
            const double a = th * j / f->nv, k1 = std::sin(th - a) / std::sin(th), k2 = std::sin(a) / std::sin(th);
            RoundFoot::P p, under;
            p.s = c.s + r * (k1 * d1[0] + k2 * d2[0]);
            p.z = c.z + r * (k1 * d1[1] + k2 * d2[1]);
            p.w = c.w + r * (k1 * d1[2] + k2 * d2[2]);
            double lw = p.w;
            if (j < f->nv && !bodyTop(bodies, p.s, p.z, b.cz, 0.0, lw, under)) {
                why = off;
                return none;
            }
            lw = std::min(lw, p.w) - over;
            f->pts << p;
            f->low << lw;
            f->wLow = std::min(f->wLow, lw);
            f->out = std::max(f->out, std::hypot(p.s, p.z));
        }
        f->wTop = std::max(f->wTop, c.w);
    }
    return f;
}

bool PlateView::footSpan(const RoundFoot &f, double s, double z, double &lo, double &hi)
{
    if (std::hypot(s, z) > f.out + 1e-9)
        return false;
    for (int k = 0; k < f.nu; ++k)
        for (int j = 0; j < f.nv; ++j) {
            const RoundFoot::P q[4] = {f.at(k, j), f.at(k, j + 1), f.at(k + 1, j + 1), f.at(k + 1, j)};
            const double l[4] = {f.lowAt(k, j), f.lowAt(k, j + 1), f.lowAt(k + 1, j + 1), f.lowAt(k + 1, j)};
            for (int h = 0; h < 2; ++h) {               // 격자 칸을 삼각형 둘로
                const int a = 0, b = h ? 2 : 1, c = h ? 3 : 2;
                const double det = (q[b].s - q[a].s) * (q[c].z - q[a].z) - (q[c].s - q[a].s) * (q[b].z - q[a].z);
                if (std::fabs(det) < 1e-15)
                    continue;
                const double v = ((s - q[a].s) * (q[c].z - q[a].z) - (q[c].s - q[a].s) * (z - q[a].z)) / det;
                const double w = ((q[b].s - q[a].s) * (z - q[a].z) - (s - q[a].s) * (q[b].z - q[a].z)) / det;
                if (v < -1e-9 || w < -1e-9 || v + w > 1.0 + 1e-9)
                    continue;
                hi = q[a].w + v * (q[b].w - q[a].w) + w * (q[c].w - q[a].w);
                lo = l[a] + v * (l[b] - l[a]) + w * (l[c] - l[a]);
                return true;
            }
        }
    return false;
}

QPolygonF PlateView::footLevel(const RoundFoot &f, double r, double w)
{
    QPolygonF out;
    for (int k = 0; k < f.nu; ++k) {
        const double t = 2.0 * M_PI * k / f.nu;
        QPointF p(r * std::cos(t), r * std::sin(t));    // 이 각의 R 보다 위: 돌기 옆면
        if (w < f.at(k, 0).w) {
            p = QPointF(f.at(k, f.nv).s, f.at(k, f.nv).z);  // R 보다 아래: 회전체 속 (접점까지)
            for (int j = 0; j < f.nv; ++j) {
                const RoundFoot::P a = f.at(k, j), b = f.at(k, j + 1);
                if (b.w <= w && a.w > w) {
                    const double m = (a.w - w) / (a.w - b.w);
                    p = QPointF(a.s + (b.s - a.s) * m, a.z + (b.z - a.z) * m);
                    break;
                }
            }
        }
        out << p;
    }
    return out;
}

namespace {
struct FootCut {                                        // 자른 면 위의 점: 가로 e, 살의 위·아래 높이
    double e = 0.0, hi = 0.0, lo = 0.0;
};
bool footCutLess(const FootCut &a, const FootCut &b)
{
    return a.e < b.e;
}

// 격자 변 p–q 가 자른 면(다른 쪽 좌표 = d)을 지나면 그 점을 더함
void addFootCut(const RoundFoot::P &p, double lp, const RoundFoot::P &q, double lq, double d, bool alongZ, QList<FootCut> &out)
{
    const double a = alongZ ? p.s : p.z, b = alongZ ? q.s : q.z;
    if ((a > d) == (b > d))
        return;
    const double m = (d - a) / (b - a);
    FootCut c;
    c.e = alongZ ? p.z + (q.z - p.z) * m : p.s + (q.s - p.s) * m;
    c.hi = p.w + (q.w - p.w) * m;
    c.lo = lp + (lq - lp) * m;
    out << c;
}
} // namespace

QList<QPolygonF> PlateView::footSlice(const RoundFoot &f, double r, double d, bool alongZ)
{
    QList<FootCut> cuts;
    for (int k = 0; k < f.nu; ++k)
        for (int j = 0; j <= f.nv; ++j) {
            addFootCut(f.at(k, j), f.lowAt(k, j), f.at(k + 1, j), f.lowAt(k + 1, j), d, alongZ, cuts);
            if (j < f.nv)
                addFootCut(f.at(k, j), f.lowAt(k, j), f.at(k, j + 1), f.lowAt(k, j + 1), d, alongZ, cuts);
        }
    std::sort(cuts.begin(), cuts.end(), footCutLess);
    QList<QPolygonF> out;
    const bool split = std::fabs(d) < r - 1e-6;         // 돌기를 지나면 양쪽 두 덩어리
    const double half = split ? std::sqrt(r * r - d * d) : 0.0;
    for (int side = 0; side < (split ? 2 : 1); ++side) {
        QList<FootCut> g;
        for (int i = 0; i < cuts.size(); ++i)
            if (!split || (side ? cuts.at(i).e > 0.0 : cuts.at(i).e < 0.0))
                if (g.isEmpty() || cuts.at(i).e - g.last().e > 1e-7)
                    g << cuts.at(i);
        if (g.size() < 2)
            continue;
        if (split) {                                    // 돌기 속으로 조금 넣어 합칠 때 틈이 없게
            FootCut in = side ? g.first() : g.last();
            in.e = (side ? 1.0 : -1.0) * std::max(0.0, half - std::min(0.05, 0.5 * half));
            if (side)
                g.prepend(in);
            else
                g.append(in);
        }
        QPolygonF poly;
        for (int i = 0; i < g.size(); ++i)
            poly << QPointF(g.at(i).e, g.at(i).hi);
        for (int i = g.size() - 1; i >= 0; --i)
            poly << QPointF(g.at(i).e, g.at(i).lo);
        out << poly;
    }
    return out;
}

// 둘레 R 이 있는 원형 돌기를 깊이 dz(축에서 앞뒤 거리)에서 자른 정면 모양
QPainterPath PlateView::roundSection(const RoundBoss &b, double dz, bool alongZ)
{
    if (b.foot) {                                       // 둥근 회전체 면 위 (2026-12-28): 돌기 몸 + 둘레 살을 따로 자름
        RoundBoss body = b;
        body.foot.reset();
        body.footR = 0.0;
        QPainterPath path = roundSection(body, dz);
        const QList<QPolygonF> skirt = footSlice(*b.foot, b.r, dz, alongZ);
        for (int i = 0; i < skirt.size(); ++i) {
            QPolygonF g;
            for (int k = 0; k < skirt.at(i).size(); ++k)
                g << b.a0 + b.n * skirt.at(i).at(k).y() + b.u * (b.cs + skirt.at(i).at(k).x());
            QPainterPath gp;
            gp.addPolygon(g);
            gp.closeSubpath();
            path = path.isEmpty() ? gp : path.united(gp);
        }
        return path;
    }
    const QList<QPointF> prof = roundProfile(b);
    const double d = std::fabs(dz);
    QList<QPointF> half;                                // (w, 반폭)
    for (int i = 0; i < prof.size(); ++i) {
        const double w = prof.at(i).x(), r = prof.at(i).y();
        if (r > d + 1e-9) {
            half << QPointF(w, std::sqrt(r * r - d * d));
            continue;
        }
        if (!half.isEmpty()) {                          // 반지름은 위로 갈수록 줄기만 함 — 여기서 끝
            const double rp = prof.at(i - 1).y(), wp = prof.at(i - 1).x();
            half << QPointF(rp - r > 1e-12 ? wp + (w - wp) * (rp - d) / (rp - r) : w, 0.0);
        }
        break;
    }
    QPainterPath path;
    if (half.size() < 2)
        return path;
    QPolygonF poly;
    for (int i = 0; i < half.size(); ++i)
        poly << b.a0 + b.n * half.at(i).x() + b.u * (b.cs + half.at(i).y());
    for (int i = half.size() - 1; i >= 0; --i)
        if (half.at(i).y() > 1e-9)
            poly << b.a0 + b.n * half.at(i).x() + b.u * (b.cs - half.at(i).y());
    path.addPolygon(poly);
    path.closeSubpath();
    if (b.inner > d + 1e-9) {                           // 안쪽 원 (구멍)
        const double hi = std::sqrt(b.inner * b.inner - d * d);
        QPolygonF in;
        in << b.a0 + b.n * (b.x0 - 1.0) + b.u * (b.cs - hi) << b.a0 + b.n * (b.top + 1.0) + b.u * (b.cs - hi)
           << b.a0 + b.n * (b.top + 1.0) + b.u * (b.cs + hi) << b.a0 + b.n * (b.x0 - 1.0) + b.u * (b.cs + hi);
        QPainterPath ip;
        ip.addPolygon(in);
        ip.closeSubpath();
        path = path.subtracted(ip);
    }
    return path;
}

bool PlateView::roundFits(MyGraphicsScene *scene, const QString &plate, const RoundBoss &b, double footR, double topR,
                          QString &why)
{
    const double h = b.top - b.base;
    if (!b.roundSeat && footR + topR > h + 1e-6) {
        why = QObject::tr("돌기 높이 %1 보다 R 이 큽니다 (바닥 R %2 + 윗변 R %3)")
                  .arg(QString::number(h, 'g', 6), QString::number(footR, 'g', 6), QString::number(topR, 'g', 6));
        return false;
    }
    if (topR > b.r - b.inner - 1e-6) {
        why = b.inner > 0.0 ? QObject::tr("윗변 R 이 바깥 원과 안쪽 원 사이의 폭 %1 보다 큽니다").arg(QString::number(b.r - b.inner, 'g', 6))
                            : QObject::tr("윗변 R 이 돌기 반지름 %1 보다 큽니다").arg(QString::number(b.r, 'g', 6));
        return false;
    }
    FilletSolids so;
    if (!collectSolids(scene, plate, so)) {
        why = QObject::tr("판 모양을 읽지 못했습니다");
        return false;
    }
    for (int i = so.parts.size() - 1; i >= 0; --i)
        if (so.parts.at(i).uuid == b.uuid)
            so.parts.removeAt(i);                       // 자기 자신은 빼고 둘레를 살핌
    if (footR > 0.0 && b.roundSeat) {                   // 둥근 회전체 면 위 (2026-12-28)
        const QSharedPointer<const RoundFoot> f = roundFoot(scene, plate, b, footR, why);
        if (f.isNull())
            return false;
        const double need = f->wTop - b.base;
        if (need + topR > h + 1e-6) {
            why = QObject::tr("돌기 높이 %1 이 모자랍니다 (둥근 면에서 바닥 R %2 은 높이 %3 까지 올라감, 윗변 R %4)")
                      .arg(QString::number(h, 'g', 6), QString::number(footR, 'g', 6), QString::number(need, 'g', 4),
                           QString::number(topR, 'g', 6));
            return false;
        }
        // 살의 끝이 실제 회전체 면에 닿는지 (끝면·깎아 낸 자리·판 위에 걸치지 않게), 살 자리가 비어 있는지
        const QList<ExtrudeInfo> rms = PartPlacement::revolveMembers(scene, plate);
        for (int k = 0; k < f->nu; k += 2) {
            const RoundFoot::P o = f->at(k, f->nv), m = f->at(k, f->nv / 2);
            bool on = false;
            for (int i = 0; i < rms.size() && !on; ++i)
                on = PartPlacement::revolveSliceAt(scene, rms.at(i).uuid, b.cz + o.z)
                         .contains(planePoint(b.a0, b.n, b.u, b.cs + o.s * 0.998, o.w - 0.1));
            if (!on) {
                why = QObject::tr("바닥 R 이 회전체의 둥근 면 밖으로 나갑니다 (돌기 둘레에 R 만큼의 면이 있어야 함)");
                return false;
            }
            const double e = 0.05;                      // 살 겉에서 조금 바깥
            const RoundFoot::P c = f->centers.at(k);
            const double q = e / footR;
            if (solidsHave(so, planePoint(b.a0, b.n, b.u, b.cs + m.s + (c.s - m.s) * q, m.w + (c.w - m.w) * q),
                           b.cz + m.z + (c.z - m.z) * q) ||
                solidsHave(so, planePoint(b.a0, b.n, b.u, b.cs + o.s + (c.s - o.s) * q, o.w + (c.w - o.w) * q),
                           b.cz + o.z + (c.z - o.z) * q)) {
                why = QObject::tr("바닥 R 이 옆의 다른 모양(돌기·리브·벽)에 닿습니다");
                return false;
            }
        }
    }
    const int count = 72;
    for (int k = 0; k < count; ++k) {
        const double t = 2.0 * M_PI * k / count, cs = std::cos(t), sn = std::sin(t);
        if (footR > 0.0 && !b.roundSeat) {
            const double e = std::min(0.02, 0.1 * footR);
            const double rs[3] = {b.r + 0.05 * footR, b.r + 0.5 * footR, b.r + footR - 1e-3};
            for (int i = 0; i < 3; ++i) {
                const double s = b.cs + rs[i] * cs, z = b.cz + rs[i] * sn;
                if (!solidsHave(so, planePoint(b.a0, b.n, b.u, s, b.base - e), z)) {
                    why = QObject::tr("바닥 R 이 받침 면 밖으로 나갑니다 (돌기 둘레에 R 만큼의 바닥이 있어야 함)");
                    return false;
                }
                if (solidsHave(so, planePoint(b.a0, b.n, b.u, s, b.base + e), z)) {
                    why = QObject::tr("바닥 R 이 옆의 다른 모양(돌기·리브·벽)에 닿습니다");
                    return false;
                }
            }
            if (solidsHave(so, planePoint(b.a0, b.n, b.u, b.cs + (b.r + 0.02) * cs, b.base + 0.5 * footR), b.cz + (b.r + 0.02) * sn)) {
                why = QObject::tr("돌기 옆면에 다른 모양이 붙어 있어 둘레 R 을 넣을 수 없습니다");
                return false;
            }
        }
        if (topR > 0.0) {
            const double e = std::min(0.02, 0.1 * topR);
            const double s = b.cs + (b.r + 0.02) * cs, z = b.cz + (b.r + 0.02) * sn;
            if (solidsHave(so, planePoint(b.a0, b.n, b.u, s, b.top - 0.5 * topR), z) ||
                solidsHave(so, planePoint(b.a0, b.n, b.u, s, b.top - e), z)) {
                why = QObject::tr("돌기 옆면에 다른 모양이 붙어 있어 둘레 R 을 넣을 수 없습니다");
                return false;
            }
            const double rs[2] = {b.r - e, b.r - topR + e};
            for (int i = 0; i < 2; ++i)
                if (solidsHave(so, planePoint(b.a0, b.n, b.u, b.cs + rs[i] * cs, b.top + e), b.cz + rs[i] * sn)) {
                    why = QObject::tr("윗변 R 자리 위에 다른 모양이 얹혀 있습니다");
                    return false;
                }
        }
    }
    return true;
}

namespace {
// 원형 돌기의 옆모습 점 (높이 w, 축에서 옆으로 e) → 도면. 정면이면 도면 그대로, 측면 뷰면 뷰 좌표로
QPointF roundPoint(const PlateView::RoundBoss &b, const ViewAxes *ax, const QPointF &a0, double w, double e)
{
    if (!ax)
        return b.a0 + b.n * w + b.u * (b.cs + e);
    return viewPt(*ax, dot2(b.a0 + b.n * w + b.u * b.cs - a0, ax->u), b.cz + e);
}

// 선 l 에서 구간 [p, q] 와 겹치는 토막을 뺌. 반환 = 뺀 길이
double cutSpan(QList<QLineF> &lines, const QPointF &p, const QPointF &q)
{
    const double len = QLineF(p, q).length(), tol = 5e-3;
    if (len < 1e-9)
        return 0.0;
    const QPointF d = (q - p) / len, m(-d.y(), d.x());
    double removed = 0.0;
    QList<QLineF> kept;
    for (int i = 0; i < lines.size(); ++i) {
        const QLineF l = lines.at(i);
        if (std::fabs(dot2(l.p1() - p, m)) > tol || std::fabs(dot2(l.p2() - p, m)) > tol) {
            kept << l;
            continue;
        }
        const double t1 = dot2(l.p1() - p, d), t2 = dot2(l.p2() - p, d);
        const double lo = std::max(0.0, std::min(t1, t2)), hi = std::min(len, std::max(t1, t2));
        if (hi - lo < 1e-6) {
            kept << l;
            continue;
        }
        removed += hi - lo;
        const QPointF a = t1 <= t2 ? l.p1() : l.p2(), b = t1 <= t2 ? l.p2() : l.p1();
        if (lo - std::min(t1, t2) > 1e-6)
            kept << QLineF(a, p + d * lo);
        if (std::max(t1, t2) - hi > 1e-6)
            kept << QLineF(p + d * hi, b);
    }
    lines = kept;
    return removed;
}

// 중심 c, 반지름 r 의 1/4 호 (점 p → q)
ProjEllipse quarterArc(const QPointF &c, double r, const QPointF &p, const QPointF &q, const QString &id)
{
    ProjEllipse arc;
    arc.c = c;
    arc.major = QPointF(r, 0.0);
    arc.full = false;
    const double a = std::atan2(p.y() - c.y(), p.x() - c.x());
    double sw = std::atan2(q.y() - c.y(), q.x() - c.x()) - a;
    while (sw > M_PI)
        sw -= 2.0 * M_PI;
    while (sw <= -M_PI)
        sw += 2.0 * M_PI;
    arc.t0 = sw > 0.0 ? a : a + sw;
    arc.t1 = arc.t0 + std::fabs(sw);
    arc.extrudeId = id;
    return arc;
}

// 보는 사람에게 가까운 돌기부터
struct NearRound {
    PlateView::RoundBoss b;
    double depth = 0.0;
};
bool nearerRound(const NearRound &a, const NearRound &b)
{
    return a.depth > b.depth;
}
} // namespace

void PlateView::addRoundArcs(ProjDrawing &d, int kind, const QPointF &a0, double param, bool showHidden,
                             const QList<ExtrudeInfo> &bosses)
{
    ViewAxes vx;
    const bool front = kind == ProjectionView::Front;
    if (!front && !viewAxes(kind, a0, param, vx))
        return;
    const ViewAxes *ax = front ? nullptr : &vx;
    QList<NearRound> list;
    bool any = false;
    for (int i = 0; i < bosses.size(); ++i) {
        NearRound nr;
        if (!roundBoss(bosses.at(i), nr.b))
            continue;
        if (nr.b.roundSeat)
            nr.b.footR = 0.0;                           // 둥근 면 위의 바닥 R 은 addFootArcs 가 그림
        if (!front && std::fabs(dot2(nr.b.n, vx.n)) > 1e-6)
            continue;                                   // 축을 따라 보는 뷰(원) · 비스듬한 뷰에는 R 선을 그리지 않음
        nr.depth = front ? nr.b.cz : dot2(nr.b.a0 + nr.b.u * nr.b.cs, vx.n);
        any = any || nr.b.footR > 0.0 || nr.b.topR > 0.0;
        list << nr;
    }
    if (!any)
        return;
    std::stable_sort(list.begin(), list.end(), nearerRound);
    QSet<int> done;                                     // 처리한 모서리 (돌기 번호 × 4 + 좌우 × 2 + 바닥/윗변)
    for (int i = 0; i < list.size(); ++i)
        for (int side = 0; side < 2; ++side)
            for (int ft = 0; ft < 2; ++ft) {
                if (done.contains(i * 4 + side * 2 + ft))
                    continue;
                const double sg = side ? -1.0 : 1.0;
                const RoundBoss &b = list.at(i).b;
                const QPointF at = roundPoint(b, ax, a0, ft ? b.base : b.top, sg * b.r);
                // 앞뒤로 겹쳐 같은 모서리로 보이는 돌기들 (가까운 것부터)
                QList<int> same;
                for (int k = i; k < list.size(); ++k) {
                    const RoundBoss &o = list.at(k).b;
                    for (int s2 = 0; s2 < 2; ++s2) {
                        const double g2 = s2 ? -1.0 : 1.0;
                        if (QLineF(roundPoint(o, ax, a0, ft ? o.base : o.top, g2 * o.r), at).length() > 1e-3)
                            continue;
                        // 같은 쪽(축이 같은 방향에 있음)만
                        const QPointF v1 = roundPoint(b, ax, a0, b.base, 0.0) - roundPoint(b, ax, a0, b.base, sg * b.r);
                        const QPointF v2 = roundPoint(o, ax, a0, o.base, 0.0) - roundPoint(o, ax, a0, o.base, g2 * o.r);
                        if (dot2(v1, v2) <= 0.0)
                            continue;
                        same << k;
                        done.insert(k * 4 + s2 * 2 + ft);
                        break;
                    }
                }
                // 겹친 것 중 보이는 외형: 바닥 R 은 큰 것이, 윗변 R 은 작은 것(각진 것)이 바깥
                double span = 0.0;
                for (int k = 0; k < same.size(); ++k) {
                    const double r = ft ? list.at(same.at(k)).b.footR : list.at(same.at(k)).b.topR;
                    span = k == 0 ? r : (ft ? std::max(span, r) : std::min(span, r));
                }
                double gone[2] = {0.0, 0.0};            // 뺀 길이 (보이는 선, 숨은선)
                const double dir = ft ? 1.0 : -1.0, w0 = ft ? b.base : b.top;
                if (span > 0.0) {
                    const QPointF p = at, q = roundPoint(b, ax, a0, w0 + dir * span, sg * b.r);
                    gone[0] = cutSpan(d.visible, p, q);
                    gone[1] = cutSpan(d.hidden, p, q);
                    if (!ft) {                          // 윗변은 윗선도 접점까지 줄임
                        const QPointF q2 = roundPoint(b, ax, a0, w0, sg * (b.r - span));
                        cutSpan(d.visible, p, q2);
                        cutSpan(d.hidden, p, q2);
                    }
                } else {                                // 각진 돌기와 겹침: 선은 두고 보이는지만 확인
                    double rMax = 0.0;
                    for (int k = 0; k < same.size(); ++k)
                        rMax = std::max(rMax, ft ? list.at(same.at(k)).b.footR : list.at(same.at(k)).b.topR);
                    if (rMax <= 0.0)
                        continue;
                    const QPointF q = roundPoint(b, ax, a0, w0 + dir * rMax, sg * b.r);
                    QList<QLineF> v = d.visible, h = d.hidden;
                    gone[0] = cutSpan(v, at, q);
                    gone[1] = cutSpan(h, at, q);
                }
                if (gone[0] < 1e-6 && gone[1] < 1e-6)
                    continue;                           // 이 뷰에 그 옆선이 없음 (숨은선 끔 등)
                const bool sideVisible = gone[0] >= gone[1];
                // 호: 가까운 것부터. 앞의 것에 덮이는 호는 숨은선
                double cover = ft ? 0.0 : -1.0;
                QList<double> drawn;
                for (int k = 0; k < same.size(); ++k) {
                    const RoundBoss &o = list.at(same.at(k)).b;
                    const double r = ft ? o.footR : o.topR;
                    bool dup = r <= 0.0;
                    for (int m = 0; m < drawn.size() && !dup; ++m)
                        dup = std::fabs(drawn.at(m) - r) < 1e-6;
                    const bool covered = ft ? r < cover : (cover >= 0.0 && r > cover);
                    cover = ft ? std::max(cover, r) : (cover < 0.0 ? r : std::min(cover, r));
                    if (dup)
                        continue;
                    drawn << r;
                    const double out = ft ? 1.0 : -1.0;
                    const QPointF c = roundPoint(b, ax, a0, w0 + dir * r, sg * (b.r + out * r));
                    const ProjEllipse arc = quarterArc(c, r, roundPoint(b, ax, a0, w0 + dir * r, sg * b.r),
                                                       roundPoint(b, ax, a0, w0, sg * (b.r + out * r)),
                                                       o.uuid + (ft ? QStringLiteral("@FootR") : QStringLiteral("@TopR")));
                    if (sideVisible && !covered)
                        d.visibleEllipses << arc;
                    else if (showHidden)
                        d.hiddenEllipses << arc;
                }
            }
}

// 둥근 회전체 면 위 돌기의 바닥 R (2026-12-28): 옆선을 접점에서 끊고 R 을 그림.
//   보는 방향에 대해 대칭이면 정확한 호, 비스듬한 자리면 실제 옆모습 윤곽(겉면이 보는 방향과 나란해지는 자리)을 꺾은선으로
void PlateView::addFootArcs(ProjDrawing &d, int kind, const QPointF &a0, double param, bool showHidden,
                            const QList<ExtrudeInfo> &bosses)
{
    ViewAxes vx;
    const bool front = kind == ProjectionView::Front;
    if (!front && !viewAxes(kind, a0, param, vx))
        return;
    const ViewAxes *ax = front ? nullptr : &vx;
    QList<QPointF> done;                                // 앞뒤로 겹친 같은 모양 (대칭 짝)은 한 번만
    for (int i = 0; i < bosses.size(); ++i) {
        RoundBoss b;
        if (!roundBoss(bosses.at(i), b) || !b.foot || (!front && std::fabs(dot2(b.n, vx.n)) > 1e-6))
            continue;
        const RoundFoot &f = *b.foot;
        for (int side = 0; side < 2; ++side) {
            const double sg = side ? -1.0 : 1.0;
            const int k0 = front ? (side ? f.nu / 2 : 0) : (side ? 3 * f.nu / 4 : f.nu / 4);
            const RoundFoot::P c = f.centers.at(k0), o = f.at(k0, f.nv);
            const double oe = front ? o.s : o.z, od = front ? o.z : o.s;   // 가로 · 보는 방향 어긋남
            const QPointF p = roundPoint(b, ax, a0, c.w, sg * b.r), q = roundPoint(b, ax, a0, o.w, oe);
            const QPointF bottom = roundPoint(b, ax, a0, std::min(b.x0, f.wLow) - 1.0, sg * b.r);
            const double g0 = cutSpan(d.visible, p, bottom), g1 = cutSpan(d.hidden, p, bottom);
            bool dup = false;
            for (int m = 0; m + 1 < done.size() && !dup; m += 2)
                dup = QLineF(done.at(m), p).length() < 1e-3 && QLineF(done.at(m + 1), q).length() < 1e-3;
            if (dup || (g0 < 1e-6 && g1 < 1e-6))
                continue;
            done << p << q;
            const bool vis = g0 >= g1;
            if (!vis && !showHidden)
                continue;
            const QString id = b.uuid + QStringLiteral("@FootR");
            if (std::fabs(od) < 1e-4 * f.r) {
                (vis ? d.visibleEllipses : d.hiddenEllipses)
                    << quarterArc(roundPoint(b, ax, a0, c.w, sg * (b.r + f.r)), f.r, p, q, id);
                continue;
            }
            // 윤곽: 각 k 의 호에서 겉면 법선의 보는 방향 성분이 0 인 자리 (어긋난 쪽 반대로 돌아가며 찾음)
            QPolygonF line;
            line << p;
            for (int dirK = -1; dirK <= 1 && line.size() < 2; dirK += 2)
                for (int n = 1; n < f.nu / 4; ++n) {
                    const int k = ((k0 + dirK * n) % f.nu + f.nu) % f.nu;
                    const RoundFoot::P ck = f.centers.at(k);
                    int j = 0;
                    double v0 = front ? f.at(k, 0).z - ck.z : f.at(k, 0).s - ck.s, v1 = v0;
                    for (; j < f.nv; ++j) {
                        v1 = front ? f.at(k, j + 1).z - ck.z : f.at(k, j + 1).s - ck.s;
                        if ((v0 > 0.0) != (v1 > 0.0))
                            break;
                        v0 = v1;
                    }
                    if (j >= f.nv)
                        break;                          // 이 각부터는 윤곽이 회전체 속으로 들어감
                    const double m = v0 / (v0 - v1);
                    const RoundFoot::P s0 = f.at(k, j), s1 = f.at(k, j + 1);
                    const double e = front ? s0.s + (s1.s - s0.s) * m : s0.z + (s1.z - s0.z) * m;
                    line << roundPoint(b, ax, a0, s0.w + (s1.w - s0.w) * m, e);
                }
            for (int k = 0; k + 1 < line.size(); ++k) {
                ProjTaggedLine t;
                t.line = QLineF(line.at(k), line.at(k + 1));
                t.extrudeId = id;
                (vis ? d.visibleTagged : d.hiddenTagged) << t;
            }
        }
    }
}

bool PlateView::roundCornerAt(MyGraphicsScene *scene, const QString &va, const QString &vb, const QLineF &la,
                              const QLineF &lb, const QPointF &corner, QString &plate, RoundBoss &out, bool &foot)
{
    if (!scene || (va.isEmpty() && vb.isEmpty()))
        return false;
    // 어느 판의 정면(판 외형·정면 투상도) 또는 측면 뷰인가
    bool front = false;
    FaceView fv;
    const QString tags[2] = {va, vb};
    plate.clear();
    for (int i = 0; i < 2 && plate.isEmpty(); ++i) {
        const QString &t = tags[i];
        if (t.startsWith(QLatin1String("boolout:"))) {
            plate = t.mid(8);
            front = true;
        } else if (!t.isEmpty() && !t.contains(QLatin1Char(':'))) {
            plate = ProjectionView::frontPlateOf(scene, t);
            front = !plate.isEmpty();
            if (!front && !viewById(scene, t, plate, fv))
                plate.clear();
        }
    }
    // 정면 단면에 걸린 돌기: 제자리 회전체의 정면이 단면을 한 덩어리로 그림 (2026-12-28) → 그 회전체를 합친 판
    if (plate.isEmpty()) {
        const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
        for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd() && plate.isEmpty(); ++it) {
            if (it.value().type != QLatin1String("MechRevolve"))
                continue;
            const QStringList ids = ProjectionView::frontViewIds(scene, it.key());
            if ((va.isEmpty() || !ids.contains(va)) && (vb.isEmpty() || !ids.contains(vb)))
                continue;
            const QStringList ps = PartPlacement::platesOfRevolve(scene, it.key());
            if (!ps.isEmpty())
                plate = ps.first();
            front = true;
        }
    }
    if (plate.isEmpty() || !scene->symbolRegistry()->hasSymbol(plate) || !isPlate(scene, plate))
        return false;
    if (!front && (va != vb || fv.planCut))
        return false;
    QPointF a0, ref;
    ExtrudeInfo ei;
    if (!frame(scene, plate, ei, a0, ref))
        return false;
    ViewAxes vx;
    vx.c = fv.center;
    vx.n = fv.n;
    vx.u = fv.u;
    const ViewAxes *ax = front ? nullptr : &vx;
    // 정면 단면이면 절단면보다 앞에만 있는 돌기는 잘려 나가 없음
    double zMid = 0.0;
    const bool section = front && scene->symbolRegistry()->symbolInfo(plate).props.value(QStringLiteral("FrontSection")).toBool() &&
                         BoolMenu::frontSectionDepth(scene, plate, zMid);
    const QList<ExtrudeInfo> bs = bosses(scene, plate);
    bool found = false;
    double best = 0.0;
    for (int i = 0; i < bs.size(); ++i) {
        RoundBoss b;
        if (!roundBoss(bs.at(i), b) || (!front && std::fabs(dot2(b.n, vx.n)) > 1e-6))
            continue;
        double half = b.r;                              // 옆모습 반폭 (축을 비껴 자른 단면이면 좁음)
        if (section) {
            if (b.cz - b.r >= zMid - 1e-6)
                continue;
            if (b.cz > zMid)
                half = std::sqrt(std::max(0.0, b.r * b.r - (b.cz - zMid) * (b.cz - zMid)));
        }
        const double depth = front ? b.cz : dot2(b.a0 + b.u * b.cs, vx.n);
        for (int side = 0; side < 2; ++side) {
            const double e = side ? -half : half;
            const QPointF lo = roundPoint(b, ax, a0, b.base, e), hi = roundPoint(b, ax, a0, b.top, e);
            // 둥근 면 위의 돌기는 옆선이 가장 높은 받침(base)보다 아래까지 내려감 → 옆선 위의 base 아래 어디든 바닥 모서리
            const QPointF deep = b.roundSeat ? roundPoint(b, ax, a0, std::min(b.x0, b.foot ? b.foot->wLow : b.x0) - 0.05, e) : lo;
            const bool atFoot = b.roundSeat ? std::fabs(QLineF(deep, corner).length() + QLineF(corner, lo).length() -
                                                        QLineF(deep, lo).length()) < 0.01
                                            : QLineF(lo, corner).length() < 0.05;
            const bool atTop = QLineF(hi, corner).length() < 0.05;
            if (!atFoot && !atTop)
                continue;
            // 두 선 중 하나는 돌기 옆선이어야 (옆선 구간과 겹침) — 우연히 같은 자리의 판 모서리는 거름
            QList<QLineF> one{la}, two{lb};
            const double c1 = cutSpan(one, deep, hi), c2 = cutSpan(two, deep, hi);
            if (std::max(c1, c2) < 1e-3 || (found && depth <= best))
                continue;
            found = true;
            best = depth;
            out = b;
            foot = atFoot;
        }
    }
    return found;
}
