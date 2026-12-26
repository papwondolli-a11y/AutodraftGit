#include "claudechatdock.h"
#include "claudeconnectdialog.h"

#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QMessageBox>
#include <QMetaObject>
#include <QTimer>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QSaveFile>
#include <QSettings>
#include <QScrollBar>
#include <QStandardPaths>
#include <QTextBrowser>
#include <QUrl>
#include <QVBoxLayout>

namespace {
const char *kCodeUrl = "https://claude.com/claude-code";
const char *kPricingUrl = "https://claude.ai/pricing";

QString esc(const QString &s) {
  return s.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>"));
}

// 도구 입력을 한 줄로 짧게 요약 (예: name=거실, interior=[...])
QString briefInput(const QJsonObject &in) {
  QStringList parts;
  for (auto it = in.begin(); it != in.end() && parts.size() < 3; ++it) {
    QString v;
    if (it->isString())
      v = it->toString();
    else if (it->isDouble())
      v = QString::number(it->toDouble());
    else if (it->isBool())
      v = it->toBool() ? QStringLiteral("true") : QStringLiteral("false");
    else
      v = QStringLiteral("…");
    if (v.size() > 30)
      v = v.left(30) + QStringLiteral("…");
    parts << it.key() + QLatin1Char('=') + v;
  }
  return parts.join(QStringLiteral(", "));
}
} // namespace

