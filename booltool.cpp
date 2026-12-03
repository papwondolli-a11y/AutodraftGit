#include "booltool.h"
#include "sectionviewtool.h"

#include "abstracttool.h"
#include "cadcommands.h"
#include "caditem.h"
#include "commanddock.h"
#include "entityfactory.h"
#include "layer.h"
#include "layermanager.h"
#include "mechpartdata.h"
#include "myarc.h"
#include "mycircle.h"
#include "mypolyline.h"
#include "extrudefeature.h"
#include "extrudetarget.h"
#include "iappcontext.h"
#include "mygraphicsscene.h"
#include "plateview.h"
#include "holefeature.h"
#include "holesectiongenerator.h"
#include "holesync.h"
#include "tooldefaults.h"
#include "projectionview.h"
#include "scenesymbolregistry.h"
#include "partplacement.h"

#include <QApplication>
#include <QBrush>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QGraphicsPathItem>
#include <QJsonArray>
#include <QSet>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QCursor>
#include <QMenu>
#include <QMessageBox>
#include <QPen>
#include <QRadioButton>
#include <QTransform>
#include <QUndoStack>
#include <QVBoxLayout>
#include <QtMath>
#include <algorithm>
#include <functional>
#include <cmath>

namespace {
// 미리보기 도형 (저장·실행 취소와 무관한 임시 객체)
void addPath(MyGraphicsScene *scene, QList<QGraphicsItem *> &out, const QPainterPath &path, const QColor &pen,
             double width, Qt::PenStyle style, const QBrush &brush, double z)
{
    if (path.isEmpty())
        return;
    QGraphicsPathItem *it = new QGraphicsPathItem(path);
    QPen p(pen, width, style);
    p.setCosmetic(true);
    it->setPen(p);
    it->setBrush(brush);
    it->setZValue(z);
    it->setAcceptedMouseButtons(Qt::NoButton);
    scene->addItem(it);
    out << it;
}

// 합친 부품 묶음: A 와 A 에 합쳐진(BoolInto = A) 판들
QStringList groupMembers(MyGraphicsScene *scene, const QString &a)
{
    QStringList out{a};
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it)
        if (it.value().type == QLatin1String("MechExtrude") &&
            it.value().props.value(QStringLiteral("BoolInto")).toString() == a)
            out << it.key();
    return out;
}

// 판의 지금 평면 모양 — 합친 부품이면 묶음 전체(A + 합친 판 B 들, 빼기 판 제외)의 외곽
QPainterPath plateShape(MyGraphicsScene *scene, const QString &uuid)
{
    ExtrudeInfo ei;
    if (!ExtrudeFeature::resolve(scene, uuid, ei))
        return QPainterPath();
    QPainterPath shape = ExtrudeFeature::ringsPath(ei.rings);
    const QStringList members = groupMembers(scene, uuid);
    for (int i = 1; i < members.size(); ++i) {
        ExtrudeInfo bi;
        if (ExtrudeFeature::resolve(scene, members.at(i), bi) && bi.boolRole == ExtrudeInfo::BoolMerged)
            shape = shape.united(ExtrudeFeature::ringsPath(bi.rings));
    }
    return shape;
}

QString plateText(MyGraphicsScene *scene, const QString &uuid)
{
    ExtrudeInfo ei;
    if (!ExtrudeFeature::resolve(scene, uuid, ei))
        return QString();
    double z0 = ei.x0, z1 = ei.x1;
    ExtrudeFeature::groupZRange(scene, uuid, z0, z1);   // 합친 부품이면 묶음 전체 깊이
    return QStringLiteral("%1 · Z %2 ~ %3").arg(ei.name).arg(z0).arg(z1);
}

// 점을 품은 판 — 부품 합치기에 쓰인 도구 판까지 (풀기용)
//   includeSingle = true 면 합치지 않은 단일 판도 찾음 (오른쪽 클릭 메뉴 [정면 단면으로 보기]용, 2026-12-02)
//   합친 판을 먼저 찾고, 없을 때만 단일 판을 돌려줌 (합친 부품 위 클릭은 지금처럼 합친 부품 메뉴)
QString anyPlateAt(MyGraphicsScene *scene, const QPointF &pos, bool includeSingle = false)
{
    QString single;                                     // 점을 품은 단일 판 (합친 판이 없을 때 돌려줌)
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QMap<QString, QVariant> &p = it.value().props;
        if (it.value().type != QLatin1String("MechExtrude") || !p.value(QStringLiteral("Standalone")).toBool())
            continue;
        if (p.value(QStringLiteral("Bool")).toString().isEmpty() && p.value(QStringLiteral("BoolInto")).toString().isEmpty()) {
            // 합치지 않은 단일 판 (정면 R 조각 등 다른 판에 딸린 조각은 제외)
            if (includeSingle && single.isEmpty() && !p.value(QStringLiteral("FilletFront")).toBool()) {
                ExtrudeInfo si;
                if (ExtrudeFeature::resolve(scene, it.key(), si) && !si.cut &&
                    ExtrudeFeature::ringsPath(si.rings).contains(pos))
                    single = it.key();
            }
            continue;
        }
        // A 는 합친 모양, B 는 자기 모양 — 둘 다 원래 스케치 공간으로 봄
        ExtrudeInfo ei;
        if (!ExtrudeFeature::resolve(scene, it.key(), ei))
            continue;
        QPainterPath own = ExtrudeFeature::ringsPath(ei.rings);
        if (own.contains(pos))
            return it.key();
    }
    // 부품 합치기로 판에 합친 배치(배치 선이 없을 수 있음) 자리 → 그 배치 (메뉴는 묶음 A 기준)
    const QStringList pls = PartPlacement::placements(scene);
    for (int i = 0; i < pls.size(); ++i)
        if (!PartPlacement::boolTargetOf(scene, pls.at(i)).isEmpty() &&
            PartPlacement::placedShape(scene, pls.at(i)).contains(pos))
            return pls.at(i);
    return single;
}

// 판 고르기 (부품 합치기 도구로 쓰인 판은 PlateView::plateAt 이 빼 줌)
//   skip = 후보에서 뺄 판 (B 고를 때 A 묶음 — 몸체 속에 묻힌 빼기용 판도 고를 수 있게)
QString pickPlate(MyGraphicsScene *scene, const QPointF &pos, const QStringList &skip = QStringList())
{
    return PlateView::plateAt(scene, pos, true, skip);
}
} // namespace

// ── 설정창 ──
BoolDialog::BoolDialog(const QString &aText, const QString &bText, const QString &aName, QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("부품 합치기"));
    QVBoxLayout *lay = new QVBoxLayout(this);
    QFormLayout *form = new QFormLayout();
    form->addRow(tr("A (남김)"), new QLabel(aText, this));
    form->addRow(tr("B (도구)"), new QLabel(bText, this));
    QWidget *ops = new QWidget(this);
    QVBoxLayout *ol = new QVBoxLayout(ops);
    ol->setContentsMargins(0, 0, 0, 0);
    m_union = new QRadioButton(tr("합치기  A ∪ B"), ops);
    m_subtract = new QRadioButton(tr("빼기  A − B"), ops);
    m_intersect = new QRadioButton(tr("겹침 남기기  A ∩ B"), ops);
    m_union->setChecked(true);
    ol->addWidget(m_union);
    ol->addWidget(m_subtract);
    ol->addWidget(m_intersect);
    form->addRow(tr("방법"), ops);
    m_name = new QLineEdit(aName, this);
    form->addRow(tr("이름"), m_name);
    // [배치 선] — B 가 배치일 때만 보임 (setPlacementMode)
    m_linesRow = new QWidget(this);
    QHBoxLayout *ll = new QHBoxLayout(m_linesRow);
    ll->setContentsMargins(0, 0, 0, 0);
    m_absorb = new QRadioButton(tr("하우징 외형에 흡수"), m_linesRow);
    m_keep = new QRadioButton(tr("조립 선으로 남김"), m_linesRow);
    m_absorb->setChecked(true);
    ll->addWidget(m_absorb);
    ll->addWidget(m_keep);
    m_linesLabel = new QLabel(tr("배치 선"), this);
    form->addRow(m_linesLabel, m_linesRow);
    m_linesLabel->setVisible(false);
    m_linesRow->setVisible(false);
    lay->addLayout(form);
    m_note = new QLabel(this);
    m_note->setWordWrap(true);
    lay->addWidget(m_note);
    lay->addWidget(new QLabel(tr("스케치 선은 그대로 둡니다 — 선을 고치면 결과도 따라가고, [부품 합치기 풀기]로 되돌릴 수 있습니다."), this));
    QDialogButtonBox *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    lay->addWidget(bb);
    connect(m_union, &QRadioButton::toggled, this, &BoolDialog::onToggled);
    connect(m_subtract, &QRadioButton::toggled, this, &BoolDialog::onToggled);
    connect(m_intersect, &QRadioButton::toggled, this, &BoolDialog::onToggled);
}

int BoolDialog::op() const
{
    if (m_subtract->isChecked())
        return ExtrudeFeature::BoolSubtract;
    if (m_intersect->isChecked())
        return ExtrudeFeature::BoolIntersect;
    return ExtrudeFeature::BoolUnion;
}

QString BoolDialog::partName() const { return m_name->text().trimmed(); }

void BoolDialog::setNote(const QString &text) { m_note->setText(text); }

void BoolDialog::setPlacementMode(bool on)
{
    m_linesLabel->setVisible(on);
    m_linesRow->setVisible(on);
    m_intersect->setEnabled(!on);                       // 배치는 겹침 남기기 없음 (합치기·빼기만)
    if (on && m_intersect->isChecked())
        m_union->setChecked(true);
}

bool BoolDialog::keepPlacementLines() const { return m_keep && m_keep->isChecked(); }

void BoolDialog::onToggled(bool on)
{
    if (on)
        emit previewChanged();
}

// ── 부품 합치기 ──
BoolTool::BoolTool(QObject *parent) : AbstractTool(parent) {}

void BoolTool::activate(MyGraphicsScene *scene)
{
    AbstractTool::activate(scene);
    m_a.clear();
    m_b.clear();
    m_bPlacement = false;
    IAppContext *ctx = getContext();
    if (ctx && ctx->commandDock()) {
        ctx->commandDock()->setToolActive(true);
        ctx->commandDock()->logMessage(tr("BOOL3D (부품 합치기)"), CommandDock::Command);
    }
    showPrompt();
}

void BoolTool::deactivate()
{
    clearPreview();
    AbstractTool::deactivate();
}

void BoolTool::showPrompt()
{
    IAppContext *ctx = getContext();
    if (!ctx || !ctx->commandDock())
        return;
    if (m_a.isEmpty())
        ctx->commandDock()->showInteractivePrompt(tr(" 남길 판 A 를 클릭하세요 (겹치지 않은 곳) : "), {});
    else
        ctx->commandDock()->showInteractivePrompt(tr(" 도구 B 를 클릭하세요 (판 · 배치한 판 부품 · 배치한 원기둥/축, 겹치지 않은 곳) : "), {});
}

void BoolTool::cancelTool()
{
    clearPreview();
    emit toolFinished();
}

void BoolTool::keyPress(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape) {
        cancelTool();
        return;
    }
    AbstractTool::keyPress(event);
}

void BoolTool::clearPreview()
{
    for (int i = 0; i < m_preview.size(); ++i) {
        if (m_scene)
            m_scene->removeItem(m_preview.at(i));
        delete m_preview.at(i);
    }
    m_preview.clear();
}

