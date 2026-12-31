#ifndef STEELSECTIONSHAPE_H
#define STEELSECTIONSHAPE_H

#include "gearprofile.h"
#include "mydimension.h"
#include "steelsectiondata.h"

#include <QList>
#include <QPainterPath>
#include <QPointF>
#include <QRectF>
#include <QVector>

// ─────────────────────────────────────────────────────────────────────────
// steelsectionshape.h — 형강 도형 계산 (화면·도면과 무관한 순수 계산)
//
//   단면 로컬 좌표: 원점 = 외곽 사각형의 가운데, x 오른쪽 +, y 위쪽 +
//     ㄷ형강은 웨브가 왼쪽, ㄱ형강은 모서리가 왼쪽 아래 (돌리거나 뒤집기 전)
//   t2 는 KS 그림대로 I형강은 플랜지 끝에서 (B-t1)/4, 경사 ㄷ형강은 (B-t1)/2 자리의 두께다.
//
//   그림 배치 (제3각법): 단면도 | 정면도(단면을 오른쪽에서 봄), 평면도(위에서 봄)는 정면도의 위
// ─────────────────────────────────────────────────────────────────────────
namespace steel {

// 도면에 놓는 모양
struct Options {
    enum Fill { Hatch = 0, OutlineOnly, Solid };
    // 클릭하는 점: 처음 그리는 그림(단면도 → 정면도 → 평면도)의 어느 자리인지
    enum Pick { Center = 0, Centroid, TopLeft, TopCenter, TopRight, MiddleLeft, MiddleRight,
                BottomLeft, BottomCenter, BottomRight };

    double length  = 6000.0;        // 부재 길이 [mm]
    int    quarter = 0;             // 90° 회전 수 (반시계)
    bool   mirror  = false;         // 좌우 뒤집기 (돌리기 전에)
    int    fill    = Hatch;
    int    pick    = Center;
    bool   section = true;          // 단면도
    bool   front   = true;          // 정면도
    bool   plan    = true;          // 평면도
    bool   hidden  = true;          // 숨은선
    bool   shorten = true;          // 중간 생략 (파단선)
    bool   dims    = true;          // 치수
    bool   name    = true;          // 규격 이름
};

struct Corner {
    QPointF p;
    double  r = 0.0;                // 모서리 R (0 = 뾰족함)
};

// 외곽선 한 조각 (선분 또는 원호)
struct Edge {
    QPointF a, b;
    bool    arc = false;
    QPointF c;
    double  r = 0.0;
    double  startDeg = 0.0, spanDeg = 0.0;   // 반시계 +
};

// 단면 꼭짓점 (반시계). 돌리기·뒤집기를 적용한 것
QVector<Corner> corners(const Size &s, const Options &o);
// 모서리를 둥글린 외곽선. 접선이 변보다 길어 성립하지 않으면 빈 목록
QVector<Edge> outline(const QVector<Corner> &c);
QPainterPath outlinePath(const QVector<Edge> &edges);
// 단면의 도심 (KS 표의 값, 돌리기·뒤집기 적용)
QPointF centroid(const Size &s, const Options &o);

// 길이 방향 그림의 선. pos = 단면 좌표 (정면도는 y, 평면도는 x)
struct ViewLine {
    double pos = 0.0;
    bool   visible = true;
};
enum class ViewFrom { Right, Top };
QVector<ViewLine> viewLines(const QVector<Corner> &c, ViewFrom from);

// 그림 자리. 좌표는 클릭한 점 기준 (클릭한 점 = 원점)
struct Layout {
    QPointF section;                // 단면도 가운데
    QRectF  sectionRect, frontRect, planRect;   // 그리지 않는 그림은 빈 사각형
    QPointF centroid;               // 단면도의 도심 (단면도를 그릴 때)
    bool    broken = false;         // 중간을 줄였는지
    double  breakGap = 0.0;         // 파단선 사이 틈
    QRectF  bounds() const;
};
// unit = 도면 축척 (치수 간격·글자 크기의 단위)
Layout layoutOf(const Size &s, const Options &o, double unit);

// 숨은선은 LineKind::Phantom 으로 내보낸다 (받는 쪽이 숨은선 레이어·점선으로 바꾼다)
void draft(gear::IDrawingSink &sink, const Size &s, const Options &o, double unit);
QList<MyDimension> dimensions(const Size &s, const Options &o, const QPointF &origin, double unit);

} // namespace steel

#endif // STEELSECTIONSHAPE_H
