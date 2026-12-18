#ifndef SMARTDIMENSIONTOOL_H
#define SMARTDIMENSIONTOOL_H

#include "abstracttool.h"
#include "mydimension.h"

#include <QPointF>

class QGraphicsItem;

// ─────────────────────────────────────────────────────────────────────────
// SmartDimensionTool — "치수선" 탭 "스마트 치수" (AutoCAD DIM / SOLIDWORKS 지능형 치수와 같은 방식)
//
//   찍은 대상으로 치수 종류를 정한다:
//     선(폴리선의 직선 구간) 하나  → 길이. 커서가 선 옆(선 범위 안)이면 정렬, 밖이면 수평/수직
//     선 하나 + 다른 선 하나      → 평행이면 두 선 사이 거리, 아니면 각도(커서 쪽 사분면)
//     원                          → 지름 Ø   (R 입력: 반지름)
//     호(폴리선의 호 구간 포함)    → 반지름 R (D 입력: 지름)
//     점(끝점·중심·교점 스냅) 두 개              → 두 점 선형 치수
//     빈 곳 두 번(영역)                          → 영역 안 객체 자동 치수 (AutoDimensioner)
//       왼→오른쪽으로 끌면 완전히 들어온 객체만(윈도우), 오른→왼쪽이면 걸친 객체까지(크로싱)
//   치수선 위치를 찍으면 확정하고 다음 대상을 기다린다 (Enter = 현재 미리보기로 확정, 대기 중 Enter·Esc = 종료).
//   길이 치수 놓는 중: H 수평, V 수직, A 정렬, 빈 Enter 자동.
// ─────────────────────────────────────────────────────────────────────────
class SmartDimensionTool : public AbstractTool {
    Q_OBJECT
public:
    explicit SmartDimensionTool(QObject *parent = nullptr);
    ~SmartDimensionTool() override;

    void activate(MyGraphicsScene *scene) override;
    void deactivate() override;

    void mousePress(QPointF pos, Qt::MouseButton button) override;
    void mouseMove(QPointF pos) override;
    void mouseRelease(QPointF pos, Qt::MouseButton button) override;
    void keyPress(QKeyEvent *event) override;

    bool processCommand(const QString &command) override;

protected slots:
    void onFinish() override;
    void onCancel() override;

private:
    enum State {
        WaitFirst,         // 대상 또는 첫 점
        WaitSecondPoint,   // 점 모드: 둘째 점
        WaitWindowCorner,  // 영역 지정: 반대쪽 모서리
        PlaceLinear,       // 길이 치수 위치 (선 하나를 골랐으면 다른 선을 찍어 각도/거리로 바꿀 수 있음)
        PlaceRadial,       // 원·호 치수 위치
        PlaceAngular       // 각도 치수 위치
    };
    enum LinearMode { ModeAuto, ModeAligned, ModeHorizontal, ModeVertical };

    struct Pick {
        enum Kind { None, Point, Segment, Circle, Arc } kind = None;
        QPointF p;              // 찍은 점 (스냅 적용)
        QPointF a, b;           // 선분
        QPointF center;         // 원·호
        double  r = 0.0;
        QGraphicsItem *item = nullptr;
        bool empty = false;     // 빈 곳 (객체·스냅 없음)
    };

    Pick pickAt(const QPointF &pos);
    QPointF snapped(const QPointF &pos, const QPointF &base, bool *isPointSnap = nullptr);
    static bool segmentOfPolyline(const QGraphicsItem *item, const QPointF &pos, Pick &out);

    void startLinear(const QPointF &a, const QPointF &b, bool fromLine);
    void startRadial(const Pick &pk);
    bool startFromTwoLines(const Pick &second);
    void updateLinear(const QPointF &cursor);
    void updateAngular(const QPointF &cursor);
    void updatePreview();
    void commit();
    bool commitDim(MyDimension d);
    void updateWindowPreview(const QPointF &corner);
    void runAuto(const QPointF &corner);
    void resetToFirst();
    void prompt(const QString &text, const QStringList &options = QStringList());
    void promptFirst();

    State       m_state = WaitFirst;
    LinearMode  m_mode = ModeAuto;
    MyDimension m_data;
    Pick        m_first;
    QPointF     m_la, m_lb;          // 길이 치수 두 점
    bool        m_fromLine = false;  // 길이 치수가 선 하나에서 왔음 (둘째 선 선택 가능)
    QPointF     m_vertex;            // 각도 꼭짓점
    QPointF     m_u1, m_u2;          // 각도 두 선 방향 (단위)
    double      m_len1 = 1.0, m_len2 = 1.0;
    QPointF     m_cursor;
    QPointF     m_winStart;          // 영역 첫 모서리
};

#endif // SMARTDIMENSIONTOOL_H
