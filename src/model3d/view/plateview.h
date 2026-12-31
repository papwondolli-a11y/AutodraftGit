#ifndef PLATEVIEW_H
#define PLATEVIEW_H

#include "extrudefeature.h"
#include "holefeature.h"
#include "projectionview.h"

#include <QLineF>
#include <QList>
#include <QPainterPath>
#include <QPointF>
#include <QPolygonF>
#include <QRectF>
#include <QString>
#include <QStringList>

class MyGraphicsScene;
class IAppContext;

// ─────────────────────────────────────────────────────────────────────────────
// PlateView — 단독 돌출(판·블록, MechExtrude Standalone)의 투상도와 구멍
//
//   기준(투상 정렬): a0 = 판 외곽 경계 사각의 가운데, 각도 0 (u = +X, n = +Y). ref = 경계 사각 왼쪽 위(이동 추적).
//   뷰 = 바깥 법선 n 쪽에서 판을 봄 (좌 −X, 우 +X, 평면 +Y, 보조 투상도 = 고른 면의 법선, 기울여 정렬).
//     판 점 P·두께 Z → c + u·((P − a0)·u) − n·Z  (u = n 반시계 90°). 정면과 투상선이 면에 수직으로 맞음.
//   외형 = s 범위 × 두께. 꼭짓점(꺾인 곳·곡선 윤곽)마다 선 — 보는 쪽 가장 앞이면 실선, 가려지면 숨은선.
//
//   구멍 (PlateHole):
//     · 정면(판 공간 안)에 놓은 구멍R·구멍P → 앞면(Z = z1)에서 −Z
//     · 우측면도 / 좌측면도 / 평면도 안에 놓은 구멍R·구멍P → 그 면(오른쪽 / 왼쪽 / 윗면)에서 판 안쪽으로
//       (입구 = 그 방향으로 처음 만나는 판 경계, 두께 = 그 재료 구간)
//     · 정면에 구멍 단면 도구로 그린 구멍(방향이 도면 안) → 옆면 구멍, Z = 두께 가운데
//   다른 뷰: 보는 방향과 나란한 구멍 = 원(그 면에서 들어가면 실선), 수직이면 숨은선 두 줄. 정면에는 옆면 구멍을 숨은선으로.
// ─────────────────────────────────────────────────────────────────────────────
class PlateView {
public:
    struct FaceView {
        QString viewId;
        int kind = 0;            // ProjectionView::Left / Right / Top / 보조(faceKind)
        QPointF center;          // 뷰 기준점 (도면)
        QPointF n;               // 판에서 뷰 쪽 바깥 법선 (보는 방향 = −n)
        QPointF u;               // 뷰 가로 방향 (n 을 반시계 90°)
        QPolygonF poly;          // 뷰가 차지하는 (기울 수 있는) 사각 — 이 안의 구멍R·구멍P = 그 면의 구멍
        // 단면 평면 (2026-12-05, 사용자 요청: 단면 평면에서 구멍·파내기·돌출) — 평면도처럼 위에서 보지만
        //   절단 높이 위는 잘려 나간 것으로 봄: 구멍 입구·돌기 받침 면 = 법선 위치 wCut 아래의 첫 재료 윗면
        bool planCut = false;
        double wCut = 0.0;       // 절단 높이의 법선 방향 위치 w = (P − a0)·n
    };

