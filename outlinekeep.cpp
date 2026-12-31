#include "outlinekeep.h"

#include "advancedboundaryfinder.h"
#include "caditem.h"
#include "hatchitem.h"
#include "iappcontext.h"
#include "mechmodel3d.h"
#include "mechpartdata.h"
#include "myarc.h"
#include "mycircle.h"
#include "mygraphicsscene.h"
#include "partplacement.h"
#include "plateview.h"
#include "scenesymbolregistry.h"
#include "cadcommands.h"

#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineF>
#include <QUndoStack>
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace {
using Range = QPair<double, double>;

const double kOn = 1e-2;       // 이 거리 안이면 윤곽 K 위에 놓인 것으로 봄 (호를 꺾은선으로 나눈 오차 0.005 보다 크게)
const double kNudge = 8e-3;    // 경계에서 재료 안·밖을 볼 때 밀어 보는 거리 (역시 0.005 보다 크게 — 작으면 판정이 깜빡여 호가 조각남)
const double kSide = 1e-4;     // 축 방향으로 살짝 앞·뒤

inline double dot(const QPointF &a, const QPointF &b) { return a.x() * b.x() + a.y() * b.y(); }
inline double cross(const QPointF &a, const QPointF &b) { return a.x() * b.y() - a.y() * b.x(); }
inline double len(const QPointF &a) { return std::hypot(a.x(), a.y()); }

double ringArea(const QPolygonF &p)
{
    double a = 0.0;
    for (int i = 0; i < p.size(); ++i)
        a += cross(p.at(i), p.at((i + 1) % p.size()));
    return a * 0.5;
}

// 점 q 가 고리들 안인가 (짝홀 규칙)
bool inRings(const QList<QPolygonF> &rings, const QPointF &q)
{
    bool in = false;
    for (int r = 0; r < rings.size(); ++r) {
        const QPolygonF &p = rings.at(r);
        for (int k = 0, j = p.size() - 1; k < p.size(); j = k++) {
            const QPointF &a = p.at(k), &b = p.at(j);
            if ((a.y() > q.y()) != (b.y() > q.y()) &&
                q.x() < (b.x() - a.x()) * (q.y() - a.y()) / (b.y() - a.y()) + a.x())
                in = !in;
        }
    }
    return in;
}

double distToRings(const QList<QPolygonF> &rings, const QPointF &q)
{
    double best = 1e300;
    for (int r = 0; r < rings.size(); ++r) {
        const QPolygonF &p = rings.at(r);
        for (int k = 0; k < p.size(); ++k) {
            const QPointF a = p.at(k), d = p.at((k + 1) % p.size()) - a;
            const double l2 = dot(d, d);
            const double t = l2 < 1e-18 ? 0.0 : std::clamp(dot(q - a, d) / l2, 0.0, 1.0);
            best = std::min(best, len(q - a - d * t));
        }
    }
    return best;
}

// 직선 o + τ·d 가 고리들과 만나는 τ 들
void crossings(const QList<QPolygonF> &rings, const QPointF &o, const QPointF &d, QList<double> &out)
{
    for (int r = 0; r < rings.size(); ++r) {
        const QPolygonF &p = rings.at(r);
        for (int k = 0; k < p.size(); ++k) {
            const QPointF a = p.at(k), ab = p.at((k + 1) % p.size()) - a;
            const double den = cross(d, ab);
            if (std::fabs(den) < 1e-14)
                continue;
            const double lam = cross(a - o, d) / den;
            if (lam >= 0.0 && lam < 1.0)
                out << cross(a - o, ab) / den;
        }
    }
}

// 재료 구간 iv 에서 [a, b] 를 뺌
QList<Range> minusRange(const QList<Range> &iv, double a, double b)
{
    QList<Range> out;
    for (int i = 0; i < iv.size(); ++i) {
        if (iv.at(i).first < a - 1e-9)
            out << Range(iv.at(i).first, std::min(iv.at(i).second, a));
        if (iv.at(i).second > b + 1e-9)
            out << Range(std::max(iv.at(i).first, b), iv.at(i).second);
    }
    return out;
}

// ── 깎은 회전체: 한 점이 재료인가·시선이 막히는가 ──
struct Body {
    const QList<RevolveLoop> &loops;
    QList<ExtrudeInfo> keeps;
    const OutlineKeep::Probe *probe = nullptr;          // 합친 판의 가림·묻힘 (없으면 회전체만)

    int seen(double x, const QPointF &q, bool inner, int st) const
    {
        return (probe && st != 0) ? probe->adjust(x, q, inner, st) : st;
    }
    // 단면 자리 (x, r) 이 속 구멍의 모서리인가 (빈 곳 바깥쪽에 재료가 있음)
    bool innerEdge(double x, double r) const
    {
        if (!probe)
            return false;
        for (int i = -1; i <= 1; i += 2) {
            const QList<Range> rs = OutlineKeep::radiiAt(loops, x + i * 1e-3);
            for (int k = -1; k <= 1; k += 2) {
                const double rr = r + k * 1e-3;
                bool in = false, over = false;
                for (int s = 0; s < rs.size(); ++s) {
                    in = in || (rr > rs.at(s).first && rr < rs.at(s).second);
                    over = over || rs.at(s).first > rr;
                }
                if (rr > 0.0 && !in && over)
                    return true;
            }
        }
        return false;
    }

    // 점 q (y, z) 를 지나는 축 방향 직선의 재료 x 구간. skip = 빼지 않고 볼 윤곽 번호
    QList<Range> alongX(const QPointF &q, int skip = -1) const
    {
        QList<Range> iv = OutlineKeep::materialAt(loops, len(q));
        for (int i = 0; i < keeps.size(); ++i)
            if (i != skip && !inRings(keeps.at(i).rings, q))
                iv = minusRange(iv, keeps.at(i).x0, keeps.at(i).x1);
        return iv;
    }
    bool solid(double x, const QPointF &q) const
    {
        const QList<Range> iv = alongX(q);
        for (int i = 0; i < iv.size(); ++i)
            if (x > iv.at(i).first && x < iv.at(i).second)
                return true;
        return false;
    }
    // (x, q) 에서 보는 쪽 dn 으로 가는 시선이 재료에 막히는가
    bool blocked(double x, const QPointF &q, const QPointF &dn) const
    {
        QList<double> ts;
        const QList<Range> rs = OutlineKeep::radiiAt(loops, x);
        const double b = dot(q, dn), c0 = dot(q, q);
        for (int i = 0; i < rs.size(); ++i)
            for (int e = 0; e < 2; ++e) {
                const double r = e ? rs.at(i).second : rs.at(i).first;
                const double disc = b * b - c0 + r * r;
                if (disc > 0.0)
                    ts << -b - std::sqrt(disc) << -b + std::sqrt(disc);
            }
        if (ts.isEmpty())
            return false;
        for (int i = 0; i < keeps.size(); ++i)
            if (x > keeps.at(i).x0 && x < keeps.at(i).x1)
                crossings(keeps.at(i).rings, q, dn, ts);
        ts << 0.0;
        std::sort(ts.begin(), ts.end());
        for (int i = 0; i + 1 < ts.size(); ++i) {
            const double a = std::max(0.0, ts.at(i)), e = ts.at(i + 1);
            if (e - a > 2.0 * kNudge && solid(x, q + dn * ((a + e) * 0.5)))
                return true;
        }
        return false;
    }
};

// 깎인 뒤 모서리 상태
enum State { None = 0, Hidden = 1, Visible = 2 };

struct Piece {
    double a, b;
    int state;
};

// 매개변수 [a, b] 를 n 등분해 상태가 바뀌는 곳을 이분법으로 찾아 조각으로 나눔
template <class F>
QList<Piece> classify(const F &f, double a, double b, int n)
{
    QList<Piece> out;
    const double h = (b - a) / n;
    double start = a, prev = a + 0.5 * h;
    int st = f(prev);
    for (int i = 1; i < n; ++i) {
        const double t = a + (i + 0.5) * h;
        const int s = f(t);
        if (s != st) {
            double lo = prev, hi = t;
            for (int k = 0; k < 24; ++k) {
                const double m = (lo + hi) * 0.5;
                (f(m) == st ? lo : hi) = m;
            }
            out << Piece{start, (lo + hi) * 0.5, st};
            start = (lo + hi) * 0.5;
            st = s;
        }
        prev = t;
    }
    out << Piece{start, b, st};
    return out;
}

// ── 고리를 직선·원호로 되찾기 (등록 모양은 꺾은선이라, 그대로 그리면 호가 수십 개 선이 됨) ──
struct Prim {
    bool arc = false;
    QPointF a, b;            // 직선의 두 끝
    QPointF c;               // 호 중심
    double r = 0.0, t0 = 0.0, span = 0.0;
    QPointF at(double u) const
    {
        return arc ? c + QPointF(std::cos(t0 + span * u), std::sin(t0 + span * u)) * r : a + (b - a) * u;
    }
    // 진행 방향 왼쪽 = 고리(반시계) 안쪽
    QPointF inward(double u) const
    {
        QPointF d = arc ? QPointF(-std::sin(t0 + span * u), std::cos(t0 + span * u)) * (span > 0.0 ? 1.0 : -1.0) : b - a;
        const double l = len(d);
        return l < 1e-12 ? QPointF() : QPointF(-d.y(), d.x()) / l;
    }
    double length() const { return arc ? std::fabs(span) * r : len(b - a); }
};

bool circleOf(const QPointF &a, const QPointF &b, const QPointF &c, QPointF &o, double &r)
{
    const QPointF u = b - a, v = c - a;
    const double d = 2.0 * cross(u, v);
    if (std::fabs(d) < 1e-9 * (len(u) * len(v) + 1e-12))
        return false;
    const double uu = dot(u, u), vv = dot(v, v);
    o = a + QPointF(v.y() * uu - u.y() * vv, u.x() * vv - v.x() * uu) / d;
    r = len(a - o);
    return true;
}

QList<Prim> primitives(const QPolygonF &ringIn)
{
    QList<Prim> out;
    QPolygonF ring = ringIn;
    const int n = ring.size();
    if (n < 3)
        return out;
    // 시작점을 가장 많이 꺾인 꼭짓점으로 (호 가운데에서 시작해 한 호가 둘로 나뉘지 않게)
    int first = 0;
    double worst = 2.0;
    for (int i = 0; i < n; ++i) {
        const QPointF d1 = ring.at(i) - ring.at((i + n - 1) % n), d2 = ring.at((i + 1) % n) - ring.at(i);
        const double c = dot(d1, d2) / std::max(1e-18, len(d1) * len(d2));
        if (c < worst - 1e-6) {
            worst = c;
            first = i;
        }
    }
    std::rotate(ring.begin(), ring.begin() + first, ring.end());
    ring << ring.first();
    int i = 0;
    while (i < n) {
        // i 에서 시작하는 가장 긴 호: 꼭짓점 5 개 이상이 한 원 위 + 조각마다 25° 이내
        int j = i + 1;
        QPointF o;
        double r = 0.0;
        //   (시작·끝 꼭짓점은 두 선의 교점이라 조금 벗어날 수 있음 → 원은 그다음 점들로 맞추고 양 끝만 넉넉히 봐줌)
        if (i + 5 <= n && circleOf(ring.at(i + 1), ring.at(i + 2), ring.at(i + 4), o, r) && r < 1e5 &&
            std::fabs(len(ring.at(i) - o) - r) < 5e-3) {
            const double tol = std::max(2e-4, r * 5e-6), chord = len(ring.at(i + 2) - ring.at(i + 1));
            double span = 0.0;
            int k = i;
            bool loose = false;                         // 방금 지난 꼭짓점이 원에서 조금 벗어남 = 호의 끝
            while (k < n && !loose && std::fabs(len(ring.at(k + 1) - o) - r) < 5e-3 &&
                   len(ring.at(k + 1) - ring.at(k)) < chord * 1.5) {
                loose = std::fabs(len(ring.at(k + 1) - o) - r) > tol;
                const QPointF p = ring.at(k) - o, q = ring.at(k + 1) - o;
                const double d = std::atan2(cross(p, q), dot(p, q));
                if (std::fabs(d) > qDegreesToRadians(25.0) || (span != 0.0 && d * span < 0.0))
                    break;
                span += d;
                ++k;
            }
            if (k - i >= 4) {
                Prim p;
                p.arc = true;
                p.c = o;
                p.r = r;
                p.t0 = std::atan2(ring.at(i).y() - o.y(), ring.at(i).x() - o.x());
                p.span = span;
                p.a = ring.at(i);
                p.b = ring.at(k);
                out << p;
                i = k;
                continue;
            }
        }
        // 직선: 한 줄로 이어진 변은 합침
        Prim p;
        while (j < n && std::fabs(cross(ring.at(j) - ring.at(i), ring.at(j + 1) - ring.at(j))) <
                            1e-7 * std::max(1e-9, len(ring.at(j) - ring.at(i)) * len(ring.at(j + 1) - ring.at(j))))
            ++j;
        p.a = ring.at(i);
        p.b = ring.at(j);
        out << p;
        i = j;
    }
    return out;
}

// (꼭짓점 추리기) 원으로 보이는 단면 꼭짓점: 꺾임 15° 넘음·반지름 극값·원통면 끝
bool circleVertex(const QPolygonF &p, int k)
{
    const int n = p.size();
    const QPointF prev = p.at((k + n - 1) % n), cur = p.at(k), next = p.at((k + 1) % n);
    if (cur.y() < 1e-6)
        return false;
    const QPointF d1 = cur - prev, d2 = next - cur;
    if (len(d1) < 1e-9 || len(d2) < 1e-9)
        return false;
    if (dot(d1, d2) / (len(d1) * len(d2)) < std::cos(qDegreesToRadians(15.0)))
        return true;
    if ((prev.y() - cur.y()) * (next.y() - cur.y()) > 0.0)
        return true;
    return (std::fabs(d1.y()) < 1e-6 && std::fabs(d1.x()) > 1e-3) || (std::fabs(d2.y()) < 1e-6 && std::fabs(d2.x()) > 1e-3);
}

struct Edge {
    double x, r;
};

double maxRadius(const QList<RevolveLoop> &loops)
{
    double r = 0.0;
    for (int i = 0; i < loops.size(); ++i)
        for (int k = 0; k < loops.at(i).pts.size(); ++k)
            r = std::max(r, loops.at(i).pts.at(k).y());
    return r;
}

// 원 모서리 후보: 단면 꼭짓점 + 깎는 구간 끝면(x0·x1)에 새로 생기는 원
//   noChamfer = 모따기의 끝면 쪽 모서리는 뺌 (측면도 모따기선 끄기, 2026-12-27)
QList<Edge> circleEdges(const Body &b, bool noChamfer = false)
{
    QList<Edge> out;
    const double rMax = noChamfer ? maxRadius(b.loops) : 0.0;
    QList<Edge> chamfers;                               // 뺀 모따기 모서리
    for (int i = 0; i < b.loops.size(); ++i)
        for (int k = 0; k < b.loops.at(i).pts.size(); ++k) {
            if (!circleVertex(b.loops.at(i).pts, k))
                continue;
            const Edge e{b.loops.at(i).pts.at(k).x(), b.loops.at(i).pts.at(k).y()};
            if (noChamfer && ProjectionView::isChamferFaceVertex(b.loops.at(i).pts, k, rMax))
                chamfers << e;
            else
                out << e;
        }
    for (int i = 0; i < b.keeps.size(); ++i)
        for (int e = 0; e < 2; ++e) {
            const double x = e ? b.keeps.at(i).x1 : b.keeps.at(i).x0;
            for (int s = -1; s <= 1; s += 2) {
                const QList<Range> rs = OutlineKeep::radiiAt(b.loops, x + s * kSide);
                for (int k = 0; k < rs.size(); ++k) {
                    // 깎는 구간의 끝이 모따기 있는 끝면이면 그 모따기 반지름이 다시 나오므로 여기서도 뺌
                    const double r2[2] = {rs.at(k).first, rs.at(k).second};
                    for (int q = 0; q < 2; ++q) {
                        bool ch = false;
                        for (int c = 0; c < chamfers.size() && !ch; ++c)
                            ch = std::fabs(chamfers.at(c).x - x) < 0.02 && std::fabs(chamfers.at(c).r - r2[q]) < 0.02;
                        if (!ch)
                            out << Edge{x, r2[q]};
                    }
                }
            }
        }
    QList<Edge> uniq;
    for (int i = 0; i < out.size(); ++i) {
        bool dup = out.at(i).r < 1e-6;
        for (int k = 0; k < uniq.size() && !dup; ++k)
            dup = std::fabs(uniq.at(k).x - out.at(i).x) < 1e-3 && std::fabs(uniq.at(k).r - out.at(i).r) < 1e-3;
        if (!dup)
            uniq << out.at(i);
    }
    return uniq;
}

// 모서리 (x, q) 둘레 네 귀퉁이(축 앞뒤 × 반지름 안팎) 중 재료가 있는 곳: 비트 1 = 앞쪽(−x), 2 = 뒤쪽(+x)
int edgeSides(const Body &b, double x, const QPointF &q)
{
    int m = 0;
    int cnt = 0;
    const double r = std::max(1e-9, len(q));
    for (int s = 0; s < 2; ++s)
        for (int t = -1; t <= 1; t += 2)
            if (b.solid(x + (s ? kSide : -kSide), q * ((r + t * kSide) / r))) {
                m |= 1 << s;
                ++cnt;
            }
    return cnt == 4 ? 0 : m;                            // 네 곳 모두 재료면 모서리가 아님
}

// 축 방향으로 볼 때 (x, q) 앞이 재료로 막히는가 (원래 측면도 규칙과 같이 반지름 ± 양쪽 모두 재료인 곳만)
bool blockedAxial(const Body &b, bool left, double x, const QPointF &q)
{
    const double r = std::max(1e-9, len(q));
    const QList<Range> up = b.alongX(q * ((r + kSide) / r)), dn = b.alongX(q * ((r - kSide) / r));
    for (int i = 0; i < up.size(); ++i)
        for (int k = 0; k < dn.size(); ++k) {
            const double lo = std::max(up.at(i).first, dn.at(k).first), hi = std::min(up.at(i).second, dn.at(k).second);
            if (hi - lo > 1e-6 && (left ? lo < x - 1e-3 : hi > x + 1e-3))
                return true;
        }
    return false;
}

// 꺾은선 점 줄이기 (Douglas–Peucker, 열린 선)
void thin(const QPolygonF &p, int a, int b, double tol, QList<int> &keep)
{
    if (b - a < 2)
        return;
    const QPointF d = p.at(b) - p.at(a);
    const double l = len(d);
    int far = -1;
    double best = tol;
    for (int i = a + 1; i < b; ++i) {
        const double e = l < 1e-12 ? len(p.at(i) - p.at(a)) : std::fabs(cross(p.at(i) - p.at(a), d)) / l;
        if (e > best) {
            best = e;
            far = i;
        }
    }
    if (far < 0)
        return;
    thin(p, a, far, tol, keep);
    keep << far;
    thin(p, far, b, tol, keep);
}

void addThinned(QList<QLineF> &out, const QPolygonF &p)
{
    if (p.size() < 2)
        return;
    QList<int> keep;
    keep << 0;
    thin(p, 0, p.size() - 1, 0.02, keep);
    keep << p.size() - 1;
    for (int i = 0; i + 1 < keep.size(); ++i)
        if (len(p.at(keep.at(i + 1)) - p.at(keep.at(i))) > 1e-3)
            out << QLineF(p.at(keep.at(i)), p.at(keep.at(i + 1)));
}

// ── 상태 판정 (classify 에 넘기는 함수 객체 — 매개변수 하나를 받아 State 를 돌려줌) ──
// 측면도: 반지름 r 원의 뷰 각도 t (가로 u, 세로 n)
struct SideCircleState {
    const Body &b;
    const QList<Edge> &edges;
    double r, sg;
    bool left;
    int operator()(double t) const
    {
        const QPointF q(r * std::sin(t), sg * r * std::cos(t));   // (y, z)
        // 윤곽 K 위에 놓인 구간은 SideWallState 쪽이 그림 — 그 윤곽이 깎는 x 구간 안의 모서리만 뺌
        QList<int> on;
        for (int k = 0; k < b.keeps.size(); ++k)
            if (distToRings(b.keeps.at(k).rings, q) < kOn)
                on << k;
        int best = None;
        for (int e = 0; e < edges.size() && best != Visible; ++e) {
            bool skip = std::fabs(edges.at(e).r - r) >= 1e-3;
            for (int k = 0; k < on.size() && !skip; ++k)
                skip = edges.at(e).x > b.keeps.at(on.at(k)).x0 - 1e-3 && edges.at(e).x < b.keeps.at(on.at(k)).x1 + 1e-3;
            if (!skip && edgeSides(b, edges.at(e).x, q))
                best = std::max(best, b.seen(edges.at(e).x, q, b.innerEdge(edges.at(e).x, r),
                                             blockedAxial(b, left, edges.at(e).x, q) ? Hidden : Visible));
        }
        return best;
    }
};

// 측면도: 윤곽 K 의 한 변(직선·호) 위 매개변수 t — 그 자리에 깎인 벽이 있는가
struct SideWallState {
    const Body &b;
    const ExtrudeInfo &ki;
    const Prim &pr;
    bool left;
    int operator()(double t) const
    {
        const QPointF q = pr.at(t) + pr.inward(t) * kNudge;
        const QList<Range> iv = b.alongX(q);
        double front = left ? 1e300 : -1e300;
        bool wall = false;
        int behind = None;                              // 합친 판: 앞쪽 끝이 묻혀도 다른 끝이 나와 있으면 숨은선
        for (int k = 0; k < iv.size(); ++k) {
            const double lo = std::max(iv.at(k).first, ki.x0), hi = std::min(iv.at(k).second, ki.x1);
            if (hi - lo < 1e-3)
                continue;
            wall = true;
            front = left ? std::min(front, lo) : std::max(front, hi);
            if (b.probe)
                behind = std::max(behind, std::max(b.seen(lo, q, false, Hidden), b.seen(hi, q, false, Hidden)));
        }
        if (!wall)
            return None;
        return std::max(behind, b.seen(front, q, false, blockedAxial(b, left, front, q) ? Hidden : Visible));
    }
};

// 평면도: 원 모서리 ed 의 각도 t (e 방향 cos, 보는 쪽 dn 방향 sin)
struct TopCircleState {
    const Body &b;
    const Edge &ed;
    const QPointF &dn, &e;
    int operator()(double t) const
    {
        const QPointF q = dn * (ed.r * std::sin(t)) + e * (ed.r * std::cos(t));
        const int sides = edgeSides(b, ed.x, q);
        if (!sides)
            return None;
        const QPointF out = q * (1.0 + kNudge / std::max(ed.r, kNudge));
        int st = Hidden;
        for (int s = 0; s < 2; ++s)
            if ((sides & (1 << s)) && !b.blocked(ed.x + (s ? kSide : -kSide), out, dn))
                st = Visible;
        return b.seen(ed.x, q, b.innerEdge(ed.x, ed.r), st);
    }
};

// 평면도: 회전면 옆 윤곽 (단면 변 a → c, 위·아래 sgn)
struct TopSilhouetteState {
    const Body &b;
    const QPointF &a, &c, &dn, &e;
    int sgn;
    int operator()(double t) const
    {
        const QPointF m = a + (c - a) * t;
        const QPointF in = e * (sgn * std::max(0.0, m.y() - kNudge)), out = e * (sgn * (m.y() + kNudge));
        if (!b.solid(m.x(), in) || b.solid(m.x(), out))
            return None;
        return b.seen(m.x(), out, false, b.blocked(m.x(), out, dn) ? Hidden : Visible);
    }
};

// 평면도: 윤곽 꼭짓점 v 에서 축 방향으로 뻗은 벽 모서리의 x (nb = 안쪽 방향)
struct TopWallEdgeState {
    const Body &b;
    const QPointF &v, &nb, &dn;
    int operator()(double x) const
    {
        if (!b.solid(x, v + nb * kNudge) || b.solid(x, v - nb * kNudge))
            return None;
        return b.seen(x, v - nb * kNudge, false, b.blocked(x, v - nb * kNudge, dn) ? Hidden : Visible);
    }
};

// 뷰 선 하나를 상태에 따라 실선·숨은선 목록에
void putLine(int st, const QPointF &p, const QPointF &q, QList<QLineF> &vis, QList<QLineF> &hid)
{
    if (st != None && len(q - p) > 1e-3)
        (st == Visible ? vis : hid) << QLineF(p, q);
}

// 이어지던 벽 끝 곡선 하나를 마무리 (key = 끝 번호 × 4 + 상태)
void flushRun(QHash<int, QPolygonF> &run, int key, QList<QLineF> &vis, QList<QLineF> &hid)
{
    if (run.contains(key))
        addThinned((key % 4 == Visible) ? vis : hid, run.take(key));
}

void flushAll(QHash<int, QPolygonF> &run, QList<QLineF> &vis, QList<QLineF> &hid)
{
    const QList<int> keys = run.keys();
    for (int i = 0; i < keys.size(); ++i)
        flushRun(run, keys.at(i), vis, hid);
}

// 점 q (y, z) 에서 윤곽 ki 가 깎는 구간 안 재료의 끝 x 들 (시작, 끝, 시작, 끝 …)
QList<double> wallEnds(const Body &b, const ExtrudeInfo &ki, const QPointF &q)
{
    QList<double> xs;
    const QList<Range> iv = b.alongX(q);
    for (int i = 0; i < iv.size(); ++i) {
        const double lo = std::max(iv.at(i).first, ki.x0), hi = std::min(iv.at(i).second, ki.x1);
        if (hi - lo > 1e-4)
            xs << lo << hi;
    }
    return xs;
}

// ── 좌·우측면도 ──
void sideView(const Body &b, int kind, const QPointF &c, const QPointF &u, const QPointF &n, bool showHidden,
              ProjDrawing &d, bool noChamfer)
{
    const bool left = (kind == ProjectionView::Left);
    const double sg = left ? 1.0 : -1.0;                // 뷰 가로 = ±z
    const QList<Edge> edges = circleEdges(b, noChamfer);

    // 원래 회전체 원은 빼고 (구멍 원·기어 등은 그대로) 깎인 모양으로 다시
    QList<ProjCircle> *cl[2] = {&d.visibleCircles, &d.hiddenCircles};
    for (int l = 0; l < 2; ++l) {
        QList<ProjCircle> kept;
        for (int i = 0; i < cl[l]->size(); ++i) {
            const ProjCircle &pc = cl[l]->at(i);
            bool own = false;
            for (int k = 0; k < edges.size() && !own && len(pc.c - c) < 1e-6; ++k)
                own = std::fabs(edges.at(k).r - pc.r) < 1e-3;
            if (!own)
                kept << pc;
        }
        *cl[l] = kept;
    }

    // ① 원 모서리: 반지름마다 한 바퀴 돌며 남는 구간만
    QList<double> radii;
    for (int i = 0; i < edges.size(); ++i) {
        bool dup = false;
        for (int k = 0; k < radii.size() && !dup; ++k)
            dup = std::fabs(radii.at(k) - edges.at(i).r) < 1e-3;
        if (!dup)
            radii << edges.at(i).r;
    }
    for (int i = 0; i < radii.size(); ++i) {
        const double r = radii.at(i);
        const SideCircleState state{b, edges, r, sg, left};
        QList<Piece> ps = classify(state, 0.0, 2.0 * M_PI, 720);
        if (ps.size() > 1 && ps.first().state == ps.last().state) {   // 0° 에서 끊긴 조각 잇기
            ps.last().b += ps.first().b - ps.first().a;
            ps.removeFirst();
        }
        for (int k = 0; k < ps.size(); ++k) {
            if (ps.at(k).state == None || (ps.at(k).state == Hidden && !showHidden))
                continue;
            const bool vis = ps.at(k).state == Visible;
            if (ps.size() == 1) {
                (vis ? d.visibleCircles : d.hiddenCircles) << ProjCircle{c, r};
                continue;
            }
            const double span = ps.at(k).b - ps.at(k).a;
            if (span * r < 0.02)
                continue;                               // 판정 경계의 부스러기
            ProjEllipse el;
            el.c = c;
            el.major = u * (r * std::cos(ps.at(k).a)) + n * (r * std::sin(ps.at(k).a));
            el.t1 = span;
            el.full = false;
            (vis ? d.visibleEllipses : d.hiddenEllipses) << el;
        }
    }

    // ② 윤곽 K: 그 자리에 깎인 벽이 있는 구간만
    for (int i = 0; i < b.keeps.size(); ++i) {
        const ExtrudeInfo &ki = b.keeps.at(i);
        for (int g = 0; g < ki.rings.size(); ++g) {
            const QList<Prim> prims = primitives(ki.rings.at(g));
            for (int p = 0; p < prims.size(); ++p) {
                const Prim &pr = prims.at(p);
                const SideWallState state{b, ki, pr, left};
                const int samples = std::clamp(int(pr.length() / 0.25), 16, 400);
                const QList<Piece> ps = classify(state, 0.0, 1.0, samples);
                for (int k = 0; k < ps.size(); ++k) {
                    const double du = ps.at(k).b - ps.at(k).a;
                    if (ps.at(k).state == None || (ps.at(k).state == Hidden && !showHidden) || du * pr.length() < 0.02)
                        continue;
                    const bool vis = ps.at(k).state == Visible;
                    if (!pr.arc) {
                        const QPointF qa = pr.at(ps.at(k).a), qb = pr.at(ps.at(k).b);
                        ProjTaggedLine tl;
                        tl.line = QLineF(c + u * (sg * qa.y()) + n * qa.x(), c + u * (sg * qb.y()) + n * qb.x());
                        tl.extrudeId = ki.uuid;
                        (vis ? d.visibleTagged : d.hiddenTagged) << tl;
                        continue;
                    }
                    // (y, z) 각 θ → 뷰 (가로 sg·z, 세로 y): 좌측면도는 방향이 뒤집히므로 끝에서 시작
                    const QPointF qa = pr.at(ps.at(k).a) - pr.c, qb = pr.at(ps.at(k).b) - pr.c;
                    const bool ccw = (pr.span > 0.0) != left;
                    const QPointF s0 = ccw ? qa : qb;
                    ProjEllipse el;
                    el.c = c + u * (sg * pr.c.y()) + n * pr.c.x();
                    el.major = u * (sg * s0.y()) + n * s0.x();
                    el.t1 = std::fabs(pr.span) * du;
                    el.full = el.t1 > 2.0 * M_PI - 1e-6;
                    el.extrudeId = ki.uuid;
                    (vis ? d.visibleEllipses : d.hiddenEllipses) << el;
                }
            }
        }
    }
}

// ── 평면도·보조 투상도 (축과 수직으로 봄): 뷰 가로 = x, 세로 = e 방향 ──
// 숨은선에서 보이는 선과 겹치는 구간을 뺌 (제도 규칙: 겹치면 외형선이 우선)
void dropHiddenUnderVisible(ProjDrawing &d)
{
    const double near = 0.03;
    QList<QLineF> out;
    for (int i = 0; i < d.hidden.size(); ++i) {
        const QLineF h = d.hidden.at(i);
        const double l = h.length();
        if (l < 1e-6)
            continue;
        const QPointF dir = (h.p2() - h.p1()) / l;
        QList<QPair<double, double>> cover;             // 가려지는 구간 (h 시작점에서의 거리)
        for (int k = 0; k < d.visible.size(); ++k) {
            const QPointF a = d.visible.at(k).p1() - h.p1(), c = d.visible.at(k).p2() - h.p1();
            double ta = QPointF::dotProduct(a, dir), tc = QPointF::dotProduct(c, dir);
            double da = a.x() * dir.y() - a.y() * dir.x(), dc = c.x() * dir.y() - c.y() * dir.x();
            if (ta > tc) {
                std::swap(ta, tc);
                std::swap(da, dc);
            }
            const double t0 = std::max(0.0, ta), t1 = std::min(l, tc);
            if (t1 - t0 < 1e-6)
                continue;
            // 겹치는 구간의 두 끝에서 모두 가까워야 같은 선
            const double w = tc - ta;
            if (std::fabs(da + (dc - da) * (t0 - ta) / w) < near && std::fabs(da + (dc - da) * (t1 - ta) / w) < near)
                cover << qMakePair(t0, t1);
        }
        std::sort(cover.begin(), cover.end());
        double at = 0.0;
        for (int k = 0; k < cover.size(); ++k) {
            if (cover.at(k).first - at > near)
                out << QLineF(h.p1() + dir * at, h.p1() + dir * cover.at(k).first);
            at = std::max(at, cover.at(k).second);
        }
        if (cover.isEmpty())
            out << h;
        else if (l - at > near)
            out << QLineF(h.p1() + dir * at, h.p2());
    }
    d.hidden = out;
}

void topView(const Body &b, const QPointF &dn, const QPointF &e, const QPointF &base, const QPointF &u, const QPointF &n,
             ProjDrawing &d)
{
    QList<QLineF> vis, hid;                             // (x, s)
    // ① 원 모서리 → 세로선
    const QList<Edge> edges = circleEdges(b);
    for (int i = 0; i < edges.size(); ++i) {
        const Edge ed = edges.at(i);
        const TopCircleState state{b, ed, dn, e};
        // 위 반원·아래 반원 따로 (세로 위치가 한 방향으로만 가도록)
        for (int h = 0; h < 2; ++h) {
            const QList<Piece> ps = classify(state, h * M_PI, (h + 1) * M_PI, 180);
            for (int k = 0; k < ps.size(); ++k)
                putLine(ps.at(k).state, QPointF(ed.x, ed.r * std::cos(ps.at(k).a)), QPointF(ed.x, ed.r * std::cos(ps.at(k).b)), vis, hid);
        }
    }
    // ② 회전면의 옆 윤곽 (±R(x)) — 재료가 안쪽에 있는 바깥 면만 (구멍 면은 원래 숨은선 그대로)
    for (int i = 0; i < b.loops.size(); ++i) {
        const QPolygonF &p = b.loops.at(i).pts;
        for (int k = 0; k < p.size(); ++k) {
            const QPointF a = p.at(k), c = p.at((k + 1) % p.size());
            if (std::fabs(a.x() - c.x()) < 1e-6 || (a.y() < 1e-6 && c.y() < 1e-6))
                continue;
            for (int sgn = -1; sgn <= 1; sgn += 2) {
                const TopSilhouetteState state{b, a, c, dn, e, sgn};
                const QList<Piece> ps = classify(state, 0.0, 1.0, 64);
                for (int q = 0; q < ps.size(); ++q) {
                    const QPointF pa = a + (c - a) * ps.at(q).a, pb = a + (c - a) * ps.at(q).b;
                    putLine(ps.at(q).state, QPointF(pa.x(), sgn * pa.y()), QPointF(pb.x(), sgn * pb.y()), vis, hid);
                }
            }
        }
    }
    // ③ 깎인 벽: 모난 꼭짓점·옆 윤곽 꼭짓점의 축 방향 선 + 벽이 끝나는 곡선 (경사면과 만나는 선)
    for (int i = 0; i < b.keeps.size(); ++i) {
        const ExtrudeInfo &ki = b.keeps.at(i);
        for (int g = 0; g < ki.rings.size(); ++g) {
            const QPolygonF &p = ki.rings.at(g);
            const int m = p.size();
            for (int k = 0; k < m; ++k) {
                const QPointF v = p.at(k), d1 = v - p.at((k + m - 1) % m), d2 = p.at((k + 1) % m) - v;
                if (len(d1) < 1e-9 || len(d2) < 1e-9)
                    continue;
                const bool sharp = dot(d1, d2) / (len(d1) * len(d2)) < std::cos(qDegreesToRadians(15.0));
                const bool ext = dot(d1, e) * dot(d2, e) <= 0.0 && std::fabs(dot(d1, e)) > 1e-9;   // 옆 윤곽(극값)
                if (!sharp && !ext)
                    continue;
                QPointF nb = QPointF(-d1.y(), d1.x()) / len(d1) + QPointF(-d2.y(), d2.x()) / len(d2);
                if (len(nb) < 1e-9)
                    continue;
                nb /= len(nb);
                const TopWallEdgeState state{b, v, nb, dn};
                const QList<Piece> ps = classify(state, ki.x0, ki.x1, 128);
                const double s = dot(v, e);
                for (int q = 0; q < ps.size(); ++q)
                    putLine(ps.at(q).state, QPointF(ps.at(q).a, s), QPointF(ps.at(q).b, s), vis, hid);
            }
            // 벽 끝 곡선: 변을 0.25 mm 이하로 나눠, 재료 구간의 끝 x 를 따라감
            QHash<int, QPolygonF> run;                  // 끝 번호 × 상태 → 이어지는 꺾은선
            for (int k = 0; k < m; ++k) {
                const QPointF a = p.at(k), c = p.at((k + 1) % m), dd = c - a;
                const double l = len(dd);
                if (l < 1e-9)
                    continue;
                const QPointF in = QPointF(-dd.y(), dd.x()) / l;
                const int cuts = std::max(1, int(std::ceil(l / 0.25)));
                QList<double> xs0 = wallEnds(b, ki, a + in * kNudge);
                for (int s = 0; s < cuts; ++s) {
                    const double ta = double(s) / cuts, tb = double(s + 1) / cuts;
                    const QList<double> xs1 = wallEnds(b, ki, a + dd * tb + in * kNudge);
                    if (xs0.size() == xs1.size()) {
                        for (int q = 0; q < xs0.size(); ++q) {
                            const double tm = (ta + tb) * 0.5, xm = (xs0.at(q) + xs1.at(q)) * 0.5;
                            const double inX = xm + ((q % 2) ? -2.0 * kNudge : 2.0 * kNudge);   // 벽 쪽으로 살짝
                            const bool blk = b.blocked(inX, a + dd * tm - in * kNudge, dn) &&
                                             b.blocked(xm + ((q % 2) ? kNudge : -kNudge) * 2.0, a + dd * tm + in * kNudge, dn);
                            const int st = b.seen(xm, a + dd * tm - in * kNudge, false, blk ? Hidden : Visible);
                            if (st == None) {           // 판 속에 묻힌 자리
                                flushRun(run, q * 4 + Visible, vis, hid);
                                flushRun(run, q * 4 + Hidden, vis, hid);
                                continue;
                            }
                            const QPointF pa(xs0.at(q), dot(a + dd * ta, e)), pb(xs1.at(q), dot(a + dd * tb, e));
                            const int key = q * 4 + st;
                            flushRun(run, q * 4 + (st == Visible ? Hidden : Visible), vis, hid);
                            QPolygonF &poly = run[key];
                            const bool turn = poly.size() >= 2 && (poly.last().y() - poly.at(poly.size() - 2).y()) *
                                                                          (pb.y() - pa.y()) < 0.0;
                            if (!poly.isEmpty() && (len(poly.last() - pa) > 0.05 || turn))
                                flushRun(run, key, vis, hid);
                            QPolygonF &cur = run[key];
                            if (cur.isEmpty())
                                cur << pa;
                            cur << pb;
                        }
                    } else {
                        flushAll(run, vis, hid);
                    }
                    xs0 = xs1;
                }
            }
            flushAll(run, vis, hid);
        }
    }
    // 회전체 실선은 모두 바꾸고, 숨은선(구멍)은 두고 더함 — 겹친 숨은선은 dropHiddenUnderVisible 이 뺌
    d.visible.clear();
    for (int i = 0; i < vis.size(); ++i)
        d.visible << QLineF(base + u * vis.at(i).x1() + n * vis.at(i).y1(), base + u * vis.at(i).x2() + n * vis.at(i).y2());
    for (int i = 0; i < hid.size(); ++i)
        d.hidden << QLineF(base + u * hid.at(i).x1() + n * hid.at(i).y1(), base + u * hid.at(i).x2() + n * hid.at(i).y2());
}

// 단면(z = 0)에서 깎이는 사각들: (x, y) 로컬
QList<QRectF> frontRects(const QList<ExtrudeInfo> &keeps, const QList<RevolveLoop> &loops)
{
    QList<QRectF> out;
    const double R = maxRadius(loops) + 1.0;
    double xmin = 1e300, xmax = -1e300;
    for (int l = 0; l < loops.size(); ++l)
        for (int v = 0; v < loops.at(l).pts.size(); ++v) {
            xmin = std::min(xmin, loops.at(l).pts.at(v).x());
            xmax = std::max(xmax, loops.at(l).pts.at(v).x());
        }
    for (int i = 0; i < keeps.size(); ++i) {
        // 부품 끝에 닿는 쪽은 조금 내밀어 끝면에 실금 같은 선이 남지 않게
        const double kx0 = keeps.at(i).x0 - (keeps.at(i).x0 < xmin + 1e-6 ? 0.01 : 0.0);
        const double kx1 = keeps.at(i).x1 + (keeps.at(i).x1 > xmax - 1e-6 ? 0.01 : 0.0);
        QList<double> ys;
        crossings(keeps.at(i).rings, QPointF(0.0, 0.0), QPointF(1.0, 0.0), ys);
        ys << -R << R;
        std::sort(ys.begin(), ys.end());
        for (int k = 0; k + 1 < ys.size(); ++k) {
            const double a = std::max(-R, ys.at(k)), c = std::min(R, ys.at(k + 1));
            if (c - a < 1e-6 || inRings(keeps.at(i).rings, QPointF((a + c) * 0.5, 0.0)))
                continue;
            const QRectF rc(kx0, a, kx1 - kx0, c - a);
            // 단면 재료와 0.02 넘게 겹칠 때만 (호를 나눈 오차로 생기는 실금은 무시)
            bool hit = false;
            for (int s = -1; s <= 1 && !hit; s += 2)
                for (int l = 0; l < loops.size() && !hit; ++l) {
                    if (loops.at(l).hole)
                        continue;
                    QPainterPath sec, rp;
                    QPolygonF pg;
                    for (int v = 0; v < loops.at(l).pts.size(); ++v)
                        pg << QPointF(loops.at(l).pts.at(v).x(), s * loops.at(l).pts.at(v).y());
                    sec.addPolygon(pg);
                    sec.closeSubpath();
                    rp.addRect(rc);
                    const QRectF ov = sec.intersected(rp).boundingRect();
                    hit = ov.width() > 0.02 && ov.height() > 0.02;
                }
            if (hit)
                out << rc;
        }
    }
    return out;
}
} // namespace

