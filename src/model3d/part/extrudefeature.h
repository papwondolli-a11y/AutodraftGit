#ifndef EXTRUDEFEATURE_H
#define EXTRUDEFEATURE_H

#include "partsymmetry.h"
#include <QList>
#include <QMap>
#include <QPainterPath>
#include <QPointF>
#include <QPolygonF>
#include <QRectF>
#include <QSet>
#include <QSharedPointer>
#include <QString>
#include <QTransform>

class MyGraphicsScene;
class IAppContext;
class QGraphicsItem;
class QUndoStack;
struct SymbolInfo;

// ─────────────────────────────────────────────────────────────────────────────
// ExtrudeFeature — 측면도에 그린 닫힌 공간을 축 방향으로 돌출 (메뉴 "3D 기계용 > 돌출", 명령 ext3d)
//
//   단면 회전체(호스트)의 좌·우측면도 안(또는 걸쳐서)에 그린 공간을 해치 명령처럼 고른다(투상 원도 경계).
//   단면 = 호스트 로컬 (y, z) 평면 다각형 (좌측면도 오른쪽 = +z, 우측면도 오른쪽 = −z, 위 = +y).
//   돌출 범위(축 방향 x): 그 측면도 쪽 호스트 끝면에서 offset 만큼 안쪽부터 depth 만큼.
//   merge = 호스트와 한 덩어리 (Blender Union), 아니면 새 부품.
//   레지스트리 type "MechExtrude": Name, Host, ViewId, ViewKind, Box, Picks, Region, Offset, Depth, Merge.
//   공간은 3D·투상도를 만들 때마다 다시 찾는다(선을 고치면 따라감, 못 찾으면 등록 때 모양).
// ─────────────────────────────────────────────────────────────────────────────
//   단독 돌출 (2026-11-22): 호스트 없이 도면의 닫힌 공간(사각형·원·폴리라인·복합)을 도면에 수직(Z, 보는 쪽 +)으로 돌출.
//   props Standalone = true, Offset = 시작 Z, Depth, Symmetric(가운데 대칭). rings = 도면 좌표 (X, Y), x0~x1 = Z 범위.
//   공간 안의 닫힌 모양(섬)은 관통 구멍, 공간 안의 구멍R·구멍P(HoleItem)는 Z 방향 구멍(앞면 = 보는 쪽 면에서 파고듦).
//   판 돌기 (2026-11-23): 판의 측면도·보조 투상도 안에 그린 공간을 그 뷰의 바깥 법선(보는 쪽)으로 돌출.
//   props PlateBoss = true, Host = 판, ViewId = 그린 뷰, Depth, Merge. 로컬 = 판 기준점 a0, 각도 = 법선 각,
//   x = 법선 방향(판 표면 → 바깥), (y, z) = (뷰 가로 s, 두께 Z). 시작 = 그 단면 아래 판 표면의 가장 깊은 곳, 끝 = 가장 앞 + Depth.
//   파내기 (2026-11-23, props Cut / Through / PlateFront): 같은 공간 고르기로 재료를 뺀다.
//     판 측면·보조 뷰 = 그 면에서 안쪽으로 (x = 표면 가장 깊은 곳 − Depth ~ 가장 앞, 관통 = 반대쪽 면까지),
//     판 정면 = 앞면 Z = z1 에서 −Z 로 Depth (관통 = z0 까지), 회전체 측면도 = 돌출과 같은 범위의 홈.
// 둥근 회전체 면 위 원형 돌기의 바닥 R (2026-12-28, 사용자 요청) — 돌기 옆면과 둥근 면에 함께 닿는 공(반지름 R)이
//   돌기를 한 바퀴 돌며 지나간 자리. 평평한 바닥과 달리 방향(각)마다 접점 높이가 달라 격자로 갖는다.
//   점 = 돌기 축에서 (s, z), 높이 w. 각 k 의 호: j = 0 이 돌기 옆면 접점, j = nv 가 둥근 면 접점
struct RoundFoot {
    struct P {
        double s = 0.0, z = 0.0, w = 0.0;
    };
    int nu = 0, nv = 0;
    double r = 0.0;                 // R
    QList<P> pts;                   // nu × (nv + 1)
    QList<double> low;              // 그 점 바로 아래 살의 밑면 (둥근 면 조금 속)
    QList<P> centers;               // 각마다 공의 중심
    double wTop = 0.0;              // 가장 높은 돌기 옆면 접점
    double wLow = 0.0;              // 가장 낮은 밑면
    double out = 0.0;               // 축에서 가장 먼 접점까지
    const P &at(int k, int j) const { return pts.at(((k % nu + nu) % nu) * (nv + 1) + j); }
    double lowAt(int k, int j) const { return low.at(((k % nu + nu) % nu) * (nv + 1) + j); }
};