    // 원형 돌기 (둘레 R 용, 2026-12-28). 점 = a0 + n·w + u·s, 깊이 Z. 축 = (cs, cz) 를 지나는 법선 방향
    struct RoundBoss {
        QString uuid, name;
        QPointF a0, n, u;
        double cs = 0.0, cz = 0.0;
        double r = 0.0;          // 바깥 반지름
        double inner = 0.0;      // 같은 중심의 안쪽 원 반지름 (0 = 없음)
        double x0 = 0.0, base = 0.0, top = 0.0;   // 시작(판 속) · 받침 면 · 윗면의 w
        double footR = 0.0, topR = 0.0;
        bool roundSeat = false;                   // 둥근 회전체 면 위 (바닥 R 은 foot 모양)
        QSharedPointer<const RoundFoot> foot;
    };
    // 둥근 회전체 면 위 돌기의 바닥 R 모양. 만들 수 없으면 null 과 이유(why)
    static QSharedPointer<const RoundFoot> roundFoot(MyGraphicsScene *scene, const QString &plate, const RoundBoss &b,
                                                     double r, QString &why);
    // foot 의 (s, z) 자리에 있는 살의 높이 범위. 살이 없으면 false
    static bool footSpan(const RoundFoot &f, double s, double z, double &lo, double &hi);
    // 높이 w 에서 자른 바닥 R 의 둘레 (축에서 (s, z))
    static QPolygonF footLevel(const RoundFoot &f, double r, double w);
    // 자른 모양: 축에서 z = d 로 자름(alongZ = false, 점 = (s, w)) / s = d 로 자름(alongZ = true, 점 = (z, w))
    static QList<QPolygonF> footSlice(const RoundFoot &f, double r, double d, bool alongZ);
    // 돌기가 원형인가 (바깥 고리가 원이고 안쪽 고리는 없거나 같은 중심의 원)
    static bool roundBoss(const ExtrudeInfo &b, RoundBoss &out);
    // 옆모습: x0 에서 윗면까지 (w, 반지름). steps = 1/4 원호를 나누는 수
    static QList<QPointF> roundProfile(const RoundBoss &b, int steps = 12);
    // 축에서 dz 만큼 떨어진 평면으로 자른 정면 모양 (도면 좌표). alongZ = s 방향으로 떨어진 평면 (가로 = Z)
    static QPainterPath roundSection(const RoundBoss &b, double dz, bool alongZ = false);
    // 이 R 을 넣을 수 있는가 (높이·안쪽 원·받침 면 끝·옆 돌기). 안 되면 why
    static bool roundFits(MyGraphicsScene *scene, const QString &plate, const RoundBoss &b, double footR, double topR,
                          QString &why);
    // 두 선(뷰 태그 va·vb)의 교점 corner 가 원형 돌기의 옆모습 모서리인가. foot = 바닥(true)/윗변(false)
    static bool roundCornerAt(MyGraphicsScene *scene, const QString &va, const QString &vb, const QLineF &la,
                              const QLineF &lb, const QPointF &corner, QString &plate, RoundBoss &out, bool &foot);
    // 투상도에 원형 돌기 R 호를 그림 (정면·측면 — 보는 방향이 돌기 축과 수직인 뷰만)
    static void addFootArcs(ProjDrawing &d, int kind, const QPointF &a0, double param, bool showHidden,
                            const QList<ExtrudeInfo> &bosses);   // 둥근 면 위의 바닥 R
    static void addRoundArcs(ProjDrawing &d, int kind, const QPointF &a0, double param, bool showHidden,
                             const QList<ExtrudeInfo> &bosses);
    static bool isPlate(MyGraphicsScene *scene, const QString &uuid);
    // 판 단면(도면 좌표 고리 + Z 범위)과 투상 기준
    static bool frame(MyGraphicsScene *scene, const QString &uuid, ExtrudeInfo &ei, QPointF &a0, QPointF &ref);
    // 판의 측면·평면 투상도 기록 (정면 기록 제외)
    static QList<FaceView> views(MyGraphicsScene *scene, const QString &uuid);
    // 고리 꼭짓점 k 가 진짜 꺾인 모서리인가 (원·호를 쪼갠 꼭짓점이면 아님) — 원기둥+판 투상도(CylPlateView)도 씀
    static bool isCreaseVertex(const QPolygonF &ring, int k);
    // 판의 모든 구멍
    static QList<PlateHole> holes(MyGraphicsScene *scene, const QString &uuid);
    // holes 의 실제 계산 (holes 는 하우징 갱신 중이면 결과를 캐시해 다시 씀)
    static QList<PlateHole> computeHoles(MyGraphicsScene *scene, const QString &uuid);
    // 투상도 선 (kind = Left/Right/Top/Front). viewId = 그리는 뷰 (그 뷰에 놓은 구멍은 다시 그리지 않음)
    //   bosses = 이 판에 붙은 돌기 (돌기 모서리 + 판 선이 돌기에 가려지면 숨은선)
    static ProjDrawing build(const ExtrudeInfo &ei, int kind, const QPointF &a0, double param, bool showHidden,
                             const QList<PlateHole> &holes, const QString &viewId = QString(),
                             const QList<ExtrudeInfo> &bosses = QList<ExtrudeInfo>());
    // 점이 든 판의 측면도·보조 투상도 (돌기를 그릴 뷰 찾기)
    static bool viewAt(MyGraphicsScene *scene, const QPointF &pos, QString &plateUuid, FaceView &view);
    // 판 돌기 단면: 뷰 안 공간(도면) → info.rings (s, Z)·a0·angleDeg·x0~x1 (판 표면 가장 깊은 곳 ~ 가장 앞 + depth)
    //   bases = 이 돌기·파내기를 올린 돌기들 (OnBosses, 2026-12-03) — 그 바깥 면도 받침 면 (돌기 위 돌기)
    //   info.fromEnd (돌기, 부르기 전에 채움) = 부품의 보는 쪽 끝면에서 info.offset 들어간 곳부터 안쪽으로 depth
    static bool bossSection(MyGraphicsScene *scene, const QString &plateUuid, const QString &viewId,
                            const QPainterPath &region, double depth, bool merge, ExtrudeInfo &info,
                            const QStringList &bases = QStringList());
    // 판 덩어리(판 + 부품 합치기로 붙은 판 B)의 바깥 끝: Z 범위, 그리고 a0·법선각(도) 뷰의 가로 s 범위
    static bool outerExtents(MyGraphicsScene *scene, const QString &plateUuid, const QPointF &a0, double normalDeg,
                             double &zLo, double &zHi, double &sLo, double &sHi);
    // 투상도 파내기 단면 (s, Z) 의 변 p→q 가 판 덩어리 바깥 끝 위에 놓였나 (그쪽으로 관통 = 열린 변)
    static bool onOuterExtent(const QPointF &p, const QPointF &q, double zLo, double zHi, double sLo, double sHi,
                              double tol);
    // 판에 붙은 돌기·파내기들 (해석된 것만, cut = 파내기, plateFront = 정면 파내기)
    static QList<ExtrudeInfo> bosses(MyGraphicsScene *scene, const QString &plateUuid);
    // 판 투상도용 돌기 목록 = bosses + 합친 회전체 구멍이 판을 뚫는 자리(PartPlacement::boreCuts, 측면·평면 등).
    //   정면도는 회전체 축과 직각이라 구멍이 보이지 않고, 정면 단면 외형이 따로 계산하므로 넣지 않음 (2026-12-04)
    static QList<ExtrudeInfo> viewBosses(MyGraphicsScene *scene, const QString &plateUuid, int kind);
    // 축 방향에서 본 뷰(측면도)에서 구멍 원 위에 놓인 판 선을 지움 — 그 원은 합친 회전체 원(drawInHousingView)이
    //   참 원으로 그리므로, 판 쪽 72 조각 꺾은선이 겹쳐 남지 않게 (2026-12-04)
    // 돌기(리브) 발치의 정면 모서리 R·C (2026-12-25, 사용자 보고: 세로 리브 선에 R 을 넣으면 선이 겹침)
    //   — 꼭짓점의 벽이나 바닥이 돌기만으로 된 곳. 판 외형(boolout)이 아니라 정면 투상도가 리브 선과 함께 그린다
    struct BossFrontFillet {
        QString uuid;
        QPointF at;                 // 꼭짓점 (도면)
        int ds = 0, dz = 0;         // 호 중심 쪽 (도면 X, Y 부호)
        double r = 0.0;
        bool chamfer = false;       // 모따기면 cs(X 쪽)·cz(Y 쪽) 거리
        double cs = 0.0, cz = 0.0;
        bool visible = true;        // 앞쪽 재료에 가리지 않음
        bool cutWall = true;        // 세로 변(꼭짓점 → Y 방향)이 R 앞 끝면과 한 평면이라 접점까지 지움
        bool cutFloor = false;      // 가로 변(꼭짓점 → X 방향)도 마찬가지
    };
    static QList<BossFrontFillet> bossFrontFillets(MyGraphicsScene *scene, const QString &plate);
    static void dropBoreRings(ProjDrawing &d, int kind, const QPointF &a0, double param, const QList<ExtrudeInfo> &bossList);
    // 점이 판 공간 안인가 (투상도 만들기에서 부품 고르기)
    //   outerOnly = 공간 안 닫힌 모양(섬)도 판으로 봄 (정면 파내기 스케치 고르기)
    //   여러 판이 겹치면 가장 앞(윗면 Z 가 가장 큰) 판
    //   skip = 후보에서 뺄 판 UUID (돌출 시작 Z 자동: 지금 고른 공간과 같은 공간인 옛 판은 "아래 판"이 아님)
    static QString plateAt(MyGraphicsScene *scene, const QPointF &pos, bool outerOnly = false,
                           const QStringList &skip = QStringList());
    // 보조 투상도용 면 고르기: pos 에 가장 가까운 판 경계 변 → 재료 바깥쪽 법선 각도(도). edge = 그 변 (미리보기용)
    //   maxDist > 0 이면 그보다 멀면 실패
    static bool faceAt(MyGraphicsScene *scene, const QString &uuid, const QPointF &pos, double &normalDeg,
                       QLineF *edge = nullptr, double maxDist = 0.0);

