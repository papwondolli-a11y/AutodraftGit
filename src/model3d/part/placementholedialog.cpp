#include "placementholedialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QRadioButton>
#include <QVBoxLayout>

PlacementHoleDialog::PlacementHoleDialog(const PartPlacement::HoleSpec &spec, int walls, QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("하우징 구멍"));
    QVBoxLayout *lay = new QVBoxLayout(this);
    lay->addWidget(new QLabel(tr("축이 하우징 벽 %1곳을 지납니다. 구멍을 어떻게 낼까요?").arg(walls), this));

    // 여유 구멍: 축 지름 + 여유
    m_clear = new QRadioButton(tr("여유 구멍 (축 지름 +"), this);
    m_clearance = new QDoubleSpinBox(this);
    m_clearance->setRange(0.0, 20.0);
    m_clearance->setDecimals(2);
    m_clearance->setSingleStep(0.5);
    m_clearance->setValue(spec.clearance);
    QHBoxLayout *r1 = new QHBoxLayout;
    r1->addWidget(m_clear);
    r1->addWidget(m_clearance);
    r1->addWidget(new QLabel(QStringLiteral(")"), this));
    r1->addStretch();
    lay->addLayout(r1);

    // 끼워맞춤: 축 지름 + 공차 표기
    m_fit = new QRadioButton(tr("끼워맞춤 (축 지름, 공차"), this);
    m_tol = new QComboBox(this);
    m_tol->addItems({QStringLiteral("H6"), QStringLiteral("H7"), QStringLiteral("H8"), QStringLiteral("H9")});
    const int ti = m_tol->findText(spec.tolerance);
    m_tol->setCurrentIndex(ti >= 0 ? ti : 1);
    QHBoxLayout *r2 = new QHBoxLayout;
    r2->addWidget(m_fit);
    r2->addWidget(m_tol);
    r2->addWidget(new QLabel(QStringLiteral(")"), this));
    r2->addStretch();
    lay->addLayout(r2);

    m_none = new QRadioButton(tr("만들지 않음"), this);
    lay->addWidget(m_none);

    if (spec.mode == QLatin1String("fit"))
        m_fit->setChecked(true);
    else if (spec.mode == QLatin1String("none"))
        m_none->setChecked(true);
    else
        m_clear->setChecked(true);
    connect(m_clear, &QRadioButton::toggled, this, &PlacementHoleDialog::onModeToggled);
    connect(m_fit, &QRadioButton::toggled, this, &PlacementHoleDialog::onModeToggled);
    connect(m_none, &QRadioButton::toggled, this, &PlacementHoleDialog::onModeToggled);
    onModeToggled(true);

    // 처음 한 번만 묻기 (기본 켬)
    m_dontAsk = new QCheckBox(tr("다음부터 묻지 않고 이 설정 사용"), this);
    m_dontAsk->setChecked(true);
    lay->addWidget(m_dontAsk);

    QDialogButtonBox *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    bb->button(QDialogButtonBox::Ok)->setText(tr("확인"));
    bb->button(QDialogButtonBox::Cancel)->setText(tr("취소"));
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    lay->addWidget(bb);
}

void PlacementHoleDialog::onModeToggled(bool checked)
{
    Q_UNUSED(checked);
    // 고른 방식에 해당하는 입력만 켠다
    m_clearance->setEnabled(m_clear->isChecked());
    m_tol->setEnabled(m_fit->isChecked());
}

PartPlacement::HoleSpec PlacementHoleDialog::spec() const
{
    PartPlacement::HoleSpec s;
    s.mode = m_fit->isChecked() ? QStringLiteral("fit") : (m_none->isChecked() ? QStringLiteral("none") : QStringLiteral("clear"));
    s.clearance = m_clearance->value();
    s.tolerance = m_tol->currentText();
    return s;
}

bool PlacementHoleDialog::dontAskAgain() const
{
    return m_dontAsk->isChecked();
}