void BoolTool::drawPicked()
{
    if (!m_a.isEmpty())
        addPath(m_scene, m_preview, plateShape(m_scene, m_a), QColor(240, 130, 20), 3.0, Qt::SolidLine, Qt::NoBrush, 1e9);
    if (!m_b.isEmpty())
        addPath(m_scene, m_preview,
                m_bPlacement ? PartPlacement::placedShape(m_scene, m_b) : plateShape(m_scene, m_b),
                QColor(80, 150, 255), 2.0, Qt::DashLine, Qt::NoBrush, 1e9 + 1);
}

void BoolTool::mousePress(QPointF pos, Qt::MouseButton button)
{
    if (!m_scene)
        return;
    if (button == Qt::RightButton) {
        cancelTool();
        return;
    }
    if (button != Qt::LeftButton)
        return;
    IAppContext *ctx = getContext();
    // B: 판 부품 배치·회전체(원기둥·축·커버) 배치 안을 눌렀으면 그 배치 (2026-12-03 — 부품 배치 후 합치기). 원본이 A 인 배치는 안 됨
    if (!m_a.isEmpty()) {
        const QString pid = PartPlacement::prismPlacementAt(m_scene, pos, true);
        if (!pid.isEmpty() &&
            m_scene->symbolRegistry()->symbolInfo(pid).props.value(QStringLiteral("Source")).toString() != m_a) {
            m_b = pid;
            m_bPlacement = true;
            clearPreview();
            drawPicked();
            finish();
            return;
        }
    }
    // A: 합친 부품의 어느 판을 눌러도 묶음 A (사용자 요청 2026-11-29: 위 판만 골라지던 문제)
    // B: A 묶음의 판은 빼고 찾음 → A 속에 묻힌 판(빈 공간 빼기용)도 그 자리를 눌러 고를 수 있음
    QString id = m_a.isEmpty() ? pickPlate(m_scene, pos) : pickPlate(m_scene, pos, groupMembers(m_scene, m_a));
    if (m_a.isEmpty() && !id.isEmpty())
        id = SectionView::groupOf(m_scene, id);
    if (id.isEmpty() || id == m_a) {
        if (ctx && ctx->commandDock())
            ctx->commandDock()->logMessage(id.isEmpty() ? tr("이 점에 판(단독 돌출)이 없습니다.") : tr("A 와 다른 판을 고르세요."),
                                           CommandDock::Warning);
        return;
    }
    if (m_a.isEmpty()) {
        m_a = id;
        clearPreview();
        drawPicked();
        showPrompt();
        return;
    }
    m_b = id;
    m_bPlacement = false;
    clearPreview();
    drawPicked();
    finish();
}

void BoolTool::updatePreview()
{
    clearPreview();
    if (!m_scene || !m_dialog)
        return;
    QPainterPath result;
    double z0 = 0.0, z1 = 0.0;
    bool exact = true;
    if (m_bPlacement) {
        // 배치: A 묶음 모양과 놓은 자리 모양으로 미리보기 + 닿았는지 (떨어지면 경고하고 허용)
        const QPainterPath pa = plateShape(m_scene, m_a), pb = PartPlacement::placedShape(m_scene, m_b);
        const bool sub = m_dialog->op() == ExtrudeFeature::BoolSubtract;
        result = sub ? pa.subtracted(pb) : pa.united(pb);
        addPath(m_scene, m_preview, result, QColor(150, 155, 165), 1.0, Qt::SolidLine, QBrush(QColor(139, 144, 153, 150)),
                1e9 - 1);
        double a0 = 0.0, a1 = 0.0, b0 = 0.0, b1 = 0.0;
        ExtrudeFeature::groupZRange(m_scene, m_a, a0, a1);
        PartPlacement::placedZRange(m_scene, m_b, b0, b1);
        // 닿음 = 평면 모양이 맞닿거나 겹침(아주 조금 키워 봄) + 깊이 범위가 맞닿거나 겹침
        const QRectF box = pa.boundingRect().united(pb.boundingRect());
        const double tol = std::max(1e-3, 1e-5 * std::max(box.width(), box.height()));
        QPainterPathStroker st;
        st.setWidth(4.0 * tol);
        const bool touchXY = st.createStroke(pa).united(pa).intersects(pb);
        const bool touchZ = b0 <= a1 + tol && b1 >= a0 - tol;
        QString note = tr("B = 배치한 부품 (Z %1 ~ %2). 원본(부품도)을 고치면 합친 모양도 따라갑니다.").arg(b0).arg(b1);
        if (PartPlacement::isRevolvePlacement(m_scene, m_b)) {
            // 회전체 배치 (원기둥·축 등, 2026-12-03): 하우징 구멍 대신 재료 / 빼기는 공차 없이 부품 모양 그대로
            note = tr("B = 배치한 회전체 (축선 Z %1, 깊이 %2 ~ %3). 원본(부품도)을 고치면 합친 모양도 따라갑니다.")
                       .arg(0.5 * (b0 + b1))
                       .arg(b0)
                       .arg(b1);
            note += sub ? tr("\n빼기: 여유·공차 없이 부품 모양 그대로 구멍을 냅니다.")
                        : tr("\n합치기: 이 자리의 하우징 구멍(H7) 대신 재료가 됩니다. 3D 는 Blender 불리언으로 합칩니다.");
        } else if (std::fabs(b0 - a0) > 1e-6 || std::fabs(b1 - a1) > 1e-6) {
            note += tr("\nZ 범위가 달라 3D 보기는 Z 구간 모양으로, Blender 는 불리언으로 처리합니다.");
        }
        if (!sub && !(touchXY && touchZ))
            note += tr("\n⚠ B 가 A 와 닿지 않습니다 — 떨어진 덩어리 두 개인 한 부품이 됩니다. "
                       "실제로 한 몸이면 사이를 잇는 판을 먼저 그리세요.");
        else if (!sub)
            note += tr("\nA 와 닿아 있습니다.");
        m_dialog->setNote(note);
        drawPicked();
        return;
    }
    if (ExtrudeFeature::previewBool(m_scene, m_a, m_b, m_dialog->op(), result, z0, z1, exact)) {
        addPath(m_scene, m_preview, result, QColor(150, 155, 165), 1.0, Qt::SolidLine, QBrush(QColor(139, 144, 153, 150)),
                1e9 - 1);
        QString note;
        if (result.isEmpty())
            note = tr("⚠ 결과가 비어 있습니다 (겹친 곳이 없음).");
        else if (exact)
            note = tr("결과: 판 하나 · Z %1 ~ %2 (3D·투상도·Blender 모두 이 모양)").arg(z0).arg(z1);
        else
            note = tr("두 판의 Z 범위가 달라 3D 보기는 두 판을 겹쳐 그리고, Blender 에서 불리언으로 정확히 처리합니다.");
        m_dialog->setNote(note);
    }
    drawPicked();
}

void BoolTool::finish()
{
    IAppContext *ctx = getContext();
    QWidget *parent = QApplication::activeWindow();
    const QString aName = m_scene->symbolRegistry()->symbolInfo(m_a).name;
    QString bText = plateText(m_scene, m_b);
    if (m_bPlacement) {
        double b0 = 0.0, b1 = 0.0;
        PartPlacement::placedZRange(m_scene, m_b, b0, b1);
        const SceneSymbolRegistry *reg = m_scene->symbolRegistry();
        bText = tr("%1 [배치] · 원본 %2 · Z %3 ~ %4")
                    .arg(reg->symbolInfo(m_b).name,
                         reg->symbolInfo(reg->symbolInfo(m_b).props.value(QStringLiteral("Source")).toString()).name)
                    .arg(b0)
                    .arg(b1);
    }
    BoolDialog dlg(plateText(m_scene, m_a), bText, aName, parent);
    dlg.setPlacementMode(m_bPlacement);
    m_dialog = &dlg;
    connect(&dlg, &BoolDialog::previewChanged, this, &BoolTool::updatePreview);
    updatePreview();
    const bool ok = dlg.exec() == QDialog::Accepted;
    m_dialog = nullptr;
    clearPreview();
    if (!ok) {
        cancelTool();
        return;
    }
    QUndoStack *undo = ctx ? ctx->undoStack() : nullptr;
    if (undo)
        undo->beginMacro(tr("부품 합치기"));
    // 실행 취소의 마지막 단계에서 스케치선 숨김을 다시 계산 — 합치기 기록이 풀린 뒤라야 B 의 선이 다시 보임
    //   (사용자 보고 2026-11-29: 빼기를 실행 취소해도 빈 공간 사각 선이 숨은 채 남음)
    ProjectionView::pushApplyConcealedOnUndo(undo, m_scene);
    QString err;
    const bool done = ExtrudeFeature::setBool(m_scene, undo, m_a, m_b, dlg.op(), dlg.partName(), &err);
    bool sectionOutline = false;
    if (done && m_bPlacement) {
        // 배치: [배치 선] 선택을 기록하고 배치 선을 다시 그림 (흡수면 선 없음, 남김이면 점선)
        SceneSymbolRegistry *reg = m_scene->symbolRegistry();
        const SymbolInfo ob = reg->symbolInfo(m_b);
        SymbolInfo nb = ob;
        if (dlg.keepPlacementLines())
            nb.props[QStringLiteral("BoolKeepLines")] = true;
        else
            nb.props.remove(QStringLiteral("BoolKeepLines"));
        if (undo)
            undo->push(new UpdateRegistryCommand(reg, m_b, ob, nb));
        else
            reg->registerSymbol(m_b, nb);
        PartPlacement::redraw(ctx, m_scene, m_b);
    }
    if (done) {
        // 투상도를 다시 그리는 동안은 결과 외형을 그리지 않고(겹쳐 3번 그려 느렸음) 끝에서 한 번만
        SectionView::holdOutline(true);
        ProjectionView::regeneratePart(ctx, m_scene, m_a);   // A 의 투상도는 새 모양으로
        if (!m_bPlacement)
            ProjectionView::regeneratePart(ctx, m_scene, m_b);
        SectionView::holdOutline(false);
        // 가운데 기준으로 돌출한 단면이면 스케치선을 자동으로 끄고 단면 외형(합친 모양 경계)을 그린다
        sectionOutline = BoolMenu::autoSectionOutline(ctx, m_scene, m_a);
        if (!sectionOutline && ExtrudeFeature::sketchHidden(m_scene, m_a))
            BoolMenu::refreshOutline(ctx, m_scene, m_a);  // 스케치를 이미 끈 부품 — 외형만 새로
        else if (!sectionOutline && m_bPlacement)
            // 배치 합치기: 배치 선을 지우고(흡수) 합친 모양은 A 의 결과 외형선이 그려야 하므로 스케치선을 끄고 외형을 그림.
            //   (사용자 보고 2026-12-03: 합치기를 풀면 스케치선이 다시 켜져, 다시 합치면 외형선 없이 배치가 도면에서 사라졌음)
            BoolMenu::setSketch(ctx, m_scene, m_a, true);
    }
    if (undo)
        undo->endMacro();
    if (!done)
        QMessageBox::warning(parent, tr("부품 합치기"), err);
    else if (ctx && ctx->commandDock())
        ctx->commandDock()->logMessage(
            sectionOutline
                ? tr("부품 합치기 완료 — 스케치선을 끄고 정면도 외형을 그렸습니다(오른쪽 클릭 [정면 단면으로 보기]·[스케치선 켜기]). "
                     "3D 는 부품 3D 보기 [새로고침].")
                : tr("부품 합치기 완료 — 3D 는 부품 3D 보기 [새로고침]. 되돌리려면 [부품 합치기 풀기]."),
            CommandDock::Info);
    cancelTool();
}

