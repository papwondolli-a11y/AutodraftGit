#ifndef FILLETTOOL_H
#define FILLETTOOL_H

#include "abstracttool.h"
#include "myvector.h"
#include <QMap>
#include <QPointF>
#include <QRectF>

class CadItem;
class MyLine;

// 선과 원(호) Fillet 계산 결과를 담는 구조체
struct LineCircleFilletResult {
    bool valid = false;
    MyVector center;
    MyVector tLine;
    MyVector tCirc;
    double a1 = 0;
    double span = 0;
};

struct CircleCircleFilletResult {
    bool valid = false;
    MyVector center;
    MyVector t1;
    MyVector t2;
    double a1 = 0;
    double span = 0;
};

class FilletTool : public AbstractTool {
    Q_OBJECT

public:
    enum State {
        State_WaitingForFirst,
        State_WaitingForSecond,
        State_BoxSelecting
    };

    explicit FilletTool(QObject *parent = nullptr);
    virtual ~FilletTool();

    void activate(MyGraphicsScene *scene) override;
    void deactivate() override;
    void onUndoApplied() override; // 취소돼 사라진 객체를 놓음

    void mousePress(QPointF pos, Qt::MouseButton button) override;
    void mouseMove(QPointF pos) override;
    void mouseRelease(QPointF pos, Qt::MouseButton button) override;
    void keyPress(QKeyEvent *event) override;
    bool processCommand(const QString &command) override;

    // 모서리를 다듬은(FILLET·CHAMFER) 자리의 회전체 단면(해칭 방식 MechRevolve, 평행축기어 포함) 해칭을
    //   새 외형대로 다시 만들고 투상도를 다시 그림 — 부른 쪽의 실행 취소 묶음 안에서 부른다
    //   parts = 두 선이 외형선인 회전체 → 그 선을 고른 점 (touchedRevolves). 다듬기 "전"에 구해 둔다
    static void refreshRevolveHatches(IAppContext *ctx, MyGraphicsScene *scene, const QMap<QString, QPointF> &parts);
    // 두 선(고른 점 p1, p2) 중 하나라도 단면 외형선인 해칭 방식 회전체들 (2026-12-27).
    //   예전엔 두 선을 합친 사각에 걸친 회전체를 모두 골라, 사이에 낀 상관없는 회전체가 망가졌음
    static QMap<QString, QPointF> touchedRevolves(MyGraphicsScene *scene, CadItem *item1, CadItem *item2,
                                                  const QPointF &p1, const QPointF &p2);

private:
    void updatePrompt();
    void clearOverlay();

    // Selection Box
    void handleSelectionPress(QPointF pos, Qt::MouseButton button);
    void handleSelectionMove(QPointF pos);
    void processBoxSelection(QPointF p2);

    // Fillet Logic (trimLines 매개변수 유지)
    void tryFillet(CadItem *item1, CadItem *item2, const QPointF &p1,
                   const QPointF &p2, bool trimLines = true);
    void executeFillet(CadItem *item1, CadItem *item2, const QPointF &p1,
                       const QPointF &p2, bool trimLines);
    // 끝점 자르기/늘이기를 undo 스택에 기록하며 적용 (2026-12-06, 사용자 보고: FILLET undo 시 호만 지워지고
    //   잘린 선이 원래 길이로 돌아오지 않았음 — updateEndpoint 를 직접 불러 undo 기록이 없었음)
    void moveEndpointUndoable(CadItem *item, const QPointF &newPos, bool isFirstEnd);

    // 선과 원/호 사이의 Fillet 수학 연산 도우미
    LineCircleFilletResult calcLineCircleFillet(const MyLine *line, const MyVector &cCenter,
                                                double cRadius, double fRadius,
                                                const QPointF &pPickLine, const QPointF &pPickCirc);

    CircleCircleFilletResult calcCircleCircleFillet(const MyVector &c1Center, double c1Radius,
                                                    const MyVector &c2Center, double c2Radius,
                                                    double fRadius, const QPointF &p1, const QPointF &p2);

    void updateHoverPreview(const QPointF &pos);
    void clearHoverPreview();

    State m_currentState;
    CadItem *m_firstItem;
    QPointF m_firstPickPos;

    static double s_lastRadius;
    double m_radius;

    // Box Selection
    bool m_isBoxSelecting;
    QPointF m_firstCorner;
};

#endif // FILLETTOOL_H