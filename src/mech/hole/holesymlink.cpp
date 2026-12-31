#include "holesymlink.h"
#include "booltool.h"
#include "cadcommands.h"
#include "caditem.h"
#include "commanddock.h"
#include "extrudefeature.h"
#include "holedata.h"
#include "holeitem.h"
#include "iappcontext.h"
#include "lineitem.h"
#include "mygraphicsscene.h"
#include "partplacement.h"
#include "mechpartdata.h"
#include "partsymmetry.h"
#include "plateview.h"
#include "projectionview.h"
#include "scenesymbolregistry.h"

#include <QApplication>
#include <QByteArray>
#include <QCoreApplication>
#include <QCursor>
#include <QHash>
#include <QLineF>
#include <QMenu>
#include <QPair>
#include <QUndoCommand>
#include <QUndoStack>
#include <QUuid>
#include <cmath>

namespace {
bool g_forceOneSide = false;

// 같은 자리로 볼 거리 (mm)
const double kSame = 0.05;

// 구멍 중심 (장면 좌표)
QPointF scenePos(const HoleItem *h)
{
    return h->sceneTransform().map(h->holeData().position.toPointF());
}

// 구멍 중심 (구멍 자체 좌표 = 저장 좌표)
QPointF localPos(const HoleItem *h)
{
    return h->holeData().position.toPointF();
}

// 뒷면 구멍 표시 (HOLE_DATA_FAR_FACE)
bool isFar(const QGraphicsItem *h)
{
    return h && h->data(HOLE_DATA_FAR_FACE).toBool();
}

// 장면에서 점 q 가까이(kSame)에 같은 면(far = 뒷면 구멍인가)의 구멍이 있나. anyFace = 면을 가리지 않음 (관통 구멍)
//   뒷면 구멍은 늘 숨겨져 있어 영역 검색(items(rect))에 안 잡힐 수 있으므로 장면 전체 목록에서 찾음
bool holeNear(MyGraphicsScene *scene, const QPointF &q, const QList<HoleItem *> &extra, bool far = false,
              bool anyFace = true)
{
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        const HoleItem *h = dynamic_cast<const HoleItem *>(items.at(i));
        if (h && (anyFace || isFar(h) == far) && QLineF(scenePos(h), q).length() < kSame)
            return true;
    }
    for (int i = 0; i < extra.size(); ++i) {
        if ((anyFace || isFar(extra.at(i)) == far) && QLineF(scenePos(extra.at(i)), q).length() < kSame)
            return true;
    }
    return false;
}

// 변환 T 가 좌우를 뒤집는가 (반원 표시 Left/Right 를 바꿔야 함)
bool flipsX(const QTransform &t)
{
    return t.m11() < 0.0;
}

HoleRenderMode swappedMode(HoleRenderMode m)
{
    if (m == HoleRenderMode::Left)
        return HoleRenderMode::Right;
    if (m == HoleRenderMode::Right)
        return HoleRenderMode::Left;
    return m;
}

// 선의 두 끝을 변환 (선 자체 좌표 → 장면 → T → 선 자체 좌표)
void mapLine(LineItem *li, const QTransform &toScene, const QTransform &t)
{
    bool inv = false;
    const QTransform toLocal = toScene.inverted(&inv);
    if (!inv)
        return;
    const MyLine l = li->getLine();
    const QPointF a = toLocal.map(t.map(toScene.map(l.start.toPointF())));
    const QPointF b = toLocal.map(t.map(toScene.map(l.end.toPointF())));
    li->setProperty(QStringLiteral("StartX"), a.x());
    li->setProperty(QStringLiteral("StartY"), a.y());
    li->setProperty(QStringLiteral("EndX"), b.x());
    li->setProperty(QStringLiteral("EndY"), b.y());
}

// 구멍 짝 묶음 바꾸기 (짝 끊기 undo)
class HoleSymDataCommand : public QUndoCommand {
public:
    HoleSymDataCommand(HoleItem *hole, const QString &oldGroup, const QString &newGroup)
        : m_hole(hole), m_old(oldGroup), m_new(newGroup)
    {
        setText(QCoreApplication::translate("HoleSymLink", "대칭 짝 끊기"));
    }
    void redo() override
    {
        if (m_hole)
            m_hole->setData(HOLE_DATA_SYM_GROUP, m_new);
    }
    void undo() override
    {
        if (m_hole)
            m_hole->setData(HOLE_DATA_SYM_GROUP, m_old);
    }

private:
    HoleItem *m_hole;
    QString m_old, m_new;
};

// 측면도·평면도의 관통 구멍이 보는 방향과 수직인 대칭면에 닿기 전에 끝나나 (2026-12-08, 사용자 요청:
//   하우징 오른쪽 벽만 뚫고 가운데 빈 공간으로 나오는 관통 구멍 → 왼쪽 벽에도 대칭 구멍).
//   부품 전체를 관통해 대칭면을 지나면 앞뒤 거울이 자기 자신이라 짝이 필요 없음 (예전 동작).
//   sp = 구멍 중심 (장면 좌표). 판 뷰가 아니거나 구멍을 못 찾으면 false (예전처럼 짝 없음)
bool throughStopsBeforePlane(MyGraphicsScene *scene, const HoleItem *h, const QPointF &sp)
{
    QString plate;
    PlateView::FaceView fv;
    if (!scene || !h || !PlateView::viewAt(scene, sp, plate, fv))
        return false;
    const PartSymmetry::Planes pl = PartSymmetry::planesOf(scene, plate);
    // 보는 방향(법선 n)과 수직인 대칭면: 측면도(n = ±X) → 좌우 면 X, 평면도(n = ±Y) → 상하 면 Y
    int axis = -1;
    double c = 0.0;
    if (std::fabs(fv.n.x()) > 0.99 && pl.x) {
        axis = 0;
        c = pl.xc;
    } else if (std::fabs(fv.n.y()) > 0.99 && pl.y) {
        axis = 1;
        c = pl.yc;
    }
    if (axis < 0)
        return false;
    // 이 구멍 객체가 판에 낸 구멍 (입구·방향·재료 두께)
    const QList<PlateHole> holes = PlateView::holes(scene, plate);
    for (int i = 0; i < holes.size(); ++i) {
        const PlateHole &ph = holes.at(i);
        if (ph.item != h)
            continue;
        const double e = axis == 0 ? ph.entry.x() : ph.entry.y();
        const double d = axis == 0 ? ph.dir.x() : ph.dir.y();
        const double x = e + d * ph.thickness;          // 출구
        return (e - c) * (x - c) > 1e-6;                // 입구·출구가 대칭면 같은 쪽 = 면에 닿기 전에 끝남
    }
    return false;
}
} // namespace

