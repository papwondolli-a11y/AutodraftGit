#include "geardialog.h"
#include "gearpreview.h"
#include "gearprofile.h"

#include <QAbstractButton>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QTextBrowser>
#include <QVBoxLayout>

#include <algorithm>

using namespace gear;

QDoubleSpinBox *GearDialog::makeSpin(double lo, double hi, double v, int dec, double step,
                                     const QString &suffix)
{
    QDoubleSpinBox *s = new QDoubleSpinBox(this);
    s->setRange(lo, hi);
    s->setDecimals(dec);
    s->setSingleStep(step);
    s->setValue(v);
    s->setSuffix(suffix);
    return s;
}

void GearDialog::makeSectionInputs(SectionInputs &in, double bore)
{
    in.bore     = makeSpin(1.0, 500.0, bore, 1, 1.0, tr(" mm"));
    in.hubDia   = makeSpin(0.0, 1000.0, 0.0, 1, 1.0, tr(" mm"));
    in.hubLen   = makeSpin(0.0, 1000.0, 0.0, 1, 1.0, tr(" mm"));
    in.webThk   = makeSpin(0.0, 1000.0, 0.0, 1, 0.5, tr(" mm"));
    in.rimInner = makeSpin(0.0, 2000.0, 0.0, 1, 1.0, tr(" mm"));
    in.keyway   = new QCheckBox(tr("KS 평행키"), this);
    in.place    = new QCheckBox(tr("배치"), this);
    in.keyway->setChecked(true);
    in.place->setChecked(true);
    in.hubDia->setSpecialValueText(tr("없음"));
    in.hubLen->setSpecialValueText(tr("= 이폭"));
    in.webThk->setSpecialValueText(tr("원판형"));

    connect(in.bore,     &QDoubleSpinBox::valueChanged, this, &GearDialog::recalc);
    connect(in.hubDia,   &QDoubleSpinBox::valueChanged, this, &GearDialog::recalc);
    connect(in.hubLen,   &QDoubleSpinBox::valueChanged, this, &GearDialog::recalc);
    connect(in.webThk,   &QDoubleSpinBox::valueChanged, this, &GearDialog::recalc);
    connect(in.rimInner, &QDoubleSpinBox::valueChanged, this, &GearDialog::recalc);
    connect(in.keyway,   &QCheckBox::toggled,           this, &GearDialog::recalc);
    connect(in.place,    &QCheckBox::toggled,           this, &GearDialog::recalc);
}

