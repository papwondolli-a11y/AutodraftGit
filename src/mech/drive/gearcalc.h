// gearcalc.h — 평행축 기어(스퍼/헬리컬) 기하 계산. Qt 비의존 순수 C++17.
// 기준: ISO 21771 (KS B ISO 21771), 기준 랙 ha*=1.0, hf*=1.25 (ISO 53 A형)
#ifndef GEARCALC_H
#define GEARCALC_H
#include <string>
#include <vector>

namespace gear {

struct GearSpec {
    int    z = 20;      // 잇수
    double x = 0.0;     // 전위계수
};

struct PairSpec {
    double mn      = 2.0;   // 치직각 모듈 [mm]
    double alphaN  = 20.0;  // 치직각 압력각 [deg]
    double beta    = 0.0;   // 비틀림각 [deg] (0 = 스퍼)
    double b       = 20.0;  // 이폭 [mm]
    double haStar  = 1.0;   // 이끝높이 계수
    double hfStar  = 1.25;  // 이뿌리높이 계수
    GearSpec g1{20, 0.0};
    GearSpec g2{40, 0.0};
};

struct GearGeom {
    int    z = 0;
    double x = 0;
    double d = 0;     // 기준원 지름
    double db = 0;    // 기초원 지름
    double da = 0;    // 이끝원 지름 (이끝 줄임 반영)
    double df = 0;    // 이뿌리원 지름
    double dw = 0;    // 물림 피치원 지름
    double st = 0;    // 기준원상 정면 이두께 (원호)
    double sat = 0;   // 이끝 정면 이두께
    double xMin = 0;  // 언더컷 한계 전위계수
    int    k = 0;     // 걸치기 잇수
    double Wk = 0;    // 걸치기 이두께
};

struct PairResult {
    double mt = 0;        // 정면 모듈
    double alphaT = 0;    // 정면 압력각 [rad]
    double alphaWt = 0;   // 정면 물림 압력각 [rad]
    double a0 = 0;        // 표준 중심거리
    double aw = 0;        // 물림 중심거리
    double y = 0;         // 중심거리 수정계수
    double dy = 0;        // 이끝 줄임 계수
    double epsAlpha = 0;  // 정면 물림률
    double epsBeta = 0;   // 겹침 물림률
    GearGeom g1, g2;
    std::vector<std::string> warnings;
    bool ok() const { return warnings.empty(); }
};

double inv(double a);                         // 인벌류트 함수 tanα − α
double invInverse(double v);                  // inv α = v 를 만족하는 α (뉴턴법)
constexpr double kPi = 3.14159265358979323846;
inline double deg2rad(double d) { return d * kPi / 180.0; }
inline double rad2deg(double r) { return r * 180.0 / kPi; }

PairResult calculate(const PairSpec& s);

} // namespace gear

#endif // GEARCALC_H
