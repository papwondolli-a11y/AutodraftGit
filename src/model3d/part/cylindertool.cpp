#include "cylindertool.h"

#include "commanddock.h"
#include "iappcontext.h"
#include "inputparser.h"
#include "mygraphicsscene.h"
#include "scenesymbolregistry.h"
#include "snapmanager.h"
#include "tooldefaults.h"

#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QRadioButton>
#include <QTimer>
#include <QVBoxLayout>

// ── 설정창 ──
CylinderDialog::CylinderDialog(const CylinderParams &p, QWidget *parent) : QDialog(parent), m_vertical(p.vertical)
{
    setWindowTitle(tr("원기둥 만들기"));
    QVBoxLayout *lay = new QVBoxLayout(this);
    QFormLayout *form = new QFormLayout();
    m_name = new QLineEdit(p.name, this);
    form->addRow(tr("이름"), m_name);
    QDoubleSpinBox *boxes[3];
    const double vals[3] = {p.d, p.l, p.c};
    for (int i = 0; i < 3; ++i) {
        boxes[i] = new QDoubleSpinBox(this);
        boxes[i]->setDecimals(2);
        boxes[i]->setRange(i == 2 ? 0.0 : 0.01, 100000.0);
        boxes[i]->setValue(vals[i]);
    }
    m_d = boxes[0];
    m_l = boxes[1];
    m_c = boxes[2];
    form->addRow(tr("지름 Ø (mm)"), m_d);
    form->addRow(tr("길이 L (mm)"), m_l);
    QWidget *cRow = new QWidget(this);
    QHBoxLayout *cl = new QHBoxLayout(cRow);
    cl->setContentsMargins(0, 0, 0, 0);
    cl->addWidget(m_c);
    cl->addWidget(new QLabel(tr("0 = 없음"), cRow));
    form->addRow(tr("양 끝 모따기 C"), cRow);
    // 끼워맞춤: 자주 쓰는 축 공차 + 직접 입력
    m_fit = new QComboBox(this);
    m_fit->setEditable(true);
    m_fit->addItems({QString(), QStringLiteral("h6"), QStringLiteral("h7"), QStringLiteral("g6"), QStringLiteral("f7"),
                     QStringLiteral("js6"), QStringLiteral("k6"), QStringLiteral("m6"), QStringLiteral("n6"),
                     QStringLiteral("p6")});
    m_fit->setCurrentText(p.fit);
    QWidget *fRow = new QWidget(this);
    QHBoxLayout *fl = new QHBoxLayout(fRow);
    fl->setContentsMargins(0, 0, 0, 0);
    fl->addWidget(m_fit);
    fl->addWidget(new QLabel(tr("비우면 없음"), fRow));
    form->addRow(tr("끼워맞춤 (바깥 면)"), fRow);
    QWidget *vRow = new QWidget(this);
    QHBoxLayout *vl = new QHBoxLayout(vRow);
    vl->setContentsMargins(0, 0, 0, 0);
    m_outline = new QRadioButton(tr("외형선 (축처럼)"), vRow);
    m_section = new QRadioButton(tr("단면(해칭)"), vRow);
    (p.section ? m_section : m_outline)->setChecked(true);
    vl->addWidget(m_outline);
    vl->addWidget(m_section);
    form->addRow(tr("표시"), vRow);
    lay->addLayout(form);
    QLabel *note = new QLabel(tr("단면 회전체로 등록됩니다 — 부품 배치하면 하우징에 Ø + H7 둥근 구멍이 자동으로 생깁니다."), this);
    note->setWordWrap(true);
    lay->addWidget(note);
    QDialogButtonBox *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(bb, &QDialogButtonBox::accepted, this, &CylinderDialog::onAccept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    lay->addWidget(bb);
}

CylinderParams CylinderDialog::params() const
{
    CylinderParams p;
    p.name = m_name->text().trimmed().isEmpty() ? QStringLiteral("원기둥") : m_name->text().trimmed();
    p.d = m_d->value();
    p.l = m_l->value();
    p.c = m_c->value();
    p.fit = m_fit->currentText().trimmed();
    p.section = m_section->isChecked();
    p.vertical = m_vertical;
    return p;
}

void CylinderDialog::onAccept()
{
    const QString why = CylinderPart::validate(params());
    if (!why.isEmpty()) {
        QMessageBox::warning(this, windowTitle(), why);
        return;                                         // 고칠 때까지 창 유지
    }
    accept();
}

// ── 도구 ──
CylinderTool::CylinderTool(QObject *parent) : AbstractTool(parent) {}

void CylinderTool::activate(MyGraphicsScene *scene)
{
    AbstractTool::activate(scene);
    m_ready = false;
    m_base = 0;
    IAppContext *ctx = getContext();
    if (ctx && ctx->commandDock()) {
        ctx->commandDock()->setToolActive(true);
        ctx->commandDock()->logMessage(tr("CYL3D (원기둥 만들기)"), CommandDock::Command);
    }
    // 설정창은 도구 전환이 끝난 뒤에 (활성화 도중 모달 창을 띄우지 않음)
    QTimer::singleShot(0, this, &CylinderTool::openDialog);
}

void CylinderTool::openDialog()
{
    if (!m_scene)
        return;
    // 도면마다 마지막 값
    ToolDefaults td("Cylinder", m_scene);
    CylinderParams p;
    p.name = td.getString("Name", p.name);
    p.d = td.getDouble("D", p.d);
    p.l = td.getDouble("L", p.l);
    p.c = td.getDouble("C", p.c);
    p.fit = td.getString("Fit", p.fit);
    p.section = td.getBool("Section", p.section);
    p.vertical = td.getBool("Vertical", p.vertical);
    CylinderDialog dlg(p, QApplication::activeWindow());
    if (dlg.exec() != QDialog::Accepted) {
        finishTool();
        return;
    }
    m_params = dlg.params();
    td.put("Name", m_params.name);
    td.put("D", m_params.d);
    td.put("L", m_params.l);
    td.put("C", m_params.c);
    td.put("Fit", m_params.fit);
    td.put("Section", m_params.section);
    m_ready = true;
    showPrompt();
}

void CylinderTool::deactivate()
{
    if (m_scene) {
        m_scene->setGhostPath(QPainterPath(), false);
        m_scene->clearOverlay();
    }
    AbstractTool::deactivate();
}

QString CylinderTool::baseName() const
{
    if (m_base == 1)
        return tr("가운데");
    if (m_base == 2)
        return m_params.vertical ? tr("위 끝") : tr("오른쪽 끝");
    return m_params.vertical ? tr("아래 끝") : tr("왼쪽 끝");
}

void CylinderTool::showPrompt()
{
    IAppContext *ctx = getContext();
    if (!ctx || !ctx->commandDock() || !m_ready)
        return;
    ctx->commandDock()->showInteractivePrompt(
        tr(" %1 Ø%2 × %3 — 기준점(%4 중심)을 지정하세요 [기준점(B)/방향(D) %5] : ")
            .arg(m_params.name)
            .arg(m_params.d)
            .arg(m_params.l)
            .arg(baseName(), m_params.vertical ? tr("세로") : tr("가로")),
        {QStringLiteral("기준점(B)"), QStringLiteral("방향(D)")});
}

void CylinderTool::finishTool()
{
    if (m_scene) {
        m_scene->setGhostPath(QPainterPath(), false);
        m_scene->clearOverlay();
    }
    IAppContext *ctx = getContext();
    if (ctx && ctx->commandDock())
        ctx->commandDock()->setPrompt(QString::fromUtf8(" Command : "));
    emit toolFinished();
}

void CylinderTool::updateGhost(const QPointF &basePos)
{
    if (!m_scene || !m_ready)
        return;
    const QPointF a0 = basePos - CylinderPart::baseOffset(m_params, m_base);
    updateGhostPreview(CylinderPart::ghostPath(m_params).translated(a0));
}

void CylinderTool::placeAt(const QPointF &basePos)
{
    IAppContext *ctx = getContext();
    if (!ctx || !m_scene || !m_ready)
        return;
    const QPointF a0 = basePos - CylinderPart::baseOffset(m_params, m_base);
    QString err;
    const QString uuid = CylinderPart::create(ctx, m_scene, m_params, a0, &err);
    if (ctx->commandDock()) {
        if (uuid.isEmpty())
            ctx->commandDock()->logMessage(err, CommandDock::Warning);
        else
            ctx->commandDock()->logMessage(
                tr("%1 을(를) 만들었습니다 — 단면 회전체로 등록 (부품 배치·투상도·3D 그대로). "
                   "속성 도크에서 지름·길이를 바꿀 수 있습니다.")
                    .arg(m_scene->symbolRegistry()->symbolInfo(uuid).name),
                CommandDock::Info);
    }
    finishTool();
}

void CylinderTool::mousePress(QPointF pos, Qt::MouseButton button)
{
    if (!m_scene)
        return;
    if (button == Qt::RightButton) {
        finishTool();
        return;
    }
    if (button != Qt::LeftButton || !m_ready)
        return;
    IAppContext *ctx = getContext();
    QPointF p = pos;
    if (ctx && ctx->snapManager())
        p = ctx->snapManager()->snapPoint(pos, m_scene, QPointF()).snappedPos;
    placeAt(p);
}

void CylinderTool::mouseMove(QPointF pos)
{
    if (!m_scene || m_scene->views().isEmpty() || !m_ready)
        return;
    IAppContext *ctx = getContext();
    QPointF sp = pos;
    SnapType type = SnapType::None;
    if (ctx && ctx->snapManager()) {
        const SnapManager::SnapResult r = ctx->snapManager()->snapPoint(pos, m_scene, QPointF());
        sp = r.snappedPos;
        type = r.type;
    }
    m_lastPos = sp;
    updateGhost(sp);
    m_scene->setSnapMarker(sp, type);
}

void CylinderTool::keyPress(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape) {
        finishTool();
        return;
    }
    AbstractTool::keyPress(event);
}

bool CylinderTool::processCommand(const QString &command)
{
    const QString c = command.trimmed();
    if (c.isEmpty()) {
        finishTool();
        return true;
    }
    if (!m_ready)
        return false;
    const QString u = c.toUpper();
    if (u == QLatin1String("B") || u.contains(QLatin1String("(B)"))) {
        m_base = (m_base + 1) % 3;
        updateGhost(m_lastPos);
        showPrompt();
        return true;
    }
    if (u == QLatin1String("D") || u.contains(QLatin1String("(D)"))) {
        m_params.vertical = !m_params.vertical;
        if (m_scene)
            ToolDefaults("Cylinder", m_scene).put("Vertical", m_params.vertical);
        updateGhost(m_lastPos);
        showPrompt();
        return true;
    }
    // 좌표 입력: 그 점이 기준점
    IAppContext *ctx = getContext();
    if (ctx && ctx->parser()) {
        QPointF p;
        if (ctx->parser()->parseCoordinate(c, QPointF(0, 0), m_lastPos, false, p)) {
            placeAt(p);
            return true;
        }
    }
    return false;
}
