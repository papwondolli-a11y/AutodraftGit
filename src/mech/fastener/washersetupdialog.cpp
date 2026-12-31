#include "washersetupdialog.h"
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

WasherSetupDialog::WasherSetupDialog(IAppContext *ctx, QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("와셔 설정"));
    setFixedWidth(340);
    setupUI(ctx);
}

void WasherSetupDialog::setupUI(IAppContext *ctx) {
    QVBoxLayout *mainLayout = new QVBoxLayout(this);
    QFormLayout *formLayout = new QFormLayout;

    m_comboType = new QComboBox(this);
    m_comboType->addItem(tr("평와셔 (KS B 1326)"), static_cast<int>(WasherType::Plain));
    m_comboType->addItem(tr("스프링 와셔 2호 (KS B 1324)"), static_cast<int>(WasherType::Spring));
    formLayout->addRow(tr("종류 :"), m_comboType);

    // 호칭: 항목 데이터 = 호칭(M10), 표시 = 호칭 + 안지름 x 바깥지름 x 두께
    m_comboDiameter = new QComboBox(this);
    populateSizeCombo();
    connect(m_comboType, &QComboBox::currentIndexChanged, this, &WasherSetupDialog::onTypeChanged);
    formLayout->addRow(tr("호칭(d) :"), m_comboDiameter);

    m_comboOutlineLayer = new QComboBox(this);
    populateLayerCombo(ctx, m_comboOutlineLayer);
    formLayout->addRow(tr("외형선 레이어 :"), m_comboOutlineLayer);

    m_comboHiddenLayer = new QComboBox(this);
    populateLayerCombo(ctx, m_comboHiddenLayer);
    m_comboHiddenLayer->setToolTip(tr("입면도의 구멍 선이 들어갈 레이어"));
    formLayout->addRow(tr("숨은선 레이어 :"), m_comboHiddenLayer);
    mainLayout->addLayout(formLayout);

    m_chkCenterline = new QCheckBox(tr("중심선"), this);
    m_chkCenterline->setChecked(true);
    m_chkSideView = new QCheckBox(tr("측면"), this);
    m_chkSideView->setChecked(true);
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

void WasherSetupDialog::populateLayerCombo(IAppContext *ctx, QComboBox *combo) {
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

const QVector<WasherSize> &WasherSetupDialog::currentTable() const {
    return selectedType() == WasherType::Spring ? kKsSpringWashers() : kKsPlainWashers();
}

void WasherSetupDialog::populateSizeCombo() {
    m_comboDiameter->clear();
    const QVector<WasherSize> &sizes = currentTable();
    for (int i = 0; i < sizes.size(); ++i) {
        const WasherSize &sz = sizes.at(i);
        m_comboDiameter->addItem(tr("%1  (%2 x %3 x t%4)").arg(sz.label).arg(sz.holeD).arg(sz.outerD).arg(sz.t),
                                 sz.label);
    }
}

void WasherSetupDialog::selectSize(const QString &label) {
    int idx = m_comboDiameter->findData(label);
    if (idx < 0) idx = m_comboDiameter->findData(QStringLiteral("M10"));   // 이 종류에 없는 호칭
    if (idx >= 0) m_comboDiameter->setCurrentIndex(idx);
}

void WasherSetupDialog::onTypeChanged(int) {
    const QString label = m_comboDiameter->currentData().toString();
    populateSizeCombo();
    selectSize(label);
}

WasherType WasherSetupDialog::selectedType() const {
    return static_cast<WasherType>(m_comboType->currentData().toInt());
}

WasherSize WasherSetupDialog::selectedSize() const {
    const QVector<WasherSize> &sizes = currentTable();
    const int idx = m_comboDiameter->currentIndex();   // 콤보 순서 = 규격표 순서
    if (idx >= 0 && idx < sizes.size()) return sizes.at(idx);
    return sizes.isEmpty() ? WasherSize() : sizes.first();
}

QString WasherSetupDialog::selectedOutlineLayer() const {
    return m_comboOutlineLayer->currentData().toString();
}

QString WasherSetupDialog::selectedHiddenLayer() const {
    return m_comboHiddenLayer->currentData().toString();
}

bool WasherSetupDialog::centerlineEnabled() const {
    return m_chkCenterline->isChecked();
}

bool WasherSetupDialog::sideViewEnabled() const {
    return m_chkSideView->isChecked();
}

void WasherSetupDialog::setInitialSelection(WasherType type, const QString &diameterLabel,
                                         const QString &outlineLayer, const QString &hiddenLayer,
                                         bool centerlineEnabled, bool sideViewEnabled) {
    const int typeIdx = m_comboType->findData(static_cast<int>(type));
    if (typeIdx >= 0) m_comboType->setCurrentIndex(typeIdx);   // 호칭 목록은 onTypeChanged 가 맞춘다
    selectSize(diameterLabel);

    const int outlineIdx = m_comboOutlineLayer->findData(outlineLayer);
    m_comboOutlineLayer->setCurrentIndex(outlineIdx >= 0 ? outlineIdx : 0);
    const int hiddenIdx = m_comboHiddenLayer->findData(hiddenLayer);
    m_comboHiddenLayer->setCurrentIndex(hiddenIdx >= 0 ? hiddenIdx : 0);

    m_chkCenterline->setChecked(centerlineEnabled);
    m_chkSideView->setChecked(sideViewEnabled);
}