// ─────────────────────────────────────────────────────────────────────────────
QList<QPair<double, double>> OutlineKeep::materialAt(const QList<RevolveLoop> &loops, double r)
{
    QList<double> xs;
    for (int i = 0; i < loops.size(); ++i) {
        const QPolygonF &p = loops.at(i).pts;
        for (int k = 0; k < p.size(); ++k) {
            const QPointF a = p.at(k), b = p.at((k + 1) % p.size());
            if ((a.y() > r) != (b.y() > r))
                xs << a.x() + (r - a.y()) * (b.x() - a.x()) / (b.y() - a.y());
        }
    }
    std::sort(xs.begin(), xs.end());
    QList<Range> out;
    for (int i = 0; i + 1 < xs.size(); i += 2)
        if (xs.at(i + 1) - xs.at(i) > 1e-9)
            out << Range(xs.at(i), xs.at(i + 1));
    return out;
}

QList<QPair<double, double>> OutlineKeep::radiiAt(const QList<RevolveLoop> &loops, double x)
{
    QList<double> rs;
    for (int i = 0; i < loops.size(); ++i) {
        const QPolygonF &p = loops.at(i).pts;
        for (int k = 0; k < p.size(); ++k) {
            const QPointF a = p.at(k), b = p.at((k + 1) % p.size());
            if ((a.x() > x) != (b.x() > x))
                rs << a.y() + (x - a.x()) * (b.y() - a.y()) / (b.x() - a.x());
        }
    }
    std::sort(rs.begin(), rs.end());
    QList<Range> out;
    for (int i = 0; i + 1 < rs.size(); i += 2)
        if (rs.at(i + 1) - rs.at(i) > 1e-9)
            out << Range(rs.at(i), rs.at(i + 1));
    return out;
}

