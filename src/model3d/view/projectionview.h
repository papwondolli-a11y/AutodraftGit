#ifndef PROJECTIONVIEW_H
#define PROJECTIONVIEW_H

#include "holefeature.h"
#include "revolveprofile.h"

#include <QLineF>
#include <QList>
#include <QRectF>
#include <QPainterPath>
#include <QPointF>
#include <QSet>
#include <QString>

class MyGraphicsScene;
class QGraphicsItem;
class QMenu;
class QAction;
class IAppContext;

// ─────────────────────────────────────────────────────────────────────────────
// ProjectionView — 3D 데이터(회전 단면)가 있는 부품의 투상도 (메뉴 "3D 기계용 > 투상도 만들기")
//
//   좌측면 / 우측면: 축 방향으로 본 동심원. 단면 꼭짓점(각진 곳·반지름 극값)마다 원 하나,
//     보는 쪽에서 그 높이(r)로 나아가는 시선이 재료 속을 지나면 숨은선.
//   평면(외형): 축과 수직 방향에서 본 외형. 각 x 에서 가장 바깥 반지름(R(x)) 위에 있는 선은 실선, 그 안쪽은 숨은선.
//   생성된 선·원에는 MECH_VIEW_ID(뷰 UUID) 를 붙이고, 부품 레지스트리 props "Views" 에 기록 → [투상도 다시 그리기]
// ─────────────────────────────────────────────────────────────────────────────

struct ProjCircle {
    QPointF c;
    double r = 0.0;
};

// 타원 / 타원호 (등각도의 원·호 — 3D 원을 비스듬히 본 모양). MyEllipse 와 같은 표현
//   P(t) = c + major·cos t + minor·sin t, minor = major 를 반시계 90° 돌린 것 × ratio
//   t0 ~ t1 (라디안, 반시계), full = 전체 타원. ratio ≈ 1 이면 원·호로 넣는다
struct ProjEllipse {
    QPointF c;
    QPointF major;
    double ratio = 1.0;
    double t0 = 0.0;
    double t1 = 6.283185307179586;
    bool full = true;
    QString extrudeId;   // 판 투상도의 모서리 R 호: 그 R 기록 UUID (호를 지우면 R 기록도 지움 — MECH_EXTRUDE_ID)

    QPointF pointAt(double t) const;
    QPainterPath path() const;   // 미리보기용
};

// 기록에 묶인 직선 (판 투상도의 모서리 C 빗변 — 지우면 그 모따기 기록도 지움, MECH_EXTRUDE_ID) — 2026-12-07
struct ProjTaggedLine {
    QLineF line;
    QString extrudeId;
};

struct ProjDrawing {
    QList<QLineF> visible;
    QList<QLineF> hidden;
    QList<QLineF> center;
    QList<ProjCircle> visibleCircles;
    QList<ProjCircle> hiddenCircles;
    QList<ProjEllipse> visibleEllipses;   // 등각도: 원·호 모서리
    QList<ProjEllipse> hiddenEllipses;
    QList<ProjTaggedLine> visibleTagged;   // 모서리 C 빗변 (기록 UUID 붙은 직선)
    QList<ProjTaggedLine> hiddenTagged;

    bool isEmpty() const;
    QPainterPath path() const;   // 미리보기용
};

class ProjectionView {
public:
    // Front = 정면(원본 단면) 위에 덧그리는 구멍 단면 — 측면도에 구멍이 생기면 자동으로 기록
    enum Kind { Left = 0, Right = 1, Top = 2, Front = 3 };
    static QString kindName(int kind);

    // 보조 투상도 (판의 면 하나를 골라 그 면을 정면으로 봄, 기울여 정렬) — kind 한 정수에 바깥 법선 각도를 담는다
    //   kind = FaceKindBase + round(법선각° × 1000)  (0 ≤ 각 < 360, 도면 좌표 반시계)
    //   param = 판 기준점 a0 에서 법선 방향으로 뷰 기준점까지 거리 → 기록·다시 그리기·부품 이동 추적은 다른 뷰와 같은 경로
    static const int FaceKindBase = 1000000;
    static int faceKind(double normalDeg);
    static bool isFaceKind(int kind);
    static double faceAngle(int kind);   // 도

