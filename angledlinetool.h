#ifndef ANGLEDLINETOOL_H
#define ANGLEDLINETOOL_H

#include "abstracttool.h"
#include <QPointF>

// 각도선: 점 1, 점 2 를 지정하고, 1-2 사이의 위쪽/아래쪽(어느 편)을 점 3 으로
// 지정한 뒤 각도를 입력하면, 꼭짓점 A 에서 만나는 두 선 1-A, 2-A 를 그린다.
// A 는 1-2 의 수직이등분선 위, 점 3 쪽에 있고 ∠1A2 = 입력 각도가 된다.
//   높이 h = (|12| / 2) / tan(각도 / 2)
class AngledLineTool : public AbstractTool {
  Q_OBJECT
public:
  explicit AngledLineTool(QObject *parent = nullptr);
  ~AngledLineTool();

  void activate(MyGraphicsScene *scene) override;
  void deactivate() override;

  bool processCommand(const QString &cmd) override;

  void mousePress(QPointF pos, Qt::MouseButton button) override;
  void mouseMove(QPointF pos) override;
  void mouseRelease(QPointF pos, Qt::MouseButton button) override;
  void keyPress(QKeyEvent *event) override;

  // 꼭짓점 계산 (side 쪽). 실패하면 false.
  static bool computeApex(const QPointF &p1, const QPointF &p2,
                          const QPointF &side, double angleDeg, QPointF &apex);

private:
  void showAnglePrompt();
  void updatePreview(const QPointF &side);
  void finish(double angleDeg);
  void cancelDrawing();

  // 0: 점 1 대기, 1: 점 2 대기, 2: 방향 점 3 대기, 3: 각도 입력 대기
  int m_step = 0;
  QPointF m_p1;
  QPointF m_p2;
  QPointF m_p3;
  QPointF m_currentMousePos;

  static double s_lastAngle;   // 마지막으로 쓴 각도 (Enter 시 기본값)
};

#endif // ANGLEDLINETOOL_H
