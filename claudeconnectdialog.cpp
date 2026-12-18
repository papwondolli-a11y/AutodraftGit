#include "claudeconnectdialog.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTime>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

namespace {
const char *kServerName = "autodraft";
const char *kKeyBridge = "ai/mcpBridge";
const char *kKeyPython = "ai/pythonPath";
const char *kDownloadUrl = "https://claude.ai/download";
const char *kClaudeCodeUrl = "https://claude.com/claude-code";

QString quoted(const QString &s) {
  return s.contains(QLatin1Char(' ')) ? QLatin1Char('"') + s + QLatin1Char('"') : s;
}
QString env(const char *name) {
  return QProcessEnvironment::systemEnvironment().value(QLatin1String(name));
}
} // namespace

ClaudeConnectDialog::ClaudeConnectDialog(bool bridgeOn, QWidget *parent)
    : QDialog(parent), m_bridgeOn(bridgeOn) {
  setWindowTitle(tr("Claude 연결 마법사"));
  setMinimumWidth(680);

  auto *root = new QVBoxLayout(this);
  auto *intro = new QLabel(
      tr("AutoDraft 를 Claude 에 연결하면 Claude 에게 말로 도면을 그리고 고치게 할 수 "
         "있습니다. 아래 항목이 모두 ✓ 가 되면 [등록하기] 를 누르세요."),
      this);
  intro->setWordWrap(true);
  root->addWidget(intro);

  // ── 확인 목록 ──
  auto *g1 = new QGroupBox(tr("준비 상태"), this);
  auto *grid = new QGridLayout(g1);
  grid->setColumnStretch(2, 1);
  m_rowBridgeOn = addRow(grid, 0, tr("AI 연결"));
  m_rowProgram = addRow(grid, 1, tr("브리지 프로그램"));
  m_rowDesktop = addRow(grid, 2, tr("Claude Desktop"));
  m_rowCode = addRow(grid, 3, tr("Claude Code"));
  root->addWidget(g1);

  m_rowBridgeOn.button->setText(tr("켜기"));
  connect(m_rowBridgeOn.button, &QPushButton::clicked, this,
          &ClaudeConnectDialog::bridgeEnableRequested);
  m_rowDesktop.button->setText(tr("Claude 다운로드"));
  connect(m_rowDesktop.button, &QPushButton::clicked, this,
          [] { QDesktopServices::openUrl(QUrl(QLatin1String(kDownloadUrl))); });
  m_rowCode.button->setText(tr("안내 페이지"));
  connect(m_rowCode.button, &QPushButton::clicked, this,
          [] { QDesktopServices::openUrl(QUrl(QLatin1String(kClaudeCodeUrl))); });
  m_rowProgram.button->setText(tr("찾아보기..."));
  connect(m_rowProgram.button, &QPushButton::clicked, this,
          &ClaudeConnectDialog::onBrowseBridge);

  auto *plan = new QLabel(
      tr("Claude 는 무료 계정으로도 연결됩니다. 다만 도면 작업은 사용량이 많아 "
         "복잡한 도면은 무료 한도에서 중간에 멈출 수 있으니, 자주 쓰신다면 Pro "
         "플랜을 권장합니다."),
      this);
  plan->setWordWrap(true);
  root->addWidget(plan);

  // ── 경로 (보통은 손댈 필요 없음) ──
  auto *g2 = new QGroupBox(tr("브리지 경로"), this);
  auto *v2 = new QVBoxLayout(g2);
  QSettings st;
  const QString savedBridge = st.value(kKeyBridge).toString();
  m_bridge = new QLineEdit(QFileInfo::exists(savedBridge) ? savedBridge : findBridge(), g2);
  v2->addWidget(m_bridge);
  m_pythonBox = new QWidget(g2);
  auto *hp = new QHBoxLayout(m_pythonBox);
  hp->setContentsMargins(0, 0, 0, 0);
  m_python = new QLineEdit(st.value(kKeyPython, findPython()).toString(), m_pythonBox);
  auto *bp = new QPushButton(tr("찾아보기..."), m_pythonBox);
  hp->addWidget(new QLabel(tr("Python (.py 브리지용)"), m_pythonBox));
  hp->addWidget(m_python, 1);
  hp->addWidget(bp);
  v2->addWidget(m_pythonBox);
  root->addWidget(g2);
  connect(bp, &QPushButton::clicked, this, &ClaudeConnectDialog::onBrowsePython);
  connect(m_bridge, &QLineEdit::editingFinished, this, &ClaudeConnectDialog::refresh);
  connect(m_python, &QLineEdit::editingFinished, this, &ClaudeConnectDialog::refresh);

  // ── 등록 대상 ──
  auto *h3 = new QHBoxLayout;
  m_desktop = new QCheckBox(tr("Claude Desktop 에 등록"), this);
  m_code = new QCheckBox(tr("Claude Code 에 등록"), this);
  h3->addWidget(m_desktop);
  h3->addWidget(m_code);
  h3->addStretch(1);
  root->addLayout(h3);

  m_log = new QPlainTextEdit(this);
  m_log->setReadOnly(true);
  m_log->setMinimumHeight(130);
  root->addWidget(m_log, 1);

  auto *btns = new QHBoxLayout;
  auto *bRefresh = new QPushButton(tr("다시 확인"), this);
  m_registerBtn = new QPushButton(tr("등록하기"), this);
  auto *bTest = new QPushButton(tr("연결 테스트"), this);
  auto *bCopy = new QPushButton(tr("설정 복사"), this);
  auto *bClose = new QPushButton(tr("닫기"), this);
  m_registerBtn->setDefault(true);
  btns->addWidget(m_registerBtn);
  btns->addWidget(bTest);
  btns->addWidget(bCopy);
  btns->addWidget(bRefresh);
  btns->addStretch(1);
  btns->addWidget(bClose);
  root->addLayout(btns);
  connect(bRefresh, &QPushButton::clicked, this, &ClaudeConnectDialog::refresh);
  connect(m_registerBtn, &QPushButton::clicked, this, &ClaudeConnectDialog::onRegister);
  connect(bTest, &QPushButton::clicked, this, &ClaudeConnectDialog::onTest);
  connect(bCopy, &QPushButton::clicked, this, &ClaudeConnectDialog::onCopy);
  connect(bClose, &QPushButton::clicked, this, &QDialog::accept);

  refresh();
  // 처음 열 때만 기본 선택: 설치된 Claude Desktop 에 등록, Claude Code 는 선택 사항
  m_desktop->setChecked(m_desktop->isEnabled());
  m_code->setChecked(false);
}