bool HoleSymLink::oneSideNow()
{
    return g_forceOneSide || (QApplication::keyboardModifiers() & Qt::ShiftModifier);
}

void HoleSymLink::setForceOneSide(bool on)
{
    g_forceOneSide = on;
}

namespace {
// 판 뷰(측면도·평면도·보조 투상도) 안 구멍의 거울 변환들 — 자리 p 와 무관한 원본 목록 (같은 자리 빼기 전)
//   out/flips 는 같은 순서. 대칭이 꺼졌거나 판 틀을 못 구하면 빈 목록
void viewRawMirrors(MyGraphicsScene *scene, const QString &plate, const PlateView::FaceView &fv,
                    QList<QTransform> &out, QList<bool> &flips)
{
    out.clear();
    flips.clear();
    const PartSymmetry::Planes pl = PartSymmetry::planesOf(scene, plate);
    ExtrudeInfo pe;
    QPointF a0, ref;
    if (!pl.any() || !PlateView::frame(scene, plate, pe, a0, ref))
        return;
    const QList<PartSymmetry::ViewMirror> vms = PartSymmetry::viewMirrors(pl, a0, fv.n, fv.u);
    for (int i = 0; i < vms.size(); ++i) {
        // en < 0 = 보는 방향과 수직인 대칭면도 뒤집음 → 짝은 반대쪽(뒷)면에서 파고듦.
        //   이 경우 도면 자리가 같아도(자기 자리) 짝을 만든다 (2026-12-07: 측면도 탭 구멍의 좌우 대칭 짝이 빠졌음)
        out << PartSymmetry::viewTransform(vms.at(i), fv.center, fv.n, fv.u);
        flips << (vms.at(i).en < 0);
    }
}

// 정면도 부품 a 의 거울 변환들: 좌우·상하 대칭면 (앞뒤는 정면 구멍에 적용하지 않음)
void frontRawMirrors(MyGraphicsScene *scene, const QString &a, QList<QTransform> &out, QList<bool> &flips)
{
    out.clear();
    flips.clear();
    const PartSymmetry::Planes pl = PartSymmetry::planesOf(scene, a);
    if (pl.x)
        out << QTransform(-1, 0, 0, 1, 2.0 * pl.xc, 0);
    if (pl.y)
        out << QTransform(1, 0, 0, -1, 0, 2.0 * pl.yc);
    if (pl.x && pl.y)
        out << QTransform(-1, 0, 0, -1, 2.0 * pl.xc, 2.0 * pl.yc);
    for (int i = 0; i < out.size(); ++i)
        flips << false;                                 // 정면 구멍은 앞뒤 거울을 쓰지 않음
}

// 같은 자리·같은 면으로 가는 변환은 하나만 (대칭면 위 구멍의 같은 면 거울 = 자기 자신은 뺌)
void uniqMirrors(const QPointF &p, const QList<QTransform> &out, const QList<bool> &flips,
                 QList<QTransform> &uniq, QList<bool> &uniqFlips)
{
    uniq.clear();
    uniqFlips.clear();
    for (int i = 0; i < out.size(); ++i) {
        const QPointF q = out.at(i).map(p);
        const bool f = flips.at(i);
        if (!f && QLineF(q, p).length() < kSame)
            continue;
        bool dup = false;
        for (int j = 0; j < uniq.size() && !dup; ++j)
            dup = uniqFlips.at(j) == f && QLineF(uniq.at(j).map(p), q).length() < kSame;
        if (!dup) {
            uniq << out.at(i);
            uniqFlips << f;
        }
    }
}

// ─── 구멍 미리보기용 거울 캐시 (2026-12-08) ───────────────────────────────────
//   미리보기는 마우스가 움직일 때마다 거울 자리를 구하는데, 판 뷰 찾기(모든 판의 뷰 계산)가 매번 다시 돌아
//   Debug 에서 한 번에 약 0.2 초 → 미리보기가 툭툭 끊겼음. 도면이 그대로인 동안(undo 스택 상태가 같으면)
//   판 뷰 목록과 뷰·부품별 거울 변환을 기억해 두고, 마우스마다는 "어느 뷰 안인가 + 같은 자리 빼기"만 한다.
struct PreviewView {
    QString plate;                 // 뷰 주인 판 UUID
    PlateView::FaceView fv;        // 뷰 (poly = 차지하는 영역)
    bool computed = false;         // 거울 변환을 구했나 (처음 그 뷰에 들어갈 때 구함)
    QList<QTransform> raw;         // 같은 자리 빼기 전 거울 변환
    QList<bool> flips;
};

struct PreviewCache {
    MyGraphicsScene *scene = nullptr;
    const QUndoStack *stack = nullptr;
    int index = -1;                       // undo 스택 위치
    int count = -1;                       // undo 스택 명령 수
    const QUndoCommand *top = nullptr;    // 위치 바로 앞 명령 (undo 후 새 명령이 같은 위치에 올라온 경우 구분)
    bool viewsBuilt = false;
    QList<PreviewView> views;             // PlateView::viewAt 과 같은 순서 (판 UUID 순 → 뷰 순)
    QHash<QString, QPair<QList<QTransform>, QList<bool>>> front;   // 정면도 부품별 거울 변환
    // 정면도 부품 찾기(BoolMenu::frontPartAt) 는 판 모양·배치 모양에 점이 드는지로만 정해짐 →
    //   그 모양들을 한 번 만들어 두고, "점이 든 모양 조합" 마다 찾은 부품을 기억 (같은 조합이면 같은 답)
    bool frontBuilt = false;
    QList<QPainterPath> frontShapes;
    QHash<QByteArray, QString> frontPart;   // 모양 조합 → 부품 UUID (빈 문자열 = 부품 없음)
};

PreviewCache g_preview;

// 지금 도면 상태가 캐시와 같은가 — 아니면 캐시를 비우고 새 상태로 맞춤
void syncPreviewCache(MyGraphicsScene *scene, IAppContext *ctx)
{
    const QUndoStack *st = ctx ? ctx->undoStack() : nullptr;
    const int idx = st ? st->index() : -1;
    const int cnt = st ? st->count() : -1;
    const QUndoCommand *top = (st && idx > 0) ? st->command(idx - 1) : nullptr;
    if (g_preview.scene == scene && g_preview.stack == st && g_preview.index == idx && g_preview.count == cnt &&
        g_preview.top == top)
        return;
    g_preview = PreviewCache();
    g_preview.scene = scene;
    g_preview.stack = st;
    g_preview.index = idx;
    g_preview.count = cnt;
    g_preview.top = top;
}

// 판 뷰 목록 만들기 (PlateView::viewAt 이 도는 것과 같은 판·뷰를 한 번만)
void buildPreviewViews(MyGraphicsScene *scene)
{
    if (g_preview.viewsBuilt)
        return;
    g_preview.viewsBuilt = true;
    PartPlacement::CacheScope cache(scene);
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechExtrude") || !it.value().props.value(QStringLiteral("Standalone")).toBool())
            continue;
        const QList<PlateView::FaceView> fvs = PlateView::views(scene, it.key());
        for (int i = 0; i < fvs.size(); ++i) {
            PreviewView v;
            v.plate = it.key();
            v.fv = fvs.at(i);
            g_preview.views << v;
        }
    }
}
// 정면도 부품 찾기에 쓰이는 모양들 (BoolMenu::frontPartAt → anyPlateAt·PlateView::plateAt 과 같은 모양)
void buildFrontShapes(MyGraphicsScene *scene)
{
    if (g_preview.frontBuilt)
        return;
    g_preview.frontBuilt = true;
    PartPlacement::CacheScope cache(scene);
    const QMap<QString, SymbolInfo> &all = scene->symbolRegistry()->allSymbols();
    for (QMap<QString, SymbolInfo>::const_iterator it = all.constBegin(); it != all.constEnd(); ++it) {
        if (it.value().type != QLatin1String("MechExtrude") || !it.value().props.value(QStringLiteral("Standalone")).toBool())
            continue;
        // 판 모양 (안쪽 구멍 포함) — anyPlateAt
        ExtrudeInfo ei;
        if (ExtrudeFeature::resolve(scene, it.key(), ei))
            g_preview.frontShapes << ExtrudeFeature::ringsPath(ei.rings);
        // 바깥 고리만 — PlateView::plateAt(outerOnly)
        ExtrudeInfo fe;
        QPointF a0, ref;
        if (PlateView::frame(scene, it.key(), fe, a0, ref)) {
            QPainterPath outer;
            for (int r = 0; r < fe.rings.size(); ++r) {
                const QPolygonF &ring = fe.rings.at(r);
                double area2 = 0.0;                     // 부호 있는 넓이 ×2 (> 0 = 바깥 고리)
                for (int k = 0; k < ring.size(); ++k) {
                    const QPointF &u = ring.at(k);
                    const QPointF &v = ring.at((k + 1) % ring.size());
                    area2 += u.x() * v.y() - v.x() * u.y();
                }
                if (area2 > 0.0 && !ring.isEmpty()) {
                    QPolygonF closed = ring;
                    closed << ring.first();
                    outer.addPolygon(closed);
                }
            }
            outer.setFillRule(Qt::OddEvenFill);          // PlateView 의 ringsPath 와 같은 채움 규칙
            g_preview.frontShapes << outer;
        }
    }
    // 판에 합친 배치 자리 — anyPlateAt
    const QStringList pls = PartPlacement::placements(scene);
    for (int i = 0; i < pls.size(); ++i)
        g_preview.frontShapes << PartPlacement::placedShape(scene, pls.at(i));
}
} // namespace

