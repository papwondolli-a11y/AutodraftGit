#include "autodimensioner.h"

#include "arcitem.h"
#include "caditem.h"
#include "circleitem.h"
#include "hatchitem.h"
#include "holeitem.h"
#include "mechpartdata.h"
#include "layer.h"
#include "layermanager.h"
#include "lineitem.h"
#include "mypolyline.h"
#include "polylineitem.h"

#include <QLineF>
#include <QRectF>
#include <algorithm>
#include <cmath>

namespace {
const double kTol = 0.01;   // 같은 좌표로 보는 거리 [mm]

bool samePt(const QPointF &a, const QPointF &b) { return QLineF(a, b).length() < kTol; }

// a 가 b 보다 치수선 쪽(가로 치수 = y, 세로 치수 = x; signedStep 부호 방향)으로 더 바깥인가
bool farther(const QPointF &a, const QPointF &b, bool alongX, double signedStep)
{
    const double va = alongX ? a.y() : a.x(), vb = alongX ? b.y() : b.x();
    return signedStep > 0.0 ? va > vb : va < vb;
}

MyDimension linearDim(const QPointF &a, const QPointF &b, const QPointF &linePt, double angle)
{
    MyDimension d{MyVector(a), MyVector(b), MyVector(linePt), QString()};
    d.dimensionType = DimensionType::Linear;
    d.useFixedAngle = true;
    d.fixedAngle = angle;
    return d;
}
} // namespace

bool AutoDimensioner::isSolid(const QGraphicsItem *item, LayerManager *layers)
{
    const CadItem *ci = dynamic_cast<const CadItem *>(item);
    if (!ci) return false;
    if (ci->pen().style() != Qt::SolidLine) return false;      // 중심선·숨은선·가상선
    if (layers) {
        Layer *l = layers->getLayer(ci->layerName());
        if (l) {
            const QString lt = l->linetype().trimmed();
            if (!lt.isEmpty() && lt.compare(QStringLiteral("Continuous"), Qt::CaseInsensitive) != 0 &&
                lt.compare(QStringLiteral("ByLayer"), Qt::CaseInsensitive) != 0)
                return false;
        }
    }
    return true;
}

bool AutoDimensioner::isCenterLine(const QGraphicsItem *item, LayerManager *layers)
{
    const CadItem *ci = dynamic_cast<const CadItem *>(item);
    if (!ci) return false;
    // 레이어 선 종류 이름: CenterLine·DashDotLine 계열 (DashLine = 숨은선, DivideLine = 가상선 제외)
    if (layers) {
        if (Layer *l = layers->getLayer(ci->layerName())) {
            const QString lt = l->linetype().trimmed().toLower();
            if (lt.contains(QStringLiteral("center")) || lt.contains(QStringLiteral("dashdot")) ||
                lt.contains(QStringLiteral("중심")))
                return true;
        }
    }
    // 객체 자체 선 모양: 일점쇄선 (Qt 기본 또는 긴-틈-짧은-틈 4토막 패턴)
    const QPen pen = ci->pen();
    if (pen.style() == Qt::DashDotLine) return true;
    if (pen.style() == Qt::CustomDashLine && pen.dashPattern().size() == 4) return true;
    return false;
}

void AutoDimensioner::addSegment(const QPointF &a, const QPointF &b, QList<QLineF> &segs)
{
    if (QLineF(a, b).length() > kTol) segs.append(QLineF(a, b));
}

QList<double> AutoDimensioner::uniqueSorted(QList<double> v, double tol)
{
    std::sort(v.begin(), v.end());
    QList<double> out;
    for (int i = 0; i < v.size(); ++i)
        if (out.isEmpty() || v.at(i) - out.last() > tol) out.append(v.at(i));
    return out;
}

void AutoDimensioner::chain(const QList<Feature> &feats, bool alongX, double baseLine, double step,
                            Result &res, bool overall)
{
    // 좌표값마다 치수선 쪽으로 가장 바깥 점을 치수보조선 기점으로 (step 부호 = 치수선 쪽: + 위/오른쪽, − 아래/왼쪽)
    QList<double> vals;
    for (int i = 0; i < feats.size(); ++i) {
        const Feature &f = feats.at(i);
        if (alongX && f.useX) vals.append(f.p.x());
        if (!alongX && f.useY) vals.append(f.p.y());
    }
    const QList<double> u = uniqueSorted(vals, kTol);
    if (u.size() < 2) return;

    QList<QPointF> origin;
    for (int k = 0; k < u.size(); ++k) {
        bool found = false;
        QPointF best;
        for (int i = 0; i < feats.size(); ++i) {
            const Feature &f = feats.at(i);
            const double v = alongX ? f.p.x() : f.p.y();
            if ((alongX && !f.useX) || (!alongX && !f.useY) || std::fabs(v - u.at(k)) > kTol) continue;
            if (!found || farther(f.p, best, alongX, step)) {
                best = f.p;
                found = true;
            }
        }
        origin.append(best);
    }

    const double angle = alongX ? 0.0 : 90.0;
    for (int k = 0; k + 1 < origin.size(); ++k) {
        const QPointF a = origin.at(k), b = origin.at(k + 1);
        const QPointF mid = (a + b) * 0.5;
        const QPointF lp = alongX ? QPointF(mid.x(), baseLine) : QPointF(baseLine, mid.y());
        res.dims.append(linearDim(a, b, lp, angle));
        if (alongX) ++res.chainX;
        else        ++res.chainY;
    }
    if (overall && origin.size() > 2) {   // 전체 치수 한 단 바깥
        const QPointF a = origin.first(), b = origin.last();
        const QPointF mid = (a + b) * 0.5;
        const double line = baseLine + step;
        const QPointF lp = alongX ? QPointF(mid.x(), line) : QPointF(line, mid.y());
        res.dims.append(linearDim(a, b, lp, angle));
        if (alongX) ++res.chainX;
        else        ++res.chainY;
    }
}