    // 회전체 보조 투상도 (회전체에 붙은 돌출(받침대 등)의 면을 골라 그 면을 정면으로 봄)
    //   kind = RevFaceKindBase + round(φ° × 1000). φ = 그 면의 바깥 법선 방향 = 부품 로컬 (y, z) 평면의 각도
    //   (y = 정면도 위쪽, z = 정면도 앞). 회전체는 축 둘레 어느 방향에서 봐도 외형이 같으므로 평면도처럼
    //   정면도와 축이 나란하게 놓고(param = 축과 수직 거리), 뷰 위쪽 = e = (0, sin φ, −cos φ) 방향.
    //   돌출·구멍만 방향에 따라 달라진다. 이 뷰에 놓은 구멍R·구멍P = 그 면에서 법선 반대로 돌출을 뚫는 구멍
    static const int RevFaceKindBase = 2000000;
    static int revFaceKind(double phiDeg);
    static bool isRevFaceKind(int kind);
    static double revFaceAngle(int kind);   // φ (도)
    // 회전체 측면도에서 pos 에 가장 가까운 붙은 돌출(파내기 제외)의 단면 변 → 바깥 법선 φ. edge = 그 변 (도면, 미리보기용)
    static bool revFaceAt(MyGraphicsScene *scene, const QString &partUuid, const QPointF &pos, double &phiDeg,
                          QLineF *edge = nullptr, double maxDist = 0.0);
    // 회전체 보조 투상도에 놓은 구멍 → 붙은 돌출(받침대)을 뚫는 구멍 (부품 로컬 좌표)
    struct AuxHole {
        MyHole hole;
        QString groupId;
        QString viewId;          // 구멍을 놓은 보조 투상도 (그 뷰에는 다시 그리지 않음)
        QString extrudeUuid;     // 뚫리는 돌출
        double x = 0.0;          // 축 방향 위치
        QPointF entry;           // 입구 (y, z)
        QPointF dir;             // 파고드는 방향 (y, z) 단위 = −법선
        double thickness = 0.0;  // 입구에서 그 방향 돌출 재료 두께 (관통 깊이)
        const QGraphicsItem *item = nullptr;   // 구멍 객체 (HoleItem) — 투상도 숨기기에서 함께 숨김
    };
    static QList<AuxHole> auxHolesOf(MyGraphicsScene *scene, const QString &hostUuid);

    // 투상 기준 (회전체·축·베어링 = 축 시작점·각도, 판(단독 돌출) = 외곽 가운데·0°). ref = 이동 추적 기준점
    static bool partFrame(MyGraphicsScene *scene, const QString &uuid, QPointF &a0, double &angleDeg, QString &name,
                          QPointF *ref = nullptr);
    // 부품 종류에 맞는 투상도 선 (미리보기·결과 보고용)
    static ProjDrawing buildPart(MyGraphicsScene *scene, const QString &uuid, int kind, double param, bool showHidden,
                                 bool noChamfer = false);

    // 모따기선 끄기 (2026-12-27): 측면도에서 모따기 하나는 원 두 개(원통 면 끝 + 끝면 끝)로 보인다. 그중 "끝면 쪽" 원이 모따기선.
    //   꼭짓점 k 가 그 끝면 쪽 모서리인가 — 한 변은 축과 직각인 면, 다른 변은 작은 경사이고, 경사 너머가 원통(또는 긴 경사) 면.
    //   모따기로 보는 크기: 45° 는 최대 반지름의 30% 까지, 다른 각도는 10% 까지 (그보다 크면 원뿔 면 = 모양의 일부라 남김)
    //   rMax = 부품의 최대 반지름, keepR = 모따기 너머 원통 면 쪽 반지름 (남길 원)
    static bool isChamferFaceVertex(const QPolygonF &p, int k, double rMax, double *keepR = nullptr);