QList<QTransform> HoleSymLink::mirrorsAt(MyGraphicsScene *scene, const QPointF &p, QString *owner, QList<bool> *farFlips)
{
    QList<QTransform> out;
    QList<bool> flips;                                  // out 과 같은 순서: 거울이 보는 방향(앞뒤)을 뒤집나
    if (farFlips)
        farFlips->clear();
    if (!scene)
        return out;
    PartPlacement::CacheScope cache(scene);
    // ① 판 측면도·평면도·보조 투상도 안: 뷰 좌표 (s, z) 를 켜진 면 조합마다 뒤집음 (앞뒤 포함)
    QString plate;
    PlateView::FaceView fv;
    if (PlateView::viewAt(scene, p, plate, fv)) {
        if (owner) {
            // 판 B 의 뷰면 묶음 A 로
            const QString into = scene->symbolRegistry()->symbolInfo(plate).props.value(QStringLiteral("BoolInto")).toString();
            *owner = (!into.isEmpty() && scene->symbolRegistry()->hasSymbol(into)) ? into : plate;
        }
        viewRawMirrors(scene, plate, fv, out, flips);
    } else {
        // ② 정면도 (판 공간 안)
        const QString a = BoolMenu::frontPartAt(scene, p);
        if (a.isEmpty())
            return out;
        if (owner)
            *owner = a;
        frontRawMirrors(scene, a, out, flips);
    }
    QList<QTransform> uniq;
    QList<bool> uniqFlips;
    uniqMirrors(p, out, flips, uniq, uniqFlips);
    if (farFlips)
        *farFlips = uniqFlips;
    return uniq;
}

