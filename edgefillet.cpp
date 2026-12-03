#include "edgefillet.h"
#include "booltool.h"
#include "cadcommands.h"
#include "extrudetarget.h"
#include "caditem.h"
#include "iappcontext.h"
#include "mechpartdata.h"
#include "mechparttag.h"
#include "myline.h"
#include "mymath.h"
#include "mygraphicsscene.h"
#include "partplacement.h"
#include "projectionview.h"
#include "scenesymbolregistry.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonArray>
#include <QGraphicsItem>
#include <QLineF>
#include <QUndoStack>
#include <vector>

QString EdgeFillet::apply(IAppContext *ctx, MyGraphicsScene *scene, const PlateView::EdgeCorner &corner, double r,
                          QString *error, bool fitted)
{
    if (!ctx || !scene)
        return QString();
    PlateView::EdgeCorner c = corner;
    // 모서리가 너무 짧으면 곧은 모서리가 아님 — 평면도의 R 같은 곡면 윤곽의 끝 (예: 둥글린 판의 보조 투상도 양 끝)
    //   지금의 모서리 R 은 곧은 모서리용이라 곡면을 따라 휘는 모서리에는 넣지 않는다 (예전엔 "R 이 면보다 큼"으로 잘못 안내)
    //   단, 모서리가 R 보다 짧아도 판 고리의 곧은 변이 만든 진짜 모서리면 넣는다
    //   (두께 10 받침대 평면 모서리 R10 — 위쪽 테두리 R3 때문에 길이 7.3 이라 둘레 R 로 잘못 넘어갔음, 2026-12-02)
    const double len = c.w1 - c.w0;
    if (len < std::max(1.0, r) && !(len >= 1.0 && PlateView::straightRingEdge(scene, c))) {
        if (error)
            *error = QCoreApplication::translate("EdgeFillet",
                                                 "이 꼭짓점은 곧은 모서리가 아니라 곡면(R) 윤곽의 끝입니다 (모서리 길이 %1). "
                                                 "곡면을 따라 휘는 모서리에는 R 을 넣을 수 없습니다.")
                         .arg(QString::number(c.w1 - c.w0, 'g', 3));
        return QString();
    }
    bool fits = fitted;
    if (!fitted) {
        PartPlacement::CacheScope cache(scene);         // 판 모양 읽기(resolve)를 한 번만
        fits = c.front ? PlateView::frontFilletFits(scene, c, r) : PlateView::filletFits(scene, c, r);
        if (fits) {
            if (c.front)
                PlateView::frontExtendCut(scene, c, r);
            else
                PlateView::extendCut(scene, c, r);      // 바깥 R: 깎이지 않은 얇은 끝 조각이 남지 않게
        }
    }
    if (!fits) {
        if (error)
            *error = QCoreApplication::translate("EdgeFillet", "반지름 R%1 이 모서리 면보다 큽니다. 더 작은 R 을 입력하세요.")
                         .arg(r);
        return QString();
    }
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const QString name = QCoreApplication::translate("EdgeFillet", "%1 모서리 R%2").arg(reg->symbolInfo(c.plate).name).arg(r);
    QMap<QString, QVariant> props;
    props[QStringLiteral("Name")] = name;
    props[QStringLiteral("Host")] = c.plate;
    props[QStringLiteral("ViewId")] = c.viewId;
    props[QStringLiteral("ViewKind")] = c.viewKind;
    props[QStringLiteral("PlateBoss")] = true;            // 판 돌기·파내기 경로 (투상도·3D·Blender)
    props[QStringLiteral("EdgeFillet")] = true;
    props[QStringLiteral("Cut")] = !c.concave;            // 바깥 모서리 = 깎기
    props[QStringLiteral("Through")] = !c.concave;        // 깎기 조각은 양 끝으로 조금 내밈 (3D 커터)
    props[QStringLiteral("Merge")] = true;
    props[QStringLiteral("Offset")] = 0.0;
    props[QStringLiteral("Depth")] = 0.0;
    props[QStringLiteral("FilletR")] = r;
    props[QStringLiteral("FilletS")] = c.s;
    props[QStringLiteral("FilletZ")] = c.z;
    if (c.front) {
        // 정면 R: 판 기준점(a0)에서 잰 값으로 저장 — 판을 MOVE 로 옮겨도 R 이 따라감
        ExtrudeInfo pe;
        QPointF a0, ref;
        if (PlateView::frame(scene, c.plate, pe, a0, ref)) {
            props[QStringLiteral("FilletS")] = c.s - a0.x();
            props[QStringLiteral("FilletZ")] = c.z - a0.y();
            props[QStringLiteral("FilletRel")] = true;
        }
    }
    props[QStringLiteral("FilletDs")] = c.ds;
    props[QStringLiteral("FilletDz")] = c.dz;
    props[QStringLiteral("FilletW0")] = c.w0;
    props[QStringLiteral("FilletW1")] = c.w1;
    props[QStringLiteral("FilletAngle")] = c.normalDeg;
    props[QStringLiteral("FilletFront")] = c.front;      // 정면도(단면 외형) R — 앞뒤(Z)로 뻗은 모서리
    QUndoStack *undo = ctx->undoStack();
    if (undo)
        undo->beginMacro(QCoreApplication::translate("EdgeFillet", "모서리 R"));
    const QPointF ref = c.at;
    const QString uuid = MechPartTag::registerPart(scene, undo, nullptr, QStringLiteral("MechExtrude"), name, props,
                                                   ref, 0.0, &ref);
    if (!uuid.isEmpty()) {
        // 투상도에 R 조각 외형 (등록 뒤라 새 기록도 보임 — 이 안에서는 도면이 더 바뀌지 않으므로 계산 캐시)
        PartPlacement::CacheScope cache(scene);
        ProjectionView::regeneratePart(ctx, scene, c.plate);
    }
    if (undo)
        undo->endMacro();
    if (uuid.isEmpty() && error)
        *error = QCoreApplication::translate("EdgeFillet", "모서리 R 기록을 만들지 못했습니다.");
    return uuid;
}

