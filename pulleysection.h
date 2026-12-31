#ifndef PULLEYSECTION_H
#define PULLEYSECTION_H

#include "gearprofile.h"
#include "ksparallelkeyway.h"
#include "vpulleygroovedata.h"

#include <QList>
#include <QPainterPath>
#include <QPointF>
#include <QPolygonF>
#include <QString>
#include <QStringList>

// ─────────────────────────────────────────────────────────────────────────
// pulleysection.h — 일반 V벨트 풀리의 축 방향 전단면 계산과 그리기
//
//   로컬 좌표: x = 축 방향(풀리 폭 가운데 = 0), y = 반지름 방향(축선 = 0, 위쪽 +).
//   계산: 바깥지름 de = dp + 2k, 풀리 폭 B = (홈 수 − 1)·e + 2f, 홈 윗폭 = l0 + 2k·tan(α/2)
//   위쪽 단면에만 키홈을 둔다 (기어 단면과 같은 규칙).
//   그리는 대상은 기어와 같은 gear::IDrawingSink (도면 / 고스트 / 설정창 미리보기 공용).
// ─────────────────────────────────────────────────────────────────────────
namespace pulley {

// 본체 형식
enum class BodyMode { Auto = 0, Flat = 1, Web = 2 };   // 자동 / 평판형 / 웹형

// 보스 위치 (풀리 폭에 대한 축 방향 자리). FormI~FormV = KS B 1400 표 9 의 I~V 형
//   I: 왼쪽 돌출·오른쪽 맞춤  II: 왼쪽 15 돌출·오른쪽 들어감  III: 양쪽 맞춤  IV: 왼쪽 맞춤·오른쪽 들어감  V: 양쪽 같게 들어감
enum class HubPos { Auto = 0, Center, Offset, FormI, FormII, FormIII, FormIV, FormV };

HubPos  hubPosFromForm(const QString &form);   // "II" → FormII (모르는 이름은 Center)
QString hubFormName(HubPos p);                 // FormII → "II" (형이 아니면 빈 글자)

struct Spec {
    QString type   = QStringLiteral("A");   // 홈 형
    double  dp     = 125.0;                 // 호칭지름 (피치원)
    int     grooves = 2;                    // 홈 수
    double  bore   = 25.0;                  // 축 구멍 지름
    bool    keyway = true;                  // KS 평행키 키홈
    BodyMode body  = BodyMode::Auto;
    double  hubLen = 0.0;                   // 보스 길이 (0 = 풀리 폭)
    double  hubDia = 0.0;                   // 보스 지름
    double  webThk = 0.0;                   // 웹 두께
    double  rimInnerDia = 0.0;              // 림 안지름
    HubPos  hubPos = HubPos::Auto;          // 보스 위치 (Auto = KS 기본 형, 표에 없으면 가운데)
    double  hubOut = 0.0;                   // Offset 일 때 왼쪽 돌출 s1 (음수 = 들어감)
    bool    hubFlip = false;                // 좌우 뒤집기
};

// 단면 외형을 이루는 변 하나 (선분 또는 모서리 R 의 원호)
struct Edge {
    bool    arc = false;
    QPointF a, b;            // 시작점·끝점
    QPointF c;               // 원호 중심
    double  r = 0.0;         // 원호 반지름
    double  startDeg = 0.0;  // 원호 시작각
    double  spanDeg  = 0.0;  // 원호 벌림각 (반시계 +)
};

struct Shape {
    QList<Edge>  upperEdges, lowerEdges;    // 위·아래 단면 외형
    QPainterPath upper, lower;              // 같은 모양의 닫힌 경로 (해칭용)
    VPulleyGroove groove;                   // 쓴 홈 규격
    double alphaDeg = 0;                    // 홈 각도
    double topWidth = 0;                    // 바깥지름에서의 홈 폭
    double width = 0;                       // 풀리 폭 B
    double r0 = 0, rp = 0, re = 0, rg = 0;  // 구멍·피치·바깥·홈 바닥 반지름
    bool   web = false;                     // 웹형 (아니면 평판형)
    double hubR = 0;                        // 보스 반지름 (0 이면 따로 보이는 보스 없음)
    double rimInnerR = 0;                   // 림 안 반지름 (0 이면 파인 곳 없음)
    double hubL = 0, hubRt = 0;             // 보스(축 구멍) 왼쪽·오른쪽 끝 x
    double bodyL = 0, bodyRt = 0;           // 보스와 림을 잇는 몸통(웹 또는 평판)의 왼쪽·오른쪽 면 x
    bool   webMoved = false;                // 보스가 림 가운데를 받치지 못해 웹을 옮김
    QList<double> centers;                  // 홈 중심의 x
    KeywayDims key;
    QStringList notes;                      // 설정창 경고
    bool ok() const { return !upperEdges.isEmpty() && !lowerEdges.isEmpty(); }
    // 아래 side: −1 = 왼쪽, +1 = 오른쪽
    double hubEnd(int side) const { return side < 0 ? hubL : hubRt; }
    double bodyFace(int side) const { return side < 0 ? bodyL : bodyRt; }
    double hubProjection(int side) const { return side * hubEnd(side) - width / 2.0; }   // + 돌출, − 들어감
    bool   hubStep(int side) const;         // 그쪽에서 보스가 몸통보다 튀어나와 보이는가
    bool   rimStep(int side) const;         // 그쪽 몸통이 림 끝면보다 들어가 있는가
    double hubLength() const { return hubRt - hubL; }
    double minX() const { return qMin(-width / 2.0, hubL); }   // 단면 전체의 왼쪽·오른쪽 끝
    double maxX() const { return qMax(width / 2.0, hubRt); }
};

// 보스·웹·림 치수 자동 결정
//   KS B 1400 표 9 에 있는 크기: 보스 지름·보스 길이·림 안지름 = KS 값 (구멍이 KS 적용 축지름보다 크면 보스 지름만 추천값)
//   보스 위치 Auto → KS 기본 형(표에 없으면 가운데)으로 확정한다
//   표에 없는 크기: 추천값, 보스 길이는 입력을 그대로 둔다. 웹 두께는 KS 에 없어 언제나 추천값
Spec autoBody(const Spec &s);

// 단면 계산 (치수가 성립하지 않으면 ok() == false, 이유는 notes)
Shape buildShape(const Spec &s);

// 단면 그리기: 해칭 + 외형(선·모서리 R) + 구멍 끝선·키홈선 + 웹형 림 끝선 + 피치선 + 축 중심선
void draftSection(gear::IDrawingSink &sink, const Shape &s, const QPointF &center);

// 측면도 모양 (설정창 미리보기용, 오른쪽에서 봄): 바깥·피치·림·보스 원 + 키홈 있는 구멍
void draftSide(gear::IDrawingSink &sink, const Shape &s, const QPointF &center);

} // namespace pulley

#endif // PULLEYSECTION_H
