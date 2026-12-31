#ifndef REVOLVEPROFILE_H
#define REVOLVEPROFILE_H

#include <QLineF>
#include <QList>
#include <QMap>
#include <QPainterPath>
#include <QPointF>
#include <QPolygonF>
#include <QString>
#include <QStringList>

class CadItem;
class QGraphicsItem;
class QUndoStack;
struct SymbolInfo;
class MyGraphicsScene;

// ─────────────────────────────────────────────────────────────────────────────
// RevolveProfile — 해칭 단면 + 중심선(회전축) → 회전체 단면 (메뉴 "3D 기계용 > 단면 회전체 만들기")
//
//   축 좌표: x = 회전축 방향(축 시작점 a0 에서 a1 쪽 +), r = 축에서 떨어진 거리(≥ 0).
//   해칭이 축 위·아래 양쪽에 있으면(전단면) 넓은 쪽 한쪽만 쓴다(대칭 가정).
//   단면 고리: 바깥 고리는 반시계, 안쪽 구멍 고리는 시계 방향으로 맞춰 돌려준다.
//   원통면: 축과 나란한 단면 변 → 재료가 바깥쪽(r 큰 쪽)이면 "구멍", 안쪽이면 "바깥" 면.
// ─────────────────────────────────────────────────────────────────────────────

struct RevolveLoop {
    QPolygonF pts;      // (x, r), 닫힘점 중복 없음
    bool hole = false;  // 단면 안의 빈 구멍(회전하면 내부 공동)
};

struct RevolveCylinder {
    bool hole = false;  // true = 구멍(안쪽 면), false = 바깥 면
    double diameter = 0.0;
    double x0 = 0.0;
    double x1 = 0.0;
    QString key() const;                      // "H:37" / "S:60" (끼워맞춤 기호 저장 키)
    static QString keyFor(bool hole, double diameter);
};

class RevolveProfile {
public:
    // 단면 쪽: 0 = 자동(넓은 쪽), 1 = 축 위쪽(축 방향의 왼쪽), -1 = 아래쪽
    enum Side { SideAuto = 0, SideUpper = 1, SideLower = -1 };

    // 회전축 방향 정리: 왼→오른쪽(수직이면 아래→위)으로 → "위쪽" = 도면에서 위(수직축이면 왼쪽)
    static void normalizeAxis(QPointF &a0, QPointF &a1);

    // 해칭이 축 위·아래 어느 쪽에 있는지, 양쪽이면 대칭인지
    static void sideInfo(const QList<QPainterPath> &hatchPaths, const QPointF &a0, const QPointF &a1,
                         bool &hasUpper, bool &hasLower, bool &symmetric);

    // 해칭 경로들(도면 좌표) → 축 좌표 단면 고리. 실패하면 빈 목록
    static QList<RevolveLoop> sectionLoops(const QList<QPainterPath> &hatchPaths, const QPointF &a0,
                                           const QPointF &a1, int side = SideAuto);

    // 단면 고리에서 원통면 찾기 (같은 종류·지름·이어진 구간은 합침)
    static QList<RevolveCylinder> cylinders(const QList<RevolveLoop> &loops);

    // 같은 종류·지름 원통면을 합친 목록 (설정창 표시용: 길이 합)
    static QList<RevolveCylinder> mergedByKey(const QList<RevolveCylinder> &cyls);

    // 끼워맞춤 기호 맵 <-> JSON 문자열 (레지스트리 props "Fits")
    static QString fitsToJson(const QMap<QString, QString> &fits);
    static QMap<QString, QString> fitsFromJson(const QString &json);

    // 해칭들을 회전체 부품으로 등록 (도구·MCP 공용). 해칭마다 같은 UUID 태그.
    //   반환 = UUID (실패하면 빈 문자열, error 에 이유)
    //   existingUuid 가 있으면 새로 만들지 않고 그 회전체를 고친다(태그 다시 붙이기 + 축·끼워맞춤·쪽 갱신, Undo 지원)
    static QString registerRevolve(MyGraphicsScene *scene, QUndoStack *undo, const QList<QGraphicsItem *> &hatches,
                                   const QPointF &a0, const QPointF &a1, const QString &namePrefix,
                                   const QMap<QString, QString> &fits, int side, const QString &existingUuid,
                                   QString *error);

    // 고를 해칭·축에 해당하는 기존 회전체: 고른 해칭에 이미 태그가 있거나,
    //   같은 회전축 위에서 기존 회전체 단면과 넓이가 절반 이상 겹치면 그 UUID (없으면 빈 문자열)
    //   — 끝면만 맞닿은 이웃 부품, 축에 끼운 슬리브는 다른 부품. area = 영역 방식으로 고른 공간
    static QString findExisting(MyGraphicsScene *scene, const QList<QGraphicsItem *> &hatches, const QPointF &a0,
                                const QPointF &a1, const QPainterPath &area = QPainterPath());