ClaudeConnectDialog::Row ClaudeConnectDialog::addRow(QGridLayout *grid, int r,
                                                     const QString &title) {
  Row row;
  row.mark = new QLabel(this);
  row.mark->setMinimumWidth(22);
  row.text = new QLabel(this);
  row.text->setWordWrap(true);
  row.text->setTextInteractionFlags(Qt::TextSelectableByMouse);
  row.button = new QPushButton(this);
  auto *t = new QLabel(QStringLiteral("<b>%1</b>").arg(title.toHtmlEscaped()), this);
  grid->addWidget(row.mark, r, 0);
  grid->addWidget(t, r, 1);
  grid->addWidget(row.text, r, 2);
  grid->addWidget(row.button, r, 3);
  return row;
}

void ClaudeConnectDialog::setRow(Row &row, int state, const QString &text) {
  row.mark->setText(state > 0 ? QStringLiteral("✓") : state == 0 ? QStringLiteral("✗")
                                                                  : QStringLiteral("–"));
  row.mark->setStyleSheet(state > 0    ? QStringLiteral("color:#2fbf71;font-weight:bold")
                          : state == 0 ? QStringLiteral("color:#ff6b4a;font-weight:bold")
                                       : QStringLiteral("color:gray"));
  row.text->setText(text);
}

