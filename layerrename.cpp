#include "layerrename.h"

#include "booltool.h"
#include "caditem.h"
#include "documentsettings.h"
#include "doorlayersettings.h"
#include "drawingsettingscommand.h"
#include "iappcontext.h"
#include "layermanager.h"
#include "mygraphicsscene.h"
#include "planwindowtool.h"
#include "scenesymbolregistry.h"
#include "twolinetool.h"

#include <QGraphicsItem>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>

namespace {

// 블록 목록의 "폴더별 레이어"는 도구 기본값이 아니라 프로그램 전체 설정이라 도면에 옮기지 않는다
const QString kBlockFolderGroup = QStringLiteral("blockPaletteFolderLayers/");

// 이 도면의 도구 기본값. 새로 적은 키를 돌려준다.
QStringList renameDocumentSettings(MyGraphicsScene *scene, const QString &oldName, const QString &newName)
{
    DocumentSettings *settings = scene->documentSettings();
    const QVariantMap values = settings->toJson().toVariantMap();
    for (QVariantMap::const_iterator it = values.constBegin(); it != values.constEnd(); ++it) {
        bool changed = false;
        const QVariant v = LayerRename::renamedValue(it.key(), it.value(), oldName, newName, &changed);
        if (changed)
            settings->setValue(it.key(), v);
    }

    // 이 도면에 값이 없으면 도구는 프로그램 전체 설정의 이름을 쓴다. 그 설정은 다른 도면도 함께
    // 쓰므로 고치지 않고, 이 도면에만 새 이름을 적어 둔다.
    QStringList added;
    QSettings global;
    const QStringList keys = global.allKeys();
    for (int i = 0; i < keys.size(); ++i) {
        const QString &key = keys.at(i);
        if (!key.contains(QLatin1Char('/')) || key.startsWith(kBlockFolderGroup) || settings->contains(key))
            continue;
        bool changed = false;
        const QVariant v = LayerRename::renamedValue(key, global.value(key), oldName, newName, &changed);
        if (changed) {
            settings->setValue(key, v);
            added.append(key);
        }
    }
    return added;
}

// 문·창·부품 기록
void renameSymbols(MyGraphicsScene *scene, const QString &oldName, const QString &newName)
{
    SceneSymbolRegistry *registry = scene->symbolRegistry();
    const QMap<QString, SymbolInfo> symbols = registry->allSymbols(); // 고치는 동안 바뀌지 않게 복사
    for (QMap<QString, SymbolInfo>::const_iterator it = symbols.constBegin(); it != symbols.constEnd(); ++it) {
        SymbolInfo info = it.value();
        bool anyChanged = false;
        for (QMap<QString, QVariant>::const_iterator p = it.value().props.constBegin();
             p != it.value().props.constEnd(); ++p) {
            bool changed = false;
            const QVariant v = LayerRename::renamedValue(p.key(), p.value(), oldName, newName, &changed);
            if (changed) {
                info.props.insert(p.key(), v);
                anyChanged = true;
            }
        }
        if (anyChanged)
            registry->registerSymbol(it.key(), info);
    }
}

// 도구가 메모리에 들고 있는 이름. 도구를 다시 켜면 도면 값으로 채워지지만, 지금 켜져 있는 도구도
// 바로 새 이름을 쓰게 한다.
void renameToolValues(const QString &oldName, const QString &newName)
{
    if (DoorLayerSettings::frameLayer() == oldName)
        DoorLayerSettings::setFrameLayer(newName);
    if (DoorLayerSettings::otherLayer() == oldName)
        DoorLayerSettings::setOtherLayer(newName);
    if (DoorLayerSettings::trimExcludeLayer() == oldName)
        DoorLayerSettings::setTrimExcludeLayer(newName);

    if (PlanWindowTool::frameLayer() == oldName)
        PlanWindowTool::setFrameLayer(newName);
    if (PlanWindowTool::otherLayer() == oldName)
        PlanWindowTool::setOtherLayer(newName);
    if (PlanWindowTool::trimExcludeLayer() == oldName)
        PlanWindowTool::setTrimExcludeLayer(newName);

    if (TwoLineTool::globalLayerName() == oldName)
        TwoLineTool::setGlobalLayerName(newName);
    if (TwoLineTool::globalCenterLineLayerName() == oldName)
        TwoLineTool::setGlobalCenterLineLayerName(newName);
    if (TwoLineTool::globalMortarLayerName() == oldName)
        TwoLineTool::setGlobalMortarLayerName(newName);
    if (TwoLineTool::globalSpaceLayerName() == oldName)
        TwoLineTool::setGlobalSpaceLayerName(newName);
}

// 복사해 둔 객체: 이름을 바꾼 뒤 붙여넣어도 없는 레이어로 가지 않게 한다
void renameClipboard(QGraphicsItem *item, const QString &oldName, const QString &newName)
{
    if (CadItem *cad = dynamic_cast<CadItem *>(item))
        cad->renameLayer(oldName, newName);
    const QList<QGraphicsItem *> children = item->childItems();
    for (int i = 0; i < children.size(); ++i)
        renameClipboard(children.at(i), oldName, newName);
}

} // namespace

bool LayerRename::isFixedName(const QString &name)
{
    return name == QLatin1String("Default") || name == QLatin1String("0");
}

