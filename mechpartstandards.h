#ifndef MECHPARTSTANDARDS_H
#define MECHPARTSTANDARDS_H

#include <QString>
#include <QVector>
#include <cmath>

// ─────────────────────────────────────────────────────────────────────────
// MechPartStandards — 기계부품(볼트/너트/와셔 등) 표준 규격 데이터
//
// 현재는 KS B 1002(육각볼트) 계열만 채워져 있다. "기계부품" 탭의 너트/와셔 등
// 다른 항목을 추가할 때도 동일한 호칭경(d) 목록을 공유해서 쓸 수 있도록
// 이 파일에 데이터를 모아둔다.
//
// 아래 5개 규격표(kKsB1002HexBolts 등)는 모두 "함수 호출" 형태다(예전엔
// extern const QVector<...>로 컴파일 시점에 고정된 전역 상수였음). 지금은
// Data/mechparts/bolt/*.json(mechpartsjsonloader.h)에서 재컴파일 없이 값을 읽어오고,
// 파일이 없거나 손상됐으면 이 파일에 남아있는 하드코딩 기본값으로 대체한다.
// 함수 호출 시점(다이얼로그 생성 등, main() 진입 이후)까지 로딩을 미루는 게
// 중요하다 — QCoreApplication::applicationDirPath()는 앱 인스턴스가 생성된
// 뒤에만 유효해서, 전역 변수 정적 초기화 시점에 즉시 읽으면 경로 탐색이 깨진다.
// ─────────────────────────────────────────────────────────────────────────

// 육각볼트 한 호칭경(예: M10)에 대응하는 규격 치수
// s/k/chamferD/filletConst 값은 Lisp\BOLTNUT.LSP 의 C:BOLT "A"(Hex.Bolt) 옵션에
// 내장된 규격표(an2,h,b,d,k) 값을 그대로 옮긴 것 — 도면 형상(모따기/필렛)이
// 이 수치들을 기준으로 계산되므로, 다른 출처의 표(예: 카탈로그 이미지)와 값이
// 살짝 달라도 이 표를 우선한다(형상 비례가 깨지지 않도록).
struct HexBoltSize {
    QString label;       // 호칭경 표기, 예: "M10"
    double  d;           // 호칭경(나사 바깥지름, mm) — Lisp an2
    double  pitch;       // 나사 피치(mm, 보통나사 기준)
    double  s;           // 머리 대변거리(across flats, mm) — Lisp b
    double  k;           // 머리 높이(mm) — Lisp h
    double  chamferD;    // 머리 상단 모따기 후 남는 원 지름(mm) — Lisp d
    double  filletConst; // 나사 끝단 모따기/필렛 계산에 쓰이는 상수(mm) — Lisp k

    // 머리 대각거리(across corners, mm) — 대변거리로부터 정육각형 기하로 계산
    double e() const { return s / 0.8660254037844387; } // s / cos(30°)
};

// KS B 1002 육각볼트 M6~M30 규격 목록 (실무에서 흔히 쓰는 사이즈 위주)
// — Data/mechparts/bolt/hexbolt.json에서 로드, 없으면 내장 기본값 사용
const QVector<HexBoltSize> &kKsB1002HexBolts();

// KS 표준 호칭길이(L) 계열, mm (일반 목적용 우선 길이 계열)
// — Data/mechparts/bolt/boltlengths.json에서 로드, 없으면 내장 기본값 사용
const QVector<int> &kKsPreferredBoltLengths();

// 나사부 길이(b) 계산 — KS B 1002 / ISO 4014 공통 공식
//   L<=125 : b = 2d+6
//   125<L<=200 : b = 2d+12
//   L>200 : b = 2d+25
// (전조볼트처럼 L 전체가 나사부인 경우를 대비해 결과가 L을 넘지 않도록 보정)
double hexBoltThreadLength(double d, double L);

// 렌치볼트(육각구멍붙이볼트, 소켓헤드캡스크류) 한 호칭경(예: M10)에 대응하는 규격 치수
// Lisp\wbolt.lsp 의 (defun c:wbolt ...) 에 내장된 규격표(an2,d,h,e,b,m,ph,k,t1,r1) 값을
// 그대로 옮긴 것 — k(나사 끝단 모따기용, 표에서만 정의되고 실제로는 쓰이지 않음)와
// t1(마찬가지로 lsp 안에서 미사용) 두 컬럼은 이식하지 않았다.
struct WrenchBoltSize {
    QString label;      // 호칭경 표기, 예: "M10"
    double  d;           // 호칭경(나사 바깥지름, mm) — Lisp an2
    double  pitch;        // 나사 피치(mm, 보통나사 기준) — Lisp ph
    double  headD;         // 머리(원통) 바깥지름(mm) — Lisp d
    double  headH;          // 머리 높이(mm) — Lisp h
    double  chamferE;        // 머리 상단/소켓 입구 모따기 계산 상수(mm) — Lisp e
    double  socketWidth;      // 육각 소켓 대변거리(mm) — Lisp b
    double  socketDepth;       // 육각 소켓 깊이(mm) — Lisp m
    double  filletR;            // 머리/몸통 경계 필렛 반지름(mm) — Lisp r1
};

