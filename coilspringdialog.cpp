#include "coilspringdialog.h"
#include "coilspringpreview.h"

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

using spring::Spec;

namespace {

QString num(double v) { return QString::number(qRound64(v * 100.0) / 100.0, 'g', 8); }

QString cell(const QString &name, const QString &value)
{
    return QStringLiteral("<td>%1&nbsp;</td><td style='padding-right:20px'><b>%2</b></td>").arg(name, value);
}

} // namespace

QDoubleSpinBox *CoilSpringDialog::spin(double low, double high, int decimals, double step, const QString &suffix)
{
    QDoubleSpinBox *b = new QDoubleSpinBox(this);
    b->setRange(low, high);
    b->setDecimals(decimals);
    b->setSingleStep(step);
    b->setSuffix(suffix);
    connect(b, &QDoubleSpinBox::valueChanged, this, &CoilSpringDialog::refresh);
    return b;
}

CoilSpringDialog::CoilSpringDialog(LayerManager *mgr, double drawingScale, QWidget *parent)
    : QDialog(parent), m_scale(drawingScale > 0.0 ? drawingScale : 1.0)
{
    setWindowTitle(tr("압축 코일 스프링 (표시 방법 KS B 0005)"));
    m_updating = true;

    m_material = new QComboBox(this);
    const QVector<spring::Material> &mats = spring::materials();
    for (int i = 0; i < mats.size(); ++i)
        m_material->addItem(mats.at(i).g > 0.0 ? QStringLiteral("%1 (%2)").arg(mats.at(i).name, mats.at(i).note)
                                               : mats.at(i).note, i);
    m_base = new QComboBox(this);
    m_base->addItem(tr("바깥지름"), Spec::Outer);
    m_base->addItem(tr("평균 지름"), Spec::Mean);
    m_base->addItem(tr("안지름"), Spec::Inner);
    m_end = new QComboBox(this);
    m_end->addItem(tr("맞댐끝 (연삭)"), Spec::ClosedGround);
    m_end->addItem(tr("맞댐끝 (무연삭)"), Spec::ClosedPlain);
    m_end->addItem(tr("벌림끝 (연삭)"), Spec::OpenGround);
    m_end->addItem(tr("벌림끝 (무연삭)"), Spec::OpenPlain);
    m_hand = new QComboBox(this);
    m_hand->addItem(tr("오른쪽"), false);
    m_hand->addItem(tr("왼쪽"), true);
    m_view = new QComboBox(this);
    m_view->addItem(tr("외관도"), Spec::External);
    m_view->addItem(tr("단면도"), Spec::Section);
    m_view->addItem(tr("간략도"), Spec::Simple);
    m_axis = new QComboBox(this);
    m_axis->addItem(tr("세로"), false);
    m_axis->addItem(tr("가로"), true);
    m_pick = new QComboBox(this);
    m_pick->addItem(tr("아래(왼쪽) 끝면 가운데"), Spec::Bottom);
    m_pick->addItem(tr("스프링 가운데"), Spec::Middle);
    m_pick->addItem(tr("위(오른쪽) 끝면 가운데"), Spec::Top);

    const QString mm = tr(" mm");
    m_g      = spin(1000.0, 300000.0, 0, 500.0, tr(" N/mm²"));
    m_wire   = spin(0.05, 100.0, 2, 0.1, mm);
    m_coil   = spin(0.1, 2000.0, 2, 0.5, mm);
    m_active = spin(1.0, 200.0, 2, 0.25, QString());
    m_seat   = spin(0.0, 5.0, 2, 0.25, QString());
    m_free   = spin(0.5, 10000.0, 2, 1.0, mm);
    m_len1   = spin(0.0, 10000.0, 2, 1.0, mm);
    m_len2   = spin(0.0, 10000.0, 2, 1.0, mm);
    m_len1->setSpecialValueText(tr("없음"));        // 0 = 요목표에 적지 않음
    m_len2->setSpecialValueText(tr("없음"));
    m_g->setToolTip(tr("재료를 고르면 들어갑니다. 스테인리스 값은 KS B 2400 원문과 맞춰 보고 쓰세요."));
    m_seat->setToolTip(tr("한쪽 끝에서 눌리지 않는 감김수입니다. 총 감김수 = 유효 감김수 + 자리 감김수 × 2"));

    QGroupBox *sizeBox = new QGroupBox(tr("스프링"), this);
    QFormLayout *fs = new QFormLayout(sizeBox);
    fs->addRow(tr("재료"), m_material);
    fs->addRow(tr("가로탄성계수 G"), m_g);
    fs->addRow(tr("선 지름 d"), m_wire);
    fs->addRow(tr("코일 지름 기준"), m_base);
    fs->addRow(tr("코일 지름"), m_coil);
    fs->addRow(tr("유효 감김수"), m_active);
    fs->addRow(tr("자리 감김수 (한쪽)"), m_seat);
    fs->addRow(tr("자유 길이"), m_free);
    fs->addRow(tr("코일 끝 모양"), m_end);
    fs->addRow(tr("감김 방향"), m_hand);
    fs->addRow(tr("지정 길이"), m_len1);
    fs->addRow(tr("최대 압축 길이"), m_len2);

    m_center  = new QCheckBox(tr("중심선"), this);
    m_shorten = new QCheckBox(tr("가운데 일부 생략"), this);
    m_dims    = new QCheckBox(tr("치수"), this);
    m_table   = new QCheckBox(tr("요목표"), this);
    QGroupBox *drawBox = new QGroupBox(tr("그림"), this);
    QGridLayout *gd = new QGridLayout(drawBox);
    gd->addWidget(new QLabel(tr("그림"), this), 0, 0);
    gd->addWidget(m_view, 0, 1);
    gd->addWidget(new QLabel(tr("축 방향"), this), 1, 0);
    gd->addWidget(m_axis, 1, 1);
    gd->addWidget(new QLabel(tr("클릭하는 점"), this), 2, 0);
    gd->addWidget(m_pick, 2, 1);
    gd->addWidget(m_center, 3, 0);
    gd->addWidget(m_shorten, 3, 1);
    gd->addWidget(m_dims, 4, 0);
    gd->addWidget(m_table, 4, 1);
    gd->setColumnStretch(1, 1);

    m_layers = new LayerSelectBox(mgr, this);
    m_layers->addCenter(mgr);
    m_layers->addTable(mgr);

    m_info = new QLabel(this);
    m_info->setTextFormat(Qt::RichText);
    QGroupBox *infoBox = new QGroupBox(tr("계산 값"), this);
    QVBoxLayout *vi = new QVBoxLayout(infoBox);
    vi->addWidget(m_info);
    m_message = new QLabel(this);
    m_message->setWordWrap(true);
    m_message->setStyleSheet(QStringLiteral("color:#8a4b00"));
    m_preview = new CoilSpringPreview(this);

    // 왼쪽 두 줄: 스프링 | 그림·레이어, 오른쪽: 미리보기
    QVBoxLayout *left = new QVBoxLayout;
    left->addWidget(sizeBox);
    left->addStretch(1);
    QVBoxLayout *middle = new QVBoxLayout;
    middle->addWidget(drawBox);
    middle->addWidget(m_layers);
    middle->addStretch(1);
    QVBoxLayout *right = new QVBoxLayout;
    right->addWidget(m_preview, 1);
    right->addWidget(infoBox);
    QHBoxLayout *top = new QHBoxLayout;
    top->addLayout(left);
    top->addLayout(middle);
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

    connect(m_material, &QComboBox::currentIndexChanged, this, &CoilSpringDialog::onMaterialChanged);
    connect(m_g, &QDoubleSpinBox::valueChanged, this, &CoilSpringDialog::onModulusChanged);
    connect(m_base, &QComboBox::currentIndexChanged, this, &CoilSpringDialog::onBaseChanged);
    QComboBox *const combos[5] = {m_end, m_hand, m_view, m_axis, m_pick};
    for (int i = 0; i < 5; ++i)
        connect(combos[i], &QComboBox::currentIndexChanged, this, &CoilSpringDialog::refresh);
    QCheckBox *const checks[4] = {m_center, m_shorten, m_dims, m_table};
    for (int i = 0; i < 4; ++i)
        connect(checks[i], &QCheckBox::toggled, this, &CoilSpringDialog::refresh);

    const QScreen *scr = screen();
    resize(1160, scr ? qMin(660, scr->availableGeometry().height() - 60) : 660);
    setChoice(CoilSpringChoice());
}