ClaudeChatDock::ClaudeChatDock(std::function<bool()> isBridgeOn, QWidget *parent)
    : QDockWidget(tr("Claude 채팅"), parent), m_isBridgeOn(std::move(isBridgeOn)) {
  setObjectName(QStringLiteral("ClaudeChatDock"));
  setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);

  auto *w = new QWidget(this);
  auto *v = new QVBoxLayout(w);
  v->setContentsMargins(6, 6, 6, 6);

  // 유료 플랜 안내 (항상 보임)
  auto *notice = new QLabel(
      tr("<b>유료 플랜 전용</b> — 이 채팅 창은 Claude Code 로 동작하며 Claude <b>Pro·Max "
         "유료 플랜</b>에서만 쓸 수 있습니다. PC 에 Claude Code 가 설치되어 있고 유료 "
         "계정으로 로그인되어 있어야 합니다.<br>무료 계정은 <b>AI &gt; Claude와 나란히 "
         "보기</b>로 Claude Desktop 을 옆에 두고 쓰세요. "
         "<a href=\"%1\">요금제 보기</a>")
          .arg(QLatin1String(kPricingUrl)),
      w);
  notice->setWordWrap(true);
  notice->setOpenExternalLinks(true);
  notice->setTextFormat(Qt::RichText);
  notice->setStyleSheet(QStringLiteral(
      "QLabel{border:1px solid #ff7a1a;border-radius:6px;padding:6px;}"));
  v->addWidget(notice);

  m_status = new QLabel(w);
  m_status->setWordWrap(true);
  m_status->setTextFormat(Qt::RichText);
  m_status->setOpenExternalLinks(false);
  connect(m_status, &QLabel::linkActivated, this, [this](const QString &link) {
    if (link == QStringLiteral("wizard"))
      emit connectWizardRequested();
    else
      QDesktopServices::openUrl(QUrl(link));
  });
  v->addWidget(m_status);

  // 로그인 상태 + 로그인/로그아웃
  auto *ha = new QHBoxLayout;
  m_auth = new QLabel(w);
  m_auth->setWordWrap(true);
  m_auth->setTextFormat(Qt::RichText);
  m_loginBtn = new QPushButton(tr("로그인"), w);
  m_logoutBtn = new QPushButton(tr("로그아웃"), w);
  ha->addWidget(m_auth, 1);
  ha->addWidget(m_loginBtn);
  ha->addWidget(m_logoutBtn);
  v->addLayout(ha);
  connect(m_loginBtn, &QPushButton::clicked, this, &ClaudeChatDock::onLogin);
  connect(m_logoutBtn, &QPushButton::clicked, this, &ClaudeChatDock::onLogout);
  // 도크를 다시 열 때마다 로그인 상태를 새로 확인
  connect(this, &QDockWidget::visibilityChanged, this, [this](bool visible) {
    if (visible && m_authState != Auth::LoggingIn && m_authState != Auth::Checking)
      checkAuth();
  });

  m_view = new QTextBrowser(w);
  m_view->setOpenExternalLinks(true);
  v->addWidget(m_view, 1);

  m_input = new QPlainTextEdit(w);
  m_input->setPlaceholderText(tr("Claude 에게 요청하세요. 예) 32평형 평면도를 그려줘 "
                                 "(Ctrl+Enter 로 보내기)"));
  m_input->setMaximumHeight(90);
  m_input->installEventFilter(this);
  // AutoDraft 전역 키 처리(스페이스→Enter, 방향키→명령 기록)에서 이 입력칸을 뺀다
  m_input->setProperty("noRedirect", true);
  v->addWidget(m_input);

  auto *h = new QHBoxLayout;
  // 모델·속도: data = "모델|effort" (effort 빈 값 = 기본). 바꾸면 다음 요청부터 적용(대화는 이어짐)
  m_model = new QComboBox(w);
  // 모델은 정확한 모델 ID 로 넘긴다. "sonnet" 같은 별칭은 설치된 claude CLI 판에 따라
  // 옛 모델(예: Sonnet 4.6)로 풀릴 수 있어서, 데스크앱과 같은 최신 모델을 쓰도록 고정한다.
  m_model->addItem(tr("Sonnet 5.5 · 빠름"), QStringLiteral("claude-sonnet-5-5|low"));
  m_model->addItem(tr("Sonnet 5.5 · 보통"), QStringLiteral("claude-sonnet-5-5|"));
  m_model->addItem(tr("Opus 5.5 · 정확 (느림)"), QStringLiteral("claude-opus-5-5|"));
  m_model->addItem(tr("Haiku 5.5 · 가장 빠름"), QStringLiteral("claude-haiku-5-5|"));
  m_model->setToolTip(tr("Claude 모델과 생각 깊이.\n"
                         "Sonnet 빠름: 수정·간단한 그리기 (기본)\n"
                         "Opus 정확: 평면도 생성처럼 여러 단계가 얽힌 작업\n"
                         "Haiku: 가장 빠르지만 복잡한 요청은 실수할 수 있음"));
  {
    QSettings st;
    // 예전 별칭 저장값("sonnet|low" 등)은 같은 자리의 새 모델 ID 로 바꿔 읽는다
    QString saved = st.value(QStringLiteral("ai/chatModel"),
                             QStringLiteral("claude-sonnet-5-5|low")).toString();
    const QStringList parts = saved.split(QLatin1Char('|'));
    const QString alias = parts.value(0);
    if (alias == QLatin1String("sonnet") || alias == QLatin1String("opus") ||
        alias == QLatin1String("haiku"))
      saved = QStringLiteral("claude-%1-5-5|%2").arg(alias, parts.value(1));
    const int idx = m_model->findData(saved);
    m_model->setCurrentIndex(idx >= 0 ? idx : 0);
  }
  connect(m_model, &QComboBox::currentIndexChanged, this, [this](int) {
    QSettings().setValue(QStringLiteral("ai/chatModel"), m_model->currentData());
  });
  m_send = new QPushButton(tr("보내기"), w);
  m_stop = new QPushButton(tr("중지"), w);
  m_new = new QPushButton(tr("새 대화"), w);
  h->addWidget(m_send);
  h->addWidget(m_stop);
  h->addStretch(1);
  h->addWidget(m_model);
  h->addWidget(m_new);
  v->addLayout(h);
  setWidget(w);

  connect(m_send, &QPushButton::clicked, this, &ClaudeChatDock::onSend);
  connect(m_stop, &QPushButton::clicked, this, &ClaudeChatDock::onStop);
  connect(m_new, &QPushButton::clicked, this, &ClaudeChatDock::onNewChat);

  setBusy(false);
  refreshStatus();
  checkAuth();
}

