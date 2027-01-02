#include "slot2dialog.h"
#include "layerselectbox.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QRadioButton>
#include <QVBoxLayout>

namespace {
QDoubleSpinBox *makeLengthSpin(QWidget *parent) {
    QDoubleSpinBox *spin = new QDoubleSpinBox(parent);
    spin->setDecimals(3);
    spin->setRange(0.001, 1000000.0);
    spin->setSuffix(QStringLiteral(" mm"));
    return spin;
}
}

Slot2Dialog::Slot2Dialog(LayerManager *mgr, QWidget *parent) : QDialog(parent) {
    setWindowTitle(tr("장공2"));

    m_width = makeLengthSpin(this);
    m_length = makeLengthSpin(this);
    m_length->setToolTip(tr("두 반원 중심 사이의 거리"));

    m_left = new QRadioButton(tr("왼쪽"), this);
    m_right = new QRadioButton(tr("오른쪽"), this);
    m_center = new QRadioButton(tr("중앙"), this);
    m_twoPoints = new QRadioButton(tr("2점"), this);
    m_left->setToolTip(tr("왼쪽 반원의 중심"));
    m_right->setToolTip(tr("오른쪽 반원의 중심"));
    m_center->setToolTip(tr("장공의 중앙"));
    m_twoPoints->setToolTip(tr("점 두 개를 입력하면 그 가운데에 장공의 중앙을 놓는다"));
    QHBoxLayout *baseRow = new QHBoxLayout;
    baseRow->addWidget(m_left);
    baseRow->addWidget(m_right);
    baseRow->addWidget(m_center);
    baseRow->addWidget(m_twoPoints);

    m_centerLine = new QCheckBox(tr("중심선"), this);
    m_dimensions = new QCheckBox(tr("치수선"), this);
    m_dimensions->setToolTip(tr("두 반원 중심 사이의 거리와 장공 폭을 치수로 넣는다"));

    m_layer = new QComboBox(this);
    LayerSelectBox::fill(m_layer, mgr, tr("(현재 레이어)"));
    m_dimLayer = new QComboBox(this);
    LayerSelectBox::fill(m_dimLayer, mgr, tr("(치수 스타일의 레이어)"));
    // 치수를 넣지 않으면 치수 레이어도 고를 필요가 없다
    connect(m_dimensions, &QCheckBox::toggled, m_dimLayer, &QComboBox::setEnabled);

    QFormLayout *form = new QFormLayout;
    form->addRow(tr("장공 폭 :"), m_width);
    form->addRow(tr("장공 길이 (중심 거리) :"), m_length);
    form->addRow(tr("기준점 :"), baseRow);
    form->addRow(QString(), m_centerLine);
    form->addRow(QString(), m_dimensions);
    form->addRow(tr("장공 레이어 :"), m_layer);
    form->addRow(tr("치수 레이어 :"), m_dimLayer);

    QDialogButtonBox *buttons =
        new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &Slot2Dialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &Slot2Dialog::reject);

    QVBoxLayout *mainLayout = new QVBoxLayout(this);
    mainLayout->addLayout(form);
    mainLayout->addWidget(buttons);

    setOptions(Slot2Options());
}

void Slot2Dialog::setOptions(const Slot2Options &o) {
    m_width->setValue(o.width);
    m_length->setValue(o.length);
    m_left->setChecked(o.base == Slot2Options::Left);
    m_right->setChecked(o.base == Slot2Options::Right);
    m_center->setChecked(o.base == Slot2Options::Center);
    m_twoPoints->setChecked(o.base == Slot2Options::TwoPoints);
    m_centerLine->setChecked(o.centerLine);
    m_dimensions->setChecked(o.dimensions);
    m_dimLayer->setEnabled(o.dimensions);
    LayerSelectBox::select(m_dimLayer, o.dimLayer);
    LayerSelectBox::select(m_layer, o.layer);   // 도면에 없는 이름이면 (현재 레이어)
}

Slot2Options Slot2Dialog::options() const {
    Slot2Options o;
    o.width = m_width->value();
    o.length = m_length->value();
    if (m_right->isChecked())       o.base = Slot2Options::Right;
    else if (m_center->isChecked()) o.base = Slot2Options::Center;
    else if (m_twoPoints->isChecked()) o.base = Slot2Options::TwoPoints;
    else                            o.base = Slot2Options::Left;
    o.centerLine = m_centerLine->isChecked();
    o.dimensions = m_dimensions->isChecked();
    o.dimLayer = m_dimLayer->currentData().toString();
    o.layer = m_layer->currentData().toString();
    return o;
}