namespace {
// 판 묶음(A 와 A 에 합친 판) 의 정면 R 기록 중 꼭짓점이 corner 에 있는 것 (R 값 바꾸기 = 옛 기록을 지우고 새로)
QStringList frontFilletsAt(MyGraphicsScene *scene, const QString &a, const QPointF &corner)
{
    QStringList out;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const QMap<QString, SymbolInfo> &all = reg->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QMap<QString, QVariant> &p = it.value().props;
        if (it.value().type != QLatin1String("MechExtrude") || !p.value(QStringLiteral("FilletFront")).toBool())
            continue;
        const QString host = p.value(QStringLiteral("Host")).toString();
        if (host != a && !(reg->hasSymbol(host) && reg->symbolInfo(host).props.value(QStringLiteral("BoolInto")).toString() == a))
            continue;
        QPointF at(p.value(QStringLiteral("FilletS")).toDouble(), p.value(QStringLiteral("FilletZ")).toDouble());
        if (p.value(QStringLiteral("FilletRel")).toBool()) {
            ExtrudeInfo pe;
            QPointF a0, ref;
            if (!PlateView::frame(scene, host, pe, a0, ref))
                continue;
            at += a0;
        }
        if (QLineF(at, corner).length() < 0.05)
            out << it.key();
    }
    return out;
}
} // namespace

