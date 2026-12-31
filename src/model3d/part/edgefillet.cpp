#include "edgefillet.h"
#include "viewedits.h"
#include <QScopedPointer>
#include "booltool.h"
#include "borechamfer.h"
#include "cadcommands.h"
#include "entityfactory.h"
#include "extrudetarget.h"
#include "extrudefeature.h"
#include "holedata.h"
#include "caditem.h"
#include "iappcontext.h"
#include "mechpartdata.h"
#include "mechparttag.h"
#include "myline.h"
#include "myarc.h"
#include "mycircle.h"
#include "mymath.h"
#include "mygraphicsscene.h"
#include "partplacement.h"
#include "partsymmetry.h"
#include "projectionview.h"
#include "scenesymbolregistry.h"
#include "sectionviewtool.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonArray>
#include <QMap>
#include <QVariant>
#include <QGraphicsItem>
#include <QLineF>
#include <QUndoStack>
#include <QUuid>
#include <cmath>
#include <vector>

namespace {
// 모서리 C (모따기) 상태 — ChamferTool 이 fromViewLines 를 부르는 동안만 켜짐 (2026-12-07)
bool g_chamferOn = false;
double g_chamferD1 = 0.0, g_chamferD2 = 0.0;   // 첫 선(A) 쪽 / 둘째 선(B) 쪽 거리
QPointF g_chamferDirA(1.0, 0.0);               // 첫 선(A) 방향 (도면) — 어느 면 쪽 거리인지 가름

// 모따기 두 거리를 모서리 좌표 (s 쪽 길이, Z 쪽 길이)로: 첫 선이 s 방향(가로)으로 뻗으면 d1 = s 쪽
//   정면 모서리: s = 도면 X, Z = 도면 Y / 뷰 모서리: s = c.u, Z = −c.n
void chamferLengths(const PlateView::EdgeCorner &c, double &ls, double &lz)
{
    const QPointF su = c.front ? QPointF(1.0, 0.0) : c.u;
    const QPointF zu = c.front ? QPointF(0.0, 1.0) : -c.n;
    const double alongS = std::fabs(g_chamferDirA.x() * su.x() + g_chamferDirA.y() * su.y());
    const double alongZ = std::fabs(g_chamferDirA.x() * zu.x() + g_chamferDirA.y() * zu.y());
    if (alongS >= alongZ) {
        ls = g_chamferD1;
        lz = g_chamferD2;
    } else {
        ls = g_chamferD2;
        lz = g_chamferD1;
    }
}
} // namespace

void EdgeFillet::setChamfer(bool on, double d1, double d2)
{
    g_chamferOn = on;
    g_chamferD1 = d1;
    g_chamferD2 = d2;
}

bool EdgeFillet::chamferOn()
{
    return g_chamferOn;
}

QString EdgeFillet::apply(IAppContext *ctx, MyGraphicsScene *scene, const PlateView::EdgeCorner &corner, double r,
                          QString *error, bool fitted, const QString &symGroup, bool regen)
{
    if (!ctx || !scene)
        return QString();
    PlateView::EdgeCorner c = corner;
    // 모서리가 너무 짧으면 곧은 모서리가 아님 — 평면도의 R 같은 곡면 윤곽의 끝 (예: 둥글린 판의 보조 투상도 양 끝)
    //   지금의 모서리 R 은 곧은 모서리용이라 곡면을 따라 휘는 모서리에는 넣지 않는다 (예전엔 "R 이 면보다 큼"으로 잘못 안내)
    //   단, 모서리가 R 보다 짧아도 판 고리의 곧은 변이 만든 진짜 모서리면 넣는다
    //   (두께 10 받침대 평면 모서리 R10 — 위쪽 테두리 R3 때문에 길이 7.3 이라 둘레 R 로 잘못 넘어갔음, 2026-12-02)
    //   fitted = true 면 부른 쪽이 계산 캐시 안에서 같은 확인을 이미 했으므로 건너뜀 (2026-12-07, 사용자 보고:
    //   단면 A-A 바깥 모서리 R20 이 8 초 — 모서리 길이 10 < R20 이라 straightRingEdge 가 캐시 없이 판 모양을
    //   기록 하나마다 다시 읽어 2 초씩 걸렸음)
    const double len = c.w1 - c.w0;
    bool fits = fitted;
    if (!fitted) {
        PartPlacement::CacheScope cache(scene);         // 판 모양 읽기(resolve)를 한 번만 (길이 확인·R 크기·깎기 연장)
        if (len < std::max(1.0, r) && !(len >= 1.0 && PlateView::straightRingEdge(scene, c))) {
            if (error)
                *error = QCoreApplication::translate("EdgeFillet",
                                                     "이 꼭짓점은 곧은 모서리가 아니라 곡면(R) 윤곽의 끝입니다 (모서리 길이 %1). "
                                                     "곡면을 따라 휘는 모서리에는 R 을 넣을 수 없습니다.")
                             .arg(QString::number(c.w1 - c.w0, 'g', 3));
            return QString();
        }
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
    // 모서리 C: 두 거리 (s 쪽, Z 쪽)
    double chS = 0.0, chZ = 0.0;
    if (g_chamferOn)
        chamferLengths(c, chS, chZ);
    const QString name = g_chamferOn
                             ? QCoreApplication::translate("EdgeFillet", "%1 모서리 C%2")
                                   .arg(reg->symbolInfo(c.plate).name)
                                   .arg(std::fabs(chS - chZ) < 1e-9 ? QString::number(chS)
                                                                    : QStringLiteral("%1x%2").arg(chS).arg(chZ))
                             : QCoreApplication::translate("EdgeFillet", "%1 모서리 R%2").arg(reg->symbolInfo(c.plate).name).arg(r);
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
    {
        ExtrudeInfo pe;
        QPointF a0, ref;
        if (PlateView::frame(scene, c.plate, pe, a0, ref)) {
            PlateView::stampFilletSize(pe, props);       // 판 크기를 바꿔도 그 모서리를 따라가게
            if (c.front) {
                // 정면 R: 판 기준점(a0)에서 잰 값으로 저장 — 판을 MOVE 로 옮겨도 R 이 따라감
                props[QStringLiteral("FilletS")] = c.s - a0.x();
                props[QStringLiteral("FilletZ")] = c.z - a0.y();
                props[QStringLiteral("FilletRel")] = true;
            }
        }
    }
    props[QStringLiteral("FilletDs")] = c.ds;
    props[QStringLiteral("FilletDz")] = c.dz;
    props[QStringLiteral("FilletW0")] = c.w0;
    props[QStringLiteral("FilletW1")] = c.w1;
    props[QStringLiteral("FilletAngle")] = c.normalDeg;
    props[QStringLiteral("FilletFront")] = c.front;      // 정면도(단면 외형) R — 앞뒤(Z)로 뻗은 모서리
    if (c.isLean()) {
        // 기운 모서리 R (2026-12-24): FilletS·Z = 아래 끝(W0) 자리, LeanS·LeanZ = w 1 마다 옮겨 가는 양.
        //   FilletPath 도 켜서 곧은 모서리 R 을 세는 계산(남는 살·꼭짓점 감김 등)에 끼지 않게 함
        props[QStringLiteral("FilletPath")] = true;
        props[QStringLiteral("FilletLean")] = true;
        props[QStringLiteral("LeanS")] = c.leanS;
        props[QStringLiteral("LeanZ")] = c.leanZ;
        props[QStringLiteral("LeanFoot")] = c.leanFoot;
    }
    if (g_chamferOn) {
        // 모서리 C (모따기): 조각 = 직각삼각형 (s 쪽 ChamferS, Z 쪽 ChamferZ). FilletR = 큰 값 (크기 확인·깎기 범위용)
        props[QStringLiteral("Chamfer")] = true;
        props[QStringLiteral("ChamferS")] = chS;
        props[QStringLiteral("ChamferZ")] = chZ;
    }
    if (!symGroup.isEmpty())
        props[QStringLiteral("SymGroup")] = symGroup;    // 대칭 편집 짝 (PartSymmetry)
    QUndoStack *undo = ctx->undoStack();
    if (undo)
        undo->beginMacro(QCoreApplication::translate("EdgeFillet", "모서리 R"));
    const QPointF ref = c.at;
    const QString uuid = MechPartTag::registerPart(scene, undo, nullptr, QStringLiteral("MechExtrude"), name, props,
                                                   ref, 0.0, &ref);
    if (!uuid.isEmpty() && regen) {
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
            double s = 0.0, z = 0.0, w0 = 0.0, w1 = 0.0;
            PlateView::filletPlace(scene, host, pe, p, s, z, w0, w1);   // 판 크기를 바꾼 뒤면 지금 자리
            at = a0 + QPointF(s, z);
        }
        if (QLineF(at, corner).length() < 0.05)
            out << it.key();
    }
    return out;
}

