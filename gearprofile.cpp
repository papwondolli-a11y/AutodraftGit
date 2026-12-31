#include "gearprofile.h"

#include <QObject>
#include <cmath>

namespace gear {

void IDrawingSink::arc(const QPointF &c, double r, double startDeg, double spanDeg, LineKind k)
{
    const int n = std::max(4, int(std::ceil(std::fabs(spanDeg) / 10.0)));
    QPolygonF pts;
    for (int i = 0; i <= n; ++i) {
        const double a = deg2rad(startDeg + spanDeg * i / n);
        pts << c + QPointF(r * std::cos(a), r * std::sin(a));
    }
    polyline(pts, false, k);
}

namespace {
QPointF polarPt(double r, double a) { return QPointF(r * std::cos(a), r * std::sin(a)); }
QString n3(double v) { return QString::number(v, 'f', 3); }
}

QPolygonF toothOutline(const PairResult &r, const GearGeom &g, double rot, int n)
{
    const double rb = g.db / 2.0, ra = g.da / 2.0, rf = g.df / 2.0;
    const double psi  = g.st / g.d;                     // 기준원상 반 이두께 각
    const double invT = inv(r.alphaT);

    // 반경 rr 에서 이 중심선으로부터 치면까지의 각 (기초원 아래는 반경선)
    struct Theta {
        double rb, psi, invT;
        double operator()(double rr) const {
            if (rr <= rb) return psi + invT;
            return psi + invT - inv(std::acos(rb / rr));
        }
    } theta{rb, psi, invT};

    const double rStart = std::max(rf, rb);
    const double t0 = std::sqrt(std::max(0.0, (rStart / rb) * (rStart / rb) - 1.0));
    const double ta = std::sqrt(std::max(0.0, (ra / rb) * (ra / rb) - 1.0));
    const double thTip  = std::max(0.0, theta(ra));
    const double thRoot = theta(rStart);
    const double pitch  = 2.0 * kPi / g.z;

    QVector<double> radii;                              // 굴림각 균등 샘플
    for (int i = 0; i <= n; ++i) {
        const double t = t0 + (ta - t0) * i / n;
        radii.append(rb * std::sqrt(1.0 + t * t));
    }

    QPolygonF poly;
    poly.reserve(g.z * (2 * n + 16));
    for (int i = 0; i < g.z; ++i) {
        const double c = rot + i * pitch;
        if (rf < rb) poly << polarPt(rf, c - thRoot);
        for (int j = 0; j < radii.size(); ++j)                       // 왼쪽 치면 ↑
            poly << polarPt(radii[j], c - std::max(0.0, theta(radii[j])));
        for (int k = 1; k < 4; ++k)                                  // 이끝 원호
            poly << polarPt(ra, c - thTip + 2.0 * thTip * k / 4.0);
        for (int j = radii.size() - 1; j >= 0; --j)                  // 오른쪽 치면 ↓
            poly << polarPt(radii[j], c + std::max(0.0, theta(radii[j])));
        if (rf < rb) poly << polarPt(rf, c + thRoot);
        const double a0 = c + thRoot, a1 = c + pitch - thRoot;      // 이뿌리 원호
        for (int k = 1; k < 4; ++k) poly << polarPt(rf, a0 + (a1 - a0) * k / 4.0);
    }
    return poly;
}

QPolygonF singleToothPolar(const PairResult &r, const GearGeom &g, int ptsPerFlank)
{
    QPolygonF out;
    if (g.z <= 0) return out;
    const QPolygonF all = toothOutline(r, g, 0.0, ptsPerFlank);
    const int per = all.size() / g.z;                   // 이마다 같은 점 수
    for (int i = 0; i < per; ++i) {
        const QPointF p = all.at(i);
        out << QPointF(std::hypot(p.x(), p.y()), std::atan2(p.y(), p.x()));
    }
    return out;
}

double matingRotation(const GearGeom &g1, const GearGeom &g2, double phi1)
{
    // phi1=0 이면 피니언 이 중심선이 +X(기어2 방향) → 기어2는 π 방향에 이홈이 와야 한다
    return kPi + kPi / g2.z - phi1 * double(g1.z) / g2.z;
}

void draftGear(IDrawingSink &sink, const PairResult &r, const GearGeom &g,
               const QString &name, const DraftOptions &o)
{
    const QPointF c = o.center;
    const double ra = g.da / 2.0;

    if (o.fullTeeth) {
        QPolygonF p = toothOutline(r, g, o.rotation);
        p.translate(c);
        sink.polyline(p, true, LineKind::Outline);
    } else {                                     // KS B 0002 약도법
        sink.circle(c, ra, LineKind::Outline);   // 이끝원: 굵은 실선
        sink.circle(c, g.df / 2.0, LineKind::Thin); // 이뿌리원: 가는 실선
    }
    sink.circle(c, g.d / 2.0, LineKind::Center); // 피치원: 가는 1점 쇄선
    if (o.boreDia > 0.0) sink.circle(c, o.boreDia / 2.0, LineKind::Outline);

    const double e = ra + 3.0;                   // 중심선은 외형보다 3mm 길게
    sink.line(c + QPointF(-e, 0.0), c + QPointF(e, 0.0), LineKind::Center);
    sink.line(c + QPointF(0.0, -e), c + QPointF(0.0, e), LineKind::Center);
    if (o.textH > 0.0 && !name.isEmpty())
        sink.text(c + QPointF(-o.textH * name.size() * 0.5, -e - 2.0 * o.textH), name, o.textH);
}

QVector<QStringList> dataTableRows(const PairSpec &s, const PairResult &r, bool forPinion)
{
    const GearGeom &g    = forPinion ? r.g1 : r.g2;
    const GearGeom &mate = forPinion ? r.g2 : r.g1;
    const bool helical = s.beta > 1e-9;
    const bool shifted = std::fabs(g.x) > 1e-9;

    QVector<QStringList> rows;
    rows << (QStringList() << QObject::tr("기어 치형") << (shifted ? QObject::tr("전위") : QObject::tr("표준")));
    rows << (QStringList() << QObject::tr("공구 치형") << QObject::tr("보통 이"));
    rows << (QStringList() << QObject::tr("모듈") << n3(s.mn));
    rows << (QStringList() << QObject::tr("압력각") << QString::number(s.alphaN, 'f', 1) + QStringLiteral("°"));
    rows << (QStringList() << QObject::tr("잇수") << QString::number(g.z));
    if (helical)
        rows << (QStringList() << QObject::tr("비틀림각") << QString::number(s.beta, 'f', 2) + QStringLiteral("°"));
    rows << (QStringList() << QObject::tr("기준원 지름") << n3(g.d));
    rows << (QStringList() << QObject::tr("전위계수") << QString::number(g.x, 'f', 3));
    rows << (QStringList() << QObject::tr("이끝원 지름") << n3(g.da));
    rows << (QStringList() << QObject::tr("걸치기 이두께") << QStringLiteral("W%1 = %2").arg(g.k).arg(n3(g.Wk)));
    rows << (QStringList() << QObject::tr("중심거리") << n3(r.aw));
    rows << (QStringList() << QObject::tr("상대 기어 잇수") << QString::number(mate.z));
    rows << (QStringList() << QObject::tr("정밀도") << QObject::tr("ISO 1328-1  7급"));
    return rows;
}

double dataTableWidth(double h) { return 26.0 * h; }

void draftDataTable(IDrawingSink &sink, const PairSpec &s, const PairResult &r,
                    bool forPinion, const QPointF &tl, double h)
{
    const QVector<QStringList> rows = dataTableRows(s, r, forPinion);
    const double w1 = 11.0 * h, W = dataTableWidth(h), rh = 2.0 * h;
    const double H = rh * (rows.size() + 1);

    QPolygonF box;
    box << tl << tl + QPointF(W, 0.0) << tl + QPointF(W, -H) << tl + QPointF(0.0, -H);
    sink.polyline(box, true, LineKind::Outline);
    const QString title = forPinion ? QObject::tr("요목표 (피니언)") : QObject::tr("요목표 (기어)");
    sink.text(tl + QPointF(h * 0.6, -rh + h * 0.5), title, h);
    for (int i = 0; i < rows.size(); ++i) {
        const double y = -(i + 1) * rh;
        sink.line(tl + QPointF(0.0, y), tl + QPointF(W, y), LineKind::Thin);
        sink.text(tl + QPointF(h * 0.6, y - rh + h * 0.5), rows[i][0], h);
        sink.text(tl + QPointF(w1 + h * 0.6, y - rh + h * 0.5), rows[i][1], h);
    }
    sink.line(tl + QPointF(w1, -rh), tl + QPointF(w1, -H), LineKind::Thin);
}

} // namespace gear