    // 측면도에서 원으로 보이는 단면 꼭짓점 하나 (2026-12-27): x = 부품 좌표 축 방향 자리, r = 반지름,
    //   visible = 보는 쪽(Left = -x 쪽, Right = +x 쪽)에서 이 회전체 자신에게 가려지지 않음
    struct SideRing {
        double x = 0.0;
        double r = 0.0;
        bool visible = true;
    };
    // 측면도 원 후보 전부 (숨은 원 포함) — 판에 합친 회전체를 판 투상도에 그릴 때 씀 (PartPlacement::drawInHousingView)
    static QList<SideRing> sideRings(const QList<RevolveLoop> &loops, int kind);
    // 회전체 부품의 투상도 선 (구멍 포함). 판을 합친 원기둥이면 합친 모양으로 (CylPlateView, 2026-12-27)
    static ProjDrawing buildRevolve(MyGraphicsScene *scene, const QString &uuid, const QList<RevolveLoop> &loops, int kind,
                                    const QPointF &a0, double angleDeg, double param, bool showHidden, bool noChamfer);
    // 숨은선 레이어 이름 (없으면 만듦)
    static QString hiddenLayerName(IAppContext *ctx);

    // 축 방향 단위벡터 u, 축 시작점 a0. 놓을 점 p → 투상 정렬된 뷰 기준
    //   측면: 중심 = 축선 위 (p 를 축선에 투영),  외형: 축 시작점을 축과 수직으로 p 까지 옮긴 점
    //   param = 측면이면 축 방향 거리 t, 외형이면 수직 거리 s (레지스트리에 저장해 부품을 옮겨도 정렬 유지)
    static double paramFor(int kind, const QPointF &a0, double angleDeg, const QPointF &p);
    // param → 도면의 뷰 기준점 (측면 = 원 중심, 평면 = 뷰 축선 위 점)
    static QPointF anchorFor(int kind, const QPointF &a0, double angleDeg, double param);
    //   showHidden = false 면 숨은선(점선)을 그리지 않는다 (기본)
    //   secHoles = 정면에 구멍 단면 도구로 그린 구멍 → 측면도(축 방향 = 원, 반경 방향 = 숨은선)·평면도(축 방향 = 숨은선, 반경 = 원)
    static ProjDrawing build(const QList<RevolveLoop> &loops, int kind, const QPointF &a0, double angleDeg,
                             double param, bool showHidden = false,
                             const QList<HoleFeature> &holes = QList<HoleFeature>(),
                             const QList<SectionHole> &secHoles = QList<SectionHole>(), bool noChamfer = false);
    static ProjDrawing buildAll(const QList<RevolveLoop> &loops, int kind, const QPointF &a0, double angleDeg,
                                double param, const QList<HoleFeature> &holes,
                                const QList<SectionHole> &secHoles = QList<SectionHole>(),
                                bool noChamfer = false);   // 숨은선 포함

    // 부품의 구멍: 좌·우측면도 안에 그린 HoleItem (그리기 탭 구멍R·구멍P) — 저장하지 않고 매번 찾음
    static QList<HoleFeature> holesOf(MyGraphicsScene *scene, const QString &partUuid);
    struct SideViewInfo {
        QString viewId;
        int kind = Left;
        QPointF center;
        QPointF u;
        QPointF n;
        double rMax = 0.0;
        bool concealed = false;   // 투상도 숨기기로 숨긴 뷰 (구멍 연결은 유지)
    };
    static QList<SideViewInfo> sideViews(MyGraphicsScene *scene, const QString &partUuid);
    // 정면(원본 단면)에 구멍 단면 — 그리기 탭 "구멍 단면"과 같은 생성기·같은 태그 (절단면에 걸린 구멍만)
    static bool drawFrontHoles(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid,
                               const QString &viewId, const QList<RevolveLoop> &loops, const QPointF &a0,
                               double angleDeg);
    // 반단면만 그린 회전체: 중심선 반대쪽에 대칭 단면(외형선 + 원래 해칭과 같은 해칭)을 정면 뷰 선으로 생성
    //   props "Mirror" = true 일 때. 원래 반쪽을 고치면 다시 그릴 때 따라감
    static void setMirror(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid, bool mirror);
    //   holeArea = 정면 구멍 단면 영역 → 미러 쪽 해칭에서 뺀다
    static void drawFrontMirror(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid,
                                const QString &viewId, const QPointF &a0, double angleDeg,
                                const QPainterPath &holeArea = QPainterPath());
    // 윤곽 안쪽만 남기기(OutlineKeep)로 깎인 정면 단면 (숨긴 원래 단면 대신, 2026-12-27)
    static void drawKeptSection(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid,
                                const QString &viewId, const QPainterPath &holeArea);

