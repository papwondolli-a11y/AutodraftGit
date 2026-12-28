#ifndef HOLESYMLINK_H
#define HOLESYMLINK_H

#include <QList>
#include <QPainterPath>
#include <QPointF>
#include <QRectF>
#include <QSet>
#include <QString>
#include <QTransform>

class CadItem;
class HoleItem;
class IAppContext;
class MyGraphicsScene;
class QGraphicsItem;

// ─────────────────────────────────────────────────────────────────────────────
// HoleSymLink — 대칭 편집 2단계: 구멍 짝 (2026-12-05, 목업 확인 후 구현)
//
//   대칭면이 켜진 부품(PartSymmetry)에 구멍R·구멍P 를 놓으면 거울 자리에 실제 구멍(HoleItem)을 하나 더 만들고
//   두 구멍에 같은 짝 묶음(HOLE_DATA_SYM_GROUP)을 붙인다. 이후
//   · 속성(지름·탭·깊이·카운터보어 등)을 바꾸면 짝도 (ChangePropertyCommand 가 부름 — undo/redo 도 같은 길)
//   · 옮기면 짝은 거울 방향으로 (MoveTool 이 부름)
//   · 지우면 짝도 (ProjectionView::syncAfterErase)
//   짝 관계(어느 대칭면 거울인가)는 따로 저장하지 않고 두 구멍의 지금 위치로 판별:
//     Y 가 같으면 좌우 거울(세로 대칭선), X 가 같으면 상하 거울, 둘 다 다르면 점대칭 (두 면 모두).
//     판 뷰는 축과 나란한 뷰만 대칭을 적용하므로 이 세 가지뿐이다.
//   정면도에 놓은 구멍은 좌우·상하만 (앞뒤 거울 짝은 뒷면에서 파고드는 구멍이라 정면도로 나타낼 수 없음 —
//   관통 구멍은 앞뒤 거울이 자기 자신). 측면도·평면도는 PartSymmetry::viewMirrors (앞뒤 포함).
//   측면도·평면도에서 보는 방향과 수직인 대칭면의 짝은 같은 도면 자리의 "뒷면 구멍"(HOLE_DATA_FAR_FACE, 화면에서는
//   숨김)으로 만든다 — 막힌 구멍·탭 구멍이 반대쪽 면에도 생김 (2026-12-07). 관통 구멍은 만들지 않음.
//   부품 배치로 생긴 구멍은 대칭을 적용하지 않음 (실제 부품이 있어야 생기는 구멍).
// ─────────────────────────────────────────────────────────────────────────────
class HoleSymLink {
public:
    // 이번 배치는 한쪽만 — Shift 를 누르고 있거나 MCP oneSide
    static bool oneSideNow();
    static void setForceOneSide(bool on);

    // 도면(장면) 점 p 에 놓는 구멍의 거울 변환들 (장면 좌표). 대칭이 켜진 판 정면·판 뷰가 아니면 빈 목록
    //   owner = 찾은 부품(판 묶음 A) UUID
    //   farFlips = 변환마다 앞뒤(보는 방향)를 뒤집는가 — true 면 짝은 반대쪽 면에서 파고드는 구멍(HOLE_DATA_FAR_FACE).
    //   측면도·평면도에서 보는 방향과 수직인 대칭면의 거울은 도면 자리가 같으므로(자기 자리) 이 표시로 구분 (2026-12-07)
    static QList<QTransform> mirrorsAt(MyGraphicsScene *scene, const QPointF &p, QString *owner = nullptr,
                                       QList<bool> *farFlips = nullptr);
    // 새로 만든 구멍들의 거울 짝 만들기 (undo 매크로 안에서). 거울 자리에 이미 구멍이 있거나 대칭면 위면 건너뜀.
    //   반환 = 만든 짝 구멍 수
    //   syncArea 를 주면 투상도를 다시 그리지 않고 짝 구멍 범위를 거기에 더함 — 부르는 쪽이 원래 구멍과 함께 한 번에
    //   syncHoleLinks 로 다시 그린다 (같은 부품을 두 번 다시 그리지 않게, 2026-12-08)
    static int mirrorNew(IAppContext *ctx, MyGraphicsScene *scene, const QList<HoleItem *> &made,
                         QRectF *syncArea = nullptr);
    // 복사한 구멍 마무리 (COPY·원본을 남기는 MIRROR·붙여넣기 뒤 이동, 같은 undo 매크로 안. 2026-12-28, 사용자 보고):
    //   함께 복사한 중심선 묶기 → 서로 거울 자리인 복사본끼리 짝 → 나머지는 거울 자리에 짝 구멍 → 투상도 갱신.
    //   pairs = (원본, 복사본) — 구멍·선이 아닌 것은 무시. 원본은 nullptr 가능
    static void finishCopies(IAppContext *ctx, MyGraphicsScene *scene,
                             const QList<QPair<QGraphicsItem *, QGraphicsItem *>> &pairs);
    // 옮기려는 것 중 붙여넣은 구멍(MECH_PASTE_EXTRUDE = "hole")이 아직 원본 구멍과 겹친 자리인 것 — 옮긴 뒤 finishCopies
    static QList<QPair<QGraphicsItem *, QGraphicsItem *>> pastedHolesIn(MyGraphicsScene *scene,
                                                                        const QSet<QGraphicsItem *> &moved);
    // 구멍 미리보기 경로(장면 좌표)에 거울 자리 경로를 더함. pos = 구멍 중심
    //   ctx 를 주면 도면(undo 스택)이 그대로인 동안 판 뷰·거울 변환을 기억해 마우스 이동마다 다시 계산하지 않음 (2026-12-08)
    static QPainterPath withMirrors(MyGraphicsScene *scene, const QPainterPath &ghost, const QPointF &pos,
                                    IAppContext *ctx = nullptr);

