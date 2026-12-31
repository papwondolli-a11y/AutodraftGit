#include "booltool.h"
#include "viewedits.h"
#include "myellipse.h"
#include "sectionviewtool.h"

#include "abstracttool.h"
#include "cadcommands.h"
#include "caditem.h"
#include "commanddock.h"
#include "drawingsettingscommand.h"
#include "cylinderpart.h"
#include "edgefillet.h"
#include "entityfactory.h"
#include "layer.h"
#include "layermanager.h"
#include "mechpartdata.h"
#include "myarc.h"
#include "myline.h"
#include "mycircle.h"
#include "mypolyline.h"
#include "extrudefeature.h"
#include "extrudetarget.h"
#include "iappcontext.h"
#include "mygraphicsscene.h"
#include "plateview.h"
#include "holedata.h"
#include "holefeature.h"
#include "holesectiongenerator.h"
#include "holesync.h"
#include "tooldefaults.h"
#include "projectionview.h"
#include "revolvecore.h"
#include "scenesymbolregistry.h"
#include "partplacement.h"
#include "sectionmirrorlinks.h"

#include <QPainterPathStroker>
#include "partsymmetry.h"
#include "holesymlink.h"
#include "hatchitem.h"
#include "holeitem.h"

#include <QApplication>
#include <QBrush>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QGraphicsPathItem>
#include <QJsonArray>
#include <QHash>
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
    m_aCylinder = false;
    m_b.clear();
    m_bSource.clear();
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
        ctx->commandDock()->showInteractivePrompt(tr(" 남길 판 A 를 클릭하세요 (겹치지 않은 곳, 단면 원기둥도 됨) : "), {});
    else if (m_aCylinder)
        ctx->commandDock()->showInteractivePrompt(tr(" 원기둥에 합칠 판 배치 B 를 클릭하세요 (원기둥과 겹치지 않은 곳) : "), {});
    else
        ctx->commandDock()->showInteractivePrompt(
            tr(" 도구 B 를 클릭하세요 (판 · 배치한 판 부품 · 원기둥/축/단면 회전체, 겹치지 않은 곳) : "), {});
}

// A 의 정면 모양 — 단면 원기둥이면 원기둥 외곽(모따기 포함)
QPainterPath BoolTool::aShape() const
{
    if (!m_aCylinder)
        return plateShape(m_scene, m_a);
    const CylinderParams p = CylinderPart::paramsOf(m_scene, m_a);
    QPainterPath path;
    const QPainterPath g = CylinderPart::ghostPath(p);   // 외곽 + 중심선 → 첫 닫힌 고리만
    const QList<QPolygonF> polys = g.toSubpathPolygons();
    if (!polys.isEmpty())
        path.addPolygon(polys.first());
    path.closeSubpath();
    return path.translated(CylinderPart::axisStart(m_scene, m_a));
}

// B 배치의 정면 모양 — 아직 배치하지 않은 원본이면 그린 자리에 둔 모양
QPainterPath BoolTool::bPlacedShape() const
{
    if (!m_bSource.isEmpty())
        return PartPlacement::sourceInPlaceShape(m_scene, m_bSource);
    return PartPlacement::placedShape(m_scene, m_b);
}

// B 배치의 깊이 범위 — 아직 배치하지 않은 원본이면 Z 0 ± 최대 반지름
bool BoolTool::bZRange(double &z0, double &z1) const
{
    if (!m_bSource.isEmpty())
        return PartPlacement::sourceInPlaceZRange(m_scene, m_bSource, z0, z1);
    return PartPlacement::placedZRange(m_scene, m_b, z0, z1);
}

