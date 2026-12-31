#ifndef OUTLINEKEEP_H
#define OUTLINEKEEP_H

#include "extrudefeature.h"
#include "projectionview.h"
#include "revolveprofile.h"

#include <QJsonArray>
#include <QList>
#include <QPainterPath>
#include <QSet>
#include <QString>

class CadItem;
class MyGraphicsScene;
class QGraphicsItem;
class IAppContext;

// ─────────────────────────────────────────────────────────────────────────────
// OutlineKeep — 파내기의 "고른 윤곽 안쪽만 남기기" (2026-12-27)
//
//   회전체 측면도에 그린 윤곽(예: Ø70 원 + R7.5 원 4개)의 바깥 테두리 K 로 회전체를 축 방향으로 도려낸다:
//     남는 모양 = 회전체 중 K 안쪽 (축 방향 x0 ~ x1 구간만, 관통이면 전체 길이)
//   돌출부(귀)를 단면에 넣어 통째로 돌린 뒤 이것으로 깎으면 "길이 10 + 30° 경사" 같은 축 방향 모양이 그대로 남는다.
//
//   기록 = 회전체 측면도 파내기(MechExtrude, Cut)에 props 를 더한 것:
//     KeepInside = true, Through, Region = K(도면 좌표), KeepSketch = 숨길 스케치 선들의 (종류, 경계 사각) 목록
//   한 점이 재료인가 = 원래 회전체 단면 안 && (그 x 가 어떤 K 의 구간 안이면 그 K 안쪽) — 아래 계산은 모두 이 한 규칙으로 판정
// ─────────────────────────────────────────────────────────────────────────────
class OutlineKeep {
public:
    // ── 판에 합친 회전체 (2026-12-27) ──
    //   판의 측면도에서도 윤곽을 남길 수 있고, 깎인 모양이 판의 투상도에도 나온다.
    // 모서리 한 점의 상태를 판(하우징) 재료로 고치는 창구 — PartPlacement 가 구현
    class Probe {
    public:
        virtual ~Probe() {}
        // (x, yz) = 회전체 로컬 점, inner = 속 구멍 모서리(판도 뚫으므로 묻히지 않음), st = 회전체만 본 상태
        //   상태: 0 = 없음, 1 = 숨은선, 2 = 실선
        virtual int adjust(double x, const QPointF &yz, bool inner, int st) const = 0;
    };
    // 회전체 host 의 측면도들 — 자기 측면도 + 합친 판의 좌·우측면도
    static QList<ProjectionView::SideViewInfo> sideViews(MyGraphicsScene *scene, const QString &host);
    // 합친 판의 투상도에 그릴 회전체 host 의 선. base = 축 위 로컬 x = 0 의 뷰 자리, mirrored = 뷰 가로로 뒤집힌 배치.
    //   kind = Left·Right(회전체에서 본 쪽)·Top. 윤곽 기록이 없으면 false
    static bool mergedView(MyGraphicsScene *scene, const QString &host, int kind, const QPointF &base, bool mirrored,
                           const Probe &probe, bool showHidden, ProjDrawing &d);

