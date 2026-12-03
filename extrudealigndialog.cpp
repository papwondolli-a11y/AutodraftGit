#include "extrudealigndialog.h"

#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QRadioButton>
#include <QVBoxLayout>
#include <algorithm>

// ── 옆에서 본 모습 ──
ExtrudeAlignPreview::ExtrudeAlignPreview(QWidget *parent) : QWidget(parent)
{
    setMinimumSize(260, 90);
}

QSize ExtrudeAlignPreview::sizeHint() const
{
    return QSize(300, 100);
}

void ExtrudeAlignPreview::setRanges(double h0, double h1, double z0, double z1)
{
    m_h0 = h0;
    m_h1 = h1;
    m_z0 = z0;
    m_z1 = z1;
    update();
}

void ExtrudeAlignPreview::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF area = QRectF(rect()).adjusted(24, 10, -24, -22);
    // 가로 = 깊이 Z (왼쪽 = 앞 +Z). 두 범위를 함께 담는 축척
    const double zMax = std::max(m_h1, m_z1), zMin = std::min(m_h0, m_z0);
    const double span = std::max(1e-9, zMax - zMin);
    const double k = area.width() / span;
    const double xFront = area.left();
    // Z → 화면 X (앞이 왼쪽)
    const double hx0 = xFront + (zMax - m_h1) * k, hx1 = xFront + (zMax - m_h0) * k;
    const double nx0 = xFront + (zMax - m_z1) * k, nx1 = xFront + (zMax - m_z0) * k;
    // 기준 판 = 아래 얇은 띠, 새 판 = 위 높은 상자 (정면도에서 몸체가 판 위에 있는 모습과 같은 뜻)
    const QRectF host(hx0, area.bottom() - area.height() * 0.22, hx1 - hx0, area.height() * 0.22);
    const QRectF body(nx0, area.top(), nx1 - nx0, area.height() * 0.78);
    p.setPen(QPen(QColor(55, 138, 221), 1.5));
    p.setBrush(QColor(55, 138, 221, 40));
    p.drawRect(host);
    p.setPen(QPen(QColor(239, 159, 39), 1.5));
    p.setBrush(QColor(239, 159, 39, 40));
    p.drawRect(body);
    // 기준 판 깊이 가운데 (쇄선)
    const double cx = xFront + (zMax - 0.5 * (m_h0 + m_h1)) * k;
    QPen cpen(QColor(226, 75, 74), 1.0, Qt::DashDotLine);
    p.setPen(cpen);
    p.drawLine(QPointF(cx, area.top() - 4), QPointF(cx, area.bottom() + 4));
    p.setPen(palette().color(QPalette::WindowText));
    p.drawText(QRectF(rect().left() + 2, rect().bottom() - 18, 60, 16), Qt::AlignLeft, tr("앞"));
    p.drawText(QRectF(rect().right() - 62, rect().bottom() - 18, 60, 16), Qt::AlignRight, tr("뒤"));
}

// ── 설정창 ──
ExtrudeAlignDialog::ExtrudeAlignDialog(const QString &hostName, double h0, double h1, double depth,
                                       const QString &mode, double dist, QWidget *parent)
    : QDialog(parent), m_h0(h0), m_h1(h1), m_depth(depth)
{
    setWindowTitle(tr("깊이 맞춤"));
    QVBoxLayout *lay = new QVBoxLayout(this);
    lay->addWidget(new QLabel(tr("기준 판: <b>%1</b> (깊이 %2 ~ %3)").arg(hostName).arg(h0, 0, 'f', 2).arg(h1, 0, 'f', 2),
                              this));
    m_center = new QRadioButton(tr("가운데 맞춤"), this);
    m_front = new QRadioButton(tr("앞면 맞춤 (보는 쪽)"), this);
    m_back = new QRadioButton(tr("뒷면 맞춤"), this);
    m_offset = new QRadioButton(tr("앞면에서 거리"), this);
    m_dist = new QDoubleSpinBox(this);
    m_dist->setRange(-10000.0, 10000.0);
    m_dist->setDecimals(2);
    m_dist->setValue(dist);
    lay->addWidget(m_center);
    lay->addWidget(m_front);
    lay->addWidget(m_back);
    QHBoxLayout *row = new QHBoxLayout();
    row->addWidget(m_offset);
    row->addWidget(m_dist);
    row->addStretch();
    lay->addLayout(row);
    if (mode == QLatin1String("front"))
        m_front->setChecked(true);
    else if (mode == QLatin1String("back"))
        m_back->setChecked(true);
    else if (mode == QLatin1String("offset"))
        m_offset->setChecked(true);
    else
        m_center->setChecked(true);
    m_preview = new ExtrudeAlignPreview(this);
    lay->addWidget(m_preview);
    m_result = new QLabel(this);
    lay->addWidget(m_result);
    QLabel *note = new QLabel(tr("기준 판의 두께·높이를 바꾸면 이 판도 따라갑니다 (속성 창에서 맞춤 변경·해제)."), this);
    note->setWordWrap(true);
    note->setStyleSheet(QStringLiteral("color:gray;"));
    lay->addWidget(note);
    QDialogButtonBox *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    lay->addWidget(bb);
    connect(m_center, &QRadioButton::toggled, this, &ExtrudeAlignDialog::onChanged);
    connect(m_front, &QRadioButton::toggled, this, &ExtrudeAlignDialog::onChanged);
    connect(m_back, &QRadioButton::toggled, this, &ExtrudeAlignDialog::onChanged);
    connect(m_offset, &QRadioButton::toggled, this, &ExtrudeAlignDialog::onChanged);
    connect(m_dist, &QDoubleSpinBox::valueChanged, this, &ExtrudeAlignDialog::onChanged);
    onChanged();
}

QString ExtrudeAlignDialog::mode() const
{
    if (m_front->isChecked())
        return QStringLiteral("front");
    if (m_back->isChecked())
        return QStringLiteral("back");
    if (m_offset->isChecked())
        return QStringLiteral("offset");
    return QStringLiteral("center");
}

double ExtrudeAlignDialog::dist() const
{
    return m_dist->value();
}

void ExtrudeAlignDialog::onChanged()
{
    // ExtrudeFeature::alignedRange 와 같은 규칙 (앞면 = +Z)
    double z0 = 0.0, z1 = 0.0;
    const QString m = mode();
    if (m == QLatin1String("front")) {
        z1 = m_h1;
        z0 = z1 - m_depth;
    } else if (m == QLatin1String("back")) {
        z0 = m_h0;
        z1 = z0 + m_depth;
    } else if (m == QLatin1String("offset")) {
        z1 = m_h1 - m_dist->value();
        z0 = z1 - m_depth;
    } else {
        const double c = 0.5 * (m_h0 + m_h1);
        z0 = c - m_depth * 0.5;
        z1 = c + m_depth * 0.5;
    }
    m_dist->setEnabled(m == QLatin1String("offset"));
    m_preview->setRanges(m_h0, m_h1, z0, z1);
    m_result->setText(tr("이 판 깊이: %1 ~ %2 (두께 %3)").arg(z0, 0, 'f', 2).arg(z1, 0, 'f', 2).arg(m_depth, 0, 'f', 2));
}