struct ExtrudeInfo {
    QString uuid;
    QString name;
    bool standalone = false; // 단독 돌출 (호스트 없음)
    bool plateBoss = false;  // 판의 측면도·보조 투상도 안에 그린 공간 → 그 면에 붙는 돌기 (host = 판, viewId = 그린 뷰)
    bool edgeFillet = false; // 모서리 R 조각 (plateBoss 의 하나, FILLET 으로 판 투상도 선)
    double filletS = 0.0, filletZ = 0.0, filletR = 0.0;   // 모서리 R: 꼭짓점 (s, Z) · 반지름
    int filletDs = 0, filletDz = 0;                        // 모서리 R: 조각 사분면 방향
    // 모서리 모따기 C (2026-12-07, 사용자 요청: CHAMFER 가 3D 에 반영되지 않음) — 모서리 R 과 같은 기록·같은 경로
    //   (사분면 조각)이지만 R 호 대신 빗변 하나: 조각 고리 = 삼각형. filletR = 두 거리 중 큰 값(조각이 차지하는 사각
    //   크기 — 맞는지 확인·3D 남는 살 계산용), chamferS·chamferZ = 꼭짓점에서 s 쪽·Z 쪽으로 깎는 거리
    bool filletChamfer = false;
    double chamferS = 0.0, chamferZ = 0.0;
    // 원호–직선 R (2026-12-05, 사용자 요청: 측면도에서 하우징 원호와 수직판 사이 R) — 사분면 R 이 아니라
    //   조각 고리(rings)를 기록에 그대로 저장. filletS/Z = R 호 중심, Ds = Dz = 0. 좌표는 뷰 (s, Z)
    bool filletFree = false;
    QPointF filletT1, filletT2;   // 접점: T1 = 직선(면) 위, T2 = 원 위
    QPointF filletCc;             // 닿는 원(회전체 외형)의 중심 (s, Z)
    double filletCr = 0.0;        // 닿는 원의 반지름
    QPointF filletP;              // 직선과 원이 만나는 점 (원래 각진 꼭짓점) — 원의 T2~P 구간이 조각 속
    bool filletPath = false;   // 둘레 R: 판 윗면·아랫면 모서리를 경로(곧은 면 구간 또는 접선으로 이어진 둘레)를 따라 깎음
    QList<QPointF> filletPathPts;   // 둘레 R 경로 (도면 X, Y — 판 외곽 고리 순서)
    bool filletPathClosed = false;  // 둘레 R 경로가 한 바퀴인가
    // 기운 모서리 R (2026-12-24, 사용자 보고: 단면 A-A 에서 리브 모서리 하나에만 R 이 들어감) — 리브 빗변처럼 비스듬한 면의
    //   모서리. 경로 R 의 하나(filletPath 도 true)라 곧은 R 계산에는 끼지 않는다.
    //   모서리는 법선 위치 x0(=w0) 에서 (filletS, filletZ), w 가 1 늘 때마다 (leanS, leanZ) 만큼 옮겨 감 (둘 중 하나만 0 이 아님)
    //   w 가 같은 단면에서 둥근 면은 타원: 기운 방향 반지름 = R·√(1 + 기울기²)
    bool filletLean = false;
    double leanS = 0.0, leanZ = 0.0;
    bool leanFoot = false;     // 빗변 아래에 각진 발(세로 면)이 남음 — 위에서 보면 아래 끝 모서리가 각져 보임
    bool filletFront = false;  // 모서리 R: 정면도(단면 외형)에서 넣은 R — 앞뒤(Z)로 뻗은 모서리, rings = 도면 X, Y
    bool plateFront = false; // 판 정면(판 공간 안)에 그린 공간 → 앞면에서 −Z 로 파내기 (rings = 도면 X, Y)
    bool sketchConcealed = false; // 투상도 파내기가 바깥면으로 관통 → 스케치 선을 숨기고 그 뷰에 열린 변을 뺀 윤곽을 그림
    bool revolveCore = false; // 회전체 재료 속에 묻힌 심 판 (RevolveCore) — 자기 모서리는 그리지 않음
    bool occludeOnly = false; // 투상도 가림 판정에만 쓰는 입체 (판에 합친 회전체 몸통) — 모서리는 그리지 않음
    // occludeOnly 회전체 토막의 정확한 모양 (rings 는 72각형 어림) — 판 선을 실제 원·윤곽 위에서 끊는 데 씀 (2026-12-28)
    double bodyOut = 0.0;    // 바깥 반지름 (0 = 없음)
    double bodyIn = 0.0;     // 안쪽 반지름
    double bodyZ = 0.0;      // 축의 Z
    QList<QList<QPolygonF>> bodyKeeps;   // 윤곽 남기기 고리들 (모두의 안쪽만 재료)
    bool grown = false;      // 회전체 재료 속까지 늘린 판 (PartPlacement::growIntoRevolves) — 투상도에서 선 끝까지 촘촘히 판정
    bool cut = false;        // 파내기 (메뉴 "파내기", cut3d) — 3D 는 커터로 빼고, 투상도는 파낸 모서리
    bool through = false;    // 파내기: 관통 (판 반대쪽 면까지)
    bool keepInside = false; // 회전체 측면도 파내기: 고른 윤곽(rings) 바깥을 깎고 안쪽만 남김 (OutlineKeep, 2026-12-27)
    bool symmetric = false;  // 단독: 시작 Z 를 가운데로 대칭
    // 판 돌기 "안쪽에서 시작" (2026-12-24, 사용자 요청: 측면도에 그린 리브를 보스 가운데에):
    //   판 표면이 아니라 부품의 보는 쪽 끝면에서 offset 만큼 들어간 곳부터 안쪽으로 depth (props FromEnd, Offset)
    bool fromEnd = false;
    // 원형 돌기의 둘레 R (2026-12-28, 사용자 요청: 원기둥 돌출의 둘레면과 바닥면 사이 R) — 기록 props FootR·TopR.
    //   돌기 기록에 값으로 적으므로 대칭 짝·이동·복사가 그대로 따라간다. 원형 돌기가 아니거나 높이에 안 맞으면 0
    double footR = 0.0;      // 바닥 R (살 붙임, 바깥으로 footR 만큼 퍼짐)
    double topR = 0.0;       // 윗변 R (깎음)
    QSharedPointer<const RoundFoot> foot;   // 둥근 면 위의 바닥 R 모양 (roundSeat 이고 footR > 0 일 때)
    bool roundSeat = false;  // 밑면을 둥근 회전체 면까지 내린 돌기 (2026-12-28) — 정면에서 회전체 단면 안의 선은 뺌
    QString host;            // 호스트 회전체 UUID (판 돌기면 판 UUID)
    QString viewId;          // 그린 측면도
    int viewKind = 0;        // ProjectionView::Left / Right
    bool merge = false;
    double offset = 0.0;
    double depth = 10.0;
    QList<QPolygonF> rings;  // 로컬 (y, z) — 바깥 반시계 / 구멍 시계
    double x0 = 0.0;         // 호스트 로컬 축 방향 범위
    double x1 = 0.0;
    QPointF a0;              // 호스트 축 시작점(도면)
    double angleDeg = 0.0;
    // 부품 합치기(bool3d)의 B(도구) 판: 어떻게 쓰이는가
    enum BoolRole { BoolNone = 0, BoolConsumed = 1, BoolCutter = 2, BoolMerged = 3 };
    int boolRole = BoolNone; // Consumed = A 모양에 계산해 넣음(따로 안 그림), Cutter = A 에서 뺄 커터, Merged = A 에 합침
    QString boolTarget;      // A 의 UUID
};

