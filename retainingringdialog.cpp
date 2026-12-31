#include "retainingringdialog.h"
#include "retainingringpreview.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScreen>
#include <QVBoxLayout>

namespace {

QString num(double v) { return QString::number(v, 'g', 6); }

QString infoRow(const QString &name, const QString &value)
{
    return QStringLiteral("<tr><td style='padding-right:10px'>%1</td><td><b>%2</b></td></tr>").arg(name, value);
}

} // namespace

RetainingRingDialog::RetainingRingDialog(LayerManager *mgr, QWidget *parent) : QDialog(parent)
{
    setWindowTitle(tr("멈춤링 (C형, KS B 1336)"));

    m_kind = new QComboBox(this);
    m_kind->addItem(tr("축용"), true);
    m_kind->addItem(tr("구멍용"), false);
    m_size = new QComboBox(this);
    m_size->setMaxVisibleItems(20);
    m_direction = new QComboBox(this);
    m_direction->addItem(tr("오른쪽"), RetainingRingOptions::Right);
    m_direction->addItem(tr("왼쪽"), RetainingRingOptions::Left);
    m_direction->addItem(tr("위쪽"), RetainingRingOptions::Up);
    m_direction->addItem(tr("아래쪽"), RetainingRingOptions::Down);
    m_direction->addItem(tr("도면에서 지정"), RetainingRingOptions::Pick);
    m_origin = new QComboBox(this);
    m_origin->addItem(tr("부품 끝면의 위쪽 모서리"), RetainingRingOptions::Corner);
    m_origin->addItem(tr("부품 끝면과 축선의 교점"), RetainingRingOptions::Axis);
    m_origin->setToolTip(tr("위쪽 모서리 = 부품 끝면이 축(구멍) 표면과 만나는 점입니다. 세로 축에서는 왼쪽 모서리를 클릭합니다."));

    QGroupBox *sizeBox = new QGroupBox(tr("규격과 위치"), this);
    QFormLayout *fs = new QFormLayout(sizeBox);
    fs->addRow(tr("종류"), m_kind);
    fs->addRow(tr("호칭 (축·구멍 지름)"), m_size);
    fs->addRow(tr("축 끝·구멍 입구"), m_direction);
    fs->addRow(tr("클릭하는 점"), m_origin);

    m_section = new QCheckBox(tr("조립 단면 (홈 + 링)"), this);
    m_side = new QCheckBox(tr("측면도 (끼운 상태)"), this);
    m_part = new QCheckBox(tr("부품도 (끼우기 전)"), this);
    m_dims = new QCheckBox(tr("치수 넣기"), this);
    QGroupBox *drawBox = new QGroupBox(tr("그릴 것"), this);
    QVBoxLayout *vd = new QVBoxLayout(drawBox);
    vd->addWidget(m_section);
    vd->addWidget(m_side);
    vd->addWidget(m_part);
    vd->addWidget(m_dims);

    m_layers = new LayerSelectBox(mgr, this);

    m_info = new QLabel(this);
    m_info->setTextFormat(Qt::RichText);
    QGroupBox *infoBox = new QGroupBox(tr("KS 치수"), this);
    QVBoxLayout *vi = new QVBoxLayout(infoBox);
    vi->addWidget(m_info);

    m_message = new QLabel(this);
    m_message->setWordWrap(true);
    m_message->setStyleSheet(QStringLiteral("color:#8a4b00"));

    m_preview = new RetainingRingPreview(this);

    QVBoxLayout *left = new QVBoxLayout;
    left->addWidget(sizeBox);
    left->addWidget(drawBox);
    left->addWidget(m_layers);
    left->addWidget(infoBox);
    left->addWidget(m_message);
    left->addStretch(1);
    QHBoxLayout *top = new QHBoxLayout;
    top->addLayout(left);
    top->addWidget(m_preview, 1);

    QLabel *hint = new QLabel(tr("귀 너비와 틈은 KS에 치수가 없어 추정한 모양입니다."), this);
    QDialogButtonBox *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_ok = bb->button(QDialogButtonBox::Ok);
    m_ok->setText(tr("배치"));
    bb->button(QDialogButtonBox::Cancel)->setText(tr("취소"));
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    QHBoxLayout *bottom = new QHBoxLayout;
    bottom->addWidget(hint, 1);
    bottom->addWidget(bb);
    QVBoxLayout *root = new QVBoxLayout(this);
    root->addLayout(top, 1);
    root->addLayout(bottom);

    connect(m_kind, &QComboBox::currentIndexChanged, this, &RetainingRingDialog::onKindChanged);
    connect(m_size, &QComboBox::currentIndexChanged, this, &RetainingRingDialog::refresh);
    connect(m_direction, &QComboBox::currentIndexChanged, this, &RetainingRingDialog::refresh);
    connect(m_origin, &QComboBox::currentIndexChanged, this, &RetainingRingDialog::refresh);
    connect(m_section, &QCheckBox::toggled, this, &RetainingRingDialog::refresh);
    connect(m_side, &QCheckBox::toggled, this, &RetainingRingDialog::refresh);
    connect(m_part, &QCheckBox::toggled, this, &RetainingRingDialog::refresh);

    connect(m_dims, &QCheckBox::toggled, this, &RetainingRingDialog::refresh);

    const QScreen *scr = screen();
    resize(960, scr ? qMin(700, scr->availableGeometry().height() - 60) : 700);
    setOptions(RetainingRingOptions());
}

