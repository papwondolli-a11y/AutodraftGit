#ifndef GEARPROFILE_H
#define GEARPROFILE_H

#include "gearcalc.h"

#include <QPainterPath>
#include <QPointF>
#include <QPolygonF>
#include <QString>
#include <QStringList>
#include <QVector>

// ─────────────────────────────────────────────────────────────────────────
// gearprofile.h — 평행축 기어 정면(축직각) 치형 좌표 + 도면 출력 공통 로직
//
// 좌표는 mm, Y 위쪽 +. 그리는 대상은 IDrawingSink 로 추상화되어 있어서
//   · 설정창 미리보기(GearPainterSink, QPainter)
//   · 실제 도면 배치(GearItemSink, LineItem/CircleItem/PolylineItem/TextItem)
//   · 고스트 미리보기(GearPathSink, QPainterPath)
// 가 같은 draftGear()/draftDataTable() 코드를 공유한다.
// ─────────────────────────────────────────────────────────────────────────
namespace gear {

// 첫 이의 중심선이 +X 방향(rotation=0)인 닫힌 치형 폴리라인 (원점 중심)
// 해석식 인벌류트 + 기초원 아래 반경선 + 이뿌리 원호 (필렛 생략)
QPolygonF toothOutline(const PairResult &r, const GearGeom &g,
                       double rotationRad = 0.0, int ptsPerFlank = 16);

// 피니언 회전각 phi1 일 때 기어2 가 맞물리는 회전각 (기어2 는 +X 쪽에 놓임)
double matingRotation(const GearGeom &g1, const GearGeom &g2, double phi1);

enum class LineKind { Outline, Thin, Center, Phantom };   // Phantom = 가는 2점 쇄선 (헬리컬 잇줄 방향)

// 측면도(투상도 좌·우측면)의 이 모양 표시 방식
enum class SideTeeth { None = 0, Full = 1, Partial = 2 };
constexpr int kPartialTeeth = 4;   // 일부 표시 때 그리는 이 수 (기본값)

// 이 하나 + 다음 이까지의 이뿌리 원호 (x = 반지름, y = 각[rad], 이 중심선 = 0, 각이 커지는 순서).
//   측면도가 이 목록을 잇수만큼 돌려 이 모양을 그린다.
QPolygonF singleToothPolar(const PairResult &r, const GearGeom &g, int ptsPerFlank = 12);

class IDrawingSink {
public:
    virtual ~IDrawingSink() {}
    virtual void line(const QPointF &a, const QPointF &b, LineKind k) = 0;
    virtual void circle(const QPointF &c, double r, LineKind k) = 0;
    virtual void polyline(const QPolygonF &pts, bool closed, LineKind k) = 0;
    virtual void text(const QPointF &pos, const QString &s, double height) = 0;
    // 원호 (각도 = 도, 반시계 +) — 기본: 짧은 선분으로 나눠 그린다 (미리보기용). 도면 출력기는 ArcItem 으로 만든다
    virtual void arc(const QPointF &c, double r, double startDeg, double spanDeg, LineKind k);
    // 칸 가운데 정렬 글자 (기본: 글자 폭 어림)
    virtual void textCentered(const QPointF &center, const QString &s, double height)
    {
        text(center - QPointF(height * 0.45 * s.size(), height * 0.35), s, height);
    }
    // 단면 해칭 (기본: 그리지 않음)
    virtual void hatch(const QPainterPath &path) { Q_UNUSED(path); }
};

struct DraftOptions {
    QPointF center{0.0, 0.0};
    double  boreDia   = 0.0;    // 0 이면 생략
    bool    fullTeeth = false;  // false: KS 약도법(원), true: 전체 치형
    double  rotation  = 0.0;    // fullTeeth 일 때 회전 [rad]
    double  textH     = 3.5;    // 이름 글자 높이 (0 이면 이름 생략)
};

void draftGear(IDrawingSink &sink, const PairResult &r, const GearGeom &g,
               const QString &name, const DraftOptions &o);

QVector<QStringList> dataTableRows(const PairSpec &s, const PairResult &r, bool forPinion);
double dataTableWidth(double textH);
// 요목표 — topLeft 에서 오른쪽·아래(Y−)로 그린다
void draftDataTable(IDrawingSink &sink, const PairSpec &s, const PairResult &r,
                    bool forPinion, const QPointF &topLeft, double textH);

} // namespace gear

#endif // GEARPROFILE_H
