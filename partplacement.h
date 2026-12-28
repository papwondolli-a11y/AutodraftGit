#ifndef PARTPLACEMENT_H
#define PARTPLACEMENT_H

#include "extrudefeature.h"
#include "holefeature.h"
#include "projectionview.h"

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
struct ProjDrawing;
struct CylinderParams;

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

// 부품 합치기로 판 묶음에 합친(union) 회전체 배치의 속 빈 공간(구멍) 한 토막 (2026-12-04, 사용자 요청:
//   회전체 아래 갈비살 판을 축 높이까지 그려 합치면 판이 회전체 구멍 안을 막았음 → 구멍이 같은 묶음의 판도 뚫음)
//   반지름이 일정한 원통 한 토막. 테이퍼·모따기 구간은 잘게 나눠 짧은 쪽 반지름으로 (구멍보다 크게 깎지 않게)
struct PlacedBore {
    QString placement;   // 회전체 배치 UUID
    double x0 = 0.0;     // 도면 X 범위 (축 방향)
    double x1 = 0.0;
    double y = 0.0;      // 축선 도면 Y
    double z = 0.0;      // 축선 깊이 Z
    double r = 0.0;      // 구멍 반지름
    // true = 하우징을 지나가는 원기둥 배치의 바깥 모양 (하우징 빼기, 2026-12-05 — 판형 배치의 하우징 빼기와 같은 규칙).
    //   원기둥 자신이 그 자리를 채우므로 정면도(단면 아님) 외형에서는 빼지 않는다
    bool cutter = false;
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
    // ── 하우징 구멍 지름 고치기 (2026-12-08, 사용자 요청: 구멍 선을 골라 속성 목록에서 3D 구멍 지름을 보고 바꿈) ──
    //   고친 값은 배치 기록 props "HoleDia" = JSON {"<그 자리 부품 지름>": 구멍 지름} — 같은 부품 지름 자리의 구멍은
    //   모든 벽에서 같이 바뀐다. 고치면 공차 표기(H7 등)는 빠짐. 단면·평면·측면 투상도·3D 가 모두 이 값을 씀
    struct HousingHoleRef {
        QString placement;          // 이 구멍을 낸 배치
        QString plate;              // 하우징 판 (묶음 A)
        double partDiameter = 0.0;  // 그 자리 부품 지름 (고침 값의 키)
        double holeDiameter = 0.0;  // 지금 구멍 지름 (고침 값이 있으면 그 값)
        QString tolerance;          // 공차 표기 (없으면 빈 문자열)
        bool overridden = false;    // 고친 값인가
    };
    // 정면(단면) 하우징 구멍 선(수평, 축선 ± 반지름) → 그 구멍. plateUuid 가 비면 모든 하우징에서 찾음
    static bool housingHoleAtLine(MyGraphicsScene *scene, const QLineF &line, const QString &plateUuid,
                                  HousingHoleRef &out);
    // 구멍 지름 고치기 (undo 매크로 하나, 하우징 다시 그림). holeDiameter ≤ 0 = 고침 지움. 바뀌었으면 true
    static bool setHoleDiameter(IAppContext *ctx, MyGraphicsScene *scene, const QString &placementUuid,
                                double partDiameter, double holeDiameter);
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
    //   allowVertical = 세로 축 회전체도 받음 (left = 축 시작 점, 2026-12-06 — 부품 합치기로 판에 묶는 경로만)
    static bool sourceFrame(MyGraphicsScene *scene, const QString &sourceUuid, QPointF &left, double &length,
                            QString *why = nullptr, bool allowVertical = false);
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
    // 안보이기·보이기 (undo 한 단계) + 하우징 판 투상도(평면·측면도)를 다시 그려 그 배치를 빼거나 넣음
    //   (2026-12-08, 사용자 보고: 단면 정면에서 안보이기를 해도 투상도에 축·베어링이 남았음). 반환 = 바뀐 배치 수
    static int setHiddenWithViews(IAppContext *ctx, MyGraphicsScene *scene, const QStringList &placementUuids,
                                  bool hidden);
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
    //   preview 를 주면 도형을 만들지 않고 그 경로에 선·원만 모은다 (투상도 놓기 미리보기, 2026-12-04 — 합친 회전체 원이
    //   미리보기에 안 나오던 문제). 이때 ctx·viewId 는 없어도 된다.
    static void drawInHousingView(IAppContext *ctx, MyGraphicsScene *scene, const QString &plateUuid,
                                  const QString &viewId, int kind, double param, const QString &partLayer = QString(),
                                  QPainterPath *preview = nullptr, bool noChamfer = false, bool showHidden = false,
                                  const ProjDrawing *plateLines = nullptr);
    //   showHidden = 숨은선 켜기 (2026-12-27): 부품 자신에게 가려진 선(속 구멍·턱)과, 이 판에 합친 회전체가 판에 가려진
    //   선·원을 숨은선 레이어로. 끄면 그리지 않는다. 합친 재료 속에 묻힌 선은 모서리가 아니므로 언제나 뺀다.
    //   plateLines = 판이 이미 그린 선 (겹치는 숨은선을 뺌)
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
    // revolveSliceAt 과 같되 속 빈 곳(구멍·안쪽 홈)을 메운 모양 — 바깥 둘레 안 전체 (단면 평면의 가림 모양, 2026-12-04)
    static QPainterPath revolveFilledSliceAt(MyGraphicsScene *scene, const QString &placementUuid, double z);
    // 단면 평면(높이 y 가로 절단)에서 회전체 속 빈 곳 아래로 보이는 턱 면 선 (평면 좌표 X, Z) — 안쪽 턱·끝면 구멍 입구.
    //   축선이 절단면 높이이거나 위일 때 쓴다 (2026-12-04)
    static QList<QLineF> revolvePlanStepLines(MyGraphicsScene *scene, const QString &placementUuid, double y);
    // 합치기 B 로 고를 수 있는 회전체 배치인가 (원본이 축·단면 회전체 — 베어링은 제외)
    static bool isMergeableRevolve(MyGraphicsScene *scene, const QString &placementUuid);
    // ── 합친 회전체의 구멍이 같은 묶음의 판도 뚫음 (2026-12-04) ──
    // 판 묶음 A 에 합친(union) 회전체 배치들의 구멍 토막 (축 방향으로 이어진 같은 반지름은 한 토막)
    //   + 하우징 빼기 (2026-12-05): 원기둥 배치(합치지 않음·빼기 합치기)가 이 묶음 판을 지나가면 그 바깥 모양 토막
    //     (cutter = true). 판형 배치의 하우징 빼기처럼 축선 H7 구멍 대신 부품 모양 그대로 판을 깎는다.
    //     배치가 있는 원본 판(부품도)은 하우징이 아니므로 깎지 않음
    static QList<PlacedBore> boresOf(MyGraphicsScene *scene, const QString &plateUuid);
    // 하우징 빼기를 하는 원기둥 배치인가 (원본이 원기둥, 부품 합치기 union 이 아님) — 이런 배치는 H7 구멍을 내지 않음
    static bool isCylinderCutter(MyGraphicsScene *scene, const QString &placementUuid);
    // ── 원기둥 하우징 (2026-12-05, 사용자 요청: 단면 원기둥에 축을 배치하면 사각 돌출 하우징과 같은 방법으로) ──
    //   단면(해칭) 표시·가로·배치가 없는(부품도가 아닌) 원본 원기둥 = 하우징. 같은 축선(도면 Y, 깊이 Z 0)에 놓인
    //   회전체 배치가 지나가면 판 하우징과 같은 규칙(requirements → combine → emitWallHoles: 축 = 여유/끼워맞춤,
    //   베어링·커버 = 지름 + H7, 계단·카운터보어·막힌 구멍)으로 축 방향 구멍을 낸다.
    static bool isCylinderHousing(MyGraphicsScene *scene, const QString &cylinderUuid);
    // 원기둥 하우징 구멍 토막 (도면 X 범위 x0~x1, 축선 y, z = 0, 반지름 r). 하우징이 아니면 빈 목록
    //   params·axisStart 를 주면 기록 대신 그 값으로 (CylinderPart::update 가 새 값으로 다시 그릴 때)
    static QList<PlacedBore> cylinderHousingBores(MyGraphicsScene *scene, const QString &cylinderUuid,
                                                  const CylinderParams *params = nullptr,
                                                  const QPointF *axisStart = nullptr);
    // ── 판 배치 ↔ 원기둥 합치기 (2026-12-05, 사용자 요청: 판 배치를 원기둥에 합치는 기능) ──
    //   부품 합치기(bool3d)에서 A = 단면 원기둥, B = 판형 배치. 판끼리 합치기(BoolInto)와 섞이지 않게
    //   배치 기록에 따로 props CylInto = 원기둥 UUID, CylOp = ExtrudeFeature::BoolOp(합치기·빼기), BoolKeepLines(조립 선으로 남김)
    // 판 배치가 합쳐진 원기둥 (없으면 빈 문자열), op = 방법
    static QString cylinderTargetOf(MyGraphicsScene *scene, const QString &placementUuid, int *op = nullptr);
    // 원기둥에 합친·뺀 판들 (놓은 자리, 도면 X·Y 고리 × Z = x0~x1, 뺀 판은 cut). 판 묶음이면 묶음의 판마다 하나,
    //   판 안의 닫힌 모양(섬)은 빈 곳 그대로. 숨긴 배치는 뺌 — 원기둥 투상도(CylPlateView)용 (2026-12-27)
    static QList<ExtrudeInfo> cylinderPrisms(MyGraphicsScene *scene, const QString &cylinderUuid);
    // ── 판에 합친 회전체의 윤곽 남기기·파내기 (2026-12-27) ──
    // 회전체를 합친 판들 / 판에 합친 회전체 원본 중 제자리(원본 단면 = 배치 자리)인 것들
    static QStringList platesOfRevolve(MyGraphicsScene *scene, const QString &revolveUuid);
    static QStringList revolvesInPlace(MyGraphicsScene *scene, const QString &plateUuid);
    // 합친 판의 좌·우측면도를 이 회전체의 측면도로 본 것 (수평 축, 윤곽 남기기용)
    static QList<ProjectionView::SideViewInfo> mergedSideViews(MyGraphicsScene *scene, const QString &revolveUuid);
    static QPointF revolveAxisDir(MyGraphicsScene *scene, const QString &placementUuid);   // 배치된 회전체의 축 방향
    // 판의 측면도·평면도에 놓은 구멍 중 제자리로 합친 회전체의 정면 단면(축선 깊이 Z = 0) 안을 지나는 것 —
    //   그 회전체는 정면이 이미 단면이므로 숨은선이 아니라 구멍 단면 선으로 그림 (2026-12-27)
    static QList<PlateHole> mergedSectionHoles(MyGraphicsScene *scene, const QString &plateUuid);
    // 판의 투상도에서 붙인 돌기 중 이 회전체(제자리 합침)에 붙어 정면 단면(축선 깊이 Z = 0)에 걸리는 것의 잘린 면
    //   (도면 좌표, 파내기 뺌). 회전체 단면과 한 덩어리로 해칭 (2026-12-28). 리브(안쪽에서 시작하는 돌기)는 뺌
    static QPainterPath mergedBossArea(MyGraphicsScene *scene, const QString &revolveUuid);
    // 합친 회전체의 외형선에 맞춰 그린 판(다리)의 맞닿은 변을 회전체 재료 속까지 늘림 (2026-12-28, 사용자 보고:
    //   측면도 파내기로 회전체 아래가 둥글어지면 평평한 다리 윗면과 사이에 틈이 남아 측면도에 윗면 선이 보임).
    //   plate = 묶음의 판 하나(도면 X, Y 고리 × Z = x0~x1), 투상도·3D 입체에만 씀 (정면 외형·기록은 그대로). 늘렸으면 true
    static bool growIntoRevolves(MyGraphicsScene *scene, const QString &groupUuid, ExtrudeInfo &plate);
    // 정면에 그려진 회전체 단면 모양 (도면 좌표, 거울 반쪽 포함, 돌기·구멍 반영 전)
    static QPainterPath frontRevolveBody(MyGraphicsScene *scene, const QString &revolveUuid);
    // 그 구멍들의 빈 자리 (도면 좌표) — 회전체 원본의 해칭에서 뺌
    static QPainterPath mergedHoleArea(MyGraphicsScene *scene, const QString &revolveUuid);
    // 이 회전체(제자리 합침)의 정면 단면이 판 파내기로 깎이는 사각들 (회전체 로컬 x, y) / 그런 파내기가 있는가
    static bool hasMergedCut(MyGraphicsScene *scene, const QString &revolveUuid);
    static QList<QRectF> mergedCutRects(MyGraphicsScene *scene, const QString &revolveUuid);
    // 이 판에 합친 회전체의 몸통 — 판 투상도에서 판 선을 가리기만 하는 입체들 (occludeOnly, 축 방향 원판 토막, 2026-12-27)
    static QList<ExtrudeInfo> revolveOccluders(MyGraphicsScene *scene, const QString &plateUuid);
    // 판 배치를 원기둥에 합침 / 뺌 (cylinderUuid 가 비면 풀기). 배치 선·원기둥을 다시 그림 (undo 가능, 매크로는 부르는 쪽)
    static bool setCylinderBool(IAppContext *ctx, MyGraphicsScene *scene, const QString &placementUuid,
                                const QString &cylinderUuid, int op, bool keepLines, QString *error = nullptr);
    // 깊이 z 평면에서 자른 구멍 자리 (도면 X, Y) — 판 재료에서 뺀다 (회전체 자기 단면은 이미 비어 있음)
    static QPainterPath boreSliceAt(MyGraphicsScene *scene, const QString &plateUuid, double z);
    // 판 투상도(측면·평면)용: 묶음의 판(A·합친 판 B)을 지나는 구멍 토막을 "측면도 파내기"(plateBoss cut) 모양으로.
    //   축 = 도면 X 방향(n), 고리 = (s, Z) 원. 판이 지나는 X 구간으로만 자름. uuid = "bore:<배치>:<번호>"
    static QList<ExtrudeInfo> boreCuts(MyGraphicsScene *scene, const QString &plateUuid);
    static bool isBoreCut(const ExtrudeInfo &e);
    // 파일을 연 직후: 합친 회전체 구멍이 판을 지나는 묶음 A 의 외형선·투상도를 지금 규칙으로 한 번 다시 그림
    //   (2026-12-04, 사용자 보고: 이 기능 전에 그려 저장한 외형선이 구멍 안에 갈비살 선을 그대로 남김).
    //   다시 그린 A 에는 props "BoreOutline" = 1 을 남겨 다음에 열 때는 건너뜀. 실행 취소 한 단계(매크로). 반환 = 다시 그린 묶음 수
    static int refreshBoreOutlines(IAppContext *ctx, MyGraphicsScene *scene);
    // pos 를 품은 배치 (판 부품·합칠 수 있는 회전체, 숨긴 것 제외). freeOnly = 아직 합치지 않은 배치만
    static QString prismPlacementAt(MyGraphicsScene *scene, const QPointF &pos, bool freeOnly);
    // ── 그린 자리 그대로 합치기 (부품 합치기 B = 배치하지 않은 원본 회전체, 2026-12-04) ──
    //   판 바로 옆에 직접 그린 단면 회전체·축은 배치(place3d)가 없어 합치기 B 로 고를 수 없었다 (사용자 보고 2026-12-04).
    //   이런 원본은 "그린 자리·Z 0(원래 3D 위치)·뒤집지 않음" 배치를 하나 자동으로 만들어 회전체 배치 합치기로 처리한다.
    // pos 가 정면 윤곽 안에 있는, 배치가 하나도 없는 원본 축·단면 회전체 (베어링 제외). 없으면 빈 문자열
    static QString mergeableSourceAt(MyGraphicsScene *scene, const QPointF &pos);
    // pos 에 축·단면 회전체가 있는데 합치기 B 로 못 고르는 까닭 (2026-12-06, 사용자 보고: 회전체 + 판 합치기가 안 됨 —
    //   세로 축 회전체를 누르면 "판이 없습니다" 만 떠서 까닭을 몰랐음). 없으면(회전체가 아니거나 고를 수 있으면) 빈 문자열
    static QString mergeBlockReason(MyGraphicsScene *scene, const QPointF &pos);
    // ── 세로 축 회전체 배치 (2026-12-06, 사용자 요청: 세로 축 회전체도 판에 합치기) ──
    //   세로 축 원본을 그린 자리 그대로 합치면 배치 기록은 수평과 같고(ox, oy = 축 시작 점), 모양은 수평으로 계산해
    //   축 시작 점 둘레로 90°/270° 돌린다. 정면 윤곽·깊이 단면·3D 는 돌린 모양, 측면도는 윤곽, 평면도는 원.
    //   (아직 안 됨: 합친 회전체 속 구멍이 판을 뚫기(boresOf), 단면 평면의 턱 원, 세로 축 원본의 일반 배치)
    // 배치의 축: 시작 점(ox, oy)·축 방향(단위)·길이·뒤집기. 회전체 배치가 아니면 false
    static bool revolveAxis(MyGraphicsScene *scene, const QString &placementUuid, QPointF &origin, QPointF &dir,
                            double &length, bool &flip);
    // 세로 축 회전체 배치인가
    static bool isVerticalRevolve(MyGraphicsScene *scene, const QString &placementUuid);
    // 세로 축 회전체를 높이 y 수평 평면으로 자른 모양 (평면 좌표 X, Z — 축 둘레 원·고리). filled = 속 구멍 메움
    static QPainterPath verticalPlanSliceAt(MyGraphicsScene *scene, const QString &placementUuid, double y, bool filled);
    // 세로 축 회전체에서 높이 y 아래 부분을 위에서 본 가장 큰 원 (평면 좌표). top = 그 원이 있는 가장 높은 높이
    static QPainterPath verticalPlanShadow(MyGraphicsScene *scene, const QString &placementUuid, double y, double &top);
    // 원본을 그린 자리에 배치했을 때의 정면 윤곽 (placedShape 와 같은 모양, 속 구멍은 메움) / 깊이 범위 (Z 0 ± 최대 반지름)
    static QPainterPath sourceInPlaceShape(MyGraphicsScene *scene, const QString &sourceUuid);
    static bool sourceInPlaceZRange(MyGraphicsScene *scene, const QString &sourceUuid, double &z0, double &z1);
    // 원본을 그린 자리·Z 0 에 배치 (undo 가능, 하우징 투상도는 다시 그리지 않음). 반환 = 배치 UUID
    static QString placeInPlace(IAppContext *ctx, MyGraphicsScene *scene, const QString &sourceUuid,
                                QString *error = nullptr);
    // 원본 sourceUuid 의 배치 중 pos 를 품고 판에 합친(BoolInto) 배치가 있으면 그 판(묶음 A). 없으면 빈 문자열
    //   그린 자리 그대로 합친 회전체는 원본 선 = 합친 부품의 일부 → 투상도 만들기에서 원본을 눌러도 합친 부품으로 (2026-12-04)
    static QString mergedPlateAt(MyGraphicsScene *scene, const QString &sourceUuid, const QPointF &pos);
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
    //   boxHidden = 창(교차) 선택 영역 안에 있던 숨긴 배치 (boxHiddenForSelection) — 선이 숨어 선택되지 않았어도 옮김
    //   하우징 따라가기 (2026-12-05, 사용자 요청: 하우징을 옮기면 부품 배치로 생긴 구멍이 초기화됨):
    //   옮긴 판 묶음(movedPlates 의 하우징 A)·원기둥 하우징(선이 모두 옮겨짐)을 지나가는 배치는, 지나가는 하우징이
    //   모두 옮겨졌으면 같이 옮긴다. 일부 하우징만 옮겨졌으면 그대로 두고 상태 표시줄에 알림
    static int followMove(IAppContext *ctx, MyGraphicsScene *scene, QUndoStack *undo,
                          const QSet<QGraphicsItem *> &moved, const QPointF &delta,
                          const QStringList &movedPlates = QStringList(),
                          const QStringList &boxHidden = QStringList());
    // ── 창 선택 안의 숨긴 배치 (2026-12-05, 사용자 요청: 창 영역 안의 숨긴 축 배치도 같이 옮김) ──
    //   숨긴 배치 선은 보이지 않아 선택 후보에서 빠지고 Qt 에서 선택 상태로 만들 수도 없으므로 따로 기억한다.
    // 영역 rect(도면 좌표) 안의 숨긴 배치 — window = 창 선택(배치 선 전체가 안에) / false = 교차(걸치면)
    static QStringList hiddenInBox(MyGraphicsScene *scene, const QRectF &rect, bool window);
    // 창 선택 한 번의 결과 기억: 그때 선택된 보이는 객체들 + 영역 안 숨긴 배치
    static void rememberBoxHidden(MyGraphicsScene *scene, const QSet<QGraphicsItem *> &boxItems,
                                  const QStringList &hidden);
    // 지금 선택에 해당하는 숨긴 배치 — 기억한 창 선택 중 그때 고른 객체가 아직 모두 선택되어 있는 것만
    //   (선택을 풀었거나 다른 것을 고르면 무효)
    static QStringList boxHiddenForSelection(MyGraphicsScene *scene);
    // ERASE: 지운 태그 중 선이 하나도 안 남은 배치 = 사용자가 배치를 지운 것 → 기록도 지움 (같은 undo 매크로 안에서)
    static int syncAfterErase(MyGraphicsScene *scene, QUndoStack *undo, const QSet<QString> &touchedTags);
    // ERASE 뒤: 원본(부품도)을 지운 배치 = 원본 없는 배치 → 배치 선·기록도 지움 (2026-12-08, 사용자 보고:
    //   부품 배치 후 원본을 지워도 배치 부품이 계속 남았음). 같은 undo 매크로 안에서. 반환 = 지운 배치 수
    //   (0 보다 크면 부르는 쪽이 refreshHousings 로 하우징 구멍을 다시 계산)
    static int purgeOrphans(IAppContext *ctx, MyGraphicsScene *scene);
    // 원본이 살아 있나 (taggedParts = 도면에 남은 MECH_DATA_PART_ID 태그들)
    static bool sourceAlive(MyGraphicsScene *scene, const QString &sourceUuid, const QSet<QString> &taggedParts);

private:
    // 배치 기록들과 그 선을 지움 (합치기 목록에서도 뺌). 하우징 갱신·undo 매크로는 부르는 쪽
    static void removeRecords(IAppContext *ctx, MyGraphicsScene *scene, const QStringList &targets);
};

#endif // PARTPLACEMENT_H
