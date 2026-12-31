#include "mechpartstandards.h"
#include "mechpartsjsonloader.h"

#include <algorithm>

namespace {

// ── 하드코딩 기본값(fallback) ────────────────────────────────────────────
// Data/mechparts/bolt/*.json이 없거나 손상됐을 때만 쓰인다. 예전에는 이 값들이
// 공개 상수(kKsB1002HexBolts 등) 그 자체였다 — 지금은 JSON 로드 실패 시의
// 대체값으로만 남아있다. 값 자체는 그대로 유지(변경 없음).

// 육각볼트 규격표 — Lisp\BOLTNUT.LSP 의 (defun C:BOLT ...) "A"(Hex.Bolt) 옵션에
// 내장된 규격표(an2,h,b,d,k) 값을 그대로 옮김. 정면도의 모따기/필렛 계산식이 이
// 수치를 전제로 만들어져 있어서, 다른 출처(카탈로그 이미지)와 값이 살짝 달라도
// 이 LISP 표를 우선한다.
//   pitch      : 보통나사 피치 — 표준 규격값 그대로 사용
//   s          : 머리 대변거리 (Lisp b)
//   k          : 머리 높이 (Lisp h)
//   chamferD   : 머리 상단 모따기 후 남는 원 지름 (Lisp d)
//   filletConst: 나사 끝단 모따기 계산 상수 (Lisp k)
// M22는 LISP 원본표의 대변거리(32)가 ISO 4014 표준값(34)과 달라 표준값(34)으로 보정함.
const QVector<HexBoltSize> &hexBoltDefaults() {
    static const QVector<HexBoltSize> table = {
        { QStringLiteral("M3"),  3.0,  0.50, 5.5,  2.0,  5.3,  0.6 },
        { QStringLiteral("M4"),  4.0,  0.70, 7.0,  2.8,  6.8,  0.8 },
        { QStringLiteral("M5"),  5.0,  0.80, 8.0,  3.5,  7.8,  0.9 },
        { QStringLiteral("M6"),  6.0,  1.00, 10.0, 4.0,  9.8,  1.0 },
        { QStringLiteral("M8"),  8.0,  1.25, 13.0, 5.5,  12.6, 1.2 },
        { QStringLiteral("M10"), 10.0, 1.50, 17.0, 7.0,  16.5, 1.5 },
        { QStringLiteral("M12"), 12.0, 1.75, 19.0, 8.0,  18.0, 2.0 },
        { QStringLiteral("M14"), 14.0, 2.00, 22.0, 9.0,  21.0, 2.0 },
        { QStringLiteral("M16"), 16.0, 2.00, 24.0, 10.0, 23.0, 2.0 },
        { QStringLiteral("M18"), 18.0, 2.50, 27.0, 12.0, 26.0, 2.5 },
        { QStringLiteral("M20"), 20.0, 2.50, 30.0, 13.0, 29.0, 2.5 },
        { QStringLiteral("M22"), 22.0, 2.50, 34.0, 14.0, 31.0, 2.5 },
        { QStringLiteral("M24"), 24.0, 3.00, 36.0, 15.0, 34.0, 3.0 },
        { QStringLiteral("M27"), 27.0, 3.00, 41.0, 17.0, 39.0, 3.0 },
        { QStringLiteral("M30"), 30.0, 3.50, 46.0, 19.0, 44.0, 3.5 },
        { QStringLiteral("M33"), 33.0, 3.50, 50.0, 21.0, 48.0, 3.5 },
        { QStringLiteral("M36"), 36.0, 4.00, 55.0, 23.0, 53.0, 4.0 },
        { QStringLiteral("M39"), 39.0, 4.00, 60.0, 25.0, 57.0, 4.0 },
        { QStringLiteral("M42"), 42.0, 4.50, 65.0, 26.0, 62.0, 4.5 },
    };
    return table;
}

// KS 표준 호칭길이 계열(mm) — 일반 목적 육각볼트에서 흔히 쓰는 우선 길이
const QVector<int> &preferredBoltLengthsDefaults() {
    static const QVector<int> table = {
        10, 12, 16, 20, 25, 30, 35, 40, 45, 50,
        55, 60, 65, 70, 80, 90, 100, 110, 120, 130,
        140, 150, 160, 180, 200
    };
    return table;
}

// 렌치볼트 규격표 — Lisp\wbolt.lsp 의 cond 블록(an2별 size 리스트) 값을 그대로 옮김.
// 원본 리스트 순서: (an2 d h e b m ph k t1 r1) — k, t1은 lsp 안에서도 실제로 쓰이지
// 않는 값이라 이식하지 않았다(WrenchBoltSize에 필드 자체가 없음).
const QVector<WrenchBoltSize> &wrenchBoltDefaults() {
    static const QVector<WrenchBoltSize> table = {
        { QStringLiteral("M3"),  3.0,  0.50, 5.5,  3.0,  0.2, 2.5,  1.6,  0.3  },
        { QStringLiteral("M4"),  4.0,  0.70, 7.0,  4.0,  0.3, 3.0,  2.2,  0.35 },
        { QStringLiteral("M5"),  5.0,  0.80, 8.5,  5.0,  0.3, 4.0,  2.5,  0.35 },
        { QStringLiteral("M6"),  6.0,  1.00, 10.0, 6.0,  0.4, 5.0,  3.0,  0.4  },
        { QStringLiteral("M8"),  8.0,  1.25, 13.0, 8.0,  0.5, 6.0,  4.0,  0.6  },
        { QStringLiteral("M10"), 10.0, 1.50, 16.0, 10.0, 0.6, 8.0,  5.0,  0.6  },
        { QStringLiteral("M12"), 12.0, 1.75, 18.0, 12.0, 0.7, 10.0, 6.0,  1.0  },
        { QStringLiteral("M14"), 14.0, 2.00, 21.0, 14.0, 0.8, 12.0, 7.0,  1.0  },
        { QStringLiteral("M16"), 16.0, 2.00, 24.0, 16.0, 1.0, 14.0, 8.0,  1.0  },
        { QStringLiteral("M18"), 18.0, 2.50, 27.0, 18.0, 1.0, 14.0, 9.0,  1.0  },
        { QStringLiteral("M20"), 20.0, 2.50, 30.0, 20.0, 1.0, 17.0, 10.0, 1.2  },
        { QStringLiteral("M22"), 22.0, 2.50, 33.0, 22.0, 1.0, 19.0, 12.0, 1.2  },
        { QStringLiteral("M24"), 24.0, 3.00, 36.0, 24.0, 1.0, 19.0, 12.0, 1.2  },
        { QStringLiteral("M27"), 27.0, 3.00, 40.0, 27.0, 1.5, 19.0, 13.5, 1.2  },
        { QStringLiteral("M30"), 30.0, 3.50, 45.0, 30.0, 1.5, 22.0, 15.0, 1.5  },
        { QStringLiteral("M33"), 33.0, 3.50, 50.0, 33.0, 1.5, 24.0, 16.5, 1.5  },
        { QStringLiteral("M36"), 36.0, 4.00, 54.0, 36.0, 1.5, 27.0, 18.0, 1.5  },
        { QStringLiteral("M39"), 39.0, 4.00, 58.0, 39.0, 1.5, 27.0, 20.0, 1.6  },
        { QStringLiteral("M42"), 42.0, 4.50, 63.0, 42.0, 2.0, 32.0, 21.0, 1.6  },
        { QStringLiteral("M45"), 45.0, 4.50, 68.0, 45.0, 2.0, 32.0, 23.0, 1.6  },
        { QStringLiteral("M48"), 48.0, 5.00, 72.0, 48.0, 2.0, 36.0, 24.0, 1.6  },
        { QStringLiteral("M52"), 52.0, 5.00, 78.0, 52.0, 2.5, 36.0, 26.0, 1.6  },
    };
    return table;
}

// 접시머리렌치볼트 규격표 — Lisp\hhbolt.lsp 의 cond 블록(an2별 size 리스트) 값을 그대로 옮김.
// 원본 리스트 순서: (an2 ph k a h m c g sl) — 마지막 sl(나사부길이)은 이식하지 않음(HHBoltSize.h 주석 참고).
const QVector<HHBoltSize> &hhBoltDefaults() {
    static const QVector<HHBoltSize> table = {
        { QStringLiteral("M3"),   3.0, 0.50, 0.6,  6.0, 1.7, 1.2, 0.25, 2.0  },
        { QStringLiteral("M4"),   4.0, 0.70, 0.8,  8.0, 2.3, 1.8, 0.3,  2.5  },
        { QStringLiteral("M5"),   5.0, 0.80, 0.9, 10.0, 2.8, 2.3, 0.3,  3.0  },
        { QStringLiteral("M6"),   6.0, 1.00, 1.0, 12.0, 3.3, 2.5, 0.3,  4.0  },
        { QStringLiteral("M8"),   8.0, 1.25, 1.2, 16.0, 4.4, 3.5, 0.4,  5.0  },
        { QStringLiteral("M10"), 10.0, 1.50, 1.5, 20.0, 5.5, 4.4, 0.5,  6.0  },
        { QStringLiteral("M12"), 12.0, 1.75, 2.0, 24.0, 6.5, 4.6, 0.5,  8.0  },
        { QStringLiteral("M16"), 16.0, 2.00, 2.0, 30.0, 7.5, 5.3, 0.5, 10.0  },
    };
    return table;
}

// 둥근머리렌치볼트 규격표 — Lisp\hb.lsp 의 cond 블록(an2별 size 리스트) 값을 그대로 옮김.
// 원본 리스트 순서: (an2 ph k a h h1 g h2)
const QVector<HBBoltSize> &hbBoltDefaults() {
    static const QVector<HBBoltSize> table = {
        { QStringLiteral("M3"),   3.0, 0.50, 0.6,  5.7, 1.65, 1.1, 2.0, 1.0 },
        { QStringLiteral("M4"),   4.0, 0.70, 0.8,  7.6, 2.2,  1.3, 2.5, 1.4 },
        { QStringLiteral("M5"),   5.0, 0.80, 0.9,  9.5, 2.75, 1.6, 3.0, 1.6 },
        { QStringLiteral("M6"),   6.0, 1.00, 1.0, 10.5, 3.3,  2.1, 4.0, 2.0 },
        { QStringLiteral("M8"),   8.0, 1.25, 1.2, 14.0, 4.4,  2.6, 5.0, 2.5 },
        { QStringLiteral("M10"), 10.0, 1.50, 1.5, 17.5, 5.5,  3.2, 6.0, 3.0 },
        { QStringLiteral("M12"), 12.0, 1.75, 2.0, 21.0, 6.6,  4.2, 8.0, 3.5 },
        { QStringLiteral("M16"), 16.0, 2.00, 2.0, 28.0, 8.8,  5.2, 10.0, 4.0 },
    };
    return table;
}

// 육각너트 규격표 — hnut.lsp / hnut2.lsp (보정한 값은 헤더의 HexNutSize 주석 참고)
// 호칭 / d / 피치 / 대변 s / 높이 m / 모따기 원 지름
const QVector<HexNutSize> &hexNutDefaults() {
    static const QVector<HexNutSize> table = {
        { QStringLiteral("M2"), 2, 0.4, 4, 1.6, 3.8 },
        { QStringLiteral("M2.2"), 2.2, 0.45, 4.5, 1.8, 4.3 },
        { QStringLiteral("M2.3"), 2.3, 0.4, 4.5, 1.8, 4.3 },
        { QStringLiteral("M2.5"), 2.5, 0.45, 5, 2, 4.7 },
        { QStringLiteral("M2.6"), 2.6, 0.45, 5, 2, 4.7 },
        { QStringLiteral("M3"), 3, 0.5, 5.5, 2.4, 5.3 },
        { QStringLiteral("M3.5"), 3.5, 0.6, 6, 2.8, 5.8 },
        { QStringLiteral("M4"), 4, 0.7, 7, 3.2, 6.8 },
        { QStringLiteral("M4.5"), 4.5, 0.75, 8, 3.6, 7.8 },
        { QStringLiteral("M5"), 5, 0.8, 8, 4, 7.8 },
        { QStringLiteral("M6"), 6, 1, 10, 5, 9.8 },
        { QStringLiteral("M7"), 7, 1, 11, 5.5, 10.8 },
        { QStringLiteral("M8"), 8, 1.25, 13, 6.5, 12.5 },
        { QStringLiteral("M10"), 10, 1.5, 17, 8, 16.5 },
        { QStringLiteral("M12"), 12, 1.75, 19, 10, 18 },
        { QStringLiteral("M14"), 14, 2, 22, 11, 21 },
        { QStringLiteral("M16"), 16, 2, 24, 13, 23 },
        { QStringLiteral("M18"), 18, 2.5, 27, 15, 26 },
        { QStringLiteral("M20"), 20, 2.5, 30, 16, 29 },
        { QStringLiteral("M22"), 22, 2.5, 34, 18, 31 },
        { QStringLiteral("M24"), 24, 3, 36, 19, 34 },
        { QStringLiteral("M27"), 27, 3, 41, 22, 39 },
        { QStringLiteral("M30"), 30, 3.5, 46, 24, 44 },
        { QStringLiteral("M33"), 33, 3.5, 50, 26, 48 },
        { QStringLiteral("M36"), 36, 4, 55, 29, 53 },
        { QStringLiteral("M39"), 39, 4, 60, 31, 57 },
        { QStringLiteral("M42"), 42, 4.5, 65, 34, 62 },
        { QStringLiteral("M45"), 45, 4.5, 70, 36, 67 },
        { QStringLiteral("M48"), 48, 5, 75, 38, 72 },
        { QStringLiteral("M52"), 52, 5, 80, 42, 77 },
        { QStringLiteral("M56"), 56, 5.5, 85, 45, 82 },
        { QStringLiteral("M60"), 60, 5.5, 90, 48, 87 },
        { QStringLiteral("M64"), 64, 6, 95, 51, 92 },
        { QStringLiteral("M68"), 68, 6, 100, 54, 97 },
        { QStringLiteral("M72"), 72, 6, 105, 58, 102 },
        { QStringLiteral("M76"), 76, 6, 110, 61, 107 },
        { QStringLiteral("M80"), 80, 6, 115, 64, 112 },
        { QStringLiteral("M85"), 85, 6, 120, 68, 116 },
        { QStringLiteral("M90"), 90, 6, 130, 72, 126 },
        { QStringLiteral("M95"), 95, 6, 135, 76, 131 },
        { QStringLiteral("M100"), 100, 6, 145, 80, 141 },
        { QStringLiteral("M105"), 105, 6, 150, 84, 146 },
        { QStringLiteral("M110"), 110, 6, 155, 88, 151 },
        { QStringLiteral("M115"), 115, 6, 165, 92, 161 },
        { QStringLiteral("M120"), 120, 6, 170, 96, 166 },
        { QStringLiteral("M125"), 125, 6, 180, 100, 176 },
        { QStringLiteral("M130"), 130, 6, 185, 104, 181 },
    };
    return table;
}

// 평와셔 규격표 — 호칭 / d / 안지름 / 바깥지름 / 두께 (출처는 헤더의 WasherSize 주석 참고)
const QVector<WasherSize> &plainWasherDefaults() {
    static const QVector<WasherSize> table = {
        { QStringLiteral("M1.6"), 1.6, 1.7, 4, 0.3 },
        { QStringLiteral("M2"), 2, 2.2, 5, 0.3 },
        { QStringLiteral("M2.5"), 2.5, 2.7, 6, 0.5 },
        { QStringLiteral("M3"), 3, 3.2, 7, 0.5 },
        { QStringLiteral("M3.5"), 3.5, 3.7, 8, 0.5 },
        { QStringLiteral("M4"), 4, 4.3, 9, 0.8 },
        { QStringLiteral("M5"), 5, 5.3, 10, 1 },
        { QStringLiteral("M6"), 6, 6.6, 12.5, 1.6 },
        { QStringLiteral("M8"), 8, 9, 17, 1.6 },
        { QStringLiteral("M10"), 10, 11, 21, 2 },
        { QStringLiteral("M12"), 12, 14, 24, 2.3 },
        { QStringLiteral("M14"), 14, 16, 28, 3.2 },
        { QStringLiteral("M16"), 16, 18, 30, 3.2 },
        { QStringLiteral("M18"), 18, 20, 34, 3.2 },
        { QStringLiteral("M20"), 20, 22, 37, 3.2 },
        { QStringLiteral("M22"), 22, 24, 39, 3.2 },
        { QStringLiteral("M24"), 24, 26, 44, 4.5 },
        { QStringLiteral("M27"), 27, 30, 50, 4.5 },
        { QStringLiteral("M30"), 30, 33, 56, 4.5 },
        { QStringLiteral("M33"), 33, 36, 60, 6 },
        { QStringLiteral("M36"), 36, 39, 66, 6 },
        { QStringLiteral("M39"), 39, 42, 72, 6 },
        { QStringLiteral("M42"), 42, 45, 78, 7 },
        { QStringLiteral("M45"), 45, 48, 85, 7 },
        { QStringLiteral("M48"), 48, 52, 92, 8 },
        { QStringLiteral("M52"), 52, 56, 98, 8 },
        { QStringLiteral("M56"), 56, 62, 105, 9 },
        { QStringLiteral("M60"), 60, 66, 110, 9 },
        { QStringLiteral("M64"), 64, 70, 115, 9 },
        { QStringLiteral("M68"), 68, 74, 120, 10 },
        { QStringLiteral("M72"), 72, 78, 125, 10 },
        { QStringLiteral("M76"), 76, 82, 135, 10 },
        { QStringLiteral("M80"), 80, 86, 140, 12 },
        { QStringLiteral("M85"), 85, 91, 145, 12 },
        { QStringLiteral("M90"), 90, 96, 160, 12 },
        { QStringLiteral("M95"), 95, 101, 165, 12 },
        { QStringLiteral("M100"), 100, 107, 175, 14 },
        { QStringLiteral("M105"), 105, 112, 180, 14 },
        { QStringLiteral("M110"), 110, 117, 185, 14 },
        { QStringLiteral("M115"), 115, 122, 200, 14 },
        { QStringLiteral("M120"), 120, 127, 210, 16 },
        { QStringLiteral("M125"), 125, 132, 220, 16 },
        { QStringLiteral("M130"), 130, 137, 230, 16 },
        { QStringLiteral("M140"), 140, 147, 240, 18 },
        { QStringLiteral("M150"), 150, 158, 250, 18 },
    };
    return table;
}

// 스프링 와셔(2호) 규격표 — 호칭 / d / 안지름 / 바깥지름 / 두께
const QVector<WasherSize> &springWasherDefaults() {
    static const QVector<WasherSize> table = {
        { QStringLiteral("M2"), 2, 2.1, 4.4, 0.5 },
        { QStringLiteral("M2.5"), 2.5, 2.6, 5.2, 0.6 },
        { QStringLiteral("M3"), 3, 3.1, 5.9, 0.7 },
        { QStringLiteral("M3.5"), 3.5, 3.6, 6.6, 0.8 },
        { QStringLiteral("M4"), 4, 4.1, 7.6, 1 },
        { QStringLiteral("M4.5"), 4.5, 4.6, 8.3, 1.2 },
        { QStringLiteral("M5"), 5, 5.1, 9.2, 1.3 },
        { QStringLiteral("M6"), 6, 6.1, 12.2, 1.5 },
        { QStringLiteral("M7"), 7, 7.1, 13.4, 1.6 },
        { QStringLiteral("M8"), 8, 8.2, 15.4, 2 },
        { QStringLiteral("M10"), 10, 10.2, 18.4, 2.5 },
        { QStringLiteral("M12"), 12, 12.2, 21.5, 3 },
        { QStringLiteral("M14"), 14, 14.2, 24.5, 3.5 },
        { QStringLiteral("M16"), 16, 16.2, 28, 4 },
        { QStringLiteral("M18"), 18, 18.2, 31, 4.6 },
        { QStringLiteral("M20"), 20, 20.2, 33.8, 5.1 },
        { QStringLiteral("M22"), 22, 22.5, 37.7, 5.6 },
        { QStringLiteral("M24"), 24, 24.5, 40.3, 5.9 },
        { QStringLiteral("M27"), 27, 27.5, 45.3, 6.8 },
        { QStringLiteral("M30"), 30, 30.5, 49.9, 7.5 },
        { QStringLiteral("M33"), 33, 33.5, 54.7, 8.2 },
        { QStringLiteral("M36"), 36, 36.5, 59.1, 9 },
        { QStringLiteral("M39"), 39, 39.5, 63.1, 9.5 },
    };
    return table;
}

// 평행키 규격표 — 호칭 / b / h / d0(없음) / c / 적용 축지름 (출처는 헤더의 KeySize 주석 참고)
const QVector<KeySize> &parallelKeyDefaults() {
    static const QVector<KeySize> table = {
        { QStringLiteral("2x2"), 2, 2, 0, 0.16, 6, 8 },
        { QStringLiteral("3x3"), 3, 3, 0, 0.16, 8, 10 },
        { QStringLiteral("4x4"), 4, 4, 0, 0.16, 10, 12 },
        { QStringLiteral("5x5"), 5, 5, 0, 0.25, 12, 17 },
        { QStringLiteral("6x6"), 6, 6, 0, 0.25, 17, 22 },
        { QStringLiteral("7x7"), 7, 7, 0, 0.25, 20, 25 },
        { QStringLiteral("8x7"), 8, 7, 0, 0.25, 22, 30 },
        { QStringLiteral("10x8"), 10, 8, 0, 0.4, 30, 38 },
        { QStringLiteral("12x8"), 12, 8, 0, 0.4, 38, 44 },
        { QStringLiteral("14x9"), 14, 9, 0, 0.4, 44, 50 },
        { QStringLiteral("15x10"), 15, 10, 0, 0.4, 50, 55 },
        { QStringLiteral("16x10"), 16, 10, 0, 0.4, 50, 58 },
        { QStringLiteral("18x11"), 18, 11, 0, 0.4, 58, 65 },
        { QStringLiteral("20x12"), 20, 12, 0, 0.6, 65, 75 },
        { QStringLiteral("22x14"), 22, 14, 0, 0.6, 75, 85 },
        { QStringLiteral("24x16"), 24, 16, 0, 0.6, 80, 90 },
        { QStringLiteral("25x14"), 25, 14, 0, 0.6, 85, 95 },
        { QStringLiteral("28x16"), 28, 16, 0, 0.6, 95, 110 },
        { QStringLiteral("32x18"), 32, 18, 0, 0.6, 110, 130 },
        { QStringLiteral("35x22"), 35, 22, 0, 1, 125, 140 },
        { QStringLiteral("36x20"), 36, 20, 0, 1, 130, 150 },
        { QStringLiteral("38x24"), 38, 24, 0, 1, 140, 160 },
        { QStringLiteral("40x22"), 40, 22, 0, 1, 150, 170 },
        { QStringLiteral("42x26"), 42, 26, 0, 1, 160, 180 },
        { QStringLiteral("45x25"), 45, 25, 0, 1, 170, 200 },
        { QStringLiteral("50x28"), 50, 28, 0, 1, 200, 230 },
        { QStringLiteral("56x32"), 56, 32, 0, 1.6, 230, 260 },
        { QStringLiteral("63x32"), 63, 32, 0, 1.6, 260, 290 },
        { QStringLiteral("70x36"), 70, 36, 0, 1.6, 290, 330 },
        { QStringLiteral("80x40"), 80, 40, 0, 2.5, 330, 380 },
        { QStringLiteral("90x45"), 90, 45, 0, 2.5, 380, 440 },
        { QStringLiteral("100x50"), 100, 50, 0, 2.5, 440, 500 },
    };
    return table;
}

// 반달키 규격표 — 호칭 / b / h / d0 / c / 적용 축지름
const QVector<KeySize> &woodruffKeyDefaults() {
    static const QVector<KeySize> table = {
        { QStringLiteral("1x4"), 1, 1.4, 4, 0.16, 0, 0 },
        { QStringLiteral("1.5x7"), 1.5, 2.6, 7, 0.16, 0, 0 },
        { QStringLiteral("2x7"), 2, 2.6, 7, 0.16, 0, 0 },
        { QStringLiteral("2x10"), 2, 3.7, 10, 0.16, 0, 0 },
        { QStringLiteral("2.5x10"), 2.5, 3.7, 10, 0.16, 7, 12 },
        { QStringLiteral("3x10"), 3, 3.7, 10, 0.16, 8, 14 },
        { QStringLiteral("3x13"), 3, 5, 13, 0.16, 9, 16 },
        { QStringLiteral("3x16"), 3, 6.5, 16, 0.16, 11, 18 },
        { QStringLiteral("4x13"), 4, 5, 13, 0.16, 11, 18 },
        { QStringLiteral("4x16"), 4, 6.5, 16, 0.25, 12, 20 },
        { QStringLiteral("4x19"), 4, 7.5, 19, 0.25, 14, 22 },
        { QStringLiteral("5x16"), 5, 6.5, 16, 0.25, 14, 22 },
        { QStringLiteral("5x19"), 5, 7.5, 19, 0.25, 15, 24 },
        { QStringLiteral("5x22"), 5, 9, 22, 0.25, 17, 26 },
        { QStringLiteral("6x22"), 6, 9, 22, 0.25, 19, 28 },
        { QStringLiteral("6x25"), 6, 10, 25, 0.25, 20, 30 },
        { QStringLiteral("6x28"), 6, 11, 28, 0.25, 22, 32 },
        { QStringLiteral("6x32"), 6, 13, 32, 0.25, 24, 34 },
        { QStringLiteral("7x22"), 7, 9, 22, 0.25, 20, 29 },
        { QStringLiteral("7x25"), 7, 10, 25, 0.25, 22, 32 },
        { QStringLiteral("7x28"), 7, 11, 28, 0.25, 24, 34 },
        { QStringLiteral("7x32"), 7, 13, 32, 0.25, 26, 37 },
        { QStringLiteral("7x38"), 7, 15, 38, 0.25, 29, 41 },
        { QStringLiteral("7x45"), 7, 16, 45, 0.25, 31, 45 },
        { QStringLiteral("8x25"), 8, 10, 25, 0.25, 24, 34 },
        { QStringLiteral("8x28"), 8, 11, 28, 0.4, 26, 37 },
        { QStringLiteral("8x32"), 8, 13, 32, 0.25, 28, 40 },
        { QStringLiteral("8x38"), 8, 15, 38, 0.25, 30, 44 },
        { QStringLiteral("10x32"), 10, 13, 32, 0.4, 31, 46 },
        { QStringLiteral("10x45"), 10, 16, 45, 0.4, 38, 54 },
        { QStringLiteral("10x55"), 10, 17, 55, 0.4, 42, 60 },
        { QStringLiteral("10x65"), 10, 19, 65, 0.4, 46, 65 },
        { QStringLiteral("12x65"), 12, 19, 65, 0.4, 50, 73 },
        { QStringLiteral("12x80"), 12, 24, 80, 0.4, 58, 82 },
    };
    return table;
}

// 평행키 표준 길이 계열(mm)
const QVector<int> &keyLengthDefaults() {
    static const QVector<int> table = {
        6, 8, 10, 12, 14, 16, 18, 20, 22, 25, 28, 32, 36, 40, 45, 50, 56,
        63, 70, 80, 90, 100, 110, 125, 140, 160, 180, 200, 220, 250, 280, 320, 360, 400
    };
    return table;
}

// ── JSON 로드 + 기본값 대체 (지연 초기화용 free function — 람다 금지 규칙 준수) ──
QVector<HexBoltSize> computeHexBoltTable() {
    QVector<HexBoltSize> loaded = loadHexBoltSizesFromJson();
    return loaded.isEmpty() ? hexBoltDefaults() : loaded;
}
QVector<int> computePreferredBoltLengths() {
    QVector<int> loaded = loadBoltLengthsFromJson();
    return loaded.isEmpty() ? preferredBoltLengthsDefaults() : loaded;
}
QVector<WrenchBoltSize> computeWrenchBoltTable() {
    QVector<WrenchBoltSize> loaded = loadWrenchBoltSizesFromJson();
    return loaded.isEmpty() ? wrenchBoltDefaults() : loaded;
}
QVector<HHBoltSize> computeHHBoltTable() {
    QVector<HHBoltSize> loaded = loadHHBoltSizesFromJson();
    return loaded.isEmpty() ? hhBoltDefaults() : loaded;
}
QVector<HBBoltSize> computeHBBoltTable() {
    QVector<HBBoltSize> loaded = loadHBBoltSizesFromJson();
    return loaded.isEmpty() ? hbBoltDefaults() : loaded;
}
QVector<HexNutSize> computeHexNutTable() {
    QVector<HexNutSize> loaded = loadHexNutSizesFromJson();
    return loaded.isEmpty() ? hexNutDefaults() : loaded;
}
QVector<WasherSize> computePlainWasherTable() {
    QVector<WasherSize> loaded = loadWasherSizesFromJson(QStringLiteral("washer/plainwasher.json"));
    return loaded.isEmpty() ? plainWasherDefaults() : loaded;
}
QVector<WasherSize> computeSpringWasherTable() {
    QVector<WasherSize> loaded = loadWasherSizesFromJson(QStringLiteral("washer/springwasher.json"));
    return loaded.isEmpty() ? springWasherDefaults() : loaded;
}
QVector<KeySize> computeParallelKeyTable() {
    QVector<KeySize> loaded = loadKeySizesFromJson(QStringLiteral("key/parallelkey.json"), false);
    return loaded.isEmpty() ? parallelKeyDefaults() : loaded;
}
QVector<KeySize> computeWoodruffKeyTable() {
    QVector<KeySize> loaded = loadKeySizesFromJson(QStringLiteral("key/woodruffkey.json"), true);
    return loaded.isEmpty() ? woodruffKeyDefaults() : loaded;
}
QVector<int> computeKeyLengths() {
    QVector<int> loaded = loadBoltLengthsFromJson(QStringLiteral("key/keylengths.json"));   // 같은 정수 배열 형식
    return loaded.isEmpty() ? keyLengthDefaults() : loaded;
}

} // namespace

