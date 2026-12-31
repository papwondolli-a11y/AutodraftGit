#ifndef KSPARALLELKEYWAY_H
#define KSPARALLELKEYWAY_H

// ─────────────────────────────────────────────────────────────────────────
// ksparallelkeyway.h — KS B 1311 평행키 키홈 치수 (기어·풀리 등 보스가 있는 부품 공용)
//   원래 gearsection.cpp 안에 있던 표를 V벨트 풀리도 쓰도록 분리했다 (2026-12-30).
// ─────────────────────────────────────────────────────────────────────────
struct KeywayDims {
    double b  = 0.0;   // 키홈 폭
    double t2 = 0.0;   // 보스 쪽 키홈 깊이
    bool valid() const { return b > 0.0; }
};

// 구멍(축) 지름에 맞는 키홈 폭 b·보스 쪽 깊이 t2 (6 초과 ~ 130 이하, 범위 밖이면 valid() == false)
KeywayDims ksParallelKeywayFor(double bore);

#endif // KSPARALLELKEYWAY_H
