#ifndef HOLESECTIONFOLLOW_H
#define HOLESECTIONFOLLOW_H

#include "myvector.h"

#include <QList>

class CadItem;
class MyGraphicsScene;
class QGraphicsItem;
class QUndoStack;

// ─────────────────────────────────────────────────────────────────────────────
// HoleSectionFollow — 구멍 단면을 옮기면 단면의 자리 표시도 따라가게 함 (2026-12-31)
//
//   구멍 단면 도구로 그린 선에는 상단면 기준점·깊이 방향·두께가 표시(setData)로 붙어 있고,
//   구멍을 고쳐 단면을 다시 그릴 때와 3D 가 구멍을 뚫을 때는 선이 아니라 이 표시를 읽는다.
//   이동·회전·대칭·축척·신축이 표시를 고치지 않아, 옮긴 단면이 옛 자리로 돌아가거나 3D 구멍이 사라졌다.
//
//   사용법 (도구의 실행 취소 묶음 안에서, 객체를 옮기기 전):
//     const QList<QGraphicsItem *> lines = HoleSectionFollow::wholeSections(scene, 고른 객체들);
//     HoleSectionFollow::moved(lines, delta, undo);
//
//   단면의 보이는 선을 모두 골랐을 때만 따라간다. 일부만 옮기면 선마다 표시가 달라져 구멍이 둘로 보이기 때문.
//   투상도가 자동으로 그린 단면(MECH_VIEW_ID)은 투상도가 관리하므로 뺀다.
// ─────────────────────────────────────────────────────────────────────────────
class HoleSectionFollow {
public:
    // items 안에 통째로 들어 있는 구멍 단면들의 선 (꺼진 레이어의 선도 포함)
    static QList<QGraphicsItem *> wholeSections(MyGraphicsScene *scene, const QList<CadItem *> &items);

    static void moved(const QList<QGraphicsItem *> &lines, const MyVector &delta, QUndoStack *undo);
    static void rotated(const QList<QGraphicsItem *> &lines, const MyVector &base, double angleDeg, QUndoStack *undo);
    static void mirrored(const QList<QGraphicsItem *> &lines, const MyVector &p1, const MyVector &p2, QUndoStack *undo);
    static void scaled(const QList<QGraphicsItem *> &lines, const MyVector &base, double factor, QUndoStack *undo);
};

#endif // HOLESECTIONFOLLOW_H
