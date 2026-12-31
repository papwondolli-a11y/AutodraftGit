#include "pulleysectiondims.h"

#include <cmath>

const int kPulleyDimDataKey = 20261230;

namespace {

enum Kind { DiaDim = 0, BoreDim, KeyDim, PitchDim, LenDim };

struct LocalDim {
    QPointF a, b;     // 측정점 (단면 로컬)
    double  line;     // 치수선 위치 (지름 치수 = x, 길이 치수 = y)
    Kind    kind;
};

QPointF toWorld(const QPointF &p, const QPointF &origin, double angleDeg)
{
    const double a = gear::deg2rad(angleDeg);
    return origin + QPointF(p.x() * std::cos(a) - p.y() * std::sin(a), p.x() * std::sin(a) + p.y() * std::cos(a));
}

// 지름(세로) 치수: x 자리에서 yLow ~ yHigh
LocalDim vertical(double x, double yLow, double yHigh, double line, Kind kind)
{
    return LocalDim{QPointF(x, yLow), QPointF(x, yHigh), line, kind};
}

// 길이(가로) 치수: y 자리에서 x0 ~ x1
LocalDim horizontal(double x0, double x1, double y, double line)
{
    return LocalDim{QPointF(x0, y), QPointF(x1, y), line, LenDim};
}

// 보스 끝면의 바깥 모서리 반지름 (보조선이 나가는 점)
double hubEndRadius(const pulley::Shape &s, int side)
{
    if (s.hubStep(side))
        return s.hubR;
    return s.rimStep(side) ? s.rimInnerR : s.re;
}

} // namespace

QList<MyDimension> PulleySectionDims::build(const pulley::Shape &s, const QPointF &origin, double angleDeg,
                                            double gap, double step)
{
    QList<MyDimension> out;
    if (!s.ok())
        return out;
    const double hb = s.width / 2.0;

    QList<LocalDim> dims;
    // ── 지름 치수: 작은 것부터 바깥으로 ──
    double x = s.maxX() + gap;
    dims << vertical(s.hubRt, -s.r0, s.r0, x, BoreDim);
    x += step;
    if (s.key.valid()) {
        dims << vertical(s.hubRt, -s.r0, s.r0 + s.key.t2, x, KeyDim);
        x += step;
    }
    double xl = s.minX() - gap;                 // 왼쪽 단에만 보이는 지름의 치수선 자리
    if (s.hubStep(1)) {
        dims << vertical(s.hubRt, -s.hubR, s.hubR, x, DiaDim);
        x += step;
    } else if (s.hubStep(-1)) {
        dims << vertical(s.hubL, -s.hubR, s.hubR, xl, DiaDim);
        xl -= step;
    }
    if (s.rimStep(1)) {
        dims << vertical(hb, -s.rimInnerR, s.rimInnerR, x, DiaDim);
        x += step;
    } else if (s.rimStep(-1)) {
        dims << vertical(-hb, -s.rimInnerR, s.rimInnerR, xl, DiaDim);
    }
    dims << vertical(hb, -s.rp, s.rp, x, PitchDim);
    x += step;
    dims << vertical(hb, -s.re, s.re, x, DiaDim);

    // ── 길이 치수: 단면 위 (홈 피치 e·끝 거리 f → 전체 폭 B) ──
    double y = s.re + gap;
    const int n = s.centers.size();
    if (n > 1) {
        dims << horizontal(s.centers.at(n - 2), s.centers.at(n - 1), s.re, y);
        dims << horizontal(s.centers.at(n - 1), hb, s.re, y);
        y += step;
    }
    dims << horizontal(-hb, hb, s.re, y);

    // ── 웹 두께: 아래쪽 보스와 림 사이 ──
    if (s.web) {
        const double yw = -(qMax(s.hubR, s.r0) + s.rimInnerR) / 2.0;
        dims << horizontal(s.bodyL, s.bodyRt, yw, yw);
    }
    // ── 보스 위치: 단면 아래에 양쪽 돌출·들어감, 그 바깥 단에 보스 길이 ──
    double yb = -(s.re + gap);
    bool offset = false;
    for (int side = -1; side <= 1; side += 2) {
        if (std::fabs(s.hubProjection(side)) < 1e-6)
            continue;
        offset = true;
        const QPointF hubPt(s.hubEnd(side), -hubEndRadius(s, side)), rimPt(side * hb, -s.re);
        const bool hubFirst = hubPt.x() < rimPt.x();
        dims << LocalDim{hubFirst ? hubPt : rimPt, hubFirst ? rimPt : hubPt, yb, LenDim};
    }
    if (offset)
        dims << LocalDim{QPointF(s.hubL, -hubEndRadius(s, -1)), QPointF(s.hubRt, -hubEndRadius(s, 1)), yb - step, LenDim};

    for (int i = 0; i < dims.size(); ++i) {
        const LocalDim &d = dims.at(i);
        const QPointF mid = (d.a + d.b) * 0.5;
        const bool isVertical = (d.kind != LenDim);
        const QPointF linePt = isVertical ? QPointF(d.line, mid.y()) : QPointF(mid.x(), d.line);
        MyDimension m{MyVector(toWorld(d.a, origin, angleDeg)), MyVector(toWorld(d.b, origin, angleDeg)),
                      MyVector(toWorld(linePt, origin, angleDeg)), QString()};
        m.dimensionType = DimensionType::Linear;
        m.useFixedAngle = true;
        m.fixedAngle = std::fmod(angleDeg + (isVertical ? 90.0 : 0.0) + 360.0, 360.0);
        if (d.kind == DiaDim || d.kind == BoreDim)
            m.prefix = QStringLiteral("Ø");
        if (d.kind == PitchDim)
            m.prefix = QStringLiteral("P.C.D Ø");
        if (d.kind == BoreDim) {
            // 축·기어 도구와 같은 표기: 끼워맞춤 기호는 꼬리말에
            m.tolType = ToleranceType::FitCode;
            m.fitCode = QStringLiteral("H7");
            m.suffix  = QStringLiteral("H7");
        }
        out.append(m);
    }
    return out;
}
