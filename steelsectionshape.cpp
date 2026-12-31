#include "steelsectionshape.h"

#include <QtGlobal>
#include <algorithm>
#include <cmath>

using gear::LineKind;

namespace steel {
namespace {

const double kDimGap = 10.0;        // 도형에서 첫 치수선까지 (축척 1 기준)
const double kNameHeight = 3.5;     // 규격 이름 글자 높이

double deg(double rad) { return rad * 180.0 / M_PI; }
double length(const QPointF &p) { return std::hypot(p.x(), p.y()); }
double cross(const QPointF &a, const QPointF &b) { return a.x() * b.y() - a.y() * b.x(); }

Corner corner(double x, double y, double r = 0.0)
{
    Corner c;
    c.p = QPointF(x, y);
    c.r = r;
    return c;
}

// 뒤집은 뒤 90° 단위로 돌린다
QPointF placed(const QPointF &p, const Options &o)
{
    double x = o.mirror ? -p.x() : p.x(), y = p.y();
    const int q = ((o.quarter % 4) + 4) % 4;
    for (int i = 0; i < q; ++i) {
        const double nx = -y;
        y = x;
        x = nx;
    }
    return QPointF(x, y);
}

// 플랜지 안쪽 면의 기울기 (끝에서 웨브로 갈수록 두꺼워짐)
double flangeSlope(const Size &s)
{
    if (s.kind == Kind::I)
        return std::tan(gear::deg2rad(8.0));
    if (s.kind == Kind::TaperChannel)
        return std::tan(gear::deg2rad(5.0));
    return 0.0;
}

// 돌리지 않은 단면
QVector<Corner> baseCorners(const Size &s)
{
    const double h = s.H / 2.0, b = s.B / 2.0, g = flangeSlope(s);
    QVector<Corner> c;
    if (s.isAngle()) {
        c << corner(-b, -h) << corner(b, -h) << corner(b, -h + s.t1, s.r2) << corner(-b + s.t1, -h + s.t1, s.r1)
          << corner(-b + s.t1, h, s.r2) << corner(-b, h);
        return c;
    }
    // 내민 플랜지 길이와 그 끝·뿌리의 두께. t2 는 내민 길이의 가운데에서 잰다
    //   (I형강: 끝에서 (B-t1)/4, ㄷ형강: 끝에서 (B-t1)/2 — 둘 다 내민 길이의 절반)
    const double out = s.isChannel() ? s.B - s.t1 : (s.B - s.t1) / 2.0;
    const double tip = s.t2 - g * out / 2.0, root = s.t2 + g * out / 2.0;
    if (s.isChannel()) {
        const double w = -b + s.t1;
        c << corner(-b, -h) << corner(b, -h) << corner(b, -h + tip, s.r2) << corner(w, -h + root, s.r1)
          << corner(w, h - root, s.r1) << corner(b, h - tip, s.r2) << corner(b, h) << corner(-b, h);
        return c;
    }
    const double w = s.t1 / 2.0;
    c << corner(-b, -h) << corner(b, -h) << corner(b, -h + tip, s.r2) << corner(w, -h + root, s.r1)
      << corner(w, h - root, s.r1) << corner(b, h - tip, s.r2) << corner(b, h) << corner(-b, h)
      << corner(-b, h - tip, s.r2) << corner(-w, h - root, s.r1) << corner(-w, -h + root, s.r1)
      << corner(-b, -h + tip, s.r2);
    return c;
}

// 돌린 뒤의 외곽 크기
QSizeF extent(const Size &s, const Options &o)
{
    return (o.quarter % 2) ? QSizeF(s.H, s.B) : QSizeF(s.B, s.H);
}

// 보는 방향으로 바깥까지 가는 동안 재료에 막히는지. c = 그림에 남는 좌표, d = 보는 방향 좌표
bool blocked(const QVector<Corner> &poly, double c, double d, bool fromTop)
{
    for (int i = 0; i < poly.size(); ++i) {
        const QPointF p = poly.at(i).p, q = poly.at((i + 1) % poly.size()).p;
        const double pc = fromTop ? p.x() : p.y(), qc = fromTop ? q.x() : q.y();
        const double pd = fromTop ? p.y() : p.x(), qd = fromTop ? q.y() : q.x();
        if ((pc > c) == (qc > c))
            continue;
        if (pd + (qd - pd) * (c - pc) / (qc - pc) > d)
            return true;
    }
    return false;
}

bool lessPos(const ViewLine &a, const ViewLine &b) { return a.pos < b.pos; }

// 같은 자리의 선은 하나로 (하나라도 보이면 실선)
void addViewLine(QVector<ViewLine> &lines, double pos, bool visible)
{
    for (int i = 0; i < lines.size(); ++i) {
        if (std::fabs(lines.at(i).pos - pos) < 1e-6) {
            lines[i].visible = lines.at(i).visible || visible;
            return;
        }
    }
    ViewLine v;
    v.pos = pos;
    v.visible = visible;
    lines << v;
}

// 단면이 가로축(정면도)·세로축(평면도)에 대해 대칭인지 → 중심선을 그을지
bool symmetricAcross(const Size &s, const Options &o, bool horizontalAxis)
{
    if (s.isAngle())
        return false;
    if (!s.isChannel())
        return true;
    return (o.quarter % 2 == 0) == horizontalAxis;
}

QPointF pickOffset(const QRectF &r, int pick, const QPointF &centroidPt)
{
    // QRectF 는 y 가 위쪽 + 라서 top() 이 아래쪽 값이다
    const double l = r.left(), c = r.center().x(), rt = r.right();
    const double lo = r.top(), m = r.center().y(), hi = r.bottom();
    switch (pick) {
    case Options::Centroid:     return centroidPt;
    case Options::TopLeft:      return QPointF(l, hi);
    case Options::TopCenter:    return QPointF(c, hi);
    case Options::TopRight:     return QPointF(rt, hi);
    case Options::MiddleLeft:   return QPointF(l, m);
    case Options::MiddleRight:  return QPointF(rt, m);
    case Options::BottomLeft:   return QPointF(l, lo);
    case Options::BottomCenter: return QPointF(c, lo);
    case Options::BottomRight:  return QPointF(rt, lo);
    default:                    return QPointF(c, m);
    }
}

// 가운데 y, 반높이 half 의 파단선 (세로선 + 가운데 지그재그)
void breakLine(gear::IDrawingSink &sink, double x, double y, double half, double gap)
{
    const double over = 0.4 * gap, zx = 0.3 * gap, zy = std::min(0.3 * gap, 0.4 * half);
    const QPointF p[6] = {QPointF(x, y + half + over), QPointF(x, y + zy),        QPointF(x - zx, y + zy * 0.5),
                          QPointF(x + zx, y - zy * 0.5), QPointF(x, y - zy), QPointF(x, y - half - over)};
    for (int i = 0; i < 5; ++i)
        sink.line(p[i], p[i + 1], LineKind::Thin);
}

// 길이 방향 그림. sign = +1 이면 단면 좌표가 커질수록 위, -1 이면 아래
void draftLong(gear::IDrawingSink &sink, const QRectF &r, const QVector<ViewLine> &lines, double sign,
               const Options &o, const Layout &lay, bool centerLine, double unit)
{
    const double y0 = r.center().y(), half = r.height() / 2.0;
    const double m1 = r.center().x() - lay.breakGap / 2.0, m2 = r.center().x() + lay.breakGap / 2.0;
    for (int i = 0; i < lines.size(); ++i) {
        const ViewLine &v = lines.at(i);
        if (!v.visible && !o.hidden)
            continue;
        const LineKind k = v.visible ? LineKind::Outline : LineKind::Phantom;
        const double y = y0 + sign * v.pos;
        if (lay.broken) {
            sink.line(QPointF(r.left(), y), QPointF(m1, y), k);
            sink.line(QPointF(m2, y), QPointF(r.right(), y), k);
        } else {
            sink.line(QPointF(r.left(), y), QPointF(r.right(), y), k);
        }
    }
    sink.line(QPointF(r.left(), y0 - half), QPointF(r.left(), y0 + half), LineKind::Outline);
    sink.line(QPointF(r.right(), y0 - half), QPointF(r.right(), y0 + half), LineKind::Outline);
    if (lay.broken) {
        breakLine(sink, m1, y0, half, lay.breakGap);
        breakLine(sink, m2, y0, half, lay.breakGap);
    }
    if (centerLine)
        sink.line(QPointF(r.left() - 3.0 * unit, y0), QPointF(r.right() + 3.0 * unit, y0), LineKind::Center);
}

// 가로(dirDeg 0)·세로(90) 치수: 측정점 a·b, 치수선이 지나는 점 at
MyDimension linearDim(const QPointF &a, const QPointF &b, const QPointF &at, double dirDeg, const QPointF &origin)
{
    MyDimension m{MyVector(origin + a), MyVector(origin + b), MyVector(origin + at), QString()};
    m.dimensionType = DimensionType::Linear;
    m.useFixedAngle = true;
    m.fixedAngle = dirDeg;
    return m;
}

// 두께 치수: 단면(돌리기 전)의 두 면 위 점 a → b. 글자는 b 의 바깥쪽으로 밀어 화살표와 겹치지 않게 한다
MyDimension thicknessDim(const QPointF &a, const QPointF &b, const Options &o, const QPointF &center,
                         const QPointF &origin, double unit)
{
    const QPointF p = center + placed(a, o), q = center + placed(b, o);
    const QPointF u = (q - p) / length(q - p);
    MyDimension m = linearDim(p, q, (p + q) / 2.0, std::fabs(u.x()) > 0.5 ? 0.0 : 90.0, origin);
    const double t = length(q - p);
    const double textW = 1.75 * QString::number(t, 'g', 6).size() * unit;
    m.useCustomTextPos = true;
    m.customTextPos = MyVector(origin + q + u * (4.0 * unit + textW / 2.0));
    return m;
}

} // namespace

// ───────────────────────── 단면 ─────────────────────────

QVector<Corner> corners(const Size &s, const Options &o)
{
    QVector<Corner> c = baseCorners(s);
    for (int i = 0; i < c.size(); ++i)
        c[i].p = placed(c.at(i).p, o);
    if (o.mirror)
        std::reverse(c.begin(), c.end());       // 뒤집으면 도는 방향이 바뀌므로 반시계로 되돌린다
    return c;
}

QVector<Edge> outline(const QVector<Corner> &c)
{
    const int n = c.size();
    QVector<Edge> arcs(n);
    QVector<double> cut(n, 0.0);                // 꼭짓점에서 접점까지
    for (int i = 0; i < n; ++i) {
        const QPointF p = c.at(i).p, toPrev = c.at((i + n - 1) % n).p - p, toNext = c.at((i + 1) % n).p - p;
        const QPointF u = toPrev / length(toPrev), v = toNext / length(toNext);
        const double half = std::acos(std::clamp(u.x() * v.x() + u.y() * v.y(), -1.0, 1.0)) / 2.0;
        cut[i] = c.at(i).r > 0.0 ? c.at(i).r / std::tan(half) : 0.0;
        Edge &e = arcs[i];
        e.arc = c.at(i).r > 0.0;
        e.a = p + u * cut.at(i);
        e.b = p + v * cut.at(i);
        if (!e.arc)
            continue;
        const QPointF bis = u + v;
        e.r = c.at(i).r;
        e.c = p + bis / length(bis) * (e.r / std::sin(half));
        e.startDeg = deg(std::atan2(e.a.y() - e.c.y(), e.a.x() - e.c.x()));
        const double sweep = 180.0 - deg(2.0 * half);
        e.spanDeg = cross(p - (p + toPrev), toNext) > 0.0 ? sweep : -sweep;   // 볼록한 모서리는 반시계
    }
    QVector<Edge> out;
    for (int i = 0; i < n; ++i) {
        const int j = (i + 1) % n;
        const double side = length(c.at(j).p - c.at(i).p);
        if (cut.at(i) + cut.at(j) > side + 1e-9)
            return QVector<Edge>();
        if (arcs.at(i).arc)
            out << arcs.at(i);
        if (side - cut.at(i) - cut.at(j) > 1e-9) {
            Edge e;
            e.a = arcs.at(i).b;
            e.b = arcs.at(j).a;
            out << e;
        }
    }
    return out;
}

QPainterPath outlinePath(const QVector<Edge> &edges)
{
    QPainterPath path;
    if (edges.isEmpty())
        return path;
    path.moveTo(edges.first().a);
    for (int i = 0; i < edges.size(); ++i) {
        const Edge &e = edges.at(i);
        if (!e.arc) {
            path.lineTo(e.b);
            continue;
        }
        // 해칭 경계는 촘촘한 선분으로 (QPainterPath 의 원호는 각도 방향이 화면 기준이라 헷갈리기 쉽다)
        const int steps = std::max(6, int(std::fabs(e.spanDeg) / 5.0));
        for (int k = 1; k <= steps; ++k) {
            const double a = gear::deg2rad(e.startDeg + e.spanDeg * k / steps);
            path.lineTo(e.c + QPointF(std::cos(a), std::sin(a)) * e.r);
        }
    }
    path.closeSubpath();
    return path;
}

QPointF centroid(const Size &s, const Options &o)
{
    // KS 값은 왼쪽·아래쪽 면에서의 거리 [cm]
    const QPointF p(s.cx > 0.0 ? s.cx * 10.0 - s.B / 2.0 : 0.0, s.cy > 0.0 ? s.cy * 10.0 - s.H / 2.0 : 0.0);
    return placed(p, o);
}

// ───────────────────────── 길이 방향 그림 ─────────────────────────

QVector<ViewLine> viewLines(const QVector<Corner> &c, ViewFrom from)
{
    // 선이 되는 것: 보는 방향과 나란한 면, 볼록한 모서리 (둥근 안쪽 구석은 선이 없다)
    const bool top = from == ViewFrom::Top;
    const double e = 1e-3;
    const int n = c.size();
    QVector<ViewLine> out;
    for (int i = 0; i < n; ++i) {
        const QPointF p = c.at(i).p, a = c.at((i + n - 1) % n).p, b = c.at((i + 1) % n).p;
        const double pos = top ? p.x() : p.y(), next = top ? b.x() : b.y();
        double d = top ? p.y() : p.x();
        if (std::fabs(pos - next) < 1e-9)
            d = std::max(d, top ? b.y() : b.x());               // 면은 보는 쪽에 가까운 끝에서 판단
        else if (cross(p - a, b - p) <= 0.0)
            continue;
        const bool visible = !blocked(c, pos + e, d + e, top) || !blocked(c, pos - e, d + e, top);
        addViewLine(out, pos, visible);
    }
    std::sort(out.begin(), out.end(), lessPos);
    return out;
}

QRectF Layout::bounds() const
{
    return sectionRect.united(frontRect).united(planRect);
}

Layout layoutOf(const Size &s, const Options &o, double unit)
{
    Layout lay;
    const QSizeF ex = extent(s, o);
    const double W = ex.width(), H = ex.height(), big = std::max(W, H);
    // 줄여 그리는 길이는 단면 크기의 세 배쯤. 실제 길이가 그보다 조금만 길면 줄이지 않는다
    double drawn = o.length;
    const double shortLen = std::max(3.0 * big, 60.0 * unit);
    if (o.shorten && o.length > 1.2 * shortLen) {
        drawn = shortLen;
        lay.broken = true;
        lay.breakGap = 0.04 * drawn;
    }
    // 단면도 가운데를 원점으로 놓아 본 뒤 클릭하는 점으로 옮긴다
    const double gapX = std::max(20.0 * unit, 0.4 * big), gapY = std::max(20.0 * unit, 0.3 * big);
    const double x0 = o.section ? W / 2.0 + gapX : 0.0;
    if (o.section)
        lay.sectionRect = QRectF(-W / 2.0, -H / 2.0, W, H);
    if (o.front)
        lay.frontRect = QRectF(x0, -H / 2.0, drawn, H);
    if (o.plan)
        lay.planRect = QRectF(x0, (o.front || o.section) ? H / 2.0 + gapY : 0.0, drawn, W);

    const QPointF g = steel::centroid(s, o);
    QPointF at;
    if (o.section)
        at = pickOffset(lay.sectionRect, o.pick, g);
    else if (o.front)       // 길이 방향 그림의 도심 = 길이 가운데의 도심 높이
        at = pickOffset(lay.frontRect, o.pick, lay.frontRect.center() + QPointF(0.0, g.y()));
    else if (o.plan)
        at = pickOffset(lay.planRect, o.pick, lay.planRect.center() - QPointF(0.0, g.x()));
    lay.section = -at;
    lay.centroid = g - at;
    if (o.section)
        lay.sectionRect.translate(-at);
    if (o.front)
        lay.frontRect.translate(-at);
    if (o.plan)
        lay.planRect.translate(-at);
    return lay;
}

void draft(gear::IDrawingSink &sink, const Size &s, const Options &o, double unit)
{
    const QVector<Corner> c = corners(s, o);
    const Layout lay = layoutOf(s, o, unit);
    if (o.section) {
        const QVector<Edge> edges = outline(c);
        if (o.fill != Options::OutlineOnly)
            sink.hatch(outlinePath(edges).translated(lay.section));
        for (int i = 0; i < edges.size(); ++i) {
            const Edge &e = edges.at(i);
            if (e.arc)
                sink.arc(lay.section + e.c, e.r, e.startDeg, e.spanDeg, LineKind::Outline);
            else
                sink.line(lay.section + e.a, lay.section + e.b, LineKind::Outline);
        }
        const QRectF r = lay.sectionRect;
        const double ext = 3.0 * unit;
        if (symmetricAcross(s, o, true))
            sink.line(QPointF(r.left() - ext, lay.section.y()), QPointF(r.right() + ext, lay.section.y()), LineKind::Center);
        if (symmetricAcross(s, o, false))
            sink.line(QPointF(lay.section.x(), r.top() - ext), QPointF(lay.section.x(), r.bottom() + ext), LineKind::Center);
        if (o.name)     // 치수를 넣으면 플랜지 두께 글자의 위
            sink.textCentered(QPointF(lay.section.x(), r.bottom() + (o.dims ? 17.0 : 8.0) * unit), designation(s), kNameHeight * unit);
    }
    if (o.front)
        draftLong(sink, lay.frontRect, viewLines(c, ViewFrom::Right), 1.0, o, lay, symmetricAcross(s, o, true), unit);
    // 평면도의 아래쪽이 정면도에 가까운 쪽 = 단면의 오른쪽
    if (o.plan)
        draftLong(sink, lay.planRect, viewLines(c, ViewFrom::Top), -1.0, o, lay, symmetricAcross(s, o, false), unit);
    if (o.name && !o.section) {
        const QRectF r = o.plan ? lay.planRect : lay.frontRect;
        sink.textCentered(QPointF(r.center().x(), r.bottom() + 8.0 * unit), designation(s), kNameHeight * unit);
    }
}

QList<MyDimension> dimensions(const Size &s, const Options &o, const QPointF &origin, double unit)
{
    QList<MyDimension> out;
    const Layout lay = layoutOf(s, o, unit);
    const double gap = kDimGap * unit;
    if (o.section) {
        const QRectF r = lay.sectionRect;
        out << linearDim(QPointF(r.left(), r.top()), QPointF(r.left(), r.bottom()),
                         QPointF(r.left() - gap, r.center().y()), 90.0, origin)
            << linearDim(QPointF(r.left(), r.top()), QPointF(r.right(), r.top()),
                         QPointF(r.center().x(), r.top() - gap), 0.0, origin);
        // 두께: 중심선·도심을 피한 자리의 면과 면 사이
        const double b = s.B / 2.0, h = s.H / 2.0;
        if (s.isAngle()) {
            out << thicknessDim(QPointF(-b, 0.3 * h), QPointF(-b + s.t1, 0.3 * h), o, lay.section, origin, unit);
        } else {
            // 플랜지는 바깥쪽이 위나 오른쪽을 보는 것을 골라 글자를 도형 밖에 둔다 (왼쪽·아래는 외곽 치수 자리)
            const QPointF up = placed(QPointF(0.0, 1.0), o);
            const double f = up.x() + up.y() > 0.0 ? 1.0 : -1.0;
            const double y = -0.45 * h, x0 = s.isChannel() ? -b : -s.t1 / 2.0;
            const double xf = b - (s.isChannel() ? (s.B - s.t1) / 2.0 : (s.B - s.t1) / 4.0);   // KS 가 t2 를 재는 자리
            out << thicknessDim(QPointF(x0, y), QPointF(x0 + s.t1, y), o, lay.section, origin, unit)
                << thicknessDim(QPointF(xf, f * (h - s.t2)), QPointF(xf, f * h), o, lay.section, origin, unit);
        }
    }
    const QRectF r = o.front ? lay.frontRect : lay.planRect;
    if (o.front || o.plan) {
        MyDimension m = linearDim(QPointF(r.left(), r.top()), QPointF(r.right(), r.top()),
                                  QPointF(r.center().x(), r.top() - gap), 0.0, origin);
        if (lay.broken)
            m.text = QString::number(o.length, 'g', 8);         // 줄여 그렸으므로 실제 길이를 글자로 적는다
        out << m;
    }
    return out;
}

} // namespace steel