ClaudeChatDock::~ClaudeChatDock() {
  for (QProcess *p : {m_proc, m_authProc})
    if (p && p->state() != QProcess::NotRunning) {
      p->kill();
      p->waitForFinished(2000);
    }
}

void ClaudeChatDock::refreshStatus() {
  m_claudeCli = ClaudeConnectDialog::findClaudeCli();
  if (m_claudeCli.isEmpty())
    m_status->setText(tr("<span style='color:#ff6b4a'>✗ Claude Code 를 찾지 못했습니다.</span> "
                         "<a href=\"%1\">설치 안내</a> (설치 후 터미널에서 <b>claude</b> 를 한 번 "
                         "실행해 유료 계정으로 로그인하세요.)")
                          .arg(QLatin1String(kCodeUrl)));
  else
    m_status->setText(tr("<span style='color:#2fbf71'>✓</span> Claude Code: %1")
                          .arg(QDir::toNativeSeparators(m_claudeCli).toHtmlEscaped()));
}

bool ClaudeChatDock::eventFilter(QObject *obj, QEvent *ev) {
  if (obj == m_input && ev->type() == QEvent::KeyPress) {
    auto *ke = static_cast<QKeyEvent *>(ev);
    if ((ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) &&
        (ke->modifiers() & Qt::ControlModifier)) {
      onSend();
      return true;
    }
  }
  return QDockWidget::eventFilter(obj, ev);
}

void ClaudeChatDock::setBusy(bool busy) {
  // 로그인 확인 전(Unknown)에는 보내기를 허용하고, 로그아웃이 확인되면 막는다
  m_send->setEnabled(!busy && m_authState != Auth::LoggedOut &&
                     m_authState != Auth::LoggingIn);
  m_stop->setEnabled(busy);
  m_new->setEnabled(!busy);
  m_model->setEnabled(!busy);
  m_send->setText(busy ? tr("작업 중…") : tr("보내기"));
}

// ── 보내기 ───────────────────────────────────────────────────────────────

// Claude Code 에 넘길 MCP 설정 파일 (autodraft 브리지 하나만)
QString ClaudeChatDock::writeMcpConfig(QString *error) {
  QString cmd;
  QStringList args;
  if (!ClaudeConnectDialog::bridgeServer(&cmd, &args)) {
    *error = tr("AI 브리지(autodraft_mcp)를 찾지 못했습니다. AI > Claude 연결 마법사에서 "
                "확인하세요.");
    return QString();
  }
  QJsonObject server;
  server.insert(QStringLiteral("command"), cmd);
  server.insert(QStringLiteral("args"), QJsonArray::fromStringList(args));
  QJsonObject servers;
  servers.insert(QStringLiteral("autodraft"), server);
  QJsonObject root;
  root.insert(QStringLiteral("mcpServers"), servers);

  const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
                      QStringLiteral("/claude-chat");
  QDir().mkpath(dir);
  const QString path = dir + QStringLiteral("/mcp.json");
  QSaveFile f(path);
  if (!f.open(QIODevice::WriteOnly) || f.write(QJsonDocument(root).toJson()) < 0 ||
      !f.commit()) {
    *error = tr("설정 파일을 쓰지 못했습니다: %1").arg(path);
    return QString();
  }
  return path;
}

