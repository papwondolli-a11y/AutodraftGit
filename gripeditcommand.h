#ifndef GRIPEDITCOMMAND_H
#define GRIPEDITCOMMAND_H

#include <QList>
#include <QUndoCommand>

class CadItem;

// ==========================================================
// 그립 편집을 실행 취소에 남기는 명령
//  · "반대로 옮기기"는 호·타원·치수가 정확히 돌아오지 않으므로,
//    편집 전/후의 모양을 복제본으로 통째로 보관했다가 되돌린다.
//  · 쓰는 법: 편집 전에 만들고 → 그립을 옮기고 → captureAfter() → push
//  · 대칭 짝 구멍처럼 함께 바뀌는 객체도 목록에 같이 넣는다.
// ==========================================================
class GripEditCommand : public QUndoCommand {
public:
    explicit GripEditCommand(const QList<CadItem *> &items,
                             QUndoCommand *parent = nullptr);
    ~GripEditCommand() override;

    // 그립 하나를 옮길 때 함께 바뀌는 객체 목록 (구멍이면 짝 구멍·짝 중심선·구멍 콜아웃 포함)
    static QList<CadItem *> affectedItems(CadItem *item);

    // 그립을 옮긴 뒤의 모양을 보관한다 (push 하기 전에 한 번 부른다)
    void captureAfter();

    void undo() override;
    void redo() override;

private:
    // 보관한 모양을 실제 객체에 되돌린다
    void apply(const QList<CadItem *> &shapes);

    QList<CadItem *> m_items;   // 실제 객체 (소유하지 않음)
    QList<CadItem *> m_before;  // 편집 전 모양 (소유)
    QList<CadItem *> m_after;   // 편집 후 모양 (소유)
    bool m_firstRedo = true;    // push 직후의 redo 는 이미 반영되어 있으므로 건너뛴다
};

#endif // GRIPEDITCOMMAND_H
