#ifndef PARTPLACEMENT_H
#define PARTPLACEMENT_H

#include "extrudefeature.h"
#include "holefeature.h"

#include <QLineF>
#include <QList>
#include <QPainterPath>
#include <QRectF>
#include <QStringList>
#include <QPointF>
#include <QSet>
#include <QString>

class IAppContext;
class MyGraphicsScene;
class QGraphicsItem;
class QUndoStack;

// ─────────────────────────────────────────────────────────────────────────────
// PartPlacement — 부품 배치(조립) (메뉴 3D 기계용 > 부품 배치, 명령 place3d)
//
//   단면 정면도 기초 방식: 하우징을 정면 단면 + 가운데 기준(대칭) 돌출로 만들면 하우징 깊이 가운데 = Z 0.
//   AutoDraft 의 축·베어링·단면 회전체는 원래 Z 0 위의 수평 축이므로, 같은 정면도 평면에 놓기만 하면 3D 위치가 맞는다.
//
//   · 배치 기록 = 레지스트리 type "MechPlacement"
//       props: Source(원본 부품 UUID), Flip(뒤집기), ox/oy(놓은 자리 = 부품 왼쪽 끝면 중심, 뒤집어도 왼쪽 끝 기준),
//              HoleMode/HoleClear/HoleTol(축의 하우징 구멍), Mount(베어링·커버가 끼워진 축 배치 UUID — 축을 옮기면 따라감)
//   · 원본(부품도)은 도면에 그대로 남는다. 3D 에는 배치본만 나오고, 배치가 하나도 없는 원본은 예전처럼 원래 자리에 나온다.
//   · 배치 선 = "조립" 레이어에 원본 모양을 다시 그린 선. 태그 MECH_VIEW_ID = "place:<UUID>"
//       → 투상도 다시 그리기 때 원본 모양으로 다시 그려짐(원본을 고치면 따라감), 공간 찾기에서는 빠짐
//   · 지원 부품 (3단계): 축(MechShaft), 깊은 홈 볼베어링(MechDeepGrooveBearing), 단면 회전체(MechRevolve — 커버 등).
//       축이 수평(0°/180°)인 부품만. 모든 부품은 "부품 틀" = 왼쪽 끝 축 위 점 + 길이 L 로 다룬다.
//   · 판형 부품 (2026-12-02): 단독 돌출 판(MechExtrude, 합친 부품이면 묶음 A 전체)도 배치한다.
//       부품 틀 = 정면 외곽 상자. ox/oy = 놓은 상자의 왼쪽 아래 꼭짓점, L = 상자 폭. 깊이(Z)는 원본 그대로.
//       배치 선 = 원본 정면 선을 복제해 옮긴 것(구멍은 원으로). 하우징 구멍은 만들지 않는다.
//       하우징(단면) 절단면 깊이를 지나면 해칭(반대 방향 90°). 3D 는 원본 판 메시를 옮겨 넣는다.
// ─────────────────────────────────────────────────────────────────────────────
// 배치 깊이 설정 (PartPlacement::DepthSpec) — 클래스 밖에 둠: 같은 클래스 안 기본 인자로 쓰려면 먼저 완성돼야 함
struct PlacementDepthSpec {
    QString mode = QStringLiteral("mid");   // mid | front | back | abs
    double value = 0.0;
};