// KS(=ISO 4762) 렌치볼트(육각구멍붙이볼트) M3~M52 규격 목록 — Lisp\wbolt.lsp 표 그대로
// — Data/mechparts/bolt/wrenchbolt.json에서 로드, 없으면 내장 기본값 사용
const QVector<WrenchBoltSize> &kKsWrenchBolts();

// 접시머리렌치볼트(육각구멍붙이 접시머리볼트, 플랫헤드 소켓캡스크류) 한 호칭경(예: M10)에
// 대응하는 규격 치수. Lisp\hhbolt.lsp 의 (defun c:hhbolt ...) 에 내장된 규격표
// (an2,ph,k,a,h,m,c,g,sl) 값을 그대로 옮긴 것 — sl(나사부길이) 컬럼은 표에 있지만 lsp
// 안에서 실제로 쓰이지 않던 값이라(전체 길이를 항상 전나사로 그림) 이식하지 않았다.
// 대신 HHBoltTool은 BoltTool/WrenchBoltTool과 동일하게 hexBoltThreadLength()로 나사부
// 길이를 계산해 전나사/부분나사를 선택할 수 있게 새로 지원한다.
struct HHBoltSize {
    QString label;       // 호칭경 표기, 예: "M10"
    double  d;            // 호칭경(나사 바깥지름, mm) — Lisp an2
    double  pitch;         // 나사 피치(mm, 보통나사 기준) — Lisp ph
    double  tipChamferK;    // 나사 끝단 모따기 높이(mm) — Lisp k
    double  headD;            // 머리(접시머리) 지름(mm) — Lisp a
    double  headH;             // 머리 높이(원추 깊이, mm) — Lisp h
    double  socketDepth;        // 육각 소켓 깊이(mm) — Lisp m
    double  cornerH;              // 머리 상단 모서리 높이(및 소켓 바닥 처짐량, mm) — Lisp c
    double  socketWidth;           // 육각 소켓 대변거리(mm) — Lisp g
};

// hhbolt.lsp 표에 정의된 M3~M16 규격 목록 (그 외 호칭경은 원본 lsp에도 없음)
// — Data/mechparts/bolt/hhbolt.json에서 로드, 없으면 내장 기본값 사용
const QVector<HHBoltSize> &kKsHHBolts();

// 둥근머리렌치볼트(육각구멍붙이 둥근머리볼트, 버튼헤드 소켓캡스크류) 한 호칭경(예: M10)에
// 대응하는 규격 치수. Lisp\hb.lsp 의 (defun c:hb ...) 에 내장된 규격표
// (an2,ph,k,a,h,h1,g,h2) 값을 그대로 옮긴 것.
// hb.lsp 는 hhbolt.lsp 와 달리 나사부 길이(b) 표가 아예 없고, 대신 머리 바로 아래
// 무나사부 목 길이(h2)가 규격표에 고정값으로 정의돼 있어 항상 그 길이만큼만 골지름선을
// 그린다(다른 볼트류의 "전나사/부분나사" 토글과 달리 이 볼트는 애초에 토글 개념이 없다 —
// HBBoltTool에도 전나사 옵션을 넣지 않았다).
struct HBBoltSize {
    QString label;       // 호칭경 표기, 예: "M10"
    double  d;            // 호칭경(나사 바깥지름, mm) — Lisp an2
    double  pitch;         // 나사 피치(mm, 보통나사 기준) — Lisp ph
    double  tipChamferK;    // 나사 끝단 모따기 높이(mm) — Lisp k
    double  headD;            // 머리(둥근머리) 지름(mm) — Lisp a
    double  headH;             // 머리 높이(mm) — Lisp h
    double  socketDepth;        // 육각 소켓 깊이(mm) — Lisp h1
    double  socketWidth;         // 육각 소켓 대변거리(mm) — Lisp g
    double  neckLen;              // 머리 바로 아래 무나사부 목 길이(mm) — Lisp h2
};

// hb.lsp 표에 정의된 M3~M16 규격 목록 (그 외 호칭경은 원본 lsp에도 없음)
// — Data/mechparts/bolt/hbbolt.json에서 로드, 없으면 내장 기본값 사용
const QVector<HBBoltSize> &kKsHBBolts();

// 육각너트 종류 — 치수는 같고 모따기만 다르다
enum class HexNutType {
    Type1,   // 1종: 윗면만 모따기 (hnut.lsp)
    Type2    // 2종: 양면 모따기 (hnut2.lsp)
};

