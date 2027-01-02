#include "pinsetupdialog.h"
#include "layerselectbox.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QVBoxLayout>

PinSetupDialog::PinSetupDialog(LayerManager *mgr, QWidget *parent) : QDialog(parent) {
    setWindowTitle(tr("핀 설정"));
    setMinimumWidth(340);

    m_type = new QComboBox(this);
    m_type->addItem(tr("평행 핀 (KS B ISO 2338)"), static_cast<int>(PinType::Parallel));
    m_type->addItem(tr("맞춤 핀 (KS B ISO 8734)"), static_cast<int>(PinType::Dowel));
    m_type->addItem(tr("테이퍼 핀 (KS B ISO 2339)"), static_cast<int>(PinType::Taper));
    m_type->addItem(tr("스프링 핀 (KS B ISO 8752)"), static_cast<int>(PinType::Spring));
    m_type->addItem(tr("분할 핀 (KS B ISO 1234)"), static_cast<int>(PinType::Split));
    m_type->addItem(tr("암나사붙이 테이퍼 핀 (KS B 1308)"), static_cast<int>(PinType::TaperInner));
    m_type->addItem(tr("수나사붙이 테이퍼 핀 (KS B 1308)"), static_cast<int>(PinType::TaperOuter));
    m_type->setToolTip(tr("평행 핀은 양 끝을 모따기하고, 맞춤 핀은 한쪽 끝만 모따기하고 반대쪽은 둥글다.\n"
                          "테이퍼 핀은 1:50 으로 굵어지고, 호칭 지름은 가는 쪽 지름이다.\n"
                          "스프링 핀은 옆이 갈라진 관이고, 호칭 지름은 끼우는 구멍의 지름이다.\n"
                          "분할 핀도 호칭 지름은 구멍의 지름이고, 길이는 고리 바로 아래부터 짧은 다리 끝까지이다.\n"
                          "나사붙이 테이퍼 핀은 굵은 쪽 끝의 나사로 핀을 당겨 뺄 수 있고, 길이는 나사까지 포함한다"));

    m_size = new QComboBox(this);
    m_length = new QComboBox(this);
    m_twoPoints = new QCheckBox(tr("2점 지정"), this);
    m_twoPoints->setToolTip(tr("기준점과 다음 점 사이의 거리를 핀 길이로 쓴다"));
    QHBoxLayout *lengthRow = new QHBoxLayout;
    lengthRow->addWidget(m_length, 1);
    lengthRow->addWidget(m_twoPoints);

    m_fit = new QComboBox(this);

    m_centerLine = new QCheckBox(tr("중심선"), this);
    m_endView = new QCheckBox(tr("끝면도"), this);
    m_endView->setToolTip(tr("모따기한 끝(테이퍼 핀은 가는 끝, 분할 핀은 다리 끝)에서 본 그림을 함께 그린다"));
    m_dimensions = new QCheckBox(tr("치수선"), this);
    m_dimensions->setToolTip(tr("핀 길이와 지름(끼워맞춤 기호 포함)을 치수로 넣는다. 테이퍼 핀은 1:50 표시도, 나사가 있으면 나사 호칭도 넣는다"));
    QHBoxLayout *optionRow = new QHBoxLayout;
    optionRow->addWidget(m_centerLine);
    optionRow->addWidget(m_endView);
    optionRow->addWidget(m_dimensions);
    optionRow->addStretch();

    m_outlineLayer = new QComboBox(this);
    LayerSelectBox::fill(m_outlineLayer, mgr, tr("(현재 레이어)"));
    m_centerLayer = new QComboBox(this);
    LayerSelectBox::fill(m_centerLayer, mgr, tr("(도면 설정의 중심선 레이어)"));
    m_dimLayer = new QComboBox(this);
    LayerSelectBox::fill(m_dimLayer, mgr, tr("(치수 스타일의 레이어)"));

    m_hiddenLayer = new QComboBox(this);
    LayerSelectBox::fill(m_hiddenLayer, mgr, tr("(숨은선 레이어)"));
    m_hiddenLayer->setToolTip(tr("암나사붙이 테이퍼 핀의 나사 구멍을 그릴 레이어"));
    m_threadLayer = new QComboBox(this);
    LayerSelectBox::fill(m_threadLayer, mgr, tr("(외형선과 같은 레이어)"));
    m_threadLayer->setToolTip(tr("수나사붙이 테이퍼 핀의 나사 골지름선을 그릴 레이어"));

    QFormLayout *form = new QFormLayout;
    form->addRow(tr("종류 :"), m_type);
    form->addRow(tr("호칭 지름 :"), m_size);
    form->addRow(tr("길이(L) :"), lengthRow);
    form->addRow(tr("끼워맞춤 :"), m_fit);
    form->addRow(QString(), optionRow);
    form->addRow(tr("외형선 레이어 :"), m_outlineLayer);
    form->addRow(tr("중심선 레이어 :"), m_centerLayer);
    form->addRow(tr("치수 레이어 :"), m_dimLayer);
    form->addRow(tr("숨은선 레이어 :"), m_hiddenLayer);
    form->addRow(tr("골지름선 레이어 :"), m_threadLayer);

    QDialogButtonBox *buttons =
        new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &PinSetupDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &PinSetupDialog::reject);

    QVBoxLayout *mainLayout = new QVBoxLayout(this);
    mainLayout->addLayout(form);
    mainLayout->addWidget(buttons);

    connect(m_type, &QComboBox::currentIndexChanged, this, &PinSetupDialog::onTypeChanged);
    connect(m_size, &QComboBox::currentIndexChanged, this, &PinSetupDialog::onSizeChanged);
    // 쓰지 않는 값은 고르지 못하게 끈다
    connect(m_twoPoints, &QCheckBox::toggled, m_length, &QComboBox::setDisabled);
    connect(m_centerLine, &QCheckBox::toggled, m_centerLayer, &QComboBox::setEnabled);
    connect(m_dimensions, &QCheckBox::toggled, m_dimLayer, &QComboBox::setEnabled);

    onTypeChanged(0);
    setOptions(PinOptions());
}

