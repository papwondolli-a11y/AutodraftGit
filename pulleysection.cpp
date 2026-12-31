#include "pulleysection.h"

#include <QObject>
#include <algorithm>
#include <cmath>

using gear::IDrawingSink;
using gear::LineKind;

namespace pulley {

namespace {

const double kEps = 1e-6;

// 모서리 R 을 적용하기 전의 꼭짓점 (r = 0 이면 각진 모서리)
struct Corner {
    double x, y, r;
};

void addCorner(QList<Corner> &list, double x, double y, double r = 0.0)
{
    list << Corner{x, y, r};
}

double lengthOf(const QPointF &v) { return std::hypot(v.x(), v.y()); }

double degOf(const QPointF &v) { return gear::rad2deg(std::atan2(v.y(), v.x())); }

void addLine(QList<Edge> &out, const QPointF &a, const QPointF &b)
{
    if (lengthOf(b - a) < kEps)
        return;
    Edge e;
    e.a = a;
    e.b = b;
    out << e;
}

// 꼭짓점 목록(닫힌 다각형) → 선·원호 목록. R 은 양쪽 변에 접하는 원호로 바꾼다
QList<Edge> roundCorners(const QList<Corner> &cs)
{
    const int n = cs.size();
    QList<QPointF> in, out;       // 꼭짓점마다 원호 시작점·끝점 (각진 모서리는 둘 다 꼭짓점)
    QList<Edge> arcs;
    for (int i = 0; i < n; ++i) {
        const QPointF p(cs.at(i).x, cs.at(i).y);
        const QPointF prev(cs.at((i + n - 1) % n).x, cs.at((i + n - 1) % n).y);
        const QPointF next(cs.at((i + 1) % n).x, cs.at((i + 1) % n).y);
        Edge e;
        if (cs.at(i).r > kEps) {
            const QPointF u = (prev - p) / lengthOf(prev - p);
            const QPointF v = (next - p) / lengthOf(next - p);
            const double th = std::acos(std::clamp(u.x() * v.x() + u.y() * v.y(), -1.0, 1.0));
            // 접점 거리: 이웃 변 절반을 넘지 않게 줄인다
            const double t = std::min({cs.at(i).r / std::tan(th / 2.0), lengthOf(prev - p) / 2.0,
                                       lengthOf(next - p) / 2.0});
            const QPointF mid = (u + v) / lengthOf(u + v);
            e.arc = true;
            e.r = t * std::tan(th / 2.0);
            e.a = p + u * t;
            e.b = p + v * t;
            e.c = p + mid * (e.r / std::sin(th / 2.0));
            e.startDeg = degOf(e.a - e.c);
            e.spanDeg = degOf(e.b - e.c) - e.startDeg;
            if (e.spanDeg > 180.0)  e.spanDeg -= 360.0;   // 항상 짧은 쪽 원호
            if (e.spanDeg < -180.0) e.spanDeg += 360.0;
        } else {
            e.a = e.b = p;
        }
        in << e.a;
        out << e.b;
        arcs << e;
    }
    QList<Edge> result;
    for (int i = 0; i < n; ++i) {
        if (arcs.at(i).arc)
            result << arcs.at(i);
        addLine(result, out.at(i), in.at((i + 1) % n));
    }
    return result;
}

// 선·원호 목록 → 닫힌 경로. 원호는 짧은 선분으로 나눈다 (해치 저장·DXF 가 다각형 경계로 다루기 쉬움)
QPainterPath closedPath(const QList<Edge> &edges)
{
    QPolygonF pts;
    for (int i = 0; i < edges.size(); ++i) {
        const Edge &e = edges.at(i);
        pts << e.a;
        if (!e.arc)
            continue;
        const int n = std::max(4, int(std::ceil(std::fabs(e.spanDeg) / 7.5)));
        for (int k = 1; k < n; ++k) {
            const double a = gear::deg2rad(e.startDeg + e.spanDeg * k / n);
            pts << e.c + QPointF(e.r * std::cos(a), e.r * std::sin(a));
        }
    }
    QPainterPath path;
    path.addPolygon(pts);
    path.closeSubpath();
    return path;
}

// 단면 한쪽 끝의 꼭짓점: 구멍 → 보스 끝 → 몸통 면 → 림 순서 (side: −1 왼쪽, +1 오른쪽)
QList<Corner> sideCorners(const Shape &s, int side, double rb)
{
    QList<Corner> c;
    addCorner(c, s.hubEnd(side), rb);
    if (s.hubStep(side)) {
        addCorner(c, s.hubEnd(side), s.hubR);
        addCorner(c, s.bodyFace(side), s.hubR);
    }
    if (s.rimStep(side)) {
        addCorner(c, s.bodyFace(side), s.rimInnerR);
        addCorner(c, side * s.width / 2.0, s.rimInnerR);
    }
    return c;
}

// 단면 반쪽의 꼭짓점. sign = +1 위, −1 아래. rb = 구멍 쪽 반지름 (위쪽은 키홈 바닥)
QList<Corner> halfCorners(const Shape &s, double sign, double rb)
{
    const double hb = s.width / 2.0;
    const double tg = std::tan(gear::deg2rad(s.alphaDeg / 2.0));
    const double wb = s.groove.l0 - 2.0 * s.groove.k0 * tg;     // 홈 바닥 폭
    const double r1 = s.groove.r1(), r2 = s.groove.r2(), r3 = s.groove.r3();

    QList<Corner> c = sideCorners(s, -1, rb);
    addCorner(c, -hb, s.re, r3);
    for (int i = 0; i < s.centers.size(); ++i) {
        const double x = s.centers.at(i);
        addCorner(c, x - s.topWidth / 2.0, s.re, r1);
        addCorner(c, x - wb / 2.0, s.rg, r2);
        addCorner(c, x + wb / 2.0, s.rg, r2);
        addCorner(c, x + s.topWidth / 2.0, s.re, r1);
    }
    addCorner(c, hb, s.re, r3);
    const QList<Corner> right = sideCorners(s, 1, rb);
    for (int i = right.size() - 1; i >= 0; --i)                  // 오른쪽은 림에서 구멍 쪽으로
        c << right.at(i);
    for (int i = 0; i < c.size(); ++i)
        c[i].y *= sign;
    return c;
}

void draftEdges(IDrawingSink &sink, const QList<Edge> &edges, const QPointF &c)
{
    for (int i = 0; i < edges.size(); ++i) {
        const Edge &e = edges.at(i);
        if (e.arc)
            sink.arc(c + e.c, e.r, e.startDeg, e.spanDeg, LineKind::Outline);
        else
            sink.line(c + e.a, c + e.b, LineKind::Outline);
    }
}

double roundHalf(double v) { return std::round(v * 2.0) / 2.0; }
double floorHalf(double v) { return std::floor(v * 2.0 + kEps) / 2.0; }

// KS II 형의 왼쪽 돌출 s1 은 모든 크기에서 15
const double kFormIIProjection = 15.0;

// 축 방향 구간
struct Range {
    double a = 0.0, b = 0.0;
    double length() const { return b - a; }
};

// 보스의 축 방향 자리 (풀리 폭 가운데 = 0, 뒤집기 전)
Range hubRange(const Spec &s, double width)
{
    const double hb = width / 2.0, len = s.hubLen > 0.0 ? s.hubLen : width;
    Range r;
    switch (s.hubPos) {
    case HubPos::FormI:   r.a = hb - len;                 break;   // 오른쪽 끝면 맞춤
    case HubPos::FormII:  r.a = -hb - kFormIIProjection;  break;
    case HubPos::FormIII:
    case HubPos::FormIV:  r.a = -hb;                      break;   // 왼쪽 끝면 맞춤
    case HubPos::Offset:  r.a = -hb - s.hubOut;           break;
    default:              r.a = -len / 2.0;               break;   // 가운데·V 형
    }
    r.b = r.a + len;
    return r;
}

// 보스와 림이 축 방향으로 겹치는 구간 (몸통은 이 안에만 놓을 수 있다)
Range overlapWithRim(const Range &hub, double width)
{
    Range r;
    r.a = std::max(hub.a, -width / 2.0);
    r.b = std::min(hub.b, width / 2.0);
    return r;
}

Range flipped(const Range &r)
{
    Range f;
    f.a = -r.b;
    f.b = -r.a;
    return f;
}

} // namespace

HubPos hubPosFromForm(const QString &form)
{
    if (form == QLatin1String("I"))   return HubPos::FormI;
    if (form == QLatin1String("II"))  return HubPos::FormII;
    if (form == QLatin1String("III")) return HubPos::FormIII;
    if (form == QLatin1String("IV"))  return HubPos::FormIV;
    if (form == QLatin1String("V"))   return HubPos::FormV;
    return HubPos::Center;
}

QString hubFormName(HubPos p)
{
    switch (p) {
    case HubPos::FormI:   return QStringLiteral("I");
    case HubPos::FormII:  return QStringLiteral("II");
    case HubPos::FormIII: return QStringLiteral("III");
    case HubPos::FormIV:  return QStringLiteral("IV");
    case HubPos::FormV:   return QStringLiteral("V");
    default:              return QString();
    }
}

bool Shape::hubStep(int side) const
{
    return hubR > 0.0 && side * (hubEnd(side) - bodyFace(side)) > kEps;
}

bool Shape::rimStep(int side) const
{
    return rimInnerR > 0.0 && width / 2.0 - side * bodyFace(side) > kEps;
}

Spec autoBody(const Spec &in)
{
    Spec s = in;
    const int gi = vPulleyGrooveIndex(s.type);
    if (gi < 0)
        return s;
    const VPulleyGroove &g = kVPulleyGrooves().at(gi);
    const double width = (s.grooves - 1) * g.e + 2.0 * g.f;
    s.hubDia = std::ceil(std::max(s.bore * 1.75, s.bore + 6.0));       // 기어 도구와 같은 추천 보스 지름
    s.rimInnerDia = std::floor(s.dp - 2.0 * g.k0 - 2.0 * g.rim);       // 홈 바닥 아래로 림 두께만큼
    const VPulleyBody *ks = vPulleyKsBody(s.type, s.grooves, s.dp);
    if (ks) {
        if (s.bore <= ks->shaftMax + kEps)
            s.hubDia = ks->hubDia;
        s.rimInnerDia = s.dp + 2.0 * g.k - 2.0 * ks->rimHeight;
        s.hubLen = ks->hubLen;
    }
    if (s.hubPos == HubPos::Auto)
        s.hubPos = (ks && !ks->forms.isEmpty()) ? hubPosFromForm(ks->forms.first()) : HubPos::Center;
    const double overlap = overlapWithRim(hubRange(s, width), width).length();
    const double room = (s.rimInnerDia - s.hubDia) / 2.0;              // 보스와 림 사이 자리
    const bool web = (s.body == BodyMode::Web) ? room > 3.0
                                               : (s.body == BodyMode::Auto && room >= 1.6 * g.rim);
    const double thk = std::min(width * 0.5, 2.0 * g.rim);
    s.webThk = web ? (thk <= overlap ? roundHalf(thk) : floorHalf(overlap)) : 0.0;   // 웹은 보스 위에만 놓는다
    if (!web && overlap >= width - kEps)
        s.rimInnerDia = 0.0;                   // 평판형이고 보스가 들어간 쪽도 없음 → 파인 곳 없음
    return s;
}

Shape buildShape(const Spec &p)
{
    Shape s;
    const int gi = vPulleyGrooveIndex(p.type);
    if (gi < 0) {
        s.notes << QObject::tr("홈 규격 %1 을(를) 찾을 수 없습니다").arg(p.type);
        return s;
    }
    const VPulleyGroove &g = kVPulleyGrooves().at(gi);
    s.groove = g;
    const int count = (g.e > 0.0) ? std::max(1, p.grooves) : 1;        // 피치 규격이 없는 M형은 1개만
    if (count != p.grooves)
        s.notes << QObject::tr("%1형은 홈 사이 피치 규격이 없어 홈 1개만 씁니다").arg(g.type);
    if (p.dp < g.minDp - kEps)
        s.notes << QObject::tr("%1형 호칭지름은 규격표에서 %2 mm 이상입니다").arg(g.type).arg(g.minDp);

    s.alphaDeg = g.angleFor(p.dp);
    const double tg = std::tan(gear::deg2rad(s.alphaDeg / 2.0));
    s.topWidth = g.l0 + 2.0 * g.k * tg;
    s.width = (count - 1) * g.e + 2.0 * g.f;
    s.rp = p.dp / 2.0;
    s.re = s.rp + g.k;
    s.rg = s.rp - g.k0;
    s.r0 = p.bore / 2.0;
    for (int i = 0; i < count; ++i)
        s.centers << -s.width / 2.0 + g.f + i * g.e;

    if (p.keyway) {
        s.key = ksParallelKeywayFor(p.bore);
        if (!s.key.valid())
            s.notes << QObject::tr("키홈: 구멍 지름 %1 에 맞는 KS 평행키가 없습니다 (6 초과 130 이하)").arg(p.bore);
    }
    const double rKey = s.r0 + s.key.t2;                               // 키홈 바닥 (키홈이 없으면 구멍)
    if (p.bore <= 0.0 || rKey >= s.rg - 2.0) {
        s.notes << QObject::tr("축 구멍이 너무 큽니다 (구멍·키홈과 홈 바닥 사이 살이 2 mm 이상이어야 함)");
        return s;
    }

    const double hb = s.width / 2.0;
    const double rh = p.hubDia / 2.0, ri = p.rimInnerDia / 2.0;
    const bool hubFits = rh > rKey + kEps && rh < s.rg;
    const Range hub = hubRange(p, s.width);
    const Range over = overlapWithRim(hub, s.width);
    if (over.length() < std::min(4.0, s.width / 4.0) - kEps) {
        s.notes << QObject::tr("보스와 림이 겹치는 길이가 너무 짧습니다 (보스 위치 또는 보스 길이를 바꾸세요)");
        return s;
    }

    // 웹형: 키홈 < 보스 < 림 안지름 < 홈 바닥, 웹 두께 < 풀리 폭, 웹은 보스 위에만
    const bool wantWeb = p.body != BodyMode::Flat && p.webThk > 0.0;
    s.web = wantWeb && hubFits && ri > rh + kEps && ri < s.rg - 1.0 && p.webThk < s.width - kEps &&
            p.webThk <= over.length() + kEps;
    if ((wantWeb || p.body == BodyMode::Web) && !s.web)
        s.notes << QObject::tr("웹을 낼 자리가 없거나 웹 치수가 맞지 않아 평판형으로 그립니다");

    Range bore = hub, body = over;
    if (s.web) {
        // 웹은 림 가운데에 둔다. 보스가 그 자리를 받치지 못하면 보스 쪽으로 옮긴다 (KS 에 웹 위치 치수는 없음)
        const double half = p.webThk / 2.0;
        const double c = std::min(std::max(0.0, over.a + half), over.b - half);
        s.webMoved = std::fabs(c) > kEps;
        body.a = c - half;
        body.b = c + half;
    } else {
        // 평판형: 보스가 튀어나온 쪽은 보스 지름, 들어간 쪽은 림 안지름이 있어야 그릴 수 있다. 안 맞으면 그쪽을 림 끝면에 맞춘다
        const bool out = hub.a < -hb - kEps || hub.b > hb + kEps;
        const bool in = hub.a > -hb + kEps || hub.b < hb - kEps;
        const bool rimFits = ri > rKey + 2.0 && ri < s.rg - 1.0;
        if (out && !hubFits) {
            s.notes << QObject::tr("보스 지름이 맞지 않아 튀어나온 보스를 빼고 그립니다");
            bore = over;
        }
        if (in && !rimFits) {
            s.notes << QObject::tr("림 안지름이 맞지 않아 보스가 들어간 쪽을 림 끝면까지 채워 그립니다");
            bore.a = std::min(bore.a, -hb);
            bore.b = std::max(bore.b, hb);
            body.a = -hb;
            body.b = hb;
        }
    }
    if (p.hubFlip) {
        bore = flipped(bore);
        body = flipped(body);
    }
    s.hubL = bore.a;
    s.hubRt = bore.b;
    s.bodyL = body.a;
    s.bodyRt = body.b;
    s.hubR = rh;
    s.rimInnerR = std::max(0.0, ri);
    if (!s.hubStep(-1) && !s.hubStep(1))
        s.hubR = 0.0;                          // 보이는 보스 단이 없음
    if (!s.rimStep(-1) && !s.rimStep(1))
        s.rimInnerR = 0.0;
    if (s.hubR > 0.0 && s.hubR - rKey < 2.0)
        s.notes << QObject::tr("키홈 바닥과 보스 바깥 사이 살 두께가 2 mm 보다 얇습니다");

    s.upperEdges = roundCorners(halfCorners(s, 1.0, rKey));
    s.lowerEdges = roundCorners(halfCorners(s, -1.0, s.r0));
    s.upper = closedPath(s.upperEdges);
    s.lower = closedPath(s.lowerEdges);
    return s;
}

void draftSection(IDrawingSink &sink, const Shape &s, const QPointF &c)
{
    if (!s.ok())
        return;
    QPainterPath both = s.upper;
    both.addPath(s.lower);
    both.translate(c);
    sink.hatch(both);

    draftEdges(sink, s.upperEdges, c);
    draftEdges(sink, s.lowerEdges, c);

    const double hb = s.width / 2.0;
    for (int side = -1; side <= 1; side += 2) {
        // 축 구멍 양 끝: 위·아래 단면을 잇는 세로선
        const double xe = s.hubEnd(side), xr = side * hb;
        sink.line(c + QPointF(xe, -s.r0), c + QPointF(xe, s.r0 + s.key.t2), LineKind::Outline);
        if (s.rimStep(side)) {
            // 절단면 뒤쪽에 남은 림의 끝면: 보스가 들어간 쪽은 림 안쪽 전체, 아니면 보스와 림 사이로만 보인다
            if (s.hubProjection(side) < -kEps) {
                sink.line(c + QPointF(xr, -s.rimInnerR), c + QPointF(xr, s.rimInnerR), LineKind::Outline);
            } else {
                sink.line(c + QPointF(xr, s.hubR), c + QPointF(xr, s.rimInnerR), LineKind::Outline);
                sink.line(c + QPointF(xr, -s.rimInnerR), c + QPointF(xr, -s.hubR), LineKind::Outline);
            }
        }
        // 피치선: 가는 1점 쇄선, 외형 밖으로 조금
        const double ext = std::max(2.0, 0.05 * s.width);
        sink.line(c + QPointF(-hb - ext, side * s.rp), c + QPointF(hb + ext, side * s.rp), LineKind::Center);
    }
    // 키홈 모서리선: 키홈 옆벽(±b/2)과 구멍면이 만나는 선
    if (s.key.valid() && s.key.b / 2.0 < s.r0) {
        const double yk = std::sqrt(s.r0 * s.r0 - s.key.b * s.key.b / 4.0);
        sink.line(c + QPointF(s.hubL, yk), c + QPointF(s.hubRt, yk), LineKind::Outline);
    }
    // 축 중심선
    sink.line(c + QPointF(s.minX() - 3.0, 0.0), c + QPointF(s.maxX() + 3.0, 0.0), LineKind::Center);
}

void draftSide(IDrawingSink &sink, const Shape &s, const QPointF &c)
{
    if (!s.ok())
        return;
    sink.circle(c, s.re, LineKind::Outline);
    sink.circle(c, s.rp, LineKind::Center);
    if (s.rimStep(1))
        sink.circle(c, s.rimInnerR, LineKind::Outline);
    if (s.hubStep(1))
        sink.circle(c, s.hubR, LineKind::Outline);
    if (s.key.valid() && s.key.b / 2.0 < s.r0) {
        // 구멍: 키홈 자리를 뺀 원호 + 키홈 세 변
        const double h = s.key.b / 2.0, y = std::sqrt(s.r0 * s.r0 - h * h), top = s.r0 + s.key.t2;
        const double half = gear::rad2deg(std::asin(h / s.r0));
        sink.arc(c, s.r0, 90.0 + half, 360.0 - 2.0 * half, LineKind::Outline);
        sink.line(c + QPointF(-h, y), c + QPointF(-h, top), LineKind::Outline);
        sink.line(c + QPointF(-h, top), c + QPointF(h, top), LineKind::Outline);
        sink.line(c + QPointF(h, top), c + QPointF(h, y), LineKind::Outline);
    } else {
        sink.circle(c, s.r0, LineKind::Outline);
    }
    const double L = s.re + 3.0;
    sink.line(c + QPointF(-L, 0.0), c + QPointF(L, 0.0), LineKind::Center);
    sink.line(c + QPointF(0.0, -L), c + QPointF(0.0, L), LineKind::Center);
}

} // namespace pulley
