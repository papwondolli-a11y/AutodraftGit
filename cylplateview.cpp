#include "cylplateview.h"

#include "partplacement.h"
#include "plateview.h"

#include <QLineF>
#include <QPair>
#include <QVector>
#include <algorithm>
#include <cmath>

namespace {

// 3D 점·벡터 (QVector3D 는 float 이라 도면 좌표가 크면 정밀도가 모자람)
struct V3 {
    double x = 0.0, y = 0.0, z = 0.0;
};

V3 add(const V3 &a, const V3 &b, double k)
{
    return V3{a.x + b.x * k, a.y + b.y * k, a.z + b.z * k};
}

double length(const V3 &a)
{
    return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
}

V3 cross(const V3 &a, const V3 &b)
{
    return V3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

// 판 하나 (부품 좌표): rings = (x, y), 두께 z0 ~ z1. cut = 원기둥에서 뺀 판
struct Prism {
    QList<QPolygonF> rings;
    double z0 = 0.0, z1 = 0.0;
    bool cut = false;
};

typedef QPair<double, double> Span;

// 짝수-홀수 규칙: 정렬한 교차 값 둘씩이 안쪽 구간
QList<Span> pairsOf(QList<double> v)
{
    std::sort(v.begin(), v.end());
    QList<Span> out;
    for (int i = 0; i + 1 < v.size(); i += 2)
        out << qMakePair(v.at(i), v.at(i + 1));
    return out;
}

// 다각형들이 가로선(horizontal, y = level) 또는 세로선(x = level)과 만나는 자리의 다른 쪽 좌표
void crossings(const QPolygonF &p, bool horizontal, double level, QList<double> &out)
{
    for (int k = 0; k < p.size(); ++k) {
        QPointF a = p.at(k), b = p.at((k + 1) % p.size());
        if (!horizontal) {
            a = QPointF(a.y(), a.x());
            b = QPointF(b.y(), b.x());
        }
        if ((a.y() > level) == (b.y() > level))
            continue;
        out << a.x() + (level - a.y()) * (b.x() - a.x()) / (b.y() - a.y());
    }
}

// 최종 입체
struct Body {
    QList<RevolveLoop> loops;                           // 원기둥 단면 (x, r)
    QList<Prism> prisms;
    double probe = 0.02;                                // 모서리 둘레를 보는 거리
    double eps = 0.002;                                 // 시선을 옆으로 옮기는 거리

    bool inCylinder(double x, double r) const
    {
        bool in = false;
        for (int i = 0; i < loops.size(); ++i)
            if (loops.at(i).pts.containsPoint(QPointF(x, r), Qt::OddEvenFill))
                in = !in;                               // 빈 구멍 고리는 다시 뺌
        return in;
    }

    static bool inPrism(const Prism &p, const V3 &q)
    {
        if (q.z <= p.z0 || q.z >= p.z1)
            return false;
        bool in = false;
        for (int i = 0; i < p.rings.size(); ++i)
            if (p.rings.at(i).containsPoint(QPointF(q.x, q.y), Qt::OddEvenFill))
                in = !in;
        return in;
    }

    bool material(const V3 &q) const
    {
        bool in = inCylinder(q.x, std::hypot(q.y, q.z));
        for (int i = 0; i < prisms.size(); ++i) {
            if (!prisms.at(i).cut)
                in = in || inPrism(prisms.at(i), q);
        }
        for (int i = 0; i < prisms.size() && in; ++i)
            if (prisms.at(i).cut && inPrism(prisms.at(i), q))
                in = false;
        return in;
    }

    // 점 q 에서 보는 쪽으로 간 시선(alongX = 축 방향, 아니면 +y)이 재료를 지나는가. sign = 축 방향일 때 +1/−1
    bool rayBlocked(const V3 &q, bool alongX, double sign) const
    {
        QList<Span> mat, cuts;                          // 시선 위 좌표(x 또는 y)의 구간
        if (alongX) {
            QList<double> xs;
            const double r = std::hypot(q.y, q.z);
            for (int i = 0; i < loops.size(); ++i)
                crossings(loops.at(i).pts, true, r, xs);
            mat << pairsOf(xs);
        } else {
            QList<double> rs;
            for (int i = 0; i < loops.size(); ++i)
                crossings(loops.at(i).pts, false, q.x, rs);
            const QList<Span> rad = pairsOf(rs);
            const double az = std::fabs(q.z);
            for (int i = 0; i < rad.size(); ++i) {
                if (rad.at(i).second <= az)
                    continue;
                const double hi = std::sqrt(rad.at(i).second * rad.at(i).second - az * az);
                const double lo = rad.at(i).first > az ? std::sqrt(rad.at(i).first * rad.at(i).first - az * az) : 0.0;
                if (lo <= 1e-12)
                    mat << qMakePair(-hi, hi);
                else
                    mat << qMakePair(-hi, -lo) << qMakePair(lo, hi);
            }
        }
        for (int i = 0; i < prisms.size(); ++i) {
            const Prism &p = prisms.at(i);
            if (q.z <= p.z0 || q.z >= p.z1)
                continue;
            QList<double> v;
            for (int k = 0; k < p.rings.size(); ++k)
                crossings(p.rings.at(k), alongX, alongX ? q.y : q.x, v);
            (p.cut ? cuts : mat) << pairsOf(v);
        }
        // 시선 좌표 t = 보는 쪽으로 갈수록 커지게 바꿔서, 시작점 너머에 남는 재료가 있는지
        const double sg = alongX ? sign : 1.0, t0 = sg * (alongX ? q.x : q.y) + 2.0 * eps;
        std::sort(cuts.begin(), cuts.end());
        for (int i = 0; i < mat.size(); ++i) {
            QList<Span> left;
            left << mat.at(i);
            for (int c = 0; c < cuts.size(); ++c) {
                QList<Span> next;
                for (int k = 0; k < left.size(); ++k) {
                    if (cuts.at(c).first > left.at(k).first)
                        next << qMakePair(left.at(k).first, std::min(left.at(k).second, cuts.at(c).first));
                    if (cuts.at(c).second < left.at(k).second)
                        next << qMakePair(std::max(left.at(k).first, cuts.at(c).second), left.at(k).second);
                }
                left = next;
            }
            for (int k = 0; k < left.size(); ++k) {
                const double a = sg > 0.0 ? left.at(k).first : -left.at(k).second;
                const double b = sg > 0.0 ? left.at(k).second : -left.at(k).first;
                if (b - std::max(a, t0) > 4.0 * eps)
                    return true;
            }
        }
        return false;
    }

    // 보이는가: 시선을 옆으로 조금씩 옮긴 네 줄 중 하나라도 막히지 않으면 보임 (면을 스치는 시선은 바깥쪽 줄이 뚫림)
    bool visibleFrom(const V3 &q, bool alongX, double sign) const
    {
        for (int i = -1; i <= 1; i += 2)
            for (int k = -1; k <= 1; k += 2) {
                V3 p = q;
                (alongX ? p.y : p.x) += i * eps;
                p.z += k * eps;
                if (!rayBlocked(p, alongX, sign))
                    return true;
            }
        return false;
    }

    // 방향 dir 인 모서리 위의 점인가: 수직 평면의 둘레 16 방향 재료가 모두 같거나 정확히 반쪽(평평한 면)이면 아님
    bool realEdge(const V3 &q, const V3 &dir) const
    {
        const double l = length(dir);
        if (l < 1e-12)
            return false;
        const V3 d{dir.x / l, dir.y / l, dir.z / l};
        V3 e1 = cross(d, std::fabs(d.z) < 0.9 ? V3{0.0, 0.0, 1.0} : V3{1.0, 0.0, 0.0});
        const double l1 = length(e1);
        e1 = V3{e1.x / l1, e1.y / l1, e1.z / l1};
        const V3 e2 = cross(d, e1);
        bool m[16];
        int cnt = 0, changes = 0;
        for (int i = 0; i < 16; ++i) {
            const double a = (i + 0.5) * M_PI / 8.0;
            m[i] = material(add(add(q, e1, probe * std::cos(a)), e2, probe * std::sin(a)));
            cnt += m[i] ? 1 : 0;
        }
        for (int i = 0; i < 16; ++i)
            changes += m[i] != m[(i + 1) % 16] ? 1 : 0;
        return cnt != 0 && cnt != 16 && !(cnt == 8 && changes == 2);
    }

    // 뷰 가로 방향 side 로 한쪽만 재료인가 (둥근 면의 윤곽)
    bool contour(const V3 &q, const V3 &side) const
    {
        return material(add(q, side, probe)) != material(add(q, side, -probe));
    }
};

enum State { None = 0, Solid, Hidden };

// 모서리 후보 하나 (매개변수 t = 0 ~ 1)
struct Curve {
    enum Type {
        Line,                                           // A → B
        Ring,                                           // x = A.x, 반지름 r 의 반원 (각도 f0 ~ f1, y = r·cos, z = r·sin)
        Cap,                                            // 원기둥 면(단면 변 A → B, (x, r))과 판 앞·뒷면 z
        Side                                            // 원기둥 면(단면 변 E0 → E1)과 판 옆면(고리 변 A → B)
    };
    Type type = Line;
    V3 A, B;
    double r = 0.0, f0 = 0.0, f1 = 0.0, z = 0.0;
    QPointF e0, e1;
    double sign = 1.0;
    bool contourOnly = false;                           // 모서리가 아니라 둥근 면의 윤곽
    V3 side;                                            // 윤곽일 때 뷰 가로 방향

    double radiusAt(double x) const
    {
        const double dx = e1.x() - e0.x();
        return std::fabs(dx) < 1e-12 ? e0.y() : e0.y() + (x - e0.x()) * (e1.y() - e0.y()) / dx;
    }
    V3 at(double t) const
    {
        const V3 l = add(A, V3{B.x - A.x, B.y - A.y, B.z - A.z}, t);
        if (type == Ring) {
            const double f = f0 + (f1 - f0) * t;
            return V3{A.x, r * std::cos(f), r * std::sin(f)};
        }
        if (type == Cap)                                // A.y, B.y = 반지름
            return V3{l.x, sign * std::sqrt(std::max(0.0, l.y * l.y - z * z)), z};
        if (type == Side) {
            const double rr = radiusAt(l.x);
            return V3{l.x, l.y, sign * std::sqrt(std::max(0.0, rr * rr - l.y * l.y))};
        }
        return l;
    }
};

// 뷰: 부품 좌표 → 도면
struct View {
    bool side = false;                                  // 좌·우측면도 (아니면 평면도)
    double sign = 1.0;                                  // 측면도에서 보는 쪽 축 방향 (Right = +1)
    QPointF c, u, n;
    QPointF map(const V3 &p) const
    {
        return side ? c + u * (-sign * p.z) + n * p.y : c + u * p.x - n * p.z;
    }
};

State stateAt(const Body &b, const View &v, const Curve &c, double t)
{
    const V3 q = c.at(t);
    if (c.contourOnly) {
        if (!b.contour(q, c.side))
            return None;
    } else {
        const double h = 1e-4;
        const V3 p0 = c.at(std::max(0.0, t - h)), p1 = c.at(std::min(1.0, t + h));
        if (!b.realEdge(q, V3{p1.x - p0.x, p1.y - p0.y, p1.z - p0.z}))
            return None;
    }
    return b.visibleFrom(q, v.side, v.sign) ? Solid : Hidden;
}

// 곡선의 t0 ~ t1 구간을 투상해 넣음: 투상이 직선이면 한 선, 아니면 잘게
void emitCurve(const View &v, const Curve &c, double t0, double t1, QList<QLineF> &out)
{
    const QPointF a = v.map(c.at(t0)), b = v.map(c.at(t1));
    const QLineF whole(a, b);
    const double L = whole.length();
    bool straight = true;
    double last = 0.0;
    for (int i = 1; i < 8 && straight; ++i) {
        const QPointF d = v.map(c.at(t0 + (t1 - t0) * i / 8.0)) - a;
        const double off = L > 1e-9 ? std::fabs(d.x() * whole.dy() - d.y() * whole.dx()) / L : std::hypot(d.x(), d.y());
        const double s = L > 1e-9 ? (d.x() * whole.dx() + d.y() * whole.dy()) / L : 0.0;
        straight = off < 5e-3 && s >= last - 1e-6 && s <= L + 1e-6;
        last = s;
    }
    if (straight) {
        if (L > 1e-3)
            out << whole;
        return;
    }
    const int k = std::max(2, std::min(24, int(std::ceil(L))));   // 짧은 조각은 적게 (1 mm 마다)
    for (int i = 0; i < k; ++i)
        out << QLineF(v.map(c.at(t0 + (t1 - t0) * i / k)), v.map(c.at(t0 + (t1 - t0) * (i + 1) / k)));
}

void classify(const Body &b, const View &v, const Curve &c, QList<QLineF> &vis, QList<QLineF> &hid)
{
    double len = 0.0;
    for (int i = 0; i < 8; ++i) {
        const V3 p = c.at(i / 8.0), q = c.at((i + 1) / 8.0);
        len += length(V3{q.x - p.x, q.y - p.y, q.z - p.z});
    }
    if (len < 1e-3)
        return;
    const int k = std::max(3, std::min(32, int(std::ceil(len / (50.0 * b.probe)))));
    QVector<int> st(k);
    for (int i = 0; i < k; ++i)
        st[i] = stateAt(b, v, c, (i + 0.5) / k);
    double from = 0.0;
    for (int i = 0; i < k; ++i) {
        double to = 1.0;
        if (i + 1 < k) {
            if (st.at(i + 1) == st.at(i))
                continue;
            double lo = (i + 0.5) / k, hi = (i + 1.5) / k;   // 상태가 바뀌는 곳은 이분 탐색
            for (int it = 0; it < 16; ++it) {
                const double mid = 0.5 * (lo + hi);
                (stateAt(b, v, c, mid) == st.at(i) ? lo : hi) = mid;
            }
            to = 0.5 * (lo + hi);
        }
        if (st.at(i) != None)
            emitCurve(v, c, from, to, st.at(i) == Solid ? vis : hid);
        from = to;
    }
}

Curve lineOf(const V3 &a, const V3 &b)
{
    Curve c;
    c.A = a;
    c.B = b;
    return c;
}

// 원기둥 면(단면 변 e0 → e1)과 판의 면이 만나는 선 후보
void addMeetings(const Prism &p, const QPointF &e0, const QPointF &e1, QList<Curve> &out)
{
    const bool face = std::fabs(e0.x() - e1.x()) < 1e-9;   // 끝면·턱 면 (축과 직각)
    const double rLo = std::min(e0.y(), e1.y()), rHi = std::max(e0.y(), e1.y());
    if (rHi < 1e-6)
        return;
    // 판 앞·뒷면
    const double zs[2] = {p.z0, p.z1};
    for (int i = 0; i < 2; ++i) {
        const double az = std::fabs(zs[i]);
        if (az >= rHi - 1e-9)
            continue;
        Curve c;
        c.z = zs[i];
        c.type = Curve::Cap;
        QPointF a = e0, b = e1;                         // (x, r) — r 이 |z| 보다 작은 쪽은 자름
        if (face) {
            a = QPointF(e0.x(), std::max(az, rLo));
            b = QPointF(e0.x(), rHi);
        } else if (rLo < az) {
            const double t = (az - e0.y()) / (e1.y() - e0.y());
            (e0.y() < az ? a : b) = e0 + (e1 - e0) * t;
        }
        c.A = V3{a.x(), a.y(), 0.0};
        c.B = V3{b.x(), b.y(), 0.0};
        for (int s = -1; s <= 1; s += 2) {
            c.sign = s;
            out << c;
        }
    }
    // 판 옆면
    for (int r = 0; r < p.rings.size(); ++r) {
        const QPolygonF &g = p.rings.at(r);
        for (int k = 0; k < g.size(); ++k) {
            const QPointF a = g.at(k), b = g.at((k + 1) % g.size());
            if (face) {
                const double xc = e0.x();
                if ((a.x() > xc) == (b.x() > xc))
                    continue;
                const double y = a.y() + (xc - a.x()) * (b.y() - a.y()) / (b.x() - a.x());
                if (std::fabs(y) >= rHi)
                    continue;
                const double zm = std::sqrt(rHi * rHi - y * y);
                const double z0 = std::max(p.z0, -zm), z1 = std::min(p.z1, zm);
                if (z1 > z0)
                    out << lineOf(V3{xc, y, z0}, V3{xc, y, z1});
                continue;
            }
            // 고리 변에서 원기둥 변의 x 범위 안, |y| ≤ r(x) 인 구간 (둘 다 t 에 대한 일차식)
            double t0 = 0.0, t1 = 1.0;
            const double x0 = std::min(e0.x(), e1.x()), x1 = std::max(e0.x(), e1.x());
            const double slope = (e1.y() - e0.y()) / (e1.x() - e0.x());
            const double ra = e0.y() + (a.x() - e0.x()) * slope, rb = e0.y() + (b.x() - e0.x()) * slope;
            const double f[4][2] = {{a.x() - x0, b.x() - x0}, {x1 - a.x(), x1 - b.x()},
                                    {ra - a.y(), rb - b.y()}, {ra + a.y(), rb + b.y()}};
            for (int i = 0; i < 4; ++i) {               // f ≥ 0 인 곳만
                const double fa = f[i][0], fb = f[i][1];
                if (fa < 0.0 && fb < 0.0) {
                    t1 = -1.0;
                } else if (fa < 0.0) {
                    t0 = std::max(t0, fa / (fa - fb));
                } else if (fb < 0.0) {
                    t1 = std::min(t1, fa / (fa - fb));
                }
            }
            if (t1 - t0 < 1e-9)
                continue;
            Curve c;
            c.type = Curve::Side;
            c.e0 = e0;
            c.e1 = e1;
            const QPointF qa = a + (b - a) * t0, qb = a + (b - a) * t1;
            c.A = V3{qa.x(), qa.y(), 0.0};
            c.B = V3{qb.x(), qb.y(), 0.0};
            for (int s = -1; s <= 1; s += 2) {
                c.sign = s;
                out << c;
            }
        }
    }
}

// 판 자신의 모서리 + 판끼리 만나는 선
void addPrismEdges(const QList<Prism> &ps, const View &v, QList<Curve> &out)
{
    for (int i = 0; i < ps.size(); ++i) {
        const Prism &p = ps.at(i);
        for (int r = 0; r < p.rings.size(); ++r) {
            const QPolygonF &g = p.rings.at(r);
            const int m = g.size();
            for (int k = 0; k < m; ++k) {
                const QPointF a = g.at(k), b = g.at((k + 1) % m), o = g.at((k + m - 1) % m);
                out << lineOf(V3{a.x(), a.y(), p.z0}, V3{b.x(), b.y(), p.z0})
                    << lineOf(V3{a.x(), a.y(), p.z1}, V3{b.x(), b.y(), p.z1});
                Curve e = lineOf(V3{a.x(), a.y(), p.z0}, V3{a.x(), a.y(), p.z1});
                if (PlateView::isCreaseVertex(g, k))
                    out << e;                           // 원·호를 쪼갠 꼭짓점은 모서리 아님
                // 둥근 옆면의 윤곽: 뷰 가로 좌표의 극값
                const double s0 = v.side ? o.y() : o.x(), s1 = v.side ? a.y() : a.x(), s2 = v.side ? b.y() : b.x();
                if ((s0 - s1) * (s2 - s1) > 0.0) {
                    e.contourOnly = true;
                    e.side = v.side ? V3{0.0, 1.0, 0.0} : V3{1.0, 0.0, 0.0};
                    out << e;
                }
                for (int j = 0; j < ps.size(); ++j) {
                    if (j == i)
                        continue;
                    const Prism &w = ps.at(j);
                    // 다른 판의 앞·뒷면이 이 옆면을 지나는 선
                    if (w.z0 > p.z0 && w.z0 < p.z1)
                        out << lineOf(V3{a.x(), a.y(), w.z0}, V3{b.x(), b.y(), w.z0});
                    if (w.z1 > p.z0 && w.z1 < p.z1)
                        out << lineOf(V3{a.x(), a.y(), w.z1}, V3{b.x(), b.y(), w.z1});
                    if (j < i)
                        continue;
                    // 옆면끼리 만나는 세로 선
                    const double z0 = std::max(p.z0, w.z0), z1 = std::min(p.z1, w.z1);
                    for (int q = 0; q < w.rings.size() && z1 > z0; ++q)
                        for (int h = 0; h < w.rings.at(q).size(); ++h) {
                            const QLineF o2(w.rings.at(q).at(h), w.rings.at(q).at((h + 1) % w.rings.at(q).size()));
                            QPointF x;
                            if (QLineF(a, b).intersects(o2, &x) == QLineF::BoundedIntersection)
                                out << lineOf(V3{x.x(), x.y(), z0}, V3{x.x(), x.y(), z1});
                        }
                }
            }
        }
    }
}

bool longer(const QLineF &a, const QLineF &b)
{
    return a.length() > b.length();
}

// 선 l 에서 같은 직선 위의 선들(others)과 겹치는 구간을 뺀 조각들
QList<QLineF> uncovered(const QLineF &l, const QList<QLineF> &others)
{
    const double L = l.length(), eps = 5e-3;
    QList<QLineF> out;
    if (L <= eps)
        return out;
    const QPointF d = (l.p2() - l.p1()) / L;
    QList<Span> cov;
    for (int i = 0; i < others.size(); ++i) {
        const QPointF a = others.at(i).p1() - l.p1(), b = others.at(i).p2() - l.p1();
        if (std::fabs(a.x() * d.y() - a.y() * d.x()) > eps || std::fabs(b.x() * d.y() - b.y() * d.x()) > eps)
            continue;
        const double s = a.x() * d.x() + a.y() * d.y(), t = b.x() * d.x() + b.y() * d.y();
        cov << qMakePair(std::min(s, t), std::max(s, t));
    }
    std::sort(cov.begin(), cov.end());
    double at = 0.0;
    for (int i = 0; i < cov.size() && at < L - eps; ++i) {
        if (cov.at(i).first > at + eps)
            out << QLineF(l.p1() + d * at, l.p1() + d * std::min(L, cov.at(i).first));
        at = std::max(at, cov.at(i).second);
    }
    if (at < L - eps)
        out << QLineF(l.p1() + d * at, l.p2());
    return out;
}

// 같은 자리 선은 한 번만 (긴 것부터). 이어지는 조각을 한 선으로 묶는 일은 ProjectionView::drawView 가 함
QList<QLineF> uniqueLines(QList<QLineF> in, const QList<QLineF> &over)
{
    std::sort(in.begin(), in.end(), longer);
    QList<QLineF> out, done = over;
    for (int i = 0; i < in.size(); ++i) {
        const QList<QLineF> rest = uncovered(in.at(i), done);
        out << rest;
        done << rest;
    }
    return out;
}

// 측면도에서 반지름 r 인 원의 각도 f (y = r·cos f, z = r·sin f) 자리 상태
//   ringX = 그 반지름의 둥근 모서리 자리, faceX = 그 반지름 원통 면을 볼 자리 (면은 축 방향에서 원으로만 보임)
State circleState(const Body &b, const View &v, double r, const QList<double> &ringX, const QList<double> &faceX, double f)
{
    const double cy = std::cos(f), cz = std::sin(f);
    State best = None;
    for (int i = 0; i < ringX.size() + faceX.size() && best != Solid; ++i) {
        const bool ring = i < ringX.size();
        const V3 q{ring ? ringX.at(i) : faceX.at(i - ringX.size()), r * cy, r * cz};
        if (ring ? !b.realEdge(q, V3{0.0, -cz, cy}) : !b.contour(q, V3{0.0, cy, cz}))
            continue;
        best = b.visibleFrom(q, true, v.sign) ? Solid : Hidden;
    }
    return best;
}

void addCircle(const Body &b, const View &v, double r, const QList<double> &ringX, const QList<double> &faceX,
               ProjDrawing &out)
{
    const int k = 72;
    const double step = 2.0 * M_PI / k, off = 0.37 * step;
    QVector<int> st(k);
    int first = -1;
    for (int i = 0; i < k; ++i)
        st[i] = circleState(b, v, r, ringX, faceX, off + i * step);
    for (int i = 0; i < k && first < 0; ++i)
        if (st.at(i) != st.at((i + 1) % k))
            first = i;
    if (first < 0) {                                    // 원 전체가 같은 상태
        if (st.at(0) != None)
            (st.at(0) == Solid ? out.visibleCircles : out.hiddenCircles) << ProjCircle{v.c, r};
        return;
    }
    QList<double> cut;
    QList<int> cs;                                      // cut[i] 에서 시작하는 구간의 상태
    for (int j = 0; j < k; ++j) {
        const int s0 = st.at((first + j) % k), s1 = st.at((first + j + 1) % k);
        if (s0 == s1)
            continue;
        double lo = off + (first + j) * step, hi = lo + step;
        for (int it = 0; it < 16; ++it) {
            const double mid = 0.5 * (lo + hi);
            (circleState(b, v, r, ringX, faceX, mid) == s0 ? lo : hi) = mid;
        }
        cut << 0.5 * (lo + hi);
        cs << s1;
    }
    for (int i = 0; i < cut.size(); ++i) {
        const double f0 = cut.at(i), f1 = i + 1 < cut.size() ? cut.at(i + 1) : cut.first() + 2.0 * M_PI;
        if (cs.at(i) == None || (f1 - f0) * r < 1e-3)
            continue;
        // 부품 각도 f → 뷰 방향은 거울일 수 있으므로 양 끝을 투상해 반시계로 (가운데 점이 호 위에 오는 쪽)
        const QPointF p0 = v.map(V3{0.0, r * std::cos(f0), r * std::sin(f0)}) - v.c;
        const QPointF p1 = v.map(V3{0.0, r * std::cos(f1), r * std::sin(f1)}) - v.c;
        const QPointF pm = v.map(V3{0.0, r * std::cos(f0 + 1e-3), r * std::sin(f0 + 1e-3)}) - v.c;
        const bool ccw = p0.x() * pm.y() - p0.y() * pm.x() > 0.0;
        ProjEllipse e;
        e.c = v.c;
        e.major = ccw ? p0 : p1;
        e.ratio = 1.0;
        e.t0 = 0.0;
        e.t1 = f1 - f0;
        e.full = false;
        (cs.at(i) == Solid ? out.visibleEllipses : out.hiddenEllipses) << e;
    }
}

bool nearTo(const QList<double> &v, double x, double tol)
{
    for (int i = 0; i < v.size(); ++i)
        if (std::fabs(v.at(i) - x) <= tol)
            return true;
    return false;
}

} // namespace

bool CylPlateView::applies(MyGraphicsScene *scene, const QString &uuid, int kind)
{
    return (kind == ProjectionView::Left || kind == ProjectionView::Right || kind == ProjectionView::Top) &&
           !PartPlacement::cylinderPrisms(scene, uuid).isEmpty();
}

ProjDrawing CylPlateView::build(MyGraphicsScene *scene, const QString &uuid, const QList<RevolveLoop> &loops, int kind,
                                const QPointF &a0, double angleDeg, double param, bool noChamfer)
{
    ProjDrawing out;
    const double ang = angleDeg * M_PI / 180.0;
    const QPointF u(std::cos(ang), std::sin(ang)), n(-std::sin(ang), std::cos(ang));
    View v;
    v.side = kind != ProjectionView::Top;
    v.sign = kind == ProjectionView::Right ? 1.0 : -1.0;
    v.u = u;
    v.n = n;
    v.c = a0 + (v.side ? u : n) * param;

    Body b;
    b.loops = loops;
    const QList<ExtrudeInfo> ms = PartPlacement::cylinderPrisms(scene, uuid);
    QList<double> bx;                                   // 판 꼭짓점의 축 방향 자리 (원통 면을 볼 자리)
    for (int i = 0; i < ms.size(); ++i) {
        Prism p;
        p.z0 = ms.at(i).x0;
        p.z1 = ms.at(i).x1;
        p.cut = ms.at(i).cut;
        for (int r = 0; r < ms.at(i).rings.size(); ++r) {
            QPolygonF g;
            for (int k = 0; k < ms.at(i).rings.at(r).size(); ++k) {
                const QPointF d = ms.at(i).rings.at(r).at(k) - a0;
                g << QPointF(d.x() * u.x() + d.y() * u.y(), d.x() * n.x() + d.y() * n.y());
                if (!nearTo(bx, g.last().x(), 1e-6))
                    bx << g.last().x();
            }
            p.rings << g;
        }
        b.prisms << p;
    }
    double rMax = 0.0;
    for (int i = 0; i < loops.size(); ++i)
        for (int k = 0; k < loops.at(i).pts.size(); ++k)
            rMax = std::max(rMax, loops.at(i).pts.at(k).y());
    b.probe = std::max(1e-3, std::min(0.02, rMax * 1e-3));
    b.eps = b.probe * 0.1;

    QList<Curve> cs;
    addPrismEdges(b.prisms, v, cs);
    QList<double> radii;                                // 측면도 원: 반지름별로 둥근 모서리 자리·원통 면 자리
    QList<QList<double>> ringX, faceX;
    for (int i = 0; i < loops.size(); ++i) {
        const QPolygonF &g = loops.at(i).pts;
        const int m = g.size();
        for (int k = 0; k < m; ++k) {
            const QPointF e0 = g.at(k), e1 = g.at((k + 1) % m);
            for (int p = 0; p < b.prisms.size(); ++p)
                addMeetings(b.prisms.at(p), e0, e1, cs);
            const bool face = std::fabs(e0.x() - e1.x()) < 1e-9;
            if (!v.side) {
                // 평면도: 원통·모따기 면의 앞뒤 윤곽 + 둥근 모서리(앞·뒤 반원)
                if (!face && std::max(e0.y(), e1.y()) > 1e-6)
                    for (int s = -1; s <= 1; s += 2) {
                        Curve c = lineOf(V3{e0.x(), 0.0, s * e0.y()}, V3{e1.x(), 0.0, s * e1.y()});
                        c.contourOnly = true;
                        c.side = V3{0.0, 0.0, 1.0};
                        cs << c;
                    }
                if (e0.y() > 1e-6)
                    for (int s = 0; s < 2; ++s) {
                        Curve c;
                        c.type = Curve::Ring;
                        c.A = c.B = V3{e0.x(), 0.0, 0.0};
                        c.r = e0.y();
                        c.f0 = (s == 0 ? -0.5 : 0.5) * M_PI;
                        c.f1 = c.f0 + M_PI;
                        cs << c;
                    }
                continue;
            }
            // 측면도 원
            const bool ring = e0.y() > 1e-6 && !(noChamfer && ProjectionView::isChamferFaceVertex(g, k, rMax));
            const bool tube = !face && std::fabs(e0.y() - e1.y()) < 1e-9 && e0.y() > 1e-6;
            if (!ring && !tube)
                continue;
            int at = -1;
            for (int q = 0; q < radii.size() && at < 0; ++q)
                if (std::fabs(radii.at(q) - e0.y()) < 1e-4)
                    at = q;
            if (at < 0) {
                at = radii.size();
                radii << e0.y();
                ringX << QList<double>();
                faceX << QList<double>();
            }
            if (ring)
                ringX[at] << e0.x();
            if (tube) {
                const double x0 = std::min(e0.x(), e1.x()), x1 = std::max(e0.x(), e1.x()), h = 3.0 * b.probe;
                QList<double> xs;
                xs << x0 + h << x1 - h;
                for (int q = 0; q < bx.size(); ++q)
                    xs << bx.at(q) - h << bx.at(q) + h;
                for (int q = 0; q < xs.size(); ++q)
                    if (xs.at(q) > x0 && xs.at(q) < x1)
                        faceX[at] << xs.at(q);
            }
        }
    }
    QList<QLineF> vis, hid;
    for (int i = 0; i < cs.size(); ++i) {
        const Curve &c = cs.at(i);
        if (v.side && (c.type == Curve::Cap || c.type == Curve::Side)) {
            // 원통 면 위의 선은 측면도에서 점이거나 원의 일부 → 원이 대신 그림
            const V3 p = c.at(0.0), m = c.at(0.5), q = c.at(1.0);
            const double r0 = std::hypot(p.y, p.z);
            if (std::fabs(std::hypot(m.y, m.z) - r0) < 1e-6 && std::fabs(std::hypot(q.y, q.z) - r0) < 1e-6)
                continue;
        }
        classify(b, v, c, vis, hid);
    }
    out.visible = uniqueLines(vis, QList<QLineF>());
    out.hidden = uniqueLines(hid, out.visible);
    for (int i = 0; i < radii.size(); ++i)
        addCircle(b, v, radii.at(i), ringX.at(i), faceX.at(i), out);
    return out;
}