bool EdgeFillet::fromViewLines(IAppContext *ctx, MyGraphicsScene *scene, CadItem *a, CadItem *b, double r,
                               QString &message, bool &ok)
{
    ok = false;
    if (!scene || !a || !b)
        return false;
    // 같은 투상도의 자동 생성 선 둘인가
    const QString va = a->data(MECH_VIEW_ID).toString(), vb = b->data(MECH_VIEW_ID).toString();
    if (va.isEmpty() || va != vb)
        return false;
    const bool frontOutline = va.startsWith(QLatin1String("boolout:"));   // 스케치선을 끈 판의 정면 외형·단면 A-A
    const MyEntity *ea = a->getEntityData(), *eb = b->getEntityData();
    if (!ea || !eb || ea->type() != EntityType::Line || eb->type() != EntityType::Line)
        return false;
    // 두 선(무한 직선)이 만나는 점 = 꼭짓점 (선은 도면 좌표 — 레이어 뿌리 아래라 장면 변환 적용)
    const MyLine *la = static_cast<const MyLine *>(ea), *lb = static_cast<const MyLine *>(eb);
    const QPointF a1 = a->sceneTransform().map(QPointF(la->start.x, la->start.y));
    const QPointF a2 = a->sceneTransform().map(QPointF(la->end.x, la->end.y));
    const QPointF b1 = b->sceneTransform().map(QPointF(lb->start.x, lb->start.y));
    const QPointF b2 = b->sceneTransform().map(QPointF(lb->end.x, lb->end.y));
    const std::vector<MyVector> hit =
        MyMath::intersectLineLineInfinite(MyLine(MyVector(a1), MyVector(a2)), MyLine(MyVector(b1), MyVector(b2)));
    if (hit.empty())
        return false;
    const QPointF corner = hit.front().toPointF();
    if (frontOutline) {
        // 정면 외형선: 판 A = 태그 뒤 UUID. 단면 A-A 면 그 깊이를 지나는 모서리
        const QString plate = va.mid(8);
        if (!scene->symbolRegistry()->hasSymbol(plate))
            return false;
        if (r <= 1e-6) {
            message = QCoreApplication::translate("EdgeFillet", "판 외형 모서리에는 R 값(0 보다 큰)을 먼저 입력하세요 (R).");
            return true;
        }
        double zMid = 0.0;
        const bool section = scene->symbolRegistry()->symbolInfo(plate).props.value(QStringLiteral("FrontSection")).toBool() &&
                             BoolMenu::frontSectionDepth(scene, plate, zMid);
        PlateView::EdgeCorner c;
        QString why;
        bool found = false;
        // 이 꼭짓점에 이미 정면 R 이 있으면 R 값 바꾸기: 옛 기록을 지우고 새 R 로 (예전엔 기록이 쌓이고,
        //   스케치 R 보다 작은 값은 모서리를 못 찾아 거부됐음 — 2026-12-01)
        const QStringList old = frontFilletsAt(scene, plate, corner);
        QUndoStack *undo = ctx ? ctx->undoStack() : nullptr;
        if (!old.isEmpty() && undo)
            undo->beginMacro(QCoreApplication::translate("EdgeFillet", "모서리 R 바꾸기"));
        for (int i = 0; i < old.size(); ++i)
        {
            // 정면 R 기록은 투상도·붙은 기록이 없음 — 기록만 지우고 다시 그리기는 아래에서 한 번만 (예전엔 두 번 그려 2 초 넘게 걸림)
            SceneSymbolRegistry *reg = scene->symbolRegistry();
            const SymbolInfo gi = reg->symbolInfo(old.at(i));
            if (undo)
                undo->push(new UnregisterSymbolCommand(reg, old.at(i), gi));
            else
                reg->unregisterSymbol(old.at(i));
        }
        {
            PartPlacement::CacheScope cache(scene);
            // 사분면은 R 의 1/4 떨어져 봄 — 이미 작은 R(정면 스케치 R1 등)이 있는 모서리도 큰 R 로
            found = PlateView::frontCornerOf(scene, plate, corner, c, section ? &zMid : nullptr, &why, r * 0.25);
        }
        if (!found) {
            if (!old.isEmpty()) {
                // 새 R 이 스케치 자체의 둥근 모서리보다 작음 — 옛 R 기록만 지워 스케치 모양으로 되돌림
                {
                    PartPlacement::CacheScope cache(scene);
                    ProjectionView::regeneratePart(ctx, scene, plate);   // 투상도·단면 외형을 스케치 모양으로
                }
                if (undo)
                    undo->endMacro();
                ok = true;
                message = QCoreApplication::translate("EdgeFillet",
                                                      "이 모서리는 스케치에 이미 R%1 이상의 둥근 모서리가 있어, 넣었던 정면 R 기록만 "
                                                      "지우고 스케치 모양으로 되돌렸습니다.")
                              .arg(r);
                return true;
            }
            message = why;
            return true;
        }
        QString err;
        const QString uuid = apply(ctx, scene, c, r, &err);
        if (!old.isEmpty() && undo)
            undo->endMacro();
        if (uuid.isEmpty()) {
            if (!old.isEmpty() && undo)
                undo->undo();                           // 새 R 을 못 넣었으면 옛 R 도 되살림
            message = err;
            return true;
        }
        ok = true;
        message = QCoreApplication::translate("EdgeFillet", "%1 — %2 모서리, 앞뒤 길이 %3 (3D 는 부품 3D 보기 [새로고침])")
                      .arg(scene->symbolRegistry()->symbolInfo(uuid).name,
                           c.concave ? QCoreApplication::translate("EdgeFillet", "안쪽(살 붙이기)")
                                     : QCoreApplication::translate("EdgeFillet", "바깥(깎기)"))
                      .arg(QString::number(c.w1 - c.w0, 'g', 6));
        return true;
    }
    // 그 꼭짓점이 판 뷰의 꼭짓점인가 (판이 아닌 부품의 투상도면 예전처럼 선을 자르는 FILLET)
    //   두 선의 연장 교점을 꼭짓점으로 (그 자리에 이미 작은 R 이 있어도 됨)
    QString plate;
    PlateView::FaceView fv;
    const QPointF vertex = corner;
    PlateView::EdgeCorner c;
    QString why;
    bool found = false;
    bool straightOk = false;
    {
        // 뷰 찾기 · 모서리 찾기 · R 크기 확인 · 깎기 연장을 계산 캐시 한 번으로 (예전엔 네 번 따로 판 모양을 읽어
        //   FILLET 한 번에 수백 ms — 2026-12-01). 연장은 기록만 고치고 이 범위가 끝난 뒤 다시 그림
        PartPlacement::CacheScope cache(scene);
        if (!PlateView::viewById(scene, va, plate, fv))
            return false;
        // 여기부터는 판 투상도 선 — 선을 자르지 않고 모서리 R 로
        if (r <= 1e-6) {
            message = QCoreApplication::translate("EdgeFillet", "판 투상도 모서리에는 R 값(0 보다 큰)을 먼저 입력하세요 (R).");
            return true;
        }
        found = PlateView::edgeCornerOf(scene, plate, fv, vertex, c, &why, r * 0.25);
        // 곧은 모서리 R 이 들어갈 수 있나 (모서리가 R 보다 길고 두 면이 R 만큼 이어짐)
        //   R 보다 짧아도 판 고리의 곧은 변이 만든 모서리면 곧은 모서리 R (두께보다 큰 평면 모서리 R, 2026-12-02)
        const double len = c.w1 - c.w0;
        straightOk = found && (len >= std::max(1.0, r) || (len >= 1.0 && PlateView::straightRingEdge(scene, c))) &&
                     PlateView::filletFits(scene, c, r);
        if (straightOk)
            PlateView::extendCut(scene, c, r);          // 바깥 R: 깎이지 않은 얇은 끝 조각이 남지 않게
    }
    // 곧은 모서리가 아니거나 R 이 안 들어가면(판 외곽 곡면 윤곽의 끝 등) → 둘레 R (윗면·아랫면 모서리를 경로를 따라)
    //   (FILLET 판정 거리 R/4 에서는 곡면 윤곽 끝도 곧은 모서리로 잡혀 "R 이 면보다 큼"으로 끝났음 — 2026-12-01)
    if (!straightOk) {
        PlateView::PathFillet pf;
        QString pwhy;
        bool pathOk = false;
        {
            PartPlacement::CacheScope cache(scene);
            pathOk = PlateView::pathFilletOf(scene, plate, fv, vertex, curveAll(), pf, &pwhy);
        }
        if (pathOk) {
            QString perr;
            const QString puid = applyPath(ctx, scene, fv, pf, r, &perr);
            if (puid.isEmpty()) {
                message = perr;
                return true;
            }
            ok = true;
            message = QCoreApplication::translate("EdgeFillet", "%1 — %2 %3 모서리, 길이 %4%5 (3D 는 부품 3D 보기 [새로고침])")
                          .arg(scene->symbolRegistry()->symbolInfo(puid).name,
                               pf.closed ? QCoreApplication::translate("EdgeFillet", "둘레 한 바퀴")
                                         : (curveAll() ? QCoreApplication::translate("EdgeFillet", "이어진 모서리")
                                                       : QCoreApplication::translate("EdgeFillet", "마주 보는 면 구간")),
                               pf.top ? QCoreApplication::translate("EdgeFillet", "윗면")
                                      : QCoreApplication::translate("EdgeFillet", "아랫면"),
                               QString::number(pf.length, 'g', 6),
                               curveAll() ? QString()
                                          : QCoreApplication::translate("EdgeFillet", " — 둘레 전체는 모두(A)"));
            return true;
        }
        if (!found) {
            message = pwhy.isEmpty() ? why : pwhy;
            return true;
        }
    }
    QString err;
    const QString uuid = apply(ctx, scene, c, r, &err, straightOk);
    if (uuid.isEmpty()) {
        message = err;
        return true;
    }
    ok = true;
    message = QCoreApplication::translate("EdgeFillet", "%1 — %2 모서리, 길이 %3 (3D 는 부품 3D 보기 [새로고침])")
                  .arg(scene->symbolRegistry()->symbolInfo(uuid).name,
                       c.concave ? QCoreApplication::translate("EdgeFillet", "안쪽(살 붙이기)")
                                 : QCoreApplication::translate("EdgeFillet", "바깥(깎기)"))
                  .arg(QString::number(c.w1 - c.w0, 'g', 6));
    return true;
}