bool AutoDimensioner::outerFace(const QList<QLineF> &segs, bool alongX, double coord, int dirSign)
{
    // 형상 전체 범위 (광선을 어디까지 볼지)
    double lo = 0.0, hi = 0.0;
    for (int i = 0; i < segs.size(); ++i) {
        const QLineF &s = segs.at(i);
        const double a = alongX ? std::min(s.x1(), s.x2()) : std::min(s.y1(), s.y2());
        const double b = alongX ? std::max(s.x1(), s.x2()) : std::max(s.y1(), s.y2());
        if (i == 0 || a < lo) lo = a;
        if (i == 0 || b > hi) hi = b;
    }
    const double far = dirSign > 0 ? hi + 1.0 : lo - 1.0;
    for (int i = 0; i < segs.size(); ++i) {
        const QLineF &f = segs.at(i);
        // coord 위치에 놓인, 치수 방향에 수직인 선 (가로 치수면 수직선)
        const bool perp = alongX ? std::fabs(f.dx()) < kTol : std::fabs(f.dy()) < kTol;
        if (!perp) continue;
        if (std::fabs((alongX ? f.x1() : f.y1()) - coord) > kTol) continue;
        const double t1 = alongX ? f.y1() : f.x1(), t2 = alongX ? f.y2() : f.x2();
        if (std::fabs(t2 - t1) < kTol) continue;
        // 선의 25%·50%·75% 위치에서 바깥으로 광선을 쏴 다른 선과 만나는지 본다
        const double fr[3] = {0.25, 0.5, 0.75};
        for (int k = 0; k < 3; ++k) {
            const double t = t1 + (t2 - t1) * fr[k];
            const double from = coord + dirSign * kTol * 2.0;
            const QLineF ray = alongX ? QLineF(from, t, far, t) : QLineF(t, from, t, far);
            bool blocked = false;
            for (int j = 0; j < segs.size() && !blocked; ++j) {
                if (j == i) continue;
                QPointF ip;
                blocked = ray.intersects(segs.at(j), &ip) == QLineF::BoundedIntersection;
            }
            if (!blocked) return true;
        }
    }
    return false;
}