int HoleSymLink::mirrorNew(IAppContext *ctx, MyGraphicsScene *scene, const QList<HoleItem *> &made, QRectF *syncArea)
{
    if (!ctx || !scene || made.isEmpty() || oneSideNow())
        return 0;
    QUndoStack *undo = ctx->undoStack();
    QList<HoleItem *> created;
    QRectF area;
    // ① 거울 변환·앞뒤 짝 판단을 먼저 모두 계산 (도면을 바꾸기 전, 계산 캐시 한 범위 안에서 —
    //   판 구멍 목록·뷰 찾기를 구멍마다 처음부터 다시 계산해 카운터보어 구멍 하나에 디버그 1.7 초쯤 걸렸음, 2026-12-08)
    QList<QList<QTransform>> allTs;
    QList<QList<bool>> allFlips;
    QList<bool> allStops;
    {
        PartPlacement::CacheScope cache(scene);
        for (int i = 0; i < made.size(); ++i) {
            HoleItem *h = made.at(i);
            QList<bool> flips;
            QList<QTransform> ts;
            bool stopsBefore = false;
            if (h && h->scene()) {
                const QPointF sp = scenePos(h);
                ts = mirrorsAt(scene, sp, nullptr, &flips);
                // 관통 구멍이라도 대칭면에 닿기 전에 끝나면(벽 하나만 뚫음) 앞뒤 거울 짝이 따로 필요 (2026-12-08)
                if (!ts.isEmpty() && h->holeData().throughHole)
                    for (int k = 0; k < flips.size() && !stopsBefore; ++k)
                        if (flips.at(k))
                            stopsBefore = throughStopsBeforePlane(scene, h, sp);
            }
            allTs << ts;
            allFlips << flips;
            allStops << stopsBefore;
        }
    }
    // ② 짝 구멍 만들기
    for (int i = 0; i < made.size(); ++i) {
        HoleItem *h = made.at(i);
        if (!h || !h->scene())
            continue;
        const QPointF sp = scenePos(h);
        const QList<bool> &flips = allFlips.at(i);
        const QList<QTransform> &ts = allTs.at(i);
        if (ts.isEmpty())
            continue;
        QString group = h->data(HOLE_DATA_SYM_GROUP).toString();
        const QTransform toScene = h->sceneTransform();
        bool inv = false;
        const QTransform toLocal = toScene.inverted(&inv);
        if (!inv)
            continue;
        const bool through = h->holeData().throughHole;
        const bool stopsBefore = allStops.at(i);
        for (int k = 0; k < ts.size(); ++k) {
            const QTransform &t = ts.at(k);
            const QPointF q = t.map(sp);
            // 짝이 파고드는 면: 앞뒤를 뒤집는 거울이면 원본과 반대 면 (2026-12-07)
            //   관통 구멍은 앞뒤 거울이 자기 자신(같은 구멍) — 면을 가리지 않고 같은 자리 구멍이 있으면 건너뜀
            //   단 대칭면 앞에서 끝나는 관통 구멍은 막힌 구멍처럼 반대 면에 짝 (stopsBefore)
            const bool sideFar = flips.at(k) && stopsBefore;   // 반대 면 짝을 만드는 관통 구멍
            const bool far = (!through || sideFar) && (isFar(h) != flips.at(k));
            if (through && !sideFar && QLineF(q, sp).length() < kSame)
                continue;
            // 거울 자리(같은 면)에 이미 구멍이 있음 (가운데 기준으로 퍼진 배열 등) — 만들지 않음
            if (holeNear(scene, q, created, far, through && !sideFar))
                continue;
            if (group.isEmpty()) {
                group = QUuid::createUuid().toString(QUuid::WithoutBraces);
                h->setData(HOLE_DATA_SYM_GROUP, group);
            }
            MyHole data = h->holeData();
            data.position = MyVector(toLocal.map(q));
            if (flipsX(t))
                data.renderMode = swappedMode(data.renderMode);   // 반원 표시는 거울에서 좌·우가 바뀜
            HoleItem *copy = new HoleItem(data);
            copy->setLayerName(h->layerName());
            copy->copyColorFrom(h); copy->setPen(h->pen());
            if (h->parentItem())
                copy->setParentItem(h->parentItem());
            const QString gid = QUuid::createUuid().toString();
            copy->setData(HOLE_DATA_GROUP_ID, gid);
            copy->setData(HOLE_DATA_SYM_GROUP, group);
            if (far)
                copy->setData(HOLE_DATA_FAR_FACE, true); // 뒷면에서 파고드는 짝 — 화면에서는 숨김 (applyConcealedHoles)
            if (undo)
                undo->push(new AddEntityCommand(scene, copy));
            else
                scene->addItem(copy);
            created << copy;
            const double rr = std::max(1.0, data.outerRadius());
            const QRectF r(q.x() - rr, q.y() - rr, 2.0 * rr, 2.0 * rr);
            area = area.isNull() ? r : area.united(r);
            // 뒷면 구멍은 앞면에서 보이지 않으므로 중심선을 만들지 않음 (같은 자리면 앞면 구멍 중심선과 겹침)
            if (far)
                continue;
            // 중심선도 거울로 복사 (구멍P 의 반경 방향 중심선도 그대로 뒤집힘)
            const QList<QGraphicsItem *> lines = centerLines(h);
            for (int m = 0; m < lines.size(); ++m) {
                LineItem *src = dynamic_cast<LineItem *>(lines.at(m));
                LineItem *cl = src ? dynamic_cast<LineItem *>(src->clone()) : nullptr;
                if (!cl)
                    continue;
                cl->setLayerName(src->layerName());
                cl->copyColorFrom(src); cl->setPen(src->pen());
                if (src->parentItem())
                    cl->setParentItem(src->parentItem());
                mapLine(cl, src->sceneTransform(), t);
                cl->setData(HOLE_DATA_GROUP_ID, gid);
                if (cl->scene() == scene)
                    scene->removeItem(cl);             // AddEntityCommand 가 넣음 (부모를 붙이면 장면에 들어감)
                if (undo)
                    undo->push(new AddEntityCommand(scene, cl));
                else if (!cl->scene())
                    scene->addItem(cl);
            }
        }
    }
    if (!created.isEmpty()) {
        if (syncArea) {
            // 부르는 쪽이 원래 구멍과 함께 한 번에 다시 그림 (같은 부품을 두 번 다시 그리던 것, 2026-12-08)
            *syncArea = syncArea->isNull() ? area : syncArea->united(area);
        } else {
            // 거울 자리 구멍도 3D·다른 투상도에 (놓은 자리와 겹치는 부품만 다시 그림)
            ProjectionView::syncHoleLinks(ctx, scene, area);
        }
        // 짝이 반쪽 보기의 숨는 쪽이면 화면에서 숨김 (2026-12-05)
        ProjectionView::pushApplyConcealed(undo, scene);
        if (ctx->commandDock())
            ctx->commandDock()->logMessage(QCoreApplication::translate("HoleSymLink",
                                                                       "대칭 구멍 %1개를 거울 자리에 함께 만들었습니다 "
                                                                       "(Shift = 이번만 한쪽)")
                                               .arg(created.size()),
                                           CommandDock::Info);
    }
    return created.size();
}