// 측면도·평면도·단면 평면 모서리 c 에 이미 넣은 곧은 모서리 R 기록 (같은 뷰·꼭짓점·사분면·종류, 길이 구간이 겹침)
//   withGroup = true 면 그 기록과 같은 대칭 묶음(SymGroup)의 거울 자리 기록도 함께
//   (2026-12-07, 사용자 보고: 단면 A-A 받침판 바깥 모서리 R12 에 R5 를 주면 옛 R12 가 그대로 남아 모양은 안 바뀌고
//    쓸모없는 R5 기록만 4개 쌓였음 — 정면 R 처럼 "R 값 바꾸기"로 옛 기록을 지우고 새 R 로)
QStringList viewFilletsAt(MyGraphicsScene *scene, const QString &plate, const PlateView::EdgeCorner &c, bool withGroup)
{
    QStringList out;
    QSet<QString> groups;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const QMap<QString, SymbolInfo> &all = reg->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QMap<QString, QVariant> &p = it.value().props;
        if (it.value().type != QLatin1String("MechExtrude") || !p.value(QStringLiteral("EdgeFillet")).toBool() ||
            p.value(QStringLiteral("FilletFront")).toBool() || p.value(QStringLiteral("FilletFree")).toBool() ||
            p.value(QStringLiteral("FilletLean")).toBool() != c.isLean() ||
            (p.value(QStringLiteral("FilletPath")).toBool() && !c.isLean()))
            continue;                                   // 곧은 모서리 R 만 (정면 R·둘레 R·원호–직선 R 제외)
        const QString host = p.value(QStringLiteral("Host")).toString();
        if (host != plate && !(reg->hasSymbol(host) && reg->symbolInfo(host).props.value(QStringLiteral("BoolInto")).toString() == plate))
            continue;
        if (c.isLean()) {
            // 기운 모서리는 단면 평면마다 같은 좌표(판 기준) — 다른 단면(B-B)에서 넣은 R 도 같은 모서리면 바꿈
            if (std::fabs(p.value(QStringLiteral("FilletAngle")).toDouble() - c.normalDeg) > 1e-6 ||
                std::fabs(p.value(QStringLiteral("LeanS")).toDouble() - c.leanS) > 1e-4 ||
                std::fabs(p.value(QStringLiteral("LeanZ")).toDouble() - c.leanZ) > 1e-4)
                continue;
        } else if (p.value(QStringLiteral("ViewId")).toString() != c.viewId)
            continue;                                   // s·z 는 뷰 좌표라 같은 뷰끼리만 비교
        double fs = p.value(QStringLiteral("FilletS")).toDouble(), fz = p.value(QStringLiteral("FilletZ")).toDouble();
        double w0 = p.value(QStringLiteral("FilletW0")).toDouble(), w1 = p.value(QStringLiteral("FilletW1")).toDouble();
        if (!c.isLean() && p.contains(QStringLiteral("FilletPw"))) {
            ExtrudeInfo pe;
            QPointF a0, ref;
            if (PlateView::frame(scene, host, pe, a0, ref))
                PlateView::filletPlace(scene, host, pe, p, fs, fz, w0, w1);   // 판 크기를 바꾼 뒤면 지금 자리
        }
        if (std::fabs(fs - c.s) > 0.05 || std::fabs(fz - c.z) > 0.05 ||
            p.value(QStringLiteral("FilletDs")).toInt() != c.ds || p.value(QStringLiteral("FilletDz")).toInt() != c.dz ||
            p.value(QStringLiteral("Cut")).toBool() == c.concave)
            continue;                                   // 다른 꼭짓점·사분면, 또는 안쪽/바깥 종류가 다름
        if (w0 >= c.w1 - 0.05 || w1 <= c.w0 + 0.05)
            continue;                                   // 길이 구간이 겹치지 않음 (같은 꼭짓점의 다른 층 모서리)
        out << it.key();
        const QString g = p.value(QStringLiteral("SymGroup")).toString();
        if (withGroup && !g.isEmpty())
            groups.insert(g);
    }
    if (!groups.isEmpty()) {
        for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it)
            if (it.value().type == QLatin1String("MechExtrude") && !out.contains(it.key()) &&
                groups.contains(it.value().props.value(QStringLiteral("SymGroup")).toString()))
                out << it.key();
    }
    return out;
}

// 단면 평면에서 잘못 들어간 둘레 R 기록 (2026-12-24): 예전엔 단면 평면의 바닥 R 끝 선을 고르면 절단면 위쪽(보스 속 등)의
//   보이지 않는 윗변에 둘레 R 이 들어갔음. 같은 단면에서 만든 곧은 구간 둘레 R 인데 경로가 모두 절단면 위에 있는 것
QStringList strayPathFillets(MyGraphicsScene *scene, const QString &plate, const PlateView::FaceView &fv)
{
    QStringList out;
    if (!fv.planCut)
        return out;
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QMap<QString, QVariant> &p = it.value().props;
        if (it.value().type != QLatin1String("MechExtrude") || !p.value(QStringLiteral("FilletPath")).toBool() ||
            p.value(QStringLiteral("FilletLean")).toBool() || p.value(QStringLiteral("PathClosed")).toBool() ||
            p.value(QStringLiteral("Host")).toString() != plate || p.value(QStringLiteral("ViewId")).toString() != fv.viewId)
            continue;
        const QJsonArray pts = QJsonDocument::fromJson(p.value(QStringLiteral("PathRel")).toString().toUtf8()).array();
        bool above = pts.size() == 2;
        for (int k = 0; k < pts.size() && above; ++k) {
            const QJsonArray q = pts.at(k).toArray();   // 판 기준점에서 잰 (x, y)
            above = q.at(0).toDouble() * fv.n.x() + q.at(1).toDouble() * fv.n.y() > fv.wCut;
        }
        if (above)
            out << it.key();
    }
    return out;
}
} // namespace

