#ifndef CLAUDEWINDOWTILER_H
#define CLAUDEWINDOWTILER_H

#include <QString>

class QWidget;
class WindowGeometryController;

// 메뉴 "AI" > "Claude와 나란히 보기"
// 실행 중인 Claude Desktop 창을 AutoDraft 가 있는 모니터 작업 영역의 왼쪽 1/3 에,
// AutoDraft 를 오른쪽 2/3 에 배치한다 (모니터가 하나인 사용자용).
namespace ClaudeWindowTiler {
// 성공하면 true. 실패하면 *message 에 사용자에게 보여줄 이유를 넣는다.
bool tile(QWidget *mainWindow, WindowGeometryController *geometry, QString *message);
} // namespace ClaudeWindowTiler

#endif // CLAUDEWINDOWTILER_H