bool EdgeFillet::frontCornerAt(MyGraphicsScene *scene, const QPointF &pos, double tol, PlateView::EdgeCorner &c,
                               QString *why, bool exact, double probe)
{
    if (!scene)
        return false;
    // 가까운 정면 외형선(boolout:<판>) 꼭짓점
    QPointF best;
    QString bestTag;
    double bestD = tol;
    const QList<QGraphicsItem *> items =
        scene->items(QRectF(pos.x() - tol, pos.y() - tol, 2.0 * tol, 2.0 * tol), Qt::IntersectsItemShape);
    for (int i = 0; i < items.size(); ++i) {
        const QString tag = items.at(i)->data(MECH_VIEW_ID).toString();
        const CadItem *ci = dynamic_cast<const CadItem *>(items.at(i));
        if (!ci || !tag.startsWith(QLatin1String("boolout:")))
            continue;
        const QPainterPath path = items.at(i)->sceneTransform().map(ci->geometryPath());
        for (int k = 0; k < path.elementCount(); ++k) {
            const QPainterPath::Element el = path.elementAt(k);
            if (!el.isMoveTo() && !el.isLineTo())
                continue;
            const double d = QLineF(pos, QPointF(el.x, el.y)).length();
            if (d <= bestD) {
                bestD = d;
                best = QPointF(el.x, el.y);
                bestTag = tag;
            }
        }
    }
    if (bestTag.isEmpty()) {
        if (why)
            *why = QCoreApplication::translate("EdgeFillet", "가까이에 판 정면 외형(스케치선을 끈 판·단면) 꼭짓점이 없습니다.");
        return false;
    }
    const QString plate = bestTag.mid(8);
    double zMid = 0.0;
    const bool section = scene->symbolRegistry()->symbolInfo(plate).props.value(QStringLiteral("FrontSection")).toBool() &&
                         BoolMenu::frontSectionDepth(scene, plate, zMid);
    // exact = at 을 꼭짓점 그대로 (FILLET 의 두 선 연장 교점처럼 — 작은 R 이 있는 모서리)
    return PlateView::frontCornerOf(scene, plate, exact ? pos : best, c, section ? &zMid : nullptr, why, probe);
}