QPolygonF OutlineKeep::simplified(const QPolygonF &ring, double tol)
{
    if (ring.size() < 8)
        return ring;
    // 가장 먼 두 꼭짓점에서 둘로 나눠 줄임 (닫힌 고리)
    int far = 0;
    for (int i = 1; i < ring.size(); ++i)
        if (len(ring.at(i) - ring.at(0)) > len(ring.at(far) - ring.at(0)))
            far = i;
    QPolygonF p = ring;
    p << ring.first();
    QList<int> keep;
    keep << 0;
    thin(p, 0, far, tol, keep);
    keep << far;
    thin(p, far, p.size() - 1, tol, keep);
    QPolygonF out;
    for (int i = 0; i < keep.size(); ++i)
        out << p.at(keep.at(i));
    return out.size() >= 3 ? out : ring;
}

namespace {
// 점 → 비교용 글자 (0.0001 단위)
QString pointKey(const QPointF &p)
{
    return QString::number(qRound64(p.x() * 1e4)) + QLatin1Char(',') + QString::number(qRound64(p.y() * 1e4));
}
} // namespace

namespace {
struct SrcArc {
    QPointF c;
    double r;
};

// 고른 선들의 원·호 (고리를 원래 곡선대로 곱게 되돌릴 때)
QList<SrcArc> sourceArcs(const QList<CadItem *> &items)
{
    QList<SrcArc> out;
    for (int i = 0; i < items.size(); ++i) {
        const MyEntity *en = items.at(i)->getEntityData();
        const QTransform t = items.at(i)->sceneTransform();
        if (en && en->type() == EntityType::Circle) {
            const MyCircle *c = static_cast<const MyCircle *>(en);
            out << SrcArc{t.map(QPointF(c->center.x, c->center.y)), c->radius};
        } else if (en && en->type() == EntityType::Arc) {
            const MyArc *a = static_cast<const MyArc *>(en);
            out << SrcArc{t.map(QPointF(a->center.x, a->center.y)), a->radius};
        }
    }
    return out;
}

// 경계 찾기는 원을 5° 로 나누므로(Ø70 이면 0.03 mm 어긋남), 원·호 위의 변을 어긋남 0.005 mm 이내로 다시 나눔
QPolygonF refined(const QPolygonF &ring, const QList<SrcArc> &arcs)
{
    QPolygonF out;
    const int n = ring.size();
    QList<int> on;                                      // 변마다 놓인 원 번호 (없으면 −1)
    for (int k = 0; k < n; ++k) {
        const QPointF a = ring.at(k), b = ring.at((k + 1) % n), m = (a + b) * 0.5;
        int hit = -1;
        for (int i = 0; i < arcs.size() && hit < 0; ++i) {
            const double r = arcs.at(i).r, h = len(b - a) * 0.5;
            if (r < 1e-6 || h > r * std::sin(qDegreesToRadians(2.6)) || std::fabs(len(a - arcs.at(i).c) - r) > 5e-3 ||
                std::fabs(len(b - arcs.at(i).c) - r) > 5e-3)
                continue;
            if (std::fabs(len(m - arcs.at(i).c) - std::sqrt(r * r - h * h)) < 5e-3)
                hit = i;
        }
        on << hit;
    }
    for (int k = 0; k < n; ++k) {
        const int cur = on.at(k), before = on.at((k + n - 1) % n);
        QPointF a = ring.at(k);
        if (cur >= 0 && cur == before) {                // 같은 원의 가운데 점은 원 위로 정확히
            const QPointF d = a - arcs.at(cur).c;
            a = arcs.at(cur).c + d * (arcs.at(cur).r / len(d));
        }
        out << a;
        if (cur < 0)
            continue;
        const SrcArc &s = arcs.at(cur);
        const QPointF p = ring.at(k) - s.c, q = ring.at((k + 1) % n) - s.c;
        const double t0 = std::atan2(p.y(), p.x()), span = std::atan2(cross(p, q), dot(p, q));
        const double step = 2.0 * std::acos(std::max(0.0, 1.0 - 0.005 / std::max(s.r, 0.01)));
        const int cuts = std::clamp(int(std::ceil(std::fabs(span) / step)), 1, 16);
        for (int c = 1; c < cuts; ++c)
            out << s.c + QPointF(std::cos(t0 + span * c / cuts), std::sin(t0 + span * c / cuts)) * s.r;
    }
    return out;
}
} // namespace

