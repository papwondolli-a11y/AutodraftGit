#include "extrudetool.h"
#include <QScopedPointer>
#include "partplacement.h"

#include "commanddock.h"
#include "extrudefeature.h"
#include "advancedboundaryfinder.h"
#include "caditem.h"
#include "drawingsettingscommand.h"
#include "hatchitem.h"
#include "myellipse.h"
#include "mypolyline.h"
#include "iappcontext.h"
#include "mygraphicsscene.h"
#include "mechpartdata.h"
#include "outlinekeep.h"
#include "projectionview.h"
#include "revolvecore.h"
#include "revolveprofile.h"
#include "scenesymbolregistry.h"
#include "snapmanager.h"
#include "tooldefaults.h"
#include "extrudealigndialog.h"
#include <QGraphicsView>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QUndoStack>
#include <QVBoxLayout>
#include <cmath>

// ── 설정창 ──
ExtrudeDialog::ExtrudeDialog(MyGraphicsScene *scene, const QList<ExtrudeTarget> &targets, bool cut, QWidget *parent,
                             bool canKeep, bool keepOnly)
    : QDialog(parent), m_scene(scene), m_targets(targets), m_cut(cut), m_canKeep(cut && canKeep), m_keepOnly(cut && keepOnly)
{
    setWindowTitle(cut ? tr("파내기") : tr("돌출"));
    QVBoxLayout *lay = new QVBoxLayout(this);
    QFormLayout *form = new QFormLayout();
    // 대상 — 첫 항목이 자동 판단값
    m_target = new QComboBox(this);
    for (int i = 0; i < m_targets.size(); ++i)
        m_target->addItem(i == 0 ? tr("%1 (자동)").arg(m_targets.at(i).label()) : m_targets.at(i).label());
    m_direction = new QLabel(this);
    m_direction->setTextFormat(Qt::RichText);
    m_warning = new QLabel(tr("⚠ 고른 공간이 이 측면도와 떨어져 있습니다. 대상이 맞는지 확인하세요."), this);
    m_warning->setStyleSheet(QStringLiteral("color:#c06000;"));
    m_name = new QLineEdit(this);
    m_offsetLabel = new QLabel(this);
    m_offset = new QDoubleSpinBox(this);
    m_offset->setRange(cut ? 0.0 : -10000.0, 10000.0);
    m_offset->setDecimals(2);
    m_startNote = new QLabel(this);
    m_depth = new QDoubleSpinBox(this);
    m_depth->setRange(0.01, 10000.0);
    m_depth->setDecimals(2);
    m_depth->setValue(cut ? 5.0 : 10.0);
    m_merge = new QCheckBox(this);
    m_merge->setChecked(true);
    m_through = new QCheckBox(tr("관통 (반대쪽 면까지)"), this);
    // 고른 윤곽 안쪽만 남기기: 회전체 측면도 파내기에만 (2026-12-27, 회전체에서 돌출부 깎아 내기)
    m_keep = new QCheckBox(tr("고른 윤곽 안쪽만 남기기"), this);
    m_keep->setToolTip(tr("고른 선들을 합친 바깥 테두리의 안쪽만 남기고 바깥쪽을 깎아 냅니다.\n"
                          "겹친 원은 자르지(TRIM) 않아도 됩니다. 예: Ø70 원 + R7.5 원 4개"));
    m_keep->setChecked(m_keepOnly);
    m_keepAsked = m_keepOnly;
    m_through->setChecked(m_keepOnly);
    // 안쪽에서 시작: 판의 측면도·보조 투상도 돌기에만 (2026-12-24, 보스 가운데 리브). 끄면 예전처럼 판 표면에서 바깥으로
    m_inside = new QCheckBox(tr("안쪽에서 시작 (리브 — 끝면에서 시작 거리 지정)"), this);
    m_inside->setToolTip(tr("부품의 보는 쪽 끝면에서 시작 거리만큼 들어간 곳부터 안쪽으로 깊이만큼 만듭니다.\n"
                            "예: 폭 54 보스의 가운데에 두께 6 리브 → 시작 거리 24, 깊이 6"));
    // 가운데 기준(대칭): 새 판에만. 마지막 설정을 도면마다 기억 (조립용 하우징을 연달아 만들 때)
    m_symmetric = new QCheckBox(tr("가운데 기준 (대칭 — 시작 높이를 두께의 가운데로)"), this);
    m_symmetric->setToolTip(tr("단면 정면도 기초 조립: 하우징을 가운데 기준으로 돌출하면 깊이 가운데가 Z 0 = 축선이 되어\n"
                               "같은 정면도에 놓은 축·베어링이 3D 에서 바로 맞습니다."));
    m_symmetric->setChecked(!cut && scene && ToolDefaults("Extrude", scene).getBool("Symmetric", false));
    form->addRow(tr("대상"), m_target);
    form->addRow(tr("방향"), m_direction);
    form->addRow(m_warning);
    form->addRow(tr("이름"), m_name);
    form->addRow(m_inside);
    form->addRow(m_offsetLabel, m_offset);
    form->addRow(m_startNote);
    m_depthLabel = new QLabel(this);
    form->addRow(m_depthLabel, m_depth);
    lay->addLayout(form);
    lay->addWidget(m_merge);
    lay->addWidget(m_keep);
    lay->addWidget(m_through);
    lay->addWidget(m_symmetric);
    QDialogButtonBox *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    lay->addWidget(bb);
    onTargetChanged(0);
    connect(m_target, &QComboBox::currentIndexChanged, this, &ExtrudeDialog::onTargetChanged);
    connect(m_offset, &QDoubleSpinBox::valueChanged, this, &ExtrudeDialog::onValueChanged);
    connect(m_depth, &QDoubleSpinBox::valueChanged, this, &ExtrudeDialog::onValueChanged);
    connect(m_through, &QCheckBox::toggled, this, &ExtrudeDialog::onValueChanged);
    connect(m_through, &QCheckBox::toggled, m_depth, &QWidget::setDisabled);
    m_depth->setDisabled(m_through->isChecked());
    connect(m_keep, &QCheckBox::toggled, this, &ExtrudeDialog::onKeepToggled);
    connect(m_inside, &QCheckBox::toggled, this, &ExtrudeDialog::onInsideToggled);
    connect(m_symmetric, &QCheckBox::toggled, this, &ExtrudeDialog::onSymmetricToggled);
    connect(m_symmetric, &QCheckBox::toggled, this, &ExtrudeDialog::onValueChanged);
    if (m_symmetric->isChecked())
        onSymmetricToggled(true);                       // 기억한 설정으로 열 때도 칸 이름·값 맞춤
}

