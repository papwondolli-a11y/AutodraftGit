#ifndef CYLINDERPART_H
#define CYLINDERPART_H

#include <QList>
#include <QPainterPath>
#include <QPointF>
#include <QString>
#include <QStringList>

class IAppContext;
class MyGraphicsScene;
struct PlacedBore;
struct RevolveLoop;

// ─────────────────────────────────────────────────────────────────────────────
// CylinderPart — 원기둥 부품 (메뉴 "3D 기계용 > 원기둥 만들기", 명령 cyl3d, 2026-12-03)
//
//   지름·길이·양 끝 모따기만으로 원기둥을 그리고 기존 "단면 회전체"(MechRevolve)로 등록한다.
//   → 부품 배치(하우징 둥근 구멍 Ø + H7)·투상도·3D·Blender 가 단면 회전체와 똑같이 동작.
//   · 표시 "외형선"(기본): 축처럼 사각 외형 + 모따기 선 + 중심선, 해칭 없음 — 영역 방식(area) 회전체로 등록
//     (축선 위쪽 반 공간을 고른 점으로 찾음. 모따기 선이 반 공간을 나누므로 고른 점은 3개)
//   · 표시 "단면"(해칭): 전체 외형 해칭 — 해칭 방식 회전체로 등록
//   · 그린 선·해칭에는 모두 MECH_DATA_PART_ID = 부품 UUID 를 붙인다 (속성 도크 선택·다시 그리기용, .cdb 저장됨)
//   · 레지스트리 props (회전체 props 에 더해): Cylinder = true, CylD, CylL, CylC, CylFit, CylView(outline|section),
//     CylVertical, CylAx/CylAy(축 시작점 = 왼쪽 끝 중심, 세로면 아래 끝 중심)
// ─────────────────────────────────────────────────────────────────────────────
struct CylinderParams {
    QString name = QStringLiteral("원기둥");
    double d = 20.0;          // 지름
    double l = 100.0;         // 길이
    double c = 0.0;           // 양 끝 모따기 (0 = 없음)
    QString fit;              // 바깥 면 끼워맞춤 (예: h7, 비면 없음)
    bool section = false;     // true = 단면(해칭) 표시, false = 외형선
    bool vertical = false;    // true = 세로 (축이 위쪽 +Y)
};

class CylinderPart {
public:
    // 값 검사 — 잘못되면 이유 (정상이면 빈 문자열)
    static QString validate(const CylinderParams &p);
    // 원기둥을 그리고 등록 (undo 매크로 하나). a0 = 축 시작점 (가로 = 왼쪽 끝 중심, 세로 = 아래 끝 중심)
    //   반환 = 부품 UUID (실패하면 빈 문자열, error 에 이유)
    static QString create(IAppContext *ctx, MyGraphicsScene *scene, const CylinderParams &p, const QPointF &a0,
                          QString *error = nullptr);
    // 기존 원기둥을 새 값으로 다시 그림 (같은 자리·같은 UUID, undo 매크로 하나) — 투상도·배치·하우징 구멍도 다시
    static bool update(IAppContext *ctx, MyGraphicsScene *scene, const QString &uuid, const CylinderParams &p,
                       QString *error = nullptr);
    // 원기둥 부품인가 / 그 값
    static bool isCylinder(MyGraphicsScene *scene, const QString &uuid);
    static CylinderParams paramsOf(MyGraphicsScene *scene, const QString &uuid);
    // 놓기 미리보기 모양 (축 시작점 = 0,0)
    static QPainterPath ghostPath(const CylinderParams &p);
    // 기준점(0 = 시작 끝, 1 = 가운데, 2 = 끝)에서 축 시작점까지 — 기준점 − 이 값 = 축 시작점
    static QPointF baseOffset(const CylinderParams &p, int base);
    // 회전체(원기둥 포함)를 바꾼 뒤: 투상도 · 이 부품 배치 선 · 하우징 구멍을 다시 그림
    static void refreshAfterChange(IAppContext *ctx, MyGraphicsScene *scene, const QString &uuid);