// ── 합친 판 오른쪽 클릭 메뉴 ──
int BoolMenu::unbool(IAppContext *ctx, MyGraphicsScene *scene, const QString &uuid)
{
    QUndoStack *undo = ctx ? ctx->undoStack() : nullptr;
    if (undo)
        undo->beginMacro(QObject::tr("부품 합치기 풀기"));
    ProjectionView::pushApplyConcealedOnUndo(undo, scene);
    QString a = uuid;                                   // 결과 외형선은 A 기준
    const QString into = scene->symbolRegistry()->symbolInfo(uuid).props.value(QStringLiteral("BoolInto")).toString();
    if (!into.isEmpty())
        a = into;
    removeOutline(ctx, scene, a);
    const QStringList touched = ExtrudeFeature::clearBool(scene, undo, uuid);
    ProjectionView::pushApplyConcealed(undo, scene);    // 스케치 선을 껐던 것이면 다시 보이게
    for (int i = 0; i < touched.size(); ++i) {
        if (scene->symbolRegistry()->symbolInfo(touched.at(i)).type == QLatin1String("MechPlacement"))
            PartPlacement::redraw(ctx, scene, touched.at(i));   // 합쳤던 배치 → 다시 독립 배치 선
        else
            ProjectionView::regeneratePart(ctx, scene, touched.at(i));
    }
    if (undo)
        undo->endMacro();
    if (ctx && ctx->commandDock())
        ctx->commandDock()->logMessage(QObject::tr("판 %1개를 원래대로 풀었습니다.").arg(touched.size()), CommandDock::Info);
    return int(touched.size());
}

bool BoolMenu::exec(IAppContext *ctx, MyGraphicsScene *scene, const QPointF &pos)
{
    if (!scene)
        return false;
    const QString id = anyPlateAt(scene, pos, true);    // 단일 판도 (정면 단면으로 보기)
    if (id.isEmpty())
        return false;
    // 메뉴는 A(합친 판) 기준
    QString a = id;
    const QString into = scene->symbolRegistry()->symbolInfo(id).props.value(QStringLiteral("BoolInto")).toString();
    if (!into.isEmpty() && scene->symbolRegistry()->hasSymbol(into))
        a = into;
    // 합친 부품인가 (A 가 Bool 을 가졌거나 B 에서 왔음) — 단일 판이면 [합치기 풀기]는 빼고 보여 줌
    const bool merged = !into.isEmpty() ||
                        !scene->symbolRegistry()->symbolInfo(a).props.value(QStringLiteral("Bool")).toString().isEmpty();
    const bool hidden = ExtrudeFeature::sketchHidden(scene, a);
    QMenu menu;
    menu.addSection(scene->symbolRegistry()->symbolInfo(a).name);
    QAction *show = menu.addAction(QObject::tr("스케치선 켜기"));
    QAction *hide = menu.addAction(QObject::tr("스케치선 끄기"));
    // 결과 외형을 정면도(기본) / 정면 단면(평면도 깊이 가운데에서 자른 해칭 + 절단선) 중 고름 — 켜면 스케치선도 끔
    QAction *frontSec = nullptr;
    {
        menu.addSeparator();
        frontSec = menu.addAction(QObject::tr("정면 단면으로 보기 (해칭)"));
        frontSec->setCheckable(true);
        frontSec->setChecked(scene->symbolRegistry()->symbolInfo(a).props.value(QStringLiteral("FrontSection")).toBool());
    }
    QAction *split = nullptr;                           // 합친 부품만
    if (merged) {
        menu.addSeparator();
        split = menu.addAction(QObject::tr("합치기 풀기"));
    }
    show->setEnabled(hidden);
    hide->setEnabled(!hidden);
    QAction *chosen = menu.exec(QCursor::pos());
    if (!chosen)
        return true;
    if (split && chosen == split) {
        unbool(ctx, scene, a);
        return true;
    }
    if (frontSec && chosen == frontSec) {
        setFrontSection(ctx, scene, a, frontSec->isChecked());
        return true;
    }
    setSketch(ctx, scene, a, chosen == hide);
    return true;
}

