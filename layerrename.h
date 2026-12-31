#ifndef LAYERRENAME_H
#define LAYERRENAME_H

#include <QString>
#include <QStringList>
#include <QUndoCommand>
#include <QVariant>

class LayerManager;
class MyGraphicsScene;

// ─────────────────────────────────────────────────────────────────────────────
// LayerRename — 레이어 이름을 쓰는 곳을 모두 찾아 한꺼번에 바꾼다 (2026-12-31)
//
//   레이어 이름은 레이어 표에만 있지 않다. 객체, 객체가 들어가는 레이어 묶음, 구멍·표면거칠기의
//   부분별 레이어, 치수선·치수문자 레이어, 도구 기본값, 문·창 기록에도 이름 그대로 저장된다.
//   표의 이름만 바꾸면 나머지는 없는 레이어를 가리키게 된다.
//
//   새로 레이어 이름을 저장하는 기능을 만들 때:
//     · 도구 기본값·심볼 기록은 키 이름에 "Layer" 가 들어 있으면 여기서 자동으로 바뀐다.
//     · 객체 안에 따로 가진 이름은 CadItem::renameLayer 를 재정의한다.
// ─────────────────────────────────────────────────────────────────────────────
namespace LayerRename {

// 바꿀 수 있는 이름인지. "Default" 와 "0" 은 블록이 특별하게 쓰므로 바꾸지 않는다.
bool isFixedName(const QString &name);

// 도면 하나에서 oldName 을 newName 으로 바꾼다 (레이어 표 포함)
// 돌려주는 값: 프로그램 전체 설정 대신 쓰려고 이 도면에 새로 적은 설정의 키 (되돌릴 때 지운다)
QStringList apply(MyGraphicsScene *scene, LayerManager *layers,
                  const QString &oldName, const QString &newName);

// 저장된 값 하나에서 레이어 이름을 바꾼다. 안에 든 묶음과 JSON 글자도 살핀다.
//   key 에 "layer" 가 들어 있는 값만 레이어 이름으로 본다. 바뀐 것이 있으면 *changed = true
QVariant renamedValue(const QString &key, const QVariant &value,
                      const QString &oldName, const QString &newName, bool *changed);

} // namespace LayerRename

// ─────────────────────────────────────────────────────────────────────────────
// RenameLayerCommand — 레이어 이름 바꾸기의 실행 취소/다시 실행
//   다른 명령들(객체 추가·삭제, 레이어 바꾸기)은 만들어질 때의 레이어 이름을 들고 있다.
//   이름 바꾸기도 같은 순서에 넣어야 되돌릴 때 이름이 서로 맞는다.
// ─────────────────────────────────────────────────────────────────────────────
class RenameLayerCommand : public QUndoCommand {
public:
    RenameLayerCommand(MyGraphicsScene *scene, LayerManager *layers,
                       const QString &oldName, const QString &newName,
                       QUndoCommand *parent = nullptr);
    void redo() override;
    void undo() override;

private:
    MyGraphicsScene *m_scene;
    LayerManager    *m_layers;
    QString          m_oldName;
    QString          m_newName;
    QStringList      m_addedKeys; // redo 가 이 도면에 새로 적은 설정
};

#endif // LAYERRENAME_H