    // 정면 단면에 그릴 구멍 (절단면 z = 0 에 걸리고 그려진 쪽에 있는 구멍): 입구 중심·안쪽 방향·재료 두께
    struct FrontHole {
        HoleFeature hf;
        QPointF top;
        QPointF dir;
        double thickness = 0.0;
    };
    static QList<FrontHole> frontHoles(MyGraphicsScene *scene, const QString &partUuid,
                                       const QList<RevolveLoop> &loops, const QPointF &a0, double angleDeg);
    // 정면 단면 위에 구멍 단면 도구로 직접 그린 구멍 (뷰 태그 없는 구멍 단면 선 — 축 방향·반경 방향)
    static QList<SectionHole> sectionHolesOf(MyGraphicsScene *scene, const QString &partUuid,
                                             const QList<RevolveLoop> &loops, const QPointF &a0, double angleDeg);
    // 정면 구멍 단면이 차지하는 영역 (해칭에서 뺄 곳 — 탭은 드릴 지름까지). 측면 연동 구멍 + 직접 그린 구멍 단면
    static QPainterPath frontHoleArea(MyGraphicsScene *scene, const QString &partUuid,
                                      const QList<RevolveLoop> &loops, const QPointF &a0, double angleDeg);
    // 해치 방식 부품의 해칭을 "선 영역 − holeArea" 로 다시 만든다 (무늬·축척·각도·레이어·부품 태그 유지).
    //   holeArea 가 비면 꽉 찬 해칭으로 되돌림. 모양이 같으면 건드리지 않음.
    static void updatePartHatch(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid,
                                const QPainterPath &holeArea);
    // 보조 투상도 구멍(AuxHole)을 다른 뷰에 숨은선·원으로 그림 (drawView 안에서 호출)
    static void drawAuxHoles(IAppContext *ctx, MyGraphicsScene *scene, const QString &hostUuid, const QString &viewId,
                             int kind, double param, bool showHidden, const QPointF &a0, double angleDeg);
    // 회전체 보조 투상도: 붙은 돌출에 가려지는 회전체 외형선을 숨은선으로 옮김 (showHidden 아니면 지움)
    static void occludeByExtrudes(MyGraphicsScene *scene, const QString &hostUuid, int kind, double param,
                                  const QList<RevolveLoop> &loops, const QPointF &a0, double angleDeg, ProjDrawing &d);
    // 호스트 회전체에 붙은 측면도 돌출을 이 뷰에 그림 (drawView 안에서 호출)
    static void drawExtrudes(IAppContext *ctx, MyGraphicsScene *scene, const QString &hostUuid, const QString &viewId,
                             int kind, double param, bool showHidden, const QList<RevolveLoop> &loops,
                             const QPointF &a0, double angleDeg);
    // 구멍R·구멍P 로 구멍을 만든 뒤 호출: 투상도가 있는 회전체마다 다시 그림 (같은 undo 매크로 안)
    static int syncHoleLinks(IAppContext *ctx, MyGraphicsScene *scene);
    // 구멍을 area 안에 놓은 뒤: 그 자리(판 공간·투상도 범위)와 겹치는 부품만 다시 그림 (구멍 R·P 도구, 속도)
    static int syncHoleLinks(IAppContext *ctx, MyGraphicsScene *scene, const QRectF &area);
    // 부품에 Front(구멍선) 뷰가 없으면 기록 추가
    static void ensureFrontView(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid);


    // 부품 하나의 뷰만 다시 그리기 (구멍 추가·수정 뒤)
    static int regeneratePart(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid);

