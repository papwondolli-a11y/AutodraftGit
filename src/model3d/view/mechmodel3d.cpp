#include "mechmodel3d.h"
#include <QPainterPath>
#include <QLineF>
#include "booltool.h"
#include "depthmovetool.h"
#include "projectionview.h"

#include "fittolerancecalculator.h"
#include "mechpartstandards.h"

#include "mechpartdata.h"
#include "mechparttag.h"
#include "extrudefeature.h"
#include "holeitem.h"
#include "plateview.h"
#include "partplacement.h"
#include "cylinderpart.h"
#include "model3dmesh.h"
#include "mygraphicsscene.h"
#include "outlinekeep.h"
#include "polylineitem.h"
#include "scenesymbolregistry.h"
#include "shaftbuilder.h"
#include "shaftdata.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QSettings>
#include <QtMath>
#include <algorithm>
#include <cmath>
#include <vector>

namespace {

QVector<QVector3D> roundBossTris(const ExtrudeInfo &info, double clip);   // 원형 돌기 둘레 R 메시 (아래에 정의)

// 원 둘레 분할 수 = MechModel3D::radialSteps() (3D 창 "정밀도", 기본 64)
const double kEps         = 1e-6;
const double kCutterOver  = 1.0;  // 절삭체를 표면·끝면 밖으로 내미는 길이 (불리언 안정)
const double kMergeOver   = 0.05; // 합친 판 B 를 맞닿은 판 A 속으로 밀어 넣는 길이 (불리언 안정, 겉모양 변화 없음)

// 회전 윤곽의 한 점: 축 방향 x(왼쪽 끝면 = 0), 반지름 r
struct ProfilePt {
    double x;
    double r;
};

void addTri(QVector<QVector3D> &out, const QVector3D &a, const QVector3D &b, const QVector3D &c)
{
    out << a << b << c;
}

// 축 회전체 윤곽 (나사 모따기가 반영된 파라미터 사용)
std::vector<ProfilePt> shaftProfile(const ShaftParams &p)
{
    std::vector<ProfilePt> prof;
    double x = 0.0;
    prof.push_back({0.0, 0.0});
    for (int i = 0; i < p.segments.size(); ++i) {
        const ShaftSegment &s = p.segments.at(i);
        const double r = s.diameter * 0.5;
        const double cL = std::max(0.0, std::min(s.chamferLeft, std::min(r, s.length)));
        const double cR = std::max(0.0, std::min(s.chamferRight, std::min(r, s.length - cL)));
        const double x1 = x + s.length;
        if (i > 0) {
            const ShaftSegment &q = p.segments.at(i - 1);
            const double rq = q.diameter * 0.5;
            const double cq = std::max(0.0, std::min(q.chamferRight, rq));
            prof.push_back({x, rq - cq});
        }
        prof.push_back({x, r - cL});
        if (cL > kEps)
            prof.push_back({x + cL, r});
        prof.push_back({x1 - cR, r});
        if (cR > kEps)
            prof.push_back({x1, r - cR});
        x = x1;
    }
    prof.push_back({x, 0.0});

    // 연속 중복 점 제거
    std::vector<ProfilePt> out;
    for (size_t i = 0; i < prof.size(); ++i) {
        if (!out.empty() && std::fabs(out.back().x - prof[i].x) < kEps && std::fabs(out.back().r - prof[i].r) < kEps)
            continue;
        out.push_back(prof[i]);
    }
    return out;
}

// 윤곽의 x = cut 위치에 점을 끼워 넣는다 (나사 띠 경계)
void splitProfileAt(std::vector<ProfilePt> &prof, double cut)
{
    for (size_t i = 0; i + 1 < prof.size(); ++i) {
        const ProfilePt a = prof[i], b = prof[i + 1];
        if ((a.x < cut - kEps && b.x > cut + kEps) || (b.x < cut - kEps && a.x > cut + kEps)) {
            const double t = (cut - a.x) / (b.x - a.x);
            prof.insert(prof.begin() + long(i) + 1, ProfilePt{cut, a.r + t * (b.r - a.r)});
            return;
        }
    }
}

// 키홈 평면 모양 (도면 XY): 직선부 + 막힌 쪽 반원. 위가 +Y. 반시계 다각형.
QPolygonF slotPolygon(double xL, double xR, double yc, double rad, bool roundL, bool roundR)
{
    QPolygonF poly;
    const int n = 16;
    // 위쪽 변: 오른쪽 → 왼쪽, 왼쪽 끝, 아래쪽 변: 왼쪽 → 오른쪽, 오른쪽 끝 (반시계)
    if (roundR) {
        const double cx = xR - rad;
        for (int i = 0; i <= n; ++i) {             // -90° → +90° (아래 → 오른쪽 → 위)
            const double a = -M_PI / 2.0 + M_PI * double(i) / n;
            poly << QPointF(cx + rad * std::cos(a), yc + rad * std::sin(a));
        }
    } else {
        poly << QPointF(xR, yc - rad) << QPointF(xR, yc + rad);
    }
    if (roundL) {
        const double cx = xL + rad;
        for (int i = 0; i <= n; ++i) {             // 90° → 270° (위 → 왼쪽 → 아래)
            const double a = M_PI / 2.0 + M_PI * double(i) / n;
            poly << QPointF(cx + rad * std::cos(a), yc + rad * std::sin(a));
        }
    } else {
        poly << QPointF(xL, yc + rad) << QPointF(xL, yc - rad);
    }
    return poly;
}

// 볼록 다각형(반시계)을 z0~z1 로 세운 닫힌 기둥.
//   윗면·아랫면은 꼭짓점 0 기준 부채꼴 분할 → 옆면과 꼭짓점이 정확히 맞아 닫힌(manifold) 입체가 된다.
// 다각형 부호 넓이 (반시계 +)
double signedArea(const QPolygonF &p)
{
    double a = 0.0;
    for (int i = 0; i < p.size(); ++i) {
        const QPointF &u = p.at(i), &v = p.at((i + 1) % p.size());
        a += u.x() * v.y() - v.x() * u.y();
    }
    return a * 0.5;
}

void addPrism(QVector<QVector3D> &out, const QPolygonF &poly, double z0, double z1)
{
    const QPointF o = poly.at(0);
    for (int i = 1; i + 1 < poly.size(); ++i) {
        const QPointF b = poly.at(i), c = poly.at(i + 1);
        addTri(out, QVector3D(o.x(), o.y(), z1), QVector3D(b.x(), b.y(), z1), QVector3D(c.x(), c.y(), z1));
        addTri(out, QVector3D(o.x(), o.y(), z0), QVector3D(c.x(), c.y(), z0), QVector3D(b.x(), b.y(), z0));
    }
    for (int k = 0; k < poly.size(); ++k) {
        const QPointF p = poly.at(k), q = poly.at((k + 1) % poly.size());
        const QVector3D p0(p.x(), p.y(), z0), q0(q.x(), q.y(), z0);
        const QVector3D q1(q.x(), q.y(), z1), p1(p.x(), p.y(), z1);
        addTri(out, p0, q0, q1);
        addTri(out, p0, q1, p1);
    }
}

// 키홈 자국: 축 표면(반지름 r, 중심 y = oy)을 따라 휘는 띠. y 방향으로 잘게 나눠 표면 바로 위에 붙인다.
//   평면 모양은 slotPolygon 과 같다 (직선부 + 막힌 쪽 반원).
void addSurfaceSlot(QVector<QVector3D> &out, double xL, double xR, double yc, double rad,
                    bool roundL, bool roundR, double oy, double r)
{
    const int n = 16;
    const double lift = 0.03;
    for (int i = 0; i < n; ++i) {
        const double y0 = yc - rad + 2.0 * rad * double(i) / n;
        const double y1 = yc - rad + 2.0 * rad * double(i + 1) / n;
        double xa[2], xb[2], z[2];
        const double ys[2] = {y0, y1};
        for (int j = 0; j < 2; ++j) {
            const double h = std::sqrt(std::max(0.0, rad * rad - (ys[j] - yc) * (ys[j] - yc)));
            xa[j] = roundL ? (xL + rad - h) : xL;
            xb[j] = roundR ? (xR - rad + h) : xR;
            z[j] = std::sqrt(std::max(0.0, r * r - (ys[j] - oy) * (ys[j] - oy))) + lift;
        }
        const QVector3D a(xa[0], y0, z[0]), b(xb[0], y0, z[0]);
        const QVector3D c(xb[1], y1, z[1]), d(xa[1], y1, z[1]);
        addTri(out, a, b, c);
        addTri(out, a, c, d);
    }
}

// 축선(y = oy, z = 0) 둘레로 삼각형을 90° 돌린다 — 정면(+Z)에 만든 키홈을 윗면(+Y)·아랫면(-Y)으로 옮길 때.
//   toTop = true : +Z → +Y,  false : +Z → -Y.  회전이라 면 방향(감김)은 그대로 유지된다.
void rotateAboutShaftAxis(QVector<QVector3D> &tris, double oy, bool toTop)
{
    for (int i = 0; i < tris.size(); ++i) {
        const QVector3D p = tris.at(i);
        const double dy = p.y() - oy;
        const double dz = p.z();
        if (toTop) tris[i] = QVector3D(p.x(), float(oy + dz), float(-dy));
        else       tris[i] = QVector3D(p.x(), float(oy - dz), float(dy));
    }
}

// ── 배치 좌표계: 부품 로컬 (x = 축 방향, y = 도면 평면 안 수직, z = 보는 사람 쪽) → 도면 ──
struct Frame {
    double ox = 0.0, oy = 0.0, c = 1.0, s = 0.0;
    QVector3D map(double x, double y, double z) const
    {
        return QVector3D(float(ox + x * c - y * s), float(oy + x * s + y * c), float(z));
    }
};

Frame makeFrame(const QPointF &origin, double angleDeg)
{
    Frame f;
    f.ox = origin.x();
    f.oy = origin.y();
    f.c = std::cos(qDegreesToRadians(angleDeg));
    f.s = std::sin(qDegreesToRadians(angleDeg));
    return f;
}

// (x, r) 평면의 닫힌 단면을 x 축 둘레로 돌린 고리 입체. 단면은 어느 방향이든 받아 시계 방향으로 맞춘다.
//   cavity = true 면 단면 안의 빈 구멍(돌리면 내부 공동) → 반대 방향으로 맞춰 법선이 공동 쪽을 향하게 한다.
void revolveClosed(QVector<QVector3D> &out, std::vector<ProfilePt> sec, const Frame &f, bool cavity = false)
{
    double area = 0.0;
    for (size_t i = 0; i < sec.size(); ++i) {
        const ProfilePt &p = sec[i], &q = sec[(i + 1) % sec.size()];
        area += p.x * q.r - q.x * p.r;
    }
    if ((area > 0.0) != cavity)           // 반시계 → 시계 (바깥 법선 규칙: 진행 방향 오른쪽이 재료)
        std::reverse(sec.begin(), sec.end());
    for (size_t i = 0; i < sec.size(); ++i) {
        const ProfilePt a = sec[i], b = sec[(i + 1) % sec.size()];
        for (int k = 0; k < MechModel3D::radialSteps(); ++k) {
            const double t0 = 2.0 * M_PI * double(k) / MechModel3D::radialSteps();
            const double t1 = 2.0 * M_PI * double(k + 1) / MechModel3D::radialSteps();
            const QVector3D A = f.map(a.x, a.r * std::cos(t0), a.r * std::sin(t0));
            const QVector3D B = f.map(b.x, b.r * std::cos(t0), b.r * std::sin(t0));
            const QVector3D C = f.map(b.x, b.r * std::cos(t1), b.r * std::sin(t1));
            const QVector3D D = f.map(a.x, a.r * std::cos(t1), a.r * std::sin(t1));
            if (a.r > kEps)
                addTri(out, A, D, C);
            if (b.r > kEps)
                addTri(out, A, C, B);
        }
    }
}

// 축 위에서 시작해 축 위로 끝나는 열린 윤곽을 돌린 회전체 (볼트 몸통 등). x 가 커지는 방향으로 주어야 한다.
void revolveOpen(QVector<QVector3D> &out, const std::vector<ProfilePt> &prof, const Frame &f)
{
    for (size_t i = 0; i + 1 < prof.size(); ++i) {
        const ProfilePt a = prof[i], b = prof[i + 1];
        if (a.r < kEps && b.r < kEps)
            continue;
        for (int k = 0; k < MechModel3D::radialSteps(); ++k) {
            const double t0 = 2.0 * M_PI * double(k) / MechModel3D::radialSteps();
            const double t1 = 2.0 * M_PI * double(k + 1) / MechModel3D::radialSteps();
            const QVector3D A = f.map(a.x, a.r * std::cos(t0), a.r * std::sin(t0));
            const QVector3D B = f.map(b.x, b.r * std::cos(t0), b.r * std::sin(t0));
            const QVector3D C = f.map(b.x, b.r * std::cos(t1), b.r * std::sin(t1));
            const QVector3D D = f.map(a.x, a.r * std::cos(t1), a.r * std::sin(t1));
            if (a.r > kEps)
                addTri(out, A, D, C);
            if (b.r > kEps)
                addTri(out, A, C, B);
        }
    }
}

// 수나사 나사골 커터: 미터나사(60°) 홈 단면을 x 축 둘레 나선(피치 P)으로 쓸어 만든 닫힌 입체.
//   홈 중심이 x = a → b 로 나아간다 (부품 로컬). R = 바깥(호칭) 반지름.
//   단면 (축 방향 u, 반지름 r): 바깥지름에서 폭 7P/8 (산마루 P/8 평탄), 깊이 0.6134P, 플랭크 30°, 골 폭 ≈ P/6.
//   바깥지름 밖으로는 같은 폭(수직 벽)으로 0.25P 내밀어 이웃 바퀴와 겹치지 않게 한다 (불리언 안정).
// 로컬 삼각형을 부피 부호로 바깥 법선이 되게 맞춘 뒤 도면 좌표로 옮겨 담는다
void appendOriented(QVector<QVector3D> &out, const QVector<QVector3D> &tris, const Frame &f)
{
    double vol = 0.0;
    for (int i = 0; i + 2 < tris.size(); i += 3)
        vol += QVector3D::dotProduct(tris[i], QVector3D::crossProduct(tris[i + 1], tris[i + 2]));
    const bool flip = vol < 0.0;
    for (int i = 0; i + 2 < tris.size(); i += 3) {
        const QVector3D &p0 = tris[i];
        const QVector3D &p1 = flip ? tris[i + 2] : tris[i + 1];
        const QVector3D &p2 = flip ? tris[i + 1] : tris[i + 2];
        addTri(out, f.map(p0.x(), p0.y(), p0.z()), f.map(p1.x(), p1.y(), p1.z()), f.map(p2.x(), p2.y(), p2.z()));
    }
}

// 구멍·나사의 축 (부품 로컬): 점 = o + e1·t + e2·a + e3·b  (e1 = 축 방향, e2·e3 = 축에 수직인 정규직교)
struct HoleAxis {
    QVector3D o, e1, e2, e3;
    QVector3D at(double t, double a, double b) const
    {
        return o + e1 * float(t) + e2 * float(a) + e3 * float(b);
    }
};

HoleAxis makeAxis(const QVector3D &o, const QVector3D &dir)
{
    HoleAxis ax;
    ax.o = o;
    ax.e1 = dir.normalized();
    const QVector3D ref = (std::fabs(ax.e1.x()) < 0.9f) ? QVector3D(1.0f, 0.0f, 0.0f) : QVector3D(0.0f, 1.0f, 0.0f);
    ax.e2 = QVector3D::crossProduct(ax.e1, ref).normalized();
    ax.e3 = QVector3D::crossProduct(ax.e1, ax.e2).normalized();
    return ax;
}

// 볼록 단면 sec(u = 축 방향 오프셋, r = 반지름)을 축 ax 둘레 나선(피치 P)으로 t = a → b 쓸어 만든 닫힌 입체
void addHelixSweepAxis(QVector<QVector3D> &out, double a, double b, double P, const std::vector<QPointF> &sec,
                       const HoleAxis &ax, const Frame &f)
{
    const int nsec = int(sec.size());
    if (P <= kEps || b <= a || nsec < 3)
        return;
    const int perTurn = std::max(24, MechModel3D::radialSteps());
    const int rings = std::max(2, int(std::ceil((b - a) / P * perTurn)) + 1);
    std::vector<QVector3D> v(size_t(rings) * nsec);
    for (int i = 0; i < rings; ++i) {
        const double uc = a + (b - a) * double(i) / double(rings - 1);
        const double th = 2.0 * M_PI * (uc - a) / P;
        const double c = std::cos(th), s = std::sin(th);
        for (int j = 0; j < nsec; ++j)
            v[size_t(i) * nsec + j] = ax.at(uc + sec[size_t(j)].x(), sec[size_t(j)].y() * c, sec[size_t(j)].y() * s);
    }
    QVector<QVector3D> tris;
    for (int i = 0; i + 1 < rings; ++i) {
        for (int j = 0; j < nsec; ++j) {
            const int jn = (j + 1) % nsec;
            const QVector3D &A = v[size_t(i) * nsec + j], &B = v[size_t(i) * nsec + jn];
            const QVector3D &C = v[size_t(i + 1) * nsec + jn], &D = v[size_t(i + 1) * nsec + j];
            addTri(tris, A, B, C);
            addTri(tris, A, C, D);
        }
    }
    for (int j = 1; j + 1 < nsec; ++j) {   // 양 끝 마개 (볼록 단면 → 부채꼴)
        addTri(tris, v[0], v[size_t(j) + 1], v[size_t(j)]);
        const size_t e = size_t(rings - 1) * nsec;
        addTri(tris, v[e], v[e + j], v[e + j + 1]);
    }
    appendOriented(out, tris, f);
}

// x 축과 나란한 나선 (중심 (cy, cz), x = a → b)
void addHelixSweep(QVector<QVector3D> &out, double a, double b, double P, const std::vector<QPointF> &sec,
                   double cy, double cz, const Frame &f)
{
    addHelixSweepAxis(out, a, b, P, sec, makeAxis(QVector3D(0.0f, float(cy), float(cz)), QVector3D(1.0f, 0.0f, 0.0f)), f);
}

// 암나사(탭) 나사골 커터: 드릴 구멍(반지름 ri) 벽에서 호칭 반지름 R 까지 판 나선 홈. 축 ax 위 t = a → b.
//   단면: 드릴 지름 쪽 폭 3P/4(암나사 산마루 P/4), 플랭크 30°, 호칭 지름 쪽 폭 ≈ P/8. 안쪽(빈 구멍)으로 0.25P 내밈.
void addInternalThreadCutterAxis(QVector<QVector3D> &out, double a, double b, double ri, double R, double P,
                                 const HoleAxis &ax, const Frame &f)
{
    if (P <= kEps || R <= ri + kEps)
        return;
    const double t30 = std::tan(M_PI / 6.0);
    const double hwI = 3.0 * P / 8.0;                               // 드릴 지름에서 반폭
    const double hwO = std::max(hwI - (R - ri) * t30, 0.03 * P);    // 호칭 지름에서 반폭
    const double rin = std::max(0.0, ri - 0.25 * P);
    const std::vector<QPointF> sec = {QPointF(-hwI, rin), QPointF(hwI, rin), QPointF(hwI, ri),
                                      QPointF(hwO, R), QPointF(-hwO, R), QPointF(-hwI, ri)};
    addHelixSweepAxis(out, a, b, P, sec, ax, f);
}

// (t, r) 닫힌 단면(축 위 점에서 시작·끝)을 구멍 축 ax 둘레로 돌린 입체 (t = 입구 ax.o 에서 ax.e1 쪽 깊이)
void addHoleRevolveAxis(QVector<QVector3D> &out, const std::vector<QPointF> &prof, const HoleAxis &ax, const Frame &f)
{
    const int n = std::max(24, MechModel3D::radialSteps() / 2);
    QVector<QVector3D> tris;
    for (size_t i = 0; i < prof.size(); ++i) {
        const QPointF a = prof[i], b = prof[(i + 1) % prof.size()];
        if (a.y() < kEps && b.y() < kEps)
            continue;
        for (int k = 0; k < n; ++k) {
            const double t0 = 2.0 * M_PI * double(k) / n, t1 = 2.0 * M_PI * double(k + 1) / n;
            const QVector3D A = ax.at(a.x(), a.y() * std::cos(t0), a.y() * std::sin(t0));
            const QVector3D B = ax.at(b.x(), b.y() * std::cos(t0), b.y() * std::sin(t0));
            const QVector3D C = ax.at(b.x(), b.y() * std::cos(t1), b.y() * std::sin(t1));
            const QVector3D D = ax.at(a.x(), a.y() * std::cos(t1), a.y() * std::sin(t1));
            if (a.y() > kEps)
                addTri(tris, A, D, C);
            if (b.y() > kEps)
                addTri(tris, A, C, B);
        }
    }
    appendOriented(out, tris, f);
}

// 구멍 하나의 3D 커터 모양 — 그리기 탭 "구멍 단면"(HoleSectionGenerator::buildLines)과 같은 규칙
//   prof: (t = 입구에서 안쪽 깊이, r) 닫힌 단면. 축 위 (-over, 0) 에서 시작해 축 위에서 끝난다.
//   · 카운터보어: 입구에서 cbDepth 까지 cbDiameter
//   · 카운터싱크: (카운터보어 바닥 또는 입구에서) csDiameter → 드릴 지름, 반각 csAngle/2
//   · 깊이: 관통 = 재료 두께 + 여유, 막힘 = depth(입구부터, 0 이면 지름), 막힌 탭 = 나사 깊이 + 드릴 여유(M12 이상 3, 미만 2)
//   · 막힌 구멍 바닥: 드릴 끝 118°(반각 59°) 원뿔
//   · 탭: 드릴 지름(=골 쪽) 커터 + 별도 나선 홈(threadStart~threadEnd, 호칭 반지름 majorR, 피치 pitch)
struct HoleCutShape {
    std::vector<QPointF> prof;
    double drillR = 0.0;
    double entryR = 0.0;      // 입구에서 보이는 가장 큰 반지름 (표시용)
    double majorR = 0.0;
    double pitch = 0.0;
    double threadStart = 0.0;
    double threadEnd = 0.0;
};

HoleCutShape holeCutShape(const MyHole &hole, double thickness)
{
    HoleCutShape s;
    const double curR = hole.diameter * 0.5;
    if (curR <= kEps)
        return s;
    s.drillR = curR;
    double majorDia = 0.0, pitch = 0.0;
    const bool specOk = MyHole::parseThreadSpec(hole.threadSpec, majorDia, pitch);
    // 회전 단면 모양은 정면 해칭 빼기와 같은 함수 (HoleFeature::cutProfile) — 2D·3D 가 같은 모양
    double cur = 0.0;            // 카운터보어·카운터싱크가 끝나는 깊이
    s.prof = HoleFeature::cutProfile(hole, thickness, kCutterOver, &cur);
    s.entryR = (s.prof.size() > 1) ? s.prof[1].y() : curR;
    // 탭 나사 홈 범위
    if (hole.isThreaded && specOk && pitch > kEps && majorDia * 0.5 > curR + kEps) {
        s.majorR = majorDia * 0.5;
        s.pitch = pitch;
        s.threadStart = (cur > kEps) ? cur : -pitch;                       // 입구가 표면이면 밖에서부터
        s.threadEnd = hole.throughHole ? thickness + pitch : cur + std::max(0.0, hole.threadDepth);
    }
    return s;
}

void addThreadCutter(QVector<QVector3D> &out, double a, double b, double R, double P, const Frame &f)
{
    if (P <= kEps || R <= kEps || b <= a)
        return;
    const double t30 = std::tan(M_PI / 6.0);
    const double hwR = 7.0 * P / 16.0;                  // 바깥지름에서 반폭
    const double depth = std::min(0.6134 * P, R * 0.45);
    const double ri = R - depth;
    const double hwI = std::max(hwR - depth * t30, 0.02 * P);
    const double ro = R + 0.25 * P;
    // 단면 꼭짓점 (u, r) — 볼록 육각형
    const std::vector<QPointF> sec = {QPointF(-hwR, ro), QPointF(hwR, ro), QPointF(hwR, R),
                                      QPointF(hwI, ri), QPointF(-hwI, ri), QPointF(-hwR, R)};
    addHelixSweep(out, a, b, P, sec, 0.0, 0.0, f);
}


// 나사 구간 [x0, x1] (x1 쪽이 부품 끝면이면 endAtX1 = true) 의 나사골 커터 부품
Model3DMeshPart threadCutterPart(const QString &partName, int no, double x0, double x1, bool endAtX1,
                                 double R, double P, const Frame &f)
{
    Model3DMeshPart cutter;
    cutter.name = partName + QStringLiteral("_나사커터") + (no > 1 ? QString::number(no) : QString());
    cutter.type = QStringLiteral("Cutter");
    cutter.cutterFor = partName;
    Model3DMeshGroup cg;
    cg.material = QStringLiteral("Cutter");
    const double hwR = 7.0 * P / 16.0;
    // 끝면 쪽은 한 피치 밖까지, 나사 시작선 쪽은 홈이 나사 길이 안에 들도록
    const double a = endAtX1 ? x0 + hwR : x0 - P;
    const double b = endAtX1 ? x1 + P : x1 - hwR;
    addThreadCutter(cg.tris, a, b, R, P, f);
    cutter.groups << cg;
    return cutter;
}

// 구름베어링 0급(보통급, KS B 2014 / ISO 492) 평균 지름 허용차 (위 0, 아래 = 반환값 mm)
double bearingBoreLower(double d)
{
    static const double lim[] = {2.5, 10.0, 18.0, 30.0, 50.0, 80.0, 120.0, 180.0, 250.0, 315.0, 400.0};
    static const double tol[] = {-0.008, -0.008, -0.008, -0.010, -0.012, -0.015, -0.020, -0.025, -0.030, -0.035, -0.040};
    for (int i = 0; i < 11; ++i)
        if (d <= lim[i])
            return tol[i];
    return -0.045;
}

double bearingOdLower(double D)
{
    static const double lim[] = {6.0, 18.0, 30.0, 50.0, 80.0, 120.0, 150.0, 180.0, 250.0, 315.0, 400.0, 500.0};
    static const double tol[] = {-0.008, -0.008, -0.009, -0.011, -0.013, -0.015, -0.018, -0.025, -0.030, -0.035, -0.040, -0.045};
    for (int i = 0; i < 12; ++i)
        if (D <= lim[i])
            return tol[i];
    return -0.050;
}

Model3DFitFeature fitFeature(const QVector3D &o, double dx, double dy, double x0, double x1, double radius, bool hole)
{
    Model3DFitFeature ft;
    ft.ox = o.x();
    ft.oy = o.y();
    ft.oz = o.z();
    ft.dx = dx;
    ft.dy = dy;
    ft.dz = 0.0;
    ft.x0 = x0;
    ft.x1 = x1;
    ft.radius = radius;
    ft.hole = hole;
    return ft;
}

// x = xe 평면 위 원판 (3D 보기용 구멍 입구 표시). plusX = 법선 +x
void addDiscX(QVector<QVector3D> &out, double xe, double yc, double zc, double rr, bool plusX, const Frame &f)
{
    const int n = 32;
    const QVector3D c = f.map(xe, yc, zc);
    for (int k = 0; k < n; ++k) {
        const double t0 = 2.0 * M_PI * double(k) / n, t1 = 2.0 * M_PI * double(k + 1) / n;
        const QVector3D P0 = f.map(xe, yc + rr * std::cos(t0), zc + rr * std::sin(t0));
        const QVector3D P1 = f.map(xe, yc + rr * std::cos(t1), zc + rr * std::sin(t1));
        if (plusX)
            addTri(out, c, P0, P1);
        else
            addTri(out, c, P1, P0);
    }
}

// 구 (로컬 중심 cx, cy, cz)
void addSphere(QVector<QVector3D> &out, double cx, double cy, double cz, double rad, const Frame &f)
{
    const int lon = std::max(24, MechModel3D::radialSteps() / 2), lat = lon / 2;
    for (int i = 0; i < lat; ++i) {
        const double p0 = M_PI * double(i) / lat - M_PI / 2.0;
        const double p1 = M_PI * double(i + 1) / lat - M_PI / 2.0;
        for (int j = 0; j < lon; ++j) {
            const double q0 = 2.0 * M_PI * double(j) / lon;
            const double q1 = 2.0 * M_PI * double(j + 1) / lon;
            // 로컬 구면점: x = cosφ cosθ, y = cosφ sinθ, z = sinφ
            const QVector3D a = f.map(cx + rad * std::cos(p0) * std::cos(q0), cy + rad * std::cos(p0) * std::sin(q0),
                                      cz + rad * std::sin(p0));
            const QVector3D b = f.map(cx + rad * std::cos(p0) * std::cos(q1), cy + rad * std::cos(p0) * std::sin(q1),
                                      cz + rad * std::sin(p0));
            const QVector3D c = f.map(cx + rad * std::cos(p1) * std::cos(q1), cy + rad * std::cos(p1) * std::sin(q1),
                                      cz + rad * std::sin(p1));
            const QVector3D d = f.map(cx + rad * std::cos(p1) * std::cos(q0), cy + rad * std::cos(p1) * std::sin(q0),
                                      cz + rad * std::sin(p1));
            if (i > 0)
                addTri(out, a, b, c);
            if (i + 1 < lat)
                addTri(out, a, c, d);
        }
    }
}

// 육각기둥: 축 x0~x1, 대변거리 sf, 꼭짓점이 위(+y)를 향함 (측면도에서 대각거리가 세로로 보이는 방향)
void addHexPrism(QVector<QVector3D> &out, double x0, double x1, double sf, const Frame &f)
{
    const double R = sf / std::sqrt(3.0);
    double vy[6], vz[6];
    for (int k = 0; k < 6; ++k) {
        const double t = M_PI / 2.0 + M_PI / 3.0 * k;
        vy[k] = R * std::cos(t);
        vz[k] = R * std::sin(t);
    }
    for (int k = 1; k + 1 < 6; ++k) {
        addTri(out, f.map(x1, vy[0], vz[0]), f.map(x1, vy[k], vz[k]), f.map(x1, vy[k + 1], vz[k + 1]));
        addTri(out, f.map(x0, vy[0], vz[0]), f.map(x0, vy[k + 1], vz[k + 1]), f.map(x0, vy[k], vz[k]));
    }
    for (int k = 0; k < 6; ++k) {
        const int n = (k + 1) % 6;
        const QVector3D A = f.map(x0, vy[k], vz[k]), B = f.map(x1, vy[k], vz[k]);
        const QVector3D C = f.map(x1, vy[n], vz[n]), D = f.map(x0, vy[n], vz[n]);
        addTri(out, A, C, B);
        addTri(out, A, D, C);
    }
}

// (cx, cr) 중심 원호 점들 (도, a0 → a1)
void appendArc(std::vector<ProfilePt> &sec, double cx, double cr, double rad, double a0, double a1, int n)
{
    for (int i = 0; i <= n; ++i) {
        const double a = qDegreesToRadians(a0 + (a1 - a0) * double(i) / n);
        sec.push_back({cx + rad * std::cos(a), cr + rad * std::sin(a)});
    }
}

// 부품 배치(조립 1단계)용: 원본 축의 3D 메시와 그 기준(왼쪽 끝면 중심)·길이·이름
struct PlacedSource {
    QList<Model3DMeshPart> parts;
    QPointF origin;
    double length = 0.0;
    QString name;
};

// ── 배치 부품 단면 (정면 단면으로 보기) ───────────────────────────────────
//   2D 단면 A-A 는 하우징과 함께 베어링·커버도 절단면에서 잘라 그리므로, 3D(보기·Blender)도 같은 절단면
//   (Z = zc) 앞쪽을 잘라 낸다. 축은 2D 처럼 자르지 않는다. 잘린 자리는 단면 뚜껑으로 막아 닫힌 입체 유지.

// 점 키 (같은 변에서 나온 교점을 이어 붙이기용)
QString clipKey(const QPointF &p)
{
    return QString::number(qRound64(p.x() * 1e5)) + QLatin1Char(',') + QString::number(qRound64(p.y() * 1e5));
}

// 변 p→q 와 평면 Z = zc 의 교점 (p·q 순서와 무관하게 같은 값이 나오게 정렬해서 계산)
QVector3D clipEdge(QVector3D p, QVector3D q, double zc)
{
    if (q.x() < p.x() || (q.x() == p.x() && (q.y() < p.y() || (q.y() == p.y() && q.z() < p.z()))))
        std::swap(p, q);
    const double t = (zc - p.z()) / (q.z() - p.z());
    return QVector3D(float(p.x() + (q.x() - p.x()) * t), float(p.y() + (q.y() - p.y()) * t), float(zc));
}

// 점 t 가 선분 a-b 의 안쪽(양 끝 제외)에 놓였나 (거리 tol mm 이내)
bool pointInsideSegment(const QPointF &a, const QPointF &b, const QPointF &t, double tol)
{
    const double dx = b.x() - a.x(), dy = b.y() - a.y();
    const double len2 = dx * dx + dy * dy;
    if (len2 < 1e-18)
        return false;
    const double u = ((t.x() - a.x()) * dx + (t.y() - a.y()) * dy) / len2;
    const double len = std::sqrt(len2);
    if (u * len <= tol || (1.0 - u) * len <= tol)
        return false;                                   // 끝점(과 같은 점)
    const double dist = std::fabs((t.x() - a.x()) * dy - (t.y() - a.y()) * dx) / len;
    return dist <= tol;
}

// 삼각형 a-b-c 의 변 위에 놓인 고리 점(pts)이 있으면 그 점에서 쪼갠다 (T 자 이음 없애기) — 방향 유지
void splitTriAtPoints(const QPointF &a, const QPointF &b, const QPointF &c, const QVector<QPointF> &pts,
                      QVector<QPointF> &out, int depth)
{
    const double tol = 1e-5;
    if (depth < 64) {
        const QPointF e[3][3] = {{a, b, c}, {b, c, a}, {c, a, b}};   // 변 (e0-e1), 맞은편 e2
        for (int k = 0; k < 3; ++k)
            for (int i = 0; i < pts.size(); ++i)
                if (pointInsideSegment(e[k][0], e[k][1], pts.at(i), tol)) {
                    splitTriAtPoints(e[k][0], pts.at(i), e[k][2], pts, out, depth + 1);
                    splitTriAtPoints(pts.at(i), e[k][1], e[k][2], pts, out, depth + 1);
                    return;
                }
    }
    out << a << b << c;
}

// 고리 하나를 꼭짓점만으로(새 점 없이) 삼각형 분할 — 잘린 옆면 삼각형의 교점(사선 교점 포함)이 뚜껑에도
//   모두 들어가 틈·T 자 이음이 없는 닫힌 입체가 된다 (Blender MANIFOLD 불리언은 닫힌 메시만 받음).
//   ① 겹친 점·한 줄로 늘어선 점을 뺀 고리를 귀 자르기(ear clipping) ② 뺀 점이 삼각형 변 위에 놓이면 그 자리에서 쪼갬.
//   결과는 반시계(+Z 법선)
// keyhole = true: 구멍을 이은 고리(다리 양쪽 꼭짓점이 같은 자리에 두 번 나옴) — 귀 안 판정에서 귀 꼭짓점과
//   같은 자리의 점은 뺌 (빼지 않으면 다리 끝점이 늘 귀 안으로 잡혀 귀를 못 자름)
QVector<QPointF> earClipRing(QPolygonF ring, bool keyhole = false)
{
    QVector<QPointF> out;
    if (ring.size() >= 2 && ring.first() == ring.last())
        ring.removeLast();
    if (ring.size() < 3)
        return out;
    // 방향을 반시계로
    double area2 = 0.0;
    for (int i = 0; i < ring.size(); ++i) {
        const QPointF &a = ring.at(i), &b = ring.at((i + 1) % ring.size());
        area2 += a.x() * b.y() - b.x() * a.y();
    }
    if (area2 < 0.0)
        std::reverse(ring.begin(), ring.end());
    const QVector<QPointF> all(ring.begin(), ring.end());   // 원래 점 전부 (② 에서 씀)
    // ① 겹친 점(1e-6 mm)·한 줄 위 점(이웃 둘을 잇는 선에서 1e-5 mm 이내) 빼기 — 더 뺄 것이 없을 때까지
    QVector<QPointF> v = all;
    for (bool changed = true; changed && v.size() > 3;) {
        changed = false;
        for (int i = 0; i < v.size() && v.size() > 3; ++i) {
            const int n = v.size();
            const QPointF &p = v.at((i + n - 1) % n), &c = v.at(i), &q = v.at((i + 1) % n);
            const bool dup = std::hypot(c.x() - p.x(), c.y() - p.y()) < 1e-6;
            const double len = std::hypot(q.x() - p.x(), q.y() - p.y());
            const bool flat = len > 1e-9 &&
                              std::fabs((c.x() - p.x()) * (q.y() - p.y()) - (c.y() - p.y()) * (q.x() - p.x())) / len < 1e-5;
            if (dup || flat) {
                v.removeAt(i);
                changed = true;
                --i;
            }
        }
    }
    if (v.size() < 3)
        return out;
    // 귀 자르기
    QVector<QPointF> tris;
    const double eps = 1e-12;
    while (v.size() > 3) {
        bool clipped = false;
        const int n = v.size();
        for (int i = 0; i < n && !clipped; ++i) {
            const QPointF &p = v.at((i + n - 1) % n), &c = v.at(i), &q = v.at((i + 1) % n);
            const double cr = (c.x() - p.x()) * (q.y() - p.y()) - (c.y() - p.y()) * (q.x() - p.x());
            if (cr <= eps)                                // 반시계 고리에서 p-c-q 가 반시계(cr > 0) = 볼록 꼭짓점
                continue;
            // 삼각형 p-c-q 안(경계 포함)에 다른 꼭짓점이 있으면 귀가 아님
            bool inside = false;
            for (int k = 0; k < n && !inside; ++k) {
                if (k == i || k == (i + n - 1) % n || k == (i + 1) % n)
                    continue;
                const QPointF &t = v.at(k);
                if (keyhole && (std::hypot(t.x() - p.x(), t.y() - p.y()) < 1e-9 ||
                                std::hypot(t.x() - c.x(), t.y() - c.y()) < 1e-9 ||
                                std::hypot(t.x() - q.x(), t.y() - q.y()) < 1e-9))
                    continue;
                const double d1 = (c.x() - p.x()) * (t.y() - p.y()) - (c.y() - p.y()) * (t.x() - p.x());
                const double d2 = (q.x() - c.x()) * (t.y() - c.y()) - (q.y() - c.y()) * (t.x() - c.x());
                const double d3 = (p.x() - q.x()) * (t.y() - q.y()) - (p.y() - q.y()) * (t.x() - q.x());
                inside = d1 >= -eps && d2 >= -eps && d3 >= -eps;
            }
            if (inside)
                continue;
            tris << p << c << q;
            v.removeAt(i);
            clipped = true;
        }
        if (!clipped) {
            // 수치 문제로 귀가 없으면 남은 것을 부채꼴로 (드묾)
            for (int k = 1; k + 1 < v.size(); ++k)
                tris << v.at(0) << v.at(k) << v.at(k + 1);
            v.clear();
        }
    }
    if (v.size() == 3)
        tris << v.at(0) << v.at(1) << v.at(2);
    // ② 뺀 점(과 다른 꼭짓점)이 변 위에 놓인 삼각형은 그 점에서 쪼갬
    for (int i = 0; i + 2 < tris.size(); i += 3)
        splitTriAtPoints(tris.at(i), tris.at(i + 1), tris.at(i + 2), all, out, 0);
    return out;
}

// 세 점 p→q→r 의 방향 (반시계 > 0)
double orient3(const QPointF &p, const QPointF &q, const QPointF &r)
{
    return (q.x() - p.x()) * (r.y() - p.y()) - (q.y() - p.y()) * (r.x() - p.x());
}

// 구멍 정렬: 오른쪽 끝(x 최대)이 큰 것 먼저
bool holeRightFirst(const QPolygonF &a, const QPolygonF &b)
{
    return a.boundingRect().right() > b.boundingRect().right();
}

// 선분 a-b 와 c-d 가 서로 가로지르는가 (끝점끼리 닿는 것·한 줄 위는 아님)
bool segCross(const QPointF &a, const QPointF &b, const QPointF &c, const QPointF &d)
{
    const double d1 = orient3(a, b, c), d2 = orient3(a, b, d), d3 = orient3(c, d, a), d4 = orient3(c, d, b);
    const double e = 1e-12;
    return ((d1 > e && d2 < -e) || (d1 < -e && d2 > e)) && ((d3 > e && d4 < -e) || (d3 < -e && d4 > e));
}

// 구멍 있는 단면의 끝 뚜껑 삼각형 (2026-12-08, 사용자 보고: 측면도 바깥원(고리 모양) 파내기 → Blender 에서 모델이
//   통째로 사라짐). 띠 분할 뚜껑은 꼭짓점이 옆면과 안 맞아(T 자 이음) 커터가 열린 메시가 되고, Manifold 빼기가
//   열린 입력에서 빈 결과를 냈음. → 구멍마다 바깥 고리 꼭짓점과 다리로 이어 한 고리로 만든 뒤 귀 자르기 —
//   고리 꼭짓점만 써서 옆면과 꼭짓점이 딱 맞음 (닫힌 입체). 실패하면 빈 값 (호출한 쪽이 띠 분할로)
QVector<QPointF> keyholeCaps(const QList<QPolygonF> &rings)
{
    QVector<QPointF> out;
    QList<QPolygonF> outers, holes;
    for (int r = 0; r < rings.size(); ++r) {
        QPolygonF g = rings.at(r);
        if (g.size() >= 2 && g.first() == g.last())
            g.removeLast();
        if (g.size() < 3)
            continue;
        (signedArea(g) > 0.0 ? outers : holes) << g;
    }
    if (outers.isEmpty())
        return out;
    // 구멍 → 그것을 품은 가장 작은 바깥 고리
    QList<QList<QPolygonF>> groups;
    for (int o = 0; o < outers.size(); ++o)
        groups << QList<QPolygonF>();
    for (int h = 0; h < holes.size(); ++h) {
        int best = -1;
        double bestA = 1e300;
        for (int o = 0; o < outers.size(); ++o)
            if (outers.at(o).containsPoint(holes.at(h).first(), Qt::OddEvenFill) && signedArea(outers.at(o)) < bestA) {
                best = o;
                bestA = signedArea(outers.at(o));
            }
        if (best < 0)
            return QVector<QPointF>();                  // 어느 바깥 고리에도 안 든 구멍 — 모름
        groups[best] << holes.at(h);
    }
    for (int o = 0; o < outers.size(); ++o) {
        QVector<QPointF> poly(outers.at(o).begin(), outers.at(o).end());
        QList<QPolygonF> hs = groups.at(o);
        // 오른쪽(가장 큰 x) 구멍부터 이음
        std::sort(hs.begin(), hs.end(), holeRightFirst);
        for (int h = 0; h < hs.size(); ++h) {
            const QPolygonF &hole = hs.at(h);
            int m = 0;
            for (int k = 1; k < hole.size(); ++k)
                if (hole.at(k).x() > hole.at(m).x())
                    m = k;
            const QPointF M = hole.at(m);
            // 가까운 꼭짓점부터: 다리 M-V 가 지금 고리·남은 구멍들의 변을 가로지르지 않는 것
            QList<QPair<double, int>> cand;
            for (int v = 0; v < poly.size(); ++v)
                cand << qMakePair(std::hypot(poly.at(v).x() - M.x(), poly.at(v).y() - M.y()), v);
            std::sort(cand.begin(), cand.end());
            int vSel = -1;
            for (int c = 0; c < cand.size() && vSel < 0; ++c) {
                const QPointF V = poly.at(cand.at(c).second);
                bool blocked = false;
                for (int k = 0; k < poly.size() && !blocked; ++k)
                    blocked = segCross(M, V, poly.at(k), poly.at((k + 1) % poly.size()));
                for (int g = h; g < hs.size() && !blocked; ++g)
                    for (int k = 0; k < hs.at(g).size() && !blocked; ++k)
                        blocked = segCross(M, V, hs.at(g).at(k), hs.at(g).at((k + 1) % hs.at(g).size()));
                if (!blocked)
                    vSel = cand.at(c).second;
            }
            if (vSel < 0)
                return QVector<QPointF>();
            // poly[0..v] + 구멍(m 부터 한 바퀴, m 으로 돌아옴) + poly[v..]
            QVector<QPointF> merged;
            for (int k = 0; k <= vSel; ++k)
                merged << poly.at(k);
            for (int k = 0; k <= hole.size(); ++k)
                merged << hole.at((m + k) % hole.size());
            for (int k = vSel; k < poly.size(); ++k)
                merged << poly.at(k);
            poly = merged;
        }
        const QVector<QPointF> t = earClipRing(QPolygonF(poly), true);
        if (t.isEmpty())
            return QVector<QPointF>();
        out += t;
    }
    return out;
}

// 삼각형 묶음을 Z ≤ zc 쪽만 남기고 자른 뒤 잘린 면을 뚜껑으로 막는다.
//   watertight = true 면 뚜껑을 고리마다 귀 자르기로 나눠 옆면과 꼭짓점이 딱 맞게 (Blender 불리언에 넣는 합침용).
//   고리가 서로 포개진(구멍 있는) 경우는 귀 자르기를 못 하므로 원래 띠 분할을 씀
//   snapEps > 0 (2026-12-05, 단면 원기둥): 평면에서 snapEps 안의 꼭짓점은 평면 위로 붙여 "안쪽"으로 치고,
//     넓이 0 삼각형·길이 0 선분은 버린다 — 축선 평면(Z 0)에 꼭짓점이 놓인 회전체(끝면 부채꼴 중심)를 바로 그 평면에서
//     자를 때 씀. 평면 조금 앞에서 자르면 부채꼴 중심 옆에 아주 촘촘한 점이 생겨 float 에서 겹치고 닫힌 입체가 깨짐
QVector<QVector3D> clipTrisBelowZ(const QVector<QVector3D> &tris, double zc, bool watertight = false, double snapEps = 0.0)
{
    QVector<QVector3D> out;
    QList<QPair<QPointF, QPointF>> segs;               // 잘린 선분 (평면 위)
    bool cut = false;
    for (int i = 0; i + 2 < tris.size(); i += 3) {
        QVector3D v[3] = {tris.at(i), tris.at(i + 1), tris.at(i + 2)};
        if (snapEps > 0.0) {
            for (int k = 0; k < 3; ++k)
                if (std::abs(v[k].z() - zc) <= snapEps)
                    v[k].setZ(float(zc));
            // 넓이 0 삼각형 (축 위 변을 돌린 것 등) 은 버림
            if (QVector3D::crossProduct(v[1] - v[0], v[2] - v[0]).lengthSquared() < 1e-14f) {
                cut = true;
                continue;
            }
        }
        const bool in[3] = {v[0].z() <= zc, v[1].z() <= zc, v[2].z() <= zc};
        const int nIn = int(in[0]) + int(in[1]) + int(in[2]);
        if (nIn == 3) {
            out << v[0] << v[1] << v[2];
            continue;
        }
        cut = true;
        if (nIn == 0)
            continue;
        // 삼각형을 반공간 Z ≤ zc 로 자른 다각형 (Sutherland–Hodgman)
        QVector<QVector3D> poly;
        QVector<QVector3D> onPlane;
        for (int k = 0; k < 3; ++k) {
            const QVector3D &a = v[k], &b = v[(k + 1) % 3];
            const bool ia = in[k], ib = in[(k + 1) % 3];
            if (ia)
                poly << a;
            if (ia != ib) {
                const QVector3D x = clipEdge(a, b, zc);
                poly << x;
                onPlane << x;
            }
        }
        for (int k = 1; k + 1 < poly.size(); ++k) {
            if (snapEps > 0.0 &&
                QVector3D::crossProduct(poly.at(k) - poly.at(0), poly.at(k + 1) - poly.at(0)).lengthSquared() < 1e-14f)
                continue;                               // 평면 위 꼭짓점에서 잘려 납작해진 조각
            out << poly.at(0) << poly.at(k) << poly.at(k + 1);
        }
        if (onPlane.size() == 2) {
            const QPointF s0(onPlane.at(0).x(), onPlane.at(0).y()), s1(onPlane.at(1).x(), onPlane.at(1).y());
            if (snapEps > 0.0 && clipKey(s0) == clipKey(s1))
                continue;                               // 길이 0 선분 (평면 위 꼭짓점 하나만 닿음)
            segs << qMakePair(s0, s1);
        }
    }
    if (!cut)
        return tris;
    // 선분을 이어 닫힌 고리로
    QHash<QString, QList<int>> at;
    for (int s = 0; s < segs.size(); ++s) {
        at[clipKey(segs.at(s).first)] << s;
        at[clipKey(segs.at(s).second)] << s;
    }
    QVector<bool> used(segs.size(), false);
    QList<QPolygonF> rings;
    for (int s0 = 0; s0 < segs.size(); ++s0) {
        if (used.at(s0))
            continue;
        used[s0] = true;
        QPolygonF ring;
        ring << segs.at(s0).first;
        QPointF cur = segs.at(s0).second;
        const QString startKey = clipKey(segs.at(s0).first);
        for (int guard = 0; guard < segs.size() + 1; ++guard) {
            const QString k = clipKey(cur);
            if (k == startKey)
                break;
            ring << cur;
            int next = -1;
            const QList<int> &cand = at.value(k);
            for (int c = 0; c < cand.size() && next < 0; ++c)
                if (!used.at(cand.at(c)))
                    next = cand.at(c);
            if (next < 0)
                break;                                  // 열린 고리 (메시가 닫히지 않음) — 그래도 막아 봄
            used[next] = true;
            cur = clipKey(segs.at(next).first) == k ? segs.at(next).second : segs.at(next).first;
        }
        if (ring.size() >= 3)
            rings << ring;
    }
    // 뚜껑 (짝-홀 규칙 — 고리 속 고리는 빈 곳). +Z 쪽을 향함 (남긴 부분의 바깥)
    bool nested = false;
    if (watertight)
        for (int a = 0; a < rings.size() && !nested; ++a)
            for (int b = 0; b < rings.size() && !nested; ++b)
                nested = a != b && !rings.at(b).isEmpty() && rings.at(a).containsPoint(rings.at(b).first(), Qt::OddEvenFill);
    QVector<QPointF> cap;
    if (watertight && !nested)
        for (int r = 0; r < rings.size(); ++r)
            cap << earClipRing(rings.at(r));
    else
        cap = Model3DMesh::triangulate(rings);
    for (int i = 0; i + 2 < cap.size(); i += 3)
        out << QVector3D(float(cap.at(i).x()), float(cap.at(i).y()), float(zc))
            << QVector3D(float(cap.at(i + 1).x()), float(cap.at(i + 1).y()), float(zc))
            << QVector3D(float(cap.at(i + 2).x()), float(cap.at(i + 2).y()), float(zc));
    return out;
}

// 배치 자리(왼쪽 끝 at, 길이 L)가 [정면 단면으로 보기] 하우징 안이면 그 절단면 Z
//   withCylinders = false: 단면 원기둥 하우징은 보지 않음 — 판형 배치는 원기둥과 합치기 전까지 단면으로 자르지 않음
//   (2D 에서도 원기둥 하우징 안의 판 배치 선은 해칭하지 않음, 2026-12-05 사용자 지적)
bool placedSectionZ(MyGraphicsScene *scene, const QPointF &at, double L, double &zc, bool withCylinders = true)
{
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechExtrude") ||
            !it.value().props.value(QStringLiteral("FrontSection")).toBool())
            continue;
        double zMid = 0.0;
        if (!BoolMenu::frontSectionDepth(scene, it.key(), zMid))
            continue;
        // 하우징(A + 합친 B 들)의 평면 범위
        QRectF box;
        for (QMap<QString, SymbolInfo>::const_iterator jt = all.constBegin(); jt != all.constEnd(); ++jt) {
            if (jt.key() != it.key() &&
                (jt.value().type != QLatin1String("MechExtrude") ||
                 jt.value().props.value(QStringLiteral("BoolInto")).toString() != it.key()))
                continue;
            ExtrudeInfo e;
            if (!ExtrudeFeature::resolve(scene, jt.key(), e))
                continue;
            for (int r = 0; r < e.rings.size(); ++r)
                box = box.isNull() ? e.rings.at(r).boundingRect() : box.united(e.rings.at(r).boundingRect());
        }
        if (box.isNull() || at.y() < box.top() - 1e-6 || at.y() > box.bottom() + 1e-6)
            continue;
        if (std::min(box.right(), at.x() + L) - std::max(box.left(), at.x()) <= 1e-6)
            continue;
        zc = zMid;
        return true;
    }
    // 단면(해칭) 원기둥 하우징 (2026-12-05) — 축선 높이 Z 0 에서 앞쪽 반을 잘라 보이므로 그 안의 베어링·커버도 Z 0 에서 자름
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd() && withCylinders; ++it) {
        if (it.value().type != QLatin1String("MechRevolve") || !PartPlacement::isCylinderHousing(scene, it.key()))
            continue;
        const CylinderParams cp = CylinderPart::paramsOf(scene, it.key());
        const QPointF a0 = CylinderPart::axisStart(scene, it.key());
        // 원기둥 상자 (길이 L × 지름 D) — 배치 축선이 그 안이고 길이 방향으로 겹치면
        if (at.y() < a0.y() - cp.d * 0.5 - 1e-6 || at.y() > a0.y() + cp.d * 0.5 + 1e-6)
            continue;
        if (std::min(a0.x() + cp.l, at.x() + L) - std::max(a0.x(), at.x()) <= 1e-6)
            continue;
        zc = 0.0;
        return true;
    }
    return false;
}

// 메시 묶음을 zc 보다 앞쪽(+Z)을 잘라 냄 (커터는 그대로) — 다 잘린 묶음·부품은 뺌
//   watertight = 자른 면에 뚜껑을 붙여 닫힌 입체로 (Blender 부피·불리언용)
void clipPartsAboveZ(QList<Model3DMeshPart> &parts, int first, double zc, bool watertight, double snapEps = 0.0)
{
    for (int p = parts.size() - 1; p >= first; --p) {
        Model3DMeshPart &mp = parts[p];
        if (!mp.cutterFor.isEmpty())
            continue;
        for (int g = mp.groups.size() - 1; g >= 0; --g) {
            mp.groups[g].tris = clipTrisBelowZ(mp.groups.at(g).tris, zc, watertight, snapEps);
            if (mp.groups.at(g).tris.isEmpty())
                mp.groups.removeAt(g);
        }
        if (mp.groups.isEmpty())
            parts.removeAt(p);
    }
}

// 배치한 베어링·커버 메시를 절단면에서 자름 (축·커터는 그대로)
void sectionPlacedParts(MyGraphicsScene *scene, QList<Model3DMeshPart> &parts, const QString &srcType,
                        const QPointF &at, double L)
{
    if (srcType == QLatin1String("MechShaft"))
        return;                                         // 축은 2D 단면에서도 자르지 않음
    double zc = 0.0;
    // 판형 배치(MechExtrude)는 원기둥 하우징 안이어도 자르지 않음 (합치기 전에는 별개 부품)
    if (!placedSectionZ(scene, at, L, zc, srcType != QLatin1String("MechExtrude")))
        return;
    // 축선 위 점(Z = zc)에 꼭짓점이 놓이는 회전체가 많아 아주 조금 앞에서 자른다 (같은 자리 꼭짓점 피함)
    zc += 1e-3;
    for (int p = parts.size() - 1; p >= 0; --p) {
        Model3DMeshPart &mp = parts[p];
        if (!mp.cutterFor.isEmpty())
            continue;
        for (int g = mp.groups.size() - 1; g >= 0; --g) {
            mp.groups[g].tris = clipTrisBelowZ(mp.groups.at(g).tris, zc);
            if (mp.groups.at(g).tris.isEmpty())
                mp.groups.removeAt(g);
        }
        if (mp.groups.isEmpty())
            parts.removeAt(p);
    }
}

// 원본 메시를 배치 자리로: (뒤집기면 축 길이 가운데 기준 좌우 반전) → 원본 기준점에서 놓은 자리까지 평행이동.
//   이름의 원본 부분("축-1")은 배치 이름("축-1 배치-1")으로 바꾸고(커터 "<이름>_키홈커터" 도 함께), 부품 id = 배치 UUID.
//   Z 는 그대로 (단면 정면도 기초: 하우징 깊이 가운데 = Z 0 = 축선)
//   dz = 축선 깊이 (배치 깊이, 2026-12-03) — Z 방향으로 그만큼 옮김
QList<Model3DMeshPart> placeParts(const QList<Model3DMeshPart> &src, const QString &srcName, const QString &newName,
                                  const QPointF &srcOrigin, double length, const QPointF &at, bool flip,
                                  const QString &partId, double dz = 0.0)
{
    const double cx = srcOrigin.x() + length * 0.5;
    const double dx = at.x() - srcOrigin.x(), dy = at.y() - srcOrigin.y();
    QList<Model3DMeshPart> out;
    for (int i = 0; i < src.size(); ++i) {
        Model3DMeshPart p = src.at(i);
        if (p.name.startsWith(srcName))
            p.name = newName + p.name.mid(srcName.size());
        if (p.cutterFor.startsWith(srcName))
            p.cutterFor = newName + p.cutterFor.mid(srcName.size());
        p.partId = partId;
        for (int g = 0; g < p.groups.size(); ++g) {
            QVector<QVector3D> &tris = p.groups[g].tris;
            for (int k = 0; k < tris.size(); ++k) {
                const QVector3D v = tris.at(k);
                const double x = flip ? 2.0 * cx - v.x() : v.x();
                tris[k] = QVector3D(float(x + dx), float(v.y() + dy), float(v.z() + dz));
            }
            if (flip)                                      // 반전하면 바깥 방향(반시계)이 뒤집히므로 꼭짓점 순서를 바꿈
                for (int k = 0; k + 2 < tris.size(); k += 3)
                    std::swap(tris[k + 1], tris[k + 2]);
        }
        for (int f = 0; f < p.fits.size(); ++f) {
            Model3DFitFeature &ft = p.fits[f];
            if (flip) {
                ft.ox = 2.0 * cx - ft.ox;
                ft.dx = -ft.dx;
            }
            ft.ox += dx;
            ft.oy += dy;
            ft.oz += dz;
        }
        out << p;
    }
    return out;
}

// 부품 합치기로 판 A 에 묶인 회전체 배치 (2026-12-03): 합치기면 본체 메시 이름을 "<A>_합침N"(Blender 가 A 에 Union)으로,
//   커터(키홈 등)는 "<A>_합침N_키홈커터" 로 따라가게 바꾸고 부품 id = A. 빼기면 하우징 구멍(공차 없는 부품 모양)이
//   대신하므로 메시를 넣지 않음 → false. 묶이지 않은 배치는 그대로 true
bool mergePlacedRevolve(MyGraphicsScene *scene, QList<Model3DMeshPart> &pp, const QString &placementUuid,
                        const QString &placementName, QHash<QString, int> &mergeCount)
{
    int op = ExtrudeFeature::BoolUnion;
    const QString a = PartPlacement::boolTargetOf(scene, placementUuid, &op);
    if (a.isEmpty())
        return true;
    if (op != ExtrudeFeature::BoolUnion)
        return false;
    const QString aName = scene->symbolRegistry()->symbolInfo(a).name;
    // 이름 "<A>_회전합침N": Blender 에서 판 합치기("_합침")·모서리 R 깎기("_R깎기") 뒤에 더함 — 판 모서리 R 커터가
    //   합친 하우징까지 깎지 않게 (2026-12-05, 사용자 보고: 가운데 판 세로 모서리 R 커터가 하우징에 홈을 냈음)
    const QString mname = aName + QStringLiteral("_회전합침") + QString::number(++mergeCount[aName]);
    for (int i = 0; i < pp.size(); ++i) {
        Model3DMeshPart &m = pp[i];
        if (m.name.startsWith(placementName))
            m.name = mname + m.name.mid(placementName.size());
        if (m.cutterFor.startsWith(placementName))
            m.cutterFor = mname + m.cutterFor.mid(placementName.size());
        m.partId = a;
    }
    // A 가 [정면 단면으로 보기]면 합친 회전체도 판의 재료이므로 판과 같은 절단면에서 앞쪽 반을 잘라 낸다
    //   (축·외형선 원기둥은 원래 단면에서 자르지 않지만, 합친 뒤엔 판의 일부 — 안 자르면 절단면 위에
    //    반쪽이 튀어나온 별개 막대처럼 보임, 2026-12-03 사용자 지적)
    //   판 절단면(zMid)과 같은 높이에 자른 면을 두면 Blender 불리언이 거의 같은 면끼리 겹쳐 실패(판이 빈 메시)하므로
    //   아주 조금 뒤(zMid - 1e-3, 판 재료 속)에서 자른다 — 축선 위 꼭짓점(Z = zMid)도 피함
    double zMid = 0.0;
    if (scene->symbolRegistry()->symbolInfo(a).props.value(QStringLiteral("FrontSection")).toBool() &&
        BoolMenu::frontSectionDepth(scene, a, zMid)) {
        for (int p = pp.size() - 1; p >= 0; --p) {
            Model3DMeshPart &mp = pp[p];
            if (!mp.cutterFor.isEmpty())
                continue;                               // 키홈 등 커터는 그대로
            for (int g = mp.groups.size() - 1; g >= 0; --g) {
                mp.groups[g].tris = clipTrisBelowZ(mp.groups.at(g).tris, zMid - 1e-3, true);
                if (mp.groups.at(g).tris.isEmpty())
                    mp.groups.removeAt(g);
            }
            if (mp.groups.isEmpty())
                pp.removeAt(p);
        }
    }
    return true;
}

// 판형 부품 배치 (2026-12-02): 배치가 있는 원본 판 묶음(A + 합친 판 B 들)의 메시(본체·합침·구멍·파내기 커터)를
//   모델에서 빼고, 배치본마다 상자 왼쪽 아래 기준으로 옮겨(뒤집기면 상자 가운데 기준 좌우 반전) 넣는다.
//   [정면 단면으로 보기] 하우징 안이면 베어링처럼 절단면 앞쪽을 잘라 냄
//   부품 합치기로 판 A 에 합친 배치(2026-12-03): 본체는 A 의 "<A>_합침N"(mergedNames) 로 이미 들어갔으므로
//   원본의 구멍·파내기 커터만 그 본체 이름으로 붙인다 (화면용은 A 의 Z 구간 모양에 계산 — 아무것도 넣지 않음).
//   빼기로 합친 배치는 A 의 커터로 들어갔으므로 넣지 않음
void placePrismParts(MyGraphicsScene *scene, Model3D &model, bool forView, const QHash<QString, QString> &mergedNames)
{
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const QStringList ids = PartPlacement::placements(scene);
    QHash<QString, QList<Model3DMeshPart>> srcParts;   // 원본 → 뺀 메시
    QHash<QString, QRectF> srcBox;
    QHash<QString, int> cylMergeCount;                 // 원기둥별 "_합침N"·"_파내기N" 번호 (2026-12-05)
    for (int p = 0; p < ids.size(); ++p) {
        const QString src = reg->symbolInfo(ids.at(p)).props.value(QStringLiteral("Source")).toString();
        if (srcParts.contains(src) || !PartPlacement::isPrism(scene, src))
            continue;
        QRectF box;
        QStringList members;
        if (!PartPlacement::prismBox(scene, src, box, &members))
            continue;
        QList<Model3DMeshPart> taken;
        for (int m = 0; m < model.meshes.size();) {
            if (members.contains(model.meshes.at(m).partId))
                taken << model.meshes.takeAt(m);
            else
                ++m;
        }
        srcParts.insert(src, taken);
        srcBox.insert(src, box);
    }
    for (int p = 0; p < ids.size(); ++p) {
        const SymbolInfo pinfo = reg->symbolInfo(ids.at(p));
        const QString src = pinfo.props.value(QStringLiteral("Source")).toString();
        if (!srcParts.contains(src))
            continue;
        const QRectF box = srcBox.value(src);
        const QPointF at(pinfo.props.value(QStringLiteral("ox")).toDouble(), pinfo.props.value(QStringLiteral("oy")).toDouble());
        const QString into = PartPlacement::boolTargetOf(scene, ids.at(p));
        if (!into.isEmpty()) {
            if (forView || !mergedNames.contains(ids.at(p)))
                continue;                               // 화면용 · 빼기로 합친 배치
            // 합친 배치: 본체는 이미 "<A>_합침N" 로 있고, 원본 구멍은 A 의 판 구멍(PartPlacement::housingHoles)으로
            //   A 의 구멍 커터에 들어감 → 여기서는 넣을 것이 없음
            continue;
        }
        QList<Model3DMeshPart> pp = placeParts(srcParts.value(src), reg->symbolInfo(src).name, pinfo.name,
                                               QPointF(box.left(), box.top()), box.width(), at,
                                               pinfo.props.value(QStringLiteral("Flip")).toBool(), ids.at(p));
        // 원기둥에 합친 · 뺀 판 배치 (2026-12-05, 부품 합치기 A = 단면 원기둥)
        //   합치기: 본체 이름 "<원기둥>_합침N" (Blender 가 원기둥에 Union) — 원기둥이 축선(Z 0) 앞쪽 반을 잘라 보이므로
        //     판도 같이 자름. 원기둥 절단면과 같은 높이면 Blender 불리언이 겹친 면에서 실패하므로 아주 조금 뒤(−1e-3)에서
        //   빼기: 본체를 "<원기둥>_파내기N" 커터로 (3D 보기에는 그리지 않음, Blender 가 원기둥에서 뺌). 판 자신의 구멍 커터는 버림
        int cop = ExtrudeFeature::BoolUnion;
        const QString cyl = PartPlacement::cylinderTargetOf(scene, ids.at(p), &cop);
        if (!cyl.isEmpty()) {
            const QString cname = reg->symbolInfo(cyl).name;
            const bool sub = cop == ExtrudeFeature::BoolSubtract;
            const QString mname = cname + (sub ? QStringLiteral("_파내기") : QStringLiteral("_합침")) +
                                  QString::number(++cylMergeCount[cname + (sub ? QStringLiteral("-") : QStringLiteral("+"))]);
            for (int i = pp.size() - 1; i >= 0; --i) {
                Model3DMeshPart &m = pp[i];
                if (sub && !m.cutterFor.isEmpty()) {
                    pp.removeAt(i);                     // 뺄 판의 구멍 커터 — 의미 없음
                    continue;
                }
                if (m.name.startsWith(pinfo.name))
                    m.name = mname + m.name.mid(pinfo.name.size());
                if (m.cutterFor.startsWith(pinfo.name))
                    m.cutterFor = mname + m.cutterFor.mid(pinfo.name.size());
                if (sub)
                    m.cutterFor = cname;
                m.partId = cyl;
            }
            if (!sub && CylinderPart::paramsOf(scene, cyl).section)
                clipPartsAboveZ(pp, 0, -1e-3, true);
            model.meshes << pp;
            continue;
        }
        // 하우징 안인지는 상자 높이 가운데 가로선으로 판단
        sectionPlacedParts(scene, pp, QStringLiteral("MechExtrude"), QPointF(at.x(), at.y() + box.height() * 0.5),
                           box.width());
        model.meshes << pp;
    }
}

// 판 측면·보조 투상도에서 그린 파내기(plateBoss + cut)의 3D 커터를 바깥면 쪽으로 관통시킨다.
//   커터 단면 (s, Z) 의 꼭짓점이 판 덩어리(판 + 부품 합치기로 붙은 판 B 들)의 바깥 끝 —
//   전체 Z 아래·위 끝, 그 뷰 가로 방향(s) 양 끝 — 과 겹치면 그 꼭짓점을 바깥으로 kCutterOver 만큼 민다.
//   (겹친 채로 두면 커터 면과 부품 바깥면이 한 평면이라 불리언이 두께 0 인 막을 남겨 포켓이 막혔음, 2026-11-27 —
//    밑면 보조 투상도에서 판 밑변(Z=0)까지 그린 포켓의 바닥면 넓이가 포켓만큼 더 컸음)
// 3D 보기 창(화면용)에서 묶음 Z 구간 모양에 빼기로 넣는 판 측면·보조 투상도 파내기인가
//   (모서리 R·경로 R·정면 R 조각은 따로 처리하므로 뺌)
bool isViewBossCut(const ExtrudeInfo &ei)
{
    return ei.plateBoss && ei.cut && !ei.edgeFillet && !ei.filletPath && !ei.filletFront && !ei.rings.isEmpty();
}

// 판 돌기 파내기 커터 c(자기 기록 self)의 구멍 고리(섬) 중, 다른 판 돌기 파내기가 그 자리를 같은 깊이 범위 이상
//   이미 비우는 것은 메워서 커터를 꽉 찬 모양으로 (2026-12-08, 사용자 보고: 측면도 바깥원(고리) 파내기 — 고리 커터의
//   안쪽 원통 면이 관통 구멍 커터 면과 딱 겹쳐 Blender 빼기에 얇은 조각이 남았음). 같은 재료를 빼므로 결과는 같음
//   비교: 법선이 나란한(같은 축) 다른 파내기의 바깥 고리 사각이 섬 사각을 덮고, 법선 방향 범위가 이 커터 범위를 덮을 때
void fillCoveredIslands(ExtrudeInfo &c, const ExtrudeInfo &self, const QList<ExtrudeInfo> &cuts)
{
    const double ang = qDegreesToRadians(self.angleDeg);
    const QPointF n(std::cos(ang), std::sin(ang)), u(-std::sin(ang), std::cos(ang));
    const double sOff = self.a0.x() * u.x() + self.a0.y() * u.y();
    const double tOff = self.a0.x() * n.x() + self.a0.y() * n.y();
    const double tol = 1e-3;
    QList<QPolygonF> kept;
    for (int r = 0; r < c.rings.size(); ++r) {
        const QPolygonF &g = c.rings.at(r);
        if (signedArea(g) >= 0.0) {
            kept << g;
            continue;
        }
        const QRectF hb = g.boundingRect().translated(sOff, 0.0);   // (절대 s, Z)
        bool covered = false;
        for (int k = 0; k < cuts.size() && !covered; ++k) {
            const ExtrudeInfo &o = cuts.at(k);
            if (o.uuid == self.uuid)
                continue;
            const double oa = qDegreesToRadians(o.angleDeg);
            const QPointF on(std::cos(oa), std::sin(oa)), ou(-std::sin(oa), std::cos(oa));
            const double dn = on.x() * n.x() + on.y() * n.y();
            if (std::fabs(std::fabs(dn) - 1.0) > 1e-6)
                continue;                               // 축이 다름
            const double su = ou.x() * u.x() + ou.y() * u.y();   // ±1
            const double osOff = o.a0.x() * ou.x() + o.a0.y() * ou.y();
            const double otOff = o.a0.x() * on.x() + o.a0.y() * on.y();
            // o 의 바깥 고리 사각 (이 커터의 절대 s, Z 로)
            for (int q = 0; q < o.rings.size() && !covered; ++q) {
                if (signedArea(o.rings.at(q)) <= 0.0)
                    continue;
                const QRectF ob = o.rings.at(q).boundingRect();
                const double s0 = su * (osOff + ob.left()), s1 = su * (osOff + ob.right());
                const QRectF obs(QPointF(std::min(s0, s1), ob.top()), QPointF(std::max(s0, s1), ob.bottom()));
                if (!(obs.left() <= hb.left() + tol && obs.right() >= hb.right() - tol && obs.top() <= hb.top() + tol &&
                      obs.bottom() >= hb.bottom() - tol))
                    continue;
                // 법선 방향 범위 (이 커터 축의 절대 t)
                const double t0 = dn * (otOff + o.x0), t1 = dn * (otOff + o.x1);
                covered = std::min(t0, t1) <= tOff + self.x0 + tol && std::max(t0, t1) >= tOff + self.x1 - tol;   // 내밀기 전 범위
                // 섬 모양이 사각보다 작을 수 있어도, 덮는 쪽 바깥 고리가 섬 고리와 같은 모양이어야 안전 —
                //   사각만 덮고 모양이 다르면(섬이 원, 덮는 쪽도 원 = 같은 사각) 그대로 메움. 사각 크기가 다르면 메우지 않음
                if (covered)
                    covered = std::fabs(obs.width() - hb.width()) < 0.05 && std::fabs(obs.height() - hb.height()) < 0.05;
            }
        }
        if (!covered)
            kept << g;
    }
    c.rings = kept;
}

void openCutterAtOuterFaces(MyGraphicsScene *scene, const ExtrudeInfo &ei, ExtrudeInfo &c)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(ei.host))
        return;
    // 판 덩어리: 주인 판 + 거기 합쳐진 판 B (도면 좌표 고리, Z 범위)
    QList<ExtrudeInfo> group;
    ExtrudeInfo host;
    if (ExtrudeFeature::resolve(scene, ei.host, host) && host.standalone)
        group << host;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechExtrude") ||
            it.value().props.value(QStringLiteral("BoolInto")).toString() != ei.host)
            continue;
        ExtrudeInfo bi;
        if (ExtrudeFeature::resolve(scene, it.key(), bi) && bi.standalone && bi.boolRole == ExtrudeInfo::BoolMerged)
            group << bi;
    }
    if (group.isEmpty())
        return;
    // 이 뷰의 가로 방향 u (법선 n 을 반시계 90°) — 단면 s = (도면 점 − a0)·u
    const double a = qDegreesToRadians(ei.angleDeg);
    const QPointF u(-std::sin(a), std::cos(a));
    double zLo = 1e300, zHi = -1e300, sLo = 1e300, sHi = -1e300;
    for (int g = 0; g < group.size(); ++g) {
        zLo = std::min(zLo, group.at(g).x0);
        zHi = std::max(zHi, group.at(g).x1);
        for (int r = 0; r < group.at(g).rings.size(); ++r)
            for (int k = 0; k < group.at(g).rings.at(r).size(); ++k) {
                const QPointF d = group.at(g).rings.at(r).at(k) - ei.a0;
                const double s = d.x() * u.x() + d.y() * u.y();
                sLo = std::min(sLo, s);
                sHi = std::max(sHi, s);
            }
    }
    const double tol = std::max(1e-3, 1e-5 * std::max(sHi - sLo, zHi - zLo));
    for (int r = 0; r < c.rings.size(); ++r)
        for (int k = 0; k < c.rings.at(r).size(); ++k) {
            QPointF q = c.rings.at(r).at(k);           // (s, Z)
            if (std::fabs(q.y() - zLo) <= tol)
                q.setY(zLo - kCutterOver);
            else if (std::fabs(q.y() - zHi) <= tol)
                q.setY(zHi + kCutterOver);
            if (std::fabs(q.x() - sLo) <= tol)
                q.setX(sLo - kCutterOver);
            else if (std::fabs(q.x() - sHi) <= tol)
                q.setX(sHi + kCutterOver);
            c.rings[r][k] = q;
        }
}

} // namespace

// ─────────────────────────────────────────────────────────────────────────────
// 깊은 홈 볼베어링: 2D 도면과 같은 규칙 — 볼 반지름 = (D-d)/6.8, 피치원 = (d+D)/4, 모따기 c = min(r, 0.4·min(B, 링높이))
//   내륜·외륜 = 볼받침선(볼 45° 점) 높이에서 나뉘고 볼 홈(궤도)이 파인 고리, 볼 = 피치원에 n 개
// ─────────────────────────────────────────────────────────────────────────────
namespace {
// 깊은 홈 볼베어링 내륜·외륜 단면 (x = 폭 방향, 가운데 0 / r = 반지름)
void bearingSections(double d, double D, double B, double r, std::vector<ProfilePt> &inner,
                     std::vector<ProfilePt> &outer)
{
    const double rIn = d * 0.5, rOut = D * 0.5, ringH = rOut - rIn;
    const double rp = (rIn + rOut) * 0.5;
    const double br = (D - d) / 6.8;
    const double s45 = br * std::sin(M_PI / 4.0);   // 볼받침선 높이 (볼 45° 점) — 궤도 홈 호의 끝
    const double c = std::min(r, std::min(B, ringH) * 0.4);
    const double hb = B * 0.5;

    // 내륜 (시계 방향: 윗변 왼→오, 오른변 아래로, 아랫변 오→왼, 왼변 위로)
    inner.clear();
    inner.push_back({-hb, rp - s45});
    appendArc(inner, 0.0, rp, br, 225.0, 315.0, 12);        // 궤도 홈 (아래로 파임)
    inner.push_back({hb, rp - s45});
    if (c > kEps) {
        appendArc(inner, hb - c, rIn + c, c, 0.0, -90.0, 4);
        appendArc(inner, -hb + c, rIn + c, c, -90.0, -180.0, 4);
    } else {
        inner.push_back({hb, rIn});
        inner.push_back({-hb, rIn});
    }
    // 외륜
    outer.clear();
    if (c > kEps) {
        appendArc(outer, -hb + c, rOut - c, c, 180.0, 90.0, 4);
        appendArc(outer, hb - c, rOut - c, c, 90.0, 0.0, 4);
    } else {
        outer.push_back({-hb, rOut});
        outer.push_back({hb, rOut});
    }
    outer.push_back({hb, rp + s45});
    appendArc(outer, 0.0, rp, br, 45.0, 135.0, 12);         // 궤도 홈 (위로 파임)
    outer.push_back({-hb, rp + s45});

}

} // namespace

QList<Model3DMeshPart> MechModel3D::deepGrooveBearingParts(double d, double D, double B, double r,
                                                          const QPointF &origin, double angleDeg,
                                                          const QString &name)
{
    QList<Model3DMeshPart> parts;
    if (d <= 0.0 || D <= d || B <= 0.0)
        return parts;
    const Frame f = makeFrame(origin, angleDeg);
    std::vector<ProfilePt> inner, outer;
    bearingSections(d, D, B, r, inner, outer);
    const double rIn = d * 0.5, rOut = D * 0.5;
    const double rp = (rIn + rOut) * 0.5;
    const double br = (D - d) / 6.8;
    const double hb = B * 0.5;

    Model3DMeshGroup steel, ball;
    steel.material = QStringLiteral("Steel");
    ball.material = QStringLiteral("Ball");
    revolveClosed(steel.tris, inner, f);
    revolveClosed(steel.tris, outer, f);

    // 볼: 피치원 둘레 n 개 (볼 사이 간격 ≈ 지름의 20%), 궤도와 닿지 않게 약간 작게
    const int n = std::max(6, int(std::floor(2.0 * M_PI * rp / (2.0 * br * 1.2))));
    for (int k = 0; k < n; ++k) {
        const double phi = 2.0 * M_PI * double(k) / n;
        addSphere(ball.tris, 0.0, rp * std::cos(phi), rp * std::sin(phi), br * 0.98, f);
    }

    Model3DMeshPart part;
    part.name = name;
    part.type = QStringLiteral("MechDeepGrooveBearing");
    part.groups << steel << ball;

    // 끼워맞춤 면: 안지름(구멍) · 바깥지름(축 쪽), 0급 허용차 (위 0)
    const QVector3D c0 = f.map(0.0, 0.0, 0.0);
    Model3DFitFeature bore = fitFeature(c0, f.c, f.s, -hb, hb, rIn, true);
    bore.hasTol = true;
    bore.upper = 0.0;
    bore.lower = bearingBoreLower(d);
    bore.label = QStringLiteral("안지름 Ø%1 (베어링 0급)").arg(d);
    Model3DFitFeature od = fitFeature(c0, f.c, f.s, -hb, hb, rOut, false);
    od.hasTol = true;
    od.upper = 0.0;
    od.lower = bearingOdLower(D);
    od.label = QStringLiteral("바깥지름 Ø%1 (베어링 0급)").arg(D);
    part.fits << bore << od;
    parts << part;
    return parts;
}

// ─────────────────────────────────────────────────────────────────────────────
// 육각볼트: 기준점 = 머리/몸통 경계 중심, 몸통이 angleDeg 방향으로 L 만큼. 머리 = 육각기둥(높이 k, 대변 s)
//   몸통 끝 모따기 = 나사 높이(0.541266·피치), 나사부 = 끝에서 threadLen 만큼 어두운 띠
// ─────────────────────────────────────────────────────────────────────────────
QList<Model3DMeshPart> MechModel3D::hexBoltParts(double dNom, double s, double k, double L, double pitch,
                                                double threadLen, const QPointF &origin, double angleDeg,
                                                const QString &name)
{
    QList<Model3DMeshPart> parts;
    if (dNom <= 0.0 || L <= 0.0 || s <= 0.0 || k <= 0.0)
        return parts;
    const Frame f = makeFrame(origin, angleDeg);
    const double r = dNom * 0.5;
    const double ch = std::min(r * 0.5, 0.541266 * std::max(pitch, 0.0));
    const double tStart = std::max(0.0, L - std::min(threadLen, L));

    Model3DMeshGroup steel, thread;
    steel.material = QStringLiteral("Steel");
    thread.material = QStringLiteral("Thread");
    addHexPrism(steel.tris, -k, 0.0, s, f);

    // 몸통: 하나의 닫힌 회전체. 나사부(tStart~L, 끝 모따기 포함) 옆면만 Thread 재질
    std::vector<ProfilePt> shank;
    shank.push_back({0.0, 0.0});
    shank.push_back({0.0, r});
    if (tStart > kEps)
        shank.push_back({tStart, r});
    shank.push_back({L - ch, r});
    if (ch > kEps)
        shank.push_back({L, r - ch});
    shank.push_back({L, 0.0});
    for (size_t i = 0; i + 1 < shank.size(); ++i) {
        std::vector<ProfilePt> edge;
        edge.push_back(shank[i]);
        edge.push_back(shank[i + 1]);
        const bool isThread = (shank[i + 1].x - shank[i].x) > kEps && shank[i].x >= tStart - kEps;
        revolveOpen(isThread ? thread.tris : steel.tris, edge, f);
    }

    Model3DMeshPart part;
    part.name = name;
    part.type = QStringLiteral("MechHexBolt");
    part.groups << steel << thread;
    parts << part;
    // Blender 용 나사골 커터 (3D 보기에서는 그리지 않음 — 어두운 띠 유지)
    if (pitch > kEps && L - tStart > kEps)
        parts << threadCutterPart(name, 1, tStart, L, true, r, pitch, f);
    return parts;
}

// ─────────────────────────────────────────────────────────────────────────────
// 핀: 하나의 닫힌 회전체. 기준점 쪽 끝(모따기 또는 둥글기) → 몸통 → 반대쪽 끝(모따기)
// ─────────────────────────────────────────────────────────────────────────────
QList<Model3DMeshPart> MechModel3D::pinParts(double d, double L, double baseChamfer, double baseRound,
                                             double tipChamfer, const QString &fit, const QPointF &origin,
                                             double angleDeg, const QString &name)
{
    QList<Model3DMeshPart> parts;
    const double r = d * 0.5;
    const double slope = std::tan(15.0 * M_PI / 180.0);
    const double base = std::max(baseChamfer, baseRound);
    if (d <= 0.0 || L <= 0.0 || baseChamfer < 0.0 || baseRound < 0.0 || tipChamfer < 0.0 ||
        base + tipChamfer >= L || baseRound >= r || std::max(baseChamfer, tipChamfer) * slope >= r)
        return parts;
    const Frame f = makeFrame(origin, angleDeg);

    std::vector<ProfilePt> prof;
    prof.push_back({0.0, 0.0});
    if (baseRound > kEps) {
        const int steps = 8;                                   // 90° 를 8등분
        for (int i = 0; i <= steps; ++i) {
            const double t = 0.5 * M_PI * i / steps;
            prof.push_back({baseRound * (1.0 - std::sin(t)), r - baseRound * (1.0 - std::cos(t))});
        }
        std::reverse(prof.begin() + 1, prof.end());            // 끝면에서 몸통 쪽으로
    } else {
        prof.push_back({0.0, r - baseChamfer * slope});
        if (baseChamfer > kEps)
            prof.push_back({baseChamfer, r});
    }
    prof.push_back({L - tipChamfer, r});
    if (tipChamfer > kEps)
        prof.push_back({L, r - tipChamfer * slope});
    prof.push_back({L, 0.0});

    Model3DMeshGroup steel;
    steel.material = QStringLiteral("Steel");
    revolveOpen(steel.tris, prof, f);

    Model3DMeshPart part;
    part.name = name;
    part.type = QStringLiteral("MechPin");
    part.groups << steel;

    // 끼워맞춤 면: 지름이 일정한 몸통 (공차표에 있는 기호면 위·아래 허용차를 함께 둔다)
    Model3DFitFeature ft = fitFeature(f.map(0.0, 0.0, 0.0), f.c, f.s, base, L - tipChamfer, r, false);
    ft.label = QStringLiteral("Ø%1").arg(d);
    const FitToleranceResult tr = FitToleranceCalculator::calculate(d, fit);
    if (!fit.isEmpty() && tr.valid) {
        ft.hasTol = true;
        ft.upper = tr.upper;
        ft.lower = tr.lower;
        ft.label += QLatin1Char(' ') + fit;
    }
    part.fits << ft;
    parts << part;
    return parts;
}

// 테이퍼 핀: 볼록한 끝(구의 일부) → 1:50 으로 가늘어지는 몸통 → 볼록한 끝.
//   옆면이 원통이 아니라 끼워맞춤 면은 두지 않는다 (간섭 계산은 원통면끼리만 한다)
QList<Model3DMeshPart> MechModel3D::taperPinParts(double d, double L, double a, const QPointF &origin,
                                                  double angleDeg, const QString &name)
{
    QList<Model3DMeshPart> parts;
    if (d <= 0.0 || a <= 0.0 || 2.0 * a >= L || 2.0 * a >= d)
        return parts;
    const Frame f = makeFrame(origin, angleDeg);
    const double thin = d * 0.5;
    const double thick = (d + (L - 2.0 * a) * kPinTaper) * 0.5;
    // 모서리와 꼭짓점을 지나는 구의 반지름
    const double sphereThick = (thick * thick + a * a) / (2.0 * a);
    const double sphereThin = (thin * thin + a * a) / (2.0 * a);
    const int steps = 8;

    std::vector<ProfilePt> prof;
    for (int i = 0; i <= steps; ++i) {            // 굵은 쪽: 꼭짓점 → 모서리
        const double r = thick * i / steps;
        prof.push_back({sphereThick - std::sqrt(sphereThick * sphereThick - r * r), r});
    }
    for (int i = steps; i >= 0; --i) {            // 가는 쪽: 모서리 → 꼭짓점
        const double r = thin * i / steps;
        prof.push_back({L - sphereThin + std::sqrt(sphereThin * sphereThin - r * r), r});
    }

    Model3DMeshGroup steel;
    steel.material = QStringLiteral("Steel");
    revolveOpen(steel.tris, prof, f);
    Model3DMeshPart part;
    part.name = name;
    part.type = QStringLiteral("MechPin");
    part.groups << steel;
    parts << part;
    return parts;
}

namespace {
// 사각형 하나 (A→B→C→D 로 돌 때 오른손 법칙의 방향이 바깥)
void addQuad(QVector<QVector3D> &out, const QVector3D &A, const QVector3D &B, const QVector3D &C, const QVector3D &D)
{
    addTri(out, A, B, C);
    addTri(out, A, C, D);
}

// 홈(너비 slot, +z 쪽)이 난 고리의 점 k (0..n). 홈의 양쪽 벽이 서로 나란하도록 반지름마다 시작 각도가 다르다
QVector3D slottedRingPoint(const Frame &f, double x, double r, double slot, int k, int n)
{
    const double start = std::asin(slot * 0.5 / r);
    const double t = start + (2.0 * M_PI - 2.0 * start) * double(k) / n;
    return f.map(x, r * std::sin(t), r * std::cos(t));
}
} // namespace

// 스프링 핀: 옆이 길게 갈라진 관. 양 끝은 바깥쪽만 모따기한다.
//   구멍에 눌러 끼우는 핀이라 끼워맞춤 면(원통 허용차)은 두지 않는다
QList<Model3DMeshPart> MechModel3D::springPinParts(double outerD, double innerD, double endD, double a, double slot,
                                                   double L, const QPointF &origin, double angleDeg,
                                                   const QString &name)
{
    QList<Model3DMeshPart> parts;
    if (innerD <= 0.0 || endD <= innerD || outerD < endD || a <= 0.0 || 2.0 * a >= L || slot <= 0.0 || slot >= innerD)
        return parts;
    const Frame f = makeFrame(origin, angleDeg);
    const int n = radialSteps();
    const double x[4] = {0.0, a, L - a, L};                                        // 단면의 위치
    const double R[4] = {endD * 0.5, outerD * 0.5, outerD * 0.5, endD * 0.5};      // 그 자리의 바깥 반지름
    const double r = innerD * 0.5;

    Model3DMeshGroup steel;
    steel.material = QStringLiteral("Steel");
    QVector<QVector3D> &out = steel.tris;
    for (int k = 0; k < n; ++k) {
        for (int i = 0; i < 3; ++i) {
            addQuad(out, slottedRingPoint(f, x[i], R[i], slot, k, n), slottedRingPoint(f, x[i + 1], R[i + 1], slot, k, n),
                    slottedRingPoint(f, x[i + 1], R[i + 1], slot, k + 1, n), slottedRingPoint(f, x[i], R[i], slot, k + 1, n));
            addQuad(out, slottedRingPoint(f, x[i], r, slot, k, n), slottedRingPoint(f, x[i], r, slot, k + 1, n),
                    slottedRingPoint(f, x[i + 1], r, slot, k + 1, n), slottedRingPoint(f, x[i + 1], r, slot, k, n));
        }
        // 양 끝의 고리 면
        addQuad(out, slottedRingPoint(f, 0.0, R[0], slot, k, n), slottedRingPoint(f, 0.0, R[0], slot, k + 1, n),
                slottedRingPoint(f, 0.0, r, slot, k + 1, n), slottedRingPoint(f, 0.0, r, slot, k, n));
        addQuad(out, slottedRingPoint(f, L, R[3], slot, k, n), slottedRingPoint(f, L, r, slot, k, n),
                slottedRingPoint(f, L, r, slot, k + 1, n), slottedRingPoint(f, L, R[3], slot, k + 1, n));
    }
    // 홈의 두 벽
    for (int i = 0; i < 3; ++i) {
        addQuad(out, slottedRingPoint(f, x[i], r, slot, 0, n), slottedRingPoint(f, x[i + 1], r, slot, 0, n),
                slottedRingPoint(f, x[i + 1], R[i + 1], slot, 0, n), slottedRingPoint(f, x[i], R[i], slot, 0, n));
        addQuad(out, slottedRingPoint(f, x[i], R[i], slot, n, n), slottedRingPoint(f, x[i + 1], R[i + 1], slot, n, n),
                slottedRingPoint(f, x[i + 1], r, slot, n, n), slottedRingPoint(f, x[i], r, slot, n, n));
    }

    Model3DMeshPart part;
    part.name = name;
    part.type = QStringLiteral("MechPin");
    part.groups << steel;
    parts << part;
    return parts;
}

namespace {
// 분할 핀 철사의 한 자리: 반원 단면의 평평한 쪽(inner)과 볼록한 쪽(outer)의 위치 (x = 다리 방향, y = 왼쪽)
struct WireStation {
    QPointF inner, outer;
};
} // namespace

// 분할 핀: 긴 다리 끝 → 고리 → 짧은 다리 끝으로 반원 단면을 이어 붙인다.
//   구멍에 헐겁게 끼우는 핀이라 끼워맞춤 면은 두지 않는다
QList<Model3DMeshPart> MechModel3D::splitPinParts(double legD, double eyeD, double holeD, double eyeAt, double tail,
                                                  double cut, double L, const QPointF &origin, double angleDeg,
                                                  const QString &name)
{
    QList<Model3DMeshPart> parts;
    if (legD <= 0.0 || holeD <= 0.0 || eyeD <= holeD || eyeAt <= eyeD * 0.5 || tail <= 0.0 || cut < 0.0 || cut > tail
        || L <= 0.0)
        return parts;
    const Frame f = makeFrame(origin, angleDeg);
    const double r = legD * 0.5;
    const double g = 0.005 * legD;      // 두 다리의 면이 겹치지 않게 아주 조금 띄운다 (한 덩어리의 닫힌 입체)
    const double R = eyeD * 0.5, h = holeD * 0.5;
    const double outerStart = splitPinNeckAngle(eyeAt, r, R);
    const double innerStart = splitPinNeckAngle(eyeAt, g, h);

    std::vector<WireStation> path;
    path.push_back({QPointF(L + tail, g), QPointF(L + tail - cut, r)});
    path.push_back({QPointF(0.0, g), QPointF(0.0, r)});
    const int around = radialSteps();
    for (int i = 0; i <= around; ++i) {
        const double to = outerStart + (2.0 * M_PI - 2.0 * outerStart) * double(i) / around;
        const double ti = innerStart + (2.0 * M_PI - 2.0 * innerStart) * double(i) / around;
        path.push_back({QPointF(-eyeAt + h * std::cos(ti), h * std::sin(ti)),
                        QPointF(-eyeAt + R * std::cos(to), R * std::sin(to))});
    }
    path.push_back({QPointF(0.0, -g), QPointF(0.0, -r)});
    path.push_back({QPointF(L, -g), QPointF(L, -r)});

    // 단면의 점 k (0..m): 앞쪽(+z) 모서리 → 볼록한 쪽 → 뒤쪽 모서리. m 과 0 사이가 평평한 면이다
    const int m = std::max(12, around / 2);
    std::vector<QVector3D> pts;
    for (size_t i = 0; i < path.size(); ++i) {
        for (int k = 0; k <= m; ++k) {
            const double t = M_PI * double(k) / m;
            const QPointF p = path[i].inner + (path[i].outer - path[i].inner) * std::sin(t);
            pts.push_back(f.map(p.x(), p.y(), r * std::cos(t)));
        }
    }

    Model3DMeshGroup steel;
    steel.material = QStringLiteral("Steel");
    const size_t ring = size_t(m) + 1;
    for (size_t i = 0; i + 1 < path.size(); ++i) {
        for (size_t k = 0; k < ring; ++k) {
            const size_t n = (k + 1) % ring;
            addQuad(steel.tris, pts[i * ring + k], pts[i * ring + n], pts[(i + 1) * ring + n], pts[(i + 1) * ring + k]);
        }
    }
    // 두 다리의 끝면
    const size_t last = (path.size() - 1) * ring;
    for (size_t k = 1; k + 1 < ring; ++k) {
        addTri(steel.tris, pts[0], pts[k + 1], pts[k]);
        addTri(steel.tris, pts[last], pts[last + k], pts[last + k + 1]);
    }

    Model3DMeshPart part;
    part.name = name;
    part.type = QStringLiteral("MechPin");
    part.groups << steel;
    parts << part;
    return parts;
}

QList<Model3DMeshPart> MechModel3D::threadPinParts(PinType type, const PinSize &size, double L,
                                                   const QPointF &origin, double angleDeg, const QString &name)
{
    QList<Model3DMeshPart> parts;
    if (size.d <= 0.0 || size.major <= 0.0 || size.pitch <= 0.0 || L <= 0.0)
        return parts;
    const Frame f = makeFrame(origin, angleDeg);
    const ThreadPinShape p = threadPinShape(type, size, L);
    const double thin = size.d * 0.5, thick = p.thickD * 0.5, pilot = p.pilotD * 0.5;
    const double R = size.major * 0.5, minor = p.minorD * 0.5;
    const int steps = 8;

    // 축에서 시작해 굵은 쪽 끝을 지나 가는 끝의 축에서 끝나는 윤곽. 나사 면은 threadEdge 번째 변이다
    std::vector<ProfilePt> prof;
    size_t threadEdge = 0;
    if (type == PinType::TaperInner) {
        prof.push_back({p.coneTo, 0.0});            // 구멍: 드릴 끝 → 입구
        prof.push_back({p.holeTo, minor});
        prof.push_back({p.threadTo, minor});
        threadEdge = prof.size() - 1;
        prof.push_back({p.pilotTo, minor});
        prof.push_back({p.pilotTo, pilot});
        prof.push_back({0.0, pilot});
        prof.push_back({0.0, p.faceD * 0.5});
        prof.push_back({p.taperAt, thick});
    } else {
        const double sphere = p.crown > kEps ? (pilot * pilot + p.crown * p.crown) / (2.0 * p.crown) : 0.0;
        for (int i = 0; i <= steps; ++i) {          // 나사 끝의 볼록한 면
            const double r = pilot * i / steps;
            prof.push_back({sphere > 0.0 ? sphere - std::sqrt(sphere * sphere - r * r) : 0.0, r});
        }
        prof.push_back({p.pilotTo, pilot});
        prof.push_back({p.shoulder, R});
        threadEdge = prof.size() - 1;
        prof.push_back({p.threadTo, R});
        prof.push_back({p.taperAt, thick});
    }
    if (p.tipA > kEps) {                            // 가는 쪽: 모서리 → 꼭짓점
        const double sphere = (thin * thin + p.tipA * p.tipA) / (2.0 * p.tipA);
        for (int i = steps; i >= 0; --i) {
            const double r = thin * i / steps;
            prof.push_back({L - sphere + std::sqrt(sphere * sphere - r * r), r});
        }
    } else {
        prof.push_back({L, thin});
        prof.push_back({L, 0.0});
    }

    Model3DMeshGroup steel, thread;
    steel.material = QStringLiteral("Steel");
    thread.material = QStringLiteral("Thread");
    for (size_t i = 0; i + 1 < prof.size(); ++i) {
        std::vector<ProfilePt> edge;
        edge.push_back(prof[i]);
        edge.push_back(prof[i + 1]);
        revolveOpen(i == threadEdge ? thread.tris : steel.tris, edge, f);
    }
    Model3DMeshPart part;
    part.name = name;
    part.type = QStringLiteral("MechPin");
    part.groups << steel << thread;
    parts << part;

    // Blender 용 나사골 커터 (3D 보기에서는 그리지 않음)
    if (type == PinType::TaperOuter) {
        if (p.threadTo - p.pilotTo > size.pitch)
            parts << threadCutterPart(name, 1, p.pilotTo, p.threadTo, false, R, size.pitch, f);
    } else if (p.threadTo - p.pilotTo > size.pitch) {
        Model3DMeshPart cutter;
        cutter.name = name + QStringLiteral("_나사커터");
        cutter.type = QStringLiteral("Cutter");
        cutter.cutterFor = name;
        Model3DMeshGroup cg;
        cg.material = QStringLiteral("Cutter");
        // 넓힌 입구에서 시작해 나사 깊이 안에서 끝난다
        addInternalThreadCutterAxis(cg.tris, p.pilotTo, p.threadTo - 3.0 * size.pitch / 8.0, minor, R, size.pitch,
                                    makeAxis(QVector3D(0.0f, 0.0f, 0.0f), QVector3D(1.0f, 0.0f, 0.0f)), f);
        cutter.groups << cg;
        parts << cutter;
    }
    return parts;
}

namespace {
// 탭 구멍의 나선 나사골 커터 하나를 list 에 추가 (구멍 커터와 겹치지 않게 별도 객체 "<이름>_나사커터N")
void addHoleThreadPart(QList<Model3DMeshPart> &list, const QString &name, int &no, const HoleCutShape &cs,
                       const HoleAxis &ax, const Frame &f)
{
    if (cs.threadEnd <= cs.threadStart + kEps || cs.pitch <= kEps)
        return;
    Model3DMeshPart tc;
    tc.name = name + QStringLiteral("_나사커터") + (++no > 1 ? QString::number(no) : QString());
    tc.type = QStringLiteral("Cutter");
    tc.cutterFor = name;
    Model3DMeshGroup tg;
    tg.material = QStringLiteral("Cutter");
    addInternalThreadCutterAxis(tg.tris, cs.threadStart, cs.threadEnd, cs.drillR, cs.majorR, cs.pitch, ax, f);
    if (!tg.tris.isEmpty()) {
        tc.groups << tg;
        list << tc;
    }
}
// 회전 부품(단면 회전체·축)의 구멍 커터 — Blender 에서 뺄 "<이름>_구멍커터" + 탭 "<이름>_나사커터N", 3D 보기용 입구 원판(mark)
//   holes    = 측면도에 구멍R·구멍P 로 놓은 구멍 (축 방향, 원주 어디든)
//   secHoles = 정면 단면 위에 "구멍 단면" 도구로 그린 구멍 (축 방향·반경 방향, 절단면 위)
//   threadNo = 나사커터 번호 (부품에 이미 있는 나사커터 다음 번호부터)
QList<Model3DMeshPart> holeCutters(const QString &name, const QList<RevolveLoop> &loops, const Frame &f,
                                   const QList<HoleFeature> &holes, const QList<SectionHole> &secHoles,
                                   Model3DMeshGroup &mark, int &threadNo)
{
    QList<Model3DMeshPart> out;
    Model3DMeshPart cutter;
    cutter.name = name + QStringLiteral("_구멍커터");
    cutter.type = QStringLiteral("Cutter");
    cutter.cutterFor = name;
    Model3DMeshGroup cg;
    cg.material = QStringLiteral("Cutter");
    QList<Model3DMeshPart> threadCutters;

    // 측면도 구멍: 입구 = 그린 쪽 끝면, 안쪽 방향으로 t 증가
    for (int h = 0; h < holes.size(); ++h) {
        const HoleFeature &hf = holes.at(h);
        double lo = 0.0, hi = 0.0;
        if (!hf.materialRange(loops, lo, hi))
            continue;
        const HoleCutShape cs = holeCutShape(hf.hole, hi - lo);
        if (cs.prof.size() < 3)
            continue;
        const double xe = hf.leftSide ? lo : hi;
        const double dir = hf.leftSide ? 1.0 : -1.0;
        const HoleAxis ax = makeAxis(QVector3D(float(xe), float(hf.y), float(hf.z)), QVector3D(float(dir), 0.0f, 0.0f));
        addHoleRevolveAxis(cg.tris, cs.prof, ax, f);
        addHoleThreadPart(threadCutters, name, threadNo, cs, ax, f);
        // 3D 보기용 입구 표시 (보기 창은 커터를 빼지 않으므로 원판으로 위치만 보여 준다)
        addDiscX(mark.tris, xe - dir * 0.02, hf.y, hf.z, cs.entryR, !hf.leftSide, f);
        if (hf.throughHole())
            addDiscX(mark.tris, (hf.leftSide ? hi : lo) + dir * 0.02, hf.y, hf.z, cs.drillR, hf.leftSide, f);
    }

    // 정면 단면 위 구멍 단면: 축 방향(절단면 위 그 자리) · 반경 방향(바깥 → 축). 부품 로컬 x = 축, y = 정면 위, z = 보는 쪽
    for (int h = 0; h < secHoles.size(); ++h) {
        const SectionHole &sh = secHoles.at(h);
        const HoleCutShape cs = holeCutShape(sh.hole, sh.thickness);
        if (cs.prof.size() < 3)
            continue;
        const QVector3D entry(float(sh.x), float(sh.s), 0.0f);
        const QVector3D dir = sh.axial ? QVector3D(float(sh.dirSign), 0.0f, 0.0f)
                                       : QVector3D(0.0f, float(sh.dirSign), 0.0f);
        const HoleAxis ax = makeAxis(entry, dir);
        addHoleRevolveAxis(cg.tris, cs.prof, ax, f);
        addHoleThreadPart(threadCutters, name, threadNo, cs, ax, f);
        if (sh.axial)
            addDiscX(mark.tris, sh.x - sh.dirSign * 0.02, sh.s, 0.0, cs.entryR, sh.dirSign < 0.0, f);
    }

    if (!cg.tris.isEmpty()) {
        cutter.groups << cg;
        out << cutter;
    }
    out << threadCutters;
    return out;
}
} // namespace

// ─────────────────────────────────────────────────────────────────────────────
QList<Model3DMeshPart> MechModel3D::shaftParts(const ShaftParams &params, const QPointF &origin,
                                               const QString &name, const QList<RevolveLoop> &loops,
                                               const QList<HoleFeature> &holes,
                                               const QList<SectionHole> &secHoles)
{
    QList<Model3DMeshPart> parts;
    if (params.segments.isEmpty())
        return parts;
    const ShaftParams eff = ShaftBuilder::withThreadChamfers(params);
    const double L = eff.totalLength();

    // 나사 띠 범위
    double thrL0 = -1.0, thrL1 = -1.0, thrR0 = -1.0, thrR1 = -1.0;
    if (eff.hasThread(0)) {
        thrL0 = 0.0;
        thrL1 = std::min(eff.leftThread.length, eff.segments.first().length);
    }
    if (eff.hasThread(1)) {
        thrR1 = L;
        thrR0 = L - std::min(eff.rightThread.length, eff.segments.last().length);
    }

    std::vector<ProfilePt> prof = shaftProfile(eff);
    if (thrL1 > 0.0)
        splitProfileAt(prof, thrL1);
    if (thrR0 > 0.0)
        splitProfileAt(prof, thrR0);

    Model3DMeshGroup steel, thread;
    steel.material = QStringLiteral("Steel");
    thread.material = QStringLiteral("Thread");
    const double ox = origin.x(), oy = origin.y();
    for (size_t i = 0; i + 1 < prof.size(); ++i) {
        const ProfilePt a = prof[i], b = prof[i + 1];
        if (a.r < kEps && b.r < kEps)
            continue;
        const double xm = (a.x + b.x) * 0.5;
        const bool isThread = std::fabs(b.x - a.x) > kEps &&
                              ((xm > thrL0 && xm < thrL1) || (xm > thrR0 && xm < thrR1));
        QVector<QVector3D> &out = isThread ? thread.tris : steel.tris;
        for (int k = 0; k < MechModel3D::radialSteps(); ++k) {
            const double t0 = 2.0 * M_PI * double(k) / MechModel3D::radialSteps();
            const double t1 = 2.0 * M_PI * double(k + 1) / MechModel3D::radialSteps();
            const QVector3D A(ox + a.x, oy + a.r * std::cos(t0), a.r * std::sin(t0));
            const QVector3D B(ox + b.x, oy + b.r * std::cos(t0), b.r * std::sin(t0));
            const QVector3D C(ox + b.x, oy + b.r * std::cos(t1), b.r * std::sin(t1));
            const QVector3D D(ox + a.x, oy + a.r * std::cos(t1), a.r * std::sin(t1));
            // 윤곽을 왼→오른쪽으로 따라가며 θ 증가 방향으로 돌릴 때 바깥 법선이 되는 순서
            if (a.r > kEps)
                addTri(out, A, D, C);
            if (b.r > kEps)
                addTri(out, A, C, B);
        }
    }

    Model3DMeshPart body;
    body.name = name;
    body.type = QStringLiteral("MechShaft");
    body.groups << steel;

    // 끼워맞춤 면: 구간마다 원통 (끼워맞춤 기호가 있으면 공차표 값)
    {
        double xs = 0.0;
        for (int i = 0; i < eff.segments.size(); ++i) {
            const ShaftSegment &sg = eff.segments.at(i);
            Model3DFitFeature ft = fitFeature(QVector3D(float(ox), float(oy), 0.0f), 1.0, 0.0, xs, xs + sg.length,
                                              sg.diameter * 0.5, false);
            ft.label = QStringLiteral("Ø%1").arg(sg.diameter);
            const QString code = sg.fit.trimmed();
            if (!code.isEmpty()) {
                const FitToleranceResult tr = FitToleranceCalculator::calculate(sg.diameter, code);
                if (tr.valid) {
                    ft.hasTol = true;
                    ft.upper = tr.upper;
                    ft.lower = tr.lower;
                    ft.label += QLatin1Char(' ') + code;
                }
            }
            body.fits << ft;
            xs += sg.length;
        }
    }
    if (!thread.tris.isEmpty())
        body.groups << thread;

    // 키홈: 보는 사람 쪽(+Z) 표면. 3D 보기용 표시면 + Blender 불리언용 절삭체
    Model3DMeshGroup mark;
    mark.material = QStringLiteral("Keyway");
    int keywayNo = 0;
    for (int idx = 0; idx < eff.segments.size(); ++idx) {
        // 홈 범위 [sa, sb] (축 좌표) — 2D 빌더와 같은 규칙
        double sa = 0.0, sb = 0.0;
        bool openL = false, openR = false;
        if (!ShaftBuilder::keywaySpan(eff, idx, sa, sb, openL, openR))
            continue;
        const ShaftSegment &s = eff.segments.at(idx);
        const ShaftKeyway &k = s.keyway;
        const double r = s.diameter * 0.5;
        const double depth = (k.sectionDepth > kEps && k.sectionDepth < r) ? k.sectionDepth : std::min(3.0, r * 0.4);
        const double rad = (k.upper + k.lower) * 0.5;
        if (rad <= kEps || k.length <= kEps)
            continue;
        // 상단/중앙/하단 중 고른 표면마다 홈을 낸다 (0 = 정면 +Z, 1 = 윗면 +Y, 2 = 아랫면 -Y)
        const bool posOn[3] = {k.posCenter, k.posTop, k.posBottom};
        for (int pos = 0; pos < 3; ++pos) {
            if (!posOn[pos]) continue;
            // 윗면/아랫면 홈은 축선 위(대화상자 중앙값 무시)에 놓고, 정면 홈만 center 이동을 쓴다
            const double yc = (pos == 0) ? oy + k.center + (k.upper - k.lower) * 0.5 : oy;
            ++keywayNo;

            QVector<QVector3D> markTris;
            addSurfaceSlot(markTris, ox + sa, ox + sb, yc, rad, !openL, !openR, oy, r);

            Model3DMeshPart cutter;
            cutter.name = name + QStringLiteral("_키홈커터") + (keywayNo > 1 ? QString::number(keywayNo) : QString());
            cutter.type = QStringLiteral("Cutter");
            cutter.cutterFor = name;
            Model3DMeshGroup cg;
            cg.material = QStringLiteral("Cutter");
            const QPolygonF cutPoly = slotPolygon(ox + sa - (openL ? kCutterOver : 0.0),
                                                  ox + sb + (openR ? kCutterOver : 0.0), yc, rad, !openL, !openR);
            addPrism(cg.tris, cutPoly, r - depth, r + kCutterOver);
            if (pos != 0) {
                rotateAboutShaftAxis(markTris, oy, pos == 1);
                rotateAboutShaftAxis(cg.tris, oy, pos == 1);
            }
            mark.tris += markTris;
            cutter.groups << cg;
            parts << cutter;
        }
    }
    if (!mark.tris.isEmpty())
        body.groups << mark;

    // 나사부: Blender 용 나사골 커터 (3D 보기는 어두운 띠 유지)
    {
        const Frame f = makeFrame(origin, 0.0);
        int threadNo = 0;
        if (eff.hasThread(0)) {
            const ShaftSegment &s = eff.segments.first();
            const double P = ShaftParams::effectivePitch(eff.leftThread, s.diameter);
            parts << threadCutterPart(name, ++threadNo, 0.0, std::min(eff.leftThread.length, s.length), false,
                                      s.diameter * 0.5, P, f);
        }
        if (eff.hasThread(1)) {
            const ShaftSegment &s = eff.segments.last();
            const double P = ShaftParams::effectivePitch(eff.rightThread, s.diameter);
            parts << threadCutterPart(name, ++threadNo, L - std::min(eff.rightThread.length, s.length), L, true,
                                      s.diameter * 0.5, P, f);
        }
        // 구멍 (측면도 구멍R·구멍P + 정면 구멍 단면) — 단면 회전체와 같은 커터
        if (!loops.isEmpty() && (!holes.isEmpty() || !secHoles.isEmpty())) {
            Model3DMeshGroup holeMark;
            holeMark.material = QStringLiteral("Keyway");
            parts << holeCutters(name, loops, f, holes, secHoles, holeMark, threadNo);
            if (!holeMark.tris.isEmpty())
                body.groups << holeMark;
        }
    }
    parts.prepend(body);
    return parts;
}

// ─────────────────────────────────────────────────────────────────────────────
namespace {
// 해칭 단면 회전체: 태그된 해칭들의 현재 경로로 단면을 다시 뽑는다 (해칭을 고치거나 옮기면 3D 도 따라감)
// [평행축기어] 3D 보기: 모든 이 (2026-12-17)
//   GearTool 이 등록한 기어는 잇부분(이뿌리원 ~ 이끝원)을 해칭 없는 ExtraRegion 으로 단면에 더해 둔다.
//   돌리면 이끝원 원통이 되므로, 그 대신 이 모양(GearToothPolar, 이 하나 [반지름, 각])을 잇수만큼 돌려 만든
//   고리 단면을 축 방향(이폭 x0 ~ x1)으로 밀어 올린 입체를 쓴다. 안쪽 벽은 이뿌리원 (몸통 바깥면과 맞닿음).
//   부품 로컬: x = 축 방향, (y, z) = 축에 수직 — revolveParts 의 Frame 과 같다.
bool gearToothPolar(const QMap<QString, QVariant> &pr, QList<QPointF> &tooth, int &z, double &rf)
{
    z = pr.value(QStringLiteral("GearZ")).toInt();
    rf = pr.value(QStringLiteral("GearRootDia")).toDouble() / 2.0;
    const QJsonArray arr =
        QJsonDocument::fromJson(pr.value(QStringLiteral("GearToothPolar")).toString().toUtf8()).array();
    tooth.clear();
    for (int i = 0; i < arr.size(); ++i)
        tooth << QPointF(arr.at(i).toArray().at(0).toDouble(), arr.at(i).toArray().at(1).toDouble());
    return z >= 3 && rf > kEps && tooth.size() >= 3 &&
           !pr.value(QStringLiteral("ExtraRegion")).toString().isEmpty();
}

// helixK = 축 방향 1mm 당 회전각 [rad] (헬리컬: tanβ / 피치원 반지름, + = 오른나사). 이폭 가운데 xm 이 기준.
//   헬리컬이면 이폭을 얇게 잘라 조각마다 단면을 돌린다 (조각당 비틀림 ≤ 이 간격의 1/8).
//   rin = 고리 안쪽 벽 반지름 (보기 창은 rf, Blender 용은 몸통 속으로 조금 들어간 값).
void appendGearTeeth(QVector<QVector3D> &out, const QList<QPointF> &tooth, int z, double rf, double rin, double x0,
                     double x1, double helixK, const Frame &f)
{
    const double pitch = 2.0 * M_PI / z;
    QVector<double> rr, aa;                              // 둘레 점 (각이 커지는 순서)
    for (int j = 0; j < z; ++j)
        for (int k = 0; k < tooth.size(); ++k) {
            rr << std::max(rf, tooth.at(k).x());
            aa << M_PI / 2.0 + j * pitch + tooth.at(k).y();
        }
    const int n = rr.size();
    const double xm = (x0 + x1) / 2.0;
    const double twist = std::fabs(helixK) * (x1 - x0);
    const int slices = std::clamp(int(std::ceil(twist / (pitch / 8.0))), 1, 400);
    // 조각 s 의 점: 반지름 r, 각 a + φ_s
    QVector<double> xs, phi;
    for (int s = 0; s <= slices; ++s) {
        const double x = x0 + (x1 - x0) * s / slices;
        xs << x;
        phi << helixK * (x - xm);
    }
    auto P = [&](int s, int k) {
        const double a = aa[k] + phi[s];
        return f.map(xs[s], rr[k] * std::cos(a), rr[k] * std::sin(a));
    };
    auto Q = [&](int s, int k) {
        const double a = aa[k] + phi[s];
        return f.map(xs[s], rin * std::cos(a), rin * std::sin(a));
    };
    for (int k = 0; k < n; ++k) {
        const int k1 = (k + 1) % n;
        // 끝면 (x1 = +x 쪽, x0 = −x 쪽)
        addTri(out, Q(slices, k), P(slices, k), P(slices, k1));
        addTri(out, Q(slices, k), P(slices, k1), Q(slices, k1));
        addTri(out, Q(0, k), P(0, k1), P(0, k));
        addTri(out, Q(0, k), Q(0, k1), P(0, k1));
        for (int s = 0; s < slices; ++s) {
            // 바깥 치면 (바깥 법선)
            addTri(out, P(s, k), P(s, k1), P(s + 1, k1));
            addTri(out, P(s, k), P(s + 1, k1), P(s + 1, k));
            // 안쪽 벽 (반지름 rin, 축 쪽 법선)
            addTri(out, Q(s, k), Q(s + 1, k1), Q(s, k1));
            addTri(out, Q(s, k), Q(s + 1, k), Q(s + 1, k1));
        }
    }
}

// [평행축기어] 3D 보기 키홈 (2026-12-17)
//   3D 보기 창은 커터를 빼지 않으므로 구멍을 키홈 바닥 반지름 rk = r0 + t2 로 넓혀 돌리고,
//   r0 ~ rk 사이 고리에서 키홈 폭(b)만큼 뺀 "C" 모양 단면을 구멍 길이(xa ~ xb)만큼 밀어 채운다.
//   키홈 바닥은 넓힌 구멍면(rk), 옆벽은 이 C 모양의 양 끝면. keyAngle = 키홈 가운데 방향 (y = 0, z = π/2).
void appendGearKeyway(QVector<QVector3D> &out, double r0, double rk, double b, double xa, double xb,
                      double keyAngle, const Frame &f)
{
    const double hb = b / 2.0;
    if (hb >= r0 || rk <= r0 || xb - xa <= kEps)
        return;
    const double dIn = std::asin(hb / r0), dOut = std::asin(hb / rk);
    const int nSeg = std::max(48, MechModel3D::radialSteps());
    auto at = [&](double x, double r, double a) { return f.map(x, r * std::cos(a), r * std::sin(a)); };
    for (int i = 0; i < nSeg; ++i) {
        const double ai0 = keyAngle + dIn + (2.0 * M_PI - 2.0 * dIn) * i / nSeg;
        const double ai1 = keyAngle + dIn + (2.0 * M_PI - 2.0 * dIn) * (i + 1) / nSeg;
        const double ao0 = keyAngle + dOut + (2.0 * M_PI - 2.0 * dOut) * i / nSeg;
        const double ao1 = keyAngle + dOut + (2.0 * M_PI - 2.0 * dOut) * (i + 1) / nSeg;
        const QVector3D Ia0 = at(xa, r0, ai0), Ia1 = at(xa, r0, ai1), Ib0 = at(xb, r0, ai0), Ib1 = at(xb, r0, ai1);
        const QVector3D Oa0 = at(xa, rk, ao0), Oa1 = at(xa, rk, ao1), Ob0 = at(xb, rk, ao0), Ob1 = at(xb, rk, ao1);
        addTri(out, Ib0, Ob0, Ob1);                      // +x 끝면
        addTri(out, Ib0, Ob1, Ib1);
        addTri(out, Ia0, Oa1, Oa0);                      // −x 끝면
        addTri(out, Ia0, Ia1, Oa1);
        addTri(out, Ia0, Ib1, Ia1);                      // 구멍면 (축 쪽 법선)
        addTri(out, Ia0, Ib0, Ib1);
    }
    // 키홈 옆벽: 시작 쪽(각이 작은 쪽)은 키홈 쪽(각 감소 방향) 법선, 끝 쪽은 반대
    const double aiS = keyAngle + dIn, aoS = keyAngle + dOut;
    const double aiE = keyAngle + 2.0 * M_PI - dIn, aoE = keyAngle + 2.0 * M_PI - dOut;
    addTri(out, at(xa, r0, aiS), at(xa, rk, aoS), at(xb, rk, aoS));
    addTri(out, at(xa, r0, aiS), at(xb, rk, aoS), at(xb, r0, aiS));
    addTri(out, at(xa, r0, aiE), at(xb, rk, aoE), at(xa, rk, aoE));
    addTri(out, at(xa, r0, aiE), at(xb, r0, aiE), at(xb, rk, aoE));
}

// [평행축기어] Blender 용 키홈 커터 (2026-12-30): 폭 b, 축에서 키홈 바닥 rk 까지의 닫힌 상자. keyAngle 은 위와 같음
void appendKeywayCutter(QVector<QVector3D> &out, double rk, double b, double xa, double xb, double keyAngle,
                        const Frame &f)
{
    const double hb = b / 2.0, ca = std::cos(keyAngle), sa = std::sin(keyAngle);
    // 단면 네 점 (+x 에서 보아 반시계): (키홈 방향 r, 폭 방향 w)
    const double r[4] = {0.0, rk, rk, 0.0}, w[4] = {-hb, -hb, hb, hb};
    QVector3D A[4], B[4];
    for (int k = 0; k < 4; ++k) {
        const double y = r[k] * ca - w[k] * sa, zz = r[k] * sa + w[k] * ca;
        A[k] = f.map(xa, y, zz);
        B[k] = f.map(xb, y, zz);
    }
    addTri(out, B[0], B[1], B[2]);                       // +x 끝면
    addTri(out, B[0], B[2], B[3]);
    addTri(out, A[0], A[2], A[1]);                       // −x 끝면
    addTri(out, A[0], A[3], A[2]);
    for (int k = 0; k < 4; ++k) {                        // 옆면
        const int n = (k + 1) % 4;
        addTri(out, A[k], A[n], B[n]);
        addTri(out, A[k], B[n], B[k]);
    }
}

// forView = 3D 보기 창용 (불리언을 하지 않음). 아니면 내보내기용 — 기어를 닫힌 입체들로 나눠 Blender 가 합치고 뺌
void appendRevolve(Model3D &model, MyGraphicsScene *scene, const QString &id, const SymbolInfo &info,
                   QHash<QString, int> &nameCount, bool forView)
{
    QList<QPainterPath> paths;
    QPointF ref;
    if (!RevolveProfile::partPaths(scene, id, paths, ref))
        return;
    const QMap<QString, QVariant> &pr = info.props;
    const double dx = ref.x() - pr.value(QStringLiteral("refX")).toDouble();
    const double dy = ref.y() - pr.value(QStringLiteral("refY")).toDouble();
    const QPointF a0(pr.value(QStringLiteral("ox")).toDouble() + dx, pr.value(QStringLiteral("oy")).toDouble() + dy);
    const double angDeg = pr.value(QStringLiteral("angleDeg")).toDouble();
    const double ang = qDegreesToRadians(angDeg);
    const QPointF a1 = a0 + QPointF(std::cos(ang), std::sin(ang)) * 100.0;
    // 기어: 잇부분(마지막 경로 = ExtraRegion)은 돌리지 않고 이 모양 입체로 따로 세운다
    QList<QPointF> tooth;
    int gearZ = 0;
    double gearRf = 0.0;
    double tx0 = 0.0, tx1 = 0.0;
    bool gearTeeth = gearToothPolar(pr, tooth, gearZ, gearRf) && paths.size() >= 2;
    if (gearTeeth) {
        const QList<RevolveLoop> band = RevolveProfile::sectionLoops(QList<QPainterPath>{paths.last()}, a0, a1,
                                                                     RevolveProfile::SideUpper);
        gearTeeth = !band.isEmpty();
        if (gearTeeth) {
            const QRectF bb = band.first().pts.boundingRect();
            tx0 = bb.left();
            tx1 = bb.right();
            gearTeeth = tx1 - tx0 > kEps;
        }
        if (gearTeeth)
            paths.removeLast();
    }
    QList<RevolveLoop> loops =
        RevolveProfile::sectionLoops(paths, a0, a1, pr.value(QStringLiteral("Side")).toInt());
    if (loops.isEmpty())
        loops = RevolveProfile::sectionLoops(paths, a0, a1);   // 지정한 쪽이 비어 있으면 있는 쪽으로 (2026-12-27)

    // 기어 키홈: 구멍(반지름 r0) 꼭짓점을 키홈 바닥 rk 로 넓힌 단면으로 돌린다 (끼워맞춤 표시는 원래 단면 기준)
    const double r0 = pr.value(QStringLiteral("GearBore")).toDouble() / 2.0;
    const double keyB = pr.value(QStringLiteral("GearKeyB")).toDouble();
    const double keyT = pr.value(QStringLiteral("GearKeyT2")).toDouble();
    const double rk = r0 + keyT;
    QList<RevolveLoop> meshLoops = loops;
    double kxa = 1e300, kxb = -1e300;
    if (r0 > kEps && keyB > kEps && keyT > kEps && keyB / 2.0 < r0) {
        for (int i = 0; i < meshLoops.size(); ++i)
            for (int k = 0; k < meshLoops[i].pts.size(); ++k) {
                QPointF &p = meshLoops[i].pts[k];
                if (std::fabs(p.y() - r0) < 1e-4 || std::fabs(p.y() - rk) < 1e-4) {   // 이미 키홈 쪽 단면이어도 같음
                    p.setY(forView ? rk : r0);           // 내보내기: 둥근 구멍 그대로 두고 키홈은 커터로 뺌
                    kxa = std::min(kxa, p.x());
                    kxb = std::max(kxb, p.x());
                }
            }
    }
    const bool keyway = kxb - kxa > kEps;

    QString name = info.name;
    const int n = ++nameCount[name];
    if (n > 1)
        name += QStringLiteral("(%1)").arg(n);
    const QMap<QString, QString> fits = RevolveProfile::fitsFromJson(pr.value(QStringLiteral("Fits")).toString());
    const QList<HoleFeature> holes = ProjectionView::holesOf(scene, id);
    const QList<SectionHole> secHoles = ProjectionView::sectionHolesOf(scene, id, loops, a0, angDeg);
    QList<Model3DMeshPart> parts = MechModel3D::revolveParts(keyway ? meshLoops : loops, a0, angDeg, name, fits,
                                                             holes, secHoles);
    if (keyway && !parts.isEmpty()) {
        const QList<Model3DMeshPart> orig = MechModel3D::revolveParts(loops, a0, angDeg, name, fits, holes, secHoles);
        if (!orig.isEmpty())
            parts[0].fits = orig.first().fits;          // 구멍 끼워맞춤은 원래 지름(H7 등)으로
    }
    if (!parts.isEmpty() && !parts[0].groups.isEmpty()) {
        const Frame f = makeFrame(a0, angDeg);
        if (gearTeeth) {
            // 헬리컬: 피니언 오른나사(+β), 기어 왼나사(−β) — GearTool 이 부호를 붙여 기록
            const double beta = qDegreesToRadians(pr.value(QStringLiteral("GearHelixDeg")).toDouble());
            const double rp = pr.value(QStringLiteral("GearPitchDia")).toDouble() / 2.0;
            const double helixK = (rp > kEps && std::fabs(beta) > 1e-9) ? std::tan(beta) / rp : 0.0;
            if (forView) {
                appendGearTeeth(parts[0].groups[0].tris, tooth, gearZ, gearRf, gearRf, tx0, tx1, helixK, f);
            } else {
                // Blender: 이 고리를 따로 닫힌 입체 "<기어>_합침1" 로 → 몸통에 합친 뒤 구멍을 뺌 (2026-12-30, 사용자 보고:
                //   기어가 Blender 로 안 넘어감). 몸통 메시에 그냥 넣으면 이 사이에서 고리 두께가 0 이라 닫힌 입체가 아니고,
                //   구멍을 빼는 Manifold 불리언이 실패해 기어 전체가 빈 메시가 됐음.
                //   고리 안쪽은 몸통(다각형으로 돌린 원통의 가장 얕은 곳)보다 더 안까지 넣어 겹치게 한다
                const double sag = gearRf * (1.0 - std::cos(M_PI / std::max(3, MechModel3D::radialSteps())));
                const double rin = gearRf - 2.0 * sag - 0.2 * pr.value(QStringLiteral("GearModule"), 1.0).toDouble();
                Model3DMeshPart ring;
                ring.name = name + QStringLiteral("_합침1");
                ring.type = parts.at(0).type;
                Model3DMeshGroup rg;
                rg.material = QStringLiteral("Steel");
                appendGearTeeth(rg.tris, tooth, gearZ, gearRf, std::max(rin, gearRf * 0.5), tx0, tx1, helixK, f);
                ring.groups << rg;
                parts.insert(1, ring);
            }
        }
        if (keyway && !forView) {
            // 키홈 커터: 구멍 양 끝(모따기 포함)보다 1 mm 씩 더 길게
            double xa = 1e300, xb = -1e300;
            for (int i = 0; i < loops.size(); ++i) {
                const QRectF lb = loops.at(i).pts.boundingRect();
                xa = std::min(xa, lb.left());
                xb = std::max(xb, lb.right());
            }
            Model3DMeshPart kc;
            kc.name = name + QStringLiteral("_키홈커터");
            kc.type = QStringLiteral("Cutter");
            kc.cutterFor = name;
            Model3DMeshGroup kg;
            kg.material = QStringLiteral("Cutter");
            appendKeywayCutter(kg.tris, rk, keyB, xa - 1.0, xb + 1.0,
                               pr.value(QStringLiteral("GearKeySide")).toInt() < 0 ? M_PI : 0.0, f);
            kc.groups << kg;
            parts << kc;
        } else if (keyway) {
            // 키홈 쪽: GearKeySide > 0 이면 축 왼쪽 법선(로컬 +y) 쪽
            const double keyAngle = pr.value(QStringLiteral("GearKeySide")).toInt() < 0 ? M_PI : 0.0;
            appendGearKeyway(parts[0].groups[0].tris, r0, rk, keyB, kxa, kxb, keyAngle, f);
        }
    }
    model.meshes << parts;
}
} // namespace

namespace {
const char *kStandUpKey = "MechView3D/StandUp";   // 도면 설정(doc_settings) — 도면 파일에 저장
}

bool MechModel3D::standUp(MyGraphicsScene *scene)
{
    return scene && scene->documentSettings()->value(QString::fromLatin1(kStandUpKey), false).toBool();
}

void MechModel3D::setStandUp(MyGraphicsScene *scene, bool on)
{
    if (scene)
        scene->documentSettings()->setValue(QString::fromLatin1(kStandUpKey), on);
}

namespace {
// 경로 → extrudePart 용 고리 (바깥 반시계 · 구멍 시계, 닫는 중복점 제거)
//   다른 고리 몇 개 안에 들었는지(짝수 = 바깥, 홀수 = 구멍)로 방향을 정함
QList<QPolygonF> orientedRings(const QPainterPath &path)
{
    QList<QPolygonF> polys = path.simplified().toSubpathPolygons();
    for (int i = 0; i < polys.size(); ++i)
        while (polys[i].size() > 1 && QLineF(polys[i].first(), polys[i].last()).length() < 1e-9)
            polys[i].removeLast();
    QList<QPolygonF> out;
    for (int i = 0; i < polys.size(); ++i) {
        if (polys.at(i).size() < 3)
            continue;
        int depth = 0;
        for (int j = 0; j < polys.size(); ++j)
            if (j != i && polys.at(j).size() >= 3 && polys.at(j).containsPoint(polys.at(i).first(), Qt::OddEvenFill))
                ++depth;
        double a = 0.0;
        const QPolygonF &p = polys.at(i);
        for (int k = 0; k < p.size(); ++k)
            a += p.at(k).x() * p.at((k + 1) % p.size()).y() - p.at((k + 1) % p.size()).x() * p.at(k).y();
        QPolygonF g = p;
        if ((depth % 2 == 0) != (a > 0.0))
            std::reverse(g.begin(), g.end());
        out << g;
    }
    return out;
}

// ── 측면·평면·단면 평면에서 넣은 바깥 모서리 R (깎기) — 3D 보기 창용 (2026-12-05) ──
//   3D 보기 창은 커터를 빼지 않으므로, 판 묶음 Z 구간 모양에서 R 사각을 빼고 남는 살을 따로 세운다.
//   좌표: 판 기준점 a0, 모서리 방향 n = (cos θ, sin θ) (θ = FilletAngle), u = n 을 반시계 90°
//         도면 점 = a0 + u·s + n·w, 깊이 Z (extrudePart 의 판 돌기 좌표와 같음)

// 기록이 측면·평면 바깥 R 인가 (정면 R·둘레 R 은 아님)
bool isSideCutFillet(const QMap<QString, QVariant> &p)
{
    return p.value(QStringLiteral("EdgeFillet")).toBool() && p.value(QStringLiteral("Cut")).toBool() &&
           !p.value(QStringLiteral("FilletFront")).toBool() && !p.value(QStringLiteral("FilletPath")).toBool();
}

// 모서리 방향 n 과 가로 방향 u
void sideFilletAxes(const ExtrudeInfo &fi, QPointF &n, QPointF &u)
{
    const double a = qDegreesToRadians(fi.angleDeg);
    n = QPointF(std::cos(a), std::sin(a));
    u = QPointF(-n.y(), n.x());
}

// R 이 들어가는 r×r 사각 (s, Z) — 원래는 전부 재료 (바깥 모서리)
QPainterPath sideFilletBox(const ExtrudeInfo &fi)
{
    // 모서리 C (2026-12-07): a×b 사각 (s 쪽 a, Z 쪽 b)
    const double rs = fi.filletChamfer ? fi.chamferS : fi.filletR;
    const double rz = fi.filletChamfer ? fi.chamferZ : fi.filletR;
    QPainterPath box;
    box.addRect(QRectF(QPointF(fi.filletS, fi.filletZ), QPointF(fi.filletS + fi.filletDs * rs, fi.filletZ + fi.filletDz * rz))
                    .normalized());
    return box;
}

// R 사각의 Z 범위
void sideFilletZRange(const ExtrudeInfo &fi, double &z0, double &z1)
{
    const double rz = fi.filletChamfer ? fi.chamferZ : fi.filletR;   // 모서리 C: Z 쪽 길이
    z0 = std::min(fi.filletZ, fi.filletZ + fi.filletDz * rz);
    z1 = std::max(fi.filletZ, fi.filletZ + fi.filletDz * rz);
}

// R 사각이 판 위에서 차지하는 자리 (도면 X, Y) = s 범위 × w 범위(x0~x1)
QPainterPath sideFilletFootprint(const ExtrudeInfo &fi)
{
    QPointF n, u;
    sideFilletAxes(fi, n, u);
    // 바깥 면 쪽(filletS)은 판 밖으로 조금 내밂 (2026-12-06): 기록 위치가 84.99999 처럼 면에서 아주 조금 안쪽이면
    //   Z 구간 모양에서 이 자리를 뺀 뒤 두께 0 에 가까운 얇은 판이 남아 3D 보기에 날개처럼 보였음
    const double s0 = fi.filletS - fi.filletDs * 0.05,
                 s1 = fi.filletS + fi.filletDs * (fi.filletChamfer ? fi.chamferS : fi.filletR);   // 모서리 C: s 쪽 길이
    QPolygonF poly;
    poly << fi.a0 + u * s0 + n * fi.x0 << fi.a0 + u * s1 + n * fi.x0 << fi.a0 + u * s1 + n * fi.x1
         << fi.a0 + u * s0 + n * fi.x1;
    QPainterPath p;
    p.addPolygon(poly);
    p.closeSubpath();
    return p;
}

// 다른 바깥 R(fi)이 깊이 z 에서 남기는 살 (도면 X, Y) — R 사각 자리(footprint) 중 실제로 남는 부분
//   (2026-12-05, 사용자 보고: 받침판 윗모서리 R3 막대가 단면 평면 R13 둥근 모서리 밖까지 튀어나왔음)
//   남는 살 단면 (s, Z) = r×r 사각 − R 조각 을 깊이 z 의 얇은 띠로 잘라 s 구간을 얻고, w = x0~x1 로 펼침
QPainterPath sideFilletRestAt(const ExtrudeInfo &fi, double z)
{
    QPainterPath out;
    const QPainterPath rest = sideFilletBox(fi).subtracted(ExtrudeFeature::ringsPath(fi.rings));
    const double h = 1e-3;
    QPainterPath band;
    band.addRect(QRectF(QPointF(-1e7, z - h), QPointF(1e7, z + h)));
    const QList<QPolygonF> pieces = rest.intersected(band).toSubpathPolygons();
    QPointF n, u;
    sideFilletAxes(fi, n, u);
    for (int i = 0; i < pieces.size(); ++i) {
        if (pieces.at(i).size() < 3)
            continue;
        double s0 = 1e300, s1 = -1e300;
        for (int k = 0; k < pieces.at(i).size(); ++k) {
            s0 = std::min(s0, pieces.at(i).at(k).x());
            s1 = std::max(s1, pieces.at(i).at(k).x());
        }
        if (s1 - s0 <= 1e-9)
            continue;
        QPolygonF poly;
        poly << fi.a0 + u * s0 + n * fi.x0 << fi.a0 + u * s1 + n * fi.x0 << fi.a0 + u * s1 + n * fi.x1
             << fi.a0 + u * s0 + n * fi.x1;
        QPainterPath pp;
        pp.addPolygon(poly);
        pp.closeSubpath();
        out = out.isEmpty() ? pp : out.united(pp);
    }
    return out;
}

// 남는 살을 세울 w 구간들: R 사각 가운데(s)를 지나 n 방향으로 뻗은 선이 재료 mat(도면 X, Y) 안에 있는 곳 ∩ [x0, x1]
//   spans = [a0, b0, a1, b1, …]
void sideFilletSpansAt(const ExtrudeInfo &fi, const QPainterPath &mat, double sm, QList<double> &spans);
void sideFilletSpans(const ExtrudeInfo &fi, const QPainterPath &mat, QList<double> &spans)
{
    sideFilletSpansAt(fi, mat, fi.filletS + fi.filletDs * (fi.filletChamfer ? fi.chamferS : fi.filletR) * 0.5, spans);
}

// 같은 계산을 가로 위치 sm 에서 (2026-12-06: 기둥을 s 띠로 나눠 띠마다 끝을 잼)
void sideFilletSpansAt(const ExtrudeInfo &fi, const QPainterPath &mat, double sm, QList<double> &spans)
{
    spans.clear();
    if (mat.isEmpty())
        return;
    QPointF n, u;
    sideFilletAxes(fi, n, u);
    const double h = 1e-3;                             // 선 대신 아주 얇은 띠로 잘라 봄
    const double wa = fi.x0 - 1.0, wb = fi.x1 + 1.0;
    QPolygonF strip;
    strip << fi.a0 + u * (sm - h) + n * wa << fi.a0 + u * (sm + h) + n * wa << fi.a0 + u * (sm + h) + n * wb
          << fi.a0 + u * (sm - h) + n * wb;
    QPainterPath sp;
    sp.addPolygon(strip);
    sp.closeSubpath();
    const QList<QPolygonF> pieces = mat.intersected(sp).toSubpathPolygons();
    QList<double> raw;
    for (int i = 0; i < pieces.size(); ++i) {
        if (pieces.at(i).size() < 3)
            continue;
        double lo = 1e300, hi = -1e300;
        for (int k = 0; k < pieces.at(i).size(); ++k) {
            const QPointF d = pieces.at(i).at(k) - fi.a0;
            const double w = d.x() * n.x() + d.y() * n.y();
            lo = std::min(lo, w);
            hi = std::max(hi, w);
        }
        lo = std::max(lo, fi.x0);
        hi = std::min(hi, fi.x1);
        if (hi - lo > 1e-6)
            raw << lo << hi;
    }
    // 겹치거나 맞닿은 조각은 하나로 (얇은 띠가 판 경계에서 여러 조각으로 나뉠 수 있음)
    QList<QPair<double, double>> iv;
    for (int i = 0; i + 1 < raw.size(); i += 2)
        iv << qMakePair(raw.at(i), raw.at(i + 1));
    std::sort(iv.begin(), iv.end());
    for (int i = 0; i < iv.size(); ++i) {
        if (!spans.isEmpty() && iv.at(i).first <= spans.last() + 1e-6)
            spans.last() = std::max(spans.last(), iv.at(i).second);
        else
            spans << iv.at(i).first << iv.at(i).second;
    }
}
} // namespace

// ── 합친 회전체의 구멍이 같은 묶음의 판을 뚫음 (2026-12-04, 사용자 요청) ──
//   회전체 아래 갈비살 판을 축 높이까지 그려 합치면 판이 회전체 구멍 안을 막았음.
//   Blender: 구멍 토막마다 원통 커터 "<A>_파내기N" (합친 뒤 뺌 — 회전체 자기 구멍은 이미 비어 있어 영향 없음).
//   3D 보기 창(불리언 없음): 구멍을 지나는 판 메시를 직접 나눠 구멍 자리를 비운다 (판 Z 기둥 + 축 방향 기둥 조각)
namespace {
// extrudePart 가 만든 (a, b, c) 꼭짓점을 (X = c, Y = a, Z = b) 로 — 고리를 도면 (Y, Z) 로 주고 X 방향으로 세운 기둥.
//   좌표를 돌려 바꾸는(순환) 것이라 삼각형 감김 방향(바깥 법선)이 그대로
QVector<QVector3D> alongX(const QVector<QVector3D> &tris)
{
    QVector<QVector3D> out;
    out.reserve(tris.size());
    for (int i = 0; i < tris.size(); ++i)
        out << QVector3D(tris.at(i).z(), tris.at(i).x(), tris.at(i).y());
    return out;
}

// (Y, Z) 고리들을 X 구간 [x0, x1] 로 세운 기둥 삼각형
QVector<QVector3D> prismAlongX(const QList<QPolygonF> &ringsYZ, double x0, double x1)
{
    ExtrudeInfo t;
    t.standalone = true;
    t.rings = ringsYZ;
    t.x0 = x0;
    t.x1 = x1;
    const Model3DMeshPart mp = MechModel3D::extrudePart(t, QString());
    QVector<QVector3D> tris;
    for (int g = 0; g < mp.groups.size(); ++g)
        tris += mp.groups.at(g).tris;
    return alongX(tris);
}

// 구멍 원 (Y, Z) — 반지름 r, 3D 원 분할 수와 같게
QPainterPath boreDisc(const PlacedBore &b, double r)
{
    const int n = std::max(24, MechModel3D::radialSteps());
    QPolygonF g;
    for (int k = 0; k < n; ++k) {
        const double a = 2.0 * M_PI * k / n;
        g << QPointF(b.y + r * std::cos(a), b.z + r * std::sin(a));
    }
    QPainterPath p;
    p.addPolygon(g);
    p.closeSubpath();
    return p;
}

// Blender 용 구멍 커터 (반지름을 아주 조금 줄여 회전체 안쪽 면과 겹치지 않게 — 불리언 안정)
QVector<QVector3D> boreCutterTris(const PlacedBore &b)
{
    const double r = std::max(1e-3, b.r - 5e-3);
    return prismAlongX(orientedRings(boreDisc(b, r)), b.x0, b.x1);
}

// 화면용: 판 기둥(도면 X, Y 고리 × Z 범위)에서 구멍 자리를 뺀 삼각형. 구멍을 지나지 않으면 changed = false
//   구멍 띠(X 구간 × 축선 ± r) 안의 판 = X 조각마다 세로선으로 자른 Y 구간 × Z 범위 − 구멍 원 → X 방향 기둥
//   (띠 안 판 변이 X 와 나란하면 정확, 비스듬하면 조각 가운데 단면으로 근사). 띠 밖 판 = 원래처럼 Z 기둥
QVector<QVector3D> prismMinusBores(const ExtrudeInfo &solid, const QList<PlacedBore> &bores, bool &changed)
{
    changed = false;
    QVector<QVector3D> out;
    QPainterPath rest = ExtrudeFeature::ringsPath(solid.rings);
    for (int i = 0; i < bores.size(); ++i) {
        const PlacedBore &b = bores.at(i);
        if (solid.x1 <= b.z - b.r + 1e-9 || solid.x0 >= b.z + b.r - 1e-9)
            continue;                                   // 깊이가 겹치지 않음
        QPainterPath band;
        band.addRect(QRectF(QPointF(b.x0, b.y - b.r), QPointF(b.x1, b.y + b.r)));
        const QPainterPath in = rest.intersected(band);
        const QRectF ib = in.boundingRect();
        if (ib.width() < 1e-9 || ib.height() < 1e-9)
            continue;                                   // 판이 이 구멍 띠를 지나지 않음
        changed = true;
        rest = rest.subtracted(band);
        // 띠 안 판을 X 조각으로: 꼭짓점 X 마다 나눔
        const QList<QPolygonF> polys = in.simplified().toSubpathPolygons();
        QList<double> xs;
        for (int p = 0; p < polys.size(); ++p)
            for (int k = 0; k < polys.at(p).size(); ++k)
                xs << polys.at(p).at(k).x();
        std::sort(xs.begin(), xs.end());
        QList<double> cuts;
        for (int k = 0; k < xs.size(); ++k)
            if (cuts.isEmpty() || xs.at(k) - cuts.last() > 1e-9)
                cuts << xs.at(k);
        const QPainterPath disc = boreDisc(b, b.r);
        for (int k = 0; k + 1 < cuts.size(); ++k) {
            const double xa = cuts.at(k), xb = cuts.at(k + 1), xm = 0.5 * (xa + xb);
            // 가운데 세로선이 판과 만나는 Y 구간
            QList<double> ys;
            for (int p = 0; p < polys.size(); ++p) {
                const QPolygonF &g = polys.at(p);
                for (int e = 0; e < g.size(); ++e) {
                    const QPointF u = g.at(e), v = g.at((e + 1) % g.size());
                    if ((u.x() > xm) == (v.x() > xm))
                        continue;
                    ys << u.y() + (xm - u.x()) * (v.y() - u.y()) / (v.x() - u.x());
                }
            }
            std::sort(ys.begin(), ys.end());
            QPainterPath sec;                           // (Y, Z) 단면
            for (int y = 0; y + 1 < ys.size(); y += 2) {
                if (ys.at(y + 1) - ys.at(y) < 1e-9)
                    continue;
                QPainterPath r;
                r.addRect(QRectF(QPointF(ys.at(y), solid.x0), QPointF(ys.at(y + 1), solid.x1)));
                sec = sec.isEmpty() ? r : sec.united(r);
            }
            if (sec.isEmpty())
                continue;
            sec = sec.subtracted(disc);
            const QList<QPolygonF> rr = orientedRings(sec);
            if (!rr.isEmpty())
                out += prismAlongX(rr, xa, xb);
        }
    }
    if (!changed)
        return out;
    // 띠 밖에 남은 판 = 원래처럼 Z 기둥
    ExtrudeInfo r = solid;
    r.rings = orientedRings(rest);
    if (!r.rings.isEmpty()) {
        const Model3DMeshPart mp = MechModel3D::extrudePart(r, QString());
        for (int g = 0; g < mp.groups.size(); ++g)
            out += mp.groups.at(g).tris;
    }
    return out;
}
} // namespace

namespace {
// 부품 합치기 빼기 판(커터) 고리의 변 중 재료 바깥 경계에 놓인 변을 바깥으로 over 만큼 밀어 냄
//   (사용자 보고 2026-11-29: 빈 공간 아래 변이 바닥판 밑면과 같은 높이라 Blender 불리언이 얇은 막을 남김)
//   변의 안쪽은 재료, 바깥은 빈 곳이면 경계 위 → 그 변의 두 꼭짓점을 바깥 법선으로 이동 (모서리는 두 변 합)
QList<QPolygonF> pushCutterOut(const QList<QPolygonF> &rings, const QPainterPath &mat, double over)
{
    QList<QPolygonF> out;
    const double eps = 0.01;
    for (int r = 0; r < rings.size(); ++r) {
        const QPolygonF &g = rings.at(r);
        const int n = g.size();
        QVector<QPointF> shift(n, QPointF());
        for (int k = 0; k < n; ++k) {
            const QPointF a = g.at(k), b = g.at((k + 1) % n);
            const QPointF d = b - a;
            const double len = std::hypot(d.x(), d.y());
            if (len < 1e-9)
                continue;
            const QPointF nrm(d.y() / len, -d.x() / len);   // 반시계 고리의 바깥 법선
            const QPointF m = (a + b) * 0.5;
            if (mat.contains(m - nrm * eps) && !mat.contains(m + nrm * eps)) {
                shift[k] += nrm * over;
                shift[(k + 1) % n] += nrm * over;
            }
        }
        QPolygonF h;
        for (int k = 0; k < n; ++k)
            h << g.at(k) + shift.at(k);
        out << h;
    }
    return out;
}

// 부품 합치기로 붙은 판 B 고리의 변 중 판 A(재료)에 딱 맞닿은 변을 A 쪽으로 over 만큼 밀어 넣음
//   (사용자 보고 2026-12-02: 몸체 판 밑면이 바닥판 윗면에 맞닿기만 해서, Blender 가 합친 뒤 빼기(Manifold)에서
//    맞닿은 면을 두 덩어리 경계로 다뤄 뒷면이 삼각형으로 깨졌음. 0.01 mm 만 겹쳐도 정상)
//   변의 바깥(B 밖)이 A 재료면 맞닿은 변 → 그 변의 두 꼭짓점을 바깥 법선(= A 속)으로 이동.
//   밀어 낸 부분은 A 속에 묻히므로 합친 결과의 겉모양은 그대로다.
QList<QPolygonF> pushMergedIntoHost(const QList<QPolygonF> &rings, const QPainterPath &host, double over)
{
    QList<QPolygonF> out;
    const double eps = 0.01;
    for (int r = 0; r < rings.size(); ++r) {
        const QPolygonF &g = rings.at(r);
        const int n = g.size();
        QVector<QPointF> shift(n, QPointF());
        for (int k = 0; k < n; ++k) {
            const QPointF a = g.at(k), b = g.at((k + 1) % n);
            const QPointF d = b - a;
            const double len = std::hypot(d.x(), d.y());
            if (len < 1e-9)
                continue;
            const QPointF nrm(d.y() / len, -d.x() / len);   // 반시계 고리의 바깥 법선
            const QPointF m = (a + b) * 0.5;
            if (host.contains(m + nrm * eps)) {
                shift[k] += nrm * over;
                shift[(k + 1) % n] += nrm * over;
            }
        }
        QPolygonF h;
        for (int k = 0; k < n; ++k)
            h << g.at(k) + shift.at(k);
        out << h;
    }
    return out;
}
} // namespace

namespace {
// ─────────────────────────────────────────────────────────────────────────────
// 모서리 R 이 만나는 곳 (2026-11-30)
//   세로 바깥 R(V) 로 둥글린 모서리 밑에서 안쪽 R(C, 받침–몸체 사이) 두 개가 만나면, 곧은 C 조각은 원래 뾰족한
//   모서리까지 뻗어 둥근 면 밖으로 삐져나오고 둥근 자리는 비어 깨져 보였다.
//   → C 는 V 의 둥근 면이 시작하는 접점에서 멈추고, 그 자리에 C 단면을 V 축 둘레로 90° 돌린 연결 조각을 넣는다.
// ─────────────────────────────────────────────────────────────────────────────
QVector<QPointF> earClip(const QPolygonF &ring);   // 아래(끝 뚜껑)에서 정의

struct Fillet3 {
    QString uuid, host;
    QVector3D B;        // 모서리 선 위 t = 0 점 (도면 X, Y, 깊이 Z)
    QVector3D d;        // 모서리 방향
    QVector3D e1, e2;   // 조각 사분면 방향 (안쪽 = 빈 곳, 바깥 = 재료)
    double r = 0.0, t0 = 0.0, t1 = 0.0;
    bool concave = false;
    bool free = false;                 // 원호–직선 R (살 붙이기): 단면이 사분면 R 이 아님
    double flare = 0.0;                // 세로 R 아래 벽 끝의 바닥 R (PlateView::flareWrapOf), 0 = 없음
    QVector<QVector3D> sec;            // 조각 단면 고리 (모서리 방향 성분 없이 — B 와 같은 평면)
    QVector3D cc, tA, tB;              // R 호 중심·두 접점 (B 와 같은 평면) — 연결 조각 단면을 같은 짜임으로 만들 때
};

bool fillet3Of(const ExtrudeInfo &ei, const QString &uuid, Fillet3 &f)
{
    if (!ei.edgeFillet || ei.filletPath || ei.filletR <= 1e-9 || ei.rings.isEmpty())
        return false;                                   // 둘레 R 은 사분면 모서리가 아님 (연결 조각 없음)
    if (ei.filletChamfer)
        return false;                                   // 모서리 C (모따기): 둥근 연결 조각 없음 (2026-12-07)
    if (ei.filletFree) {
        // 원호–직선 R (살 붙이기, 2026-12-05): 꼭짓점 = 직선과 원이 만나던 각진 점 P, 조각 쪽 = P → R 호 중심 방향
        //   (사용자 보고: 리브 위 하우징과 잇는 원호 R 이 리브의 둥근 세로 모서리 밖으로 삐져나와 Blender 에서 깨져 보였음
        //    — 사분면 R 처럼 세로 R 접점에서 멈추고 연결 조각으로 돌려 잇는다)
        if (ei.cut || ei.filletFront)
            return false;
        const double a = qDegreesToRadians(ei.angleDeg);
        const QPointF n(std::cos(a), std::sin(a)), u(-n.y(), n.x());
        const double ds = ei.filletS - ei.filletP.x(), dz = ei.filletZ - ei.filletP.y();
        if (std::fabs(ds) < 1e-6 || std::fabs(dz) < 1e-6)
            return false;
        f.uuid = uuid;
        f.host = ei.host;
        f.r = ei.filletR;
        f.t0 = ei.x0;
        f.t1 = ei.x1;
        f.concave = true;
        f.free = true;
        f.B = QVector3D(float(ei.a0.x() + u.x() * ei.filletP.x()), float(ei.a0.y() + u.y() * ei.filletP.x()),
                        float(ei.filletP.y()));
        f.d = QVector3D(float(n.x()), float(n.y()), 0.0f);
        const float sgS = ds > 0.0 ? 1.0f : -1.0f, sgZ = dz > 0.0 ? 1.0f : -1.0f;
        f.e1 = QVector3D(float(u.x()) * sgS, float(u.y()) * sgS, 0.0f);
        f.e2 = QVector3D(0.0f, 0.0f, sgZ);
        f.cc = QVector3D(float(ei.a0.x() + u.x() * ei.filletS), float(ei.a0.y() + u.y() * ei.filletS), float(ei.filletZ));
        f.tA = QVector3D(float(ei.a0.x() + u.x() * ei.filletT1.x()), float(ei.a0.y() + u.y() * ei.filletT1.x()),
                         float(ei.filletT1.y()));
        f.tB = QVector3D(float(ei.a0.x() + u.x() * ei.filletT2.x()), float(ei.a0.y() + u.y() * ei.filletT2.x()),
                         float(ei.filletT2.y()));
        const QPolygonF &g = ei.rings.first();
        for (int k = 0; k < g.size(); ++k)
            f.sec << QVector3D(float(ei.a0.x() + u.x() * g.at(k).x()), float(ei.a0.y() + u.y() * g.at(k).x()),
                               float(g.at(k).y()));
        return true;
    }
    f.uuid = uuid;
    f.host = ei.host;
    f.r = ei.filletR;
    f.t0 = ei.x0;
    f.t1 = ei.x1;
    f.concave = !ei.cut;
    if (ei.filletFront) {
        f.B = QVector3D(float(ei.filletS), float(ei.filletZ), 0.0f);
        f.d = QVector3D(0.0f, 0.0f, 1.0f);
        f.e1 = QVector3D(float(ei.filletDs), 0.0f, 0.0f);
        f.e2 = QVector3D(0.0f, float(ei.filletDz), 0.0f);
    } else {
        const double a = qDegreesToRadians(ei.angleDeg);
        const QPointF n(std::cos(a), std::sin(a)), u(-n.y(), n.x());
        f.B = QVector3D(float(ei.a0.x() + u.x() * ei.filletS), float(ei.a0.y() + u.y() * ei.filletS), float(ei.filletZ));
        f.d = QVector3D(float(n.x()), float(n.y()), 0.0f);
        f.e1 = QVector3D(float(u.x() * ei.filletDs), float(u.y() * ei.filletDs), 0.0f);
        f.e2 = QVector3D(0.0f, 0.0f, float(ei.filletDz));
    }
    // 사분면 R: 호 중심 = 꼭짓점 + (e1 + e2)·r, 접점 = 꼭짓점 + e1·r / e2·r
    f.cc = f.B + (f.e1 + f.e2) * float(f.r);
    f.tA = f.B + f.e1 * float(f.r);
    f.tB = f.B + f.e2 * float(f.r);
    // 단면 고리 (도면 (s, Z) → 3D, 모서리 방향 성분 없이)
    const QPolygonF &g = ei.rings.first();
    for (int k = 0; k < g.size(); ++k) {
        if (ei.filletFront) {
            f.sec << QVector3D(float(g.at(k).x()), float(g.at(k).y()), 0.0f);
        } else {
            const double a = qDegreesToRadians(ei.angleDeg);
            const QPointF n(std::cos(a), std::sin(a)), u(-n.y(), n.x());
            f.sec << QVector3D(float(ei.a0.x() + u.x() * g.at(k).x()), float(ei.a0.y() + u.y() * g.at(k).x()),
                               float(g.at(k).y()));
        }
    }
    return true;
}

// 연결 조각: 축 위 점 A, 축 dV, 단면 높이 방향 up, 각 0 = r0 방향 → 90° = r1 방향, 세로 R = rv, 안쪽 R = rc
struct FilletBlend {
    QString host;
    QVector3D A, up, r0, r1;
    double rv = 0.0, rc = 0.0;
    bool cut = false;   // true = 바깥 R(깎기) 테두리를 세로 R 둘레로 돌린 커터 (2026-12-02)
    // 테두리 감김(cut)일 때 세로 R(V)·테두리 R(C) 기록 — 3D 보기 창(커터를 못 뺌)이 같은 판정으로 모양을 만들게
    //   (2026-12-05, 사용자 요청: 도면마다 다르게 나오지 않게 — Blender 와 3D 보기가 같은 규칙)
    QString vUuid, cUuid;
    // 단면이 사분면 R 이 아닌 안쪽 R(원호–직선 R)이 낀 연결 조각: 0° 단면 prof0 → 90° 단면 prof1 로 바뀌며 돎
    //   (ρ = 축에서 거리, h = up 방향 높이). 비어 있으면 rc 사분면 R 단면 (2026-12-05)
    QPolygonF prof0, prof1;
    QVector<QVector3D> tris;    // 비어 있지 않으면 이 메시 그대로 (기운 모서리 R 끝의 연결 조각, 2026-12-25)
};

// 기운 모서리 R 위 끝이 판 고리의 호(하우징과 만나는 R)로 퍼지는 곳 (2026-12-25)
struct LeanTop {
    double wTop = 0.0;      // 호가 끝나는 높이 (모서리 방향)
    double flare = 0.0;     // 빗변에서 바깥으로 가장 많이 퍼진 길이
    QList<QPointF> prof;    // 호: (빗변에서 바깥 거리, 높이) — 빗변 접점 → 하우징 접점
};

// 바깥 R 세 개(서로 수직)가 만나는 꼭짓점: 정육면체 − 구 커터 (꼭짓점 P, 재료 쪽 방향 s = 각 축 ±1)
struct FilletBall {
    QString host;
    QVector3D P;
    QVector3D s;
    double r = 0.0;
};

// 점 p 와 모서리 선(B + d·t) 사이 거리
double lineDist(const QVector3D &p, const QVector3D &b, const QVector3D &d)
{
    const QVector3D v = p - b;
    return (v - d * QVector3D::dotProduct(v, d)).length();
}

// C 조각 범위 줄이기(uuid → t0, t1)와 연결 조각 목록, 바깥 R 세 개 꼭짓점
// 판 묶음(주인 판 + 합친 판 B)의 스케치 고리가 꼭짓점 P 의 깊이에서 그 모서리를 둥글린 반지름 (없으면 0)
//   깊이(Z) 방향 모서리의 R 은 FILLET 기록이 아니라 판 스케치 호일 수 있음 — 뾰족한 꼭짓점 (P.x, P.y) 에서
//   고리까지 거리 = r(√2 − 1) (재료 방향 s 의 대각선 쪽에 있어야 함)
double sketchRoundRadius(MyGraphicsScene *scene, const QString &host, const QVector3D &P, const QVector3D &s)
{
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    QString a = host;
    const QString into = reg->symbolInfo(host).props.value(QStringLiteral("BoolInto")).toString();
    if (!into.isEmpty() && reg->hasSymbol(into))
        a = into;
    QList<ExtrudeInfo> group;
    ExtrudeInfo ea;
    if (ExtrudeFeature::resolve(scene, a, ea) && ea.standalone)
        group << ea;
    const QMap<QString, SymbolInfo> &all = reg->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechExtrude") ||
            it.value().props.value(QStringLiteral("BoolInto")).toString() != a)
            continue;
        ExtrudeInfo bi;
        if (ExtrudeFeature::resolve(scene, it.key(), bi) && bi.standalone && bi.boolRole == ExtrudeInfo::BoolMerged)
            group << bi;
    }
    const QPointF p(P.x(), P.y());
    double best = 1e300;
    QPointF bestQ;
    for (int g = 0; g < group.size(); ++g) {
        const ExtrudeInfo &e = group.at(g);
        if (P.z() < e.x0 - 0.05 || P.z() > e.x1 + 0.05)
            continue;
        if (ExtrudeFeature::ringsPath(e.rings).contains(p))
            return 0.0;                                 // 꼭짓점이 재료 안 — 둥글린 모서리 아님
        for (int r = 0; r < e.rings.size(); ++r) {
            const QPolygonF &g2 = e.rings.at(r);
            for (int k = 0; k < g2.size(); ++k) {
                const QPointF u = g2.at(k), v = g2.at((k + 1) % g2.size());
                const QPointF uv = v - u;
                const double L2 = uv.x() * uv.x() + uv.y() * uv.y();
                const double t = L2 > 1e-18 ? std::max(0.0, std::min(1.0, ((p - u).x() * uv.x() + (p - u).y() * uv.y()) / L2)) : 0.0;
                const QPointF q = u + uv * t;
                const double dd = QLineF(p, q).length();
                if (dd < best) {
                    best = dd;
                    bestQ = q;
                }
            }
        }
    }
    if (best > 1e299 || best < 0.02)
        return 0.0;
    // 가장 가까운 점이 재료 쪽 대각선 방향인가 (두 성분 크기 비슷, 부호 = s)
    const QPointF dq = bestQ - p;
    if (dq.x() * s.x() <= 0.0 || dq.y() * s.y() <= 0.0)
        return 0.0;
    const double ax = std::fabs(dq.x()), ay = std::fabs(dq.y());
    if (std::fabs(ax - ay) > 0.2 * std::max(ax, ay))
        return 0.0;
    return best / (std::sqrt(2.0) - 1.0);
}

// 기운 모서리 R(L) 위 끝에서 판 고리가 호를 그리며 바깥으로 퍼지나 → 그 호의 모양
bool leanTopOf(MyGraphicsScene *scene, const ExtrudeInfo &L, LeanTop &out)
{
    if (std::fabs(L.leanZ) > 1e-6)
        return false;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    QString a = L.host;
    const QString into = reg->symbolInfo(a).props.value(QStringLiteral("BoolInto")).toString();
    if (!into.isEmpty() && reg->hasSymbol(into))
        a = into;
    QList<ExtrudeInfo> group;
    ExtrudeInfo ea;
    if (ExtrudeFeature::resolve(scene, a, ea) && ea.standalone)
        group << ea;
    const QMap<QString, SymbolInfo> &all = reg->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechExtrude") ||
            it.value().props.value(QStringLiteral("BoolInto")).toString() != a)
            continue;
        ExtrudeInfo bi;
        if (ExtrudeFeature::resolve(scene, it.key(), bi) && bi.standalone && bi.boolRole == ExtrudeInfo::BoolMerged)
            group << bi;
    }
    const double ang = qDegreesToRadians(L.angleDeg);
    const QPointF n(std::cos(ang), std::sin(ang)), u(-n.y(), n.x());
    for (int i = 0; i < group.size(); ++i) {
        const ExtrudeInfo &e = group.at(i);
        if (std::fabs(L.filletZ - (L.filletDz < 0 ? e.x1 : e.x0)) > 0.02)
            continue;                                   // 이 판의 앞·뒤 면 모서리가 아님
        for (int r = 0; r < e.rings.size(); ++r) {
            QPolygonF g;                                // (빗변에서 바깥 거리, 높이)
            for (int k = 0; k < e.rings.at(r).size(); ++k) {
                const QPointF p = e.rings.at(r).at(k) - L.a0;
                const double s = p.x() * u.x() + p.y() * u.y(), w = p.x() * n.x() + p.y() * n.y();
                const QPointF q(-L.filletDs * (s - L.filletS - L.leanS * (w - L.x0)), w);
                if (g.isEmpty() || QLineF(g.last(), q).length() > 1e-6)
                    g << q;
            }
            while (g.size() > 1 && QLineF(g.first(), g.last()).length() <= 1e-6)
                g.removeLast();
            const int nv = g.size();
            for (int k = 0; k < nv && nv >= 4; ++k) {
                if (std::fabs(g.at(k).x()) > 0.03 || std::fabs(g.at(k).y() - L.x1) > 0.03)
                    continue;
                for (int dir = -1; dir <= 1; dir += 2) {
                    const QPointF b = g.at((k - dir + nv) % nv);
                    if (std::fabs(b.x()) > 0.03 || b.y() > L.x1 - 0.5)
                        continue;                       // 아래쪽 이웃이 빗변 위에 있어야 함
                    // 실제 방향으로 완만하게(35° 미만) 꺾이며 올라가는 동안 따라감
                    const double k1 = -L.filletDs * L.leanS;    // 바깥 거리 → 실제 가로 자리 보정
                    QPointF prev = g.at(k) - b;
                    prev.rx() += k1 * prev.y();
                    prev /= std::hypot(prev.x(), prev.y());
                    LeanTop t;
                    t.prof << g.at(k);
                    for (int q = 1; q < nv; ++q) {
                        QPointF d = g.at((k + dir * q + 2 * nv) % nv) - t.prof.last();
                        d.rx() += k1 * d.y();
                        d /= std::hypot(d.x(), d.y());
                        if (d.y() <= 1e-3 || d.x() * prev.x() + d.y() * prev.y() < std::cos(qDegreesToRadians(35.0)))
                            break;
                        t.prof << g.at((k + dir * q + 2 * nv) % nv);
                        t.flare = std::max(t.flare, t.prof.last().x());
                        prev = d;
                    }
                    if (t.prof.size() < 4 || t.flare < 0.05 || t.prof.last().x() < t.flare - 1e-6)
                        continue;
                    t.wTop = t.prof.last().y();
                    out = t;
                    return true;
                }
            }
        }
    }
    return false;
}

// 꺾은선을 길이로 m 등분 (점 m + 1 개)
QList<QPointF> resampleOpen(const QList<QPointF> &p, int m)
{
    double total = 0.0;
    for (int i = 0; i + 1 < p.size(); ++i)
        total += QLineF(p.at(i), p.at(i + 1)).length();
    QList<QPointF> out;
    int i = 0;
    double done = 0.0;
    for (int k = 0; k <= m; ++k) {
        const double want = total * k / m;
        double L = QLineF(p.at(i), p.at(i + 1)).length();
        while (i + 2 < p.size() && done + L < want) {
            done += L;
            ++i;
            L = QLineF(p.at(i), p.at(i + 1)).length();
        }
        out << p.at(i) + (p.at(i + 1) - p.at(i)) * (L > 1e-12 ? std::min(1.0, (want - done) / L) : 0.0);
    }
    return out;
}

// 기운 모서리 R 을 따라 도는 연결 조각 (닫힌 입체).
//   side / end = 옆면·끝면 안쪽 R 의 모양 (면에서 바깥 거리, 높이), 같은 점 수, 면 접점 → 상대 면(받침·하우징) 접점
//   sFlat = 옆면 R 조각이 멈춘 자리(모서리 기준 가로 위치 s), dirW = 상대 면 쪽(위 +1 / 아래 −1), embed = 상대 면 속으로
//   alongZ = 옆면이 X 쪽(깊이 방향으로 뻗은 리브)이라 옆면 R 이 Z 를 따라 뻗음 → s 와 z 의 역할을 바꿈, sFlat 은 z (2026-12-25)
//   바깥 거리는 sinθ, 높이는 sin²θ 로 바뀜 — 끝면 쪽이 0 이면 받침 모서리 밖으로 나가지 않으면서 서서히 사라짐
QVector<QVector3D> leanBlendTris(const ExtrudeInfo &L, const QList<QPointF> &side, const QList<QPointF> &end, double sFlat,
                                 double dirW, double embed, bool alongZ = false)
{
    QVector<QVector3D> tris;
    const double ang = qDegreesToRadians(L.angleDeg);
    const QPointF n(std::cos(ang), std::sin(ang)), u(-n.y(), n.x());
    const double rs = L.filletR * std::sqrt(1.0 + L.leanS * L.leanS), rz = L.filletR * std::sqrt(1.0 + L.leanZ * L.leanZ);
    const double ov = 0.05;
    const int steps = 16;                               // 커터(leanRing)와 같은 나눔 — 면이 어긋나지 않게
    const int m = side.size();
    QList<QVector<QVector3D>> st;
    for (int q = -1; q <= steps; ++q) {
        const double t = (M_PI / 2.0) * double(std::max(0, q)) / steps;
        const double sn = std::sin(t), cs = std::cos(t);
        QList<QPointF> sec;                             // (바깥 거리, 높이) 닫힌 단면
        for (int k = 0; k < m; ++k)
            sec << QPointF(side.at(k).x() * (1.0 - sn) + end.at(k).x() * sn,
                           side.at(k).y() * (1.0 - sn * sn) + end.at(k).y() * sn * sn);
        const double hj = sec.last().y() + dirW * embed, h0 = sec.first().y();
        sec << QPointF(sec.last().x(), hj) << QPointF(-ov, hj) << QPointF(-ov, h0);
        QVector<QVector3D> ring;
        for (int k = 0; k < sec.size(); ++k) {
            const double o = sec.at(k).x(), w = sec.at(k).y();
            const double edge = L.filletS + L.leanS * (w - L.x0);
            double sx = q < 0 ? sFlat : edge + L.filletDs * (rs - (rs + o) * sn);
            double z = L.filletZ + L.leanZ * (w - L.x0) + L.filletDz * (rz - (rz + o) * cs);
            if (alongZ) {
                sx = edge + L.filletDs * (rs - (rs + o) * cs);
                z = q < 0 ? sFlat : L.filletZ + L.leanZ * (w - L.x0) + L.filletDz * (rz - (rz + o) * sn);
            }
            const QPointF xy = L.a0 + u * sx + n * w;
            ring << QVector3D(float(xy.x()), float(xy.y()), float(z));
        }
        st << ring;
    }
    const int c = st.first().size();
    for (int i = 0; i + 1 < st.size(); ++i)
        for (int k = 0; k < c; ++k) {
            const int k2 = (k + 1) % c;
            tris << st.at(i).at(k) << st.at(i + 1).at(k) << st.at(i + 1).at(k2);
            tris << st.at(i).at(k) << st.at(i + 1).at(k2) << st.at(i).at(k2);
        }
    // 뚜껑: 안쪽 위 꼭짓점(−ov, hj)에서 부채꼴 — 오목한 호 단면이라 이 꼭짓점에서 모두 보임
    const int fan = m + 1;
    for (int k = 1; k + 1 < c; ++k) {
        const int a = (fan + k) % c, b = (fan + k + 1) % c;
        tris << st.first().at(fan) << st.first().at(a) << st.first().at(b);
        tris << st.last().at(fan) << st.last().at(b) << st.last().at(a);
    }
    double vol = 0.0;
    const QVector3D o = tris.first();
    for (int i = 0; i + 2 < tris.size(); i += 3)
        vol += QVector3D::dotProduct(tris.at(i) - o, QVector3D::crossProduct(tris.at(i + 1) - o, tris.at(i + 2) - o));
    if (vol < 0.0)
        for (int i = 0; i + 2 < tris.size(); i += 3)
            std::swap(tris[i + 1], tris[i + 2]);
    return tris;
}

// 같은 R 의 안쪽 R 세 개가 만나는 구석을 공 모양으로 메우는 조각 (2026-12-25)
//   P = 각진 구석, s = 빈 곳 쪽 부호(축마다 ±1). 모양 = [−ov, r]³ 정육면체 − 중심 (r, r, r) 반지름 r 공
//   세 R 을 겹치기만 하면 구석에 각진 틈이 남았음 (공을 굴린 모양보다 살이 모자람)
QVector<QVector3D> concaveBallTris(const QVector3D &P, const QVector3D &s, double r)
{
    const double ov = 0.05;
    const int n = 24;
    QVector<QVector3D> tris;
    // 공 면: 세 접점 (0,r,r)·(r,0,r)·(r,r,0) 을 잇는 1/8 공. 위도 줄마다 점 — 가장자리는 R 단면 호와 같음
    QVector<QVector<QVector3D>> g;                      // g[i][j]: 극(z 축 접점)에서 i 줄
    for (int i = 0; i <= n; ++i) {
        QVector<QVector3D> row;
        const double th = (M_PI / 2.0) * i / n;
        for (int j = 0; j <= n; ++j) {
            const double ph = (M_PI / 2.0) * j / n;
            // (아래 단면 호와 끝점이 같은 식이라 이음매가 맞음)
            row << QVector3D(float(r - r * std::sin(th) * std::cos(ph)), float(r - r * std::sin(th) * std::sin(ph)),
                             float(r - r * std::cos(th)));
        }
        g << row;
    }
    for (int i = 0; i < n; ++i)
        for (int j = 0; j < n; ++j) {
            if (i > 0)
                tris << g.at(i).at(j) << g.at(i + 1).at(j) << g.at(i).at(j + 1);   // 바깥 = 공 중심 쪽
            tris << g.at(i + 1).at(j) << g.at(i + 1).at(j + 1) << g.at(i).at(j + 1);
        }
    // 축 k = r 인 면 (R 단면): 구석에서 부채꼴, 축 k = −ov 인 면: 사각 (재료 속)
    for (int k = 0; k < 3; ++k) {
        QList<QPointF> sec;
        sec << QPointF(-ov, -ov) << QPointF(r, -ov);
        for (int j = 0; j <= n; ++j) {
            const double a = (M_PI / 2.0) * j / n;
            sec << QPointF(r - r * std::sin(a), r - r * std::cos(a));
        }
        sec << QPointF(-ov, r);
        for (int side = 0; side < 2; ++side) {
            QList<QPointF> poly = sec;
            if (side == 1)
                poly = QList<QPointF>{QPointF(-ov, -ov), QPointF(r, -ov), QPointF(r, r), QPointF(-ov, r)};
            const float at = float(side == 0 ? r : -ov);
            QVector<QVector3D> v;
            for (int q = 0; q < poly.size(); ++q) {
                const float a = float(poly.at(q).x()), b = float(poly.at(q).y());
                v << (k == 0 ? QVector3D(at, a, b) : k == 1 ? QVector3D(b, at, a) : QVector3D(a, b, at));
            }
            for (int q = 1; q + 1 < v.size(); ++q) {
                if (side == 0)
                    tris << v.at(0) << v.at(q) << v.at(q + 1);
                else
                    tris << v.at(0) << v.at(q + 1) << v.at(q);
            }
        }
    }
    // 부호가 뒤집힌 축이 홀수 개면 면 방향도 뒤집음
    const bool flip = s.x() * s.y() * s.z() < 0.0f;
    for (int i = 0; i < tris.size(); ++i)
        tris[i] = P + QVector3D(tris.at(i).x() * s.x(), tris.at(i).y() * s.y(), tris.at(i).z() * s.z());
    for (int i = 0; flip && i + 2 < tris.size(); i += 3)
        std::swap(tris[i + 1], tris[i + 2]);
    return tris;
}

// 서로 수직인 안쪽 R 세 개(같은 R)가 한 점에서 만나는 구석 → 공 모양 메움 조각
void concaveCornerBalls(const QList<Fillet3> &fs, QList<FilletBlend> &blends)
{
    QList<int> by[3];                                   // 모서리 방향이 X·Y·Z 인 안쪽 R
    for (int i = 0; i < fs.size(); ++i) {
        if (!fs.at(i).concave || fs.at(i).free)
            continue;
        for (int k = 0; k < 3; ++k)
            if (std::fabs(fs.at(i).d[k]) > 0.9999f)
                by[k] << i;
    }
    for (int a = 0; a < by[0].size(); ++a)
        for (int b = 0; b < by[1].size(); ++b)
            for (int c = 0; c < by[2].size(); ++c) {
                const Fillet3 *f[3] = {&fs.at(by[0].at(a)), &fs.at(by[1].at(b)), &fs.at(by[2].at(c))};
                if (f[0]->host != f[1]->host || f[0]->host != f[2]->host || std::fabs(f[0]->r - f[1]->r) > 1e-3 ||
                    std::fabs(f[0]->r - f[2]->r) > 1e-3)
                    continue;
                const QVector3D P(f[1]->B.x(), f[0]->B.y(), f[0]->B.z());
                bool ok = lineDist(P, f[0]->B, f[0]->d) < 0.02 && lineDist(P, f[1]->B, f[1]->d) < 0.02 &&
                          lineDist(P, f[2]->B, f[2]->d) < 0.02;
                if (!ok)
                    continue;
                // 빈 곳 쪽 부호 — 세 R 의 조각 방향이 서로 맞아야 한 구석
                const QVector3D q[3] = {f[0]->e1 + f[0]->e2, f[1]->e1 + f[1]->e2, f[2]->e1 + f[2]->e2};
                const QVector3D s(q[1].x(), q[0].y(), q[0].z());
                ok = std::fabs(q[2].x() - s.x()) < 1e-3 && std::fabs(q[2].y() - s.y()) < 1e-3 &&
                     std::fabs(q[1].z() - s.z()) < 1e-3;
                // 세 R 이 모두 구석에서 빈 곳 쪽으로 R 거리 지점까지 뻗어 있어야 함
                //   구석 쪽 끝은 R 안에서 시작해도 됨 (먼저 넣은 바닥 R 만큼 떨어진 자리에서 시작하는 세로 R)
                for (int k = 0; k < 3 && ok; ++k) {
                    const double t0 = QVector3D::dotProduct(P - f[k]->B, f[k]->d);
                    const double t1 = t0 + f[k]->r * s[k] * f[k]->d[k];
                    const double near = t1 > t0 ? f[k]->t0 - t0 : t0 - f[k]->t1;   // 구석에서 R 시작까지
                    ok = near < f[k]->r && t1 > f[k]->t0 - 0.2 && t1 < f[k]->t1 + 0.2;
                }
                if (!ok)
                    continue;
                FilletBlend bl;
                bl.host = f[0]->host;
                bl.tris = concaveBallTris(P, s, f[0]->r);
                blends << bl;
            }
}

void filletCorners(MyGraphicsScene *scene, QHash<QString, QPair<double, double>> &ranges, QList<FilletBlend> &blends,
                   QList<FilletBall> &balls, QHash<QString, LeanTop> &leanTops)
{
    QList<Fillet3> fs;
    // 안쪽 R 연결 조각 후보 (같은 꼭짓점에서 만나는 두 안쪽 R 을 하나로 묶으려고 모아 둠)
    struct BlendCand {
        QString key;        // 세로 R + 높이
        FilletBlend b;
        QPolygonF prof;     // 이 안쪽 R 의 단면 (ρ, h) — h 는 이 R 꼭짓점 높이 기준
        double hOff = 0.0;  // 이 R 꼭짓점 높이 (up 방향, V.B 기준) — 두 단면을 한 축 높이로 맞출 때
        bool free = false;
    };
    QList<BlendCand> cands;
    const QMap<QString, SymbolInfo> &syms = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = syms.constBegin(); it != syms.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechExtrude") || !it.value().props.value(QStringLiteral("EdgeFillet")).toBool())
            continue;
        ExtrudeInfo ei;
        Fillet3 f;
        if (ExtrudeFeature::resolve(scene, it.key(), ei) && fillet3Of(ei, it.key(), f))
            fs << f;
        // 벽 끝 바닥 R(판 고리의 호)과 이어지는 세로 R (2026-12-24): 받침 윗면까지 내려온 것으로 보고 옆면 바닥 R 을 돌려 잇는다
        PlateView::FlareWrap fw;
        if (!fs.isEmpty() && fs.last().uuid == it.key() && PlateView::flareWrapOf(scene, ei, fw)) {
            fs.last().t0 = fw.base;
            fs.last().flare = fw.flare;
        }
    }
    // 옆면 바닥 안쪽 R 이 기운 모서리 R 에서 끝나는 곳 (2026-12-24): 둥근 면이 시작되는 접점에서 멈춤
    //   (모서리 끝까지 뻗으면 둥글게 깎인 자리에 얇은 지느러미처럼 남았음 — Blender·3D 보기 모두)
    for (QMap<QString, SymbolInfo>::const_iterator it = syms.constBegin(); it != syms.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechExtrude") || !it.value().props.value(QStringLiteral("FilletLean")).toBool())
            continue;
        ExtrudeInfo L;
        if (!ExtrudeFeature::resolve(scene, it.key(), L) || !L.filletLean)
            continue;
        const double la = qDegreesToRadians(L.angleDeg);
        const QVector3D ln(float(std::cos(la)), float(std::sin(la)), 0.0f), lu(-ln.y(), ln.x(), 0.0f);
        const QVector3D org(float(L.a0.x()), float(L.a0.y()), 0.0f);
        const double rs = L.filletR * std::sqrt(1.0 + L.leanS * L.leanS);
        LeanTop top;
        const bool hasTop = leanTopOf(scene, L, top);
        for (int c = 0; c < fs.size(); ++c) {
            const Fillet3 &C = fs.at(c);
            // 옆면 R 이 뻗는 방향: 벽(웹)은 뷰 가로, 깊이로 뻗은 리브는 Z (정면도에서 넣은 발치 R, 2026-12-25)
            const bool alongZ = std::fabs(C.d.z()) > 0.999f;
            if (!C.concave || C.host != L.host || (!alongZ && std::fabs(QVector3D::dotProduct(C.d, lu)) < 0.999))
                continue;
            // 옆으로 = 벽 옆면에서 바깥, 다른 쪽 = 위(아래 끝, 받침) 또는 아래(위 끝, 하우징)
            const QVector3D out = alongZ ? lu * float(-L.filletDs) : QVector3D(0.0f, 0.0f, float(-L.filletDz));
            QVector3D up;
            if ((C.e2 - out).length() < 1e-3)
                up = C.e1;
            else if ((C.e1 - out).length() < 1e-3)
                up = C.e2;
            else
                continue;
            const bool atTop = (up + ln).length() < 1e-3;
            if (!atTop && (up - ln).length() >= 1e-3)
                continue;
            if (atTop && (!hasTop || alongZ))
                continue;
            const double h = QVector3D::dotProduct(C.B - org, ln);
            if (atTop ? (h < L.x1 - 0.2 || h > top.wTop + C.r) : (h < L.x0 - 0.2 || h > L.x1))
                continue;
            const double edgeS = L.filletS + L.leanS * (h - L.x0), edgeZ = L.filletZ + L.leanZ * (h - L.x0);
            if (std::fabs(alongZ ? QVector3D::dotProduct(C.B - org, lu) - edgeS : C.B.z() - edgeZ) > 0.05)
                continue;
            // 옆면 R 의 모양 (면에서 바깥 거리, 높이): 옆면 접점 → 받침·하우징 접점
            QPointF pc(QVector3D::dotProduct(C.cc - C.B, out), h + QVector3D::dotProduct(C.cc - C.B, ln));
            QPointF pa(QVector3D::dotProduct(C.tA - C.B, out), h + QVector3D::dotProduct(C.tA - C.B, ln));
            QPointF pb(QVector3D::dotProduct(C.tB - C.B, out), h + QVector3D::dotProduct(C.tB - C.B, ln));
            if (std::fabs(pb.x()) < std::fabs(pa.x()))
                std::swap(pa, pb);
            const double a0 = std::atan2(pa.y() - pc.y(), pa.x() - pc.x());
            double sw = std::atan2(pb.y() - pc.y(), pb.x() - pc.x()) - a0;
            while (sw > M_PI)
                sw -= 2.0 * M_PI;
            while (sw <= -M_PI)
                sw += 2.0 * M_PI;
            const double rr = QLineF(pc, pa).length();
            const int m = 24;
            QList<QPointF> side, end;
            for (int k = 0; k <= m; ++k)
                side << QPointF(pc.x() + rr * std::cos(a0 + sw * k / m), pc.y() + rr * std::sin(a0 + sw * k / m));
            if (atTop) {
                end = resampleOpen(top.prof, m);
            } else {
                for (int k = 0; k <= m; ++k)
                    end << QPointF(0.0, side.at(k).y());    // 끝면에는 R 이 없음 — 모서리를 돌며 사라짐
            }
            // 옆면 R 은 둥근 면이 시작되는 접점(R 높이 범위에서 가장 안쪽)에서 멈춤
            const double gd = alongZ ? C.d.z() : QVector3D::dotProduct(C.d, lu);
            const double base = QVector3D::dotProduct(org - C.B, C.d);
            const double edge = alongZ ? edgeZ : edgeS;
            const double lean = alongZ ? L.leanZ : L.leanS, first = alongZ ? L.filletZ : L.filletS;
            const int inward = alongZ ? L.filletDz : L.filletDs;                  // 모서리 → 재료 쪽
            const double rin = alongZ ? L.filletR * std::sqrt(1.0 + L.leanZ * L.leanZ) : rs;
            const double embed = atTop ? 0.2 : 0.05;
            const double e0 = first + lean * (pa.y() - L.x0) + inward * rin;
            const double e1 = first + lean * (pb.y() + (atTop ? embed : -embed) - L.x0) + inward * rin;
            const double tan = inward > 0 ? std::max(e0, e1) : std::min(e0, e1);
            const double ts = base + edge * gd, tn = base + tan * gd;
            const double tol = 0.3 + (atTop ? top.flare : 0.0);
            const bool atHi = std::fabs(ts - C.t1) < tol, atLo = !atHi && std::fabs(ts - C.t0) < tol;
            if (!atHi && !atLo)
                continue;
            QPair<double, double> rg = ranges.contains(C.uuid) ? ranges.value(C.uuid) : qMakePair(C.t0, C.t1);
            if (atHi)
                rg.second = std::min(rg.second, tn);
            else
                rg.first = std::max(rg.first, tn);
            ranges.insert(C.uuid, rg);
            FilletBlend b;
            b.host = C.host;
            b.tris = leanBlendTris(L, side, end, tan + inward * 0.05, atTop ? 1.0 : -1.0, embed, alongZ);
            blends << b;
            if (atTop)
                leanTops.insert(it.key(), top);         // 커터를 위로 늘리고 각진 토막을 깎음
        }
    }
    concaveCornerBalls(fs, blends);                     // 안쪽 R 세 개가 만나는 구석 (리브·웹·바닥)
    for (int v = 0; v < fs.size(); ++v) {
        const Fillet3 &V = fs.at(v);
        if (V.concave)
            continue;
        for (int c = 0; c < fs.size(); ++c) {
            const Fillet3 &C = fs.at(c);
            if (!C.concave || C.host != V.host || std::fabs(QVector3D::dotProduct(C.d, V.d)) > 1e-4)
                continue;
            // C 단면의 위 방향이 V 축과 나란해야 함 (받침 위 안쪽 R ↔ 세로 모서리 R)
            QVector3D up, out;
            if (std::fabs(QVector3D::dotProduct(C.e1, V.d)) > 0.999) {
                up = C.e1;
                out = C.e2;
            } else if (std::fabs(QVector3D::dotProduct(C.e2, V.d)) > 0.999) {
                up = C.e2;
                out = C.e1;
            } else {
                continue;
            }
            // C 가 놓인 면 = V 의 한 면 (바깥 법선 = −f), C 는 다른 재료 방향 g 를 따라 뻗음
            QVector3D f, g;
            if ((out + V.e1).length() < 1e-4) {
                f = V.e1;
                g = V.e2;
            } else if ((out + V.e2).length() < 1e-4) {
                f = V.e2;
                g = V.e1;
            } else {
                continue;
            }
            if (std::fabs(QVector3D::dotProduct(C.B - V.B, f)) > 1e-2 || std::fabs(QVector3D::dotProduct(C.d, g)) < 0.999)
                continue;
            // C 높이가 V 범위 안 (보통 V 아래 끝 = 받침 윗면). 원호–직선 R 은 꼭짓점이 곡면 위라 R 만큼 벗어날 수 있음
            const double h = QVector3D::dotProduct(C.B - V.B, V.d);
            const double hTol = C.free ? C.r + 0.2 : 0.2;
            if (h < V.t0 - hTol || h > V.t1 + hTol)
                continue;
            // C 의 끝이 V 모서리에 닿나
            const double ts = QVector3D::dotProduct(V.B - C.B, C.d);
            const double endTol = 0.2 + V.flare;        // 벽 끝 바닥 R 과 엇갈려 모서리를 조금 지나 뻗은 것까지
            const bool atHi = std::fabs(ts - C.t1) < endTol, atLo = !atHi && std::fabs(ts - C.t0) < endTol;
            if (!atHi && !atLo)
                continue;
            // 접점(모서리에서 g 쪽으로 V.r)까지 — 연결 조각과 0.05 겹치게
            const double gd = QVector3D::dotProduct(g, C.d);
            const double tn = ts + (V.r - 0.05) * gd;
            QPair<double, double> rg = ranges.contains(C.uuid) ? ranges.value(C.uuid) : qMakePair(C.t0, C.t1);
            if (atHi)
                rg.second = std::min(rg.second, tn);
            else
                rg.first = std::max(rg.first, tn);
            ranges.insert(C.uuid, rg);
            FilletBlend b;
            b.host = C.host;
            b.A = V.B + (V.e1 + V.e2) * float(V.r) + V.d * float(h);
            b.up = up;
            b.r0 = -f;
            b.r1 = -g;
            b.rv = V.r;
            b.rc = C.r;
            // C 의 단면 (ρ = 축에서 거리 = V.r + 면에서 바깥으로 거리, h = up 방향 높이)
            BlendCand bc;
            // 같은 세로 R 의 같은 끝(위/아래)에서 만나는 것끼리 (원호–직선 R 꼭짓점 높이는 조금 다름)
            bc.key = V.uuid + (std::fabs(h - V.t1) < std::fabs(h - V.t0) ? QStringLiteral("|hi") : QStringLiteral("|lo"));
            bc.hOff = QVector3D::dotProduct(C.B - V.B, up);
            bc.b = b;
            bc.free = C.free;
            // 단면 짜임 (두 단면이 점마다 대응하게 같은 순서·같은 점 수):
            //   재료 속 꼭짓점 → 면(ρ = V.r) 위 접점 → R 호 → 다른 면 접점 → 그 면 속으로 조금
            {
                const float ov = 0.05f;
                const QVector3D nf = -f;
                QPointF pc(QVector3D::dotProduct(C.cc - C.B, nf), QVector3D::dotProduct(C.cc - C.B, up));
                QPointF pa(QVector3D::dotProduct(C.tA - C.B, nf), QVector3D::dotProduct(C.tA - C.B, up));
                QPointF pb(QVector3D::dotProduct(C.tB - C.B, nf), QVector3D::dotProduct(C.tB - C.B, up));
                if (std::fabs(pb.x()) < std::fabs(pa.x()))
                    std::swap(pa, pb);                  // pa = 면(ρ 쪽 a = 0) 위 접점, pb = 다른 면 접점
                double a0 = std::atan2(pa.y() - pc.y(), pa.x() - pc.x());
                double a1 = std::atan2(pb.y() - pc.y(), pb.x() - pc.x());
                double sw = a1 - a0;
                while (sw > M_PI)
                    sw -= 2.0 * M_PI;
                while (sw <= -M_PI)
                    sw += 2.0 * M_PI;
                const double rr = QLineF(pc, pa).length();
                QPolygonF pr;
                pr << QPointF(-ov, -ov) << QPointF(-ov, pa.y());
                const int m = 24;
                for (int k = 0; k <= m; ++k) {
                    const double t = a0 + sw * double(k) / m;
                    pr << QPointF(pc.x() + rr * std::cos(t), pc.y() + rr * std::sin(t));
                }
                pr << QPointF(pb.x(), pb.y() - ov);
                for (int k = 0; k < pr.size(); ++k)
                    bc.prof << QPointF(V.r + pr.at(k).x(), pr.at(k).y());
            }
            cands << bc;
        }
    }
    // 같은 세로 R 모서리에서 만나는 두 안쪽 R → 연결 조각 하나 (원호–직선 R 이 끼면 두 단면 사이를 바꿔 가며 돎)
    //   사분면 R 끼리는 예전 그대로 (각자 조각 — 같은 모양이라 겹쳐도 같음)
    {
        QSet<int> used;
        for (int i = 0; i < cands.size(); ++i) {
            if (used.contains(i))
                continue;
            used.insert(i);
            int j = -1;
            for (int k = i + 1; k < cands.size() && j < 0; ++k)
                if (!used.contains(k) && cands.at(k).key == cands.at(i).key)
                    j = k;
            const bool anyFree = cands.at(i).free || (j >= 0 && cands.at(j).free);
            if (!anyFree) {
                blends << cands.at(i).b;
                if (j >= 0) {
                    used.insert(j);
                    blends << cands.at(j).b;
                }
                continue;
            }
            int bi = i, bj = j;
            if (j >= 0) {
                used.insert(j);
                // 기준(0° 쪽) = 90° 방향(r1)이 상대의 0° 방향(r0)인 쪽
                if ((cands.at(j).b.r0 - cands.at(i).b.r1).length() >= 1e-3) {
                    bi = j;
                    bj = i;
                }
            }
            FilletBlend b = cands.at(bi).b;
            b.prof0 = cands.at(bi).prof;
            b.prof1 = b.prof0;
            if (bj >= 0) {
                // 상대 단면을 기준 축 높이로 옮김
                const double dh = cands.at(bj).hOff - cands.at(bi).hOff;
                QPolygonF p1 = cands.at(bj).prof;
                for (int k = 0; k < p1.size(); ++k)
                    p1[k].ry() += dh;
                b.prof1 = p1;
            }
            blends << b;
        }
    }
    // 세로 바깥 R(V) 위 끝에서 테두리 바깥 R(C, 깎기)이 만나는 곳 (사용자 요청 2026-12-02: 받침대 평면 모서리 R10 +
    //   윗면 테두리 R3 — 테두리 R3 이 R10 모서리를 따라 돌아가지 않고 모서리 위가 각진 채 남았음)
    //   → C 의 깎기 단면을 V 축 둘레로 90° 돌린 고리 모양 커터를 더한다. 곧은 C 커터는 그대로 둔다
    //     (모서리 구간에서 곧은 원통 커터는 고리 커터보다 덜 깎으므로 지나치게 깎이지 않음)
    //   조건: 반대쪽 면의 테두리도 같은 R (FILLET 기록 또는 판 스케치의 둥근 호), C 가 V 보다 작음 (같으면 구 모서리 처리)
    {
        QSet<QString> rimDone;
        for (int v = 0; v < fs.size(); ++v) {
            const Fillet3 &V = fs.at(v);
            if (V.concave)
                continue;
            for (int c = 0; c < fs.size(); ++c) {
                const Fillet3 &C = fs.at(c);
                if (c == v || C.concave || C.host != V.host || std::fabs(QVector3D::dotProduct(C.d, V.d)) > 1e-4)
                    continue;
                if (C.r >= V.r - 1e-6)
                    continue;
                // C 단면에서 V 축과 나란한 방향(cu = 재료 쪽) / 면 방향(cf = 재료 쪽)
                QVector3D cu, cf;
                if (std::fabs(QVector3D::dotProduct(C.e1, V.d)) > 0.999) {
                    cu = C.e1;
                    cf = C.e2;
                } else if (std::fabs(QVector3D::dotProduct(C.e2, V.d)) > 0.999) {
                    cu = C.e2;
                    cf = C.e1;
                } else {
                    continue;
                }
                // C 가 놓인 면 = V 의 한 면: cf 가 V 의 재료 방향 하나(f)와 같고, C 는 다른 방향(g)을 따라 뻗음
                QVector3D f, g;
                if ((cf - V.e1).length() < 1e-4) {
                    f = V.e1;
                    g = V.e2;
                } else if ((cf - V.e2).length() < 1e-4) {
                    f = V.e2;
                    g = V.e1;
                } else {
                    continue;
                }
                if (std::fabs(QVector3D::dotProduct(C.B - V.B, f)) > 1e-2 || std::fabs(QVector3D::dotProduct(C.d, g)) < 0.999)
                    continue;
                // C 높이가 V 의 끝 (윗면)
                const double h = QVector3D::dotProduct(C.B - V.B, V.d);
                if (std::fabs(h - V.t0) > 0.2 && std::fabs(h - V.t1) > 0.2)
                    continue;
                // C 의 끝이 V 모서리 근처 (깎는 구간은 조금 늘어났을 수 있음)
                const double ts = QVector3D::dotProduct(V.B - C.B, C.d);
                if (std::fabs(ts - C.t1) > 1.5 && std::fabs(ts - C.t0) > 1.5)
                    continue;
                // 뾰족한 꼭짓점 P 와 재료 방향 부호
                const QVector3D P = V.B + V.d * float(h);
                QVector3D sv = V.e1 + V.e2 + cu;
                sv = QVector3D(sv.x() > 0.0f ? 1.0f : (sv.x() < 0.0f ? -1.0f : 0.0f),
                               sv.y() > 0.0f ? 1.0f : (sv.y() < 0.0f ? -1.0f : 0.0f),
                               sv.z() > 0.0f ? 1.0f : (sv.z() < 0.0f ? -1.0f : 0.0f));
                // 반대쪽 면(바깥 법선 −g)의 테두리 R: f 방향으로 뻗는 바깥 R 기록, 없으면 깊이 방향이면 판 스케치 호
                double r2 = 0.0;
                for (int k = 0; k < fs.size() && r2 <= 0.0; ++k) {
                    const Fillet3 &D = fs.at(k);
                    if (k == v || k == c || D.concave || D.host != V.host ||
                        std::fabs(std::fabs(QVector3D::dotProduct(D.d, f)) - 1.0) > 1e-4)
                        continue;
                    if (lineDist(P, D.B, D.d) > 0.05)
                        continue;
                    const double t = QVector3D::dotProduct(P - D.B, D.d);
                    if (std::fabs(t - D.t0) <= 1.5 || std::fabs(t - D.t1) <= 1.5)
                        r2 = D.r;
                }
                if (r2 <= 0.0 && std::fabs(std::fabs(f.z()) - 1.0) < 1e-4)
                    r2 = sketchRoundRadius(scene, V.host, P, sv);
                if (std::fabs(r2 - C.r) > 0.02)
                    continue;                           // 반대쪽 테두리가 같은 R 이 아님 — 돌려 잇지 않음
                const QString key = QStringLiteral("%1|%2|%3|%4").arg(V.host).arg(P.x(), 0, 'f', 3).arg(P.y(), 0, 'f', 3)
                                        .arg(P.z(), 0, 'f', 3);
                if (rimDone.contains(key))
                    continue;
                rimDone.insert(key);
                FilletBlend b;
                b.host = V.host;
                b.A = V.B + (V.e1 + V.e2) * float(V.r) + V.d * float(h);   // V 호 중심 (윗면 높이)
                b.up = -cu;                                 // 재료 밖(위) 쪽
                b.r0 = -f;
                b.r1 = -g;
                b.rv = V.r;
                b.rc = C.r;
                b.cut = true;
                b.vUuid = V.uuid;
                b.cUuid = C.uuid;
                blends << b;
            }
        }
    }
    // 바깥 R 이 만나는 꼭짓점 (서로 수직인 세 모서리) → 구 모서리
    //   세 번째 모서리는 FILLET 기록이거나 판 스케치의 둥근 호(깊이 방향 모서리)일 수 있음
    //   · 세 R 같음 → 구 R
    //   · 두 R 같고(R) 나머지 하나가 작음 → 구 R (같은 R 두 면이 매끈하게 만남, 작은 R 모서리는 그대로)
    //     (예전엔 R 이 다르면 커터가 그냥 겹쳐 대각선 주름이 생겼음 — 사용자 요청 2026-12-01)
    QSet<QString> done;
    for (int a = 0; a < fs.size(); ++a)
        for (int b = a + 1; b < fs.size(); ++b) {
            const Fillet3 &A = fs.at(a), &B = fs.at(b);
            if (A.concave || B.concave || A.host != B.host)
                continue;
            if (std::fabs(QVector3D::dotProduct(A.d, B.d)) > 1e-4)
                continue;
            // 꼭짓점 = A 선 위에서 B 선에 가장 가까운 점
            const QVector3D P = A.B + A.d * QVector3D::dotProduct(B.B - A.B, A.d);
            if (lineDist(P, B.B, B.d) > 0.05)
                continue;
            // 꼭짓점이 두 모서리 범위의 끝 근처 (깎는 구간은 조금 늘어났을 수 있음)
            const Fillet3 *two[2] = {&A, &B};
            bool ends = true;
            for (int k = 0; k < 2 && ends; ++k) {
                const double t = QVector3D::dotProduct(P - two[k]->B, two[k]->d);
                const double tol = std::max(1.5, two[k]->r);
                ends = std::fabs(t - two[k]->t0) <= tol || std::fabs(t - two[k]->t1) <= tol;
            }
            if (!ends)
                continue;
            // 재료 방향: 두 모서리의 재료 사분면 방향을 축별로 합침 (서로 수직이면 세 축 모두 나옴)
            QVector3D sv = A.e1 + A.e2 + B.e1 + B.e2;
            sv = QVector3D(sv.x() > 0.0f ? 1.0f : (sv.x() < 0.0f ? -1.0f : 0.0f),
                           sv.y() > 0.0f ? 1.0f : (sv.y() < 0.0f ? -1.0f : 0.0f),
                           sv.z() > 0.0f ? 1.0f : (sv.z() < 0.0f ? -1.0f : 0.0f));
            if (std::fabs(sv.x()) < 0.5f || std::fabs(sv.y()) < 0.5f || std::fabs(sv.z()) < 0.5f)
                continue;
            const QString key = QStringLiteral("%1|%2|%3|%4").arg(A.host).arg(P.x(), 0, 'f', 3).arg(P.y(), 0, 'f', 3)
                                    .arg(P.z(), 0, 'f', 3);
            if (done.contains(key))
                continue;
            // 세 번째 모서리: FILLET 기록 (A·B 와 수직, 꼭짓점을 지나고 끝이 꼭짓점 근처)
            const QVector3D d3 = QVector3D::crossProduct(A.d, B.d).normalized();
            const Fillet3 *third = nullptr;
            for (int c = 0; c < fs.size() && !third; ++c) {
                if (c == a || c == b)
                    continue;
                const Fillet3 &C = fs.at(c);
                if (C.concave || C.host != A.host || std::fabs(std::fabs(QVector3D::dotProduct(C.d, d3)) - 1.0) > 1e-4)
                    continue;
                if (lineDist(P, C.B, C.d) > 0.05)
                    continue;
                const double t = QVector3D::dotProduct(P - C.B, C.d);
                const double tol = std::max(1.5, C.r);
                if (std::fabs(t - C.t0) <= tol || std::fabs(t - C.t1) <= tol)
                    third = &C;
            }
            double r3 = third ? third->r : 0.0;
            if (!third && std::fabs(std::fabs(d3.z()) - 1.0) < 1e-4)
                r3 = sketchRoundRadius(scene, A.host, P, sv);   // 깊이 방향 모서리 = 판 스케치의 둥근 호
            if (r3 <= 1e-6)
                continue;                               // 세 번째 모서리가 뾰족 — 구 모서리 아님
            // 반지름 배치: 셋 같음 → 구, 둘 같고(R) 나머지가 작음 → 같은 R 두 면만 구로 이음 (작은 R 모서리는 그대로 —
            //   구 아래에 작은 턱이 생김, 사용자 결정 2026-12-01: 작은 R 을 키워 잇는 방식은 쓰지 않음)
            const Fillet3 *recs[3] = {&A, &B, third};
            const double rs[3] = {A.r, B.r, r3};
            double R = -1.0;
            const double eq = 0.02;
            if (std::fabs(rs[0] - rs[1]) < eq && std::fabs(rs[0] - rs[2]) < eq) {
                R = rs[0];
            } else {
                for (int k = 0; k < 3 && R < 0.0; ++k) {
                    const int i1 = (k + 1) % 3, i2 = (k + 2) % 3;
                    if (std::fabs(rs[i1] - rs[i2]) < eq && rs[k] < rs[i1] - eq && recs[k]) {
                        R = rs[i1];
                    }
                }
            }
            if (R <= 0.0)
                continue;                               // 반지름 배치가 맞지 않음 — 지금처럼 겹친 채로
            done.insert(key);
            FilletBall bl;
            bl.host = A.host;
            bl.P = P;
            bl.s = sv;
            bl.r = R;
            balls << bl;
        }
}

// 꼭짓점 커터 메시: 중심 C = P + R·s 에서 꼭짓점 쪽 1/8 구 바깥 ~ 정육면체(꼭짓점 밖으로 over) 사이
//   방향 ω(1/8 구 위 삼각 격자)마다 구 위 점 R·ω 와 정육면체 면 점 (R + over)/max(ω)·ω 를 잇는 껍질 + 세 옆면
QVector<QVector3D> ballTris(const FilletBall &b)
{
    // 바깥 정육면체는 삼각형으로 근사해 모서리를 가로지르는 면이 상자 모서리를 비스듬히 깎음 →
    //   0.05 만 내밀면 그 면이 몸체 모서리 안으로 들어가 작은 쐐기가 남았음 (2026-12-01). 바깥은 빈 곳이라 넉넉히 내밂
    const double R = b.r, over = 0.05 + 0.25 * b.r;
    const QVector3D C = b.P + b.s * float(R);
    // 가장자리 분할 = 모서리 R 조각(PlateView::filletRing, 90° 를 고른 각도 16 조각)과 같게 — 다르면 구와 원통 R 이
    //   만나는 곳에서 두 꺾은 면이 엇갈려 작은 삼각 조각이 남았음 (2026-12-01)
    const int N = 16;
    // 로컬 축 = −s (중심에서 꼭짓점 쪽). 격자 점 (i, j), k = N − i − j,
    //   ω = (sin(i·π/2N), sin(j·π/2N), sin(k·π/2N)) 정규화 — 가장자리(한 성분 0)에서 고른 각도가 됨
    const QVector3D ax[3] = {QVector3D(-b.s.x(), 0.0f, 0.0f), QVector3D(0.0f, -b.s.y(), 0.0f),
                             QVector3D(0.0f, 0.0f, -b.s.z())};
    QVector<QVector3D> inner, outer;
    QVector<int> index((N + 1) * (N + 1), -1);
    for (int i = 0; i <= N; ++i)
        for (int j = 0; j <= N - i; ++j) {
            const double h = M_PI / (2.0 * N);
            QVector3D w(float(std::sin(i * h)), float(std::sin(j * h)), float(std::sin((N - i - j) * h)));
            w.normalize();
            const double m = std::max(w.x(), std::max(w.y(), w.z()));
            const QVector3D dir = ax[0] * w.x() + ax[1] * w.y() + ax[2] * w.z();
            index[i * (N + 1) + j] = inner.size();
            inner << C + dir * float(R);
            outer << C + dir * float((R + over) / m);
        }
    // 삼각형 하나를 넣되 법선이 want 쪽을 보게
    QVector<QVector3D> tris;
    struct Adder {
        QVector<QVector3D> *t;
        void put(const QVector3D &p, const QVector3D &q, const QVector3D &r, const QVector3D &want) const
        {
            const QVector3D n = QVector3D::crossProduct(q - p, r - p);
            if (QVector3D::dotProduct(n, want) >= 0.0f)
                *t << p << q << r;
            else
                *t << p << r << q;
        }
    } add{&tris};
    for (int i = 0; i < N; ++i)
        for (int j = 0; j < N - i; ++j) {
            const int p0 = index[i * (N + 1) + j], p1 = index[(i + 1) * (N + 1) + j], p2 = index[i * (N + 1) + j + 1];
            const QVector3D ci = (inner[p0] + inner[p1] + inner[p2]) / 3.0f;
            const QVector3D co = (outer[p0] + outer[p1] + outer[p2]) / 3.0f;
            add.put(inner[p0], inner[p1], inner[p2], C - ci);          // 구 면: 껍질 바깥 = 중심 쪽
            add.put(outer[p0], outer[p1], outer[p2], co - C);          // 정육면체 면: 중심 반대쪽
            if (j + 1 <= N - i - 1) {
                const int p3 = index[(i + 1) * (N + 1) + j + 1];
                const QVector3D ci2 = (inner[p1] + inner[p2] + inner[p3]) / 3.0f;
                const QVector3D co2 = (outer[p1] + outer[p2] + outer[p3]) / 3.0f;
                add.put(inner[p1], inner[p2], inner[p3], C - ci2);
                add.put(outer[p1], outer[p2], outer[p3], co2 - C);
            }
        }
    // 옆면: ω 한 성분이 0 인 세 경계 (그 로컬 축 평면 위) — 바깥 법선 = −그 축
    QVector<QVector<int>> edges(3);
    for (int t = 0; t <= N; ++t) {
        edges[0] << index[0 * (N + 1) + t];          // i = 0 → ω.x = 0
        edges[1] << index[t * (N + 1) + 0];          // j = 0 → ω.y = 0
        edges[2] << index[(N - t) * (N + 1) + t];    // k = 0 → ω.z = 0
    }
    for (int e = 0; e < 3; ++e)
        for (int t = 0; t < N; ++t) {
            const int a = edges[e][t], c = edges[e][t + 1];
            add.put(inner[a], inner[c], outer[c], -ax[e]);
            add.put(inner[a], outer[c], outer[a], -ax[e]);
        }
    return tris;
}

// 삼각형 하나를 넣되 법선이 want 쪽을 보게
void putFacing(QVector<QVector3D> &out, const QVector3D &p, const QVector3D &q, const QVector3D &r, const QVector3D &want)
{
    const QVector3D n = QVector3D::crossProduct(q - p, r - p);
    if (QVector3D::dotProduct(n, want) >= 0.0f)
        out << p << q << r;
    else
        out << p << r << q;
}

// 3D 보기 창용 구 모서리 살 (2026-12-06, 사용자 보고: Blender 는 예쁜데 3D 보기는 바깥 R 세 개가 만나는 꼭짓점이
//   둥글지 않고 각진 덩어리·날개처럼 튀어나왔음 — 3D 보기 창은 ballTris 커터를 빼지 못함)
//   = 중심 C = P + R·s 에서 꼭짓점 쪽 1/8 구 입체 (곡면 + 세 축 평면의 1/4 원판). 격자는 ballTris 와 같음
//   쓰는 곳: Z 구간 모양에서 꼭짓점 정육면체(R×R×R)를 뺀 뒤 이 살을 넣음 → Blender(정육면체 − 구 커터)와 같은 결과
QVector<QVector3D> ballSolidTris(const FilletBall &b)
{
    const double R = b.r;
    const QVector3D C = b.P + b.s * float(R);
    const int N = 16;
    const QVector3D ax[3] = {QVector3D(-b.s.x(), 0.0f, 0.0f), QVector3D(0.0f, -b.s.y(), 0.0f),
                             QVector3D(0.0f, 0.0f, -b.s.z())};
    QVector<QVector3D> pts;
    QVector<int> index((N + 1) * (N + 1), -1);
    for (int i = 0; i <= N; ++i)
        for (int j = 0; j <= N - i; ++j) {
            const double h = M_PI / (2.0 * N);
            QVector3D w(float(std::sin(i * h)), float(std::sin(j * h)), float(std::sin((N - i - j) * h)));
            w.normalize();
            index[i * (N + 1) + j] = pts.size();
            pts << C + (ax[0] * w.x() + ax[1] * w.y() + ax[2] * w.z()) * float(R);
        }
    QVector<QVector3D> tris;
    // 곡면: 바깥 법선 = 중심 반대쪽
    for (int i = 0; i < N; ++i)
        for (int j = 0; j < N - i; ++j) {
            const int p0 = index[i * (N + 1) + j], p1 = index[(i + 1) * (N + 1) + j], p2 = index[i * (N + 1) + j + 1];
            putFacing(tris, pts[p0], pts[p1], pts[p2], (pts[p0] + pts[p1] + pts[p2]) / 3.0f - C);
            if (j + 1 <= N - i - 1) {
                const int p3 = index[(i + 1) * (N + 1) + j + 1];
                putFacing(tris, pts[p1], pts[p2], pts[p3], (pts[p1] + pts[p2] + pts[p3]) / 3.0f - C);
            }
        }
    // 평면 세 장: 중심 C 에서 경계 호로 부채꼴, 바깥 법선 = −그 축
    QVector<QVector<int>> edges(3);
    for (int t = 0; t <= N; ++t) {
        edges[0] << index[0 * (N + 1) + t];          // i = 0 → ω.x = 0
        edges[1] << index[t * (N + 1) + 0];          // j = 0 → ω.y = 0
        edges[2] << index[(N - t) * (N + 1) + t];    // k = 0 → ω.z = 0
    }
    for (int e = 0; e < 3; ++e)
        for (int t = 0; t < N; ++t)
            putFacing(tris, C, pts[edges[e][t]], pts[edges[e][t + 1]], -ax[e]);
    return tris;
}

// 둘레 R 커터: 경로(판 외곽 고리 순서, 반시계 = 바깥 법선이 오른쪽)를 따라 R 단면(바깥 o, 위 h)을 쓸어 만든 입체
//   꼭짓점마다 앞뒤 변 법선의 이등분 방향으로 (1/cos 늘여) 단면을 놓아 이음매가 붙게. 열린 경로는 양 끝 뚜껑
// 다각형 넓이 부호 (반시계 +)
double ringSignedArea(const QPolygonF &p)
{
    double a = 0.0;
    for (int i = 0; i < p.size(); ++i) {
        const QPointF &u = p.at(i), &v = p.at((i + 1) % p.size());
        a += u.x() * v.y() - v.x() * u.y();
    }
    return 0.5 * a;
}

// 기운 모서리 R 커터 (2026-12-24): 수평 단면 조각(leanRing)을 모서리를 따라 w0 → w1 로 옮겨 세운 기운 기둥.
//   양 끝이 모서리에 수직이 아니라 수평이라 바닥판 윗면에 딱 맞고 바닥판을 파지 않는다
//   top 이 있으면 위 끝 토막: x1 → 하우징 접점 높이, 바깥으로 퍼진 호까지 함께 깎는 단면
QPolygonF leanTopRing(const ExtrudeInfo &ei, const LeanTop &top)
{
    const double rs = ei.filletR * std::sqrt(1.0 + ei.leanS * ei.leanS), rz = ei.filletR * std::sqrt(1.0 + ei.leanZ * ei.leanZ);
    const double ds = ei.filletDs, dz = ei.filletDz, far = top.flare + 0.3;
    QPolygonF p;
    p << QPointF(-ds * far, -dz * 0.3) << QPointF(ds * rs, -dz * 0.3);
    const int steps = 16;
    for (int k = 0; k < steps; ++k) {
        const double t = (M_PI / 2.0) * double(k) / steps;
        p << QPointF(ds * rs * (1.0 - std::sin(t)), dz * rz * (1.0 - std::cos(t)));
    }
    // 끝면 쪽 0.02 는 남겨 연결 조각과 겹치게
    p << QPointF(0.0, dz * (rz - 0.02)) << QPointF(-ds * far, dz * (rz - 0.02));
    return p;
}

QVector<QVector3D> leanSweepTris(const ExtrudeInfo &ei, const LeanTop *top = nullptr)
{
    QVector<QVector3D> tris;
    const double a = qDegreesToRadians(ei.angleDeg);
    const QPointF n(std::cos(a), std::sin(a)), u(-n.y(), n.x());
    const double rs = ei.filletR * std::sqrt(1.0 + ei.leanS * ei.leanS), rz = ei.filletR * std::sqrt(1.0 + ei.leanZ * ei.leanZ);
    QPolygonF prof = top ? leanTopRing(ei, *top) : PlateView::leanRing(0.0, 0.0, ei.filletDs, ei.filletDz, rs, rz, 0.3);
    if (ringSignedArea(prof) < 0.0)
        std::reverse(prof.begin(), prof.end());
    const int m = prof.size();
    QVector<QVector3D> st[2];
    for (int e = 0; e < 2; ++e) {
        const double w = top ? (e == 0 ? ei.x1 - 0.01 : top->wTop + 0.02) : (e == 0 ? ei.x0 : ei.x1);
        const double s = ei.filletS + ei.leanS * (w - ei.x0), z = ei.filletZ + ei.leanZ * (w - ei.x0);
        for (int k = 0; k < m; ++k) {
            const QPointF xy = ei.a0 + u * (s + prof.at(k).x()) + n * w;
            st[e] << QVector3D(float(xy.x()), float(xy.y()), float(z + prof.at(k).y()));
        }
    }
    for (int k = 0; k < m; ++k) {
        const int k2 = (k + 1) % m;
        tris << st[0][k] << st[1][k] << st[1][k2];
        tris << st[0][k] << st[1][k2] << st[0][k2];
    }
    // 뚜껑: 옆면이 아래 고리를 k+1 → k 로 지나므로 아래 뚜껑은 고리 순서(k 증가), 위 뚜껑은 반대
    const QVector<QPointF> cap = earClip(prof);
    for (int t = 0; t + 2 < cap.size(); t += 3) {
        int idx[3] = {0, 0, 0};
        for (int q = 0; q < 3; ++q)
            for (int k = 0; k < m; ++k)
                if (QLineF(cap.at(t + q), prof.at(k)).length() < 1e-9)
                    idx[q] = k;
        const QPointF pa = prof.at(idx[0]), pb = prof.at(idx[1]), pc = prof.at(idx[2]);
        const double ar = (pb.x() - pa.x()) * (pc.y() - pa.y()) - (pb.y() - pa.y()) * (pc.x() - pa.x());
        if ((ar > 0.0) != (ringSignedArea(prof) > 0.0))
            std::swap(idx[1], idx[2]);
        tris << st[0][idx[0]] << st[0][idx[1]] << st[0][idx[2]];
        tris << st[1][idx[0]] << st[1][idx[2]] << st[1][idx[1]];
    }
    // 전체가 안쪽을 향하면 한 번에 뒤집음
    double vol = 0.0;
    const QVector3D o = tris.first();
    for (int i = 0; i + 2 < tris.size(); i += 3)
        vol += QVector3D::dotProduct(tris.at(i) - o, QVector3D::crossProduct(tris.at(i + 1) - o, tris.at(i + 2) - o));
    if (vol < 0.0)
        for (int i = 0; i + 2 < tris.size(); i += 3)
            std::swap(tris[i + 1], tris[i + 2]);
    return tris;
}

QVector<QVector3D> pathSweepTris(const QList<QPointF> &pts, bool closed, double z, int dz, double r)
{
    QVector<QVector3D> tris;
    const int n = pts.size();
    if (n < 2)
        return tris;
    // 단면 (o, h): 꼭짓점(바깥 모서리)에서 안쪽(o −)·재료 쪽(h = dz) 사분면의 R×R − 원, 바깥으로 over 내밈
    const QPolygonF prof = PlateView::filletRing(0.0, 0.0, -1, dz, r, 0.05);
    const int m = prof.size();
    // 변 바깥 법선
    const int segs = closed ? n : n - 1;
    QVector<QPointF> en(segs);
    for (int i = 0; i < segs; ++i) {
        const QPointF d = pts.at((i + 1) % n) - pts.at(i);
        const double L = std::hypot(d.x(), d.y());
        en[i] = L > 1e-12 ? QPointF(d.y() / L, -d.x() / L) : QPointF(0.0, 0.0);
    }
    // 꼭짓점 법선 (이등분 · 늘임)
    QVector<QPointF> vn(n);
    for (int i = 0; i < n; ++i) {
        QPointF a, b;
        if (closed) {
            a = en[(i + segs - 1) % segs];
            b = en[i % segs];
        } else {
            a = en[std::max(0, i - 1)];
            b = en[std::min(segs - 1, i)];
        }
        QPointF h = a + b;
        const double L = std::hypot(h.x(), h.y());
        h = L > 1e-12 ? h / L : a;
        const double c = std::max(0.2, h.x() * a.x() + h.y() * a.y());   // cos(꺾임/2)
        vn[i] = h / c;
    }
    QVector<QVector<QVector3D>> st(n);
    for (int i = 0; i < n; ++i)
        for (int k = 0; k < m; ++k) {
            const QPointF xy = pts.at(i) + vn[i] * prof.at(k).x();
            st[i] << QVector3D(float(xy.x()), float(xy.y()), float(z + prof.at(k).y()));
        }
    // 옆면: 만드는 순서로 방향이 일정함 — 자리 i 에서는 단면 변을 k+1 → k, 자리 j 에서는 k → k+1 로 지남
    for (int i = 0; i < segs; ++i) {
        const int j = (i + 1) % n;
        for (int k = 0; k < m; ++k) {
            const int k2 = (k + 1) % m;
            tris << st[i][k] << st[j][k] << st[j][k2];
            tris << st[i][k] << st[j][k2] << st[i][k2];
        }
    }
    if (!closed) {
        // 양 끝 뚜껑은 옆면과 반대로 단면 변을 지나야 닫힌 입체의 방향이 하나로 맞음:
        //   시작 뚜껑 = 단면 순서(k 증가) 방향, 끝 뚜껑 = 그 반대 (단면 공간 넓이 부호로 판정)
        const QVector<QPointF> cap = earClip(prof);
        for (int t = 0; t + 2 < cap.size(); t += 3) {
            int idx[3] = {0, 0, 0};
            for (int q = 0; q < 3; ++q)
                for (int k = 0; k < m; ++k)
                    if (QLineF(cap.at(t + q), prof.at(k)).length() < 1e-9)
                        idx[q] = k;
            const QPointF pa = prof.at(idx[0]), pb = prof.at(idx[1]), pc = prof.at(idx[2]);
            const double ar = (pb.x() - pa.x()) * (pc.y() - pa.y()) - (pb.y() - pa.y()) * (pc.x() - pa.x());
            const bool sameAsProf = (ar > 0.0) == (ringSignedArea(prof) > 0.0);
            if (sameAsProf) {
                tris << st[0][idx[0]] << st[0][idx[1]] << st[0][idx[2]];
                tris << st[n - 1][idx[0]] << st[n - 1][idx[2]] << st[n - 1][idx[1]];
            } else {
                tris << st[0][idx[0]] << st[0][idx[2]] << st[0][idx[1]];
                tris << st[n - 1][idx[0]] << st[n - 1][idx[1]] << st[n - 1][idx[2]];
            }
        }
    }
    // 전체가 안쪽을 향하면 한 번에 뒤집음
    double vol = 0.0;
    for (int i = 0; i + 2 < tris.size(); i += 3)
        vol += QVector3D::dotProduct(tris.at(i), QVector3D::crossProduct(tris.at(i + 1), tris.at(i + 2)));
    if (vol < 0.0)
        for (int i = 0; i + 2 < tris.size(); i += 3)
            std::swap(tris[i + 1], tris[i + 2]);
    return tris;
}

// 연결 조각 메시: 안쪽 R 단면 (ρ, h) 을 축 둘레로 r0 → r1 (90°) 돌림 + 양 끝 뚜껑
// 단면 prof (ρ, h) 를 축 A 둘레로 r0 → r1 방향 90° 돌린 닫힌 입체 (h = up 방향)
QVector<QVector3D> revolveQuarterTris(const QVector3D &A, const QVector3D &up, const QVector3D &r0, const QVector3D &r1,
                                      const QPolygonF &prof);

QVector<QVector3D> revolveMorphTris(const QVector3D &A, const QVector3D &up, const QVector3D &r0, const QVector3D &r1,
                                    const QPolygonF &prof0, const QPolygonF &prof1);

QVector<QVector3D> blendTris(const FilletBlend &b)
{
    if (!b.tris.isEmpty())
        return b.tris;
    if (!b.cut && !b.prof0.isEmpty() && !b.prof1.isEmpty())
        return revolveMorphTris(b.A, b.up, b.r0, b.r1, b.prof0, b.prof1);
    // 살 붙이기: ρ 바깥·h 위 사분면 / 깎기(테두리 R 커터): 꼭짓점 (ρ = rv, h = 0) 에서 재료 쪽(ρ 안·h 아래) 사분면,
    //   바깥(빈 곳) 두 직선 변은 넉넉히 내밂
    const QPolygonF prof = b.cut ? PlateView::filletRing(b.rv, 0.0, -1, -1, b.rc, 0.05 + 0.25 * b.rc)
                                 : PlateView::filletRing(b.rv, 0.0, 1, 1, b.rc, 0.05);
    return revolveQuarterTris(b.A, b.up, b.r0, b.r1, prof);
}

// 3D 보기 창용 둥근 모서리 윗단 (2026-12-05): 세로 R(rv) 로 둥글린 모서리의 윗면 테두리를 rc 로 둥글린 살
//   단면 (ρ, h): ρ 0~rv, h −rc~0 에서 바깥 위 모서리를 rc 로 둥글림 → 축 둘레 90° (Blender 의 테두리 감김 커터를 뺀 결과와 같음)
QVector<QVector3D> rimCornerTris(const FilletBlend &b)
{
    QPolygonF prof;
    prof << QPointF(0.0, -b.rc) << QPointF(b.rv, -b.rc);
    const int steps = 16;
    for (int k = 0; k <= steps; ++k) {
        const double t = (M_PI / 2.0) * double(k) / steps;
        prof << QPointF(b.rv - b.rc + b.rc * std::cos(t), -b.rc + b.rc * std::sin(t));
    }
    prof << QPointF(0.0, 0.0);
    return revolveQuarterTris(b.A, b.up, b.r0, b.r1, prof);
}

// 닫힌 고리를 둘레 길이로 n 점에 고르게 다시 찍음 — 시작 = start 에 가장 가까운 꼭짓점, 반시계
QPolygonF resampleRing(QPolygonF g, int n, const QPointF &start)
{
    if (g.size() > 1 && QLineF(g.first(), g.last()).length() < 1e-9)
        g.removeLast();
    if (g.size() < 3)
        return g;
    double area = 0.0;
    for (int i = 0; i < g.size(); ++i) {
        const QPointF &a = g.at(i), &b = g.at((i + 1) % g.size());
        area += a.x() * b.y() - b.x() * a.y();
    }
    if (area < 0.0)
        std::reverse(g.begin(), g.end());
    int s0 = 0;
    for (int i = 1; i < g.size(); ++i)
        if (QLineF(g.at(i), start).length() < QLineF(g.at(s0), start).length())
            s0 = i;
    QPolygonF r;
    for (int i = 0; i < g.size(); ++i)
        r << g.at((s0 + i) % g.size());
    QVector<double> acc{0.0};
    for (int i = 0; i < r.size(); ++i)
        acc << acc.last() + QLineF(r.at(i), r.at((i + 1) % r.size())).length();
    const double L = acc.last();
    QPolygonF out;
    int seg = 0;
    for (int k = 0; k < n; ++k) {
        const double t = L * double(k) / n;
        while (seg + 1 < acc.size() - 1 && acc.at(seg + 1) < t)
            ++seg;
        const double l = acc.at(seg + 1) - acc.at(seg);
        const double f = l > 1e-12 ? (t - acc.at(seg)) / l : 0.0;
        out << r.at(seg) + (r.at((seg + 1) % r.size()) - r.at(seg)) * f;
    }
    return out;
}

// 단면 prof0(0°) → prof1(90°) 로 점마다 옮겨 가며 축 A 둘레로 돌린 닫힌 입체 (두 안쪽 R 의 단면이 다를 때)
QVector<QVector3D> revolveMorphTris(const QVector3D &A, const QVector3D &up, const QVector3D &r0, const QVector3D &r1,
                                    const QPolygonF &prof0, const QPolygonF &prof1)
{
    // 두 단면을 같은 점 수로, 시작점 = 각진 꼭짓점 쪽(ρ 가장 작고 h 가장 작은 곳)으로 맞춤
    double rmin = 1e300, hmin = 1e300;
    for (int i = 0; i < prof0.size(); ++i) {
        rmin = std::min(rmin, prof0.at(i).x());
        hmin = std::min(hmin, prof0.at(i).y());
    }
    // 같은 짜임(같은 점 수)이면 점마다 그대로 대응, 아니면 둘레 길이로 다시 찍음
    const bool same = prof0.size() == prof1.size();
    const int n = same ? int(prof0.size()) : 96;
    QPolygonF p0 = same ? prof0 : resampleRing(prof0, n, QPointF(rmin, hmin));
    QPolygonF p1 = same ? prof1 : resampleRing(prof1, n, QPointF(rmin, hmin));
    // 끝 뚜껑 삼각형 나누기(earClip)는 반시계 고리를 받음 — 시계면 두 단면을 같이 뒤집어 대응은 그대로
    //   (뒤집지 않으면 뚜껑이 빠진 열린 조각이 되어 Blender 합치기가 판 전체를 지웠음, 2026-12-05)
    {
        double area = 0.0;
        for (int i = 0; i < p0.size(); ++i) {
            const QPointF &a = p0.at(i), &b = p0.at((i + 1) % p0.size());
            area += a.x() * b.y() - b.x() * a.y();
        }
        if (area < 0.0) {
            std::reverse(p0.begin(), p0.end());
            std::reverse(p1.begin(), p1.end());
        }
    }
    if (p0.size() != n || p1.size() != n)
        return revolveQuarterTris(A, up, r0, r1, prof0);
    QVector<QVector3D> tris;
    const int steps = std::max(8, MechModel3D::radialSteps() / 8);
    QVector<QVector<QVector3D>> rings;
    for (int k = 0; k <= steps; ++k) {
        const double u = double(k) / steps;
        const double th = (M_PI / 2.0) * u;
        // 단면 바뀜은 매끈하게 (양 끝에서 기울기 0)
        const double w = 0.5 - 0.5 * std::cos(M_PI * u);
        const QVector3D rd = r0 * float(std::cos(th)) + r1 * float(std::sin(th));
        QVector<QVector3D> row;
        for (int i = 0; i < n; ++i) {
            const QPointF q = p0.at(i) * (1.0 - w) + p1.at(i) * w;
            row << A + rd * float(q.x()) + up * float(q.y());
        }
        rings << row;
    }
    for (int k = 0; k < steps; ++k)
        for (int i = 0; i < n; ++i) {
            const int j = (i + 1) % n;
            tris << rings[k][i] << rings[k][j] << rings[k + 1][j];
            tris << rings[k][i] << rings[k + 1][j] << rings[k + 1][i];
        }
    // 끝 뚜껑: 각 끝 단면을 따로 삼각형으로
    const QPolygonF *ends[2] = {&p0, &p1};
    for (int e = 0; e < 2; ++e) {
        const QVector<QPointF> cap = earClip(*ends[e]);
        const QVector<QVector3D> &row = rings[e == 0 ? 0 : steps];
        for (int i = 0; i + 2 < cap.size(); i += 3) {
            int idx[3] = {0, 0, 0};
            for (int q = 0; q < 3; ++q)
                for (int m = 0; m < n; ++m)
                    if (QLineF(cap.at(i + q), ends[e]->at(m)).length() < 1e-9)
                        idx[q] = m;
            if (e == 0)
                tris << row[idx[0]] << row[idx[2]] << row[idx[1]];
            else
                tris << row[idx[0]] << row[idx[1]] << row[idx[2]];
        }
    }
    double vol = 0.0;
    for (int i = 0; i + 2 < tris.size(); i += 3)
        vol += QVector3D::dotProduct(tris.at(i), QVector3D::crossProduct(tris.at(i + 1), tris.at(i + 2)));
    if (vol < 0.0)
        for (int i = 0; i + 2 < tris.size(); i += 3)
            std::swap(tris[i + 1], tris[i + 2]);
    return tris;
}

QVector<QVector3D> revolveQuarterTris(const QVector3D &A, const QVector3D &up, const QVector3D &r0, const QVector3D &r1,
                                      const QPolygonF &prof)
{
    QVector<QVector3D> tris;
    const int steps = std::max(8, MechModel3D::radialSteps() / 8);
    QVector<QVector<QVector3D>> rings;
    for (int k = 0; k <= steps; ++k) {
        const double th = (M_PI / 2.0) * double(k) / steps;
        const QVector3D rd = r0 * float(std::cos(th)) + r1 * float(std::sin(th));
        QVector<QVector3D> row;
        for (int i = 0; i < prof.size(); ++i)
            row << A + rd * float(prof.at(i).x()) + up * float(prof.at(i).y());
        rings << row;
    }
    const int n = prof.size();
    for (int k = 0; k < steps; ++k)
        for (int i = 0; i < n; ++i) {
            const int j = (i + 1) % n;
            tris << rings[k][i] << rings[k][j] << rings[k + 1][j];
            tris << rings[k][i] << rings[k + 1][j] << rings[k + 1][i];
        }
    // 끝 뚜껑 (단면 삼각형)
    const QVector<QPointF> cap = earClip(prof);
    for (int i = 0; i + 2 < cap.size(); i += 3) {
        int idx[3] = {0, 0, 0};
        for (int q = 0; q < 3; ++q)
            for (int m = 0; m < n; ++m)
                if (QLineF(cap.at(i + q), prof.at(m)).length() < 1e-9)
                    idx[q] = m;
        tris << rings[0][idx[0]] << rings[0][idx[2]] << rings[0][idx[1]];
        tris << rings[steps][idx[0]] << rings[steps][idx[1]] << rings[steps][idx[2]];
    }
    // 바깥 법선이 되게 (부피가 음수면 뒤집음)
    double vol = 0.0;
    for (int i = 0; i + 2 < tris.size(); i += 3)
        vol += QVector3D::dotProduct(tris.at(i), QVector3D::crossProduct(tris.at(i + 1), tris.at(i + 2)));
    if (vol < 0.0)
        for (int i = 0; i + 2 < tris.size(); i += 3)
            std::swap(tris[i + 1], tris[i + 2]);
    return tris;
}
// ── 측면·평면 바깥 R 남는 살 기둥의 끝을 재료 윤곽에 맞춤 (2026-12-06, 사용자 보고: Blender 는 예쁜데 3D 보기는
//    윗모서리 R 끝(정면 R10 둥근 모서리 자리)에 작은 혹이 튀어나왔음) ──
//   예전: R 사각 가운데(s)에서 잰 w 구간 하나로 단면 전체를 세움 → 모서리가 둥글면 바깥쪽 s 에서는 재료보다 길어 튀어나옴.
//   지금: 단면을 (s, Z) 격자 칸으로 나누고, 격자 노드마다 그 깊이의 재료 윤곽에서 w 구간을 재 끝을 쌍선형으로 맞춤
//        (깊이도 나누는 까닭: 다른 바깥 R 과 만나는 꼭짓점에서는 그 R 의 윤곽이 깊이마다 달라짐)

// 테두리 감김 자리(V = fi): 남는 살 기둥을 테두리 R 높이(rc)만큼 줄임
void trimSpansForRimBlends(const ExtrudeInfo &fi, const QList<FilletBlend> &blends, QList<double> &spans)
{
    QPointF vn, vu;
    sideFilletAxes(fi, vn, vu);
    for (int q = 0; q < blends.size(); ++q) {
        const FilletBlend &b = blends.at(q);
        if (!b.cut || b.vUuid != fi.uuid)
            continue;
        const QPointF ad = QPointF(b.A.x(), b.A.y()) - fi.a0;
        const double wb = ad.x() * vn.x() + ad.y() * vn.y();          // 테두리 높이 (w)
        const bool top = b.up.x() * vn.x() + b.up.y() * vn.y() > 0.0; // 위 = w 큰 쪽
        for (int k = 0; k + 1 < spans.size(); k += 2) {
            if (top && std::fabs(spans.at(k + 1) - wb) < 0.2)
                spans[k + 1] = wb - b.rc;
            else if (!top && std::fabs(spans.at(k) - wb) < 0.2)
                spans[k] = wb + b.rc;
        }
    }
}

// 가로 위치 s 의 w 구간들 중 [lo, hi] 와 가장 많이 겹치는 것 (없으면 false)
bool matchSpan(const QList<double> &spans, double lo, double hi, double &outLo, double &outHi)
{
    double best = 0.0;
    bool found = false;
    for (int k = 0; k + 1 < spans.size(); k += 2) {
        const double ov = std::min(hi, spans.at(k + 1)) - std::max(lo, spans.at(k));
        if (ov > best) {
            best = ov;
            outLo = spans.at(k);
            outHi = spans.at(k + 1);
            found = true;
        }
    }
    return found;
}

// 격자 칸 수 (s·Z 각각): R 1.25mm 마다 한 칸, 4~8
int sideRestGridCount(const ExtrudeInfo &fi)
{
    return std::clamp(int(std::ceil(fi.filletR / 1.25)), 4, 8);
}

// 칸 [sa, sb] × [za, zb] 의 단면 rings (s, Z) 를 w 방향으로 세우되, 앞끝·뒤끝 w 는 칸 네 귀퉁이 값의 쌍선형 보간
//   lo[0..3] / hi[0..3] = (sa,za) (sb,za) (sa,zb) (sb,zb). extrudePart 로 w = 0~1 기둥을 만든 뒤 꼭짓점의 w 만 옮김
//   (이웃 칸과 경계 값이 같아 계단 없이 이어짐 — 둥근 윤곽을 꺾은 면으로 근사)
Model3DMeshPart gridColumn(const ExtrudeInfo &fi, const QList<QPolygonF> &rings, double sa, double sb, double za,
                           double zb, const double lo[4], const double hi[4], const QString &name)
{
    ExtrudeInfo s = fi;
    s.rings = rings;
    s.x0 = 0.0;
    s.x1 = 1.0;
    s.cut = false;
    Model3DMeshPart ep = MechModel3D::extrudePart(s, name);
    QPointF n, u;
    sideFilletAxes(fi, n, u);
    const double ds = sb - sa, dz = zb - za;
    for (int g = 0; g < ep.groups.size(); ++g) {
        QVector<QVector3D> &tris = ep.groups[g].tris;
        for (int i = 0; i < tris.size(); ++i) {
            const QPointF d = QPointF(tris.at(i).x(), tris.at(i).y()) - fi.a0;
            const double w = d.x() * n.x() + d.y() * n.y();             // 0 또는 1
            const double sv = d.x() * u.x() + d.y() * u.y();
            const double ts = std::fabs(ds) > 1e-12 ? std::clamp((sv - sa) / ds, 0.0, 1.0) : 0.5;
            const double tz = std::fabs(dz) > 1e-12 ? std::clamp((tris.at(i).z() - za) / dz, 0.0, 1.0) : 0.5;
            const double *v = w < 0.5 ? lo : hi;
            const double nw = (v[0] * (1.0 - ts) + v[1] * ts) * (1.0 - tz) + (v[2] * (1.0 - ts) + v[3] * ts) * tz;
            const QPointF p = fi.a0 + u * sv + n * nw;
            tris[i] = QVector3D(float(p.x()), float(p.y()), tris.at(i).z());
        }
    }
    return ep;
}

// 남는 살 기둥들: 단면 rest (s, Z), 깊이 zNodes[q] 의 재료 mats[q] (도면 X, Y) — 마지막 항목 = 가운데 깊이.
//   구간 끝이 s·Z 에 따라 안 변하면 기둥 하나씩 (예전과 같음), 변하면 (s, Z) 격자 칸마다 끝을 맞춘 기둥
void sideRestColumns(const ExtrudeInfo &fi, const QPainterPath &rest, const QList<double> &zNodes,
                     const QList<QPainterPath> &mats, const QList<FilletBlend> &blends, const QString &name,
                     QList<Model3DMeshPart> &out)
{
    const QList<QPolygonF> rr = orientedRings(rest);
    if (rr.isEmpty() || mats.size() != zNodes.size() || zNodes.size() < 3)
        return;
    const int nZ = zNodes.size() - 2;                  // Z 칸 수 (노드 nZ+1 개 + 가운데)
    QList<double> mid;
    sideFilletSpans(fi, mats.last(), mid);
    trimSpansForRimBlends(fi, blends, mid);
    if (mid.isEmpty())
        return;
    // s 경계: R 사각 s 범위를 nS 등분, 맨 바깥 경계는 판 면에 딱 붙어 재료가 안 잡힐 수 있어 살짝 안쪽에서 잼
    const double rsLen = fi.filletChamfer ? fi.chamferS : fi.filletR;   // 모서리 C: a×b 사각
    const double rzLen = fi.filletChamfer ? fi.chamferZ : fi.filletR;
    const double s0 = std::min(fi.filletS, fi.filletS + fi.filletDs * rsLen);
    const double s1 = std::max(fi.filletS, fi.filletS + fi.filletDs * rsLen);
    const double z0 = std::min(fi.filletZ, fi.filletZ + fi.filletDz * rzLen);
    const double z1 = std::max(fi.filletZ, fi.filletZ + fi.filletDz * rzLen);
    const int nS = sideRestGridCount(fi);
    const double eps = std::min(1e-2, (s1 - s0) * 1e-3);
    QList<QList<double>> at;   // 노드 (q, k) → at[q * (nS + 1) + k] 의 구간
    bool varies = false;
    for (int q = 0; q <= nZ; ++q)
        for (int k = 0; k <= nS; ++k) {
            const double sv = std::clamp(s0 + (s1 - s0) * k / nS, s0 + eps, s1 - eps);
            QList<double> sp;
            sideFilletSpansAt(fi, mats.at(q), sv, sp);
            trimSpansForRimBlends(fi, blends, sp);
            if (sp.size() != mid.size())
                varies = true;
            for (int j = 0; j < sp.size() && !varies; ++j)
                varies = std::fabs(sp.at(j) - mid.at(j)) > 1e-4;
            at << sp;
        }
    for (int m = 0; m + 1 < mid.size(); m += 2) {
        if (!varies) {
            const double lo[4] = {mid.at(m), mid.at(m), mid.at(m), mid.at(m)};
            const double hi[4] = {mid.at(m + 1), mid.at(m + 1), mid.at(m + 1), mid.at(m + 1)};
            out << gridColumn(fi, rr, s0, s1, z0, z1, lo, hi, name);
            continue;
        }
        // 노드마다 이 구간에 대응하는 끝 (못 찾으면 구간 없음 = 길이 0 으로 봄 → 그 쪽으로 갈수록 기둥이 줄어듦)
        QList<double> los, his;
        const double cm = 0.5 * (mid.at(m) + mid.at(m + 1));
        for (int q = 0; q < at.size(); ++q) {
            double lo = cm, hi = cm;
            matchSpan(at.at(q), mid.at(m), mid.at(m + 1), lo, hi);
            los << lo;
            his << hi;
        }
        for (int q = 0; q < nZ; ++q)
            for (int k = 0; k < nS; ++k) {
                const double sa = s0 + (s1 - s0) * k / nS, sb = s0 + (s1 - s0) * (k + 1) / nS;
                const double za = z0 + (z1 - z0) * q / nZ, zb = z0 + (z1 - z0) * (q + 1) / nZ;
                const int i00 = q * (nS + 1) + k, i10 = i00 + 1, i01 = i00 + nS + 1, i11 = i01 + 1;
                const double lo[4] = {los.at(i00), los.at(i10), los.at(i01), los.at(i11)};
                const double hi[4] = {his.at(i00), his.at(i10), his.at(i01), his.at(i11)};
                bool any = false;
                for (int c = 0; c < 4 && !any; ++c)
                    any = hi[c] - lo[c] > 1e-6;
                if (!any)
                    continue;
                QPainterPath cell;
                cell.addRect(QRectF(QPointF(sa, za), QPointF(sb, zb)));
                const QList<QPolygonF> cr = orientedRings(rest.intersected(cell));
                if (cr.isEmpty())
                    continue;
                out << gridColumn(fi, cr, sa, sb, za, zb, lo, hi, name);
            }
    }
}
} // namespace

// ── 3D 보기 창의 기운 모서리 R (2026-12-24, 사용자 보고: 3D 보기에서 세로 리브의 R 이 안 보임) ──
//   보기 창은 커터를 빼지 않으므로 메시 면을 직접 고친다: 커터(leanSweepTris 와 같은 모양)를 볼록한 기운 기둥으로 나눠
//   그 속에 든 면을 잘라 내고, 둥근 면과 끝 막음 면(받침 윗면 등 재료가 맞닿은 곳만)을 붙인다.
struct CutPlane {
    QVector3D n;      // 바깥 방향
    float d = 0.0f;   // n·p ≤ d 이면 안쪽
};

// 볼록 다각형을 평면으로 나눔: inPart = 안쪽(n·p ≤ d), outPart = 바깥쪽
void splitPolyByPlane(const QVector<QVector3D> &poly, const CutPlane &pl, QVector<QVector3D> &inPart, QVector<QVector3D> &outPart)
{
    inPart.clear();
    outPart.clear();
    const float eps = 1e-4f;
    const int n = poly.size();
    bool anyIn = false, anyOut = false;
    QVector<float> h(n);
    for (int i = 0; i < n; ++i) {
        h[i] = QVector3D::dotProduct(pl.n, poly.at(i)) - pl.d;
        anyIn = anyIn || h.at(i) < -eps;
        anyOut = anyOut || h.at(i) > eps;
    }
    if (!anyOut) {
        // 평면 위에 놓인 면(anyIn 도 없음)은 바깥으로 봄 — 받침 윗면을 지우지 않게
        if (anyIn)
            inPart = poly;
        else
            outPart = poly;
        return;
    }
    if (!anyIn) {
        outPart = poly;
        return;
    }
    for (int i = 0; i < n; ++i) {
        const int j = (i + 1) % n;
        if (h.at(i) <= eps)
            inPart << poly.at(i);
        if (h.at(i) >= -eps)
            outPart << poly.at(i);
        if ((h.at(i) < -eps && h.at(j) > eps) || (h.at(i) > eps && h.at(j) < -eps)) {
            const QVector3D m = poly.at(i) + (poly.at(j) - poly.at(i)) * (h.at(i) / (h.at(i) - h.at(j)));
            inPart << m;
            outPart << m;
        }
    }
}

void appendFan(QVector<QVector3D> &out, const QVector<QVector3D> &poly)
{
    for (int k = 1; k + 1 < poly.size(); ++k)
        out << poly.at(0) << poly.at(k) << poly.at(k + 1);
}

// ── 3D 보기 창: 윤곽 안쪽만 남기기 (2026-12-27) ──
//   회전체 면에서 x0~x1 구간의 윤곽 바깥 부분을 잘라 내고, 윤곽을 따라 벽을, 구간 끝에 단면을 붙인다.
//   윤곽 바깥을 볼록 조각으로 나누는 대신, 면을 윤곽 삼각형(안쪽)들과의 겹침으로 남긴다.
void clipRevolveByOutlines(Model3D &model, int first, MyGraphicsScene *scene, const QString &host)
{
    const QList<ExtrudeInfo> keeps = OutlineKeep::of(scene, host);
    QList<RevolveLoop> loops;
    QPointF a0;
    double ang = 0.0;
    QString name;
    if (keeps.isEmpty() || first >= model.meshes.size() ||
        !MechModel3D::revolveSection(scene, host, loops, a0, ang, name))
        return;
    const Frame f = makeFrame(a0, ang);
    const QVector3D ex = f.map(1.0, 0.0, 0.0) - f.map(0.0, 0.0, 0.0), ey = f.map(0.0, 1.0, 0.0) - f.map(0.0, 0.0, 0.0);
    const QVector3D ez(0.0f, 0.0f, 1.0f), o = f.map(0.0, 0.0, 0.0);
    for (int i = 0; i < keeps.size(); ++i) {
        const ExtrudeInfo &k = keeps.at(i);
        CutPlane lo, hi;                                // x ≥ x0, x ≤ x1
        lo.n = -ex;
        // 구간 끝(부품 끝면 등)에 놓인 면도 깎이게 아주 조금 넓힘
        lo.d = QVector3D::dotProduct(-ex, o) - float(k.x0 - 1e-3);
        hi.n = ex;
        hi.d = QVector3D::dotProduct(ex, o) + float(k.x1 + 1e-3);
        // 윤곽을 삼각형으로 (보기용이라 0.02 mm 까지 줄임)
        QVector<QPointF> tri;
        QList<QPolygonF> thin;
        for (int r = 0; r < k.rings.size(); ++r) {
            QPolygonF ring = OutlineKeep::simplified(k.rings.at(r), 0.02);
            // 0.02 바깥으로 넓힘: 원통면(정다각기둥)과 겹치는 윤곽이 그 면을 실금처럼 깎지 않게
            const QPolygonF src = ring;
            const int m = src.size();
            for (int v = 0; v < m; ++v) {
                const QPointF d1 = src.at(v) - src.at((v + m - 1) % m), d2 = src.at((v + 1) % m) - src.at(v);
                const double l1 = std::hypot(d1.x(), d1.y()), l2 = std::hypot(d2.x(), d2.y());
                if (l1 < 1e-9 || l2 < 1e-9)
                    continue;
                const QPointF n1(d1.y() / l1, -d1.x() / l1), n2(d2.y() / l2, -d2.x() / l2);
                const double c = 1.0 + n1.x() * n2.x() + n1.y() * n2.y();
                ring[v] = src.at(v) + (n1 + n2) * (0.02 / std::max(0.3, c));
            }
            thin << ring;
            tri += earClip(thin.last());
        }
        QList<QList<CutPlane>> prisms;
        QList<QRectF> boxes;
        for (int t = 0; t + 2 < tri.size(); t += 3) {
            const QPointF p[3] = {tri.at(t), tri.at(t + 1), tri.at(t + 2)};
            QList<CutPlane> pl;
            for (int e = 0; e < 3; ++e) {
                const QPointF d = p[(e + 1) % 3] - p[e];
                const double l = std::hypot(d.x(), d.y());
                if (l < 1e-9)
                    continue;
                CutPlane c;                             // 반시계 삼각형 → 변의 오른쪽이 바깥
                c.n = ey * float(d.y() / l) + ez * float(-d.x() / l);
                c.d = QVector3D::dotProduct(c.n, o + ey * float(p[e].x()) + ez * float(p[e].y()));
                pl << c;
            }
            if (pl.size() == 3) {
                prisms << pl;
                boxes << QPolygonF(QList<QPointF>{p[0], p[1], p[2]}).boundingRect();
            }
        }
        for (int m = first; m < model.meshes.size(); ++m) {
            if (!model.meshes.at(m).cutterFor.isEmpty())
                continue;
            for (int g = 0; g < model.meshes.at(m).groups.size(); ++g) {
                QVector<QVector3D> &tris = model.meshes[m].groups[g].tris;
                QVector<QVector3D> out, in, rest, mid, tmp;
                for (int t = 0; t + 2 < tris.size(); t += 3) {
                    splitPolyByPlane(QVector<QVector3D>{tris.at(t), tris.at(t + 1), tris.at(t + 2)}, lo, in, rest);
                    appendFan(out, rest);               // x0 앞쪽은 그대로
                    if (in.size() < 3)
                        continue;
                    splitPolyByPlane(in, hi, mid, rest);
                    appendFan(out, rest);
                    if (mid.size() < 3)
                        continue;
                    double y0 = 1e300, y1 = -1e300, z0 = 1e300, z1 = -1e300;
                    for (int v = 0; v < mid.size(); ++v) {
                        const double y = QVector3D::dotProduct(ey, mid.at(v) - o), z = mid.at(v).z();
                        y0 = std::min(y0, y);
                        y1 = std::max(y1, y);
                        z0 = std::min(z0, z);
                        z1 = std::max(z1, z);
                    }
                    const QRectF mb(QPointF(y0 - 1e-6, z0 - 1e-6), QPointF(y1 + 1e-6, z1 + 1e-6));
                    for (int p = 0; p < prisms.size(); ++p) {
                        if (!mb.intersects(boxes.at(p)))
                            continue;
                        QVector<QVector3D> cur = mid;
                        for (int e = 0; e < 3 && cur.size() >= 3; ++e) {
                            splitPolyByPlane(cur, prisms.at(p).at(e), tmp, rest);
                            cur = tmp;
                        }
                        if (cur.size() >= 3)
                            appendFan(out, cur);
                    }
                }
                tris = out;
            }
        }
        // 윤곽 벽: 변마다 재료 x 구간 (양 끝 구간이 짝이 맞으면 사다리꼴로)
        QVector<QVector3D> wall;
        for (int r = 0; r < thin.size(); ++r)
            for (int e = 0; e < thin.at(r).size(); ++e) {
                const QPointF a = thin.at(r).at(e), b = thin.at(r).at((e + 1) % thin.at(r).size());
                const double l = QLineF(a, b).length();
                if (l < 1e-9)
                    continue;
                const int cuts = std::max(1, int(std::ceil(l / 0.5)));
                // 벽은 윤곽 바로 바깥에 깎여 나간 재료가 있던 곳에만 (원통면과 겹치는 구간은 원래 면이 그대로 남음)
                const QPointF nout = QPointF(b.y() - a.y(), a.x() - b.x()) * (0.02 / l);
                for (int c = 0; c < cuts; ++c) {
                    const QPointF p = a + (b - a) * (double(c) / cuts), q = a + (b - a) * (double(c + 1) / cuts);
                    QList<QPair<double, double>> ip = OutlineKeep::materialAt(loops, std::hypot(p.x() + nout.x(), p.y() + nout.y()));
                    QList<QPair<double, double>> iq = OutlineKeep::materialAt(loops, std::hypot(q.x() + nout.x(), q.y() + nout.y()));
                    if (ip.size() != iq.size()) {
                        const QPointF h = (p + q) * 0.5 + nout;
                        ip = iq = OutlineKeep::materialAt(loops, std::hypot(h.x(), h.y()));
                    }
                    for (int s = 0; s < ip.size(); ++s) {
                        const double pa = std::max(ip.at(s).first, k.x0), pb = std::min(ip.at(s).second, k.x1);
                        const double qa = std::max(iq.at(s).first, k.x0), qb = std::min(iq.at(s).second, k.x1);
                        if (pb - pa < 1e-6 && qb - qa < 1e-6)
                            continue;
                        const QVector3D A0 = f.map(pa, p.x(), p.y()), A1 = f.map(std::max(pa, pb), p.x(), p.y());
                        const QVector3D B0 = f.map(qa, q.x(), q.y()), B1 = f.map(std::max(qa, qb), q.x(), q.y());
                        addTri(wall, A0, B0, B1);
                        addTri(wall, A0, B1, A1);
                    }
                }
            }
        // 구간 끝이 부품 속이면 드러난 단면 (재료 고리 − 윤곽)
        for (int s = 0; s < 2; ++s) {
            const double x = s ? k.x1 : k.x0;
            const QList<QPair<double, double>> rs = OutlineKeep::radiiAt(loops, x + (s ? 1e-3 : -1e-3));
            for (int i2 = 0; i2 < rs.size(); ++i2) {
                QPainterPath ring, inner;
                ring.setFillRule(Qt::OddEvenFill);
                QPolygonF c0, c1;
                for (int v = 0; v < MechModel3D::radialSteps(); ++v) {
                    const double t = 2.0 * M_PI * v / MechModel3D::radialSteps();
                    c1 << QPointF(std::cos(t), std::sin(t)) * rs.at(i2).second;
                    c0 << QPointF(std::cos(t), std::sin(t)) * rs.at(i2).first;
                }
                c1 << c1.first();
                ring.addPolygon(c1);
                if (rs.at(i2).first > kEps) {
                    c0 << c0.first();
                    ring.addPolygon(c0);
                }
                for (int r = 0; r < thin.size(); ++r) {
                    QPolygonF p = thin.at(r);
                    p << p.first();
                    inner.addPolygon(p);
                }
                const QVector<QPointF> ft = Model3DMesh::triangulate(orientedRings(ring.subtracted(inner)));
                for (int v = 0; v + 2 < ft.size(); v += 3) {
                    const QVector3D A = f.map(x, ft.at(v).x(), ft.at(v).y()), B = f.map(x, ft.at(v + 1).x(), ft.at(v + 1).y()),
                                    C = f.map(x, ft.at(v + 2).x(), ft.at(v + 2).y());
                    if (s)
                        addTri(wall, A, C, B);          // x1 뒤에 남은 재료의 면 → 앞(−x)을 봄
                    else
                        addTri(wall, A, B, C);
                }
            }
        }
        for (int m = first; m < model.meshes.size() && !wall.isEmpty(); ++m)
            if (model.meshes.at(m).cutterFor.isEmpty() && !model.meshes.at(m).groups.isEmpty()) {
                model.meshes[m].groups[0].tris += wall;
                break;
            }
    }
}

// 삼각형들에서 볼록 입체(planes, 상자 lo~hi) 속에 든 부분을 잘라 냄
void removeInsideConvex(QVector<QVector3D> &tris, const QList<CutPlane> &planes, const QVector3D &lo, const QVector3D &hi)
{
    QVector<QVector3D> out;
    out.reserve(tris.size());
    bool changed = false;
    QVector<QVector3D> in, rest;
    for (int t = 0; t + 2 < tris.size(); t += 3) {
        const QVector3D &a = tris.at(t), &b = tris.at(t + 1), &c = tris.at(t + 2);
        bool apart = false;
        for (int k = 0; k < 3 && !apart; ++k)
            apart = std::max(a[k], std::max(b[k], c[k])) < lo[k] || std::min(a[k], std::min(b[k], c[k])) > hi[k];
        QVector<QVector3D> cur;
        QVector<QVector3D> kept;
        if (!apart) {
            cur << a << b << c;
            for (int p = 0; p < planes.size() && cur.size() >= 3; ++p) {
                splitPolyByPlane(cur, planes.at(p), in, rest);
                appendFan(kept, rest);
                cur = in;
            }
        }
        if (cur.size() < 3) {                           // 걸치지 않음 — 쪼개지 않고 그대로
            out << a << b << c;
            continue;
        }
        out += kept;
        changed = true;
    }
    if (changed)
        tris = out;
}

// ── 3D 보기 창: 판에 합친 회전체에 판 파내기 (2026-12-27, 사용자 요청) ──
//   보기 창은 커터를 빼지 않아 판만 파이고 합친 회전체는 그대로 보였다. Blender 로 보내는 커터와 같은 기둥(고리 × x0~x1)으로
//   회전체 면을 잘라 내고, 기둥의 옆면·끝면 중 재료 속에 든 부분을 벽·바닥으로 붙인다.

// 평면 위 선분 (u, v)
struct FlatSeg {
    QPointF a, b;
    bool face = false;        // true = 커터 면의 테두리, false = 재료 단면의 테두리
    double vAt(double u) const { return a.y() + (b.y() - a.y()) * (u - a.x()) / (b.x() - a.x()); }
};

bool lessFlatEvent(const QPair<double, int> &p, const QPair<double, int> &q) { return p.first < q.first; }

// 메시를 평면(원점 o, 가로 eu, 세로 ev, 법선 en)으로 자른 단면 선분들
void sliceMeshByPlane(const Model3DMeshPart &mesh, const QVector3D &o, const QVector3D &eu, const QVector3D &ev,
                      const QVector3D &en, const QRectF &box, QList<FlatSeg> &out)
{
    for (int g = 0; g < mesh.groups.size(); ++g) {
        if (mesh.groups.at(g).material == QLatin1String("Keyway"))
            continue;                                   // 구멍 입구 표시는 재료가 아님
        const QVector<QVector3D> &t = mesh.groups.at(g).tris;
        for (int k = 0; k + 2 < t.size(); k += 3) {
            const QVector3D p[3] = {t.at(k) - o, t.at(k + 1) - o, t.at(k + 2) - o};
            const float h[3] = {QVector3D::dotProduct(p[0], en), QVector3D::dotProduct(p[1], en),
                                QVector3D::dotProduct(p[2], en)};
            if ((h[0] > 0.0f) == (h[1] > 0.0f) && (h[1] > 0.0f) == (h[2] > 0.0f))
                continue;
            QPointF q[2];
            int n = 0;
            for (int e = 0; e < 3 && n < 2; ++e) {
                const int f = (e + 1) % 3;
                if ((h[e] > 0.0f) == (h[f] > 0.0f))
                    continue;
                // 이웃 삼각형과 같은 점이 나오게 늘 같은 차례(아래 → 위)로 계산
                const int lo = h[e] > 0.0f ? f : e, hi = h[e] > 0.0f ? e : f;
                const QVector3D m = p[lo] + (p[hi] - p[lo]) * (h[lo] / (h[lo] - h[hi]));
                q[n++] = QPointF(QVector3D::dotProduct(m, eu), QVector3D::dotProduct(m, ev));
            }
            if (n < 2 || std::max(q[0].x(), q[1].x()) < box.left() || std::min(q[0].x(), q[1].x()) > box.right())
                continue;
            FlatSeg s;
            s.a = q[0];
            s.b = q[1];
            out << s;
        }
    }
}

// 면(테두리 face)과 다른 단면이 겹치는 곳(common) 또는 겹치지 않는 곳(!common)을 세로 띠의 사다리꼴로 채움.
//   flip = 면 방향 뒤집기. common = false 인데 겹치는 곳이 없으면 아무것도 넣지 않고 false
bool fillFlatOverlap(QList<FlatSeg> segs, const QVector3D &o, const QVector3D &eu, const QVector3D &ev, bool flip,
                     bool common, QVector<QVector3D> &out)
{
    double u0 = 1e300, u1 = -1e300, v0 = 1e300, v1 = -1e300;
    for (int i = 0; i < segs.size(); ++i)
        if (segs.at(i).face) {
            u0 = std::min(u0, std::min(segs.at(i).a.x(), segs.at(i).b.x()));
            u1 = std::max(u1, std::max(segs.at(i).a.x(), segs.at(i).b.x()));
            v0 = std::min(v0, std::min(segs.at(i).a.y(), segs.at(i).b.y()));
            v1 = std::max(v1, std::max(segs.at(i).a.y(), segs.at(i).b.y()));
        }
    // 띠의 경계 = 선분 끝점 + 커터 테두리와 재료 테두리가 만나는 곳
    QList<double> us;
    us << u0 << u1;
    for (int i = 0; i < segs.size(); ++i) {
        if (segs.at(i).a.x() > segs.at(i).b.x())
            std::swap(segs[i].a, segs[i].b);
        if (std::max(segs.at(i).a.y(), segs.at(i).b.y()) < v0 || std::min(segs.at(i).a.y(), segs.at(i).b.y()) > v1)
            continue;                                   // 면 위·아래로 벗어난 선은 띠를 나눌 필요 없음
        const double ends[2] = {segs.at(i).a.x(), segs.at(i).b.x()};
        for (int e = 0; e < 2; ++e)
            if (ends[e] > u0 && ends[e] < u1)
                us << ends[e];
    }
    for (int i = 0; i < segs.size(); ++i)
        for (int j = i + 1; j < segs.size(); ++j) {
            if (segs.at(i).face == segs.at(j).face)
                continue;
            const double lo = std::max(segs.at(i).a.x(), segs.at(j).a.x()), hi = std::min(segs.at(i).b.x(), segs.at(j).b.x());
            if (hi - lo < 1e-7)
                continue;
            const double d0 = segs.at(i).vAt(lo) - segs.at(j).vAt(lo), d1 = segs.at(i).vAt(hi) - segs.at(j).vAt(hi);
            if ((d0 > 0.0) != (d1 > 0.0))
                us << lo + (hi - lo) * d0 / (d0 - d1);
        }
    std::sort(us.begin(), us.end());
    QVector<QVector3D> made;
    bool touched = false;                               // 겹치는 곳이 있었나
    for (int k = 0; k + 1 < us.size(); ++k) {
        const double a = us.at(k), b = us.at(k + 1), m = 0.5 * (a + b);
        if (b - a < 1e-5)
            continue;
        QList<QPair<double, int>> ev2;                  // (가운데 높이, 선분 번호)
        for (int i = 0; i < segs.size(); ++i)
            if (segs.at(i).a.x() <= m && segs.at(i).b.x() > m)
                ev2 << QPair<double, int>(segs.at(i).vAt(m), i);
        std::sort(ev2.begin(), ev2.end(), lessFlatEvent);
        bool inFace = false, inMat = false;
        for (int i = 0; i + 1 < ev2.size(); ++i) {
            const FlatSeg &s = segs.at(ev2.at(i).second), &t = segs.at(ev2.at(i + 1).second);
            (s.face ? inFace : inMat) = !(s.face ? inFace : inMat);
            if (!inFace || ev2.at(i + 1).first - ev2.at(i).first < 1e-6)
                continue;
            touched = touched || inMat;
            if (inMat != common)
                continue;
            const QVector3D A = o + eu * float(a) + ev * float(s.vAt(a)), B = o + eu * float(b) + ev * float(s.vAt(b));
            const QVector3D C = o + eu * float(b) + ev * float(t.vAt(b)), D = o + eu * float(a) + ev * float(t.vAt(a));
            if (flip) {
                addTri(made, A, C, B);
                addTri(made, A, D, C);
            } else {
                addTri(made, A, B, C);
                addTri(made, A, C, D);
            }
        }
    }
    if (!touched && !common)
        return false;
    out += made;
    return true;
}

// 메시 하나에서 커터 기둥을 뺌
void cutMeshByPrism(Model3DMeshPart &mesh, const ExtrudeInfo &c)
{
    const Frame f = makeFrame(c.a0, c.angleDeg);
    const QVector3D o = c.standalone ? QVector3D() : f.map(0.0, 0.0, 0.0);
    const QVector3D ex = c.standalone ? QVector3D(0, 0, 1) : f.map(1.0, 0.0, 0.0) - o;   // 파내기 방향
    const QVector3D ea = c.standalone ? QVector3D(1, 0, 0) : f.map(0.0, 1.0, 0.0) - o;
    const QVector3D eb = c.standalone ? QVector3D(0, 1, 0) : f.map(0.0, 0.0, 1.0) - o;
    const float len = float(c.x1 - c.x0);
    if (len < 1e-6f || c.rings.isEmpty())
        return;
    // ① 드러날 벽·바닥 — 자르기 전 재료 단면으로 계산. 평면은 커터 안쪽으로 아주 조금 옮겨 꼭짓점과 겹치지 않게
    const float in = 3.7e-4f;
    QVector<QVector3D> wall;
    QRectF all;
    for (int r = 0; r < c.rings.size(); ++r) {
        const QPolygonF &g = c.rings.at(r);
        all = all.united(g.boundingRect());
        for (int k = 0; k < g.size(); ++k) {
            const QPointF p = g.at(k), d = g.at((k + 1) % g.size()) - p;
            const double l = std::hypot(d.x(), d.y());
            if (l < 1e-7)
                continue;
            const QVector3D eu = (ea * float(d.x()) + eb * float(d.y())) / float(l);
            const QVector3D en = (ea * float(d.y()) - eb * float(d.x())) / float(l);   // 커터 바깥
            const QVector3D org = o + ea * float(p.x()) + eb * float(p.y()) + ex * float(c.x0);
            const QRectF box(0.0, 0.0, l, len);
            QList<FlatSeg> segs;
            sliceMeshByPlane(mesh, org - en * in, eu, ex, en, box, segs);
            if (segs.isEmpty())
                continue;
            for (int s = 0; s < 2; ++s) {
                FlatSeg e;
                e.face = true;
                e.a = QPointF(0.0, s * len);
                e.b = QPointF(l, s * len);
                segs << e;
            }
            fillFlatOverlap(segs, org, eu, ex, true, true, wall);   // 재료 바깥 = 커터 안쪽
        }
    }
    for (int s = 0; s < 2; ++s) {                       // 양 끝면 (열린 쪽은 재료 밖이라 아무것도 안 생김)
        const QVector3D en = s ? ex : -ex, org = o + ex * float(s ? c.x1 : c.x0);
        QList<FlatSeg> segs;
        sliceMeshByPlane(mesh, org - en * in, ea, eb, en, all, segs);
        if (segs.isEmpty())
            continue;
        for (int r = 0; r < c.rings.size(); ++r)
            for (int k = 0; k < c.rings.at(r).size(); ++k) {
                FlatSeg e;
                e.face = true;
                e.a = c.rings.at(r).at(k);
                e.b = c.rings.at(r).at((k + 1) % c.rings.at(r).size());
                segs << e;
            }
        fillFlatOverlap(segs, org, ea, eb, s == 1, true, wall);
    }
    // ② 기둥 속에 든 면을 뺌: 면(삼각형)마다 그 평면으로 자른 커터 단면을 한 번에 뺌
    //   (단면을 삼각형 기둥으로 나눠 차례로 자르면 조각이 곱으로 불어나 수백만 개가 됐음)
    const Model3DMeshPart tool = MechModel3D::extrudePart(c, QString());
    for (int g = 0; g < mesh.groups.size(); ++g) {
        const QVector<QVector3D> &tris = mesh.groups.at(g).tris;
        QVector<QVector3D> out;
        out.reserve(tris.size());
        for (int k = 0; k + 2 < tris.size(); k += 3) {
            const QVector3D p[3] = {tris.at(k), tris.at(k + 1), tris.at(k + 2)};
            // 커터 근처가 아니면 그대로
            double x0 = 1e300, x1 = -1e300;
            QPolygonF ab;
            for (int v = 0; v < 3; ++v) {
                const QVector3D d = p[v] - o;
                x0 = std::min(x0, double(QVector3D::dotProduct(d, ex)));
                x1 = std::max(x1, double(QVector3D::dotProduct(d, ex)));
                ab << QPointF(QVector3D::dotProduct(d, ea), QVector3D::dotProduct(d, eb));
            }
            bool near = false;
            const QRectF tb = ab.boundingRect().adjusted(-1e-6, -1e-6, 1e-6, 1e-6);
            for (int r = 0; r < c.rings.size() && !near && x1 > c.x0 && x0 < c.x1; ++r)
                near = tb.intersects(c.rings.at(r).boundingRect());
            QVector3D en = QVector3D::crossProduct(p[1] - p[0], p[2] - p[0]);
            if (!near || en.length() < 1e-9f) {
                out << p[0] << p[1] << p[2];
                continue;
            }
            en.normalize();
            int e0 = 0;                                 // 가장 긴 변을 가로로
            for (int e = 1; e < 3; ++e)
                if ((p[(e + 1) % 3] - p[e]).length() > (p[(e0 + 1) % 3] - p[e0]).length())
                    e0 = e;
            const QVector3D eu = (p[(e0 + 1) % 3] - p[e0]).normalized(), ev = QVector3D::crossProduct(en, eu), org = p[e0];
            QList<FlatSeg> segs;
            QPolygonF uv;
            for (int v = 0; v < 3; ++v)
                uv << QPointF(QVector3D::dotProduct(p[(e0 + v) % 3] - org, eu), QVector3D::dotProduct(p[(e0 + v) % 3] - org, ev));
            sliceMeshByPlane(tool, org - en * in, eu, ev, en, uv.boundingRect(), segs);
            if (segs.isEmpty()) {
                out << p[0] << p[1] << p[2];
                continue;
            }
            for (int v = 0; v < 3; ++v) {
                FlatSeg s;
                s.face = true;
                s.a = uv.at(v);
                s.b = uv.at((v + 1) % 3);
                segs << s;
            }
            if (!fillFlatOverlap(segs, org, eu, ev, false, false, out))
                out << p[0] << p[1] << p[2];            // 겹치지 않음 — 쪼개지 않고 그대로
        }
        mesh.groups[g].tris = out;
    }
    if (wall.isEmpty())
        return;
    for (int g = 0; g < mesh.groups.size(); ++g)
        if (mesh.groups.at(g).material != QLatin1String("Keyway")) {
            mesh.groups[g].tris += wall;
            return;
        }
}

// 점이 재료 속인가 — 비스듬한 반직선이 면을 지나는 방향의 합 (겹친 덩어리도 됨)
bool pointInMeshes(const QList<Model3DMeshPart> &meshes, const QList<int> &idx, const QVector3D &p)
{
    const QVector3D dir = QVector3D(0.5377f, 0.6113f, 0.5807f).normalized();
    int wind = 0;
    for (int m = 0; m < idx.size(); ++m) {
        const Model3DMeshPart &part = meshes.at(idx.at(m));
        for (int g = 0; g < part.groups.size(); ++g) {
            if (part.groups.at(g).material == QLatin1String("Keyway"))
                continue;                               // 구멍 입구 표시는 재료가 아님
            const QVector<QVector3D> &t = part.groups.at(g).tris;
            for (int k = 0; k + 2 < t.size(); k += 3) {
                const QVector3D e1 = t.at(k + 1) - t.at(k), e2 = t.at(k + 2) - t.at(k);
                const QVector3D q = QVector3D::crossProduct(dir, e2);
                const float det = QVector3D::dotProduct(e1, q);
                if (std::fabs(det) < 1e-9f)
                    continue;
                const QVector3D s = p - t.at(k);
                const float u = QVector3D::dotProduct(s, q) / det;
                if (u < 0.0f || u > 1.0f)
                    continue;
                const QVector3D r = QVector3D::crossProduct(s, e1);
                const float v = QVector3D::dotProduct(dir, r) / det;
                if (v < 0.0f || u + v > 1.0f || QVector3D::dotProduct(e2, r) / det <= 0.0f)
                    continue;
                wind += det > 0.0f ? -1 : 1;            // 나가는 면 = +1
            }
        }
    }
    return wind > 0;
}

// 기운 모서리 R 의 3D 점: 모서리 꼭짓점에서 (ds, dz) 떨어진 점을 높이 w 로
QVector3D leanPoint(const ExtrudeInfo &ei, const QPointF &off, double w)
{
    const double a = qDegreesToRadians(ei.angleDeg);
    const QPointF n(std::cos(a), std::sin(a)), u(-n.y(), n.x());
    const QPointF xy = ei.a0 + u * (ei.filletS + ei.leanS * (w - ei.x0) + off.x()) + n * w;
    return QVector3D(float(xy.x()), float(xy.y()), float(ei.filletZ + ei.leanZ * (w - ei.x0) + off.y()));
}

// 꼭짓점 apex 에서 rim 을 부채꼴로 나눈 볼록 기운 기둥들(높이 w0 → w1)로 메시 면을 잘라 냄
void cutLeanRange(QList<Model3DMeshPart> &meshes, const QList<int> &cutIdx, const ExtrudeInfo &ei, const QPointF &apex,
                  const QList<QPointF> &rim, double w0, double w1)
{
    for (int k = 0; k + 1 < rim.size(); ++k) {
        const QPointF tri[3] = {apex, rim.at(k), rim.at(k + 1)};
        QVector3D lo3[3], hi3[3], c;
        for (int q = 0; q < 3; ++q) {
            lo3[q] = leanPoint(ei, tri[q], w0);
            hi3[q] = leanPoint(ei, tri[q], w1);
            c += (lo3[q] + hi3[q]) / 6.0f;
        }
        QList<CutPlane> planes;
        const QVector3D pts[5][3] = {{lo3[0], lo3[1], hi3[1]}, {lo3[1], lo3[2], hi3[2]}, {lo3[2], lo3[0], hi3[0]},
                                     {lo3[0], lo3[1], lo3[2]}, {hi3[0], hi3[1], hi3[2]}};
        bool bad = false;
        for (int q = 0; q < 5; ++q) {
            CutPlane pl;
            pl.n = QVector3D::crossProduct(pts[q][1] - pts[q][0], pts[q][2] - pts[q][0]);
            if (pl.n.length() < 1e-9f) {
                bad = true;
                break;
            }
            pl.n.normalize();
            pl.d = QVector3D::dotProduct(pl.n, pts[q][0]);
            if (QVector3D::dotProduct(pl.n, c) > pl.d) {
                pl.n = -pl.n;
                pl.d = -pl.d;
            }
            planes << pl;
        }
        if (bad)
            continue;
        QVector3D lo = lo3[0], hi = lo3[0];
        for (int q = 0; q < 3; ++q)
            for (int x = 0; x < 3; ++x) {
                lo[x] = std::min(lo[x], std::min(lo3[q][x], hi3[q][x]));
                hi[x] = std::max(hi[x], std::max(lo3[q][x], hi3[q][x]));
            }
        for (int m = 0; m < cutIdx.size(); ++m)
            for (int g = 0; g < meshes.at(cutIdx.at(m)).groups.size(); ++g)
                removeInsideConvex(meshes[cutIdx.at(m)].groups[g].tris, planes, lo, hi);
    }
}

// 보기용 모델에 기운 모서리 R 하나 넣기. group = 판 묶음 UUID, zTop = 정면 단면 절단면 (없으면 큰 값)
void applyLeanFilletForView(QList<Model3DMeshPart> &meshes, const ExtrudeInfo &ei, const QString &group,
                            const QString &name, double zTop, const LeanTop *top)
{
    // 고칠 메시: 이 묶음의 판·돌기 (Blender 순서와 같게 합친 회전체·안쪽 R 살은 깎지 않음)
    QList<int> cutIdx, solidIdx;
    for (int m = 0; m < meshes.size(); ++m) {
        if (meshes.at(m).partId != group || !meshes.at(m).cutterFor.isEmpty())
            continue;
        solidIdx << m;
        if (!meshes.at(m).name.contains(QStringLiteral("_회전합침")) && !meshes.at(m).name.contains(QStringLiteral("_덧붙임")))
            cutIdx << m;
    }
    if (cutIdx.isEmpty() || ei.x1 - ei.x0 < 1e-6)
        return;
    const double over = 0.3;                            // 바깥으로 내미는 길이 (커터와 같음)
    const double rs = ei.filletR * std::sqrt(1.0 + ei.leanS * ei.leanS), rz = ei.filletR * std::sqrt(1.0 + ei.leanZ * ei.leanZ);
    const double ds = ei.filletDs, dz = ei.filletDz;
    const double wEnd = top ? top->wTop : ei.x1;        // 둥근 면의 위 끝
    const int steps = 16;
    QList<QPointF> arc;                                 // 옆면 접점 → 앞뒤 면 접점
    for (int k = 0; k <= steps; ++k) {
        const double t = (M_PI / 2.0) * double(k) / steps;
        arc << QPointF(ds * rs * (1.0 - std::sin(t)), dz * rz * (1.0 - std::cos(t)));
    }
    // 끝 막음은 바로 너머가 재료일 때만 (자르기 전에 판정)
    const QPointF mid(0.12 * ds * rs, 0.12 * dz * rz);
    const bool capLo = pointInMeshes(meshes, solidIdx, leanPoint(ei, mid, ei.x0 - 0.05));
    const bool capHi = pointInMeshes(meshes, solidIdx, leanPoint(ei, mid, wEnd + 0.05));
    QList<QPointF> rim;
    rim << QPointF(ds * rs, -dz * over) << arc << QPointF(-ds * over, dz * rz);
    cutLeanRange(meshes, cutIdx, ei, QPointF(-ds * over, -dz * over), rim, ei.x0, ei.x1);
    if (top) {                                          // 위 끝: 하우징 R 과 만나는 각진 토막 (Blender 커터와 같은 단면)
        const QPolygonF tr = leanTopRing(ei, *top);
        QList<QPointF> rim2;
        for (int k = 1; k < tr.size(); ++k)
            rim2 << tr.at(k);
        cutLeanRange(meshes, cutIdx, ei, tr.first(), rim2, ei.x1 - 0.01, top->wTop + 0.02);
    }
    // 둥근 면 (바깥쪽 = 꼭짓점 쪽) + 끝 막음 면
    const double a = qDegreesToRadians(ei.angleDeg);
    const QVector3D axis(float(std::cos(a)), float(std::sin(a)), 0.0f);
    const QPointF ctr(ds * rs, dz * rz);
    QVector<QVector3D> tris;
    for (int k = 0; k + 1 < arc.size(); ++k) {
        const QVector3D p0 = leanPoint(ei, arc.at(k), ei.x0), p1 = leanPoint(ei, arc.at(k + 1), ei.x0);
        const QVector3D q0 = leanPoint(ei, arc.at(k), wEnd), q1 = leanPoint(ei, arc.at(k + 1), wEnd);
        const QVector3D want = p0 - leanPoint(ei, ctr, ei.x0);
        putFacing(tris, p0, p1, q1, want);
        putFacing(tris, p0, q1, q0, want);
        if (capLo)
            putFacing(tris, leanPoint(ei, QPointF(), ei.x0), p0, p1, axis);
        if (capHi)
            putFacing(tris, leanPoint(ei, QPointF(), wEnd), q0, q1, -axis);
    }
    if (zTop < 1e299) {                                 // 정면 단면: 절단면 앞쪽은 없음
        CutPlane pl;
        pl.n = QVector3D(0.0f, 0.0f, 1.0f);
        pl.d = float(zTop);
        QVector<QVector3D> keep, in, rest;
        for (int t = 0; t + 2 < tris.size(); t += 3) {
            splitPolyByPlane(QVector<QVector3D>{tris.at(t), tris.at(t + 1), tris.at(t + 2)}, pl, in, rest);
            appendFan(keep, in);
        }
        tris = keep;
    }
    if (tris.isEmpty())
        return;
    Model3DMeshPart sp;
    sp.name = name;
    sp.type = QStringLiteral("MechExtrude");
    sp.partId = group;
    Model3DMeshGroup mg;
    mg.material = QStringLiteral("Steel");
    mg.tris = tris;
    sp.groups << mg;
    meshes << sp;
}

Model3D MechModel3D::build(MyGraphicsScene *scene, bool forView)
{
    Model3D model;
    if (!scene)
        return model;
    // 읽기만 함 — 판 모양·구멍 계산을 한 번만. 부르는 쪽(3D 창)에만 있어 MCP 내보내기·입체도는 모서리 R 이 많은
    //   하우징에서 1 분이 넘어도 끝나지 않았음 (2026-12-30)
    PartPlacement::CacheScope cache(scene);
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    QHash<QString, int> nameCount;
    QHash<QString, int> mergeCount;                     // 호스트 이름 → "_합침N" 번호 (회전체 배치 합치기도 같이 씀)
    QHash<QString, PlacedSource> placedSources;   // 부품 배치가 있는 원본 축 (3D 에는 배치본만)

    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        QGraphicsItem *gi = items.at(i);
        const QString id = gi->data(MECH_DATA_PART_ID).toString();
        if (id.isEmpty())
            continue;
        if (!reg->hasSymbol(id))
            continue;
        if (reg->symbolInfo(id).type == QLatin1String("MechRevolve"))
            continue;                             // 회전체는 아래에서 레지스트리 기준으로 (영역 방식은 태그된 도형이 없음)
        QPointF ref;
        if (!MechPartTag::refPoint(gi, ref))      // 기준 도형(폴리라인·선)의 현재 기준점
            continue;
        const SymbolInfo info = reg->symbolInfo(id);
        const QMap<QString, QVariant> &pr = info.props;

        // 기준 도형이 옮겨졌으면 그만큼 부품 기준점도 옮긴다
        const double dx = ref.x() - pr.value(QStringLiteral("refX")).toDouble();
        const double dy = ref.y() - pr.value(QStringLiteral("refY")).toDouble();
        const QPointF origin(pr.value(QStringLiteral("ox")).toDouble() + dx,
                             pr.value(QStringLiteral("oy")).toDouble() + dy);
        const double angleDeg = pr.value(QStringLiteral("angleDeg")).toDouble();

        QString name = info.name;
        const int n = ++nameCount[name];
        if (n > 1)
            name += QStringLiteral("(%1)").arg(n);

        const int firstMesh = model.meshes.size();
        if (info.type == QLatin1String("MechShaft")) {
            const ShaftParams params = ShaftParams::fromJsonString(
                info.props.value(QStringLiteral("Params")).toString(), ShaftParams::sample());
            // 구멍: 측면도에 놓은 구멍R·구멍P, 정면 축 위에 그린 구멍 단면 (단면 회전체와 같은 방식)
            QList<RevolveLoop> loops;
            QPointF a0;
            double ang = 0.0;
            QString nm;
            QList<HoleFeature> holes;
            QList<SectionHole> secHoles;
            if (revolveSection(scene, id, loops, a0, ang, nm)) {
                holes = ProjectionView::holesOf(scene, id);
                secHoles = ProjectionView::sectionHolesOf(scene, id, loops, a0, ang);
            }
            const QList<Model3DMeshPart> parts = shaftParts(params, origin, name, loops, holes, secHoles);
            if (PartPlacement::hasPlacements(scene, id)) {
                // 부품 배치가 있는 원본(부품도)은 3D 에 넣지 않고, 아래에서 배치본마다 옮겨 넣는다
                PlacedSource src;
                src.parts = parts;
                src.origin = origin;
                src.length = params.totalLength();
                src.name = name;
                placedSources.insert(id, src);
                continue;
            }
            model.meshes << parts;
        } else if (info.type == QLatin1String("MechDeepGrooveBearing")) {
            const QList<Model3DMeshPart> parts = deepGrooveBearingParts(pr.value(QStringLiteral("d")).toDouble(),
                                                                        pr.value(QStringLiteral("D")).toDouble(),
                                                                        pr.value(QStringLiteral("B")).toDouble(),
                                                                        pr.value(QStringLiteral("r")).toDouble(),
                                                                        origin, angleDeg, name);
            // 배치된 원본 축(부품도)에 끼워진 채 배치하지 않은 베어링은 부품도의 일부 → 3D 에서 뺌
            if (PartPlacement::onPlacedShaftDrawing(scene, id))
                continue;
            PlacedSource src;
            if (PartPlacement::hasPlacements(scene, id) &&
                PartPlacement::sourceFrame(scene, id, src.origin, src.length)) {
                // 배치가 있는 베어링(조립 3단계)도 원본은 빼고 배치본만
                src.parts = parts;
                src.name = name;
                placedSources.insert(id, src);
                continue;
            }
            model.meshes << parts;
        } else if (info.type == QLatin1String("MechHexBolt")) {
            model.meshes << hexBoltParts(pr.value(QStringLiteral("d")).toDouble(),
                                         pr.value(QStringLiteral("s")).toDouble(),
                                         pr.value(QStringLiteral("k")).toDouble(),
                                         pr.value(QStringLiteral("L")).toDouble(),
                                         pr.value(QStringLiteral("pitch")).toDouble(),
                                         pr.value(QStringLiteral("threadLen")).toDouble(),
                                         origin, angleDeg, name);
        } else if (info.type == QLatin1String("MechPin") &&
                   pr.value(QStringLiteral("Kind")).toInt() == static_cast<int>(PinType::Taper)) {
            model.meshes << taperPinParts(pr.value(QStringLiteral("d")).toDouble(),
                                          pr.value(QStringLiteral("L")).toDouble(),
                                          pr.value(QStringLiteral("a")).toDouble(), origin, angleDeg, name);
        } else if (info.type == QLatin1String("MechPin") && pr.contains(QStringLiteral("major"))) {
            // 나사붙이 테이퍼 핀
            PinSize z;
            z.d = pr.value(QStringLiteral("d")).toDouble();
            z.a = pr.value(QStringLiteral("a")).toDouble();
            z.major = pr.value(QStringLiteral("major")).toDouble();
            z.pitch = pr.value(QStringLiteral("pitch")).toDouble();
            z.threadLen = pr.value(QStringLiteral("threadLen")).toDouble();
            z.holeLen = pr.value(QStringLiteral("holeLen")).toDouble();
            z.pilotD = pr.value(QStringLiteral("pilotD")).toDouble();
            z.pilotLen = pr.value(QStringLiteral("pilotLen")).toDouble();
            z.neck = pr.value(QStringLiteral("neck")).toDouble();
            model.meshes << threadPinParts(static_cast<PinType>(pr.value(QStringLiteral("Kind")).toInt()), z,
                                           pr.value(QStringLiteral("L")).toDouble(), origin, angleDeg, name);
        } else if (info.type == QLatin1String("MechPin") &&
                   pr.value(QStringLiteral("Kind")).toInt() == static_cast<int>(PinType::Split)) {
            model.meshes << splitPinParts(pr.value(QStringLiteral("legD")).toDouble(),
                                          pr.value(QStringLiteral("eyeD")).toDouble(),
                                          pr.value(QStringLiteral("holeD")).toDouble(),
                                          pr.value(QStringLiteral("eyeAt")).toDouble(),
                                          pr.value(QStringLiteral("tail")).toDouble(),
                                          pr.value(QStringLiteral("cut")).toDouble(),
                                          pr.value(QStringLiteral("L")).toDouble(), origin, angleDeg, name);
        } else if (info.type == QLatin1String("MechPin") &&
                   pr.value(QStringLiteral("Kind")).toInt() == static_cast<int>(PinType::Spring)) {
            model.meshes << springPinParts(pr.value(QStringLiteral("outerD")).toDouble(),
                                           pr.value(QStringLiteral("innerD")).toDouble(),
                                           pr.value(QStringLiteral("endD")).toDouble(),
                                           pr.value(QStringLiteral("a")).toDouble(),
                                           pr.value(QStringLiteral("slot")).toDouble(),
                                           pr.value(QStringLiteral("L")).toDouble(), origin, angleDeg, name);
        } else if (info.type == QLatin1String("MechPin")) {
            model.meshes << pinParts(pr.value(QStringLiteral("d")).toDouble(),
                                     pr.value(QStringLiteral("L")).toDouble(),
                                     pr.value(QStringLiteral("baseChamfer")).toDouble(),
                                     pr.value(QStringLiteral("baseRound")).toDouble(),
                                     pr.value(QStringLiteral("tipChamfer")).toDouble(),
                                     pr.value(QStringLiteral("fit")).toString(), origin, angleDeg, name);
        }
        for (int m = firstMesh; m < model.meshes.size(); ++m)
            model.meshes[m].partId = id;
    }
    // 부품 배치(조립 1단계): 원본 축 메시를 놓은 자리로 옮기고(뒤집기면 좌우 반전) 배치 이름으로 넣는다
    {
        const QStringList ids = PartPlacement::placements(scene);
        for (int p = 0; p < ids.size(); ++p) {
            const SymbolInfo pinfo = reg->symbolInfo(ids.at(p));
            const QString src = pinfo.props.value(QStringLiteral("Source")).toString();
            if (!placedSources.contains(src))
                continue;
            const PlacedSource &s = placedSources[src];
            const QPointF at(pinfo.props.value(QStringLiteral("ox")).toDouble(),
                             pinfo.props.value(QStringLiteral("oy")).toDouble());
            const bool flip = pinfo.props.value(QStringLiteral("Flip")).toBool();
            QList<Model3DMeshPart> pp = placeParts(s.parts, s.name, pinfo.name, s.origin, s.length, at, flip, ids.at(p),
                                                   PartPlacement::placementZ(scene, ids.at(p)));
            // 부품 합치기로 판에 묶인 축 배치: 합치기 = "<A>_합침N", 빼기 = 메시 없음 (2026-12-03)
            if (!mergePlacedRevolve(scene, pp, ids.at(p), pinfo.name, mergeCount))
                continue;
            // [정면 단면으로 보기] 하우징 안의 베어링은 2D 단면처럼 절단면 앞쪽을 잘라 냄
            sectionPlacedParts(scene, pp, reg->symbolInfo(src).type, at, s.length);
            model.meshes << pp;
        }
    }
    // 단면 회전체 (해칭 방식·영역 방식 모두)
    const QMap<QString, SymbolInfo> &syms = reg->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = syms.constBegin(); it != syms.constEnd(); ++it)
        if (it.value().type == QLatin1String("MechRevolve")) {
            // 배치된 원본 축(부품도)에 끼워진 채 배치하지 않은 커버 등은 부품도의 일부 → 3D 에서 뺌
            if (PartPlacement::onPlacedShaftDrawing(scene, it.key()))
                continue;
            const int firstMesh = model.meshes.size();
            appendRevolve(model, scene, it.key(), it.value(), nameCount, forView);
            if (forView)                                // 보기 창은 커터를 빼지 않으므로 여기서 깎음 (윤곽 안쪽만 남기기)
                clipRevolveByOutlines(model, firstMesh, scene, it.key());
            for (int m = firstMesh; m < model.meshes.size(); ++m)
                model.meshes[m].partId = it.key();
            // 단면(해칭) 원기둥은 사각판 [정면 단면으로 보기] 처럼 축선(Z 0) 앞쪽 반을 잘라 낸다 (2026-12-05)
            //   축선 위 꼭짓점(Z 0)을 피해 아주 조금 앞(1e-3)에서 자르고, 뚜껑을 붙여 닫힌 입체로
            //   배치가 있는 원본은 아래에서 배치본마다 자름 (원본 메시는 배치본으로 옮겨 가므로)
            if (CylinderPart::isCylinder(scene, it.key()) && CylinderPart::paramsOf(scene, it.key()).section &&
                !PartPlacement::hasPlacements(scene, it.key()))
                clipPartsAboveZ(model.meshes, firstMesh, 0.0, true, 1e-4);
            // 배치가 있는 단면 회전체(커버 등, 조립 3단계): 원본 메시를 빼서 배치본마다 옮겨 넣는다
            PlacedSource src;
            if (model.meshes.size() > firstMesh && PartPlacement::hasPlacements(scene, it.key()) &&
                PartPlacement::sourceFrame(scene, it.key(), src.origin, src.length, nullptr, true)) {
                src.parts = model.meshes.mid(firstMesh);
                QString nm = it.value().name;
                const int n = nameCount.value(nm);
                if (n > 1)
                    nm += QStringLiteral("(%1)").arg(n);
                src.name = nm;
                while (model.meshes.size() > firstMesh)
                    model.meshes.removeLast();
                placedSources.insert(it.key(), src);
            }
        }
    // 배치가 있는 단면 회전체의 배치본 (위 배치 반복은 회전체보다 먼저 돌았으므로 여기서)
    QHash<QString, QString> placedRevolveMesh;          // 배치 → 본체 메시 이름 (측면도 파내기 커터를 옮겨 붙일 곳)
    {
        const QStringList ids = PartPlacement::placements(scene);
        for (int p = 0; p < ids.size(); ++p) {
            const SymbolInfo pinfo = reg->symbolInfo(ids.at(p));
            const QString src = pinfo.props.value(QStringLiteral("Source")).toString();
            if (!placedSources.contains(src) || reg->symbolInfo(src).type != QLatin1String("MechRevolve"))
                continue;
            const PlacedSource &s = placedSources[src];
            const QPointF at(pinfo.props.value(QStringLiteral("ox")).toDouble(),
                             pinfo.props.value(QStringLiteral("oy")).toDouble());
            QList<Model3DMeshPart> pp = placeParts(s.parts, s.name, pinfo.name, s.origin, s.length, at,
                                                   pinfo.props.value(QStringLiteral("Flip")).toBool(), ids.at(p),
                                                   PartPlacement::placementZ(scene, ids.at(p)));
            // 부품 합치기로 판에 묶인 원기둥·커버 배치: 합치기 = "<A>_합침N", 빼기 = 메시 없음 (2026-12-03)
            if (!mergePlacedRevolve(scene, pp, ids.at(p), pinfo.name, mergeCount))
                continue;
            // [정면 단면으로 보기] 하우징 안의 커버도 2D 단면처럼 절단면 앞쪽을 잘라 냄
            // 외형선 표시 원기둥은 축처럼 자르지 않음 (단면에서 자르지 않는 부품, 2026-12-03)
            sectionPlacedParts(scene, pp,
                               (CylinderPart::isCylinder(scene, src) && !CylinderPart::paramsOf(scene, src).section)
                                   ? QStringLiteral("MechShaft")
                                   : reg->symbolInfo(src).type,
                               at, s.length);
            // 단면(해칭) 원기둥 배치본: 판 하우징 밖이어도 그 배치 축선 높이에서 앞쪽 반을 잘라 냄 (2026-12-05)
            double zcSec = 0.0;
            if (CylinderPart::isCylinder(scene, src) && CylinderPart::paramsOf(scene, src).section &&
                !placedSectionZ(scene, at, s.length, zcSec))
                clipPartsAboveZ(pp, 0, PartPlacement::placementZ(scene, ids.at(p)), true, 1e-4);
            for (int m = 0; m < pp.size() && !placedRevolveMesh.contains(ids.at(p)); ++m)
                if (pp.at(m).cutterFor.isEmpty())
                    placedRevolveMesh.insert(ids.at(p), pp.at(m).name);
            model.meshes << pp;
        }
    }
    // 측면도 돌출: 합치기면 "<호스트>_합침N" (Blender 에서 호스트에 Union), 아니면 새 부품
    QHash<QString, int> addCount;                  // 모서리 R 살 붙이기 "_덧붙임N"
    // 모서리 R 이 만나는 곳: 안쪽 R 조각 범위 줄이기 + 연결 조각
    QHash<QString, QPair<double, double>> filletRanges;
    QList<FilletBlend> filletBlends;
    QList<FilletBall> filletBalls;
    QHash<QString, LeanTop> leanTops;              // 위 끝이 하우징 R 로 이어지는 기운 모서리 R
    filletCorners(scene, filletRanges, filletBlends, filletBalls, leanTops);
    QHash<QString, int> cutCount;
    QList<QPair<QString, ExtrudeInfo>> revolveCuts;   // 화면용: (판 묶음 A, 커터) — 합친 회전체 메시에서 뺄 것
    QList<Model3DMeshPart> cutParts;               // 파내기 커터 — 합치기 뒤에 빼도록 맨 끝에 넣음
    // 판 측면·보조 투상도 파내기 모음 — 고리 커터의 섬이 다른 파내기로 이미 비는지 볼 때 (fillCoveredIslands)
    QList<ExtrudeInfo> plateBossCuts;
    for (QMap<QString, SymbolInfo>::const_iterator it = syms.constBegin(); it != syms.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechExtrude") || !it.value().props.value(QStringLiteral("PlateBoss")).toBool() ||
            !it.value().props.value(QStringLiteral("Cut")).toBool())
            continue;
        ExtrudeInfo bc;
        if (ExtrudeFeature::resolve(scene, it.key(), bc) && isViewBossCut(bc))
            plateBossCuts << bc;
    }
    QHash<QString, Model3DMeshGroup> cutMarks;     // 호스트별 파낸 입구 표시 (3D 보기 창은 커터를 빼지 않음)
    // 화면용: 부품 합치기 빼기(Cutter)가 있는 묶음 A — 아래 루프에서는 건너뛰고 끝에서 Z 구간별 모양으로 만든다
    QSet<QString> slicedGroups;
    QHash<QString, QList<PlacedBore>> boreCache;   // 판 묶음 A → 합친 회전체 구멍 토막 (화면용 판 나누기)
    if (forView) {
        for (QMap<QString, SymbolInfo>::const_iterator it = syms.constBegin(); it != syms.constEnd(); ++it) {
            if (it.value().type != QLatin1String("MechExtrude"))
                continue;
            ExtrudeInfo bi;
            if (ExtrudeFeature::resolve(scene, it.key(), bi) && bi.standalone && bi.boolRole == ExtrudeInfo::BoolCutter &&
                reg->hasSymbol(bi.boolTarget))
                slicedGroups.insert(bi.boolTarget);
            // 판 측면·보조 투상도에서 붙인 파내기도 묶음 모양에 계산 (2026-12-08, 사용자 보고: 측면도 원 관통 파내기가
            //   3D 보기에 안 보였음 — 보기 창은 커터를 빼지 않아 입구 표시만 있었고, 빼기 판이 있는 묶음은 그마저 빠졌음)
            if (isViewBossCut(bi)) {
                QString host = bi.host;
                const QString into = reg->hasSymbol(host)
                                         ? reg->symbolInfo(host).props.value(QStringLiteral("BoolInto")).toString()
                                         : QString();
                if (!into.isEmpty() && reg->hasSymbol(into))
                    host = into;
                if (reg->hasSymbol(host))
                    slicedGroups.insert(host);
            }
            // 정면도(단면 외형)에서 넣은 모서리 R 도 묶음 모양에 계산 — 3D 보기 창은 커터를 빼지 않아
            //   Blender 에만 R 이 보였음 (2026-12-01)
            //   측면·평면·단면 평면에서 넣은 바깥 R(깎기)도 같은 이유로 묶음 모양에 계산 (2026-12-05, 사용자 보고:
            //   단면 평면에서 넣은 받침판 모서리 R13 이 3D 보기에 안 보였음)
            if (it.value().props.value(QStringLiteral("FilletFront")).toBool() || isSideCutFillet(it.value().props)) {
                QString host = it.value().props.value(QStringLiteral("Host")).toString();
                const QString into = reg->hasSymbol(host)
                                         ? reg->symbolInfo(host).props.value(QStringLiteral("BoolInto")).toString()
                                         : QString();
                if (!into.isEmpty() && reg->hasSymbol(into))
                    host = into;
                if (reg->hasSymbol(host))
                    slicedGroups.insert(host);
            }
            // 판 부품 배치가 지나가는 판도 빼기가 있는 묶음 — 화면용은 Z 구간 모양으로
            if (!PartPlacement::prismMembers(scene, it.key()).isEmpty())
                slicedGroups.insert(it.key());
        }
    }
    for (QMap<QString, SymbolInfo>::const_iterator it = syms.constBegin(); it != syms.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechExtrude"))
            continue;
        ExtrudeInfo ei;
        if (!ExtrudeFeature::resolve(scene, it.key(), ei))
            continue;
        if (ei.filletPath) {
            // 둘레 R: 경로를 따라 쓸어 깎는 커터 (Blender 빼기)
            if (!reg->hasSymbol(ei.host))
                continue;
            const QString hostName = reg->symbolInfo(ei.host).name;
            Model3DMeshPart cp;
            // 기운 모서리 R 은 곧은 모서리 R 처럼 "_R깎기" (판을 합친 뒤, 합친 회전체를 더하기 전에 뺌)
            cp.name = hostName + (ei.filletLean ? QStringLiteral("_R깎기") : QStringLiteral("_파내기")) +
                      QString::number(++cutCount[hostName]);
            cp.type = QStringLiteral("Cutter");
            cp.cutterFor = hostName;
            cp.partId = ei.host;
            Model3DMeshGroup g;
            g.material = QStringLiteral("Cutter");
            g.tris = ei.filletLean ? leanSweepTris(ei)
                                   : pathSweepTris(ei.filletPathPts, ei.filletPathClosed, ei.filletZ, ei.filletDz, ei.filletR);
            cp.groups << g;
            if (!g.tris.isEmpty())
                cutParts << cp;
            if (ei.filletLean && leanTops.contains(it.key())) {     // 위 끝: 하우징 R 과 만나는 각진 토막
                const LeanTop top = leanTops.value(it.key());
                cp.name = hostName + QStringLiteral("_R깎기") + QString::number(++cutCount[hostName]);
                cp.groups[0].tris = leanSweepTris(ei, &top);
                cutParts << cp;
            }
            continue;
        }
        if (filletRanges.contains(it.key())) {          // 세로 R 과 만나는 안쪽 R: 둥근 면 접점까지만
            ei.x0 = filletRanges.value(it.key()).first;
            ei.x1 = filletRanges.value(it.key()).second;
            if (ei.x1 - ei.x0 < 1e-6)
                continue;
        }
        if (!slicedGroups.isEmpty() && ei.standalone && !ei.cut) {
            const bool member = ei.boolRole == ExtrudeInfo::BoolMerged || ei.boolRole == ExtrudeInfo::BoolCutter ||
                                ei.boolRole == ExtrudeInfo::BoolConsumed;
            if (slicedGroups.contains(member ? ei.boolTarget : it.key()))
                continue;                               // 묶음 전체를 끝에서 Z 구간별로
        }
        if (ei.cut) {
            if (!reg->hasSymbol(ei.host))
                continue;
            const QString hostName = reg->symbolInfo(ei.host).name;
            const bool plate = ei.plateBoss || ei.plateFront;
            // 윤곽 안쪽만 남기기 (2026-12-27): 부품보다 큰 원판에서 윤곽을 뺀 커터 — 겉면에 껍질이 남지 않음
            if (ei.keepInside) {
                if (forView && reg->symbolInfo(ei.host).type == QLatin1String("MechRevolve"))
                    continue;                           // 보기 창 메시는 이미 깎았음 (clipRevolveByOutlines)
                QList<RevolveLoop> hl;
                QPointF ho;
                double ha = 0.0;
                QString hn;
                if (!revolveSection(scene, ei.host, hl, ho, ha, hn))
                    continue;
                double xmin = 1e300, xmax = -1e300;
                for (int l = 0; l < hl.size(); ++l)
                    for (int k = 0; k < hl.at(l).pts.size(); ++k) {
                        xmin = std::min(xmin, hl.at(l).pts.at(k).x());
                        xmax = std::max(xmax, hl.at(l).pts.at(k).x());
                    }
                ExtrudeInfo k = ei;
                k.rings = OutlineKeep::cutterRings(ei, hl);
                if (ei.x0 < xmin + 1e-6)
                    k.x0 -= kCutterOver;                // 부품 끝에 닿는 쪽만 더 내밂
                if (ei.x1 > xmax - 1e-6)
                    k.x1 += kCutterOver;
                if (k.rings.isEmpty())
                    continue;
                Model3DMeshPart kp = extrudePart(k, hostName + QStringLiteral("_파내기") + QString::number(++cutCount[hostName]));
                kp.type = QStringLiteral("Cutter");
                kp.cutterFor = hostName;
                kp.partId = ei.host;
                for (int g = 0; g < kp.groups.size(); ++g)
                    kp.groups[g].material = QStringLiteral("Cutter");
                cutParts << kp;
                continue;
            }
            // 커터는 열린 쪽(관통이면 양쪽)으로 조금 더 내밀어 불리언이 면에 걸리지 않게
            ExtrudeInfo c = ei;
            bool openLo = false, openHi = false;
            if (plate) {
                openHi = true;
                openLo = ei.through;
            } else if (ei.offset <= 1e-6) {
                openLo = (ei.viewKind == ProjectionView::Left);
                openHi = !openLo;
            }
            if (openLo)
                c.x0 -= kCutterOver;
            if (openHi)
                c.x1 += kCutterOver;
            // 단면 변이 바깥면과 겹치면 그쪽으로 관통. 모서리 R 조각은 빼기 — 단면이 이미 바깥으로 조금 내밀어져 있고,
            //   판 덩어리 맨 바깥 모서리(받침판 꼭짓점 등)의 R 은 호 끝점이 밀려나 단면 고리가 꼬여 뚜껑이 깨진 열린
            //   커터가 되어 Blender 빼기가 하우징 전체를 지웠음 (R 조각만 남음, 2026-12-01)
            if (ei.plateBoss && !ei.edgeFillet)
                openCutterAtOuterFaces(scene, ei, c);
            if (isViewBossCut(ei))
                fillCoveredIslands(c, ei, plateBossCuts);
            // 바깥 모서리 R 커터: 바깥(빈 곳) 두 변을 0.3 내밂 (합친 판 겹침 0.1 보다 넉넉히, 이웃 재료는 안 닿게 작게)
            //   (2026-12-05, 사용자 보고: Blender 모서리에 작은 홈 — 합친 받침판은 윗면이 위 리브와 겹치게 0.1 올라가
            //    있어, 0.05 만 내민 곧은 커터는 0.05 두께 턱을 남기고 0.8 내민 감김 커터와 만나는 곳에 단차가 생겼음)
            if (ei.edgeFillet && !ei.filletPath && !ei.filletFree && ei.filletR > 1e-9)
                c.rings = QList<QPolygonF>{ei.filletChamfer
                                               ? PlateView::chamferRing(ei.filletS, ei.filletZ, ei.filletDs, ei.filletDz,
                                                                        ei.chamferS, ei.chamferZ, 0.3)   // 모서리 C
                                               : PlateView::filletRing(ei.filletS, ei.filletZ, ei.filletDs, ei.filletDz,
                                                                       ei.filletR, 0.3)};
            // 벽 끝 바닥 R 이 둥근 모서리를 따라 도는 곳: 커터를 받침 윗면까지 내리고(받침판은 안 파게 더 내밀지 않음),
            //   고리로 만든 바닥 R 의 각진 토막을 깎는다 — 그 자리는 연결 조각(_덧붙임)이 채움 (2026-12-24)
            PlateView::FlareWrap fw;
            if (ei.edgeFillet && PlateView::flareWrapOf(scene, ei, fw)) {
                c.x0 = fw.base;
                ExtrudeInfo stub = ei;
                stub.x0 = fw.base;
                stub.x1 = fw.top + 0.02;
                const double so = -ei.filletDs, zo = -ei.filletDz;   // 바깥쪽 방향
                QPolygonF q;
                q << QPointF(ei.filletS, ei.filletZ + zo * 0.3) << QPointF(ei.filletS + so * (fw.flare + 0.3), ei.filletZ + zo * 0.3)
                  << QPointF(ei.filletS + so * (fw.flare + 0.3), ei.filletZ - zo * (ei.filletR - 0.02))
                  << QPointF(ei.filletS, ei.filletZ - zo * (ei.filletR - 0.02));
                if (signedArea(q) < 0.0)
                    std::reverse(q.begin(), q.end());
                stub.rings = QList<QPolygonF>{q};
                Model3DMeshPart sp = extrudePart(stub, hostName + QStringLiteral("_R깎기") + QString::number(++cutCount[hostName]));
                sp.type = QStringLiteral("Cutter");
                sp.cutterFor = hostName;
                sp.partId = ei.host;
                for (int g = 0; g < sp.groups.size(); ++g)
                    sp.groups[g].material = QStringLiteral("Cutter");
                cutParts << sp;
            }
            // 측면·평면에서 넣은 바깥 모서리 R(깎기)은 "<호스트>_R깎기N" — Blender 에서 판들을 합친 뒤, 합친 회전체(하우징)를
            //   더하기 전에 뺀다. 판 모서리를 둥글게 하는 커터가 그 모서리 끝에 붙은 하우징까지 파지 않게 (3D 보기와 같은 결과)
            const bool plateEdgeR = ei.edgeFillet && !ei.filletFront && !ei.filletPath && !ei.filletFree;
            Model3DMeshPart cp = extrudePart(c, hostName + (plateEdgeR ? QStringLiteral("_R깎기") : QStringLiteral("_파내기")) +
                                                    QString::number(++cutCount[hostName]));
            cp.type = QStringLiteral("Cutter");
            cp.cutterFor = hostName;
            cp.partId = ei.host;
            for (int g = 0; g < cp.groups.size(); ++g)
                cp.groups[g].material = QStringLiteral("Cutter");
            cutParts << cp;
            // 화면용: 이 판(또는 이 판을 합친 A)에 합친 회전체에서도 같은 커터를 뺌 (맨 끝에서)
            if (forView && plate && !ei.edgeFillet && !ei.filletPath && !ei.filletFront) {
                const QString into = reg->symbolInfo(ei.host).props.value(QStringLiteral("BoolInto")).toString();
                revolveCuts << QPair<QString, ExtrudeInfo>((!into.isEmpty() && reg->hasSymbol(into)) ? into : ei.host, c);
            }
            // 입구 표시: 열린 면에 얇은 판 (모서리 R 은 입구가 아니므로 없음)
            const double opens[2] = {ei.x0, ei.x1};
            const bool isOpen[2] = {openLo, openHi};
            const bool edgeFillet = it.value().props.value(QStringLiteral("EdgeFillet")).toBool();
            for (int o = 0; o < 2; ++o) {
                if (!isOpen[o] || edgeFillet)
                    continue;
                ExtrudeInfo mk = ei;
                mk.x0 = opens[o] - 0.03;
                mk.x1 = opens[o] + 0.03;
                const Model3DMeshPart mp = extrudePart(mk, QString());
                Model3DMeshGroup &mg = cutMarks[ei.host];
                mg.material = QStringLiteral("Keyway");
                for (int g = 0; g < mp.groups.size(); ++g)
                    mg.tris += mp.groups.at(g).tris;
            }
            continue;
        }
        // 부품 합치기의 B(도구) 판: A 모양에 계산됨 → 안 그림 / Z 가 달라 빼기 → A 의 커터 / 합치기 → A 의 합침
        if (ei.boolRole == ExtrudeInfo::BoolConsumed && reg->hasSymbol(ei.boolTarget))
            continue;
        // 합친 부품이 [정면 단면으로 보기]면 3D 도 절단면(평면도 깊이 가운데)에서 앞쪽 반을 잘라 속을 보여 줌
        //   (사용자 요청 2026-11-28) — 판 Z 범위를 절단면까지로 줄임. 절단면보다 앞에만 있는 판은 빠짐
        if (ei.standalone && ei.boolRole != ExtrudeInfo::BoolCutter) {
            const QString grp = (ei.boolRole == ExtrudeInfo::BoolMerged && reg->hasSymbol(ei.boolTarget)) ? ei.boolTarget
                                                                                                           : it.key();
            if (reg->symbolInfo(grp).props.value(QStringLiteral("FrontSection")).toBool()) {
                double zMid = 0.0;
                if (BoolMenu::frontSectionDepth(scene, grp, zMid)) {
                    if (ei.x0 >= zMid - 1e-6)
                        continue;
                    ei.x1 = std::min(ei.x1, zMid);
                }
            }
        }
        if (ei.boolRole == ExtrudeInfo::BoolCutter && reg->hasSymbol(ei.boolTarget)) {
            const QString aName = reg->symbolInfo(ei.boolTarget).name;
            ExtrudeInfo c = ei;
            c.rings.clear();
            for (int r = 0; r < ei.rings.size(); ++r)
                if (signedArea(ei.rings.at(r)) > 0.0)
                    c.rings << ei.rings.at(r);
            // 재료 면과 딱 맞는 변·면은 조금 내밀어 Blender 불리언이 얇은 막을 남기지 않게
            {
                QPainterPath mat;
                ExtrudeInfo ea;
                if (ExtrudeFeature::resolve(scene, ei.boolTarget, ea))
                    mat = ExtrudeFeature::ringsPath(ea.rings);
                for (QMap<QString, SymbolInfo>::const_iterator jt = syms.constBegin(); jt != syms.constEnd(); ++jt) {
                    if (jt.value().type != QLatin1String("MechExtrude") ||
                        jt.value().props.value(QStringLiteral("BoolInto")).toString() != ei.boolTarget)
                        continue;
                    ExtrudeInfo bi;
                    if (ExtrudeFeature::resolve(scene, jt.key(), bi) && bi.boolRole == ExtrudeInfo::BoolMerged)
                        mat = mat.isEmpty() ? ExtrudeFeature::ringsPath(bi.rings)
                                            : mat.united(ExtrudeFeature::ringsPath(bi.rings));
                }
                if (!mat.isEmpty())
                    c.rings = pushCutterOut(c.rings, mat, kCutterOver);
                double g0 = 0.0, g1 = 0.0;
                if (ExtrudeFeature::groupZRange(scene, ei.boolTarget, g0, g1)) {
                    if (c.x0 <= g0 + 1e-6)
                        c.x0 -= kCutterOver;
                    if (c.x1 >= g1 - 1e-6)
                        c.x1 += kCutterOver;
                }
            }
            Model3DMeshPart cp = extrudePart(c, aName + QStringLiteral("_파내기") + QString::number(++cutCount[aName]));
            cp.type = QStringLiteral("Cutter");
            cp.cutterFor = aName;
            cp.partId = ei.boolTarget;
            for (int g = 0; g < cp.groups.size(); ++g)
                cp.groups[g].material = QStringLiteral("Cutter");
            cutParts << cp;
            continue;
        }
        if (ei.boolRole == ExtrudeInfo::BoolMerged && reg->hasSymbol(ei.boolTarget)) {
            ei.merge = true;
            ei.host = ei.boolTarget;                    // 아래에서 "<A>_합침N" 으로
        }
        QString pname;
        if (ei.edgeFillet && !ei.cut && reg->hasSymbol(ei.host)) {
            // 모서리 R 살 붙이기: 빼기(세로 R 커터 등) 뒤 맨 나중에 더함 → "_덧붙임N"
            const QString hostName = reg->symbolInfo(ei.host).name;
            pname = hostName + QStringLiteral("_덧붙임") + QString::number(++addCount[hostName]);
        } else if (ei.merge && reg->hasSymbol(ei.host)) {
            const QString hostName = reg->symbolInfo(ei.host).name;
            pname = hostName + QStringLiteral("_합침") + QString::number(++mergeCount[hostName]);
        } else {
            pname = it.value().name;
            const int n = ++nameCount[pname];
            if (n > 1)
                pname += QStringLiteral("(%1)").arg(n);
        }
        // 단독 돌출 본체는 바깥 고리만 (섬 = 관통 구멍은 구멍 커터로 빼서 닫힌 입체 유지)
        ExtrudeInfo solid = ei;
        if (ei.standalone) {
            solid.rings.clear();
            for (int r = 0; r < ei.rings.size(); ++r)
                if (signedArea(ei.rings.at(r)) > 0.0)
                    solid.rings << ei.rings.at(r);
        }
        // 부품 합치기로 붙은 판 B: A(와 다른 합친 판)에 면으로만 맞닿은 변을 A 속으로 살짝 밀어 넣어 겹치게 함
        //   — Blender 에서 합친 뒤 빼기가 맞닿은 면 때문에 깨지지 않게 (Z 범위가 겹치는 판만 재료로 봄)
        if (ei.standalone && ei.boolRole == ExtrudeInfo::BoolMerged && reg->hasSymbol(ei.boolTarget)) {
            QPainterPath host;
            ExtrudeInfo ea;
            if (ExtrudeFeature::resolve(scene, ei.boolTarget, ea) && ea.x0 < solid.x1 && ea.x1 > solid.x0)
                host = ExtrudeFeature::ringsPath(ea.rings);
            for (QMap<QString, SymbolInfo>::const_iterator jt = syms.constBegin(); jt != syms.constEnd(); ++jt) {
                if (jt.key() == it.key() || jt.value().type != QLatin1String("MechExtrude") ||
                    jt.value().props.value(QStringLiteral("BoolInto")).toString() != ei.boolTarget)
                    continue;
                ExtrudeInfo bi;
                if (ExtrudeFeature::resolve(scene, jt.key(), bi) && bi.boolRole == ExtrudeInfo::BoolMerged &&
                    bi.x0 < solid.x1 && bi.x1 > solid.x0)
                    host = host.isEmpty() ? ExtrudeFeature::ringsPath(bi.rings)
                                          : host.united(ExtrudeFeature::ringsPath(bi.rings));
            }
            if (!host.isEmpty())
                solid.rings = pushMergedIntoHost(solid.rings, host, kMergeOver);
        }
        // 판 돌기·모서리 R 조각: 판 묶음이 [정면 단면으로 보기]면 판처럼 절단면(Z = zMid) 앞쪽을 잘라 냄
        //   (예전엔 판만 잘려 앞면 쪽 R 조각이 허공에 떠 보였음). 메시를 자르면 뚜껑 꼭짓점이 옆면과 안 맞아
        //   열린 메시가 되고 Blender Manifold 합치기가 빈 결과(하우징이 통째로 사라짐)를 내므로,
        //   입체를 만들기 전에 단면(돌기: s, Z 고리) 또는 Z 범위(정면 R)를 줄인다
        double roundClip = 1e30;                        // 원형 돌기 R 메시: 이 Z 앞쪽을 잘라 냄
        if ((ei.plateBoss || ei.edgeFillet) && reg->hasSymbol(ei.host)) {
            QString grp = ei.host;
            const QString into = reg->symbolInfo(grp).props.value(QStringLiteral("BoolInto")).toString();
            if (!into.isEmpty() && reg->hasSymbol(into))
                grp = into;
            double zMid = 0.0;
            if (reg->symbolInfo(grp).props.value(QStringLiteral("FrontSection")).toBool() &&
                BoolMenu::frontSectionDepth(scene, grp, zMid)) {
                if (solid.standalone) {
                    if (solid.x0 >= zMid - 1e-6)
                        continue;                       // 절단면 앞에만 있는 조각 — 없음
                    solid.x1 = std::min(solid.x1, zMid);
                } else {
                    QPainterPath keep;
                    keep.addRect(QRectF(-1e7, -1e7, 2e7, zMid + 1e7));   // 고리 좌표 y = Z ≤ zMid
                    const QList<QPolygonF> rr = orientedRings(ExtrudeFeature::ringsPath(solid.rings).intersected(keep));
                    if (rr.isEmpty())
                        continue;
                    solid.rings = rr;
                    roundClip = zMid;
                }
            }
        }
        // 합친 회전체에 맞닿은 판(다리)은 남은 둥근 면까지 이음 — 평평한 끝면과 사이에 틈이 남지 않게 (2026-12-28)
        if (solid.standalone && !solid.plateFront && !solid.edgeFillet)
            PartPlacement::growIntoRevolves(scene, ei.boolRole == ExtrudeInfo::BoolMerged ? ei.boolTarget : it.key(), solid);
        Model3DMeshPart ep = extrudePart(solid, pname);
        if ((ei.footR > 0.0 || ei.topR > 0.0) && !ep.groups.isEmpty()) {
            // 원형 돌기의 바닥 R·윗변 R: 옆모습을 돌린 둥근 면 (2026-12-28)
            const QVector<QVector3D> tris = roundBossTris(ei, roundClip);
            if (!tris.isEmpty())
                ep.groups[0].tris = tris;
        }
        // 화면용: 합친 회전체의 구멍을 지나는 판(A·합친 판 B)은 구멍 자리를 비운 모양으로 (2026-12-04)
        if (forView && ei.standalone && !ei.cut && !ei.plateBoss && !ei.plateFront && !ei.edgeFillet &&
            !ep.groups.isEmpty()) {
            const QString grp = (ei.boolRole == ExtrudeInfo::BoolMerged && reg->hasSymbol(ei.boolTarget)) ? ei.boolTarget
                                                                                                           : it.key();
            if (!boreCache.contains(grp))
                boreCache.insert(grp, PartPlacement::boresOf(scene, grp));
            const QList<PlacedBore> bores = boreCache.value(grp);
            if (!bores.isEmpty()) {
                bool changed = false;
                const QVector<QVector3D> tris = prismMinusBores(solid, bores, changed);
                if (changed)
                    ep.groups[0].tris = tris;
            }
        }
        ep.partId = (ei.merge && reg->hasSymbol(ei.host)) ? ei.host : it.key();   // 합침은 호스트를 따라감
        QList<Model3DMeshPart> cutters;
        if (ei.standalone) {
            // 단독 돌출(판·블록): 공간 안의 구멍R·구멍P → Z 방향 구멍
            Model3DMeshGroup mark;
            mark.material = QStringLiteral("Keyway");
            cutters = plateHoleCutters(scene, it.key(), ei, pname, mark);
            if (!mark.tris.isEmpty())
                ep.groups << mark;
            for (int c = 0; c < cutters.size(); ++c)
                cutters[c].partId = ep.partId;
        } else if (!ei.plateBoss && !ei.plateFront) {
            // 회전체에 붙은 돌출(받침대): 회전체 보조 투상도에 놓은 구멍 → 이 돌출 메시에서 뺌
            //   (합침이면 "<호스트>_합침N_구멍커터" — Blender 에서 합침 객체에 먼저 빼고 호스트에 합친다)
            Model3DMeshGroup mark;
            mark.material = QStringLiteral("Keyway");
            cutters = hostExtrudeHoleCutters(scene, it.key(), ei, pname, mark);
            if (!mark.tris.isEmpty())
                ep.groups << mark;
            for (int c = 0; c < cutters.size(); ++c)
                cutters[c].partId = ep.partId;
        }
        model.meshes << ep;
        model.meshes << cutters;
    }
    // 파낸 입구 표시는 호스트 본체 메시에, 파내기 커터는 맨 끝에
    for (QHash<QString, Model3DMeshGroup>::const_iterator mk = cutMarks.constBegin(); mk != cutMarks.constEnd(); ++mk)
        for (int m = 0; m < model.meshes.size(); ++m)
            if (model.meshes.at(m).partId == mk.key() && model.meshes.at(m).cutterFor.isEmpty() &&
                !model.meshes.at(m).name.contains(QStringLiteral("합침")) &&     // _합침·_회전합침
                !model.meshes.at(m).name.contains(QStringLiteral("_덧붙임"))) {
                model.meshes[m].groups << mk.value();
                break;
            }
    // 화면용 Z 구간 모양: 판 경계 Z 마다 자르고, 구간 가운데 Z 에서 (합친 판들의 합 − 빼기 판) 을 그 구간 두께로 세움
    for (QSet<QString>::const_iterator g = slicedGroups.constBegin(); g != slicedGroups.constEnd(); ++g) {
        ExtrudeInfo ea;
        if (!ExtrudeFeature::resolve(scene, *g, ea) || ea.rings.isEmpty())
            continue;
        struct Slab {
            QPainterPath path;
            double z0, z1;
            bool cutter;
            bool sideCut = false;   // 측면·평면 바깥 R 자리(r×r 사각)를 빼는 조각 — 남는 살 찾기에서는 빼고 봄
            // 정면도에서 넣은 안쪽 모서리 R(붙이는 조각) — 빼기 판을 모두 뺀 뒤에 붙인다 (2026-12-05, 투상8.cdb:
            //   파내기로 생긴 안쪽 모서리의 R 조각이 그 파내기 판 속에 있어 먼저 붙이면 다시 깎여 없어졌음)
            bool filletAdd = false;
            bool ball = false;      // 구 모서리 꼭짓점 정육면체 (1/8 구 살을 따로 넣음) — 모서리 R 기둥 윤곽에서도 뺌
        };
        QList<Slab> slabs;
        slabs << Slab{ExtrudeFeature::ringsPath(ea.rings), ea.x0, ea.x1, false};
        for (QMap<QString, SymbolInfo>::const_iterator it = syms.constBegin(); it != syms.constEnd(); ++it) {
            if (it.value().type != QLatin1String("MechExtrude") ||
                it.value().props.value(QStringLiteral("BoolInto")).toString() != *g)
                continue;
            ExtrudeInfo bi;
            if (!ExtrudeFeature::resolve(scene, it.key(), bi) || bi.rings.isEmpty())
                continue;
            if (bi.boolRole == ExtrudeInfo::BoolMerged || bi.boolRole == ExtrudeInfo::BoolCutter)
                slabs << Slab{ExtrudeFeature::ringsPath(bi.rings), bi.x0, bi.x1, bi.boolRole == ExtrudeInfo::BoolCutter};
        }
        // 정면 모서리 R 조각 (바깥 = 빼기, 안쪽 = 더하기) — 주인이 A 또는 A 에 합친 판
        for (QMap<QString, SymbolInfo>::const_iterator it = syms.constBegin(); it != syms.constEnd(); ++it) {
            const QMap<QString, QVariant> &fp = it.value().props;
            if (it.value().type != QLatin1String("MechExtrude") || !fp.value(QStringLiteral("FilletFront")).toBool())
                continue;
            const QString host = fp.value(QStringLiteral("Host")).toString();
            if (host != *g && !(reg->hasSymbol(host) &&
                                reg->symbolInfo(host).props.value(QStringLiteral("BoolInto")).toString() == *g))
                continue;
            ExtrudeInfo fi;
            if (!ExtrudeFeature::resolve(scene, it.key(), fi) || fi.rings.isEmpty())
                continue;
            Slab fs{ExtrudeFeature::ringsPath(fi.rings), fi.x0, fi.x1, fi.cut};
            fs.filletAdd = !fi.cut;
            slabs << fs;
        }
        // 판 측면·보조 투상도 파내기 = 빼기 (정면 단면과 같은 Z 띠 조각, 2026-12-08)
        for (QMap<QString, SymbolInfo>::const_iterator it = syms.constBegin(); it != syms.constEnd(); ++it) {
            if (it.value().type != QLatin1String("MechExtrude") ||
                !it.value().props.value(QStringLiteral("PlateBoss")).toBool())
                continue;
            ExtrudeInfo ci;
            if (!ExtrudeFeature::resolve(scene, it.key(), ci) || !isViewBossCut(ci))
                continue;
            if (ci.host != *g && !(reg->hasSymbol(ci.host) &&
                                   reg->symbolInfo(ci.host).props.value(QStringLiteral("BoolInto")).toString() == *g))
                continue;
            // 고리 섬이 다른 파내기로 이미 비면 메움 — 섬 원과 관통 구멍 원이 딱 겹치면 경로 빼기가 깨져
            //   관통 구멍이 막히고 점 조각이 남았음 (2026-12-08)
            {
                ExtrudeInfo filled = ci;
                fillCoveredIslands(filled, ci, plateBossCuts);
                ci.rings = filled.rings;
            }
            QList<QPainterPath> bp;
            QList<double> bz0, bz1;
            BoolMenu::bossBands(ci, bp, bz0, bz1);
            for (int k = 0; k < bp.size(); ++k)
                slabs << Slab{bp.at(k), bz0.at(k), bz1.at(k), true};
        }
        // 이 판을 지나가는 판 부품 배치 = 빼기
        {
            const QList<ExtrudeInfo> pcs = PartPlacement::prismMembers(scene, *g);
            for (int i = 0; i < pcs.size(); ++i)
                slabs << Slab{ExtrudeFeature::ringsPath(pcs.at(i).rings), pcs.at(i).x0, pcs.at(i).x1,
                              pcs.at(i).boolRole == ExtrudeInfo::BoolCutter};
        }
        // 정면 단면이면 앞쪽 반은 잘라 냄 (위 루프의 판 자르기와 같은 기준)
        double zTop = 1e300;
        if (reg->symbolInfo(*g).props.value(QStringLiteral("FrontSection")).toBool()) {
            double zMid = 0.0;
            if (BoolMenu::frontSectionDepth(scene, *g, zMid))
                zTop = zMid;
        }
        // 측면·평면·단면 평면에서 넣은 바깥 R(깎기) — 모서리가 Z 방향이 아니라 Z 구간 모양으로는 둥글게 못 깎음
        //   (2026-12-05). R 이 들어가는 r×r 사각(재료 속)을 Z 구간 재료에서 빼고(아래 Z 구간 계산),
        //   남는 살(사각 − R 조각)은 모서리 방향 기둥으로 따로 세운다. 기둥 길이는 그 자리에 재료가 있는 구간만
        QList<ExtrudeInfo> sideCuts;
        for (QMap<QString, SymbolInfo>::const_iterator it = syms.constBegin(); it != syms.constEnd(); ++it) {
            if (it.value().type != QLatin1String("MechExtrude") || !isSideCutFillet(it.value().props))
                continue;
            const QString host = it.value().props.value(QStringLiteral("Host")).toString();
            if (host != *g && !(reg->hasSymbol(host) &&
                                reg->symbolInfo(host).props.value(QStringLiteral("BoolInto")).toString() == *g))
                continue;
            ExtrudeInfo fi;
            if (!ExtrudeFeature::resolve(scene, it.key(), fi) || fi.rings.isEmpty() || !fi.cut || fi.filletR <= 1e-9)
                continue;
            // 벽 끝 바닥 R 이 둥근 모서리를 따라 도는 곳 (2026-12-24, Blender 커터와 같은 규칙): R 을 받침 윗면까지 내리고
            //   고리로 만든 바닥 R 의 각진 토막을 뺌 (그 자리는 연결 조각이 채움)
            PlateView::FlareWrap fw;
            if (PlateView::flareWrapOf(scene, fi, fw)) {
                fi.x0 = fw.base;
                QPointF n, u;
                sideFilletAxes(fi, n, u);
                const double s0 = fi.filletS, s1 = fi.filletS - fi.filletDs * (fw.flare + 0.05);
                QPolygonF q;
                q << fi.a0 + u * s0 + n * fw.base << fi.a0 + u * s1 + n * fw.base << fi.a0 + u * s1 + n * (fw.top + 0.02)
                  << fi.a0 + u * s0 + n * (fw.top + 0.02);
                QPainterPath qp;
                qp.addPolygon(q);
                qp.closeSubpath();
                Slab st{qp, 0.0, 0.0, true};
                sideFilletZRange(fi, st.z0, st.z1);
                st.sideCut = true;
                slabs << st;
            }
            Slab sb{sideFilletFootprint(fi), 0.0, 0.0, true};
            sideFilletZRange(fi, sb.z0, sb.z1);
            sb.sideCut = true;
            slabs << sb;
            sideCuts << fi;
        }
        // 바깥 R 세 개가 만나는 꼭짓점(구 모서리, filletCorners 의 FilletBall — Blender 는 정육면체 − 1/8 구 커터로 뺌)
        //   (2026-12-06) Z 구간 모양에서 꼭짓점 정육면체(R×R×R)를 빼고 1/8 구 살을 따로 넣음.
        //   예전엔 이 정육면체가 그대로 남아(모서리 R 기둥은 기록 범위 x0~x1 까지만) 꼭짓점이 각진 날개처럼 튀어나왔음
        for (int i = 0; i < filletBalls.size(); ++i) {
            const FilletBall &b = filletBalls.at(i);
            if (!reg->hasSymbol(b.host))
                continue;
            QString grp = b.host;
            const QString into = reg->symbolInfo(grp).props.value(QStringLiteral("BoolInto")).toString();
            if (!into.isEmpty() && reg->hasSymbol(into))
                grp = into;
            if (grp != *g)
                continue;
            const QVector3D Q = b.P + b.s * float(b.r);   // 정육면체 맞은편 꼭짓점 (= 구 중심)
            const QVector3D Po = b.P - b.s * 0.05f;      // 바깥 면 쪽은 조금 내밂 (기록 위치 오차로 얇은 판이 남지 않게)
            QPainterPath cube;
            cube.addRect(QRectF(QPointF(Po.x(), Po.y()), QPointF(Q.x(), Q.y())).normalized());
            Slab cs{cube, std::min(b.P.z(), Q.z()), std::max(b.P.z(), Q.z()), true};
            cs.sideCut = true;                  // 모서리 R 기둥 윤곽에서는 아래에서 따로 뺌
            cs.ball = true;
            slabs << cs;
            if (std::min(b.P.z(), Q.z()) > zTop - 1e-4)
                continue;                       // 정면 단면: 절단면 앞 꼭짓점은 살도 없음
            QVector<QVector3D> tris = ballSolidTris(b);
            bool front = false;
            for (int k = 0; k < tris.size() && !front; ++k)
                front = tris.at(k).z() > zTop + 1e-4;
            if (front)
                continue;
            Model3DMeshPart bp;
            bp.name = reg->symbolInfo(*g).name;
            bp.type = QStringLiteral("MechExtrude");
            bp.partId = *g;
            Model3DMeshGroup mg;
            mg.material = QStringLiteral("Steel");
            mg.tris = tris;
            bp.groups << mg;
            model.meshes << bp;
        }
        for (int i = 0; i < sideCuts.size(); ++i) {
            const ExtrudeInfo &fi = sideCuts.at(i);
            // 남는 살을 세울 구간: 모서리 방향으로 재료(합친 판 − 빼기 판)가 있는 곳
            //   R 사각 Z 범위를 여러 깊이(zq)로 나눠 깊이마다 재료 윤곽을 잼 (2026-12-06: 예전엔 가운데 깊이 하나만 봐서
            //   다른 바깥 R 과 만나는 모서리에서 기둥이 그 R 의 깊이별 윤곽보다 길게 남아 혹처럼 튀어나왔음)
            double zc0 = 0.0, zc1 = 0.0;
            sideFilletZRange(fi, zc0, zc1);
            const double zm = 0.5 * (zc0 + zc1);
            const int nZ = sideRestGridCount(fi);
            const double zEps = std::min(1e-2, (zc1 - zc0) * 1e-3);
            QList<double> zNodes;   // 마지막 = 가운데 깊이 (구간 대응 기준)
            for (int q = 0; q <= nZ; ++q)
                zNodes << std::clamp(zc0 + (zc1 - zc0) * q / nZ, zc0 + zEps, zc1 - zEps);
            zNodes << zm;
            QList<QPainterPath> mats;
            for (int zi = 0; zi < zNodes.size(); ++zi) {
                const double zq = zNodes.at(zi);
                QPainterPath mat;
                for (int k = 0; k < slabs.size(); ++k)
                    if (!slabs.at(k).cutter && !slabs.at(k).filletAdd && slabs.at(k).z0 < zq && slabs.at(k).z1 > zq)
                        mat = mat.isEmpty() ? slabs.at(k).path : mat.united(slabs.at(k).path);
                for (int k = 0; k < slabs.size(); ++k)
                    if (slabs.at(k).cutter && !slabs.at(k).sideCut && slabs.at(k).z0 < zq && slabs.at(k).z1 > zq)
                        mat = mat.subtracted(slabs.at(k).path);
                for (int k = 0; k < slabs.size() && !mat.isEmpty(); ++k)   // 안쪽 R 은 빼기 뒤에
                    if (slabs.at(k).filletAdd && slabs.at(k).z0 < zq && slabs.at(k).z1 > zq)
                        mat = mat.united(slabs.at(k).path);
                const QPainterPath base = mat;   // 다른 바깥 R 을 빼기 전 윤곽 (그 R 의 남는 살도 이 안에서만)
                // 다른 바깥 R(예: 단면 평면 R13 둥근 모서리)이 이 깊이에서 깎은 자리는 실제로 남는 살만 재료로
                //   (R 사각 전체를 재료로 보면 막대가 둥근 모서리 밖까지 뻗어 튀어나옴)
                for (int j = 0; j < sideCuts.size(); ++j) {
                    if (j == i)
                        continue;
                    double oz0 = 0.0, oz1 = 0.0;
                    sideFilletZRange(sideCuts.at(j), oz0, oz1);
                    if (!(oz0 < zq && oz1 > zq))
                        continue;
                    mat = mat.subtracted(sideFilletFootprint(sideCuts.at(j)));
                    // 테두리 감김 짝(V = 이 R, C = fi)이면 모서리 자리는 아래 감김 살이 채우므로 접점에서 멈춤
                    //   감김은 모서리마다 한 번만 기록되고(그 모서리에서 만나는 두 테두리 R 중 먼저 찾은 것), 기록 순서는
                    //   uuid 순이라 모서리마다 다름 → 기록된 C 가 아니라 "fi 의 꼭짓점 선이 감김 높이(A)를 지나는가"로 판정
                    //   (2026-12-05, 사용자 보고: 3D 보기에서 왼쪽 모서리는 괜찮은데 오른쪽이 이상했음)
                    bool rimPair = false;
                    {
                        QPointF cn, cu;
                        sideFilletAxes(fi, cn, cu);
                        for (int q = 0; q < filletBlends.size() && !rimPair; ++q) {
                            const FilletBlend &b = filletBlends.at(q);
                            if (!b.cut || b.vUuid != sideCuts.at(j).uuid)
                                continue;
                            const QPointF ad = QPointF(b.A.x(), b.A.y()) - fi.a0;
                            rimPair = std::fabs(ad.x() * cu.x() + ad.y() * cu.y() - fi.filletS) < 0.2;
                        }
                    }
                    if (rimPair)
                        continue;
                    // 남는 살은 윤곽(base) 안에서만 — 그 R 의 기록 범위(x0~x1)가 정면 R 로 둥글린 모서리까지 걸치면
                    //   사각 그대로 붙여 둥근 모서리가 다시 각졌음 (2026-12-06)
                    const QPainterPath keep = sideFilletRestAt(sideCuts.at(j), zq).intersected(base);
                    if (!keep.isEmpty())
                        mat = mat.united(keep);
                }
                // 구 모서리 정육면체는 1/8 구 살이 채우므로 기둥은 그 앞에서 멈춤 (2026-12-06)
                for (int k = 0; k < slabs.size(); ++k)
                    if (slabs.at(k).ball && slabs.at(k).z0 < zq && slabs.at(k).z1 > zq)
                        mat = mat.subtracted(slabs.at(k).path);
                mats << mat;
            }
            // 이 R 이 세로 R(V)이고 윗면 테두리 R 이 감겨 도는 곳(filletCorners 의 테두리 감김 — Blender 커터와 같은 판정):
            //   남는 살 기둥은 테두리 R 높이(rc)만큼 줄이고, 그 자리에 테두리를 둥글린 살을 축 둘레로 돌려 세움
            {
                for (int q = 0; q < filletBlends.size(); ++q) {
                    const FilletBlend &b = filletBlends.at(q);
                    if (!b.cut || b.vUuid != fi.uuid)
                        continue;
                    // 기둥 줄이기(rc)는 sideRestColumns → trimSpansForRimBlends 에서
                    const QVector<QVector3D> tris = rimCornerTris(b);
                    bool front = false;
                    for (int k = 0; k < tris.size() && !front; ++k)
                        front = tris.at(k).z() > zTop + 1e-4;
                    if (front || tris.isEmpty())
                        continue;                       // 정면 단면: 절단면 앞 모서리는 뺌
                    Model3DMeshPart cp;
                    cp.name = reg->symbolInfo(*g).name;
                    cp.type = QStringLiteral("MechExtrude");
                    cp.partId = *g;
                    Model3DMeshGroup mg;
                    mg.material = QStringLiteral("Steel");
                    mg.tris = tris;
                    cp.groups << mg;
                    model.meshes << cp;
                }
            }
            // 남는 살 단면 (s, Z) = r×r 사각 − R 조각, 정면 단면이면 절단면 앞쪽은 잘라 냄
            QPainterPath rest = sideFilletBox(fi).subtracted(ExtrudeFeature::ringsPath(fi.rings));
            if (zTop < 1e299) {
                QPainterPath keep;
                keep.addRect(QRectF(-1e7, -1e7, 2e7, zTop + 1e7));   // 고리 좌표 y = Z ≤ zTop
                rest = rest.intersected(keep);
            }
            // 기둥 끝은 (s, Z) 격자마다 재료 윤곽에 맞춤 (2026-12-06)
            QList<Model3DMeshPart> cols;
            sideRestColumns(fi, rest, zNodes, mats, filletBlends, reg->symbolInfo(*g).name, cols);
            for (int k = 0; k < cols.size(); ++k) {
                cols[k].partId = *g;
                model.meshes << cols.at(k);
            }
        }
        QList<double> zs;
        for (int i = 0; i < slabs.size(); ++i)
            zs << std::min(slabs.at(i).z0, zTop) << std::min(slabs.at(i).z1, zTop);
        std::sort(zs.begin(), zs.end());
        const QString pname = reg->symbolInfo(*g).name;
        for (int k = 0; k + 1 < zs.size(); ++k) {
            const double za = zs.at(k), zb = zs.at(k + 1);
            if (zb - za < 1e-6)
                continue;
            const double zm = 0.5 * (za + zb);
            QPainterPath mat;
            for (int i = 0; i < slabs.size(); ++i)
                if (!slabs.at(i).cutter && !slabs.at(i).filletAdd && slabs.at(i).z0 < zm && slabs.at(i).z1 > zm)
                    mat = mat.isEmpty() ? slabs.at(i).path : mat.united(slabs.at(i).path);
            if (mat.isEmpty())
                continue;
            for (int i = 0; i < slabs.size(); ++i)
                if (slabs.at(i).cutter && slabs.at(i).z0 < zm && slabs.at(i).z1 > zm)
                    mat = mat.subtracted(slabs.at(i).path);
            // 안쪽 모서리 R 조각은 빼기를 모두 뺀 뒤에 붙임 (파내기로 생긴 안쪽 모서리도 둥글게)
            for (int i = 0; i < slabs.size(); ++i)
                if (slabs.at(i).filletAdd && slabs.at(i).z0 < zm && slabs.at(i).z1 > zm)
                    mat = mat.united(slabs.at(i).path);
            ExtrudeInfo s = ea;
            s.rings = orientedRings(mat);
            if (s.rings.isEmpty())
                continue;
            s.x0 = za;
            s.x1 = zb;
            Model3DMeshPart ep = extrudePart(s, pname);
            // 합친 회전체의 구멍 자리를 비움 (2026-12-04)
            if (!boreCache.contains(*g))
                boreCache.insert(*g, PartPlacement::boresOf(scene, *g));
            if (!boreCache.value(*g).isEmpty() && !ep.groups.isEmpty()) {
                bool changed = false;
                const QVector<QVector3D> tris = prismMinusBores(s, boreCache.value(*g), changed);
                if (changed)
                    ep.groups[0].tris = tris;
            }
            ep.partId = *g;
            model.meshes << ep;
        }
        // 구멍 입구 표시 (2026-12-05, 사용자 보고: 단면 평면에 놓은 구멍이 3D 보기에 안 보였음)
        //   Z 구간 모양으로 만든 묶음은 위 본 루프에서 건너뛰어 plateHoleCutters 의 입구 원판이 빠졌었다
        //   → 묶음 A 와 A 에 합친 판마다 입구 원판(Keyway 재질)만 따로 붙임 (보기 창은 커터를 빼지 않음)
        for (QMap<QString, SymbolInfo>::const_iterator it = syms.constBegin(); it != syms.constEnd(); ++it) {
            if (it.value().type != QLatin1String("MechExtrude"))
                continue;
            ExtrudeInfo mi;
            if (!ExtrudeFeature::resolve(scene, it.key(), mi) || !mi.standalone || mi.cut || mi.rings.isEmpty())
                continue;
            const bool member = mi.boolRole == ExtrudeInfo::BoolMerged || mi.boolRole == ExtrudeInfo::BoolConsumed;
            if (it.key() != *g && !(member && mi.boolTarget == *g))
                continue;
            Model3DMeshGroup mark;
            mark.material = QStringLiteral("Keyway");
            plateHoleCutters(scene, it.key(), mi, pname, mark);   // 커터는 쓰지 않음 (화면용)
            if (mark.tris.isEmpty())
                continue;
            Model3DMeshPart mp;
            mp.name = pname;
            mp.type = QStringLiteral("MechExtrude");
            mp.partId = *g;
            mp.groups << mark;
            model.meshes << mp;
        }
    }
    // 바깥 R 세 개 꼭짓점: 정육면체 − 1/8 구 커터 (세 원기둥이 겹친 각진 꼭짓점 → 구 모서리)
    for (int i = 0; i < filletBalls.size(); ++i) {
        const FilletBall &b = filletBalls.at(i);
        if (!reg->hasSymbol(b.host))
            continue;
        QString grp = b.host;
        const QString into = reg->symbolInfo(grp).props.value(QStringLiteral("BoolInto")).toString();
        if (!into.isEmpty() && reg->hasSymbol(into))
            grp = into;
        double zMid = 0.0;
        if (reg->symbolInfo(grp).props.value(QStringLiteral("FrontSection")).toBool() &&
            BoolMenu::frontSectionDepth(scene, grp, zMid) && b.P.z() > zMid + 1e-4)
            continue;                                   // 단면 모드: 절단면 앞 꼭짓점
        const QString hostName = reg->symbolInfo(b.host).name;
        Model3DMeshPart cp;
        cp.name = hostName + QStringLiteral("_파내기") + QString::number(++cutCount[hostName]);
        cp.type = QStringLiteral("Cutter");
        cp.cutterFor = hostName;
        cp.partId = b.host;
        Model3DMeshGroup g;
        g.material = QStringLiteral("Cutter");
        g.tris = ballTris(b);
        cp.groups << g;
        cutParts << cp;
    }
    // 모서리 R 연결 조각 (안쪽 R 단면을 세로 R 축 둘레로 돌림) — 호스트에 합침
    for (int i = 0; i < filletBlends.size(); ++i) {
        const FilletBlend &b = filletBlends.at(i);
        if (!reg->hasSymbol(b.host))
            continue;
        QVector<QVector3D> tris = blendTris(b);
        if (b.cut) {
            // 테두리 R 을 세로 R 둘레로 돌린 커터 — 빼기 (단면 모드에서 절단면 앞이어도 빈 곳을 깎을 뿐이라 그대로 둠)
            const QString hostName = reg->symbolInfo(b.host).name;
            Model3DMeshPart cp;
            cp.name = hostName + QStringLiteral("_파내기") + QString::number(++cutCount[hostName]);
            cp.type = QStringLiteral("Cutter");
            cp.cutterFor = hostName;
            cp.partId = b.host;
            Model3DMeshGroup g;
            g.material = QStringLiteral("Cutter");
            g.tris = tris;
            cp.groups << g;
            cutParts << cp;
            continue;
        }
        // 단면 모드: 절단면 앞에 있는 연결 조각은 뺌
        QString grp = b.host;
        const QString into = reg->symbolInfo(grp).props.value(QStringLiteral("BoolInto")).toString();
        if (!into.isEmpty() && reg->hasSymbol(into))
            grp = into;
        double zMid = 0.0;
        if (reg->symbolInfo(grp).props.value(QStringLiteral("FrontSection")).toBool() &&
            BoolMenu::frontSectionDepth(scene, grp, zMid)) {
            bool front = false;
            for (int k = 0; k < tris.size() && !front; ++k)
                front = tris.at(k).z() > zMid + 1e-4;
            if (front)
                continue;
        }
        const QString hostName = reg->symbolInfo(b.host).name;
        Model3DMeshPart bp;
        bp.name = hostName + QStringLiteral("_덧붙임") + QString::number(++addCount[hostName]);
        bp.type = QStringLiteral("MechExtrude");
        bp.partId = b.host;
        Model3DMeshGroup g;
        g.material = QStringLiteral("Steel");
        g.tris = tris;
        bp.groups << g;
        model.meshes << bp;
    }
    // 판 부품 배치가 지나가는 판: 그 자리를 빼는 커터 (Blender Difference, 2026-12-03).
    //   부품 합치기로 합친 배치: "<A>_합침N" 본체 (Blender Union) — 원본의 구멍 커터는 placePrismParts 가 이 이름으로 붙임
    //   화면용(forView)은 위 Z 구간 모양에 빼기·합침으로 이미 계산됨
    QHash<QString, QString> mergedNames;                // 합친 배치 UUID → 3D 합침 본체 이름
    if (!forView) {
        for (QMap<QString, SymbolInfo>::const_iterator it = syms.constBegin(); it != syms.constEnd(); ++it) {
            if (it.value().type != QLatin1String("MechExtrude"))
                continue;
            const QList<ExtrudeInfo> pcs = PartPlacement::prismMembers(scene, it.key());
            if (pcs.isEmpty())
                continue;
            const QString aName = it.value().name;
            // 재료(판 A + 합친 판 B) — 커터 변이 재료 바깥면과 딱 맞으면 조금 내밀어 얇은 막이 남지 않게
            QPainterPath mat;
            ExtrudeInfo ea;
            if (ExtrudeFeature::resolve(scene, it.key(), ea))
                mat = ExtrudeFeature::ringsPath(ea.rings);
            for (QMap<QString, SymbolInfo>::const_iterator jt = syms.constBegin(); jt != syms.constEnd(); ++jt) {
                if (jt.value().type != QLatin1String("MechExtrude") ||
                    jt.value().props.value(QStringLiteral("BoolInto")).toString() != it.key())
                    continue;
                ExtrudeInfo bi;
                if (ExtrudeFeature::resolve(scene, jt.key(), bi) && bi.boolRole == ExtrudeInfo::BoolMerged)
                    mat = mat.isEmpty() ? ExtrudeFeature::ringsPath(bi.rings) : mat.united(ExtrudeFeature::ringsPath(bi.rings));
            }
            double g0 = 0.0, g1 = 0.0;
            const bool haveZ = ExtrudeFeature::groupZRange(scene, it.key(), g0, g1);
            int mergedN = 0;
            for (int i = 0; i < pcs.size(); ++i) {
                ExtrudeInfo c = pcs.at(i);
                if (c.boolRole == ExtrudeInfo::BoolMerged) {
                    // [정면 단면으로 보기] 판이면 합친 판 B 처럼 절단면 앞쪽은 잘라 냄
                    double zMid = 0.0;
                    if (it.value().props.value(QStringLiteral("FrontSection")).toBool() &&
                        BoolMenu::frontSectionDepth(scene, it.key(), zMid)) {
                        if (c.x0 >= zMid - 1e-6)
                            continue;
                        c.x1 = std::min(c.x1, zMid);
                    }
                    // 합친 배치 본체: 맞닿은 면만 A 속으로 살짝 밀어 넣어 겹치게 (Blender 합치기 안정)
                    if (!mat.isEmpty())
                        c.rings = pushMergedIntoHost(c.rings, mat, kMergeOver);
                    // 이름은 "<A>_합침N" (Blender 스크립트가 _합침숫자 만 합치기로 봄) — 합친 판 B 의 번호와 겹치지 않게
                    QString mname;
                    for (;;) {
                        mname = aName + QStringLiteral("_합침") + QString::number(++mergedN);
                        bool used = false;
                        for (int m = 0; m < model.meshes.size() && !used; ++m)
                            used = model.meshes.at(m).name == mname;
                        if (!used)
                            break;
                    }
                    Model3DMeshPart mp = extrudePart(c, mname);
                    mp.partId = it.key();
                    model.meshes << mp;
                    mergedNames.insert(c.uuid, mname);
                    continue;
                }
                if (!mat.isEmpty())
                    c.rings = pushCutterOut(c.rings, mat, kCutterOver);
                if (haveZ) {
                    if (c.x0 <= g0 + 1e-6)
                        c.x0 -= kCutterOver;
                    if (c.x1 >= g1 - 1e-6)
                        c.x1 += kCutterOver;
                }
                Model3DMeshPart cp = extrudePart(c, aName + QStringLiteral("_파내기") + QString::number(++cutCount[aName]));
                cp.type = QStringLiteral("Cutter");
                cp.cutterFor = aName;
                cp.partId = it.key();
                for (int g = 0; g < cp.groups.size(); ++g)
                    cp.groups[g].material = QStringLiteral("Cutter");
                cutParts << cp;
            }
        }
    }
    // Blender: 합친 회전체의 구멍 토막마다 원통 커터 → 합친 판 묶음 A 에서 뺌 (2026-12-04)
    //   (화면용은 위에서 판 메시를 직접 나눔 — 3D 보기 창은 커터를 빼지 않음)
    if (!forView) {
        for (QMap<QString, SymbolInfo>::const_iterator it = syms.constBegin(); it != syms.constEnd(); ++it) {
            if (it.value().type != QLatin1String("MechExtrude") ||
                !it.value().props.value(QStringLiteral("Standalone")).toBool() ||
                !it.value().props.value(QStringLiteral("BoolInto")).toString().isEmpty())
                continue;                               // 묶음 A 만 (합친 판 B 는 A 를 따라감)
            const QList<PlacedBore> bores = PartPlacement::boresOf(scene, it.key());
            if (bores.isEmpty())
                continue;
            const QString aName = it.value().name;
            for (int b = 0; b < bores.size(); ++b) {
                Model3DMeshPart cp;
                cp.name = aName + QStringLiteral("_파내기") + QString::number(++cutCount[aName]);
                cp.type = QStringLiteral("Cutter");
                cp.cutterFor = aName;
                cp.partId = it.key();
                Model3DMeshGroup g;
                g.material = QStringLiteral("Cutter");
                g.tris = boreCutterTris(bores.at(b));
                cp.groups << g;
                if (!g.tris.isEmpty())
                    cutParts << cp;
            }
        }
    }
    // 화면용: 기운 모서리 R 을 판 메시에 직접 새김 (Blender 는 위 _R깎기 커터가 뺌)
    if (forView) {
        for (QMap<QString, SymbolInfo>::const_iterator it = syms.constBegin(); it != syms.constEnd(); ++it) {
            if (it.value().type != QLatin1String("MechExtrude") || !it.value().props.value(QStringLiteral("FilletLean")).toBool())
                continue;
            ExtrudeInfo fi;
            if (!ExtrudeFeature::resolve(scene, it.key(), fi) || !fi.filletLean || !reg->hasSymbol(fi.host))
                continue;
            QString grp = fi.host;
            const QString into = reg->symbolInfo(grp).props.value(QStringLiteral("BoolInto")).toString();
            if (!into.isEmpty() && reg->hasSymbol(into))
                grp = into;
            double zTop = 1e300, zMid = 0.0;
            if (reg->symbolInfo(grp).props.value(QStringLiteral("FrontSection")).toBool() &&
                BoolMenu::frontSectionDepth(scene, grp, zMid))
                zTop = zMid;
            applyLeanFilletForView(model.meshes, fi, grp, reg->symbolInfo(grp).name, zTop,
                                   leanTops.contains(it.key()) ? &leanTops[it.key()] : nullptr);
        }
    }
    // 화면용: 판 파내기를 그 판에 합친 회전체에도 (2026-12-27)
    for (int c = 0; c < revolveCuts.size(); ++c)
        for (int m = 0; m < model.meshes.size(); ++m)
            if (model.meshes.at(m).partId == revolveCuts.at(c).first && model.meshes.at(m).cutterFor.isEmpty() &&
                model.meshes.at(m).name.contains(QStringLiteral("_회전합침")))
                cutMeshByPrism(model.meshes[m], revolveCuts.at(c).second);
    // 배치된(판에 합친 것 포함) 단면 회전체의 측면도 파내기 커터: 원본 자리·이름 그대로면 붙을 본체가 없어 Blender 에서
    //   깎이지 않았음 → 배치본마다 옮겨 그 본체 이름으로 (2026-12-27, 윤곽 안쪽만 남기기)
    if (!forView) {
        const QStringList pids = PartPlacement::placements(scene);
        QList<Model3DMeshPart> moved;
        for (int c = cutParts.size() - 1; c >= 0; --c) {
            const QString src = cutParts.at(c).partId;
            if (!placedSources.contains(src) || reg->symbolInfo(src).type != QLatin1String("MechRevolve") ||
                cutParts.at(c).cutterFor != reg->symbolInfo(src).name)
                continue;
            const Model3DMeshPart cp = cutParts.takeAt(c);
            const PlacedSource &s = placedSources[src];
            for (int p = 0; p < pids.size(); ++p) {
                const SymbolInfo pinfo = reg->symbolInfo(pids.at(p));
                if (pinfo.props.value(QStringLiteral("Source")).toString() != src || !placedRevolveMesh.contains(pids.at(p)))
                    continue;
                const QPointF at(pinfo.props.value(QStringLiteral("ox")).toDouble(), pinfo.props.value(QStringLiteral("oy")).toDouble());
                QList<Model3DMeshPart> one = placeParts(QList<Model3DMeshPart>{cp}, reg->symbolInfo(src).name,
                                                        placedRevolveMesh.value(pids.at(p)), s.origin, s.length, at,
                                                        pinfo.props.value(QStringLiteral("Flip")).toBool(), pids.at(p),
                                                        PartPlacement::placementZ(scene, pids.at(p)));
                const QString into = PartPlacement::boolTargetOf(scene, pids.at(p));
                for (int m = 0; m < one.size(); ++m) {
                    if (!into.isEmpty())
                        one[m].partId = into;
                    moved << one.at(m);
                }
            }
        }
        cutParts << moved;
    }
    model.meshes << cutParts;
    placePrismParts(scene, model, forView, mergedNames);   // 판형 부품 배치본 (원본 판 묶음은 빠짐)
    model.standUp = standUp(scene);
    return model;
}

// ─────────────────────────────────────────────────────────────────────────────
// 부품 고르기
// ─────────────────────────────────────────────────────────────────────────────
QList<MechModel3D::PartEntry> MechModel3D::partList(const Model3D &model)
{
    // 1차: 본체(커터·합침 아님) 이름, 2차: 본체가 없는 id 는 첫 메시 이름
    QList<PartEntry> out;
    QSet<QString> seen;
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < model.meshes.size(); ++i) {
            const Model3DMeshPart &p = model.meshes.at(i);
            if (p.partId.isEmpty() || seen.contains(p.partId))
                continue;
            const bool tool = !p.cutterFor.isEmpty() || p.name.contains(QStringLiteral("합침")) ||   // _합침·_회전합침
                              p.name.contains(QStringLiteral("_덧붙임"));
            if (pass == 0 && tool)
                continue;
            seen.insert(p.partId);
            PartEntry e;
            e.id = p.partId;
            e.name = p.name;
            out << e;
        }
    }
    return out;
}

Model3D MechModel3D::filtered(const Model3D &model, const QSet<QString> &hiddenIds)
{
    if (hiddenIds.isEmpty())
        return model;
    Model3D out = model;
    out.meshes.clear();
    for (int i = 0; i < model.meshes.size(); ++i)
        if (model.meshes.at(i).partId.isEmpty() || !hiddenIds.contains(model.meshes.at(i).partId))
            out.meshes << model.meshes.at(i);
    return out;
}

QSet<QString> MechModel3D::partIdsOfItems(MyGraphicsScene *scene, const QList<QGraphicsItem *> &items)
{
    QSet<QString> ids;
    if (!scene)
        return ids;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const QMap<QString, SymbolInfo> &all = reg->allSymbols();

    // 부품 외형(태그된 기준 도형) — 태그 없는 선이 어느 부품 안에 있는지 찾을 때 씀
    QList<QPair<QString, QRectF>> outlines;
    const QList<QGraphicsItem *> sceneItems = scene->items();
    for (int i = 0; i < sceneItems.size(); ++i) {
        const QString id = sceneItems.at(i)->data(MECH_DATA_PART_ID).toString();
        if (!id.isEmpty() && reg->hasSymbol(id))
            outlines << qMakePair(id, sceneItems.at(i)->sceneBoundingRect());
    }

    for (int i = 0; i < items.size(); ++i) {
        QGraphicsItem *gi = items.at(i);
        // 1) 부품 기준 도형 (축·베어링·볼트 외형, 회전체 해칭)
        QString id = gi->data(MECH_DATA_PART_ID).toString();
        if (!id.isEmpty() && reg->hasSymbol(id)) { ids.insert(id); continue; }
        // 2) 돌출 투상 선
        id = gi->data(MECH_EXTRUDE_ID).toString();
        if (!id.isEmpty() && reg->hasSymbol(id)) { ids.insert(id); continue; }
        // 3) 투상도·미러 선 → 그 뷰를 가진 부품
        const QString viewId = gi->data(MECH_VIEW_ID).toString();
        if (!viewId.isEmpty()) {
            bool found = false;
            for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd() && !found; ++it)
                if (it.value().props.value(QStringLiteral("Views")).toString().contains(viewId)) {
                    ids.insert(it.key());
                    found = true;
                }
            if (found) continue;
        }
        // 4) 태그 없는 선: 중심이 영역 회전체·돌출 공간 안이거나, 부품 외형 상자 안
        const QPointF c = gi->sceneBoundingRect().center();
        bool isExtrude = false;
        id = DepthMove::partAt(scene, c, isExtrude);
        if (!id.isEmpty()) { ids.insert(id); continue; }
        const QRectF br = gi->sceneBoundingRect();
        for (int k = 0; k < outlines.size(); ++k)
            if (outlines.at(k).second.adjusted(-0.01, -0.01, 0.01, 0.01).contains(br)) {
                ids.insert(outlines.at(k).first);
                break;
            }
    }
    return ids;
}

namespace {
int g_radialSteps = -1;   // -1 = 아직 설정에서 읽지 않음
}

int MechModel3D::radialSteps()
{
    if (g_radialSteps < 0) {
        QSettings st;
        g_radialSteps = std::clamp(st.value(QStringLiteral("mech3d/radialSteps"), 64).toInt(), 32, 512);
    }
    return g_radialSteps;
}

void MechModel3D::setRadialSteps(int steps)
{
    g_radialSteps = std::clamp(steps, 32, 512);
    QSettings st;
    st.setValue(QStringLiteral("mech3d/radialSteps"), g_radialSteps);
}

double MechModel3D::facetError(double radius, int steps)
{
    return radius * (1.0 - std::cos(M_PI / double(std::max(3, steps))));
}

QList<Model3DMeshPart> MechModel3D::revolveParts(const QList<RevolveLoop> &loops, const QPointF &origin,
                                                 double angleDeg, const QString &name,
                                                 const QMap<QString, QString> &fits,
                                                 const QList<HoleFeature> &holes,
                                                 const QList<SectionHole> &secHoles)
{
    QList<Model3DMeshPart> parts;
    if (loops.isEmpty())
        return parts;
    const Frame f = makeFrame(origin, angleDeg);
    Model3DMeshGroup steel;
    steel.material = QStringLiteral("Steel");
    for (int i = 0; i < loops.size(); ++i) {
        std::vector<ProfilePt> sec;
        const QPolygonF &p = loops.at(i).pts;
        for (int k = 0; k < p.size(); ++k)
            sec.push_back({p.at(k).x(), p.at(k).y()});
        revolveClosed(steel.tris, sec, f, loops.at(i).hole);
    }
    Model3DMeshPart part;
    part.name = name;
    part.type = QStringLiteral("MechRevolve");
    part.groups << steel;

    // 구멍 (측면도 구멍R·구멍P + 정면 구멍 단면): Blender 커터 + 3D 보기용 입구 원판
    Model3DMeshGroup mark;
    mark.material = QStringLiteral("Keyway");
    int threadNo = 0;
    const QList<Model3DMeshPart> cutters = holeCutters(name, loops, f, holes, secHoles, mark, threadNo);
    if (!mark.tris.isEmpty())
        part.groups << mark;

    // 끼워맞춤 원통면 (단면에서 축과 나란한 변)
    const QVector3D c0 = f.map(0.0, 0.0, 0.0);
    const QList<RevolveCylinder> cyls = RevolveProfile::cylinders(loops);
    for (int i = 0; i < cyls.size(); ++i) {
        const RevolveCylinder &cy = cyls.at(i);
        Model3DFitFeature ft = fitFeature(c0, f.c, f.s, cy.x0, cy.x1, cy.diameter * 0.5, cy.hole);
        ft.label = QStringLiteral("%1 Ø%2").arg(cy.hole ? QStringLiteral("구멍") : QStringLiteral("바깥")).arg(cy.diameter);
        const QString code = fits.value(cy.key()).trimmed();
        if (!code.isEmpty()) {
            const FitToleranceResult tr = FitToleranceCalculator::calculate(cy.diameter, code);
            if (tr.valid) {
                ft.hasTol = true;
                ft.upper = tr.upper;
                ft.lower = tr.lower;
                ft.label += QLatin1Char(' ') + code;
            }
        }
        part.fits << ft;
    }
    parts << part;
    parts << cutters;
    return parts;
}

namespace {
RevolveLoop profileLoop(const std::vector<ProfilePt> &sec)
{
    RevolveLoop lp;
    for (size_t i = 0; i < sec.size(); ++i)
        lp.pts << QPointF(sec[i].x, std::max(0.0, sec[i].r));
    double a = 0.0;
    for (int i = 0; i < lp.pts.size(); ++i) {
        const QPointF &u = lp.pts.at(i), &v = lp.pts.at((i + 1) % lp.pts.size());
        a += u.x() * v.y() - v.x() * u.y();
    }
    if (a < 0.0)
        std::reverse(lp.pts.begin(), lp.pts.end());   // 바깥 고리 = 반시계
    return lp;
}
} // namespace

bool MechModel3D::revolveSection(MyGraphicsScene *scene, const QString &uuid, QList<RevolveLoop> &loops,
                                 QPointF &origin, double &angleDeg, QString &name, QPointF *refOut)
{
    loops.clear();
    if (!scene || uuid.isEmpty())
        return false;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    if (!reg->hasSymbol(uuid))
        return false;
    const SymbolInfo info = reg->symbolInfo(uuid);
    const QMap<QString, QVariant> &pr = info.props;
    name = info.name;
    angleDeg = pr.value(QStringLiteral("angleDeg")).toDouble();

    if (info.type == QLatin1String("MechRevolve")) {
        QList<QPainterPath> paths;
        QPointF ref;
        if (!RevolveProfile::partPaths(scene, uuid, paths, ref))
            return false;
        if (refOut)
            *refOut = ref;
        origin = QPointF(pr.value(QStringLiteral("ox")).toDouble() + ref.x() - pr.value(QStringLiteral("refX")).toDouble(),
                         pr.value(QStringLiteral("oy")).toDouble() + ref.y() - pr.value(QStringLiteral("refY")).toDouble());
        const double ang = qDegreesToRadians(angleDeg);
        loops = RevolveProfile::sectionLoops(paths, origin, origin + QPointF(std::cos(ang), std::sin(ang)) * 100.0,
                                             pr.value(QStringLiteral("Side")).toInt());
        // 지정한 쪽에 단면이 없으면 있는 쪽으로 (예전 FILLET 이 빈 쪽을 지정해 둔 도면 복구, 2026-12-27)
        if (loops.isEmpty())
            loops = RevolveProfile::sectionLoops(paths, origin, origin + QPointF(std::cos(ang), std::sin(ang)) * 100.0);
        // 원기둥(cyl3d) 은 선에서 찾지 않고 값(Ø·L·C)에서 바로 단면 고리를 만든다 (2026-12-05)
        //   — 단면 원기둥 하우징에 축을 배치했으면 그 구멍(틈새·H7)을 뺀 고리가 된다 (판 하우징과 같은 결과)
        if (CylinderPart::isCylinder(scene, uuid)) {
            QList<RevolveLoop> cl;
            if (CylinderPart::sectionLoops(scene, uuid, origin, cl))
                loops = cl;
        }
        return !loops.isEmpty();
    }

    // 기준 도형의 현재 위치로 이동량 반영
    QPointF ref;
    bool found = false;
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size() && !found; ++i)
        if (items.at(i)->data(MECH_DATA_PART_ID).toString() == uuid && MechPartTag::refPoint(items.at(i), ref))
            found = true;
    if (!found)
        return false;
    if (refOut)
        *refOut = ref;
    origin = QPointF(pr.value(QStringLiteral("ox")).toDouble() + ref.x() - pr.value(QStringLiteral("refX")).toDouble(),
                     pr.value(QStringLiteral("oy")).toDouble() + ref.y() - pr.value(QStringLiteral("refY")).toDouble());

    if (info.type == QLatin1String("MechShaft")) {
        const ShaftParams params =
            ShaftParams::fromJsonString(pr.value(QStringLiteral("Params")).toString(), ShaftParams::sample());
        loops << profileLoop(shaftProfile(ShaftBuilder::withThreadChamfers(params)));
        return true;
    }
    if (info.type == QLatin1String("MechDeepGrooveBearing")) {
        std::vector<ProfilePt> inner, outer;
        bearingSections(pr.value(QStringLiteral("d")).toDouble(), pr.value(QStringLiteral("D")).toDouble(),
                        pr.value(QStringLiteral("B")).toDouble(), pr.value(QStringLiteral("r")).toDouble(), inner, outer);
        loops << profileLoop(inner) << profileLoop(outer);
        return true;
    }
    return false;
}

namespace {
// 귀 자르기 삼각분할 (반시계 단순 다각형, 원래 꼭짓점만 사용 → 옆면과 꼭짓점이 맞아 닫힌 입체)
bool pointInTri(const QPointF &p, const QPointF &a, const QPointF &b, const QPointF &c)
{
    const double d1 = (p.x() - b.x()) * (a.y() - b.y()) - (a.x() - b.x()) * (p.y() - b.y());
    const double d2 = (p.x() - c.x()) * (b.y() - c.y()) - (b.x() - c.x()) * (p.y() - c.y());
    const double d3 = (p.x() - a.x()) * (c.y() - a.y()) - (c.x() - a.x()) * (p.y() - a.y());
    const bool neg = (d1 < 0) || (d2 < 0) || (d3 < 0), pos = (d1 > 0) || (d2 > 0) || (d3 > 0);
    return !(neg && pos);
}

QVector<QPointF> earClip(const QPolygonF &ring)
{
    QVector<QPointF> out;
    QList<int> idx;
    for (int i = 0; i < ring.size(); ++i)
        idx << i;
    int guard = 0;
    while (idx.size() > 3 && guard < 100000) {
        ++guard;
        bool cut = false;
        for (int i = 0; i < idx.size(); ++i) {
            const QPointF a = ring.at(idx.at((i + idx.size() - 1) % idx.size()));
            const QPointF b = ring.at(idx.at(i));
            const QPointF c = ring.at(idx.at((i + 1) % idx.size()));
            const double cross = (b.x() - a.x()) * (c.y() - a.y()) - (b.y() - a.y()) * (c.x() - a.x());
            if (cross <= 1e-12)
                continue;                                  // 오목하거나 일직선
            bool inside = false;
            for (int k = 0; k < idx.size() && !inside; ++k) {
                const int v = idx.at(k);
                if (v == idx.at((i + idx.size() - 1) % idx.size()) || v == idx.at(i) ||
                    v == idx.at((i + 1) % idx.size()))
                    continue;
                inside = pointInTri(ring.at(v), a, b, c);
            }
            if (inside)
                continue;
            out << a << b << c;
            idx.removeAt(i);
            cut = true;
            break;
        }
        if (!cut) {                                        // 일직선 꼭짓점만 남은 경우: 하나 제거
            bool removed = false;
            for (int i = 0; i < idx.size() && !removed; ++i) {
                const QPointF a = ring.at(idx.at((i + idx.size() - 1) % idx.size()));
                const QPointF b = ring.at(idx.at(i));
                const QPointF c = ring.at(idx.at((i + 1) % idx.size()));
                if (std::fabs((b.x() - a.x()) * (c.y() - a.y()) - (b.y() - a.y()) * (c.x() - a.x())) <= 1e-12) {
                    out << a << b << c;                    // 넓이 0 삼각형 — 꼭짓점 연결 유지
                    idx.removeAt(i);
                    removed = true;
                }
            }
            if (!removed)
                return QVector<QPointF>();
        }
    }
    if (idx.size() == 3)
        out << ring.at(idx.at(0)) << ring.at(idx.at(1)) << ring.at(idx.at(2));
    return out;
}
} // namespace

namespace {
// 돌출 점: 호스트 돌출 = 호스트 축 x + 로컬 (y, z) / 단독 돌출 = 도면 (X, Y) + Z
//   (x, a, b) → (a, b, x) 는 순환 치환이라 면 방향(바깥 법선)이 그대로 유지된다
QVector3D extrudePoint(const ExtrudeInfo &info, const Frame &f, double x, double a, double b)
{
    if (info.standalone)
        return QVector3D(float(a), float(b), float(x));
    return f.map(x, a, b);
}

// 임의 축 구멍의 표시 원판: 축 위 t 위치, 반지름 r. outward = true 면 −e1 쪽(입구 바깥)을 향함
void addDiscAxis(QVector<QVector3D> &out, const HoleAxis &ax, double t, double r, bool outward)
{
    const int n = std::max(24, MechModel3D::radialSteps() / 2);
    const QVector3D c = ax.at(t, 0.0, 0.0);
    for (int k = 0; k < n; ++k) {
        const double t0 = 2.0 * M_PI * k / n, t1 = 2.0 * M_PI * (k + 1) / n;
        const QVector3D p0 = ax.at(t, r * std::cos(t0), r * std::sin(t0));
        const QVector3D p1 = ax.at(t, r * std::cos(t1), r * std::sin(t1));
        if (outward)
            addTri(out, c, p1, p0);   // e2→e3 반시계 = +e1 이므로 뒤집어 −e1
        else
            addTri(out, c, p0, p1);
    }
}
} // namespace

namespace {
// Z = clip 앞쪽을 잘라 내고 자른 면을 메움 (닫힌 메시 → 닫힌 메시)
QVector<QVector3D> clipFront(const QVector<QVector3D> &tris, double clip)
{
    QVector<QVector3D> out;
    QList<QLineF> segs;                                 // 자른 면의 변 (남는 쪽이 왼쪽 — 위에서 보아 반시계)
    for (int i = 0; i + 2 < tris.size(); i += 3) {
        const QVector3D t[3] = {tris.at(i), tris.at(i + 1), tris.at(i + 2)};
        bool in[3];
        int n = 0;
        for (int k = 0; k < 3; ++k) {
            in[k] = double(t[k].z()) < clip - 1e-5;
            n += in[k] ? 1 : 0;
        }
        if (n == 3) {
            addTri(out, t[0], t[1], t[2]);
            continue;
        }
        if (n == 0)
            continue;
        QList<QVector3D> poly;
        QVector3D cutIn, cutOut;                        // 남는 쪽에서 나가는 점 · 다시 들어오는 점
        for (int k = 0; k < 3; ++k) {
            const QVector3D a = t[k], b = t[(k + 1) % 3];
            if (in[k])
                poly << a;
            if (in[k] == in[(k + 1) % 3])
                continue;
            // 변의 방향과 상관없이 같은 점이 나오게 (이웃 삼각형과 꼭 맞음)
            const QVector3D p = in[k] ? a : b, q = in[k] ? b : a;
            const float m = float((clip - double(p.z())) / (double(q.z()) - double(p.z())));
            QVector3D c = p + (q - p) * std::clamp(m, 0.0f, 1.0f);
            c.setZ(float(clip));
            poly << c;
            (in[k] ? cutIn : cutOut) = c;
        }
        for (int k = 1; k + 1 < poly.size(); ++k)
            addTri(out, poly.at(0), poly.at(k), poly.at(k + 1));
        if ((cutIn - cutOut).length() > 1e-6f)
            segs << QLineF(cutOut.x(), cutOut.y(), cutIn.x(), cutIn.y());
    }
    // 변을 이어 고리로
    while (!segs.isEmpty()) {
        QPolygonF ring;
        const QLineF s = segs.takeFirst();
        ring << s.p1() << s.p2();
        bool grown = true;
        while (grown && QLineF(ring.first(), ring.last()).length() > 1e-4) {
            grown = false;
            for (int i = 0; i < segs.size(); ++i)
                if (QLineF(segs.at(i).p1(), ring.last()).length() < 1e-4) {
                    ring << segs.takeAt(i).p2();
                    grown = true;
                    break;
                }
        }
        if (ring.size() > 3 && QLineF(ring.first(), ring.last()).length() <= 1e-4)
            ring.removeLast();
        double area = 0.0;
        for (int k = 0; k < ring.size(); ++k) {
            const QPointF p = ring.at(k), q = ring.at((k + 1) % ring.size());
            area += p.x() * q.y() - q.x() * p.y();
        }
        if (area < 0.0)
            std::reverse(ring.begin(), ring.end());
        const QVector<QPointF> cap = earClip(ring);
        for (int k = 0; k + 2 < cap.size(); k += 3)     // 자른 면은 앞(+Z)을 봄
            addTri(out, QVector3D(float(cap.at(k).x()), float(cap.at(k).y()), float(clip)),
                   QVector3D(float(cap.at(k + 1).x()), float(cap.at(k + 1).y()), float(clip)),
                   QVector3D(float(cap.at(k + 2).x()), float(cap.at(k + 2).y()), float(clip)));
    }
    return out;
}

// 둥근 회전체 면 위 원형 돌기 + 바닥 R 의 닫힌 메시 (2026-12-28).
//   각마다 같은 순서의 세로 줄: (안쪽 원 또는 축) 밑면 → 옆면 아래 → 살 밑면을 따라 바깥 접점 → R 호 → 옆면 → 윗변 R → 윗면
QVector<QVector3D> roundFootTris(const ExtrudeInfo &info, const PlateView::RoundBoss &b)
{
    QVector<QVector3D> out;
    const RoundFoot &fo = *b.foot;
    PlateView::RoundBoss body = b;
    body.foot.reset();
    body.footR = 0.0;
    const QList<QPointF> prof = PlateView::roundProfile(body, 10);     // (w, 반지름): 밑면 → 윗면
    const Frame f = makeFrame(info.a0, info.angleDeg);
    const int nu = fo.nu;
    QList<QList<QVector3D>> cols;
    for (int k = 0; k < nu; ++k) {
        const double t = 2.0 * M_PI * k / nu, cs = std::cos(t), sn = std::sin(t);
        QList<QVector3D> c;
        c << extrudePoint(info, f, b.x0, b.cs + b.inner * cs, b.cz + b.inner * sn);
        c << extrudePoint(info, f, b.x0, b.cs + b.r * cs, b.cz + b.r * sn);
        for (int j = 0; j <= fo.nv; ++j)
            c << extrudePoint(info, f, fo.lowAt(k, j), b.cs + fo.at(k, j).s, b.cz + fo.at(k, j).z);
        for (int j = fo.nv; j >= 0; --j)
            c << extrudePoint(info, f, fo.at(k, j).w, b.cs + fo.at(k, j).s, b.cz + fo.at(k, j).z);
        for (int i = 1; i < prof.size(); ++i)
            c << extrudePoint(info, f, prof.at(i).x(), b.cs + prof.at(i).y() * cs, b.cz + prof.at(i).y() * sn);
        c << extrudePoint(info, f, b.top, b.cs + b.inner * cs, b.cz + b.inner * sn);
        cols << c;
    }
    const int m = cols.first().size();
    for (int k = 0; k < nu; ++k) {
        const QList<QVector3D> &p = cols.at(k), &q = cols.at((k + 1) % nu);
        const int last = b.inner > 0.0 ? m : m - 1;     // 안쪽 원이 있으면 윗면에서 밑면으로 안쪽 벽까지
        for (int i = 0; i < last; ++i) {
            const QVector3D A = p.at(i), B = q.at(i), C = q.at((i + 1) % m), D = p.at((i + 1) % m);
            if (A != B)
                addTri(out, A, B, C);
            if (C != D)
                addTri(out, A, C, D);
        }
    }
    return out;
}

// 둘레 R 이 있는 원형 돌기의 닫힌 메시: 높이 층마다 반지름이 다른 고리를 이어 붙임. clip = 이 Z 앞쪽은 없음(정면 단면)
QVector<QVector3D> roundBossTris(const ExtrudeInfo &info, double clip)
{
    QVector<QVector3D> out;
    PlateView::RoundBoss b;
    if (!PlateView::roundBoss(info, b))
        return out;
    if (b.foot)
        return clipFront(roundFootTris(info, b), clip);  // 둥근 회전체 면 위의 바닥 R
    const int steps = std::clamp(int(std::ceil(std::max(b.footR, b.topR) / 0.25)), 6, 16);
    const QList<QPointF> prof = PlateView::roundProfile(b, steps);
    const int n = std::max(48, MechModel3D::radialSteps());
    const double d = clip - b.cz;                       // 축에서 절단면까지
    // 절단면이 지나는 층이 있으면 온전한 원도 위(+Z)에서 시작 — 잘린 층과 꼭짓점 순서를 맞춤
    const double start = d < b.r + b.footR ? M_PI_2 : 0.0;
    if (d <= -(b.r + b.footR) + 1e-9)
        return out;
    // 층마다 꼭짓점 수가 같은 고리들 (바깥 반시계, 안쪽 시계)
    QList<QList<QPolygonF>> levels;
    const bool slot = b.inner > 0.0 && std::fabs(d) < b.inner - 1e-6;   // 절단면이 안쪽 원도 지남 → 말굽 모양 고리 하나
    for (int i = 0; i < prof.size(); ++i) {
        const double r = prof.at(i).y();
        QList<QPolygonF> rings;
        QPolygonF g;
        if (slot) {
            const double a1 = M_PI - std::asin(d / r), a2 = 2.0 * M_PI + std::asin(d / r);
            for (int k = 0; k <= n; ++k) {
                const double t = a1 + (a2 - a1) * k / n;
                g << QPointF(b.cs + r * std::cos(t), b.cz + r * std::sin(t));
            }
            const double i1 = M_PI - std::asin(d / b.inner), i2 = 2.0 * M_PI + std::asin(d / b.inner);
            for (int k = n; k >= 0; --k) {
                const double t = i1 + (i2 - i1) * k / n;
                g << QPointF(b.cs + b.inner * std::cos(t), b.cz + b.inner * std::sin(t));
            }
            rings << g;
        } else {
            if (d >= r) {
                for (int k = 0; k < n; ++k) {
                    const double t = start + 2.0 * M_PI * k / n;
                    g << QPointF(b.cs + r * std::cos(t), b.cz + r * std::sin(t));
                }
            } else if (d <= -r) {
                // 이 높이는 모두 잘려 나감 (절단면이 바닥 R 끝만 지남) → 여기까지
                break;
            } else {
                // 잘린 원: 호 (n − 1 칸) + 자른 변. 온전한 원과 꼭짓점 수가 같아 층 사이를 그대로 이음
                const double a1 = M_PI - std::asin(d / r), a2 = 2.0 * M_PI + std::asin(d / r);
                for (int k = 0; k < n; ++k) {
                    const double t = a1 + (a2 - a1) * k / (n - 1);
                    g << QPointF(b.cs + r * std::cos(t), b.cz + r * std::sin(t));
                }
            }
            rings << g;
            if (b.inner > 0.0) {
                QPolygonF h;
                for (int k = 0; k < n; ++k) {
                    const double t = -2.0 * M_PI * k / n;
                    h << QPointF(b.cs + b.inner * std::cos(t), b.cz + b.inner * std::sin(t));
                }
                rings << h;
            }
        }
        levels << rings;
    }
    if (levels.size() < 2)
        return out;
    const Frame f = makeFrame(info.a0, info.angleDeg);
    for (int side = 0; side < 2; ++side) {              // 끝 뚜껑
        const QList<QPolygonF> &rings = side ? levels.last() : levels.first();
        const double x = side ? prof.at(levels.size() - 1).x() : prof.first().x();
        QVector<QPointF> tri = rings.size() == 1 ? earClip(rings.first()) : keyholeCaps(rings);
        if (tri.isEmpty())
            tri = Model3DMesh::triangulate(rings);
        for (int i = 0; i + 2 < tri.size(); i += 3) {
            const QVector3D p = extrudePoint(info, f, x, tri.at(i).x(), tri.at(i).y());
            const QVector3D q = extrudePoint(info, f, x, tri.at(i + 1).x(), tri.at(i + 1).y());
            const QVector3D r = extrudePoint(info, f, x, tri.at(i + 2).x(), tri.at(i + 2).y());
            if (side)
                addTri(out, p, q, r);
            else
                addTri(out, p, r, q);
        }
    }
    for (int i = 0; i + 1 < levels.size(); ++i)         // 옆면
        for (int g = 0; g < levels.at(i).size(); ++g) {
            const QPolygonF &p = levels.at(i).at(g), &q = levels.at(i + 1).at(g);
            for (int k = 0; k < p.size(); ++k) {
                const int m = (k + 1) % p.size();
                const QVector3D A0 = extrudePoint(info, f, prof.at(i).x(), p.at(k).x(), p.at(k).y());
                const QVector3D B0 = extrudePoint(info, f, prof.at(i).x(), p.at(m).x(), p.at(m).y());
                const QVector3D A1 = extrudePoint(info, f, prof.at(i + 1).x(), q.at(k).x(), q.at(k).y());
                const QVector3D B1 = extrudePoint(info, f, prof.at(i + 1).x(), q.at(m).x(), q.at(m).y());
                addTri(out, A0, B0, B1);
                addTri(out, A0, B1, A1);
            }
        }
    return out;
}
} // namespace

Model3DMeshPart MechModel3D::extrudePart(const ExtrudeInfo &info, const QString &partName)
{
    Model3DMeshPart part;
    part.name = partName;
    part.type = QStringLiteral("MechExtrude");
    const Frame f = makeFrame(info.a0, info.angleDeg);
    Model3DMeshGroup steel;
    steel.material = QStringLiteral("Steel");
    // 끝 뚜껑: (y, z) 반시계 삼각형 → x1 쪽은 +x 법선, x0 쪽은 뒤집음
    // 구멍 없는 단면은 귀 자르기(닫힌 입체), 구멍이 있으면 띠 분할
    QVector<QPointF> tri;
    // 바깥 고리만(구멍 없음)이면 고리마다 귀 자르기 — 꼭짓점이 옆면과 맞아 닫힌 입체
    bool allOuter = true;
    for (int r = 0; r < info.rings.size() && allOuter; ++r)
        allOuter = signedArea(info.rings.at(r)) > 0.0;
    if (allOuter) {
        for (int r = 0; r < info.rings.size(); ++r) {
            const QVector<QPointF> t = earClip(info.rings.at(r));
            if (t.isEmpty()) {
                tri.clear();
                break;
            }
            tri += t;
        }
    }
    if (tri.isEmpty() && !allOuter)
        tri = keyholeCaps(info.rings);              // 구멍 있는 단면: 다리 이음 + 귀 자르기 (닫힌 입체)
    if (tri.isEmpty())
        tri = Model3DMesh::triangulate(info.rings);
    for (int i = 0; i + 2 < tri.size(); i += 3) {
        const QPointF &a = tri.at(i), &b = tri.at(i + 1), &c = tri.at(i + 2);
        addTri(steel.tris, extrudePoint(info, f, info.x1, a.x(), a.y()), extrudePoint(info, f, info.x1, b.x(), b.y()),
               extrudePoint(info, f, info.x1, c.x(), c.y()));
        addTri(steel.tris, extrudePoint(info, f, info.x0, a.x(), a.y()), extrudePoint(info, f, info.x0, c.x(), c.y()),
               extrudePoint(info, f, info.x0, b.x(), b.y()));
    }
    // 옆면: 반시계 고리의 변 a→b 는 (A0, B0, B1)(A0, B1, A1) 이 바깥 법선 (구멍 고리는 시계라 자동으로 안쪽)
    for (int r = 0; r < info.rings.size(); ++r) {
        const QPolygonF &p = info.rings.at(r);
        for (int k = 0; k < p.size(); ++k) {
            const QPointF a = p.at(k), b = p.at((k + 1) % p.size());
            const QVector3D A0 = extrudePoint(info, f, info.x0, a.x(), a.y()), B0 = extrudePoint(info, f, info.x0, b.x(), b.y());
            const QVector3D A1 = extrudePoint(info, f, info.x1, a.x(), a.y()), B1 = extrudePoint(info, f, info.x1, b.x(), b.y());
            addTri(steel.tris, A0, B0, B1);
            addTri(steel.tris, A0, B1, A1);
        }
    }
    part.groups << steel;
    return part;
}

QList<Model3DMeshPart> MechModel3D::plateHoleCutters(MyGraphicsScene *scene, const QString &uuid,
                                                     const ExtrudeInfo &info, const QString &partName,
                                                     Model3DMeshGroup &mark)
{
    QList<Model3DMeshPart> out;
    if (!scene || !info.standalone || info.rings.isEmpty())
        return out;
    const Frame f = makeFrame(QPointF(0.0, 0.0), 0.0);   // 도면 좌표 그대로
    Model3DMeshPart cutter;
    cutter.name = partName + QStringLiteral("_구멍커터");
    cutter.type = QStringLiteral("Cutter");
    cutter.cutterFor = partName;
    Model3DMeshGroup cg;
    cg.material = QStringLiteral("Cutter");
    QList<Model3DMeshPart> threads;
    int threadNo = 0;
    // 공간 안의 닫힌 모양(섬, 시계 고리) = 관통 구멍 → 판보다 조금 더 긴 기둥 커터 (판 본체는 바깥 고리만으로 만듦)
    for (int r = 0; r < info.rings.size(); ++r) {
        if (signedArea(info.rings.at(r)) >= 0.0)
            continue;
        ExtrudeInfo isl = info;
        QPolygonF ring = info.rings.at(r);
        std::reverse(ring.begin(), ring.end());          // 반시계로
        isl.rings = QList<QPolygonF>{ring};
        isl.x0 = info.x0 - kCutterOver;
        isl.x1 = info.x1 + kCutterOver;
        const Model3DMeshPart prism = extrudePart(isl, partName);
        if (!prism.groups.isEmpty())
            cg.tris += prism.groups.first().tris;
        // 3D 보기 창은 커터를 빼지 않으므로 섬(관통 구멍) 자리 앞·뒷면에 얇은 표시판 (구멍 입구 원판과 같은 방식)
        const double faces[2] = {info.x1, info.x0};
        for (int k = 0; k < 2; ++k) {
            ExtrudeInfo mk = isl;
            mk.x0 = faces[k] - 0.03;
            mk.x1 = faces[k] + 0.03;
            const Model3DMeshPart mp = extrudePart(mk, partName);
            for (int g = 0; g < mp.groups.size(); ++g)
                mark.tris += mp.groups.at(g).tris;
        }
    }
    // 구멍 = 정면·측면도·평면도에 놓은 구멍R·구멍P + 정면 구멍 단면(옆면 구멍) — 2D 투상도와 같은 목록
    //   서로 겹치는 구멍(같은 축의 계단 구멍 두 개 등)을 한 커터에 넣으면 겹친 입체가 꼭짓점을 공유해
    //   Blender 불리언이 깨진다 → 겹치는 구멍은 다음 커터 객체("_구멍커터2" …)로 나눠 따로 뺀다
    QList<QVector<QVector3D>> extraTris;                // 커터 2, 3, … 의 삼각형
    QList<QList<QPair<QVector3D, QVector3D>>> boxes;    // 커터마다 들어간 구멍들의 범위 (0 = cg)
    boxes << QList<QPair<QVector3D, QVector3D>>();
    const QList<PlateHole> holes = PlateView::holes(scene, uuid);
    for (int h = 0; h < holes.size(); ++h) {
        const PlateHole &ph = holes.at(h);
        const HoleCutShape cs = holeCutShape(ph.hole, ph.thickness);
        if (cs.prof.size() < 3)
            continue;
        const HoleAxis ax = makeAxis(ph.entry, ph.dir);
        QVector<QVector3D> ht;
        addHoleRevolveAxis(ht, cs.prof, ax, f);
        if (ht.isEmpty())
            continue;
        // 이 구멍의 범위
        QVector3D lo = ht.first(), hi = ht.first();
        for (int k = 1; k < ht.size(); ++k) {
            lo = QVector3D(std::min(lo.x(), ht.at(k).x()), std::min(lo.y(), ht.at(k).y()), std::min(lo.z(), ht.at(k).z()));
            hi = QVector3D(std::max(hi.x(), ht.at(k).x()), std::max(hi.y(), ht.at(k).y()), std::max(hi.z(), ht.at(k).z()));
        }
        // 겹치는 구멍이 없는 첫 커터에 넣음
        int slot = 0;
        for (;; ++slot) {
            if (slot >= boxes.size()) {
                boxes << QList<QPair<QVector3D, QVector3D>>();
                extraTris << QVector<QVector3D>();
            }
            bool clash = false;
            const QList<QPair<QVector3D, QVector3D>> &bs = boxes.at(slot);
            for (int b = 0; b < bs.size() && !clash; ++b)
                clash = lo.x() <= bs.at(b).second.x() && hi.x() >= bs.at(b).first.x() &&
                        lo.y() <= bs.at(b).second.y() && hi.y() >= bs.at(b).first.y() &&
                        lo.z() <= bs.at(b).second.z() && hi.z() >= bs.at(b).first.z();
            if (!clash)
                break;
        }
        boxes[slot] << qMakePair(lo, hi);
        if (slot == 0)
            cg.tris += ht;
        else
            extraTris[slot - 1] += ht;
        addHoleThreadPart(threads, partName, threadNo, cs, ax, f);
        // 3D 보기용 입구 표시 (보기 창은 커터를 빼지 않음) — 앞면·옆면·보조 투상도 면 구멍 모두, 관통이면 반대쪽도
        addDiscAxis(mark.tris, ax, -0.02, cs.entryR, true);
        if (ph.hole.throughHole)
            addDiscAxis(mark.tris, ax, ph.thickness + 0.02, cs.drillR, false);
    }
    if (!cg.tris.isEmpty()) {
        cutter.groups << cg;
        out << cutter;
    }
    for (int e = 0; e < extraTris.size(); ++e) {
        if (extraTris.at(e).isEmpty())
            continue;
        Model3DMeshPart more = cutter;
        more.name = partName + QStringLiteral("_구멍커터%1").arg(e + 2);
        more.groups.clear();
        Model3DMeshGroup g;
        g.material = QStringLiteral("Cutter");
        g.tris = extraTris.at(e);
        more.groups << g;
        out << more;
    }
    out << threads;
    return out;
}

QList<Model3DMeshPart> MechModel3D::hostExtrudeHoleCutters(MyGraphicsScene *scene, const QString &extrudeUuid,
                                                          const ExtrudeInfo &info, const QString &partName,
                                                          Model3DMeshGroup &mark)
{
    QList<Model3DMeshPart> out;
    if (!scene || info.standalone || info.host.isEmpty())
        return out;
    const QList<ProjectionView::AuxHole> holes = ProjectionView::auxHolesOf(scene, info.host);
    // 돌출 로컬(호스트 축 좌표) → 도면·3D 좌표
    const Frame f = makeFrame(info.a0, info.angleDeg);
    Model3DMeshPart cutter;
    cutter.name = partName + QStringLiteral("_구멍커터");
    cutter.type = QStringLiteral("Cutter");
    cutter.cutterFor = partName;
    Model3DMeshGroup cg;
    cg.material = QStringLiteral("Cutter");
    QList<Model3DMeshPart> threads;
    int threadNo = 0;
    for (int h = 0; h < holes.size(); ++h) {
        const ProjectionView::AuxHole &ah = holes.at(h);
        if (ah.extrudeUuid != extrudeUuid)
            continue;
        const HoleCutShape cs = holeCutShape(ah.hole, ah.thickness);
        if (cs.prof.size() < 3)
            continue;
        // 입구 = (x, y, z) 로컬, 방향 = (0, dy, dz)
        const HoleAxis ax = makeAxis(QVector3D(float(ah.x), float(ah.entry.x()), float(ah.entry.y())),
                                     QVector3D(0.0f, float(ah.dir.x()), float(ah.dir.y())));
        addHoleRevolveAxis(cg.tris, cs.prof, ax, f);
        addHoleThreadPart(threads, partName, threadNo, cs, ax, f);
        // 3D 보기용 입구 표시 (보기 창은 커터를 빼지 않음) — 로컬에서 만들어 좌표 변환
        QVector<QVector3D> disc;
        addDiscAxis(disc, ax, -0.02, cs.entryR, true);
        if (ah.hole.throughHole)
            addDiscAxis(disc, ax, ah.thickness + 0.02, cs.drillR, false);
        for (int k = 0; k < disc.size(); ++k)
            mark.tris << f.map(disc.at(k).x(), disc.at(k).y(), disc.at(k).z());
    }
    if (!cg.tris.isEmpty()) {
        cutter.groups << cg;
        out << cutter;
    }
    out << threads;
    return out;
}

QString MechModel3D::summaryText(const Model3D &model)
{
    int parts = 0;
    for (int i = 0; i < model.meshes.size(); ++i)
        if (model.meshes.at(i).cutterFor.isEmpty())
            ++parts;
    if (parts == 0)
        return QStringLiteral("3D 로 만들 기계 부품이 없습니다. 기계 Tools(축·깊은홈볼베어링·육각볼트)로 새로 배치한 부품만 3D 가 됩니다.");
    return QStringLiteral("기계 부품 %1개 · 원 분할 %2 (Ø20 면 오차 %3 mm)")
        .arg(parts)
        .arg(radialSteps())
        .arg(facetError(10.0), 0, 'f', 4);
}