void RetainingRingDialog::setOptions(const RetainingRingOptions &o)
{
    m_updating = true;
    m_kind->setCurrentIndex(o.shaft ? 0 : 1);
    fillSizes(o.d);
    m_direction->setCurrentIndex(qMax(0, m_direction->findData(o.direction)));
    m_origin->setCurrentIndex(qMax(0, m_origin->findData(o.origin)));
    m_section->setChecked(o.section);
    m_side->setChecked(o.side);
    m_part->setChecked(o.part);
    m_dims->setChecked(o.dims);
    m_layers->setLayers(o.layers);
    m_updating = false;
    refresh();
}

RetainingRingOptions RetainingRingDialog::options() const
{
    RetainingRingOptions o;
    o.shaft     = m_kind->currentData().toBool();
    o.d         = m_size->currentData().toDouble();
    o.direction = m_direction->currentData().toInt();
    o.origin    = m_origin->currentData().toInt();
    o.section   = m_section->isChecked();
    o.side      = m_side->isChecked();
    o.part      = m_part->isChecked();
    o.dims      = m_dims->isChecked();
    o.layers    = m_layers->layers();
    return o;
}

void RetainingRingDialog::fillSizes(double keep)
{
    const bool shaft = m_kind->currentData().toBool();
    m_size->clear();
    int best = -1;                                 // keep 과 가장 가까운 호칭
    double bestDiff = 1e9;
    const QVector<RetainingRingSize> &t = kRetainingRings();
    for (int i = 0; i < t.size(); ++i) {
        const RetainingRingSize &s = t.at(i);
        if (s.shaft != shaft)
            continue;
        QString text = num(s.d);
        if (s.column == 2)
            text += tr(" (2란)");
        else if (s.column == 3)
            text += tr(" (3란, 폐지 예정)");
        m_size->addItem(text, s.d);
        if (qAbs(s.d - keep) < bestDiff) {
            bestDiff = qAbs(s.d - keep);
            best = m_size->count() - 1;
        }
    }
    m_size->setCurrentIndex(best);
}

void RetainingRingDialog::onKindChanged()
{
    if (m_updating)
        return;
    m_updating = true;
    fillSizes(m_size->currentData().toDouble());
    m_updating = false;
    refresh();
}

void RetainingRingDialog::refresh()
{
    if (m_updating)
        return;
    const RetainingRingOptions o = options();
    const RetainingRingSize s = retainingRing(o.shaft, o.d);
    const bool any = o.section || o.side || o.part;
    m_ok->setEnabled(s.isValid() && any);
    m_origin->setEnabled(o.section);
    m_direction->setEnabled(o.section);
    m_layers->setHatchEnabled(o.section || o.part);              // 측면도에는 해칭과 치수가 없다
    m_layers->setDimEnabled(o.dims && (o.section || o.part));

    if (!s.isValid())
        m_message->setText(tr("규격 파일(Data/mechparts/retainingring/ctype.json)을 읽지 못했습니다."));
    else if (!any)
        m_message->setText(tr("그릴 것을 하나 이상 고르세요."));
    else if (!s.note.isEmpty())
        m_message->setText(s.note);
    else if (s.column == 3)
        m_message->setText(tr("이 호칭은 KS 3란입니다 (앞으로 폐지할 예정이므로 1란의 크기를 권장)."));
    else
        m_message->clear();

    QString html = QStringLiteral("<table>");
    if (s.isValid()) {
        const QString d2tol = num(s.d2Tol);
        html += infoRow(tr("링 두께 t"), tr("%1 ±%2").arg(num(s.t), num(s.tTol)));
        html += infoRow(tr("링 최대 폭 b"), num(s.b));
        html += infoRow(s.shaft ? tr("홈 지름 d2") : tr("홈 안지름 d2"),
                        QStringLiteral("Ø%1 %2").arg(num(s.d2), s.shaft ? QStringLiteral("0/-") + d2tol
                                                                        : QStringLiteral("+%1/0").arg(d2tol)));
        html += infoRow(tr("홈 폭 m"), QStringLiteral("%1 +%2/0").arg(num(s.m), num(s.mTol)));
        html += infoRow(tr("끝 여유 n"), tr("%1 이상").arg(num(s.n)));
        html += infoRow(s.shaft ? tr("끼울 때 필요한 바깥지름 d5") : tr("끼울 때 남는 안지름 d5"),
                        QStringLiteral("Ø%1").arg(num(s.d5)));
    }
    m_info->setText(html + QStringLiteral("</table>"));

    // 미리보기는 가로로만 그린다: 왼쪽·아래쪽은 축 끝이 왼쪽인 그림 (위·아래는 그것을 세운 모양)
    const int dir = (o.direction == RetainingRingOptions::Left || o.direction == RetainingRingOptions::Down) ? -1 : 1;
    const QPointF pick(0.0, o.origin == RetainingRingOptions::Axis ? 0.0 : s.d / 2.0);
    m_preview->setData(s, dir, pick, o.section, o.side, o.part);
}