class PartPlacement {
public:
    // ── 하우징 구멍 (조립 2·3단계) ──────────────────────────────────────────
    //   배치한 부품이 단면 하우징(정면 단면 + 가운데 기준 대칭 돌출, 부품 합치기 포함)의 재료(벽)를 지나는 곳마다 구멍.
    //   · 축: 그 벽 구간의 축 지름(벽 안에서 바뀌면 큰 쪽) + 여유, 또는 끼워맞춤(축 지름 + 공차 표기)
    //   · 베어링: 베어링 폭 구간만 외경 D + H7 (베어링 자리) — 축 구멍과 겹치면 계단 구멍(카운터보어)
    //   · 단면 회전체(커버): 벽 안에 들어간 부분(스피곳)의 지름 + H7
    //   구멍은 판 구멍 목록(PlateView::holes)에 들어가 3D 커터·평면도 숨은선이 기존 경로로 나오고,
    //   단면 외형(스케치선 끈 합친 판)은 구멍 자리에서 끊기며 해칭된다.
    // ── 배치 깊이 (Z, 2026-12-03) ─────────────────────────────────────────────
    //   회전체 배치(축·베어링·커버·원기둥)의 축선 깊이. props DepthMode(mid|front|back|abs) · DepthVal.
    //   mid = 하우징 깊이 가운데 + 값, front = 하우징 앞면(+Z)에서 안쪽으로 값, back = 뒷면(−Z)에서 안쪽으로 값, abs = Z 값.
    //   하우징 = 축선이 지나가는 판 묶음 A (기록하지 않고 그때마다 찾음 → 하우징 두께를 바꾸면 따라감).
    //   축에 끼운 베어링·커버(Mount)는 그 축의 깊이를 따른다. 깊이 기록이 없는 옛 배치 = 절대 Z 0 (예전 동작).
    //   판형 부품 배치는 원본 깊이 그대로 (이 값을 쓰지 않음).
    using DepthSpec = PlacementDepthSpec;
    // 배치의 축선 Z (위 규칙으로 계산)
    static double placementZ(MyGraphicsScene *scene, const QString &placementUuid);
    // 배치의 깊이 설정 / 그 기준 하우징 이름 (없으면 빈 문자열)
    static DepthSpec depthOf(MyGraphicsScene *scene, const QString &placementUuid);
    static QString depthHostName(MyGraphicsScene *scene, const QString &placementUuid);
    // 깊이 바꾸기 (undo 매크로 하나) — 하우징 구멍·투상도를 다시 그림. 판형 배치면 false
    static bool setDepth(IAppContext *ctx, MyGraphicsScene *scene, const QString &placementUuid, const DepthSpec &d);
    // 놓기 전에: 이 자리(origin, 길이 L, 수평 축)에 놓으면 깊이 d 가 가리킬 축선 Z
    static double depthZAt(MyGraphicsScene *scene, const QPointF &origin, double length, const DepthSpec &d);
    // 회전체 배치인가 (판형이 아님)
    static bool isRevolvePlacement(MyGraphicsScene *scene, const QString &placementUuid);

    struct HoleSpec {
        QString mode = QStringLiteral("clear");   // clear(여유) | fit(끼워맞춤) | none(만들지 않음)
        double clearance = 1.0;                    // 여유 구멍: 축 지름 + clearance
        QString tolerance = QStringLiteral("H7");  // 끼워맞춤: 구멍 공차 표기
    };
    // 단면 하우징 판(A)에 배치들이 만드는 구멍 (PlateView::holes 가 부름)
    static QList<PlateHole> housingHoles(MyGraphicsScene *scene, const QString &plateUuid);
    // 이 자리로 놓으면 지나게 될 하우징 벽 수 (설정창을 띄울지 판단)
    //   depth = 놓을 깊이 (없으면 하우징마다 가운데)
    static int wallCount(MyGraphicsScene *scene, const QString &sourceUuid, const QPointF &origin, bool flip,
                         const DepthSpec *depth = nullptr);
    // 배치가 바뀐 뒤 하우징 갱신: 스케치선 끈 합친 판의 단면 외형 다시 그림 (+ regenViews 면 투상도도 다시 그림)
    static void refreshHousings(IAppContext *ctx, MyGraphicsScene *scene, bool regenViews);

    // 배치 선 태그 "place:<UUID>" / 태그인가 / 태그 → UUID
    static QString tagOf(const QString &placementUuid);
    static bool isPlacementTag(const QString &tag);
    static QString uuidOfTag(const QString &tag);

