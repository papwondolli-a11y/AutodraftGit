#include "coilspringshape.h"

#include <QCoreApplication>
#include <QPainterPath>
#include <QtMath>
#include <algorithm>
#include <cmath>

using gear::LineKind;

namespace spring {
namespace {

const double kDimGap    = 12.0;     // 몸체에서 치수선까지 (축척 1 기준, 아래도 같다)
const double kTableGap  = 34.0;     // 몸체에서 요목표까지
const double kRowHeight = 7.0;
const double kTextH     = 3.0;
const double kColumn[3] = {46.0, 17.0, 42.0};

QString tr(const char *text) { return QCoreApplication::translate("CoilSpring", text); }

double dot(const QPointF &a, const QPointF &b) { return a.x() * b.x() + a.y() * b.y(); }
double cross(const QPointF &a, const QPointF &b) { return a.x() * b.y() - a.y() * b.x(); }
double norm(const QPointF &a) { return std::hypot(a.x(), a.y()); }

QString num(double v, int decimals = 2)
{
    QString s = QString::number(v, 'f', decimals);
    if (s.contains(QLatin1Char('.'))) {
        while (s.endsWith(QLatin1Char('0'))) s.chop(1);
        if (s.endsWith(QLatin1Char('.'))) s.chop(1);
    }
    return s;
}

// 하중·응력·상수: 유효숫자 3자리, 100 을 넘으면 정수
QString sig3(double v)
{
    if (v >= 100.0)
        return QString::number(qRound64(v));
    const int decimals = v >= 10.0 ? 1 : v >= 1.0 ? 2 : 3;
    return QString::number(v, 'f', decimals);
}

// ───────────────────────── 나선 ─────────────────────────

// 감은 수 turn 에서 선 중심의 높이. 자리 부분은 자리 피치, 유효 부분은 피치 p 로 올라간다
double heightAt(const Spec &s, const Result &r, double turn)
{
    const double seatPitch = r.closed ? s.d : r.pitch;
    const double a = std::min(turn, s.seat);
    const double b = std::clamp(turn - s.seat, 0.0, s.active);
    const double c = std::max(0.0, turn - s.seat - s.active);
    return r.tip - s.d / 2.0 + (a + c) * seatPitch + b * r.pitch;
}

struct Node {
    double  turn = 0.0;
    QPointF p;                  // (x, z)
    bool    side = false;       // 코일의 왼쪽·오른쪽 끝에 있는 점인지
};

// 반 바퀴마다 꺾이는 점
QVector<Node> nodes(const Spec &s, const Result &r)
{
    QVector<Node> out;
    for (int i = 0; i / 2.0 < r.turns - 1e-9; ++i) {
        Node n;
        n.turn = i / 2.0;
        n.p = QPointF(i % 2 ? -r.mean / 2.0 : r.mean / 2.0, heightAt(s, r, n.turn));
        n.side = true;
        out.append(n);
    }
    Node last;
    last.turn = r.turns;
    last.p = QPointF(r.mean / 2.0 * std::cos(2.0 * M_PI * r.turns), heightAt(s, r, r.turns));
    last.side = std::fabs(std::fabs(last.p.x()) - r.mean / 2.0) < 1e-6 * r.mean;
    out.append(last);
    return out;
}

// 생략할 때 남기는 범위: 양 끝에서 자리 감김 + 유효 1.5 바퀴
double keepLow(const Spec &s) { return s.seat + 1.5; }
double keepHigh(const Spec &s, const Result &r) { return r.turns - s.seat - 1.5; }

// ───────────────────────── 가려진 선 지우기 ─────────────────────────

// 끝이 둥근 막대 (a == b 면 원). 나중 것이 앞에 있다
struct Bar {
    QPointF a, b;
    double  r = 0.0;
};

double distanceTo(const Bar &c, const QPointF &p)
{
    const QPointF u = c.b - c.a;
    const double l2 = dot(u, u);
    const double t = l2 > 0.0 ? std::clamp(dot(p - c.a, u) / l2, 0.0, 1.0) : 0.0;
    return norm(p - (c.a + u * t));
}

// 선분 또는 원호 하나. t = 0..1
struct Piece {
    bool    arc = false;
    QPointF a, b;               // 선분
    QPointF c;                  // 원호 중심
    double  r = 0.0, start = 0.0, span = 0.0;   // 라디안, 반시계 +
    QPointF at(double t) const
    {
        if (!arc)
            return a + (b - a) * t;
        const double w = start + span * t;
        return c + QPointF(std::cos(w), std::sin(w)) * r;
    }
};

void addCut(QVector<double> &cuts, double t)
{
    if (t > 1e-9 && t < 1.0 - 1e-9)
        cuts.append(t);
}

// 무한 직선 (p + k·u) 과 만나는 자리
void cutByLine(const Piece &e, const QPointF &p, const QPointF &u, QVector<double> &cuts)
{
    if (!e.arc) {
        const QPointF v = e.b - e.a;
        const double den = cross(v, u);
        if (std::fabs(den) > 1e-12 * norm(v) * norm(u))
            addCut(cuts, cross(p - e.a, u) / den);
        return;
    }
    const double l = norm(u);
    const QPointF n(-u.y() / l, u.x() / l);
    const double h = dot(p - e.c, n);
    if (std::fabs(h) >= e.r)
        return;
    const double mid = std::atan2(n.y(), n.x()), half = std::acos(h / e.r);
    const double angles[2] = {mid - half, mid + half};
    for (int i = 0; i < 2; ++i) {
        const double w = std::fmod(std::fmod(angles[i] - e.start, 2.0 * M_PI) + 2.0 * M_PI, 2.0 * M_PI);
        addCut(cuts, w / e.span);
    }
}

void cutByCircle(const Piece &e, const QPointF &c, double r, QVector<double> &cuts)
{
    if (!e.arc) {
        const QPointF v = e.b - e.a, w = e.a - c;
        const double A = dot(v, v), B = dot(v, w), C = dot(w, w) - r * r, disc = B * B - A * C;
        if (A <= 0.0 || disc <= 0.0)
            return;
        addCut(cuts, (-B - std::sqrt(disc)) / A);
        addCut(cuts, (-B + std::sqrt(disc)) / A);
        return;
    }
    const QPointF v = c - e.c;
    const double l = norm(v);
    if (l < 1e-9 || l >= r + e.r || l <= std::fabs(r - e.r))
        return;
    // 두 원의 공통 현은 중심선에 수직인 직선이다
    const double k = (l * l + e.r * e.r - r * r) / (2.0 * l);
    cutByLine(e, e.c + v * (k / l), QPointF(-v.y(), v.x()), cuts);
}

void cutByBar(const Piece &e, const Bar &c, QVector<double> &cuts)
{
    cutByCircle(e, c.a, c.r, cuts);
    const QPointF u = c.b - c.a;
    const double l = norm(u);
    if (l < 1e-12)
        return;
    cutByCircle(e, c.b, c.r, cuts);
    const QPointF n(-u.y() / l * c.r, u.x() / l * c.r);
    cutByLine(e, c.a + n, u, cuts);
    cutByLine(e, c.a - n, u, cuts);
}

// 도면 좌표로 바꿔 내보낸다
void emitPiece(gear::IDrawingSink &sink, const Spec &s, const Piece &e, double t0, double t1, LineKind k)
{
    if (!e.arc) {
        const QPointF a = e.at(t0), b = e.at(t1);
        sink.line(toDrawing(s, a.x(), a.y()), toDrawing(s, b.x(), b.y()), k);
        return;
    }
    const double turn = s.horizontal ? -90.0 : 0.0;
    const QPointF c = toDrawing(s, e.c.x(), e.c.y());
    if (e.span > 2.0 * M_PI - 1e-9 && t0 < 1e-9 && t1 > 1.0 - 1e-9)
        sink.circle(c, e.r, k);
    else
        sink.arc(c, e.r, qRadiansToDegrees(e.start + e.span * t0) + turn, qRadiansToDegrees(e.span * (t1 - t0)), k);
}

// index 번 막대의 외곽선 조각을 앞의 막대와 끝면으로 잘라 보이는 부분만 내보낸다
void emitVisible(gear::IDrawingSink &sink, const Spec &s, const Piece &e, const QVector<Bar> &bars, int index)
{
    const double eps = 1e-6 * s.d;
    const QPointF ux(1.0, 0.0);
    QVector<double> cuts;
    cuts << 0.0 << 1.0;
    cutByLine(e, QPointF(0.0, 0.0), ux, cuts);
    cutByLine(e, QPointF(0.0, s.freeLen), ux, cuts);
    for (int i = index + 1; i < bars.size(); ++i)
        cutByBar(e, bars.at(i), cuts);
    std::sort(cuts.begin(), cuts.end());

    double from = -1.0;         // 보이기 시작한 자리 (음수 = 안 보이는 중)
    for (int i = 0; i + 1 < cuts.size(); ++i) {
        if (cuts.at(i + 1) - cuts.at(i) < 1e-9)
            continue;
        // 자리 감김은 원끼리 한 점에서 맞닿는다. 한 점만 보면 그 접점에 걸려 통째로 가려진 것으로
        // 잘못 볼 수 있으므로 두 점을 보고 하나라도 보이면 보이는 조각으로 친다.
        const double at[2] = {0.5, 0.3};
        bool seen = false;
        for (int k = 0; !seen && k < 2; ++k) {
            const QPointF m = e.at(cuts.at(i) + (cuts.at(i + 1) - cuts.at(i)) * at[k]);
            seen = m.y() > -eps && m.y() < s.freeLen + eps;
            // 앞 막대의 경계와 겹치는 선도 뺀다 (앞 막대가 같은 자리에 그린다)
            for (int j = index + 1; seen && j < bars.size(); ++j)
                seen = distanceTo(bars.at(j), m) > bars.at(j).r + eps;
        }
        if (seen && from < 0.0)
            from = cuts.at(i);
        if (!seen && from >= 0.0) {
            emitPiece(sink, s, e, from, cuts.at(i), LineKind::Outline);
            from = -1.0;
        }
    }
    if (from >= 0.0)
        emitPiece(sink, s, e, from, 1.0, LineKind::Outline);
}

void emitBar(gear::IDrawingSink &sink, const Spec &s, const QVector<Bar> &bars, int index)
{
    const Bar &c = bars.at(index);
    const QPointF u = c.b - c.a;
    const double l = norm(u);
    Piece e;
    if (l < 1e-9) {                                 // 단면의 원
        e.arc = true;
        e.c = c.a;
        e.r = c.r;
        e.span = 2.0 * M_PI;
        emitVisible(sink, s, e, bars, index);
        return;
    }
    const QPointF n(-u.y() / l * c.r, u.x() / l * c.r);
    e.a = c.a + n;
    e.b = c.b + n;
    emitVisible(sink, s, e, bars, index);
    e.a = c.a - n;
    e.b = c.b - n;
    emitVisible(sink, s, e, bars, index);
    const double w = std::atan2(n.y(), n.x());
    e.arc = true;
    e.r = c.r;
    e.span = M_PI;
    e.c = c.a;
    e.start = w;                                    // 시작 쪽 둥근 끝
    emitVisible(sink, s, e, bars, index);
    e.c = c.b;
    e.start = w + M_PI;
    emitVisible(sink, s, e, bars, index);
}

// 연삭한 끝면: 재료가 있는 곳만 선을 긋는다
void emitGroundFace(gear::IDrawingSink &sink, const Spec &s, const Result &r, const QVector<Bar> &bars, double z)
{
    Piece e;
    e.a = QPointF(-r.outer, z);
    e.b = QPointF(r.outer, z);
    QVector<double> cuts;
    cuts << 0.0 << 1.0;
    for (int i = 0; i < bars.size(); ++i)
        cutByBar(e, bars.at(i), cuts);
    std::sort(cuts.begin(), cuts.end());
    double from = -1.0;
    for (int i = 0; i + 1 < cuts.size(); ++i) {
        if (cuts.at(i + 1) - cuts.at(i) < 1e-9)
            continue;
        const QPointF m = e.at((cuts.at(i) + cuts.at(i + 1)) / 2.0);
        bool inside = false;
        for (int j = 0; !inside && j < bars.size(); ++j)
            inside = distanceTo(bars.at(j), m) < bars.at(j).r - 1e-6 * s.d;
        if (inside && from < 0.0)
            from = cuts.at(i);
        if (!inside && from >= 0.0) {
            emitPiece(sink, s, e, from, cuts.at(i), LineKind::Outline);
            from = -1.0;
        }
    }
}

// 단면 원의 해칭 자리. 끝면을 넘는 부분은 잘라 낸다
QPainterPath sectionPath(const Spec &s, const QPointF &c)
{
    const double r = s.d / 2.0, turn = s.horizontal ? -90.0 : 0.0;
    double a0 = -90.0, a1 = 270.0;                  // 남는 각도 범위 (반시계, 도)
    if (c.y() - r < -1e-9) {                        // 아래 끝면이 자른다
        const double w = qRadiansToDegrees(std::asin(std::clamp(-c.y() / r, -1.0, 1.0)));
        a0 = w;
        a1 = 180.0 - w;
    } else if (c.y() + r > s.freeLen + 1e-9) {      // 위 끝면이 자른다
        const double w = qRadiansToDegrees(std::asin(std::clamp((s.freeLen - c.y()) / r, -1.0, 1.0)));
        a0 = 180.0 - w;
        a1 = 360.0 + w;
    }
    const QPointF m = toDrawing(s, c.x(), c.y());
    const QRectF box(m.x() - r, m.y() - r, 2.0 * r, 2.0 * r);
    QPainterPath p;                                 // Qt 의 각도는 y 아래 기준이라 부호를 바꾼다
    p.arcMoveTo(box, -(a0 + turn));
    p.arcTo(box, -(a0 + turn), -(a1 - a0));
    p.closeSubpath();
    return p;
}

} // namespace

// ───────────────────────── 재료와 계산 ─────────────────────────

const QVector<Material> &materials()
{
    static QVector<Material> list;
    if (list.isEmpty()) {
        list << Material{QStringLiteral("SWOSC-V"), tr("밸브용 오일 템퍼선"), 78500.0}
             << Material{QStringLiteral("PW-1"), tr("피아노선"), 78500.0}
             << Material{QStringLiteral("HSW-3"), tr("경강선"), 78500.0}
             << Material{QStringLiteral("STS 304-WPB"), tr("스테인리스"), 68500.0}
             << Material{QStringLiteral("STS 631J1-WPC"), tr("스테인리스"), 73500.0}
             << Material{QStringLiteral("SPS6"), tr("열간 성형"), 78500.0}
             << Material{QStringLiteral("-"), tr("직접 입력"), 0.0};
    }
    return list;
}

Load Result::at(const Spec &s, double length) const
{
    Load l;
    l.length = length;
    l.force = rate * (s.freeLen - length);
    l.stress = wahl * 8.0 * mean * l.force / (M_PI * s.d * s.d * s.d);
    return l;
}

Result calculate(const Spec &s)
{
    Result r;
    r.mean  = s.base == Spec::Outer ? s.coilDia - s.d : s.base == Spec::Inner ? s.coilDia + s.d : s.coilDia;
    r.outer = r.mean + s.d;
    r.inner = r.mean - s.d;
    r.turns = s.active + 2.0 * s.seat;
    r.ground = s.end == Spec::ClosedGround || s.end == Spec::OpenGround;
    r.closed = s.end == Spec::ClosedGround || s.end == Spec::ClosedPlain;
    r.tip    = r.ground ? s.d / 4.0 : s.d;
    r.solid  = (r.turns - 1.0) * s.d + 2.0 * r.tip;
    if (s.d <= 0.0 || r.inner <= 0.0 || s.active < 1.0 || s.seat < 0.0 || s.g <= 0.0)
        return r;
    // 선 중심이 올라가는 전체 높이를 감김수로 나눈다. 맞댐끝의 자리 부분은 선끼리 닿아 있다
    const double rise = s.freeLen - 2.0 * r.tip + s.d;
    r.pitch = r.closed ? (rise - 2.0 * s.seat * s.d) / s.active : rise / r.turns;
    r.index = r.mean / s.d;
    r.wahl  = (4.0 * r.index - 1.0) / (4.0 * r.index - 4.0) + 0.615 / r.index;
    r.rate  = s.g * std::pow(s.d, 4) / (8.0 * std::pow(r.mean, 3) * s.active);
    r.ok = s.freeLen > r.solid + 1e-9;
    return r;
}

bool usableLength(const Spec &s, const Result &r, double length)
{
    return r.ok && length > 0.0 && length < s.freeLen && length >= r.solid - 1e-9;
}

QStringList warnings(const Spec &s, const Result &r)
{
    QStringList m;
    if (r.inner <= 0.0) {
        m << tr("코일 지름이 너무 작습니다. 안지름이 0보다 커야 합니다.");
        return m;
    }
    if (!r.ok) {
        m << tr("자유 길이가 밀착 길이 %1 mm 보다 길어야 합니다.").arg(num(r.solid));
        return m;
    }
    const double lens[2] = {s.len1, s.len2};
    const QString names[2] = {tr("지정 길이"), tr("최대 압축 길이")};
    for (int i = 0; i < 2; ++i) {
        if (lens[i] <= 0.0 || usableLength(s, r, lens[i]))
            continue;
        if (lens[i] >= s.freeLen)
            m << tr("%1가 자유 길이보다 짧아야 합니다. 요목표에서 뺍니다.").arg(names[i]);
        else
            m << tr("%1가 밀착 길이 %2 mm 보다 짧습니다. 요목표에서 뺍니다.").arg(names[i], num(r.solid));
    }
    if (usableLength(s, r, s.len1)) {
        const double used = (s.freeLen - s.len1) / (s.freeLen - r.solid) * 100.0;
        if (used < 20.0 || used > 80.0)
            m << tr("지정 길이의 휨이 전체 휨의 %1% 입니다. 20~80% 를 권합니다.").arg(num(used, 0));
    }
    if (r.index < 4.0 || r.index > 22.0)
        m << tr("스프링 지수 %1: 4~22 를 벗어나 만들기 어렵습니다.").arg(num(r.index));
    if (r.pitch > r.mean / 2.0)
        m << tr("피치 %1 mm 가 평균 지름의 절반보다 큽니다.").arg(num(r.pitch));
    if (s.freeLen / r.mean > 4.0)
        m << tr("자유 길이가 평균 지름의 4배보다 길어 좌굴을 확인해야 합니다.");
    if (s.freeLen / r.mean < 0.8)
        m << tr("자유 길이가 평균 지름의 0.8배보다 짧습니다.");
    if (s.active < 3.0)
        m << tr("유효 감김수가 3보다 적습니다.");
    if (s.shorten && s.view != Spec::Simple && !isShortened(s))
        m << tr("유효 감김수가 5보다 적어 생략하지 않습니다.");
    return m;
}

bool isShortened(const Spec &s)
{
    return s.shorten && s.view != Spec::Simple && s.active >= 5.0;
}

// ───────────────────────── 자리 ─────────────────────────

QPointF toDrawing(const Spec &s, double x, double z)
{
    const double h = z - (s.pick == Spec::Top ? s.freeLen : s.pick == Spec::Middle ? s.freeLen / 2.0 : 0.0);
    return s.horizontal ? QPointF(h, -x) : QPointF(x, h);
}

QRectF bodyRect(const Spec &s, const Result &r)
{
    return QRectF(toDrawing(s, -r.outer / 2.0, 0.0), toDrawing(s, r.outer / 2.0, s.freeLen)).normalized();
}

QRectF tableRect(const Spec &s, const Result &r, double unit)
{
    // 몸체 오른쪽, 위 끝을 맞춘다
    const QRectF b = bodyRect(s, r);
    const double h = kRowHeight * (tableRows(s, r).size() + 1) * unit;
    const double w = (kColumn[0] + kColumn[1] + kColumn[2]) * unit;
    return QRectF(b.right() + kTableGap * unit, b.bottom() - h, w, h);
}

QRectF bounds(const Spec &s, const Result &r, double unit)
{
    QRectF b = bodyRect(s, r);
    if (s.dims)
        b.adjust(-(kDimGap + 6.0) * unit, -(kDimGap + 4.0) * unit, 22.0 * unit, 10.0 * unit);
    if (s.table)
        b = b.united(tableRect(s, r, unit));
    return b;
}

// ───────────────────────── 요목표 ─────────────────────────

QVector<QStringList> tableRows(const Spec &s, const Result &r)
{
    const QString mm = QStringLiteral("mm");
    const Material &mat = materials().at(std::clamp(s.material, 0, int(materials().size()) - 1));
    const bool l1 = usableLength(s, r, s.len1), l2 = usableLength(s, r, s.len2);
    const QString freeText = (l1 || l2) ? QStringLiteral("(%1)").arg(num(s.freeLen)) : num(s.freeLen);
    static const char *const ends[4] = {"맞댐끝(연삭)", "맞댐끝(무연삭)", "벌림끝(연삭)", "벌림끝(무연삭)"};

    QVector<QStringList> t;
    t << (QStringList() << tr("재료") << QString() << mat.name);
    t << (QStringList() << tr("재료의 지름") << mm << num(s.d));
    t << (QStringList() << tr("코일 평균 지름") << mm << num(r.mean));
    if (s.base == Spec::Inner)
        t << (QStringList() << tr("코일 안지름") << mm << num(r.inner));
    else
        t << (QStringList() << tr("코일 바깥지름") << mm << num(r.outer));
    t << (QStringList() << tr("총 감김수") << QString() << num(r.turns));
    t << (QStringList() << tr("자리 감김수") << QString() << tr("각 %1").arg(num(s.seat)));
    t << (QStringList() << tr("유효 감김수") << QString() << num(s.active));
    t << (QStringList() << tr("감김 방향") << QString() << (s.leftHand ? tr("왼쪽") : tr("오른쪽")));
    t << (QStringList() << tr("자유 길이") << mm << freeText);
    t << (QStringList() << tr("스프링 상수") << QStringLiteral("N/mm") << sig3(r.rate));
    if (l1) {
        const Load l = r.at(s, s.len1);
        t << (QStringList() << tr("지정 길이") << mm << num(l.length));
        t << (QStringList() << tr("지정 하중") << QStringLiteral("N") << sig3(l.force));
        t << (QStringList() << tr("지정 응력") << QStringLiteral("N/mm²") << sig3(l.stress));
    }
    if (l2) {
        const Load l = r.at(s, s.len2);
        t << (QStringList() << tr("최대 압축 길이") << mm << num(l.length));
        t << (QStringList() << tr("최대 압축 하중") << QStringLiteral("N") << sig3(l.force));
        t << (QStringList() << tr("최대 압축 응력") << QStringLiteral("N/mm²") << sig3(l.stress));
    }
    t << (QStringList() << tr("밀착 길이") << mm << QStringLiteral("(%1)").arg(num(r.solid)));
    t << (QStringList() << tr("코일 끝부분의 모양") << QString() << tr(ends[std::clamp(s.end, 0, 3)]));
    return t;
}

void draftTable(gear::IDrawingSink &sink, const Spec &s, const Result &r, double unit)
{
    if (!s.table || !r.ok)
        return;
    const QVector<QStringList> rows = tableRows(s, r);
    const QRectF box = tableRect(s, r, unit);
    const double h = kRowHeight * unit, x0 = box.left(), x1 = box.right(), top = box.bottom();
    const double c1 = x0 + kColumn[0] * unit, c2 = c1 + kColumn[1] * unit;
    for (int i = 0; i <= rows.size() + 1; ++i)
        sink.line(QPointF(x0, top - i * h), QPointF(x1, top - i * h), LineKind::Outline);
    sink.line(QPointF(x0, top), QPointF(x0, box.top()), LineKind::Outline);
    sink.line(QPointF(x1, top), QPointF(x1, box.top()), LineKind::Outline);
    sink.line(QPointF(c1, top - h), QPointF(c1, box.top()), LineKind::Outline);
    sink.line(QPointF(c2, top - h), QPointF(c2, box.top()), LineKind::Outline);
    sink.textCentered(QPointF((x0 + x1) / 2.0, top - h / 2.0), tr("요 목 표"), kTextH * unit);
    for (int i = 0; i < rows.size(); ++i) {
        const double y = top - (i + 1.5) * h;
        sink.text(QPointF(x0 + 2.0 * unit, y - 0.4 * kTextH * unit), rows.at(i).at(0), kTextH * unit);
        if (!rows.at(i).at(1).isEmpty())
            sink.textCentered(QPointF((c1 + c2) / 2.0, y), rows.at(i).at(1), kTextH * unit);
        sink.textCentered(QPointF((c2 + x1) / 2.0, y), rows.at(i).at(2), kTextH * unit);
    }
}

// ───────────────────────── 그림 ─────────────────────────

void draft(gear::IDrawingSink &sink, const Spec &s, const Result &r, double unit)
{
    if (!r.ok)
        return;
    const QVector<Node> n = nodes(s, r);
    const double wire = s.d / 2.0;

    if (s.view == Spec::Simple) {
        QPolygonF line;                             // 재료의 중심선. 끝면 밖으로 나가지 않게 한다
        for (int i = 0; i < n.size(); ++i)
            line << toDrawing(s, n.at(i).p.x(), std::clamp(n.at(i).p.y(), 0.0, s.freeLen));
        sink.polyline(line, false, LineKind::Outline);
    } else {
        const bool cut = isShortened(s);
        const double lo = keepLow(s), hi = keepHigh(s, r);
        // 뒤쪽 반 바퀴 → 앞쪽 반 바퀴(외관도) 또는 잘린 원(단면도) 순서로 쌓는다
        QVector<Bar> bars;
        for (int pass = 0; pass < 2; ++pass) {
            for (int i = 0; i + 1 < n.size(); ++i) {
                // 오른쪽 감김은 오른쪽에서 시작한 첫 반 바퀴가 뒤쪽이다 (앞쪽 줄이 오른쪽 위로 올라간다)
                const bool back = (i % 2 == 0) != s.leftHand;
                if (back != (pass == 0) || (pass == 1 && s.view == Spec::Section))
                    continue;
                if (cut && n.at(i).turn >= lo - 1e-9 && n.at(i + 1).turn <= hi + 1e-9)
                    continue;
                bars.append(Bar{n.at(i).p, n.at(i + 1).p, wire});
            }
        }
        if (s.view == Spec::Section) {
            for (int i = 0; i < n.size(); ++i) {
                const Node &e = n.at(i);
                if (!e.side || (cut && e.turn > lo + 1e-9 && e.turn < hi - 1e-9))
                    continue;
                if (e.p.y() + wire <= 1e-9 || e.p.y() - wire >= s.freeLen - 1e-9)
                    continue;
                bars.append(Bar{e.p, e.p, wire});
                sink.hatch(sectionPath(s, e.p));
            }
        }
        for (int i = 0; i < bars.size(); ++i)
            emitBar(sink, s, bars, i);
        if (r.ground) {
            emitGroundFace(sink, s, r, bars, 0.0);
            emitGroundFace(sink, s, r, bars, s.freeLen);
        }
        if (cut) {                                  // 생략한 부분: 선 지름의 중심선
            const double za = heightAt(s, r, lo), zb = heightAt(s, r, hi);
            for (int k = -1; k <= 1; k += 2)
                sink.line(toDrawing(s, k * r.mean / 2.0, za), toDrawing(s, k * r.mean / 2.0, zb), LineKind::Center);
        }
    }
    if (s.center)
        sink.line(toDrawing(s, 0.0, -4.0 * unit), toDrawing(s, 0.0, s.freeLen + 4.0 * unit), LineKind::Center);
}

QList<MyDimension> dimensions(const Spec &s, const Result &r, const QPointF &origin, double unit)
{
    QList<MyDimension> out;
    if (!s.dims || !r.ok)
        return out;
    const QRectF b = bodyRect(s, r);
    const double gap = kDimGap * unit;

    // 자유 길이: 세로면 왼쪽, 가로면 아래. 하중을 지정했으면 참고 치수로 괄호를 친다
    const double side = s.horizontal ? r.outer / 2.0 : -r.outer / 2.0;
    MyDimension len{MyVector(origin + toDrawing(s, side, 0.0)), MyVector(origin + toDrawing(s, side, s.freeLen)),
                    MyVector(origin + (s.horizontal ? QPointF(b.center().x(), b.top() - gap)
                                                    : QPointF(b.left() - gap, b.center().y()))), QString()};
    len.dimensionType = DimensionType::Linear;
    len.useFixedAngle = true;
    len.fixedAngle = s.horizontal ? 0.0 : 90.0;
    if (usableLength(s, r, s.len1) || usableLength(s, r, s.len2)) {
        len.prefix = QStringLiteral("(");
        len.suffix = QStringLiteral(")");
    }
    out << len;

    // 코일 지름: 설정창에서 고른 기준으로, 아래(가로면 왼쪽) 끝면 바깥에
    const double w = (s.base == Spec::Outer ? r.outer : s.base == Spec::Inner ? r.inner : r.mean) / 2.0;
    MyDimension dia{MyVector(origin + toDrawing(s, -w, 0.0)), MyVector(origin + toDrawing(s, w, 0.0)),
                    MyVector(origin + (s.horizontal ? QPointF(b.left() - gap, b.center().y())
                                                    : QPointF(b.center().x(), b.top() - gap))), QString()};
    dia.dimensionType = DimensionType::Linear;
    dia.useFixedAngle = true;
    dia.fixedAngle = s.horizontal ? 90.0 : 0.0;
    dia.prefix = (s.base == Spec::Inner ? tr("안 ") : s.base == Spec::Mean ? tr("평균 ") : QString()) + QChar(0x00D8);
    out << dia;

    // 선 지름: 오른쪽(가로면 위쪽) 바깥에 있는 코일의 선 단면
    const QVector<Node> n = nodes(s, r);
    const bool cut = isShortened(s);
    int found = 0;
    QPointF at;
    for (int i = 0; i < n.size() && found < 2; ++i) {
        const Node &e = n.at(i);
        const bool right = s.horizontal ? e.p.x() < 0.0 : e.p.x() > 0.0;
        if (!e.side || !right || e.turn < s.seat + 0.4 || e.p.y() > s.freeLen - s.d / 2.0 ||
            (cut && e.turn > keepLow(s) + 1e-9 && e.turn < keepHigh(s, r) - 1e-9))
            continue;
        at = e.p;
        ++found;
    }
    if (found > 0) {
        const QPointF c = origin + toDrawing(s, at.x(), at.y());
        const double reach = (s.d / 2.0 + 9.0 * unit) * M_SQRT1_2;
        MyDimension wire{MyVector(c), MyVector(c + QPointF(s.d / 2.0, 0.0)), MyVector(c + QPointF(reach, reach)), QString()};
        wire.dimensionType = DimensionType::Diametric;
        out << wire;
    }
    return out;
}

} // namespace spring