GearDialog::GearDialog(LayerManager *mgr, QWidget *parent) : QDialog(parent)
{
    setWindowTitle(tr("평행축 기어 (스퍼 / 헬리컬) — 단면 배치"));

    m_mn    = makeSpin(0.1, 50.0, 2.0, 3, 0.25, tr(" mm"));
    m_alpha = makeSpin(10.0, 30.0, 20.0, 1, 0.5, QStringLiteral(" °"));
    m_beta  = makeSpin(0.0, 45.0, 0.0, 2, 1.0, QStringLiteral(" °"));
    m_b     = makeSpin(1.0, 1000.0, 20.0, 1, 1.0, tr(" mm"));
    m_x1    = makeSpin(-1.5, 1.5, 0.0, 3, 0.05, QString());
    m_x2    = makeSpin(-1.5, 1.5, 0.0, 3, 0.05, QString());
    m_z1 = new QSpinBox(this);
    m_z1->setRange(3, 500);
    m_z1->setValue(20);
    m_z2 = new QSpinBox(this);
    m_z2->setRange(3, 500);
    m_z2->setValue(40);
    makeSectionInputs(m_s1, 12.0);
    makeSectionInputs(m_s2, 20.0);

    // ── 치형 ──
    QGroupBox *common = new QGroupBox(tr("치형 (공통)"), this);
    QFormLayout *f0 = new QFormLayout(common);
    f0->addRow(tr("모듈 m"), m_mn);
    f0->addRow(tr("압력각 α"), m_alpha);
    f0->addRow(tr("비틀림각 β (0 = 평기어)"), m_beta);
    f0->addRow(tr("이폭 b"), m_b);

    // ── 피니언 / 기어 (두 열) ──
    QGroupBox *pair = new QGroupBox(tr("피니언 / 기어"), this);
    QGridLayout *g = new QGridLayout(pair);
    int row = 0;
    g->addWidget(new QLabel(QString(), this), row, 0);
    g->addWidget(new QLabel(tr("<b>피니언</b>"), this), row, 1);
    g->addWidget(new QLabel(tr("<b>기어</b>"), this), row, 2);
    ++row;
    g->addWidget(new QLabel(tr("잇수 z"), this), row, 0);
    g->addWidget(m_z1, row, 1);
    g->addWidget(m_z2, row, 2);
    ++row;
    g->addWidget(new QLabel(tr("전위계수 x"), this), row, 0);
    g->addWidget(m_x1, row, 1);
    g->addWidget(m_x2, row, 2);
    ++row;
    g->addWidget(new QLabel(tr("축 구멍 지름"), this), row, 0);
    g->addWidget(m_s1.bore, row, 1);
    g->addWidget(m_s2.bore, row, 2);
    ++row;
    g->addWidget(new QLabel(tr("키홈"), this), row, 0);
    g->addWidget(m_s1.keyway, row, 1);
    g->addWidget(m_s2.keyway, row, 2);
    ++row;
    m_auto = new QCheckBox(tr("보스·웹·림 치수 자동"), this);
    m_auto->setChecked(true);
    g->addWidget(m_auto, row, 0, 1, 3);
    ++row;
    g->addWidget(new QLabel(tr("보스 지름"), this), row, 0);
    g->addWidget(m_s1.hubDia, row, 1);
    g->addWidget(m_s2.hubDia, row, 2);
    ++row;
    g->addWidget(new QLabel(tr("보스 길이"), this), row, 0);
    g->addWidget(m_s1.hubLen, row, 1);
    g->addWidget(m_s2.hubLen, row, 2);
    ++row;
    g->addWidget(new QLabel(tr("웹 두께"), this), row, 0);
    g->addWidget(m_s1.webThk, row, 1);
    g->addWidget(m_s2.webThk, row, 2);
    ++row;
    g->addWidget(new QLabel(tr("림 안지름"), this), row, 0);
    g->addWidget(m_s1.rimInner, row, 1);
    g->addWidget(m_s2.rimInner, row, 2);
    ++row;
    g->addWidget(new QLabel(tr("도면에 넣기"), this), row, 0);
    g->addWidget(m_s1.place, row, 1);
    g->addWidget(m_s2.place, row, 2);

    // ── 요목표 ──
    QGroupBox *tbl = new QGroupBox(tr("요목표"), this);
    QFormLayout *ft = new QFormLayout(tbl);
    m_table = new QCheckBox(tr("요목표 함께 넣기"), this);
    m_table->setChecked(true);
    m_finish = new QComboBox(this);
    m_finish->setEditable(true);
    m_finish->addItems(QStringList() << tr("호브 절삭") << tr("피니언 커터 절삭") << tr("연삭") << tr("셰이빙"));
    m_grade = new QSpinBox(this);
    m_grade->setRange(1, 12);
    m_grade->setValue(4);
    m_grade->setPrefix(tr("KS B ISO 1328-1, "));
    m_grade->setSuffix(tr("급"));
    ft->addRow(m_table);
    ft->addRow(tr("다듬질 방법"), m_finish);
    ft->addRow(tr("정밀도"), m_grade);

    // ── 측면도 이 모양 (투상도 만들기 때 좌·우측면에 그림) ──
    QGroupBox *side = new QGroupBox(tr("측면도"), this);
    QHBoxLayout *hs = new QHBoxLayout(side);
    m_sideTeeth = new QButtonGroup(this);
    const QString sideLabels[3] = {tr("표시안함"), tr("전체표시"), tr("일부 표시")};
    hs->addWidget(new QLabel(tr("측면 이 모양 :"), side));
    for (int i = 0; i < 3; ++i) {
        QRadioButton *rb = new QRadioButton(sideLabels[i], side);
        m_sideTeeth->addButton(rb, i);
        hs->addWidget(rb);
    }
    m_partialTeeth = new QSpinBox(side);
    m_partialTeeth->setRange(1, 200);
    m_partialTeeth->setValue(kPartialTeeth);
    m_partialTeeth->setSuffix(tr(" 개"));
    m_partialTeeth->setToolTip(tr("일부 표시 때 측면도 위쪽에 그릴 이의 수 (잇수 이상이면 전체 표시)"));
    hs->addWidget(m_partialTeeth);
    hs->addStretch(1);
    m_sideTeeth->button(int(SideTeeth::None))->setChecked(true);
    connect(m_sideTeeth, &QButtonGroup::idToggled, this, &GearDialog::onSideTeethChanged);
    m_sideTeeth->button(int(SideTeeth::Full))->setToolTip(tr("측면도에 모든 이를 그립니다."));
    m_sideTeeth->button(int(SideTeeth::Partial))
        ->setToolTip(tr("측면도 위쪽에 입력한 개수만큼 이를 그리고 나머지는 이끝원으로 둡니다."));
    onSideTeethChanged();

    // ── 레이어 (공용 상자: 외형선·해칭·치수) ──
    m_layers = new LayerSelectBox(mgr, this);

    // ── 치수선 (축 도구와 같은 배치: 지름은 단면 옆, 길이는 단면 위/아래) ──
    QGroupBox *dimBox = new QGroupBox(tr("치수선"), this);
    QFormLayout *fd = new QFormLayout(dimBox);
    m_dims = new QCheckBox(tr("단면 각 부분에 치수 넣기"), this);
    m_dims->setToolTip(tr("구멍 Ø(H7)·키홈(구멍+t2)·보스 Ø·림 안지름 Ø·이끝원 Ø 와 이폭·보스 길이·웹 두께 치수를 넣습니다.\n"
                          "피니언은 오른쪽·위, 기어는 왼쪽·아래에 쌓습니다 (축 도구와 같은 규칙)."));
    m_dimGap  = makeSpin(0.0, 1000.0, 8.0, 1, 1.0, tr(" mm"));
    m_dimStep = makeSpin(0.1, 1000.0, 7.0, 1, 1.0, tr(" mm"));
    m_dimGap->setToolTip(tr("축척 1 기준 값 — 도면 축척만큼 곱해 씁니다."));
    m_dimStep->setToolTip(m_dimGap->toolTip());
    fd->addRow(m_dims);
    fd->addRow(tr("첫 치수선까지 거리"), m_dimGap);
    fd->addRow(tr("치수선 단 간격"), m_dimStep);
    connect(m_dims, &QCheckBox::toggled, this, &GearDialog::onDimensionsToggled);
    onDimensionsToggled(m_dims->isChecked());

    // ── 미리보기 + 결과 ──
    m_sectionPreview = new GearPreview(GearPreview::Section, this);
    m_meshPreview    = new GearPreview(GearPreview::Mesh, this);
    QWidget *meshPage = new QWidget(this);
    QVBoxLayout *mp = new QVBoxLayout(meshPage);
    mp->setContentsMargins(0, 0, 0, 0);
    mp->addWidget(m_meshPreview, 1);
    m_anim = new QCheckBox(tr("맞물림 회전 미리보기"), meshPage);
    mp->addWidget(m_anim);
    m_tabs = new QTabWidget(this);
    m_tabs->addTab(m_sectionPreview, tr("단면 (도면에 그려질 모양)"));
    m_tabs->addTab(meshPage, tr("맞물림 (측면)"));
    m_info = new QTextBrowser(this);
    m_info->setMaximumHeight(210);

    QVBoxLayout *left = new QVBoxLayout;
    left->addWidget(common);
    left->addWidget(pair);
    left->addWidget(tbl);
    left->addWidget(side);
    left->addWidget(dimBox);
    left->addStretch(1);
    QVBoxLayout *right = new QVBoxLayout;
    right->addWidget(m_tabs, 1);
    // 왼쪽 열은 이미 길어서 레이어 상자는 결과표 옆에 둔다 (창 높이가 늘지 않게)
    QHBoxLayout *infoRow = new QHBoxLayout;
    infoRow->addWidget(m_info, 1);
    infoRow->addWidget(m_layers, 0, Qt::AlignTop);
    right->addLayout(infoRow);

    QLabel *hint = new QLabel(tr("측면도(이끝원·피치원·키홈·이 모양)는 배치 후 메뉴 <b>3D 기계용 &gt; 투상도 만들기</b>로 만듭니다."), this);
    QDialogButtonBox *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    bb->button(QDialogButtonBox::Ok)->setText(tr("배치"));
    bb->button(QDialogButtonBox::Cancel)->setText(tr("취소"));
    connect(bb, &QDialogButtonBox::accepted, this, &GearDialog::onAccept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);

    QHBoxLayout *top = new QHBoxLayout;
    top->addLayout(left);
    top->addLayout(right, 1);
    QHBoxLayout *bottom = new QHBoxLayout;
    bottom->addWidget(hint, 1);
    bottom->addWidget(bb);
    QVBoxLayout *root = new QVBoxLayout(this);
    root->addLayout(top, 1);
    root->addLayout(bottom);

    connect(m_mn,    &QDoubleSpinBox::valueChanged, this, &GearDialog::recalc);
    connect(m_alpha, &QDoubleSpinBox::valueChanged, this, &GearDialog::recalc);
    connect(m_beta,  &QDoubleSpinBox::valueChanged, this, &GearDialog::recalc);
    connect(m_b,     &QDoubleSpinBox::valueChanged, this, &GearDialog::recalc);
    connect(m_x1,    &QDoubleSpinBox::valueChanged, this, &GearDialog::recalc);
    connect(m_x2,    &QDoubleSpinBox::valueChanged, this, &GearDialog::recalc);
    connect(m_z1,    &QSpinBox::valueChanged,       this, &GearDialog::recalc);
    connect(m_z2,    &QSpinBox::valueChanged,       this, &GearDialog::recalc);
    connect(m_auto,  &QCheckBox::toggled,           this, &GearDialog::onAutoToggled);
    connect(m_anim,  &QCheckBox::toggled,           m_meshPreview, &GearPreview::setAnimating);

    resize(1180, 760);
    onAutoToggled(true);
}