void ClaudeConnectDialog::setBridgeState(bool on) {
  m_bridgeOn = on;
  setRow(m_rowBridgeOn, on ? 1 : 0,
         on ? tr("켜짐") : tr("꺼짐 — [켜기] 를 누르세요. Claude 가 도면을 조작하려면 "
                             "AutoDraft 가 켜져 있고 AI 연결이 켜져 있어야 합니다."));
  m_rowBridgeOn.button->setVisible(!on);
}

// 설치 상태를 다시 검사해 확인 목록과 버튼을 갱신한다
void ClaudeConnectDialog::refresh() {
  setBridgeState(m_bridgeOn);

  // 브리지 프로그램
  const QString b = m_bridge->text().trimmed();
  m_pythonBox->setVisible(usesPython());
  if (!QFileInfo::exists(b)) {
    setRow(m_rowProgram, 0,
           tr("찾지 못했습니다. AutoDraft 설치 폴더의 ai_bridge\\autodraft_mcp.exe 가 "
              "있어야 합니다. AutoDraft 를 다시 설치해 주세요."));
  } else if (usesPython() && !QFileInfo::exists(m_python->text().trimmed())) {
    setRow(m_rowProgram, 0,
           tr("개발용 .py 브리지는 Python 이 필요합니다. python.exe 를 지정하거나 "
              "autodraft_mcp.exe 를 쓰세요."));
  } else {
    setRow(m_rowProgram, 1, QDir::toNativeSeparators(b));
  }

  // Claude Desktop
  m_desktopPaths = desktopConfigPaths();
  if (!m_desktopPaths.isEmpty()) {
    setRow(m_rowDesktop, 1, tr("설치됨"));
    m_rowDesktop.text->setToolTip(m_desktopPaths.join(QLatin1Char('\n')));
  } else {
    setRow(m_rowDesktop, 0,
           tr("설치되어 있지 않습니다. [Claude 다운로드] 로 설치하고, Claude 를 한 번 "
              "실행해 로그인한 뒤 [다시 확인] 을 누르세요."));
  }
  m_rowDesktop.button->setVisible(m_desktopPaths.isEmpty());
  m_desktop->setEnabled(!m_desktopPaths.isEmpty());
  if (m_desktopPaths.isEmpty())
    m_desktop->setChecked(false);

  // Claude Code (선택)
  m_claudeCli = findClaudeCli();
  if (!m_claudeCli.isEmpty())
    setRow(m_rowCode, 1, tr("설치됨 (선택 사항 — 터미널에서 claude 로 쓸 때)"));
  else
    setRow(m_rowCode, -1, tr("없음 — 선택 사항입니다. Claude Desktop 만 있으면 됩니다."));
  m_rowCode.button->setVisible(m_claudeCli.isEmpty());
  m_code->setEnabled(!m_claudeCli.isEmpty());
  if (m_claudeCli.isEmpty())
    m_code->setChecked(false);

  m_registerBtn->setEnabled(m_desktop->isEnabled() || m_code->isEnabled());
}

// ── 자동 탐색 ─────────────────────────────────────────────────────────────

// 실행 파일 위치에서 위로 올라가며 ai_bridge 를 찾는다. 설치본의 exe 를 먼저,
// 개발 폴더의 .py 를 그다음으로 본다.
QString ClaudeConnectDialog::findBridge() {
  for (const char *name : {"ai_bridge/autodraft_mcp.exe", "ai_bridge/autodraft_mcp.py"}) {
    QDir dir(QCoreApplication::applicationDirPath());
    for (int up = 0; up < 7; ++up) {
      const QString f = dir.filePath(QLatin1String(name));
      if (QFileInfo::exists(f))
        return QDir::toNativeSeparators(QDir::cleanPath(f));
      if (!dir.cdUp())
        break;
    }
  }
  return QString();
}

