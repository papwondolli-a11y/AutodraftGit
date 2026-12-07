#include "holefeature.h"

#include <algorithm>
#include <cmath>

double HoleFeature::radiusFromAxis() const
{
    return std::hypot(y, z);
}

bool HoleFeature::openToward(bool leftSideView) const
{
    return hole.throughHole || (leftSideView == leftSide);
}

bool HoleFeature::materialRange(const QList<RevolveLoop> &loops, double &lo, double &hi) const
{
    // 구멍 중심 높이 R 의 수평선이 재료를 지나는 구간
    const double R = radiusFromAxis();
    QList<double> xs;
    for (int i = 0; i < loops.size(); ++i) {
        const QPolygonF &p = loops.at(i).pts;
        for (int k = 0; k < p.size(); ++k) {
            const QPointF a = p.at(k), b = p.at((k + 1) % p.size());
            if ((a.y() > R) == (b.y() > R))
                continue;
            xs << a.x() + (R - a.y()) * (b.x() - a.x()) / (b.y() - a.y());
        }
    }
    std::sort(xs.begin(), xs.end());
    if (xs.size() < 2)
        return false;
    lo = xs.first();
    hi = xs.last();
    return hi - lo > 1e-6;
}

bool HoleFeature::xRange(const QList<RevolveLoop> &loops, double &x0, double &x1) const
{
    double lo = 0.0, hi = 0.0;
    if (!materialRange(loops, lo, hi))
        return false;
    const double depth = drillDepth(hi - lo);
    if (hole.throughHole) {
        x0 = lo;
        x1 = hi;
    } else if (leftSide) {
        x0 = lo;
        x1 = std::min(hi, lo + depth);
    } else {
        x1 = hi;
        x0 = std::max(lo, hi - depth);
    }
    return x1 - x0 > 1e-6;
}