void GearDialog::setInitial(const PairSpec &s, const SectionParams &sec1, const SectionParams &sec2,
                            bool autoSec, bool place1, bool place2, bool dataTable, const TableOptions &table,
                            int sideTeeth, int partialTeeth)
{
    m_updating = true;
    m_mn->setValue(s.mn);
    m_alpha->setValue(s.alphaN);
    m_beta->setValue(s.beta);
    m_b->setValue(s.b);
    m_z1->setValue(s.g1.z);
    m_z2->setValue(s.g2.z);
    m_x1->setValue(s.g1.x);
    m_x2->setValue(s.g2.x);
    setSectionValues(m_s1, sec1);
    setSectionValues(m_s2, sec2);
    m_s1.place->setChecked(place1);
    m_s2.place->setChecked(place2);
    m_table->setChecked(dataTable);
    m_finish->setCurrentText(table.finish);
    m_grade->setValue(table.grade);
    QAbstractButton *sb = m_sideTeeth->button(sideTeeth);
    if (!sb) sb = m_sideTeeth->button(int(SideTeeth::None));
    sb->setChecked(true);
    m_partialTeeth->setValue(partialTeeth);
    onSideTeethChanged();
    m_updating = false;
    m_auto->setChecked(autoSec);
    onAutoToggled(autoSec);
}

