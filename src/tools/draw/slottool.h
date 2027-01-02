#ifndef SLOTTOOL_H
#define SLOTTOOL_H

#include "abstracttool.h"
#include "myvector.h"
#include <QLineF>
#include <QPainterPath>
#include <QPointF>
#include <vector>

// ─────────────────────────────────────────────────────────────────────────
// SlotTool — 장공(양 끝이 반원인 긴 구멍) 그리기 도구. 명령: slot
//
//   1) 장공 폭 입력 (숫자, Enter = 이 도면에서 마지막으로 쓴 값)
//      이때 중심선(C)·치수선(D) 을 입력하거나 누르면 켜고 끈다
//   2) 첫 번째 반원 중심 지정 (클릭 또는 좌표)
//   3) 두 번째 반원 중심 지정 (클릭, 좌표, 거리<각도)
//   4) 같은 폭으로 계속 배치 (Enter / 우클릭 / Esc = 종료)
//
//   전체 길이 = 두 중심 사이 거리 + 폭
//   결과는 호 구간(bulge)이 있는 닫힌 폴리라인 하나이다 (현재 레이어).
//   중심선·치수는 장공2 와 같은 모양·레이어로 넣는다 (Slot2Tool::addMarks).
// ─────────────────────────────────────────────────────────────────────────
class SlotTool : public AbstractTool {
    Q_OBJECT
public:
    enum State { WaitWidth, WaitFirst, WaitSecond };

    explicit SlotTool(QObject *parent = nullptr);

    void activate(MyGraphicsScene *scene) override;
    void deactivate() override;

    bool processCommand(const QString &command) override;
    void mousePress(QPointF pos, Qt::MouseButton button) override;
    void mouseMove(QPointF pos) override;
    void keyPress(QKeyEvent *event) override;

    // 두 중심과 폭으로 꼭짓점 4개와 bulge 4개를 계산한다.
    //   두 중심이 같거나 폭이 0 이면 그릴 수 없으므로 false
    static bool computeSlot(const QPointF &c1, const QPointF &c2, double width,
                            std::vector<MyVector> &vertices,
                            std::vector<double> &bulges);

    // 도면에 넣은 장공 폴리라인을 그 자리의 부품에 관통시킨다 (장공2 도 씀).
    //   장공을 넣은 실행 취소 묶음 안에서 부른다
    static void cutThrough(IAppContext *ctx, MyGraphicsScene *scene, QGraphicsItem *slot,
                           const QPointF &c1, const QPointF &c2, double width);

private:
    void showPrompt();
    bool toggleOption(const QString &cmd);      // 중심선(C)·치수선(D). 옵션 글자가 아니면 false
    QLineF markCenters(const QPointF &c2) const; // 두 중심을 왼쪽 → 오른쪽 차례로
    void acceptPoint(const QPointF &pos);
    void createSlot(const QPointF &c2);
    QPainterPath buildGhost(const QPointF &c2) const;
    void clearPreview();
    void finishTool();

    State   m_state = WaitWidth;
    double  m_width = 10.0;   // 장공 폭 = 반원 지름 (mm)
    bool    m_centerLine = false;   // 중심선 넣기
    bool    m_dimensions = false;   // 치수선 넣기 (중심 거리, 폭)
    QPointF m_first;          // 첫 번째 반원 중심
    QPointF m_currentPos;     // 현재 커서 위치 (스냅 적용)
};

#endif // SLOTTOOL_H