int EdgeFillet::migrate(MyGraphicsScene *scene)
{
    // 옛 정면 R 기록(도면 절대 좌표) → 판 기준점에서 잰 값 (FilletRel). 파일을 연 직후 — 저장 뒤 판을 옮기지 않았다고 봄
    if (!scene)
        return 0;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const QMap<QString, SymbolInfo> all = reg->allSymbols();   // 복사 (도는 중에 고침)
    int n = 0;
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QMap<QString, QVariant> &p = it.value().props;
        if (it.value().type != QLatin1String("MechExtrude") || !p.value(QStringLiteral("FilletFront")).toBool() ||
            p.value(QStringLiteral("FilletRel")).toBool())
            continue;
        ExtrudeInfo pe;
        QPointF a0, ref;
        if (!PlateView::frame(scene, p.value(QStringLiteral("Host")).toString(), pe, a0, ref))
            continue;
        SymbolInfo si = it.value();
        si.props[QStringLiteral("FilletS")] = p.value(QStringLiteral("FilletS")).toDouble() - a0.x();
        si.props[QStringLiteral("FilletZ")] = p.value(QStringLiteral("FilletZ")).toDouble() - a0.y();
        si.props[QStringLiteral("FilletRel")] = true;
        reg->registerSymbol(it.key(), si);
        ++n;
    }
    return n;
}