    // pos 에 있는 배치할 수 있는 원본 부품(축·베어링·단면 회전체)의 UUID. 없으면 빈 문자열
    static QString partAt(MyGraphicsScene *scene, const QPointF &pos);
    // 원본 부품의 틀: 원본 도면에서 왼쪽 끝 축 위 점 + 길이 (수평 축이 아니거나 못 읽으면 false, why = 이유)
    static bool sourceFrame(MyGraphicsScene *scene, const QString &sourceUuid, QPointF &left, double &length,
                            QString *why = nullptr);
    // 원본 부품 길이 (틀 길이)
    static double partLength(MyGraphicsScene *scene, const QString &sourceUuid);
    // 배치 기준점 후보 = 구간마다 중앙점. centers = 왼쪽 끝(뒤집지 않은 상태)에서 구간 중앙까지 거리,
    //   diameters = 그 구간 지름. 축은 구간 수만큼, 베어링·단면 회전체는 부품 전체 가운데 하나 (지름 0).
    static void segmentCenters(MyGraphicsScene *scene, const QString &sourceUuid, QList<double> &centers,
                               QList<double> &diameters);
    // ── 배치된 부품 안보이기 / 보이기 ─────────────────────────────────────
    //   배치 기록의 props "Hidden" 에 남겨 파일에 저장되고, 다시 그려도(redraw)·파일을 열어도 숨김이 유지된다.
    //   선은 지우지 않고 화면에서만 감춘다 → 배치 기록·하우징 구멍·3D 는 그대로.
    // 클릭한 도형이 배치 선이면 그 배치 UUID (아니면 빈 문자열)
    static QString placementOfItem(const QGraphicsItem *item);
    static bool isHidden(MyGraphicsScene *scene, const QString &placementUuid);
    // 숨김 상태를 바꾸고 그 배치 선에 바로 적용. 바뀌었으면 true
    static bool setHidden(MyGraphicsScene *scene, const QString &placementUuid, bool hidden);
    // 모든 배치의 숨김 상태를 선에 적용 (파일을 연 뒤)
    static void applyHidden(MyGraphicsScene *scene);
    // pos 위(화면 5픽셀 안)에 보이는 배치 선이 있으면 그 배치 UUID (없으면 빈 문자열)
    static QString placementAt(MyGraphicsScene *scene, const QPointF &pos);
    // 오른쪽 클릭 메뉴: pos 가 배치 선 위면 [안보이기] 메뉴를 띄우고 true (배치 선이 아니면 false → 다른 메뉴로)
    static bool execContextMenu(IAppContext *ctx, MyGraphicsScene *scene, const QPointF &pos);
    // 배치 제거: 배치 선을 지우고 배치 기록도 지움 (원본 도면은 그대로) → 하우징 구멍이 없어져 하우징 원상 복구.
    //   축 배치면 거기 끼워진(Mount) 베어링·커버 배치도 함께 제거.
    //   한 번의 undo 로 되돌릴 수 있다. 제거했으면 true
    static bool removePlacement(IAppContext *ctx, MyGraphicsScene *scene, const QString &placementUuid);
    // 원본이 축인가 (축만 하우징 구멍 설정창·HoleSpec 을 씀)
    static bool isShaft(MyGraphicsScene *scene, const QString &sourceUuid);