void ExtrudeDialog::onSymmetricToggled(bool on)
{
    const ExtrudeTarget t = target();
    if (t.type != ExtrudeTarget::None || m_cut)
        return;
    // 켜면: 시작 높이 → 가운데 높이. 아래 판 윗면 자동값(쌓기)은 대칭과 맞지 않아 0(축선)으로
    if (on && std::fabs(m_offset->value() - t.startZ) < 1e-9)
        m_offset->setValue(0.0);
    else if (!on && std::fabs(m_offset->value()) < 1e-9)
        m_offset->setValue(t.startZ);
    m_offsetLabel->setText(on ? tr("가운데 높이 (mm, 보통 0 = 축선)") : tr("시작 높이 (mm, 보는 쪽 +)"));
    m_startNote->setVisible(!on && !t.startNote.isEmpty());
    adjustSize();
}

// 판에 합친 회전체 (2026-12-27): 같은 측면도가 "판의 면"과 "회전체 측면도(윤곽 남기기 전용)" 두 대상으로 나온다 — 짝의 번호
int ExtrudeDialog::keepTwin() const
{
    const ExtrudeTarget t = target();
    if (!m_canKeep || m_keepOnly || t.viewId.isEmpty() || !(t.type == ExtrudeTarget::PlateFace || t.keepOnly))
        return -1;
    for (int i = 0; i < m_targets.size(); ++i)
        if (i != m_target->currentIndex() && m_targets.at(i).viewId == t.viewId &&
            (t.keepOnly ? m_targets.at(i).type == ExtrudeTarget::PlateFace : m_targets.at(i).keepOnly))
            return i;
    return -1;
}

void ExtrudeDialog::onKeepToggled(bool on)
{
    // 합친 판의 측면도: 켜면 회전체 대상으로, 끄면 판 대상으로 (대상 목록을 직접 바꾸지 않아도 되게)
    const int twin = keepTwin();
    if (twin >= 0 && on != target().keepOnly) {
        if (on && !m_keepAsked) {
            m_keepAsked = true;
            m_through->setChecked(true);
        }
        if (!on) {                                      // 윤곽 남기기용으로 켠 관통이 판 파내기에 남지 않게
            m_through->setChecked(false);
            m_keepAsked = false;
        }
        m_target->setCurrentIndex(twin);                // onTargetChanged 가 이어서 불림
        return;
    }
    if (on && !m_keepAsked) {                           // 처음 켤 때는 관통이 보통
        m_keepAsked = true;
        m_through->setChecked(true);
    }
    onTargetChanged(m_target->currentIndex());          // 관통 칸·미리보기를 함께 갱신
}

void ExtrudeDialog::onInsideToggled(bool)
{
    onTargetChanged(m_target->currentIndex());          // 방향 글자·시작 거리 칸·미리보기를 함께 갱신
}

ExtrudeTarget ExtrudeDialog::target() const
{
    const int i = m_target->currentIndex();
    return (i >= 0 && i < m_targets.size()) ? m_targets.at(i) : ExtrudeTarget();
}

QString ExtrudeDialog::defaultName(const ExtrudeTarget &t) const
{
    if (m_cut)
        return tr("파내기");
    if (t.type == ExtrudeTarget::None)
        return tr("판");
    return t.type == ExtrudeTarget::PlateFace ? tr("돌기") : tr("받침대");
}