void ClaudeChatDock::onSend() {
  const QString text = m_input->toPlainText().trimmed();
  if (text.isEmpty() || (m_proc && m_proc->state() != QProcess::NotRunning))
    return;

  refreshStatus();
  if (m_claudeCli.isEmpty()) {
    appendInfo(tr("Claude Code 가 설치되어 있지 않습니다. 이 채팅 창은 Claude 유료 플랜"
                  "(Pro·Max)과 Claude Code 가 필요합니다. 무료 계정은 AI > Claude와 나란히 "
                  "보기를 쓰세요."),
               QStringLiteral("#ff6b4a"));
    return;
  }
  if (m_isBridgeOn && !m_isBridgeOn()) {
    emit bridgeEnableRequested();
    if (m_isBridgeOn && !m_isBridgeOn()) {
      appendInfo(tr("AI 연결을 켜지 못했습니다. 제목 표시줄의 Ai 버튼을 확인하세요."),
                 QStringLiteral("#ff6b4a"));
      return;
    }
  }
  QString err;
  const QString mcp = writeMcpConfig(&err);
  if (mcp.isEmpty()) {
    appendInfo(err, QStringLiteral("#ff6b4a"));
    return;
  }

  QStringList args{
      QStringLiteral("-p"),
      QStringLiteral("--output-format"), QStringLiteral("stream-json"),
      QStringLiteral("--verbose"),
      QStringLiteral("--mcp-config"), mcp,
      QStringLiteral("--strict-mcp-config"),
      // autodraft 도구만 묻지 않고 쓰게 하고, 그 밖의 권한이 필요한 동작은 거부
      QStringLiteral("--allowedTools"), QStringLiteral("mcp__autodraft"),
      QStringLiteral("--permission-mode"), QStringLiteral("dontAsk"),
      // Claude Code 기본 도구(Bash·Edit 등)는 끈다 → 도구 설명이 줄고 ToolSearch 왕복이 없어져 빨라진다
      QStringLiteral("--tools"), QString(),
      QStringLiteral("--append-system-prompt"),
      QStringLiteral("You are running inside the AutoDraft CAD app's chat panel. Use the "
                     "autodraft MCP tools to draw and edit the drawing. Reply briefly, in "
                     "the user's language. Draw into the drawing that is already open (do not call "
                     "new_drawing unless asked) and never change its drawing scale "
                     "(set_drawing_scale) unless the user explicitly asks; to see small parts, "
                     "zoom with screenshot region instead.\n"
                     "Be fast: the message starts with the current selection (object ids, shaft "
                     "segment) — use it directly instead of calling get_context or ping again. "
                     "For a small edit (change a value, delete, move, edit one shaft segment) call the "
                     "one tool that does it (edit_entity, erase_entities, move_entities, edit_shaft) "
                     "and answer in one short line; skip the screenshot check. "
                     "Changing doors or windows, build_plan, create_room, delete_group and other "
                     "redraws are NOT small edits: after them check the returned values (warnings, "
                     "openings[].wallPosMode, or get_records) and a zoomed screenshot before saying "
                     "it is done; if a requested value was not applied, say so. "
                     "Otherwise take a screenshot only after drawing something new and large, or "
                     "when the user asks.")};
  {
    const QStringList me = m_model->currentData().toString().split(QLatin1Char('|'));
    if (!me.value(0).isEmpty())
      args << QStringLiteral("--model") << me.value(0);
    if (!me.value(1).isEmpty())
      args << QStringLiteral("--effort") << me.value(1);
  }
  if (!m_sessionId.isEmpty())
    args << QStringLiteral("--resume") << m_sessionId;

  const QString work = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
                       QStringLiteral("/claude-chat");

  m_proc = new QProcess(this);
  m_proc->setWorkingDirectory(work);
  m_proc->setProcessEnvironment(cleanEnvironment());
  connect(m_proc, &QProcess::readyReadStandardOutput, this, &ClaudeChatDock::onReadyRead);
  connect(m_proc, &QProcess::readyReadStandardError, this,
          [this] { m_stderr += m_proc->readAllStandardError(); });
  connect(m_proc, &QProcess::finished, this,
          [this](int code, QProcess::ExitStatus) { onFinished(code); });
  connect(m_proc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
    if (e == QProcess::FailedToStart) {
      appendInfo(tr("Claude Code 를 실행하지 못했습니다: %1").arg(m_claudeCli),
                 QStringLiteral("#ff6b4a"));
      setBusy(false);
    }
  });

  m_buffer.clear();
  m_stderr.clear();
  m_gotResult = false;
  appendUser(text);
  m_input->clear();

  // 지금 선택·클릭 상황을 요청 앞에 붙인다 → Claude 가 get_context 를 부르지 않아도 됨
  QString prompt = text;
  const QString ctx = m_context ? m_context() : QString();
  if (!ctx.isEmpty()) {
    appendInfo(tr("첨부: %1").arg(ctx));
    prompt = QStringLiteral("[AutoDraft 상황 — 사용자가 지금 보고 고른 것(최신). 여기 있는 id 를 바로 쓰고, "
                            "좌표·속성이 더 필요할 때만 get_context 를 호출]\n%1\n\n%2")
                 .arg(ctx, text);
  }
  setBusy(true);
  m_clock.start();

  startClaude(m_proc, args);
  // 요청문은 표준 입력으로 넘긴다 (명령줄 따옴표·한글 문제 없음)
  m_proc->write(prompt.toUtf8());
  m_proc->closeWriteChannel();
}