namespace {
QString outlineTag(const QString &a) { return QStringLiteral("boolout:") + a; }

// 숨긴 스케치의 원·호 (씬 좌표) — 결과 외형에서 그 위에 놓인 부분은 원·호로 다시 그린다
struct SketchCircle {
    QPointF c;
    double r = 0.0;
};

// 꼭짓점이 원 위인가
bool onCircle(const QPointF &p, const SketchCircle &sc)
{
    return std::fabs(QLineF(p, sc.c).length() - sc.r) <= std::max(0.01, 0.002 * sc.r);
}

// 변이 원의 짧은 현인가 (양 끝이 원 위 + 중심각 30° 이하)
bool chordOf(const QPointF &p, const QPointF &q, const SketchCircle &sc)
{
    // 중심각 30° 이하까지 현으로 인정 — 공간 찾기가 R 을 22.5° 조각(R10 = 4조각)으로 나누는 경우가 있어
    //   15° 로는 R 이 꺾은선으로 그려졌음 (2026-11-28). 양 끝이 같은 스케치 원 위여야 하므로 엉뚱한 변이 잡힐 일은 드묾
    //   작은 R(예: R1)은 45° 두 조각으로 쪼개지기도 함 → 중심각 50° 까지 (사용자 보고 2026-11-29: 왼쪽 R1 이 호 반 + 직선)
    return onCircle(p, sc) && onCircle(q, sc) && QLineF(p, q).length() <= 2.0 * sc.r * std::sin(qDegreesToRadians(25.0));
}

QPointF projectOn(const QPointF &p, const SketchCircle &sc)
{
    const QLineF l(sc.c, p);
    return l.length() < 1e-12 ? p : sc.c + (p - sc.c) * (sc.r / l.length());
}

// 외형 한 조각 (선 또는 호) 추가
// 한 번 그리기(외형·단면) 동안 이미 넣은 선 — 같은 선이 여러 번 생기면 하나만 (예전엔 단면의 빈 공간 아래 뒤 모서리가
//   세 번 겹쳐 그려져 하나를 지워도 아래에 같은 선이 남았음, 2026-11-30). 그리기 시작에서 비움
QSet<QString> g_outlineKeys;

// 선·호·원의 모양 열쇠 (태그 + 점들을 정렬해 반올림)
QString outlineKey(QGraphicsItem *it, const QString &tag)
{
    const CadItem *ci = dynamic_cast<const CadItem *>(it);
    if (!ci)
        return QString();
    const QPainterPath path = ci->geometryPath();
    QStringList pts;
    for (int k = 0; k < path.elementCount(); ++k) {
        const QPainterPath::Element el = path.elementAt(k);
        pts << QStringLiteral("%1,%2").arg(qRound64(el.x * 1e4)).arg(qRound64(el.y * 1e4));
    }
    if (pts.size() > 64)
        return QString();                               // 해칭 등 큰 모양은 건너뜀
    pts.sort();
    return tag + QLatin1Char('|') + pts.join(QLatin1Char(';'));
}

void addOutlineItem(IAppContext *ctx, MyGraphicsScene *scene, QGraphicsItem *it, const QString &layer, const QString &tag)
{
    if (!it)
        return;
    const QString key = outlineKey(it, tag);
    if (!key.isEmpty()) {
        if (g_outlineKeys.contains(key)) {
            delete it;                                  // 같은 자리 같은 선 — 넣지 않음
            return;
        }
        g_outlineKeys.insert(key);
    }
    if (CadItem *cad = dynamic_cast<CadItem *>(it))
        cad->setLayerName(layer);
    it->setData(MECH_VIEW_ID, tag);                     // 사용자 스케치가 아님 (숨김·공간 찾기 대상에서 빠짐)
    it->setParentItem(scene->getLayerRoot(layer));
    if (it->scene() == scene)
        scene->removeItem(it);
    if (ctx->undoStack())
        ctx->undoStack()->push(new AddEntityCommand(scene, it));
    else
        scene->addItem(it);
}

// 고리 하나를 외형선으로 (숨긴 스케치 원·호의 현 묶음은 원·호로 되살림)
void drawRing(IAppContext *ctx, MyGraphicsScene *scene, QPolygonF g, const QList<SketchCircle> &circles, const QPen &pen,
              const QString &layer, const QString &tag)
{
    const int n = g.size();
    if (n < 3)
        return;
    // 변마다 어느 원의 현인가 (-1 = 직선)
    QList<int> on;
    for (int k = 0; k < n; ++k) {
        int c = -1;
        for (int t = 0; t < circles.size() && c < 0; ++t)
            if (chordOf(g.at(k), g.at((k + 1) % n), circles.at(t)))
                c = t;
        on << c;
    }
    // 고리 전체가 한 원 → 원 하나
    bool whole = on.at(0) >= 0;
    for (int k = 1; k < n && whole; ++k)
        whole = on.at(k) == on.at(0);
    if (whole) {
        const SketchCircle &sc = circles.at(on.at(0));
        addOutlineItem(ctx, scene, ctx->entityFactory()->createCircle(sc.c, sc.r, pen), layer, tag);
        return;
    }
    // 원 위 꼭짓점은 원 위로 정확히 (교점이 현 위에 놓여 생기는 작은 어긋남 제거)
    for (int k = 0; k < n; ++k) {
        const int c = on.at(k) >= 0 ? on.at(k) : on.at((k + n - 1) % n);
        if (c >= 0)
            g[k] = projectOn(g.at(k), circles.at(c));
    }
    // 직선이 시작되는 변에서 출발해 같은 원의 현 묶음은 호 하나로
    int start = 0;
    while (start < n && on.at(start) >= 0 && on.at((start + n - 1) % n) == on.at(start))
        ++start;
    for (int m = 0; m < n;) {
        const int k = (start + m) % n;
        if (on.at(k) < 0) {
            const QLineF seg(g.at(k), g.at((k + 1) % n));
            if (seg.length() > 1e-9)
                addOutlineItem(ctx, scene, ctx->entityFactory()->createLine(seg, pen), layer, tag);
            ++m;
            continue;
        }
        int len = 1;
        while (m + len < n && on.at((start + m + len) % n) == on.at(k))
            ++len;
        const SketchCircle &sc = circles.at(on.at(k));
        const QPointF p0 = g.at(k), p1 = g.at((k + len) % n), pm = g.at((k + (len + 1) / 2) % n);
        // 고리 진행 방향이 원의 반시계면 p0 → p1, 시계면 거꾸로 (호는 반시계로 그림)
        const QPointF u = p0 - sc.c, w = (len > 1 ? pm : (p0 + p1) * 0.5) - sc.c;
        const bool ccw = u.x() * w.y() - u.y() * w.x() > 0.0;
        // 시작각·반시계 회전각 (도)
        const QPointF s0 = (ccw ? p0 : p1) - sc.c, s1 = (ccw ? p1 : p0) - sc.c;
        const double a0 = qRadiansToDegrees(std::atan2(s0.y(), s0.x()));
        double span = qRadiansToDegrees(std::atan2(s1.y(), s1.x())) - a0;
        while (span <= 0.0)
            span += 360.0;
        addOutlineItem(ctx, scene, ctx->entityFactory()->createArc(sc.c, sc.r, a0 < 0.0 ? a0 + 360.0 : a0, span, pen),
                       layer, tag);
        m += len;
    }
}

// 열린 꺾은선 하나를 외형선으로 (drawRing 의 열린 판) — 숨긴 스케치 원·호(폴리라인 R 포함)의 현 묶음은 호로 되살림
//   (단차 모서리처럼 고리의 일부만 그릴 때, 예전에는 현마다 직선이라 R 이 짧은 선 여러 개가 됐음)
void drawChain(IAppContext *ctx, MyGraphicsScene *scene, QPolygonF g, const QList<SketchCircle> &circles, const QPen &pen,
               const QString &layer, const QString &tag)
{
    const int n = g.size();
    if (n < 2)
        return;
    // 변(k → k+1)마다 어느 원의 현인가 (-1 = 직선)
    QList<int> on;
    for (int k = 0; k + 1 < n; ++k) {
        int c = -1;
        for (int t = 0; t < circles.size() && c < 0; ++t)
            if (chordOf(g.at(k), g.at(k + 1), circles.at(t)))
                c = t;
        on << c;
    }
    const int segs = on.size();
    for (int k = 0; k < segs;) {
        if (on.at(k) < 0) {
            const QLineF seg(g.at(k), g.at(k + 1));
            if (seg.length() > 1e-9)
                addOutlineItem(ctx, scene, ctx->entityFactory()->createLine(seg, pen), layer, tag);
            ++k;
            continue;
        }
        // 같은 원의 현이 이어진 묶음 → 호 하나
        int len = 1;
        while (k + len < segs && on.at(k + len) == on.at(k))
            ++len;
        const SketchCircle &sc = circles.at(on.at(k));
        const QPointF p0 = projectOn(g.at(k), sc), p1 = projectOn(g.at(k + len), sc);
        const QPointF pm = len > 1 ? g.at(k + (len + 1) / 2) : (g.at(k) + g.at(k + 1)) * 0.5;
        // 진행 방향이 원의 반시계면 p0 → p1, 시계면 거꾸로 (호는 반시계로 그림)
        const QPointF u = p0 - sc.c, w = pm - sc.c;
        const bool ccw = u.x() * w.y() - u.y() * w.x() > 0.0;
        const QPointF s0 = (ccw ? p0 : p1) - sc.c, s1 = (ccw ? p1 : p0) - sc.c;
        const double a0 = qRadiansToDegrees(std::atan2(s0.y(), s0.x()));
        double span = qRadiansToDegrees(std::atan2(s1.y(), s1.x())) - a0;
        while (span <= 0.0)
            span += 360.0;
        addOutlineItem(ctx, scene, ctx->entityFactory()->createArc(sc.c, sc.r, a0 < 0.0 ? a0 + 360.0 : a0, span, pen),
                       layer, tag);
        k += len;
    }
}

// 경로 → 고리들 (닫는 중복점·겹친 점·일직선 중간점 제거 — 합집합 계산이 변 위에 남기는 점)
QList<QPolygonF> pathRings(const QPainterPath &path, double tol)
{
    QList<QPolygonF> out;
    const QList<QPolygonF> polys = path.simplified().toSubpathPolygons();
    for (int i = 0; i < polys.size(); ++i) {
        QPolygonF g;
        for (int k = 0; k < polys.at(i).size(); ++k)
            if (g.isEmpty() || QLineF(g.last(), polys.at(i).at(k)).length() > tol)
                g << polys.at(i).at(k);
        while (g.size() > 1 && QLineF(g.first(), g.last()).length() <= tol)
            g.removeLast();
        bool changed = true;
        while (changed && g.size() > 3) {
            changed = false;
            for (int k = 0; k < g.size(); ++k) {
                const QPointF a = g.at((k + g.size() - 1) % g.size()), b = g.at(k), c = g.at((k + 1) % g.size());
                const QPointF d1 = b - a, d2 = c - b;
                const double l1 = std::hypot(d1.x(), d1.y()), l2 = std::hypot(d2.x(), d2.y());
                if (l1 < 1e-12 || l2 < 1e-12)
                    continue;
                const double cr = (d1.x() * d2.y() - d1.y() * d2.x()) / (l1 * l2);
                const double dt = (d1.x() * d2.x() + d1.y() * d2.y()) / (l1 * l2);
                if (std::fabs(cr) < 1e-6 && dt > 0.0) {         // 일직선으로 이어지는 중간점
                    g.remove(k);
                    changed = true;
                    break;
                }
            }
        }
        if (g.size() >= 3)
            out << g;
    }
    return out;
}

// 점이 고리들의 변 위인가
bool onRings(const QList<QPolygonF> &rings, const QPointF &p, double tol)
{
    for (int r = 0; r < rings.size(); ++r) {
        const QPolygonF &g = rings.at(r);
        for (int k = 0; k < g.size(); ++k) {
            const QPointF a = g.at(k), d = g.at((k + 1) % g.size()) - a;
            const double l2 = d.x() * d.x() + d.y() * d.y();
            const double t = l2 < 1e-24 ? 0.0 : qBound(0.0, ((p - a).x() * d.x() + (p - a).y() * d.y()) / l2, 1.0);
            if (QLineF(p, a + d * t).length() <= tol)
                return true;
        }
    }
    return false;
}

// 단차·포켓 선: rings 의 변 중 region 안쪽(onBoundary 면 region 경계 위 포함)이고 결과 외형(outer) 위가 아닌 부분만
//   고리 전체가 남으면 drawRing 으로 (원·호 되살림), 아니면 남는 조각만 선으로
void drawInnerEdges(IAppContext *ctx, MyGraphicsScene *scene, const QList<QPolygonF> &rings, const QPainterPath &region,
                    const QList<QPolygonF> &regionRings, bool onBoundary, const QList<QPolygonF> &outer,
                    const QList<SketchCircle> &circles, const QPen &pen, const QString &layer, const QString &tag,
                    double tol, bool outside = false)
{
    for (int r = 0; r < rings.size(); ++r) {
        const QPolygonF &g = rings.at(r);
        const int n = g.size();
        QList<QLineF> keep;
        bool all = true;
        for (int k = 0; k < n; ++k) {
            const QPointF p = g.at(k), q = g.at((k + 1) % n);
            const QPointF d = q - p;
            // region 경계와 만나는 곳에서 변을 나눔
            QList<double> ts{0.0, 1.0};
            for (int rr = 0; rr < regionRings.size(); ++rr) {
                const QPolygonF &h = regionRings.at(rr);
                for (int j = 0; j < h.size(); ++j) {
                    const QPointF a = h.at(j), e = h.at((j + 1) % h.size()) - a;
                    const double den = d.x() * e.y() - d.y() * e.x();
                    if (std::fabs(den) < 1e-12)
                        continue;                       // 평행 (겹치는 변은 조각 가운데 점 판정으로 처리)
                    const QPointF w = a - p;
                    const double t = (w.x() * e.y() - w.y() * e.x()) / den;
                    const double s = (w.x() * d.y() - w.y() * d.x()) / den;
                    if (t > 1e-9 && t < 1.0 - 1e-9 && s >= -1e-9 && s <= 1.0 + 1e-9)
                        ts << t;
                }
            }
            std::sort(ts.begin(), ts.end());
            QPointF runStart;
            bool inRun = false;
            for (int i = 0; i + 1 < ts.size(); ++i) {
                if (ts.at(i + 1) - ts.at(i) < 1e-9)
                    continue;
                const QPointF a = p + d * ts.at(i), b = p + d * ts.at(i + 1), m = (a + b) * 0.5;
                const bool onB = onRings(regionRings, m, tol);
                // outside = region(이미 그린 앞쪽 모양) 밖이고 그 경계 위도 아닌 부분만 (단면도의 뒤쪽 판 모서리)
                const bool ok = outside ? (!onB && !region.contains(m))
                                        : ((onB ? onBoundary : region.contains(m)) && !onRings(outer, m, tol));
                if (!ok)
                    all = false;
                if (ok && !inRun) {
                    runStart = a;
                    inRun = true;
                } else if (!ok && inRun) {
                    keep << QLineF(runStart, a);
                    inRun = false;
                }
                if (ok && i + 2 == ts.size())
                    keep << QLineF(runStart, b);
            }
        }
        if (all) {
            drawRing(ctx, scene, g, circles, pen, layer, tag);
            continue;
        }
        // 남길 조각들을 끝점이 이어지는 꺾은선으로 묶어 그린다 (현 묶음은 호로 되살림)
        QList<QPolygonF> chains;
        for (int i = 0; i < keep.size(); ++i) {
            const QLineF &ln = keep.at(i);
            if (ln.length() <= tol)
                continue;
            if (!chains.isEmpty() && QLineF(chains.last().last(), ln.p1()).length() <= tol)
                chains.last() << ln.p2();
            else
                chains << QPolygonF{ln.p1(), ln.p2()};
        }
        // 고리를 한 바퀴 돌아 마지막 묶음 끝이 첫 묶음 시작과 이어지면 하나로
        if (chains.size() > 1 && QLineF(chains.last().last(), chains.first().first()).length() <= tol) {
            QPolygonF joined = chains.last();
            for (int k = 1; k < chains.first().size(); ++k)
                joined << chains.first().at(k);
            chains.removeLast();
            chains[0] = joined;
        }
        for (int i = 0; i < chains.size(); ++i)
            drawChain(ctx, scene, chains.at(i), circles, pen, layer, tag);
    }
}

// 원·호를 되살릴 스케치 원 모으기 (씬 좌표, box 와 겹치는 것)
//   concealedOnly = 숨긴 스케치 선만 (결과 외형선). false 면 보이는 사용자 선도 (스케치를 켠 채 만든 단면도)
// 판 A 에 정면도에서 넣은 모서리 R(FILLET) 의 원 — 외형 꺾은선을 호로 되살리는 데 씀 (스케치에는 없는 원)
QList<SketchCircle> frontFilletCircles(MyGraphicsScene *scene, const QString &a)
{
    QList<SketchCircle> out;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QMap<QString, QVariant> &p = it.value().props;
        if (it.value().type != QLatin1String("MechExtrude") || !p.value(QStringLiteral("FilletFront")).toBool() ||
            p.value(QStringLiteral("Host")).toString() != a)
            continue;
        ExtrudeInfo fi;
        if (!ExtrudeFeature::resolve(scene, it.key(), fi) || !fi.edgeFillet || fi.filletR <= 1e-9)
            continue;
        SketchCircle sc;
        sc.c = QPointF(fi.filletS + fi.filletDs * fi.filletR, fi.filletZ + fi.filletDz * fi.filletR);
        sc.r = fi.filletR;
        out << sc;
    }
    // 앞뒤(Z 방향) 구멍 원 — 단면에서 뺀 구멍 자리 테두리도 원으로 (부품 합치기로 합친 배치의 구멍 등, 2026-12-03)
    const QList<PlateHole> holes = PlateView::holes(scene, a);
    for (int i = 0; i < holes.size(); ++i) {
        const PlateHole &h = holes.at(i);
        if (std::fabs(h.dir.z()) <= 0.5)
            continue;
        SketchCircle sc;
        sc.c = QPointF(h.entry.x(), h.entry.y());
        sc.r = h.hole.diameter * 0.5;
        out << sc;
        if (h.hole.hasCounterbore && h.hole.cbDiameter > h.hole.diameter) {
            sc.r = h.hole.cbDiameter * 0.5;
            out << sc;
        }
    }
    return out;
}

