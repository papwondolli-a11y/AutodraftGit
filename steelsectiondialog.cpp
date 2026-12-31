#include "steelsectiondialog.h"
#include "steelsectionpreview.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScreen>
#include <QVBoxLayout>

using steel::Kind;
using steel::Options;

namespace {

QString num(double v) { return QString::number(v, 'g', 6); }

QString cell(const QString &name, const QString &value)
{
    return QStringLiteral("<td>%1&nbsp;</td><td style='padding-right:22px'><b>%2</b></td>").arg(name, value);
}

// 1개 무게: KS 규칙대로 유효숫자 3자리, 1000 kg 을 넘으면 정수
QString totalMass(double kg)
{
    return kg >= 1000.0 ? QString::number(qRound(kg)) : num(QString::number(kg, 'g', 3).toDouble());
}

} // namespace

SteelSectionDialog::SteelSectionDialog(LayerManager *mgr, QWidget *parent) : QDialog(parent)
{
    setWindowTitle(tr("구조형강 (열간 압연 형강, KS D 3502)"));

    m_kind = new QComboBox(this);
    m_kind->addItem(tr("H형강"), int(Kind::H));
    m_kind->addItem(tr("I형강"), int(Kind::I));
    m_kind->addItem(tr("ㄷ형강 (경사 플랜지)"), int(Kind::TaperChannel));
    m_kind->addItem(tr("ㄷ형강 (평행 플랜지)"), int(Kind::ParallelChannel));
    m_kind->addItem(tr("등변 ㄱ형강"), int(Kind::EqualAngle));
    m_kind->addItem(tr("부등변 ㄱ형강"), int(Kind::UnequalAngle));
    m_size = new QComboBox(this);
    m_size->setMaxVisibleItems(20);
    m_size->setMinimumContentsLength(21);      // 경사 ㄷ형강의 t2 까지 잘리지 않게
    m_length = new QDoubleSpinBox(this);
    m_length->setRange(1.0, 100000.0);
    m_length->setDecimals(1);
    m_length->setSingleStep(100.0);
    m_length->setSuffix(tr(" mm"));
    m_pick = new QComboBox(this);
    m_pick->addItem(tr("가운데"), Options::Center);
    m_pick->addItem(tr("도심"), Options::Centroid);
    m_pick->addItem(tr("왼쪽 위"), Options::TopLeft);
    m_pick->addItem(tr("위 가운데"), Options::TopCenter);
    m_pick->addItem(tr("오른쪽 위"), Options::TopRight);
    m_pick->addItem(tr("왼쪽 가운데"), Options::MiddleLeft);
    m_pick->addItem(tr("오른쪽 가운데"), Options::MiddleRight);
    m_pick->addItem(tr("왼쪽 아래"), Options::BottomLeft);
    m_pick->addItem(tr("아래 가운데"), Options::BottomCenter);
    m_pick->addItem(tr("오른쪽 아래"), Options::BottomRight);
    m_pick->setToolTip(tr("단면도의 이 점을 도면에서 클릭합니다. 단면도를 그리지 않으면 정면도(또는 평면도)의 점입니다."));
    m_quarter = new QComboBox(this);
    for (int i = 0; i < 4; ++i)
        m_quarter->addItem(QStringLiteral("%1°").arg(i * 90), i);
    m_fill = new QComboBox(this);
    m_fill->addItem(tr("해칭"), Options::Hatch);
    m_fill->addItem(tr("윤곽만"), Options::OutlineOnly);
    m_fill->addItem(tr("검게 채움"), Options::Solid);

    QGroupBox *sizeBox = new QGroupBox(tr("규격과 위치"), this);
    QFormLayout *fs = new QFormLayout(sizeBox);
    fs->addRow(tr("종류"), m_kind);
    fs->addRow(tr("크기"), m_size);
    fs->addRow(tr("길이 L"), m_length);
    fs->addRow(tr("클릭하는 점"), m_pick);
    fs->addRow(tr("단면 회전"), m_quarter);
    fs->addRow(tr("단면 채우기"), m_fill);

    m_section = new QCheckBox(tr("단면도"), this);
    m_front   = new QCheckBox(tr("정면도"), this);
    m_plan    = new QCheckBox(tr("평면도"), this);
    m_mirror  = new QCheckBox(tr("좌우 뒤집기"), this);
    m_hidden  = new QCheckBox(tr("숨은선"), this);
    m_shorten = new QCheckBox(tr("중간 생략"), this);
    m_dims    = new QCheckBox(tr("치수"), this);
    m_name    = new QCheckBox(tr("규격 이름"), this);
    m_shorten->setToolTip(tr("긴 부재의 가운데를 파단선으로 줄여 그립니다. 치수는 실제 길이로 적습니다."));
    QGroupBox *drawBox = new QGroupBox(tr("그릴 것"), this);
    QGridLayout *gd = new QGridLayout(drawBox);
    QCheckBox *const checks[8] = {m_section, m_mirror, m_front, m_hidden, m_plan, m_shorten, m_dims, m_name};
    for (int i = 0; i < 8; ++i)
        gd->addWidget(checks[i], i / 2, i % 2);

    m_layers = new LayerSelectBox(mgr, this, true);

    m_info = new QLabel(this);
    m_info->setTextFormat(Qt::RichText);
    QGroupBox *infoBox = new QGroupBox(tr("KS 값"), this);
    QVBoxLayout *vi = new QVBoxLayout(infoBox);
    vi->addWidget(m_info);
    m_message = new QLabel(this);
    m_message->setWordWrap(true);
    m_message->setStyleSheet(QStringLiteral("color:#8a4b00"));
    m_preview = new SteelSectionPreview(this);

    QVBoxLayout *left = new QVBoxLayout;
    left->addWidget(sizeBox);
    left->addWidget(drawBox);
    left->addWidget(m_layers);
    left->addStretch(1);
    QVBoxLayout *right = new QVBoxLayout;
    right->addWidget(m_preview, 1);
    right->addWidget(infoBox);
    QHBoxLayout *top = new QHBoxLayout;
    top->addLayout(left);
    top->addLayout(right, 1);

    QDialogButtonBox *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_ok = bb->button(QDialogButtonBox::Ok);
    m_ok->setText(tr("배치"));
    bb->button(QDialogButtonBox::Cancel)->setText(tr("취소"));
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    QHBoxLayout *bottom = new QHBoxLayout;
    bottom->addWidget(m_message, 1);
    bottom->addWidget(bb);
    QVBoxLayout *root = new QVBoxLayout(this);
    root->addLayout(top, 1);
    root->addLayout(bottom);

    connect(m_kind, &QComboBox::currentIndexChanged, this, &SteelSectionDialog::onKindChanged);
    QComboBox *const combos[4] = {m_size, m_pick, m_quarter, m_fill};
    for (int i = 0; i < 4; ++i)
        connect(combos[i], &QComboBox::currentIndexChanged, this, &SteelSectionDialog::refresh);
    connect(m_length, &QDoubleSpinBox::valueChanged, this, &SteelSectionDialog::refresh);
    for (int i = 0; i < 8; ++i)
        connect(checks[i], &QCheckBox::toggled, this, &SteelSectionDialog::refresh);

    const QScreen *scr = screen();
    resize(1040, scr ? qMin(680, scr->availableGeometry().height() - 60) : 680);
    setChoice(SteelSectionChoice());
}

