#ifndef MECHMODEL3D_H
#define MECHMODEL3D_H

#include "mechpartstandards.h"
#include "buildingmodel3d.h"
#include "extrudefeature.h"
#include "holefeature.h"
#include "revolveprofile.h"

#include <QList>
#include <QPointF>
#include <QSet>
#include <QString>

class MyGraphicsScene;
class QGraphicsItem;
struct ShaftParams;

// ─────────────────────────────────────────────────────────────────────────────
// MechModel3D — 기계 부품 파라메트릭 3D (메뉴 "3D 기계용")
//
//   기계 Tools 가 배치할 때 저장한 파라미터(SceneSymbolRegistry)로 정확한 3D 메시를 만든다.
//   도면에서 부품을 찾는 기준 = MECH_DATA_PART_ID 가 붙은 닫힌 외형 폴리라인.
//     · 외형을 옮기면(MOVE) refX/refY 와의 차이만큼 3D 도 옮긴다. (회전·대칭은 아직 반영 안 함)
//     · 외형을 지우면 그 부품은 3D 에서 빠진다.
//
//   좌표: 도면 X·Y(mm) = 측면도 평면, Z = 보는 사람 쪽(+). 축선은 도면의 수평선(Y = oy, Z = 0).
//   지원: MechShaft(축) — 구간 원기둥 + 모따기 원뿔대(나사 모따기 포함),
//         나사부 = 어두운 띠(Thread 재질), 키홈 = 표면 표시(Keyway) + Blender 불리언용 절삭체(Cutter).
// ─────────────────────────────────────────────────────────────────────────────
class MechModel3D {
public:
    // forView = 3D 보기 창 화면용: 판끼리 빼기(부품 합치기 빼기)가 있는 합친 부품은 Z 구간마다 잘라 미리 계산한 모양으로
    //   (보기 창은 불리언을 못 함 — 커터를 그리지 않아 빼기가 안 보이던 문제). 내보내기·Blender 는 false (커터 그대로)
    static Model3D build(MyGraphicsScene *scene, bool forView = false);
    // 세우기 설정 (도면마다 저장, 기본 꺼짐) — Model3D::standUp
    static bool standUp(MyGraphicsScene *scene);
    static void setStandUp(MyGraphicsScene *scene, bool on);

    // 축 하나 (origin = 왼쪽 끝면 중심) → 본체 + 키홈 절삭체
    //   loops·holes·secHoles = 축의 회전 단면과 구멍(측면도 구멍R·구멍P, 정면 구멍 단면) → 구멍 커터
    static QList<Model3DMeshPart> shaftParts(const ShaftParams &params, const QPointF &origin,
                                             const QString &name,
                                             const QList<RevolveLoop> &loops = QList<RevolveLoop>(),
                                             const QList<HoleFeature> &holes = QList<HoleFeature>(),
                                             const QList<SectionHole> &secHoles = QList<SectionHole>());

    // 깊은 홈 볼베어링 (origin = 베어링 중심, angleDeg = 축선 방향) → 내·외륜 + 볼
    static QList<Model3DMeshPart> deepGrooveBearingParts(double d, double D, double B, double r,
                                                         const QPointF &origin, double angleDeg,
                                                         const QString &name);

    // 육각볼트 (origin = 머리/몸통 경계 중심, angleDeg = 몸통 방향) → 육각 머리 + 몸통(나사 띠)
    static QList<Model3DMeshPart> hexBoltParts(double dNom, double s, double k, double L, double pitch,
                                               double threadLen, const QPointF &origin, double angleDeg,
                                               const QString &name);

    // 핀 (origin = 기준점 쪽 끝의 중심, angleDeg = 길이 방향). 기준점 쪽 끝은 모따기 baseChamfer 또는 둥글기 baseRound,
    //   반대쪽 끝은 모따기 tipChamfer (모두 길이, 모따기 각도 15°). fit = 끼워맞춤 기호 (예: m6)
    static QList<Model3DMeshPart> pinParts(double d, double L, double baseChamfer, double baseRound,
                                           double tipChamfer, const QString &fit, const QPointF &origin,
                                           double angleDeg, const QString &name);

    // 테이퍼 핀 (origin = 굵은 쪽 끝의 꼭짓점, angleDeg = 가는 쪽으로 가는 방향). d = 가는 쪽 지름, a = 양 끝 볼록한 부분 길이
    static QList<Model3DMeshPart> taperPinParts(double d, double L, double a, const QPointF &origin,
                                                double angleDeg, const QString &name);

    // 스프링 핀 (origin = 한쪽 끝의 중심, angleDeg = 길이 방향). 홈은 도면 앞쪽(+z)을 향한다.
    //   outerD·innerD = 바깥·안지름, endD = 모따기 끝의 바깥지름, a = 모따기 길이, slot = 홈 너비
    static QList<Model3DMeshPart> springPinParts(double outerD, double innerD, double endD, double a, double slot,
                                                 double L, const QPointF &origin, double angleDeg,
                                                 const QString &name);