void ClaudeChatDock::onStop() {
  if (m_proc && m_proc->state() != QProcess::NotRunning) {
    m_proc->kill();
    appendInfo(tr("중지했습니다."));
  }
}

void ClaudeChatDock::onNewChat() {
  m_sessionId.clear();
  m_view->clear();
  appendInfo(tr("새 대화를 시작합니다."));
}

// ── 출력 처리 (stream-json: 한 줄에 JSON 하나) ────────────────────────────

void ClaudeChatDock::onReadyRead() {
  m_buffer += m_proc->readAllStandardOutput();
  int nl;
  while ((nl = m_buffer.indexOf('\n')) >= 0) {
    const QByteArray line = m_buffer.left(nl).trimmed();
    m_buffer.remove(0, nl + 1);
    if (!line.isEmpty())
      handleLine(line);
  }
}

void ClaudeChatDock::handleLine(const QByteArray &line) {
  const QJsonDocument doc = QJsonDocument::fromJson(line);
  if (!doc.isObject())
    return;
  const QJsonObject o = doc.object();
  const QString type = o.value(QStringLiteral("type")).toString();

  if (o.contains(QStringLiteral("session_id")))
    m_sessionId = o.value(QStringLiteral("session_id")).toString();

  if (type == QStringLiteral("assistant")) {
    const QJsonArray content =
        o.value(QStringLiteral("message")).toObject().value(QStringLiteral("content")).toArray();
    for (const QJsonValue &c : content) {
      const QJsonObject b = c.toObject();
      const QString bt = b.value(QStringLiteral("type")).toString();
      if (bt == QStringLiteral("text")) {
        appendClaude(b.value(QStringLiteral("text")).toString());
      } else if (bt == QStringLiteral("tool_use")) {
        QString name = b.value(QStringLiteral("name")).toString();
        // Claude Code 내부 도구(ToolSearch 등)는 사용자에게 의미가 없어 숨긴다
        if (!name.startsWith(QStringLiteral("mcp__autodraft__")))
          continue;
        name.remove(QStringLiteral("mcp__autodraft__"));
        appendInfo(tr("▸ %1  %2")
                       .arg(name, briefInput(b.value(QStringLiteral("input")).toObject())));
      }
    }
  } else if (type == QStringLiteral("user")) {
    const QJsonArray content =
        o.value(QStringLiteral("message")).toObject().value(QStringLiteral("content")).toArray();
    for (const QJsonValue &c : content) {
      const QJsonObject b = c.toObject();
      if (b.value(QStringLiteral("type")).toString() == QStringLiteral("tool_result") &&
          b.value(QStringLiteral("is_error")).toBool()) {
        QString msg;
        const QJsonValue cv = b.value(QStringLiteral("content"));
        if (cv.isString())
          msg = cv.toString();
        else
          for (const QJsonValue &x : cv.toArray())
            msg += x.toObject().value(QStringLiteral("text")).toString();
        appendInfo(tr("  도구 오류: %1").arg(msg.left(200)), QStringLiteral("#ff6b4a"));
      }
    }
  } else if (type == QStringLiteral("result")) {
    m_gotResult = true;
    const bool isError = o.value(QStringLiteral("is_error")).toBool() ||
                         o.value(QStringLiteral("subtype")).toString() != QStringLiteral("success");
    if (isError) {
      const QString res = o.value(QStringLiteral("result")).toString();
      appendInfo(tr("오류: %1").arg(res), QStringLiteral("#ff6b4a"));
      if (res.contains(QStringLiteral("login"), Qt::CaseInsensitive) ||
          res.contains(QStringLiteral("logged in"), Qt::CaseInsensitive))
        QMetaObject::invokeMethod(this, &ClaudeChatDock::checkAuth, Qt::QueuedConnection);
      appendInfo(tr("로그인·요금제 문제라면: 위의 [로그인] 으로 유료 계정(Pro·Max)에 "
                    "로그인하세요. 이 채팅 창은 무료 계정에서는 동작하지 않습니다."),
                 QStringLiteral("#ff7a1a"));
    } else {
      appendInfo(tr("완료 (%1초)").arg(m_clock.elapsed() / 1000));
    }
  }
}