void CoilSpringDialog::setChoice(const CoilSpringChoice &c)
{
    m_updating = true;
    const Spec &s = c.spec;
    m_material->setCurrentIndex(qMax(0, m_material->findData(s.material)));
    m_g->setValue(s.g);
    m_wire->setValue(s.d);
    m_base->setCurrentIndex(qMax(0, m_base->findData(s.base)));
    m_lastBase = m_base->currentData().toInt();
    m_coil->setValue(s.coilDia);
    m_active->setValue(s.active);
    m_seat->setValue(s.seat);
    m_free->setValue(s.freeLen);
    m_end->setCurrentIndex(qMax(0, m_end->findData(s.end)));
    m_hand->setCurrentIndex(s.leftHand ? 1 : 0);
    m_len1->setValue(s.len1);
    m_len2->setValue(s.len2);
    m_view->setCurrentIndex(qMax(0, m_view->findData(s.view)));
    m_axis->setCurrentIndex(s.horizontal ? 1 : 0);
    m_pick->setCurrentIndex(qMax(0, m_pick->findData(s.pick)));
    m_center->setChecked(s.center);
    m_shorten->setChecked(s.shorten);
    m_dims->setChecked(s.dims);
    m_table->setChecked(s.table);
    m_layers->setLayers(c.layers);
    m_updating = false;
    refresh();
}

