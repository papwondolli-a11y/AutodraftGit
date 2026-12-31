#include "layerselectbox.h"
#include "layer.h"
#include "layermanager.h"
#include "mygraphicsscene.h"
#include "tooldefaults.h"

#include <QComboBox>
#include <QFormLayout>
#include <QIcon>
#include <QPixmap>

namespace {

// 도면에 있는 레이어면 그 이름, 아니면 fallback
QString existing(LayerManager *mgr, const QString &name, const QString &fallback)
{
    return (!name.isEmpty() && mgr && mgr->getLayer(name)) ? name : fallback;
}

} // namespace

DraftLayers DraftLayers::resolved(LayerManager *mgr, MyGraphicsScene *scene, const QString &current) const
{
    DraftLayers r;
    r.outline = existing(mgr, outline, current);
    // 기본 해칭·치수 레이어도 없으면 외형선과 같은 레이어에 둔다
    const QString lastHatch = ToolDefaults("Hatch", scene).getString(QStringLiteral("Layer"), QString());
    r.hatch = existing(mgr, hatch, existing(mgr, lastHatch, r.outline));
    const QString styleDim = scene ? scene->dimensionStyle().dimLineLayer : QString();
    r.dim = existing(mgr, dim, existing(mgr, styleDim, r.outline));
    r.hidden = existing(mgr, hidden, QString());
    r.center = existing(mgr, center, QString());
    r.table = existing(mgr, table, r.outline);
    return r;
}

LayerSelectBox::LayerSelectBox(LayerManager *mgr, QWidget *parent, bool withHidden) : QGroupBox(parent)
{
    setTitle(tr("레이어"));
    m_outline = new QComboBox(this);
    m_hatch = new QComboBox(this);
    m_dim = new QComboBox(this);
    fill(m_outline, mgr, tr("(현재 레이어)"));
    fill(m_hatch, mgr, tr("(해치 명령의 레이어)"));
    fill(m_dim, mgr, tr("(치수 스타일의 레이어)"));

    QFormLayout *f = new QFormLayout(this);
    f->addRow(tr("외형선"), m_outline);
    if (withHidden) {
        m_hidden = new QComboBox(this);
        fill(m_hidden, mgr, tr("(숨은선 레이어)"));
        f->addRow(tr("숨은선"), m_hidden);
    }
    f->addRow(tr("해칭"), m_hatch);
    f->addRow(tr("치수"), m_dim);
}

void LayerSelectBox::addCenter(LayerManager *mgr)
{
    if (m_center)
        return;
    m_center = new QComboBox(this);
    fill(m_center, mgr, tr("(중심선 레이어)"));
    static_cast<QFormLayout *>(layout())->insertRow(1, tr("중심선"), m_center);   // 외형선 바로 아래
}

void LayerSelectBox::addTable(LayerManager *mgr)
{
    if (m_table)
        return;
    m_table = new QComboBox(this);
    fill(m_table, mgr, tr("(외형선과 같은 레이어)"));
    static_cast<QFormLayout *>(layout())->addRow(tr("표"), m_table);
}

void LayerSelectBox::fill(QComboBox *combo, LayerManager *mgr, const QString &defaultText)
{
    combo->addItem(defaultText, QString());        // 데이터가 빈 문자열이면 기본값
    if (!mgr)
        return;
    const QList<Layer> layers = mgr->getAllLayers();
    for (int i = 0; i < layers.size(); ++i) {
        QPixmap pix(12, 12);                       // 레이어 색 표시
        pix.fill(layers.at(i).color());
        combo->addItem(QIcon(pix), layers.at(i).name(), layers.at(i).name());
    }
    // 레이어 이름이 길어도 설정창이 넓어지지 않게
    combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    combo->setMinimumContentsLength(14);
}

void LayerSelectBox::select(QComboBox *combo, const QString &name)
{
    combo->setCurrentIndex(qMax(0, combo->findData(name)));
}

void LayerSelectBox::setLayers(const DraftLayers &l)
{
    select(m_outline, l.outline);
    select(m_hatch, l.hatch);
    select(m_dim, l.dim);
    if (m_hidden)
        select(m_hidden, l.hidden);
    if (m_center)
        select(m_center, l.center);
    if (m_table)
        select(m_table, l.table);
}

DraftLayers LayerSelectBox::layers() const
{
    DraftLayers l;
    l.outline = m_outline->currentData().toString();
    l.hatch   = m_hatch->currentData().toString();
    l.dim     = m_dim->currentData().toString();
    if (m_hidden)
        l.hidden = m_hidden->currentData().toString();
    if (m_center)
        l.center = m_center->currentData().toString();
    if (m_table)
        l.table = m_table->currentData().toString();
    return l;
}

void LayerSelectBox::setHatchEnabled(bool on) { m_hatch->setEnabled(on); }
void LayerSelectBox::setDimEnabled(bool on) { m_dim->setEnabled(on); }
void LayerSelectBox::setHiddenEnabled(bool on)
{
    if (m_hidden)
        m_hidden->setEnabled(on);
}

void LayerSelectBox::setCenterEnabled(bool on)
{
    if (m_center)
        m_center->setEnabled(on);
}

void LayerSelectBox::setTableEnabled(bool on)
{
    if (m_table)
        m_table->setEnabled(on);
}
