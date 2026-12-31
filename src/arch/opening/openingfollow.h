#ifndef OPENINGFOLLOW_H
#define OPENINGFOLLOW_H

#include "myvector.h"

#include <QList>
#include <QStringList>

class CadItem;
class MyGraphicsScene;
class QGraphicsItem;
class QUndoStack;
struct SymbolInfo;

// ─────────────────────────────────────────────────────────────────────────────
// OpeningFollow — 문·창을 옮기면 놓인 자리 기록도 따라가게 함 (2026-12-31)
//
//   문·창은 선과 호로 그려지고, 놓인 자리(ox·oy·angleDeg·flipY)와 치수는 심볼 기록에 따로 있다.
//   속성창에서 값을 고치거나 지울 때, 그리고 건물 3D 가 개구부를 뚫을 때는 이 기록을 쓴다.
//   이동·회전·대칭·축척·신축이 기록을 고치지 않아, 옮긴 문을 고치면 옛 자리로 돌아갔다.
//
//   사용법 (도구의 실행 취소 묶음 안에서):
//     const QStringList doors = OpeningFollow::wholeOpenings(scene, 고른 객체들);
//     ... 객체를 옮기는 명령들 ...
//     OpeningFollow::moved(scene, doors, delta, undo);
//
//   문·창의 보이는 선을 모두 골랐을 때만 따라간다 (일부만 옮긴 것은 문을 옮긴 것이 아님).
// ─────────────────────────────────────────────────────────────────────────────
class OpeningFollow {
public:
    // items 안에 통째로 들어 있는 문·창 심볼
    static QStringList wholeOpenings(MyGraphicsScene *scene, const QList<CadItem *> &items);

    static void moved(MyGraphicsScene *scene, const QStringList &ids, const MyVector &delta, QUndoStack *undo);
    static void rotated(MyGraphicsScene *scene, const QStringList &ids, const MyVector &base, double angleDeg,
                        QUndoStack *undo);
    static void mirrored(MyGraphicsScene *scene, const QStringList &ids, const MyVector &p1, const MyVector &p2,
                         QUndoStack *undo);
    static void scaled(MyGraphicsScene *scene, const QStringList &ids, const MyVector &base, double factor,
                       QUndoStack *undo);

    // 문·창을 지울 때 끊긴 다중선 벽을 다시 잇는다. width = 개구부 너비.
    //   문만 옮기고 벽은 그대로 둔 경우에는 처음 놓았던 자리의 벽을 잇는다.
    static void restoreWall(MyGraphicsScene *scene, const SymbolInfo &info, double width, QUndoStack *undo);
};

#endif // OPENINGFOLLOW_H
