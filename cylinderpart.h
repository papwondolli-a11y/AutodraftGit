#ifndef CYLINDERPART_H
#define CYLINDERPART_H

#include <QPainterPath>
#include <QPointF>
#include <QString>

class IAppContext;
class MyGraphicsScene;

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
};

#endif // CYLINDERPART_H