namespace {
// 같은 자리에 겹친 같은 모양인가 (사용자가 투상 원 위에 같은 원을 또 그린 경우)
bool sameShape(const CadItem *a, const CadItem *b)
{
    if (!a->getEntityData() || !b->getEntityData() || a->getEntityData()->type() != b->getEntityData()->type())
        return false;
    const QRectF p = a->sceneTransform().map(a->geometryPath()).boundingRect();
    const QRectF q = b->sceneTransform().map(b->geometryPath()).boundingRect();
    return std::fabs(p.left() - q.left()) < 2e-3 && std::fabs(p.top() - q.top()) < 2e-3 &&
           std::fabs(p.right() - q.right()) < 2e-3 && std::fabs(p.bottom() - q.bottom()) < 2e-3;
}
} // namespace

QPainterPath OutlineKeep::outline(const QList<CadItem *> &itemsIn, const QSet<CadItem *> &picked)
{
    QPainterPath out;
    QList<CadItem *> items;
    QRectF box;
    for (int i = 0; i < itemsIn.size(); ++i) {
        CadItem *ci = itemsIn.at(i);
        // 투상도 선(Ø79 원 등)·부품 원본 선은 사용자가 그린 윤곽이 아님 — 클릭해서 고른 투상 선만 예외
        if (!ci || dynamic_cast<HatchItem *>(ci) || !ci->data(MECH_DATA_PART_ID).toString().isEmpty())
            continue;
        if (!ci->data(MECH_VIEW_ID).toString().isEmpty()) {
            bool use = picked.contains(ci);
            // 겹친 같은 선이 둘이면 바깥 변을 두 번 세어 테두리가 끊기므로 하나만
            for (int k = 0; k < itemsIn.size() && use; ++k)
                if (itemsIn.at(k) && itemsIn.at(k)->data(MECH_VIEW_ID).toString().isEmpty())
                    use = !sameShape(ci, itemsIn.at(k));
            if (!use)
                continue;
        }
        items << ci;
        box = box.isNull() ? ci->sceneBoundingRect() : box.united(ci->sceneBoundingRect());
    }
    if (items.isEmpty())
        return out;
    const QPainterPath faces = AdvancedBoundaryFinder::findBoundaryPathInRect(items, box.adjusted(-5.0, -5.0, 5.0, 5.0));
    const QList<QPolygonF> polys = faces.toSubpathPolygons();
    // 작은 공간들의 변 중 두 공간이 함께 쓰는 변은 안쪽 → 한 번만 나온 변이 바깥 테두리
    QHash<QString, int> count;
    QList<QLineF> segs;
    QStringList keys;
    for (int i = 1; i < polys.size(); ++i) {            // 0 = 찾기 사각
        const QPolygonF &p = polys.at(i);
        for (int k = 0; k + 1 < p.size(); ++k) {
            const QString a = pointKey(p.at(k)), b = pointKey(p.at(k + 1));
            if (a == b)
                continue;
            const QString id = a < b ? a + QLatin1Char('|') + b : b + QLatin1Char('|') + a;
            ++count[id];
            segs << QLineF(p.at(k), p.at(k + 1));
            keys << id;
        }
    }
    QHash<QString, QList<int>> from;                    // 점 → 그 점에 닿은 바깥 변
    QList<int> border;
    for (int i = 0; i < segs.size(); ++i)
        if (count.value(keys.at(i)) == 1) {
            border << i;
            from[pointKey(segs.at(i).p1())] << i;
            from[pointKey(segs.at(i).p2())] << i;
        }
    QSet<int> used;
    QList<QPolygonF> loops;
    for (int s = 0; s < border.size(); ++s) {
        if (used.contains(border.at(s)))
            continue;
        QPolygonF ring;
        int cur = border.at(s);
        QPointF at = segs.at(cur).p1();
        const QString home = pointKey(at);
        bool closed = false;
        while (cur >= 0) {
            used.insert(cur);
            ring << at;
            at = pointKey(segs.at(cur).p1()) == pointKey(at) ? segs.at(cur).p2() : segs.at(cur).p1();
            if (pointKey(at) == home) {
                closed = true;
                break;
            }
            const QList<int> cand = from.value(pointKey(at));
            cur = -1;
            for (int c = 0; c < cand.size() && cur < 0; ++c)
                if (!used.contains(cand.at(c)))
                    cur = cand.at(c);
        }
        if (closed && ring.size() >= 3 && std::fabs(ringArea(ring)) > 1e-6)
            loops << ring;
    }
    // 다른 고리 안에 든 고리(안쪽 구멍)는 버리고 바깥 테두리만
    out.setFillRule(Qt::OddEvenFill);
    const QList<SrcArc> arcs = sourceArcs(items);
    for (int i = 0; i < loops.size(); ++i) {
        bool inner = false;
        for (int k = 0; k < loops.size() && !inner; ++k)
            inner = k != i && std::fabs(ringArea(loops.at(k))) > std::fabs(ringArea(loops.at(i))) &&
                    inRings(QList<QPolygonF>{loops.at(k)}, (loops.at(i).at(0) + loops.at(i).at(1)) * 0.5);
        if (inner)
            continue;
        QPolygonF ring = refined(loops.at(i), arcs);
        ring << ring.first();
        out.addPolygon(ring);
    }
    return out;
}