    // ── 스케치 ──
    // 고른 선들의 합친 바깥 테두리 (겹친 선을 트림하지 않아도 됨, 안쪽 고리는 버림). 없으면 빈 경로.
    //   투상도 선(Ø79 외형 원 등)은 빼되, picked(하나씩 클릭해 고른 것)에 든 투상 선은 윤곽으로 씀 (2026-12-27)
    static QPainterPath outline(const QList<CadItem *> &items, const QSet<CadItem *> &picked = QSet<CadItem *>());
    // 숨길 스케치 선 목록 (KeepSketch) ↔ 도면 객체 찾기
    static QString sketchJson(const QList<CadItem *> &items);
    // 이 회전체의 윤곽 기록들이 숨길 객체: 윤곽 스케치 + (정면 단면이 깎이면) 원래 단면 선·해칭.
    //   section = 그중 정면 단면 쪽 (숨겨도 단면의 경계로는 계속 써야 하므로 따로 알려 줌)
    static void hiddenItems(MyGraphicsScene *scene, QSet<QGraphicsItem *> &sketch, QSet<QGraphicsItem *> &section);
    // 측면도가 옮겨졌으면 숨긴 스케치를 같은 만큼 옮기고 기록도 고침 (실행 취소 가능)
    static void syncSketch(IAppContext *ctx, MyGraphicsScene *scene);
    // 정면 단면이 깎인 회전체의 정면 선(뷰 태그)을 통째로 옮길 때 함께 옮길 숨긴 원래 단면
    static QSet<QGraphicsItem *> sectionMovedWith(MyGraphicsScene *scene, const QSet<QGraphicsItem *> &moved);
    // 윤곽 기록을 숨겨 둔 스케치와 함께 지움 (실행 취소 가능, 2026-12-27). 기록만 지우거나 측면도만 없어지면
    //   숨은 원이 도면에 남았다가 나중에 옛 자리에 다시 나타났음(새 측면도 옆에 겹친 원).
    //   keepJson = 새로 만드는 기록의 스케치 — 이 선들과, 다른 살아 있는 기록이 쓰는 선은 남김. 화면에 보이는 선도 남김
    static void dropRecords(MyGraphicsScene *scene, QUndoStack *undo, const QStringList &ids,
                            const QString &keepJson = QString());
    // 회전체 host 의 윤곽 기록 중 측면도가 없어진 것들
    static QStringList orphans(MyGraphicsScene *scene, const QString &host);
    // ERASE 뒤 정리: 한 측면도에서 윤곽 선을 모두 지우면 그 기록을 지움 (스케치가 다시 보임),
    //   측면도를 통째로 지우면 그 측면도의 윤곽 기록과 숨은 스케치도 함께 지움 (2026-12-27),
    //   깎인 정면 단면을 통째로 지우면 숨긴 원래 단면도 지움. 반환 = 다시 그릴 회전체
    static QSet<QString> syncAfterErase(IAppContext *ctx, MyGraphicsScene *scene, const QSet<QString> &touched);
    static QSet<QGraphicsItem *> sketchItems(const QList<QGraphicsItem *> &all, const QString &json);

    // ── 기록 ──
    // 회전체 host 에 걸린 윤곽 기록들 (해석된 것). rings = K (로컬 y, z)
    static QList<ExtrudeInfo> of(MyGraphicsScene *scene, const QString &host);

    // ── 투상도 ──
    // 좌·우측면도, 평면도, 회전체 보조 투상도의 회전체 외형을 깎은 모양으로 바꿈 (구멍 선은 그대로)
    static void applyView(MyGraphicsScene *scene, const QString &host, int kind, double param,
                          const QList<RevolveLoop> &loops, const QPointF &a0, double angleDeg, bool showHidden,
                          ProjDrawing &d, bool noChamfer = false);   // noChamfer = 측면도에 모따기선 없이
    // 깎인 정면 단면 (원래 단면 선 대신 그릴 외형선·호와 해칭 모양). 단면이 그대로면 false
    static bool frontSection(MyGraphicsScene *scene, const QString &host, ProjDrawing &d, QPainterPath &area);
    // 정면 단면(z = 0)에서 깎여 나가는 자리 (도면 좌표). 단면이 그대로면(돌출부가 위·아래에 있을 때) 빈 경로
    static QPainterPath frontCut(MyGraphicsScene *scene, const QString &host);
    // 거울 반쪽(반단면) 고리에서 깎이는 자리를 뺌. toward = +1 축 위쪽 / −1 아래쪽
    static QList<RevolveLoop> clipLoops(MyGraphicsScene *scene, const QString &host, const QList<RevolveLoop> &loops,
                                        double toward);

    // ── 3D ──
    // Blender 커터 고리: 부품보다 큰 원판에서 K 를 뺀 모양 (겉에 얇은 껍질이 남지 않게 바깥으로 내밂)
    static QList<QPolygonF> cutterRings(const ExtrudeInfo &keep, const QList<RevolveLoop> &loops);
    // 단면 고리에서 반지름 r 의 재료 x 구간들
    static QList<QPair<double, double>> materialAt(const QList<RevolveLoop> &loops, double r);
    // 단면 고리에서 위치 x 의 재료 반지름 구간들
    static QList<QPair<double, double>> radiiAt(const QList<RevolveLoop> &loops, double x);
    // 꺾은선 고리 줄이기 (어긋남 tol 이내)
    static QPolygonF simplified(const QPolygonF &ring, double tol);
};

#endif // OUTLINEKEEP_H