    // ── 모서리 R (3D 기계용 > 모서리 R) ──────────────────────────────────────
    //   판 뷰(측면도·평면도·보조 투상도)에서 꼭짓점으로 보이는 모서리 = 뷰 법선 n 방향으로 뻗은 모서리.
    //   뷰 좌표 (s, Z) 꼭짓점 둘레 사분면 중 홀로 다른 사분면 (ds, dz): 안쪽 = 빈 곳(R 조각 붙임), 바깥 = 재료(R 조각 깎음).
    struct EdgeCorner {
        QString plate;           // 판 A UUID
        QString viewId;          // 클릭한 뷰
        int viewKind = 0;
        double normalDeg = 0.0;  // 뷰 법선 n 각도 (도)
        QPointF viewCenter;      // 뷰 기준점 (도면)
        QPointF n, u;            // 뷰 법선·가로 방향
        QPointF at;              // 꼭짓점 (도면)
        double s = 0.0, z = 0.0; // 꼭짓점 뷰 좌표
        int ds = 0, dz = 0;      // 홀로 다른 사분면 방향 (±1)
        bool concave = false;    // 안쪽 모서리 (살 붙이기)
        double w0 = 0.0, w1 = 0.0;   // 모서리가 뻗은 법선 방향 범위 (판 기준 a0 에서)
        // 기운 모서리 (2026-12-24): w0 에서 (s, z), w 가 1 늘 때마다 (leanS, leanZ) 만큼 옮겨 감. 둘 다 0 = 곧은 모서리
        double leanS = 0.0, leanZ = 0.0;
        bool leanFoot = false;       // 빗변 아래에 각진 발(세로 면)이 남음
        bool isLean() const { return leanS != 0.0 || leanZ != 0.0; }
        bool front = false;          // 정면도(단면 외형) 모서리: 앞뒤(Z)로 뻗음. s, z = 도면 X, Y / w0~w1 = Z 범위
    };
    // (정면도) 판 A 의 정면 외형·단면 꼭짓점 vertex(도면 X, Y)의 모서리 — 앞뒤(Z)로 뻗은 모서리.
    //   preferZ 가 있으면(단면 깊이) 그 Z 를 지나는 구간, 없으면 가장 긴 구간
    //   probe = 꼭짓점에서 사분면 재료를 보는 거리 (이미 작은 R 이 있는 모서리는 R 의 1/4 쯤 떨어져 봄)
    //   wantDx/wantDy = 원하는 사분면(R 중심 쪽, ±1, 0 = 상관없음) — FILLET 에서 클릭한 쪽 (2026-12-04, 사용자 보고:
    //   미리보기는 클릭 쪽 안쪽 R 인데 실제는 깊이 구간이 더 긴 반대쪽 바깥 모서리로 들어갔음). 맞는 구간이 있으면 그중에서 고름
    static bool frontCornerOf(MyGraphicsScene *scene, const QString &plate, const QPointF &vertex, EdgeCorner &out,
                              const double *preferZ = nullptr, QString *why = nullptr, double probe = 0.02,
                              int wantDx = 0, int wantDy = 0);
    // pos 가까이(tol, 도면 단위)의 판 뷰 꼭짓점 → 모서리. 못 찾으면 false, why = 이유
    static bool edgeCornerAt(MyGraphicsScene *scene, const QPointF &pos, double tol, EdgeCorner &out,
                             QString *why = nullptr);
    // (가벼움) pos 가까이의 판 투상도 선 꼭짓점과 그 뷰. 마우스 이동마다 불러도 됨
    static bool edgeVertexAt(MyGraphicsScene *scene, const QPointF &pos, double tol, QString &plate, FaceView &view,
                             QPointF &vertex, QString *why = nullptr);
    // (무거움) 그 꼭짓점의 모서리 판정 (판·돌기 입체를 모아 사분면·길이 계산)
    //   wantDs/wantDz = 원하는 사분면 (뷰 좌표 s, Z 방향 ±1, 0 = 상관없음) — FILLET 에서 클릭한 쪽 (2026-12-04)
    static bool edgeCornerOf(MyGraphicsScene *scene, const QString &plate, const FaceView &view,
                             const QPointF &vertex, EdgeCorner &out, QString *why = nullptr, double probe = 0.02,
                             int wantDs = 0, int wantDz = 0);
    // 뷰 UUID → 그 뷰를 가진 판과 뷰
    static bool viewById(MyGraphicsScene *scene, const QString &viewId, QString &plate, FaceView &view);
    // 바깥 R(깎기) 구간을 양 끝으로 늘림: 이어진 끝 구간에 R 조각 자리 재료가 남아 있으면 그곳까지
    static void extendCut(MyGraphicsScene *scene, EdgeCorner &c, double r);
    // 모서리 자리(뷰 좌표 s)에 판 고리의 곧은 변이 보는 방향(w)과 나란히 놓여 있고(1 mm 이상, 모서리 구간과 겹침)
    //   그 변의 한쪽 끝이라도 꺾인 꼭짓점이면 true = 곡면 윤곽의 끝이 아닌 진짜 곧은 모서리.
    //   두께보다 큰 R (예: 두께 10 받침대 평면 모서리 R10, 위쪽에 테두리 R3 이 있어 모서리 길이 7.3) 을
    //   곧은 모서리 R 로 넣을 수 있게 길이 조건(길이 ≥ R) 대신 쓴다 (2026-12-02)
    static bool straightRingEdge(MyGraphicsScene *scene, const EdgeCorner &c);
    // 정면 R 용 (front 모서리): 면 길이 확인 / 깎기 구간 늘리기
    static bool frontFilletFits(MyGraphicsScene *scene, const EdgeCorner &c, double r);
    static void frontExtendCut(MyGraphicsScene *scene, EdgeCorner &c, double r);
    // 반지름 r 이 모서리 두 면 안에 드나 (면이 r 보다 짧으면 false)
    static bool filletFits(MyGraphicsScene *scene, const EdgeCorner &c, double r);
    // R 조각 단면 (뷰 좌표 s, Z): 꼭짓점 쪽 R×R 사각 − R 원. over = 두 직선 변을 반대쪽으로 내미는 길이
    static QPolygonF filletRing(double s, double z, int ds, int dz, double r, double over);
    // 기운 모서리 R 조각 단면 (2026-12-24): filletRing 과 같은 짜임이지만 호가 타원 (s 쪽 반지름 rs, Z 쪽 rz)
    static QPolygonF leanRing(double s, double z, int ds, int dz, double rs, double rz, double over);
    // 모따기 조각 단면 (뷰 좌표 s, Z, 2026-12-07): 꼭짓점 (s, z) 에서 사분면 (ds, dz) 쪽으로 s 방향 a · Z 방향 b 를
    //   잇는 빗변까지의 삼각형. over = 두 직선 변을 반대쪽으로 내미는 길이 (filletRing 과 같은 규칙)
    static QPolygonF chamferRing(double s, double z, int ds, int dz, double a, double b, double over);
    // ── 스케치 호로 그린 바닥 R 이 세로 모서리 R 을 따라 도는 곳 (2026-12-24, 사용자 보고: 단면 A-A 웹 오른쪽 끝 모양) ──
    //   벽 끝면 아래가 판 고리의 호(바닥 R)로 퍼지고, 옆면 바닥에도 같은 크기의 안쪽 R 기록이 있으면 두 바닥 R 은
    //   둥근 세로 모서리를 따라 이어져야 한다. 고리로 만든 각진 토막은 깎고, 연결 조각(filletCorners)으로 잇는다.
    struct FlareWrap {
        double flare = 0.0;      // 벽 끝면에서 바깥으로 퍼진 길이 (= 바닥 R)
        double base = 0.0;       // 받침 윗면의 법선 위치 (호가 끝나는 곳)
        double top = 0.0;        // 호가 시작하는 법선 위치
        double z0 = 0.0, z1 = 0.0;   // 벽의 깊이 범위
    };
    // v = 세로 바깥 모서리 R 해석 결과 (위아래로 뻗음). 해당하지 않으면 false
    static bool flareWrapOf(MyGraphicsScene *scene, const ExtrudeInfo &v, FlareWrap &out);
    // ── 둘레 R (곡면을 따라 휘는 모서리, 2026-12-01) ─────────────────────────
    //   보조 투상도·측면도에서 꼭짓점이 판 외곽 곡면(R) 윤곽의 끝이면 그 면(윗면/아랫면) 모서리를 경로를 따라 깎는다.
    //   all = false: 그 뷰가 마주 보는 곧은 면 구간만 / true: 접선으로 이어진 모서리 전체 (둥근 판이면 한 바퀴)
    struct PathFillet {
        QString plate;           // 판 A
        QString slab;            // 경로가 놓인 판 (A 또는 합친 판 B)
        bool top = true;         // 윗면(Z 큰 쪽) 모서리
        QList<QPointF> pts;      // 경로 (도면 X, Y)
        bool closed = false;
        double length = 0.0;
        double thickness = 0.0;  // 판 두께 (R 상한)
    };
    static bool pathFilletOf(MyGraphicsScene *scene, const QString &plate, const FaceView &view, const QPointF &vertex,
                             bool all, PathFillet &out, QString *why = nullptr);
    // 모서리 R·C 를 넣을 때의 판 크기 (가로·세로·앞뒤 Z) 를 기록에 남김 — 나중에 판 크기를 바꾸면 filletPlace 가 비교
    static void stampFilletSize(const ExtrudeInfo &plate, QMap<QString, QVariant> &pr);
    // 곧은 모서리 R·C 기록의 지금 자리: 등록 뒤 판 크기가 바뀌었으면 그 모서리를 따라 고친 값.
    //   s·z = 꼭짓점 (정면 R 은 판 기준점에서 잰 x·y), w0·w1 = 모서리 길이 구간
    static void filletPlace(MyGraphicsScene *scene, const QString &plateUuid, const ExtrudeInfo &plate,
                            const QMap<QString, QVariant> &pr, double &s, double &z, double &w0, double &w1);
    // 모서리 R 기록(EdgeFillet) → 돌기·파내기 단면 (resolve 가 부름)
    static bool filletSection(MyGraphicsScene *scene, const QString &plateUuid, const QMap<QString, QVariant> &pr,
                              ExtrudeInfo &info);