void ClaudeChatDock::onFinished(int exitCode) {
  if (!m_buffer.trimmed().isEmpty())
    handleLine(m_buffer.trimmed());
  m_buffer.clear();
  if (!m_gotResult && exitCode != 0) {
    const QString err = QString::fromUtf8(m_stderr).trimmed();
    if (!err.isEmpty())
      appendInfo(tr("Claude Code 오류: %1").arg(err.right(400)), QStringLiteral("#ff6b4a"));
  }
  m_proc->deleteLater();
  m_proc = nullptr;
  setBusy(false);
  m_input->setFocus();
}

// ── 로그인 ───────────────────────────────────────────────────────────────

QProcessEnvironment ClaudeChatDock::cleanEnvironment() {
  // AutoDraft 가 Claude 세션 안에서 실행됐다면(예: Claude 가 앱을 띄움) 그 세션 전용
  // 환경 변수가 상속된다. 그대로 넘기면 Claude Code 가 사용자의 로그인 정보 대신 그
  // 세션의 내부 설정을 써서 "Not logged in" 이 난다 — 깨끗한 사용자 환경으로 실행한다.
  QProcessEnvironment penv = QProcessEnvironment::systemEnvironment();
  const bool inherited = penv.contains(QStringLiteral("CLAUDECODE")) ||
                         penv.contains(QStringLiteral("CLAUDE_CODE_ENTRYPOINT"));
  for (const QString &k : penv.keys()) {
    if (k == QStringLiteral("CLAUDECODE") || k == QStringLiteral("CLAUDE_PID") ||
        k.startsWith(QStringLiteral("CLAUDE_CODE_")) ||
        k.startsWith(QStringLiteral("CLAUDE_AGENT_SDK_")) ||
        (inherited && k == QStringLiteral("ANTHROPIC_BASE_URL")))
      penv.remove(k);
  }
  return penv;
}

void ClaudeChatDock::startClaude(QProcess *proc, const QStringList &args) {
  QString program = m_claudeCli;
  QStringList argv = args;
  const QString suffix = QFileInfo(program).suffix().toLower();
  if (suffix == QStringLiteral("cmd") || suffix == QStringLiteral("bat")) {
    argv.prepend(program);
    argv.prepend(QStringLiteral("/c"));
    program = QStringLiteral("cmd.exe");
  }
  proc->start(program, argv);
}