QList<SketchCircle> sketchCircles(MyGraphicsScene *scene, const QRectF &box, bool concealedOnly)
{
    QList<SketchCircle> circles;
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        const CadItem *ci = dynamic_cast<const CadItem *>(items.at(i));
        if (!ci || !ci->getEntityData())
            continue;
        if (concealedOnly ? !items.at(i)->data(MECH_CONCEALED_HOLE).toBool()
                          : (!items.at(i)->data(MECH_CONCEALED_HOLE).toBool() &&
                             !items.at(i)->data(MECH_VIEW_ID).toString().isEmpty()))
            continue;                                   // 투상도·외형선 등 만들어진 선은 빼고 사용자 스케치만
        const MyEntity *en = ci->getEntityData();
        SketchCircle sc;
        if (en->type() == EntityType::Circle) {
            const MyCircle *mc = static_cast<const MyCircle *>(en);
            sc.c = ci->sceneTransform().map(QPointF(mc->center.x, mc->center.y));
            sc.r = mc->radius;
        } else if (en->type() == EntityType::Arc) {
            const MyArc *ma = static_cast<const MyArc *>(en);
            sc.c = ci->sceneTransform().map(QPointF(ma->center.x, ma->center.y));
            sc.r = ma->radius;
        } else if (en->type() == EntityType::Polyline) {
            // 폴리라인의 bulge 호(사각형 도구의 R 모서리 등)도 호로 되살린다
            //   (예전에는 원·호 객체만 봐서 R 이 짧은 직선 수십 개로 다시 그려졌음)
            const MyPolyline *mp = static_cast<const MyPolyline *>(en);
            const size_t ns = mp->segmentCount();
            for (size_t s = 0; s < ns; ++s) {
                MyVector ac;
                double ar = 0.0, a0 = 0.0, sw = 0.0;
                if (!MyPolyline::bulgeArc(mp->vertices[s], mp->vertices[(s + 1) % mp->vertices.size()],
                                          mp->segmentBulge(s), ac, ar, a0, sw))
                    continue;
                SketchCircle pc;
                pc.c = ci->sceneTransform().map(QPointF(ac.x, ac.y));
                pc.r = ar;
                if (pc.r > 1e-9 && box.intersects(QRectF(pc.c.x() - pc.r, pc.c.y() - pc.r, 2.0 * pc.r, 2.0 * pc.r)))
                    circles << pc;
            }
            continue;
        } else {
            continue;
        }
        if (sc.r > 1e-9 && box.intersects(QRectF(sc.c.x() - sc.r, sc.c.y() - sc.r, 2.0 * sc.r, 2.0 * sc.r)))
            circles << sc;
    }
    return circles;
}

// 외형선 레이어 = 부품 A 의 스케치 선 레이어 → 숨긴 스케치 선의 레이어 → 현재 레이어 순
//   (사용자 보고 2026-12-01: 합치기 뒤 외형선이 원래 레이어가 아닌 현재 레이어(default)로 바뀌던 문제)
//   먼저 A 가 쓰는 스케치 선을 직접 찾아 그 레이어를 쓴다 — 상자 안 숨김 표시 검사로는 놓치는 경우가 있었음
QString outlineLayer(IAppContext *ctx, MyGraphicsScene *scene, const QString &a, const QRectF &box)
{
    QString layer;
    const QSet<QGraphicsItem *> sketch = ExtrudeFeature::sketchItemsOf(scene, a);
    for (QSet<QGraphicsItem *>::const_iterator s = sketch.constBegin(); s != sketch.constEnd() && layer.isEmpty(); ++s) {
        const CadItem *ci = dynamic_cast<const CadItem *>(*s);
        if (ci)
            layer = ci->layerName();
    }
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size() && layer.isEmpty(); ++i) {
        const CadItem *ci = dynamic_cast<const CadItem *>(items.at(i));
        if (ci && items.at(i)->data(MECH_CONCEALED_HOLE).toBool() && box.contains(ci->sceneBoundingRect()))
            layer = ci->layerName();
    }
    if (layer.isEmpty() && ctx->layerManager())
        if (Layer *cl = ctx->layerManager()->getCurrentLayer())
            layer = cl->name();
    return layer;
}

// 단면 해칭 (사용자 결정 2026-11-28 "추천대로": 단면도 관례) — 해칭 도구 레이어(없으면 layer), ANSI31
void addSectionHatch(IAppContext *ctx, MyGraphicsScene *scene, const QList<QPolygonF> &rings, const QString &layer,
                     const QString &tag)
{
    QString hatchLayer = ToolDefaults("Hatch", scene).getString(QStringLiteral("Layer"), QString());
    if (hatchLayer.isEmpty() || !ctx->layerManager() || !ctx->layerManager()->getLayer(hatchLayer))
        hatchLayer = layer;
    QPainterPath hp;
    hp.setFillRule(Qt::OddEvenFill);
    for (int r = 0; r < rings.size(); ++r) {
        hp.addPolygon(rings.at(r));
        hp.closeSubpath();
    }
    if (!hp.isEmpty())
        addOutlineItem(ctx, scene,
                       ctx->entityFactory()->createHatch(hp, QStringLiteral("ANSI31"), 1.0, 0.0,
                                                         AbstractTool::layerPenFor(ctx, hatchLayer)),
                       hatchLayer, tag);
}

// 절단면 Z = z 에 걸린 구멍 자리 (부품 배치 구멍·구멍 단면 도구 구멍 — 축이 Z = 0 평면 위, 방향이 도면 안)
//   반지름 r 구멍을 Z = z 에서 자르면 폭 2·√(r² − z²) 띠. any = Z = 0 평면 구멍이 하나라도 있나 (z 와 상관없이)
QPainterPath holeCuts(MyGraphicsScene *scene, const QString &a, double z, double tol, bool *any)
{
    QPainterPath out;
    const double zTol = 1e-3;
    const QList<PlateHole> holes = PlateView::holes(scene, a);
    for (int i = 0; i < holes.size(); ++i) {
        const PlateHole &h = holes.at(i);
        // 앞면·뒷면에서 Z 방향으로 파고든 구멍 (2026-12-03): 절단 깊이 z 가 구멍 깊이 범위 안이면 원 자리를 뺌
        //   (카운터보어는 입구에서 cbDepth 까지 cbDiameter). 예전엔 도면 안 방향 구멍만 빼서 해칭이 구멍을 덮었음
        if (std::fabs(h.dir.z()) > 0.5) {
            const double len = h.hole.throughHole ? h.thickness : std::min(h.hole.depth, h.thickness);
            const double sgn = h.dir.z() > 0.0 ? 1.0 : -1.0;
            const double dIn = (z - h.entry.z()) * sgn;  // 입구에서 절단면까지 깊이
            double r = 0.0;
            if (dIn > -zTol && dIn < len + zTol)
                r = h.hole.diameter * 0.5;
            if (h.hole.hasCounterbore && h.hole.cbDiameter > h.hole.diameter && dIn > -zTol &&
                dIn < std::min(h.hole.cbDepth, len) + zTol)
                r = h.hole.cbDiameter * 0.5;
            if (r > 1e-9) {
                QPainterPath c;
                c.addEllipse(QPointF(h.entry.x(), h.entry.y()), r, r);
                out = out.isEmpty() ? c : out.united(c);
            }
            continue;
        }
        if (std::fabs(h.dir.z()) > 1e-6 || h.thickness <= 1e-9)
            continue;
        // 축선이 Z 0 평면 위인 구멍만 "조립 단면" 판정에 씀 (배치 깊이를 바꾼 구멍은 축선이 다른 깊이, 2026-12-03)
        if (any && std::fabs(h.entry.z()) <= zTol)
            *any = true;
        // 절단면이 구멍 축을 지남 → 회전체 정면 단면과 같은 구멍 영역 (탭은 드릴 지름까지, 막힌 끝은 드릴 끝 모양)
        //   (사용자 요청 2026-12-02: 판 측면도 탭 구멍을 회전체 구멍 처리와 같게)
        if (std::fabs(h.entry.z() - z) <= zTol) {
            HoleFeature tmp;
            tmp.hole = h.hole;
            // 입구 면 밖으로 over 만큼 물러서 시작하고 두께도 양쪽 over 만큼 늘림 — 면과 딱 맞으면 두께 0 조각이 남아
            //   구멍 입구·관통 끝을 가로지르는 선이 생겼음 (사용자 보고 2026-12-02). 막힌 구멍 끝은 over(≈0.001) 만큼만 얕아짐
            const double over = std::max(tol, 1e-3);
            const QPointF d0(h.dir.x(), h.dir.y());
            const QPainterPath fa = tmp.frontArea(QPointF(h.entry.x(), h.entry.y()) - d0 * over, d0,
                                                  h.thickness + 2.0 * over);
            if (!fa.isEmpty()) {
                out = out.isEmpty() ? fa : out.united(fa);
                continue;
            }
        }
        const QPointF e(h.entry.x(), h.entry.y()), d(h.dir.x(), h.dir.y()), w(-h.dir.y(), h.dir.x());
        // 구멍 길이 방향으로 아주 조금 더 내밀어 벽 면과 딱 맞는 자리에 얇은 조각이 남지 않게
        const double over = std::max(tol, 1e-3);
        // 관통 = 벽 두께, 막힘 = 구멍 깊이 (조립 3단계: 축 없이 베어링 자리만 있는 막힌 구멍)
        const double len = h.hole.throughHole ? h.thickness : std::min(h.hole.depth, h.thickness);
        // 구멍 본체 + 카운터보어(베어링 자리 계단: 입구에서 cbDepth 까지 cbDiameter)
        for (int part = 0; part < 2; ++part) {
            double r = h.hole.diameter * 0.5, l1 = len;
            if (part == 1) {
                if (!h.hole.hasCounterbore || h.hole.cbDiameter <= h.hole.diameter || h.hole.cbDepth <= 0.0)
                    break;
                r = h.hole.cbDiameter * 0.5;
                l1 = std::min(h.hole.cbDepth, len);
            }
            const double dzc = z - h.entry.z();          // 절단면과 구멍 축선의 깊이 차 (축선이 Z 0 이 아닐 수 있음)
            if (std::fabs(dzc) >= r - 1e-9)
                continue;                               // 이 깊이의 절단면은 구멍에 안 걸림
            const double hw = std::sqrt(r * r - dzc * dzc);
            // 막힌 끝·계단 끝은 정확히 (내밀면 재료를 더 파 보임)
            const double endOver = (part == 0 && h.hole.throughHole) ? over : 0.0;
            QPolygonF slot;
            slot << e - d * over + w * hw << e + d * (l1 + endOver) + w * hw << e + d * (l1 + endOver) - w * hw
                 << e - d * over - w * hw;
            QPainterPath sp;
            sp.addPolygon(slot);
            sp.closeSubpath();
            out = out.isEmpty() ? sp : out.united(sp);
        }
    }
    return out;
}

// 합친 부품의 판들 (정면 모양 + Z 범위). A(같은 Z 로 이미 계산해 넣은 B 포함) + Z 가 다른 합침·빼기
struct Slab {
    QPainterPath path;
    double z0 = 0.0;
    double z1 = 0.0;
    bool cutter = false;
    QString revolve;        // 부품 합치기로 합친 회전체 배치 (2026-12-03) — path = 정면 윤곽, 깊이 z 단면은 그때 계산
};