PinType PinSetupDialog::selectedType() const {
    return static_cast<PinType>(m_type->currentData().toInt());
}

void PinSetupDialog::selectData(QComboBox *combo, const QString &data, int fallback) {
    const int i = combo->findData(data);
    combo->setCurrentIndex(i >= 0 ? i : fallback);
}

void PinSetupDialog::selectLength(double length) {
    for (int i = 0; i < m_length->count(); ++i) {
        if (m_length->itemData(i).toDouble() >= length - 1e-9) {
            m_length->setCurrentIndex(i);
            return;
        }
    }
    m_length->setCurrentIndex(m_length->count() - 1);
}

void PinSetupDialog::onTypeChanged(int) {
    // 종류를 바꿔도 고른 지름과 공차는 그 종류에 있으면 그대로 둔다
    const QString size = m_size->currentData().toString();
    const QString fit = m_fit->currentData().toString();
    const double length = m_length->currentData().toDouble();

    m_size->clear();
    const QVector<PinSize> &sizes = kKsPins(selectedType());
    for (int i = 0; i < sizes.size(); ++i)
        m_size->addItem(sizes.at(i).major > 0.0
                            ? QStringLiteral("Ø%1 (M%2)").arg(sizes.at(i).label).arg(sizes.at(i).major)
                            : QStringLiteral("Ø%1").arg(sizes.at(i).label), sizes.at(i).label);
    selectData(m_size, size, 0);

    m_fit->clear();
    if (selectedType() == PinType::Spring) {
        m_fit->addItem(tr("끼우기 전 (바깥지름 d1)"), kSpringFree);
        m_fit->addItem(tr("구멍에 끼운 상태 (구멍 지름)"), kSpringInserted);
    } else if (selectedType() == PinType::Split) {
        m_fit->addItem(tr("없음 (헐겁게 끼움)"), QString());
    } else if (selectedType() == PinType::Taper || selectedType() == PinType::TaperInner ||
               selectedType() == PinType::TaperOuter)
        m_fit->addItem(QStringLiteral("h10"), QStringLiteral("h10"));
    else
        m_fit->addItem(QStringLiteral("m6"), QStringLiteral("m6"));
    if (selectedType() == PinType::Parallel)
        m_fit->addItem(QStringLiteral("h8"), QStringLiteral("h8"));
    selectData(m_fit, fit, 0);
    selectLength(length);

    // 나사가 있는 핀에서만 쓰는 레이어
    m_hiddenLayer->setEnabled(selectedType() == PinType::TaperInner);
    m_threadLayer->setEnabled(selectedType() == PinType::TaperOuter);
}

void PinSetupDialog::onSizeChanged(int index) {
    if (index < 0) return;
    const PinSize size = selectedSize();
    const double previous = m_length->currentData().toDouble();
    m_length->clear();
    const QVector<int> &lengths = kKsPinLengths(selectedType());
    for (int i = 0; i < lengths.size(); ++i) {
        const int length = lengths.at(i);
        if (length >= size.lMin && length <= size.lMax)
            m_length->addItem(tr("%1 mm").arg(length), length);
    }
    selectLength(previous);
}

PinSize PinSetupDialog::selectedSize() const {
    const QVector<PinSize> &sizes = kKsPins(selectedType());
    const int i = m_size->currentIndex();   // 콤보 순서 = 규격표 순서
    return (i >= 0 && i < sizes.size()) ? sizes.at(i) : PinSize();
}

void PinSetupDialog::setOptions(const PinOptions &o) {
    // 종류 → 지름 → 길이 순으로 목록이 채워진다
    m_type->setCurrentIndex(qMax(0, m_type->findData(static_cast<int>(o.type))));
    selectData(m_size, o.size, 0);
    selectLength(o.length);
    selectData(m_fit, o.fit, 0);
    m_twoPoints->setChecked(o.twoPoints);
    m_centerLine->setChecked(o.centerLine);
    m_endView->setChecked(o.endView);
    m_dimensions->setChecked(o.dimensions);
    m_length->setDisabled(o.twoPoints);
    m_centerLayer->setEnabled(o.centerLine);
    m_dimLayer->setEnabled(o.dimensions);
    LayerSelectBox::select(m_outlineLayer, o.outlineLayer);
    LayerSelectBox::select(m_centerLayer, o.centerLayer);
    LayerSelectBox::select(m_dimLayer, o.dimLayer);
    LayerSelectBox::select(m_hiddenLayer, o.hiddenLayer);
    LayerSelectBox::select(m_threadLayer, o.threadLayer);
}

PinOptions PinSetupDialog::options() const {
    PinOptions o;
    o.type = selectedType();
    o.size = m_size->currentData().toString();
    o.length = m_length->currentData().toDouble();
    o.twoPoints = m_twoPoints->isChecked();
    o.fit = m_fit->currentData().toString();
    o.centerLine = m_centerLine->isChecked();
    o.endView = m_endView->isChecked();
    o.dimensions = m_dimensions->isChecked();
    o.outlineLayer = m_outlineLayer->currentData().toString();
    o.centerLayer = m_centerLayer->currentData().toString();
    o.dimLayer = m_dimLayer->currentData().toString();
    o.hiddenLayer = m_hiddenLayer->currentData().toString();
    o.threadLayer = m_threadLayer->currentData().toString();
    return o;
}