// 대상에 맞춰 입력 칸 전환: 회전체 = 시작 거리 + 합치기, 판의 면 = 깊이 + 합치기, 없음 = 시작 Z + 가운데 기준(대칭)
void ExtrudeDialog::onTargetChanged(int)
{
    const ExtrudeTarget t = target();
    const bool none = t.type == ExtrudeTarget::None;
    const bool side = t.type == ExtrudeTarget::RevolveSide;
    const bool face = t.type == ExtrudeTarget::PlateFace && !m_cut;   // 판의 면에 붙는 돌기
    const bool inside = face && m_inside->isChecked();                // 안쪽에서 시작 (리브)
    m_direction->setText(ExtrudeTargets::directionText(m_scene, t, m_cut || inside));
    m_warning->setVisible(t.away);
    if (m_name->text().isEmpty() || m_name->text() == m_autoName) {   // 사용자가 고친 이름은 유지
        m_autoName = defaultName(t);
        m_name->setText(m_autoName);
    }
    if (int(t.type) != m_lastType) {                    // 시작 거리와 시작 Z 는 뜻이 달라 종류가 바뀌면 기본값
        m_offset->setValue(none ? t.startZ : 0.0);
        m_lastType = int(t.type);
    }
    m_offsetLabel->setText(none ? tr("시작 높이 (mm, 보는 쪽 +)") : tr("시작 거리 (끝면에서, mm)"));
    // 새 판(돌출)은 판 두께, 돌기·받침대·파내기는 들어가는/나오는 깊이
    m_depthLabel->setText(none && !m_cut ? tr("두께 (mm)") : tr("깊이 (mm)"));
    m_inside->setVisible(face);
    m_offsetLabel->setVisible(none || side || inside);
    m_offset->setVisible(none || side || inside);
    m_startNote->setText(t.startNote);
    m_startNote->setVisible(none && !t.startNote.isEmpty());
    m_merge->setText(tr("'%1'에 합치기 (한 덩어리)").arg(t.hostName));
    m_merge->setVisible(!none && !m_cut);
    // 고른 윤곽 안쪽만 남기기: 회전체 측면도에만. 내부 점을 고르지 않았으면 이것만 되므로 끌 수 없음
    //   판에 합친 회전체의 측면도면 판 대상일 때도 보이고, 켜면 회전체 대상으로 바뀐다 (onKeepToggled)
    const int twin = keepTwin();
    m_keep->setVisible(m_canKeep && (side || twin >= 0));
    if (!side && twin >= 0 && m_keep->isChecked()) {    // 목록에서 판을 골랐으면 윤곽 남기기는 끔
        const QSignalBlocker block(m_keep);
        m_keep->setChecked(false);
        m_through->setChecked(false);                   // 윤곽 남기기용으로 켠 관통이 판 파내기에 남지 않게
        m_keepAsked = false;
    }
    if (side && t.keepOnly && !m_keep->isChecked()) {   // 합친 판의 측면도로 본 회전체는 윤곽 남기기만 됨
        const QSignalBlocker block(m_keep);
        m_keep->setChecked(true);
        if (!m_keepAsked) {                             // 처음 켤 때는 관통이 보통
            m_keepAsked = true;
            m_through->setChecked(true);
        }
    }
    m_keep->setEnabled(!m_keepOnly && (!t.keepOnly || twin >= 0));
    const bool keep = m_canKeep && side && m_keep->isChecked();
    m_through->setVisible(m_cut && (!side || keep));
    m_symmetric->setVisible(none && !m_cut);            // 가운데 기준은 새 판에만
    if (none && !m_cut && m_symmetric->isChecked()) {
        m_offsetLabel->setText(tr("가운데 높이 (mm, 보통 0 = 축선)"));
        m_startNote->setVisible(false);
    }
    if (side && !keep && m_through->isChecked())
        m_through->setChecked(false);                   // 회전체 홈에는 관통이 없음 (깊이 칸도 다시 켜짐)
    adjustSize();
    emit previewChanged();
}

void ExtrudeDialog::onValueChanged() { emit previewChanged(); }

ExtrudeValues ExtrudeDialog::values() const
{
    const ExtrudeTarget t = target();
    ExtrudeValues v;
    v.fromEnd = t.type == ExtrudeTarget::PlateFace && !m_cut && m_inside->isChecked();   // 돌기: 안쪽에서 시작
    v.offset = (t.type == ExtrudeTarget::None || t.type == ExtrudeTarget::RevolveSide || v.fromEnd) ? m_offset->value()
                                                                                                    : 0.0;
    v.depth = m_depth->value();
    // 가운데 기준(대칭): 새 판에만 (2026-11-25 에 뺐다가 조립 하우징용으로 되살림, 2026-11-28)
    v.symmetric = t.type == ExtrudeTarget::None && !m_cut && m_symmetric->isChecked();
    v.keepInside = m_canKeep && t.type == ExtrudeTarget::RevolveSide && m_keep->isChecked();
    v.through = m_cut && (t.type != ExtrudeTarget::RevolveSide || v.keepInside) && m_through->isChecked();
    v.cut = m_cut;
    return v;
}

QString ExtrudeDialog::partName() const
{
    const QString n = m_name->text().trimmed();
    return n.isEmpty() ? (m_cut ? tr("파내기") : tr("돌출")) : n;
}

bool ExtrudeDialog::merge() const
{
    return !m_cut && target().type != ExtrudeTarget::None && m_merge->isChecked();
}

namespace {
// 고른 공간 안쪽의 대표 점 — 첫 고른 점 (없을 일은 없지만 만일을 위해 공간 경계 사각 가운데)
QPointF regionProbe(const QList<QPointF> &picks, const QPainterPath &region)
{
    return picks.isEmpty() ? region.boundingRect().center() : picks.first();
}
} // namespace

// ── 도구 ──
ExtrudeTool::ExtrudeTool(QObject *parent) : AbstractTool(parent) {}

CutTool::CutTool(QObject *parent) : ExtrudeTool(parent)
{
    m_cut = true;
}

