#include "gearsectiondims.h"

#include <QRectF>
#include <algorithm>
#include <cmath>

const int kGearDimDataKey = 20261218;

namespace {

struct LocalDim {
    QPointF a, b;     // 측정점 (단면 로컬, center 기준)
    double  line;     // 치수선 위치 (지름 치수 = x, 길이 치수 = y)
    int     kind;     // Kind
};

enum Kind { DiaDim = 0, BoreDim, KeyDim, LenDim };

QPointF toWorld(const QPointF &p, const QPointF &origin, double angleDeg)
{
    const double a = angleDeg * M_PI / 180.0;
    const double c = std::cos(a), s = std::sin(a);
    return origin + QPointF(p.x() * c - p.y() * s, p.x() * s + p.y() * c);
}

bool hubVisible(const gear::SectionShape &s)
{
    // 원판형에서 보스가 이폭 안에 묻히면 단면에 보이지 않는다
    return s.hubR > s.r0 && (s.web || s.hubHalfLen > s.faceWidth / 2.0 + 1e-6);
}

double sectionHalfLen(const gear::SectionShape &s)
{
    return std::max(std::fabs(s.xMin), std::fabs(s.xMax));
}

} // namespace

int GearSectionDims::diameterCount(const gear::SectionShape &s)
{
    int n = 2;                                    // 구멍, 이끝원
    if (s.key.valid()) ++n;
    if (hubVisible(s)) ++n;
    if (s.web) ++n;
    return n;
}

int GearSectionDims::outerLengthRows(const gear::SectionShape &s)
{
    return (s.hubR > s.r0 && s.hubHalfLen > s.faceWidth / 2.0 + 1e-6) ? 2 : 1;
}

QList<MyDimension> GearSectionDims::build(const gear::SectionShape &s, const QPointF &center,
                                          const QPointF &origin, double angleDeg, const Options &o)
{
    QList<MyDimension> out;
    if (!s.ok()) return out;

    const double sx = (o.diaSide >= 0) ? 1.0 : -1.0;
    const double sy = (o.lenSide >= 0) ? 1.0 : -1.0;
    const double hb = s.faceWidth / 2.0;
    const double xEnd = sx * s.boreHalfLen;                // 축 구멍 끝
    const double xOuter = sectionHalfLen(s);
    const bool keyUp = s.key.valid();                       // 키홈은 위쪽 단면에만

    QList<LocalDim> dims;
    // ── 지름 치수: 작은 것부터 바깥으로 ──
    int col = 0;
    auto colX = [&](int k) { return sx * (xOuter + o.gap + k * o.step); };
    dims.append(LocalDim{QPointF(xEnd, -s.r0), QPointF(xEnd, s.r0), colX(col++), BoreDim});
    if (keyUp)
        dims.append(LocalDim{QPointF(xEnd, -s.r0), QPointF(xEnd, s.r0 + s.key.t2), colX(col++), KeyDim});
    if (hubVisible(s)) {
        const double xh = sx * s.hubHalfLen;
        dims.append(LocalDim{QPointF(xh, -s.hubR), QPointF(xh, s.hubR), colX(col++), DiaDim});
    }
    if (s.web)
        dims.append(LocalDim{QPointF(sx * hb, -s.rimInnerR), QPointF(sx * hb, s.rimInnerR), colX(col++), DiaDim});
    dims.append(LocalDim{QPointF(sx * hb, -s.ra), QPointF(sx * hb, s.ra), colX(col++), DiaDim});

    // ── 길이 치수: 단면 바깥 단 ──
    int row = 0;
    auto rowY = [&](int k) { return sy * (s.ra + o.gap + k * o.step); };
    dims.append(LocalDim{QPointF(-hb, sy * s.ra), QPointF(hb, sy * s.ra), rowY(row++), LenDim});
    if (s.hubR > s.r0 && s.hubHalfLen > hb + 1e-6)
        dims.append(LocalDim{QPointF(-s.hubHalfLen, sy * s.hubR), QPointF(s.hubHalfLen, sy * s.hubR),
                             rowY(row++), LenDim});

    // ── 길이 치수: 림과 보스 사이 빈자리 (웹형) ──
    if (s.web) {
        double inner = (s.hubR > s.r0) ? s.hubR : s.r0;      // 웹이 시작하는 반지름
        if (sy > 0 && keyUp && inner < s.r0 + s.key.t2) inner = s.r0 + s.key.t2;
        const double gapH = s.rimInnerR - inner;
        if (gapH > 1e-6) {
            const bool shortHub = s.hubR > s.r0 && s.hubHalfLen < hb - 1e-6 && s.hubHalfLen > s.webHalfThk + 1e-6;
            if (shortHub)
                dims.append(LocalDim{QPointF(-s.hubHalfLen, sy * s.hubR), QPointF(s.hubHalfLen, sy * s.hubR),
                                     sy * (inner + gapH * 0.3), LenDim});
            const double yw = sy * (inner + gapH * (shortHub ? 0.7 : 0.5));
            dims.append(LocalDim{QPointF(-s.webHalfThk, yw), QPointF(s.webHalfThk, yw), yw, LenDim});
        }
    }

    for (int i = 0; i < dims.size(); ++i) {
        const LocalDim &d = dims.at(i);
        const QPointF a = toWorld(center + d.a, origin, angleDeg);
        const QPointF b = toWorld(center + d.b, origin, angleDeg);
        const QPointF mid = (d.a + d.b) * 0.5;
        const bool vertical = (d.kind != LenDim);
        const QPointF linePt = vertical ? QPointF(d.line, mid.y()) : QPointF(mid.x(), d.line);
        MyDimension m{MyVector(a), MyVector(b), MyVector(toWorld(center + linePt, origin, angleDeg)), QString()};
        m.dimensionType = DimensionType::Linear;
        m.useFixedAngle = true;
        m.fixedAngle    = std::fmod(angleDeg + (vertical ? 90.0 : 0.0) + 360.0, 360.0);
        if (d.kind == DiaDim || d.kind == BoreDim)
            m.prefix = QStringLiteral("Ø");
        if (d.kind == BoreDim) {
            // 축 도구와 같은 표기: 등급기호는 꼬리말에
            m.tolType = ToleranceType::FitCode;
            m.fitCode = QStringLiteral("H7");
            m.suffix  = QStringLiteral("H7");
        }
        out.append(m);
    }
    return out;
}

QRectF GearSectionDims::localExtent(const gear::SectionShape &s, const Options &o, double textH)
{
    const double xOuter = sectionHalfLen(s);
    const double xDim = xOuter + o.gap + (diameterCount(s) - 1) * o.step + textH * 1.5;
    const double yDim = s.ra + o.gap + (outerLengthRows(s) - 1) * o.step + textH * 1.5;
    const double left   = (o.diaSide >= 0) ? -xOuter : -xDim;
    const double right  = (o.diaSide >= 0) ? xDim : xOuter;
    const double bottom = (o.lenSide >= 0) ? -s.ra : -yDim;
    const double top    = (o.lenSide >= 0) ? yDim : s.ra;
    return QRectF(QPointF(left, bottom), QPointF(right, top));
}
