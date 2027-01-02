#ifndef SLOT2TOOL_H
#define SLOT2TOOL_H

#include "abstracttool.h"
#include "mydimension.h"
#include "slot2dialog.h"
#include <QLineF>
#include <QList>
#include <QPainterPath>
#include <QPointF>

class QGraphicsItem;

// ─────────────────────────────────────────────────────────────────────────
// Slot2Tool — 폭·길이를 설정창에서 정해 놓는 장공. 명령: slot2
//
//   1) 설정창: 폭, 길이(두 반원 중심 거리), 기준점, 중심선, 치수선, 레이어
//   2) 기준점 지정. 기준점이 "2점"이면 점 두 개를 받고, 그 가운데에 장공 중앙이 놓인다
//   3) 회전값: 각도 입력 또는 클릭한 방향 (Enter = 0도)
//   4) 같은 값으로 계속 배치 (Enter / 우클릭 / Esc = 종료)
//
//   모양 계산은 SlotTool::computeSlot 을 함께 쓴다.
// ─────────────────────────────────────────────────────────────────────────
class Slot2Tool : public AbstractTool {
    Q_OBJECT
public:
    enum State { WaitDialog, WaitBase, WaitFirstPoint, WaitSecondPoint, WaitAngle };

    explicit Slot2Tool(QObject *parent = nullptr);

    void activate(MyGraphicsScene *scene) override;
    void deactivate() override;

    bool processCommand(const QString &command) override;
    void mousePress(QPointF pos, Qt::MouseButton button) override;
    void mouseMove(QPointF pos) override;
    void keyPress(QKeyEvent *event) override;

    // 기준점과 각도(도, 반시계)로 두 반원 중심을 구한다. p1 = 왼쪽, p2 = 오른쪽
    static QLineF arcCenters(const Slot2Options &o, const QPointF &base, double angleDeg);
    // 중심선: 긴 축 하나와 반원마다 직각선 하나
    static QList<QLineF> centerLines(const QLineF &centers, double width);
    // 치수: [0] 두 반원 중심 사이 거리 (장공 아래), [1] 장공 폭 (오른쪽 반원 바깥). 장공과 함께 돌아간다
    //   scale = 도면 축척. 치수선을 띄우는 거리에 곱한다
    static QList<MyDimension> dimensions(const Slot2Options &o, const QLineF &centers, double scale);
    // 옵션에 켜 둔 중심선과 치수를 도면에 넣는다 (장공 도구도 씀). 장공을 넣은 실행 취소 묶음 안에서 부른다
    static void addMarks(IAppContext *ctx, MyGraphicsScene *scene, const Slot2Options &o, const QLineF &centers);
    // from 에서 to 를 보는 방향 (도). 같은 점이면 0
    static double angleBetween(const QPointF &from, const QPointF &to);

private slots:
    void openDialog();

private:
    void restart();                       // 다음 장공의 기준점부터
    void showPrompt();
    void acceptPoint(const QPointF &pos); // 클릭하거나 입력한 점
    void setBase(const QPointF &pos);
    void placeSlot(double angleDeg);
    static void addItem(IAppContext *ctx, MyGraphicsScene *scene, QGraphicsItem *item, const QString &layerName);
    QPointF snapBase() const;             // 직교·스냅이 기준으로 삼을 이전 점
    QPainterPath buildGhost(const QPointF &base, double angleDeg) const;
    void clearPreview();
    void finishTool();

    State        m_state = WaitDialog;
    Slot2Options m_options;
    QPointF      m_firstPoint;          // "2점"의 첫 번째 점
    QPointF      m_currentPos;          // 커서 위치 (스냅 적용)
    QPointF      m_base;                // 정해진 기준점
};

#endif // SLOT2TOOL_H