void ExtrudeTool::activate(MyGraphicsScene *scene)
{
    AbstractTool::activate(scene);
    m_state = SelectObjects;
    m_selected.clear();
    m_boxDragging = false;
    m_picks.clear();
    m_region = QPainterPath();
    IAppContext *ctx = getContext();
    if (ctx && ctx->commandDock()) {
        ctx->commandDock()->setToolActive(true);
        ctx->commandDock()->logMessage(m_cut ? tr("CUT3D (파내기)") : tr("EXT3D (돌출)"), CommandDock::Command);
    }
    showPrompt();
}

void ExtrudeTool::deactivate()
{
    clearPreview();
    clearSelected();
    if (m_scene) {
        m_scene->setGhostPath(QPainterPath(), false);
        m_scene->clearOverlay();
    }
    AbstractTool::deactivate();
}

void ExtrudeTool::showPrompt()
{
    IAppContext *ctx = getContext();
    if (!ctx || !ctx->commandDock())
        return;
    CommandDock *dock = ctx->commandDock();
    if (m_state == SelectObjects)
        dock->showInteractivePrompt(m_cut ? tr(" 파낼 공간: 경계가 될 객체를 선택하세요 (클릭·윈도우·크로싱, 끝: 엔터) : ")
                                          : tr(" 돌출할 공간: 경계가 될 객체를 선택하세요 (클릭·윈도우·크로싱, 끝: 엔터) : "),
                                    {});
    else if (m_state == AlignPick)
        dock->showInteractivePrompt(tr(" 깊이를 맞출 기준 판을 클릭하세요 [건너뛰기(엔터)] : "), {});
    else
        dock->showInteractivePrompt(m_cut ? tr(" 파낼 내부 공간을 지정하세요 (끝: 엔터) [점 없이 엔터 = 고른 윤곽 안쪽만 남기기] : ")
                                          : tr(" 돌출할 내부 공간을 지정하세요 (여러 곳 가능, 끝: 엔터) : "),
                                    {});
}

void ExtrudeTool::cancelTool()
{
    clearPreview();
    clearSelected();
    if (m_scene) {
        m_scene->setGhostPath(QPainterPath(), false);
        m_scene->clearOverlay();
    }
    emit toolFinished();
}

void ExtrudeTool::toggleSelected(CadItem *item)
{
    if (!item)
        return;
    const int i = m_selected.indexOf(item);
    if (i >= 0) {
        m_selected.removeAt(i);
        m_clicked.remove(item);
        item->setSelected(false);
    } else {
        m_selected << item;
        m_clicked.insert(item);
        item->setSelected(true);
    }
    hideGripsOfSelectedItems();
}

void ExtrudeTool::clearSelected()
{
    for (int i = 0; i < m_selected.size(); ++i)
        if (m_selected.at(i) && m_selected.at(i)->scene())
            m_selected.at(i)->setSelected(false);
    m_selected.clear();
    m_clicked.clear();
    m_boxDragging = false;
}

QList<CadItem *> ExtrudeTool::boundaryItems() const
{
    // 공간 찾기(RevolveProfile::areaRegion)와 같은 규칙: 해칭·안 보이는 객체·중심선 레이어는 경계가 아님
    const QString centerLayer = DrawingSettingsCommand::s_centerLineLayer;
    QList<CadItem *> out;
    for (int i = 0; i < m_selected.size(); ++i) {
        CadItem *ci = m_selected.at(i);
        if (!ci || !ci->scene() || dynamic_cast<HatchItem *>(ci) || !ci->isVisible())
            continue;
        if (!centerLayer.isEmpty() && ci->layerName() == centerLayer)
            continue;
        out << ci;
    }
    return out;
}

QPainterPath ExtrudeTool::selectedRegion(const QList<QPointF> &picks) const
{
    QPainterPath out;
    const QList<CadItem *> items = boundaryItems();
    if (items.isEmpty())
        return out;
    for (int i = 0; i < picks.size(); ++i) {
        QPainterPath p = AdvancedBoundaryFinder::findBoundaryPath(items, picks.at(i));
        if (p.isEmpty())
            continue;
        p.setFillRule(Qt::OddEvenFill);
        out = out.isEmpty() ? p : out.united(p);
    }
    return out;
}

namespace {
// 닫힌 모양 하나로 된 객체인가 (원 · 전체 타원 · 닫힌 폴리라인)
bool isClosedShape(const CadItem *ci)
{
    const MyEntity *en = ci ? ci->getEntityData() : nullptr;
    if (!en)
        return false;
    if (en->type() == EntityType::Circle)
        return true;
    if (en->type() == EntityType::Ellipse)
        return static_cast<const MyEllipse *>(en)->isFull();
    if (en->type() == EntityType::Polyline)
        return static_cast<const MyPolyline *>(en)->isClosed;
    return false;
}

// 경로 안쪽의 점 하나 (격자 표본 — 경계에서 칸 크기의 1/4 이상 떨어진 곳, 가운데에 가까운 것). 없으면 false
bool insidePoint(const QPainterPath &area, QPointF &out)
{
    const QRectF bb = area.boundingRect();
    const int n = 24;
    const double cw = bb.width() / n, ch = bb.height() / n;
    const double m = 0.25 * std::min(cw, ch);
    if (m <= 0.0)
        return false;
    const QPointF c = bb.center();
    double best = 1e300;
    bool found = false;
    for (int iy = 0; iy < n; ++iy)
        for (int ix = 0; ix < n; ++ix) {
            const QPointF p(bb.left() + (ix + 0.5) * cw, bb.top() + (iy + 0.5) * ch);
            if (!area.contains(QRectF(p.x() - m, p.y() - m, 2.0 * m, 2.0 * m)))
                continue;
            const double d = QLineF(p, c).length();
            if (d < best) {
                best = d;
                out = p;
                found = true;
            }
        }
    return found;
}
} // namespace

