#ifndef CYLINDRICALROLLERBEARINGDATA_H
#define CYLINDRICALROLLERBEARINGDATA_H

#include <QList>
#include <QString>
#include <QStringList>

// ─────────────────────────────────────────────────────────────────────────
// CylindricalRollerBearingSpec / Params — "원통 롤러베어링(NU형)" 툴의 규격표와 입력값
//
// NU형: 외륜 양쪽에 턱이 있고 내륜에는 턱이 없다 (축 방향으로 자유롭게 움직이는 자유측 베어링).
// 규격표: BEARING7.DAT (BE7.LSP 의 데이터) — DAT 의 숫자 앞에 NU 를 붙인 호칭 (205 → NU205, 1500 → NU10/500)
//   DAT 와 다른 값 (NSK 표로 바로잡음): NU2320 D 210 → 215, NU2328 B 103 → 102
// r·r1 은 DAT 에 없어 따로 채운 최소 모따기 치수다 (대화상자에서 수정 가능).
//   r = 외륜 바깥지름 모서리, r1 = 턱이 없는 내륜 안지름 모서리
//   기본           : NSK 단열 원통 롤러베어링 표의 r(min)·r1(min)
//   NU203          : SNR 표.  NU406~416, NU356, NU2256~2264, NU2344~2356 : NTN 표.  NU417~430 : NSK 구판 표
//   NU30 계열      : r 은 치수가 같은 NSK NN30 계열, r1 은 안지름·바깥지름이 같은 NU10 계열 값 (추정)
//   NU432~448      : 표를 찾지 못해 치수계열 04 의 경향으로 채운 추정값
// 기준점(클릭 위치)은 베어링 중심(축선 위, 폭의 가운데). 축선은 수평(X 방향). 좌우 대칭.
// ─────────────────────────────────────────────────────────────────────────
struct CylindricalRollerBearingSpec {
    QString name;   // 예: "NU205"
    double  d  = 0; // 안지름
    double  D  = 0; // 바깥지름
    double  B  = 0; // 폭
    double  r  = 0; // 외륜 최소 모따기
    double  r1 = 0; // 내륜 최소 모따기
};

struct CylindricalRollerBearingParams {
    QString name       = QStringLiteral("NU205");
    double  d          = 25.0;
    double  D          = 52.0;
    double  B          = 15.0;
    double  r          = 1.0;
    double  r1         = 0.6;
    bool    drawDims   = true;   // B, ød, øD 치수
    bool    drawCenter = true;   // 중심선
    bool    drawHatch  = true;   // 단면 해칭
    bool    drawFull   = true;   // 전체 그리기: 위·아래 연결선(BE7.LSP 방식), 끄면 단면 두 개만
    double  hatchScale = 0.0;    // ANSI31 해칭 스케일 (0 이하면 자동 계산값 사용)
};

namespace CylindricalRollerBearingTable {
const QList<CylindricalRollerBearingSpec> &all();
// 호칭번호로 찾기 (없으면 name 이 빈 규격)
CylindricalRollerBearingSpec find(const QString &name);
// 계열 목록 ("NU2","NU3","NU4","NU10","NU22","NU23","NU30")
QStringList families();
// 호칭번호의 계열 (NU205 → "NU2", NU10/500 → "NU10")
QString familyOf(const QString &name);
QList<CylindricalRollerBearingSpec> byFamily(const QString &family);
// 링 높이에 비례한 ANSI31 해칭 스케일 (깊은 홈 볼베어링과 같은 식)
double autoHatchScale(double d, double D);
}

#endif // CYLINDRICALROLLERBEARINGDATA_H