    // ── 판형 부품 (2026-12-02) ───────────────────────────────────────────────
    // 원본이 배치할 수 있는 판(단독 돌출, 합친 부품이면 묶음 A)인가
    static bool isPrism(MyGraphicsScene *scene, const QString &sourceUuid);
    // 판 부품의 정면 외곽 상자(도면 좌표, Y 위 + → top() = 아래 변)와 묶음 판들(A + 합친 판 B). 못 읽으면 false
    static bool prismBox(MyGraphicsScene *scene, const QString &sourceUuid, QRectF &box,
                         QStringList *members = nullptr);
    // 판 부품의 기준점 후보 (왼쪽 아래 → 오른쪽 아래 → 가운데 → 왼쪽 위 → 오른쪽 위).
    //   offsets = 상자 왼쪽 아래(원점)에서 그 점까지. 뒤집어도 상자는 같으므로 그대로 씀
    static void basePoints(MyGraphicsScene *scene, const QString &sourceUuid, QList<QPointF> &offsets,
                           QStringList &names);
    // 판 부품 면 맞춤 후보: 다른 판(하우징 등)의 정면 외형 중 세로 변·가로 변 (원본 묶음은 뺌)
    static void prismEdges(MyGraphicsScene *scene, const QString &sourceUuid, QList<QLineF> &vEdges,
                           QList<QLineF> &hEdges);
    // 판(묶음 A) plateUuid 에 딸린 판 부품 배치들 (2026-12-03) — 부품 합치기의 B 판처럼 쓰는 가상 판:
    //   · BoolCutter: 그 판을 지나가는 배치(하우징 재료와 겹친 부분만) · 부품 합치기로 뺀 배치
    //   · BoolMerged: 부품 합치기로 합친 배치 (놓은 자리 바깥 외형 그대로, 떨어져 있어도)
    //   단독 돌출 모양: standalone, rings = 도면 X, Y (바깥 반시계), x0~x1 = 부품 깊이(Z), boolTarget = plateUuid,
    //   uuid = 배치 UUID, name = 배치 이름. 평면·측면 투상도(PlateView::bosses)·정면 단면(BoolMenu)·3D 가 처리한다.
    static QList<ExtrudeInfo> prismMembers(MyGraphicsScene *scene, const QString &plateUuid);
    // ── 배치 합치기 (부품 합치기의 B = 배치, 2026-12-03) ──
    //   배치 기록 props BoolInto = A, BoolKeepLines(조립 선으로 남김), A 의 "Bool" 목록에 {with: 배치, op}
    // 배치가 합쳐진 판 A (없으면 빈 문자열), op = 방법 (ExtrudeFeature::BoolOp)
    static QString boolTargetOf(MyGraphicsScene *scene, const QString &placementUuid, int *op = nullptr);
    // 하우징(판 묶음 A) 투상도를 그릴 때 그 하우징을 지나가는 회전체 배치도 같은 뷰에 그림 (2026-12-03, ProjectionView::drawView).
    //   "조립" 레이어 · 뷰 태그 viewId (하우징 투상도를 다시 그리면 함께 지워지고 다시 그려짐).
    //   평면도 = 축 방향 띠(외형·턱·모따기 선, 하우징 재료에 가려지는 곳은 생략 — 하우징 구멍 숨은선이 대신) + 중심선,
    //   측면도 = 보는 쪽 끝면이 하우징 밖으로 나와 있으면 원(가장 큰 지름 + 끝면 지름) + 중심선. 보조 투상도는 아직
    //   partLayer = 하우징 외형선 레이어 — 부품 합치기로 이 판에 합친(흡수) 회전체 배치는 이 레이어로 (2026-12-03)
    static void drawInHousingView(IAppContext *ctx, MyGraphicsScene *scene, const QString &plateUuid,
                                  const QString &viewId, int kind, double param, const QString &partLayer = QString());
    // 배치가 놓인 자리의 바깥 외형 (도면 X, Y — 속 구멍은 메움).
    //   판 부품 배치 = 놓은 판 외형, 회전체 배치(축·단면 회전체, 2026-12-03) = 정면 윤곽(축선 위·아래 대칭)
    static QPainterPath placedShape(MyGraphicsScene *scene, const QString &placementUuid);
    // 배치의 깊이(Z) 범위 — 판 부품 = 원본 깊이, 회전체 = 축선 깊이 ± 가장 큰 반지름
    static bool placedZRange(MyGraphicsScene *scene, const QString &placementUuid, double &z0, double &z1);
    // ── 회전체 배치 합치기 (부품 합치기 B = 축·단면 회전체 배치, 2026-12-03) ──
    //   합치기(union) = 하우징 구멍 대신 재료 (그 배치 몫의 H7 구멍은 사라짐) / 빼기(subtract) = 공차 없이 부품 모양 그대로 구멍
    // 판 묶음 A 에 합친(union) 회전체 배치들: rings = 정면 윤곽, x0~x1 = 깊이 범위, boolRole = BoolMerged, uuid = 배치.
    //   정면 외형(BoolMenu::drawOutline)·뷰 범위(PlateView)가 쓰고, 깊이 z 단면은 revolveSliceAt 으로
    static QList<ExtrudeInfo> revolveMembers(MyGraphicsScene *scene, const QString &plateUuid);
    // 회전체 배치를 깊이 z 평면(정면 기준 Z)에서 자른 도면 (X, Y) 모양 — 반지름 r 인 곳의 반폭 √(r² − (z − 축선 깊이)²)
    static QPainterPath revolveSliceAt(MyGraphicsScene *scene, const QString &placementUuid, double z);
    // 합치기 B 로 고를 수 있는 회전체 배치인가 (원본이 축·단면 회전체 — 베어링은 제외)
    static bool isMergeableRevolve(MyGraphicsScene *scene, const QString &placementUuid);
    // pos 를 품은 배치 (판 부품·합칠 수 있는 회전체, 숨긴 것 제외). freeOnly = 아직 합치지 않은 배치만
    static QString prismPlacementAt(MyGraphicsScene *scene, const QPointF &pos, bool freeOnly);
    // 놓기 미리보기 경로 (왼쪽 끝 중심 = (0,0) 기준; flip 이면 좌우 반전, 같은 길이 범위 [0, L])
    static QPainterPath ghostPath(MyGraphicsScene *scene, const QString &sourceUuid, bool flip);