// PATH 에서 python.exe 를 찾는다. WindowsApps 의 스토어 바로가기는 건너뛴다.
QString ClaudeConnectDialog::findPython() {
  const QStringList dirs = env("PATH").split(QDir::listSeparator(), Qt::SkipEmptyParts);
  for (const QString &d : dirs) {
    if (d.contains(QStringLiteral("WindowsApps"), Qt::CaseInsensitive))
      continue;
    const QString exe = QDir(d).filePath(QStringLiteral("python.exe"));
    if (QFileInfo::exists(exe))
      return QDir::toNativeSeparators(exe);
  }
  const QString py = QStandardPaths::findExecutable(QStringLiteral("py"));
  return py.isEmpty() ? QString() : QDir::toNativeSeparators(py);
}

// 개발 폴더에서는 ai_bridge 에 exe 와 .py 가 함께 있다. exe 는 .py 를 PyInstaller 로
// 묶어 둔 사본이라 .py 를 고친 뒤 exe 를 다시 빌드하지 않으면 옛 도구 목록이 남는다.
// 그래서 같은 폴더의 .py 가 exe 보다 새로우면 .py 를 쓴다(설치본처럼 .py 가 없으면 exe 그대로).
QString ClaudeConnectDialog::newerPyBridge(const QString &exeBridge) {
  const QFileInfo exeInfo(exeBridge);
  if (!exeInfo.exists() || exeInfo.suffix().compare(QStringLiteral("exe"), Qt::CaseInsensitive) != 0)
    return QString();
  // 같은 폴더, 같은 이름의 .py (autodraft_mcp.exe → autodraft_mcp.py)
  const QFileInfo pyInfo(exeInfo.dir().filePath(exeInfo.completeBaseName() + QStringLiteral(".py")));
  if (!pyInfo.exists())
    return QString();
  if (pyInfo.lastModified() <= exeInfo.lastModified())
    return QString();   // exe 가 최신이면 exe 를 그대로 쓴다
  return QDir::toNativeSeparators(pyInfo.absoluteFilePath());
}

bool ClaudeConnectDialog::bridgeServer(QString *command, QStringList *args) {
  QSettings st;
  QString bridge = st.value(kKeyBridge).toString();
  if (!QFileInfo::exists(bridge))
    bridge = findBridge();
  if (bridge.isEmpty())
    return false;
  args->clear();

  // python 실행 파일: 저장된 값 → PATH 탐색
  QString py = st.value(kKeyPython).toString();
  if (!QFileInfo::exists(py))
    py = findPython();

  // exe 보다 새로운 .py 가 옆에 있고 python 이 있으면 .py 로 바꿔 쓴다
  if (!bridge.endsWith(QStringLiteral(".py"), Qt::CaseInsensitive) && !py.isEmpty()) {
    const QString newerPy = newerPyBridge(bridge);
    if (!newerPy.isEmpty())
      bridge = newerPy;
  }

  if (!bridge.endsWith(QStringLiteral(".py"), Qt::CaseInsensitive)) {
    *command = bridge;
    return true;
  }
  if (py.isEmpty())
    return false;
  *command = py;
  if (QFileInfo(py).completeBaseName().compare(QStringLiteral("py"), Qt::CaseInsensitive) == 0)
    *args << QStringLiteral("-3");
  *args << bridge;
  return true;
}

QString ClaudeConnectDialog::findClaudeCli() {
  QString exe = QStandardPaths::findExecutable(QStringLiteral("claude"));
  if (exe.isEmpty()) {
    const QString local = QDir::home().filePath(QStringLiteral(".local/bin/claude.exe"));
    if (QFileInfo::exists(local))
      exe = local;
  }
  return exe.isEmpty() ? QString() : QDir::toNativeSeparators(exe);
}