bool AutoDimensioner::symmetric(const QList<Feature> &feats, bool alongX, double axis, double baseLine,
                                double step, const QList<QPainterPath> &hatches, const QList<QLineF> &segs,
                                Result &res)
{
    // 축에서 잰 부호 있는 거리 → 위(+)·아래(−) 쪽 값
    QList<double> plus, minus;
    for (int i = 0; i < feats.size(); ++i) {
        const Feature &f = feats.at(i);
        if ((alongX && !f.useX) || (!alongX && !f.useY)) continue;
        const double d = (alongX ? f.p.x() : f.p.y()) - axis;
        if (d > kTol) plus.append(d);
        else if (d < -kTol) minus.append(-d);
    }
    const QList<double> up = uniqueSorted(plus, kTol), dn = uniqueSorted(minus, kTol);
    QList<double> sym, upOnly, dnOnly;
    for (int i = 0; i < up.size(); ++i) {
        bool m = false;
        for (int j = 0; j < dn.size() && !m; ++j) m = std::fabs(up.at(i) - dn.at(j)) < kTol;
        (m ? sym : upOnly).append(up.at(i));
    }
    for (int j = 0; j < dn.size(); ++j) {
        bool m = false;
        for (int i = 0; i < sym.size() && !m; ++i) m = std::fabs(sym.at(i) - dn.at(j)) < kTol;
        if (!m) dnOnly.append(dn.at(j));
    }
    const int total = sym.size() + upOnly.size() + dnOnly.size();
    if (sym.size() < 2 || sym.size() * 2 < total) return false;   // 절반 이상 대칭일 때만

    // 그 값의 점 중 치수선 쪽으로 가장 바깥 점
    auto originAt = [&](double signedD, QPointF &out) {
        bool found = false;
        for (int i = 0; i < feats.size(); ++i) {
            const Feature &f = feats.at(i);
            if ((alongX && !f.useX) || (!alongX && !f.useY)) continue;
            const double d = (alongX ? f.p.x() : f.p.y()) - axis;
            if (std::fabs(d - signedD) > kTol) continue;
            if (!found || farther(f.p, out, alongX, step)) {
                out = f.p;
                found = true;
            }
        }
        return found;
    };
    // 해칭 안인가 (단면의 살)
    auto solidAt = [&](const QPointF &pt) {
        for (int i = 0; i < hatches.size(); ++i)
            if (hatches.at(i).contains(pt)) return true;
        return false;
    };
    // 구멍(원통 내면) 판정: 그 값의 선 위 어느 위치에서든 축 쪽은 비어 있고 바깥쪽 바로 옆은 해칭
    //   sides: +1 = 위(+)쪽만, −1 = 아래(−)쪽만, 0 = 양쪽 모두
    double ext = 0.0;
    for (int i = 0; i < feats.size(); ++i)
        ext = std::max(ext, std::fabs((alongX ? feats.at(i).p.x() : feats.at(i).p.y()) - axis));
    const double eps = std::max(0.05, 0.01 * ext);
    auto isBore = [&](double d, int sides) {
        if (hatches.isEmpty()) return false;
        QList<double> ts;
        for (int i = 0; i < feats.size(); ++i) {
            const Feature &f = feats.at(i);
            const double v = (alongX ? f.p.x() : f.p.y()) - axis;
            if (std::fabs(std::fabs(v) - d) > kTol) continue;
            ts.append(alongX ? f.p.y() : f.p.x());
        }
        ts = uniqueSorted(ts, kTol);
        QList<double> probe;
        for (int i = 0; i < ts.size(); ++i) {
            probe.append(ts.at(i) + eps);
            probe.append(ts.at(i) - eps);
            if (i > 0) probe.append((ts.at(i - 1) + ts.at(i)) * 0.5);
        }
        auto at = [&](double off, double t) {
            return alongX ? QPointF(axis + off, t) : QPointF(t, axis + off);
        };
        for (int k = 0; k < probe.size(); ++k) {
            const double t = probe.at(k);
            if (solidAt(at(0.0, t))) continue;
            const bool up = solidAt(at(d + eps, t)) && !solidAt(at(d - eps, t));
            const bool dn = solidAt(at(-d - eps, t)) && !solidAt(at(-d + eps, t));
            if ((sides >= 0 ? up : true) && (sides <= 0 ? dn : true) && (sides != 0 || (up && dn))) return true;
        }
        return false;
    };
    auto isCenterVal = [&](double signedD) {
        for (int i = 0; i < feats.size(); ++i) {
            const Feature &f = feats.at(i);
            if (!f.center || (alongX && !f.useX) || (!alongX && !f.useY)) continue;
            if (std::fabs((alongX ? f.p.x() : f.p.y()) - axis - signedD) < kTol) return true;
        }
        return false;
    };

    // 남기는 것: 바깥 외형(가장 큰 대칭 폭), 바깥 외형 단 폭(예: 받침대를 뺀 하우징 폭),
    //   중심선(구멍 중심) 사이, 구멍(Ø), 키홈(구멍 + t2)
    struct Span { QPointF a, b; bool dia; };
    QList<Span> spans;
    double maxSym = 0.0;
    for (int i = 0; i < sym.size(); ++i) maxSym = std::max(maxSym, sym.at(i));
    for (int i = 0; i < sym.size(); ++i) {
        const double d = sym.at(i);
        const bool bore = isBore(d, 0);
        const bool center = isCenterVal(d) && isCenterVal(-d);
        // 양쪽 면이 모두 바깥에서 보이는 외형 면 (안쪽 단차·구멍 안 단차는 아님)
        const bool outer = !bore && outerFace(segs, alongX, axis + d, 1) && outerFace(segs, alongX, axis - d, -1);
        if (!bore && !center && !outer && std::fabs(d - maxSym) > kTol) continue;
        Span sp;
        originAt(d, sp.a);
        originAt(-d, sp.b);
        sp.dia = bore;
        spans.append(sp);
    }
    // 한쪽에만 있는 값: 아래쪽만(예: 키홈 반대편 구멍선) → 구멍이면 거울점까지 Ø,
    //   위쪽만(예: 키홈 바닥) → 그보다 작은 아래쪽 구멍 값과 이어서 (구멍 + t2)
    QList<double> dnBore;
    for (int j = 0; j < dnOnly.size(); ++j) {
        if (!isBore(dnOnly.at(j), -1)) continue;
        dnBore.append(dnOnly.at(j));
        Span sp;
        originAt(-dnOnly.at(j), sp.b);
        sp.a = alongX ? QPointF(axis + dnOnly.at(j), sp.b.y()) : QPointF(sp.b.x(), axis + dnOnly.at(j));
        sp.dia = true;
        spans.append(sp);
    }
    for (int i = 0; i < upOnly.size(); ++i) {
        double best = -1.0;
        for (int j = 0; j < dnBore.size(); ++j)
            if (dnBore.at(j) < upOnly.at(i) && dnBore.at(j) > best) best = dnBore.at(j);
        if (best < 0.0) continue;
        Span sp;
        originAt(upOnly.at(i), sp.a);
        originAt(-best, sp.b);
        sp.dia = false;
        spans.append(sp);
    }
    // 전체 치수: 한쪽에만 있는 바깥 끝(예: 받침대 바닥)까지 포함한 형상 전체가
    //   가장 긴 치수보다 길면 맨 바깥에 전체 치수를 더한다 (하우징 전체 높이 등)
    {
        bool any = false;
        double lo = 0.0, hi = 0.0;
        for (int i = 0; i < feats.size(); ++i) {
            const Feature &f = feats.at(i);
            if ((alongX && !f.useX) || (!alongX && !f.useY)) continue;
            const double d = (alongX ? f.p.x() : f.p.y()) - axis;
            if (!any || d < lo) lo = d;
            if (!any || d > hi) hi = d;
            any = true;
        }
        double longest = 0.0;
        for (int i = 0; i < spans.size(); ++i)
            longest = std::max(longest, alongX ? std::fabs(spans.at(i).a.x() - spans.at(i).b.x())
                                               : std::fabs(spans.at(i).a.y() - spans.at(i).b.y()));
        if (any && hi - lo > longest + kTol) {
            Span sp;
            originAt(hi, sp.a);
            originAt(lo, sp.b);
            sp.dia = false;
            spans.append(sp);
        }
    }
    // 짧은 것부터 바깥으로
    for (int i = 0; i < spans.size(); ++i)
        for (int j = i + 1; j < spans.size(); ++j) {
            const double li = alongX ? std::fabs(spans.at(i).a.x() - spans.at(i).b.x())
                                     : std::fabs(spans.at(i).a.y() - spans.at(i).b.y());
            const double lj = alongX ? std::fabs(spans.at(j).a.x() - spans.at(j).b.x())
                                     : std::fabs(spans.at(j).a.y() - spans.at(j).b.y());
            if (lj < li) spans.swapItemsAt(i, j);
        }
    for (int k = 0; k < spans.size(); ++k) {
        const Span &sp = spans.at(k);
        const QPointF mid = (sp.a + sp.b) * 0.5;
        const double line = baseLine + k * step;
        const QPointF lp = alongX ? QPointF(mid.x(), line) : QPointF(line, mid.y());
        MyDimension d = linearDim(sp.a, sp.b, lp, alongX ? 0.0 : 90.0);
        if (sp.dia) d.prefix = QStringLiteral("Ø");
        res.dims.append(d);
        if (alongX) ++res.chainX;
        else        ++res.chainY;
    }
    return true;
}