void ClaudeChatDock::updateAuthUi() {
  const bool haveCli = !m_claudeCli.isEmpty();
  QString text;
  switch (m_authState) {
  case Auth::Unknown:
    text = haveCli ? tr("로그인 상태 확인 전") : QString();
    break;
  case Auth::Checking:
    text = tr("로그인 상태 확인 중…");
    break;
  case Auth::LoggedIn:
    text = tr("<span style='color:#2fbf71'>✓ 로그인됨</span> %1").arg(m_authDetail.toHtmlEscaped());
    break;
  case Auth::LoggedOut:
    text = tr("<span style='color:#ff6b4a'>✗ 로그인이 필요합니다.</span> [로그인] 을 누르면 "
              "브라우저에서 Claude 유료 계정(Pro·Max)으로 로그인합니다.");
    break;
  case Auth::LoggingIn:
    text = tr("<span style='color:#ff7a1a'>브라우저에서 로그인을 마쳐 주세요…</span> "
              "끝나면 자동으로 확인합니다.");
    break;
  }
  m_auth->setText(text);
  m_auth->setVisible(haveCli);
  m_loginBtn->setVisible(haveCli && (m_authState == Auth::LoggedOut ||
                                     m_authState == Auth::LoggingIn));
  m_loginBtn->setText(m_authState == Auth::LoggingIn ? tr("취소") : tr("로그인"));
  m_logoutBtn->setVisible(haveCli && m_authState == Auth::LoggedIn);
  setBusy(m_proc && m_proc->state() != QProcess::NotRunning);
}

// claude auth status (JSON) — {"loggedIn":bool, "email":..., "subscriptionType":...}
void ClaudeChatDock::checkAuth() {
  refreshStatus();
  if (m_claudeCli.isEmpty() || (m_authProc && m_authProc->state() != QProcess::NotRunning)) {
    updateAuthUi();
    return;
  }
  m_authState = Auth::Checking;
  updateAuthUi();

  auto *p = new QProcess(this);
  m_authProc = p;
  p->setProcessEnvironment(cleanEnvironment());
  connect(p, &QProcess::finished, this, [this, p](int, QProcess::ExitStatus) {
    const QJsonObject o = QJsonDocument::fromJson(p->readAllStandardOutput().trimmed()).object();
    if (o.value(QStringLiteral("loggedIn")).toBool()) {
      m_authState = Auth::LoggedIn;
      QStringList d;
      // 이메일은 화면에 표시하지 않는다(화면 녹화·캡처 때 노출 방지).
      // 개인 계정은 조직명도 "이메일's Organization" 꼴이라 '@' 가 든 값은 함께 숨긴다.
      for (const char *k : {"subscriptionType", "orgName"}) {
        const QString v = o.value(QLatin1String(k)).toString();
        if (!v.isEmpty() && !v.contains(QLatin1Char('@')))
          d << v;
      }
      m_authDetail = d.isEmpty() ? QString() : QStringLiteral("(%1)").arg(d.join(QStringLiteral(" · ")));
    } else {
      m_authState = o.contains(QStringLiteral("loggedIn")) ? Auth::LoggedOut : Auth::Unknown;
    }
    p->deleteLater();
    if (m_authProc == p)
      m_authProc = nullptr;
    updateAuthUi();
  });
  connect(p, &QProcess::errorOccurred, this, [this, p](QProcess::ProcessError e) {
    if (e != QProcess::FailedToStart)
      return;
    m_authState = Auth::Unknown;
    p->deleteLater();
    if (m_authProc == p)
      m_authProc = nullptr;
    updateAuthUi();
  });
  startClaude(p, {QStringLiteral("auth"), QStringLiteral("status"), QStringLiteral("--json")});
}

