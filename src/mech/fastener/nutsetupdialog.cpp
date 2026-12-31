#include "nutsetupdialog.h"
#include "iappcontext.h"
#include "layer.h"
#include "layermanager.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QPixmap>
#include <QVBoxLayout>

NutSetupDialog::NutSetupDialog(IAppContext *ctx, QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("너트 설정"));
    setFixedWidth(340);
    setupUI(ctx);
}

void NutSetupDialog::setupUI(IAppContext *ctx) {
    QVBoxLayout *mainLayout = new QVBoxLayout(this);
    QFormLayout *formLayout = new QFormLayout;

    // 종류: 치수는 같고 아랫면 모따기만 다르다.
    m_comboType = new QComboBox(this);
    m_comboType->addItem(tr("육각너트 1종 (한쪽 모따기)"), static_cast<int>(HexNutType::Type1));
    m_comboType->addItem(tr("육각너트 2종 (양쪽 모따기)"), static_cast<int>(HexNutType::Type2));
    formLayout->addRow(tr("종류 :"), m_comboType);

    // 호칭경: 항목 데이터 = 호칭(M10), 표시 = 호칭 + 대변 × 높이
    m_comboDiameter = new QComboBox(this);
    const QVector<HexNutSize> &sizes = kKsHexNuts();
    for (int i = 0; i < sizes.size(); ++i) {
        const HexNutSize &sz = sizes.at(i);
        m_comboDiameter->addItem(tr("%1  (대변 %2 x 높이 %3)").arg(sz.label).arg(sz.s).arg(sz.m), sz.label);
    }
    formLayout->addRow(tr("호칭경(d) :"), m_comboDiameter);

    m_comboOutlineLayer = new QComboBox(this);
    populateLayerCombo(ctx, m_comboOutlineLayer);
    formLayout->addRow(tr("외형선 레이어 :"), m_comboOutlineLayer);

    m_comboThreadLayer = new QComboBox(this);
    populateLayerCombo(ctx, m_comboThreadLayer);
    m_comboThreadLayer->setToolTip(tr("측면(육각형 쪽)의 암나사 골지름 3/4 원이 들어갈 레이어"));
    formLayout->addRow(tr("골지름선 레이어 :"), m_comboThreadLayer);
    mainLayout->addLayout(formLayout);

    m_chkCenterline = new QCheckBox(tr("중심선"), this);
    m_chkCenterline->setChecked(true);
    m_chkSideView = new QCheckBox(tr("측면"), this);
    m_chkSideView->setChecked(true);
    connect(m_chkSideView, &QCheckBox::toggled, this, &NutSetupDialog::onSideViewToggled);
    QHBoxLayout *optionLay = new QHBoxLayout;
    optionLay->setContentsMargins(0, 0, 0, 0);
    optionLay->addWidget(m_chkCenterline);
    optionLay->addWidget(m_chkSideView);
    optionLay->addStretch();
    mainLayout->addLayout(optionLay);

    QDialogButtonBox *btnBox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(btnBox, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(btnBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
    mainLayout->addWidget(btnBox);
}

void NutSetupDialog::populateLayerCombo(IAppContext *ctx, QComboBox *combo) {
    combo->clear();
    combo->addItem(tr(" 현재 레이어 "), "");
    if (!ctx || !ctx->layerManager()) return;

    const auto &layers = ctx->layerManager()->getAllLayers();
    for (int i = 0; i < layers.size(); ++i) {
        QPixmap pixmap(14, 14);
        pixmap.fill(layers[i].color());
        combo->addItem(QIcon(pixmap), layers[i].name(), layers[i].name());
    }
}

void NutSetupDialog::onSideViewToggled(bool checked) {
    m_comboThreadLayer->setEnabled(checked);
}

HexNutType NutSetupDialog::selectedType() const {
    return static_cast<HexNutType>(m_comboType->currentData().toInt());
}

HexNutSize NutSetupDialog::selectedSize() const {
    const QVector<HexNutSize> &sizes = kKsHexNuts();
    const int idx = m_comboDiameter->currentIndex();   // 콤보 순서 = 규격표 순서
    if (idx >= 0 && idx < sizes.size()) return sizes.at(idx);
    return sizes.isEmpty() ? HexNutSize() : sizes.first();
}

QString NutSetupDialog::selectedOutlineLayer() const {
    return m_comboOutlineLayer->currentData().toString();
}

QString NutSetupDialog::selectedThreadLayer() const {
    return m_comboThreadLayer->currentData().toString();
}

bool NutSetupDialog::centerlineEnabled() const {
    return m_chkCenterline->isChecked();
}

bool NutSetupDialog::sideViewEnabled() const {
    return m_chkSideView->isChecked();
}

void NutSetupDialog::setInitialSelection(HexNutType type, const QString &diameterLabel,
                                         const QString &outlineLayer, const QString &threadLayer,
                                         bool centerlineEnabled, bool sideViewEnabled) {
    const int typeIdx = m_comboType->findData(static_cast<int>(type));
    if (typeIdx >= 0) m_comboType->setCurrentIndex(typeIdx);

    const int dIdx = m_comboDiameter->findData(diameterLabel);
    if (dIdx >= 0) m_comboDiameter->setCurrentIndex(dIdx);

    const int outlineIdx = m_comboOutlineLayer->findData(outlineLayer);
    m_comboOutlineLayer->setCurrentIndex(outlineIdx >= 0 ? outlineIdx : 0);
    const int threadIdx = m_comboThreadLayer->findData(threadLayer);
    m_comboThreadLayer->setCurrentIndex(threadIdx >= 0 ? threadIdx : 0);

    m_chkCenterline->setChecked(centerlineEnabled);
    m_chkSideView->setChecked(sideViewEnabled);
}