bool AutoDimensioner::halfView(const QList<Feature> &feats, const QList<QLineF> &axes, const QRectF &box,
                               const QList<QLineF> &segs, bool alongX, double baseLine, double step, Result &res)
{
    // 형상 가장자리에 놓인 긴 중심선 = 반쪽 보기 대칭축
    double axis = 0.0;
    int sgn = 0;                                   // 형상이 축의 어느 쪽에 있나 (+1 / −1)
    for (int i = 0; i < axes.size() && sgn == 0; ++i) {
        const QLineF &ax = axes.at(i);
        if (alongX) {
            if (std::fabs(ax.dx()) > kTol || std::fabs(ax.dy()) < 0.5 * box.height()) continue;
            if (std::fabs(ax.x1() - box.left()) < kTol)       { axis = ax.x1(); sgn = 1; }
            else if (std::fabs(ax.x1() - box.right()) < kTol) { axis = ax.x1(); sgn = -1; }
        } else {
            if (std::fabs(ax.dy()) > kTol || std::fabs(ax.dx()) < 0.5 * box.width()) continue;
            if (std::fabs(ax.y1() - box.top()) < kTol)         { axis = ax.y1(); sgn = 1; }
            else if (std::fabs(ax.y1() - box.bottom()) < kTol) { axis = ax.y1(); sgn = -1; }
        }
    }
    if (sgn == 0) return false;

    // 남기는 값: 바깥 외형(가장 먼 값), 바깥 외형 단(예: 받침대를 뺀 하우징 폭),
    //   보이는 구멍(원)의 중심 — 중심선만 있는 값(숨은 탭 구멍 등)은 넣지 않음
    QList<double> vals;
    double maxD = 0.0;
    for (int i = 0; i < feats.size(); ++i) {
        const Feature &f = feats.at(i);
        if ((alongX && !f.useX) || (!alongX && !f.useY)) continue;
        const double d = sgn * ((alongX ? f.p.x() : f.p.y()) - axis);
        if (d <= kTol) continue;
        maxD = std::max(maxD, d);
        if (f.hole) vals.append(d);
        else if (outerFace(segs, alongX, axis + sgn * d, sgn)) vals.append(d);
    }
    if (maxD <= kTol) return false;
    vals.append(maxD);
    vals = uniqueSorted(vals, kTol);

    for (int k = 0; k < vals.size(); ++k) {
        const double target = axis + sgn * vals.at(k);
        QPointF end;
        bool found = false;
        for (int i = 0; i < feats.size(); ++i) {
            const Feature &f = feats.at(i);
            if ((alongX && !f.useX) || (!alongX && !f.useY)) continue;
            if (std::fabs((alongX ? f.p.x() : f.p.y()) - target) > kTol) continue;
            if (!found || farther(f.p, end, alongX, step)) {
                end = f.p;
                found = true;
            }
        }
        if (!found) continue;
        // 반치수 = 첫 점: 치수보조선 점(화살표 쪽), 둘째 점: 중심(대칭축, 치수선이 축 너머로 조금 나감)
        const QPointF center = alongX ? QPointF(axis, end.y()) : QPointF(end.x(), axis);
        const double line = baseLine + k * step;
        const QPointF lp = alongX ? QPointF((center.x() + end.x()) * 0.5, line) : QPointF(line, (center.y() + end.y()) * 0.5);
        MyDimension d = linearDim(end, center, lp, alongX ? 0.0 : 90.0);
        d.dimensionType = DimensionType::HalfDimension;
        res.dims.append(d);
        if (alongX) ++res.chainX;
        else        ++res.chainY;
    }
    return true;
}