class ExtrudeFeature {
public:
    // 현재 도면 기준으로 단면·범위 계산. 실패하면 false
    static bool resolve(MyGraphicsScene *scene, const QString &uuid, ExtrudeInfo &info);
    // [점검] 마지막 공간 다시 찾기(repickRegion)가 끝난 판정 이름 (get_records)
    static QString lastRepickWhy();
    // resolve 의 실제 계산. resolve 는 하우징 갱신 중(PartPlacement 계산 캐시 범위)이면 결과를 캐시해 다시 씀
    //   (도면 선에서 판 공간을 다시 찾는 무거운 계산이 한 번의 갱신에 수십 번 불려 느렸음)
    static bool resolveUncached(MyGraphicsScene *scene, const QString &uuid, ExtrudeInfo &info);
    // 원형 돌기 R 기록: key = "FootR"(바닥) / "TopR"(윗변), r = 0 이면 뺌. 대칭 짝(SymGroup)도 함께 (onlyThis 면 이 기록만).
    //   값이 바뀐 기록 수를 돌려줌. 다시 그리기는 부르는 쪽에서
    static int setRoundR(MyGraphicsScene *scene, QUndoStack *undo, const QString &uuid, const QString &key, double r,
                         bool onlyThis = false);
    // 호스트에 붙은 돌출 UUID 들
    static QList<QString> attachedTo(MyGraphicsScene *scene, const QString &hostUuid);