CoilSpringChoice CoilSpringDialog::choice() const
{
    CoilSpringChoice c;
    Spec &s = c.spec;
    s.material   = m_material->currentData().toInt();
    s.g          = m_g->value();
    s.d          = m_wire->value();
    s.base       = m_base->currentData().toInt();
    s.coilDia    = m_coil->value();
    s.active     = m_active->value();
    s.seat       = m_seat->value();
    s.freeLen    = m_free->value();
    s.end        = m_end->currentData().toInt();
    s.leftHand   = m_hand->currentData().toBool();
    s.len1       = m_len1->value();
    s.len2       = m_len2->value();
    s.view       = m_view->currentData().toInt();
    s.horizontal = m_axis->currentData().toBool();
    s.pick       = m_pick->currentData().toInt();
    s.center     = m_center->isChecked();
    s.shorten    = m_shorten->isChecked();
    s.dims       = m_dims->isChecked();
    s.table      = m_table->isChecked();
    c.layers     = m_layers->layers();
    return c;
}

void CoilSpringDialog::onMaterialChanged()
{
    if (m_updating)
        return;
    const double g = spring::materials().at(m_material->currentData().toInt()).g;
    if (g > 0.0) {
        m_updating = true;
        m_g->setValue(g);
        m_updating = false;
    }
    refresh();
}

void CoilSpringDialog::onModulusChanged()
{
    if (m_updating)
        return;
    const double g = spring::materials().at(m_material->currentData().toInt()).g;
    if (g > 0.0 && !qFuzzyCompare(g, m_g->value())) {
        m_updating = true;
        m_material->setCurrentIndex(m_material->count() - 1);
        m_updating = false;
        refresh();
    }
}

void CoilSpringDialog::onBaseChanged()
{
    if (m_updating)
        return;
    // Outer = 0, Mean = 1, Inner = 2: 한 칸마다 선 지름만큼 작아진다
    const int base = m_base->currentData().toInt();
    m_updating = true;
    m_coil->setValue(m_coil->value() + (m_lastBase - base) * m_wire->value());
    m_updating = false;
    m_lastBase = base;
    refresh();
}

void CoilSpringDialog::refresh()
{
    if (m_updating)
        return;
    const Spec s = choice().spec;
    const spring::Result r = spring::calculate(s);
    m_ok->setEnabled(r.ok);
    m_message->setText(spring::warnings(s, r).join(QLatin1Char(' ')));
    m_shorten->setEnabled(s.view != Spec::Simple);
    m_layers->setHatchEnabled(s.view == Spec::Section);
    m_layers->setDimEnabled(s.dims);
    m_layers->setCenterEnabled(s.center || spring::isShortened(s));
    m_layers->setTableEnabled(s.table);

    QString html;
    if (r.ok) {
        html = QStringLiteral("<table><tr>");
        html += cell(tr("스프링 상수"), tr("%1 N/mm").arg(num(r.rate)));
        html += cell(tr("총 감김수"), num(r.turns));
        html += cell(tr("피치"), tr("%1 mm").arg(num(r.pitch)));
        html += cell(tr("스프링 지수"), num(r.index));
        html += QStringLiteral("</tr><tr>");
        html += cell(tr("밀착 길이"), tr("%1 mm").arg(num(r.solid)));
        html += cell(tr("밀착 하중"), tr("%1 N").arg(num(r.at(s, r.solid).force)));
        html += cell(tr("바깥 / 안지름"), tr("%1 / %2").arg(num(r.outer), num(r.inner)));
        html += cell(tr("지정 하중"), spring::usableLength(s, r, s.len1) ? tr("%1 N").arg(num(r.at(s, s.len1).force))
                                                                     : QStringLiteral("-"));
        html += QStringLiteral("</tr></table>");
    }
    m_info->setText(html);
    m_preview->setData(s, m_scale);
}