void HoleSymLink::finishCopies(IAppContext *ctx, MyGraphicsScene *scene,
                               const QList<QPair<QGraphicsItem *, QGraphicsItem *>> &pairs)
{
    if (!ctx || !scene)
        return;
    QList<HoleItem *> holes;
    QRectF area;
    QHash<QString, QString> groups;                     // 원본 구멍 묶음 → 복사본 묶음 (중심선)
    for (int i = 0; i < pairs.size(); ++i) {
        HoleItem *h = dynamic_cast<HoleItem *>(pairs.at(i).second);
        if (!h || !h->scene())
            continue;
        holes << h;
        const QString old = pairs.at(i).first ? pairs.at(i).first->data(HOLE_DATA_GROUP_ID).toString() : QString();
        if (!old.isEmpty()) {
            groups.insert(old, QUuid::createUuid().toString());
            h->setData(HOLE_DATA_GROUP_ID, groups.value(old));
        }
        const QPointF p = scenePos(h);
        const double r = std::max(1.0, h->holeData().outerRadius());
        const QRectF b(p.x() - r, p.y() - r, 2.0 * r, 2.0 * r);
        area = area.isNull() ? b : area.united(b);
    }
    if (holes.isEmpty())
        return;
    for (int i = 0; i < pairs.size(); ++i) {
        if (!pairs.at(i).first || !dynamic_cast<LineItem *>(pairs.at(i).second))
            continue;
        const QString old = pairs.at(i).first->data(HOLE_DATA_GROUP_ID).toString();
        if (groups.contains(old))
            pairs.at(i).second->setData(HOLE_DATA_GROUP_ID, groups.value(old));
    }
    // 양쪽 짝을 함께 복사했으면 복사본끼리 짝으로 (새 자리에서도 서로 거울 자리일 때만)
    if (holes.size() > 1 && !oneSideNow()) {
        PartPlacement::CacheScope cache(scene);
        for (int i = 0; i < holes.size(); ++i) {
            const QPointF p = scenePos(holes.at(i));
            const QList<QTransform> ts = mirrorsAt(scene, p);
            for (int k = 0; k < ts.size(); ++k) {
                const QPointF q = ts.at(k).map(p);
                if (QLineF(p, q).length() < kSame)
                    continue;
                for (int m = 0; m < holes.size(); ++m) {
                    if (m == i || QLineF(scenePos(holes.at(m)), q).length() >= kSame ||
                        !holes.at(m)->data(HOLE_DATA_SYM_GROUP).toString().isEmpty() ||
                        std::fabs(holes.at(m)->holeData().diameter - holes.at(i)->holeData().diameter) > 1e-6)
                        continue;
                    QString g = holes.at(i)->data(HOLE_DATA_SYM_GROUP).toString();
                    if (g.isEmpty()) {
                        g = QUuid::createUuid().toString(QUuid::WithoutBraces);
                        holes.at(i)->setData(HOLE_DATA_SYM_GROUP, g);
                    }
                    holes.at(m)->setData(HOLE_DATA_SYM_GROUP, g);
                }
            }
        }
    }
    QRectF mirrored;
    mirrorNew(ctx, scene, holes, &mirrored);
    if (!mirrored.isNull())
        area = area.united(mirrored);
    ProjectionView::syncHoleLinks(ctx, scene, area);
}

QList<QPair<QGraphicsItem *, QGraphicsItem *>> HoleSymLink::pastedHolesIn(MyGraphicsScene *scene,
                                                                          const QSet<QGraphicsItem *> &moved)
{
    QList<QPair<QGraphicsItem *, QGraphicsItem *>> out;
    if (!scene)
        return out;
    QList<HoleItem *> pasted;
    for (QSet<QGraphicsItem *>::const_iterator m = moved.constBegin(); m != moved.constEnd(); ++m) {
        HoleItem *h = dynamic_cast<HoleItem *>(*m);
        if (h && h->data(MECH_PASTE_EXTRUDE).toString() == QLatin1String("hole"))
            pasted << h;
    }
    if (pasted.isEmpty())
        return out;
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < pasted.size(); ++i)
        for (int k = 0; k < items.size(); ++k) {
            const HoleItem *o = dynamic_cast<const HoleItem *>(items.at(k));
            if (!o || o == pasted.at(i) || moved.contains(items.at(k)) ||
                QLineF(scenePos(o), scenePos(pasted.at(i))).length() >= kSame)
                continue;
            out << qMakePair(static_cast<QGraphicsItem *>(nullptr), static_cast<QGraphicsItem *>(pasted.at(i)));
            break;
        }
    return out;
}

