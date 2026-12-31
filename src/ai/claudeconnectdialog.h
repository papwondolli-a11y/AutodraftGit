#ifndef CLAUDECONNECTDIALOG_H
#define CLAUDECONNECTDIALOG_H

#include <QDialog>

class QLabel;
class QLineEdit;
class QCheckBox;
class QPlainTextEdit;
class QPushButton;
class QWidget;

// 메뉴 "AI" > "Claude 연결 마법사..."
// 처음 설치한 사용자도 따라 할 수 있게 확인 목록으로 보여준다:
//   AI 연결 켜짐 / 브리지 프로그램 / Claude Desktop / Claude Code(선택)
// 브리지는 설치본의 ai_bridge\autodraft_mcp.exe(Python 불필요)를 먼저 쓰고,
// 없으면 개발용 autodraft_mcp.py + python.exe 를 쓴다.
class ClaudeConnectDialog : public QDialog {
  Q_OBJECT
public:
  explicit ClaudeConnectDialog(bool bridgeOn, QWidget *parent = nullptr);

  // 채팅 도크 등에서 쓰는 공용 도우미
  static QString findClaudeCli();
  // 등록에 쓰는 것과 같은 브리지 실행 명령 (저장된 경로 → 자동 탐색). 못 찾으면 false.
  static bool bridgeServer(QString *command, QStringList *args);

public slots:
  void setBridgeState(bool on); // MainWindow 가 AI 연결 상태를 알려준다

signals:
  void bridgeEnableRequested(); // "AI 연결 켜기" 버튼

private slots:
  void refresh(); // "다시 확인": 설치 상태를 다시 검사
  void onBrowseBridge();
  void onBrowsePython();
  void onRegister();
  void onTest();
  void onCopy();

private:
  struct Row {
    QLabel *mark = nullptr;
    QLabel *text = nullptr;
    QPushButton *button = nullptr;
  };
  Row addRow(class QGridLayout *grid, int r, const QString &title);
  void setRow(Row &row, int state, const QString &text); // state: 1 ✓, 0 ✗, -1 선택

  static QString findBridge();
  static QString findPython();
  // exe 브리지 옆에 더 새로운 autodraft_mcp.py 가 있으면 그 .py 경로, 아니면 빈 문자열
  static QString newerPyBridge(const QString &exeBridge);
  static QStringList desktopConfigPaths();

  bool usesPython() const;
  QString serverCommand() const;
  QStringList serverArgs() const;
  bool checkInputs();
  bool writeDesktopConfig(const QString &path);
  bool registerClaudeCode();
  int runProcess(const QString &exe, const QStringList &args, int timeoutMs,
                 QString *out);
  void log(const QString &line);

  bool m_bridgeOn = false;
  Row m_rowBridgeOn, m_rowProgram, m_rowDesktop, m_rowCode;
  QLineEdit *m_bridge = nullptr;
  QLineEdit *m_python = nullptr;
  QWidget *m_pythonBox = nullptr;
  QCheckBox *m_desktop = nullptr;
  QCheckBox *m_code = nullptr;
  QPushButton *m_registerBtn = nullptr;
  QPlainTextEdit *m_log = nullptr;
  QString m_claudeCli;
  QStringList m_desktopPaths;
};

#endif // CLAUDECONNECTDIALOG_H
