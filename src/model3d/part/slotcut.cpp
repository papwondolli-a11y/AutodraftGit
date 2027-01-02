#include "slotcut.h"

#include "commanddock.h"
#include "extrudefeature.h"
#include "extrudetarget.h"
#include "iappcontext.h"
#include "mygraphicsscene.h"
#include "partplacement.h"
#include "projectionview.h"
#include "revolvecore.h"
#include "scenesymbolregistry.h"

#include <QCoreApplication>
#include <QTransform>
#include <QUndoStack>

namespace {

QString trS(const char *s) { return QCoreApplication::translate("SlotCut", s); }

// 이 대상에 관통시켜도 되는가 — 장공 가운데가 그 뷰(모양) 안에 있어야 한다.
//   돌출 도구는 가까이 있는 측면도도 후보로 내놓지만, 장공은 묻지 않고 뚫으므로 안에 그린 것만 받는다
bool accepts(const ExtrudeTarget &t, const QPointF &center)
{
    if (t.type == ExtrudeTarget::None || t.concealed || t.keepOnly || t.away)
        return false;
    return t.type != ExtrudeTarget::RevolveSide || t.outline.contains(center);
}

// 둥근 끝을 잘게 나눈 외형.
//   등록은 모양을 꺾은선으로 바꿔 저장하는데, Qt 는 화면 픽셀 기준으로 나눠 R3 이 한 바퀴 8 조각뿐이라
//   3D 구멍이 팔각으로 각졌다 → 64 배로 키워 나눈 뒤 되돌린다 (경계 찾기와 같은 방법)
QPainterPath fineOutline(const QPainterPath &outline)
{
    const double k = 64.0;
    const QTransform up = QTransform::fromScale(k, k), down = QTransform::fromScale(1.0 / k, 1.0 / k);
    QPainterPath out;
    out.setFillRule(Qt::OddEvenFill);
    const QList<QPolygonF> polys = outline.toSubpathPolygons(up);
    for (int i = 0; i < polys.size(); ++i) {
        out.addPolygon(down.map(polys.at(i)));
        out.closeSubpath();
    }
    return out;
}

} // namespace

QString SlotCut::apply(IAppContext *ctx, MyGraphicsScene *scene, const QPainterPath &slot, const QPointF &inside)
{
    if (!ctx || !scene || slot.isEmpty() || scene->symbolRegistry()->allSymbols().isEmpty())
        return QString();

    const QPainterPath outline = fineOutline(slot);
    const QPointF center = outline.boundingRect().center();
    ExtrudeTarget target;
    {
        // 대상을 찾는 동안 판 모양 계산은 한 번만. 등록 전에 풀어야 한다
        PartPlacement::CacheScope cache(scene);
        const QList<ExtrudeTarget> targets = ExtrudeTargets::forCut(scene, outline, center);
        for (int i = 0; i < targets.size() && target.type == ExtrudeTarget::None; ++i)
            if (accepts(targets.at(i), center))
                target = targets.at(i);
    }
    if (target.type == ExtrudeTarget::None)
        return QString();

    QUndoStack *undo = ctx->undoStack();
    const QRectF box = outline.boundingRect();
    const QList<QPointF> picks{inside};
    const QString name = trS("장공");                    // 등록이 번호를 붙인다 (장공-1 …)
    const double depth = 1.0;                           // 관통이면 쓰지 않는 값
    QString error, uuid;
    // 회전체 하나뿐인 부품의 평면도는 파낼 판(심)부터 만든다 (돌출 도구와 같음)
    if (!target.revolveTop.isEmpty())
        target.host = RevolveCore::ensure(ctx, scene, target.revolveTop, &error);
    if (target.host.isEmpty()) {
        // error 를 아래에서 알린다
    } else if (target.type == ExtrudeTarget::PlateFace) {
        uuid = ExtrudeFeature::registerPlateBoss(scene, undo, target.host, target.viewId, target.viewKind, box, picks,
                                                 outline, name, depth, false, &error, true, true);
    } else if (target.type == ExtrudeTarget::PlateFront) {
        uuid = ExtrudeFeature::registerPlateFrontCut(scene, undo, target.host, box, picks, outline, name, depth, true,
                                                     &error);
    } else {
        uuid = ExtrudeFeature::registerExtrude(scene, undo, target.host, target.viewId, target.viewKind, box, picks,
                                               outline, name, 0.0, depth, false, &error, true, true);
    }
    if (uuid.isEmpty()) {
        if (ctx->commandDock())
            ctx->commandDock()->logMessage(trS("장공을 부품에 관통시키지 못했습니다: %1").arg(error),
                                           CommandDock::Warning);
        return QString();
    }

    if (target.type == ExtrudeTarget::RevolveSide)
        ProjectionView::ensureFrontView(ctx, scene, target.host);
    ProjectionView::regeneratePart(ctx, scene, target.host);   // 다른 투상도에 장공 모서리
    if (ctx->commandDock())
        ctx->commandDock()->logMessage(trS("'%1' 을 '%2' 에 관통시켰습니다. 3D 는 부품 3D 보기 [새로고침].")
                                           .arg(scene->symbolRegistry()->symbolInfo(uuid).name, target.label()),
                                       CommandDock::Info);
    return target.hostName;
}
