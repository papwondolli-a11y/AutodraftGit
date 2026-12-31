#include "pulleydialog.h"
#include "pulleypreview.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QScreen>
#include <QSpinBox>
#include <QTextBrowser>
#include <QToolButton>
#include <QVBoxLayout>

using namespace pulley;

namespace {

const QSize kThumbSize(76, 84);     // 형 그림 단추의 그림 크기

// 형 그림 단추의 테두리: 고를 수 있는 형 = 흰색, 선택된 형 = 파란색 (둘 다 바탕은 연한 파란색), KS 표에 없는 형 = 가는 회색
//   굵기가 달라도 그림이 움직이지 않게 테두리 + 안쪽 여백의 합을 모두 5px 로 맞춘다
const char kFormButtonStyle[] =
    "QToolButton { background: #cfe2fa; border: 3px solid #ffffff; border-radius: 4px; padding: 2px; }"
    "QToolButton:hover { background: #e0edfd; }"
    "QToolButton:disabled { background: #bdbdbd; border: 1px solid #a6a6a6; padding: 4px; }"
    "QToolButton:checked { background: #cfe2fa; border: 3px solid #1565e0; padding: 2px; }";

QString hubPosText(HubPos p)
{
    switch (p) {
    case HubPos::FormI:   return QObject::tr("I형: 왼쪽 돌출");
    case HubPos::FormII:  return QObject::tr("II형: 왼쪽 돌출, 오른쪽 들어감");
    case HubPos::FormIII: return QObject::tr("III형: 양쪽 맞춤");
    case HubPos::FormIV:  return QObject::tr("IV형: 오른쪽 들어감");
    case HubPos::FormV:   return QObject::tr("V형: 양쪽 들어감");
    case HubPos::Offset:  return QObject::tr("직접 입력");
    default:              return QObject::tr("가운데");
    }
}

// 보스 한쪽 끝이 림 끝면에서 얼마나 나오고 들어갔는지
QString projectionText(double v)
{
    if (qAbs(v) < 1e-6)
        return QObject::tr("맞춤");
    const QString mm = QString::number(qAbs(v), 'g', 6);
    return v > 0.0 ? QObject::tr("돌출 %1").arg(mm) : QObject::tr("들어감 %1").arg(mm);
}

// KS 표에 없는 형의 흐린 그림: 실제 치수가 없으므로 그 형의 특징만 보이는 가짜 길이를 쓴다
Spec sampleOfForm(Spec s, HubPos form, double width)
{
    double len = 1.0, out = 0.0;    // 풀리 폭에 대한 비율: 보스 길이·왼쪽 돌출
    switch (form) {
    case HubPos::FormI:  len = 1.35; out = 0.35;    break;
    case HubPos::FormII: len = 1.0;  out = 0.25;    break;
    case HubPos::FormIV: len = 0.75; out = 0.0;     break;
    case HubPos::FormV:  len = 0.75; out = -0.125;  break;
    default:                                        break;
    }
    s.hubPos = HubPos::Offset;
    s.hubLen = len * width;
    s.hubOut = out * width;
    s.hubFlip = false;
    return s;
}

} // namespace

QDoubleSpinBox *PulleyDialog::makeSpin(double lo, double hi, double v, double step)
{
    QDoubleSpinBox *s = new QDoubleSpinBox(this);
    s->setRange(lo, hi);
    s->setDecimals(1);
    s->setSingleStep(step);
    s->setValue(v);
    s->setSuffix(tr(" mm"));
    connect(s, &QDoubleSpinBox::valueChanged, this, &PulleyDialog::recalc);
    return s;
}

