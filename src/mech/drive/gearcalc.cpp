#include "gearcalc.h"
#include <cmath>
#include <cstdio>
#include <string>

namespace gear {

double inv(double a) { return std::tan(a) - a; }

double invInverse(double v)
{
    // 초기값: inv α ≈ α³/3  →  α ≈ (3v)^(1/3)
    double a = std::cbrt(3.0 * std::max(v, 1e-12));
    for (int i = 0; i < 60; ++i) {
        const double t = std::tan(a);
        const double f = t - a - v;
        if (std::fabs(f) < 1e-15) break;
        a -= f / (t * t);                 // d(inv α)/dα = tan²α
    }
    return a;
}

static std::string fmt(const char* f, double a, double b = 0)
{
    char buf[256];
    std::snprintf(buf, sizeof buf, f, a, b);
    return buf;
}

static GearGeom gearGeom(const PairSpec& s, const PairResult& r, const GearSpec& g, int zSum)
{
    const double an = deg2rad(s.alphaN), be = deg2rad(s.beta);
    GearGeom o;
    o.z  = g.z;
    o.x  = g.x;
    o.d  = g.z * r.mt;
    o.db = o.d * std::cos(r.alphaT);
    o.da = o.d + 2.0 * s.mn * (s.haStar + g.x - r.dy);
    o.df = o.d - 2.0 * s.mn * (s.hfStar - g.x);
    o.dw = 2.0 * r.aw * g.z / zSum;
    o.st = r.mt * (kPi / 2.0 + 2.0 * g.x * std::tan(an));

    const double aat = std::acos(std::min(1.0, o.db / o.da));
    o.sat  = o.da * (o.st / o.d + inv(r.alphaT) - inv(aat));
    o.xMin = s.haStar - g.z * std::pow(std::sin(r.alphaT), 2) / (2.0 * std::cos(be));

    // 걸치기 이두께 (상당 평치차 잇수 zw 사용)
    const double zw = g.z * inv(r.alphaT) / inv(an);
    const double ca = std::cos(an);
    const double kk = zw / kPi * (std::sqrt(std::pow(1.0 + 2.0 * g.x / zw, 2) - ca * ca) / ca
                                  - 2.0 * g.x * std::tan(an) / zw - inv(an)) + 0.5;
    o.k  = std::max(2, static_cast<int>(std::lround(kk)));
    o.Wk = s.mn * ca * (kPi * (o.k - 0.5) + zw * inv(an)) + 2.0 * g.x * s.mn * std::sin(an);
    return o;
}

PairResult calculate(const PairSpec& s)
{
    PairResult r;
    const double an = deg2rad(s.alphaN), be = deg2rad(s.beta);
    const int zSum = s.g1.z + s.g2.z;

    r.mt     = s.mn / std::cos(be);
    r.alphaT = std::atan(std::tan(an) / std::cos(be));
    r.a0     = r.mt * zSum / 2.0;

    const double invAwt = inv(r.alphaT) + 2.0 * std::tan(an) * (s.g1.x + s.g2.x) / zSum;
    r.alphaWt = invInverse(invAwt);
    r.aw      = r.a0 * std::cos(r.alphaT) / std::cos(r.alphaWt);
    r.y       = (r.aw - r.a0) / s.mn;
    r.dy      = (s.g1.x + s.g2.x) - r.y;

    r.g1 = gearGeom(s, r, s.g1, zSum);
    r.g2 = gearGeom(s, r, s.g2, zSum);

    const double ra1 = r.g1.da / 2, rb1 = r.g1.db / 2, ra2 = r.g2.da / 2, rb2 = r.g2.db / 2;
    const double pbt = kPi * r.mt * std::cos(r.alphaT);          // 정면 기초 피치
    r.epsAlpha = (std::sqrt(ra1 * ra1 - rb1 * rb1) + std::sqrt(ra2 * ra2 - rb2 * rb2)
                  - r.aw * std::sin(r.alphaWt)) / pbt;
    r.epsBeta  = s.b * std::sin(be) / (kPi * s.mn);

    // ── 검사 ──
    auto checkGear = [&](const GearGeom& g, const char* name) {
        if (g.x < g.xMin - 1e-9)
            r.warnings.push_back(std::string(name) + fmt(": 언더컷 (x=%.3f < x_min=%.3f)", g.x, g.xMin));
        const double san = g.sat * std::cos(be);
        if (san < 0.2 * s.mn)
            r.warnings.push_back(std::string(name) + fmt(": 이끝 뾰족 (이끝 이두께 %.3f < 0.2m=%.3f)", san, 0.2 * s.mn));
        if (g.df <= 0)
            r.warnings.push_back(std::string(name) + ": 이뿌리원 지름이 0 이하");
    };
    if (s.g1.z < 3 || s.g2.z < 3) r.warnings.push_back("잇수는 3 이상이어야 함");
    checkGear(r.g1, "피니언");
    checkGear(r.g2, "기어");
    if (r.epsAlpha < 1.2)
        r.warnings.push_back(fmt("정면 물림률 부족 (ε_α=%.3f < 1.2)", r.epsAlpha));
    return r;
}

} // namespace gear