// ── 공개 접근자 — 함수 호출 시점(첫 호출)에 한 번만 JSON을 읽어 캐시한다 ──
// (QCoreApplication 인스턴스가 이미 생성된 뒤에 처음 호출되므로 경로 탐색이 안전하다.
//  함수-로컬 static은 C++11부터 스레드세이프한 초기화가 보장된다.)
const QVector<HexBoltSize> &kKsB1002HexBolts() {
    static const QVector<HexBoltSize> cache = computeHexBoltTable();
    return cache;
}

const QVector<int> &kKsPreferredBoltLengths() {
    static const QVector<int> cache = computePreferredBoltLengths();
    return cache;
}

const QVector<WrenchBoltSize> &kKsWrenchBolts() {
    static const QVector<WrenchBoltSize> cache = computeWrenchBoltTable();
    return cache;
}

const QVector<HHBoltSize> &kKsHHBolts() {
    static const QVector<HHBoltSize> cache = computeHHBoltTable();
    return cache;
}

const QVector<HBBoltSize> &kKsHBBolts() {
    static const QVector<HBBoltSize> cache = computeHBBoltTable();
    return cache;
}

const QVector<HexNutSize> &kKsHexNuts() {
    static const QVector<HexNutSize> cache = computeHexNutTable();
    return cache;
}

const QVector<WasherSize> &kKsPlainWashers() {
    static const QVector<WasherSize> cache = computePlainWasherTable();
    return cache;
}

const QVector<WasherSize> &kKsSpringWashers() {
    static const QVector<WasherSize> cache = computeSpringWasherTable();
    return cache;
}

const QVector<KeySize> &kKsParallelKeys() {
    static const QVector<KeySize> cache = computeParallelKeyTable();
    return cache;
}

const QVector<KeySize> &kKsWoodruffKeys() {
    static const QVector<KeySize> cache = computeWoodruffKeyTable();
    return cache;
}

const QVector<int> &kKsKeyLengths() {
    static const QVector<int> cache = computeKeyLengths();
    return cache;
}

double hexBoltThreadLength(double d, double L) {
    double b;
    if (L <= 125.0)      b = 2.0 * d + 6.0;
    else if (L <= 200.0) b = 2.0 * d + 12.0;
    else                 b = 2.0 * d + 25.0;
    // 전조볼트(나사부가 머리 바로 아래까지 이어짐)처럼 b가 L보다 커지는 경우 보정
    return std::min(b, L);
}