    // 같은 UUID 로 태그된 해칭들의 현재 경로와 기준점(경계 사각 왼쪽 아래)
    static bool taggedHatches(MyGraphicsScene *scene, const QString &uuid, QList<QPainterPath> &paths,
                              QPointF &ref);

    // ── 영역(Area) 방식: 해칭 없이 해치 명령처럼 닫힌 공간을 고른다 ──
    //   box = 경계 후보 객체를 고른 사각, picks = 공간 안쪽 점(비면 "복합모양" = 사각 안 전체 모양)
    //   저장해 두고 3D 를 만들 때마다 다시 찾는다 → 선을 고치면 3D 도 따라감 (못 찾으면 저장된 모양 사용)
    //   includeViewLines = 투상도로 생성된 선·원도 경계로 씀 (측면도에 그린 돌출 단면은 투상 원이 경계의 일부)
    //   excludeHoleSections = 구멍 단면 선(HOLE_SECTION_GROUP_ID)도 경계에서 뺌 (해치 방식 부품의 선 영역용)
    //   excludeHoles = 구멍R·구멍P 객체(HoleItem)도 경계에서 뺌 (단독 돌출: 구멍은 구멍 커터로 따로 판다)
    //   excludeViewIds = 이 뷰 UUID(MECH_VIEW_ID)의 선은 경계에서 뺌 (판 정면에 그린 자기 숨은선이 공간을 쪼개지 않게)
    //   excludeCenterLines = 도면틀 설정의 중심선 레이어(DrawingSettingsCommand::s_centerLineLayer) 선은 경계에서 뺌
    //     (돌출·파내기: 공간을 가로지르는 중심선이 공간을 쪼개지 않게. 회전체 단면은 축선이 경계일 수 있어 쓰지 않음)
    //   ignoreLines = 이 직선(무한히 연장) 위에 놓인 선은 레이어와 상관없이 경계에서 뺌 (V벨트 풀리 피치선)
    static QPainterPath areaRegion(MyGraphicsScene *scene, const QRectF &box, const QList<QPointF> &picks,
                                   bool includeViewLines = false, bool excludeHoleSections = false,
                                   bool excludeHoles = false, const QStringList &excludeViewIds = QStringList(),
                                   bool excludeCenterLines = false,
                                   const QList<QLineF> &ignoreLines = QList<QLineF>());
    // 해치 방식 부품의 단면 = 해칭이 덮고 있는 "선" 영역 (해칭 안쪽 점을 둘러싼 닫힌 공간).
    //   해칭은 표시용이 되어 구멍 자리를 빼도 3D 단면은 그대로. 선으로 못 찾거나 해칭과 크게 다르면 해칭 모양 그대로.
    static QPainterPath hatchLineRegion(MyGraphicsScene *scene, const QPainterPath &hatchPath,
                                        const QList<QLineF> &ignoreLines = QList<QLineF>());
    // V벨트 풀리 부품의 피치선 자리 (축 위·아래로 호칭지름 절반). 풀리가 아니면 빈 목록. ref = 지금 해칭 기준점
    //   피치선은 홈을 가로지르므로 경계로 잡히면 홈 아래쪽이 닫혀 3D·투상도에서 홈이 메워진다
    static QList<QLineF> pulleyPitchLines(MyGraphicsScene *scene, const QString &uuid, const QPointF &ref);
    static QString registerRevolveArea(MyGraphicsScene *scene, QUndoStack *undo, const QRectF &box,
                                       const QList<QPointF> &picks, const QPainterPath &region, const QPointF &a0,
                                       const QPointF &a1, const QString &namePrefix,
                                       const QMap<QString, QString> &fits, int side, const QString &existingUuid,
                                       QString *error);