namespace {
// 선이 정면도에 자동으로 그려진 판 선이면 그 판 묶음 A (판 외형 boolout:<A> / 정면 투상도의 돌기 선). 아니면 빈 문자열
QString frontPlateOfItem(MyGraphicsScene *scene, const CadItem *it)
{
    const QString tag = it->data(MECH_VIEW_ID).toString();
    if (tag.startsWith(QLatin1String("boolout:")))
        return tag.mid(8);
    if (tag.isEmpty() || tag.contains(QLatin1Char(':')))
        return QString();
    const QString a = ProjectionView::frontPlateOf(scene, tag);
    // 스케치선을 끈 판만 — 스케치가 보이는 판은 정면이 사용자 스케치 그대로라 선을 직접 고침
    return !a.isEmpty() && scene->symbolRegistry()->symbolInfo(a).props.value(QStringLiteral("SketchHidden")).toBool()
               ? a : QString();
}

// 판에 합친 회전체 원본의 정면 자동 선(거울 반쪽)인가 — 판 외형이 이 선 위에는 겹쳐 그리지 않으므로 FILLET 에서 대신 고르게 됨
bool isMergedRevolveLine(MyGraphicsScene *scene, const CadItem *it, const QString &plate)
{
    const QString tag = it->data(MECH_VIEW_ID).toString();
    if (tag.isEmpty() || plate.isEmpty())
        return false;
    const QList<ExtrudeInfo> rms = PartPlacement::revolveMembers(scene, plate);
    for (int i = 0; i < rms.size(); ++i)
        if (ProjectionView::frontViewIds(scene, scene->symbolRegistry()->symbolInfo(rms.at(i).uuid)
                                                    .props.value(QStringLiteral("Source")).toString()).contains(tag))
            return true;
    return false;
}

bool isUserItem(const QGraphicsItem *it)
{
    // 반쪽 보기로 숨긴 스케치 선도 사용자 선 (대칭 짝 R 이 숨는 쪽에도 들어가므로)
    return (it->isVisible() || isHalfHiddenSketch(it)) && it->data(MECH_VIEW_ID).toString().isEmpty() && it->data(HOLE_SECTION_GROUP_ID).toString().isEmpty();
}

// 정면 모서리에 R 을 넣은 뒤 그 꼭짓점에 남은 사용자 스케치 정리 (2026-12-25, 사용자 보고: 리브 선에 R 을 넣으면 선이 겹침)
//   · 같은 꼭짓점의 옛 스케치 R 호 → 지움 (새 R 호가 자동으로 그려짐)
//   · 꼭짓점(또는 옛 호 접점)에서 끝나는 가로·세로선 → 자동 선이 똑같이 덮으면 지우고, 아니면 새 접점까지 자름
//   돌출의 스케치로 쓰이는 선은 건드리지 않음. 반환 = 정리한 객체 수 (부른 쪽 undo 매크로 안)
//   shapeOnly = 정면 단면(A-A)의 리브 발치: 단면은 리브의 R 호를 그리지 않고 스케치 선만 보이므로, 지우는 대신
//   스케치 선을 새 접점까지 맞추고 호(모따기면 빗변)를 스케치로 그려 둔다 (전에는 호가 사라지고 선 끝만 남았음)
int tidyCornerSketch(IAppContext *ctx, MyGraphicsScene *scene, const PlateView::EdgeCorner &c, double rs, double rz,
                     bool shapeOnly = false, bool chamfer = false)
{
    QUndoStack *undo = ctx ? ctx->undoStack() : nullptr;
    if (!undo || !c.concave)
        return 0;
    const QPointF P(c.s, c.z);
    const double tol = 0.02;
    const QList<QGraphicsItem *> items = scene->items(QRectF(P.x() - 100.0, P.y() - 100.0, 200.0, 200.0),
                                                      Qt::IntersectsItemBoundingRect);
    QList<CadItem *> arcs, lines;
    double oldR = 0.0;
    for (int i = 0; i < items.size(); ++i) {
        CadItem *ci = dynamic_cast<CadItem *>(items.at(i));
        const MyEntity *en = ci ? ci->getEntityData() : nullptr;
        if (!en || !isUserItem(items.at(i)))
            continue;
        if (en->type() == EntityType::Line) {
            lines << ci;
        } else if (en->type() == EntityType::Arc) {
            const MyArc *a = static_cast<const MyArc *>(en);
            const QPointF q = ci->sceneTransform().map(QPointF(a->center.x, a->center.y)) - P;
            if (std::fabs(q.x() - c.ds * a->radius) < tol && std::fabs(q.y() - c.dz * a->radius) < tol &&
                std::fabs(std::fabs(a->spanAngle) - 90.0) < 1.0) {
                arcs << ci;
                oldR = std::max(oldR, double(a->radius));
            }
        }
    }
    // 꼭짓점에서 뻗는 두 방향 (0 = 가로, 1 = 세로) 위의 사용자 선과, 자동 선이 덮는 구간
    QList<CadItem *> hit;
    QList<int> hitDir;
    QList<double> nearT, farT;
    QList<bool> nearIsStart;
    for (int i = 0; i < lines.size(); ++i) {
        const MyLine *l = static_cast<const MyLine *>(lines.at(i)->getEntityData());
        const QPointF a = lines.at(i)->sceneTransform().map(QPointF(l->start.x, l->start.y)) - P;
        const QPointF b = lines.at(i)->sceneTransform().map(QPointF(l->end.x, l->end.y)) - P;
        for (int k = 0; k < 2; ++k) {
            const double oa = k == 0 ? a.y() : a.x(), ob = k == 0 ? b.y() : b.x();
            const double ta = k == 0 ? a.x() * c.ds : a.y() * c.dz, tb = k == 0 ? b.x() * c.ds : b.y() * c.dz;
            if (std::fabs(oa) > tol || std::fabs(ob) > tol)
                continue;
            const double t0 = std::min(ta, tb), t1 = std::max(ta, tb);
            if (t0 < -tol || t0 > oldR + tol || t1 < (k == 0 ? rs : rz) + 0.05)
                continue;                               // 이 꼭짓점에서 끝나는 선이 아님
            hit << lines.at(i);
            hitDir << k;
            nearT << t0;
            farT << t1;
            nearIsStart << (ta < tb);
        }
    }
    if (hit.isEmpty() && arcs.isEmpty())
        return 0;
    // 돌출 스케치로 쓰이는 선·호는 뺌
    QSet<QGraphicsItem *> used;
    {
        PartPlacement::CacheScope cache(scene);
        const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
        for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it)
            if (it.value().type == QLatin1String("MechExtrude") && !it.value().props.value(QStringLiteral("EdgeFillet")).toBool())
                used.unite(ExtrudeFeature::sketchItemsOf(scene, it.key()));
    }
    int n = 0;
    if (shapeOnly) {
        if (!chamfer && !arcs.isEmpty() && std::fabs(oldR - rs) < 1e-3)
            return 0;                                   // 스케치 호가 이미 같은 R
        int up = -1;                                    // 세로(리브) 선이 있어야 함
        for (int i = 0; i < hit.size(); ++i) {
            if (used.contains(hit.at(i)))
                return 0;
            if (hitDir.at(i) == 1)
                up = i;
        }
        for (int i = 0; i < arcs.size(); ++i)
            if (used.contains(arcs.at(i)))
                return 0;
        if (up < 0 || !ctx->entityFactory())
            return 0;
        const QString layer = hit.at(up)->layerName();
        const QPen pen = hit.at(up)->pen();
        for (int i = 0; i < arcs.size(); ++i)
            undo->push(new RemoveEntityCommand(scene, arcs.at(i)));
        for (int i = 0; i < hit.size(); ++i) {
            const int k = hitDir.at(i);
            const double r = k == 0 ? rs : rz;
            if (std::fabs(nearT.at(i) - r) <= 1e-3)
                continue;
            const MyLine *l = static_cast<const MyLine *>(hit.at(i)->getEntityData());
            const QPointF old = nearIsStart.at(i) ? l->start.toPointF() : l->end.toPointF();
            const QPointF to = hit.at(i)->sceneTransform().inverted().map(
                P + (k == 0 ? QPointF(c.ds * r, 0.0) : QPointF(0.0, c.dz * r)));
            undo->push(new ExtendEntityCommand(hit.at(i), old, to, nearIsStart.at(i)));
        }
        QGraphicsItem *it = nullptr;
        if (chamfer) {
            it = ctx->entityFactory()->createLine(QLineF(P + QPointF(c.ds * rs, 0.0), P + QPointF(0.0, c.dz * rz)), pen);
        } else {
            // 중심에서 본 두 접점 각도: 세로선 쪽(좌·우), 바닥 쪽(위·아래) — 반시계 90° 가 되는 쪽부터
            const double aV = c.ds > 0 ? 180.0 : 0.0, aH = c.dz > 0 ? 270.0 : 90.0;
            const bool fromV = std::fabs(std::fmod(aV + 90.0, 360.0) - aH) < 1e-6;
            it = ctx->entityFactory()->createArc(P + QPointF(c.ds * rs, c.dz * rs), rs, fromV ? aV : aH, 90.0, pen);
        }
        if (CadItem *cad = dynamic_cast<CadItem *>(it))
            cad->setLayerName(layer);
        if (it)
            undo->push(new AddEntityCommand(scene, it));
        return 1;
    }
    for (int i = 0; i < arcs.size(); ++i)
        if (!used.contains(arcs.at(i))) {
            undo->push(new RemoveEntityCommand(scene, arcs.at(i)));
            ++n;
        }
    for (int i = 0; i < hit.size(); ++i) {
        if (used.contains(hit.at(i)))
            continue;
        const int k = hitDir.at(i);
        const double r = k == 0 ? rs : rz;
        // 같은 줄의 자동 선들이 [접점, 먼 끝]을 덮나
        double at = std::max(nearT.at(i), r);
        for (bool more = true; more && at < farT.at(i) - tol;) {
            more = false;
            for (int j = 0; j < items.size(); ++j) {
                const CadItem *ci = dynamic_cast<const CadItem *>(items.at(j));
                const MyEntity *en = ci ? ci->getEntityData() : nullptr;
                if (!en || en->type() != EntityType::Line || !ci->scene() || frontPlateOfItem(scene, ci) != c.plate)
                    continue;
                const MyLine *l = static_cast<const MyLine *>(en);
                const QPointF a = ci->sceneTransform().map(QPointF(l->start.x, l->start.y)) - P;
                const QPointF b = ci->sceneTransform().map(QPointF(l->end.x, l->end.y)) - P;
                if (std::fabs(k == 0 ? a.y() : a.x()) > tol || std::fabs(k == 0 ? b.y() : b.x()) > tol)
                    continue;
                const double ta = k == 0 ? a.x() * c.ds : a.y() * c.dz, tb = k == 0 ? b.x() * c.ds : b.y() * c.dz;
                if (std::min(ta, tb) < at + tol && std::max(ta, tb) > at + tol) {
                    at = std::max(ta, tb);
                    more = true;
                }
            }
        }
        if (at >= farT.at(i) - tol) {
            undo->push(new RemoveEntityCommand(scene, hit.at(i)));
            ++n;
        } else if (std::fabs(nearT.at(i) - r) > 1e-3) {
            const MyLine *l = static_cast<const MyLine *>(hit.at(i)->getEntityData());
            const QPointF old = nearIsStart.at(i) ? l->start.toPointF() : l->end.toPointF();
            const QPointF to = hit.at(i)->sceneTransform().inverted().map(
                P + (k == 0 ? QPointF(c.ds * r, 0.0) : QPointF(0.0, c.dz * r)));
            undo->push(new ExtendEntityCommand(hit.at(i), old, to, nearIsStart.at(i)));
            ++n;
        }
    }
    return n;
}

// 기록 uuid 가 돌기(리브) 발치 R 인가 (판 외형이 아니라 정면 투상도가 리브 선과 함께 그림)
bool isBossFoot(MyGraphicsScene *scene, const QString &plate, const QString &uuid)
{
    const QList<PlateView::BossFrontFillet> bf = PlateView::bossFrontFillets(scene, plate);
    for (int i = 0; i < bf.size(); ++i)
        if (bf.at(i).uuid == uuid)
            return true;
    return false;
}
} // namespace

void EdgeFillet::tidyBossFeet(IAppContext *ctx, MyGraphicsScene *scene, const QString &plate)
{
    const QList<PlateView::BossFrontFillet> bf = PlateView::bossFrontFillets(scene, plate);
    for (int i = 0; i < bf.size(); ++i) {
        if (!bf.at(i).visible)
            continue;                                   // 정면도가 그리지 않은 R — 스케치를 남김
        PlateView::EdgeCorner c;
        c.plate = plate;
        c.s = bf.at(i).at.x();
        c.z = bf.at(i).at.y();
        c.ds = bf.at(i).ds;
        c.dz = bf.at(i).dz;
        c.concave = true;
        c.front = true;
        tidyCornerSketch(ctx, scene, c, bf.at(i).chamfer ? bf.at(i).cs : bf.at(i).r,
                         bf.at(i).chamfer ? bf.at(i).cz : bf.at(i).r);
    }
}