    // 같은 짝 묶음의 다른 구멍들
    static QList<HoleItem *> partners(const HoleItem *hole);
    // 두 짝 구멍의 지금 위치 a → b 의 거울 변환 (같은 자리 = 앞뒤 거울 짝 → 항등 변환)
    static QTransform relation(const QPointF &a, const QPointF &b);

    // ChangePropertyCommand 의 redo/undo 가 구멍 속성을 바꾼 직후 부름 (oldPos = 바꾸기 전 구멍 위치).
    //   짝도 같은 값으로 (위치는 거울로, 반원 표시 좌·우는 좌우 거울이면 바꿔서). 짝 중심선도 맞춤
    static void afterPropertyChange(CadItem *item, const QString &key, const QPointF &oldPos);
    // MOVE 로 구멍을 옮긴 뒤 (같은 undo 매크로): 함께 옮기지 않은 짝을 거울 방향으로 (짝 중심선 포함)
    static void followMove(IAppContext *ctx, MyGraphicsScene *scene, const QSet<QGraphicsItem *> &moved,
                           const QPointF &delta);
    // 지운 구멍들의 짝 묶음 (ProjectionView::viewIdsOf 가 "holesym:<묶음>" 으로 기억)
    static QStringList groupsOf(const QList<QGraphicsItem *> &items);
    // 지우기 뒤: 그 묶음에 남은 짝 구멍과 중심선도 지움 (undo 매크로 안). 반환 = 지운 구멍 수
    static int eraseGroups(IAppContext *ctx, MyGraphicsScene *scene, const QStringList &groups);

    // 판 묶음 A 의 구멍 중 거울 자리에 구멍이 없는 것 (대칭 편집 메뉴 "짝 없는 구멍 짝 만들기")
    static QList<HoleItem *> unpaired(MyGraphicsScene *scene, const QString &plate);
    // 오른쪽 클릭: 짝이 있는 구멍이면 [대칭 짝 끊기 / 짝 구멍 선택] 메뉴. 처리했으면 true
    static bool execContextMenu(IAppContext *ctx, MyGraphicsScene *scene, const QPointF &pos);
    // 짝 끊기 (undo 가능): 이 구멍만 묶음에서 빠짐.
    //   같은 자리의 뒷면 짝은 이 구멍과 함께 빠져 둘만 새 묶음 (뒷면 구멍은 화면에 없어 따로 끊을 수 없음).
    //   짝이 뒷면 구멍뿐이면 그 뒷면 구멍을 지움 (이 면에만 구멍) — 2026-12-07
    static void unlink(IAppContext *ctx, HoleItem *hole);

private:
    // 구멍과 함께 만든 중심선들 (같은 HOLE_DATA_GROUP_ID 의 선)
    static QList<QGraphicsItem *> centerLines(const HoleItem *hole);
};

#endif // HOLESYMLINK_H