    // 부품 UUID 의 뷰 하나를 도면에 그린다 (undo 매크로 안에서 부를 것). viewId 태그.
    static bool drawView(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid, const QString &viewId,
                         int kind, double param, bool showHidden, QString *error,
                         bool noChamfer = false);   // noChamfer = 좌·우측면도에 모따기선을 그리지 않음

    // 새 뷰 기록 추가 (UpdateRegistryCommand)
    //   기록 = 뷰 기준점(도면 절대좌표) + 그때의 부품 기준점 → 다시 그릴 때 부품이 옮겨진 만큼만 따라감
    //   (회전축을 다시 지정해 축 시작점이 바뀌어도 뷰는 제자리)
    static void addViewRecord(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid,
                              const QString &viewId, int kind, double param, bool showHidden, bool noChamfer = false);

    // 점을 클릭한 부품 (태그된 도형, 또는 영역 방식 회전체의 공간 안)
    static QString partAt(MyGraphicsScene *scene, const QPointF &pos);

    // 지우기(ERASE·Delete·MCP delete_group) 뒤 연동 (같은 undo 매크로 안에서 부를 것):
    //   · 지운 객체에 있던 뷰 태그(touchedViews) 중 선이 하나도 안 남은 측면·평면·보조 뷰 = 사용자가 뷰를 지운 것 → 부품 기록에서도 뺌
    //   · 돌기·파내기가 붙은 부품과 뷰 기록이 바뀐 부품은 투상도를 다시 그림 (스케치를 지우면 다른 뷰의 파낸·돌기 선도 사라지게)
    //   반환 = 다시 그린 부품 수
    static int syncAfterErase(IAppContext *ctx, MyGraphicsScene *scene, const QSet<QString> &touchedViews);
    // 지울 객체들의 뷰 태그 (syncAfterErase 용)
    static QSet<QString> viewIdsOf(const QList<QGraphicsItem *> &items);

    // 모든 부품의 뷰를 지우고 다시 그린다. 반환 = 다시 그린 뷰 수
    static int regenerateAll(IAppContext *ctx, MyGraphicsScene *scene);