void AutoDimensioner::rounds(const QList<Round> &list, double step, Result &res)
{
    QList<bool> used;
    for (int i = 0; i < list.size(); ++i) used.append(false);
    for (int i = 0; i < list.size(); ++i) {
        if (used.at(i)) continue;
        // 같은 종류·같은 크기 묶음 — 오른쪽 위 것에 치수
        int n = 0, pick = i;
        for (int j = i; j < list.size(); ++j) {
            if (used.at(j) || list.at(j).full != list.at(i).full || std::fabs(list.at(j).r - list.at(i).r) > kTol)
                continue;
            used[j] = true;
            ++n;
            const QPointF cj = list.at(j).c, cp = list.at(pick).c;
            if (cj.x() + cj.y() > cp.x() + cp.y()) pick = j;
        }
        const Round &rd = list.at(pick);
        const double a = rd.midDeg * M_PI / 180.0;
        const QPointF dir(std::cos(a), std::sin(a));
        MyDimension d;
        d.dimensionType = rd.full ? DimensionType::Diametric : DimensionType::Radial;
        d.isFullCircle = rd.full;
        d.start = MyVector(rd.c);
        d.end = MyVector(rd.c + QPointF(rd.r, 0.0));
        d.dimLine = MyVector(rd.c + dir * (rd.r + step));
        if (n > 1) d.prefix = QStringLiteral("%1-").arg(n);
        res.dims.append(d);
        if (rd.full) ++res.diameters;
        else         ++res.radii;
    }
}