namespace {
// 스케치 선 표시: 종류 + 경계 사각 (파일에 객체 id 가 남지 않으므로 모양으로 찾음)
bool sketchKey(const QGraphicsItem *gi, QJsonArray &out)
{
    const CadItem *ci = dynamic_cast<const CadItem *>(gi);
    if (!ci || !ci->getEntityData() || dynamic_cast<const HatchItem *>(ci) || !gi->data(MECH_VIEW_ID).toString().isEmpty() ||
        !gi->data(MECH_DATA_PART_ID).toString().isEmpty())
        return false;
    // 굵기에 따라 달라지지 않게 모양(geometryPath)의 사각을 씀
    const QRectF r = ci->sceneTransform().map(ci->geometryPath()).boundingRect();
    // 블록은 예전 도면에 선(0)으로 적혀 있으므로 같은 번호로 적어 옛 기록과 맞춘다
    const EntityType kind = ci->getEntityData()->type();
    out = QJsonArray{int(kind == EntityType::Block ? EntityType::Line : kind), r.x(), r.y(), r.width(), r.height()};
    return true;
}
} // namespace

QString OutlineKeep::sketchJson(const QList<CadItem *> &items)
{
    QJsonArray all;
    for (int i = 0; i < items.size(); ++i) {
        QJsonArray k;
        if (sketchKey(items.at(i), k))
            all.append(k);
    }
    return QString::fromUtf8(QJsonDocument(all).toJson(QJsonDocument::Compact));
}

QSet<QGraphicsItem *> OutlineKeep::sketchItems(const QList<QGraphicsItem *> &all, const QString &json)
{
    QSet<QGraphicsItem *> out;
    const QJsonArray want = QJsonDocument::fromJson(json.toUtf8()).array();
    if (want.isEmpty())
        return out;
    for (int i = 0; i < all.size(); ++i) {
        QJsonArray k;
        if (!sketchKey(all.at(i), k))
            continue;
        for (int w = 0; w < want.size(); ++w) {
            const QJsonArray v = want.at(w).toArray();
            bool same = v.size() == 5 && v.at(0).toInt() == k.at(0).toInt();
            for (int c = 1; c < 5 && same; ++c)
                same = std::fabs(v.at(c).toDouble() - k.at(c).toDouble()) < 2e-3;
            if (same) {
                out.insert(all.at(i));
                break;
            }
        }
    }
    return out;
}

QList<ExtrudeInfo> OutlineKeep::of(MyGraphicsScene *scene, const QString &host)
{
    QList<ExtrudeInfo> out;
    if (!scene)
        return out;
    const QList<QString> ids = ExtrudeFeature::attachedTo(scene, host);
    for (int i = 0; i < ids.size(); ++i) {
        // 표시부터 봄 (다른 돌출까지 해석하면 느림)
        if (!scene->symbolRegistry()->symbolInfo(ids.at(i)).props.value(QStringLiteral("KeepInside")).toBool())
            continue;
        ExtrudeInfo ei;
        if (ExtrudeFeature::resolve(scene, ids.at(i), ei))
            out << ei;
    }
    return out;
}

