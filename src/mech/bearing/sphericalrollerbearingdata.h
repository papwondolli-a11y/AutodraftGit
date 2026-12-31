#ifndef SPHERICALROLLERBEARINGDATA_H
#define SPHERICALROLLERBEARINGDATA_H

#include <QList>
#include <QString>
#include <QStringList>

// ─────────────────────────────────────────────────────────────────────────
// SphericalRollerBearingSpec / Params — "자동조심 롤러베어링(복렬)" 툴의 규격표와 입력값
//
// 규격표: BEARING8.DAT (BE8.LSP 의 데이터) — 호칭번호, d, D, B (213·222·223·230·231·232 계열, 원통 구멍)
//   DAT 의 23500·23600·23700 은 정식 호칭 230/500·231/500·232/500 으로 적었다.
//   DAT 와 다른 값 (NSK 표로 바로잡음): 23030 D 220 → 225, 23164 B 177 → 176
// r(최소 모따기)은 DAT 에 없어 NSK 자동조심 롤러베어링 표의 r(min) 으로 채웠다.
// 기준점(클릭 위치)은 베어링 중심(축선 위, 폭의 가운데). 축선은 수평(X 방향). 좌우 대칭.
// ─────────────────────────────────────────────────────────────────────────
struct SphericalRollerBearingSpec {
    QString name;   // 예: "22205"
    double  d  = 0; // 안지름
    double  D  = 0; // 바깥지름
    double  B  = 0; // 폭
    double  r  = 0; // 최소 모따기
};

struct SphericalRollerBearingParams {
    QString name       = QStringLiteral("22205");
    double  d          = 25.0;
    double  D          = 52.0;
    double  B          = 18.0;
    double  r          = 1.0;
    bool    drawDims   = true;   // B, ød, øD 치수
    bool    drawCenter = true;   // 중심선
    bool    drawHatch  = true;   // 단면 해칭
    bool    drawFull   = true;   // 전체 그리기: 위·아래 연결선(BE8.LSP 방식), 끄면 단면 두 개만
    double  hatchScale = 0.0;    // ANSI31 해칭 스케일 (0 이하면 자동 계산값 사용)
};

namespace SphericalRollerBearingTable {
const QList<SphericalRollerBearingSpec> &all();
// 호칭번호로 찾기 (없으면 name 이 빈 규격)
SphericalRollerBearingSpec find(const QString &name);
// 계열 목록 ("213","222","223","230","231","232")
QStringList families();
// 호칭번호의 계열 (22205 → "222", 230/500 → "230")
QString familyOf(const QString &name);
QList<SphericalRollerBearingSpec> byFamily(const QString &family);
// 링 높이에 비례한 ANSI31 해칭 스케일 (깊은 홈 볼베어링과 같은 식)
double autoHatchScale(double d, double D);
}

#endif // SPHERICALROLLERBEARINGDATA_H