QPainterPath HoleSymLink::withMirrors(MyGraphicsScene *scene, const QPainterPath &ghost, const QPointF &pos,
                                      IAppContext *ctx)
{
    if (!scene || oneSideNow())
        return ghost;
    QList<QTransform> ts;
    if (!ctx || !ctx->undoStack()) {
        ts = mirrorsAt(scene, pos);                     // 도면 상태를 알 수 없으면 매번 계산
    } else {
        // 도면이 그대로면 기억한 판 뷰·거울 변환을 씀 (마우스 이동마다 다시 계산하지 않음)
        syncPreviewCache(scene, ctx);
        buildPreviewViews(scene);
        const QList<QTransform> *raw = nullptr;
        const QList<bool> *flips = nullptr;
        for (int i = 0; i < g_preview.views.size() && !raw; ++i) {
            PreviewView &v = g_preview.views[i];
            if (!v.fv.poly.containsPoint(pos, Qt::OddEvenFill))
                continue;
            if (!v.computed) {
                PartPlacement::CacheScope cache(scene);
                viewRawMirrors(scene, v.plate, v.fv, v.raw, v.flips);
                v.computed = true;
            }
            raw = &v.raw;
            flips = &v.flips;
        }
        if (!raw) {
            // 정면도: 부품 찾기는 가벼움 — 부품별 거울 변환만 기억
            buildFrontShapes(scene);
            QByteArray sig(g_preview.frontShapes.size(), '0');
            bool inAny = false;
            for (int i = 0; i < g_preview.frontShapes.size(); ++i)
                if (g_preview.frontShapes.at(i).contains(pos)) {
                    sig[i] = '1';
                    inAny = true;
                }
            if (!inAny)
                return ghost;                           // 어느 판·배치 모양에도 들지 않음 = 부품 없음
            QString a;
            {
                PartPlacement::CacheScope cache(scene);
                QHash<QByteArray, QString>::const_iterator hit = g_preview.frontPart.constFind(sig);
                if (hit != g_preview.frontPart.constEnd()) {
                    a = hit.value();
                } else {
                    a = BoolMenu::frontPartAt(scene, pos);
                    g_preview.frontPart.insert(sig, a);
                }
                if (!a.isEmpty() && !g_preview.front.contains(a)) {
                    QPair<QList<QTransform>, QList<bool>> m;
                    frontRawMirrors(scene, a, m.first, m.second);
                    g_preview.front.insert(a, m);
                }
            }
            if (a.isEmpty())
                return ghost;
            raw = &g_preview.front[a].first;
            flips = &g_preview.front[a].second;
        }
        QList<bool> uf;
        uniqMirrors(pos, *raw, *flips, ts, uf);
    }
    QPainterPath out = ghost;
    for (int i = 0; i < ts.size(); ++i)
        out.addPath(ts.at(i).map(ghost));
    return out;
}

QList<HoleItem *> HoleSymLink::partners(const HoleItem *hole)
{
    QList<HoleItem *> out;
    if (!hole || !hole->scene())
        return out;
    const QString group = hole->data(HOLE_DATA_SYM_GROUP).toString();
    if (group.isEmpty())
        return out;
    const QList<QGraphicsItem *> items = hole->scene()->items();
    for (int i = 0; i < items.size(); ++i) {
        HoleItem *h = dynamic_cast<HoleItem *>(items.at(i));
        if (h && h != hole && h->data(HOLE_DATA_SYM_GROUP).toString() == group)
            out << h;
    }
    return out;
}

QTransform HoleSymLink::relation(const QPointF &a, const QPointF &b)
{
    const double tol = 1e-3;
    // 같은 자리 = 앞뒤 거울 짝 (측면도·평면도의 뒷면 구멍, 2026-12-07) — 같은 방향·같은 양으로 따라감
    if (std::fabs(a.x() - b.x()) < tol && std::fabs(a.y() - b.y()) < tol)
        return QTransform();
    if (std::fabs(a.y() - b.y()) < tol)
        return QTransform(-1, 0, 0, 1, a.x() + b.x(), 0);                 // 좌우 거울
    if (std::fabs(a.x() - b.x()) < tol)
        return QTransform(1, 0, 0, -1, 0, a.y() + b.y());                 // 상하 거울
    return QTransform(-1, 0, 0, -1, a.x() + b.x(), a.y() + b.y());        // 점대칭
}

QList<QGraphicsItem *> HoleSymLink::centerLines(const HoleItem *hole)
{
    QList<QGraphicsItem *> out;
    if (!hole || !hole->scene())
        return out;
    const QString gid = hole->data(HOLE_DATA_GROUP_ID).toString();
    if (gid.isEmpty())
        return out;
    const QList<QGraphicsItem *> items = hole->scene()->items();
    for (int i = 0; i < items.size(); ++i) {
        if (items.at(i) != hole && dynamic_cast<LineItem *>(items.at(i)) &&
            items.at(i)->data(HOLE_DATA_GROUP_ID).toString() == gid)
            out << items.at(i);
    }
    return out;
}

void HoleSymLink::afterPropertyChange(CadItem *item, const QString &key, const QPointF &oldPos)
{
    HoleItem *src = dynamic_cast<HoleItem *>(item);
    if (!src)
        return;
    const QList<HoleItem *> mates = partners(src);
    if (mates.isEmpty())
        return;
    const QVariant value = src->getProperties().value(key);
    const bool position = key == QLatin1String("CenterX") || key == QLatin1String("CenterY");
    for (int i = 0; i < mates.size(); ++i) {
        HoleItem *p = mates.at(i);
        const QPointF before = localPos(p);
        const QTransform rel = relation(oldPos, before);     // 바꾸기 전 위치로 짝 관계 판별
        if (position) {
            const QPointF now = rel.map(localPos(src));
            p->setProperty(QStringLiteral("CenterX"), now.x());
            p->setProperty(QStringLiteral("CenterY"), now.y());
        } else if (key == QLatin1String("RenderMode") && flipsX(rel)) {
            const QString s = value.toString();
            p->setProperty(key, s == QLatin1String("Left") ? QStringLiteral("Right")
                                : s == QLatin1String("Right") ? QStringLiteral("Left") : s);
        } else if (key == QLatin1String("Layer")) {
            p->setLayerName(value.toString());
            p->copyColorFrom(src); p->setPen(src->pen());
        } else {
            p->setProperty(key, value);
        }
        // 짝 중심선: 위치는 같은 만큼 옮기고, 길이는 새 바깥 반지름에 맞춤 (HoleSync::syncCenterLines 와 같은 규칙)
        const double radius = p->holeData().outerRadius();
        const double half = radius + std::max(2.0, radius * 0.1);
        const QList<QGraphicsItem *> lines = centerLines(p);
        for (int m = 0; m < lines.size(); ++m) {
            LineItem *li = dynamic_cast<LineItem *>(lines.at(m));
            if (!li)
                continue;
            const MyLine l = li->getLine();
            MyVector dir = (l.end - l.start).normalized();
            if (dir.magnitude() < 0.5)
                continue;
            const MyVector c = p->holeData().position;
            const MyVector s = c - dir * half, e = c + dir * half;
            li->setProperty(QStringLiteral("StartX"), s.x);
            li->setProperty(QStringLiteral("StartY"), s.y);
            li->setProperty(QStringLiteral("EndX"), e.x);
            li->setProperty(QStringLiteral("EndY"), e.y);
        }
    }
}

