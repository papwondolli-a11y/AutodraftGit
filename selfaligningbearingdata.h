#ifndef SELFALIGNINGBEARINGDATA_H
#define SELFALIGNINGBEARINGDATA_H

#include <QList>
#include <QString>
#include <QStringList>

// ─────────────────────────────────────────────────────────────────────────
// SelfAligningBearingSpec / Params — "자동조심 볼베어링" 툴의 규격표와 입력값
//
// 규격표: C:\mlsp\LISP_DAT\BEARING6.DAT (BE6.LSP 의 데이터) — 호칭번호, d, D, B (12·13·22·23 계열, 원통 구멍)
// r(최소 모따기)은 DAT 에 없어 NSK 자동조심 볼베어링 표의 r(min) 으로 채웠다.
// 기준점(클릭 위치)은 베어링 중심(축선 위, 폭의 가운데). 축선은 수평(X 방향). 좌우 대칭.
// ─────────────────────────────────────────────────────────────────────────
struct SelfAligningBearingSpec {
    QString name;   // 예: "1205"
    double  d  = 0; // 안지름
    double  D  = 0; // 바깥지름
    double  B  = 0; // 폭
    double  r  = 0; // 최소 모따기
};

struct SelfAligningBearingParams {
    QString name       = QStringLiteral("1205");
    double  d          = 25.0;
    double  D          = 52.0;
    double  B          = 15.0;
    double  r          = 1.0;
    bool    drawDims   = true;   // B, ød, øD 치수
    bool    drawCenter = true;   // 중심선
    bool    drawHatch  = true;   // 단면 해칭
    bool    drawFull   = true;   // 전체 그리기: 위·아래 연결선(BE6.LSP 방식), 끄면 단면 두 개만
    double  hatchScale = 0.0;    // ANSI31 해칭 스케일 (0 이하면 자동 계산값 사용)
};

namespace SelfAligningBearingTable {
const QList<SelfAligningBearingSpec> &all();
// 호칭번호로 찾기 (없으면 name 이 빈 규격)
SelfAligningBearingSpec find(const QString &name);
// 계열 목록 ("12","13","22","23")
QStringList families();
// 호칭번호의 계열 (1205 → "12")
QString familyOf(const QString &name);
QList<SelfAligningBearingSpec> byFamily(const QString &family);
// 링 높이에 비례한 ANSI31 해칭 스케일 (깊은 홈 볼베어링과 같은 식)
double autoHatchScale(double d, double D);
}

#endif // SELFALIGNINGBEARINGDATA_H
