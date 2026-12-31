#ifndef COILSPRINGSHAPE_H
#define COILSPRINGSHAPE_H

#include "gearprofile.h"
#include "mydimension.h"

#include <QList>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <QVector>

// ─────────────────────────────────────────────────────────────────────────
// coilspringshape.h — 압축 코일 스프링의 계산과 도형 (화면·도면과 무관한 순수 계산)
//
//   표시 방법은 KS B 0005: 무하중 상태로 그리고, 나선은 직선으로 나타내며,
//   간략도는 재료의 중심선만 굵은 실선, 일부 생략은 선 지름의 중심선을 가는 일점 쇄선으로 그린다.
//
//   로컬 좌표: x = 축에서의 거리, z = 아래 끝면에서의 높이
// ─────────────────────────────────────────────────────────────────────────
namespace spring {

struct Material {
    QString name;               // 요목표에 적는 기호
    QString note;               // 목록에서 보여 주는 설명
    double  g = 0.0;            // 가로탄성계수 [N/mm²], 0 = 직접 입력
};
// 재료 목록. 마지막은 "직접 입력"
//   스프링강 78500 은 KS B 0005 의 보기로 확인했다. 스테인리스 값은 KS B 2400 원문과 대조가 필요하다.
const QVector<Material> &materials();

struct Spec {
    enum Base  { Outer = 0, Mean, Inner };                  // 코일 지름을 재는 자리
    enum End   { ClosedGround = 0, ClosedPlain, OpenGround, OpenPlain };
    enum View  { External = 0, Section, Simple };
    enum Pick  { Bottom = 0, Middle, Top };

    int    material = 0;
    double g        = 78500.0;
    double d        = 4.0;      // 선 지름
    int    base     = Outer;
    double coilDia  = 30.0;     // base 로 잰 코일 지름
    double active   = 9.5;      // 유효 감김수
    double seat     = 1.0;      // 자리 감김수 (한쪽)
    double freeLen  = 80.0;     // 자유 길이
    int    end      = ClosedGround;
    bool   leftHand = false;
    double len1     = 70.0;     // 지정 길이 (0 = 없음)
    double len2     = 55.0;     // 최대 압축 길이 (0 = 없음)

    int    view       = External;
    bool   horizontal = false;  // 축을 가로로 (아래 끝면이 왼쪽)
    int    pick       = Bottom; // 클릭하는 점
    bool   center     = true;   // 축 중심선
    bool   shorten    = false;  // 가운데 일부 생략
    bool   dims       = true;
    bool   table      = true;   // 요목표
};

// 어떤 길이까지 눌렀을 때의 하중과 응력
struct Load {
    double length = 0.0, force = 0.0, stress = 0.0;
};

struct Result {
    double mean = 0.0, outer = 0.0, inner = 0.0;
    double turns  = 0.0;        // 총 감김수
    double pitch  = 0.0;        // 유효 부분의 피치
    double solid  = 0.0;        // 밀착 길이 = (총 감김수 - 1)d + 양 끝 두께
    double index  = 0.0;        // 스프링 지수 D/d
    double wahl   = 0.0;        // 응력 수정 계수
    double rate   = 0.0;        // 스프링 상수 G d⁴ / (8 D³ Na)
    double tip    = 0.0;        // 끝 두께 (연삭 d/4, 무연삭 d)
    bool   ground = false, closed = false;
    bool   ok     = false;      // 그릴 수 있는 값인지
    Load at(const Spec &s, double length) const;
};
Result calculate(const Spec &s);
// 설정창에 보여 줄 안내. 첫 줄이 가장 중요하다 (그릴 수 없으면 그 까닭 한 줄)
QStringList warnings(const Spec &s, const Result &r);
// 밀착 길이와 자유 길이 사이에 있어 요목표에 적을 수 있는 길이인지
bool usableLength(const Spec &s, const Result &r, double length);

// 가운데 생략이 실제로 되는지 (유효 감김수 5 이상, 간략도 제외)
bool isShortened(const Spec &s);

// 로컬 좌표 → 클릭한 점을 원점으로 하는 도면 좌표
QPointF toDrawing(const Spec &s, double x, double z);
QRectF bodyRect(const Spec &s, const Result &r);            // 스프링 몸체
QRectF tableRect(const Spec &s, const Result &r, double unit);
QRectF bounds(const Spec &s, const Result &r, double unit); // 치수·요목표까지

// 요목표 한 줄: 항목, 단위, 값
QVector<QStringList> tableRows(const Spec &s, const Result &r);

void draft(gear::IDrawingSink &sink, const Spec &s, const Result &r, double unit);
void draftTable(gear::IDrawingSink &sink, const Spec &s, const Result &r, double unit);
QList<MyDimension> dimensions(const Spec &s, const Result &r, const QPointF &origin, double unit);

} // namespace spring

#endif // COILSPRINGSHAPE_H