    // 기록이 지금 도면에서 나타내는 공간 (도면 좌표, 그린 자리 그대로). 못 찾으면 빈 경로
    static QPainterPath currentArea(MyGraphicsScene *scene, const QString &uuid);

    // ── 부품 합치기 (메뉴 "3D 기계용 > 부품 합치기", bool3d) ──
    //   A(남는 판) props "Bool" = [{"with": B, "op": "union|subtract|intersect"}], B props "BoolInto" = A.
    //   두 판의 Z 범위가 같으면(빼기는 B 가 A 의 Z 를 덮으면, 겹침은 항상) A 의 평면 모양에 바로 계산 → 하나의 판.
    //   Z 가 다르면 합치기 = B 를 A 의 합침(Blender Union), 빼기 = B 를 A 의 커터(Blender Difference).
    enum BoolOp { BoolUnion = 0, BoolSubtract = 1, BoolIntersect = 2 };
    static QString boolOpKey(int op);
    // 미리보기: A·B 의 지금 모양으로 결과 평면 모양·Z 범위. exact = 평면 계산으로 끝남(false 면 Blender 에서 처리)
    static bool previewBool(MyGraphicsScene *scene, const QString &a, const QString &b, int op, QPainterPath &result,
                            double &z0, double &z1, bool &exact);
    // 등록 (undo 가능). newName 이 비지 않으면 A 이름 바꿈
    static bool setBool(MyGraphicsScene *scene, QUndoStack *undo, const QString &a, const QString &b, int op,
                        const QString &newName, QString *error);
    // 풀기: uuid 가 A 면 모든 B 를, B 면 그 관계만 풀어 줌. 반환 = 영향받은 판들
    static QStringList clearBool(MyGraphicsScene *scene, QUndoStack *undo, const QString &uuid);
    // 합친 판의 스케치 선 끄기·보기 (A props "SketchHidden"). 끄면 A·B 의 지금 모양을 기록해 두고 그 모양을 씀
    static bool sketchHidden(MyGraphicsScene *scene, const QString &uuid);
    static void setSketchHidden(MyGraphicsScene *scene, QUndoStack *undo, const QString &a, bool hidden);
    // 파일을 연 직후: 스케치선을 끈 합친 판들의 저장 모양(Region)을 지금 선으로 다시 만듦 (실행 취소 없음).
    //   예전 저장 모양은 호를 거칠게(R10 = 4 조각) 꺾은선으로 바꾼 것이라 3D 둥근 면이 띠로 보였음. 반환 = 고친 기록 수
    static int refreshHiddenRegions(MyGraphicsScene *scene);
    // 판의 고리 → 경로 (OddEven)
    static QPainterPath ringsPath(const QList<QPolygonF> &rings);