    // ── 오른쪽 클릭 메뉴 (2026-12-05, 사각판 돌출의 [정면 단면으로 보기 (해칭)] 과 같은 방식) ──
    // 점이 원본 원기둥 외곽 상자(길이 × 지름, 화면 5픽셀 여유) 안이면 그 UUID (겹치면 작은 것). 없으면 빈 문자열
    static QString cylinderAt(MyGraphicsScene *scene, const QPointF &pos);
    // 표시 바꾸기: on = 단면(해칭), off = 외형선 — 원본·투상도·배치 선·하우징 구멍을 다시 그림 (undo 매크로 하나)
    static bool setSection(IAppContext *ctx, MyGraphicsScene *scene, const QString &uuid, bool on);
    // 오른쪽 클릭 메뉴: 원기둥 위가 아니면 false (다른 메뉴로 넘김), 메뉴를 띄웠으면 true
    static bool execContextMenu(IAppContext *ctx, MyGraphicsScene *scene, const QPointF &pos);

    // ── 원기둥 하우징 (2026-12-05) ── 단면 원기둥에 축 등을 배치하면 판 하우징처럼 축 방향 구멍 (PartPlacement::cylinderHousingBores)
    // 지금 축 시작점 (MOVE 로 옮긴 것 반영 — 등록 ox/oy + 기준점 이동량. 못 읽으면 CylAx/CylAy)
    static QPointF axisStart(MyGraphicsScene *scene, const QString &uuid);
    // 구멍 토막 목록 → 비교용 글자 (props CylBores 에 기록, 바뀌면 다시 그림)
    static QString boreSignature(const QList<PlacedBore> &bores);
    // 원기둥 단면 고리를 값(Ø·L·C)에서 바로 만듦 (축 좌표 x = 0~L, r ≥ 0) — 하우징 구멍은 빼고.
    //   선에서 찾는 것보다 정확 (작은 모따기를 선 영역이 놓치던 것도 없앰). MechModel3D::revolveSection 이 씀.
    //   origin = 그 회전체의 지금 축 시작점 (도면 좌표, 구멍 토막을 축 좌표로 바꿀 때)
    static bool sectionLoops(MyGraphicsScene *scene, const QString &uuid, const QPointF &origin, QList<RevolveLoop> &loops);

    // ── 판 배치와 단면 원기둥 (2026-12-05, 목업 확인) ──
    //   합치기 전: 원기둥 상자에 겹친 판 배치가 절단면(Z 0) 앞으로 나와 있으면(z1 > 0) 판이 단면을 가림 → 그 자리 해칭·선 없음 (cover)
    //   합치기(union): 판이 절단면을 지나면 판 정면 모양도 원기둥 재료 → 한 덩어리 해칭 (add)
    //   빼기(subtract): 판이 절단면을 지나면 판 모양 그대로 홈 (sub)
    //   a0 = 원기둥 축 시작점, p = 원기둥 값. 모양은 도면 좌표. sig 를 주면 비교용 글자 (위치·깊이·방법)
    static void plateShapes(MyGraphicsScene *scene, const QString &uuid, const CylinderParams &p, const QPointF &a0,
                            QPainterPath &add, QPainterPath &sub, QPainterPath &cover, QString *sig = nullptr);
    // 다시 그리기 비교용: 하우징 구멍 + 판 배치 모양 (props CylBores 에 기록)
    static QString housingSignature(MyGraphicsScene *scene, const QString &uuid);
    // 이 원기둥에 합친(뺀) 판 배치들
    static QStringList mergedPlates(MyGraphicsScene *scene, const QString &uuid);
    // 합치기 풀기: 이 원기둥에 합친 판 배치를 모두 원래대로 (undo 매크로 하나). 반환 = 푼 배치 수
    static int unmergePlates(IAppContext *ctx, MyGraphicsScene *scene, const QString &uuid);
};

#endif // CYLINDERPART_H