AutoDimensioner::Result AutoDimensioner::build(const QList<QGraphicsItem *> &items, const DimensionStyle &style,
                                               LayerManager *layers)
{
    Result res;
    const double sc = style.dimScale > 1e-9 ? style.dimScale : 1.0;
    const double step = std::max(1.0, style.baselineSpacing) * sc;
    const double gap = step * 1.2;

    QList<QLineF> segs;
    QList<Round> roundList;
    QList<QPointF> arcEnds;     // FILLET 접점 판정용
    QRectF box;
    QList<QLineF> axes;         // 중심선 후보 (점선 계열 수평·수직선)
    QList<QPointF> holeCenters; // 구멍 객체(HoleItem) 중심
    QList<QPainterPath> hatches;   // 단면 해칭 영역 (구멍 판정용)
    for (int i = 0; i < items.size(); ++i) {
        QGraphicsItem *it = items.at(i);
        // 단면 절단선 기호(A-A 화살표·굵은 끝선)는 형상이 아님
        const QString viewTag = it->data(MECH_VIEW_ID).toString();
        if (viewTag.startsWith(QStringLiteral("sectline:")) || viewTag.startsWith(QStringLiteral("boolcut:"))) continue;
        // 조립 배치 부품(볼트·베어링 등, "place:") 은 이 부품의 형상이 아님
        if (viewTag.startsWith(QStringLiteral("place:"))) continue;
        // 치수선·치수문자 레이어의 선(반쪽 보기 대칭 표시 ‖ 등)은 형상이 아님
        if (const CadItem *dc = dynamic_cast<const CadItem *>(it)) {
            const QString ln = dc->layerName();
            if ((!style.dimLineLayer.isEmpty() && ln == style.dimLineLayer) ||
                (!style.dimTextLayer.isEmpty() && ln == style.dimTextLayer))
                continue;
        }
        if (HatchItem *hi = dynamic_cast<HatchItem *>(it)) {
            hatches.append(hi->mapToScene(hi->shape()));
            continue;
        }
        if (HoleItem *hi = dynamic_cast<HoleItem *>(it)) {
            holeCenters.append(hi->holeData().position.toPointF());
            continue;
        }
        if (!isSolid(it, layers)) {
            // 중심선(일점쇄선 계열)만 축·위치 후보. 숨은선(파선)·가상선은 치수 대상이 아님
            if (!isCenterLine(it, layers)) continue;
            if (LineItem *li = dynamic_cast<LineItem *>(it)) {
                const QLineF l(li->getLine().start.toPointF(), li->getLine().end.toPointF());
                if (std::fabs(l.dx()) < kTol || std::fabs(l.dy()) < kTol) axes.append(l);
            }
            continue;
        }
        if (LineItem *li = dynamic_cast<LineItem *>(it)) {
            addSegment(li->getLine().start.toPointF(), li->getLine().end.toPointF(), segs);
        } else if (CircleItem *ci = dynamic_cast<CircleItem *>(it)) {
            Round rd;
            rd.c = ci->getCircle().center.toPointF();
            rd.r = ci->getCircle().radius;
            rd.full = true;
            roundList.append(rd);
            box = box.united(QRectF(rd.c - QPointF(rd.r, rd.r), rd.c + QPointF(rd.r, rd.r)));
        } else if (ArcItem *ai = dynamic_cast<ArcItem *>(it)) {
            const MyArc arc = ai->getArc();
            Round rd;
            rd.c = arc.center.toPointF();
            rd.r = arc.radius;
            rd.full = false;
            rd.midDeg = arc.startAngle + arc.spanAngle / 2.0;
            roundList.append(rd);
            const double a0 = arc.startAngle * M_PI / 180.0, a1 = (arc.startAngle + arc.spanAngle) * M_PI / 180.0;
            const QPointF e0 = rd.c + QPointF(std::cos(a0), std::sin(a0)) * rd.r;
            const QPointF e1 = rd.c + QPointF(std::cos(a1), std::sin(a1)) * rd.r;
            arcEnds << e0 << e1;
            box = box.united(QRectF(e0, e1).normalized());
            if (std::fabs(arc.spanAngle) >= 180.0 - 1e-6)    // 반원 이상(장공 끝 등) → 중심 위치도 치수
                roundList.last().posCenter = true;
        } else if (PolylineItem *pl = dynamic_cast<PolylineItem *>(it)) {
            const MyPolyline poly = pl->getPolyline();
            const size_t n = poly.segmentCount();
            for (size_t k = 0; k < n; ++k) {
                const MyVector v1 = poly.segmentPoint(k, 0.0), v2 = poly.segmentPoint(k, 1.0);
                MyVector c;
                double r = 0.0, s0 = 0.0, sw = 0.0;
                if (MyPolyline::bulgeArc(v1, v2, poly.segmentBulge(k), c, r, s0, sw)) {
                    Round rd;
                    rd.c = c.toPointF();
                    rd.r = r;
                    rd.full = false;
                    rd.midDeg = (s0 + sw / 2.0) * 180.0 / M_PI;
                    roundList.append(rd);
                    arcEnds << v1.toPointF() << v2.toPointF();
                    box = box.united(QRectF(v1.toPointF(), v2.toPointF()).normalized());
                } else {
                    addSegment(v1.toPointF(), v2.toPointF(), segs);
                }
            }
        } else {
            continue;
        }
        ++res.shapes;
    }

    // ── 특징점 ──
    //   외형 꼭짓점 = 다른 선·호의 끝과 맞닿은 끝점. 떠 있는 선(이뿌리선·잇줄선·키홈 모서리선 등)의
    //   끝점은 다른 선 중간에 닿을 뿐이라 쓰지 않는다 (이어진 끝점이 하나도 없을 때만 전부 사용).
    QList<bool> connected;
    bool anyConnected = false;
    for (int i = 0; i < segs.size(); ++i) {
        const QPointF ends[2] = {segs.at(i).p1(), segs.at(i).p2()};
        for (int k = 0; k < 2; ++k) {
            bool c = false;
            for (int j = 0; j < segs.size() && !c; ++j)
                if (j != i) c = samePt(ends[k], segs.at(j).p1()) || samePt(ends[k], segs.at(j).p2());
            for (int j = 0; j < arcEnds.size() && !c; ++j)
                c = samePt(ends[k], arcEnds.at(j));
            connected.append(c);
            anyConnected = anyConnected || c;
        }
    }
    QList<Feature> feats;
    for (int i = 0; i < segs.size(); ++i) {
        const QLineF &s = segs.at(i);
        box = box.united(QRectF(s.p1(), s.p2()).normalized());
        const bool horiz = std::fabs(s.dy()) < kTol;
        const bool vert = std::fabs(s.dx()) < kTol;
        const QPointF ends[2] = {s.p1(), s.p2()};
        for (int k = 0; k < 2; ++k) {
            if (anyConnected && !connected.at(i * 2 + k)) continue;
            Feature f;
            f.p = ends[k];
            bool tangent = false;
            for (int j = 0; j < arcEnds.size() && !tangent; ++j)
                tangent = samePt(ends[k], arcEnds.at(j));
            if (tangent) {   // 호 접점: 선이 일정한 좌표만
                f.useX = vert;
                f.useY = horiz;
                if (!f.useX && !f.useY) continue;
            }
            feats.append(f);
        }
    }
    // ── 모따기 단차 제외: 짧은 경사선(모따기)의 끝점은 이어진 직선 쪽 좌표만 남긴다 ──
    //   수직선과 이어진 끝 → X 만(벽 위치), 수평선과 이어진 끝 → Y 만(면 위치)
    const double chamferMax = 0.1 * std::max(box.width(), box.height());
    for (int i = 0; i < segs.size(); ++i) {
        const QLineF &c = segs.at(i);
        if (std::fabs(c.dx()) < kTol || std::fabs(c.dy()) < kTol || c.length() > chamferMax) continue;
        const QPointF ends[2] = {c.p1(), c.p2()};
        for (int k = 0; k < 2; ++k) {
            bool toVert = false, toHoriz = false;
            for (int j = 0; j < segs.size(); ++j) {
                if (j == i) continue;
                const QLineF &o = segs.at(j);
                if (!samePt(ends[k], o.p1()) && !samePt(ends[k], o.p2())) continue;
                if (std::fabs(o.dx()) < kTol) toVert = true;
                else if (std::fabs(o.dy()) < kTol) toHoriz = true;
            }
            if (toVert == toHoriz) continue;
            for (int f = 0; f < feats.size(); ++f) {
                if (!samePt(feats.at(f).p, ends[k])) continue;
                if (toVert) feats[f].useY = false;
                else        feats[f].useX = false;
            }
        }
    }

    for (int i = 0; i < roundList.size(); ++i) {
        const Round &rd = roundList.at(i);
        if (rd.full || rd.posCenter) {
            Feature f;
            f.p = rd.c;
            f.center = true;
            f.hole = rd.full;
            feats.append(f);
        }
    }
    for (int i = 0; i < holeCenters.size(); ++i) {
        Feature f;
        f.p = holeCenters.at(i);
        f.center = true;
        f.hole = true;
        feats.append(f);
    }
    if (feats.isEmpty() && roundList.isEmpty()) return res;
    if (box.isNull() && !feats.isEmpty()) box = QRectF(feats.first().p, QSizeF(0, 0));

    // ── 구멍은 구멍 중심선만: 중심선 양쪽 같은 거리에 짝으로 있는 가까운 선(구멍 벽·자리파기 등)은 위치 치수에서 뺀다 ──
    //   "가까운" = 중심선에서 형상 폭(높이)의 20% 이내 — 외형 전체의 대칭축 양쪽 외형선은 남는다.
    //   그 점이 중심선 길이 범위 안에 있어야 그 구멍의 선으로 본다.
    for (int i = 0; i < axes.size(); ++i) {
        const QLineF &ax = axes.at(i);
        const bool vertAxis = std::fabs(ax.dx()) < kTol;
        const double c = vertAxis ? ax.x1() : ax.y1();
        const double lo = vertAxis ? std::min(ax.y1(), ax.y2()) : std::min(ax.x1(), ax.x2());
        const double hi = vertAxis ? std::max(ax.y1(), ax.y2()) : std::max(ax.x1(), ax.x2());
        const double limit = 0.2 * (vertAxis ? box.width() : box.height());
        QList<int> near;
        for (int k = 0; k < feats.size(); ++k) {
            const Feature &f = feats.at(k);
            if (vertAxis ? !f.useX : !f.useY) continue;
            const double along = vertAxis ? f.p.y() : f.p.x();
            const double d = std::fabs((vertAxis ? f.p.x() : f.p.y()) - c);
            if (d > kTol && d <= limit && along >= lo - kTol && along <= hi + kTol) near.append(k);
        }
        QList<int> drop;
        for (int a = 0; a < near.size(); ++a) {
            const Feature &fa = feats.at(near.at(a));
            const double da = (vertAxis ? fa.p.x() : fa.p.y()) - c;
            for (int b = 0; b < near.size(); ++b) {
                const Feature &fb = feats.at(near.at(b));
                const double db = (vertAxis ? fb.p.x() : fb.p.y()) - c;
                if (std::fabs(da + db) < kTol) {     // 반대쪽에 같은 거리 짝
                    drop.append(near.at(a));
                    break;
                }
            }
        }
        for (int k = 0; k < drop.size(); ++k) {
            if (vertAxis) feats[drop.at(k)].useX = false;
            else          feats[drop.at(k)].useY = false;
        }
    }

    // ── 중심선 위치는 반드시 표기 (중심선 사이 거리) ──
    //   중심선 길이는 치수 대상이 아니므로 위치 값만 쓰고(끝점의 다른 좌표는 안 씀), 치수보조선은 중심선 끝점에서 시작.
    //   외형 가장자리와 겹친 중심선(단면 절단 위치선 등)은 중심이 아니므로 뺀다.
    for (int i = 0; i < axes.size(); ++i) {
        const QLineF &ax = axes.at(i);
        if (std::fabs(ax.dx()) < kTol) {                      // 수직 중심선 → X 위치
            const double x = ax.x1();
            if (x < box.left() + kTol || x > box.right() - kTol) continue;
            Feature lo, hi;
            lo.p = ax.p1();
            hi.p = ax.p2();
            lo.useY = hi.useY = false;
            lo.center = hi.center = true;
            feats.append(lo);
            feats.append(hi);
        } else {                                              // 수평 중심선 → Y 위치
            const double y = ax.y1();
            if (y < box.top() + kTol || y > box.bottom() - kTol) continue;
            Feature lo, hi;
            lo.p = ax.p1();
            hi.p = ax.p2();
            lo.useX = hi.useX = false;
            lo.center = hi.center = true;
            feats.append(lo);
            feats.append(hi);
        }
    }

    // ── 위치 치수: 치수 스타일의 "치수선 자동 생성" 방향(상·하 = 가로 치수, 좌·우 = 세로 치수) ──
    //   중심선(축)에 대칭이면 대칭 쌍을 지름(해칭 단면 = 회전체 → Ø) 치수로, 아니면 연속 + 전체 치수
    //   QRectF 는 y 위쪽 + 좌표라 top() = 최소 y (도면 아래쪽), bottom() = 최대 y (도면 위쪽)
    struct Side { bool on; bool alongX; double base; double signedStep; };
    const Side sides[4] = {
        {style.autoDimTop,    true,  box.bottom() + gap, step},
        {style.autoDimBottom, true,  box.top() - gap,    -step},
        {style.autoDimRight,  false, box.right() + gap,  step},
        {style.autoDimLeft,   false, box.left() - gap,   -step},
    };
    for (int sd = 0; sd < 4; ++sd) {
        const Side &side = sides[sd];
        if (!side.on) continue;
        double base = side.base;

        // ── 반쪽 보기(대칭축이 형상 가장자리에 있는 그림): 대칭 치수(반치수, 값 = 축 거리 × 2) ──
        //   가로 치수(상·하) ← 외형 왼쪽/오른쪽 끝의 긴 수직 중심선, 세로 치수(좌·우) ← 아래/위 끝의 긴 수평 중심선
        if (halfView(feats, axes, box, segs, side.alongX, base, side.signedStep, res)) continue;

        // ── 평행한 중심선이 2개 이상이면 중심선 사이 치수를 맨 안쪽 단에 반드시 넣고, 나머지는 한 단 바깥부터 ──
        //   가로 치수(상·하) ← 수직 중심선의 X 위치, 세로 치수(좌·우) ← 수평 중심선의 Y 위치
        QList<double> clVals;
        for (int i = 0; i < axes.size(); ++i) {
            const QLineF &ax = axes.at(i);
            if (side.alongX && std::fabs(ax.dx()) < kTol && ax.x1() > box.left() + kTol && ax.x1() < box.right() - kTol)
                clVals.append(ax.x1());
            if (!side.alongX && std::fabs(ax.dy()) < kTol && ax.y1() > box.top() + kTol && ax.y1() < box.bottom() - kTol)
                clVals.append(ax.y1());
        }
        clVals = uniqueSorted(clVals, kTol);
        // 형상 전체의 대칭축(형상 가운데를 지나는 긴 중심선)이 있으면 그 축과, 축에 대해 짝이 있는 중심선만
        //   (한쪽에만 있는 짧은 표시선 제외). 가운데에서 벗어난 중심선(옆 구멍 중심선 등)은 대칭축이 아님.
        {
            const double mid = side.alongX ? box.center().x() : box.center().y();
            const double size = side.alongX ? box.width() : box.height();
            double a = 0.0;
            bool haveMain = false;
            for (int i = 0; i < axes.size(); ++i) {
                const QLineF &ax = axes.at(i);
                const bool longEnough = side.alongX ? (std::fabs(ax.dx()) < kTol && std::fabs(ax.dy()) >= 0.5 * box.height())
                                                    : (std::fabs(ax.dy()) < kTol && std::fabs(ax.dx()) >= 0.5 * box.width());
                if (!longEnough) continue;
                const double v = side.alongX ? ax.x1() : ax.y1();
                if (std::fabs(v - mid) > 0.1 * size) continue;
                if (!haveMain || std::fabs(v - mid) < std::fabs(a - mid)) a = v;
                haveMain = true;
            }
            if (haveMain) {
                QList<double> kept;
                for (int k = 0; k < clVals.size(); ++k) {
                    bool ok = std::fabs(clVals.at(k) - a) < kTol;
                    for (int m = 0; m < clVals.size() && !ok; ++m)
                        ok = std::fabs(clVals.at(k) + clVals.at(m) - 2.0 * a) < kTol;
                    if (ok) kept.append(clVals.at(k));
                }
                clVals = kept;
            }
        }
        QList<QPair<double, double>> clSpans;
        if (clVals.size() >= 2) {
            // 치수보조선 기점 = 그 중심선의 치수선 쪽 끝점
            QList<Feature> cl;
            for (int i = 0; i < clVals.size(); ++i) {
                Feature f;
                bool found = false;
                for (int k = 0; k < axes.size(); ++k) {
                    const QLineF &ax = axes.at(k);
                    const bool par = side.alongX ? std::fabs(ax.dx()) < kTol : std::fabs(ax.dy()) < kTol;
                    if (!par || std::fabs((side.alongX ? ax.x1() : ax.y1()) - clVals.at(i)) > kTol) continue;
                    const QPointF ends[2] = {ax.p1(), ax.p2()};
                    for (int e = 0; e < 2; ++e)
                        if (!found || farther(ends[e], f.p, side.alongX, side.signedStep)) {
                            f.p = ends[e];
                            found = true;
                        }
                }
                if (side.alongX) {
                    f.p.setX(clVals.at(i));
                    f.useY = false;
                } else {
                    f.p.setY(clVals.at(i));
                    f.useX = false;
                }
                cl.append(f);
                if (i > 0) clSpans.append(qMakePair(clVals.at(i - 1), clVals.at(i)));
            }
            // 중심선 사이 치수는 형상에서 한 칸 더 띄운 자리부터 (나머지 단도 그 바깥으로 한 칸씩 밀림)
            base += side.signedStep;
            chain(cl, side.alongX, base, side.signedStep, res, false);
            base += side.signedStep;
        }

        const int first = res.dims.size();
        bool done = false;
        {
            // 대칭축 후보 = 긴 중심선, 형상 가운데에 가까운 것부터 시도
            const double mid = side.alongX ? box.center().x() : box.center().y();
            QList<double> cand;
            for (int i = 0; i < axes.size(); ++i) {
                const QLineF &ax = axes.at(i);
                if (side.alongX ? (std::fabs(ax.dx()) < kTol && std::fabs(ax.dy()) >= 0.5 * box.height())
                                : (std::fabs(ax.dy()) < kTol && std::fabs(ax.dx()) >= 0.5 * box.width()))
                    cand.append(side.alongX ? ax.x1() : ax.y1());
            }
            for (int i = 0; i < cand.size(); ++i)
                for (int j = i + 1; j < cand.size(); ++j)
                    if (std::fabs(cand.at(j) - mid) < std::fabs(cand.at(i) - mid)) cand.swapItemsAt(i, j);
            for (int i = 0; i < cand.size() && !done; ++i)
                done = symmetric(feats, side.alongX, cand.at(i), base, side.signedStep, hatches, segs, res);
        }
        if (!done) chain(feats, side.alongX, base, side.signedStep, res);

        // 중심선 사이 치수와 같은 구간은 바깥 단에서 다시 넣지 않음
        for (int k = res.dims.size() - 1; k >= first && !clSpans.isEmpty(); --k) {
            const MyDimension &d = res.dims.at(k);
            const double a = side.alongX ? d.start.x : d.start.y, b = side.alongX ? d.end.x : d.end.y;
            const double lo = std::min(a, b), hi = std::max(a, b);
            bool dup = false;
            for (int j = 0; j < clSpans.size() && !dup; ++j)
                dup = std::fabs(lo - clSpans.at(j).first) < kTol && std::fabs(hi - clSpans.at(j).second) < kTol;
            if (!dup) continue;
            res.dims.removeAt(k);
            if (side.alongX) --res.chainX;
            else             --res.chainY;
        }
    }
    // ── 원 Ø / 호 R ──
    rounds(roundList, step, res);
    return res;
}