// 판 돌기(측면도·보조 투상도에서 붙인 돌출·파내기)를 깊이 Z 띠마다 정면 단면 조각으로 (2026-12-03)
//   돌기 점 = a0 + n·t + u·s (n = 법선 각 angleDeg, u = n 반시계 90°), 깊이 = 고리의 y, t = x0 ~ x1.
//   깊이 z 에서 단면 고리 (s, Z) 를 가로로 자른 s 구간마다 도면 사각 (t × s). 꼭짓점 깊이 사이를 띠로 나누고
//   비스듬한 변이 있으면 띠를 잘게 (계단 오차를 줄임)
void bossSlabs(const ExtrudeInfo &b, QList<Slab> &out)
{
    const double ang = qDegreesToRadians(b.angleDeg);
    const QPointF n(std::cos(ang), std::sin(ang)), u(-std::sin(ang), std::cos(ang));
    QList<double> zs;
    bool slanted = false;
    for (int r = 0; r < b.rings.size(); ++r) {
        const QPolygonF &g = b.rings.at(r);
        for (int k = 0; k < g.size(); ++k) {
            zs << g.at(k).y();
            const QPointF p = g.at(k), q = g.at((k + 1) % g.size());
            if (std::fabs(p.x() - q.x()) > 1e-9 && std::fabs(p.y() - q.y()) > 1e-9)
                slanted = true;
        }
    }
    std::sort(zs.begin(), zs.end());
    const int sub = slanted ? 6 : 1;
    for (int i = 0; i + 1 < zs.size(); ++i) {
        if (zs.at(i + 1) - zs.at(i) < 1e-6)
            continue;
        for (int j = 0; j < sub; ++j) {
            const double za = zs.at(i) + (zs.at(i + 1) - zs.at(i)) * j / sub;
            const double zb = zs.at(i) + (zs.at(i + 1) - zs.at(i)) * (j + 1) / sub;
            const double zm = 0.5 * (za + zb);
            // 가로선 Z = zm 과 고리 변의 교점 s (짝-홀: 섬 고리도 같이)
            QList<double> ss;
            for (int r = 0; r < b.rings.size(); ++r) {
                const QPolygonF &g = b.rings.at(r);
                for (int k = 0; k < g.size(); ++k) {
                    const QPointF p = g.at(k), q = g.at((k + 1) % g.size());
                    if ((p.y() > zm) == (q.y() > zm))
                        continue;
                    ss << p.x() + (zm - p.y()) * (q.x() - p.x()) / (q.y() - p.y());
                }
            }
            std::sort(ss.begin(), ss.end());
            QPainterPath path;
            for (int k = 0; k + 1 < ss.size(); k += 2) {
                if (ss.at(k + 1) - ss.at(k) < 1e-9)
                    continue;
                QPolygonF poly;
                poly << b.a0 + n * b.x0 + u * ss.at(k) << b.a0 + n * b.x1 + u * ss.at(k) << b.a0 + n * b.x1 + u * ss.at(k + 1)
                     << b.a0 + n * b.x0 + u * ss.at(k + 1);
                QPainterPath pp;
                pp.addPolygon(poly);
                pp.closeSubpath();
                path = path.isEmpty() ? pp : path.united(pp);
            }
            if (path.isEmpty())
                continue;
            Slab s;
            s.path = path;
            s.z0 = za;
            s.z1 = zb;
            s.cutter = b.cut;
            out << s;
        }
    }
}

bool partSlabs(MyGraphicsScene *scene, const QString &a, QList<Slab> &out, QRectF &all)
{
    ExtrudeInfo ei;
    if (!scene || !ExtrudeFeature::resolve(scene, a, ei) || ei.rings.isEmpty())
        return false;
    Slab s;
    s.path = ExtrudeFeature::ringsPath(ei.rings);
    s.z0 = ei.x0;
    s.z1 = ei.x1;
    out << s;
    all = s.path.boundingRect();
    const QMap<QString, SymbolInfo> &recs = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = recs.constBegin(); it != recs.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechExtrude") ||
            it.value().props.value(QStringLiteral("BoolInto")).toString() != a)
            continue;
        ExtrudeInfo bi;
        if (!ExtrudeFeature::resolve(scene, it.key(), bi) || bi.rings.isEmpty() ||
            (bi.boolRole != ExtrudeInfo::BoolMerged && bi.boolRole != ExtrudeInfo::BoolCutter))
            continue;
        Slab b;
        b.path = ExtrudeFeature::ringsPath(bi.rings);
        b.z0 = bi.x0;
        b.z1 = bi.x1;
        b.cutter = bi.boolRole == ExtrudeInfo::BoolCutter;
        out << b;
        all = all.united(b.path.boundingRect());
    }
    // 정면도(단면 외형)에서 FILLET 으로 넣은 모서리 R 조각: 안쪽 = 붙임, 바깥 = 빼기 (앞뒤 Z 범위만큼)
    for (QMap<QString, SymbolInfo>::const_iterator it = recs.constBegin(); it != recs.constEnd(); ++it) {
        const QMap<QString, QVariant> &p = it.value().props;
        if (it.value().type != QLatin1String("MechExtrude") || !p.value(QStringLiteral("FilletFront")).toBool() ||
            p.value(QStringLiteral("Host")).toString() != a)
            continue;
        ExtrudeInfo fi;
        if (!ExtrudeFeature::resolve(scene, it.key(), fi) || fi.rings.isEmpty())
            continue;
        Slab f;
        f.path = ExtrudeFeature::ringsPath(fi.rings);
        f.z0 = fi.x0;
        f.z1 = fi.x1;
        f.cutter = fi.cut;
        out << f;
    }
    // 이 부품을 지나가는 판 부품 배치 (조립, 2026-12-03) — 빼기 판처럼 단면에서 그 자리를 뺌
    const QList<ExtrudeInfo> pcs = PartPlacement::prismMembers(scene, a);
    for (int i = 0; i < pcs.size(); ++i) {
        Slab c;
        c.path = ExtrudeFeature::ringsPath(pcs.at(i).rings);
        c.z0 = pcs.at(i).x0;
        c.z1 = pcs.at(i).x1;
        c.cutter = pcs.at(i).boolRole == ExtrudeInfo::BoolCutter;   // 합친 배치는 재료
        out << c;
    }
    // 부품 합치기로 합친 회전체 배치 (원기둥·축 등, 2026-12-03) — 재료. 깊이 범위 = 축선 ± 최대 반지름
    const QList<ExtrudeInfo> rms = PartPlacement::revolveMembers(scene, a);
    for (int i = 0; i < rms.size(); ++i) {
        Slab r;
        r.path = ExtrudeFeature::ringsPath(rms.at(i).rings);
        r.z0 = rms.at(i).x0;
        r.z1 = rms.at(i).x1;
        r.revolve = rms.at(i).uuid;
        out << r;
        all = all.united(r.path.boundingRect());
    }
    // 측면도·보조 투상도에서 붙인 판 돌기(합치기)·파내기와 판 정면 파내기 (2026-12-03, 사용자 보고:
    //   측면도에서 돌출한 돌기가 같은 부품인데 정면 단면 A-A 에 해칭되지 않음). 합치기를 끈 돌기는 다른 부품이라 뺌.
    //   모서리 R 조각은 위에서 따로 (정면 R) / 측면 R 은 단면 모양을 거의 바꾸지 않아 넣지 않음
    {
        const QStringList group = groupMembers(scene, a);
        for (QMap<QString, SymbolInfo>::const_iterator it = recs.constBegin(); it != recs.constEnd(); ++it) {
            const QMap<QString, QVariant> &bp = it.value().props;
            if (it.value().type != QLatin1String("MechExtrude") ||
                !(bp.value(QStringLiteral("PlateBoss")).toBool() || bp.value(QStringLiteral("PlateFront")).toBool()) ||
                !group.contains(bp.value(QStringLiteral("Host")).toString()))
                continue;
            ExtrudeInfo bi;
            if (!ExtrudeFeature::resolve(scene, it.key(), bi) || bi.rings.isEmpty() || bi.edgeFillet || bi.filletPath ||
                bi.filletFront)
                continue;
            if (bi.plateFront) {                        // 정면 파내기: 도면 (X, Y) × Z
                Slab s;
                s.path = ExtrudeFeature::ringsPath(bi.rings);
                s.z0 = bi.x0;
                s.z1 = bi.x1;
                s.cutter = bi.cut;
                out << s;
                all = all.united(s.path.boundingRect());
                continue;
            }
            if (!bi.merge && !bi.cut)
                continue;                               // 합치기를 끈 돌기 = 다른 부품
            const int before = out.size();
            bossSlabs(bi, out);
            for (int k = before; k < out.size(); ++k)
                all = all.united(out.at(k).path.boundingRect());
        }
    }
    return true;
}

// Z = z 절단면의 재료 (z 를 사이에 둔 판의 합 − z 를 사이에 둔 빼기 − 구멍 자리)
QPainterPath cutMaterial(MyGraphicsScene *scene, const QString &a, const QList<Slab> &slabs, double z, double tol)
{
    const double zTol = 1e-3;
    QPainterPath m;
    for (int i = 0; i < slabs.size(); ++i) {
        const Slab &s = slabs.at(i);
        if (s.cutter || !(s.z0 < z - zTol && s.z1 > z + zTol))
            continue;
        // 회전체: 이 깊이에서 자른 모양 (축선에서 멀수록 가늚)
        const QPainterPath sp = s.revolve.isEmpty() ? s.path : PartPlacement::revolveSliceAt(scene, s.revolve, z);
        if (sp.isEmpty())
            continue;
        m = m.isEmpty() ? sp : m.united(sp);
    }
    if (m.isEmpty())
        return m;
    for (int i = 0; i < slabs.size(); ++i) {
        const Slab &s = slabs.at(i);
        if (s.cutter && s.z0 < z - zTol && s.z1 > z + zTol)
            m = m.subtracted(s.path);
    }
    const QPainterPath h = holeCuts(scene, a, z, tol, nullptr);
    if (!h.isEmpty())
        m = m.subtracted(h);
    return m;
}
} // namespace

bool BoolMenu::frontSectionDepth(MyGraphicsScene *scene, const QString &a, double &zMid)
{
    PartPlacement::CacheScope cache(scene);     // 판·돌기 모양(resolve)·구멍을 한 번만 계산 (속도, 2026-12-03)
    QList<Slab> slabs;
    QRectF all;
    if (!partSlabs(scene, a, slabs, all))
        return false;
    double lo = 0.0, hi = 0.0;
    bool any = false;
    for (int i = 0; i < slabs.size(); ++i) {
        if (slabs.at(i).cutter)
            continue;
        lo = any ? std::min(lo, slabs.at(i).z0) : slabs.at(i).z0;
        hi = any ? std::max(hi, slabs.at(i).z1) : slabs.at(i).z1;
        any = true;
    }
    if (!any)
        return false;
    zMid = 0.5 * (lo + hi);
    return true;
}

bool BoolMenu::cutRegion(MyGraphicsScene *scene, const QString &a, double z, QPainterPath &region, double *zLo,
                         double *zHi)
{
    PartPlacement::CacheScope cache(scene);     // 판·돌기 모양(resolve)·구멍을 한 번만 계산 (속도, 2026-12-03)
    QList<Slab> slabs;
    QRectF all;
    if (!partSlabs(scene, a, slabs, all))
        return false;
    double lo = slabs.first().z0, hi = slabs.first().z1;
    for (int i = 0; i < slabs.size(); ++i)
        if (!slabs.at(i).cutter) {
            lo = std::min(lo, slabs.at(i).z0);
            hi = std::max(hi, slabs.at(i).z1);
        }
    if (zLo)
        *zLo = lo;
    if (zHi)
        *zHi = hi;
    const double tol = std::max(1e-3, 1e-5 * std::max(all.width(), all.height()));
    region = cutMaterial(scene, a, slabs, z, tol);
    return !region.isEmpty();
}