QVariant LayerRename::renamedValue(const QString &key, const QVariant &value,
                                   const QString &oldName, const QString &newName, bool *changed)
{
    const int type = value.typeId();

    // 묶음: 안의 키마다 다시 살핀다. {"layers": {"beam": 이름}} 처럼 바깥 키에만 "layer" 가
    // 있을 수도 있으므로 키를 이어 붙여 넘긴다.
    if (type == QMetaType::QVariantMap) {
        QVariantMap map = value.toMap();
        bool any = false;
        const QStringList keys = map.keys();
        for (int i = 0; i < keys.size(); ++i) {
            bool one = false;
            const QVariant v = renamedValue(key + QLatin1Char('/') + keys.at(i), map.value(keys.at(i)),
                                            oldName, newName, &one);
            if (one) {
                map.insert(keys.at(i), v);
                any = true;
            }
        }
        if (!any)
            return value;
        *changed = true;
        return map;
    }
    if (type == QMetaType::QVariantList || type == QMetaType::QStringList) {
        QVariantList list = value.toList();
        bool any = false;
        for (int i = 0; i < list.size(); ++i) {
            bool one = false;
            const QVariant v = renamedValue(key, list.at(i), oldName, newName, &one);
            if (one) {
                list[i] = v;
                any = true;
            }
        }
        if (!any)
            return value;
        *changed = true;
        if (type == QMetaType::QStringList)
            return QVariant(list).toStringList();
        return list;
    }
    if (type != QMetaType::QString)
        return value;

    const QString text = value.toString();
    if (text == oldName) {
        if (!key.contains(QLatin1String("layer"), Qt::CaseInsensitive))
            return value; // 우연히 같은 글자
        *changed = true;
        return newName;
    }

    // JSON 글자로 저장된 설정 (축 도구, 보 일람표)
    if (text.startsWith(QLatin1Char('{')) && text.contains(oldName)) {
        const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8());
        if (!doc.isObject())
            return value;
        bool any = false;
        const QVariant v = renamedValue(key, doc.object().toVariantMap(), oldName, newName, &any);
        if (!any)
            return value;
        *changed = true;
        return QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(v.toMap())).toJson(QJsonDocument::Compact));
    }
    return value;
}

QStringList LayerRename::apply(MyGraphicsScene *scene, LayerManager *layers,
                               const QString &oldName, const QString &newName)
{
    if (!scene || !layers || oldName == newName)
        return QStringList();

    IAppContext *ctx = scene->context();

    // 화면(도구 모음·레이어 표)은 레이어 표가 바뀔 때 다시 그려진다. 그때 모두 새 이름이도록
    // 나머지를 먼저 바꾸고 레이어 표를 마지막에 바꾼다.
    const bool joined = scene->renameLayer(oldName, newName);
    const QStringList added = renameDocumentSettings(scene, oldName, newName);
    renameSymbols(scene, oldName, newName);
    renameToolValues(oldName, newName);
    BoolMenu::renameRememberedLayer(scene, oldName, newName);
    if (ctx) {
        const QList<CadItem *> copied = ctx->clipboardItems();
        for (int i = 0; i < copied.size(); ++i)
            renameClipboard(copied.at(i), oldName, newName);
        if (ctx->textLayerName() == oldName)
            ctx->setTextLayerName(newName);
        if (ctx->activeScene() == scene)
            DrawingSettingsCommand::syncCenterLineLayer(scene);
    }

    // 되돌릴 때 그 이름의 레이어를 사용자가 이미 새로 만들어 두었으면 표는 그대로 두고 객체만 옮긴다
    const bool renamed = layers->renameLayer(oldName, newName);
    if (joined || !renamed) {
        // 두 묶음이 합쳐졌으므로 색과 켜짐을 레이어 표에 다시 맞춘다
        if (layers->getLayer(newName))
            emit layers->layerPropertyChanged(newName);
        if (layers->getLayer(oldName))
            emit layers->layerPropertyChanged(oldName);
    }

    // 속성창이 옛 이름을 보여 주지 않게 선택 내용을 다시 알린다
    if (!scene->selectedItems().isEmpty())
        emit scene->selectionChanged();
    return added;
}

// ── RenameLayerCommand ───────────────────────────────────────────────────────
RenameLayerCommand::RenameLayerCommand(MyGraphicsScene *scene, LayerManager *layers,
                                       const QString &oldName, const QString &newName,
                                       QUndoCommand *parent)
    : QUndoCommand(parent), m_scene(scene), m_layers(layers), m_oldName(oldName), m_newName(newName)
{
    setText("Rename Layer");
}

void RenameLayerCommand::redo()
{
    m_addedKeys = LayerRename::apply(m_scene, m_layers, m_oldName, m_newName);
}

void RenameLayerCommand::undo()
{
    // 이름을 바꾸면서 새로 적은 설정은 지운다 → 다시 프로그램 전체 설정을 따른다
    if (m_scene)
        for (int i = 0; i < m_addedKeys.size(); ++i)
            m_scene->documentSettings()->remove(m_addedKeys.at(i));
    m_addedKeys.clear();
    LayerRename::apply(m_scene, m_layers, m_newName, m_oldName);
}