    // 도형 이동(MOVE)에 돌출·파내기 기록이 따라가기
    //   이동 전: 스케치(바깥 윤곽 선)가 모두 옮겨질 기록들 → 이동 후: 기록(사각·고른 점·모양)을 그만큼 옮기고 투상도 갱신
    //   값 = 이동 전 측면도 중심 (회전체에 붙은 돌출은 측면도가 함께 옮겨진 만큼을 뺀다)
    static QMap<QString, QPointF> sketchesMovedBy(MyGraphicsScene *scene, const QSet<QGraphicsItem *> &moved);
    //   moved = 이번에 함께 옮긴 객체들. 부품의 투상도 선이 모두 그 안에 있으면 이미 같은 만큼 옮겨졌으므로
    //   투상도를 다시 계산하지 않는다 (전체 MOVE 끝의 긴 지연 원인이었음)
    static void followMove(IAppContext *ctx, MyGraphicsScene *scene, const QMap<QString, QPointF> &records,
                           const QPointF &delta, const QSet<QGraphicsItem *> *moved = nullptr);
    // 스케치선을 끈 합친 판: 결과 외형선("boolout:<A>" 태그)이 모두 옮겨지면 A·B 기록도 따라가고(records 에 추가),
    //   숨긴 스케치 선도 같이 옮겨야 한다(extra 에 추가 — 다시 켰을 때 판 자리와 맞게)
    // 기록 uuid 의 지금 공간 경계 위에 놓인 사용자 스케치 선들 (숨긴 선 포함)
    static QSet<QGraphicsItem *> sketchItemsOf(MyGraphicsScene *scene, const QString &uuid);
    // 옮기는 선 중 "옮기지 않는 다른 돌출·파내기의 경계"에도 쓰이는 선 (두 판이 한 변을 같이 쓰는 경우)
    //   — 이동 도구가 그 자리에 복사본을 남겨 남은 판의 경계가 끊기지 않게
    static QSet<QGraphicsItem *> sharedSketchLines(MyGraphicsScene *scene, const QSet<QGraphicsItem *> &moved);
    // ── 스케치 복사에 돌출·파내기 값이 따라가기 (2026-12-28, 사용자 요청: 구멍처럼 COPY 하면 속성도 복사) ──
    //   복사할 선들이 어떤 돌출·파내기의 바깥 윤곽을 모두 덮으면 그 기록의 지금 모양을 담아 두고,
    //   복사 뒤 같은 부품·같은 뷰 안이면 새 자리에 같은 값(깊이·관통·종류)으로 등록한다.
    //   단독 판과 대칭 짝 기록은 대상이 아님
    struct SketchCopy {
        QString uuid;
        QPainterPath region;                   // 함께 복사하는 고리만 (도면 좌표)
        QRectF box;
        QList<QPointF> picks;
    };
    static QList<SketchCopy> sketchesCopiedBy(MyGraphicsScene *scene, const QSet<QGraphicsItem *> &copied);
    // 복사한 선이 장면에 들어간 뒤 (undo 매크로 안에서). map = 원본 → 복사본 자리. 반환 = 만든 돌출·파내기 수
    static int copySketches(IAppContext *ctx, MyGraphicsScene *scene, const QList<SketchCopy> &list,
                            const QTransform &map);
    // 붙여넣기: 원본 선 → 복사본 선 짝에 MECH_PASTE_EXTRUDE 표시 (Ctrl+C 때)
    static void tagPasteSketches(MyGraphicsScene *scene, const QList<QPair<QGraphicsItem *, QGraphicsItem *>> &pairs);
    // 옮기는 선 중 붙여넣은 스케치(아직 원본과 겹친 자리)가 통째로 든 것 — MOVE 뒤 copySketches 로 새로 만듦.
    //   following = 원본 기록이 이미 따라가는 것 (새로 만들지 않음)
    static QList<SketchCopy> pastedSketchesIn(MyGraphicsScene *scene, const QSet<QGraphicsItem *> &moved,
                                              const QStringList &following);
    static void outlinesMovedBy(MyGraphicsScene *scene, const QSet<QGraphicsItem *> &moved,
                                QMap<QString, QPointF> &records, QSet<QGraphicsItem *> &extra);
    // 부품의 정면을 옮기면 측면도·평면도·단면은 기준점을 따라 같이 간다 → 그 뷰에 직접 그린 스케치·구멍과 돌출 기록도
    //   같은 만큼 옮겨야 함 (2026-12-28 사용자 보고: 정면과 단면만 골라 옮기면 다리·돌기 스케치가 남아 모양이 깨짐)
    struct ViewFollow {
        QSet<QGraphicsItem *> items;    // 고르지 않았지만 함께 옮길 객체
        QStringList viewIds;            // 부품을 따라가는 뷰들
        bool rigid = false;             // 부품 전체가 그대로 평행이동 → 뷰 선도 옮기기만 하면 됨 (다시 계산 불필요)
    };
    // 아무것도 옮기기 전에, outlinesMovedBy 다음에 부를 것. records 에 그 뷰에 그린 돌출·파내기를 더한다
    static ViewFollow viewFollowers(MyGraphicsScene *scene, const QSet<QGraphicsItem *> &moved,
                                    QMap<QString, QPointF> &records);
    // 뷰를 숨기기 직전: 그 뷰에 그린 돌출·파내기의 기록을 지금 모양으로 맞춤 (숨긴 동안은 기록 모양을 쓰므로)
    static void freezeRegions(MyGraphicsScene *scene, QUndoStack *undo, const QString &host, const QString &viewId);
    // 숨긴 뷰에 그린 스케치 선들 (숨김 대상) — 판 자체의 윤곽·정면 파내기에도 쓰는 선은 뺌
    //   half = 그중 반쪽 보기 때문에 숨기는 선 (숨는 쪽에 통째로 든 것, 2026-12-25). 대칭선에 걸친 선은 숨기지 않음
    static QSet<QGraphicsItem *> concealedSketchItems(MyGraphicsScene *scene, QSet<QGraphicsItem *> *half = nullptr);
    // 반쪽 보기로 숨긴 스케치 선 중 사각에 걸치는 것 (QGraphicsScene::items(사각) 은 숨긴 도형을 빼므로 따로 찾음)
    static QList<QGraphicsItem *> halfHiddenSketchIn(MyGraphicsScene *scene, const QRectF &box);