PulleyDialog::PulleyDialog(LayerManager *mgr, QWidget *parent) : QDialog(parent)
{
    setWindowTitle(tr("V벨트 풀리 — 단면 배치"));
    m_updating = true;                          // 위젯을 다 만들 때까지 recalc 막기

    // ── 홈 ──
    m_type = new QComboBox(this);
    const QVector<VPulleyGroove> &table = kVPulleyGrooves();
    for (int i = 0; i < table.size(); ++i)
        m_type->addItem(tr("%1 형").arg(table.at(i).type), table.at(i).type);
    m_dp = makeSpin(20.0, 3000.0, 125.0, 1.0);
    m_count = new QSpinBox(this);
    m_count->setRange(1, 12);
    m_count->setValue(2);
    QGroupBox *grooveBox = new QGroupBox(tr("홈 (일반 V벨트)"), this);
    QFormLayout *fg = new QFormLayout(grooveBox);
    fg->addRow(tr("홈 형"), m_type);
    fg->addRow(tr("호칭지름 dp"), m_dp);
    fg->addRow(tr("홈 수"), m_count);

    // ── 본체 ──
    m_bore = makeSpin(1.0, 500.0, 25.0, 1.0);
    m_keyway = new QCheckBox(tr("KS 평행키"), this);
    m_keyway->setChecked(true);
    m_body = new QComboBox(this);
    m_body->addItem(tr("자동"), int(BodyMode::Auto));
    m_body->addItem(tr("평판형"), int(BodyMode::Flat));
    m_body->addItem(tr("웹형"), int(BodyMode::Web));
    m_hubLen = makeSpin(0.0, 2000.0, 0.0, 1.0);
    m_hubLen->setSpecialValueText(tr("= 풀리 폭"));
    m_hubPos = new QComboBox(this);
    m_hubPos->setToolTip(tr("KS B 1400 표 9 가 그 크기에 허용하는 형만 나옵니다. 표에 없는 크기는 가운데 또는 직접 입력을 씁니다."));
    m_hubOut = makeSpin(-1000.0, 1000.0, 0.0, 1.0);
    m_hubOut->setDecimals(2);
    m_hubOut->setToolTip(tr("보스 왼쪽 끝이 림에서 나온 길이. 음수면 안쪽으로 들어갑니다. (보스 위치가 '직접 입력'일 때만 바꿀 수 있음)"));
    m_hubFlip = new QCheckBox(tr("좌우 뒤집기"), this);
    m_auto = new QCheckBox(tr("보스·웹·림 치수 자동"), this);
    m_auto->setToolTip(tr("KS B 1400 표 9 에 있는 크기는 보스 지름·길이와 림 안지름을 KS 값으로 정합니다.\n"
                          "표에 없는 크기와 웹 두께는 추천값입니다."));
    m_auto->setChecked(true);
    m_hubDia   = makeSpin(0.0, 2000.0, 0.0, 1.0);
    m_webThk   = makeSpin(0.0, 1000.0, 0.0, 0.5);
    m_rimInner = makeSpin(0.0, 3000.0, 0.0, 1.0);
    m_webThk->setSpecialValueText(tr("없음"));
    QGroupBox *bodyBox = new QGroupBox(tr("본체"), this);
    QFormLayout *fb = new QFormLayout(bodyBox);
    fb->addRow(tr("축 구멍 지름"), m_bore);
    fb->addRow(tr("키홈"), m_keyway);
    fb->addRow(tr("본체 형식"), m_body);
    fb->addRow(tr("보스 길이"), m_hubLen);
    fb->addRow(tr("보스 위치"), m_hubPos);
    fb->addRow(tr("왼쪽 돌출 s1"), m_hubOut);
    fb->addRow(QString(), m_hubFlip);
    fb->addRow(m_auto);
    fb->addRow(tr("보스 지름"), m_hubDia);
    fb->addRow(tr("웹 두께"), m_webThk);
    fb->addRow(tr("림 안지름"), m_rimInner);

    // ── 치수선 ──
    m_dims = new QCheckBox(tr("단면 각 부분에 치수 넣기"), this);
    m_dims->setChecked(true);
    m_dimGap  = makeSpin(0.0, 1000.0, 8.0, 1.0);
    m_dimStep = makeSpin(0.1, 1000.0, 7.0, 1.0);
    m_dimGap->setToolTip(tr("축척 1 기준 값 — 도면 축척만큼 곱해 씁니다."));
    m_dimStep->setToolTip(m_dimGap->toolTip());
    QGroupBox *dimBox = new QGroupBox(tr("치수선"), this);
    QFormLayout *fd = new QFormLayout(dimBox);
    fd->addRow(m_dims);
    fd->addRow(tr("첫 치수선까지 거리"), m_dimGap);
    fd->addRow(tr("치수선 단 간격"), m_dimStep);
    connect(m_dims, &QCheckBox::toggled, m_dimGap, &QWidget::setEnabled);
    connect(m_dims, &QCheckBox::toggled, m_dimStep, &QWidget::setEnabled);

    // ── 레이어 ──
    m_layers = new LayerSelectBox(mgr, this);
    connect(m_dims, &QCheckBox::toggled, m_layers, &LayerSelectBox::setDimEnabled);

    // ── 미리보기 + 결과 ──
    m_preview = new PulleyPreview(this);
    m_info = new QTextBrowser(this);
    m_info->setMaximumHeight(210);
    m_info->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    QVBoxLayout *left = new QVBoxLayout;
    left->addWidget(grooveBox);
    left->addWidget(bodyBox);
    left->addWidget(dimBox);
    left->addWidget(m_layers);
    left->addStretch(1);
    // 보스 위치를 그림으로 고르는 단추
    QButtonGroup *formGroup = new QButtonGroup(this);
    QHBoxLayout *forms = new QHBoxLayout;
    const QList<HubPos> all{HubPos::FormI, HubPos::FormII, HubPos::FormIII, HubPos::FormIV, HubPos::FormV, HubPos::Center};
    for (int i = 0; i < all.size(); ++i) {
        QToolButton *b = new QToolButton(this);
        b->setCheckable(true);
        b->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        b->setIconSize(kThumbSize);
        b->setStyleSheet(QLatin1String(kFormButtonStyle));
        b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        const QString form = hubFormName(all.at(i));
        b->setText(form.isEmpty() ? tr("가운데") : tr("%1형").arg(form));
        b->setToolTip(hubPosText(all.at(i)));
        formGroup->addButton(b, int(all.at(i)));
        forms->addWidget(b);
        m_formButtons << b;
    }
    connect(formGroup, &QButtonGroup::idClicked, this, &PulleyDialog::onFormButton);
    QVBoxLayout *right = new QVBoxLayout;
    right->addWidget(new QLabel(tr("보스 위치 (흐린 것은 이 크기의 KS 표에 없는 형)"), this));
    right->addLayout(forms);
    right->addWidget(m_preview, 1);
    right->addWidget(m_info);
    QHBoxLayout *top = new QHBoxLayout;
    top->addLayout(left);
    top->addLayout(right, 1);

    QLabel *hint = new QLabel(tr("측면도는 배치 후 메뉴 <b>3D 기계용 &gt; 투상도 만들기</b>로 만듭니다."), this);
    QDialogButtonBox *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    bb->button(QDialogButtonBox::Ok)->setText(tr("배치"));
    bb->button(QDialogButtonBox::Cancel)->setText(tr("취소"));
    connect(bb, &QDialogButtonBox::accepted, this, &PulleyDialog::onAccept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    QHBoxLayout *bottom = new QHBoxLayout;
    bottom->addWidget(hint, 1);
    bottom->addWidget(bb);
    QVBoxLayout *root = new QVBoxLayout(this);
    root->addLayout(top, 1);
    root->addLayout(bottom);

    connect(m_type, &QComboBox::currentIndexChanged, this, &PulleyDialog::onTypeChanged);
    connect(m_body, &QComboBox::currentIndexChanged, this, &PulleyDialog::recalc);
    connect(m_count, &QSpinBox::valueChanged, this, &PulleyDialog::recalc);
    connect(m_keyway, &QCheckBox::toggled, this, &PulleyDialog::recalc);
    connect(m_auto, &QCheckBox::toggled, this, &PulleyDialog::onAutoToggled);
    connect(m_hubPos, &QComboBox::activated, this, &PulleyDialog::onHubPosChosen);
    connect(m_hubFlip, &QCheckBox::toggled, this, &PulleyDialog::recalc);

    // 작은 화면에서는 창이 화면 밖으로 나가지 않게 높이를 줄인다
    const QScreen *scr = screen();
    resize(1040, scr ? qMin(820, scr->availableGeometry().height() - 60) : 820);
    m_updating = false;
    recalc();
}

void PulleyDialog::setInitial(const Spec &s, bool autoSize)
{
    m_updating = true;
    const int i = m_type->findData(s.type);
    m_type->setCurrentIndex(i >= 0 ? i : 0);
    updateGrooveLimit();
    m_dp->setValue(s.dp);
    m_count->setValue(s.grooves);
    m_bore->setValue(s.bore);
    m_keyway->setChecked(s.keyway);
    m_body->setCurrentIndex(qMax(0, m_body->findData(int(s.body))));
    m_hubLen->setValue(s.hubLen);
    m_hubDia->setValue(s.hubDia);
    m_webThk->setValue(s.webThk);
    m_rimInner->setValue(s.rimInnerDia);
    m_auto->setChecked(autoSize);
    m_hubOut->setValue(s.hubOut);
    m_hubFlip->setChecked(s.hubFlip);
    // 저장된 위치를 이 크기에서 아직 쓸 수 있으면 그대로, 아니면 기본값
    const QList<HubPos> choices = hubChoices();
    m_hubPos->clear();
    if (choices.contains(s.hubPos)) {
        m_hubPos->addItem(hubPosText(s.hubPos), int(s.hubPos));
        m_posDefault = (s.hubPos == choices.first());
    }
    m_sizeId = sizeId();
    m_posBeforeManual = HubPos::Auto;
    m_updating = false;
    m_ksBody = false;                          // 저장된 보스 길이를 KS 값으로 오해해 지우지 않게
    recalc();
}

void PulleyDialog::setDimensionOptions(bool on, double gap, double step)
{
    m_dims->setChecked(on);
    m_dimGap->setValue(gap);
    m_dimStep->setValue(step);
    m_dimGap->setEnabled(on);
    m_dimStep->setEnabled(on);
    m_layers->setDimEnabled(on);
}

void PulleyDialog::setLayers(const DraftLayers &l) { m_layers->setLayers(l); }
DraftLayers PulleyDialog::layers() const { return m_layers->layers(); }

Spec PulleyDialog::spec() const
{
    Spec s;
    s.type        = m_type->currentData().toString();
    s.dp          = m_dp->value();
    s.grooves     = m_count->value();
    s.bore        = m_bore->value();
    s.keyway      = m_keyway->isChecked();
    s.body        = BodyMode(m_body->currentData().toInt());
    s.hubLen      = m_hubLen->value();
    s.hubDia      = m_hubDia->value();
    s.webThk      = m_webThk->value();
    s.rimInnerDia = m_rimInner->value();
    s.hubPos      = hubPos();
    s.hubOut      = m_hubOut->value();
    s.hubFlip     = m_hubFlip->isChecked();
    return s;
}

bool PulleyDialog::autoSize() const { return m_auto->isChecked(); }
bool PulleyDialog::dimensions() const { return m_dims->isChecked(); }
double PulleyDialog::dimGap() const { return m_dimGap->value(); }
double PulleyDialog::dimStep() const { return m_dimStep->value(); }

void PulleyDialog::updateGrooveLimit()
{
    const int i = vPulleyGrooveIndex(m_type->currentData().toString());
    const bool single = i >= 0 && kVPulleyGrooves().at(i).e <= 0.0;
    m_count->setMaximum(single ? 1 : 12);
    m_count->setToolTip(single ? tr("이 형은 홈 사이 피치 규격이 없어 홈 1개만 씁니다.") : QString());
}

// 홈 형을 바꾸면 규격표 범위보다 작은 호칭지름을 그 형의 최소값으로 올린다
void PulleyDialog::onTypeChanged()
{
    if (m_updating)
        return;
    m_updating = true;
    updateGrooveLimit();
    const int i = vPulleyGrooveIndex(m_type->currentData().toString());
    if (i >= 0 && m_dp->value() < kVPulleyGrooves().at(i).minDp)
        m_dp->setValue(kVPulleyGrooves().at(i).minDp);
    m_updating = false;
    recalc();
}

// ───────────────────────── 보스 위치 ─────────────────────────

// KS 형은 보스 길이도 KS 값일 때만 뜻이 있으므로 치수 자동일 때만 나온다
QList<HubPos> PulleyDialog::hubChoices() const
{
    QList<HubPos> out;
    const VPulleyBody *ks = m_auto->isChecked()
        ? vPulleyKsBody(m_type->currentData().toString(), m_count->value(), m_dp->value()) : nullptr;
    if (ks)
        for (int i = 0; i < ks->forms.size(); ++i)
            out << hubPosFromForm(ks->forms.at(i));
    // III·V 형은 이미 가운데이므로 '가운데'를 따로 내지 않는다
    if (!out.contains(HubPos::FormIII) && !out.contains(HubPos::FormV))
        out << HubPos::Center;
    out << HubPos::Offset;
    return out;
}

QString PulleyDialog::sizeId() const
{
    return QStringLiteral("%1/%2/%3").arg(m_type->currentData().toString()).arg(m_count->value()).arg(m_dp->value());
}

HubPos PulleyDialog::hubPos() const
{
    return m_hubPos->count() > 0 ? HubPos(m_hubPos->currentData().toInt()) : HubPos::Auto;
}

void PulleyDialog::selectHubPos(HubPos p)
{
    const int i = m_hubPos->findData(int(p));
    if (i >= 0)
        m_hubPos->setCurrentIndex(i);
}

// 크기가 바뀌면 그 크기의 기본 형으로. 사용자가 고른 '가운데'·'직접 입력'은 크기와 상관없는 뜻이라 유지한다
void PulleyDialog::updateHubChoices()
{
    const QList<HubPos> choices = hubChoices();
    const HubPos now = hubPos();
    const bool sameSize = (m_sizeId == sizeId());
    const bool general = (now == HubPos::Center || now == HubPos::Offset);
    const bool keep = choices.contains(now) && (sameSize || (general && !m_posDefault));
    const HubPos pick = keep ? now : choices.first();
    if (!keep)
        m_posDefault = true;
    m_sizeId = sizeId();

    m_hubPos->clear();
    for (int i = 0; i < choices.size(); ++i) {
        QString text = hubPosText(choices.at(i));
        if (i == 0 && !hubFormName(choices.at(i)).isEmpty())
            text += tr(" (기본)");
        m_hubPos->addItem(text, int(choices.at(i)));
    }
    selectHubPos(pick);
}

void PulleyDialog::onHubPosChosen()
{
    m_posDefault = (m_hubPos->currentIndex() == 0);
    m_posBeforeManual = HubPos::Auto;           // 직접 골랐으므로 예전 형으로 되돌리지 않는다
    recalc();
}

void PulleyDialog::onFormButton(int pos)
{
    selectHubPos(HubPos(pos));
    onHubPosChosen();
}

// 치수 자동을 끄면 KS 형을 같은 자리의 '직접 입력'으로 바꿔 모양을 유지하고, 다시 켜면 그 형으로 되돌린다
void PulleyDialog::onAutoToggled(bool on)
{
    if (m_updating)
        return;
    const HubPos now = hubPos();
    m_updating = true;
    if (!on && !hubFormName(now).isEmpty()) {
        m_posBeforeManual = now;                // 왼쪽 돌출 칸에는 이미 이 형의 s1 이 들어 있다
        selectHubPos(HubPos::Offset);
    } else if (on && m_posBeforeManual != HubPos::Auto) {
        if (hubChoices().contains(m_posBeforeManual)) {
            m_hubPos->addItem(hubPosText(m_posBeforeManual), int(m_posBeforeManual));
            selectHubPos(m_posBeforeManual);
            m_sizeId = sizeId();
        } else {
            m_hubPos->clear();                  // 그 사이 크기가 바뀌어 없는 형 → 새 크기의 기본값
        }
        m_posBeforeManual = HubPos::Auto;
    }
    m_updating = false;
    recalc();
}

void PulleyDialog::updateFormButtons()
{
    const QList<HubPos> choices = hubChoices();
    const HubPos now = hubPos();
    const QList<HubPos> all{HubPos::FormI, HubPos::FormII, HubPos::FormIII, HubPos::FormIV, HubPos::FormV, HubPos::Center};
    for (int i = 0; i < all.size() && i < m_formButtons.size(); ++i) {
        QToolButton *b = m_formButtons.at(i);
        const bool usable = choices.contains(all.at(i));
        Spec s = spec();
        s.hubPos = all.at(i);
        if (!usable)
            s = sampleOfForm(s, all.at(i), m_shape.width);
        // 본체 치수를 위치마다 다시 정해야 웹 두께가 그 위치의 보스 위에 들어간다
        const Shape shape = buildShape(m_auto->isChecked() && usable ? autoBody(s) : s);
        b->setIcon(QIcon(pulleySectionThumbnail(shape, kThumbSize, devicePixelRatioF())));
        b->setEnabled(usable);
        b->setVisible(all.at(i) != HubPos::Center || usable);
    }
    // 단추 묶음은 하나만 선택되는 방식이라, '직접 입력'처럼 맞는 단추가 없을 때는 잠시 풀고 모두 끈다
    QButtonGroup *group = m_formButtons.isEmpty() ? nullptr : m_formButtons.first()->group();
    if (group)
        group->setExclusive(false);
    for (int i = 0; i < all.size() && i < m_formButtons.size(); ++i)
        m_formButtons.at(i)->setChecked(all.at(i) == now);
    if (group)
        group->setExclusive(true);
}

void PulleyDialog::recalc()
{
    if (m_updating)
        return;
    const bool on = m_auto->isChecked();
    m_hubDia->setEnabled(!on);
    m_webThk->setEnabled(!on);
    m_rimInner->setEnabled(!on);
    // 보스 길이: KS 표에 있는 크기만 자동. 표에 없는 크기로 바꾸면 KS 길이를 남기지 않고 풀리 폭으로 되돌린다
    const bool ks = on && vPulleyKsBody(m_type->currentData().toString(), m_count->value(), m_dp->value());
    m_hubLen->setEnabled(!ks);
    if (on && m_ksBody && !ks) {
        m_updating = true;
        m_hubLen->setValue(0.0);
        m_updating = false;
    }
    m_ksBody = ks;
    m_updating = true;
    updateHubChoices();
    m_updating = false;
    if (on) {
        const Spec a = autoBody(spec());
        m_updating = true;
        m_hubDia->setValue(a.hubDia);
        m_hubLen->setValue(a.hubLen);
        m_webThk->setValue(a.webThk);
        m_rimInner->setValue(a.rimInnerDia);
        m_updating = false;
    }
    m_shape = buildShape(spec());
    // 직접 입력이 아니면 왼쪽 돌출 칸에 지금 위치의 s1 을 보여 준다 (뒤집기 전 기준)
    const bool manualPos = hubPos() == HubPos::Offset;
    const int leftSide = m_hubFlip->isChecked() ? 1 : -1;
    m_hubOut->setEnabled(manualPos);
    if (!manualPos && m_shape.ok()) {
        m_updating = true;
        m_hubOut->setValue(m_shape.hubProjection(leftSide));
        m_updating = false;
    }
    m_hubFlip->setEnabled(!m_shape.ok() || qAbs(m_shape.hubL + m_shape.hubRt) > 1e-6);   // 좌우 대칭이면 뜻이 없음
    updateFormButtons();
    m_preview->setShape(m_shape);
    updateInfo();
}

void PulleyDialog::updateInfo()
{
    const QString row = QStringLiteral("<tr><td>%1</td><td align=right>%2</td><td width=24></td>"
                                       "<td>%3</td><td align=right>%4</td></tr>");
    const Shape &s = m_shape;
    const VPulleyGroove &g = s.groove;
    QString h = QStringLiteral("<table width=100% cellspacing=2>");
    h += row.arg(tr("바깥지름 de"), QString::number(2.0 * s.re, 'f', 1), tr("홈 각도 α"),
                 QString::number(s.alphaDeg, 'f', 0) + QStringLiteral("°"));
    h += row.arg(tr("풀리 폭 B"), QString::number(s.width, 'f', 1), tr("홈 윗폭"),
                 QString::number(s.topWidth, 'f', 2));
    h += row.arg(tr("피치선 홈 폭 l0"), QString::number(g.l0, 'f', 1), tr("k / k0"),
                 QStringLiteral("%1 / %2").arg(g.k).arg(g.k0));
    h += row.arg(tr("e / f"), (g.e > 0.0 ? QString::number(g.e) : QStringLiteral("-")) + QStringLiteral(" / ") +
                                  QString::number(g.f),
                 tr("모서리 r1 / r2 / r3"),
                 QStringLiteral("%1~%2 / %3~%4 / %5~%6")
                     .arg(g.r1Min).arg(g.r1Max).arg(g.r2Min).arg(g.r2Max).arg(g.r3Min).arg(g.r3Max));
    h += row.arg(tr("키홈 b × t2"),
                 s.key.valid() ? QStringLiteral("%1 × %2").arg(s.key.b).arg(s.key.t2) : QStringLiteral("-"),
                 tr("본체 형식"), s.web ? tr("웹형") : tr("평판형"));
    if (s.ok())
        h += row.arg(tr("보스 왼쪽"), projectionText(s.hubProjection(-1)), tr("보스 오른쪽"),
                     projectionText(s.hubProjection(1)));
    // 보스·림 치수가 어디서 온 값인지
    const VPulleyBody *ks = vPulleyKsBody(m_type->currentData().toString(), m_count->value(), m_dp->value());
    const bool boreOver = ks && m_bore->value() > ks->shaftMax + 1e-6;
    QString source = tr("직접 입력");
    if (m_auto->isChecked())
        source = !ks ? tr("추천값 (KS 표에 없는 크기)")
                     : (boreOver ? tr("KS B 1400 표 9 (보스 지름은 추천값)") : tr("KS B 1400 표 9"));
    h += row.arg(tr("보스·림 치수"), source, tr("KS 적용 축지름 (참고)"),
                 ks ? QStringLiteral("%1 ~ %2").arg(ks->shaftMin).arg(ks->shaftMax) : QStringLiteral("-"));
    h += QStringLiteral("</table>");
    if (m_auto->isChecked() && boreOver)
        h += QStringLiteral("<p>%1</p>").arg(tr("축 구멍이 KS 적용 축지름보다 커서 보스 지름만 추천값을 씁니다."));
    if (ks && m_auto->isChecked() && hubPos() == HubPos::Center)
        h += QStringLiteral("<p>%1</p>").arg(tr("가운데 배치는 이 크기의 KS 형이 아닙니다."));
    if (s.webMoved)
        h += QStringLiteral("<p>%1</p>").arg(tr("보스가 림 가운데를 받치지 못해 웹을 보스 쪽으로 옮겼습니다 (KS 에는 웹 위치 치수가 없음)."));
    for (int i = 0; i < s.notes.size(); ++i)
        h += QStringLiteral("<p style='color:#c0392b'>⚠ %1</p>").arg(s.notes.at(i).toHtmlEscaped());
    m_info->setHtml(h);
}

void PulleyDialog::onAccept()
{
    if (!m_shape.ok()) {
        QMessageBox::warning(this, windowTitle(), tr("이 치수로는 단면을 그릴 수 없습니다.\n\n%1").arg(m_shape.notes.join('\n')));
        return;
    }
    if (!m_shape.notes.isEmpty() &&
        QMessageBox::question(this, windowTitle(),
                              tr("검사 경고가 있습니다. 그래도 배치할까요?\n\n%1").arg(m_shape.notes.join('\n'))) !=
            QMessageBox::Yes)
        return;
    accept();
}