namespace {
const double kPi = 3.14159265358979323846;

// 호 점들 (중심 c, 반지름 r, 각 a0 → a1, 끝점 포함 — 시작점 제외)
void pushArc(std::vector<QPointF> &out, const QPointF &c, double r, double a0, double a1)
{
    const int n = 12;                                   // 한 조각 7.5° 이하 (단면 꼭짓점 판정 10° 보다 작게)
    for (int k = 1; k <= n; ++k) {
        const double a = a0 + (a1 - a0) * k / n;
        out.push_back(c + QPointF(std::cos(a), std::sin(a)) * r);
    }
}

// 구멍 단면 (t, r) 꺾은선에 모서리 R·C 를 넣음 (2026-12-08)
//   · 입구 테두리 = 1 번 꼭짓점 (−over, R0) → 재료 모서리 (0, R0) 에 R·C
//   · 출구 테두리 (관통) = 끝에서 둘째 꼭짓점 (thickness + over, R1) → 재료 모서리 (thickness, R1)
//   · 그 밖 = 안쪽 꼭짓점 (카운터보어 단의 안쪽 구석·바깥 모서리 등) — 두 이웃 변 사이에 R·C
void applyCorners(std::vector<QPointF> &p, const MyHole &hole, double thickness, double over,
                  QList<QPair<QPointF, double>> *arcs)
{
    const double tol = 0.02;
    for (int ci = 0; ci < hole.profileCorners.size(); ++ci) {
        const HoleProfileCorner &c = hole.profileCorners.at(ci);
        const int n = int(p.size());
        if (n < 4)
            return;
        int idx = -1;
        for (int i = 1; i + 1 < n && idx < 0; ++i) {
            const bool rim = i == 1 || (hole.throughHole && i == n - 2);
            const double slack = rim ? over : 0.0;      // 테두리 꼭짓점은 면 밖으로 over 만큼 나가 있음
            if (p[i].y() > 1e-9 && std::fabs(p[i].y() - c.r) < tol && std::fabs(p[i].x() - c.t) < tol + slack)
                idx = i;
        }
        if (idx < 0)
            continue;                                   // 이 구멍에 그 모서리가 없음 (모양이 바뀜)
        std::vector<QPointF> rep;                       // idx 꼭짓점을 대신할 점들
        if (idx == 1) {
            // 입구 테두리: 벽 r = R0, 면 t = 0 (재료는 t > 0, r > R0)
            const double R0 = p[1].y();
            const double sT = std::max(1e-6, c.round ? c.sT : c.sT), sR = c.round ? c.sT : c.sR;
            if (c.round) {
                rep.push_back(QPointF(-over, R0 + sR));
                rep.push_back(QPointF(0.0, R0 + sR));
                pushArc(rep, QPointF(sT, R0 + sR), sT, kPi, 1.5 * kPi);
                if (arcs)
                    *arcs << qMakePair(QPointF(sT, R0 + sR), sT);
            } else {
                rep.push_back(QPointF(-over, R0 + sR + over * sR / sT));
                rep.push_back(QPointF(sT, R0));
            }
        } else if (hole.throughHole && idx == n - 2) {
            // 출구 테두리: 벽 r = R1, 면 t = thickness (재료는 t < thickness)
            const double R1 = p[idx].y(), T = thickness;
            const double sT = std::max(1e-6, c.sT), sR = c.round ? c.sT : c.sR;
            if (c.round) {
                rep.push_back(QPointF(T - sT, R1));
                pushArc(rep, QPointF(T - sT, R1 + sR), sT, 1.5 * kPi, 2.0 * kPi);
                rep.push_back(QPointF(p[idx].x(), R1 + sR));
                if (arcs)
                    *arcs << qMakePair(QPointF(T - sT, R1 + sR), sT);
            } else {
                rep.push_back(QPointF(T - sT, R1));
                rep.push_back(QPointF(p[idx].x(), R1 + sR + over * sR / sT));
            }
        } else {
            // 안쪽 꼭짓점: 이웃 변 방향 dA (앞), dB (뒤). 축 방향(t)에 가까운 변 쪽 길이 = sT, 반지름 방향 = sR
            const QPointF V = p[idx];
            QPointF dA = p[idx - 1] - V, dB = p[idx + 1] - V;
            const double lA = std::hypot(dA.x(), dA.y()), lB = std::hypot(dB.x(), dB.y());
            if (lA < 1e-9 || lB < 1e-9)
                continue;
            dA /= lA;
            dB /= lB;
            const bool aAxial = std::fabs(dA.x()) >= std::fabs(dA.y());
            if (c.round) {
                const double R = c.sT;
                const double cosT = std::max(-1.0, std::min(1.0, dA.x() * dB.x() + dA.y() * dB.y()));
                const double th = std::acos(cosT);      // 두 변 사이 각
                if (th < 1e-3 || th > kPi - 1e-3)
                    continue;
                double d = R / std::tan(th * 0.5);      // 꼭짓점에서 접점까지
                d = std::min(d, std::min(lA, lB));
                const double Rr = d * std::tan(th * 0.5);
                QPointF bis = dA + dB;
                bis /= std::hypot(bis.x(), bis.y());
                const QPointF C = V + bis * (Rr / std::sin(th * 0.5));
                const QPointF P1 = V + dA * d, P2 = V + dB * d;
                double a0 = std::atan2(P1.y() - C.y(), P1.x() - C.x());
                double a1 = std::atan2(P2.y() - C.y(), P2.x() - C.x());
                double sw = a1 - a0;
                while (sw > kPi)
                    sw -= 2.0 * kPi;
                while (sw < -kPi)
                    sw += 2.0 * kPi;
                rep.push_back(P1);
                pushArc(rep, C, Rr, a0, a0 + sw);
                if (arcs)
                    *arcs << qMakePair(C, Rr);
            } else {
                const double sA = std::min(aAxial ? c.sT : c.sR, lA);
                const double sB = std::min(aAxial ? c.sR : c.sT, lB);
                rep.push_back(V + dA * sA);
                rep.push_back(V + dB * sB);
            }
        }
        if (rep.empty())
            continue;
        p.erase(p.begin() + idx);
        p.insert(p.begin() + idx, rep.begin(), rep.end());
    }
}
} // namespace