void SteelSectionDialog::setChoice(const SteelSectionChoice &c)
{
    m_updating = true;
    m_kind->setCurrentIndex(qMax(0, m_kind->findData(int(c.kind))));
    fillSizes(c.sizeKey, c.sizeKey.section(QLatin1Char('x'), 0, 0).toDouble());
    m_length->setValue(c.draw.length);
    m_pick->setCurrentIndex(qMax(0, m_pick->findData(c.draw.pick)));
    m_quarter->setCurrentIndex(qMax(0, m_quarter->findData(c.draw.quarter)));
    m_fill->setCurrentIndex(qMax(0, m_fill->findData(c.draw.fill)));
    m_mirror->setChecked(c.draw.mirror);
    m_section->setChecked(c.draw.section);
    m_front->setChecked(c.draw.front);
    m_plan->setChecked(c.draw.plan);
    m_hidden->setChecked(c.draw.hidden);
    m_shorten->setChecked(c.draw.shorten);
    m_dims->setChecked(c.draw.dims);
    m_name->setChecked(c.draw.name);
    m_layers->setLayers(c.layers);
    m_updating = false;
    refresh();
}

SteelSectionChoice SteelSectionDialog::choice() const
{
    SteelSectionChoice c;
    c.kind         = Kind(m_kind->currentData().toInt());
    c.sizeKey      = m_size->currentData().toString();
    c.draw.length  = m_length->value();
    c.draw.pick    = m_pick->currentData().toInt();
    c.draw.quarter = m_quarter->currentData().toInt();
    c.draw.fill    = m_fill->currentData().toInt();
    c.draw.mirror  = m_mirror->isChecked();
    c.draw.section = m_section->isChecked();
    c.draw.front   = m_front->isChecked();
    c.draw.plan    = m_plan->isChecked();
    c.draw.hidden  = m_hidden->isChecked();
    c.draw.shorten = m_shorten->isChecked();
    c.draw.dims    = m_dims->isChecked();
    c.draw.name    = m_name->isChecked();
    c.layers       = m_layers->layers();
    return c;
}

