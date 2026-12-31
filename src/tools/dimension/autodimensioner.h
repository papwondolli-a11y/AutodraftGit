#ifndef AUTODIMENSIONER_H
#define AUTODIMENSIONER_H

#include "mydimension.h"

#include <QLineF>
#include <QList>
#include <QPainterPath>
#include <QPointF>
#include <QRectF>
#include <QString>

class QGraphicsItem;
class LayerManager;

// ─────────────────────────────────────────────────────────────────────────
// AutoDimensioner — 영역 안 객체에 부분별 치수를 자동으로 만든다 (스마트 치수의 영역 지정)
//
//   대상: 실선(중심선·가상선 등 점선 계열 제외) 선·폴리선 구간·원·호
//   1) 위치 치수: 형상의 특징 좌표(꼭짓점, 원 중심, 반원 이상 호의 중심)를 연속 치수 + 전체 치수로 쌓는다.
//      놓는 쪽은 치수 스타일의 "치수선 자동 생성"(상·하 = 가로 치수, 좌·우 = 세로 치수, 기본 상·우).
//      step 은 부호 있는 값: + = 위/오른쪽으로, − = 아래/왼쪽으로 쌓는다.
//      FILLET 호와 맞닿은 선 끝(접점)은 그 선이 일정한 방향(수평선 → Y, 수직선 → X)으로만 쓴다.
//      중심선(점선 계열 수평·수직선)에 대칭이면 대칭 쌍을 지름 치수로 쌓는다 (해칭 단면이면 Ø).
//      한쪽에만 있는 값: 아래쪽만 → 거울점까지 Ø, 위쪽만(키홈 바닥 등) → 아래쪽 작은 값과 이어서 (구멍 + t2).
//      중심선의 위치(중심선 사이 거리)는 항상 넣고, 중심선 길이와 단면 절단선 기호(sectline:/boolcut:)는 쓰지 않는다.
//      대칭 치수는 바깥 외형(가장 큰 폭)·중심선 사이·구멍(축 쪽이 비고 바깥이 해칭인 원통)만 넣고,
//      Ø 는 그 구멍에만 붙인다. 모따기(짧은 경사선)로 생긴 단차 위치는 쓰지 않는다.
//      반쪽 보기(대칭축 중심선이 형상 가장자리에 있음)면 그 방향은 반치수(축 거리 × 2)로 외형·중심선 값만 넣는다.
//      평행한 중심선이 2개 이상이면 중심선 사이 연속 치수를 맨 안쪽 단에 넣고, 전체·나머지 치수는 그 바깥에.
//      중심선 = 일점쇄선 계열만. 숨은선(파선)·가상선은 아예 쓰지 않는다.
//      구멍 객체(HoleItem)의 중심도 위치 특징점으로 쓴다. 구멍은 중심선만: 중심선 양쪽 가까이(형상 폭 20% 이내)
//      같은 거리로 짝지은 선(구멍 벽·자리파기)은 위치 치수에서 뺀다.
//      떠 있는 선(다른 선 끝과 맞닿지 않은 선: 이뿌리선·잇줄선 등)의 끝점은 쓰지 않는다.
//   2) 원: 같은 지름끼리 묶어 하나만 "n-Ø" 로 (오른쪽 위 원에 45° 방향)
//   3) 호: 같은 반지름끼리 묶어 하나만 "n-R" 로 (호 가운데 방향)
// ─────────────────────────────────────────────────────────────────────────
class AutoDimensioner {
public:
    struct Result {
        QList<MyDimension> dims;
        int chainX = 0, chainY = 0, diameters = 0, radii = 0;
        int shapes = 0;                // 분석한 도형 수
    };

    static Result build(const QList<QGraphicsItem *> &items, const DimensionStyle &style,
                        LayerManager *layers);

private:
    struct Feature {
        QPointF p;
        bool useX = true, useY = true;
        bool center = false;     // 중심선·구멍(원) 중심 — 대칭 치수에서 항상 남김
        bool hole = false;       // 원·구멍 객체의 중심 (중심선만 있는 값과 구분)
    };
    struct Round {
        QPointF c;
        double r = 0.0;
        double midDeg = 45.0;     // 치수선 방향
        bool full = true;         // 원(지름) / 호(반지름)
        bool posCenter = false;   // 중심 위치도 치수 (원, 반원 이상 호)
    };

    static bool isSolid(const QGraphicsItem *item, LayerManager *layers);
    static bool isCenterLine(const QGraphicsItem *item, LayerManager *layers);
    static void addSegment(const QPointF &a, const QPointF &b, QList<QLineF> &segs);
    static QList<double> uniqueSorted(QList<double> v, double tol);
    static void chain(const QList<Feature> &feats, bool alongX, double baseLine, double step,
                      Result &res, bool overall = true);
    static bool symmetric(const QList<Feature> &feats, bool alongX, double axis, double baseLine,
                          double step, const QList<QPainterPath> &hatches, const QList<QLineF> &segs,
                          Result &res);
    static bool halfView(const QList<Feature> &feats, const QList<QLineF> &axes, const QRectF &box,
                         const QList<QLineF> &segs, bool alongX, double baseLine, double step, Result &res);
    // 바깥 외형 면인가: coord 위치의 (치수 방향에 수직인) 선 중 하나라도
    //   바깥쪽(dirSign 방향)으로 다른 선에 가리지 않으면 true (예: 받침대 위 하우징 옆면)
    static bool outerFace(const QList<QLineF> &segs, bool alongX, double coord, int dirSign);
    static void rounds(const QList<Round> &list, double step, Result &res);
};

#endif // AUTODIMENSIONER_H