void OutlineKeep::applyView(MyGraphicsScene *scene, const QString &host, int kind, double param,
                            const QList<RevolveLoop> &loops, const QPointF &a0, double angleDeg, bool showHidden,
                            ProjDrawing &d, bool noChamfer)
{
    if (kind == ProjectionView::Front)
        return;                                         // 정면 단면은 frontCut 으로 따로
    const Body b{loops, of(scene, host)};
    if (b.keeps.isEmpty() || loops.isEmpty())
        return;
    const double ang = qDegreesToRadians(angleDeg);
    const QPointF u(std::cos(ang), std::sin(ang)), n(-std::sin(ang), std::cos(ang));
    if (kind == ProjectionView::Left || kind == ProjectionView::Right) {
        sideView(b, kind, a0 + u * param, u, n, showHidden, d, noChamfer);
        return;
    }
    QPointF dn(1.0, 0.0), e(0.0, -1.0);                 // 평면도: 위(+y)에서 봄, 뷰 위쪽 = 뒤(−z)
    if (ProjectionView::isRevFaceKind(kind)) {
        const double ph = qDegreesToRadians(ProjectionView::revFaceAngle(kind));
        dn = QPointF(std::cos(ph), std::sin(ph));
        e = QPointF(std::sin(ph), -std::cos(ph));
    }
    topView(b, dn, e, a0 + n * param, u, n, d);
    if (showHidden)
        dropHiddenUnderVisible(d);
    else
        d.hidden.clear();
}

QList<ProjectionView::SideViewInfo> OutlineKeep::sideViews(MyGraphicsScene *scene, const QString &host)
{
    return ProjectionView::sideViews(scene, host) + PartPlacement::mergedSideViews(scene, host);
}

bool OutlineKeep::mergedView(MyGraphicsScene *scene, const QString &host, int kind, const QPointF &base, bool mirrored,
                             const Probe &probe, bool showHidden, ProjDrawing &d)
{
    QList<RevolveLoop> loops;
    QPointF a0;
    double ang = 0.0;
    QString name;
    const QList<ExtrudeInfo> keeps = of(scene, host);
    if (keeps.isEmpty() || !MechModel3D::revolveSection(scene, host, loops, a0, ang, name) || loops.isEmpty())
        return false;
    const Body b{loops, keeps, &probe};
    // 원점에 그린 뒤 뒤집고 옮김
    const QPointF o(0.0, 0.0), u(1.0, 0.0), n(0.0, 1.0);
    ProjDrawing r;
    if (kind == ProjectionView::Top) {
        r.hidden = ProjectionView::build(loops, kind, o, 0.0, 0.0, true).hidden;   // 속 구멍 숨은선
        topView(b, QPointF(1.0, 0.0), QPointF(0.0, -1.0), o, u, n, r);
        dropHiddenUnderVisible(r);
    } else {
        sideView(b, kind, o, u, n, showHidden, r, true);   // 합친 회전체는 모따기 원을 그리지 않음
    }
    const double m = mirrored ? -1.0 : 1.0;
    QList<QLineF> *ls[2] = {&r.visible, &r.hidden};
    QList<ProjTaggedLine> *ts[2] = {&r.visibleTagged, &r.hiddenTagged};
    QList<ProjCircle> *cs[2] = {&r.visibleCircles, &r.hiddenCircles};
    QList<ProjEllipse> *es[2] = {&r.visibleEllipses, &r.hiddenEllipses};
    for (int l = 0; l < 2; ++l) {
        for (int i = 0; i < ls[l]->size(); ++i) {
            const QLineF q = ls[l]->at(i);
            (*ls[l])[i] = QLineF(base + QPointF(m * q.x1(), q.y1()), base + QPointF(m * q.x2(), q.y2()));
        }
        for (int i = 0; i < ts[l]->size(); ++i) {
            const QLineF q = ts[l]->at(i).line;
            (*ts[l])[i].line = QLineF(base + QPointF(m * q.x1(), q.y1()), base + QPointF(m * q.x2(), q.y2()));
        }
        for (int i = 0; i < cs[l]->size(); ++i)
            (*cs[l])[i].c = base + QPointF(m * cs[l]->at(i).c.x(), cs[l]->at(i).c.y());
        for (int i = 0; i < es[l]->size(); ++i) {
            ProjEllipse &e = (*es[l])[i];
            if (mirrored) {                             // 뒤집으면 도는 방향이 바뀌므로 끝점에서 시작
                const double c = std::cos(e.t1), s = std::sin(e.t1);
                e.major = QPointF(-(e.major.x() * c - e.major.y() * s), e.major.x() * s + e.major.y() * c);
            }
            e.c = base + QPointF(m * e.c.x(), e.c.y());
        }
    }
    if (!showHidden) {
        r.hidden.clear();
        r.hiddenTagged.clear();
        r.hiddenCircles.clear();
        r.hiddenEllipses.clear();
    }
    d = r;
    return true;
}

namespace {
// 정면 단면에서 깎이는 사각들 (로컬 x, y): 윤곽 남기기 + 합친 판의 투상도에서 판 파내기 (2026-12-27)
QList<QRectF> sectionCuts(MyGraphicsScene *scene, const QString &host, const QList<ExtrudeInfo> &keeps,
                          const QList<RevolveLoop> &loops)
{
    return frontRects(keeps, loops) + PartPlacement::mergedCutRects(scene, host);
}

QPainterPath touchingPieces(const QPainterPath &sec, const QPainterPath &add);   // 단면에 닿은 돌기 조각 (아래)
} // namespace

QPainterPath OutlineKeep::frontCut(MyGraphicsScene *scene, const QString &host)
{
    QPainterPath out;
    const QList<ExtrudeInfo> keeps = of(scene, host);
    if (keeps.isEmpty() && !PartPlacement::hasMergedCut(scene, host))
        return out;
    QList<RevolveLoop> loops;
    QPointF a0;
    double ang = 0.0;
    QString name;
    if (!MechModel3D::revolveSection(scene, host, loops, a0, ang, name))
        return out;
    const QList<QRectF> rc = sectionCuts(scene, host, keeps, loops);
    const double rad = qDegreesToRadians(ang);
    const QPointF u(std::cos(rad), std::sin(rad)), n(-std::sin(rad), std::cos(rad));
    for (int i = 0; i < rc.size(); ++i) {
        // 끝면이 딱 맞닿는 곳에 실금이 남지 않게 축 방향으로 아주 조금 넓힘 (부품 끝일 때만 의미가 있음)
        QPolygonF q;
        q << a0 + u * rc.at(i).left() + n * rc.at(i).top() << a0 + u * rc.at(i).right() + n * rc.at(i).top()
          << a0 + u * rc.at(i).right() + n * rc.at(i).bottom() << a0 + u * rc.at(i).left() + n * rc.at(i).bottom();
        q << q.first();
        QPainterPath one;
        one.addPolygon(q);
        out = out.isEmpty() ? one : out.united(one);
    }
    return out;
}

QList<RevolveLoop> OutlineKeep::clipLoops(MyGraphicsScene *scene, const QString &host, const QList<RevolveLoop> &loops,
                                          double toward)
{
    const QList<QRectF> rc = sectionCuts(scene, host, of(scene, host), loops);
    const QPainterPath boss = PartPlacement::mergedBossArea(scene, host);
    if (rc.isEmpty() && boss.isEmpty())
        return loops;
    QPainterPath sec;
    sec.setFillRule(Qt::OddEvenFill);
    for (int i = 0; i < loops.size(); ++i) {
        QPolygonF p = loops.at(i).pts;
        p << p.first();
        sec.addPolygon(p);
    }
    for (int i = 0; i < rc.size(); ++i) {
        // 단면 고리는 r ≥ 0 이므로 그릴 쪽(위/아래)의 y 를 r 로
        const double a = toward * rc.at(i).top(), b = toward * rc.at(i).bottom();
        QPainterPath one;
        one.addRect(QRectF(QPointF(rc.at(i).left(), std::min(a, b)), QPointF(rc.at(i).right(), std::max(a, b))));
        sec = sec.subtracted(one);
    }
    // 이쪽 반쪽에 붙은 돌기는 더함 (도면 → 로컬, 그릴 쪽이 r > 0, 2026-12-28)
    if (!boss.isEmpty()) {
        QList<RevolveLoop> all;
        QPointF a0;
        double ang = 0.0;
        QString name;
        if (MechModel3D::revolveSection(scene, host, all, a0, ang, name)) {
            QTransform toLocal;
            if (toward < 0.0)
                toLocal.scale(1.0, -1.0);
            toLocal.rotate(-ang);
            toLocal.translate(-a0.x(), -a0.y());
            QPainterPath upper;
            const QPainterPath lb = toLocal.map(boss);
            const QRectF bb = lb.boundingRect();
            upper.addRect(QRectF(bb.left() - 1.0, 0.0, bb.width() + 2.0, std::max(0.0, bb.bottom()) + 1.0));
            const QPainterPath add = touchingPieces(sec, lb.intersected(upper));
            if (!add.isEmpty())
                sec = sec.united(add);
        }
    }
    QList<RevolveLoop> out;
    const QList<QPolygonF> polys = sec.toSubpathPolygons();
    for (int i = 0; i < polys.size(); ++i) {
        RevolveLoop l;
        l.pts = polys.at(i);
        while (l.pts.size() > 1 && len(l.pts.first() - l.pts.last()) < 1e-6)
            l.pts.removeLast();
        if (l.pts.size() >= 3 && std::fabs(ringArea(l.pts)) > 1e-6)
            out << l;
    }
    return out;
}

QList<QPolygonF> OutlineKeep::cutterRings(const ExtrudeInfo &keep, const QList<RevolveLoop> &loops)
{
    QList<QPolygonF> out;
    const double R = maxRadius(loops) + 2.0;            // 부품보다 크게 → 겉면에 껍질이 남지 않음
    QPolygonF disc;
    const int steps = 96;
    for (int i = 0; i < steps; ++i)
        disc << QPointF(std::cos(2.0 * M_PI * i / steps), std::sin(2.0 * M_PI * i / steps)) * R;
    bool inside = true;
    for (int r = 0; r < keep.rings.size() && inside; ++r)
        for (int k = 0; k < keep.rings.at(r).size() && inside; ++k)
            inside = len(keep.rings.at(r).at(k)) < R - 0.5;
    if (inside) {
        out << disc;                                    // 바깥 = 반시계, K = 시계 (구멍)
        for (int r = 0; r < keep.rings.size(); ++r) {
            QPolygonF k = keep.rings.at(r);
            if (ringArea(k) > 0.0)
                std::reverse(k.begin(), k.end());
            out << k;
        }
        return out;
    }
    // 윤곽이 원판 밖까지 나감 (네모 플랜지 등): 다각형 빼기
    QPainterPath a, b;
    a.setFillRule(Qt::OddEvenFill);
    b.setFillRule(Qt::OddEvenFill);
    disc << disc.first();
    a.addPolygon(disc);
    for (int r = 0; r < keep.rings.size(); ++r) {
        QPolygonF k = keep.rings.at(r);
        k << k.first();
        b.addPolygon(k);
    }
    const QList<QPolygonF> polys = a.subtracted(b).toSubpathPolygons();
    for (int i = 0; i < polys.size(); ++i) {
        QPolygonF p = polys.at(i);
        while (p.size() > 1 && len(p.first() - p.last()) < 1e-6)
            p.removeLast();
        if (p.size() < 3 || std::fabs(ringArea(p)) < 1e-4)
            continue;
        int depth = 0;
        for (int k = 0; k < polys.size(); ++k)
            if (k != i && std::fabs(ringArea(polys.at(k))) > std::fabs(ringArea(p)) &&
                inRings(QList<QPolygonF>{polys.at(k)}, (p.at(0) + p.at(1)) * 0.5))
                ++depth;
        if ((ringArea(p) > 0.0) == (depth % 2 == 1))
            std::reverse(p.begin(), p.end());
        out << p;
    }
    return out;
}