void ExtrudeTool::finishSelection()
{
    IAppContext *ctx = getContext();
    m_boxDragging = false;
    if (m_scene)
        m_scene->clearOverlay();
    const QList<CadItem *> items = boundaryItems();
    if (items.isEmpty()) {
        if (!m_selected.isEmpty() && ctx && ctx->commandDock())
            ctx->commandDock()->logMessage(tr("경계가 될 객체가 없습니다 (해칭·중심선 레이어는 경계가 아님)."),
                                           CommandDock::Warning);
        cancelTool();
        return;
    }
    // 기록용 경계 사각 = 고른 객체들을 감싸는 사각 (3D 를 다시 그릴 때 이 근처 선에서 공간을 다시 찾음)
    QRectF box;
    for (int i = 0; i < items.size(); ++i)
        box = box.isNull() ? items.at(i)->sceneBoundingRect() : box.united(items.at(i)->sceneBoundingRect());
    const double pad = 0.01 * std::max(box.width(), box.height());
    m_box = box.adjusted(-pad, -pad, pad, pad);
    m_picks.clear();
    m_region = QPainterPath();
    m_outline = m_cut ? OutlineKeep::outline(items, m_clicked) : QPainterPath();   // 윤곽 안쪽만 남기기용
    // 닫힌 객체 하나: 그 모양 안쪽 점 하나를 자동으로 골라 바로 돌출
    if (items.size() == 1 && isClosedShape(items.first())) {
        const QPainterPath whole = AdvancedBoundaryFinder::findBoundaryPathInRect(items, m_box);
        QPointF p;
        if (!whole.isEmpty() && insidePoint(whole, p)) {
            m_picks << p;
            m_region = selectedRegion(m_picks);
            if (!m_region.isEmpty()) {
                finishArea();
                return;
            }
            m_picks.clear();
        }
    }
    m_state = AreaPick;
    showPrompt();
}

void ExtrudeTool::finishOutline()
{
    // 회전체 측면도가 아니거나 닫힌 윤곽이 없으면 예전처럼 끝냄
    const QList<ExtrudeTarget> all = m_cut && !m_outline.isEmpty()
                                         ? ExtrudeTargets::forCut(m_scene, m_outline, m_outline.boundingRect().center(), true)
                                         : QList<ExtrudeTarget>();
    bool side = false;
    for (int i = 0; i < all.size() && !side; ++i)
        side = all.at(i).type == ExtrudeTarget::RevolveSide;
    if (!side) {
        cancelTool();
        return;
    }
    // 사각형으로 함께 고른 투상 원(Ø79 외형 등)은 윤곽에서 빠지므로 알려 줌
    const QList<CadItem *> items = boundaryItems();
    bool skipped = false;
    for (int i = 0; i < items.size() && !skipped; ++i)
        skipped = !items.at(i)->data(MECH_VIEW_ID).toString().isEmpty() && !m_clicked.contains(items.at(i));
    IAppContext *ctx = getContext();
    if (skipped && ctx && ctx->commandDock())
        ctx->commandDock()->logMessage(tr("사각형으로 고른 투상 선은 남길 윤곽에서 뺐습니다. 윤곽으로 쓰려면 그 선을 하나씩 클릭해 고르세요."),
                                       CommandDock::Info);
    m_region = m_outline;
    finishArea();                                       // m_picks 가 비어 있음 = 윤곽 안쪽만 남기기
}

bool ExtrudeTool::processCommand(const QString &command)
{
    const QString c = command.trimmed().toUpper();
    if (!c.isEmpty())
        return false;
    if (m_state == SelectObjects) {
        finishSelection();
        return true;
    }
    if (m_state == AlignPick) {
        commitExtrude(ExtrudeFeature::DepthAlign());   // 엔터 = 깊이 맞춤 없이
        return true;
    }
    if (m_picks.isEmpty())
        finishOutline();                                // 점 없이 엔터: 윤곽 안쪽만 남기기 (안 되면 끝)
    else
        finishArea();
    return true;
}

void ExtrudeTool::keyPress(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape) {
        if (m_boxDragging) {                            // 사각 그리던 중이면 사각만 취소
            m_boxDragging = false;
            if (m_scene)
                m_scene->clearOverlay();
            return;
        }
        cancelTool();
        return;
    }
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter || event->key() == Qt::Key_Space) {
        if (m_state == AlignPick)
            commitExtrude(ExtrudeFeature::DepthAlign());
        else if (m_state == SelectObjects)
            finishSelection();
        else if (m_picks.isEmpty())
            finishOutline();
        else
            finishArea();
        return;
    }
    AbstractTool::keyPress(event);
}