// Claude Desktop 설정 파일 위치. 설치 방식마다 다르고, 실제로 있는 폴더만 고른다
// (Claude 가 읽지 않는 곳에 설정을 만들지 않기 위해):
//  - 현재 Windows 앱: %LOCALAPPDATA%\Claude-Data\<계정폴더>\claude_desktop_config.json
//  - MS Store(MSIX) 구버전: %LOCALAPPDATA%\Packages\Claude_*\LocalCache\Roaming\Claude
//  - 일반 설치 구버전: %APPDATA%\Claude
QStringList ClaudeConnectDialog::desktopConfigPaths() {
  QStringList out;
  const QString local = env("LOCALAPPDATA");
  const QString appData = env("APPDATA");
  const QString file = QStringLiteral("claude_desktop_config.json");

  if (!local.isEmpty()) {
    const QDir cd(local + QStringLiteral("/Claude-Data"));
    for (const QString &p :
         cd.entryList({QStringLiteral("claude_*")}, QDir::Dirs | QDir::NoDotAndDotDot))
      out << QDir::toNativeSeparators(cd.filePath(p + QLatin1Char('/') + file));

    const QDir pk(local + QStringLiteral("/Packages"));
    for (const QString &p :
         pk.entryList({QStringLiteral("Claude_*")}, QDir::Dirs | QDir::NoDotAndDotDot)) {
      const QString d = pk.filePath(p + QStringLiteral("/LocalCache/Roaming/Claude"));
      if (QDir(d).exists())
        out << QDir::toNativeSeparators(d + QLatin1Char('/') + file);
    }
  }
  if (!appData.isEmpty() && QDir(appData + QStringLiteral("/Claude")).exists())
    out << QDir::toNativeSeparators(appData + QStringLiteral("/Claude/") + file);
  return out;
}

// ── 실행 명령 ─────────────────────────────────────────────────────────────

bool ClaudeConnectDialog::usesPython() const {
  return m_bridge->text().trimmed().endsWith(QStringLiteral(".py"), Qt::CaseInsensitive);
}

QString ClaudeConnectDialog::serverCommand() const {
  return usesPython() ? m_python->text().trimmed() : m_bridge->text().trimmed();
}

QStringList ClaudeConnectDialog::serverArgs() const {
  QStringList a;
  if (!usesPython())
    return a;
  if (QFileInfo(m_python->text().trimmed())
          .completeBaseName()
          .compare(QStringLiteral("py"), Qt::CaseInsensitive) == 0)
    a << QStringLiteral("-3");
  a << m_bridge->text().trimmed();
  return a;
}

bool ClaudeConnectDialog::checkInputs() {
  refresh();
  if (m_rowProgram.mark->text() != QStringLiteral("✓")) {
    log(tr("브리지 프로그램이 준비되지 않았습니다: %1").arg(m_rowProgram.text->text()));
    return false;
  }
  QSettings st;
  st.setValue(kKeyBridge, m_bridge->text().trimmed());
  if (usesPython())
    st.setValue(kKeyPython, m_python->text().trimmed());
  return true;
}

void ClaudeConnectDialog::onBrowseBridge() {
  const QString f = QFileDialog::getOpenFileName(
      this, tr("autodraft_mcp 선택"), m_bridge->text(),
      tr("AI 브리지 (autodraft_mcp.exe autodraft_mcp.py)"));
  if (!f.isEmpty()) {
    m_bridge->setText(QDir::toNativeSeparators(f));
    refresh();
  }
}

void ClaudeConnectDialog::onBrowsePython() {
  const QString f = QFileDialog::getOpenFileName(this, tr("python.exe 선택"),
                                                 m_python->text(), tr("실행 파일 (*.exe)"));
  if (!f.isEmpty()) {
    m_python->setText(QDir::toNativeSeparators(f));
    refresh();
  }
}

// ── 등록 ─────────────────────────────────────────────────────────────────

void ClaudeConnectDialog::onRegister() {
  if (!checkInputs())
    return;
  if (!m_desktop->isChecked() && !m_code->isChecked()) {
    log(m_desktop->isEnabled() || m_code->isEnabled()
            ? tr("등록할 앱을 체크하세요.")
            : tr("Claude 가 설치되어 있지 않습니다. [Claude 다운로드] 로 설치한 뒤 "
                 "[다시 확인] 을 누르세요."));
    return;
  }

  bool any = false;
  if (m_desktop->isChecked())
    for (const QString &p : m_desktopPaths)
      any |= writeDesktopConfig(p);
  if (m_code->isChecked())
    any |= registerClaudeCode();

  if (any) {
    log(tr("완료. Claude 를 완전히 종료했다가 다시 실행하면 'autodraft' 도구가 "
           "나타납니다. (Claude Desktop 은 작업 표시줄 트레이 아이콘에서 종료)"));
    if (!m_bridgeOn)
      log(tr("AI 연결이 꺼져 있습니다. 위의 [켜기] 를 눌러 두세요."));
  }
}