bool BoolMenu::drawCut(IAppContext *ctx, MyGraphicsScene *scene, const QString &a, double z, const QPointF &offset,
                       const QString &tag)
{
    g_outlineKeys.clear();                              // 같은 선 거르기 — 이번 그리기부터
    if (!ctx || !scene || !ctx->entityFactory())
        return false;
    PartPlacement::CacheScope cache(scene);     // 판·돌기 모양(resolve)·구멍을 한 번만 계산 (속도, 2026-12-03)
    QList<Slab> slabs;
    QRectF all;
    if (!partSlabs(scene, a, slabs, all))
        return false;
    const double tol = std::max(1e-3, 1e-5 * std::max(all.width(), all.height()));
    const double zTol = 1e-3;
    const QTransform tr = QTransform::fromTranslate(offset.x(), offset.y());
    const QRectF box = all.adjusted(-1.0, -1.0, 1.0, 1.0);
    const QString layer = outlineLayer(ctx, scene, a, box);
    const QPen pen = AbstractTool::layerPenFor(ctx, layer);
    // 원·호 되살리기: 스케치 원을 단면도 자리로 옮겨서
    QList<SketchCircle> circles = sketchCircles(scene, box, false);
    circles << frontFilletCircles(scene, a);            // 정면 모서리 R 도 호로 (짧은 직선 여러 개 대신)
    for (int i = 0; i < circles.size(); ++i)
        circles[i].c += offset;

    // ① 잘린 면 = 외형 + 해칭 (가장 앞)
    QPainterPath shown;                                 // 지금까지 그린(앞쪽) 모양 — 뒤 판 모서리를 가림
    QList<QPolygonF> shownRings;
    bool drew = false;
    const QPainterPath cut = cutMaterial(scene, a, slabs, z, tol);
    if (!cut.isEmpty()) {
        shown = tr.map(cut);
        shownRings = pathRings(shown, tol);
        // 절단면 위에 축이 놓인 판 구멍(측면도·평면도에 놓은 구멍R·구멍P) → 회전체 정면 단면과 같은 구멍 단면선
        //   (드릴 실선·드릴 끝·탭 나사산 가는 선·카운터보어·중심선, 레이어 = 구멍 설정). 외형선보다 먼저 그려
        //   같은 자리 선은 구멍 레이어로 남는다 (사용자 요청 2026-12-02)
        {
            const QList<PlateHole> phs = PlateView::holes(scene, a);
            for (int i = 0; i < phs.size(); ++i) {
                const PlateHole &h = phs.at(i);
                if (h.fromSection || std::fabs(h.entry.z() - z) > zTol || std::fabs(h.dir.z()) > 1e-6 ||
                    h.thickness <= 1e-9)
                    continue;
                const QPointF top = tr.map(QPointF(h.entry.x(), h.entry.y()));
                const QList<HoleSectionLine> lines =
                    HoleSectionGenerator::buildLines(h.hole, top, h.thickness, QPointF(h.dir.x(), h.dir.y()));
                for (int k = 0; k < lines.size(); ++k) {
                    const QString hl = HoleSync::layerForSectionRole(h.hole, lines.at(k).role, layer);
                    addOutlineItem(ctx, scene, ctx->entityFactory()->createLine(lines.at(k).line,
                                                                               AbstractTool::layerPenFor(ctx, hl)),
                                   hl, tag);
                }
                // 막힌 구멍의 입구: 벽 면 외형선을 구멍 입구에서도 이어 닫는다 (회전체 단면처럼 — 사용자 요청 2026-12-02)
                //   입구 폭 = 단면에서 빠진 폭 (드릴 · 카운터보어 · 카운터싱크 중 가장 큰 것). 관통 구멍은 열어 둠
                if (!h.hole.throughHole) {
                    double rm = h.hole.diameter * 0.5;
                    if (h.hole.hasCounterbore)
                        rm = std::max(rm, h.hole.cbDiameter * 0.5);
                    if (h.hole.hasCountersink)
                        rm = std::max(rm, h.hole.csDiameter * 0.5);
                    const QPointF w(-h.dir.y(), h.dir.x());
                    if (rm > 1e-9)
                        addOutlineItem(ctx, scene,
                                       ctx->entityFactory()->createLine(QLineF(top + w * rm, top - w * rm), pen),
                                       layer, tag);
                }
            }
        }
        for (int r = 0; r < shownRings.size(); ++r)
            drawRing(ctx, scene, shownRings.at(r), circles, pen, layer, tag);
        addSectionHatch(ctx, scene, shownRings, layer, tag);
        drew = !shownRings.isEmpty();
    }
    // ② 절단면 뒤(−Z 쪽)에 있는 판: 앞면(윗면 Z) 높이가 큰 것부터 — 앞쪽 모양에 가리지 않은 모서리만 실선
    //   (보는 쪽 = +Z 에서 −Z 로. 절단면보다 앞에만 있는 판은 잘려 나가 안 보임)
    QList<double> tops;
    for (int i = 0; i < slabs.size(); ++i) {
        const Slab &s = slabs.at(i);
        if (s.cutter || s.z0 >= z - zTol || s.z1 > z + zTol)
            continue;                                   // 빼기 · 절단면 앞에만 있음 · 잘린 판(①)
        bool dup = false;
        for (int t = 0; t < tops.size() && !dup; ++t)
            dup = std::fabs(tops.at(t) - s.z1) <= zTol;
        if (!dup)
            tops << s.z1;
    }
    std::sort(tops.begin(), tops.end(), std::greater<double>());
    for (int t = 0; t < tops.size(); ++t) {
        QPainterPath level;
        for (int i = 0; i < slabs.size(); ++i) {
            const Slab &s = slabs.at(i);
            if (!s.cutter && s.z0 < z - zTol && s.z1 <= z + zTol && std::fabs(s.z1 - tops.at(t)) <= zTol)
                level = level.isEmpty() ? s.path : level.united(s.path);
        }
        // 이 높이의 앞면에 입구가 열린 빼기 (포켓·관통) — 그 윤곽도 보이는 모서리
        for (int i = 0; i < slabs.size(); ++i) {
            const Slab &s = slabs.at(i);
            if (s.cutter && s.z0 < tops.at(t) - zTol && s.z1 >= tops.at(t) - zTol)
                level = level.subtracted(s.path);
        }
        level = tr.map(level);
        const QList<QPolygonF> rings = pathRings(level, tol);
        if (rings.isEmpty())
            continue;
        drawInnerEdges(ctx, scene, rings, shown, shownRings, false, QList<QPolygonF>(), circles, pen, layer, tag, tol,
                       true);
        shown = shown.isEmpty() ? level : shown.united(level);
        shownRings = pathRings(shown, tol);
        drew = true;
    }
    return drew;
}

void BoolMenu::removeOutline(IAppContext *ctx, MyGraphicsScene *scene, const QString &a)
{
    const QString tag = outlineTag(a);
    const QString cutTag = QStringLiteral("boolcut:") + a;   // 정면 단면의 평면도 절단선
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        const QString t = items.at(i)->data(MECH_VIEW_ID).toString();
        if (t != tag && t != cutTag)
            continue;
        if (ctx && ctx->undoStack())
            ctx->undoStack()->push(new RemoveEntityCommand(scene, items.at(i)));
        else
            scene->removeItem(items.at(i));
    }
}

void BoolMenu::drawOutline(IAppContext *ctx, MyGraphicsScene *scene, const QString &a)
{
    g_outlineKeys.clear();                              // 같은 선 거르기 — 이번 그리기부터
    if (!ctx || !ctx->entityFactory())
        return;
    PartPlacement::CacheScope cache(scene);     // 판·돌기 모양(resolve)·구멍을 한 번만 계산 (속도, 2026-12-03)
    ExtrudeInfo ei;
    if (!ExtrudeFeature::resolve(scene, a, ei))
        return;
    // A 에 묶인 B 들. Z 가 같아 A 모양에 이미 계산해 넣은 것(Consumed)은 빼고,
    //   Z 가 다른 합침(Merged)·빼기(Cutter)는 A 모양에 없으므로 여기서 결과 외형을 만든다
    //   (예전에는 A 모양만 그려 Z 가 다른 B 의 외형이 통째로 빠졌음)
    QList<ExtrudeInfo> others;
    {
        const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
        for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
            if (it.value().type != QLatin1String("MechExtrude") ||
                it.value().props.value(QStringLiteral("BoolInto")).toString() != a)
                continue;
            ExtrudeInfo bi;
            if (ExtrudeFeature::resolve(scene, it.key(), bi) && !bi.rings.isEmpty() &&
                (bi.boolRole == ExtrudeInfo::BoolMerged || bi.boolRole == ExtrudeInfo::BoolCutter))
                others << bi;
        }
        // 정면도에서 넣은 모서리 R 조각 (안쪽 = 합침처럼, 바깥 = 빼기처럼)
        for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
            const QMap<QString, QVariant> &p = it.value().props;
            if (it.value().type != QLatin1String("MechExtrude") || !p.value(QStringLiteral("FilletFront")).toBool() ||
                p.value(QStringLiteral("Host")).toString() != a)
                continue;
            ExtrudeInfo fi;
            if (!ExtrudeFeature::resolve(scene, it.key(), fi) || fi.rings.isEmpty())
                continue;
            fi.boolRole = fi.cut ? ExtrudeInfo::BoolCutter : ExtrudeInfo::BoolMerged;
            others << fi;
        }
        // 이 부품을 지나가는 판 부품 배치 = 빼기 판
        others << PartPlacement::prismMembers(scene, a);
        // 부품 합치기로 합친 회전체 배치 (2026-12-03) — 정면 윤곽을 합침 (깊이 = 축선 ± 반지름)
        others << PartPlacement::revolveMembers(scene, a);
    }
    const QPainterPath aPath = ExtrudeFeature::ringsPath(ei.rings);
    QRectF all = aPath.boundingRect();
    for (int i = 0; i < others.size(); ++i)
        all = all.united(ExtrudeFeature::ringsPath(others.at(i).rings).boundingRect());
    const double tol = std::max(1e-3, 1e-5 * std::max(all.width(), all.height()));
    const double zTol = 1e-3;
    // 단면인가: A 와 합친 판 B 들의 Z 범위가 모두 스케치 면(Z = 0)을 사이에 두면(가운데 기준 대칭 돌출 등)
    //   스케치 면이 부품 한가운데를 자르는 단면 → 합친 모양의 경계만 그린다 (판·벽 사이 단차 선 없음).
    //   평면도를 바닥(Z = 0)부터 돌출한 경우는 바깥에서 본 모습이라 지금처럼 단차 모서리도 그림.
    //   (사용자 요청 2026-11-28: 정면 단면 하우징의 판 윗선이 벽 아래에서 지워져야 함)
    bool section = ei.x0 < -zTol && ei.x1 > zTol;
    for (int i = 0; i < others.size() && section; ++i)
        if (others.at(i).boolRole == ExtrudeInfo::BoolMerged)
            section = others.at(i).x0 < -zTol && others.at(i).x1 > zTol;
    // [정면 단면으로 보기] (FrontSection): 평면도 깊이(Z 범위)의 가운데에서 자른 단면 + 평면도 절단선·"단면 A-A"
    //   (사용자 요청 2026-11-28: 평면도 1/2 지점 단면, 3D 는 MechModel3D 가 앞쪽 반을 잘라 보여 줌)
    //   대칭 부품이 아니어도 됨. 절단면 뒤 판의 모서리도 그림 (drawCut)
    if (scene->symbolRegistry()->symbolInfo(a).props.value(QStringLiteral("FrontSection")).toBool()) {
        double zMid = 0.0;
        if (frontSectionDepth(scene, a, zMid) && drawCut(ctx, scene, a, zMid, QPointF(), outlineTag(a))) {
            QString label = scene->symbolRegistry()->symbolInfo(a).props.value(QStringLiteral("FrontSectionLabel")).toString();
            if (label.isEmpty())
                label = QStringLiteral("A");
            SectionView::annotate(ctx, scene, a, zMid, label, outlineTag(a), QStringLiteral("boolcut:") + a);
            return;
        }
    }
    // 대칭이어도 기본은 "정면도"(해칭 없이 보이는 모서리, 사용자 요청 2026-11-28). 단면 정면도로 그리는 경우:
    //   ① 오른쪽 클릭 [정면 단면으로 보기] (FrontSection) ② Z = 0 평면에 구멍(부품 배치·구멍 단면 도구)이 있음 — 조립 단면
    //   다른 깊이에서 자른 단면은 [단면도 만들기] (SectionViewTool → drawCut)
    bool zHoles = false;
    QPainterPath holePath;
    if (section) {
        holePath = holeCuts(scene, a, 0.0, tol, &zHoles);
        section = zHoles;                               // 조립 단면 (부품 배치 구멍) — Z = 0 에서 자른 단면
    }
    // 보는 쪽(+Z)에서 본 바깥 외형: 합침은 더하고, A 의 두께를 통째로 뚫는 빼기는 뺀다
    //   (단면이면 Z = 0 을 지나는 빼기를 뺀다)
    QPainterPath outerPath = aPath;
    for (int i = 0; i < others.size(); ++i) {
        const ExtrudeInfo &b = others.at(i);
        const QPainterPath bp = ExtrudeFeature::ringsPath(b.rings);
        if (b.boolRole == ExtrudeInfo::BoolMerged)
            outerPath = outerPath.united(bp);
        else if (b.edgeFillet || (section ? (b.x0 < -zTol && b.x1 > zTol) : (b.x0 <= ei.x0 + zTol && b.x1 >= ei.x1 - zTol)))
            outerPath = outerPath.subtracted(bp);       // 정면 R 깎기는 보이는 모서리를 둥글게
    }
    // 단면이면 단면(Z = 0) 위를 지나는 구멍(부품 배치 구멍·구멍 단면 도구 구멍)을 단면에서 뺀다 — 구멍 자리에서 벽이 끊김
    bool cutHoles = false;
    if (section && !holePath.isEmpty()) {
        outerPath = outerPath.subtracted(holePath);
        cutHoles = true;
    }
    const QList<QPolygonF> outerRings = (others.isEmpty() && !cutHoles) ? ei.rings : pathRings(outerPath, tol);
    // 레이어 = 숨긴 스케치 선의 레이어 (없으면 현재 레이어) · 숨긴 스케치의 원·호
    const QRectF box = all.adjusted(-1.0, -1.0, 1.0, 1.0);
    const QString layer = outlineLayer(ctx, scene, a, box);
    const QPen pen = AbstractTool::layerPenFor(ctx, layer);
    const QString tag = outlineTag(a);
    QList<SketchCircle> circles = sketchCircles(scene, box, true);
    circles << frontFilletCircles(scene, a);            // 정면 모서리 R 도 호로 (짧은 직선 여러 개 대신)
    // ① 바깥 외형 (단면이면 합친 모양의 경계 전체 — 속 빈 공간의 고리 포함 — 가 곧 단면 외형이라 여기서 끝)
    for (int r = 0; r < outerRings.size(); ++r)
        drawRing(ctx, scene, outerRings.at(r), circles, pen, layer, tag);
    if (section) {
        addSectionHatch(ctx, scene, outerRings, layer, tag);
        return;
    }
    // ② 외형 안쪽에 보이는 모서리
    for (int i = 0; i < others.size(); ++i) {
        const ExtrudeInfo &b = others.at(i);
        if (b.edgeFillet)
            continue;                                   // 모서리 R 조각은 단차 모서리 없음
        const QPainterPath bp = ExtrudeFeature::ringsPath(b.rings);
        if (b.boolRole == ExtrudeInfo::BoolMerged) {
            // 윗면 높이가 다르면 단차 모서리 = 더 높은 판의 윤곽 중 낮은 판 위(경계 포함)에 놓인 부분
            //   윗면이 같으면 두 판 사이 선은 한 평면 안이라 보이지 않음
            if (std::fabs(b.x1 - ei.x1) <= zTol)
                continue;
            const bool bHigher = b.x1 > ei.x1;
            drawInnerEdges(ctx, scene, bHigher ? b.rings : ei.rings, bHigher ? aPath : bp,
                           bHigher ? ei.rings : b.rings, true, outerRings, circles, pen, layer, tag, tol);
        } else {
            // 빼기: A 윗면까지 열린 포켓이면 그 윤곽 중 A 안쪽 부분 (통째로 뚫는 빼기는 이미 바깥 외형에 들어감)
            const bool through = b.x0 <= ei.x0 + zTol && b.x1 >= ei.x1 - zTol;
            if (through || b.x1 < ei.x1 - zTol)
                continue;                               // 관통 · 속에 묻힌 빈 공간 (위에서 안 보임)
            drawInnerEdges(ctx, scene, b.rings, aPath, ei.rings, false, outerRings, circles, pen, layer, tag, tol);
        }
    }
}