    // 분할 핀 (origin = 고리 바로 아래의 중심, angleDeg = 다리 방향). 반원 철사를 접은 한 덩어리이고
    //   긴 다리는 진행 방향의 왼쪽이다. 치수의 뜻은 SplitPinShape 와 같다
    static QList<Model3DMeshPart> splitPinParts(double legD, double eyeD, double holeD, double eyeAt, double tail,
                                                double cut, double L, const QPointF &origin, double angleDeg,
                                                const QString &name);

    // 나사붙이 테이퍼 핀 (origin = 나사가 있는 굵은 쪽 끝의 중심, angleDeg = 가는 끝 방향).
    //   나사산은 볼트처럼 어두운 면으로 보이고, Blender 용 나사 커터를 따로 붙인다
    static QList<Model3DMeshPart> threadPinParts(PinType type, const PinSize &size, double L, const QPointF &origin,
                                                 double angleDeg, const QString &name);

    // 해칭 단면 회전체 (origin = 회전축 시작점, angleDeg = 축 방향, loops = RevolveProfile 축 좌표 단면)
    //   fits = 원통면 끼워맞춤 기호 (키 RevolveCylinder::key(), 예 "H:37" → "H7")
    //   holes = 축 방향 구멍(원주 배열) → "<이름>_구멍커터"(Blender 불리언) + 3D 보기용 입구 표시
    static QList<Model3DMeshPart> revolveParts(const QList<RevolveLoop> &loops, const QPointF &origin,
                                               double angleDeg, const QString &name,
                                               const QMap<QString, QString> &fits,
                                               const QList<HoleFeature> &holes = QList<HoleFeature>(),
                                               const QList<SectionHole> &secHoles = QList<SectionHole>());

    // 투상도용: 부품(uuid)의 회전 단면(축 좌표 x·r, 바깥 고리 반시계 / 구멍 고리 시계)과 현재 축 시작점·방향.
    //   회전체가 아닌 부품(볼트 등)이거나 찾지 못하면 false
    static bool revolveSection(MyGraphicsScene *scene, const QString &uuid, QList<RevolveLoop> &loops,
                               QPointF &origin, double &angleDeg, QString &name, QPointF *refOut = nullptr);

    // 측면도 돌출 (ExtrudeFeature) → 닫힌 프리즘. partName = 부품 이름(합치기면 "<호스트>_합침N")
    static Model3DMeshPart extrudePart(const ExtrudeInfo &info, const QString &partName);
    // 단독 돌출(판·블록)의 구멍: PlateView::holes (정면 -Z · 측면도/평면도에 놓은 면 구멍 · 정면 구멍 단면의 옆면 구멍)
    //   → 임의 축 커터 + 3D 보기 입구 표시(앞면 구멍만). 섬(공간 안 닫힌 모양) = 관통 기둥 커터
    static QList<Model3DMeshPart> plateHoleCutters(MyGraphicsScene *scene, const QString &uuid, const ExtrudeInfo &info,
                                                   const QString &partName, Model3DMeshGroup &mark);
    // 회전체에 붙은 돌출(받침대 등)의 구멍: 회전체 보조 투상도에 놓은 구멍R·구멍P (ProjectionView::auxHolesOf)
    //   → 그 면에서 법선 반대로 파는 커터 "<partName>_구멍커터"(+ 탭 나사커터) + 3D 보기 입구 표시
    static QList<Model3DMeshPart> hostExtrudeHoleCutters(MyGraphicsScene *scene, const QString &extrudeUuid,
                                                         const ExtrudeInfo &info, const QString &partName,
                                                         Model3DMeshGroup &mark);

    static QString summaryText(const Model3D &model);

    // ── 부품 고르기 (부품 3D 보기 목록 · MCP parts) ──
    struct PartEntry {
        QString id;     // 레지스트리 UUID
        QString name;   // 본체 메시 이름 (축-1, 볼트 M12x50-1 …)
    };
    // 모델에 든 부품 목록 (도면 순서)
    static QList<PartEntry> partList(const Model3D &model);
    // hiddenIds 부품(그 커터·합침 포함)을 뺀 모델
    static Model3D filtered(const Model3D &model, const QSet<QString> &hiddenIds);
    // 도면에서 선택한 도형들이 속한 부품 UUID (외형·해칭·돌출선·투상도 선, 태그 없는 선은 위치로)
    static QSet<QString> partIdsOfItems(MyGraphicsScene *scene, const QList<QGraphicsItem *> &items);

    // 원 둘레 분할 수 (정밀도). 원기둥 면이 실제 원보다 r·(1-cos(π/n)) 만큼 안쪽에 생긴다
    //   64 → Ø20 에서 0.012 mm, 128 → 0.003 mm, 256 → 0.0008 mm.  QSettings "mech3d/radialSteps"
    static int radialSteps();
    static void setRadialSteps(int steps);   // 32~512 로 제한, 저장
    static double facetError(double radius) { return facetError(radius, radialSteps()); }
    static double facetError(double radius, int steps);
};

#endif // MECHMODEL3D_H
