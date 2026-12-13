#ifndef ANGULARCONTACTBEARINGDATA_H
#define ANGULARCONTACTBEARINGDATA_H

#include <QList>
#include <QString>
#include <QStringList>

// ─────────────────────────────────────────────────────────────────────────
// AngularContactBearingSpec / Params — "앵귤러 볼베어링(단열)" 툴의 규격표와 입력값
//
// 규격표: C:\mlsp\LISP_DAT\BEARING5.DAT (BE5.LSP 의 데이터) — 호칭번호, d, D, B (70·72·73·74 계열)
//   7010 의 D 는 DAT 의 85 가 아니라 80 (NSK 표, 같은 치수계열 6010 과 동일).
// r·r1 은 DAT 에 없어 따로 채운 값이다 (대화상자에서 수정 가능).
//   r  = 링 후면(추력을 받는 넓은 면) 쪽 모서리, r1 = 링 정면(턱을 깎은 쪽) 모서리. 둘 다 최소 모따기 치수.
//   70·72·73 계열 : NSK 단열 앵귤러 볼베어링 표의 r(min)·r1(min)
//   74 계열       : 표에 없어 같은 치수계열(04)인 64 계열의 r, r1 은 위 표의 r→r1 대응 (Schaeffler 7408·7418 과 일치)
//                   7419·7421~7430 은 64 계열 표에도 없어 치수계열 04 의 경향으로 채운 추정값
// 기준점(클릭 위치)은 베어링 중심(축선 위, 폭의 가운데). 축선은 수평(X 방향).
// 방향: 로컬 +x = 내륜 후면, -x = 외륜 후면 (BE5.LSP 와 같음). 반대 방향은 회전 각도 180°.
// ─────────────────────────────────────────────────────────────────────────
struct AngularContactBearingSpec {
    QString name;   // 예: "7205"
    double  d  = 0; // 안지름
    double  D  = 0; // 바깥지름
    double  B  = 0; // 폭
    double  r  = 0; // 후면 쪽 최소 모따기
    double  r1 = 0; // 정면 쪽 최소 모따기
};

struct AngularContactBearingParams {
    QString name       = QStringLiteral("7205");
    double  d          = 25.0;
    double  D          = 52.0;
    double  B          = 15.0;
    double  r          = 1.0;
    double  r1         = 0.6;
    bool    drawDims   = true;   // B, ød, øD 치수
    bool    drawCenter = true;   // 중심선
    bool    drawHatch  = true;   // 단면 해칭
    bool    drawFull   = true;   // 전체 그리기: 위·아래 연결선(BE5.LSP 방식), 끄면 단면 두 개만
    double  hatchScale = 0.0;    // ANSI31 해칭 스케일 (0 이하면 자동 계산값 사용)
};

namespace AngularContactBearingTable {
const QList<AngularContactBearingSpec> &all();
// 호칭번호로 찾기 (없으면 name 이 빈 규격)
AngularContactBearingSpec find(const QString &name);
// 계열 목록 ("70","72","73","74")
QStringList families();
// 호칭번호의 계열 (7205 → "72")
QString familyOf(const QString &name);
QList<AngularContactBearingSpec> byFamily(const QString &family);
// 링 높이에 비례한 ANSI31 해칭 스케일 (깊은 홈 볼베어링과 같은 식)
double autoHatchScale(double d, double D);
}

#endif // ANGULARCONTACTBEARINGDATA_H
