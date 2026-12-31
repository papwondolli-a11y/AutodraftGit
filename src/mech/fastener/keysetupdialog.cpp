#include "keysetupdialog.h"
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

KeySetupDialog::KeySetupDialog(IAppContext *ctx, QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("키 설정"));
    setFixedWidth(340);
    setupUI(ctx);
}

void KeySetupDialog::setupUI(IAppContext *ctx) {
    QVBoxLayout *mainLayout = new QVBoxLayout(this);
    QFormLayout *formLayout = new QFormLayout;

    m_comboType = new QComboBox(this);
    m_comboType->addItem(tr("평행키 - 양쪽 둥근형"), static_cast<int>(KeyType::BothRound));
    m_comboType->addItem(tr("평행키 - 양쪽 네모형"), static_cast<int>(KeyType::BothSquare));
    m_comboType->addItem(tr("평행키 - 한쪽 둥근형"), static_cast<int>(KeyType::OneRound));
    m_comboType->addItem(tr("반달키"), static_cast<int>(KeyType::Woodruff));
    formLayout->addRow(tr("종류 :"), m_comboType);

    m_comboView = new QComboBox(this);
    m_comboView->addItem(tr("윗면 (b x L)"), static_cast<int>(KeyView::Top));
    m_comboView->addItem(tr("옆면 (h x L)"), static_cast<int>(KeyView::Front));
    formLayout->addRow(tr("보는 방향 :"), m_comboView);

    m_comboSize = new QComboBox(this);
    formLayout->addRow(tr("호칭 :"), m_comboSize);

    m_comboLength = new QComboBox(this);
    m_chkTwoPoint = new QCheckBox(tr("2점 지정"), this);
    QHBoxLayout *lengthLay = new QHBoxLayout;
    lengthLay->setContentsMargins(0, 0, 0, 0);
    lengthLay->addWidget(m_comboLength);
    lengthLay->addWidget(m_chkTwoPoint);
    formLayout->addRow(tr("길이(L) :"), lengthLay);

    m_comboOutlineLayer = new QComboBox(this);
    populateLayerCombo(ctx, m_comboOutlineLayer);
    formLayout->addRow(tr("외형선 레이어 :"), m_comboOutlineLayer);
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

    connect(m_comboType, &QComboBox::currentIndexChanged, this, &KeySetupDialog::onTypeChanged);
    connect(m_comboSize, &QComboBox::currentIndexChanged, this, &KeySetupDialog::onSizeChanged);
    connect(m_chkTwoPoint, &QCheckBox::toggled, this, &KeySetupDialog::onTwoPointModeToggled);
    populateSizeCombo();
    selectSize(QString());
    selectLength(40.0);
}