    // ── 속성 도크: 판 높이·두께 편집 ──
    // 도형 item 이 속한 판(단독 돌출) UUID — 판의 바깥 윤곽 스케치 선이거나 판 투상도(MECH_VIEW_ID) 선. 없으면 빈 문자열
    static QString plateOfItem(MyGraphicsScene *scene, QGraphicsItem *item);
    // 판의 밑면 높이·두께를 바꿈 (undo 가능, 투상도·3D 갱신). 가운데 대칭 기록이면 일반(밑면 기준) 기록으로 바꿔 저장
    //   윗면이 바뀌면 부품 합치기로 묶인 같은 부품 안에서 그 위에 쌓인 판들(밑면 = 이 판 윗면, 평면이 겹침 —
    //   그 위에 또 쌓인 판 포함)도 같은 만큼 옮김. 개별 부품으로 쌓인 판은 그대로
    static bool setPlateHeight(IAppContext *ctx, MyGraphicsScene *scene, const QString &uuid, double bottom,
                               double thickness, QString *error);
    // ── 깊이 맞춤 (2026-11-28): 새 판의 깊이(Z) 위치를 기준 판에 맞춘 "관계"로 저장 ──
    //   props AlignTo(기준 판 UUID) · AlignMode(center | front | back | offset) · AlignDist(offset: 앞면에서 안쪽 거리).
    //   Z 는 resolve 때마다 기준 판의 지금 Z 범위로 계산 (기준 판 두께·높이를 바꾸면 따라감, Offset·Symmetric 은 안 씀).
    //   앞면 = +Z 쪽(보는 쪽), 뒷면 = −Z 쪽.
    struct DepthAlign {
        QString host;                          // 비면 맞춤 없음
        QString mode = QStringLiteral("center");
        double dist = 0.0;
    };
    // 판의 깊이 맞춤 (없으면 false)
    static bool depthAlign(MyGraphicsScene *scene, const QString &uuid, DepthAlign &out);
    // 기준 판 host 의 지금 Z 범위로, 두께 depth 인 판을 mode 로 맞춘 Z 범위
    static bool alignedRange(MyGraphicsScene *scene, const QString &host, const QString &mode, double dist,
                             double depth, double &z0, double &z1);
    // 깊이 맞춤 바꾸기 (undo, 투상도 갱신). a.host 가 비면 맞춤을 풀고 지금 Z 를 시작 높이·두께로 고정
    static bool setDepthAlign(IAppContext *ctx, MyGraphicsScene *scene, const QString &uuid, const DepthAlign &a,
                              QString *error);
    // 이 판에 (직접·간접으로) 깊이를 맞춘 판들 — 이 판이 바뀌면 함께 다시 그림
    static QStringList alignedDependents(MyGraphicsScene *scene, const QString &uuid);
    // 맞춤 방식 글자 (가운데 맞춤 · 앞면 맞춤 · 뒷면 맞춤 · 앞면에서 N)
    static QString alignModeLabel(const QString &mode, double dist);
    // 합친 부품 묶음 A(판 A + 합친 판 B 들)의 전체 Z 범위 (빼기 판 제외). 깊이 맞춤 기준이 합친 부품이면 이 범위를 씀
    // 경로 → 고리 목록 (바깥 반시계 · 안쪽 구멍 시계)
    static QList<QPolygonF> pathRings(const QPainterPath &path);
    static bool groupZRange(MyGraphicsScene *scene, const QString &a, double &z0, double &z1);
    // 점 pos 를 덮는(또는 윤곽 tol 안) 판(단독 돌출) UUID — 여럿이면 가장 작은 판. exclude 는 뺌. 없으면 빈 문자열
    //   합친 부품(부품 합치기)은 묶음 전체를 한 판으로 보고 묶음 A 를 돌려줌 (위 판·아래 판 어디를 눌러도 같은 결과)
    static QString plateAt(MyGraphicsScene *scene, const QPointF &pos, double tol, const QString &exclude = QString());

