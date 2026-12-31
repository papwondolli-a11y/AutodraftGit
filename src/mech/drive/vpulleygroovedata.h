#ifndef VPULLEYGROOVEDATA_H
#define VPULLEYGROOVEDATA_H

#include <QString>
#include <QStringList>
#include <QVector>

// ─────────────────────────────────────────────────────────────────────────
// vpulleygroovedata.h — 일반 V벨트 풀리 홈부 치수 (M·A·B·C·D·E 형)
//
//   출처: DRB동일 전동벨트 설계 매뉴얼 "표준 풀리 홈 치수"(표2). KS B 1400:2023 표 2 와 대조함 (B형 34° 상한은 KS 값 169).
//   D형 450 이하의 홈 각도는 그 표에 34°로 인쇄돼 있으나 36°를 쓴다:
//     같은 자료의 홈 윗폭 30.78 = 24.6 + 2·9.5·tan(18°) 이고, ISO 4183 의 D형도 36°이다.
//   rim(홈 바닥 아래 림 두께)은 규격값이 아니라 이 프로그램의 추천값이다.
//   값은 Data/mechparts/pulley/vgroove.json 에서 읽고, 파일이 없으면 코드의 같은 표를 쓴다.
// ─────────────────────────────────────────────────────────────────────────
struct VPulleyAngleRange {
    double maxDp = 0.0;   // 이 호칭지름 이하에 적용 (0 = 상한 없음)
    double deg   = 38.0;  // 홈 각도 α [°]
};

struct VPulleyGroove {
    QString type;         // 홈 형 ("A" 등)
    double l0 = 0.0;      // 호칭지름(피치선) 위의 홈 폭
    double k  = 0.0;      // 피치선 ~ 바깥지름
    double k0 = 0.0;      // 피치선 ~ 홈 바닥
    double e  = 0.0;      // 홈 사이 피치 (0 = 홈 1개만 가능, M형)
    double f  = 0.0;      // 끝 홈 중심 ~ 풀리 끝면
    double r1Min = 0.0, r1Max = 0.0;   // 홈 입구 모서리 R
    double r2Min = 0.0, r2Max = 0.0;   // 홈 바닥 모서리 R
    double r3Min = 0.0, r3Max = 0.0;   // 바깥 끝 모서리 R
    double rim   = 0.0;   // 추천 림 두께 (홈 바닥 아래, 규격값 아님)
    double minDp = 0.0;   // 표에 있는 가장 작은 호칭지름
    QVector<VPulleyAngleRange> angles;   // 호칭지름 구간별 홈 각도 (작은 구간부터)

    double angleFor(double dp) const;    // 호칭지름에 맞는 홈 각도 [°]
    double r1() const { return (r1Min + r1Max) / 2.0; }   // 그릴 때 쓰는 값 = 범위 가운데
    double r2() const { return (r2Min + r2Max) / 2.0; }
    double r3() const { return (r3Min + r3Max) / 2.0; }
};

// 보스·림 치수 (KS B 1400:2023 표 9, A 1~3 · B 1~5 · C 3~6 홈). 값은 Data/mechparts/pulley/vbody.json 에서만 읽는다
//   웹 두께는 KS 에 없고, M·D·E 형은 KS 가 홈만 정한다
struct VPulleyBody {
    QString type;               // 홈 형
    int     grooves = 0;        // 홈 수
    QVector<double> dps;        // 이 줄을 쓰는 호칭지름들
    double hubDia = 0.0;        // 보스 지름 db
    double hubLen = 0.0;        // 보스 길이 l
    double rimHeight = 0.0;     // 림 높이 h 의 최소값 (바깥지름 ~ 림 안쪽)
    QStringList forms;          // 이 크기에 KS 가 허용하는 보스 위치 형 ("I"~"V"), 첫 번째 = 기본 (좌우 대칭인 형 우선)
    double shaftMin = 0.0, shaftMax = 0.0;   // 적용하는 축지름 (KS 참고값)
};

// 형·홈 수·호칭지름이 KS 표 9 에 있으면 그 줄, 없으면 nullptr
const VPulleyBody *vPulleyKsBody(const QString &type, int grooves, double dp);

// 규격표 전체 (처음 부를 때 JSON 을 읽어 기억)
const QVector<VPulleyGroove> &kVPulleyGrooves();
// 형 이름 → 표의 번호 (없으면 -1)
int vPulleyGrooveIndex(const QString &type);

#endif // VPULLEYGROOVEDATA_H