    // ── 원호–직선 R (2026-12-05, 사용자 요청: 측면도에서 하우징 원호와 수직판 사이 R, 3D 에도) ──
    //   판 뷰에서 직선(판 면)과 원(합친 회전체 외형)이 만나는 안쪽 모서리에 살 붙이기 R.
    //   뷰 좌표 (s, Z): R 호 중심 o, 접점 t1(직선)·t2(원), 직선과 원의 교점 p, 조각 고리 ring (재료 쪽으로 조금 내밈)
    struct FreeFillet {
        QString plate;
        QString viewId;
        int viewKind = 0;
        double normalDeg = 0.0;  // 모서리 방향(= 뷰 법선 n) 각도
        double r = 0.0;
        QPointF o, t1, t2, p, cc;
        double cr = 0.0;         // 원 반지름
        QPolygonF ring;          // 조각 단면 (반시계)
        double w0 = 0.0, w1 = 0.0;
        QPointF at;              // 도면 위 기준점 (접점 t1)
    };
    //   line = 뷰의 직선(도면 두 점), circC·circR = 뷰의 원(도면), pickLine·pickArc = 클릭 점(없으면 null)
    static bool lineArcFilletOf(MyGraphicsScene *scene, const QString &plate, const FaceView &view, const QLineF &line,
                                const QPointF &circC, double circR, double r, const QPointF *pickLine,
                                const QPointF *pickArc, FreeFillet &out, QString *why = nullptr);
    // 뷰를 다 그린 뒤: 원호–직선 R 이 닿는 원(합친 회전체 외형, 따로 그려짐)에서 R 조각 속 구간을 빼고 호로 바꿈
    static void trimFreeFilletCircles(IAppContext *ctx, MyGraphicsScene *scene, const QString &plate,
                                      const QString &viewId, int kind, double param);
};

#endif // PLATEVIEW_H
