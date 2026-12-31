#ifndef BORECHAMFER_H
#define BORECHAMFER_H

#include "holefeature.h"
#include "partsymmetry.h"

#include <QLineF>
#include <QList>
#include <QString>
#include <QVector3D>

class CadItem;
class IAppContext;
class MyGraphicsScene;

// ─────────────────────────────────────────────────────────────────────────────
// BoreChamfer — 계산으로 생기는 판 구멍(정면 단면에 축을 배치해 생긴 하우징 구멍 등)의 구멍 면 모따기 C
//   (2026-12-07, 사용자 요청: CHAMFER 에서 우측면도의 그 구멍 원을 고르면 카운터싱크처럼 처리 —
//    정면 단면에는 모따기 모양, 측면도에는 표시 없음, 3D 커터에 반영)
//
//   · 배치 구멍은 도면에 구멍 객체가 없고 그릴 때마다 계산되므로, 모따기는 판 기록 props "BoreChamfers" 에 저장한다
//     (면 위 축 점 x, y, z + 재료 안쪽 방향 nx, ny + 크기 c 의 목록, JSON 문자열)
//   · PlateView::computeHoles 끝에서 apply() 가 같은 축·같은 면의 구멍에 입구(edgeChamfer)·출구(exitChamfer) 모따기를 붙인다
//   · 단면 해칭 빼기·3D 커터는 HoleFeature::cutProfile 이 모따기를 포함하므로 그대로 반영, 측면도 원은 그대로
// ─────────────────────────────────────────────────────────────────────────────
struct SymbolInfo;

class BoreChamfer {
public:
    // 저장된 모따기 하나
    struct Item {
        QVector3D at;        // 구멍 면 위의 축 점 (도면 X, Y, 깊이 Z)
        QVector3D inward;    // 그 면에서 재료 안쪽 방향 (단위, Z 성분 0)
        double c = 0.0;      // 모따기 크기 (45°)
    };

    // 구멍 단면 모서리 R·C 하나 (정면 단면에서 FILLET·CHAMFER 로 구멍 윤곽 두 선을 고름, 2026-12-08)
    //   axisAt = 그 모서리의 축 위 점 (도면 X, Y, 깊이 Z), axisDir = 축 방향 (단위, Z 0), r = 모서리 반지름
    struct Corner {
        QVector3D axisAt;
        QVector3D axisDir;
        double r = 0.0;
        bool round = false;  // R (아니면 C)
        double sT = 0.0;     // 축 방향 변 쪽 길이 (R = 반지름)
        double sR = 0.0;     // 반지름 방향 변 쪽 길이
    };
    static QList<Corner> cornersOf(MyGraphicsScene *scene, const QString &plateUuid);

    // FILLET·CHAMFER 의 두 선(정면 단면 boolout 선, 도면 좌표)의 꼭짓점이 판 구멍 단면의 모서리면 R·C 기록
    //   round = FILLET (size1 = R), 아니면 CHAMFER (size1 = 첫 선 쪽, size2 = 둘째 선 쪽). size1 = 0 이면 그 모서리 기록을 지움
    //   zSection = 단면 깊이. 반환 = 구멍 모서리라 여기서 처리했나. 대칭 편집이 켜져 있으면 거울 자리에도 (oneSide = 이번만 한쪽)
    static bool fromSectionLines(IAppContext *ctx, MyGraphicsScene *scene, const QString &plate, const QLineF &lineA,
                                 const QLineF &lineB, double zSection, bool round, double size1, double size2,
                                 bool oneSide, QString &message, bool &ok);

