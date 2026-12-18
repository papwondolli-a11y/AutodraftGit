#ifndef GEARSECTION_H
#define GEARSECTION_H

#include "gearcalc.h"
#include "gearprofile.h"

#include <QPainterPath>
#include <QPointF>
#include <QStringList>

// ─────────────────────────────────────────────────────────────────────────
// gearsection.h — 평행축 기어 축 방향 단면(정면도)
//
//   로컬 좌표: x = 축 방향(이폭 가운데 = 0), y = 반지름 방향(축선 = 0, 위쪽 +).
//   림(이 부분) + 웹(얇은 판, 선택) + 보스(허브) 를 합친 전단면. 위쪽 단면에만 키홈.
//   해칭 경로를 "단면 회전체"(MechRevolve)로 등록하면 3D 기계용 > 투상도 만들기가 측면도(원)를 그린다.
// ─────────────────────────────────────────────────────────────────────────
namespace gear {

struct SectionParams {
    double bore        = 20.0;  // 축 구멍 지름
    bool   keyway      = true;  // 키홈 (KS B 1311 평행키, 구멍 지름으로 자동)
    double hubDia      = 0.0;   // 보스 지름
    double hubLen      = 0.0;   // 보스 길이 (0 = 이폭)
    double webThk      = 0.0;   // 웹 두께 (0 = 원판형, 웹 없음)
    double rimInnerDia = 0.0;   // 림 안지름 (웹형일 때)
};

struct KeywayDims {
    double b  = 0.0;   // 키홈 폭
    double t2 = 0.0;   // 보스 쪽 키홈 깊이
    bool valid() const { return b > 0.0; }
};

struct SectionShape {
    QPainterPath upper;      // 위쪽 단면 (키홈 포함)
    QPainterPath lower;      // 아래쪽 단면
    double r0 = 0, rf = 0, rp = 0, ra = 0;   // 구멍·이뿌리·피치·이끝 반지름
    double faceWidth = 0;
    double xMin = 0, xMax = 0;               // 단면 축 방향 범위
    bool   web = false;                      // 웹형 (아니면 원판형)
    double hubR = 0, hubHalfLen = 0;         // 보스 반지름·반 길이 (hubR ≤ r0 이면 보스 없음)
    double rimInnerR = 0, webHalfThk = 0;    // 림 안 반지름·웹 반 두께 (웹형일 때)
    double boreHalfLen = 0;                  // 축 구멍 반 길이 (구멍 양 끝 = ±boreHalfLen)
    KeywayDims key;
    QStringList notes;                       // 치수 문제 (설정창 경고)
    bool ok() const { return !upper.isEmpty() && !lower.isEmpty(); }
};

// KS B 1311 평행키 — 구멍(축) 지름에 맞는 키홈 폭 b·보스 쪽 깊이 t2 (6 초과 ~ 130 이하)
KeywayDims keywayFor(double bore);

// 기어 크기로 보스·웹·림 치수 자동 결정
SectionParams autoSection(const GearGeom &g, double mn, double faceWidth, double bore, bool keyway);

SectionShape buildSection(const GearGeom &g, double mn, double faceWidth, const SectionParams &p);

// 단면 그리기: 외형선(닫힌 폴리라인) + 이뿌리선 + 피치선(쇄선) + 축 중심선 + 해칭.
//   center = 로컬 단면 원점(축선 위 이폭 가운데)이 놓일 sink 좌표
//   외형은 변마다 따로 된 선으로 그린다 (FILLET·CHAMFER 가 두 선을 골라 모서리를 다듬을 수 있게).
//   축 구멍: 양 끝면의 구멍 테두리(위·아래 구멍선을 잇는 세로선)와, 키홈이 있으면 키홈 모서리선
//     (키홈 옆벽과 구멍면이 만나는 선, 높이 √(r0² − (b/2)²))을 그린다.
//   helixDeg ≠ 0 (헬리컬): 위쪽 잇부분에 잇줄 방향 가는 2점 쇄선 3개 (+ = 오른나사, − = 왼나사).
void draftSection(IDrawingSink &sink, const SectionShape &s, const QPointF &center, double helixDeg = 0.0);
// 잇부분 (이뿌리원 ~ 이끝원, 위·아래) — 축 방향 단면에서 이는 절단하지 않으므로 해칭하지 않는다 (KS B 0002).
//   단면 중심 기준 좌표.
QPainterPath toothBand(const SectionShape &s);

// 요목표 (KS 형식: 제목 + "공구" 묶음 칸) — topLeft 에서 오른쪽·아래(Y−)로
struct TableOptions {
    QString finish = QStringLiteral("호브 절삭");
    int     grade  = 4;
};
double sectionTableWidth(double h);
double sectionTableHeight(const PairSpec &s, const GearGeom &g, double h);
void draftSectionTable(IDrawingSink &sink, const PairSpec &s, const GearGeom &g,
                       const TableOptions &o, const QPointF &topLeft, double h);

} // namespace gear

#endif // GEARSECTION_H
