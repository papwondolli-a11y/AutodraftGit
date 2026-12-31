#ifndef CLAUDECHATDOCK_H
#define CLAUDECHATDOCK_H

#include <QDockWidget>
#include <QElapsedTimer>
#include <QProcessEnvironment>
#include <functional>

class QComboBox;
class QLabel;
class QPlainTextEdit;
class QProcess;
class QPushButton;
class QTextBrowser;

// 메뉴 "AI" > "Claude 채팅 창 (Claude Code)"
// AutoDraft 안에서 Claude 와 대화하는 도크. 뒤에서 Claude Code 를 화면 없이
// (claude -p --output-format stream-json) 실행하고, autodraft MCP 브리지만 쓰게 한다.
// Claude Code 는 Claude 유료 플랜(Pro·Max)에서만 쓸 수 있다 — 도크 맨 위에 안내한다.
class ClaudeChatDock : public QDockWidget {
  Q_OBJECT
public:
  explicit ClaudeChatDock(std::function<bool()> isBridgeOn, QWidget *parent = nullptr);
  ~ClaudeChatDock() override;

  // 보낼 때마다 요청 앞에 붙일 AutoDraft 상황 요약(선택 객체·클릭 위치 등). 빈 문자열이면 생략.
  void setContextProvider(std::function<QString()> provider) { m_context = std::move(provider); }

signals:
  void bridgeEnableRequested(); // 보내기 전에 AI 연결이 꺼져 있으면 켜 달라고 요청
  void connectWizardRequested(); // "연결 마법사" 링크

private slots:
  void onSend();
  void onStop();
  void onNewChat();
  void onReadyRead();
  void onFinished(int exitCode);
  void checkAuth();   // claude auth status 로 로그인 상태 확인
  void onLogin();     // claude auth login — 브라우저에서 로그인
  void onLogout();    // claude auth logout

protected:
  bool eventFilter(QObject *obj, QEvent *ev) override;

private:
  void refreshStatus();
  void updateAuthUi();
  // Claude 세션에서 상속된 내부 환경 변수를 뺀 사용자 환경
  static QProcessEnvironment cleanEnvironment();
  // claude(.exe/.cmd) 를 실행한다. .cmd 면 cmd.exe /c 로 감싼다.
  void startClaude(QProcess *proc, const QStringList &args);
  void setBusy(bool busy);
  void handleLine(const QByteArray &line);
  void appendHtml(const QString &html);
  void appendUser(const QString &text);
  void appendClaude(const QString &text);
  void appendInfo(const QString &text, const QString &color = QString());
  QString writeMcpConfig(QString *error);

  std::function<bool()> m_isBridgeOn;
  std::function<QString()> m_context;
  QLabel *m_status = nullptr;
  QTextBrowser *m_view = nullptr;
  QPlainTextEdit *m_input = nullptr;
  QPushButton *m_send = nullptr;
  QPushButton *m_stop = nullptr;
  QPushButton *m_new = nullptr;
  QComboBox *m_model = nullptr; // Claude 모델·속도 (기본 Sonnet 빠름)
  QLabel *m_auth = nullptr;
  QPushButton *m_loginBtn = nullptr;
  QPushButton *m_logoutBtn = nullptr;
  QProcess *m_authProc = nullptr;   // auth status / login / logout
  enum class Auth { Unknown, Checking, LoggedIn, LoggedOut, LoggingIn };
  Auth m_authState = Auth::Unknown;
  QString m_authDetail;             // 요금제·조직 표시용(이메일 제외)

  QProcess *m_proc = nullptr;
  QByteArray m_buffer;
  QByteArray m_stderr;
  QString m_sessionId;
  QString m_claudeCli;
  bool m_gotResult = false;
  QElapsedTimer m_clock;
};

#endif // CLAUDECHATDOCK_H