void GearDialog::setSectionValues(SectionInputs &in, const SectionParams &p)
{
    in.bore->setValue(p.bore);
    in.keyway->setChecked(p.keyway);
    in.hubDia->setValue(p.hubDia);
    in.hubLen->setValue(p.hubLen);
    in.webThk->setValue(p.webThk);
    in.rimInner->setValue(p.rimInnerDia);
}

PairSpec GearDialog::spec() const
{
    PairSpec s;
    s.mn     = m_mn->value();
    s.alphaN = m_alpha->value();
    s.beta   = m_beta->value();
    s.b      = m_b->value();
    s.g1.z = m_z1->value();
    s.g1.x = m_x1->value();
    s.g2.z = m_z2->value();
    s.g2.x = m_x2->value();
    return s;
}

SectionParams GearDialog::section(int index) const
{
    const SectionInputs &in = (index == 1) ? m_s1 : m_s2;
    SectionParams p;
    p.bore        = in.bore->value();
    p.keyway      = in.keyway->isChecked();
    p.hubDia      = in.hubDia->value();
    p.hubLen      = in.hubLen->value();
    p.webThk      = in.webThk->value();
    p.rimInnerDia = in.rimInner->value();
    return p;
}

bool GearDialog::placeGear(int index) const { return (index == 1 ? m_s1 : m_s2).place->isChecked(); }
bool GearDialog::autoSection() const { return m_auto->isChecked(); }
bool GearDialog::dataTable() const { return m_table->isChecked(); }
int GearDialog::sideTeeth() const { return std::max(0, m_sideTeeth->checkedId()); }
int GearDialog::partialTeeth() const { return m_partialTeeth->value(); }

