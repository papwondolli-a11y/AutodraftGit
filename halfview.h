#ifndef HALFVIEW_H
#define HALFVIEW_H

#include "partsymmetry.h"
#include "plateview.h"

#include <QList>
#include <QPointF>
#include <QSet>
#include <QString>
#include <QTransform>

class HoleItem;
class IAppContext;
class MyGraphicsScene;
class QGraphicsItem;

// ─────────────────────────────────────────────────────────────────────────────
// HalfView — 대칭 부품의 반쪽 투상도 (2026-12-05, 사용자 요청·목업 A안: 대칭 기호)
//
//   대칭면(PartSymmetry)이 켜진 판의 측면도·평면도를 대칭선에서 잘라 한쪽만 그린다 (KS/ISO 128 대칭 도형 생략).
//   · 기록 = 판 Views 의 그 뷰 항목 "half": {"axis":"x|y|z", "keep":"left|right|top|bottom"}
//   · 그리기 = 뷰를 다 그린 뒤(drawView 끝) 그 뷰 선·원·호를 대칭선에서 자름. 중심선은 대칭선 너머로 조금 내밈.
//     대칭선 = 중심선 + 양 끝 대칭 기호(짧은 평행선 두 줄, 치수선 레이어)
//   · 숨는 쪽 구멍R·구멍P(이 뷰에 놓은 것)와 그 중심선은 화면에서만 숨김 (MECH_CONCEALED_HOLE) — 3D·Blender·단면 그대로
//   · 켜기 전에 숨는 쪽에 짝 없는 구멍·R 이 있으면 알림 (짝 만들기 / 반대쪽 남기기 / 그대로 / 취소)
//   · 두 면이 다 켜져도 1/4 보기는 하지 않음 (반쪽 하나만)
// ─────────────────────────────────────────────────────────────────────────────
class HalfView {
public:
    // 이 뷰에서 반쪽으로 자를 수 있는 대칭면 하나
    struct Option {
        QString axis;            // "x" / "y" / "z"
        QPointF p;               // 대칭선 위 한 점 (도면)
        QPointF dir;             // 대칭선 방향 (단위)
        QPointF nrm;             // 대칭선 법선 (단위)
        bool vertical = false;   // 화면에서 세로 대칭선 (남길 쪽 = 왼쪽/오른쪽), 아니면 가로 (위/아래)
        QTransform mirror;       // 이 뷰 도면의 거울 변환
    };
    // 기록된 반쪽 보기
    struct Cut {
        Option opt;
        QString keep;            // "left" / "right" / "top" / "bottom"
        QPointF keepN;           // 남기는 쪽 법선 (단위)
        double f(const QPointF &q) const;   // 남기는 쪽이면 +, 숨는 쪽이면 −
    };

    // 판 뷰의 대칭면 선택지 (켜진 면 중 이 뷰에서 대칭선으로 보이는 것)
    //   use = 기록 대신 쓸 대칭면 (아직 켜지 않은 면을 미리 볼 때)
    static QList<Option> options(MyGraphicsScene *scene, const QString &plate, const PlateView::FaceView &fv,
                                 const PartSymmetry::Planes *use = nullptr);
    // 메뉴에 보일 선택지: 켜진 면 + 꺼져 있지만 이 뷰에서 대칭선이 될 면 (off 에 축 이름, 2026-12-25)
    static QList<Option> menuOptions(MyGraphicsScene *scene, const QString &plate, const PlateView::FaceView &fv,
                                     QStringList &off);
    // 축의 실제 선택지. 꺼진 면이면 부품이 대칭인지 확인해 자리를 찾음 (turnOn = 적용 전에 PartSymmetry::set 필요)
    static bool resolveAxis(MyGraphicsScene *scene, const QString &plate, const PlateView::FaceView &fv, const QString &axis,
                            Option &opt, bool &turnOn, QString *why = nullptr);
    static PartSymmetry::Axis axisOf(const QString &axis);
    // 오른쪽 클릭 메뉴에 나올 글자들 (시험용 — 메뉴를 띄우지 않음, 하위 메뉴는 "▸", 못 고르는 것은 "×")
    static QStringList menuTexts(MyGraphicsScene *scene, const QPointF &pos);
    // 이 뷰의 반쪽 보기 (기록이 없거나 대칭면이 꺼졌으면 false)
    static bool cutOf(MyGraphicsScene *scene, const QString &plate, const QString &viewId, Cut &cut);
    // 대칭선·대칭 기호 선인가 (대칭선 양쪽 기호 반 길이 안에 통째로 놓인 선). 반쪽 밖으로 조금 나와 창 선택에서 빠지기 쉬움
    static bool isSymbolLine(const Cut &cut, const QGraphicsItem *item);
    // 뷰를 다 그린 뒤 (drawView): 반쪽 보기면 선·원·호를 자르고 대칭선·기호를 그림
    static void applyAfterDraw(IAppContext *ctx, MyGraphicsScene *scene, const QString &plate, const QString &viewId,
                               const QString &centerLayer, const QString &fallbackLayer);
    // 반쪽 보기 때문에 숨길 구멍들 (applyConcealedHoles 가 부름)
    static QSet<const QGraphicsItem *> concealedHoles(MyGraphicsScene *scene, const QString &plate);
    // 숨는 쪽의 짝 없는 형상: 구멍(구멍R·구멍P 객체)과 모서리 R 호 수
    static void unpairedHidden(MyGraphicsScene *scene, const QString &plate, const QString &viewId, const Cut &cut,
                               QList<HoleItem *> &holes, int &rCount);
    // 반쪽 보기 켜기 (keep = "left|right|top|bottom") / 끄기 (keep 빈 문자열). undo 한 단계 + 다시 그리기
    static bool set(IAppContext *ctx, MyGraphicsScene *scene, const QString &plate, const QString &viewId,
                    const QString &axis, const QString &keep, QString *why = nullptr);
    // 남길 쪽 → 반대쪽
    static QString opposite(const QString &keep);
    // 선택지와 남길 쪽으로 Cut 만들기 (keep 이 선택지 방향과 안 맞으면 false)
    static bool makeCut(const Option &opt, const QString &keep, Cut &cut);
    // 오른쪽 클릭: 판의 측면도·평면도 위면 [반쪽 보기 / 전체 보기로 / 투상도 숨기기] 메뉴. 처리했으면 true
    //   대칭 편집이 꺼진 부품도 나오고, 반쪽 보기를 고르면 대칭인지 확인해 켬 (2026-12-25)
    static bool execContextMenu(IAppContext *ctx, MyGraphicsScene *scene, const QPointF &pos);
    // 점이 든 판 뷰 (뷰 사각 안, 아니면 근처 투상도 선). 단면 평면·정면은 제외
    static bool viewAtPos(MyGraphicsScene *scene, const QPointF &pos, QString &plate, PlateView::FaceView &fv);
    static QString axisLabel(const QString &axis);
    static QString keepLabel(const QString &keep);
};

#endif // HALFVIEW_H