    // 회전축 시작점의 지금 자리. 해칭 방식 회전체는 옮겨도 기록(ox·oy)이 그대로이므로
    //   기준점이 옮겨진 만큼(ref = partPaths 가 준 지금 기준점) 더한다
    static QPointF axisOrigin(const SymbolInfo &info, const QPointF &ref);
    // 회전체 부품의 현재 단면 경로 (해칭 방식 = 태그된 해칭, 영역 방식 = 다시 찾은 공간)와 기준점
    static bool partPaths(MyGraphicsScene *scene, const QString &uuid, QList<QPainterPath> &paths, QPointF &ref);
    // 해칭 방식 회전체 중 item 이 단면의 외형선(경계에 겹쳐 놓인 선·호)인 부품들의 UUID (2026-12-27).
    //   FILLET·CHAMFER 가 "정말 모서리를 다듬은 부품"만 갱신하는 데 씀 — 옆을 지나거나 가로지르는 선은 아님
    static QStringList partsOutlinedBy(MyGraphicsScene *scene, CadItem *item);
    // 정면 투상도가 자동으로 그린 거울 쪽(한쪽만 그린 단면의 반대쪽) 외형선 → 거울 자리의 원본 선 (2026-12-27).
    //   거울 선은 다시 그릴 때마다 새로 만들어지므로 FILLET·CHAMFER 는 원본을 다듬어야 남는다.
    //   pos = 고른 점, originalPos = 원본 쪽 고른 점. 거울 선이 아니거나 원본을 못 찾으면 nullptr
    static CadItem *originalOfMirror(MyGraphicsScene *scene, CadItem *item, const QPointF &pos, QPointF &originalPos);
    // 해치 방식 회전체에 해칭 없이 더하는 단면 (예: 기어 잇부분 — 단면도에서 해칭하지 않는 곳).
    //   props["ExtraRegion"] 에 기준점(refX, refY) 기준 상대 좌표로 저장 → partPaths 가 해칭 단면에 더한다.
    static QString extraRegionJson(const QPainterPath &pathFromRef);

    // 영역 방식 회전체의 경계 선인가 (2026-12-03, 속성 도크용) — 선에 부품 표시가 없으므로 모양으로 찾는다.
    //   선의 대부분(75% 이상)이 그 회전체 단면 공간의 경계(또는 축 반대쪽 미러 경계) 위에 있으면 그 UUID, 아니면 빈 문자열
    static QString areaPartOfItem(MyGraphicsScene *scene, const QGraphicsItem *item);

    // 스케치 선을 지워 모양을 잃은 영역 방식 회전체인가 (2026-12-04, 사용자 보고:
    //   회전체 선을 ERASE 로 지워도 기록이 남아 저장 모양(Region)으로 부품 3D 보기에 계속 나왔음)
    //   영역 방식이 아니거나 아직 모양을 찾으면 false. 캐시를 쓰지 않고 지금 도면으로 계산
    static bool isDeadAreaRevolve(MyGraphicsScene *scene, const QString &uuid);

private:
    // partPaths 의 실제 계산 (캐시 없이)
    static bool computePartPaths(MyGraphicsScene *scene, const QString &uuid, QList<QPainterPath> &paths,
                                 QPointF &ref);
};

// ─────────────────────────────────────────────────────────────────────────────
// PartPathsCache — 작업 한 번(투상도 만들기·다시 그리기) 동안 partPaths 결과를 부품별로 기억
//
//   partPaths 는 해칭 안쪽 점 찾기 + 도면 선으로 경계 찾기라 무겁다. 투상도 하나를 만들 때
//   같은 부품에 대해 6~10번 다시 계산하던 것을 한 번으로 줄인다 (사용자 요청 2026-12-02).
//   안전한 이유: partPaths 는 투상도 선(MECH_VIEW_ID)·구멍 단면 선을 빼고 찾으며 해칭은 위치만 쓰므로,
//   투상도를 그리고 지우는 동안에는 결과가 바뀌지 않는다.
//   사용: 함수 안에서 PartPathsCache cache(scene); — 겹쳐 만들면 가장 바깥 것이 끝날 때 비운다.
//   부품 선을 고치는 작업(합치기·돌출 등) 안에서는 쓰지 않는다.
// ─────────────────────────────────────────────────────────────────────────────
class PartPathsCache {
public:
    explicit PartPathsCache(MyGraphicsScene *scene);
    ~PartPathsCache();
    // 캐시가 켜져 있고 이 부품 결과가 있으면 꺼내 줌
    static bool lookup(MyGraphicsScene *scene, const QString &uuid, bool &ok, QList<QPainterPath> &paths,
                       QPointF &ref);
    // 캐시가 켜져 있으면 결과를 기억
    static void store(MyGraphicsScene *scene, const QString &uuid, bool ok, const QList<QPainterPath> &paths,
                      const QPointF &ref);

private:
    PartPathsCache(const PartPathsCache &) = delete;
    PartPathsCache &operator=(const PartPathsCache &) = delete;
    bool m_active = false;   // 이 객체가 캐시를 켰는가 (다른 도면 캐시가 이미 켜져 있으면 아무것도 안 함)
};

#endif // REVOLVEPROFILE_H