// ── 숨기기·옮기기·지우기 ──
namespace {
bool isKeep(const SymbolInfo &si)
{
    return si.type == QLatin1String("MechExtrude") && si.props.value(QStringLiteral("KeepInside")).toBool();
}

// 윤곽 기록이 있는 회전체들
QSet<QString> keepHosts(MyGraphicsScene *scene)
{
    QSet<QString> out;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it)
        if (isKeep(it.value()))
            out.insert(it.value().props.value(QStringLiteral("Host")).toString());
    // 합친 판의 투상도 파내기로 정면 단면이 깎이는 회전체도 (원래 단면 선을 숨김)
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it)
        if (it.value().type == QLatin1String("MechRevolve") && PartPlacement::hasMergedCut(scene, it.key()))
            out.insert(it.key());
    // 돌기가 정면 단면에 걸려 단면이 넓어지는 회전체도 (돌기 밑 경계선과 원래 해칭을 숨김, 2026-12-28)
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it)
        if (it.value().type == QLatin1String("MechRevolve") && !out.contains(it.key()) &&
            !PartPlacement::mergedBossArea(scene, it.key()).isEmpty())
            out.insert(it.key());
    return out;
}

// 회전체의 정면 뷰 ID (없으면 빔)
QString frontViewId(MyGraphicsScene *scene, const QString &host)
{
    if (!scene->symbolRegistry()->hasSymbol(host))
        return QString();
    const QJsonArray views = QJsonDocument::fromJson(
        scene->symbolRegistry()->symbolInfo(host).props.value(QStringLiteral("Views")).toString().toUtf8()).array();
    for (int i = 0; i < views.size(); ++i)
        if (views.at(i).toObject().value(QStringLiteral("kind")).toInt() == ProjectionView::Front)
            return views.at(i).toObject().value(QStringLiteral("id")).toString();
    return QString();
}

// 원래 단면(도면 좌표, 구멍 빼기 전)의 합친 모양
QPainterPath drawnSection(MyGraphicsScene *scene, const QString &host)
{
    QPainterPath out;
    QList<QPainterPath> paths;
    QPointF ref;
    if (!scene->symbolRegistry()->hasSymbol(host) ||
        scene->symbolRegistry()->symbolInfo(host).type != QLatin1String("MechRevolve") ||
        !RevolveProfile::partPaths(scene, host, paths, ref))
        return out;
    for (int i = 0; i < paths.size(); ++i)
        out = out.isEmpty() ? paths.at(i) : out.united(paths.at(i));
    return out;
}

// 점에서 (닫히지 않은) 선들까지 거리
double distToLines(const QList<QPolygonF> &lines, const QPointF &q)
{
    double best = 1e300;
    for (int g = 0; g < lines.size(); ++g)
        for (int k = 0; k + 1 < lines.at(g).size(); ++k) {
            const QPointF a = lines.at(g).at(k), d = lines.at(g).at(k + 1) - a;
            const double l2 = dot(d, d);
            const double t = l2 < 1e-18 ? 0.0 : std::clamp(dot(q - a, d) / l2, 0.0, 1.0);
            best = std::min(best, len(q - a - d * t));
        }
    return best;
}

// 단면 sec(로컬·도면 어느 좌표든 같은 좌표)에 닿은 돌기 조각만 — 반단면이면 그려진 쪽의 돌기만 남음
QPainterPath touchingPieces(const QPainterPath &sec, const QPainterPath &add)
{
    QPainterPath out;
    if (sec.isEmpty() || add.isEmpty())
        return out;
    const QList<QPolygonF> ps = add.toSubpathPolygons();
    for (int i = 0; i < ps.size(); ++i) {
        QPainterPath one;
        one.addPolygon(ps.at(i));
        one.closeSubpath();
        if (one.intersects(sec))
            out = out.isEmpty() ? one : out.united(one);
    }
    return out.isEmpty() ? out : out.intersected(add);  // 고리 속 빈 곳은 그대로 빔
}

// 정면 단면 = 원래 단면 − 깎인 자리 + 붙은 돌기. 바뀐 것이 없으면 빈 경로
QPainterPath changedSection(MyGraphicsScene *scene, const QString &host, const QPainterPath &sec, bool &cutAny)
{
    const QPainterPath cut = OutlineKeep::frontCut(scene, host);
    const QPainterPath add = touchingPieces(sec, PartPlacement::mergedBossArea(scene, host));
    cutAny = !cut.isEmpty();
    if (sec.isEmpty() || (cut.isEmpty() && add.isEmpty()))
        return QPainterPath();
    QPainterPath area = cut.isEmpty() ? sec : sec.subtracted(cut);
    if (!add.isEmpty())
        area = area.united(add);
    area.setFillRule(Qt::OddEvenFill);
    return area;
}

// 바뀐 정면 단면 때문에 숨길 원래 단면 선·해칭. shown = 단면 선 중 그대로 보이는 것
//   깎인 단면: 원래 단면 전부. 돌기만 붙은 단면: 해칭과, 돌기 밑에 묻혀 사라지는 선만 (나머지는 계속 고칠 수 있게)
void sectionItems(MyGraphicsScene *scene, const QString &host, const QList<QGraphicsItem *> &all, QSet<QGraphicsItem *> &out,
                  QList<QPainterPath> *shown = nullptr)
{
    const QPainterPath sec = drawnSection(scene, host);
    bool cutAny = false;
    const QPainterPath area = changedSection(scene, host, sec, cutAny);
    if (area.isEmpty())
        return;
    const QRectF box = sec.boundingRect().adjusted(-1.0, -1.0, 1.0, 1.0);
    QList<QPolygonF> rings = sec.toSubpathPolygons();
    for (int i = 0; i < rings.size(); ++i)
        while (rings.at(i).size() > 1 && len(rings.at(i).first() - rings.at(i).last()) < 1e-9)
            rings[i].removeLast();
    for (int i = 0; i < all.size(); ++i) {
        const CadItem *ci = dynamic_cast<const CadItem *>(all.at(i));
        if (!ci || !ci->data(MECH_VIEW_ID).toString().isEmpty())
            continue;
        if (dynamic_cast<const HatchItem *>(ci)) {
            if (ci->data(MECH_DATA_PART_ID).toString() == host)
                out.insert(all.at(i));
            continue;
        }
        if (!ci->getEntityData() || !ci->data(MECH_DATA_PART_ID).toString().isEmpty())
            continue;
        const QPainterPath p = ci->sceneTransform().map(ci->geometryPath());
        if (!box.contains(p.boundingRect().center()))
            continue;
        // 선 위 표본의 절반 이상이 단면 경계 위면 단면 선
        int hit = 0;
        for (int k = 0; k < 24; ++k)
            hit += distToRings(rings, p.pointAtPercent((k + 0.5) / 24.0)) < 0.02 ? 1 : 0;
        if (hit * 2 < 24)
            continue;
        if (!cutAny) {
            // 양옆이 모두 재료 속인 곳이 있으면 돌기 밑에 묻힌 선
            bool buried = false;
            for (int k = 0; k < 24 && !buried; ++k) {
                const QPointF q = p.pointAtPercent((k + 0.5) / 24.0);
                const double e = 0.05;
                buried = area.contains(q + QPointF(e, e)) && area.contains(q + QPointF(e, -e)) &&
                         area.contains(q + QPointF(-e, e)) && area.contains(q + QPointF(-e, -e));
            }
            if (!buried) {
                if (shown)
                    *shown << p;
                continue;
            }
        }
        out.insert(all.at(i));
    }
}

bool viewCenter(MyGraphicsScene *scene, const SymbolInfo &si, QPointF &c)
{
    const QList<ProjectionView::SideViewInfo> svs =
        OutlineKeep::sideViews(scene, si.props.value(QStringLiteral("Host")).toString());
    for (int i = 0; i < svs.size(); ++i)
        if (svs.at(i).viewId == si.props.value(QStringLiteral("ViewId")).toString()) {
            c = svs.at(i).center;
            return true;
        }
    return false;
}
} // namespace

void OutlineKeep::hiddenItems(MyGraphicsScene *scene, QSet<QGraphicsItem *> &sketch, QSet<QGraphicsItem *> &section)
{
    if (!scene)
        return;
    const QSet<QString> hosts = keepHosts(scene);
    if (hosts.isEmpty())
        return;
    const QList<QGraphicsItem *> items = scene->items();
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        ExtrudeInfo ei;
        // 측면도를 지워 풀 수 없는 기록이면 스케치를 숨기지 않음
        if (isKeep(it.value()) && ExtrudeFeature::resolve(scene, it.key(), ei))
            sketch.unite(sketchItems(items, it.value().props.value(QStringLiteral("KeepSketch")).toString()));
    }
    for (QSet<QString>::const_iterator h = hosts.constBegin(); h != hosts.constEnd(); ++h)
        sectionItems(scene, *h, items, section);
}

void OutlineKeep::syncSketch(IAppContext *ctx, MyGraphicsScene *scene)
{
    if (!ctx || !scene)
        return;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const QMap<QString, SymbolInfo> all = reg->allSymbols();   // 복사 (도는 중에 고침)
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        QPointF c;
        if (!isKeep(it.value()) || !viewCenter(scene, it.value(), c))
            continue;
        const QMap<QString, QVariant> &p = it.value().props;
        const QPointF d = c - QPointF(p.value(QStringLiteral("KeepSx")).toDouble(), p.value(QStringLiteral("KeepSy")).toDouble());
        if (len(d) < 1e-6)
            continue;
        const QString json = p.value(QStringLiteral("KeepSketch")).toString();
        const QSet<QGraphicsItem *> sk = sketchItems(scene->items(), json);
        for (QSet<QGraphicsItem *>::const_iterator s = sk.constBegin(); s != sk.constEnd(); ++s) {
            CadItem *ci = dynamic_cast<CadItem *>(*s);
            if (!ci)
                continue;
            if (ctx->undoStack())
                ctx->undoStack()->push(new MoveEntityCommand(ci, MyVector(d.x(), d.y())));
            else
                ci->move(MyVector(d.x(), d.y()));
        }
        QJsonArray arr = QJsonDocument::fromJson(json.toUtf8()).array(), moved;
        for (int i = 0; i < arr.size(); ++i) {
            QJsonArray v = arr.at(i).toArray();
            if (v.size() == 5) {
                v[1] = v.at(1).toDouble() + d.x();
                v[2] = v.at(2).toDouble() + d.y();
            }
            moved.append(v);
        }
        SymbolInfo info = it.value();
        info.props[QStringLiteral("KeepSketch")] = QString::fromUtf8(QJsonDocument(moved).toJson(QJsonDocument::Compact));
        info.props[QStringLiteral("KeepSx")] = c.x();
        info.props[QStringLiteral("KeepSy")] = c.y();
        if (ctx->undoStack())
            ctx->undoStack()->push(new UpdateRegistryCommand(reg, it.key(), it.value(), info));
        else
            reg->registerSymbol(it.key(), info);
    }
}