// B 가 회전체(배치 또는 원본)인가
bool BoolTool::bIsRevolve() const
{
    return !m_bSource.isEmpty() || PartPlacement::isRevolvePlacement(m_scene, m_b);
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
        addPath(m_scene, m_preview, aShape(), QColor(240, 130, 20), 3.0, Qt::SolidLine, Qt::NoBrush, 1e9);
    if (!m_b.isEmpty() || !m_bSource.isEmpty())
        addPath(m_scene, m_preview,
                m_bPlacement ? bPlacedShape() : plateShape(m_scene, m_b),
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
    // A = 단면 원기둥 (2026-12-05): B 는 판형 배치만
    if (!m_a.isEmpty() && m_aCylinder) {
        const QString pid = PartPlacement::prismPlacementAt(m_scene, pos, true);
        if (pid.isEmpty() || !PartPlacement::isPrism(m_scene, m_scene->symbolRegistry()->symbolInfo(pid).props.value(
                                                                   QStringLiteral("Source")).toString())) {
            if (ctx && ctx->commandDock())
                ctx->commandDock()->logMessage(tr("원기둥에는 판형 부품 배치만 합칠 수 있습니다 (판 배치 안, 원기둥과 겹치지 않은 곳을 클릭)."),
                                               CommandDock::Warning);
            return;
        }
        m_b = pid;
        m_bSource.clear();
        m_bPlacement = true;
        clearPreview();
        drawPicked();
        finish();
        return;
    }
    if (!m_a.isEmpty()) {
        const QString pid = PartPlacement::prismPlacementAt(m_scene, pos, true);
        if (!pid.isEmpty() &&
            m_scene->symbolRegistry()->symbolInfo(pid).props.value(QStringLiteral("Source")).toString() != m_a) {
            m_b = pid;
            m_bSource.clear();
            m_bPlacement = true;
            clearPreview();
            drawPicked();
            finish();
            return;
        }
        // B: 배치 없이 판 옆에 직접 그린 원본 축·단면 회전체 (사용자 보고 2026-12-04: 회전체 + 판 합치기가 안 됨)
        //   → 확인하면 그린 자리·Z 0 에 배치를 만들어 회전체 배치 합치기로 처리 (finish)
        const QString src = PartPlacement::mergeableSourceAt(m_scene, pos);
        if (!src.isEmpty()) {
            m_b.clear();
            m_bSource = src;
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
    // 평면도에 돌기를 붙인 회전체(RevolveCore 심으로 합친 부품)를 누름 (2026-12-29)
    if (id.isEmpty() || id == m_a || !RevolveCore::coreOf(m_scene, id).isEmpty()) {
        const QString core = RevolveCore::coreAt(m_scene, pos);
        if (m_a.isEmpty() && !core.isEmpty())
            id = core;
        else if (!core.isEmpty() && core != m_a) {
            // 두 번째로 눌렀으면 회전체 쪽을 A 로 바꿔 합침 — 이미 합친 부품은 B 가 될 수 없음
            const QStringList members = groupMembers(m_scene, m_a);
            if (members.size() <= 1 && PartPlacement::revolvesInPlace(m_scene, m_a).isEmpty()) {
                id = m_a;
                m_a = core;
            } else if (ctx && ctx->commandDock()) {
                ctx->commandDock()->logMessage(tr("둘 다 이미 합친 부품입니다. 회전체를 A 로, 아직 합치지 않은 판을 B 로 고르세요."),
                                               CommandDock::Warning);
                return;
            }
        }
    }
    // A: 판이 없는 자리면 단면 원기둥 (2026-12-05) — 판 배치를 원기둥에 합치기·빼기
    if (m_a.isEmpty() && id.isEmpty()) {
        const QString cyl = CylinderPart::cylinderAt(m_scene, pos);
        if (!cyl.isEmpty()) {
            if (!PartPlacement::isCylinderHousing(m_scene, cyl)) {
                if (ctx && ctx->commandDock())
                    ctx->commandDock()->logMessage(
                        tr("원기둥은 단면(해칭) 표시 · 가로 · 배치하지 않은 원본만 A 로 쓸 수 있습니다 (오른쪽 클릭 [정면 단면으로 보기])."),
                        CommandDock::Warning);
                return;
            }
            m_a = cyl;
            m_aCylinder = true;
            clearPreview();
            drawPicked();
            showPrompt();
            return;
        }
    }
    if (id.isEmpty() || id == m_a) {
        // 회전체를 눌렀는데 못 고르는 경우면 그 까닭을 알림 (2026-12-06)
        const QString why = id.isEmpty() && !m_a.isEmpty() ? PartPlacement::mergeBlockReason(m_scene, pos) : QString();
        if (ctx && ctx->commandDock())
            ctx->commandDock()->logMessage(!why.isEmpty() ? why
                                           : id.isEmpty() ? tr("이 점에 판(단독 돌출)이 없습니다.") : tr("A 와 다른 판을 고르세요."),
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
    m_bSource.clear();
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
        const QPainterPath pa = aShape(), pb = bPlacedShape();
        const bool sub = m_dialog->op() == ExtrudeFeature::BoolSubtract;
        result = sub ? pa.subtracted(pb) : pa.united(pb);
        addPath(m_scene, m_preview, result, QColor(150, 155, 165), 1.0, Qt::SolidLine, QBrush(QColor(139, 144, 153, 150)),
                1e9 - 1);
        double a0 = 0.0, a1 = 0.0, b0 = 0.0, b1 = 0.0;
        if (m_aCylinder) {
            const double r = CylinderPart::paramsOf(m_scene, m_a).d * 0.5;
            a0 = -r;
            a1 = r;
        } else {
            ExtrudeFeature::groupZRange(m_scene, m_a, a0, a1);
        }
        bZRange(b0, b1);
        if (m_aCylinder) {
            // 원기둥 + 판 배치 (2026-12-05): 단면은 축선 Z 0 에서 자른 모양
            QString note = tr("A = 단면 원기둥 (축선 Z 0, 깊이 %1 ~ %2), B = 판 배치 (Z %3 ~ %4).").arg(a0).arg(a1).arg(b0).arg(b1);
            const bool crosses = b0 < 0.0 && b1 > 0.0;
            if (!crosses)
                note += tr("\n⚠ 판이 절단면(Z 0)을 지나지 않아 정면 단면에는 %1 이(가) 나타나지 않습니다 (3D 에는 반영).")
                            .arg(sub ? tr("홈") : tr("합친 판"));
            note += sub ? tr("\n빼기: 판 모양 그대로 원기둥에 홈을 냅니다 (공차 없음). 3D 는 Blender 불리언.")
                        : tr("\n합치기: 판이 원기둥 재료가 되어 함께 해칭됩니다. 3D 는 앞쪽 반을 잘라 Blender 로 합칩니다.");
            m_dialog->setNote(note);
            drawPicked();
            return;
        }
        // 닿음 = 평면 모양이 맞닿거나 겹침(아주 조금 키워 봄) + 깊이 범위가 맞닿거나 겹침
        const QRectF box = pa.boundingRect().united(pb.boundingRect());
        const double tol = std::max(1e-3, 1e-5 * std::max(box.width(), box.height()));
        QPainterPathStroker st;
        st.setWidth(4.0 * tol);
        const bool touchXY = st.createStroke(pa).united(pa).intersects(pb);
        const bool touchZ = b0 <= a1 + tol && b1 >= a0 - tol;
        QString note = tr("B = 배치한 부품 (Z %1 ~ %2). 원본(부품도)을 고치면 합친 모양도 따라갑니다.").arg(b0).arg(b1);
        if (bIsRevolve()) {
            // 회전체 배치 (원기둥·축 등, 2026-12-03): 하우징 구멍 대신 재료 / 빼기는 공차 없이 부품 모양 그대로
            note = tr("B = 배치한 회전체 (축선 Z %1, 깊이 %2 ~ %3). 원본(부품도)을 고치면 합친 모양도 따라갑니다.")
                       .arg(0.5 * (b0 + b1))
                       .arg(b0)
                       .arg(b1);
            if (!m_bSource.isEmpty())   // 그린 자리 그대로 합치기 (2026-12-04)
                note = tr("B = 직접 그린 회전체 (축선 Z %1, 깊이 %2 ~ %3).\n"
                          "확인하면 그린 자리 그대로 배치를 하나 만들어 합칩니다 — 회전체 선을 고치면 합친 모양도 따라갑니다.")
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
    if (!m_bSource.isEmpty()) {
        // 직접 그린 회전체 (아직 배치 없음, 2026-12-04)
        double b0 = 0.0, b1 = 0.0;
        bZRange(b0, b1);
        bText = tr("%1 [그린 자리 그대로] · Z %2 ~ %3")
                    .arg(m_scene->symbolRegistry()->symbolInfo(m_bSource).name)
                    .arg(b0)
                    .arg(b1);
    } else if (m_bPlacement) {
        double b0 = 0.0, b1 = 0.0;
        PartPlacement::placedZRange(m_scene, m_b, b0, b1);
        const SceneSymbolRegistry *reg = m_scene->symbolRegistry();
        bText = tr("%1 [배치] · 원본 %2 · Z %3 ~ %4")
                    .arg(reg->symbolInfo(m_b).name,
                         reg->symbolInfo(reg->symbolInfo(m_b).props.value(QStringLiteral("Source")).toString()).name)
                    .arg(b0)
                    .arg(b1);
    }
    QString aText = plateText(m_scene, m_a);
    if (m_aCylinder) {
        const CylinderParams cp = CylinderPart::paramsOf(m_scene, m_a);
        aText = tr("%1 [단면 원기둥] Ø%2 × %3 · Z %4 ~ %5").arg(aName).arg(cp.d).arg(cp.l).arg(-cp.d * 0.5).arg(cp.d * 0.5);
    }
    BoolDialog dlg(aText, bText, aName, parent);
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
    // A = 단면 원기둥 (2026-12-05): 배치 기록에 CylInto 를 남기고 배치 선·원기둥을 다시 그림 (이름 바꾸기는 없음)
    if (m_aCylinder) {
        if (undo)
            undo->beginMacro(tr("부품 합치기"));
        QString cerr;
        const bool cdone =
            PartPlacement::setCylinderBool(ctx, m_scene, m_b, m_a, dlg.op(), dlg.keepPlacementLines(), &cerr);
        if (undo)
            undo->endMacro();
        if (!cdone)
            QMessageBox::warning(parent, tr("부품 합치기"), cerr);
        else if (ctx && ctx->commandDock())
            ctx->commandDock()->logMessage(
                tr("부품 합치기 완료 (원기둥 + 판 배치) — 3D 는 부품 3D 보기 [새로고침]. 되돌리려면 원기둥 오른쪽 클릭 [합치기 풀기]."),
                CommandDock::Info);
        cancelTool();
        return;
    }
    if (undo)
        undo->beginMacro(tr("부품 합치기"));
    // 실행 취소의 마지막 단계에서 스케치선 숨김을 다시 계산 — 합치기 기록이 풀린 뒤라야 B 의 선이 다시 보임
    //   (사용자 보고 2026-11-29: 빼기를 실행 취소해도 빈 공간 사각 선이 숨은 채 남음)
    ProjectionView::pushApplyConcealedOnUndo(undo, m_scene);
    QString err;
    // 직접 그린 회전체: 같은 실행 취소 묶음 안에서 그린 자리·Z 0 에 배치를 먼저 만든다 (2026-12-04)
    if (!m_bSource.isEmpty()) {
        m_b = PartPlacement::placeInPlace(ctx, m_scene, m_bSource, &err);
        if (m_b.isEmpty() && err.isEmpty())
            err = tr("회전체를 그린 자리에 배치하지 못했습니다.");
    }
    const bool done = !m_b.isEmpty() && ExtrudeFeature::setBool(m_scene, undo, m_a, m_b, dlg.op(), dlg.partName(), &err);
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
        // B 가 혼자일 때 그린 결과 외형(정면 단면으로 보기·해제로 스케치선을 끈 판의 boolout:<B>)을 지움 — 이제 A 묶음의
        //   외형이 B 까지 그림. 예전엔 남아서 B 외형선이 두 겹으로 겹쳤음 (2026-12-08 사용자 보고)
        if (!m_bPlacement)
            BoolMenu::removeOutline(ctx, m_scene, m_b);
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
    // 합치기에 실패했으면 방금 자동으로 만든 배치는 다시 지움 (원본 회전체만 남게)
    if (!done && !m_bSource.isEmpty() && !m_b.isEmpty())
        PartPlacement::removePlacement(ctx, m_scene, m_b);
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
        if (scene->symbolRegistry()->symbolInfo(touched.at(i)).type == QLatin1String("MechPlacement")) {
            PartPlacement::redraw(ctx, scene, touched.at(i));   // 합쳤던 배치 → 다시 독립 배치 선
        } else {
            ProjectionView::regeneratePart(ctx, scene, touched.at(i));
            // 스케치선을 끈 채 합쳤던 판(B)은 혼자 외형을 다시 그림 — 합칠 때 B 외형을 지웠으므로 (2026-12-08)
            if (touched.at(i) != a && ExtrudeFeature::sketchHidden(scene, touched.at(i)))
                refreshOutline(ctx, scene, touched.at(i));
        }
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
    // 대칭 편집 (2026-12-05): 켠 대칭면이 있으면 정면 모서리 R 을 거울 자리에도 (Shift = 이번만 한쪽)
    //   메뉴를 열 때는 판별하지 않음(복잡한 부품은 느림) — 고를 때 판별하고, 대칭이 아니면 이유를 알려 줌
    QAction *symAct[3] = {nullptr, nullptr, nullptr};
    QAction *symOff = nullptr;
    QAction *symPair = nullptr;
    QList<HoleItem *> lonely;
    {
        const PartSymmetry::Planes pl = PartSymmetry::planesOf(scene, a);
        QMenu *sym = menu.addMenu(QObject::tr("대칭 편집"));
        const char *labels[3] = {QT_TR_NOOP("좌우 대칭 (X)"), QT_TR_NOOP("상하 대칭 (Y)"), QT_TR_NOOP("앞뒤 대칭 (Z)")};
        const bool on[3] = {pl.x, pl.y, pl.z};
        for (int k = 0; k < 3; ++k) {
            symAct[k] = sym->addAction(QObject::tr(labels[k]));
            symAct[k]->setCheckable(true);
            symAct[k]->setChecked(on[k]);
        }
        sym->addSeparator();
        // 대칭을 켜기 전에 한쪽에만 뚫어 둔 구멍R·구멍P → 거울 자리에 짝 구멍 (2단계, 2026-12-05)
        if (pl.any()) {
            lonely = HoleSymLink::unpaired(scene, a);
            if (!lonely.isEmpty())
                symPair = sym->addAction(QObject::tr("짝 없는 구멍 짝 만들기 (%1개)").arg(lonely.size()));
        }
        symOff = sym->addAction(QObject::tr("대칭 끄기"));
        symOff->setEnabled(pl.any());
    }
    QAction *split = nullptr;                           // 합친 부품만
    if (merged) {
        menu.addSeparator();
        split = menu.addAction(QObject::tr("합치기 풀기"));
    }
    // 판 투상도(측면도·평면도·보조 투상도) 선·원 위면 [투상도 숨기기] (2026-12-17) — 정면은 숨길 수 없어 안 보임
    QAction *hideView = nullptr, *lineHide = nullptr, *lineShow = nullptr;
    QString viewPart, viewId;
    if (ProjectionView::hideableViewAt(scene, pos, viewPart, viewId)) {
        menu.addSeparator();
        ProjectionView::addHiddenLineActions(menu, scene, viewPart, viewId, lineHide, lineShow);   // (2026-12-28)
        hideView = menu.addAction(QObject::tr("투상도 숨기기"));
    }
    // 투상도 선 위가 아니면 정면 — 정면 단면의 숨은선 끄기·켜기 (2026-12-28)
    QAction *frontHide = nullptr, *frontShow = nullptr;
    if (!hideView) {
        menu.addSeparator();
        ProjectionView::addFrontHiddenActions(menu, scene, a, frontHide, frontShow);
    }
    show->setEnabled(hidden);
    hide->setEnabled(!hidden);
    QAction *chosen = menu.exec(QCursor::pos());
    if (!chosen || ViewEdits::execAction(ctx, scene, chosen))
        return true;
    if (hideView && chosen == hideView) {
        ProjectionView::hideViewFromMenu(ctx, scene, viewPart, viewId);
        return true;
    }
    if (chosen == lineHide || chosen == lineShow) {
        ProjectionView::setHiddenLinesFromMenu(ctx, scene, viewPart, viewId, chosen == lineShow);
        return true;
    }
    if (chosen == frontHide || chosen == frontShow) {
        ProjectionView::setFrontHidden(ctx, scene, a, chosen == frontShow);
        return true;
    }
    if (split && chosen == split) {
        unbool(ctx, scene, a);
        return true;
    }
    if (frontSec && chosen == frontSec) {
        setFrontSection(ctx, scene, a, frontSec->isChecked());
        return true;
    }
    for (int k = 0; k < 3; ++k) {
        if (chosen != symAct[k])
            continue;
        const PartSymmetry::Axis axis = static_cast<PartSymmetry::Axis>(k);
        QString why;
        const bool turnOn = symAct[k]->isChecked();
        QString msg;
        if (PartSymmetry::set(ctx, scene, a, axis, turnOn, &why))
            msg = turnOn ? QObject::tr("%1 대칭 켬 — 정면 모서리 R 이 거울 자리에도 들어갑니다 (Shift = 이번만 한쪽)")
                               .arg(PartSymmetry::axisName(axis))
                         : QObject::tr("%1 대칭 끔").arg(PartSymmetry::axisName(axis));
        else
            msg = why.isEmpty() ? QObject::tr("대칭면을 설정하지 못했습니다.") : why;
        if (ctx && ctx->commandDock())
            ctx->commandDock()->logMessage(msg, CommandDock::Info);
        if (ctx)
            ctx->showStatusText(msg);
        return true;
    }
    if (symPair && chosen == symPair) {
        QUndoStack *undo = ctx ? ctx->undoStack() : nullptr;
        if (undo)
            undo->beginMacro(QObject::tr("짝 없는 구멍 짝 만들기"));
        const int n = HoleSymLink::mirrorNew(ctx, scene, lonely);
        if (undo)
            undo->endMacro();
        if (ctx)
            ctx->showStatusText(QObject::tr("짝 구멍 %1개를 만들었습니다.").arg(n));
        return true;
    }
    if (symOff && chosen == symOff) {
        QUndoStack *undo = ctx ? ctx->undoStack() : nullptr;
        if (undo)
            undo->beginMacro(QObject::tr("대칭 끄기"));
        for (int k = 0; k < 3; ++k)
            PartSymmetry::set(ctx, scene, a, static_cast<PartSymmetry::Axis>(k), false);
        if (undo)
            undo->endMacro();
        if (ctx)
            ctx->showStatusText(QObject::tr("대칭 편집을 껐습니다."));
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
    double ry = 0.0;     // 0 보다 크면 타원 (가로 반지름 r, 세로 ry) — 기운 모서리 R 을 수평으로 자른 호 (2026-12-24)
    QString extrudeId;   // 정면 모서리 R 의 원이면 그 R 기록 UUID — 호에 MECH_EXTRUDE_ID 로 붙여 호를 지우면 R 기록도 지움
};

// 호 항목에 정면 R 기록 표시 (측면도 R 호와 같은 방식 — ERASE 뒤 ProjectionView::syncAfterErase 가 R 기록을 지움)
QGraphicsItem *tagFilletArc(QGraphicsItem *it, const SketchCircle &sc)
{
    if (it && !sc.extrudeId.isEmpty())
        it->setData(MECH_EXTRUDE_ID, sc.extrudeId);
    return it;
}

// 타원이면 세로를 늘려 반지름 r 인 원으로 본 점 (원이면 그대로) — 아래 판정을 원·타원이 함께 씀
QPointF asCircle(const QPointF &p, const SketchCircle &sc)
{
    return sc.ry > 0.0 ? QPointF(p.x(), sc.c.y() + (p.y() - sc.c.y()) * sc.r / sc.ry) : p;
}

// 원호(타원이면 타원호) 객체. s0 → s1 = 중심에서 본 시작·끝 (반시계), a0·span = 원호일 때의 시작각·회전각 (도)
QGraphicsItem *makeSketchArc(IAppContext *ctx, const SketchCircle &sc, const QPointF &s0, const QPointF &s1, double a0,
                             double span, const QPen &pen)
{
    if (sc.ry <= 0.0)
        return ctx->entityFactory()->createArc(sc.c, sc.r, a0, span, pen);
    // 장축 = 긴 쪽 반지름
    const bool wide = sc.r >= sc.ry;
    MyEllipse e(MyVector(sc.c), wide ? MyVector(sc.r, 0.0) : MyVector(0.0, sc.ry), wide ? sc.ry / sc.r : sc.r / sc.ry);
    e.startParam = e.paramAt(MyVector(sc.c + s0));
    e.endParam = e.paramAt(MyVector(sc.c + s1));
    while (e.endParam <= e.startParam + 1e-9)            // 끝각이 시작각보다 작으면 normalizeParams 가 온 타원으로 만듦
        e.endParam += 2.0 * M_PI;
    e.normalizeParams();
    return ctx->entityFactory()->createEllipse(e, pen);
}

// 꼭짓점이 원 위인가
bool onCircle(const QPointF &p0, const SketchCircle &sc)
{
    const QPointF p = asCircle(p0, sc);
    return std::fabs(QLineF(p, sc.c).length() - sc.r) <= std::max(0.01, 0.002 * sc.r);
}

// 변이 원의 짧은 현인가 (양 끝이 원 위 + 중심각 30° 이하)
bool chordOf(const QPointF &p, const QPointF &q, const SketchCircle &sc)
{
    // 중심각 30° 이하까지 현으로 인정 — 공간 찾기가 R 을 22.5° 조각(R10 = 4조각)으로 나누는 경우가 있어
    //   15° 로는 R 이 꺾은선으로 그려졌음 (2026-11-28). 양 끝이 같은 스케치 원 위여야 하므로 엉뚱한 변이 잡힐 일은 드묾
    //   작은 R(예: R1)은 45° 두 조각으로 쪼개지기도 함 → 중심각 50° 까지 (사용자 보고 2026-11-29: 왼쪽 R1 이 호 반 + 직선)
    return onCircle(p, sc) && onCircle(q, sc) && QLineF(asCircle(p, sc), asCircle(q, sc)).length() <= 2.0 * sc.r * std::sin(qDegreesToRadians(25.0));
}

QPointF projectOn(const QPointF &p, const SketchCircle &sc)
{
    const QLineF l(sc.c, asCircle(p, sc));               // 타원이면 원으로 본 거리 비율 (늘인 비율은 그대로라 다시 줄일 것 없음)
    return l.length() < 1e-12 ? p : sc.c + (p - sc.c) * (sc.r / l.length());
}

// 결과 외형을 그리는 동안 이미 도면에 보이는 선·호 (2026-12-25, 사용자 보고: 정면도에서 R 을 넣으면 하우징을 한 번 더 그림)
//   합친 회전체(하우징)의 원본 단면·거울 반쪽이 정면도 제자리에 그대로 있으면 그 위에 같은 외형을 또 그리지 않는다.
//   선은 이번에 그린 외형선도 더해 가며, 일부만 겹치면 남는 토막만 그림. drawOutline 안에서만 켜짐
struct OutlineCover {
    bool on = false;
    QList<QLineF> lines;
    struct Arc {
        QPointF c;
        double r = 0.0, a0 = 0.0, span = 0.0;           // 도, 반시계
    };
    QList<Arc> arcs;
    QPainterPath hatched;                               // 원본 단면 해칭이 이미 채운 자리 (단면 정면도 해칭이 두 겹이 됐음)
};
OutlineCover g_cover;

struct OutlineCoverScope {
    explicit OutlineCoverScope(bool on = true) { g_cover = OutlineCover(); g_cover.on = on; }
    ~OutlineCoverScope() { g_cover = OutlineCover(); }
};

// 합친 회전체 배치들의 원본이 정면도 제자리에 그려 둔 선·호 모으기 (layer = 외형선 레이어와 같은 것만 — 중심선 등 제외)
void collectOutlineCover(MyGraphicsScene *scene, const QString &a, const QString &layer)
{
    const QList<ExtrudeInfo> rms = PartPlacement::revolveMembers(scene, a);
    for (int m = 0; m < rms.size(); ++m) {
        QRectF box = ExtrudeFeature::ringsPath(rms.at(m).rings).boundingRect().adjusted(-0.02, -0.02, 0.02, 0.02);
        const QString src = scene->symbolRegistry()->symbolInfo(rms.at(m).uuid).props.value(QStringLiteral("Source")).toString();
        const QStringList views = ProjectionView::frontViewIds(scene, src);   // 원본 거울 반쪽 등 자동 선
        // 단면에 걸린 돌기가 붙은 회전체: 단면 외형·돌기 밑 경계선은 모두 회전체 정면이 맡음 (이 외형 다음에 다시 그려지고
        //   원래 선은 숨겨지므로, 지금 보이는 선만 보면 숨긴 경계선을 여기서 또 그림, 2026-12-28)
        const QPainterPath boss = PartPlacement::mergedBossArea(scene, src);
        if (!boss.isEmpty()) {
            const QPainterPath body = PartPlacement::frontRevolveBody(scene, src);
            box = box.united(boss.boundingRect().adjusted(-0.02, -0.02, 0.02, 0.02));
            const QList<QPolygonF> edges = ExtrudeFeature::pathRings(body) + ExtrudeFeature::pathRings(body.united(boss));
            for (int r = 0; r < edges.size(); ++r)
                for (int k = 0; k < edges.at(r).size(); ++k)
                    g_cover.lines << QLineF(edges.at(r).at(k), edges.at(r).at((k + 1) % edges.at(r).size()));
            g_cover.hatched = g_cover.hatched.isEmpty() ? boss : g_cover.hatched.united(boss);
        }
        const QList<QGraphicsItem *> items = scene->items(box, Qt::IntersectsItemBoundingRect);
        for (int i = 0; i < items.size(); ++i) {
            const CadItem *ci = dynamic_cast<const CadItem *>(items.at(i));
            const MyEntity *en = ci ? ci->getEntityData() : nullptr;
            if (!en || !items.at(i)->isVisible())
                continue;
            const QString tag = items.at(i)->data(MECH_VIEW_ID).toString();
            if (!tag.isEmpty() && !views.contains(tag))
                continue;
            const QTransform t = items.at(i)->sceneTransform();
            if (en->type() == EntityType::Hatch) {      // 해칭은 레이어가 달라도 됨
                const QPainterPath h = t.map(static_cast<const MyHatch *>(en)->path);
                if (box.contains(h.boundingRect())) {
                    g_cover.hatched = g_cover.hatched.isEmpty() ? h : g_cover.hatched.united(h);
                    // 회전체 해칭은 이 외형 다음에 다시 만들어지므로(구멍을 지우면 메워짐) 그 반쪽의 단면 전체를 덮인 것으로
                    QPainterPath half;
                    half.addRect(h.boundingRect());
                    const QPainterPath whole = PartPlacement::revolveSliceAt(scene, rms.at(m).uuid, 0.0).intersected(half);
                    if (!whole.isEmpty())
                        g_cover.hatched = g_cover.hatched.united(whole);
                }
                continue;
            }
            if (ci->layerName() != layer)
                continue;
            if (en->type() == EntityType::Line) {
                const MyLine *l = static_cast<const MyLine *>(en);
                const QLineF s(t.map(QPointF(l->start.x, l->start.y)), t.map(QPointF(l->end.x, l->end.y)));
                if (box.contains(s.p1()) && box.contains(s.p2()))
                    g_cover.lines << s;
            } else if (en->type() == EntityType::Arc) {
                const MyArc *r = static_cast<const MyArc *>(en);
                OutlineCover::Arc c;
                c.c = t.map(QPointF(r->center.x, r->center.y));
                c.r = r->radius;
                c.a0 = r->spanAngle < 0.0 ? r->startAngle + r->spanAngle : r->startAngle;
                c.span = std::fabs(r->spanAngle);
                g_cover.arcs << c;
            }
        }
    }
}

// 정렬 비교 (구간 시작 순)
bool pointXLess(const QPointF &a, const QPointF &b)
{
    return a.x() < b.x();
}

// 선에서 이미 그려진 부분을 뺀 토막들
QList<QLineF> uncoveredPieces(const QLineF &l)
{
    const double tol = 0.005, len = l.length();
    if (len < 1e-9)
        return QList<QLineF>();
    const QPointF u = (l.p2() - l.p1()) / len;
    QList<QPointF> spans;                               // 덮인 구간 (시작, 끝)
    for (int i = 0; i < g_cover.lines.size(); ++i) {
        const QPointF a = g_cover.lines.at(i).p1() - l.p1(), b = g_cover.lines.at(i).p2() - l.p1();
        if (std::fabs(a.x() * u.y() - a.y() * u.x()) > tol || std::fabs(b.x() * u.y() - b.y() * u.x()) > tol)
            continue;
        const double ta = a.x() * u.x() + a.y() * u.y(), tb = b.x() * u.x() + b.y() * u.y();
        const double s0 = std::max(0.0, std::min(ta, tb)), s1 = std::min(len, std::max(ta, tb));
        if (s1 - s0 > tol)
            spans << QPointF(s0, s1);
    }
    if (spans.isEmpty())
        return QList<QLineF>{l};
    std::sort(spans.begin(), spans.end(), pointXLess);
    QList<QLineF> out;
    double at = 0.0;
    for (int i = 0; i < spans.size(); ++i) {
        if (spans.at(i).x() - at > tol)
            out << QLineF(l.p1() + u * at, l.p1() + u * spans.at(i).x());
        at = std::max(at, spans.at(i).y());
    }
    if (len - at > tol)
        out << QLineF(l.p1() + u * at, l.p2());
    return out;
}

// 호가 이미 그려진 호 위에 통째로 놓이나
bool arcCovered(const MyArc *r)
{
    const double a0 = r->spanAngle < 0.0 ? r->startAngle + r->spanAngle : r->startAngle, span = std::fabs(r->spanAngle);
    for (int i = 0; i < g_cover.arcs.size(); ++i) {
        const OutlineCover::Arc &c = g_cover.arcs.at(i);
        if (QLineF(c.c, QPointF(r->center.x, r->center.y)).length() > 0.01 || std::fabs(c.r - r->radius) > 0.01)
            continue;
        if (c.span >= 359.5)
            return true;                                // 온 원 — 시작각과 상관없이 덮임
        double off = std::fmod(a0 - c.a0, 360.0);
        if (off < -0.5)
            off += 360.0;
        if (off > 359.5)
            off -= 360.0;
        if (off + span <= c.span + 0.5)
            return true;
    }
    return false;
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
    if (g_cover.on) {
        const CadItem *ci = dynamic_cast<const CadItem *>(it);
        const MyEntity *en = ci ? ci->getEntityData() : nullptr;
        if (en && en->type() == EntityType::Arc && arcCovered(static_cast<const MyArc *>(en))) {
            delete it;
            return;
        }
        if (en && en->type() == EntityType::Circle) {   // 원 = 한 바퀴 호로 봄 (2026-12-28)
            const MyCircle *c = static_cast<const MyCircle *>(en);
            const MyArc turn(c->center, c->radius, 0.0, 360.0);
            if (arcCovered(&turn)) {
                delete it;
                return;
            }
        }
        if (en && en->type() == EntityType::Line) {
            const MyLine *l = static_cast<const MyLine *>(en);
            const QLineF s(l->start.x, l->start.y, l->end.x, l->end.y);
            const QList<QLineF> rest = uncoveredPieces(s);
            if (rest.size() != 1 || std::fabs(rest.first().length() - s.length()) > 1e-9) {
                // 일부(또는 전부)가 이미 그려져 있음 → 남는 토막만
                const QPen pen = ci->pen();
                delete it;
                for (int i = 0; i < rest.size(); ++i)
                    addOutlineItem(ctx, scene, ctx->entityFactory()->createLine(rest.at(i), pen), layer, tag);
                return;
            }
            g_cover.lines << s;
        }
    }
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
    // 타원호(기운 모서리 R)에 닿는 가로·세로 변: 재료 윤곽은 끊는 자리를 찾을 때 0.001 쯤 어긋날 수 있어, 접점만 옮기면
    //   변이 아주 조금 기울어짐 → 반대쪽 끝도 같은 자리로 (2026-12-24)
    for (int k = 0; k < n; ++k) {
        const int k2 = (k + 1) % n, prev = on.at((k + n - 1) % n), next = on.at(k2);
        if (on.at(k) >= 0 || (prev >= 0) == (next >= 0))
            continue;                                   // 직선 변이고 한쪽 끝만 호에 닿을 때
        if (circles.at(prev >= 0 ? prev : next).ry <= 0.0)
            continue;
        const QPointF fixed = prev >= 0 ? g.at(k) : g.at(k2);
        QPointF &other = prev >= 0 ? g[k2] : g[k];
        if (std::fabs(other.x() - fixed.x()) < 3e-3)
            other.setX(fixed.x());
        else if (std::fabs(other.y() - fixed.y()) < 3e-3)
            other.setY(fixed.y());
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
        addOutlineItem(ctx, scene,
                       tagFilletArc(makeSketchArc(ctx, sc, s0, s1, a0 < 0.0 ? a0 + 360.0 : a0, span, pen), sc),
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
        addOutlineItem(ctx, scene,
                       tagFilletArc(makeSketchArc(ctx, sc, s0, s1, a0 < 0.0 ? a0 + 360.0 : a0, span, pen), sc),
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
        if (fi.filletChamfer)
            continue;                                   // 모서리 C: 호 없음 — 빗변은 단면 외형 직선 그대로 (2026-12-07)
        SketchCircle sc;
        sc.c = QPointF(fi.filletS + fi.filletDs * fi.filletR, fi.filletZ + fi.filletDz * fi.filletR);
        sc.r = fi.filletR;
        sc.extrudeId = it.key();                        // 이 R 기록 (호를 지우면 R 기록도 지움)
        out << sc;
    }
    // 원형 돌기의 바닥 R·윗변 R (2026-12-28) — 정면 단면·단면도의 꺾은선을 호로
    {
        const QList<ExtrudeInfo> bs = PlateView::bosses(scene, a);
        for (int i = 0; i < bs.size(); ++i) {
            PlateView::RoundBoss rb;
            if ((bs.at(i).footR <= 0.0 && bs.at(i).topR <= 0.0) || !PlateView::roundBoss(bs.at(i), rb))
                continue;
            for (int sg = -1; sg <= 1; sg += 2) {
                SketchCircle sc;
                if (rb.foot) {                          // 둥근 면 위: 좌우 접점 높이가 다를 수 있음
                    const int k = sg > 0 ? 0 : rb.foot->nu / 2;
                    if (std::fabs(rb.foot->at(k, rb.foot->nv).z) < 1e-4 * rb.footR) {
                        sc.c = rb.a0 + rb.n * rb.foot->centers.at(k).w + rb.u * (rb.cs + sg * (rb.r + rb.footR));
                        sc.r = rb.footR;
                        sc.extrudeId = rb.uuid + QStringLiteral("@FootR");
                        out << sc;
                    }
                } else if (rb.footR > 0.0) {
                    sc.c = rb.a0 + rb.n * (rb.base + rb.footR) + rb.u * (rb.cs + sg * (rb.r + rb.footR));
                    sc.r = rb.footR;
                    sc.extrudeId = rb.uuid + QStringLiteral("@FootR");
                    out << sc;
                }
                if (rb.topR > 0.0) {
                    sc.c = rb.a0 + rb.n * (rb.top - rb.topR) + rb.u * (rb.cs + sg * (rb.r - rb.topR));
                    sc.r = rb.topR;
                    sc.extrudeId = rb.uuid + QStringLiteral("@TopR");
                    out << sc;
                }
            }
        }
    }
    // 앞뒤(Z 방향) 구멍 원 — 단면에서 뺀 구멍 자리 테두리도 원으로 (부품 합치기로 합친 배치의 구멍 등, 2026-12-03)
    const QList<PlateHole> holes = PlateView::holes(scene, a);
    // 옆 구멍 단면 모서리 R (정면 단면에서 FILLET, 2026-12-08) — 단면 외형의 꺾은선 대신 호로 (양쪽 벽)
    for (int i = 0; i < holes.size(); ++i) {
        const PlateHole &h = holes.at(i);
        if (h.hole.profileCorners.isEmpty() || std::fabs(h.dir.z()) > 1e-6)
            continue;
        QPointF d(h.dir.x(), h.dir.y());
        const double dl = std::hypot(d.x(), d.y());
        if (dl < 1e-9)
            continue;
        d /= dl;
        const QPointF w(-d.y(), d.x()), E(h.entry.x(), h.entry.y());
        QList<QPair<QPointF, double>> arcs;
        HoleFeature::cutProfile(h.hole, h.thickness, 0.0, nullptr, &arcs);
        for (int k = 0; k < arcs.size(); ++k) {
            const QPointF tc = arcs.at(k).first;
            for (int sgn = -1; sgn <= 1; sgn += 2) {
                SketchCircle sc;
                sc.c = E + d * tc.x() + w * (sgn * tc.y());
                sc.r = arcs.at(k).second;
                out << sc;
            }
        }
    }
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
    // 스케치를 숨긴 부품(단면 정면도 등): 화면에 보이던 이전 외형선 레이어를 먼저 (2026-12-06 사용자 보고:
    //   다시 그리면 Default 로 바뀜 — 숨긴 스케치 선의 순서 없는 집합에서 처음 걸린 선의 레이어를 썼는데,
    //   판 스케치에 Default 선이 섞여 있으면 그때그때 Default 가 됐음)
    QString layer;
    if (ExtrudeFeature::sketchHidden(scene, a))
        layer = BoolMenu::rememberedLayer(ctx, scene, a);
    // 스케치 선 중 가장 많이 쓰인 레이어 (예전: 처음 걸린 선 — QSet 순서라 일정하지 않았음)
    if (layer.isEmpty()) {
        QHash<QString, int> votes;
        const QSet<QGraphicsItem *> sketch = ExtrudeFeature::sketchItemsOf(scene, a);
        for (QSet<QGraphicsItem *>::const_iterator s = sketch.constBegin(); s != sketch.constEnd(); ++s)
            if (const CadItem *ci = dynamic_cast<const CadItem *>(*s))
                if (!dynamic_cast<const HatchItem *>(*s) && !ci->layerName().isEmpty())
                    ++votes[ci->layerName()];
        int best = 0;
        for (QHash<QString, int>::const_iterator v = votes.constBegin(); v != votes.constEnd(); ++v)
            if (v.value() > best || (v.value() == best && v.key() < layer)) {   // 같은 수면 이름순 (매번 같게)
                best = v.value();
                layer = v.key();
            }
    }
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size() && layer.isEmpty(); ++i) {
        const CadItem *ci = dynamic_cast<const CadItem *>(items.at(i));
        if (ci && items.at(i)->data(MECH_CONCEALED_HOLE).toBool() && box.contains(ci->sceneBoundingRect()))
            layer = ci->layerName();
    }
    if (layer.isEmpty())
        layer = BoolMenu::rememberedLayer(ctx, scene, a);   // 다시 그리기 전 선의 레이어 (2026-12-06)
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
    // 합친 회전체(하우징) 원본의 해칭이 보이는 자리는 빼고 채움 — 두 겹이 되지 않게 (2026-12-25)
    if (g_cover.on && !g_cover.hatched.isEmpty()) {
        const QList<QPolygonF> rest = pathRings(hp.subtracted(g_cover.hatched), 0.01);
        hp = QPainterPath();
        hp.setFillRule(Qt::OddEvenFill);
        for (int r = 0; r < rest.size(); ++r) {
            hp.addPolygon(rest.at(r));
            hp.closeSubpath();
        }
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
    // 회전체를 합친 부품에서 측면도·평면도에 놓은 구멍은 정면을 조립 단면으로 바꾸지 않음 (2026-12-27, 사용자 보고:
    //   측면도에 볼트 구멍을 넣으면 다리·바닥판까지 해칭됐음). 부품 배치·구멍 단면 도구 구멍은 그대로
    const bool merged = any && !PartPlacement::revolveMembers(scene, a).isEmpty();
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
        if (any && std::fabs(h.entry.z()) <= zTol && !(merged && !h.viewId.isEmpty()))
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
    // 평면도·단면 평면에 그린 돌기·파내기의 깊이 띠 (2026-12-05) — 정면 단면에는 띠로 쓰지만, 평면 그리기는
    //   planFillets 의 정확한 평면 조각으로 그리므로 건너뜀 (띠를 쓰면 빗변이 계단 선으로 보였음)
    bool planExact = false;
    // 좌·우측면도에서 붙인 돌기·파내기의 깊이 띠 (2026-12-24) — 단면 평면은 sideBosses 로 빗변까지 정확히 그리므로 건너뜀
    bool planSide = false;
    // 정면도에서 넣은 안쪽 모서리 R 조각 (2026-12-05, 사용자 요청: 단면 평면도에서 R선 빼기) — 절단면 아래로
    //   보이는 R 은 접선(R선)이라 단면 평면의 보이는 모서리로 그리지 않음 (절단면이 R 을 지나면 잘린 면에는 넣음)
    bool filletFoot = false;
    bool rib = false;       // 안쪽에서 시작하는 돌기(리브, 2026-12-24) 조각 — 단면 뒤 모서리는 보스 단면 안에서 뺌
    // 원형 돌기 (2026-12-28): 절단면 뒤에서는 띠마다의 모서리 대신 옆모습 한 장으로 그림 — 띠가 빗살처럼 보였음
    QString round;          // 돌기 UUID
    QPainterPath sil;       // 옆모습 (정면 모양)
    double silZ = 0.0;      // 축의 깊이
    bool thinBand = false;  // 꼭짓점 깊이의 얇은 띠 (단면 절단면이 띠 경계에 걸릴 때만 필요, 3D 는 안 씀)
};

// 판 돌기(측면도·보조 투상도에서 붙인 돌출·파내기)를 깊이 Z 띠마다 정면 단면 조각으로 (2026-12-03)
//   돌기 점 = a0 + n·t + u·s (n = 법선 각 angleDeg, u = n 반시계 90°), 깊이 = 고리의 y, t = x0 ~ x1.
//   깊이 z 에서 단면 고리 (s, Z) 를 가로로 자른 s 구간마다 도면 사각 (t × s). 꼭짓점 깊이 사이를 띠로 나누고
//   비스듬한 변이 있으면 띠를 잘게 (계단 오차를 줄임)
QPainterPath roundSlice(const PlateView::RoundBoss &b, double dz, bool alongZ = false)
{
    return PlateView::roundSection(b, dz, alongZ);
}

// 둘레 R 이 있는 원형 돌기의 깊이 띠 (반지름이 높이마다 달라 고리 하나로는 못 나눔)
void roundSlabs(const PlateView::RoundBoss &b, QList<Slab> &out)
{
    const double rm = b.foot ? b.foot->out : b.r + b.footR, thin = 2e-3;       // thin: bossSlabs 의 얇은 띠와 같은 폭
    QList<double> zs;
    const int steps = 60;
    for (int i = 0; i <= steps; ++i)
        zs << b.cz + (2 * i == steps ? 0.0 : -rm * std::cos(M_PI * i / steps));
    for (int i = 0; i < steps; ++i) {
        Slab s;
        s.path = roundSlice(b, 0.5 * (zs.at(i) + zs.at(i + 1)) - b.cz);
        s.z0 = zs.at(i);
        s.z1 = zs.at(i + 1);
        if (!s.path.isEmpty())
            out << s;
        if (i == 0)
            continue;
        Slab t;                                         // 띠 경계에 절단면이 걸릴 때 (축 깊이면 옆모습 그대로)
        t.path = roundSlice(b, zs.at(i) - b.cz);
        t.z0 = zs.at(i) - thin;
        t.z1 = zs.at(i) + thin;
        t.thinBand = true;
        if (!t.path.isEmpty())
            out << t;
    }
}

void bossSlabs(const ExtrudeInfo &b, QList<Slab> &out)
{
    PlateView::RoundBoss rb;
    if ((b.footR > 0.0 || b.topR > 0.0) && PlateView::roundBoss(b, rb)) {
        roundSlabs(rb, out);
        return;
    }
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
    // 띠 경계(고리 꼭짓점 깊이) 바로 위의 얇은 띠 (2026-12-08, 사용자 보고: 측면도 원을 관통 파내기 해도
    //   단면 A-A 에 아무 변화 없음). 원은 가운데 깊이(Z = 0)에 꼭짓점이 있어 띠가 Z = 0 에서 끊기므로,
    //   절단면 Z = 0 을 "사이에 두는" 띠가 하나도 없어 단면 재료 계산(cutMaterial)에서 빠졌음.
    //   맨 앞·맨 뒤 꼭짓점(돌기·파내기의 끝면)은 띠를 넣지 않음 — 끝면이 절단면에 닿기만 하면 단면에 없음.
    const double thin = 2e-3;                           // cutMaterial 의 zTol(1e-3) 보다 넓게
    for (int i = 1; i + 1 < zs.size(); ++i) {
        const double zv = zs.at(i);
        if (zv - zs.first() < thin || zs.last() - zv < thin)
            continue;
        if (zv - zs.at(i - 1) < 1e-9)
            continue;                                   // 같은 깊이 꼭짓점이 여럿이면 한 번만
        const double zm = zv + 1e-7;                    // 꼭짓점을 정확히 지나는 가로선은 교점 짝이 어긋남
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
        s.z0 = zv - thin;
        s.z1 = zv + thin;
        s.cutter = b.cut;
        s.thinBand = true;
        out << s;
    }
}

// 단면 평면에서 두께가 없는 것으로 보는 띠 (mm). 예전엔 0.001 이하를 모두 버려서, 모서리 R 의 첫 꼭짓점이
//   웹 면에서 0.0057 떨어진 리브는 그 사이의 얇은 띠(6 등분 = 0.00095)가 모두 빠지고 리브와 웹이 갈라져
//   여러 부품처럼 보였다 (2026-12-24, 사용자 보고: 리브1.cdb 단면 A-A)
const double kNoThickness = 1e-9;

// 계산 오차(1e-6 이하)만큼 다른 깊이 값을 같은 값으로 맞춘다 (2026-12-24)
//   맞닿은 조각이 4e-16 만 벌어져도 QPainterPath::united 는 떨어진 모양으로 보아 경계선을 남긴다.
//   회전체는 z0·z1 의 가운데가 축선 깊이라 건드리지 않는다.
void weldDepths(QList<Slab> &slabs)
{
    const double weldTol = 1e-6;
    QList<double> values;
    for (int i = 0; i < slabs.size(); ++i)
        if (slabs.at(i).revolve.isEmpty())
            values << slabs.at(i).z0 << slabs.at(i).z1;
    std::sort(values.begin(), values.end());
    // 이웃 값과의 차이가 weldTol 이하로 이어지는 묶음마다 첫 값으로 통일
    QHash<double, double> welded;
    double base = 0.0;
    for (int i = 0; i < values.size(); ++i) {
        if (i == 0 || values.at(i) - values.at(i - 1) > weldTol)
            base = values.at(i);
        welded.insert(values.at(i), base);
    }
    for (int i = 0; i < slabs.size(); ++i)
        if (slabs.at(i).revolve.isEmpty()) {
            slabs[i].z0 = welded.value(slabs.at(i).z0, slabs.at(i).z0);
            slabs[i].z1 = welded.value(slabs.at(i).z1, slabs.at(i).z1);
        }
}

// 기록 uuid 가 묶음 group 에 붙은 돌기·파내기(측면도·보조 투상도·평면도·정면)면 풀어서 info 에.
//   모서리 R·C 조각과 합치기를 끈 돌기(다른 부품)는 false
bool partBoss(MyGraphicsScene *scene, const QStringList &group, const QString &uuid, const SymbolInfo &rec, ExtrudeInfo &info)
{
    const QMap<QString, QVariant> &bp = rec.props;
    if (rec.type != QLatin1String("MechExtrude") ||
        !(bp.value(QStringLiteral("PlateBoss")).toBool() || bp.value(QStringLiteral("PlateFront")).toBool()) ||
        !group.contains(bp.value(QStringLiteral("Host")).toString()))
        return false;
    if (!ExtrudeFeature::resolve(scene, uuid, info) || info.rings.isEmpty() || info.edgeFillet || info.filletPath ||
        info.filletFront)
        return false;
    return info.plateFront || info.merge || info.cut;
}

// 좌·우측면도에서 붙인 것인가 (돌기 방향이 도면 가로)
bool isSideBoss(const ExtrudeInfo &b)
{
    return !b.standalone && !b.plateFront && std::fabs(std::sin(qDegreesToRadians(b.angleDeg))) <= 1e-6;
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
        f.filletFoot = !fi.cut;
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
            ExtrudeInfo bi;
            if (!partBoss(scene, group, it.key(), it.value(), bi))
                continue;                               // 모서리 R 조각·합치기를 끈 돌기(다른 부품) 등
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
            const int before = out.size();
            bossSlabs(bi, out);
            // 위아래(Y) 방향 돌기·파내기 = planFillets 가 평면 조각으로 정확히 그리는 것 (같은 판정)
            const double bang = qDegreesToRadians(bi.angleDeg);
            const bool planExact = !bi.standalone && std::fabs(std::fabs(std::sin(bang)) - 1.0) <= 1e-6;
            PlateView::RoundBoss rb;
            const bool round = PlateView::roundBoss(bi, rb);
            QPainterPath sil;
            if (round) {
                rb.inner = 0.0;                         // 옆에서 보면 안쪽 원은 안 보임
                sil = roundSlice(rb, 0.0);
            }
            for (int k = before; k < out.size(); ++k) {
                out[k].planExact = planExact;
                out[k].planSide = isSideBoss(bi);
                out[k].rib = bi.fromEnd;
                if (round) {
                    out[k].round = bi.uuid;
                    out[k].sil = sil;
                    out[k].silZ = rb.cz;
                }
                all = all.united(out.at(k).path.boundingRect());
            }
        }
    }
    weldDepths(out);
    return true;
}

// Z = z 절단면의 재료 (z 를 사이에 둔 판의 합 − z 를 사이에 둔 빼기 − 구멍 자리)
QPainterPath cutMaterial(MyGraphicsScene *scene, const QString &a, const QList<Slab> &slabs, double z, double tol)
{
    const double zTol = 1e-3;
    QPainterPath m;
    // ① 판 재료 (합친 회전체는 아래 ③에서, 안쪽 모서리 R 조각은 빼기 뒤에)
    for (int i = 0; i < slabs.size(); ++i) {
        const Slab &s = slabs.at(i);
        if (s.cutter || s.filletFoot || !s.revolve.isEmpty() || !(s.z0 < z - zTol && s.z1 > z + zTol))
            continue;
        m = m.isEmpty() ? s.path : m.united(s.path);
    }
    // ② 합친 회전체의 속 빈 공간(구멍)은 같은 묶음의 판도 뚫는다 (2026-12-04, 사용자 요청:
    //   축 높이까지 그린 갈비살 판이 회전체 구멍 안을 막고 있었음)
    if (!m.isEmpty()) {
        const QPainterPath bore = PartPlacement::boreSliceAt(scene, a, z);
        if (!bore.isEmpty())
            m = m.subtracted(bore);
    }
    // ③ 합친 회전체: 이 깊이에서 자른 모양 (축선에서 멀수록 가늚)
    for (int i = 0; i < slabs.size(); ++i) {
        const Slab &s = slabs.at(i);
        if (s.cutter || s.revolve.isEmpty() || !(s.z0 < z - zTol && s.z1 > z + zTol))
            continue;
        const QPainterPath sp = PartPlacement::revolveSliceAt(scene, s.revolve, z);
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
    // ④ 정면도에서 넣은 안쪽 모서리 R 조각 — 빼기를 모두 뺀 뒤에 붙인다 (2026-12-05, 투상8.cdb:
    //   파내기로 생긴 안쪽 모서리의 R 조각이 그 파내기 판 속에 있어 먼저 붙이면 다시 깎여 없어졌음)
    for (int i = 0; i < slabs.size(); ++i) {
        const Slab &s = slabs.at(i);
        if (s.filletFoot && s.z0 < z - zTol && s.z1 > z + zTol)
            m = m.united(s.path);
    }
    const QPainterPath h = holeCuts(scene, a, z, tol, nullptr);
    if (!h.isEmpty())
        m = m.subtracted(h);
    return m;
}

// 단면의 구멍 자리 거울상 꼭짓점 잇기 (2026-12-07, 사용자 요청: 정면 단면 A-A 에서 구멍 자리가 비어 있기만 하고
//   바깥면·턱·안쪽면의 원 모서리 선이 없었음 → "거울상의 마주보는 꼭지점 끼리 연결", 외형선 레이어)
//   절단면 뒤에 남은 구멍 반쪽을 앞에서 보면 구멍 입구·턱·끝의 원 모서리가 축에 수직인 선으로 보인다.
//   구멍 축마다 SectionMirrorLinks 로 축 위·아래 마주보는 꼭짓점을 잇는다. 대상 구멍:
//     · 합친 회전체·원기둥 배치가 판을 뚫은 구멍 (boresOf)
//     · 부품 배치(축·베어링)가 낸 판 구멍 (PlateHole fromSection, 베어링 자리 계단 = 카운터보어)
//     · 절단면이 축선을 벗어나 지나는 도면 안 가로·세로 방향 구멍
//   축선이 절단면 위인 일반 구멍R·구멍P 는 drawCut 이 구멍 단면선(HoleSectionGenerator)으로 그리므로 뺌.
//   holeRegion(구멍 홈 자리)으로 걸러 부품 밖 허공은 잇지 않는다
// 구멍 단면 선(HoleSectionGenerator — 드릴·카운터보어 직선만)으로는 모양을 못 그리는 구멍 (2026-12-08, 사용자 보고:
//   정면 단면에서 측면 구멍 입구를 CHAMFER 하자 구멍 자리 선이 모두 사라짐). 단면 모서리 R·C, 출구 모따기,
//   카운터보어·카운터싱크 테두리 모따기 → 이런 구멍은 drawBoreEdges 가 실제 빼기 모양(cutProfile)의
//   거울상 꼭짓점 잇기로 원 모서리 선을 그린다 (축 중심선만 구멍 단면 선에서)
bool needsProfileEdges(const MyHole &h)
{
    return !h.profileCorners.isEmpty() || h.exitChamfer > 0.0 ||
           (h.edgeChamfer > 0.0 && (h.hasCounterbore || h.hasCountersink));
}

// 절단면 위에 축이 놓인 판 구멍(측면도·평면도에 놓은 구멍R·구멍P) → 회전체 정면 단면과 같은 구멍 단면선
//   (드릴 실선·드릴 끝·탭 나사산 가는 선·카운터보어·중심선, 레이어 = 구멍 설정). 외형선보다 먼저 그려
//   같은 자리 선은 구멍 레이어로 남는다 (사용자 요청 2026-12-02)
void drawHoleSections(IAppContext *ctx, MyGraphicsScene *scene, const QList<PlateHole> &phs, double z, const QTransform &tr,
                      const QPen &pen, const QString &layer, const QString &tag)
{
    const double zTol = 1e-3;
    for (int i = 0; i < phs.size(); ++i) {
        const PlateHole &h = phs.at(i);
        if (h.fromSection || std::fabs(h.entry.z() - z) > zTol || std::fabs(h.dir.z()) > 1e-6 ||
            h.thickness <= 1e-9)
            continue;
        // 단면 모서리 R·C·모따기가 있는 구멍은 구멍 단면 선(직선만) 중 축 중심선만 — 원 모서리 선은
        //   drawBoreEdges 가 실제 빼기 모양으로 그림 (2026-12-08)
        const bool profileEdges = needsProfileEdges(h.hole);
        const QPointF top = tr.map(QPointF(h.entry.x(), h.entry.y()));
        const QList<HoleSectionLine> lines =
            HoleSectionGenerator::buildLines(h.hole, top, h.thickness, QPointF(h.dir.x(), h.dir.y()));
        for (int k = 0; k < lines.size(); ++k) {
            if (profileEdges && lines.at(k).role != HoleSectionLineRole::Center)
                continue;
            const QString hl = HoleSync::layerForSectionRole(h.hole, lines.at(k).role, layer);
            addOutlineItem(ctx, scene, ctx->entityFactory()->createLine(lines.at(k).line,
                                                                       AbstractTool::layerPenFor(ctx, hl)),
                           hl, tag);
        }
        // 막힌 구멍의 입구: 벽 면 외형선을 구멍 입구에서도 이어 닫는다 (회전체 단면처럼 — 사용자 요청 2026-12-02)
        //   입구 폭 = 단면에서 빠진 폭 (드릴 · 카운터보어 · 카운터싱크 중 가장 큰 것).
        //   관통 구멍도 입구 원 모서리(절단면 뒤 반쪽)가 입구 면 위 선으로 보이므로 그린다 (2026-12-08, 사용자 요청 —
        //   예전엔 관통 구멍은 열어 두었음). 출구 쪽은 빈 공간 뒷모서리(drawCutterBackEdges)가 그림
        //   모양 구멍(profileEdges)은 drawBoreEdges 가 입구 선도 그림
        if (!profileEdges) {
            double rm = h.hole.diameter * 0.5;
            if (h.hole.hasCounterbore)
                rm = std::max(rm, h.hole.cbDiameter * 0.5);
            const MyHole cs = h.hole.cutShape();   // 입구 모따기 C 포함
            if (cs.hasCountersink)
                rm = std::max(rm, cs.csDiameter * 0.5);
            const QPointF w(-h.dir.y(), h.dir.x());
            if (rm > 1e-9)
                addOutlineItem(ctx, scene,
                               ctx->entityFactory()->createLine(QLineF(top + w * rm, top - w * rm), pen),
                               layer, tag);
        }
    }
}

void drawBoreEdges(IAppContext *ctx, MyGraphicsScene *scene, const QString &a, double z, const QPainterPath &cut,
                   const QTransform &tr, const QPen &pen, const QString &layer, const QString &tag, double tol)
{
    const double zTol = 1e-3;
    QPainterPath region;                                // 구멍 홈 자리 (판 좌표)
    QList<QLineF> axes;                                 // 구멍 축 (점, 점 + 방향)
    // 같은 축은 한 번만
    struct AxisAdder {
        static void add(QList<QLineF> &list, const QPointF &p, const QPointF &d, double tol)
        {
            for (int i = 0; i < list.size(); ++i) {
                const QPointF q = list.at(i).p1(), e = list.at(i).p2() - list.at(i).p1();
                const double cr = e.x() * d.y() - e.y() * d.x();
                const QPointF w = p - q;
                if (std::fabs(cr) <= 1e-9 && std::fabs(w.x() * e.y() - w.y() * e.x()) <= tol)
                    return;                             // 나란하고 같은 선 위
            }
            list << QLineF(p, p + d);
        }
    };
    // ① 합친 회전체·원기둥 배치 구멍 — 축 = 가로 (y = 축선)
    {
        const QList<PlacedBore> bs = PartPlacement::boresOf(scene, a);
        for (int i = 0; i < bs.size(); ++i) {
            const double dz = z - bs.at(i).z;
            if (std::fabs(dz) >= bs.at(i).r)
                continue;
            const double h = std::sqrt(bs.at(i).r * bs.at(i).r - dz * dz);
            QPainterPath p;
            p.addRect(QRectF(QPointF(bs.at(i).x0, bs.at(i).y - h), QPointF(bs.at(i).x1, bs.at(i).y + h)));
            region = region.isEmpty() ? p : region.united(p);
            AxisAdder::add(axes, QPointF(bs.at(i).x0, bs.at(i).y), QPointF(1.0, 0.0), tol);
        }
    }
    // ② 판 구멍 (holeCuts 의 홈 모양과 같게)
    {
        const double over = std::max(tol, 1e-3);
        const QList<PlateHole> holes = PlateView::holes(scene, a);
        for (int i = 0; i < holes.size(); ++i) {
            const PlateHole &h = holes.at(i);
            if (std::fabs(h.dir.z()) > 1e-6 || h.thickness <= 1e-9)
                continue;                               // 앞뒤(Z) 방향 구멍은 절단면에 원 → 이을 꼭짓점 없음
            if (!h.fromSection && std::fabs(h.entry.z() - z) <= zTol && !needsProfileEdges(h.hole))
                continue;                               // 구멍 단면선으로 이미 그림
            const QPointF e(h.entry.x(), h.entry.y()), d(h.dir.x(), h.dir.y()), w(-h.dir.y(), h.dir.x());
            const double len = h.hole.throughHole ? h.thickness : std::min(h.hole.depth, h.thickness);
            bool any = false;
            for (int part = 0; part < 2; ++part) {
                double r = h.hole.diameter * 0.5, l1 = len;
                if (part == 1) {
                    if (!h.hole.hasCounterbore || h.hole.cbDiameter <= h.hole.diameter || h.hole.cbDepth <= 0.0)
                        break;
                    r = h.hole.cbDiameter * 0.5;
                    l1 = std::min(h.hole.cbDepth, len);
                }
                const double dzc = z - h.entry.z();
                if (std::fabs(dzc) >= r - 1e-9)
                    continue;
                const double hw = std::sqrt(r * r - dzc * dzc);
                const double endOver = (part == 0 && h.hole.throughHole) ? over : 0.0;
                QPolygonF slot;
                slot << e - d * over + w * hw << e + d * (l1 + endOver) + w * hw << e + d * (l1 + endOver) - w * hw
                     << e - d * over - w * hw;
                QPainterPath sp;
                sp.addPolygon(slot);
                sp.closeSubpath();
                region = region.isEmpty() ? sp : region.united(sp);
                any = true;
            }
            // 입구·출구 모따기 C, 단면 모서리 R·C 는 드릴·카운터보어 지름보다 넓게 벌어지므로 (2026-12-08, 사용자 보고:
            //   단면 A-A 에서 모따기 바깥 원 모서리 선 — 판 바깥면 위 세로선 — 이 빠졌음) 구멍 빼기 모양(cutProfile) 전체도
            //   구멍 홈 자리에 더한다. (t, r) → e + d·t ± w·√(r² − dz²)
            if (any) {
                const double dzc = z - h.entry.z();
                const std::vector<QPointF> prof = HoleFeature::cutProfile(h.hole, h.thickness, over);
                if (prof.size() >= 3) {
                    QPolygonF poly;
                    for (size_t k = 0; k < prof.size(); ++k) {
                        const double r = prof[k].y();
                        poly << e + d * prof[k].x() + w * std::sqrt(std::max(0.0, r * r - dzc * dzc));
                    }
                    for (size_t k = prof.size(); k-- > 0;) {
                        const double r = prof[k].y();
                        poly << e + d * prof[k].x() - w * std::sqrt(std::max(0.0, r * r - dzc * dzc));
                    }
                    QPainterPath pp;
                    pp.addPolygon(poly);
                    pp.closeSubpath();
                    region = region.united(pp);
                }
            }
            if (any)
                AxisAdder::add(axes, e, d, tol);
        }
    }
    if (axes.isEmpty() || cut.isEmpty())
        return;
    // (아래는 구멍 축마다 거울상 꼭짓점 잇기)
    // 구멍 홈은 입구 밖으로 조금 내밀었으므로 경계에서 조금 넓혀 거름 (경계 위 표본이 빠지지 않게)
    QPainterPathStroker grow;
    grow.setWidth(4.0 * std::max(tol, 1e-3));
    const QPainterPath holeRegion = region.united(grow.createStroke(region));
    QSet<QString> done;
    for (int i = 0; i < axes.size(); ++i) {
        const QList<QLineF> ls = SectionMirrorLinks::links(cut, axes.at(i).p1(), axes.at(i).p2() - axes.at(i).p1(),
                                                           holeRegion, tol);
        for (int k = 0; k < ls.size(); ++k) {
            const QLineF ln(tr.map(ls.at(k).p1()), tr.map(ls.at(k).p2()));
            const QString key = QStringLiteral("%1,%2,%3,%4")
                                    .arg(qRound64(std::min(ln.x1(), ln.x2()) / tol))
                                    .arg(qRound64(std::min(ln.y1(), ln.y2()) / tol))
                                    .arg(qRound64(std::max(ln.x1(), ln.x2()) / tol))
                                    .arg(qRound64(std::max(ln.y1(), ln.y2()) / tol));
            if (done.contains(key))
                continue;
            done.insert(key);
            addOutlineItem(ctx, scene, ctx->entityFactory()->createLine(ln, pen), layer, tag);
        }
    }
}

// 점 p 에서 고리들(꺾은선) 까지의 가장 가까운 거리
double distToRings(const QList<QPolygonF> &rings, const QPointF &p)
{
    double best = 1e300;
    for (int r = 0; r < rings.size(); ++r) {
        const QPolygonF &g = rings.at(r);
        const int n = g.size();
        for (int k = 0; k < n; ++k) {
            const QPointF a = g.at(k), b = g.at((k + 1) % n);
            const QPointF ab = b - a, ap = p - a;
            const double l2 = ab.x() * ab.x() + ab.y() * ab.y();
            double t = l2 > 1e-18 ? (ap.x() * ab.x() + ap.y() * ab.y()) / l2 : 0.0;
            t = std::clamp(t, 0.0, 1.0);
            const QPointF q = a + ab * t;
            best = std::min(best, std::hypot(p.x() - q.x(), p.y() - q.y()));
        }
    }
    return best;
}

// 깊이 zb 바로 뒤(−Z 쪽)에 재료가 있나: 그 깊이를 덮는 판 조각이 점을 품고, 같은 깊이의 다른 빼기(skip 제외)가 그 점을 비우지 않음
bool materialBehind(const QList<Slab> &slabs, int skip, double zb, const QPointF &q, double zTol)
{
    bool solid = false;
    for (int i = 0; i < slabs.size() && !solid; ++i) {
        const Slab &k = slabs.at(i);
        if (k.cutter || !k.revolve.isEmpty())
            continue;
        solid = k.z0 < zb - zTol && k.z1 >= zb - zTol && k.path.contains(q);
    }
    if (!solid)
        return false;
    for (int i = 0; i < slabs.size(); ++i) {
        const Slab &c = slabs.at(i);
        if (i == skip || !c.cutter)
            continue;
        if (c.z0 < zb - zTol && c.z1 > zb - zTol && c.path.contains(q))
            return false;
    }
    return true;
}

// 점 q 를 지나는 깊이(Z) 기둥에서 절단면 z 뒤(−Z 쪽)의 가장 가까운 재료 깊이 (없으면 false)
//   재료 = 판 조각(빼기 아님·회전체 아님)의 [z0, z1] 합 − 빼기 조각의 [z0, z1] 합 (q 를 품은 것만)
bool nearestBehind(const QList<Slab> &slabs, double z, const QPointF &q, double &depth)
{
    QList<QPair<double, double>> mat, cut;
    for (int i = 0; i < slabs.size(); ++i) {
        const Slab &k = slabs.at(i);
        if (!k.revolve.isEmpty() || k.z0 >= z || !k.path.contains(q))
            continue;
        (k.cutter ? cut : mat) << qMakePair(k.z0, std::min(k.z1, z));
    }
    // 위에서(절단면 쪽)부터 내려가며 빼기에 덮이지 않은 첫 재료 깊이
    double best = -1e300;
    for (int i = 0; i < mat.size(); ++i) {
        double top = mat.at(i).second;
        const double bot = mat.at(i).first;
        // 빼기 구간이 top 을 덮으면 그 빼기 아래 끝으로 내림 (겹친 빼기가 여럿이면 되풀이)
        bool moved = true;
        while (moved && top > bot) {
            moved = false;
            for (int c = 0; c < cut.size(); ++c)
                if (cut.at(c).first < top - 1e-9 && cut.at(c).second >= top - 1e-9) {
                    top = cut.at(c).first;
                    moved = true;
                }
        }
        if (top > bot + 1e-9)
            best = std::max(best, top);
    }
    if (best < -1e299)
        return false;
    depth = best;
    return true;
}

// 절단면을 지나는 빼기(가운데 빈 공간 등)의 뒷바닥 모서리 (2026-12-08, 사용자 보고: 정면 단면 A-A 에서 아래로 열린
//   빈 공간의 뒤쪽 아래 모서리 — 빈 공간 뒷벽과 바닥면이 만나는 선 — 이 빠졌음)
//   빼기 조각 s 가 절단면 z 를 지나면(s.z0 < z < s.z1) 그 뒷면(깊이 s.z0) 윤곽 중
//     · 안쪽 바로 뒤에 재료가 있고 (뒷바닥이 있음)
//     · 절단면 잘린 모양(cut) 안이나 그 경계 위가 아니며 (가려짐 · 이미 그린 선)
//     · 절단면과 뒷면 사이의 다른 판 조각에 가리지 않은 부분만 실선으로
//   좌표는 판 좌표 (그릴 때 tr 로 단면도 자리로)
void drawCutterBackEdges(IAppContext *ctx, MyGraphicsScene *scene, const QList<Slab> &slabs, double z,
                         const QPainterPath &cut, const QTransform &tr, const QPen &pen, const QString &layer,
                         const QString &tag, double tol)
{
    const double zTol = 1e-3;
    const QList<QPolygonF> cutRings = pathRings(cut, tol);
    const double onTol = std::max(10.0 * tol, 1e-3);     // 잘린 모양 경계 위 = 이미 그린 선
    const double eps = std::max(10.0 * tol, 0.01);       // 윤곽 안쪽·바깥쪽 표본 거리
    for (int si = 0; si < slabs.size(); ++si) {
        const Slab &s = slabs.at(si);
        if (!s.cutter || !s.revolve.isEmpty() || !(s.z0 < z - zTol && s.z1 > z + zTol))
            continue;
        const QList<QPolygonF> rings = pathRings(s.path, tol);
        for (int r = 0; r < rings.size(); ++r) {
            const QPolygonF &g = rings.at(r);
            const int n = g.size();
            for (int k = 0; k < n; ++k) {
                const QPointF a = g.at(k), b = g.at((k + 1) % n);
                const double len = std::hypot(b.x() - a.x(), b.y() - a.y());
                if (len < 1e-6)
                    continue;
                const QPointF dir = (b - a) / len;
                QPointF nin(-dir.y(), dir.x());          // 빼기 안쪽 방향
                const QPointF mid = (a + b) * 0.5;
                if (!s.path.contains(mid + nin * eps))
                    nin = -nin;
                // 표본마다 보이나 → 이어지는 구간을 선 하나로
                const int ns = std::clamp(int(len / 0.5), 8, 400);
                int runStart = -1;
                for (int j = 0; j <= ns; ++j) {
                    bool vis = false;
                    if (j < ns) {
                        const QPointF p = a + (b - a) * ((j + 0.5) / ns);
                        const QPointF in = p + nin * eps;
                        vis = distToRings(cutRings, p) > onTol && !cut.contains(p) &&
                              materialBehind(slabs, si, s.z0, in, zTol);
                        // 빼기 윤곽 양쪽의 뒤 재료 깊이가 다르면 그 윤곽은 보이는 모서리 (2026-12-08, 사용자 보고:
                        //   측면도 원 관통 파내기 — 벽 바깥면과 구멍 원통이 만나는 선이 단면 A-A 에 없었음.
                        //   바깥은 뒤가 비었고 안쪽은 구멍 원통 면이 보임)
                        if (!vis && distToRings(cutRings, p) > onTol && !cut.contains(p)) {
                            double dIn = 0.0, dOut = 0.0;
                            const bool hIn = nearestBehind(slabs, z, in, dIn);
                            const bool hOut = nearestBehind(slabs, z, p - nin * eps, dOut);
                            vis = (hIn != hOut) || (hIn && std::fabs(dIn - dOut) > 1e-3);
                        }
                        // (절단면과 뒷면 사이는 이 빼기가 비운 자리라 앞을 가리는 판이 없음 —
                        //  판 조각으로 가림 판정을 하면 이 빼기가 파낸 판 자신에 가려져 선이 빠졌음)
                    }
                    if (vis && runStart < 0)
                        runStart = j;
                    if (!vis && runStart >= 0) {
                        const QPointF p0 = a + (b - a) * (double(runStart) / ns);
                        const QPointF p1 = a + (b - a) * (double(j) / ns);
                        runStart = -1;
                        if (std::hypot(p1.x() - p0.x(), p1.y() - p0.y()) > onTol)
                            addOutlineItem(ctx, scene, ctx->entityFactory()->createLine(QLineF(tr.map(p0), tr.map(p1)), pen),
                                           layer, tag);
                    }
                }
            }
        }
    }
}
} // namespace

void BoolMenu::bossBands(const ExtrudeInfo &boss, QList<QPainterPath> &paths, QList<double> &z0s, QList<double> &z1s)
{
    QList<Slab> slabs;
    bossSlabs(boss, slabs);
    for (int i = 0; i < slabs.size(); ++i) {
        if (slabs.at(i).thinBand)
            continue;
        paths << slabs.at(i).path;
        z0s << slabs.at(i).z0;
        z1s << slabs.at(i).z1;
    }
}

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
    // 제자리 정면 단면([정면 단면으로 보기])이면 하우징 원본 선·해칭 위에 또 그리지 않음 (다른 자리의 단면도는 그대로 다 그림)
    const bool inPlace = tag == outlineTag(a) && offset.isNull();
    const OutlineCoverScope coverScope(inPlace);
    if (inPlace)
        collectOutlineCover(scene, a, layer);

    // ① 잘린 면 = 외형 + 해칭 (가장 앞)
    QPainterPath shown;                                 // 지금까지 그린(앞쪽) 모양 — 뒤 판 모서리를 가림
    QList<QPolygonF> shownRings;
    bool drew = false;
    const QPainterPath cut = cutMaterial(scene, a, slabs, z, tol);
    if (!cut.isEmpty()) {
        shown = tr.map(cut);
        shownRings = pathRings(shown, tol);
        drawHoleSections(ctx, scene, PlateView::holes(scene, a), z, tr, pen, layer, tag);   // 외형선보다 먼저
        for (int r = 0; r < shownRings.size(); ++r)
            drawRing(ctx, scene, shownRings.at(r), circles, pen, layer, tag);
        // 하우징 구멍(합친 회전체·원기둥 배치가 뚫은 구멍)의 뒤쪽 원 모서리 — 외형선 레이어 (2026-12-07)
        drawBoreEdges(ctx, scene, a, z, cut, tr, pen, layer, tag, tol);
        // 절단면을 지나는 빼기(빈 공간)의 뒷바닥 모서리 (2026-12-08)
        drawCutterBackEdges(ctx, scene, slabs, z, cut, tr, pen, layer, tag, tol);
        addSectionHatch(ctx, scene, shownRings, layer, tag);
        drew = !shownRings.isEmpty();
    }
    // ② 절단면 뒤(−Z 쪽)에 있는 판: 앞면(윗면 Z) 높이가 큰 것부터 — 앞쪽 모양에 가리지 않은 모서리만 실선
    //   (보는 쪽 = +Z 에서 −Z 로. 절단면보다 앞에만 있는 판은 잘려 나가 안 보임)
    // 원형 돌기: 절단면 뒤 부분은 옆모습 한 장 (2026-12-28 — 원을 나눈 깊이 띠마다 세로선이 그려져 빗살처럼 보였음).
    //   축이 절단면보다 뒤면 옆모습이 다 보이고, 앞이면 남은 부분은 모두 잘린 면 뒤에 가려짐
    {
        QSet<QString> done;
        for (int i = slabs.size() - 1; i >= 0; --i) {
            if (slabs.at(i).round.isEmpty() || slabs.at(i).z1 > z + zTol)
                continue;
            const Slab s = slabs.takeAt(i);
            if (s.silZ >= z - zTol || done.contains(s.round))
                continue;
            done.insert(s.round);
            Slab one;
            one.path = s.sil;
            one.z0 = s.silZ - 2.0 * zTol;
            one.z1 = s.silZ;
            slabs << one;
        }
    }
    // 리브(안쪽에서 시작하는 돌기)는 보스 옆에 붙으므로, 절단면이 보스를 지나면 보스 단면 안(재료·구멍 벽)에 가려진다
    //   — 빼지 않으면 리브의 깊이 띠들이 보스 구멍 안에 빗살처럼 보였음 (2026-12-24)
    {
        QPainterPath body;                              // 이 깊이에서 자른 합친 회전체 (속을 메움)
        for (int i = 0; i < slabs.size(); ++i)
            if (!slabs.at(i).revolve.isEmpty() && !slabs.at(i).cutter)
                body = body.united(PartPlacement::revolveFilledSliceAt(scene, slabs.at(i).revolve, z));
        for (int i = 0; i < slabs.size() && !body.isEmpty(); ++i)
            if (slabs.at(i).rib && slabs.at(i).z1 <= z + zTol)
                slabs[i].path = slabs.at(i).path.subtracted(body);
    }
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

// ── 단면 평면 (2026-12-04, 사용자 요청: 정면도에서 단면선을 지정하여 단면 평면 생성) ─────────────────────────────
//   정면도 높이 y 의 가로 평면으로 자르고 위에서 내려다본 모양. 좌표 = (X, Z) — X = 도면 X, Z = 깊이(+ = 앞)
namespace {
// 정면 모양 path 를 가로선 y 가 지나는 X 구간들 (얇은 띠와 겹친 조각의 X 범위를 합침)
QList<QPair<double, double>> xIntervalsAt(const QPainterPath &path, double y, double tol)
{
    QList<QPair<double, double>> out;
    const QRectF bb = path.boundingRect();
    if (path.isEmpty() || y <= bb.top() + tol || y >= bb.bottom() - tol)
        return out;
    QPainterPath strip;
    strip.addRect(QRectF(bb.left() - 1.0, y - tol, bb.width() + 2.0, 2.0 * tol));
    const QList<QPolygonF> polys = path.intersected(strip).toFillPolygons();
    for (int i = 0; i < polys.size(); ++i) {
        const QRectF r = polys.at(i).boundingRect();
        if (r.width() > tol)
            out << qMakePair(r.left(), r.right());
    }
    std::sort(out.begin(), out.end());
    // 겹치거나 닿은 구간은 하나로
    QList<QPair<double, double>> merged;
    for (int i = 0; i < out.size(); ++i) {
        if (!merged.isEmpty() && out.at(i).first <= merged.last().second + tol)
            merged.last().second = std::max(merged.last().second, out.at(i).second);
        else
            merged << out.at(i);
    }
    return merged;
}

// X 구간들 × 깊이 [z0, z1] 사각들 (평면 좌표)
QPainterPath intervalRects(const QList<QPair<double, double>> &xs, double z0, double z1)
{
    QPainterPath p;
    for (int i = 0; i < xs.size(); ++i)
        p.addRect(QRectF(xs.at(i).first, z0, xs.at(i).second - xs.at(i).first, z1 - z0));
    return p.simplified();
}

// 정면 모양 path 중 높이 y 아래 부분을 위에서 본 그림자 X 구간들 + 그 부분의 가장 높은 곳
QList<QPair<double, double>> shadowBelow(const QPainterPath &path, double y, double tol, double &top)
{
    QList<QPair<double, double>> out;
    const QRectF bb = path.boundingRect();
    top = bb.top();
    if (path.isEmpty() || y <= bb.top() + tol)
        return out;
    QPainterPath below;
    below.addRect(QRectF(bb.left() - 1.0, bb.top() - 1.0, bb.width() + 2.0, std::min(y, bb.bottom()) - bb.top() + 1.0));
    const QPainterPath part = path.intersected(below);
    if (part.isEmpty())
        return out;
    top = std::min(y, part.boundingRect().bottom());
    const QList<QPolygonF> polys = part.toFillPolygons();
    for (int i = 0; i < polys.size(); ++i) {
        const QRectF r = polys.at(i).boundingRect();
        if (r.width() > tol && r.height() > tol)
            out << qMakePair(r.left(), r.right());
    }
    std::sort(out.begin(), out.end());
    QList<QPair<double, double>> merged;
    for (int i = 0; i < out.size(); ++i) {
        if (!merged.isEmpty() && out.at(i).first <= merged.last().second + tol)
            merged.last().second = std::max(merged.last().second, out.at(i).second);
        else
            merged << out.at(i);
    }
    return merged;
}

// 절단면 아래 같은 높이(윗면)의 그림자 모음 — 높은 것부터 그림
struct PlanLevel {
    double top = 0.0;
    QPainterPath shadow;   // 평면 좌표 (X, Z)
};
bool planLevelHigher(const PlanLevel &p, const PlanLevel &q) { return p.top > q.top; }

// 합친 회전체 배치의 축선 높이 oy·깊이 oz (Slab 의 z0~z1 = 축선 깊이 ± 최대 반지름)
double revolveAxisY(MyGraphicsScene *scene, const QString &placement)
{
    return scene->symbolRegistry()->symbolInfo(placement).props.value(QStringLiteral("oy")).toDouble();
}

// 높이 y 평면에 걸린 구멍 자리 (평면 좌표 X, Z) — 구멍 축 방향별로
//   · 앞·뒤에서 Z 방향으로 판 구멍: X 폭 2·√(r² − dy²) × 구멍 깊이
//   · 도면 안 가로 방향 구멍: 구멍 길이 × Z 폭 2·√(r² − dy²)
//   · 도면 안 세로 방향 구멍: 평면이 구멍 길이 안이면 원 (카운터보어 깊이 안이면 큰 원)
//   (비스듬한 방향 구멍은 아직 빼지 않음)
QPainterPath planHoleCuts(MyGraphicsScene *scene, const QString &a, double y, double tol)
{
    QPainterPath out;
    const double over = std::max(tol, 1e-3);
    const QList<PlateHole> holes = PlateView::holes(scene, a);
    for (int i = 0; i < holes.size(); ++i) {
        const PlateHole &h = holes.at(i);
        const double len = h.hole.throughHole ? h.thickness : std::min(h.hole.depth, h.thickness);
        if (len <= 1e-9)
            continue;
        const double rMain = h.hole.diameter * 0.5;
        const bool hasCb = h.hole.hasCounterbore && h.hole.cbDiameter > h.hole.diameter && h.hole.cbDepth > 0.0;
        const double rCb = hasCb ? h.hole.cbDiameter * 0.5 : 0.0;
        const double lenCb = hasCb ? std::min(h.hole.cbDepth, len) : 0.0;
        QPainterPath p;
        if (std::fabs(h.dir.z()) > 0.5) {
            // Z 방향 구멍: 입구 (x, y), 깊이 방향 sgn
            const double sgn = h.dir.z() > 0.0 ? 1.0 : -1.0;
            const double dy = y - h.entry.y();
            for (int part = 0; part < 2; ++part) {
                const double r = part == 0 ? rMain : rCb, l = part == 0 ? len : lenCb;
                if (r <= 1e-9 || std::fabs(dy) >= r - 1e-9)
                    continue;
                const double hw = std::sqrt(r * r - dy * dy);
                const double za = h.entry.z() - sgn * over;
                const double zb = h.entry.z() + sgn * (l + ((part == 0 && h.hole.throughHole) ? over : 0.0));
                p.addRect(QRectF(h.entry.x() - hw, std::min(za, zb), 2.0 * hw, std::fabs(zb - za)));
            }
        } else if (std::fabs(h.dir.z()) <= 1e-6 && std::fabs(h.dir.y()) <= 1e-6) {
            // 도면 안 가로 구멍 (축선 깊이 entry.z)
            const double sx = h.dir.x() > 0.0 ? 1.0 : -1.0;
            const double dy = y - h.entry.y();
            for (int part = 0; part < 2; ++part) {
                const double r = part == 0 ? rMain : rCb, l = part == 0 ? len : lenCb;
                if (r <= 1e-9 || std::fabs(dy) >= r - 1e-9)
                    continue;
                const double hw = std::sqrt(r * r - dy * dy);
                const double xa = h.entry.x() - sx * over;
                const double xb = h.entry.x() + sx * (l + ((part == 0 && h.hole.throughHole) ? over : 0.0));
                p.addRect(QRectF(std::min(xa, xb), h.entry.z() - hw, std::fabs(xb - xa), 2.0 * hw));
            }
        } else if (std::fabs(h.dir.z()) <= 1e-6 && std::fabs(h.dir.x()) <= 1e-6) {
            // 도면 안 세로 구멍: 평면이 지나는 깊이 t
            const double t = (y - h.entry.y()) / (h.dir.y() > 0.0 ? 1.0 : -1.0);
            double r = 0.0;
            if (t > -over && t < len + over)
                r = rMain;
            if (hasCb && t > -over && t < lenCb)
                r = rCb;
            if (r > 1e-9)
                p.addEllipse(QPointF(h.entry.x(), h.entry.z()), r, r);
        }
        if (!p.isEmpty())
            out = out.isEmpty() ? p : out.united(p);
    }
    return out;
}

// 위아래(Y)로 뻗은 모서리 R (평면도·단면 평면에서 넣은 R, 2026-12-04) — 평면 좌표 조각 + 높이 범위
struct PlanFillet {
    QPainterPath piece;      // 평면 좌표 (X, Z) R 조각 (안쪽 = 붙임 / 바깥 = 깎기)
    double y0 = 0.0, y1 = 0.0;   // 모서리가 뻗은 도면 Y 범위
    bool cut = false;
    SketchCircle circle;     // R 호 (평면 좌표) — 외형 꺾은선을 호로 되살림
    // 기운 모서리 R (2026-12-24): piece·circle = 절단 높이에서의 조각, low·lowCircle = 아래 끝(위에서 보이는 바깥 모서리)
    bool lean = false;
    bool foot = false;       // 아래에 각진 발이 남음 → 아래 끝 모서리는 각진 그대로
    QPainterPath low;
    SketchCircle lowCircle;
    // 바닥 R 이 세로 R 을 따라 도는 끝 (PlateView::flareWrapOf): 벽 끝 바깥의 바닥 R 자리 (평면 좌표) — 접선 선이라 그리지 않음
    QRectF flareRect;
    QPointF tipOut, tipIn;   // low 의 꼭짓점 바로 바깥·바로 안쪽 점 — 그림자가 이 모서리로 끝나는지 확인
};

// 기운 모서리 R 의 법선 위치 w 에서의 조각과 타원호 (평면 좌표 X, Z)
void leanPieceAt(const ExtrudeInfo &b, double ux, double w, QPainterPath &piece, SketchCircle &sc)
{
    const double s = b.filletS + b.leanS * (w - b.x0), z = b.filletZ + b.leanZ * (w - b.x0);
    const double rs = b.filletR * std::sqrt(1.0 + b.leanS * b.leanS), rz = b.filletR * std::sqrt(1.0 + b.leanZ * b.leanZ);
    const QPolygonF ring = PlateView::leanRing(s, z, b.filletDs, b.filletDz, rs, rz, 0.05);
    QPolygonF g;
    for (int k = 0; k < ring.size(); ++k)
        g << QPointF(b.a0.x() + ux * ring.at(k).x(), ring.at(k).y());
    piece = QPainterPath();
    piece.addPolygon(g);
    piece.closeSubpath();
    sc.c = QPointF(b.a0.x() + ux * (s + b.filletDs * rs), z + b.filletDz * rz);
    sc.r = rs;
    sc.ry = rz;
}

// y = 절단 높이 (기운 모서리 R 은 높이마다 자리가 다름)
QList<PlanFillet> planFillets(MyGraphicsScene *scene, const QString &a, double y)
{
    QList<PlanFillet> out;
    const QList<ExtrudeInfo> bs = PlateView::bosses(scene, a);
    for (int i = 0; i < bs.size(); ++i) {
        const ExtrudeInfo &b = bs.at(i);
        if (b.filletLean) {                             // 기운 모서리 R (리브·웹 빗변 모서리)
            const double la = qDegreesToRadians(b.angleDeg);
            if (std::fabs(std::fabs(std::sin(la)) - 1.0) > 1e-6)
                continue;
            const double ny = std::sin(la) > 0.0 ? 1.0 : -1.0;   // n = (0, ny), u = (−ny, 0)
            PlanFillet lf;
            lf.cut = true;
            lf.lean = true;
            const double ya = b.a0.y() + ny * b.x0, yb = b.a0.y() + ny * b.x1;
            lf.y0 = std::min(ya, yb);
            lf.y1 = std::max(ya, yb);
            leanPieceAt(b, -ny, std::clamp((y - b.a0.y()) * ny, b.x0, b.x1), lf.piece, lf.circle);
            // 위에서 보이는 끝 모서리: 올라갈수록 안으로 들어가는 빗면(리브)이면 아래 끝, 밖으로 나가는 빗면이면 위 끝(또는 절단 높이)
            const bool inward = (b.leanS * b.filletDs + b.leanZ * b.filletDz) * ny > 0.0;
            const double wEnd = inward ? (lf.y0 - b.a0.y()) * ny : std::clamp((y - b.a0.y()) * ny, b.x0, b.x1);
            leanPieceAt(b, -ny, wEnd, lf.low, lf.lowCircle);
            lf.foot = inward && b.leanFoot;
            const double es = b.filletS + b.leanS * (wEnd - b.x0), ez = b.filletZ + b.leanZ * (wEnd - b.x0);
            lf.tipOut = QPointF(b.a0.x() - ny * (es - b.filletDs * 0.1), ez - b.filletDz * 0.1);
            lf.tipIn = QPointF(b.a0.x() - ny * (es + b.filletDs * 0.1), ez + b.filletDz * 0.1);
            out << lf;
            continue;
        }
        // 위아래 방향 모서리 R + 평면도·단면 평면에 그린 돌기·파내기 (2026-12-05, 사용자 요청: 단면 평면에서
        //   구멍·파내기·돌출) — 돌기·파내기도 같은 평면 좌표 조각 + 높이 범위라 단면 평면에 똑같이 그림
        const bool fillet = b.edgeFillet && b.filletR > 1e-9;
        const bool boss = b.plateBoss && !b.edgeFillet;
        if ((!fillet && !boss) || b.filletPath || b.filletFront || b.plateFront || b.standalone || b.rings.isEmpty())
            continue;
        const double ang = qDegreesToRadians(b.angleDeg);
        if (std::fabs(std::fabs(std::sin(ang)) - 1.0) > 1e-6)
            continue;                                   // 모서리가 Y 방향이 아님
        const QPointF n(std::cos(ang), std::sin(ang)), u(-n.y(), n.x());
        // 조각 점 = a0 + u·s + n·w, 깊이 Z → 평면 좌표 (a0.x + u.x·s, Z)
        PlanFillet pf;
        for (int r = 0; r < b.rings.size(); ++r) {
            QPolygonF g;
            for (int k = 0; k < b.rings.at(r).size(); ++k)
                g << QPointF(b.a0.x() + u.x() * b.rings.at(r).at(k).x(), b.rings.at(r).at(k).y());
            QPainterPath gp;
            gp.addPolygon(g);
            gp.closeSubpath();
            pf.piece = pf.piece.isEmpty() ? gp : pf.piece.united(gp);
        }
        // 절단 높이가 바닥 R·윗변 R 을 지나면 그 높이의 굵기로 (2026-12-28 — 전에는 R 없는 굵기로 잘렸음)
        PlateView::RoundBoss rb;
        const double wy = (y - b.a0.y()) * n.y();
        if (boss && (b.footR > 0.0 || b.topR > 0.0) && wy > b.x0 && wy < b.x1 && PlateView::roundBoss(b, rb)) {
            QPainterPath gp;
            if (rb.foot && wy < rb.foot->wTop) {
                const QPolygonF lv = PlateView::footLevel(*rb.foot, rb.r, wy);
                QPolygonF g;
                for (int k = 0; k < lv.size(); ++k)
                    g << QPointF(b.a0.x() + u.x() * (rb.cs + lv.at(k).x()), rb.cz + lv.at(k).y());
                gp.addPolygon(g);
                gp.closeSubpath();
            } else {
                double rw = 0.0;
                if (!rb.foot && rb.footR > 0.0 && wy < rb.base + rb.footR) {
                    const double t = std::min(rb.footR, rb.base + rb.footR - wy);
                    rw = rb.r + rb.footR - std::sqrt(std::max(0.0, rb.footR * rb.footR - t * t));
                } else if (rb.topR > 0.0 && wy > rb.top - rb.topR) {
                    const double t = wy - (rb.top - rb.topR);
                    rw = rb.r - rb.topR + std::sqrt(std::max(0.0, rb.topR * rb.topR - t * t));
                }
                if (rw > 1e-6) {
                    const QPointF c(b.a0.x() + u.x() * rb.cs, rb.cz);
                    QPolygonF g;                        // 72 각 — 아래 circle 로 원을 되살림
                    for (int k = 0; k < 72; ++k)
                        g << c + QPointF(rw * std::cos(M_PI * k / 36.0), rw * std::sin(M_PI * k / 36.0));
                    gp.addPolygon(g);
                    gp.closeSubpath();
                    pf.circle.c = c;
                    pf.circle.r = rw;
                }
            }
            if (!gp.isEmpty()) {
                if (rb.inner > 0.0) {
                    QPainterPath hole;
                    hole.addEllipse(QPointF(b.a0.x() + u.x() * rb.cs, rb.cz), rb.inner, rb.inner);
                    gp = gp.subtracted(hole);
                }
                pf.piece = gp;
            }
        }
        const double ya = b.a0.y() + n.y() * b.x0, yb = b.a0.y() + n.y() * b.x1;
        pf.y0 = std::min(ya, yb);
        pf.y1 = std::max(ya, yb);
        pf.cut = b.cut;
        if (fillet && !b.filletChamfer) {               // R 호 (돌기·파내기·모서리 C 는 없음)
            pf.circle.c = QPointF(b.a0.x() + u.x() * (b.filletS + b.filletDs * b.filletR), b.filletZ + b.filletDz * b.filletR);
            pf.circle.r = b.filletR;
        }
        PlateView::FlareWrap fw;
        if (fillet && PlateView::flareWrapOf(scene, b, fw)) {
            const double xw = b.a0.x() + u.x() * b.filletS, xf = xw - u.x() * b.filletDs * fw.flare;
            pf.flareRect = QRectF(QPointF(xw, fw.z0), QPointF(xf, fw.z1)).normalized();
        }
        out << pf;
    }
    return out;
}

// ── 좌·우측면도에서 붙인 돌기·파내기를 단면 평면에 정확히 (2026-12-24, 사용자 요청: 리브 끝 계단 선 고치기) ──
//   예전엔 비스듬한 변을 깊이 6 등분 띠로 바꿔 그려, 절단 높이의 리브 끝이 최대 띠 하나만큼 어긋나고
//   절단면 아래 빗면에 띠마다 가로선이 생겼다. → 측면 모양(높이 Y × 깊이 Z)을 높이 y 로 바로 자른다.
struct SideBoss {
    double xa = 0.0, xb = 0.0;      // 도면 X 범위
    QList<QPolygonF> rings;         // 측면 모양: 점 = (깊이 Z, 높이 Y)
    bool cut = false;
    // 둘레 R 이 있는 원형 돌기 (2026-12-28): X 범위가 높이마다 달라 옆모습으로 자름. round = 평면 좌표(X, Z)로 옮긴 돌기
    bool hasRound = false;
    PlateView::RoundBoss round;
    double yc = 0.0;                // 돌기 축의 높이
};

// 깊이 값을 판·띠의 깊이 값과 맞춤 (계산 오차 1e-6 이하) — 맞닿은 면이 갈라지지 않게 (weldDepths 와 같은 기준)
double snapDepth(const QList<Slab> &slabs, double z)
{
    for (int i = 0; i < slabs.size(); ++i) {
        const Slab &s = slabs.at(i);
        if (!s.revolve.isEmpty() || s.planSide)
            continue;
        if (std::fabs(s.z0 - z) <= 1e-6)
            return s.z0;
        if (std::fabs(s.z1 - z) <= 1e-6)
            return s.z1;
    }
    return z;
}

QList<SideBoss> sideBosses(MyGraphicsScene *scene, const QString &a, const QList<Slab> &slabs)
{
    QList<SideBoss> out;
    const QStringList group = groupMembers(scene, a);
    const QMap<QString, SymbolInfo> &recs = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = recs.constBegin(); it != recs.constEnd(); ++it) {
        ExtrudeInfo b;
        if (!partBoss(scene, group, it.key(), it.value(), b) || !isSideBoss(b))
            continue;
        // 돌기 점 = a0 + n·w + u·s, n = (±1, 0), u = (0, ±1)
        const double sg = std::cos(qDegreesToRadians(b.angleDeg)) > 0.0 ? 1.0 : -1.0;
        SideBoss sb;
        sb.xa = std::min(b.a0.x() + sg * b.x0, b.a0.x() + sg * b.x1);
        sb.xb = std::max(b.a0.x() + sg * b.x0, b.a0.x() + sg * b.x1);
        sb.cut = b.cut;
        for (int r = 0; r < b.rings.size(); ++r) {
            QPolygonF g;
            for (int k = 0; k < b.rings.at(r).size(); ++k)
                g << QPointF(snapDepth(slabs, b.rings.at(r).at(k).y()), b.a0.y() + sg * b.rings.at(r).at(k).x());
            sb.rings << g;
        }
        if ((b.footR > 0.0 || b.topR > 0.0) && PlateView::roundBoss(b, sb.round)) {
            sb.hasRound = true;
            sb.yc = b.a0.y() + sg * sb.round.cs;
            sb.round.a0 = QPointF(b.a0.x(), 0.0);
            sb.round.n = QPointF(sg, 0.0);
            sb.round.u = QPointF(0.0, 1.0);
            sb.round.cs = snapDepth(slabs, sb.round.cz);
        }
        out << sb;
    }
    return out;
}

// 높이 y 에서 자른 깊이 구간들 × X 범위 (평면 좌표)
QPainterPath sideBossSlice(const SideBoss &b, double y)
{
    if (b.hasRound)
        return roundSlice(b.round, b.round.foot ? b.round.n.x() * (y - b.yc) : y - b.yc, true);
    QList<double> zs;
    for (int r = 0; r < b.rings.size(); ++r) {
        const QPolygonF &g = b.rings.at(r);
        for (int k = 0; k < g.size(); ++k) {
            const QPointF p = g.at(k), q = g.at((k + 1) % g.size());
            if ((p.y() > y) == (q.y() > y))
                continue;
            // 세로 변은 나눗셈 없이 그 깊이 그대로 (오차로 이웃 면과 갈라지지 않게)
            zs << (p.x() == q.x() ? p.x() : p.x() + (y - p.y()) * (q.x() - p.x()) / (q.y() - p.y()));
        }
    }
    std::sort(zs.begin(), zs.end());
    QPainterPath out;
    for (int k = 0; k + 1 < zs.size(); k += 2)
        if (zs.at(k + 1) - zs.at(k) > kNoThickness)
            out.addRect(QRectF(b.xa, zs.at(k), b.xb - b.xa, zs.at(k + 1) - zs.at(k)));
    return out.simplified();
}

// 절단면 아래 같은 높이의 그림자 모음에 하나 더하기
void addPlanLevel(QList<PlanLevel> &levels, double top, const QPainterPath &shadow, double yTol)
{
    if (shadow.isEmpty())
        return;
    for (int k = 0; k < levels.size(); ++k)
        if (std::fabs(levels.at(k).top - top) <= yTol) {
            levels[k].shadow = levels.at(k).shadow.united(shadow);
            return;
        }
    PlanLevel lv;
    lv.top = top;
    lv.shadow = shadow;
    levels << lv;
}

// 절단 높이 y 아래 부분을 위에서 본 면들: 꼭짓점 깊이마다 나누고, 윗면이 매끈하게 이어지는 이웃 면(원호의 꺾은선)은
//   하나로 묶는다 → 실제 꺾인 모서리에만 선이 생김
void addSideBossLevels(const SideBoss &b, double y, double yTol, QList<PlanLevel> &levels)
{
    if (b.hasRound) {
        // 절단면 아래로 축이 있으면 옆모습이 다 보임. 축이 위면 남은 부분은 잘린 면에 가려짐
        if (b.yc < y - yTol) {
            PlateView::RoundBoss rb = b.round;
            rb.inner = 0.0;
            addPlanLevel(levels, b.yc + rb.r < y - yTol ? b.yc + rb.r : b.yc, roundSlice(rb, 0.0, true), yTol);
        }
        return;
    }
    // 깊이 나눔 자리 = 꼭짓점 + 변이 절단 높이를 지나는 곳
    QList<double> zs;
    for (int r = 0; r < b.rings.size(); ++r) {
        const QPolygonF &g = b.rings.at(r);
        for (int k = 0; k < g.size(); ++k) {
            const QPointF p = g.at(k), q = g.at((k + 1) % g.size());
            zs << p.x();
            if ((p.y() > y) != (q.y() > y))
                zs << p.x() + (y - p.y()) * (q.x() - p.x()) / (q.y() - p.y());
        }
    }
    std::sort(zs.begin(), zs.end());
    const double smooth = qDegreesToRadians(15.0);      // 원호 꺾은선과 진짜 모서리를 가르는 각
    bool open = false;                                  // 묶는 중인 면
    double za = 0.0, zb = 0.0, top = 0.0, endY = 0.0, endAng = 0.0;
    double lastTop = 1e300;                             // 바로 앞에 넣은 면의 높이
    for (int i = 0; i + 1 < zs.size(); ++i) {
        const double z0 = zs.at(i), z1 = zs.at(i + 1);
        if (z1 - z0 <= kNoThickness)
            continue;
        // 이 깊이 띠에서 절단면 아래로 가장 높은 윗면
        const double zm = 0.5 * (z0 + z1);
        QList<QPair<double, QLineF>> hits;
        for (int r = 0; r < b.rings.size(); ++r) {
            const QPolygonF &g = b.rings.at(r);
            for (int k = 0; k < g.size(); ++k) {
                const QPointF p = g.at(k), q = g.at((k + 1) % g.size());
                if ((p.x() > zm) != (q.x() > zm))
                    hits << qMakePair(p.y() + (zm - p.x()) * (q.y() - p.y()) / (q.x() - p.x()), QLineF(p, q));
            }
        }
        double t0 = 0.0, t1 = 0.0;
        bool found = false;
        // 높이순 정렬: 아래에서부터 (바닥, 윗면) 짝
        for (int m = 1; m < hits.size(); ++m)
            for (int n = m; n > 0 && hits.at(n).first < hits.at(n - 1).first; --n)
                hits.swapItemsAt(n, n - 1);
        for (int m = 0; m + 1 < hits.size(); m += 2) {
            if (hits.at(m).first >= y)
                break;                                  // 절단면 위 (이미 잘려 나간 쪽)
            found = true;
            if (hits.at(m + 1).first >= y) {
                t0 = t1 = y;                            // 절단면이 지나는 곳
            } else {
                const QLineF e = hits.at(m + 1).second;
                const double slope = e.dy() / e.dx();
                t0 = e.y1() + (z0 - e.x1()) * slope;
                t1 = e.y1() + (z1 - e.x1()) * slope;
            }
        }
        const double ang = std::atan2(t1 - t0, z1 - z0);
        const bool joins = open && found && z0 - zb <= kNoThickness && std::fabs(t0 - endY) <= yTol &&
                           std::fabs(ang - endAng) <= smooth;
        if (open && !joins) {
            // 산마루처럼 높이가 같은 이웃 면은 살짝 낮은 단으로 넣어 사이 모서리 선이 남게 함
            //   단, 절단 높이의 경계는 잘린 면 윤곽이 이미 그리므로 한 단으로 (따로 넣으면 빗변 모서리에 R 을 주어도
            //   각진 옛 모서리 선이 호 바깥에 남음, 2026-12-24)
            const double lv = std::fabs(top - lastTop) <= yTol && top < y - yTol ? top - 2.5 * yTol : top;
            QPainterPath sh;
            sh.addRect(QRectF(b.xa, za, b.xb - b.xa, zb - za));
            addPlanLevel(levels, lv, sh, yTol);
            lastTop = lv;
            open = false;
        }
        if (!found) {
            lastTop = 1e300;
            continue;
        }
        if (!open) {
            open = true;
            za = z0;
            top = std::max(t0, t1);
        }
        top = std::max(top, std::max(t0, t1));
        zb = z1;
        endY = t1;
        endAng = ang;
    }
    if (open) {
        QPainterPath sh;
        sh.addRect(QRectF(b.xa, za, b.xb - b.xa, zb - za));
        addPlanLevel(levels, std::fabs(top - lastTop) <= yTol && top < y - yTol ? top - 2.5 * yTol : top, sh, yTol);
    }
}

// 높이 y 평면의 재료 (평면 좌표 X, Z): 판·돌기 띠(X 구간 × Z 범위) − 합친 회전체 구멍 + 합친 회전체 단면 − 빼기 − 구멍
QPainterPath planMaterial(MyGraphicsScene *scene, const QString &a, const QList<Slab> &slabs, double y, double tol)
{
    QPainterPath m;
    // ① 판 재료 (회전체는 ③)
    for (int i = 0; i < slabs.size(); ++i) {
        const Slab &s = slabs.at(i);
        if (s.cutter || s.planExact || s.planSide || !s.revolve.isEmpty() || s.z1 - s.z0 <= kNoThickness)
            continue;
        const QPainterPath r = intervalRects(xIntervalsAt(s.path, y, tol), s.z0, s.z1);
        if (!r.isEmpty())
            m = m.isEmpty() ? r : m.united(r);
    }
    // ①' 좌·우측면도에서 붙인 돌기 (리브 등) — 빗변까지 이 높이에서 정확히 자름
    const QList<SideBoss> sides = sideBosses(scene, a, slabs);
    for (int i = 0; i < sides.size(); ++i) {
        const QPainterPath r = sides.at(i).cut ? QPainterPath() : sideBossSlice(sides.at(i), y);
        if (!r.isEmpty())
            m = m.isEmpty() ? r : m.united(r);
    }
    // ② 합친 회전체의 속 빈 공간은 같은 묶음 판도 뚫음 (정면·단면도와 같은 규칙)
    if (!m.isEmpty()) {
        const QList<PlacedBore> bores = PartPlacement::boresOf(scene, a);
        QPainterPath bp;
        for (int i = 0; i < bores.size(); ++i) {
            const PlacedBore &b = bores.at(i);
            const double dy = y - b.y;
            if (std::fabs(dy) >= b.r - 1e-9)
                continue;
            const double hw = std::sqrt(b.r * b.r - dy * dy);
            bp.addRect(QRectF(b.x0, b.z - hw, b.x1 - b.x0, 2.0 * hw));
        }
        if (!bp.isEmpty())
            m = m.subtracted(bp.simplified());
    }
    // ③ 합친 회전체: 축 대칭이라 높이 y 단면 = 깊이 oz + (y − oy) 단면을 축선 높이 → 축선 깊이로 옮긴 것
    for (int i = 0; i < slabs.size(); ++i) {
        const Slab &s = slabs.at(i);
        if (s.cutter || s.revolve.isEmpty())
            continue;
        // 세로 축 회전체 (2026-12-06): 수평 평면이 축에 수직 → 축 둘레 원·고리
        if (PartPlacement::isVerticalRevolve(scene, s.revolve)) {
            const QPainterPath vp = PartPlacement::verticalPlanSliceAt(scene, s.revolve, y, false);
            if (!vp.isEmpty())
                m = m.isEmpty() ? vp : m.united(vp);
            continue;
        }
        const double oy = revolveAxisY(scene, s.revolve), oz = 0.5 * (s.z0 + s.z1);
        const QPainterPath sp = PartPlacement::revolveSliceAt(scene, s.revolve, oz + (y - oy));
        if (sp.isEmpty())
            continue;
        const QPainterPath moved = sp.translated(0.0, oz - oy);
        m = m.isEmpty() ? moved : m.united(moved);
    }
    // ③' 위아래로 뻗은 안쪽 모서리 R 조각 (이 높이를 지나는 것)
    const QList<PlanFillet> pfs = planFillets(scene, a, y);
    for (int i = 0; i < pfs.size(); ++i)
        if (!pfs.at(i).cut && pfs.at(i).y0 < y - tol && pfs.at(i).y1 > y + tol)
            m = m.isEmpty() ? pfs.at(i).piece : m.united(pfs.at(i).piece);
    if (m.isEmpty())
        return m;
    // ③'' 바깥 모서리 R (깎기)
    for (int i = 0; i < pfs.size(); ++i)
        if (pfs.at(i).cut && pfs.at(i).y0 < y - tol && pfs.at(i).y1 > y + tol)
            m = m.subtracted(pfs.at(i).piece);
    // ④ 빼기 판·파내기
    for (int i = 0; i < slabs.size(); ++i) {
        const Slab &s = slabs.at(i);
        if (!s.cutter || s.planExact || s.planSide || s.z1 - s.z0 <= kNoThickness)
            continue;
        const QPainterPath r = intervalRects(xIntervalsAt(s.path, y, tol), s.z0, s.z1);
        if (!r.isEmpty())
            m = m.subtracted(r);
    }
    for (int i = 0; i < sides.size(); ++i) {
        const QPainterPath r = sides.at(i).cut ? sideBossSlice(sides.at(i), y) : QPainterPath();
        if (!r.isEmpty())
            m = m.subtracted(r);
    }
    // ⑤ 구멍
    const QPainterPath h = planHoleCuts(scene, a, y, tol);
    if (!h.isEmpty())
        m = m.subtracted(h);
    return m.simplified();
}
} // namespace

QString BoolMenu::frontPartAt(MyGraphicsScene *scene, const QPointF &pos)
{
    if (!scene)
        return QString();
    QString id = anyPlateAt(scene, pos, true);
    if (id.isEmpty())
        id = pickPlate(scene, pos);
    if (id.isEmpty())
        return QString();
    // 합친 배치 자리면 그 배치가 합쳐진 판
    const QString target = PartPlacement::boolTargetOf(scene, id);
    if (!target.isEmpty())
        id = target;
    if (!scene->symbolRegistry()->hasSymbol(id) ||
        scene->symbolRegistry()->symbolInfo(id).type != QLatin1String("MechExtrude"))
        return QString();
    const QString into = scene->symbolRegistry()->symbolInfo(id).props.value(QStringLiteral("BoolInto")).toString();
    return (!into.isEmpty() && scene->symbolRegistry()->hasSymbol(into)) ? into : id;
}

bool BoolMenu::frontBox(MyGraphicsScene *scene, const QString &a, QRectF &box)
{
    PartPlacement::CacheScope cache(scene);
    QList<Slab> slabs;
    return partSlabs(scene, a, slabs, box) && !box.isEmpty();
}

bool BoolMenu::planCutRegion(MyGraphicsScene *scene, const QString &a, double y, QPainterPath &region, double *yLo,
                             double *yHi)
{
    PartPlacement::CacheScope cache(scene);
    QList<Slab> slabs;
    QRectF all;
    if (!partSlabs(scene, a, slabs, all))
        return false;
    if (yLo)
        *yLo = all.top();
    if (yHi)
        *yHi = all.bottom();
    const double tol = std::max(1e-3, 1e-5 * std::max(all.width(), all.height()));
    region = planMaterial(scene, a, slabs, y, tol);
    return !region.isEmpty();
}

namespace {
// 단면 평면에 나오는 원들 (평면 좌표 X, Z) — 72각형 등 꺾은선으로 계산한 윤곽을 원·호로 되살리는 데 씀
//   (2026-12-28, 사용자 보고: 단면 A-A 에 원을 그려 돌출하면 짧은 선 72 개로 조각난 원이 생김)
void planShapeCircles(MyGraphicsScene *scene, const QString &a, double y, const QList<Slab> &slabs,
                      QList<SketchCircle> &out)
{
    // ① 평면도·단면 평면에 그린 돌기·파내기: 그 스케치의 원·호를 평면 좌표로 옮김
    const QList<ExtrudeInfo> bs = PlateView::bosses(scene, a);
    for (int i = 0; i < bs.size(); ++i) {
        const ExtrudeInfo &b = bs.at(i);
        if (!b.plateBoss || b.edgeFillet || b.filletPath || b.plateFront || b.standalone || b.rings.isEmpty() ||
            std::fabs(std::fabs(std::sin(qDegreesToRadians(b.angleDeg))) - 1.0) > 1e-6)
            continue;
        const double ux = -std::sin(qDegreesToRadians(b.angleDeg));   // u = 법선을 반시계 90° (가로)
        const QRectF area = ExtrudeFeature::currentArea(scene, b.uuid).boundingRect();
        const QList<PlateView::FaceView> fvs = PlateView::views(scene, b.host);
        for (int v = 0; v < fvs.size(); ++v) {
            // 대칭 짝(viewId 끝 ":sym-x" 등)은 원본 스케치의 원을 대칭면으로 뒤집음
            const QString mir = b.viewId.section(QStringLiteral(":sym-"), 1);
            if (fvs.at(v).viewId != b.viewId.section(QStringLiteral(":sym-"), 0, 0) || area.isEmpty())
                continue;
            const QMap<QString, QVariant> mp = scene->symbolRegistry()->symbolInfo(b.uuid).props;
            const bool mx = mir.contains(QLatin1Char('x')), mz = mir.contains(QLatin1Char('z'));
            const double ax = mx ? b.a0.x() - 2.0 * mp.value(QStringLiteral("SymMx")).toDouble() : b.a0.x();   // 원본 기준점
            const QList<SketchCircle> sk = sketchCircles(scene, area.adjusted(-0.1, -0.1, 0.1, 0.1), false);
            for (int k = 0; k < sk.size(); ++k) {
                const QPointF d = sk.at(k).c - fvs.at(v).center;
                SketchCircle sc = sk.at(k);
                sc.c = QPointF(ax + fvs.at(v).u.x() * QPointF::dotProduct(d, fvs.at(v).u), -QPointF::dotProduct(d, fvs.at(v).n));
                if (mx)
                    sc.c.setX(2.0 * (ax + mp.value(QStringLiteral("SymMx")).toDouble()) - sc.c.x());
                if (mz)
                    sc.c.setY(2.0 * mp.value(QStringLiteral("SymMz")).toDouble() - sc.c.y());
                out << sc;
            }
            break;
        }
        // 스케치 선이 없는 돌기(대칭 짝 등): 고리가 통째로 원이면 그 원
        for (int r = 0; r < b.rings.size(); ++r) {
            const QPolygonF &g = b.rings.at(r);
            const QRectF box = g.boundingRect();
            SketchCircle sc;
            sc.c = QPointF(b.a0.x() + ux * box.center().x(), box.center().y());
            sc.r = box.width() * 0.5;
            bool round = g.size() >= 24 && std::fabs(box.width() - box.height()) < 0.002 * box.width();
            for (int k = 0; k < g.size() && round; ++k)
                round = std::fabs(QLineF(g.at(k), box.center()).length() - sc.r) < std::max(1e-3, 5e-4 * sc.r);
            if (round)
                out << sc;
        }
    }
    // ② 위아래로 뚫은 구멍: 드릴·카운터보어 원
    const QList<PlateHole> holes = PlateView::holes(scene, a);
    for (int i = 0; i < holes.size(); ++i) {
        const PlateHole &h = holes.at(i);
        if (std::fabs(h.dir.z()) > 1e-6 || std::fabs(h.dir.x()) > 1e-6)
            continue;
        SketchCircle sc;
        sc.c = QPointF(h.entry.x(), h.entry.z());
        sc.r = h.hole.diameter * 0.5;
        out << sc;
        if (h.hole.hasCounterbore && h.hole.cbDiameter > h.hole.diameter) {
            sc.r = h.hole.cbDiameter * 0.5;
            out << sc;
        }
    }
    // ③ 세로 축 회전체: 잘린 면과 아래로 보이는 외형의 원
    for (int i = 0; i < slabs.size(); ++i) {
        if (slabs.at(i).revolve.isEmpty() || !PartPlacement::isVerticalRevolve(scene, slabs.at(i).revolve))
            continue;
        double top = 0.0;
        QList<QPolygonF> rings = PartPlacement::verticalPlanSliceAt(scene, slabs.at(i).revolve, y, false).toSubpathPolygons();
        rings << PartPlacement::verticalPlanShadow(scene, slabs.at(i).revolve, y, top).toSubpathPolygons();
        for (int r = 0; r < rings.size(); ++r) {
            const QRectF box = rings.at(r).boundingRect();
            SketchCircle sc;
            sc.c = box.center();
            sc.r = box.width() * 0.5;
            out << sc;
        }
    }
}

// 단면 평면(tag)에 직접 그려 돌출·파내기에 쓴 선이 화면에 보이면 그 선이 곧 윤곽 — 같은 자리에 또 그리지 않게 모음
//   (평면도·측면도에서 자기 뷰에 그린 돌기의 윤곽을 다시 그리지 않는 것과 같은 규칙, 2026-12-28)
void collectPlanSketchCover(MyGraphicsScene *scene, const QString &a, const QString &tag)
{
    const QList<ExtrudeInfo> bs = PlateView::bosses(scene, a);
    for (int i = 0; i < bs.size(); ++i) {
        if (bs.at(i).viewId != tag || bs.at(i).edgeFillet || bs.at(i).filletPath)
            continue;
        const QSet<QGraphicsItem *> sk = ExtrudeFeature::sketchItemsOf(scene, bs.at(i).uuid);
        for (QSet<QGraphicsItem *>::const_iterator s = sk.constBegin(); s != sk.constEnd(); ++s) {
            const CadItem *ci = dynamic_cast<const CadItem *>(*s);
            const MyEntity *en = ci ? ci->getEntityData() : nullptr;
            if (!en || !(*s)->isVisible())
                continue;                               // 숨긴 스케치면 윤곽을 그려야 함
            const QTransform t = (*s)->sceneTransform();
            OutlineCover::Arc c;
            if (en->type() == EntityType::Line) {
                const MyLine *l = static_cast<const MyLine *>(en);
                g_cover.lines << QLineF(t.map(l->start.toPointF()), t.map(l->end.toPointF()));
            } else if (en->type() == EntityType::Circle) {
                const MyCircle *mc = static_cast<const MyCircle *>(en);
                c.c = t.map(mc->center.toPointF());
                c.r = mc->radius;
                c.span = 360.0;
                g_cover.arcs << c;
            } else if (en->type() == EntityType::Arc) {
                const MyArc *ma = static_cast<const MyArc *>(en);
                c.c = t.map(ma->center.toPointF());
                c.r = ma->radius;
                c.a0 = ma->spanAngle < 0.0 ? ma->startAngle + ma->spanAngle : ma->startAngle;
                c.span = std::fabs(ma->spanAngle);
                g_cover.arcs << c;
            } else if (en->type() == EntityType::Polyline) {
                const MyPolyline *mp = static_cast<const MyPolyline *>(en);
                for (size_t k = 0; k < mp->segmentCount(); ++k) {
                    const MyVector &p = mp->vertices[k], &q = mp->vertices[(k + 1) % mp->vertices.size()];
                    MyVector ac;
                    double r = 0.0, a0 = 0.0, sw = 0.0;
                    if (!MyPolyline::bulgeArc(p, q, mp->segmentBulge(k), ac, r, a0, sw)) {
                        g_cover.lines << QLineF(t.map(p.toPointF()), t.map(q.toPointF()));
                        continue;
                    }
                    c.c = t.map(ac.toPointF());
                    c.r = r;
                    c.a0 = sw < 0.0 ? a0 + sw : a0;
                    c.span = std::fabs(sw);
                    g_cover.arcs << c;
                }
            }
        }
    }
}
} // namespace

bool BoolMenu::drawPlanCut(IAppContext *ctx, MyGraphicsScene *scene, const QString &a, double y, const QTransform &map,
                           const QString &tag, const QString &layerHint)
{
    g_outlineKeys.clear();                              // 같은 선 거르기 — 이번 그리기부터
    if (!ctx || !scene || !ctx->entityFactory())
        return false;
    PartPlacement::CacheScope cache(scene);
    QList<Slab> slabs;
    QRectF all;
    if (!partSlabs(scene, a, slabs, all))
        return false;
    const double tol = std::max(1e-3, 1e-5 * std::max(all.width(), all.height()));
    const QRectF box = all.adjusted(-1.0, -1.0, 1.0, 1.0);
    // 다시 그리기(반쪽 보기 바꾸기 등)면 이전 선의 레이어 — 예전엔 스케치를 숨긴 부품이라 현재 레이어(Default 등)로 바뀌었음
    const bool hintOk = !layerHint.isEmpty() && ctx->layerManager() && ctx->layerManager()->getLayer(layerHint);
    const QString layer = hintOk ? layerHint : outlineLayer(ctx, scene, a, box);
    const QPen pen = AbstractTool::layerPenFor(ctx, layer);
    // 이 단면 평면에 그린 스케치가 보이면 그 자리 윤곽은 그 선으로 충분 (2026-12-28)
    OutlineCoverScope cover(true);
    collectPlanSketchCover(scene, a, tag);
    g_cover.on = !g_cover.lines.isEmpty() || !g_cover.arcs.isEmpty();
    // 호 되살리기: 위아래로 뻗은 모서리 R 의 호 + 평면 돌기·구멍·세로 회전체의 원
    const QList<PlanFillet> pfs = planFillets(scene, a, y);
    QList<SketchCircle> planCircles;
    // 측면에 붙은 원형 돌기의 바닥 R·윗변 R — 꺾은선을 호로
    {
        const QList<SideBoss> sbs = sideBosses(scene, a, slabs);
        for (int i = 0; i < sbs.size(); ++i) {
            if (!sbs.at(i).hasRound)
                continue;
            const PlateView::RoundBoss &rb = sbs.at(i).round;
            for (int sg = -1; sg <= 1; sg += 2) {
                SketchCircle sc;
                double wc = rb.base + rb.footR;
                bool flat = true;                       // 이 옆모습의 R 이 한 평면 위의 호인가
                if (rb.foot) {
                    const int k = sg > 0 ? rb.foot->nu / 4 : 3 * rb.foot->nu / 4;
                    wc = rb.foot->centers.at(k).w;
                    flat = std::fabs(rb.foot->at(k, rb.foot->nv).s) < 1e-4 * rb.footR;
                }
                sc.c = rb.a0 + rb.n * wc + rb.u * (rb.cs + sg * (rb.r + rb.footR));
                sc.r = flat ? rb.footR : 0.0;
                sc.c = map.map(sc.c);
                if (sc.r > 0.0)
                    planCircles << sc;
                sc.c = rb.a0 + rb.n * (rb.top - rb.topR) + rb.u * (rb.cs + sg * (rb.r - rb.topR));
                sc.r = rb.topR;
                sc.c = map.map(sc.c);
                if (sc.r > 0.0)
                    planCircles << sc;
            }
        }
    }
    for (int i = 0; i < pfs.size(); ++i) {
        SketchCircle sc = pfs.at(i).circle;
        if (sc.r <= 1e-9)
            continue;                                   // 돌기·파내기 조각 (호 없음)
        sc.c = map.map(sc.c);
        planCircles << sc;
        if (pfs.at(i).lean) {                           // 아래 끝 모서리의 타원호도
            sc = pfs.at(i).lowCircle;
            sc.c = map.map(sc.c);
            planCircles << sc;
        }
    }
    {
        QList<SketchCircle> shapes;
        planShapeCircles(scene, a, y, slabs, shapes);
        for (int i = 0; i < shapes.size(); ++i) {
            shapes[i].c = map.map(shapes.at(i).c);
            planCircles << shapes.at(i);
        }
    }

    // ① 잘린 면 = 외형 + 해칭 (가장 위)
    QPainterPath shown;
    QList<QPolygonF> shownRings;
    bool drew = false;
    const QPainterPath cut = planMaterial(scene, a, slabs, y, tol);
    if (!cut.isEmpty()) {
        shown = map.map(cut);
        shownRings = pathRings(shown, tol);
        for (int r = 0; r < shownRings.size(); ++r)
            drawRing(ctx, scene, shownRings.at(r), planCircles, pen, layer, tag);
        addSectionHatch(ctx, scene, shownRings, layer, tag);
        drew = !shownRings.isEmpty();
        // 합친 회전체 속 빈 곳 아래로 보이는 턱 면 선 (축선이 절단면 높이이거나 위일 때). 잘린 재료 위 조각은 뺌
        for (int i = 0; i < slabs.size(); ++i) {
            const Slab &s = slabs.at(i);
            if (s.cutter || s.revolve.isEmpty() || revolveAxisY(scene, s.revolve) < y - std::max(tol, 1e-3))
                continue;
            const QList<QLineF> steps = PartPlacement::revolvePlanStepLines(scene, s.revolve, y);
            for (int k = 0; k < steps.size(); ++k) {
                const QLineF ln = map.map(steps.at(k));
                // 선을 잘게 나눠 잘린 면 밖(빈 곳) 조각만
                const int n = 24;
                int runStart = -1;
                for (int j = 0; j <= n; ++j) {
                    bool free = false;
                    if (j < n) {
                        const QPointF m = ln.pointAt((j + 0.5) / n);
                        free = !shown.contains(m) && !onRings(shownRings, m, tol);
                    }
                    if (free && runStart < 0)
                        runStart = j;
                    if (!free && runStart >= 0) {
                        const QLineF piece(ln.pointAt(double(runStart) / n), ln.pointAt(double(j) / n));
                        if (piece.length() > tol)
                            addOutlineItem(ctx, scene, ctx->entityFactory()->createLine(piece, pen), layer, tag);
                        runStart = -1;
                    }
                }
            }
        }
    }
    // ② 절단면 아래 재료를 위에서 본 모서리: 높은 것부터, 위(앞)에 그린 모양에 가리지 않은 부분만 실선
    QList<PlanLevel> levels;
    const double yTol = std::max(tol, 1e-3);
    for (int i = 0; i < slabs.size(); ++i) {
        const Slab &s = slabs.at(i);
        if (s.cutter || s.planExact || s.planSide || s.filletFoot || s.z1 - s.z0 <= kNoThickness)
            continue;
        QPainterPath sh;
        double top = 0.0;
        if (s.revolve.isEmpty()) {
            sh = intervalRects(shadowBelow(s.path, y, tol, top), s.z0, s.z1);
        } else if (PartPlacement::isVerticalRevolve(scene, s.revolve)) {
            // 세로 축 회전체 (2026-12-06): 절단면 아래 부분을 위에서 본 가장 큰 원
            sh = PartPlacement::verticalPlanShadow(scene, s.revolve, y, top);
        } else {
            // 회전체: 축선이 절단면 아래면 가장 넓은 곳(축선 높이)이 보임 — 정면 윤곽(속 구멍 메움)을 축선 깊이로 옮긴 모양
            const double oy = revolveAxisY(scene, s.revolve), oz = 0.5 * (s.z0 + s.z1);
            if (oy >= y - yTol) {
                // 축선이 절단면 높이이거나 위 → 가장 넓은 곳은 잘린 면 자체. 다만 잘린 면의 속 빈 곳(구멍·홈) 아래에는
                //   회전체 아래쪽 면이 있어 그 밑의 판 모서리를 가린다 (2026-12-04 점검: 갈비살·다리 판 선이 구멍 안에 보였음)
                //   → 속을 메운 단면을 절단면 높이의 가림 모양으로 (속 빈 곳 끝 = 턱 모서리 선)
                const QPainterPath sp = PartPlacement::revolveFilledSliceAt(scene, s.revolve, oz + (y - oy));
                if (sp.isEmpty())
                    continue;
                sh = sp.translated(0.0, oz - oy);
                top = y;
            } else {
                sh = PartPlacement::placedShape(scene, s.revolve).translated(0.0, oz - oy);
                top = oy;
            }
        }
        if (sh.isEmpty())
            continue;
        bool merged = false;
        for (int k = 0; k < levels.size() && !merged; ++k)
            if (std::fabs(levels.at(k).top - top) <= yTol) {
                levels[k].shadow = levels.at(k).shadow.united(sh);
                merged = true;
            }
        if (!merged) {
            PlanLevel lv;
            lv.top = top;
            lv.shadow = sh;
            levels << lv;
        }
    }
    // 좌·우측면도에서 붙인 돌기 (리브 등): 빗면은 한 면으로
    const QList<SideBoss> sides = sideBosses(scene, a, slabs);
    for (int i = 0; i < sides.size(); ++i)
        if (!sides.at(i).cut)
            addSideBossLevels(sides.at(i), y, yTol, levels);
    // 위아래로 뻗은 모서리 R: 안쪽(붙임)은 그 윗면 높이의 그림자에 더하고, 바깥(깎기)은 그 높이 범위의 그림자에서 뺌
    for (int i = 0; i < pfs.size(); ++i) {
        const PlanFillet &pf = pfs.at(i);
        if (pf.cut || pf.y0 >= y - yTol)
            continue;
        const double top = std::min(y, pf.y1);
        bool merged = false;
        for (int k = 0; k < levels.size() && !merged; ++k)
            if (std::fabs(levels.at(k).top - top) <= yTol) {
                levels[k].shadow = levels.at(k).shadow.united(pf.piece);
                merged = true;
            }
        if (!merged) {
            PlanLevel lv;
            lv.top = top;
            lv.shadow = pf.piece;
            levels << lv;
        }
    }
    for (int k = 0; k < levels.size(); ++k)
        for (int i = 0; i < pfs.size(); ++i)
            // 아래 끝(y0)에 윗면이 닿는 그림자는 R 이 끝나는 바닥 쪽 부품(예: 다리 아래 바닥판) — 깎지 않음
            //   (예전엔 바닥판 그림자에도 R 조각을 빼서 모서리 밖에 0.05 짜리 작은 사각 선이 남았음 — 2026-12-04)
            if (pfs.at(i).lean) {
                // 기운 모서리: 절단면 아래 빗면을 위에서 보면 옆면은 그대로 이어지고 끝 모서리만 둥글게 보임.
                //   그림자가 바로 이 모서리로 끝날 때만 (위를 덮는 보스나 넓은 바닥판 그림자는 깎지 않음)
                if (!pfs.at(i).foot && levels.at(k).top > pfs.at(i).y0 + yTol &&
                    levels.at(k).shadow.contains(pfs.at(i).tipIn) && !levels.at(k).shadow.contains(pfs.at(i).tipOut))
                    levels[k].shadow = levels.at(k).shadow.subtracted(pfs.at(i).low);
            } else if (pfs.at(i).cut && levels.at(k).top > pfs.at(i).y0 + yTol && levels.at(k).top <= pfs.at(i).y1 + yTol)
                levels[k].shadow = levels.at(k).shadow.subtracted(pfs.at(i).piece);
    // 벽 끝의 바닥 R 이 둥근 세로 모서리를 따라 옆면 바닥 R 로 이어지면, 옆면 바닥 R 처럼 접선 선을 그리지 않음
    //   (2026-12-24, 사용자 보고: 웹 오른쪽 끝에만 각진 네모가 남았음). 그림자가 이 바닥 R 에서 끝날 때만 (받침판 그림자는 그대로)
    for (int i = 0; i < pfs.size(); ++i) {
        const QRectF fr = pfs.at(i).flareRect;
        if (fr.isEmpty())
            continue;
        const QPointF c = fr.center();
        for (int k = 0; k < levels.size(); ++k) {
            const QPainterPath &sh = levels.at(k).shadow;
            if (!sh.contains(c) || sh.contains(QPointF(c.x(), fr.top() - 0.1)) || sh.contains(QPointF(c.x(), fr.bottom() + 0.1)))
                continue;
            QPainterPath fp;
            fp.addRect(fr.adjusted(-0.01, -0.01, 0.01, 0.01));   // 재료 윤곽의 끊는 자리 오차(0.001 쯤)보다 넉넉히
            levels[k].shadow = sh.subtracted(fp);
        }
    }
    std::sort(levels.begin(), levels.end(), planLevelHigher);
    for (int t = 0; t < levels.size(); ++t) {
        const QPainterPath level = map.map(levels.at(t).shadow.simplified());
        const QList<QPolygonF> rings = pathRings(level, tol);
        if (rings.isEmpty())
            continue;
        drawInnerEdges(ctx, scene, rings, shown, shownRings, false, QList<QPolygonF>(), planCircles, pen, layer, tag, tol,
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

namespace {
QList<ExtrudeInfo> frontMembers(MyGraphicsScene *scene, const QString &a)
{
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
        //   돌기(리브) 발치 R 은 리브 선과 함께 정면 투상도가 그림 (2026-12-25, 여기서 더하면 리브 밑 토막 선이 남음)
        QSet<QString> bossFeet;
        {
            const QList<PlateView::BossFrontFillet> bf = PlateView::bossFrontFillets(scene, a);
            for (int i = 0; i < bf.size(); ++i)
                bossFeet.insert(bf.at(i).uuid);
        }
        for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
            const QMap<QString, QVariant> &p = it.value().props;
            if (it.value().type != QLatin1String("MechExtrude") || !p.value(QStringLiteral("FilletFront")).toBool() ||
                p.value(QStringLiteral("Host")).toString() != a || bossFeet.contains(it.key()))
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
    return others;
}

// 정면을 조립 단면(Z = 0 에서 잘라 해칭)으로 그리나. holePath = 그때 뺄 구멍 자리
bool assemblySection(MyGraphicsScene *scene, const QString &a, const ExtrudeInfo &ei, const QList<ExtrudeInfo> &others,
                     double tol, QPainterPath &holePath)
{
    const double zTol = 1e-3;
    // 단면인가: A 와 합친 판 B 들의 Z 범위가 모두 스케치 면(Z = 0)을 사이에 두면(가운데 기준 대칭 돌출 등)
    //   스케치 면이 부품 한가운데를 자르는 단면 → 합친 모양의 경계만 그린다 (판·벽 사이 단차 선 없음).
    //   평면도를 바닥(Z = 0)부터 돌출한 경우는 바깥에서 본 모습이라 지금처럼 단차 모서리도 그림.
    //   (사용자 요청 2026-11-28: 정면 단면 하우징의 판 윗선이 벽 아래에서 지워져야 함)
    bool section = ei.x0 < -zTol && ei.x1 > zTol;
    for (int i = 0; i < others.size() && section; ++i)
        if (others.at(i).boolRole == ExtrudeInfo::BoolMerged)
            section = others.at(i).x0 < -zTol && others.at(i).x1 > zTol;
    if (!section)
        return false;
    bool zHoles = false;
    holePath = holeCuts(scene, a, 0.0, tol, &zHoles);
    // 원기둥 배치의 하우징 빼기(2026-12-05)가 Z = 0 평면을 지나도 조립 단면 — 예전 H7 구멍일 때와 같게
    const QList<PlacedBore> bs = PartPlacement::boresOf(scene, a);
    for (int i = 0; i < bs.size() && !zHoles; ++i)
        zHoles = bs.at(i).cutter && std::fabs(bs.at(i).z) < bs.at(i).r - 1e-6;
    return zHoles;
}
} // namespace

QList<PlateHole> BoolMenu::frontSectionHoles(MyGraphicsScene *scene, const QString &a)
{
    QList<PlateHole> out;
    if (!scene || !ExtrudeFeature::sketchHidden(scene, a))
        return out;                                     // 스케치를 켜 두면 결과 외형을 그리지 않음
    PartPlacement::CacheScope cache(scene);
    const QList<PlateHole> all = PlateView::holes(scene, a);
    bool any = false;                                   // 측면도·평면도 구멍이 없으면 바로 끝 (판정이 느림)
    for (int i = 0; i < all.size() && !any; ++i)
        any = !all.at(i).fromSection && std::fabs(all.at(i).dir.z()) < 1e-6 && std::fabs(all.at(i).entry.z()) <= 1e-3;
    ExtrudeInfo ei;
    if (!any || !ExtrudeFeature::resolve(scene, a, ei))
        return out;
    QPainterPath holePath;
    if (!assemblySection(scene, a, ei, frontMembers(scene, a), 1e-3, holePath))
        return PartPlacement::mergedSectionHoles(scene, a);   // 회전체 자리만 단면
    for (int i = 0; i < all.size(); ++i)
        if (!all.at(i).fromSection && std::fabs(all.at(i).dir.z()) < 1e-6 && std::fabs(all.at(i).entry.z()) <= 1e-3 &&
            all.at(i).thickness > 1e-9)
            out << all.at(i);
    return out;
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
    const QList<ExtrudeInfo> others = frontMembers(scene, a);
    const QPainterPath aPath = ExtrudeFeature::ringsPath(ei.rings);
    QRectF all = aPath.boundingRect();
    for (int i = 0; i < others.size(); ++i)
        all = all.united(ExtrudeFeature::ringsPath(others.at(i).rings).boundingRect());
    const double tol = std::max(1e-3, 1e-5 * std::max(all.width(), all.height()));
    const double zTol = 1e-3;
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
    QPainterPath holePath;
    const QList<PlacedBore> bs = PartPlacement::boresOf(scene, a);
    const bool section = assemblySection(scene, a, ei, others, tol, holePath);   // 조립 단면 — Z = 0 에서 자른 단면
    // 보는 쪽(+Z)에서 본 바깥 외형: 합침은 더하고, A 의 두께를 통째로 뚫는 빼기는 뺀다
    //   (단면이면 Z = 0 을 지나는 빼기를 뺀다)
    // 합친 회전체의 구멍 자리 (2026-12-04): 판(A·합친 판 B)에서 먼저 빼고 회전체 모양을 더한다
    //   — 갈비살 판을 축 높이까지 그려 합치면 회전체 구멍 안에 판 선이 남았음. 단면이면 Z = 0 에서 자른 구멍,
    //   단면이 아니면 정면에서 보이는 구멍 띠 전체(축선 ± 반지름)
    QPainterPath borePath;
    {
        for (int i = 0; i < bs.size(); ++i) {
            // 지나가는 원기둥(하우징 빼기)은 단면일 때만 — 정면도에서는 원기둥이 그 자리를 채워 외형이 그대로
            if (bs.at(i).cutter && !section)
                continue;
            const double dz = section ? -bs.at(i).z : 0.0;
            if (std::fabs(dz) >= bs.at(i).r)
                continue;
            const double h = std::sqrt(bs.at(i).r * bs.at(i).r - dz * dz);
            QPainterPath r;
            r.addRect(QRectF(QPointF(bs.at(i).x0, bs.at(i).y - h), QPointF(bs.at(i).x1, bs.at(i).y + h)));
            borePath = borePath.isEmpty() ? r : borePath.united(r);
        }
    }
    QPainterPath outerPath = borePath.isEmpty() ? aPath : aPath.subtracted(borePath);
    for (int i = 0; i < others.size(); ++i) {
        const ExtrudeInfo &b = others.at(i);
        QPainterPath bp = ExtrudeFeature::ringsPath(b.rings);
        // 판 B 는 구멍 자리를 뺌 (합친 회전체 배치 자신은 그대로 — 자기 구멍은 이미 비어 있음)
        if (!borePath.isEmpty() && b.boolRole == ExtrudeInfo::BoolMerged && !PartPlacement::isRevolvePlacement(scene, b.uuid))
            bp = bp.subtracted(borePath);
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
    const OutlineCoverScope coverScope;                 // 여기서부터 함수 끝까지: 이미 그려진 선 위에 또 그리지 않음
    collectOutlineCover(scene, a, layer);
    // 단면으로 보이는 자리의 측면도·평면도 구멍: 구멍 단면 선 (외형선보다 먼저 — 같은 자리 선은 구멍 레이어, 2026-12-27)
    drawHoleSections(ctx, scene, frontSectionHoles(scene, a), 0.0, QTransform(), pen, layer, tag);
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
            // 더 높은(앞쪽) 판의 윤곽에 같은 앞면 높이까지 오는 정면 안쪽 R 조각을 합쳐 그 윤곽으로 단차 모서리를 그림
            //   (2026-12-05, 사용자 보고: 가운데 리브 아래에 정면 R 을 넣어도 정면도에 R 선이 없고 3D 에만 보였음 —
            //   그 모서리는 바깥 외형이 아니라 리브 판 위의 단차 모서리라 외형 합치기만으로는 안 나타남)
            const QPainterPath hiPath = bHigher ? ExtrudeFeature::ringsPath(b.rings) : aPath;
            const double hiTop = bHigher ? b.x1 : ei.x1;
            QPainterPath hiWith = hiPath;
            for (int f = 0; f < others.size(); ++f) {
                const ExtrudeInfo &fi = others.at(f);
                if (!fi.edgeFillet || !fi.filletFront || fi.cut || fi.rings.isEmpty() || std::fabs(fi.x1 - hiTop) > zTol)
                    continue;
                const QPainterPath fp = ExtrudeFeature::ringsPath(fi.rings);
                if (fp.intersects(hiPath))
                    hiWith = hiWith.united(fp);
            }
            const QList<QPolygonF> hiRings = hiWith == hiPath ? (bHigher ? b.rings : ei.rings) : pathRings(hiWith.simplified(), tol);
            drawInnerEdges(ctx, scene, hiRings, bHigher ? aPath : bp,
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

namespace {
// 객체 하나 지우기 (실행 취소 가능)
void removeSceneItem(QUndoStack *undo, MyGraphicsScene *scene, QGraphicsItem *item)
{
    if (undo)
        undo->push(new RemoveEntityCommand(scene, item));
    else
        scene->removeItem(item);
}

// 뒷면 구멍(대칭 편집의 앞뒤 거울 짝 — 앞면 구멍과 같은 자리라 늘 숨김)인데 앞면 구멍이 없어졌는가.
//   앞면 구멍만 지워지면 보이지도 고를 수도 없는 구멍이 도면에 남는다
bool isLonelyFarHole(MyGraphicsScene *scene, const QGraphicsItem *item)
{
    const HoleItem *far = dynamic_cast<const HoleItem *>(item);
    if (!far || !far->data(HOLE_DATA_FAR_FACE).toBool())
        return false;
    const QPointF c = far->sceneTransform().map(far->holeData().position.toPointF());
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        const HoleItem *h = dynamic_cast<const HoleItem *>(items.at(i));
        if (h && !h->data(HOLE_DATA_FAR_FACE).toBool() &&
            QLineF(h->sceneTransform().map(h->holeData().position.toPointF()), c).length() < 1e-3)
            return false;
    }
    return true;
}

// 지우는 판에 합쳐져 있던 배치: 남은 배치 선("조립 선으로 남김")과 기록만 지움
//   (합치기 목록은 판 기록과 함께 없어지므로 PartPlacement::removePlacement 처럼 하우징을 다시 그릴 필요가 없음)
void removeMergedPlacement(MyGraphicsScene *scene, QUndoStack *undo, const QString &uuid)
{
    const QString tag = PartPlacement::tagOf(uuid);
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i)
        if (dynamic_cast<CadItem *>(items.at(i)) && items.at(i)->data(MECH_VIEW_ID).toString() == tag)
            removeSceneItem(undo, scene, items.at(i));
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    if (undo)
        undo->push(new UnregisterSymbolCommand(reg, uuid, reg->symbolInfo(uuid)));
    else
        reg->unregisterSymbol(uuid);
}

// 제자리에서 판에 합친 회전체(하우징 원통)의 기록 지우기: 붙은 파내기·윤곽 기록, 투상도 선, 태그된 단면 해칭까지.
//   ExtrudeTargets::removeRecord 는 붙은 것을 지울 때마다 주인 회전체의 투상도를 다시 그리므로 쓰지 않음
void removeRevolveWhole(MyGraphicsScene *scene, QUndoStack *undo, const QString &uuid)
{
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    if (!reg->hasSymbol(uuid))
        return;
    QSet<QString> viewIds;
    const QJsonArray views =
        QJsonDocument::fromJson(reg->symbolInfo(uuid).props.value(QStringLiteral("Views")).toString().toUtf8()).array();
    for (int i = 0; i < views.size(); ++i)
        viewIds.insert(views.at(i).toObject().value(QStringLiteral("id")).toString());
    viewIds.remove(QString());
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i)
        if (dynamic_cast<CadItem *>(items.at(i)) &&
            (viewIds.contains(items.at(i)->data(MECH_VIEW_ID).toString()) ||
             items.at(i)->data(MECH_DATA_PART_ID).toString() == uuid))
            removeSceneItem(undo, scene, items.at(i));
    QStringList gone = ExtrudeFeature::attachedTo(scene, uuid);
    gone << uuid;
    for (int i = 0; i < gone.size(); ++i) {
        if (undo)
            undo->push(new UnregisterSymbolCommand(reg, gone.at(i), reg->symbolInfo(gone.at(i))));
        else
            reg->unregisterSymbol(gone.at(i));
    }
}
} // namespace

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
    // 판에 합친 회전체(하우징 원통) 배치와, 그 자리에서 합친 원본 회전체 (2026-12-30, 사용자 보고: 본체를 모두 지웠는데
    //   원통 단면·구멍·돌기 원이 다시 나타났음). 원본이 다른 곳에 그린 부품도거나 다른 배치에도 쓰이면 원본은 남김
    QStringList placed, revolves;
    {
        const QStringList pls = PartPlacement::placements(scene);
        for (int i = 0; i < pls.size(); ++i)
            if (PartPlacement::boolTargetOf(scene, pls.at(i)) == a)
                placed << pls.at(i);
        const QStringList src = PartPlacement::revolvesInPlace(scene, a);
        for (int i = 0; i < src.size(); ++i) {
            bool shared = false;
            for (int k = 0; k < pls.size() && !shared; ++k)
                shared = !placed.contains(pls.at(k)) &&
                         reg->symbolInfo(pls.at(k)).props.value(QStringLiteral("Source")).toString() == src.at(i);
            if (!shared)
                revolves << src.at(i);
        }
    }
    // 지금 숨겨 둔 객체들 (스케치 선·숨은 쪽 구멍·원래 단면). 기록을 지운 뒤 숨길 까닭이 없어진 것 = 이 부품의 것
    QList<QGraphicsItem *> concealed;
    {
        const QList<QGraphicsItem *> items = scene->items();
        for (int i = 0; i < items.size(); ++i)
            if (dynamic_cast<CadItem *>(items.at(i)) && items.at(i)->data(MECH_CONCEALED_HOLE).toBool())
                concealed << items.at(i);
    }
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
    // 합친 회전체: 배치 기록 → 원본 (판 기록보다 먼저 — 나중이면 판이 없는 배치로 보고 다시 그림)
    for (int i = 0; i < placed.size(); ++i)
        removeMergedPlacement(scene, undo, placed.at(i));
    for (int i = 0; i < revolves.size(); ++i)
        removeRevolveWhole(scene, undo, revolves.at(i));
    // 기록: B 먼저, A 나중 (A 의 투상도·붙은 돌기·파내기도 함께 지워짐)
    for (int i = group.size() - 1; i >= 0; --i)
        if (reg->hasSymbol(group.at(i)))
            ExtrudeTargets::removeRecord(ctx, scene, group.at(i));
    ProjectionView::pushApplyConcealed(undo, scene);
    // 숨어 있다가 이제 드러난 것 = 지운 부품에 딸린 구멍·스케치 → 함께 지움 (남기면 찌꺼기로 다시 보임).
    //   아직 숨은 것은 다른 부품의 것이고, 살아 있는 부품의 태그가 붙은 단면도 남김
    //   두 번 훑는다: 둘째는 앞면 구멍이 없어져 홀로 남은 뒷면 구멍 (앞면 구멍을 모두 지운 뒤에야 알 수 있음)
    for (int pass = 0; pass < 2; ++pass)
        for (int i = 0; i < concealed.size(); ++i) {
            QGraphicsItem *gi = concealed.at(i);
            if (gi->scene() != scene || reg->hasSymbol(gi->data(MECH_DATA_PART_ID).toString()))
                continue;
            if (pass == 0 ? gi->data(MECH_CONCEALED_HOLE).toBool() : !isLonelyFarHole(scene, gi))
                continue;
            removeSceneItem(undo, scene, gi);
        }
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
    {
        drawOutline(ctx, scene, a);                     // 결과 외형선만 보이게
        ViewEdits::apply(ctx, scene, a);                // 사용자가 고친 선 (2026-12-29)
    }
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
    // 정면도로 돌아오면 리브 발치 R 을 투상도가 그림 → 단면에서 보이던 스케치 호·선과 겹치지 않게 정리 (2026-12-25)
    if (!on)
        EdgeFillet::tidyBossFeet(ctx, scene, a);
    if (undo)
        undo->endMacro();
}

namespace {
// 묶음 A UUID → 다시 그리기 전 부품 선의 레이어 (도면 사이에서 UUID 가 겹치지 않으므로 하나로)
QHash<QString, QString> g_layerMemo;

// 부품의 묶음 A (BoolInto 가 있으면 그 판)
QString layerGroupOf(MyGraphicsScene *scene, const QString &uuid)
{
    const QString into = scene->symbolRegistry()->symbolInfo(uuid).props.value(QStringLiteral("BoolInto")).toString();
    return (!into.isEmpty() && scene->symbolRegistry()->hasSymbol(into)) ? into : uuid;
}
} // namespace

void BoolMenu::rememberLayer(IAppContext *ctx, MyGraphicsScene *scene, const QString &uuid)
{
    if (!ctx || !scene || uuid.isEmpty() || !scene->symbolRegistry()->hasSymbol(uuid))
        return;
    const QString a = layerGroupOf(scene, uuid);
    // 이 묶음의 선 태그: 결과 외형 boolout:<A>, 단면도 sect:<A>:…, 묶음 안 부품들의 투상도 id
    QSet<QString> viewIds;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.key() != a && layerGroupOf(scene, it.key()) != a)
            continue;
        const QJsonArray vs =
            QJsonDocument::fromJson(it.value().props.value(QStringLiteral("Views")).toString().toUtf8()).array();
        for (int i = 0; i < vs.size(); ++i)
            viewIds.insert(vs.at(i).toObject().value(QStringLiteral("id")).toString());
    }
    viewIds.remove(QString());
    const QString outTag = outlineTag(a), sectPrefix = QStringLiteral("sect:") + a + QLatin1Char(':');
    // 외형선이 아닌 레이어 (중심선·숨은선·치수선)
    QSet<QString> skip;
    skip << QStringLiteral("숨은선") << scene->dimensionStyle().dimLineLayer;
    {
        const QString c = DrawingSettingsCommand::s_centerLineLayer;
        skip << (c.isEmpty() ? QStringLiteral("중심선") : c);
    }
    QHash<QString, int> votes;
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        const QString t = items.at(i)->data(MECH_VIEW_ID).toString();
        if (t.isEmpty() || !(t == outTag || t.startsWith(sectPrefix) || viewIds.contains(t)))
            continue;
        const CadItem *ci = dynamic_cast<const CadItem *>(items.at(i));
        const MyEntity *ent = ci ? ci->getEntityData() : nullptr;
        if (!ent || (ent->type() != EntityType::Line && ent->type() != EntityType::Arc &&
                     ent->type() != EntityType::Circle))
            continue;
        const QString l = ci->layerName();
        if (!l.isEmpty() && !skip.contains(l))
            ++votes[l];
    }
    QString best;
    int bestN = 0;
    for (QHash<QString, int>::const_iterator v = votes.constBegin(); v != votes.constEnd(); ++v)
        if (v.value() > bestN) {
            best = v.key();
            bestN = v.value();
        }
    if (!best.isEmpty())
        g_layerMemo.insert(a, best);                    // 선이 하나도 없으면 이전 기억을 그대로 둠
}

QString BoolMenu::rememberedLayer(IAppContext *ctx, MyGraphicsScene *scene, const QString &uuid)
{
    if (!ctx || !scene || uuid.isEmpty())
        return QString();
    const QString l = g_layerMemo.value(layerGroupOf(scene, uuid));
    if (l.isEmpty() || !ctx->layerManager() || !ctx->layerManager()->getLayer(l))
        return QString();                               // 레이어를 지웠으면 쓰지 않음
    return l;
}

void BoolMenu::renameRememberedLayer(MyGraphicsScene *scene, const QString &oldName, const QString &newName)
{
    if (!scene)
        return;
    for (QHash<QString, QString>::iterator it = g_layerMemo.begin(); it != g_layerMemo.end(); ++it)
        if (it.value() == oldName && scene->symbolRegistry()->hasSymbol(it.key()))
            it.value() = newName;
}

void BoolMenu::refreshOutline(IAppContext *ctx, MyGraphicsScene *scene, const QString &a)
{
    if (!ctx || !scene || !ExtrudeFeature::sketchHidden(scene, a))
        return;
    rememberLayer(ctx, scene, a);                       // 지우기 전 결과 외형선의 레이어
    removeOutline(ctx, scene, a);
    drawOutline(ctx, scene, a);
    ViewEdits::apply(ctx, scene, a);                    // 사용자가 고친 선 (2026-12-29)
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