namespace {
// 원형 돌기 R 의 호("<UUID>@FootR" / "@TopR")인가
bool isRoundArc(const CadItem *it)
{
    return it->getEntityData() && it->getEntityData()->type() == EntityType::Arc &&
           it->data(MECH_EXTRUDE_ID).toString().contains(QLatin1Char('@')) && !ViewEdits::isAdded(it);
}

// 호를 고른 경우 (R 을 넣은 뒤엔 남은 옆선이 짧거나 없음): 다른 선 other 와 수직으로 만나던 원래 직선의 짧은 토막
QLineF lineBehindArc(const CadItem *it, const QLineF &other)
{
    const MyArc *arc = static_cast<const MyArc *>(it->getEntityData());
    const QPointF c = it->sceneTransform().map(arc->center.toPointF());
    const QPointF d = (other.p2() - other.p1()) / std::max(1e-9, other.length()), m(-d.y(), d.x());
    QPointF best = c;
    double bestDot = -1.0;
    for (int k = 0; k < 2; ++k) {                       // 두 끝점 중 반지름이 other 와 나란한 쪽 = 접선이 other 와 수직
        const double t = qDegreesToRadians(arc->startAngle + (k ? arc->spanAngle : 0.0));
        const QPointF v(std::cos(t), std::sin(t));
        const double dt = std::fabs(v.x() * d.x() + v.y() * d.y());
        if (dt > bestDot) {
            bestDot = dt;
            best = c + v * arc->radius;
        }
    }
    return QLineF(best - m * 0.02, best + m * 0.02);
}

// 측면도의 회전체 둥근 외형(원·호)인가 — 둥근 면 위 돌기의 바닥선 (2026-12-28)
bool isBodyRound(const CadItem *it)
{
    return it->getEntityData() && !isRoundArc(it) && !it->data(MECH_VIEW_ID).toString().isEmpty() &&
           (it->getEntityData()->type() == EntityType::Arc || it->getEntityData()->type() == EntityType::Circle);
}

// 돌기 옆선(늘인 것)과 둥근 외형이 만나는 점 중 옆선에 가장 가까운 것
bool roundCross(const CadItem *it, const QLineF &l, QPointF &out)
{
    QPointF c;
    double r = 0.0;
    if (it->getEntityData()->type() == EntityType::Arc) {
        const MyArc *a = static_cast<const MyArc *>(it->getEntityData());
        c = it->sceneTransform().map(a->center.toPointF());
        r = a->radius;
    } else {
        const MyCircle *a = static_cast<const MyCircle *>(it->getEntityData());
        c = it->sceneTransform().map(a->center.toPointF());
        r = a->radius;
    }
    if (l.length() < 1e-9)
        return false;
    const QPointF d = (l.p2() - l.p1()) / l.length(), v = c - l.p1();
    const double t = v.x() * d.x() + v.y() * d.y(), h = v.x() * d.y() - v.y() * d.x();
    if (std::fabs(h) >= r)
        return false;
    const double q = std::sqrt(r * r - h * h);
    double best = 1e300;
    for (int k = -1; k <= 1; k += 2) {
        const double at = t + k * q;
        const double away = std::max({0.0, -at, at - l.length()});   // 선 밖으로 벗어난 거리
        if (away < best) {
            best = away;
            out = l.p1() + d * at;
        }
    }
    return true;
}

// 둥근 면 위 돌기의 R 호를 고른 경우: 호의 이름표에서 바로 돌기와 어느 R 인지 읽음
bool roundSeatArc(MyGraphicsScene *scene, const CadItem *it, QString &plate, PlateView::RoundBoss &rb, bool &foot)
{
    if (!it->data(MECH_EXTRUDE_ID).toString().contains(QLatin1Char('@')) || ViewEdits::isAdded(it))
        return false;
    const QString key = it->data(MECH_EXTRUDE_ID).toString();
    ExtrudeInfo ei;
    if (!ExtrudeFeature::resolve(scene, key.section(QLatin1Char('@'), 0, 0), ei) || !ei.roundSeat ||
        !PlateView::roundBoss(ei, rb))
        return false;
    plate = ei.host;
    foot = key.endsWith(QLatin1String("@FootR"));
    return true;
}

// 두 선이 원형 돌기 옆모습의 모서리면 그 돌기의 바닥 R·윗변 R 을 기록하고 true (message·ok 를 채움)
bool roundBossR(IAppContext *ctx, MyGraphicsScene *scene, CadItem *a, CadItem *b, double r, bool oneSide,
                QString &message, bool &ok)
{
    const QString va = a->data(MECH_VIEW_ID).toString(), vb = b->data(MECH_VIEW_ID).toString();
    const MyEntity *ea = a->getEntityData(), *eb = b->getEntityData();
    if ((va.isEmpty() && vb.isEmpty()) || !ea || !eb)
        return false;
    const bool arcA = isRoundArc(a), arcB = isRoundArc(b);
    const bool lineA = ea->type() == EntityType::Line, lineB = eb->type() == EntityType::Line;
    QString plate, why;
    PlateView::RoundBoss rb;
    bool foot = false, fits = true;
    // 둥근 회전체 면 위의 돌기 (2026-12-28): 호(또는 비스듬한 R 의 꺾은선)를 골라 값 바꾸기 / 옆선 + 둥근 외형
    bool seatArc = false;
    {
        PartPlacement::CacheScope cache(scene);
        const bool sa = roundSeatArc(scene, a, plate, rb, foot);
        seatArc = sa || roundSeatArc(scene, b, plate, rb, foot);
    }
    const bool bodyA = isBodyRound(a), bodyB = isBodyRound(b);
    const bool withBody = (bodyA && lineB) || (bodyB && lineA);
    if (!seatArc && !withBody && (!(lineA || arcA) || !(lineB || arcB)))
        return false;
    if (!seatArc && arcA && arcB) {
        message = QCoreApplication::translate("EdgeFillet", "돌기 둘레 R 을 바꾸려면 호 하나와 바닥선(또는 윗선)을 고르세요.");
        return true;                                    // 자동으로 그린 호는 자르지 않음
    }
    QLineF l1, l2;
    if (lineA) {
        const MyLine *la = static_cast<const MyLine *>(ea);
        l1 = a->sceneTransform().map(QLineF(la->start.x, la->start.y, la->end.x, la->end.y));
    }
    if (lineB) {
        const MyLine *lb = static_cast<const MyLine *>(eb);
        l2 = b->sceneTransform().map(QLineF(lb->start.x, lb->start.y, lb->end.x, lb->end.y));
    }
    QPointF corner;
    if (!seatArc && withBody) {
        if (!roundCross(bodyA ? a : b, bodyA ? l2 : l1, corner))
            return false;
        (bodyA ? l1 : l2) = bodyA ? l2 : l1;            // 둥근 외형 자리에는 옆선을 넣어 모서리만 확인
    } else if (!seatArc) {
        if (arcA)
            l1 = lineBehindArc(a, l2);
        if (arcB)
            l2 = lineBehindArc(b, l1);
        if (l1.intersects(l2, &corner) == QLineF::NoIntersection)
            return false;
    }
    {
        PartPlacement::CacheScope cache(scene);         // 판·돌기 모양은 한 번만 읽음 (기록을 바꾸기 전까지)
        if (!seatArc && !PlateView::roundCornerAt(scene, va, vb, l1, l2, corner, plate, rb, foot)) {
            if (!arcA && !arcB)
                return false;
            message = QCoreApplication::translate("EdgeFillet", "돌기 둘레 R 을 바꾸려면 돌기 옆선(또는 호)과 바닥선·윗선을 고르세요.");
            return true;
        }
        if (r > 1e-6)
            fits = PlateView::roundFits(scene, plate, rb, foot ? r : rb.footR, foot ? rb.topR : r, why);
    }
    const QString what = foot ? QCoreApplication::translate("EdgeFillet", "바닥 R")
                              : QCoreApplication::translate("EdgeFillet", "윗변 R");
    if (!fits) {
        message = QCoreApplication::translate("EdgeFillet", "%1: %2 %3 을 넣지 않았습니다 — %4.")
                      .arg(rb.name, what, QString::number(r, 'g', 6), why);
        return true;
    }
    QUndoStack *undo = ctx ? ctx->undoStack() : nullptr;
    if (undo)
        undo->beginMacro(QCoreApplication::translate("EdgeFillet", "돌기 둘레 R"));
    const int n = ExtrudeFeature::setRoundR(scene, undo, rb.uuid, foot ? QStringLiteral("FootR") : QStringLiteral("TopR"),
                                            r > 1e-6 ? r : 0.0, oneSide);
    if (n > 0)
        ProjectionView::regeneratePart(ctx, scene, plate);
    if (undo)
        undo->endMacro();
    ok = true;
    if (n == 0)
        message = r > 1e-6 ? QCoreApplication::translate("EdgeFillet", "%1 의 %2 은 이미 %3 입니다.").arg(rb.name, what, QString::number(r, 'g', 6))
                           : QCoreApplication::translate("EdgeFillet", "%1 에는 %2 이 없습니다.").arg(rb.name, what);
    else if (r > 1e-6)
        message = QCoreApplication::translate("EdgeFillet", "%1: 둘레 전체에 %2 %3 (%4, 3D 는 부품 3D 보기 [새로고침])")
                      .arg(rb.name, what, QString::number(r, 'g', 6),
                           foot ? QCoreApplication::translate("EdgeFillet", "살 붙이기")
                                : QCoreApplication::translate("EdgeFillet", "깎기"));
    else
        message = QCoreApplication::translate("EdgeFillet", "%1: %2 을 뺐습니다.").arg(rb.name, what);
    if (n > 1)
        message += QCoreApplication::translate("EdgeFillet", " · 대칭 짝 %1곳도 같이").arg(n - 1);
    return true;
}
} // namespace

