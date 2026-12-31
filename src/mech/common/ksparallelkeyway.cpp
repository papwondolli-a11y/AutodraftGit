#include "ksparallelkeyway.h"

namespace {

struct KeyRow { double dOver, dTo, b, t2; };

// KS B 1311 평행키: 적용 축지름(초과~이하), 키홈 폭 b, 보스 쪽 키홈 깊이 t2
const KeyRow kKeyRows[] = {
    {6, 8, 2, 1.0},    {8, 10, 3, 1.4},   {10, 12, 4, 1.8},  {12, 17, 5, 2.3},
    {17, 22, 6, 2.8},  {22, 30, 8, 3.3},  {30, 38, 10, 3.3}, {38, 44, 12, 3.3},
    {44, 50, 14, 3.8}, {50, 58, 16, 4.3}, {58, 65, 18, 4.4}, {65, 75, 20, 4.9},
    {75, 85, 22, 5.4}, {85, 95, 25, 5.4}, {95, 110, 28, 6.4}, {110, 130, 32, 7.4},
};

} // namespace

KeywayDims ksParallelKeywayFor(double bore)
{
    KeywayDims k;
    const int n = int(sizeof(kKeyRows) / sizeof(kKeyRows[0]));
    for (int i = 0; i < n; ++i) {
        if (bore > kKeyRows[i].dOver + 1e-9 && bore <= kKeyRows[i].dTo + 1e-9) {
            k.b  = kKeyRows[i].b;
            k.t2 = kKeyRows[i].t2;
            break;
        }
    }
    return k;
}