void KeySetupDialog::populateLayerCombo(IAppContext *ctx, QComboBox *combo) {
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

const QVector<KeySize> &KeySetupDialog::currentTable() const {
    return selectedType() == KeyType::Woodruff ? kKsWoodruffKeys() : kKsParallelKeys();
}

void KeySetupDialog::populateSizeCombo() {
    m_listIsWoodruff = (selectedType() == KeyType::Woodruff);
    m_comboSize->clear();
    const QVector<KeySize> &sizes = currentTable();
    for (int i = 0; i < sizes.size(); ++i) {
        const KeySize &sz = sizes.at(i);
        QString text = sz.label;
        if (sz.shaftMax > 0.0) text += tr("  (축 %1~%2)").arg(sz.shaftMin).arg(sz.shaftMax);
        m_comboSize->addItem(text, sz.label);
    }
}

void KeySetupDialog::selectSize(const QString &label) {
    int idx = m_comboSize->findData(label);
    if (idx < 0)   // 이 종류에 없는 호칭이면 기본 호칭
        idx = m_comboSize->findData(m_listIsWoodruff ? QStringLiteral("6x22") : QStringLiteral("10x8"));
    if (idx >= 0) m_comboSize->setCurrentIndex(idx);
}

void KeySetupDialog::selectLength(double length) {
    for (int i = 0; i < m_comboLength->count(); ++i) {
        if (m_comboLength->itemData(i).toDouble() >= length - 1e-9) {
            m_comboLength->setCurrentIndex(i);
            return;
        }
    }
    m_comboLength->setCurrentIndex(m_comboLength->count() - 1);
}

void KeySetupDialog::onTypeChanged(int) {
    // 평행키끼리는 같은 표를 쓰므로 호칭과 길이를 그대로 둔다.
    if (m_listIsWoodruff != (selectedType() == KeyType::Woodruff)) {
        const double length = selectedLength();
        populateSizeCombo();
        selectSize(QString());
        selectLength(length);
    }
    updateLengthEnabled();
}

void KeySetupDialog::onSizeChanged(int index) {
    if (index < 0 || m_listIsWoodruff) return;   // 반달키는 길이 목록을 쓰지 않는다
    const double b = selectedSize().b;
    const double prev = selectedLength();
    m_comboLength->clear();
    const QVector<int> &lengths = kKsKeyLengths();
    for (int i = 0; i < lengths.size(); ++i) {
        if (lengths.at(i) > b)                   // 폭보다 짧은 키는 없다
            m_comboLength->addItem(tr("%1 mm").arg(lengths.at(i)), lengths.at(i));
    }
    selectLength(prev);
}

void KeySetupDialog::onTwoPointModeToggled(bool) {
    updateLengthEnabled();
}

void KeySetupDialog::updateLengthEnabled() {
    const bool parallel = (selectedType() != KeyType::Woodruff);
    m_chkTwoPoint->setEnabled(parallel);
    m_comboLength->setEnabled(parallel && !m_chkTwoPoint->isChecked());
}

KeyType KeySetupDialog::selectedType() const {
    return static_cast<KeyType>(m_comboType->currentData().toInt());
}

KeyView KeySetupDialog::selectedView() const {
    return static_cast<KeyView>(m_comboView->currentData().toInt());
}

KeySize KeySetupDialog::selectedSize() const {
    const QVector<KeySize> &sizes = currentTable();
    const int idx = m_comboSize->currentIndex();   // 콤보 순서 = 규격표 순서
    if (idx >= 0 && idx < sizes.size()) return sizes.at(idx);
    return sizes.isEmpty() ? KeySize() : sizes.first();
}

double KeySetupDialog::selectedLength() const {
    return m_comboLength->currentData().toDouble();
}

bool KeySetupDialog::twoPointMode() const {
    return m_chkTwoPoint->isChecked();
}

QString KeySetupDialog::selectedOutlineLayer() const {
    return m_comboOutlineLayer->currentData().toString();
}

bool KeySetupDialog::centerlineEnabled() const {
    return m_chkCenterline->isChecked();
}

bool KeySetupDialog::sideViewEnabled() const {
    return m_chkSideView->isChecked();
}

void KeySetupDialog::setInitialSelection(KeyType type, KeyView view, const QString &sizeLabel, double length,
                                         bool twoPointMode, const QString &outlineLayer,
                                         bool centerlineEnabled, bool sideViewEnabled) {
    // 순서 중요: 종류 → 호칭 목록 → 길이 목록 순으로 채워진다.
    m_comboType->setCurrentIndex(m_comboType->findData(static_cast<int>(type)));
    m_comboView->setCurrentIndex(m_comboView->findData(static_cast<int>(view)));
    selectSize(sizeLabel);
    selectLength(length);
    m_chkTwoPoint->setChecked(twoPointMode);

    const int outlineIdx = m_comboOutlineLayer->findData(outlineLayer);
    m_comboOutlineLayer->setCurrentIndex(outlineIdx >= 0 ? outlineIdx : 0);

    m_chkCenterline->setChecked(centerlineEnabled);
    m_chkSideView->setChecked(sideViewEnabled);
    updateLengthEnabled();
}