    // ── 놓기 맞춤 (조립 3단계 도구) ─────────────────────────────────────────
    // 놓인 배치들의 축선 높이 (Y) 목록 — 축선 맞춤 후보
    static QList<double> axisLines(MyGraphicsScene *scene);
    // 축선 y 위의 턱 면 X 목록 — 그 축선에 놓인 부품의 단 경계·끝면 + 하우징 벽 면
    static QList<double> shoulderFaces(MyGraphicsScene *scene, double axisY);
    // 축선 목록 + 축선마다 턱 면 목록을 한 번에 (하우징·부품 단면을 한 번만 계산 — 속도)
    static void snapTargets(MyGraphicsScene *scene, QList<double> &axes, QList<QList<double>> &faces);

    // 배치 등록 + 배치 선 그리기 (undo 가능, 호출부 매크로 안에서 불러도 됨). 반환 = 배치 UUID
    //   origin = 놓은 자리의 부품 왼쪽 끝면 중심. holes 는 축에만 쓰임
    //   regenViews = false 면 하우징 투상도(평면·측면·단면도)는 다시 그리지 않음 (단면 외형만)
    //   depth = 축선 깊이 (회전체만, 기본 하우징 가운데)
    static QString place(IAppContext *ctx, MyGraphicsScene *scene, const QString &sourceUuid, const QPointF &origin,
                         bool flip, const HoleSpec &holes, QString *error = nullptr, bool regenViews = true,
                         const DepthSpec &depth = DepthSpec());
    // 배치 선을 원본의 지금 모양으로 다시 그림 (하나 / 전체). 반환 = 다시 그린 배치 수
    static void redraw(IAppContext *ctx, MyGraphicsScene *scene, const QString &placementUuid);
    static int redrawAll(IAppContext *ctx, MyGraphicsScene *scene);
    // 계산 캐시 범위 (하우징 갱신 한 번 동안): 지금 이 도면에 켜져 있나 / 범위 번호 (새 범위마다 바뀜)
    //   PlateView::holes 등이 같은 범위 안에서 결과를 다시 쓰는 데 씀 (속도)
    static bool calcCacheActive(MyGraphicsScene *scene);
    static int calcCacheGeneration();
    // 계산 캐시 범위를 밖에서 여닫기 (도면을 바꾸지 않는 긴 계산 — 예: 3D 모델 만들기 — 동안 같은 계산을 다시 씀)
    //   CacheScope 객체가 살아 있는 동안 유효. 그 사이에 도면(배치·판·선)을 바꾸면 안 된다.
    class CacheScope {
    public:
        explicit CacheScope(MyGraphicsScene *scene);
        ~CacheScope();
        CacheScope(const CacheScope &) = delete;
        CacheScope &operator=(const CacheScope &) = delete;
    };

    // 원본에 배치가 하나라도 있나 (있으면 3D 에서 원본은 빼고 배치본만)
    static bool hasPlacements(MyGraphicsScene *scene, const QString &sourceUuid);
    // 배치가 없는 원본 베어링·단면 회전체가 배치된 원본 축(부품도)에 끼워져 있나
    //   → 그 축 부품도의 일부로 보고 3D 에서 뺀다 (조립 3D 에 부품도의 베어링이 따로 떠 보이지 않게)
    static bool onPlacedShaftDrawing(MyGraphicsScene *scene, const QString &sourceUuid);
    // 배치 기록 목록 (UUID)
    static QStringList placements(MyGraphicsScene *scene);

    // MOVE: 배치 선이 모두 함께 옮겨진 배치는 기록(ox/oy)도 같은 만큼 옮긴다 (같은 undo 매크로 안에서).
    //   옮긴 축 배치에 끼워진(Mount) 베어링·커버 배치는 선이 선택되지 않았어도 따라 옮기고 다시 그린다.
    //   반환 = 따라 옮긴 배치 수 (0 보다 크면 하우징 구멍을 다시 계산해야 함 — refreshHousings)
    //   movedPlates = 이번 MOVE 로 따라간 판(돌출) 기록 — 부품 합치기로 그 판에 합친 배치도 같이 옮긴다
    //   (합친 배치는 배치 선이 없을 수 있음 — 하우징 외형에 흡수, 2026-12-03)
    static int followMove(IAppContext *ctx, MyGraphicsScene *scene, QUndoStack *undo,
                          const QSet<QGraphicsItem *> &moved, const QPointF &delta,
                          const QStringList &movedPlates = QStringList());
    // ERASE: 지운 태그 중 선이 하나도 안 남은 배치 = 사용자가 배치를 지운 것 → 기록도 지움 (같은 undo 매크로 안에서)
    static int syncAfterErase(MyGraphicsScene *scene, QUndoStack *undo, const QSet<QString> &touchedTags);
};

#endif // PARTPLACEMENT_H