// 기존 설정을 보존하고 mcpServers.autodraft 만 추가·교체한다. 원본은 .bak 으로 남긴다.
bool ClaudeConnectDialog::writeDesktopConfig(const QString &path) {
  QJsonObject rootObj;
  QFile in(path);
  if (in.exists()) {
    if (!in.open(QIODevice::ReadOnly)) {
      log(tr("오류: 설정 파일을 읽을 수 없습니다: %1").arg(path));
      return false;
    }
    const QByteArray raw = in.readAll();
    in.close();
    if (!raw.trimmed().isEmpty()) {
      QJsonParseError err;
      const QJsonDocument doc = QJsonDocument::fromJson(raw, &err);
      if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        log(tr("오류: 설정 파일이 올바른 JSON 이 아니라 건드리지 않았습니다: %1 (%2)")
                .arg(path, err.errorString()));
        return false;
      }
      rootObj = doc.object();
    }
    const QString bak = path + QStringLiteral(".bak");
    QFile::remove(bak);
    QFile::copy(path, bak);
  }

  QJsonObject server;
  server.insert(QStringLiteral("command"), serverCommand());
  server.insert(QStringLiteral("args"), QJsonArray::fromStringList(serverArgs()));
  QJsonObject servers = rootObj.value(QStringLiteral("mcpServers")).toObject();
  const bool existed = servers.contains(QLatin1String(kServerName));
  servers.insert(QLatin1String(kServerName), server);
  rootObj.insert(QStringLiteral("mcpServers"), servers);

  QSaveFile out(path);
  if (!out.open(QIODevice::WriteOnly) ||
      out.write(QJsonDocument(rootObj).toJson(QJsonDocument::Indented)) < 0 ||
      !out.commit()) {
    log(tr("오류: 설정 파일을 쓰지 못했습니다: %1").arg(path));
    return false;
  }
  log((existed ? tr("Claude Desktop: 기존 'autodraft' 항목을 갱신했습니다 → %1")
               : tr("Claude Desktop: 'autodraft' 를 추가했습니다 → %1"))
          .arg(path));
  return true;
}

bool ClaudeConnectDialog::registerClaudeCode() {
  QString out;
  // 이미 있으면 지우고 다시 등록 (없을 때 나는 오류는 무시)
  runProcess(m_claudeCli,
             {QStringLiteral("mcp"), QStringLiteral("remove"), QLatin1String(kServerName),
              QStringLiteral("-s"), QStringLiteral("user")},
             30000, &out);

  QStringList args{QStringLiteral("mcp"), QStringLiteral("add"), QStringLiteral("-s"),
                   QStringLiteral("user"), QLatin1String(kServerName),
                   QStringLiteral("--"), serverCommand()};
  args << serverArgs();
  const int code = runProcess(m_claudeCli, args, 30000, &out);
  if (code != 0) {
    log(tr("Claude Code: 등록 실패 (종료 코드 %1)\n%2").arg(code).arg(out.trimmed()));
    return false;
  }
  log(tr("Claude Code: 등록했습니다 (사용자 범위). %1").arg(out.trimmed()));
  return true;
}

// ── 시험·복사 ────────────────────────────────────────────────────────────

// 브리지를 "call ping" 으로 직접 실행해 AutoDraft 와 통하는지 본다
void ClaudeConnectDialog::onTest() {
  if (!checkInputs())
    return;
  if (!m_bridgeOn) {
    log(tr("AI 연결이 꺼져 있습니다. 위의 [켜기] 를 먼저 누르세요."));
    return;
  }
  QStringList args = serverArgs();
  args << QStringLiteral("call") << QStringLiteral("ping");
  QString out;
  const int code = runProcess(serverCommand(), args, 20000, &out);
  if (code == 0)
    log(tr("연결 테스트 성공:\n%1").arg(out.trimmed()));
  else
    log(tr("연결 테스트 실패 (종료 코드 %1)\n%2").arg(code).arg(out.trimmed()));
}