bool EdgeFillet::fromViewLines(IAppContext *ctx, MyGraphicsScene *scene, CadItem *a, CadItem *b, double r,
                               QString &message, bool &ok, const QPointF *pickA, const QPointF *pickB, bool oneSide)
{
    ok = false;
    if (!scene || !a || !b)
        return false;
    // 원형 돌기의 둘레 R (2026-12-28, 사용자 요청): 정면도·측면도에서 돌기 옆선 + 바닥선(또는 윗선) → 돌기 기록에 R 값
    if (!g_chamferOn && roundBossR(ctx, scene, a, b, r, oneSide, message, ok))
        return true;
    // 같은 투상도의 자동 생성 선 둘인가
    const QString va = a->data(MECH_VIEW_ID).toString(), vb = b->data(MECH_VIEW_ID).toString();
    const MyEntity *ea = a->getEntityData(), *eb = b->getEntityData();
    // 정면도 (2026-12-25, 사용자 보고: 세로 리브 선에 R 을 넣으면 선이 겹침): 리브 선(정면 투상도)과 바닥선(판 외형)은 태그가
    //   달라 일반 2D FILLET 으로 넘어갔음 — 선만 잘렸다가 다시 그릴 때 되돌아와 R 호와 겹쳤다. 같은 판의 정면 선이면 한 뷰로 본다.
    //   그 위에 겹쳐 둔 사용자 스케치 선(태그 없음)을 골라도, 꼭짓점이 판의 모서리면 똑같이 처리 (loose — 아래에서 확인)
    QString frontPlate;
    bool loose = false;
    if (ea && eb && ea->type() == EntityType::Line && eb->type() == EntityType::Line) {
        const QString pa = frontPlateOfItem(scene, a), pb = frontPlateOfItem(scene, b);
        if (!pa.isEmpty() && (pa == pb || vb.isEmpty() || isMergedRevolveLine(scene, b, pa))) {
            frontPlate = pa;
            loose = pa != pb;
        } else if (!pb.isEmpty() && (va.isEmpty() || isMergedRevolveLine(scene, a, pb))) {
            frontPlate = pb;
            loose = true;
        } else if (va.isEmpty() && vb.isEmpty()) {
            loose = true;                               // 둘 다 사용자 선: 꼭짓점에 닿은 판 외형이 있을 때만 (아래)
        }
    }
    if (frontPlate.isEmpty() && !loose && (va.isEmpty() || va != vb))
        return false;
    bool frontOutline = !frontPlate.isEmpty() || va.startsWith(QLatin1String("boolout:"));   // 스케치선을 끈 판의 정면 외형·단면 A-A
    // 원호–직선 R: 판 뷰의 직선 하나 + 원(호) 하나 (2026-12-05, 사용자 요청: 측면도 하우징 원호와 수직판 사이 R)
    if (ea && eb && !frontOutline) {
        const bool aLine = ea->type() == EntityType::Line, bLine = eb->type() == EntityType::Line;
        const bool aRound = ea->type() == EntityType::Circle || ea->type() == EntityType::Arc;
        const bool bRound = eb->type() == EntityType::Circle || eb->type() == EntityType::Arc;
        if (((aLine && bRound) || (bLine && aRound)) && g_chamferOn) {
            message = QCoreApplication::translate("EdgeFillet", "판 투상도의 직선–원호 모서리에는 모따기(C)를 넣을 수 없습니다 (FILLET 의 R 을 쓰세요).");
            return true;
        }
        if ((aLine && bRound) || (bLine && aRound))
            return fromLineAndArc(ctx, scene, va, aLine ? a : b, aLine ? b : a, r, message, ok, aLine ? pickA : pickB,
                                  aLine ? pickB : pickA);
    }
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
    g_chamferDirA = a2 - a1;                            // 모서리 C: 첫 선 방향 (거리 d1 이 어느 면 쪽인지)
    // 클릭한 쪽 사분면 (FILLET 미리보기와 같은 식): 각 선에서 꼭짓점 → 클릭 점 쪽 방향 d1, d2 의 합 = R 중심 쪽
    int wantDx = 0, wantDy = 0;
    if (pickA && pickB) {
        QPointF d1 = a2 - a1, d2 = b2 - b1;
        const double l1 = std::hypot(d1.x(), d1.y()), l2 = std::hypot(d2.x(), d2.y());
        if (l1 > 1e-9 && l2 > 1e-9) {
            d1 /= l1;
            d2 /= l2;
            const QPointF c1 = *pickA - corner, c2 = *pickB - corner;
            if (c1.x() * d1.x() + c1.y() * d1.y() < 0.0)
                d1 = -d1;
            if (c2.x() * d2.x() + c2.y() * d2.y() < 0.0)
                d2 = -d2;
            const QPointF bis = d1 + d2;
            wantDx = bis.x() > 1e-6 ? 1 : (bis.x() < -1e-6 ? -1 : 0);
            wantDy = bis.y() > 1e-6 ? 1 : (bis.y() < -1e-6 ? -1 : 0);
        }
    }
    if (loose) {
        // 사용자 선이 낀 경우: 꼭짓점이 정말 그 판의 (클릭한 쪽) 모서리일 때만 판 모서리 R. 아니면 예전처럼 선을 자르는 FILLET
        if (frontPlate.isEmpty()) {
            const QList<QGraphicsItem *> near = scene->items(QRectF(corner.x() - 0.05, corner.y() - 0.05, 0.1, 0.1),
                                                             Qt::IntersectsItemBoundingRect);
            for (int i = 0; i < near.size() && frontPlate.isEmpty(); ++i) {
                const CadItem *ci = dynamic_cast<const CadItem *>(near.at(i));
                if (ci && near.at(i)->isVisible() && near.at(i)->data(MECH_VIEW_ID).toString().startsWith(QLatin1String("boolout:")))
                    frontPlate = frontPlateOfItem(scene, ci);
            }
        }
        if (frontPlate.isEmpty() || !scene->symbolRegistry()->hasSymbol(frontPlate) || r <= 1e-6 || !wantDx || !wantDy)
            return false;
        PlateView::EdgeCorner pre;
        double zm = 0.0;
        const bool sec = scene->symbolRegistry()->symbolInfo(frontPlate).props.value(QStringLiteral("FrontSection")).toBool() &&
                         BoolMenu::frontSectionDepth(scene, frontPlate, zm);
        PartPlacement::CacheScope cache(scene);
        if (!PlateView::frontCornerOf(scene, frontPlate, corner, pre, sec ? &zm : nullptr, nullptr, r * 0.25, wantDx, wantDy) ||
            pre.ds != wantDx || pre.dz != wantDy)
            return false;
        frontOutline = true;
    }
    // 판 투상도: 구멍 모서리 찾기 → 판 모서리 찾기 → 거울 자리 R 크기 확인까지 판 모양을 한 번만 읽음
    //   (기록을 바꾸기 전에 reset). 2026-12-08 사용자 보고: 측면도 외형선 모서리 R 이 Debug 1.4 초 — 구멍 모서리 찾기가
    //   캐시 없이 판 모양을 여러 번 읽고(약 0.9 초), 판 모서리 찾기가 같은 모양을 또 읽었음
    QScopedPointer<PartPlacement::CacheScope> mirrorCache;
    if (!frontOutline) {
        mirrorCache.reset(new PartPlacement::CacheScope(scene));
        // 판 투상도(평면도·측면도)의 옆 구멍 숨은선 두 개 — 구멍 모양 모서리 R·C (단면 정면과 같은 기록, 2026-12-08)
        BoreChamfer::ViewCorner vc;
        if (BoreChamfer::viewCornerOf(scene, va, QLineF(a1, a2), QLineF(b1, b2), vc)) {
            mirrorCache.reset();                        // 여기부터 기록이 바뀜
            return BoreChamfer::applyViewCorner(ctx, scene, vc, !g_chamferOn, g_chamferOn ? g_chamferD1 : r,
                                                g_chamferOn ? g_chamferD2 : r, oneSide, message, ok);
        }
    }
    if (frontOutline) {
        // 정면 외형선: 판 A = 태그 뒤 UUID. 단면 A-A 면 그 깊이를 지나는 모서리
        const QString plate = frontPlate.isEmpty() ? va.mid(8) : frontPlate;
        if (!scene->symbolRegistry()->hasSymbol(plate))
            return false;
        double zMid = 0.0;
        const bool section = scene->symbolRegistry()->symbolInfo(plate).props.value(QStringLiteral("FrontSection")).toBool() &&
                             BoolMenu::frontSectionDepth(scene, plate, zMid);
        // 단면 A-A 의 구멍 윤곽 모서리 (축 배치·측면 구멍이 단면 평면에 놓인 구멍 — 베어링 자리 턱 구석 등, 2026-12-08)
        //   → 판 모서리가 아니라 구멍 단면 모양의 R·C (원형 모서리). R 0 / 거리 0 = 그 모서리 처리 지우기
        if (section) {
            const QLineF lineA(a1, a2), lineB(b1, b2);
            const bool handled = BoreChamfer::fromSectionLines(ctx, scene, plate, lineA, lineB, zMid, !g_chamferOn,
                                                               g_chamferOn ? g_chamferD1 : r, g_chamferOn ? g_chamferD2 : r,
                                                               oneSide, message, ok);
            if (handled)
                return true;
        }
        if (r <= 1e-6) {
            message = QCoreApplication::translate("EdgeFillet", "판 외형 모서리에는 R 값(0 보다 큰)을 먼저 입력하세요 (R).");
            return true;
        }
        PlateView::EdgeCorner c;
        QString why;
        bool found = false;
        // 이 꼭짓점에 이미 정면 R 이 있으면 R 값 바꾸기: 옛 기록을 지우고 새 R 로 (예전엔 기록이 쌓이고,
        //   스케치 R 보다 작은 값은 모서리를 못 찾아 거부됐음 — 2026-12-01)
        // 대칭 편집이 켜진 부품: 거울 자리 꼭짓점에도 같은 R (oneSide = Shift, 이번만 한쪽)
        const PartSymmetry::Planes planes = oneSide ? PartSymmetry::Planes() : PartSymmetry::planesOf(scene, plate);
        const QList<PartSymmetry::Mirror> mirrors = PartSymmetry::frontMirrors(planes, corner);
        const QStringList old = frontFilletsAt(scene, plate, corner);
        QUndoStack *undo = ctx ? ctx->undoStack() : nullptr;
        // 한 번의 FILLET = undo 한 단계 (옛 R 지우기 + 새 R + 거울 자리 R)
        const bool macro = undo != nullptr;             // 겹친 스케치 정리(tidyCornerSketch)까지 한 단계
        if (macro)
            undo->beginMacro(mirrors.isEmpty() ? QCoreApplication::translate("EdgeFillet", "정면 모서리 R")
                                               : QCoreApplication::translate("EdgeFillet", "대칭 모서리 R"));
        SceneSymbolRegistry *reg = scene->symbolRegistry();
        for (int i = 0; i < old.size(); ++i)
        {
            // 정면 R 기록은 투상도·붙은 기록이 없음 — 기록만 지우고 다시 그리기는 아래에서 한 번만 (예전엔 두 번 그려 2 초 넘게 걸림)
            const SymbolInfo gi = reg->symbolInfo(old.at(i));
            if (undo)
                undo->push(new UnregisterSymbolCommand(reg, old.at(i), gi));
            else
                reg->unregisterSymbol(old.at(i));
        }
        {
            PartPlacement::CacheScope cache(scene);
            // 사분면은 R 의 1/4 떨어져 봄 — 이미 작은 R(정면 스케치 R1 등)이 있는 모서리도 큰 R 로
            found = PlateView::frontCornerOf(scene, plate, corner, c, section ? &zMid : nullptr, &why, r * 0.25, wantDx,
                                             wantDy);
        }
        if (!found) {
            if (!old.isEmpty()) {
                // 새 R 이 스케치 자체의 둥근 모서리보다 작음 — 옛 R 기록만 지워 스케치 모양으로 되돌림
                {
                    PartPlacement::CacheScope cache(scene);
                    ProjectionView::regeneratePart(ctx, scene, plate);   // 투상도·단면 외형을 스케치 모양으로
                }
                if (macro)
                    undo->endMacro();
                ok = true;
                message = QCoreApplication::translate("EdgeFillet",
                                                      "이 모서리는 스케치에 이미 R%1 이상의 둥근 모서리가 있어, 넣었던 정면 R 기록만 "
                                                      "지우고 스케치 모양으로 되돌렸습니다.")
                              .arg(r);
                return true;
            }
            if (macro)
                undo->endMacro();                       // 아무것도 넣지 않은 빈 매크로
            message = why;
            return true;
        }
        // 거울 자리와 함께 만드는 기록 묶음 이름 — 한쪽 호를 지우면 짝도 지움 (ProjectionView::syncAfterErase)
        const QString group = mirrors.isEmpty() ? QString() : QUuid::createUuid().toString(QUuid::WithoutBraces);
        QString err;
        const QString uuid = apply(ctx, scene, c, r, &err, false, group);
        if (uuid.isEmpty()) {
            if (macro) {
                undo->endMacro();
                if (!old.isEmpty())
                    undo->undo();                       // 새 R 을 못 넣었으면 옛 R 도 되살림
            }
            message = err;
            return true;
        }
        // 이 꼭짓점에 겹쳐 있던 사용자 스케치 선·호 정리 (R 거리: 가로·세로)
        double tidyS = r, tidyZ = r;
        if (g_chamferOn)
            chamferLengths(c, tidyS, tidyZ);
        const bool foot = section && isBossFoot(scene, plate, uuid);   // 단면에서는 스케치가 리브를 보여 줌
        int tidied = tidyCornerSketch(ctx, scene, c, tidyS, tidyZ, foot, g_chamferOn);
        // 거울 자리: 사분면 부호를 대칭면 쪽으로 뒤집어 같은 R
        int symDone = 0;
        QStringList symFail;
        for (int m = 0; m < mirrors.size(); ++m) {
            const PartSymmetry::Mirror &mi = mirrors.at(m);
            const QStringList old2 = frontFilletsAt(scene, plate, mi.pt);
            for (int i = 0; i < old2.size(); ++i) {
                const SymbolInfo gi = reg->symbolInfo(old2.at(i));
                if (undo)
                    undo->push(new UnregisterSymbolCommand(reg, old2.at(i), gi));
                else
                    reg->unregisterSymbol(old2.at(i));
            }
            PlateView::EdgeCorner c2;
            QString why2;
            bool found2 = false;
            {
                PartPlacement::CacheScope cache(scene);
                found2 = PlateView::frontCornerOf(scene, plate, mi.pt, c2, section ? &zMid : nullptr, &why2, r * 0.25,
                                                  wantDx * mi.sx, wantDy * mi.sy);
            }
            if (found2 && c2.concave != c.concave) {
                found2 = false;
                why2 = QCoreApplication::translate("EdgeFillet", "거울 자리 모서리의 안·바깥이 다름");
            }
            QString err2;
            const QString uuid2 = found2 ? apply(ctx, scene, c2, r, &err2, false, group) : QString();
            if (!uuid2.isEmpty()) {
                ++symDone;
                tidied += tidyCornerSketch(ctx, scene, c2, tidyS, tidyZ, section && isBossFoot(scene, plate, uuid2),
                                           g_chamferOn);
            } else {
                if (!old2.isEmpty()) {
                    PartPlacement::CacheScope cache(scene);
                    ProjectionView::regeneratePart(ctx, scene, plate);
                }
                symFail << QStringLiteral("(%1, %2) %3")
                               .arg(QString::number(mi.pt.x(), 'f', 1), QString::number(mi.pt.y(), 'f', 1),
                                    found2 ? err2 : why2);
            }
        }
        if (macro)
            undo->endMacro();
        ok = true;
        message = QCoreApplication::translate("EdgeFillet", "%1 — %2 모서리, 앞뒤 길이 %3 (3D 는 부품 3D 보기 [새로고침])")
                      .arg(scene->symbolRegistry()->symbolInfo(uuid).name,
                           c.concave ? QCoreApplication::translate("EdgeFillet", "안쪽(살 붙이기)")
                                     : QCoreApplication::translate("EdgeFillet", "바깥(깎기)"))
                      .arg(QString::number(c.w1 - c.w0, 'g', 6));
        if (tidied > 0)
            message += QCoreApplication::translate("EdgeFillet", " · 겹친 스케치 선 %1개 정리").arg(tidied);
        if (!mirrors.isEmpty()) {
            message += QCoreApplication::translate("EdgeFillet", " · 대칭 적용 %1곳").arg(symDone);
            if (!symFail.isEmpty())
                message += QCoreApplication::translate("EdgeFillet", " (못 넣은 거울 자리: %1)").arg(symFail.join(QStringLiteral("; ")));
        } else if (oneSide && PartSymmetry::planesOf(scene, plate).any()) {
            message += QCoreApplication::translate("EdgeFillet", " · 이번만 한쪽 (Shift)");
        }
        return true;
    }
    // 그 꼭짓점이 판 뷰의 꼭짓점인가 (판이 아닌 부품의 투상도면 예전처럼 선을 자르는 FILLET)
    //   두 선의 연장 교점을 꼭짓점으로 (그 자리에 이미 작은 R 이 있어도 됨)
    QString plate;
    PlateView::FaceView fv;
    const QPointF vertex = corner;
    PlateView::EdgeCorner c;
    PlateView::EdgeCorner cFound;                       // 깎기 연장 전 모서리 (대칭 거울 자리 계산용)
    QString why;
    bool found = false;
    bool straightOk = false;
    // 모서리 찾기부터 거울 자리 R 크기 확인까지 판 모양을 한 번만 읽음 (위에서 연 mirrorCache, 기록을 바꾸기 전에 reset)
    if (!mirrorCache)
        mirrorCache.reset(new PartPlacement::CacheScope(scene));
    {
        // 뷰 찾기 · 모서리 찾기 · R 크기 확인 · 깎기 연장을 계산 캐시 한 번으로 (예전엔 네 번 따로 판 모양을 읽어
        //   FILLET 한 번에 수백 ms — 2026-12-01). 연장은 기록만 고치고 이 범위가 끝난 뒤 다시 그림
        PartPlacement::CacheScope cache(scene);
        // 단면 평면 선(sect:)은 평면도처럼 (2026-12-04, 사용자 요청: 평면도 없이 단면 평면에서 모서리 R·리브 R)
        if (!SectionView::planFaceView(scene, va, plate, fv) && !PlateView::viewById(scene, va, plate, fv))
            return false;
        // 여기부터는 판 투상도 선 — 선을 자르지 않고 모서리 R 로
        if (r <= 1e-6) {
            message = QCoreApplication::translate("EdgeFillet", "판 투상도 모서리에는 R 값(0 보다 큰)을 먼저 입력하세요 (R).");
            return true;
        }
        // 클릭한 쪽 사분면 → 뷰 좌표 (s = ·u, Z = −·n)
        int wantDs = 0, wantDz = 0;
        if (wantDx != 0 || wantDy != 0) {
            const QPointF bis(wantDx, wantDy);
            const double bs = bis.x() * fv.u.x() + bis.y() * fv.u.y(), bz = -(bis.x() * fv.n.x() + bis.y() * fv.n.y());
            wantDs = bs > 1e-6 ? 1 : (bs < -1e-6 ? -1 : 0);
            wantDz = bz > 1e-6 ? 1 : (bz < -1e-6 ? -1 : 0);
        }
        found = PlateView::edgeCornerOf(scene, plate, fv, vertex, c, &why, r * 0.25, wantDs, wantDz);
        if (found && c.isLean() && g_chamferOn) {
            message = QCoreApplication::translate("EdgeFillet", "빗면을 따라 기운 모서리에는 모따기를 넣을 수 없습니다 (모서리 R 은 됩니다).");
            return true;
        }
        // 곧은 모서리 R 이 들어갈 수 있나 (모서리가 R 보다 길고 두 면이 R 만큼 이어짐)
        //   R 보다 짧아도 판 고리의 곧은 변이 만든 모서리면 곧은 모서리 R (두께보다 큰 평면 모서리 R, 2026-12-02)
        const double len = c.w1 - c.w0;
        straightOk = found && (len >= std::max(1.0, r) || (len >= 1.0 && PlateView::straightRingEdge(scene, c))) &&
                     PlateView::filletFits(scene, c, r);
        cFound = c;
        if (straightOk)
            PlateView::extendCut(scene, c, r);          // 바깥 R: 깎이지 않은 얇은 끝 조각이 남지 않게
    }
    // 곧은 모서리가 아니거나 R 이 안 들어가면(판 외곽 곡면 윤곽의 끝 등) → 둘레 R (윗면·아랫면 모서리를 경로를 따라)
    //   (FILLET 판정 거리 R/4 에서는 곡면 윤곽 끝도 곧은 모서리로 잡혀 "R 이 면보다 큼"으로 끝났음 — 2026-12-01)
    if (!straightOk && g_chamferOn) {
        // 모서리 C 는 곧은 모서리만 (둘레를 따라 휘는 모따기는 아직 없음)
        message = found ? QCoreApplication::translate("EdgeFillet", "모따기 거리가 모서리 면보다 크거나 곧은 모서리가 아닙니다. "
                                                                    "더 작은 거리를 입력하세요.")
                        : why;
        return true;
    }
    if (!straightOk && c.isLean()) {
        message = QCoreApplication::translate("EdgeFillet", "반지름 R%1 이 모서리 면보다 큽니다. 더 작은 R 을 입력하세요.").arg(r);
        return true;
    }
    if (!straightOk) {
        PlateView::PathFillet pf;
        QString pwhy;
        bool pathOk = false;
        {
            PartPlacement::CacheScope cache(scene);
            pathOk = PlateView::pathFilletOf(scene, plate, fv, vertex, curveAll(), pf, &pwhy);
        }
        if (pathOk) {
            mirrorCache.reset();                        // 둘레 R 기록을 넣고 다시 그림 — 새로 계산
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
    // 대칭 편집 (3단계, 2026-12-05): 측면도·평면도 모서리도 켜진 대칭면(좌우·상하·앞뒤)의 거울 자리에 같은 R.
    //   대칭인 부품이라 거울 자리 모서리는 찾지 않고 뷰 좌표(s, z, w 범위, 사분면)를 뒤집어 바로 만듦
    //   거울 자리 계산 · R 크기 확인 · 깎기 연장을 계산 캐시 한 번으로 하고, 기록을 모두 넣은 뒤 투상도는 한 번만 다시 그림
    //   (2026-12-07 사용자 보고: 단면 평면 FILLET 이 느림 — 거울 자리마다 판 모양을 다시 읽고 투상도를 4번 그렸음)
    QList<PlateView::EdgeCorner> mirrorCorners;
    QList<bool> mirrorFits;
    if (!oneSide) {
        const PartSymmetry::Planes planes = PartSymmetry::planesOf(scene, plate);
        ExtrudeInfo pe;
        QPointF a0, ref;
        if (planes.any() && PlateView::frame(scene, plate, pe, a0, ref)) {
            const QList<PartSymmetry::ViewMirror> vms = PartSymmetry::viewMirrors(planes, a0, cFound.n, cFound.u);
            for (int i = 0; i < vms.size(); ++i) {
                PlateView::EdgeCorner c2 = cFound;
                PartSymmetry::mirrorView(vms.at(i), cFound.s, cFound.z, cFound.w0, cFound.w1, cFound.ds, cFound.dz, c2.s,
                                         c2.z, c2.w0, c2.w1, c2.ds, c2.dz);
                if (cFound.isLean()) {
                    // 기운 모서리: 기울기도 뒤집고, 모서리 방향이 뒤집히면 자리를 새 아래 끝 기준으로
                    c2.leanS = cFound.leanS * vms.at(i).eu * vms.at(i).en;
                    c2.leanZ = cFound.leanZ * (vms.at(i).zflip ? -1.0 : 1.0) * vms.at(i).en;
                    if (vms.at(i).en < 0) {
                        c2.s -= c2.leanS * (c2.w1 - c2.w0);
                        c2.z -= c2.leanZ * (c2.w1 - c2.w0);
                    }
                }
                c2.at = c2.viewCenter + c2.u * c2.s - c2.n * c2.z;
                // 거울 자리가 같은 모서리면(대칭면이 모서리를 가르는 방향 — 모서리가 대칭면을 가로질러 뻗음) 하나만
                bool same = std::fabs(c2.s - cFound.s) < 0.05 && std::fabs(c2.z - cFound.z) < 0.05 &&
                            std::fabs(c2.w0 - cFound.w0) < 0.05 && std::fabs(c2.w1 - cFound.w1) < 0.05;
                for (int j = 0; j < mirrorCorners.size() && !same; ++j) {
                    const PlateView::EdgeCorner &o = mirrorCorners.at(j);
                    same = std::fabs(c2.s - o.s) < 0.05 && std::fabs(c2.z - o.z) < 0.05 && std::fabs(c2.w0 - o.w0) < 0.05 &&
                           std::fabs(c2.w1 - o.w1) < 0.05;
                }
                if (!same)
                    mirrorCorners << c2;
            }
        }
    }
    for (int i = 0; i < mirrorCorners.size(); ++i) {
        // apply 안의 확인과 같은 규칙 (모서리 길이 → R 크기 → 바깥 R 깎기 연장)
        PlateView::EdgeCorner &m = mirrorCorners[i];
        const double mlen = m.w1 - m.w0;
        bool fit = (mlen >= std::max(1.0, r) || (mlen >= 1.0 && PlateView::straightRingEdge(scene, m))) &&
                   PlateView::filletFits(scene, m, r);
        if (fit)
            PlateView::extendCut(scene, m, r);
        mirrorFits << fit;
    }
    mirrorCache.reset();                                // 여기부터 기록이 바뀜 — 다시 그리기는 새로 계산
    // 이 모서리에 이미 넣은 R 기록 (대칭 편집이면 그 거울 자리 기록까지) — R 값 바꾸기 (2026-12-07)
    //   판 모양 계산(collectSolids)에는 모서리 R 기록이 들어가지 않아 옛 R 이 있어도 모서리를 그대로 찾음 →
    //   예전엔 옛 R12 위에 R5 가 덧쌓여 모양은 그대로이고 기록만 늘었음
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    QStringList old = viewFilletsAt(scene, plate, cFound, !oneSide);
    for (int i = 0; i < old.size(); ++i) {
        const QMap<QString, QVariant> &op = reg->symbolInfo(old.at(i)).props;
        bool sameKind = op.value(QStringLiteral("Chamfer")).toBool() == g_chamferOn;
        if (sameKind && g_chamferOn) {
            double ls = 0.0, lz = 0.0;
            chamferLengths(cFound, ls, lz);
            sameKind = std::fabs(op.value(QStringLiteral("ChamferS")).toDouble() - ls) < 1e-6 &&
                       std::fabs(op.value(QStringLiteral("ChamferZ")).toDouble() - lz) < 1e-6;
        }
        if (sameKind && std::fabs(op.value(QStringLiteral("FilletR")).toDouble() - r) < 1e-6) {
            message = QCoreApplication::translate("EdgeFillet", "이 모서리에는 이미 R%1 이 들어가 있습니다 (%2).")
                          .arg(r)
                          .arg(reg->symbolInfo(old.at(i)).name);
            return true;                                // 같은 R — 바꿀 것이 없음 (기록을 더 쌓지 않음)
        }
    }
    old << strayPathFillets(scene, plate, fv);          // 이 단면에서 잘못 들어간 둘레 R 도 함께 정리
    QUndoStack *undo = ctx ? ctx->undoStack() : nullptr;
    // 한 번의 FILLET = undo 한 단계 (옛 R 지우기 + 새 R + 거울 자리 R)
    const bool macro = undo && (!mirrorCorners.isEmpty() || !old.isEmpty());
    if (macro)
        undo->beginMacro(old.isEmpty() ? QCoreApplication::translate("EdgeFillet", "대칭 모서리 R")
                                       : QCoreApplication::translate("EdgeFillet", "모서리 R 바꾸기"));
    for (int i = 0; i < old.size(); ++i) {
        // 모서리 R 기록은 자기 투상도 선이 없음 — 기록만 지우고 다시 그리기는 새 R 을 넣을 때 한 번만
        const SymbolInfo gi = reg->symbolInfo(old.at(i));
        if (undo)
            undo->push(new UnregisterSymbolCommand(reg, old.at(i), gi));
        else
            reg->unregisterSymbol(old.at(i));
    }
    const QString group = mirrorCorners.isEmpty() ? QString() : QUuid::createUuid().toString(QUuid::WithoutBraces);
    QString err;
    const QString uuid = apply(ctx, scene, c, r, &err, straightOk, group, mirrorCorners.isEmpty());
    if (uuid.isEmpty()) {
        if (macro) {
            undo->endMacro();
            if (!old.isEmpty())
                undo->undo();                           // 새 R 을 못 넣었으면 옛 R 도 되살림
        }
        message = err;
        return true;
    }
    int symDone = 0;
    QStringList symFail;
    for (int i = 0; i < mirrorCorners.size(); ++i) {
        QString err2;
        if (!mirrorFits.at(i))
            symFail << QCoreApplication::translate("EdgeFillet", "반지름 R%1 이 모서리 면보다 큽니다. 더 작은 R 을 입력하세요.")
                           .arg(r);
        else if (!apply(ctx, scene, mirrorCorners.at(i), r, &err2, true, group, false).isEmpty())
            ++symDone;
        else
            symFail << err2;
    }
    if (!mirrorCorners.isEmpty()) {
        // 투상도·단면 외형은 기록을 모두 넣은 뒤 한 번만 (같은 undo 매크로 안)
        PartPlacement::CacheScope cache(scene);
        ProjectionView::regeneratePart(ctx, scene, c.plate);
    }
    if (macro)
        undo->endMacro();
    ok = true;
    message = QCoreApplication::translate("EdgeFillet", "%1 — %2 모서리, 길이 %3 (3D 는 부품 3D 보기 [새로고침])")
                  .arg(scene->symbolRegistry()->symbolInfo(uuid).name,
                       c.concave ? QCoreApplication::translate("EdgeFillet", "안쪽(살 붙이기)")
                                 : QCoreApplication::translate("EdgeFillet", "바깥(깎기)"))
                  .arg(QString::number((c.w1 - c.w0) * std::sqrt(1.0 + c.leanS * c.leanS + c.leanZ * c.leanZ), 'g', 6));
    if (!mirrorCorners.isEmpty()) {
        message += QCoreApplication::translate("EdgeFillet", " · 대칭 적용 %1곳").arg(symDone);
        if (!symFail.isEmpty())
            message += QCoreApplication::translate("EdgeFillet", " (못 넣은 거울 자리: %1)").arg(symFail.join(QStringLiteral("; ")));
    } else if (oneSide && PartSymmetry::planesOf(scene, plate).any()) {
        message += QCoreApplication::translate("EdgeFillet", " · 이번만 한쪽 (Shift)");
    }
    if (!old.isEmpty())
        message += QCoreApplication::translate("EdgeFillet", " · 옛 R 기록 %1개를 바꿈").arg(old.size());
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
    // 판 계산은 무거움(합친 판·파내기까지 풂) → 판마다 한 번만. R 마다 풀면 R 이 많은 도면은 여는 시간이 몇 배가 됨
    struct HostFrame {
        bool ok = false;
        ExtrudeInfo info;
        QPointF a0;
    };
    QMap<QString, HostFrame> frames;
    QMap<QString, SymbolInfo> changed;                  // 고칠 기록 (판을 다 푼 뒤 한꺼번에 씀)
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        const QMap<QString, QVariant> &p = it.value().props;
        // 판 크기를 남기지 않은 옛 곧은 모서리 R·C: 지금 크기를 남김 — 이제부터 판 크기를 바꾸면 모서리를 따라감
        const bool noSize = p.value(QStringLiteral("EdgeFillet")).toBool() && !p.contains(QStringLiteral("FilletPw")) &&
                            !p.value(QStringLiteral("FilletPath")).toBool() && !p.value(QStringLiteral("FilletFree")).toBool();
        const bool absolute = p.value(QStringLiteral("FilletFront")).toBool() && !p.value(QStringLiteral("FilletRel")).toBool();
        if (it.value().type != QLatin1String("MechExtrude") || (!noSize && !absolute))
            continue;
        const QString host = p.value(QStringLiteral("Host")).toString();
        if (!frames.contains(host)) {
            HostFrame f;
            QPointF ref;
            f.ok = PlateView::frame(scene, host, f.info, f.a0, ref);
            frames.insert(host, f);
        }
        const HostFrame &hf = frames[host];
        if (!hf.ok)
            continue;
        const ExtrudeInfo &pe = hf.info;
        const QPointF a0 = hf.a0;
        SymbolInfo si = it.value();
        if (noSize)
            PlateView::stampFilletSize(pe, si.props);
        if (absolute) {
            si.props[QStringLiteral("FilletS")] = p.value(QStringLiteral("FilletS")).toDouble() - a0.x();
            si.props[QStringLiteral("FilletZ")] = p.value(QStringLiteral("FilletZ")).toDouble() - a0.y();
            si.props[QStringLiteral("FilletRel")] = true;
        }
        changed.insert(it.key(), si);
    }
    for (QMap<QString, SymbolInfo>::const_iterator it = changed.constBegin(); it != changed.constEnd(); ++it)
        reg->registerSymbol(it.key(), it.value());
    return int(changed.size());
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

// ─────────────────────────────────────────────────────────────────────────────
// 원호–직선 R (2026-12-05, 사용자 요청: 측면도에서 하우징 원호와 수직판 사이 R, 3D 에도 반영)
// ─────────────────────────────────────────────────────────────────────────────
bool EdgeFillet::fromLineAndArc(IAppContext *ctx, MyGraphicsScene *scene, const QString &viewId, CadItem *lineItem,
                                CadItem *roundItem, double r, QString &message, bool &ok, const QPointF *pickLine,
                                const QPointF *pickRound)
{
    ok = false;
    QString plate;
    PlateView::FaceView fv;
    PartPlacement::CacheScope cache(scene);
    // 판 뷰(측면도·평면도·보조 투상도·단면 평면)가 아니면 예전처럼 선을 자르는 FILLET
    if (!SectionView::planFaceView(scene, viewId, plate, fv) && !PlateView::viewById(scene, viewId, plate, fv))
        return false;
    if (r <= 1e-6) {
        message = QCoreApplication::translate("EdgeFillet", "판 투상도 모서리에는 R 값(0 보다 큰)을 먼저 입력하세요 (R).");
        return true;
    }
    // 직선 두 점, 원(호) 중심·반지름 (도면 좌표 — 레이어 뿌리 아래라 장면 변환 적용)
    const MyLine *ml = static_cast<const MyLine *>(lineItem->getEntityData());
    const QLineF line(lineItem->sceneTransform().map(QPointF(ml->start.x, ml->start.y)),
                      lineItem->sceneTransform().map(QPointF(ml->end.x, ml->end.y)));
    const MyEntity *re = roundItem->getEntityData();
    QPointF cc;
    double cr = 0.0;
    if (re->type() == EntityType::Circle) {
        const MyCircle *mc = static_cast<const MyCircle *>(re);
        cc = roundItem->sceneTransform().map(QPointF(mc->center.x, mc->center.y));
        cr = mc->radius;
    } else {
        const MyArc *ma = static_cast<const MyArc *>(re);
        cc = roundItem->sceneTransform().map(QPointF(ma->center.x, ma->center.y));
        cr = ma->radius;
    }
    PlateView::FreeFillet ff;
    QString why;
    if (!PlateView::lineArcFilletOf(scene, plate, fv, line, cc, cr, r, pickLine, pickRound, ff, &why)) {
        message = why;
        return true;
    }
    QString err;
    const QString uuid = applyFree(ctx, scene, ff, &err);
    if (uuid.isEmpty()) {
        message = err;
        return true;
    }
    ok = true;
    message = QCoreApplication::translate("EdgeFillet", "%1 — 원호와 직선 사이 안쪽(살 붙이기) R, 길이 %2 (3D 는 부품 3D 보기 [새로고침])")
                  .arg(scene->symbolRegistry()->symbolInfo(uuid).name)
                  .arg(QString::number(ff.w1 - ff.w0, 'g', 6));
    return true;
}

QString EdgeFillet::applyFree(IAppContext *ctx, MyGraphicsScene *scene, const PlateView::FreeFillet &ff, QString *error)
{
    if (!ctx || !scene || ff.ring.size() < 3)
        return QString();
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const QString name = QCoreApplication::translate("EdgeFillet", "%1 모서리 R%2").arg(reg->symbolInfo(ff.plate).name).arg(ff.r);
    QJsonArray rj;
    for (int i = 0; i < ff.ring.size(); ++i)
        rj.append(QJsonArray{ff.ring.at(i).x(), ff.ring.at(i).y()});
    QMap<QString, QVariant> props;
    props[QStringLiteral("Name")] = name;
    props[QStringLiteral("Host")] = ff.plate;
    props[QStringLiteral("ViewId")] = ff.viewId;
    props[QStringLiteral("ViewKind")] = ff.viewKind;
    props[QStringLiteral("PlateBoss")] = true;            // 판 돌기 경로 (투상도·3D·Blender)
    props[QStringLiteral("EdgeFillet")] = true;
    props[QStringLiteral("Cut")] = false;                 // 안쪽 모서리 = 살 붙이기
    props[QStringLiteral("Through")] = false;
    props[QStringLiteral("Merge")] = true;
    props[QStringLiteral("Offset")] = 0.0;
    props[QStringLiteral("Depth")] = 0.0;
    props[QStringLiteral("FilletR")] = ff.r;
    props[QStringLiteral("FilletS")] = ff.o.x();          // R 호 중심 (뷰 s, Z)
    props[QStringLiteral("FilletZ")] = ff.o.y();
    props[QStringLiteral("FilletDs")] = 0;
    props[QStringLiteral("FilletDz")] = 0;
    props[QStringLiteral("FilletW0")] = ff.w0;
    props[QStringLiteral("FilletW1")] = ff.w1;
    props[QStringLiteral("FilletAngle")] = ff.normalDeg;
    props[QStringLiteral("FilletFront")] = false;
    props[QStringLiteral("FilletFree")] = true;           // 원호–직선 R: 조각 고리를 그대로
    props[QStringLiteral("FilletRing")] = QString::fromUtf8(QJsonDocument(rj).toJson(QJsonDocument::Compact));
    props[QStringLiteral("FilletT1s")] = ff.t1.x();
    props[QStringLiteral("FilletT1z")] = ff.t1.y();
    props[QStringLiteral("FilletT2s")] = ff.t2.x();
    props[QStringLiteral("FilletT2z")] = ff.t2.y();
    props[QStringLiteral("FilletPs")] = ff.p.x();
    props[QStringLiteral("FilletPz")] = ff.p.y();
    props[QStringLiteral("FilletCs")] = ff.cc.x();
    props[QStringLiteral("FilletCz")] = ff.cc.y();
    props[QStringLiteral("FilletCr")] = ff.cr;
    QUndoStack *undo = ctx->undoStack();
    if (undo)
        undo->beginMacro(QCoreApplication::translate("EdgeFillet", "모서리 R"));
    const QPointF ref = ff.at;
    const QString uuid = MechPartTag::registerPart(scene, undo, nullptr, QStringLiteral("MechExtrude"), name, props,
                                                   ref, 0.0, &ref);
    if (!uuid.isEmpty()) {
        PartPlacement::CacheScope cache(scene);
        ProjectionView::regeneratePart(ctx, scene, ff.plate);
    }
    if (undo)
        undo->endMacro();
    if (uuid.isEmpty() && error)
        *error = QCoreApplication::translate("EdgeFillet", "모서리 R 기록을 만들지 못했습니다.");
    return uuid;
}
