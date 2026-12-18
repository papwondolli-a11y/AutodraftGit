#include "gearsection.h"

#include <QObject>
#include <QLineF>
#include <QList>
#include <QPolygonF>
#include <QTransform>
#include <cmath>

namespace gear {

namespace {

struct KeyRow { double dOver, dTo, b, t2; };

// KS B 1311 평행키: 적용 축지름(초과~이하), 키홈 폭 b, 보스 쪽 키홈 깊이 t2
const KeyRow kKeyRows[] = {
    {6, 8, 2, 1.0},    {8, 10, 3, 1.4},   {10, 12, 4, 1.8},  {12, 17, 5, 2.3},
    {17, 22, 6, 2.8},  {22, 30, 8, 3.3},  {30, 38, 10, 3.3}, {38, 44, 12, 3.3},
    {44, 50, 14, 3.8}, {50, 58, 16, 4.3}, {58, 65, 18, 4.4}, {65, 75, 20, 4.9},
    {75, 85, 22, 5.4}, {85, 95, 25, 5.4}, {95, 110, 28, 6.4}, {110, 130, 32, 7.4},
};

double roundTo(double v, double step) { return std::round(v / step) * step; }

QPainterPath rectPath(double x0, double y0, double x1, double y1)
{
    QPainterPath p;
    p.addRect(QRectF(QPointF(std::min(x0, x1), std::min(y0, y1)), QPointF(std::max(x0, x1), std::max(y0, y1))));
    return p;
}

QPainterPath mirrorY(const QPainterPath &p)
{
    QTransform t;
    t.scale(1.0, -1.0);
    return t.map(p);
}

// 단면 경로 → 닫힌 폴리라인들 (닫힘점 중복 제거)
QList<QPolygonF> outlines(const QPainterPath &p)
{
    QList<QPolygonF> out;
    const QList<QPolygonF> polys = p.simplified().toSubpathPolygons();
    for (int i = 0; i < polys.size(); ++i) {
        QPolygonF pg = polys.at(i);
        if (pg.size() > 1 && QLineF(pg.first(), pg.last()).length() < 1e-9)
            pg.removeLast();
        if (pg.size() >= 3)
            out << pg;
    }
    return out;
}

QString fmt(double v)
{
    return QString::number(v, 'f', (std::fabs(v - std::round(v)) < 1e-9) ? 0 : (std::fabs(v * 10 - std::round(v * 10)) < 1e-9 ? 1 : 3));
}

} // namespace

KeywayDims keywayFor(double bore)
{
    KeywayDims k;
    const int n = int(sizeof(kKeyRows) / sizeof(kKeyRows[0]));
    for (int i = 0; i < n; ++i) {
        if (bore > kKeyRows[i].dOver + 1e-9 && bore <= kKeyRows[i].dTo + 1e-9) {
            k.b  = kKeyRows[i].b;
            k.t2 = kKeyRows[i].t2;
            break;
        }
    }
    return k;
}

SectionParams autoSection(const GearGeom &g, double mn, double faceWidth, double bore, bool keyway)
{
    SectionParams p;
    p.bore   = bore;
    p.keyway = keyway;
    p.hubLen = faceWidth;
    p.hubDia = std::ceil(std::max(bore * 1.75, bore + 6.0));
    p.rimInnerDia = std::floor(g.df - 3.0 * mn);          // 림 두께 ≈ 1.5m (이뿌리 아래)
    // 웹을 낼 자리(림 안지름 − 보스 지름)가 4m 이상이면 웹형, 아니면 원판형
    if (p.rimInnerDia - p.hubDia >= 4.0 * mn && faceWidth >= 4.0 * mn) {
        p.webThk = std::max(roundTo(faceWidth * 0.5, 0.5), 2.0 * mn);
    } else {
        p.webThk = 0.0;
        p.rimInnerDia = 0.0;
    }
    if (p.hubDia >= g.df) p.hubDia = 0.0;                 // 보스를 낼 자리 없음 → 원판
    return p;
}

SectionShape buildSection(const GearGeom &g, double mn, double b, const SectionParams &p)
{
    SectionShape s;
    s.faceWidth = b;
    s.r0 = p.bore / 2.0;
    s.rf = g.df / 2.0;
    s.rp = g.d / 2.0;
    s.ra = g.da / 2.0;
    if (p.bore <= 0.0 || s.r0 >= s.rf - mn) {
        s.notes << QObject::tr("축 구멍이 너무 큽니다 (이뿌리원 − 2m 보다 작아야 함)");
        return s;
    }
    if (p.keyway) {
        s.key = keywayFor(p.bore);
        if (!s.key.valid())
            s.notes << QObject::tr("키홈: 구멍 지름 %1 에 맞는 KS 평행키가 없습니다 (6 초과 130 이하)").arg(fmt(p.bore));
        else if (s.r0 + s.key.t2 >= s.rf - mn)
            s.notes << QObject::tr("키홈 바닥과 이뿌리 사이 살 두께가 1m 보다 얇습니다");
    }

    const double hb = b / 2.0;
    const double rh = p.hubDia / 2.0;
    const double hl = (p.hubLen > 0.0 ? p.hubLen : b) / 2.0;
    const double rr = p.rimInnerDia / 2.0;
    const double tw = p.webThk / 2.0;

    QPainterPath body;
    s.web = (p.webThk > 0.0 && p.webThk < b && rr > rh && rh > s.r0 && rr < s.rf);
    if (p.webThk > 0.0 && !s.web)
        s.notes << QObject::tr("웹 치수가 맞지 않아 원판형으로 그립니다 (구멍 < 보스 < 림 안지름 < 이뿌리원, 웹 두께 < 이폭)");
    if (s.web) {
        body = rectPath(-hb, rr, hb, s.ra)                  // 림
                   .united(rectPath(-tw, s.r0, tw, rr));     // 웹
    } else {
        body = rectPath(-hb, s.r0, hb, s.ra);               // 원판
    }
    if (rh > s.r0 && rh < s.rf)
        body = body.united(rectPath(-hl, s.r0, hl, rh));    // 보스 (이폭보다 길면 튀어나옴)
    body = body.simplified();

    s.hubR       = (rh > s.r0 && rh < s.rf) ? rh : 0.0;
    s.hubHalfLen = (s.hubR > 0.0) ? hl : 0.0;
    s.rimInnerR  = s.web ? rr : 0.0;
    s.webHalfThk = s.web ? tw : 0.0;
    {   // 축 구멍 길이 = 구멍 바로 위를 지나는 단면 몸체의 축 방향 범위
        const QRectF bl = body.intersected(rectPath(-1e6, s.r0, 1e6, s.r0 + 1e-3)).boundingRect();
        s.boreHalfLen = std::max(std::fabs(bl.left()), std::fabs(bl.right()));
    }
    const QRectF bb = body.boundingRect();
    s.xMin = bb.left();
    s.xMax = bb.right();
    s.lower = mirrorY(body).simplified();
    s.upper = body;
    if (s.key.valid() && p.keyway)
        s.upper = body.subtracted(rectPath(s.xMin - 1.0, 0.0, s.xMax + 1.0, s.r0 + s.key.t2)).simplified();
    return s;
}

QPainterPath toothBand(const SectionShape &s)
{
    QPainterPath band;
    if (!s.ok() || s.ra <= s.rf) return band;
    const double hb = s.faceWidth / 2.0;
    band = rectPath(-hb, s.rf, hb, s.ra).united(rectPath(-hb, -s.ra, hb, -s.rf));
    return band.simplified();
}

namespace {
// 닫힌 다각형을 변마다 선으로 (한 직선 위에 이어진 변은 하나로 합침)
void outlineLines(IDrawingSink &sink, QPolygonF poly, const QPointF &c)
{
    if (poly.size() > 1 && QLineF(poly.first(), poly.last()).length() < 1e-9)
        poly.removeLast();
    QPolygonF p;                                        // 같은 점 겹침 제거
    for (int i = 0; i < poly.size(); ++i)
        if (p.isEmpty() || QLineF(p.last(), poly.at(i)).length() > 1e-9)
            p << poly.at(i);
    if (p.size() > 1 && QLineF(p.first(), p.last()).length() < 1e-9)
        p.removeLast();
    const int n = p.size();
    if (n < 3) return;
    auto isCorner = [&](int i) {                        // 앞뒤 변이 한 직선이 아니면 꼭짓점
        const QPointF a = p.at((i + n - 1) % n), b = p.at(i), d = p.at((i + 1) % n);
        const QPointF u = b - a, v = d - b;
        const double cr = u.x() * v.y() - u.y() * v.x();
        const double dot = u.x() * v.x() + u.y() * v.y();
        return std::fabs(cr) > 1e-9 * std::hypot(u.x(), u.y()) * std::hypot(v.x(), v.y()) || dot < 0.0;
    };
    QList<int> corners;
    for (int i = 0; i < n; ++i)
        if (isCorner(i)) corners << i;
    if (corners.size() < 2) return;
    for (int k = 0; k < corners.size(); ++k)
        sink.line(c + p.at(corners.at(k)), c + p.at(corners.at((k + 1) % corners.size())), LineKind::Outline);
}

// 선분 (x0,y0)-(x1,y1) 상자 안쪽으로 자르기 (Liang–Barsky). 남는 것이 없으면 false
bool clipToBox(QPointF &a, QPointF &b, const QRectF &box)
{
    double t0 = 0.0, t1 = 1.0;
    const double dx = b.x() - a.x(), dy = b.y() - a.y();
    const double pp[4] = {-dx, dx, -dy, dy};
    const double qq[4] = {a.x() - box.left(), box.right() - a.x(), a.y() - box.top(), box.bottom() - a.y()};
    for (int i = 0; i < 4; ++i) {
        if (std::fabs(pp[i]) < 1e-12) {
            if (qq[i] < 0.0) return false;
            continue;
        }
        const double t = qq[i] / pp[i];
        if (pp[i] < 0.0) t0 = std::max(t0, t);
        else             t1 = std::min(t1, t);
    }
    if (t0 >= t1) return false;
    const QPointF a0 = a;
    a = a0 + QPointF(dx, dy) * t0;
    b = a0 + QPointF(dx, dy) * t1;
    return true;
}
} // namespace

void draftSection(IDrawingSink &sink, const SectionShape &s, const QPointF &c, double helixDeg)
{
    if (!s.ok()) return;
    QPainterPath both = s.upper;
    both.addPath(s.lower);
    // 이(잇부분)는 절단하지 않음 → 이뿌리선 안쪽만 해칭
    both = both.subtracted(toothBand(s)).simplified();
    both.translate(c);
    sink.hatch(both);

    const QList<QPolygonF> up = outlines(s.upper);
    const QList<QPolygonF> lo = outlines(s.lower);
    for (int i = 0; i < up.size(); ++i) outlineLines(sink, up.at(i), c);
    for (int i = 0; i < lo.size(); ++i) outlineLines(sink, lo.at(i), c);

    const double hb = s.faceWidth / 2.0;
    // 축 구멍 양 끝: 아래 구멍선 ~ 위 구멍선(키홈이 있으면 키홈 바닥)을 잇는 세로선
    const double bh = s.boreHalfLen;
    const double yTop = s.key.valid() ? s.r0 + s.key.t2 : s.r0;
    if (bh > 1e-9) {
        sink.line(c + QPointF(-bh, -s.r0), c + QPointF(-bh, yTop), LineKind::Outline);
        sink.line(c + QPointF(bh, -s.r0), c + QPointF(bh, yTop), LineKind::Outline);
        // 키홈 모서리선: 키홈 옆벽(±b/2)과 구멍면이 만나는 선
        if (s.key.valid() && s.key.b / 2.0 < s.r0) {
            const double yk = std::sqrt(s.r0 * s.r0 - s.key.b * s.key.b / 4.0);
            sink.line(c + QPointF(-bh, yk), c + QPointF(bh, yk), LineKind::Outline);
        }
    }
    // 이뿌리선: 단면에서는 굵은 실선 (KS B 0002)
    sink.line(c + QPointF(-hb, s.rf), c + QPointF(hb, s.rf), LineKind::Outline);
    sink.line(c + QPointF(-hb, -s.rf), c + QPointF(hb, -s.rf), LineKind::Outline);
    // 피치선: 가는 1점 쇄선, 외형 밖으로 조금
    const double ext = std::max(2.0, 0.15 * s.faceWidth);
    sink.line(c + QPointF(-hb - ext, s.rp), c + QPointF(hb + ext, s.rp), LineKind::Center);
    sink.line(c + QPointF(-hb - ext, -s.rp), c + QPointF(hb + ext, -s.rp), LineKind::Center);
    // 축 중심선
    sink.line(c + QPointF(s.xMin - 3.0, 0.0), c + QPointF(s.xMax + 3.0, 0.0), LineKind::Center);

    // 헬리컬 잇줄 방향 (KS B 0002: 단면으로 그린 주투영도는 가는 2점 쇄선 3개) — 위쪽 잇부분 안에
    //   앞쪽(보는 쪽) 이 면의 기울기: 오른나사 = 오른쪽으로 내려감(＼), 왼나사 = 오른쪽으로 올라감(／), 축과 β
    if (std::fabs(helixDeg) > 1e-6 && s.ra > s.rf) {
        const double be = std::fabs(helixDeg) * kPi / 180.0;
        const QPointF d(std::cos(be), helixDeg > 0.0 ? -std::sin(be) : std::sin(be));
        const QRectF box(QPointF(-hb, s.rf), QPointF(hb, s.ra));
        const double ym = (s.rf + s.ra) / 2.0;
        const double L = 2.0 * (hb + s.ra);
        for (int i = -1; i <= 1; ++i) {
            const QPointF m(i * hb / 2.0, ym);
            QPointF a = m - d * L, b = m + d * L;
            if (clipToBox(a, b, box))
                sink.line(c + a, c + b, LineKind::Phantom);
        }
    }
}

// ── 요목표 ──────────────────────────────────────────────────────────────
namespace {
struct TRow { QString group, label, value; };

QList<TRow> tableRows(const PairSpec &s, const GearGeom &g, const TableOptions &o)
{
    QList<TRow> rows;
    const bool shifted = std::fabs(g.x) > 1e-9;
    rows << TRow{QString(), QObject::tr("기어 치형"), shifted ? QObject::tr("전위") : QObject::tr("표준")};
    rows << TRow{QObject::tr("공구"), QObject::tr("모듈"), fmt(s.mn)};
    rows << TRow{QObject::tr("공구"), QObject::tr("치형"), QObject::tr("보통이")};
    rows << TRow{QObject::tr("공구"), QObject::tr("압력각"), fmt(s.alphaN) + QStringLiteral("°")};
    if (s.beta > 1e-9)
        rows << TRow{QString(), QObject::tr("비틀림각"), fmt(s.beta) + QStringLiteral("°")};
    rows << TRow{QString(), QObject::tr("전체 이 높이"), fmt((g.da - g.df) / 2.0)};
    rows << TRow{QString(), QObject::tr("피치원 지름"), QStringLiteral("φ") + fmt(g.d)};
    rows << TRow{QString(), QObject::tr("잇수"), QString::number(g.z)};
    if (shifted)
        rows << TRow{QString(), QObject::tr("전위계수"), QString::number(g.x, 'f', 3)};
    rows << TRow{QString(), QObject::tr("다듬질 방법"), o.finish};
    rows << TRow{QString(), QObject::tr("정밀도"), QObject::tr("KS B ISO 1328-1, %1급").arg(o.grade)};
    return rows;
}
const double kGroupW = 4.0, kLabelW = 9.0, kValueW = 12.0, kRowH = 2.2, kTitleH = 2.8;
} // namespace

double sectionTableWidth(double h) { return (kGroupW + kLabelW + kValueW) * h; }

double sectionTableHeight(const PairSpec &s, const GearGeom &g, double h)
{
    return (kTitleH + kRowH * tableRows(s, g, TableOptions()).size()) * h;
}

void draftSectionTable(IDrawingSink &sink, const PairSpec &s, const GearGeom &g,
                       const TableOptions &o, const QPointF &tl, double h)
{
    const QList<TRow> rows = tableRows(s, g, o);
    const double wG = kGroupW * h, wL = kLabelW * h, W = sectionTableWidth(h);
    const double th = kTitleH * h, rh = kRowH * h;
    const double H = th + rh * rows.size();

    QPolygonF box;
    box << tl << tl + QPointF(W, 0.0) << tl + QPointF(W, -H) << tl + QPointF(0.0, -H);
    sink.polyline(box, true, LineKind::Outline);
    const QString title = (s.beta > 1e-9) ? QObject::tr("헬 리 컬 기 어") : QObject::tr("평 기 어");
    sink.textCentered(tl + QPointF(W / 2.0, -th / 2.0), title, h * 1.2);
    sink.line(tl + QPointF(0.0, -th), tl + QPointF(W, -th), LineKind::Outline);

    const double xLabelEnd = wG + wL;
    sink.line(tl + QPointF(xLabelEnd, -th), tl + QPointF(xLabelEnd, -H), LineKind::Thin);
    int i = 0;
    while (i < rows.size()) {
        const double yTop = -th - i * rh;
        if (rows.at(i).group.isEmpty()) {
            sink.textCentered(tl + QPointF(xLabelEnd / 2.0, yTop - rh / 2.0), rows.at(i).label, h);
            sink.textCentered(tl + QPointF((xLabelEnd + W) / 2.0, yTop - rh / 2.0), rows.at(i).value, h);
            if (i > 0) sink.line(tl + QPointF(0.0, yTop), tl + QPointF(W, yTop), LineKind::Thin);
            ++i;
            continue;
        }
        // 같은 묶음(공구) 행들: 왼쪽 칸을 세로로 합친다
        int j = i;
        while (j < rows.size() && rows.at(j).group == rows.at(i).group) ++j;
        const double yBot = -th - j * rh;
        if (i > 0) sink.line(tl + QPointF(0.0, yTop), tl + QPointF(W, yTop), LineKind::Thin);
        sink.line(tl + QPointF(wG, yTop), tl + QPointF(wG, yBot), LineKind::Thin);
        sink.textCentered(tl + QPointF(wG / 2.0, (yTop + yBot) / 2.0), rows.at(i).group, h);
        for (int k = i; k < j; ++k) {
            const double y = -th - k * rh;
            if (k > i) sink.line(tl + QPointF(wG, y), tl + QPointF(W, y), LineKind::Thin);
            sink.textCentered(tl + QPointF((wG + xLabelEnd) / 2.0, y - rh / 2.0), rows.at(k).label, h);
            sink.textCentered(tl + QPointF((xLabelEnd + W) / 2.0, y - rh / 2.0), rows.at(k).value, h);
        }
        i = j;
    }
}

} // namespace gear