QSet<QGraphicsItem *> OutlineKeep::sectionMovedWith(MyGraphicsScene *scene, const QSet<QGraphicsItem *> &moved)
{
    QSet<QGraphicsItem *> out;
    if (!scene || moved.isEmpty())
        return out;
    const QSet<QString> hosts = keepHosts(scene);
    if (hosts.isEmpty())
        return out;
    const QList<QGraphicsItem *> items = scene->items();
    for (QSet<QString>::const_iterator h = hosts.constBegin(); h != hosts.constEnd(); ++h) {
        const QString front = frontViewId(scene, *h);
        bool any = false, whole = !front.isEmpty();
        for (int i = 0; i < items.size() && whole; ++i)
            if (items.at(i)->data(MECH_VIEW_ID).toString() == front) {
                any = true;
                whole = moved.contains(items.at(i));
            }
        if (any && whole)
            sectionItems(scene, *h, items, out);
    }
    return out.subtract(moved);
}

void OutlineKeep::dropRecords(MyGraphicsScene *scene, QUndoStack *undo, const QStringList &ids, const QString &keepJson)
{
    if (!scene || ids.isEmpty())
        return;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const QList<QGraphicsItem *> items = scene->items();
    const QMap<QString, SymbolInfo> all = reg->allSymbols();   // 복사 (도는 중에 지움)
    QSet<QGraphicsItem *> gone, used = sketchItems(items, keepJson);
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it)
        if (isKeep(it.value()))
            (ids.contains(it.key()) ? gone : used)
                .unite(sketchItems(items, it.value().props.value(QStringLiteral("KeepSketch")).toString()));
    gone.subtract(used);
    for (QSet<QGraphicsItem *>::const_iterator g = gone.constBegin(); g != gone.constEnd(); ++g) {
        if (!(*g)->data(MECH_CONCEALED_HOLE).toBool())
            continue;                                   // 화면에 보이는 선은 사용자가 쓰는 선일 수 있어 그대로
        if (undo)
            undo->push(new RemoveEntityCommand(scene, *g));
        else
            scene->removeItem(*g);
    }
    for (int i = 0; i < ids.size(); ++i) {
        if (!all.contains(ids.at(i)))
            continue;
        if (undo)
            undo->push(new UnregisterSymbolCommand(reg, ids.at(i), all.value(ids.at(i))));
        else
            reg->unregisterSymbol(ids.at(i));
    }
}

QStringList OutlineKeep::orphans(MyGraphicsScene *scene, const QString &host)
{
    QStringList out;
    if (!scene)
        return out;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        QPointF c;
        if (isKeep(it.value()) && it.value().props.value(QStringLiteral("Host")).toString() == host &&
            !it.value().props.contains(QStringLiteral("MergedU")) &&   // 합치기를 푼 동안은 그대로 둠
            !viewCenter(scene, it.value(), c))
            out << it.key();
    }
    return out;
}

QSet<QString> OutlineKeep::syncAfterErase(IAppContext *ctx, MyGraphicsScene *scene, const QSet<QString> &touched)
{
    QSet<QString> regen;
    if (!ctx || !scene || touched.isEmpty())
        return regen;
    const QSet<QString> hosts = keepHosts(scene);
    if (hosts.isEmpty())
        return regen;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    QUndoStack *undo = ctx->undoStack();
    const QList<QGraphicsItem *> items = scene->items();
    QSet<QString> alive, drawn;                         // 선이 남은 뷰 / "기록|뷰" 로 남은 윤곽 선
    for (int i = 0; i < items.size(); ++i) {
        const QString v = items.at(i)->data(MECH_VIEW_ID).toString(), e = items.at(i)->data(MECH_EXTRUDE_ID).toString();
        if (!v.isEmpty())
            alive.insert(v);
        if (!e.isEmpty())
            drawn.insert(e + QLatin1Char('|') + v);
    }
    // 깎인 정면 단면을 통째로 지움 → 숨겨 둔 원래 단면도 지움 (남기면 3D 에 계속 나옴)
    for (QSet<QString>::const_iterator h = hosts.constBegin(); h != hosts.constEnd(); ++h) {
        const QString front = frontViewId(scene, *h);
        if (front.isEmpty() || !touched.contains(front) || alive.contains(front))
            continue;
        QSet<QGraphicsItem *> sec;
        sectionItems(scene, *h, items, sec);
        if (!sec.isEmpty())                             // 실행 취소로 단면이 되살아난 뒤 숨김을 다시 계산하도록 앞에도
            ProjectionView::pushApplyConcealed(undo, scene);
        for (QSet<QGraphicsItem *>::const_iterator s = sec.constBegin(); s != sec.constEnd(); ++s)
            if (undo)
                undo->push(new RemoveEntityCommand(scene, *s));
            else
                scene->removeItem(*s);
    }
    QStringList dead;
    for (QSet<QString>::const_iterator t = touched.constBegin(); t != touched.constEnd(); ++t) {
        if (!t->startsWith(QLatin1String("ext:")))
            continue;
        const QString id = t->mid(4).section(QLatin1Char('|'), 0, 0), view = t->mid(4).section(QLatin1Char('|'), 1);
        if (reg->hasSymbol(id) && isKeep(reg->symbolInfo(id)) && alive.contains(view) &&
            !drawn.contains(id + QLatin1Char('|') + view) && !dead.contains(id))
            dead << id;
    }
    ProjectionView::pushApplyConcealed(undo, scene);
    // 측면도를 통째로 지웠으면 그 측면도의 윤곽 기록·숨은 스케치도 함께 지움 (2026-12-27).
    //   남겨 두면 어차피 풀 수 없는 기록이고, 숨은 원은 다음 파내기·파일 열기 때 옛 자리에 다시 나타났음
    {
        QStringList lost;
        const QMap<QString, SymbolInfo> &all = reg->allSymbols();
        for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
            const QString v = it.value().props.value(QStringLiteral("ViewId")).toString();
            if (isKeep(it.value()) && touched.contains(v) && !alive.contains(v)) {
                lost << it.key();
                regen.insert(it.value().props.value(QStringLiteral("Host")).toString());
            }
        }
        dropRecords(scene, undo, lost);
        if (!lost.isEmpty())
            ProjectionView::pushApplyConcealed(undo, scene);
    }
    for (int i = 0; i < dead.size(); ++i) {
        const SymbolInfo si = reg->symbolInfo(dead.at(i));
        regen.insert(si.props.value(QStringLiteral("Host")).toString());
        if (undo)
            undo->push(new UnregisterSymbolCommand(reg, dead.at(i), si));
        else
            reg->unregisterSymbol(dead.at(i));
    }
    if (!dead.isEmpty())
        ProjectionView::pushApplyConcealed(undo, scene);
    // 깎인 회전체를 합친 판의 투상도도 다시
    const QSet<QString> revs = regen;
    for (QSet<QString>::const_iterator r = revs.constBegin(); r != revs.constEnd(); ++r) {
        const QStringList ps = PartPlacement::platesOfRevolve(scene, *r);
        for (int i = 0; i < ps.size(); ++i)
            regen.insert(ps.at(i));
    }
    return regen;
}

bool OutlineKeep::frontSection(MyGraphicsScene *scene, const QString &host, ProjDrawing &d, QPainterPath &area)
{
    bool cutAny = false;
    area = changedSection(scene, host, drawnSection(scene, host), cutAny);
    if (area.isEmpty())
        return false;
    // 돌기만 붙었으면 그대로 보이는 원래 선 위에는 다시 그리지 않음
    QList<QPainterPath> shown;
    if (!cutAny) {
        QSet<QGraphicsItem *> hidden;
        sectionItems(scene, host, scene->items(), hidden, &shown);
    }
    QList<QPolygonF> drawn;
    for (int i = 0; i < shown.size(); ++i)
        drawn << shown.at(i).toSubpathPolygons();
    // 붙은 원형 돌기의 바닥 R·윗변 R 호: 이름표를 달아 골라서 값을 바꾸거나 지울 수 있게 (2026-12-28)
    QList<ProjEllipse> named;
    {
        const QStringList ps = PartPlacement::platesOfRevolve(scene, host);
        for (int p = 0; p < ps.size(); ++p) {
            const QList<ExtrudeInfo> bs = PlateView::bosses(scene, ps.at(p));
            for (int i = 0; i < bs.size(); ++i) {
                PlateView::RoundBoss b;
                if ((bs.at(i).footR <= 0.0 && bs.at(i).topR <= 0.0) || !PlateView::roundBoss(bs.at(i), b))
                    continue;
                for (int sg = -1; sg <= 1; sg += 2) {
                    ProjEllipse e;
                    if (b.footR > 0.0) {
                        const double w = b.foot ? b.foot->centers.at(sg > 0 ? 0 : b.foot->nu / 2).w : b.base + b.footR;
                        e.c = b.a0 + b.n * w + b.u * (b.cs + sg * (b.r + b.footR));
                        e.major = QPointF(b.footR, 0.0);
                        e.extrudeId = b.uuid + QStringLiteral("@FootR");
                        named << e;
                    }
                    if (b.topR > 0.0) {
                        e.c = b.a0 + b.n * (b.top - b.topR) + b.u * (b.cs + sg * (b.r - b.topR));
                        e.major = QPointF(b.topR, 0.0);
                        e.extrudeId = b.uuid + QStringLiteral("@TopR");
                        named << e;
                    }
                }
            }
        }
    }
    const QList<QPolygonF> polys = area.toSubpathPolygons();
    for (int i = 0; i < polys.size(); ++i) {
        QPolygonF r;
        for (int k = 0; k < polys.at(i).size(); ++k)
            if (r.isEmpty() || len(r.last() - polys.at(i).at(k)) > 1e-6)
                r << polys.at(i).at(k);
        while (r.size() > 1 && len(r.first() - r.last()) < 1e-6)
            r.removeLast();
        if (r.size() < 3 || std::fabs(ringArea(r)) < 1e-4)
            continue;
        const QList<Prim> ps = primitives(r);
        for (int k = 0; k < ps.size(); ++k) {
            if (!ps.at(k).arc) {
                const QLineF ln(ps.at(k).a, ps.at(k).b);
                bool have = !drawn.isEmpty();
                for (int s = 1; s < 8 && have; ++s)
                    have = distToLines(drawn, ln.pointAt(s / 8.0)) < 0.02;
                if (!have)
                    d.visible << ln;
                continue;
            }
            if (!drawn.isEmpty()) {                     // 호도 같은 방법으로 (가운데 점)
                const QPointF r = ps.at(k).a - ps.at(k).c;
                const double h = ps.at(k).span * 0.5;
                const QPointF m = ps.at(k).c + QPointF(r.x() * std::cos(h) - r.y() * std::sin(h),
                                                       r.x() * std::sin(h) + r.y() * std::cos(h));
                if (distToLines(drawn, m) < 0.02)
                    continue;
            }
            ProjEllipse el;
            el.c = ps.at(k).c;
            el.major = (ps.at(k).span > 0.0 ? ps.at(k).a : ps.at(k).b) - ps.at(k).c;
            el.t1 = std::fabs(ps.at(k).span);
            el.full = el.t1 > 2.0 * M_PI - 1e-6;
            for (int m = 0; m < named.size() && el.extrudeId.isEmpty(); ++m)
                if (len(named.at(m).c - el.c) < 0.02 && std::fabs(named.at(m).major.x() - len(el.major)) < 0.02) {
                    el.extrudeId = named.at(m).extrudeId;
                    el.major *= named.at(m).major.x() / len(el.major);   // 어림한 값 대신 정확한 중심·반지름
                    el.c = named.at(m).c;
                }
            d.visibleEllipses << el;
        }
    }
    return true;
}
