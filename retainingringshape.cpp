#include "retainingringshape.h"

#include <QPainterPath>
#include <QObject>
#include <algorithm>
#include <cmath>

using gear::LineKind;

namespace retring {
namespace {

double deg(double rad) { return rad * 180.0 / M_PI; }
double angleOf(const QPointF &p) { return deg(std::atan2(p.y(), p.x())); }
double len(const QPointF &p) { return std::hypot(p.x(), p.y()); }
QPointF mirrored(const QPointF &p) { return QPointF(-p.x(), p.y()); }

Edge lineEdge(const QPointF &a, const QPointF &b)
{
    Edge e;
    e.a = a;
    e.b = b;
    return e;
}

// 중심 c 의 원호 a → b. longWay = 위를 돌아가는 큰 원호(항상 반시계), 아니면 짧은 쪽
Edge arcEdge(const QPointF &c, const QPointF &a, const QPointF &b, bool longWay)
{
    Edge e;
    e.a = a;
    e.b = b;
    e.arc = true;
    e.c = c;
    e.r = len(a - c);
    e.startDeg = angleOf(a - c);
    double span = std::fmod(angleOf(b - c) - e.startDeg + 720.0, 360.0);   // 0 ~ 360 반시계
    if (!longWay && span > 180.0)
        span -= 360.0;
    e.spanDeg = span;
    return e;
}

// 좌우를 뒤집고 방향도 거꾸로 (오른쪽 귀 → 왼쪽 귀)
Edge mirroredReverse(const Edge &e)
{
    if (!e.arc)
        return lineEdge(mirrored(e.b), mirrored(e.a));
    return arcEdge(mirrored(e.c), mirrored(e.b), mirrored(e.a), false);
}

// 오른쪽 귀 조각들(틈 쪽 끝 → 큰 원호 쪽 끝) + 큰 원호 + 왼쪽 귀 + 맞은편 큰 원호를 하나로 잇는다
void closeRing(Ring &g, const QVector<Edge> &ear, const QPointF &earArcCenter, const QPointF &gapArcCenter)
{
    g.edges = ear;
    g.edges << arcEdge(earArcCenter, ear.last().b, mirrored(ear.last().b), true);
    for (int i = ear.size() - 1; i >= 0; --i)
        g.edges << mirroredReverse(ear.at(i));
    // 틈 쪽 큰 원호는 왼쪽 끝에서 오른쪽 끝으로(시계 방향) 돌아온다
    Edge back = arcEdge(gapArcCenter, ear.first().a, mirrored(ear.first().a), true);
    std::swap(back.a, back.b);
    back.startDeg += back.spanDeg;
    back.spanDeg = -back.spanDeg;
    g.edges << back;
}

// 귀 너비 = kw·a, 귀 옆 모서리 R = kf·a 로 만든 링
Ring ringWith(const RetainingRingSize &s, bool seated, double kw, double kf)
{
    Ring g;
    const double R0 = (seated ? s.d2 : s.d3) / 2.0;
    const double c = std::min(s.b, std::max(0.45 * s.b, s.t));
    const double w = kw * s.a, f = kf * s.a, cr = 0.18 * s.a;
    const double depth = std::fabs(s.d - s.d2) / 2.0;          // 홈 깊이 = 귀가 홈에 가려지는 부분
    g.seatR = R0;
    g.narrow = c;
    g.earW = w;
    QVector<Edge> ear;

    if (s.shaft) {
        const double ro = (2.0 * R0 + s.b + c) / 2.0, e = (s.b - c) / 2.0;   // 바깥 원: 위로 치우침
        // 끼우면 안지름이 d3 → d2 로 커지는 만큼 틈이 벌어진다
        const double gap = 0.4 * s.a + (seated ? M_PI * (s.d2 - s.d3) : 0.0);
        const double xo = gap / 2.0 + w, yb = -(R0 + s.a);
        const double under = (ro + f) * (ro + f) - (xo + f) * (xo + f);
        if (under <= 0.0 || gap / 2.0 >= R0)
            return g;
        const QPointF fc(xo + f, e - std::sqrt(under));        // 귀와 바깥 원 사이 필렛 중심
        const QPointF ec(0.0, e);
        const QPointF T = ec + (fc - ec) * (ro / (ro + f));
        const double yi = -std::sqrt(R0 * R0 - gap * gap / 4.0);
        ear << lineEdge(QPointF(gap / 2, yi), QPointF(gap / 2, yb + cr))
            << arcEdge(QPointF(gap / 2 + cr, yb + cr), QPointF(gap / 2, yb + cr), QPointF(gap / 2 + cr, yb), false)
            << lineEdge(QPointF(gap / 2 + cr, yb), QPointF(xo - cr, yb))
            << arcEdge(QPointF(xo - cr, yb + cr), QPointF(xo - cr, yb), QPointF(xo, yb + cr), false)
            << lineEdge(QPointF(xo, yb + cr), QPointF(xo, fc.y()))
            << arcEdge(fc, QPointF(xo, fc.y()), T, false);
        closeRing(g, ear, ec, QPointF(0, 0));
        // 구멍은 홈에 가려지지 않는 부분의 가운데
        const QPointF h(gap / 2.0 + w / 2.0, -(R0 + depth + (s.a - depth) / 2.0));
        g.holes << h << mirrored(h);
        g.gap = gap;
        g.top = R0 + s.b;
        g.bottom = R0 + s.a;
        g.ok = fc.y() < yi && fc.y() > yb + cr;
    } else {
        const double ri = (2.0 * R0 - s.b - c) / 2.0, ey = (c - s.b) / 2.0;  // 안쪽 원: 아래로 치우침
        const double rh = R0 - depth - (s.a - depth) / 2.0;                  // 구멍 중심 반지름
        // 끼우면 바깥지름이 d3 → d2 로 줄어드는 만큼 틈이 좁아진다
        const double gap = std::max(0.5 * s.a, 0.29 * s.d - w) + (seated ? 0.0 : M_PI * (s.d3 - s.d2));
        const double sn = (gap / 2.0 + w / 2.0) / rh;
        if (rh <= 0.0 || sn >= 0.95 || ri <= f)
            return g;
        const double cs = std::sqrt(1.0 - sn * sn);
        // 귀 좌표 (u = 틈에서 멀어지는 쪽, v = 바깥쪽) → 링 좌표는 origin + u·U + v·V
        const QPointF U(cs, sn), V(sn, -cs);
        const double yt = R0 - s.a;                            // 귀 안쪽 끝의 v
        const double qu = ey * sn, qv = -ey * cs;              // 안쪽 원 중심의 (u, v)
        const double fu = w / 2.0 + f;
        const double under = (ri - f) * (ri - f) - (fu - qu) * (fu - qu);
        if (under <= 0.0)
            return g;
        const double fv = qv + std::sqrt(under);               // 귀와 안쪽 원 사이 필렛 중심의 v
        const QPointF ec(0.0, ey), fc = U * fu + V * fv;
        const QPointF T = ec + (fc - ec) * (ri / (ri - f));
        const double vo = std::sqrt(R0 * R0 - w * w / 4.0);
        const QPointF A = U * (-w / 2) + V * vo, B = U * (-w / 2) + V * (yt + cr), C = U * (-w / 2 + cr) + V * yt;
        const QPointF E = U * (w / 2 - cr) + V * yt, F = U * (w / 2) + V * (yt + cr), H = U * (w / 2) + V * fv;
        ear << lineEdge(A, B)
            << arcEdge(U * (-w / 2 + cr) + V * (yt + cr), B, C, false)
            << lineEdge(C, E)
            << arcEdge(U * (w / 2 - cr) + V * (yt + cr), E, F, false)
            << lineEdge(F, H)
            << arcEdge(fc, H, T, false);
        closeRing(g, ear, ec, QPointF(0, 0));
        const QPointF h = V * rh;
        g.holes << h << mirrored(h);
        g.gap = gap;
        g.earDeg = deg(std::asin(sn));
        g.top = R0;
        g.bottom = R0;
        g.ok = fv > yt + cr && fv < vo && B.x() > 0.0 && C.x() > 0.0 && g.earDeg < 68.0;
    }
    return g;
}

QPointF toWorld(const QPointF &p, const QPointF &origin, double rotDeg)
{
    const double a = gear::deg2rad(rotDeg);
    return origin + QPointF(p.x() * std::cos(a) - p.y() * std::sin(a), p.x() * std::sin(a) + p.y() * std::cos(a));
}

// 선형 치수: 측정점 a·b, 치수선이 지나는 점 at, 치수선 방향 dirDeg (모두 로컬)
MyDimension linearDim(const QPointF &a, const QPointF &b, const QPointF &at, double dirDeg, const QPointF &origin,
                      double rotDeg)
{
    MyDimension m{MyVector(toWorld(a, origin, rotDeg)), MyVector(toWorld(b, origin, rotDeg)),
                  MyVector(toWorld(at, origin, rotDeg)), QString()};
    m.dimensionType = DimensionType::Linear;
    m.useFixedAngle = true;
    m.fixedAngle = std::fmod(dirDeg + rotDeg + 720.0, 360.0);
    return m;
}

// 지름 치수: 원의 중심과 반지름, 글자 자리 at
MyDimension diameterDim(const QPointF &c, double r, const QPointF &at, const QPointF &origin)
{
    MyDimension m{MyVector(origin + c), MyVector(origin + c + QPointF(r, 0.0)), MyVector(origin + at), QString()};
    m.dimensionType = DimensionType::Diametric;
    return m;
}

// 편차 공차. MyDimension 의 하한은 부호가 반대로 저장된다 (-0.02 → +0.02)
void setDeviation(MyDimension &m, double upper, double lower)
{
    m.tolType = ToleranceType::Deviation;
    m.tolUpper = upper;
    m.tolLower = -lower;
}

void setSymmetric(MyDimension &m, double tol)
{
    m.tolType = ToleranceType::Symmetrical;
    m.tolUpper = tol;
    m.tolLower = tol;
}

// 좁은 치수의 글자를 치수선 방향(dirLocal)으로 밀어 보조선·화살표와 겹치지 않게 한다. 들어갈 만큼 넓으면 그대로 둔다
//   chars = 글자 수 어림, unit = 도면 축척 (글자 2.5, 화살표 2 인 기본 치수 스타일 기준)
void slideText(MyDimension &m, const QPointF &at, const QPointF &dirLocal, double value, int chars, double unit,
               const QPointF &origin, double rotDeg)
{
    const double textW = 1.75 * chars * unit;
    if (value > textW + 5.0 * unit)
        return;
    const double shift = value / 2.0 + 4.0 * unit + textW / 2.0;
    m.useCustomTextPos = true;
    m.customTextPos = MyVector(toWorld(at + dirLocal * shift, origin, rotDeg));
}

int textLen(double v) { return QString::number(v, 'g', 6).size(); }

void drawRing(gear::IDrawingSink &sink, const Ring &g, double holeR)
{
    for (int i = 0; i < g.edges.size(); ++i) {
        const Edge &e = g.edges.at(i);
        if (e.arc)
            sink.arc(e.c, e.r, e.startDeg, e.spanDeg, LineKind::Outline);
        else
            sink.line(e.a, e.b, LineKind::Outline);
    }
    for (int i = 0; i < g.holes.size(); ++i)
        sink.circle(g.holes.at(i), holeR, LineKind::Outline);
}

// 축선 십자
void drawCross(gear::IDrawingSink &sink, double left, double right, double up, double down)
{
    sink.line(QPointF(-left, 0), QPointF(right, 0), LineKind::Center);
    sink.line(QPointF(0, -down), QPointF(0, up), LineKind::Center);
}

// 아래쪽 틈에 보이는 원호: 반지름 r, 오른쪽 끝의 x = halfW
void drawGapArc(gear::IDrawingSink &sink, double r, double halfW, LineKind k)
{
    if (halfW <= 0.0 || halfW >= r)
        return;
    const double half = deg(std::asin(halfW / r));
    sink.arc(QPointF(0, 0), r, 270.0 - half, 2.0 * half, k);
}

} // namespace

Ring buildRing(const RetainingRingSize &s, bool seated)
{
    // 귀 너비·모서리 R 은 KS 에 없다. 큰 값부터 넣어 보고 끼운 상태·자유 상태가 모두 성립하는 첫 값을 쓴다
    //   (작은 구멍용 링은 귀가 안쪽 원과 가까워 모서리 R 을 줄여야 한다)
    static const double kWidths[] = {0.85, 0.8, 0.75, 0.7, 0.65, 0.6, 0.55, 0.5};
    static const double kFillets[] = {0.3, 0.2, 0.12};
    for (double kw : kWidths) {
        if (kw * s.a < 1.3 * s.d0)                             // 구멍 둘레 살이 남지 않음
            continue;
        for (double kf : kFillets) {
            const Ring on = ringWith(s, true, kw, kf), off = ringWith(s, false, kw, kf);
            if (on.ok && off.ok)
                return seated ? on : off;
        }
    }
    return Ring();
}

double sectionEndX(const RetainingRingSize &s) { return s.t + std::max(1.6 * s.n, s.n + 0.6); }
double heldPartHeight(const RetainingRingSize &s) { return std::max(1.9 * s.b, 0.2 * s.d); }

double partSideX(const RetainingRingSize &s, double gap)
{
    const Ring g = buildRing(s, false);
    return std::max(g.top, g.bottom) + std::max(4.0 * gap, 0.4 * g.seatR);
}

void draftSection(gear::IDrawingSink &sink, const RetainingRingSize &s, int dir, const QPointF &axisPt)
{
    const double rd = s.d / 2.0, rg = s.d2 / 2.0;
    const double x0 = 0.0, x1 = dir * s.t;                     // 링 (부품 끝면에 닿음)
    const double xi = dir * (s.t - s.m);                       // 홈의 부품 쪽 벽 — 여유는 부품 쪽에 생긴다
    const double ri = s.shaft ? rg + s.b : rg - s.b;           // 링의 홈 반대쪽
    QPainterPath hatch;
    for (int q = 1; q >= -1; q -= 2) {
        const QPointF g0 = axisPt + QPointF(x0, q * rg), g1 = axisPt + QPointF(x1, q * rg);
        const QPointF f0 = axisPt + QPointF(x0, q * ri), f1 = axisPt + QPointF(x1, q * ri);
        // 홈: 바닥의 나머지와 바깥쪽 벽은 링 선과 겹치므로 따로 긋지 않는다
        sink.line(axisPt + QPointF(xi, q * rd), axisPt + QPointF(xi, q * rg), LineKind::Outline);
        sink.line(axisPt + QPointF(xi, q * rg), g0, LineKind::Outline);
        sink.line(g0, g1, LineKind::Outline);
        sink.line(g1, f1, LineKind::Outline);
        sink.line(f1, f0, LineKind::Outline);
        sink.line(f0, g0, LineKind::Outline);
        hatch.addRect(QRectF(g0, f1).normalized());
    }
    if (s.shaft) {                                             // 자르지 않은 축에 보이는 홈 모서리
        sink.line(axisPt + QPointF(xi, rg), axisPt + QPointF(xi, -rg), LineKind::Outline);
        sink.line(axisPt + QPointF(x1, rg), axisPt + QPointF(x1, -rg), LineKind::Outline);
    } else {                                                   // 구멍 안쪽으로 보이는 링 옆면
        sink.line(axisPt + QPointF(x1, ri), axisPt + QPointF(x1, -ri), LineKind::Outline);
    }
    sink.hatch(hatch);
}

void draftSide(gear::IDrawingSink &sink, const RetainingRingSize &s)
{
    const Ring g = buildRing(s, true);
    if (!g.ok)
        return;
    drawRing(sink, g, s.d0 / 2.0);
    if (s.shaft) {
        sink.circle(QPointF(0, 0), s.d / 2.0, LineKind::Thin);              // 축 바깥둘레
        drawGapArc(sink, g.seatR, g.gap / 2.0, LineKind::Outline);          // 틈에 보이는 홈 바닥
    } else {
        // 틈 옆 귀 모서리는 비스듬하므로 반지름마다 끝점이 다르다
        const double a = gear::deg2rad(g.earDeg), w = g.earW / 2.0;
        const double rd = s.d / 2.0, rg = g.seatR;
        drawGapArc(sink, rd, -w * std::cos(a) + std::sqrt(rd * rd - w * w) * std::sin(a), LineKind::Outline);
        drawGapArc(sink, rg, -w * std::cos(a) + std::sqrt(rg * rg - w * w) * std::sin(a), LineKind::Thin);
    }
    const double ext = 0.06 * s.d + 1.0, rx = (s.shaft ? g.top : g.seatR) + ext;
    drawCross(sink, rx, rx, g.top + ext, g.bottom + ext);
}

void draftPart(gear::IDrawingSink &sink, const RetainingRingSize &s, double gap)
{
    const Ring g = buildRing(s, false);
    if (!g.ok)
        return;
    drawRing(sink, g, s.d0 / 2.0);
    const double ext = 0.06 * s.d + 1.0, rx = (s.shaft ? g.top : g.seatR) + ext;
    drawCross(sink, rx, rx, g.top + ext, g.bottom + ext);
    // 옆모습: 위쪽 링 살만 단면
    const double x0 = partSideX(s, gap), x1 = x0 + s.t, yc = g.top - s.b;
    sink.line(QPointF(x0, g.top), QPointF(x1, g.top), LineKind::Outline);
    sink.line(QPointF(x1, g.top), QPointF(x1, -g.bottom), LineKind::Outline);
    sink.line(QPointF(x1, -g.bottom), QPointF(x0, -g.bottom), LineKind::Outline);
    sink.line(QPointF(x0, -g.bottom), QPointF(x0, g.top), LineKind::Outline);
    sink.line(QPointF(x0, yc), QPointF(x1, yc), LineKind::Outline);
    QPainterPath hatch;
    hatch.addRect(QRectF(QPointF(x0, yc), QPointF(x1, g.top)));
    sink.hatch(hatch);
}

QList<MyDimension> sectionDims(const RetainingRingSize &s, int dir, const QPointF &axisPt, const QPointF &origin,
                               double rotDeg, double gap, double step)
{
    QList<MyDimension> out;
    const double unit = gap / 8.0;                             // 도면 축척 (치수 간격 기본값 8)
    const double rd = s.d / 2.0, rg = s.d2 / 2.0;
    const double x1 = dir * s.t, xi = dir * (s.t - s.m), xn = dir * (s.t + s.n), xe = dir * sectionEndX(s);
    // 지름: 축 끝(구멍 입구) 바깥에 홈 지름 → 축·구멍 지름
    double x = xe + dir * gap;
    MyDimension groove = linearDim(axisPt + QPointF(x1, -rg), axisPt + QPointF(x1, rg), axisPt + QPointF(x, 0), 90.0,
                                   origin, rotDeg);
    groove.prefix = QStringLiteral("Ø");
    setDeviation(groove, s.shaft ? 0.0 : s.d2Tol, s.shaft ? -s.d2Tol : 0.0);
    x += dir * step;
    MyDimension nominal = linearDim(axisPt + QPointF(xn, -rd), axisPt + QPointF(xn, rd), axisPt + QPointF(x, 0), 90.0,
                                    origin, rotDeg);
    nominal.prefix = QStringLiteral("Ø");
    // 홈 폭은 위, 끝 여유는 아래 — 붙잡을 부품 높이만큼 비킨다
    const double y = rd + heldPartHeight(s) + gap, yTop = std::max(rd, rg);
    MyDimension width = linearDim(axisPt + QPointF(std::min(xi, x1), yTop), axisPt + QPointF(std::max(xi, x1), yTop),
                                  axisPt + QPointF((xi + x1) / 2.0, y), 0.0, origin, rotDeg);
    setDeviation(width, s.mTol, 0.0);
    slideText(width, axisPt + QPointF((xi + x1) / 2.0, y), QPointF(dir, 0), s.m, textLen(s.m) + 5, unit, origin, rotDeg);
    MyDimension margin = linearDim(axisPt + QPointF(std::min(x1, xn), -rd), axisPt + QPointF(std::max(x1, xn), -rd),
                                   axisPt + QPointF((x1 + xn) / 2.0, -y), 0.0, origin, rotDeg);
    margin.suffix = QObject::tr(" 이상");
    slideText(margin, axisPt + QPointF((x1 + xn) / 2.0, -y), QPointF(dir, 0), s.n, textLen(s.n) + 5, unit, origin, rotDeg);
    out << groove << nominal << width << margin;
    return out;
}

QList<MyDimension> partDims(const RetainingRingSize &s, const QPointF &origin, double gap)
{
    QList<MyDimension> out;
    const Ring g = buildRing(s, false);
    if (!g.ok)
        return out;
    const double unit = gap / 8.0;
    const double R = std::max(g.top, g.bottom), ang = gear::deg2rad(145.0);
    // 끼우기 전 지름 d3 : 왼쪽 위 바깥
    MyDimension dia = diameterDim(QPointF(0, 0), g.seatR, QPointF(std::cos(ang), std::sin(ang)) * (R + 1.5 * gap), origin);
    setSymmetric(dia, s.d3Tol);
    out << dia;
    // 귀 구멍 (오른쪽 귀에서 오른쪽 아래로)
    const QPointF h = g.holes.first();
    MyDimension hole = diameterDim(h, s.d0 / 2.0, h + QPointF(1.6, -1.0) * gap, origin);
    hole.prefix = QStringLiteral("2×");
    hole.suffix = QObject::tr(" 이상");
    out << hole;
    // 귀 높이 a
    if (s.shaft) {
        const double hx = g.holes.last().x();
        const QPointF at(-(R + gap), -(g.seatR + s.a / 2.0));
        MyDimension ear = linearDim(QPointF(hx, -g.bottom), QPointF(hx, -g.seatR), at, 90.0, origin, 0.0);
        slideText(ear, at, QPointF(0, -1), s.a, textLen(s.a), unit, origin, 0.0);
        out << ear;
    } else {
        // 왼쪽 귀의 틈 쪽 모서리를 따라, 치수선은 틈 안쪽
        const double a = gear::deg2rad(g.earDeg), w = g.earW / 2.0;
        const QPointF U(-std::cos(a), std::sin(a)), V(-std::sin(a), -std::cos(a));
        const QPointF at = U * (-w - g.gap / 2.0) + V * (g.seatR - s.a / 2.0);
        MyDimension ear = linearDim(U * (-w) + V * (g.seatR - s.a), U * (-w) + V * g.seatR, at, 90.0 - g.earDeg, origin,
                                    0.0);
        slideText(ear, at, V, s.a, textLen(s.a), unit, origin, 0.0);
        out << ear;
    }
    // 옆모습: 폭 b, 두께 t
    const double x0 = partSideX(s, gap), x1 = x0 + s.t;
    const QPointF atB(x1 + gap, g.top - s.b / 2.0), atT((x0 + x1) / 2.0, -g.bottom - gap);
    MyDimension wide = linearDim(QPointF(x1, g.top - s.b), QPointF(x1, g.top), atB, 90.0, origin, 0.0);
    slideText(wide, atB, QPointF(0, 1), s.b, textLen(s.b), unit, origin, 0.0);
    out << wide;
    MyDimension thick = linearDim(QPointF(x0, -g.bottom), QPointF(x1, -g.bottom), atT, 0.0, origin, 0.0);
    setSymmetric(thick, s.tTol);
    slideText(thick, atT, QPointF(1, 0), s.t, textLen(s.t) + 5, unit, origin, 0.0);
    out << thick;
    return out;
}

} // namespace retring
