#ifndef OPENINGTRIM_H
#define OPENINGTRIM_H

#include <QList>
#include <QString>

class LineItem;
class MyGraphicsScene;
class QGraphicsItem;
class QUndoStack;

// ─────────────────────────────────────────────────────────────────────────────
// OpeningTrim — 문·창을 놓을 때 "일반선으로 그린 벽"을 자르는 공용 코드 (2026-12-31)
//
//   예전에는 문 도구 6개와 창문 도구가 같은 코드를 하나씩 복사해 가지고 있었고, 모두 같은 문제가 있었다.
//     - 벽을 가로지르는 긴 축선이 문 너비 안에 있으면 통째로 지워졌다.
//     - 블록(가구 등) 안의 선까지 벽으로 보고 잘랐다. 블록 안 선은 좌표 기준이 블록이라 멀리 있는 가구가
//       깨졌고, 실행 취소해도 블록 안으로 돌아가지 않았다.
//
//   로컬 좌표: 원점 (ox, oy) = 개구부 시작점, +X = 벽 방향(c, s), +Y = 벽 두께 방향.
//   개구부는 X = 0 ~ width, Y = yLow ~ yHigh.
// ─────────────────────────────────────────────────────────────────────────────
class OpeningTrim {
public:
    // 블록 안에 든 객체인가 (블록 안 선의 좌표는 도면 좌표가 아니므로 벽으로 쓰면 안 된다)
    static bool isInsideBlock(const QGraphicsItem *item);

    // 자를 후보: 도면에 직접 놓인 일반선.
    //   다중선(따로 자름), 문·창에 속한 선, 블록 안의 선, 제외 레이어의 선은 뺀다.
    static QList<LineItem *> generalLines(MyGraphicsScene *scene, const QString &excludeLayer);

    // 후보 중 벽선을 개구부 너비만큼 자른다 (실행 취소 가능).
    //   자르는 선 : 벽과 나란한 선, 그리고 개구부 안에서 벽 두께를 벗어나지 않는 선(벽 끝 마감선 등)
    //   남기는 선 : 벽을 가로질러 두께 밖으로 나가는 선 (축선, 다른 벽, 가구 선)
    static void trimGeneralLines(MyGraphicsScene *scene, const QList<LineItem *> &candidates,
                                 double ox, double oy, double c, double s,
                                 double width, double yLow, double yHigh,
                                 QUndoStack *stack);
};

#endif // OPENINGTRIM_H