// claude auth login: 사용자의 기본 브라우저에 claude.ai 로그인 페이지가 열린다.
// 비밀번호는 브라우저에서만 입력되고 AutoDraft 는 보지 않는다. 끝나면 상태를 다시 확인한다.
void ClaudeChatDock::onLogin() {
  if (m_authState == Auth::LoggingIn) { // [취소]
    if (m_authProc)
      m_authProc->kill();
    return;
  }
  refreshStatus();
  if (m_claudeCli.isEmpty() || (m_authProc && m_authProc->state() != QProcess::NotRunning))
    return;

  auto *p = new QProcess(this);
  m_authProc = p;
  p->setProcessEnvironment(cleanEnvironment());
  p->setProcessChannelMode(QProcess::MergedChannels);
  m_authState = Auth::LoggingIn;
  updateAuthUi();
  appendInfo(tr("브라우저에 Claude 로그인 페이지를 엽니다. 유료 계정(Pro·Max)으로 로그인하세요."));

  connect(p, &QProcess::finished, this, [this, p](int code, QProcess::ExitStatus st) {
    const QString out = QString::fromUtf8(p->readAll()).trimmed();
    p->deleteLater();
    if (m_authProc == p)
      m_authProc = nullptr;
    if (st != QProcess::NormalExit)
      appendInfo(tr("로그인을 취소했습니다."));
    else if (code != 0 && !out.isEmpty())
      appendInfo(tr("로그인 실패: %1").arg(out.right(300)), QStringLiteral("#ff6b4a"));
    checkAuth();
  });
  connect(p, &QProcess::errorOccurred, this, [this, p](QProcess::ProcessError e) {
    if (e != QProcess::FailedToStart)
      return;
    appendInfo(tr("Claude Code 를 실행하지 못했습니다: %1").arg(m_claudeCli),
               QStringLiteral("#ff6b4a"));
    p->deleteLater();
    if (m_authProc == p)
      m_authProc = nullptr;
    m_authState = Auth::Unknown;
    updateAuthUi();
  });
  startClaude(p, {QStringLiteral("auth"), QStringLiteral("login"), QStringLiteral("--claudeai")});
  p->closeWriteChannel();
  // 10분 안에 끝나지 않으면 정리 (브라우저를 닫아 버린 경우 등)
  QTimer::singleShot(10 * 60 * 1000, p, [p] {
    if (p->state() != QProcess::NotRunning)
      p->kill();
  });
}

void ClaudeChatDock::onLogout() {
  if (QMessageBox::question(this, tr("로그아웃"),
                            tr("Claude Code 에서 로그아웃할까요?\n터미널의 claude 도 함께 "
                               "로그아웃됩니다.")) != QMessageBox::Yes)
    return;
  auto *p = new QProcess(this);
  p->setProcessEnvironment(cleanEnvironment());
  connect(p, &QProcess::finished, this, [this, p](int, QProcess::ExitStatus) {
    p->deleteLater();
    appendInfo(tr("로그아웃했습니다."));
    checkAuth();
  });
  startClaude(p, {QStringLiteral("auth"), QStringLiteral("logout")});
}

// ── 표시 ─────────────────────────────────────────────────────────────────

void ClaudeChatDock::appendHtml(const QString &html) {
  m_view->append(html);
  m_view->verticalScrollBar()->setValue(m_view->verticalScrollBar()->maximum());
}

void ClaudeChatDock::appendUser(const QString &text) {
  appendHtml(QStringLiteral("<p style='margin-top:10px'><b style='color:#4fb3e8'>%1</b><br>%2</p>")
                 .arg(tr("나"), esc(text)));
}

void ClaudeChatDock::appendClaude(const QString &text) {
  appendHtml(QStringLiteral("<p><b style='color:#ff7a1a'>Claude</b><br>%1</p>").arg(esc(text)));
}

void ClaudeChatDock::appendInfo(const QString &text, const QString &color) {
  appendHtml(QStringLiteral("<div style='color:%1;font-size:small'>%2</div>")
                 .arg(color.isEmpty() ? QStringLiteral("gray") : color, esc(text)));
}
