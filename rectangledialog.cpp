#include "rectangledialog.h"
#include "iappcontext.h"
#include "layermanager.h"
#include "layer.h"

#include <QLineEdit>
#include <QCheckBox>
#include <QComboBox>
#include <QRadioButton>
#include <QLabel>
#include <QGroupBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QDialogButtonBox>
#include <QPushButton>
#include <QDoubleValidator>
#include <QMessageBox>
#include <QPixmap>
#include <QIcon>
#include <QtMath>

// ─────────────────────────────────────────────
// RectangleDialog 구현
// ─────────────────────────────────────────────
RectangleDialog::RectangleDialog(IAppContext *ctx, QWidget *parent)
    : QDialog(parent),
      m_editX(nullptr), m_editY(nullptr), m_editR(nullptr),
      m_chkAll(nullptr), m_chkTopLeft(nullptr), m_chkBottomLeft(nullptr),
      m_chkTopRight(nullptr), m_chkBottomRight(nullptr),
      m_chkCenterline(nullptr), m_comboLayer(nullptr),
      m_radioPolyline(nullptr), m_radioLine(nullptr)
{
    setWindowTitle(tr("사각형 그리기"));
    setFixedWidth(360);
    setupUI(ctx);
}

void RectangleDialog::setupUI(IAppContext *ctx) {
    QVBoxLayout *mainLayout = new QVBoxLayout(this);

    // 숫자 입력 검증기: 0 이상의 실수만 허용 (소수점 4자리까지)
    QDoubleValidator *validator = new QDoubleValidator(0.0, 1.0e9, 4, this);
    validator->setNotation(QDoubleValidator::StandardNotation);

    // ── X / Y 크기 ───────────────────────────────────────────
    QFormLayout *sizeForm = new QFormLayout;
    m_editX = new QLineEdit(this);
    m_editX->setValidator(validator);
    m_editY = new QLineEdit(this);
    m_editY->setValidator(validator);
    sizeForm->addRow(tr("X 크기 :"), m_editX);
    sizeForm->addRow(tr("Y 크기 :"), m_editY);
    mainLayout->addLayout(sizeForm);

    // ── R 그룹 (R값 + 모서리 선택) ──────────────────────────
    QGroupBox *rGroup = new QGroupBox(tr("R"), this);
    QVBoxLayout *rLayout = new QVBoxLayout(rGroup);

    QFormLayout *rForm = new QFormLayout;
    m_editR = new QLineEdit(this);
    m_editR->setValidator(validator);
    rForm->addRow(tr("R값 :"), m_editR);
    rLayout->addLayout(rForm);

    // 모서리 체크박스 한 줄: 전체 / 좌상 / 좌하 / 우상 / 우하
    m_chkAll         = new QCheckBox(tr("전체"), this);
    m_chkTopLeft     = new QCheckBox(tr("좌상"), this);
    m_chkBottomLeft  = new QCheckBox(tr("좌하"), this);
    m_chkTopRight    = new QCheckBox(tr("우상"), this);
    m_chkBottomRight = new QCheckBox(tr("우하"), this);

    QHBoxLayout *cornerLay = new QHBoxLayout;
    cornerLay->setContentsMargins(0, 0, 0, 0);
    cornerLay->addWidget(m_chkAll);
    cornerLay->addWidget(m_chkTopLeft);
    cornerLay->addWidget(m_chkBottomLeft);
    cornerLay->addWidget(m_chkTopRight);
    cornerLay->addWidget(m_chkBottomRight);
    cornerLay->addStretch();
    rLayout->addLayout(cornerLay);
    mainLayout->addWidget(rGroup);

    // "전체"는 사용자가 직접 클릭했을 때만(clicked) 네 모서리를 바꾼다.
    // (toggled 를 쓰면 개별 모서리 동기화 때 다시 네 모서리를 덮어써 버린다)
    connect(m_chkAll, &QCheckBox::clicked, this, &RectangleDialog::onAllCornersClicked);
    connect(m_chkTopLeft,     &QCheckBox::toggled, this, &RectangleDialog::onCornerToggled);
    connect(m_chkBottomLeft,  &QCheckBox::toggled, this, &RectangleDialog::onCornerToggled);
    connect(m_chkTopRight,    &QCheckBox::toggled, this, &RectangleDialog::onCornerToggled);
    connect(m_chkBottomRight, &QCheckBox::toggled, this, &RectangleDialog::onCornerToggled);

    // ── 중심선 ───────────────────────────────────────────────
    m_chkCenterline = new QCheckBox(tr("중심선"), this);
    mainLayout->addWidget(m_chkCenterline);

    // ── 사각형 레이어 ────────────────────────────────────────
    QFormLayout *layerForm = new QFormLayout;
    m_comboLayer = new QComboBox(this);
    populateLayerCombo(ctx);
    layerForm->addRow(tr("사각형 레이어 :"), m_comboLayer);

    // ── 생성 객체: 폴리라인 / 라인 ───────────────────────────
    // 두 라디오 버튼은 같은 부모(this)·같은 레이아웃 줄에 있어 자동으로 하나만 선택된다
    m_radioPolyline = new QRadioButton(tr("폴리라인"), this);
    m_radioLine     = new QRadioButton(tr("라인"), this);
    m_radioPolyline->setChecked(true); // 기본 = 폴리라인
    QHBoxLayout *typeLay = new QHBoxLayout;
    typeLay->setContentsMargins(0, 0, 0, 0);
    typeLay->addWidget(m_radioPolyline);
    typeLay->addWidget(m_radioLine);
    typeLay->addStretch();
    layerForm->addRow(tr("생성 객체 :"), typeLay);
    mainLayout->addLayout(layerForm);

    // ── 확인 / 취소 ──────────────────────────────────────────
    QDialogButtonBox *btnBox =
        new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    btnBox->button(QDialogButtonBox::Ok)->setText(tr("확인"));
    btnBox->button(QDialogButtonBox::Cancel)->setText(tr("취소"));
    connect(btnBox, &QDialogButtonBox::accepted, this, &RectangleDialog::accept);
    connect(btnBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
    mainLayout->addWidget(btnBox);
}

void RectangleDialog::populateLayerCombo(IAppContext *ctx) {
    m_comboLayer->clear();
    // 첫 항목: 데이터가 빈 문자열 → "현재 레이어 사용"
    m_comboLayer->addItem(tr(" 현재 레이어 "), QString());
    if (!ctx || !ctx->layerManager()) return;

    // 도면의 모든 레이어를 색상 아이콘과 함께 나열
    const auto &layers = ctx->layerManager()->getAllLayers();
    for (int i = 0; i < layers.size(); ++i) {
        QPixmap pixmap(14, 14);
        pixmap.fill(layers[i].color());
        m_comboLayer->addItem(QIcon(pixmap), layers[i].name(), layers[i].name());
    }
}

// ─────────────────────────────────────────────
// 체크박스 연동
// ─────────────────────────────────────────────
void RectangleDialog::onAllCornersClicked(bool checked) {
    // 네 모서리를 한 번에 설정하는 동안 onCornerToggled 가 끼어들지 않도록 시그널 차단
    QCheckBox *corners[4] = { m_chkTopLeft, m_chkBottomLeft, m_chkTopRight, m_chkBottomRight };
    for (int i = 0; i < 4; ++i) {
        bool old = corners[i]->blockSignals(true);
        corners[i]->setChecked(checked);
        corners[i]->blockSignals(old);
    }
}

void RectangleDialog::onCornerToggled(bool checked) {
    Q_UNUSED(checked);
    syncAllCheckBox();
}

void RectangleDialog::syncAllCheckBox() {
    // 네 모서리가 모두 켜졌을 때만 "전체"를 체크 상태로 보여준다
    bool all = m_chkTopLeft->isChecked() && m_chkBottomLeft->isChecked() &&
               m_chkTopRight->isChecked() && m_chkBottomRight->isChecked();
    bool old = m_chkAll->blockSignals(true);
    m_chkAll->setChecked(all);
    m_chkAll->blockSignals(old);
}

// ─────────────────────────────────────────────
// 입력 검증
// ─────────────────────────────────────────────
double RectangleDialog::parseNumber(const QLineEdit *edit, bool *ok) {
    QString text = edit->text().trimmed();
    if (text.isEmpty()) {
        if (ok) *ok = false;
        return 0.0;
    }
    return text.toDouble(ok);
}

void RectangleDialog::accept() {
    bool okX = false, okY = false;
    double x = parseNumber(m_editX, &okX);
    double y = parseNumber(m_editY, &okY);

    // X / Y 크기는 반드시 0보다 커야 한다
    if (!okX || !okY || x <= 0.0 || y <= 0.0) {
        QMessageBox::warning(this, tr("사각형 그리기"),
                             tr("X 크기와 Y 크기를 0보다 큰 값으로 입력하세요."));
        if (!okX || x <= 0.0) m_editX->setFocus();
        else m_editY->setFocus();
        return;
    }

    // R값: 모서리가 하나라도 체크되어 있을 때만 검사한다
    bool anyCorner = filletTopLeft() || filletBottomLeft() ||
                     filletTopRight() || filletBottomRight();
    if (anyCorner) {
        bool okR = false;
        double r = parseNumber(m_editR, &okR);
        if (!okR || r <= 0.0) {
            QMessageBox::warning(this, tr("사각형 그리기"),
                                 tr("필렛할 모서리를 선택했으면 R값을 0보다 크게 입력하세요."));
            m_editR->setFocus();
            return;
        }
        // 같은 변 양 끝이 둘 다 필렛될 수 있으므로 R은 짧은 변의 절반을 넘을 수 없다
        double maxR = qMin(x, y) * 0.5;
        if (r > maxR + 1e-9) {
            QMessageBox::warning(this, tr("사각형 그리기"),
                                 tr("R값은 짧은 변의 절반(%1) 이하여야 합니다.").arg(maxR));
            m_editR->setFocus();
            return;
        }
    }

    QDialog::accept();
}

// ─────────────────────────────────────────────
// 결과값 조회
// ─────────────────────────────────────────────
double RectangleDialog::sizeX() const { return m_editX->text().trimmed().toDouble(); }
double RectangleDialog::sizeY() const { return m_editY->text().trimmed().toDouble(); }

double RectangleDialog::radius() const {
    // 빈칸이면 toDouble() 이 0 을 돌려주므로 "필렛 없음"과 같아진다
    return m_editR->text().trimmed().toDouble();
}

bool RectangleDialog::filletTopLeft() const     { return m_chkTopLeft->isChecked(); }
bool RectangleDialog::filletBottomLeft() const  { return m_chkBottomLeft->isChecked(); }
bool RectangleDialog::filletTopRight() const    { return m_chkTopRight->isChecked(); }
bool RectangleDialog::filletBottomRight() const { return m_chkBottomRight->isChecked(); }
bool RectangleDialog::centerlineEnabled() const { return m_chkCenterline->isChecked(); }

QString RectangleDialog::selectedLayer() const {
    return m_comboLayer->currentData().toString();
}

bool RectangleDialog::useLines() const {
    return m_radioLine->isChecked();
}

// ─────────────────────────────────────────────
// 마지막 사용값 복원
// ─────────────────────────────────────────────
void RectangleDialog::setInitialValues(double sizeX, double sizeY, double radius,
                                       bool topLeft, bool bottomLeft,
                                       bool topRight, bool bottomRight,
                                       bool centerline, const QString &layerName,
                                       bool useLines) {
    // 'g' 형식: 100 → "100", 12.5 → "12.5" 처럼 불필요한 0 없이 표시
    m_editX->setText(QString::number(sizeX, 'g', 10));
    m_editY->setText(QString::number(sizeY, 'g', 10));
    m_editR->setText(radius > 0.0 ? QString::number(radius, 'g', 10) : QString());

    m_chkTopLeft->setChecked(topLeft);
    m_chkBottomLeft->setChecked(bottomLeft);
    m_chkTopRight->setChecked(topRight);
    m_chkBottomRight->setChecked(bottomRight);
    syncAllCheckBox();

    m_chkCenterline->setChecked(centerline);

    int idx = m_comboLayer->findData(layerName);
    m_comboLayer->setCurrentIndex(idx >= 0 ? idx : 0);

    // 생성 객체 종류 (라디오 버튼은 한쪽만 켜면 다른 쪽이 자동으로 꺼진다)
    if (useLines) m_radioLine->setChecked(true);
    else          m_radioPolyline->setChecked(true);

    // 대화상자가 뜨면 바로 X 크기를 고칠 수 있게 전체 선택
    m_editX->setFocus();
    m_editX->selectAll();
}
