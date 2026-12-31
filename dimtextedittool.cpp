#include "dimtextedittool.h"
#include "appcontext.h"
#include "gripeditcommand.h"
#include "commanddock.h"
#include "iappcontext.h"
#include "mygraphicsscene.h"
#include "basedimensionitem.h"
#include "dimtexteditdialog.h"
#include <QUndoStack>

DimTextEditTool::DimTextEditTool(QObject *parent)
    : AbstractTool(parent) {}

void DimTextEditTool::activate(MyGraphicsScene *scene) {
    AbstractTool::activate(scene);

    IAppContext *ctx = getContext();
    if (ctx && ctx->commandDock()) {
        ctx->commandDock()->setToolActive(true);
        ctx->commandDock()->logMessage(tr("DIMEDIT (치수 문자 편집)"), CommandDock::Command);
        ctx->commandDock()->showInteractivePrompt(tr(" 편집할 치수문자을 선택 하세요 : "), {});
    }
}

void DimTextEditTool::deactivate() {
    onCancel();
    AbstractTool::deactivate();
}

void DimTextEditTool::mousePress(QPointF pos, Qt::MouseButton button) {
    if (button == Qt::RightButton) {
        onCancel();
        return;
    }
    if (button != Qt::LeftButton || !m_scene) return;

    // 1. 클릭 위치에서 치수선 찾기 (정밀 타겟팅 지원)
    QGraphicsItem *item = m_scene->itemAt(pos, QTransform());
    BaseDimensionItem *dim = dynamic_cast<BaseDimensionItem *>(item);

    if (!dim) {
        QList<QGraphicsItem *> items = m_scene->items(QRectF(pos.x() - 5, pos.y() - 5, 10, 10));
        for (int i = 0; i < items.size(); ++i) {
            if ((dim = dynamic_cast<BaseDimensionItem *>(items[i]))) break;
        }
    }

    // 2. 치수선을 찾았다면 속성을 읽어와 대화상자 표시
    if (dim) {
        const QMap<QString, QVariant> props = dim->getProperties();

        DimTextEditData initialData;
        // [수정] "Content"는 머리말/꼬리말이 이미 합쳐진 문자열이라 그대로 쓰면
        // OK 시 머리말/꼬리말이 중복 표기되는 버그가 있었다. 합쳐지기 전의
        // 순수 본문값(RawValue)을 써야 한다.
        initialData.content      = props.value("RawValue").toString();
        initialData.prefix       = props.value("Prefix").toString();
        initialData.suffix       = props.value("Suffix").toString();
        initialData.tolType      = props.value("TolType").toInt();
        initialData.tolUpper     = props.value("TolUpper").toDouble();
        initialData.tolLower     = props.value("TolLower").toDouble();
        initialData.fitCode      = props.value("FitCode").toString();
        initialData.fitShowValues = props.value("FitShowValues").toBool();
        initialData.tolPrecision = props.value("TolPrecision").toInt();
        initialData.tolUseAngle  = props.value("TolUseAngle").toBool();

        // 모달 다이얼로그 띄우기
        DimTextEditDialog dlg(initialData);
        // 비교 기준은 대화상자가 처음 보여 준 값이다. 대화상자는 공차를 소수 3자리로 반올림하고
        // 한계치 유형은 "없음"으로 보여 주므로, 원래 값과 비교하면 손대지 않은 항목도 바뀐 것이 된다.
        const DimTextEditData shownData = dlg.getData();
        if (dlg.exec() == QDialog::Accepted) {
            applyEdit(dim, shownData, dlg.getData());
        }

        // 편집 완료 후 다음 객체 선택을 위해 프롬프트 유지
        if (getContext() && getContext()->commandDock()) {
            getContext()->commandDock()->showInteractivePrompt(tr(" 편집할 치수문자을 선택 하세요 : "), {});
        }
    }

}

bool DimTextEditTool::applyEdit(BaseDimensionItem *dim, const DimTextEditData &before,
                                const DimTextEditData &after) {
    if (!dim)
        return false;

    // 사용자가 실제로 바꾼 항목만 적용한다. 예전에는 확인만 눌러도 모든 항목을 다시 써서,
    // 자동 측정값이 고정 글자가 되고 형상을 바꿔도 숫자가 따라오지 않았다.
    const bool contentChanged = after.content != before.content;
    const bool affixChanged = after.prefix != before.prefix || after.suffix != before.suffix;
    // 끼워맞춤을 새로 고른 때는 대화상자에 보인 자릿수를 그대로 쓴다 (사용자가 2자리로 낮췄을 수 있음)
    const int fit = static_cast<int>(ToleranceType::FitCode);
    const bool precisionChanged = after.tolPrecision != before.tolPrecision ||
                                  (after.tolType == fit && before.tolType != fit);

    const bool tolChanged = after.tolType != before.tolType || after.tolUpper != before.tolUpper ||
                            after.tolLower != before.tolLower || after.fitCode != before.fitCode ||
                            after.fitShowValues != before.fitShowValues ||
                            after.tolUseAngle != before.tolUseAngle;

    if (!contentChanged && !affixChanged && !precisionChanged && !tolChanged)
        return false;

    // 편집 전 치수 전체를 보관해 되돌린다 ("스타일 따름" 자릿수, 자동 측정 상태까지 그대로 돌아온다)
    GripEditCommand *command = new GripEditCommand(QList<CadItem *>() << dim);
    command->setText(tr("Edit Dimension Text"));

    if (contentChanged)
        dim->setProperty("Content", after.content); // 비우면 자동 측정값
    if (affixChanged) {
        dim->setProperty("Prefix", after.prefix);
        dim->setProperty("Suffix", after.suffix);
    }
    const int oldPrecision = dim->data().tolPrecision; // -1 이면 스타일 따름
    if (tolChanged) {
        dim->setProperty("TolUpper", after.tolUpper);
        dim->setProperty("TolLower", after.tolLower);
        dim->setProperty("FitCode", after.fitCode);
        dim->setProperty("FitShowValues", after.fitShowValues);
        dim->setProperty("TolUseAngle", after.tolUseAngle);
        // 위 항목들이 공차 유형을 저절로 켤 수 있으므로 유형은 마지막에 정한다
        dim->setProperty("TolType", after.tolType);
    }
    // 공차값을 넣으면 자릿수가 저절로 늘어나므로, 대화상자에 보인 대로 되돌려 놓는다
    dim->setProperty("TolPrecision", precisionChanged ? after.tolPrecision : oldPrecision);

    command->captureAfter();
    IAppContext *ctx = getContext();
    if (ctx && ctx->undoStack())
        ctx->undoStack()->push(command);
    else
        delete command;
    return true;
}

void DimTextEditTool::mouseMove(QPointF pos) { Q_UNUSED(pos); }
void DimTextEditTool::mouseRelease(QPointF pos, Qt::MouseButton button) { Q_UNUSED(pos); Q_UNUSED(button); }
bool DimTextEditTool::processCommand(const QString &command) { Q_UNUSED(command); return false; }

void DimTextEditTool::onFinish() {
    if (m_scene) m_scene->clearOverlay();
    emit toolFinished();
}

void DimTextEditTool::onCancel() {
    if (m_scene) m_scene->clearOverlay();
    if (getContext() && getContext()->commandDock()) {
        getContext()->commandDock()->setPrompt(" Command : ");
    }
    emit toolFinished();
}