    // 판 uuid 위에 쌓인 같은 부품(부품 합치기 묶음)의 판들 (밑면 Z = 아래 판 윗면 Z, 평면 모양이 겹침). 차례로 위로 이어진 판 모두
    static QStringList platesStackedOn(MyGraphicsScene *scene, const QString &uuid);

    // 고른 공간(도면 좌표) 가운데에 가장 가까운 측면도 → 호스트·뷰. 없으면 false
    static bool findHostView(MyGraphicsScene *scene, const QPainterPath &region, QString &host, QString &viewId,
                             int &viewKind, bool keep = false);

    static QString registerExtrude(MyGraphicsScene *scene, QUndoStack *undo, const QString &host,
                                   const QString &viewId, int viewKind, const QRectF &box,
                                   const QList<QPointF> &picks, const QPainterPath &region, const QString &name,
                                   double offset, double depth, bool merge, QString *error, bool cut = false,
                                   bool through = false, bool keepInside = false,
                                   const QString &keepSketch = QString());
    // 돌기 위 돌기 (2026-12-03): 같은 뷰에서 새 스케치 공간을 품고 있는 기존 돌기들 (파내기 제외) = 받침.
    //   registerPlateBoss 가 props OnBosses 로 기록하고, resolve 때 받침 바깥 면에서 시작 + 받침 공간에 이 스케치 자리를 다시 합침
    static QStringList bossBases(MyGraphicsScene *scene, const QString &plate, const QString &viewId,
                                 const QPainterPath &region);
    // 판 돌기 등록 (plate = 판 UUID, viewId = 공간을 그린 판의 측면도·보조 투상도)
    static QString registerPlateBoss(MyGraphicsScene *scene, QUndoStack *undo, const QString &plate,
                                     const QString &viewId, int viewKind, const QRectF &box, const QList<QPointF> &picks,
                                     const QPainterPath &region, const QString &name, double depth, bool merge,
                                     QString *error, bool cut = false, bool through = false, bool fromEnd = false,
                                     double startOffset = 0.0);
    // 투상도 선을 경계로 함께 쓰는 돌기·파내기(props SketchMask)의 등록 모양을 지금 선으로 맞춤 (2026-12-24).
    //   투상도를 다시 그릴 때는 옛 투상 선을 먼저 지우므로, 지우기 전에 불러 둔다. 사용자 선이 그대로면 아무것도 안 함
    static void refreshViewEdgeRegions(MyGraphicsScene *scene, QUndoStack *undo, const QString &host);
    // 판 돌기·파내기의 대칭 짝 기록 (켜진 대칭면 조합마다, 원래 자리와 같으면 뺌). props = 원래 기록의 props
    static void registerBossMirrors(MyGraphicsScene *scene, QUndoStack *undo, const QString &uuid,
                                    const QMap<QString, QVariant> &props, const PartSymmetry::Planes &planes,
                                    const QString &name, const QPointF &ref, const ExtrudeInfo *geom = nullptr);
    // 판 정면 파내기 등록 (판 공간 안에 그린 닫힌 모양 → 앞면에서 −Z 로 depth, through = 관통)
    static QString registerPlateFrontCut(MyGraphicsScene *scene, QUndoStack *undo, const QString &plate,
                                         const QRectF &box, const QList<QPointF> &picks, const QPainterPath &region,
                                         const QString &name, double depth, bool through, QString *error);
    // 단독 돌출 등록 (zStart = 시작 Z, symmetric = 가운데 대칭)
    // 새 단독 돌출과 같은 공간을 찾는 기존 단독 돌출 기록을 지움 (지운 판 자리에 다시 그렸을 때 겹침 방지)
    //   skipBool = 부품 합치기에 쓰인 판(A·B)은 지우지 않음 (돌기·파내기 등록에서 부를 때)
    //   keep = 지우면 안 되는 판 (파내는 주인 판 — 판 전체를 파면 모양이 같아 주인 판이 지워졌음)
    static void removeSameStandalone(MyGraphicsScene *scene, QUndoStack *undo, const QPainterPath &region,
                                     bool skipBool = false, const QStringList &keep = QStringList());
    // 같은 공간을 다시 돌출해 지운 옛 판(oldIds, 지우기 전 기록 = before)의 부품 합치기 연결을 새 판(newId)으로 옮김 (undo 가능)
    //   — 합친 판 A 를 다시 돌출하면 B 판·회전체 배치의 BoolInto 가 없는 판을 가리켜 다시 합칠 수도 없던 문제 (2026-12-06)
    static void relinkBool(MyGraphicsScene *scene, QUndoStack *undo, const QMap<QString, SymbolInfo> &before,
                           const QStringList &oldIds, const QString &newId);
    // 없는 부품을 가리키는 합치기 연결(BoolInto, Bool 항목의 with)을 지움. 반환 = 고친 기록 수
    //   파일 연 직후(undo 없음), 판 기록을 지운 뒤(removeRecord·purgeDeadPlates — 스케치를 지워 A 판이 사라져도
    //   B 판·회전체 배치가 "이미 합친 것" 으로 남아 다시 합칠 수 없던 문제, 2026-12-06)
    static int purgeDanglingBool(MyGraphicsScene *scene, QUndoStack *undo = nullptr);
    static QString registerStandalone(MyGraphicsScene *scene, QUndoStack *undo, const QRectF &box,
                                      const QList<QPointF> &picks, const QPainterPath &region, const QString &name,
                                      double zStart, double depth, bool symmetric, QString *error);
};

#endif // EXTRUDEFEATURE_H