void GearDialog::setDimensionOptions(bool on, double gap, double step)
{
    m_dims->setChecked(on);
    m_dimGap->setValue(gap);
    m_dimStep->setValue(step);
    onDimensionsToggled(on);
}

bool GearDialog::dimensions() const { return m_dims->isChecked(); }
double GearDialog::dimGap() const { return m_dimGap->value(); }
double GearDialog::dimStep() const { return m_dimStep->value(); }

void GearDialog::setLayers(const DraftLayers &l) { m_layers->setLayers(l); }
DraftLayers GearDialog::layers() const { return m_layers->layers(); }

void GearDialog::onDimensionsToggled(bool on)
{
    m_dimGap->setEnabled(on);
    m_dimStep->setEnabled(on);
    m_layers->setDimEnabled(on);   // 치수를 넣지 않으면 치수 레이어도 쓰지 않는다
}

// 이 개수 입력은 "일부 표시"일 때만
void GearDialog::onSideTeethChanged()
{
    m_partialTeeth->setEnabled(m_sideTeeth->checkedId() == int(SideTeeth::Partial));
}

TableOptions GearDialog::tableOptions() const
{
    TableOptions o;
    o.finish = m_finish->currentText().trimmed();
    o.grade  = m_grade->value();
    return o;
}

void GearDialog::onAutoToggled(bool on)
{
    SectionInputs *ins[2] = {&m_s1, &m_s2};
    for (int i = 0; i < 2; ++i) {
        ins[i]->hubDia->setEnabled(!on);
        ins[i]->hubLen->setEnabled(!on);
        ins[i]->webThk->setEnabled(!on);
        ins[i]->rimInner->setEnabled(!on);
    }
    recalc();
}

void GearDialog::applyAuto()
{
    const PairSpec s = spec();
    m_updating = true;
    setSectionValues(m_s1, gear::autoSection(m_res.g1, s.mn, s.b, m_s1.bore->value(), m_s1.keyway->isChecked()));
    setSectionValues(m_s2, gear::autoSection(m_res.g2, s.mn, s.b, m_s2.bore->value(), m_s2.keyway->isChecked()));
    m_updating = false;
}

void GearDialog::recalc()
{
    if (m_updating) return;
    const PairSpec s = spec();
    m_res = calculate(s);
    if (m_auto->isChecked())
        applyAuto();
    m_shape1 = buildSection(m_res.g1, s.mn, s.b, section(1));
    m_shape2 = buildSection(m_res.g2, s.mn, s.b, section(2));
    m_sectionPreview->setData(s, m_res, true);
    m_sectionPreview->setSections(m_shape1, m_shape2, placeGear(1), placeGear(2));
    m_meshPreview->setData(s, m_res, true);
    updateInfo(s);
}