void HoleSymLink::followMove(IAppContext *ctx, MyGraphicsScene *scene, const QSet<QGraphicsItem *> &moved,
                             const QPointF &delta)
{
    if (!scene)
        return;
    QUndoStack *undo = ctx ? ctx->undoStack() : nullptr;
    QSet<HoleItem *> done;
    QRectF area;                                        // 짝이 옮겨 간 앞·뒤 자리 (그 부품만 다시 그림)
    for (QSet<QGraphicsItem *>::const_iterator it = moved.constBegin(); it != moved.constEnd(); ++it) {
        HoleItem *h = dynamic_cast<HoleItem *>(*it);
        if (!h)
            continue;
        const QList<HoleItem *> mates = partners(h);
        const QPointF now = localPos(h), was = now - delta;
        for (int i = 0; i < mates.size(); ++i) {
            HoleItem *p = mates.at(i);
            if (moved.contains(p) || done.contains(p))
                continue;                               // 함께 옮긴 짝(부품째 옮김)·이미 따라간 짝
            done.insert(p);
            const QPointF target = relation(was, localPos(p)).map(now);
            const MyVector d(target - localPos(p));
            {
                const double rr = std::max(1.0, p->holeData().outerRadius());
                const QPointF a = scenePos(p), b = a + d.toPointF();
                const QRectF r = QRectF(a, b).normalized().adjusted(-rr, -rr, rr, rr);
                area = area.isNull() ? r : area.united(r);
            }
            if (undo)
                undo->push(new MoveEntityCommand(p, d));
            else
                p->move(d);
            // 짝 중심선도 (함께 옮긴 것이 아니면)
            const QList<QGraphicsItem *> lines = centerLines(p);
            for (int m = 0; m < lines.size(); ++m) {
                CadItem *li = dynamic_cast<CadItem *>(lines.at(m));
                if (!li || moved.contains(li))
                    continue;
                if (undo)
                    undo->push(new MoveEntityCommand(li, d));
                else
                    li->move(d);
            }
        }
    }
    if (!done.isEmpty() && ctx)
        ProjectionView::syncHoleLinks(ctx, scene, area);
}

QStringList HoleSymLink::groupsOf(const QList<QGraphicsItem *> &items)
{
    QStringList out;
    for (int i = 0; i < items.size(); ++i) {
        const HoleItem *h = dynamic_cast<const HoleItem *>(items.at(i));
        const QString g = h ? h->data(HOLE_DATA_SYM_GROUP).toString() : QString();
        if (!g.isEmpty() && !out.contains(g))
            out << g;
    }
    return out;
}

int HoleSymLink::eraseGroups(IAppContext *ctx, MyGraphicsScene *scene, const QStringList &groups)
{
    if (!scene || groups.isEmpty())
        return 0;
    QUndoStack *undo = ctx ? ctx->undoStack() : nullptr;
    QList<HoleItem *> doomed;
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        HoleItem *h = dynamic_cast<HoleItem *>(items.at(i));
        if (h && groups.contains(h->data(HOLE_DATA_SYM_GROUP).toString()))
            doomed << h;
    }
    for (int i = 0; i < doomed.size(); ++i) {
        const QList<QGraphicsItem *> lines = centerLines(doomed.at(i));
        for (int m = 0; m < lines.size(); ++m) {
            if (undo)
                undo->push(new RemoveEntityCommand(scene, lines.at(m)));
            else
                scene->removeItem(lines.at(m));
        }
        if (undo)
            undo->push(new RemoveEntityCommand(scene, doomed.at(i)));
        else
            scene->removeItem(doomed.at(i));
    }
    return doomed.size();
}

QList<HoleItem *> HoleSymLink::unpaired(MyGraphicsScene *scene, const QString &plate)
{
    QList<HoleItem *> out;
    if (!scene || !PartSymmetry::planesOf(scene, plate).any())
        return out;
    const QString into = scene->symbolRegistry()->symbolInfo(plate).props.value(QStringLiteral("BoolInto")).toString();
    const QString a = (!into.isEmpty() && scene->symbolRegistry()->hasSymbol(into)) ? into : plate;
    PartPlacement::CacheScope cache(scene);
    // 장면의 구멍R·구멍P 중 이 부품(정면·측면·평면)에 놓였고 거울 자리가 빈 것
    const QList<QGraphicsItem *> items = scene->items();
    for (int i = 0; i < items.size(); ++i) {
        HoleItem *h = dynamic_cast<HoleItem *>(items.at(i));
        if (!h || !h->isVisible())
            continue;
        const QPointF sp = scenePos(h);
        QString owner;
        QList<bool> flips;
        const QList<QTransform> ts = mirrorsAt(scene, sp, &owner, &flips);
        if (owner != a)
            continue;
        const bool through = h->holeData().throughHole;
        // 대칭면 앞에서 끝나는 관통 구멍은 반대 면 짝이 필요 (mirrorNew 와 같은 판정, 2026-12-08)
        const bool stopsBefore = through && flips.contains(true) && throughStopsBeforePlane(scene, h, sp);
        for (int k = 0; k < ts.size(); ++k) {
            const QPointF q = ts.at(k).map(sp);
            const bool sideFar = flips.at(k) && stopsBefore;
            if (through && !sideFar && QLineF(q, sp).length() < kSame)
                continue;                               // 관통 구멍의 앞뒤 거울 = 자기 자신
            // 같은 면의 구멍만 짝으로 셈 (뒷면 거울 짝은 같은 자리의 뒷면 구멍, 2026-12-07)
            const bool far = (!through || sideFar) && (isFar(h) != flips.at(k));
            if (!holeNear(scene, q, QList<HoleItem *>(), far, through && !sideFar)) {
                out << h;
                break;
            }
        }
    }
    return out;
}

