#include "claudewindowtiler.h"
#include "windowgeometrycontroller.h"

#include <QCoreApplication>
#include <QObject>
#include <QRect>
#include <QWidget>

#include <windows.h>

namespace {

struct FindState {
  DWORD selfPid = 0;
  HWND best = nullptr;
  long bestArea = 0;
};

// 창을 만든 프로세스의 실행 파일 이름이 Claude.exe 인지 본다
bool isClaudeDesktopProcess(DWORD pid) {
  HANDLE h = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!h)
    return false;
  wchar_t path[MAX_PATH * 2];
  DWORD len = MAX_PATH * 2;
  bool ok = false;
  if (::QueryFullProcessImageNameW(h, 0, path, &len)) {
    const QString p = QString::fromWCharArray(path, int(len));
    const QString name = p.section(QLatin1Char('\\'), -1);
    // Claude Code(CLI)도 claude.exe 지만 보이는 최상위 창이 없으므로 아래 조건에서 걸러진다.
    // 혹시 몰라 사용자 폴더 .local\bin 의 CLI 는 명시적으로 뺀다.
    ok = name.compare(QStringLiteral("claude.exe"), Qt::CaseInsensitive) == 0 &&
         !p.contains(QStringLiteral("\\.local\\bin\\"), Qt::CaseInsensitive);
  }
  ::CloseHandle(h);
  return ok;
}

BOOL CALLBACK enumProc(HWND hwnd, LPARAM lp) {
  auto *st = reinterpret_cast<FindState *>(lp);
  if (!::IsWindowVisible(hwnd) || ::GetWindow(hwnd, GW_OWNER) != nullptr)
    return TRUE;
  if (::GetWindowTextLengthW(hwnd) == 0)
    return TRUE;
  // Claude 앱은 화면 전체를 덮는 투명 오버레이 창(클릭 통과·비활성)도 띄운다.
  // 가장 큰 창을 고르면 이 창이 잡히므로, 투명·비활성·도구 창은 건너뛴다.
  const LONG_PTR ex = ::GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
  if (ex & (WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW))
    return TRUE;
  DWORD pid = 0;
  ::GetWindowThreadProcessId(hwnd, &pid);
  if (pid == st->selfPid || !isClaudeDesktopProcess(pid))
    return TRUE;
  RECT r;
  ::GetWindowRect(hwnd, &r);
  const long area = long(r.right - r.left) * long(r.bottom - r.top);
  if (area > st->bestArea) {
    st->best = hwnd;
    st->bestArea = area;
  }
  return TRUE;
}

} // namespace

bool ClaudeWindowTiler::tile(QWidget *mainWindow, WindowGeometryController *geometry,
                             QString *message) {
  FindState st;
  st.selfPid = ::GetCurrentProcessId();
  ::EnumWindows(enumProc, reinterpret_cast<LPARAM>(&st));
  if (!st.best) {
    *message = QObject::tr(
        "실행 중인 Claude Desktop 창을 찾지 못했습니다. Claude 를 먼저 실행한 뒤 다시 "
        "시도하세요. (설치가 안 되어 있으면 AI > Claude 연결 마법사에서 받을 수 있습니다.)");
    return false;
  }

  HWND self = reinterpret_cast<HWND>(mainWindow->winId());
  HMONITOR mon = ::MonitorFromWindow(self, MONITOR_DEFAULTTONEAREST);
  MONITORINFO mi;
  mi.cbSize = sizeof(mi);
  if (!::GetMonitorInfoW(mon, &mi)) {
    *message = QObject::tr("모니터 정보를 읽지 못했습니다.");
    return false;
  }
  const RECT wa = mi.rcWork; // 작업 표시줄을 뺀 영역 (물리 픽셀)
  const int width = wa.right - wa.left;
  const int height = wa.bottom - wa.top;
  const int left = width / 3; // Claude : AutoDraft = 1 : 2

  // Claude: 왼쪽 1/3
  if (::IsIconic(st.best) || ::IsZoomed(st.best))
    ::ShowWindow(st.best, SW_RESTORE);
  ::SetWindowPos(st.best, HWND_TOP, wa.left, wa.top, left, height, SWP_SHOWWINDOW);

  // AutoDraft: 오른쪽 2/3 (자체 최대화 관리 상태도 함께 맞춘다)
  const QRect right(wa.left + left, wa.top, width - left, height);
  if (geometry) {
    geometry->placeNormalPhysical(right);
  } else {
    mainWindow->showNormal();
    ::SetWindowPos(self, nullptr, right.x(), right.y(), right.width(), right.height(),
                   SWP_NOZORDER);
  }
  mainWindow->raise();
  mainWindow->activateWindow();
  return true;
}