    // ── 투상도 숨기기 / 보이기 (메뉴 "3D 기계용 > 투상도 숨기기·보이기") ──
    //   뷰 기록에 "concealed": true → 다시 그릴 때 그 뷰의 선·원은 그리지 않는다. 기록은 남으므로
    //   측면도에 놓은 구멍은 계속 부품에 연결된다(정면 구멍 단면·3D 구멍 유지). 그 구멍(HoleItem)은 화면에서만 숨김.
    //   정면(Front, 구멍 단면) 기록은 숨길 수 없다.
    struct ConcealedView {
        QString partUuid;
        QString viewId;
        QString label;   // "부품 이름 — 좌측면도"
    };
    // 클릭한 투상도 선·원 → 부품·뷰 (정면 기록이면 false)
    // 정면 투상도 뷰 id → 그 판의 묶음(합치기 A) UUID. 정면 뷰가 아니면 빈 문자열 (2026-12-25, FILLET 이 리브 선을 알아보게)
    // 부품의 정면 뷰 id 들 (회전체 단면의 거울 반쪽·구멍 단면 선에 붙는 태그)
    static QStringList frontViewIds(MyGraphicsScene *scene, const QString &partUuid);
    static QString frontPlateOf(MyGraphicsScene *scene, const QString &viewId);
    static bool viewOfItem(MyGraphicsScene *scene, const QGraphicsItem *item, QString &partUuid, QString &viewId);
    // 숨기기(on = true)·보이기(false). undo 매크로 안에서 부를 것 (기록 변경 + 다시 그리기)
    static bool setViewConcealed(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid,
                                 const QString &viewId, bool on);
    // 선택 도구 오른쪽 클릭: pos 근처(화면 5픽셀)에 투상도 선·원이 있으면 [투상도 숨기기] 메뉴 (2026-12-17).
    //   메뉴를 띄웠으면 true (고르지 않고 닫아도 true), 투상도가 아니면 false (다른 메뉴로)
    static bool execContextMenu(IAppContext *ctx, MyGraphicsScene *scene, const QPointF &pos);
    // pos 근처(화면 5픽셀)의 숨길 수 있는 투상도(정면 제외) → 부품·뷰. 판 메뉴(BoolMenu·HalfView)도 씀
    static bool hideableViewAt(MyGraphicsScene *scene, const QPointF &pos, QString &partUuid, QString &viewId);
    // 오른쪽 클릭 메뉴의 [투상도 숨기기] 실행: undo 매크로 + 숨기기 + 명령창 안내
    static bool hideViewFromMenu(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid,
                                 const QString &viewId);
    // 오른쪽 클릭 메뉴에 [숨은선 숨기기]·[숨은선 보이기] 넣기 (2026-12-28). 지금 상태와 같은 쪽은 못 고르게 끔.
    //   투상도 기록이 없으면 넣지 않고 두 포인터는 nullptr
    // 정면도(단면) 숨은선 끄기 (2026-12-28, 사용자 요청: 측면도에 좌우 구멍을 넣으면 정면 단면에 숨은선이 생김)
    //   부품 묶음(합친 판 + 합친 회전체) 기록의 "NoFrontHidden". 켜면 옆면 구멍의 숨은선·중심선과 가려진 돌기 선을 정면에 그리지 않음
    //   (단면에 걸린 구멍 단면·해치, 다른 투상도, 3D 는 그대로)
    static bool frontHiddenOff(MyGraphicsScene *scene, const QString &partUuid);
    // 정면을 함께 쓰는 부품들 (합친 판 A 먼저, 그 다음 제자리 회전체. 안 합친 부품은 자기 하나) / 그 정면 다시 그리기 (2026-12-29)
    static QStringList frontOwnerIds(MyGraphicsScene *scene, const QString &partUuid);
    static void regenerateFront(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid);
    static void addFrontHiddenActions(QMenu &menu, MyGraphicsScene *scene, const QString &partUuid, QAction *&hideAct,
                                      QAction *&showAct);
    static bool setFrontHidden(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid, bool show);
    static void addHiddenLineActions(QMenu &menu, MyGraphicsScene *scene, const QString &partUuid, const QString &viewId,
                                     QAction *&hideAct, QAction *&showAct);
    // 그 투상도만 숨은선(점선)을 끄거나 켬: 뷰 기록 "hidden" 변경 + 다시 그리기 (실행 취소 한 번). 정면은 해당 없음
    static bool setHiddenLinesFromMenu(IAppContext *ctx, MyGraphicsScene *scene, const QString &partUuid,
                                       const QString &viewId, bool show);
    // 숨긴 투상도 목록
    static QList<ConcealedView> concealedViews(MyGraphicsScene *scene);
    // 숨긴 측면도 안 구멍(HoleItem)의 보이기 상태를 기록에 맞춤 (도면 불러온 뒤·숨기기/보이기·실행 취소 때)
    static void applyConcealedHoles(MyGraphicsScene *scene);
    // 부품 parts 의 숨긴 투상도(측면도·평면도·보조 투상도)에 놓은 구멍 + 대칭 짝 + 함께 만든 중심선 (2026-12-30)
    //   숨긴 뷰는 선이 없고 구멍도 선택되지 않으므로, 부품을 옮길 때 함께 옮길 것을 **옮기기 전에** 고른다
    static QSet<QGraphicsItem *> concealedViewHoles(MyGraphicsScene *scene, const QStringList &parts);
    // undo 매크로 처음과 끝에 넣는 "숨김 다시 적용" 명령 (redo·undo 어느 쪽이든 기록이 바뀐 뒤 적용되도록 양 끝에)
    static void pushApplyConcealed(QUndoStack *undo, MyGraphicsScene *scene);
    // 실행 취소 때만 숨김을 다시 계산 (처음 할 때·다시 실행 때는 아무것도 안 함) — 매크로 맨 앞에 넣어
    //   실행 취소의 마지막 단계에서 기록이 모두 되돌려진 뒤 숨김을 맞춘다. 처음 할 때 무거운 계산을 한 번 아낌
    static void pushApplyConcealedOnUndo(QUndoStack *undo, MyGraphicsScene *scene);
    // 회전체를 합친 판이 있는 도면이면 위와 같음 — 돌기를 만들고·옮기고·지우는 매크로 맨 앞에 넣어, 실행 취소 끝에
    //   정면 단면의 원래 선·해칭 숨김을 되살아난 기록에 맞춤 (2026-12-28)
    static void guardFrontSection(QUndoStack *undo, MyGraphicsScene *scene);