void ExtrudeTool::mouseMove(QPointF pos)
{
    if (!m_scene)
        return;
    // 윈도우(왼쪽→오른쪽) / 크로싱(오른쪽→왼쪽) 사각 표시 — 트림 도구의 기준선 선택과 같음
    if (m_state == SelectObjects && m_boxDragging) {
        const bool crossing = pos.x() < m_box1.x();
        m_scene->setSelectionRect(m_box1, pos, crossing ? MyGraphicsScene::Mode_Crossing : MyGraphicsScene::Mode_Window);
    }
}

void ExtrudeTool::mousePress(QPointF pos, Qt::MouseButton button)
{
    if (!m_scene)
        return;
    IAppContext *ctx = getContext();
    if (button == Qt::RightButton) {
        if (m_state == AlignPick)
            commitExtrude(ExtrudeFeature::DepthAlign());   // 오른쪽 클릭 = 건너뛰기
        else if (m_state == SelectObjects)
            finishSelection();                          // 오른쪽 클릭 = 엔터
        else if (!m_picks.isEmpty())
            finishArea();
        else
            finishOutline();
        return;
    }
    if (button != Qt::LeftButton)
        return;

    if (m_state == AlignPick) {
        pickAlignHost(pos);
        return;
    }
    if (m_state == SelectObjects) {
        if (m_boxDragging) {
            // 사각 두번째 점: 왼쪽→오른쪽 = 윈도우, 오른쪽→왼쪽 = 크로싱
            m_boxDragging = false;
            m_scene->clearOverlay();
            const bool window = pos.x() > m_box1.x();
            const QList<CadItem *> got = window ? collectItemsInWindowRect(m_box1, pos)
                                                : collectItemsInCrossingRect(m_box1, pos);
            for (int i = 0; i < got.size(); ++i)
                if (!m_selected.contains(got.at(i))) {
                    m_selected << got.at(i);
                    got.at(i)->setSelected(true);
                }
            hideGripsOfSelectedItems();
            return;
        }
        CadItem *hit = dynamic_cast<CadItem *>(itemAtPos(pos));
        if (hit) {
            toggleSelected(hit);                        // 객체 클릭 = 넣기 / 빼기
        } else {
            m_boxDragging = true;                       // 빈 곳 = 사각 첫 점
            m_box1 = pos;
        }
        return;
    }

    // AreaPick — 고른 객체만 경계로
    QList<QPointF> one;
    one << pos;
    if (selectedRegion(one).isEmpty()) {
        if (ctx && ctx->commandDock())
            ctx->commandDock()->logMessage(tr("이 점을 둘러싼 닫힌 공간을 찾지 못했습니다 (고른 객체로 둘러싸인 곳을 클릭)."),
                                           CommandDock::Warning);
        return;
    }
    m_picks << pos;
    m_region = selectedRegion(m_picks);
    m_scene->setGhostPath(m_region, true);
}

void ExtrudeTool::finishArea()
{
    QWidget *parent = QApplication::activeWindow();
    if (m_region.isEmpty()) {
        QMessageBox::warning(parent, tr("돌출"), tr("닫힌 공간을 찾지 못했습니다."));
        cancelTool();
        return;
    }
    // 대상 후보: 첫 항목 = 자동 판단값
    const QString title = m_cut ? tr("파내기") : tr("돌출");
    // 대상 찾기·미리보기(대화상자가 떠 있는 동안 도면은 바뀌지 않음)는 판·돌기 모양(resolve)을 여러 번 계산함 →
    //   대화상자를 닫을 때까지 한 번만 계산 (속도, 2026-12-08: 측면도 원 파내기가 느렸음). 등록 전에 풂
    QScopedPointer<PartPlacement::CacheScope> cache(new PartPlacement::CacheScope(m_scene));
    const QPointF probe = regionProbe(m_picks, m_region);
    const bool keepOnly = m_picks.isEmpty();            // 내부 점 없음 = 윤곽 안쪽만 남기기 (finishOutline)
    QList<ExtrudeTarget> targets = m_cut ? ExtrudeTargets::forCut(m_scene, m_region, probe, !m_outline.isEmpty())
                                               : ExtrudeTargets::forExtrude(m_scene, m_region, probe);
    for (int i = targets.size() - 1; i >= 0 && keepOnly; --i)
        if (targets.at(i).type != ExtrudeTarget::RevolveSide)
            targets.removeAt(i);
    if (targets.isEmpty()) {
        QMessageBox::warning(parent, title,
                             tr("파낼 부품을 찾지 못했습니다.\n판의 정면·측면도·보조 투상도, 또는 회전체 측면도 안에 닫힌 공간을 그리세요."));
        cancelTool();
        return;
    }
    ExtrudeDialog dlg(m_scene, targets, m_cut, parent, !m_outline.isEmpty(), keepOnly);
    m_dialog = &dlg;
    connect(&dlg, &ExtrudeDialog::previewChanged, this, &ExtrudeTool::updatePreview);
    updatePreview();
    QStringList oldRecords;
    ExtrudeTarget t;
    bool ok = dlg.exec() == QDialog::Accepted;
    cache.reset();                                      // 아래부터 도면을 바꿈 (옛 기록 지우기·등록)
    if (ok) {
        t = dlg.target();
        ok = dlg.values().keepInside || askOldRecords(t, parent, oldRecords);   // 윤곽 남기기는 다른 파내기와 겹쳐도 별개
    }
    m_dialog = nullptr;
    clearPreview();
    if (!ok) {
        cancelTool();
        return;
    }
    const ExtrudeValues v = dlg.values();
    if (t.type == ExtrudeTarget::None && !m_cut)
        ToolDefaults("Extrude", m_scene).put("Symmetric", v.symmetric);   // 가운데 기준 설정 기억 (도면마다)
    m_pendTarget = t;
    m_pendValues = v;
    m_pendName = dlg.partName();
    m_pendMerge = dlg.merge();
    m_pendOld = oldRecords;
    // 새 판이고 도면에 다른 판이 있으면: 깊이를 맞출 기준 판 고르기 (엔터 = 건너뛰기)
    if (t.type == ExtrudeTarget::None && !m_cut) {
        bool anyPlate = false;
        const QMap<QString, SymbolInfo> &all = m_scene->symbolRegistry()->allSymbols();
        for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd() && !anyPlate; ++it)
            anyPlate = it.value().type == QLatin1String("MechExtrude") &&
                       it.value().props.value(QStringLiteral("Standalone")).toBool() &&
                       !it.value().props.value(QStringLiteral("Cut")).toBool() &&
                       !oldRecords.contains(it.key());
        if (anyPlate) {
            m_state = AlignPick;
            m_scene->setGhostPath(m_region, true);      // 만들 판 자리는 계속 보여 줌
            showPrompt();
            return;
        }
    }
    commitExtrude(ExtrudeFeature::DepthAlign());
}