void BoolMenu::deletePart(IAppContext *ctx, MyGraphicsScene *scene, const QString &a)
{
    if (!ctx || !scene || !scene->symbolRegistry()->hasSymbol(a))
        return;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    QUndoStack *undo = ctx->undoStack();
    // A 와 그 B 들
    QStringList group{a};
    const QMap<QString, SymbolInfo> all = reg->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it)
        if (it.value().type == QLatin1String("MechExtrude") &&
            it.value().props.value(QStringLiteral("BoolInto")).toString() == a)
            group << it.key();
    // 숨긴 스케치 선 (기록을 지우기 전에 모양으로 찾음). 숨겨진 선만 — 다른 판과 같이 쓰는 보이는 선은 남김
    QSet<QGraphicsItem *> sketch;
    for (int i = 0; i < group.size(); ++i)
        sketch.unite(ExtrudeFeature::sketchItemsOf(scene, group.at(i)));
    ProjectionView::pushApplyConcealed(undo, scene);
    for (QSet<QGraphicsItem *>::const_iterator s = sketch.constBegin(); s != sketch.constEnd(); ++s) {
        if (!(*s)->data(MECH_CONCEALED_HOLE).toBool())
            continue;
        if (undo)
            undo->push(new RemoveEntityCommand(scene, *s));
        else
            scene->removeItem(*s);
    }
    // 남은 외형선(일부만 지운 경우는 여기 오지 않지만 안전하게)
    removeOutline(ctx, scene, a);
    // 기록: B 먼저, A 나중 (A 의 투상도·붙은 돌기·파내기도 함께 지워짐)
    for (int i = group.size() - 1; i >= 0; --i)
        if (reg->hasSymbol(group.at(i)))
            ExtrudeTargets::removeRecord(ctx, scene, group.at(i));
    ProjectionView::pushApplyConcealed(undo, scene);
    if (ctx->commandDock())
        ctx->commandDock()->logMessage(QObject::tr("합친 부품 '%1' 을(를) 지웠습니다 (판 %2개).")
                                           .arg(all.value(a).name)
                                           .arg(group.size()),
                                       CommandDock::Info);
}

void BoolMenu::setSketch(IAppContext *ctx, MyGraphicsScene *scene, const QString &a, bool hide)
{
    QUndoStack *undo = ctx ? ctx->undoStack() : nullptr;
    if (undo)
        undo->beginMacro(hide ? QObject::tr("스케치선 끄기") : QObject::tr("스케치선 켜기"));
    ProjectionView::pushApplyConcealedOnUndo(undo, scene);
    removeOutline(ctx, scene, a);
    ExtrudeFeature::setSketchHidden(scene, undo, a, hide);
    ProjectionView::pushApplyConcealed(undo, scene);
    if (hide)
        drawOutline(ctx, scene, a);                     // 결과 외형선만 보이게
    if (undo)
        undo->endMacro();
}

void BoolMenu::setFrontSection(IAppContext *ctx, MyGraphicsScene *scene, const QString &a, bool on)
{
    SceneSymbolRegistry *reg = scene ? scene->symbolRegistry() : nullptr;
    if (!reg || !reg->hasSymbol(a))
        return;
    QUndoStack *undo = ctx ? ctx->undoStack() : nullptr;
    if (undo)
        undo->beginMacro(on ? QObject::tr("정면 단면으로 보기") : QObject::tr("정면도로 보기"));
    const SymbolInfo oldInfo = reg->symbolInfo(a);
    SymbolInfo info = oldInfo;
    if (on) {
        info.props[QStringLiteral("FrontSection")] = true;
        // 단면 기호 (A, B …) — 처음 켤 때 정하고 끄더라도 남겨 두어 다시 켜면 같은 기호
        if (info.props.value(QStringLiteral("FrontSectionLabel")).toString().isEmpty())
            info.props[QStringLiteral("FrontSectionLabel")] = SectionView::nextLabel(scene);
    } else {
        info.props.remove(QStringLiteral("FrontSection"));
    }
    if (undo)
        undo->push(new UpdateRegistryCommand(reg, a, oldInfo, info));
    else
        reg->registerSymbol(a, info);
    // 단면은 결과 외형선으로 그림 → 스케치선이 켜져 있으면 끄고 그림 (setSketch 가 외형을 그림)
    if (on && !ExtrudeFeature::sketchHidden(scene, a))
        setSketch(ctx, scene, a, true);
    // 투상도(정면 숨은선 유무)·결과 외형·단면도를 지금 설정으로 (regeneratePart 끝에서 외형도 다시 그림)
    ProjectionView::regeneratePart(ctx, scene, a);
    if (undo)
        undo->endMacro();
}

void BoolMenu::refreshOutline(IAppContext *ctx, MyGraphicsScene *scene, const QString &a)
{
    if (!ctx || !scene || !ExtrudeFeature::sketchHidden(scene, a))
        return;
    removeOutline(ctx, scene, a);
    drawOutline(ctx, scene, a);
}

bool BoolMenu::isSection(MyGraphicsScene *scene, const QString &a)
{
    if (!scene)
        return false;
    ExtrudeInfo ei;
    if (!ExtrudeFeature::resolve(scene, a, ei) || !ei.standalone)
        return false;
    const double zTol = 1e-3;
    if (!(ei.x0 < -zTol && ei.x1 > zTol))
        return false;
    // A 에 합쳐진(Union) 판 B 들도 모두 Z = 0 을 사이에 둬야 함 — 하나라도 없으면 단면이 아님
    bool anyMerged = false;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechExtrude") ||
            it.value().props.value(QStringLiteral("BoolInto")).toString() != a)
            continue;
        ExtrudeInfo bi;
        if (!ExtrudeFeature::resolve(scene, it.key(), bi) || bi.boolRole != ExtrudeInfo::BoolMerged)
            continue;
        anyMerged = true;
        if (!(bi.x0 < -zTol && bi.x1 > zTol))
            return false;
    }
    return anyMerged;
}

bool BoolMenu::autoSectionOutline(IAppContext *ctx, MyGraphicsScene *scene, const QString &a)
{
    // 이미 스케치를 껐으면(다시 합치기 등) 외형만 새로 그림
    if (!scene || !isSection(scene, a))
        return false;
    setSketch(ctx, scene, a, true);
    return true;
}

// ── 부품 합치기 풀기 ──
UnboolTool::UnboolTool(QObject *parent) : AbstractTool(parent) {}

void UnboolTool::activate(MyGraphicsScene *scene)
{
    AbstractTool::activate(scene);
    IAppContext *ctx = getContext();
    if (ctx && ctx->commandDock()) {
        ctx->commandDock()->setToolActive(true);
        ctx->commandDock()->logMessage(tr("BOOL3DCLEAR (부품 합치기 풀기)"), CommandDock::Command);
        ctx->commandDock()->showInteractivePrompt(tr(" 합친 판을 클릭하세요 : "), {});
    }
}

void UnboolTool::keyPress(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape) {
        emit toolFinished();
        return;
    }
    AbstractTool::keyPress(event);
}

void UnboolTool::mousePress(QPointF pos, Qt::MouseButton button)
{
    if (!m_scene)
        return;
    if (button != Qt::LeftButton) {
        emit toolFinished();
        return;
    }
    IAppContext *ctx = getContext();
    const QString id = anyPlateAt(m_scene, pos);
    if (id.isEmpty()) {
        if (ctx && ctx->commandDock())
            ctx->commandDock()->logMessage(tr("이 점에 합친 판이 없습니다."), CommandDock::Warning);
        return;
    }
    BoolMenu::unbool(ctx, m_scene, id);
    emit toolFinished();
}