    // ── MOVE 로 투상도 옮기기 (2026-12-05, 사용자 보고: 측면도를 MOVE 로 옮겨도 다음 다시 그리기 때 제자리로) ──
    //   뷰 자리는 기록(ax/ay, 부품 기준점에서 잰 값)이 정하므로, 뷰 선을 통째로 옮기면 기록도 같이 옮긴다.
    //   투상 정렬을 지키려고 뷰는 정렬 방향(dir, 측면도 = 축 방향, 평면도 = 위아래)으로만 옮겨진다.
    struct ViewMove {
        QString part;            // 뷰 기록을 가진 부품
        QString viewId;
        int kind = 0;
        QPointF ref;             // 옮기기 전 부품 이동 추적 기준점 (부품째 옮겼는지 판별)
        QPointF dir;             // 이 뷰가 움직일 수 있는 방향 (단위)
        QList<QGraphicsItem *> rest;   // 고르지 않은 대칭 기호·대칭선 (반쪽 보기) — 뷰와 함께 옮김 (2026-12-25)
        QRectF area;             // 뷰 선들의 범위 (구멍·기호 등 태그 없는 객체가 이 뷰 것인지 판별)
    };
    // 고른 객체 안에 선이 모두 든 투상도(정면 제외)
    static QList<ViewMove> wholeViewsIn(MyGraphicsScene *scene, const QSet<QGraphicsItem *> &items);
    // 고른 것이 그 뷰들(과 뷰 안의 구멍·치수 등)뿐이고 정렬 방향이 같으면 이동량을 그 방향으로만 (constrained = 바뀜,
    //   viewOnly = 그런 경우 — 판 모양은 안 바뀌므로 부르는 쪽이 판 계산 캐시를 기록 갱신까지 이어 써도 됨)
    static QPointF constrainViewMove(const QList<ViewMove> &views, const QSet<QGraphicsItem *> &items,
                                     const QPointF &delta, bool *constrained = nullptr, bool *viewOnly = nullptr);
    // MOVE 뒤 (같은 undo 매크로, 돌출 따라가기보다 먼저): 부품째 옮기지 않은 뷰의 기록을 정렬 방향 이동량만큼.
    //   그 뷰의 숨긴 구멍(반쪽 보기 숨는 쪽 등, 선택되지 않음)과 중심선도 같이 옮기고 moved 에 넣음
    //   (뒤의 HoleSymLink::followMove 가 짝을 거울 방향으로 되돌리지 않게). 반환 = 옮긴 뷰 수
    static int followViewMove(IAppContext *ctx, MyGraphicsScene *scene, const QList<ViewMove> &views,
                              QSet<QGraphicsItem *> &moved, const QPointF &delta, const QStringList &movedParts);
    // MOVE 로 판(정면 스케치)을 옮기면 측면도·평면도는 기준점을 따라 같이 옮겨지는데(기록이 상대값), 그 뷰에 놓은
    //   구멍R·구멍P(따로 된 객체)는 남아 3D 구멍이 어긋났음 (2026-12-05 발견) → 같은 만큼 옮김 (짝 구멍·중심선 포함, moved 에 넣음).
    //   돌출 따라가기(다시 그리기)보다 먼저 부를 것 — 뷰 선이 아직 옛 자리라 그 범위로 구멍을 찾음. 반환 = 옮긴 구멍 수
    //   (숨긴 투상도의 구멍은 선이 없어 여기서 못 찾음 → 옮기기 전에 concealedViewHoles 로 고른다)
    static int followPartViewHoles(IAppContext *ctx, MyGraphicsScene *scene, const QStringList &movedParts,
                                   QSet<QGraphicsItem *> &moved, const QPointF &delta);
};

#endif // PROJECTIONVIEW_H