std::vector<QPointF> HoleFeature::cutProfile(const MyHole &holeIn, double thickness, double over, double *headDepth,
                                             QList<QPair<QPointF, double>> *arcs)
{
    std::vector<QPointF> p;
    const MyHole hole = holeIn.cutShape();              // 입구 모따기 C → 45° 카운터싱크 (2026-12-07)
    const double curR = hole.diameter * 0.5;
    if (curR <= 1e-9)
        return p;
    double totalDepth = hole.throughHole ? thickness : hole.depth;
    if (totalDepth <= 0.0)
        totalDepth = hole.diameter;
    p.push_back(QPointF(-over, 0.0));
    double cur = 0.0;
    bool started = false;
    // 1) 카운터보어
    if (hole.hasCounterbore && hole.cbDiameter > hole.diameter) {
        const double cbR = hole.cbDiameter * 0.5;
        const double cbBottom = std::min(std::max(0.0, hole.cbDepth), totalDepth);
        // 카운터보어 입구 모따기 C (베어링 자리 입구 등, 2026-12-07): 입구 밖 (−over) 에서 cbR + C + over → 깊이 C 에서 cbR
        const double ce = std::min(std::max(0.0, hole.edgeChamfer), cbBottom);
        if (ce > 1e-9) {
            p.push_back(QPointF(-over, cbR + ce + over));
            p.push_back(QPointF(ce, cbR));
        } else {
            p.push_back(QPointF(-over, cbR));
        }
        p.push_back(QPointF(cbBottom, cbR));
        cur = cbBottom;
        started = true;
    }
    // 2) 카운터싱크 (입구 밖으로 연장)
    if (hole.hasCountersink && hole.csDiameter > hole.diameter) {
        const double csR = hole.csDiameter * 0.5;
        const double half = std::clamp(hole.csAngle, 10.0, 170.0) * 0.5 * 3.14159265358979323846 / 180.0;
        const double depth = std::min((csR - curR) / std::tan(half), std::max(0.0, totalDepth - cur));
        if (!started) {
            p.push_back(QPointF(-over, csR + over * std::tan(half)));
            started = true;
        } else {
            p.push_back(QPointF(cur, csR));
        }
        cur += depth;
        p.push_back(QPointF(cur, std::max(curR, csR - depth * std::tan(half))));
    }
    if (!started)
        p.push_back(QPointF(-over, curR));
    else
        p.push_back(QPointF(cur, curR));
    if (headDepth)
        *headDepth = cur;
    // 3) 드릴 깊이
    if (hole.throughHole) {
        const double bottom = thickness + over;
        // 출구 모따기 C (관통 구멍 반대쪽 면, 2026-12-07): 깊이 thickness − C 에서 curR → 출구 밖에서 curR + C + over
        const double cx = std::min(std::max(0.0, hole.exitChamfer), std::max(0.0, thickness - cur));
        if (cx > 1e-9) {
            p.push_back(QPointF(thickness - cx, curR));
            p.push_back(QPointF(bottom, curR + cx + over));
        } else {
            p.push_back(QPointF(bottom, curR));
        }
        p.push_back(QPointF(bottom, 0.0));
    } else {
        HoleFeature tmp;
        tmp.hole = hole;
        const double bottom = std::max(cur, tmp.drillDepth(thickness));
        p.push_back(QPointF(bottom, curR));
        p.push_back(QPointF(bottom + curR / std::tan(59.0 * 3.14159265358979323846 / 180.0), 0.0));   // 드릴 끝 원뿔
    }
    if (!hole.profileCorners.isEmpty())
        applyCorners(p, hole, thickness, over, arcs);   // 단면 모서리 R·C (정면 단면에서 FILLET·CHAMFER)
    return p;
}

QPainterPath HoleFeature::frontArea(const QPointF &top, const QPointF &dir, double thickness) const
{
    QPainterPath path;
    const std::vector<QPointF> prof = cutProfile(hole, thickness, 0.0);
    if (prof.size() < 3)
        return path;
    const double len = std::hypot(dir.x(), dir.y());
    if (len < 1e-12)
        return path;
    const QPointF d(dir.x() / len, dir.y() / len);
    const QPointF w(-d.y(), d.x());                      // 폭 방향
    QPolygonF poly;
    for (size_t i = 0; i < prof.size(); ++i)             // 한쪽 벽 (입구 → 바닥)
        poly << top + d * prof[i].x() + w * prof[i].y();
    for (size_t i = prof.size(); i-- > 0;)               // 반대쪽 벽 (바닥 → 입구)
        poly << top + d * prof[i].x() - w * prof[i].y();
    poly << poly.first();
    path.addPolygon(poly);
    path.closeSubpath();
    return path;
}

double HoleFeature::drillDepth(double thickness) const
{
    const MyHole hole = this->hole.cutShape();          // 입구 모따기 C 포함 (cutProfile 과 같은 깊이)
    // 그리기 탭 "구멍 단면"(HoleSectionGenerator)·3D 커터와 같은 규칙
    if (hole.throughHole)
        return thickness;
    double totalDepth = hole.depth > 0.0 ? hole.depth : hole.diameter;
    // 카운터보어·카운터싱크 깊이 (입구부터)
    double cur = 0.0;
    const double curR = hole.diameter * 0.5;
    if (hole.hasCounterbore && hole.cbDiameter > hole.diameter)
        cur = std::min(std::max(0.0, hole.cbDepth), totalDepth);
    if (hole.hasCountersink && hole.csDiameter > hole.diameter) {
        const double half = std::clamp(hole.csAngle, 10.0, 170.0) * 0.5 * 3.14159265358979323846 / 180.0;
        cur += std::min((hole.csDiameter * 0.5 - curR) / std::tan(half), std::max(0.0, totalDepth - cur));
    }
    if (hole.isThreaded) {
        // 막힌 탭: 드릴 깊이 = 나사 깊이 + 탭 드릴 여유 (호칭 M12 이상 3, 미만 2) — depth 필드와 무관
        double majorDia = 0.0, pitch = 0.0;
        const bool ok = MyHole::parseThreadSpec(hole.threadSpec, majorDia, pitch);
        return cur + std::max(0.0, hole.threadDepth) + ((ok && majorDia >= 12.0) ? 3.0 : 2.0);
    }
    return std::max(cur, totalDepth);
}
