#ifndef OFFSETBOTHTOOL_H
#define OFFSETBOTHTOOL_H

#include "abstracttool.h"
#include "offsetbothgeometry.h"

class CadItem;

// ─────────────────────────────────────────────────────────────
// OffsetBothTool : 양쪽 옵셋 (명령: OFFSETBOTH, 단축: OO)
//  1) 옵셋 거리(전체 폭)를 입력한다.
//  2) 객체를 선택하면 그 객체가 중심선이 되어 양쪽으로 거리/2 씩 옵셋된다.
//     (방향 선택 단계 없음, 원본은 그대로 남는다)
//  3) 엔터/우클릭/ESC 로 끝낼 때까지 객체 선택을 반복한다.
// ─────────────────────────────────────────────────────────────
class OffsetBothTool : public AbstractTool {
  Q_OBJECT

public:
  // 도구 진행 단계
  enum State {
    State_WaitingForDistance, // 거리 입력 대기
    State_SelectingObject     // 객체 선택 대기 (반복)
  };

  explicit OffsetBothTool(QObject *parent = nullptr);
  ~OffsetBothTool() override;

  void activate(MyGraphicsScene *scene) override;
  void deactivate() override;

  void mousePress(QPointF pos, Qt::MouseButton button) override;
  void mouseMove(QPointF pos) override;
  bool processCommand(const QString &command) override;
  void keyPress(QKeyEvent *event) override;

private:
  // 현재 단계에 맞는 안내문을 명령창에 표시
  void updatePrompt();
  // 명령창에 경고 메시지 출력
  void warn(const QString &message);
  // 커서 위치의 CAD 객체 찾기 (없으면 nullptr)
  CadItem *cadItemAt(const QPointF &pos);
  // 선택한 객체를 양쪽으로 옵셋 (실행 취소 한 번에 둘 다 취소됨)
  void executeOffsetBoth(CadItem *source);
  // 계산된 형상 하나를 원본과 같은 레이어·펜의 객체로 만들어 도면에 추가
  bool addShape(const OffsetBothGeometry::Shape &shape, CadItem *source);

  State m_currentState; // 현재 단계

  // 마지막으로 입력한 전체 폭 (프로그램이 켜져 있는 동안 기억, 0 = 아직 없음)
  static double s_lastDistance;
};

#endif // OFFSETBOTHTOOL_H