void ExtrudeTool::pickAlignHost(const QPointF &pos)
{
    IAppContext *ctx = getContext();
    // 클릭 허용 거리 = 화면 8 픽셀
    double scale = 1.0;
    if (!m_scene->views().isEmpty())
        scale = std::max(1e-9, std::fabs(m_scene->views().first()->transform().m11()));
    QString host = ExtrudeFeature::plateAt(m_scene, pos, 8.0 / scale);
    if (host.isEmpty() || m_pendOld.contains(host)) {
        if (ctx && ctx->commandDock())
            ctx->commandDock()->logMessage(tr("이 점에 판이 없습니다. 판 안이나 판 선을 클릭하세요 (건너뛰기: 엔터)."),
                                           CommandDock::Warning);
        return;
    }
    ExtrudeInfo hi;
    if (!ExtrudeFeature::resolve(m_scene, host, hi))
        return;
    // 마지막 맞춤 방식 기억 (도면마다)
    ToolDefaults td("ExtrudeAlign", m_scene);
    // 합친 부품이면 묶음 전체 깊이 범위 (alignedRange 와 같은 기준)
    double h0 = hi.x0, h1 = hi.x1;
    ExtrudeFeature::groupZRange(m_scene, host, h0, h1);
    ExtrudeAlignDialog dlg(hi.name, h0, h1, m_pendValues.depth, td.getString("Mode", QStringLiteral("center")),
                           td.getDouble("Dist", 0.0), QApplication::activeWindow());
    if (dlg.exec() != QDialog::Accepted) {
        showPrompt();                                   // 취소 = 다른 판을 고르거나 엔터로 건너뛰기
        return;
    }
    td.put("Mode", dlg.mode());
    td.put("Dist", dlg.dist());
    ExtrudeFeature::DepthAlign a;
    a.host = host;
    a.mode = dlg.mode();
    a.dist = dlg.dist();
    commitExtrude(a);
}