// 육각너트 한 호칭경에 대응하는 규격 치수. hnut.lsp / hnut2.lsp 에 내장된 규격표(두 파일이 같음)를
// 옮긴 것으로, 옛 KS/JIS 계열이다(M10 대변 17 등). 원본과 다르게 한 값:
//   M3.5 호칭경 3 → 3.5, M42 높이 32 → 34 (JIS B 1181 부속서 값),
//   M22 대변 32 → 34 (육각볼트 표와 같게 맞춤),
//   피치 = 육각볼트 표와 같은 보통나사 값 (원본은 M3·M4·M5 가 옛 피치, M39 와 M45 이상 대부분은 0 이었다.
//   M72 이상은 보통나사가 없어 피치 6)
struct HexNutSize {
    QString label;          // 호칭경 표기, 예: "M10"
    double  d = 0;          // 호칭경 = 암나사 골지름(mm) — Lisp an2
    double  pitch = 0;      // 나사 피치(mm) — Lisp ph
    double  s = 0;          // 대변거리(mm) — Lisp b
    double  m = 0;          // 너트 높이(mm) — Lisp h
    double  chamferD = 0;   // 모따기 후 남는 원 지름(mm) — Lisp d

    double e() const { return s / 0.8660254037844387; }        // 대각거리 — Lisp dg
    double minorD() const { return d - 1.082532 * pitch; }     // 암나사 안지름 — Lisp gd
};

// 육각너트 M2~M130 규격 목록 — Data/mechparts/nut/hexnut.json에서 로드, 없으면 내장 기본값 사용
const QVector<HexNutSize> &kKsHexNuts();

// 와셔 종류
enum class WasherType {
    Plain,   // 평와셔
    Spring   // 스프링 와셔 (2호 일반용)
};

// 와셔 한 호칭에 대응하는 규격 치수 (평와셔·스프링 와셔 공통)
//   평와셔     : M6 이상 = KS B 1326 보통 와셔, M5 이하(이 표에 없음) = JIS B 1256 보통형 A급(= ISO 7089)
//   스프링 와셔: KS B 1324 2호 (= JIS B 1251 2호)
// psps.lsp 의 표와는 평와셔 M6 이상, 스프링 와셔 M3 외 전부가 같다.
struct WasherSize {
    QString label;        // 호칭 표기, 예: "M10"
    double  d = 0;        // 나사 호칭경(mm)
    double  holeD = 0;    // 안지름(mm) — Lisp nd / lt
    double  outerD = 0;   // 바깥지름(mm) — Lisp do / lf
    double  t = 0;        // 두께(mm) — Lisp dt / tn (스프링 와셔는 조인 상태 = 자유 높이의 약 1/2)
};

// Data/mechparts/washer/plainwasher.json, springwasher.json 에서 로드, 없으면 내장 기본값 사용
const QVector<WasherSize> &kKsPlainWashers();
const QVector<WasherSize> &kKsSpringWashers();

// 키 종류 (값은 도구 기본값에 저장되므로 순서를 바꾸지 않는다)
enum class KeyType {
    BothRound  = 0,   // 평행키 양쪽 둥근형
    BothSquare = 1,   // 평행키 양쪽 네모형
    OneRound   = 2,   // 평행키 한쪽 둥근형 (배치 방향의 끝이 둥글다)
    Woodruff   = 3    // 반달키 (둥근 바닥)
};

// 키를 보는 방향
enum class KeyView {
    Top,     // 윗면 (b x L)
    Front    // 옆면 (h x L)
};

// 키 한 호칭에 대응하는 규격 치수 (평행키·반달키 공통)
//   b, h, d0, c : JIS B 1301. c 는 규격 범위의 작은 값
//   적용 축지름 : KEY.DAT / KE3.DAT. 없으면 0
struct KeySize {
    QString label;          // 호칭 표기: 평행키 "10x8"(b x h), 반달키 "6x22"(b x d0)
    double  b = 0;          // 폭(mm)
    double  h = 0;          // 높이(mm)
    double  d0 = 0;         // 반달키 지름(mm), 평행키는 0
    double  c = 0;          // 모서리 모따기(mm)
    double  shaftMin = 0;   // 적용 축지름(mm) 초과
    double  shaftMax = 0;   // 적용 축지름(mm) 이하

    // 반달키 윗면 길이 = 지름 d0 인 원을 높이 h 에서 자른 현
    double chordLength() const { return 2.0 * std::sqrt(h * (d0 - h)); }
};

// Data/mechparts/key/parallelkey.json, woodruffkey.json, keylengths.json 에서 로드, 없으면 내장 기본값 사용
const QVector<KeySize> &kKsParallelKeys();
const QVector<KeySize> &kKsWoodruffKeys();
const QVector<int>     &kKsKeyLengths();     // 평행키 표준 길이 계열

#endif // MECHPARTSTANDARDS_H