void GearDialog::updateInfo(const PairSpec &s)
{
    const QString rowFmt = QStringLiteral("<tr><td>%1</td><td align=right>%2</td><td align=right>%3</td></tr>");
    const PairResult &r = m_res;
    QString h = QStringLiteral("<table width=100% cellspacing=2>");
    h += rowFmt.arg(tr("<b>항목</b>"), tr("<b>피니언</b>"), tr("<b>기어</b>"));
    h += rowFmt.arg(tr("피치원 d"), QString::number(r.g1.d, 'f', 3), QString::number(r.g2.d, 'f', 3));
    h += rowFmt.arg(tr("이끝원 d_a"), QString::number(r.g1.da, 'f', 3), QString::number(r.g2.da, 'f', 3));
    h += rowFmt.arg(tr("이뿌리원 d_f"), QString::number(r.g1.df, 'f', 3), QString::number(r.g2.df, 'f', 3));
    h += rowFmt.arg(tr("전체 이 높이"), QString::number((r.g1.da - r.g1.df) / 2.0, 'f', 3),
                    QString::number((r.g2.da - r.g2.df) / 2.0, 'f', 3));
    h += rowFmt.arg(tr("걸치기 이두께"),
                    QStringLiteral("W%1=%2").arg(r.g1.k).arg(r.g1.Wk, 0, 'f', 3),
                    QStringLiteral("W%1=%2").arg(r.g2.k).arg(r.g2.Wk, 0, 'f', 3));
    h += rowFmt.arg(tr("키홈 b × t2"),
                    m_shape1.key.valid() ? QStringLiteral("%1 × %2").arg(m_shape1.key.b).arg(m_shape1.key.t2) : QStringLiteral("-"),
                    m_shape2.key.valid() ? QStringLiteral("%1 × %2").arg(m_shape2.key.b).arg(m_shape2.key.t2) : QStringLiteral("-"));
    h += rowFmt.arg(tr("단면 형식"), m_shape1.web ? tr("웹형") : tr("원판형"), m_shape2.web ? tr("웹형") : tr("원판형"));
    h += QStringLiteral("</table><hr><table width=100%>");
    h += rowFmt.arg(tr("중심거리 a_w"), QString::number(r.aw, 'f', 3), QString());
    h += rowFmt.arg(tr("정면 물림률 ε_α"), QString::number(r.epsAlpha, 'f', 3), QString());
    if (s.beta > 0.0)
        h += rowFmt.arg(tr("겹침 물림률 ε_β"), QString::number(r.epsBeta, 'f', 3), QString());
    h += QStringLiteral("</table>");

    QStringList warns;
    for (int i = 0; i < int(r.warnings.size()); ++i)
        warns << QString::fromStdString(r.warnings[i]);
    for (int i = 0; i < m_shape1.notes.size(); ++i) warns << tr("피니언: ") + m_shape1.notes.at(i);
    for (int i = 0; i < m_shape2.notes.size(); ++i) warns << tr("기어: ") + m_shape2.notes.at(i);
    if (warns.isEmpty()) {
        h += tr("<p style='color:green'>✔ 검사 통과</p>");
    } else {
        h += QStringLiteral("<p style='color:#c00'>");
        for (int i = 0; i < warns.size(); ++i)
            h += QStringLiteral("⚠ ") + warns.at(i) + QStringLiteral("<br>");
        h += QStringLiteral("</p>");
    }
    m_info->setHtml(h);
}

void GearDialog::onAccept()
{
    if ((!placeGear(1) || !m_shape1.ok()) && (!placeGear(2) || !m_shape2.ok())) {
        QMessageBox::warning(this, windowTitle(), tr("배치할 기어가 없습니다. '도면에 넣기'와 단면 치수를 확인하세요."));
        return;
    }
    const bool warn = !m_res.ok() || !m_shape1.notes.isEmpty() || !m_shape2.notes.isEmpty();
    if (warn) {
        const QMessageBox::StandardButton b = QMessageBox::warning(
            this, windowTitle(), tr("검사 경고가 있습니다. 그래도 배치할까요?"),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (b != QMessageBox::Yes) return;
    }
    accept();
}