    // 같은 일을 판 투상도(평면도·측면도 등)에서: 옆 구멍의 숨은선 두 개(뷰 viewId 의 선, 도면 좌표)의 꼭짓점이
    //   그 구멍 모양의 모서리면 R·C 기록 (2026-12-08, 사용자 요청: 평면도 숨은선 두 개도 단면 정면처럼 FILLET)
    static bool fromViewLines(IAppContext *ctx, MyGraphicsScene *scene, const QString &viewId, const QLineF &lineA,
                              const QLineF &lineB, bool round, double size1, double size2, bool oneSide,
                              QString &message, bool &ok);
    // fromViewLines 의 찾기 부분만 (도면을 바꾸지 않음 — 부르는 쪽의 계산 캐시 안에서 불러도 됨, 2026-12-08)
    //   두 선의 꼭짓점이 옆 구멍 모양의 모서리면 true 와 그 모서리 (plate·축 위 점·축 방향·모서리 반지름·첫 선이 축 방향인가)
    struct ViewCorner {
        QString plate;
        QVector3D axisAt;
        QVector3D axisDir;
        double cr = 0.0;
        bool aAxial = false;
    };
    static bool viewCornerOf(MyGraphicsScene *scene, const QString &viewId, const QLineF &lineA, const QLineF &lineB,
                             ViewCorner &out);
    // 찾은 구멍 모서리에 R·C 넣기 (undo + 다시 그리기 — 계산 캐시 밖에서 부름)
    static bool applyViewCorner(IAppContext *ctx, MyGraphicsScene *scene, const ViewCorner &vc, bool round,
                                double size1, double size2, bool oneSide, QString &message, bool &ok);

    // 판을 옮겼을 때: 기록의 자리(도면 X·Y)를 d 만큼 옮김
    static void shift(SymbolInfo &info, const QPointF &d);
    // MOVE 마지막에: 판은 두고 구멍만(또는 구멍은 두고 판만) 옮겨 어느 구멍에도 안 맞게 된 기록을 맞는 자리로.
    //   delta = 옮긴 양. 반환 = 고친 판 수 (고친 판은 다시 그림)
    static int settle(IAppContext *ctx, MyGraphicsScene *scene, const QPointF &delta);

    // 판 기록의 모따기 목록
    static QList<Item> itemsOf(MyGraphicsScene *scene, const QString &plateUuid);
    // computeHoles 결과에 저장된 모따기를 붙임 (같은 축·같은 면)
    static void apply(MyGraphicsScene *scene, const QString &plateUuid, QList<PlateHole> &holes);

    // CHAMFER 첫 선택이 판 투상도의 원(구멍 원)이면: 그 뷰 쪽 구멍 면에 모따기 c 를 넣고 판을 다시 그림 (undo 한 단계)
    //   반환 = 판 투상도 구멍 원이라 여기서 처리했나. message = 명령창 결과, ok = 넣었나. c = 0 이면 모따기를 없앰
    //   대칭 편집이 켜진 부품이면 거울 자리 구멍 면에도 같은 모따기 (oneSide = Shift, 이번만 한쪽)
    static bool fromViewCircle(IAppContext *ctx, MyGraphicsScene *scene, CadItem *circle, double c, QString &message,
                               bool &ok, bool oneSide = false);

private:
    // 구멍 모서리 하나(축 위 점·축 방향·모서리 반지름 cr)에 R·C 기록 + 대칭 자리 + undo + 다시 그리기
    //   aAxial = 첫 선이 축 방향 (C 의 거리 1 이 축 방향 변 쪽)
    static bool applyCorner(IAppContext *ctx, MyGraphicsScene *scene, const QString &plate, const QVector3D &axisAt,
                            const QVector3D &axisDir, double cr, bool aAxial, bool round, double size1, double size2,
                            bool oneSide, QString &message, bool &ok);
    // 켜진 대칭면의 거울 자리 면들을 더한 목록 (첫 항목 = 고른 면)
    static QList<Item> mirroredFaces(const PartSymmetry::Planes &pl, const QList<Item> &faces);
    static QString encode(const QList<Item> &items);
    static QString encodeCorners(const QList<Corner> &items);
    static QList<Corner> decodeCorners(const QString &text);
    static QList<Item> decode(const QString &text);
};

#endif // BORECHAMFER_H