void SteelSectionDialog::fillSizes(const QString &keepKey, double keepHeight)
{
    const Kind kind = Kind(m_kind->currentData().toInt());
    m_size->clear();
    int best = -1;
    double bestDiff = 1e9;
    const QVector<steel::Size> &t = steel::kSizes();
    for (int i = 0; i < t.size(); ++i) {
        const steel::Size &s = t.at(i);
        if (s.kind != kind)
            continue;
        QString text = steel::designation(s);
        if (kind == Kind::TaperChannel)
            text += tr("  (t2 = %1)").arg(num(s.t2));       // KS 이름에 t2 가 없으므로 따로 보여 준다
        if (s.special)
            text += QStringLiteral("  *");
        const QString key = steel::sizeKey(s);
        m_size->addItem(text, key);
        const double diff = key == keepKey ? -1.0 : qAbs(s.H - keepHeight) + (s.special ? 0.5 : 0.0);
        if (diff < bestDiff) {
            bestDiff = diff;
            best = m_size->count() - 1;
        }
    }
    m_size->setCurrentIndex(best);
}

void SteelSectionDialog::onKindChanged()
{
    if (m_updating)
        return;
    m_updating = true;
    const QString key = m_size->currentData().toString();
    fillSizes(key, key.section(QLatin1Char('x'), 0, 0).toDouble());
    m_updating = false;
    refresh();
}

void SteelSectionDialog::refresh()
{
    if (m_updating)
        return;
    const SteelSectionChoice c = choice();
    const steel::Size s = steel::findSize(c.kind, c.sizeKey);
    const Options &o = c.draw;
    const bool lengthwise = o.front || o.plan, any = o.section || lengthwise;
    m_ok->setEnabled(s.isValid() && any);
    m_length->setEnabled(lengthwise);
    m_hidden->setEnabled(lengthwise);
    m_shorten->setEnabled(lengthwise);
    m_fill->setEnabled(o.section);
    m_layers->setHatchEnabled(o.section && o.fill != Options::OutlineOnly);
    m_layers->setHiddenEnabled(lengthwise && o.hidden);
    m_layers->setDimEnabled(any && (o.dims || o.name));         // 규격 이름도 치수 레이어에 넣는다

    if (!s.isValid())
        m_message->setText(tr("규격 파일(Data/mechparts/steelsection/ksd3502.json)을 읽지 못했습니다."));
    else if (!any)
        m_message->setText(tr("그릴 것을 하나 이상 고르세요."));
    else if (!s.note.isEmpty())
        m_message->setText(s.note);
    else if (s.special)
        m_message->setText(tr("* 표시는 KS 표에서 범용품이 아닌 치수입니다. 구할 수 있는지 먼저 확인하세요."));
    else if (lengthwise && o.length > 15000.0)
        m_message->setText(tr("KS 표준 길이는 6~15 m 입니다."));
    else
        m_message->clear();

    QString html;
    if (s.isValid()) {
        html = QStringLiteral("<table><tr>");
        html += cell(tr("규격"), steel::designation(s));
        html += cell(tr("단면적"), tr("%1 cm²").arg(num(s.area)));
        html += cell(tr("단위 무게"), tr("%1 kg/m").arg(num(s.mass)));
        html += cell(tr("1개 무게"), lengthwise ? tr("%1 kg").arg(totalMass(s.mass * o.length / 1000.0)) : QStringLiteral("-"));
        html += QStringLiteral("</tr><tr>");
        html += cell(tr("Ix / Iy"), tr("%1 / %2 cm⁴").arg(num(s.ix), num(s.iy)));
        html += cell(tr("Zx / Zy"), tr("%1 / %2 cm³").arg(num(s.zx), num(s.zy)));
        html += cell(s.r2 > 0.0 ? tr("모서리 r1 / r2") : tr("모서리 r1"),
                     s.r2 > 0.0 ? QStringLiteral("%1 / %2").arg(num(s.r1), num(s.r2)) : num(s.r1));
        // 도심은 (돌리기 전) 왼쪽 면·아래쪽 면에서의 거리
        html += cell(tr("도심"), s.cy > 0.0 ? tr("왼쪽 %1, 아래 %2 cm").arg(num(s.cx), num(s.cy))
                                 : s.cx > 0.0 ? tr("왼쪽 %1 cm").arg(num(s.cx)) : tr("가운데"));
        html += QStringLiteral("</tr></table>");
    }
    m_info->setText(html);
    m_preview->setData(s, o);
}