void ClaudeConnectDialog::onCopy() {
  if (!checkInputs())
    return;
  QJsonObject server;
  server.insert(QStringLiteral("command"), serverCommand());
  server.insert(QStringLiteral("args"), QJsonArray::fromStringList(serverArgs()));
  QJsonObject servers;
  servers.insert(QLatin1String(kServerName), server);
  QJsonObject rootObj;
  rootObj.insert(QStringLiteral("mcpServers"), servers);

  QStringList cmd{QStringLiteral("claude mcp add -s user autodraft --"),
                  quoted(serverCommand())};
  for (const QString &a : serverArgs())
    cmd << quoted(a);

  const QString text =
      tr("# Claude Code (터미널)\n%1\n\n# Claude Desktop (claude_desktop_config.json)\n%2")
          .arg(cmd.join(QLatin1Char(' ')),
               QString::fromUtf8(QJsonDocument(rootObj).toJson(QJsonDocument::Indented)));
  QApplication::clipboard()->setText(text);
  log(tr("클립보드에 복사했습니다:\n%1").arg(text));
}

// ── 공용 ─────────────────────────────────────────────────────────────────

// 이벤트 루프를 돌리며 기다린다: 연결 테스트(ping)는 이 앱 안의 AI 연결 서버가
// 답해야 하므로, waitForFinished() 로 UI 스레드를 막으면 교착되어 시간 초과가 난다.
int ClaudeConnectDialog::runProcess(const QString &exe, const QStringList &args,
                                    int timeoutMs, QString *out) {
  QApplication::setOverrideCursor(Qt::WaitCursor);
  setEnabled(false); // 실행 중 버튼 재진입 방지

  // npm 으로 설치한 claude 는 claude.cmd — 배치 파일은 cmd.exe 로 실행해야 한다
  QString program = exe;
  QStringList argv = args;
  const QString suffix = QFileInfo(exe).suffix().toLower();
  if (suffix == QStringLiteral("cmd") || suffix == QStringLiteral("bat")) {
    program = QStringLiteral("cmd.exe");
    argv.prepend(exe);
    argv.prepend(QStringLiteral("/c"));
  }

  QProcess p;
  p.setProcessChannelMode(QProcess::MergedChannels);
  QProcessEnvironment penv = QProcessEnvironment::systemEnvironment();
  penv.insert(QStringLiteral("PYTHONIOENCODING"), QStringLiteral("utf-8"));
  p.setProcessEnvironment(penv);

  QEventLoop loop;
  QTimer timer;
  timer.setSingleShot(true);
  bool failedToStart = false;
  connect(&p, &QProcess::finished, &loop, &QEventLoop::quit);
  connect(&p, &QProcess::errorOccurred, &loop, [&](QProcess::ProcessError e) {
    if (e == QProcess::FailedToStart) {
      failedToStart = true;
      loop.quit();
    }
  });
  connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);

  p.start(program, argv);
  timer.start(timeoutMs);
  if (!failedToStart)
    loop.exec(QEventLoop::ExcludeUserInputEvents);

  int code = -1;
  if (failedToStart) {
    *out = tr("실행하지 못했습니다: %1").arg(exe);
  } else if (p.state() != QProcess::NotRunning) {
    p.kill();
    p.waitForFinished(2000);
    *out = tr("시간 초과 (%1초)").arg(timeoutMs / 1000);
  } else {
    *out = QString::fromUtf8(p.readAll());
    code = p.exitStatus() == QProcess::NormalExit ? p.exitCode() : -1;
  }

  setEnabled(true);
  QApplication::restoreOverrideCursor();
  return code;
}

void ClaudeConnectDialog::log(const QString &line) {
  m_log->appendPlainText(QTime::currentTime().toString(QStringLiteral("[HH:mm:ss] ")) +
                         line);
}