void ExtrudeTool::commitExtrude(const ExtrudeFeature::DepthAlign &align)
{
    IAppContext *ctx = getContext();
    QWidget *parent = QApplication::activeWindow();
    const QString title = m_cut ? tr("파내기") : tr("돌출");
    ExtrudeTarget t = m_pendTarget;
    const ExtrudeValues v = m_pendValues;
    const QString partName = m_pendName;
    const QStringList oldRecords = m_pendOld;
    QUndoStack *undo = ctx ? ctx->undoStack() : nullptr;
    if (undo)
        undo->beginMacro(title);
    QString err, uuid;
    // 회전체 하나뿐인 부품의 평면도: 돌기를 받을 심을 만들어 합치고 그 판에 붙임 (2026-12-29)
    if (!t.revolveTop.isEmpty())
        t.host = RevolveCore::ensure(ctx, m_scene, t.revolveTop, &err);
    if (!t.revolveTop.isEmpty() && t.host.isEmpty())
        uuid.clear();                                   // err 를 아래에서 알림
    else if (t.type == ExtrudeTarget::PlateFace)
        uuid = ExtrudeFeature::registerPlateBoss(m_scene, undo, t.host, t.viewId, t.viewKind, m_box, m_picks, m_region,
                                                 partName, v.depth, m_pendMerge, &err, m_cut, v.through, v.fromEnd,
                                                 v.offset);
    else if (t.type == ExtrudeTarget::PlateFront)
        uuid = ExtrudeFeature::registerPlateFrontCut(m_scene, undo, t.host, m_box, m_picks, m_region, partName,
                                                     v.depth, v.through, &err);
    else if (t.type == ExtrudeTarget::RevolveSide)
        uuid = ExtrudeFeature::registerExtrude(m_scene, undo, t.host, t.viewId, t.viewKind, m_box, m_picks,
                                               v.keepInside ? m_outline : m_region, partName, v.offset, v.depth,
                                               m_pendMerge, &err, m_cut, v.through, v.keepInside,
                                               v.keepInside ? OutlineKeep::sketchJson(boundaryItems()) : QString());
    else
        uuid = ExtrudeFeature::registerStandalone(m_scene, undo, m_box, m_picks, m_region, partName, v.offset,
                                                  v.depth, v.symmetric, &err);
    // 깊이 맞춤 (새 판): 기준 판에 대한 관계로 저장 — 같은 실행 취소 단계
    QString alignErr;
    if (!uuid.isEmpty() && !align.host.isEmpty() &&
        !ExtrudeFeature::setDepthAlign(ctx, m_scene, uuid, align, &alignErr) && ctx && ctx->commandDock())
        ctx->commandDock()->logMessage(alignErr, CommandDock::Warning);
    // 새 돌출이 만들어진 뒤에만 옛 기록을 지움
    for (int i = 0; !uuid.isEmpty() && i < oldRecords.size(); ++i)
        ExtrudeTargets::removeRecord(ctx, m_scene, oldRecords.at(i));
    if (!uuid.isEmpty() && t.type != ExtrudeTarget::None) {
        if (t.type == ExtrudeTarget::RevolveSide)
            ProjectionView::ensureFrontView(ctx, m_scene, t.host);
        ProjectionView::regeneratePart(ctx, m_scene, t.host);   // 다른 투상도에 돌출·파낸 모서리
        const QStringList plates =
            v.keepInside ? PartPlacement::platesOfRevolve(m_scene, t.host) : QStringList();   // 이 회전체를 합친 판의 투상도
        for (int i = 0; i < plates.size(); ++i)
            ProjectionView::regeneratePart(ctx, m_scene, plates.at(i));
    }
    if (undo)
        undo->endMacro();
    if (uuid.isEmpty()) {
        QMessageBox::warning(parent, title, err);
    } else if (ctx && ctx->commandDock()) {
        QString msg;
        if (t.type == ExtrudeTarget::None) {
            msg = tr("'%1' 단독 돌출 (두께 %2) — 3D 는 부품 3D 보기. 공간 안에 구멍R·구멍P 를 놓으면 구멍이 됩니다.")
                      .arg(partName)
                      .arg(v.depth);
            if (!align.host.isEmpty() && alignErr.isEmpty())
                msg += tr(" 깊이: '%1' 에 %2.")
                           .arg(m_scene->symbolRegistry()->symbolInfo(align.host).name,
                                ExtrudeFeature::alignModeLabel(align.mode, align.dist));
        }
        else if (v.keepInside)
            msg = tr("'%1' → '%2' — 고른 윤곽 바깥을 깎았습니다. 그린 윤곽 선은 숨겼습니다 (실행 취소하거나 깎인 윤곽 선을 지우면 다시 보임).")
                      .arg(partName, t.label());
        else if (m_cut)
            msg = tr("'%1' 파내기 → '%2' — 투상도 갱신. 3D 는 부품 3D 보기 [새로고침] (Blender 에서 빼기).")
                      .arg(partName, t.label());
        else
            msg = tr("'%1' 돌출 → '%2' — 투상도 갱신. 3D 는 부품 3D 보기 [새로고침].").arg(partName, t.label());
        ctx->commandDock()->logMessage(msg, CommandDock::Info);
    }
    cancelTool();
}

// 같은 공간을 다른 대상으로 돌출한 옛 기록: 지우기 / 둘 다 두기 / 취소
bool ExtrudeTool::askOldRecords(const ExtrudeTarget &t, QWidget *parent, QStringList &remove)
{
    const QStringList old = ExtrudeTargets::otherRecords(m_scene, m_region, t, m_cut);
    if (old.isEmpty())
        return true;
    QStringList lines;
    for (int i = 0; i < old.size(); ++i)
        lines << QStringLiteral("· ") + ExtrudeTargets::recordLabel(m_scene, old.at(i));
    QMessageBox box(QMessageBox::Question, m_cut ? tr("파내기") : tr("돌출"),
                    tr("같은 공간으로 만든 것이 이미 있습니다.\n%1\n\n옛것을 지우고 새로 만들까요?").arg(lines.join(QLatin1Char('\n'))),
                    QMessageBox::NoButton, parent);
    QPushButton *del = box.addButton(tr("옛것 지우기"), QMessageBox::AcceptRole);
    QPushButton *keep = box.addButton(tr("둘 다 두기"), QMessageBox::ActionRole);
    QPushButton *cancel = box.addButton(tr("취소"), QMessageBox::RejectRole);
    box.setDefaultButton(del);
    box.setEscapeButton(cancel);
    box.exec();
    if (box.clickedButton() == del)
        remove = old;
    return box.clickedButton() == del || box.clickedButton() == keep;
}

void ExtrudeTool::updatePreview()
{
    clearPreview();
    if (m_scene && m_dialog)
        m_preview = ExtrudeTargets::addPreview(m_scene, m_dialog->target(),
                                               m_dialog->values().keepInside ? m_outline : m_region, m_dialog->values());
}

void ExtrudeTool::clearPreview()
{
    ExtrudeTargets::removePreview(m_scene, m_preview);
}

// 고른 객체가 실행 취소로 사라지면 경계 목록에서 뺀다
void ExtrudeTool::onUndoApplied() {
    // m_clicked 는 m_selected 의 일부이므로 같은 객체가 함께 빠진다
    dropRemovedItems(m_clicked);
    dropRemovedItems(m_selected);
}
