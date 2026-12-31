#ifndef RETAININGRINGDATA_H
#define RETAININGRINGDATA_H

#include <QString>
#include <QVector>

// ─────────────────────────────────────────────────────────────────────────
// retainingringdata.h — C형 멈춤링 규격 (KS B 1336 표 2 축용 · 표 3 구멍용, 호칭 10~125)
//   값은 Data/mechparts/retainingring/ctype.json 에서만 읽는다 (파일이 없으면 설정창이 안내한다)
// ─────────────────────────────────────────────────────────────────────────
struct RetainingRingSize {
    bool   shaft  = true;       // true = 축용, false = 구멍용
    double d      = 0.0;        // 호칭 = 적용하는 축(구멍) 지름 d1
    int    column = 1;          // KS 호칭 란: 1란 우선, 3란은 폐지 예정
    // 링
    double d3 = 0.0, d3Tol = 0.0;   // 끼우기 전 지름 (축용 = 안지름, 구멍용 = 바깥지름), ±
    double t  = 0.0, tTol  = 0.0;   // 두께, ±
    double b  = 0.0;                // 가장 넓은 곳의 폭
    double a  = 0.0;                // 귀 높이 (최대)
    double d0 = 0.0;                // 귀 구멍 지름 (최소)
    double d5 = 0.0;                // 끼울 때 바깥둘레 최대 지름(축용) / 안둘레 최소 지름(구멍용)
    // 홈
    double d2 = 0.0, d2Tol = 0.0;   // 홈 지름. 허용차는 축용 0/-d2Tol, 구멍용 +d2Tol/0
    double m  = 0.0, mTol  = 0.0;   // 홈 폭, 허용차 +mTol/0
    double n  = 0.0;                // 홈에서 축 끝(구멍 입구)까지 최소 거리
    QString note;                   // 이 크기에만 보이는 안내 (원문 확인이 필요한 값 등)

    bool isValid() const { return d > 0.0; }
};

// 규격표 전체 (처음 부를 때 JSON 을 읽어 기억)
const QVector<RetainingRingSize> &kRetainingRings();
// 종류와 호칭으로 찾기 (없으면 isValid() == false)
RetainingRingSize retainingRing(bool shaft, double d);

#endif // RETAININGRINGDATA_H