bool HoleSymLink::execContextMenu(IAppContext *ctx, MyGraphicsScene *scene, const QPointF &pos)
{
    if (!scene)
        return false;
    // 오른쪽 클릭 자리의 짝 있는 구멍 (구멍 원 둘레 가까이)
    HoleItem *hole = nullptr;
    const QList<QGraphicsItem *> items = scene->items(QRectF(pos.x() - 2.0, pos.y() - 2.0, 4.0, 4.0));
    for (int i = 0; i < items.size() && !hole; ++i) {
        HoleItem *h = dynamic_cast<HoleItem *>(items.at(i));
        // 화면에 보이는 구멍만 (뒷면 구멍은 같은 자리 앞면 구멍과 겹쳐 늘 숨김 — 앞면 구멍으로 다룸)
        if (h && h->isVisible() && !isFar(h) && !partners(h).isEmpty() &&
            QLineF(scenePos(h), pos).length() <= h->holeData().outerRadius() + 2.0)
            hole = h;
    }
    if (!hole)
        return false;
    const QList<HoleItem *> mates = partners(hole);
    // 개수는 화면에 보이는 앞면 구멍 기준, 뒷면 구멍 수는 따로 (2026-12-07 — 예전엔 숨은 뒷면 짝까지 세어 헷갈렸음)
    int front = 1, back = 0;
    for (int i = 0; i < mates.size(); ++i) {
        if (isFar(mates.at(i)))
            ++back;
        else
            ++front;
    }
    QMenu menu;
    menu.addSection(back > 0 ? QCoreApplication::translate("HoleSymLink", "대칭 짝 구멍 (%1개, 뒷면 %2개)").arg(front).arg(back)
                             : QCoreApplication::translate("HoleSymLink", "대칭 짝 구멍 (%1개)").arg(front));
    QAction *sel = menu.addAction(QCoreApplication::translate("HoleSymLink", "짝 구멍 선택"));
    QAction *cut = menu.addAction(QCoreApplication::translate("HoleSymLink", "대칭 짝 끊기"));
    QAction *chosen = menu.exec(QCursor::pos());
    if (chosen == sel) {
        // 보이는 짝만 선택 (숨긴 뒷면 구멍은 옮기기·지우기 때 짝으로 따라감)
        hole->setSelected(true);
        for (int i = 0; i < mates.size(); ++i)
            if (mates.at(i)->isVisible())
                mates.at(i)->setSelected(true);
    } else if (chosen == cut) {
        unlink(ctx, hole);
        if (ctx)
            ctx->showStatusText(QCoreApplication::translate("HoleSymLink", "이 구멍의 대칭 짝을 끊었습니다."));
    }
    return true;
}

void HoleSymLink::unlink(IAppContext *ctx, HoleItem *hole)
{
    if (!hole)
        return;
    const QString old = hole->data(HOLE_DATA_SYM_GROUP).toString();
    if (old.isEmpty())
        return;
    QUndoStack *undo = ctx ? ctx->undoStack() : nullptr;
    // 같은 자리의 반대 면 짝(앞면 ↔ 뒷면 구멍)은 이 구멍과 함께 묶음에서 빼고, 둘만 새 묶음으로 남김 (2026-12-07)
    //   뒷면 구멍은 화면에 없어 따로 끊을 수 없음 — 남겨 두면 다른 짝을 따라 거울로 움직여 엉뚱한 자리에 뚫렸음
    const QList<HoleItem *> all = partners(hole);
    QList<HoleItem *> twins, rest;
    const QPointF here = scenePos(hole);
    for (int i = 0; i < all.size(); ++i) {
        if (isFar(all.at(i)) != isFar(hole) && QLineF(scenePos(all.at(i)), here).length() < kSame)
            twins << all.at(i);
        else
            rest << all.at(i);
    }
    if (rest.isEmpty() && !twins.isEmpty()) {
        // 짝이 뒷면 구멍뿐 (대칭면 위 구멍 등) — 끊기 = 이 면에만 구멍: 숨은 뒷면 구멍을 지움
        //   (남겨 두면 화면에서 고를 수 없는 구멍만 남음)
        if (undo)
            undo->beginMacro(QCoreApplication::translate("HoleSymLink", "대칭 짝 끊기"));
        if (undo)
            undo->push(new HoleSymDataCommand(hole, old, QString()));
        else
            hole->setData(HOLE_DATA_SYM_GROUP, QString());
        MyGraphicsScene *scene = dynamic_cast<MyGraphicsScene *>(hole->scene());
        for (int i = 0; i < twins.size(); ++i) {
            if (undo && scene)
                undo->push(new RemoveEntityCommand(scene, twins.at(i)));
            else if (scene)
                scene->removeItem(twins.at(i));
        }
        if (ctx && scene) {
            const double rr = std::max(1.0, hole->holeData().outerRadius());
            ProjectionView::syncHoleLinks(ctx, scene, QRectF(here.x() - rr, here.y() - rr, 2.0 * rr, 2.0 * rr));
        }
        if (undo)
            undo->endMacro();
        return;
    }
    const QString fresh = twins.isEmpty() ? QString() : QUuid::createUuid().toString(QUuid::WithoutBraces);
    if (undo)
        undo->beginMacro(QCoreApplication::translate("HoleSymLink", "대칭 짝 끊기"));
    if (undo)
        undo->push(new HoleSymDataCommand(hole, old, fresh));
    else
        hole->setData(HOLE_DATA_SYM_GROUP, fresh);
    for (int i = 0; i < twins.size(); ++i) {
        if (undo)
            undo->push(new HoleSymDataCommand(twins.at(i), old, fresh));
        else
            twins.at(i)->setData(HOLE_DATA_SYM_GROUP, fresh);
    }
    // 남은 쪽이 하나뿐이면 그것도 묶음에서 뺌 (혼자 남은 묶음 표시가 남지 않게)
    if (rest.size() == 1) {
        if (undo)
            undo->push(new HoleSymDataCommand(rest.first(), old, QString()));
        else
            rest.first()->setData(HOLE_DATA_SYM_GROUP, QString());
    }
    if (undo)
        undo->endMacro();
}