namespace {
bool g_curveAll = false;   // FILLET 모두(A): 둘레 R 을 접선으로 이어진 모서리 전체로
}

bool EdgeFillet::curveAll()
{
    return g_curveAll;
}

void EdgeFillet::setCurveAll(bool all)
{
    g_curveAll = all;
}

QString EdgeFillet::applyPath(IAppContext *ctx, MyGraphicsScene *scene, const PlateView::FaceView &view,
                              const PlateView::PathFillet &pf, double r, QString *error)
{
    if (!ctx || !scene || pf.pts.size() < 2)
        return QString();
    if (r >= pf.thickness - 1e-6) {
        if (error)
            *error = QCoreApplication::translate("EdgeFillet", "반지름 R%1 이 판 두께(%2)보다 큽니다.")
                         .arg(r)
                         .arg(pf.thickness);
        return QString();
    }
    ExtrudeInfo pe;
    QPointF a0, ref;
    if (!PlateView::frame(scene, pf.plate, pe, a0, ref))
        return QString();
    QJsonArray pj;
    for (int i = 0; i < pf.pts.size(); ++i)
        pj.append(QJsonArray{pf.pts.at(i).x() - a0.x(), pf.pts.at(i).y() - a0.y()});   // 판 기준 (MOVE 따라감)
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const QString name = QCoreApplication::translate("EdgeFillet", "%1 둘레 R%2").arg(reg->symbolInfo(pf.plate).name).arg(r);
    QMap<QString, QVariant> props;
    props[QStringLiteral("Name")] = name;
    props[QStringLiteral("Host")] = pf.plate;
    props[QStringLiteral("Slab")] = pf.slab;
    props[QStringLiteral("ViewId")] = view.viewId;
    props[QStringLiteral("ViewKind")] = view.kind;
    props[QStringLiteral("PlateBoss")] = true;            // 판 돌기·파내기 기록 묶음 (지우기·다시 그리기 연동)
    props[QStringLiteral("EdgeFillet")] = true;
    props[QStringLiteral("FilletPath")] = true;
    props[QStringLiteral("Cut")] = true;
    props[QStringLiteral("Through")] = false;
    props[QStringLiteral("Merge")] = true;
    props[QStringLiteral("Offset")] = 0.0;
    props[QStringLiteral("Depth")] = 0.0;
    props[QStringLiteral("FilletR")] = r;
    props[QStringLiteral("PathTop")] = pf.top;
    props[QStringLiteral("PathClosed")] = pf.closed;
    props[QStringLiteral("PathRel")] = QString::fromUtf8(QJsonDocument(pj).toJson(QJsonDocument::Compact));
    QUndoStack *undo = ctx->undoStack();
    if (undo)
        undo->beginMacro(QCoreApplication::translate("EdgeFillet", "둘레 R"));
    const QPointF at = pf.pts.first();
    const QString uuid = MechPartTag::registerPart(scene, undo, nullptr, QStringLiteral("MechExtrude"), name, props, at,
                                                   0.0, &at);
    if (!uuid.isEmpty()) {
        PartPlacement::CacheScope cache(scene);
        ProjectionView::regeneratePart(ctx, scene, pf.plate);
    }
    if (undo)
        undo->endMacro();
    if (uuid.isEmpty() && error)
        *error = QCoreApplication::translate("EdgeFillet", "둘레 R 기록을 만들지 못했습니다.");
    return uuid;
}
