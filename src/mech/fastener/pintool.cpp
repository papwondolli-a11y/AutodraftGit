#include "pintool.h"
#include "arcitem.h"
#include "projectionview.h"
#include "boltgeometry.h"
#include "entityfactory.h"
#include "iappcontext.h"
#include "layerselectbox.h"
#include "mygraphicsscene.h"
#include "textitem.h"
#include "tooldefaults.h"

#include <QFontMetricsF>
#include <QGraphicsItem>
#include <QtMath>

#include <algorithm>
#include <cmath>

namespace {
const double kSideGap   = 7.0;        // 본 그림과 끝면도 사이 간격 (키·너트·와셔와 같음)
const double kCenterExt = 1.5;        // 중심선이 외형 밖으로 나오는 길이 (볼트·키와 같음)
const double kDimGap    = 8.0;        // 외형에서 치수선까지 (mm, 축척 1 기준)
const int    kPinDimDataKey = 20270102;   // 배치한 치수에 붙이는 표시 → 치수 레이어로 보낸다

// 실제로 그릴 양 끝의 크기 (길이 방향). 2점 지정으로 규격보다 짧게 그으면 같은 비율로 줄여 겹치지 않게 한다
struct PinEnds {
    double baseChamfer = 0;   // 기준점 쪽 모따기 길이 (평행 핀)
    double baseRound = 0;     // 기준점 쪽 둥글기 (맞춤 핀)
    double tipChamfer = 0;    // 진행 방향 쪽 모따기 길이
    double slope = 0;         // 모따기 1 mm 마다 반지름이 줄어드는 양 (tan 15°)
};

PinEnds endsOf(PinType type, const PinSize &size, double length) {
    PinEnds e;
    e.tipChamfer = size.c;
    if (type == PinType::Dowel) e.baseRound = size.r1();
    else                        e.baseChamfer = size.c;
    e.slope = size.c > 0.0 ? size.chamferDrop() / size.c : 0.0;

    const double used = e.baseChamfer + e.baseRound + e.tipChamfer;
    const double room = 0.9 * length;
    if (used > room && used > 0.0) {
        const double k = std::max(0.0, room) / used;
        e.baseChamfer *= k;
        e.baseRound *= k;
        e.tipChamfer *= k;
    }
    return e;
}

// 그릴 때 쓰는 테이퍼 핀 양 끝의 볼록한 부분 길이 (짧게 그으면 줄인다)
double crownOf(const PinSize &size, double length) {
    return std::min(size.a, 0.45 * length);
}

bool isThreadPin(PinType type) {
    return type == PinType::TaperInner || type == PinType::TaperOuter;
}

// 1:50 으로 굵어지는 핀 (나사가 없는 것과 있는 것)
bool isTaperPin(PinType type) {
    return type == PinType::Taper || isThreadPin(type);
}

// 테이퍼 핀 굵은 쪽 모서리의 반지름. 가는 쪽 모서리의 지름이 호칭 지름이다
double thickRadius(PinType type, const PinSize &size, double length) {
    if (isThreadPin(type)) return threadPinShape(type, size, length).thickD / 2.0;
    return (size.d + (length - 2.0 * crownOf(size, length)) * kPinTaper) / 2.0;
}

// 지름 치수를 진행 방향 쪽(테이퍼 핀의 가는 끝, 분할 핀의 다리 끝)에 둘 때 끝면도를 더 미는 거리 (치수선과 글자 자리)
double endViewShift(PinType type, bool dimensions, double scale) {
    return ((isTaperPin(type) || type == PinType::Split) && dimensions) ? (kDimGap + 1.0) * scale : 0.0;
}

// 반원보다 큰 원호 — start 에서 end 까지 반시계. 공용 BoltArcSpec 은 짧은 쪽만 그리므로 따로 둔다
struct PinRing {
    QPointF center, start, end;
};

// 로컬 좌표계의 핀 형상 전체
struct PinShape {
    QList<PinRing>        rings;      // 스프링 핀 끝면도의 갈라진 고리, 분할 핀의 고리
    QList<BoltSegment>    segments;
    QList<BoltArcSpec>    arcs;
    QList<BoltCircleSpec> circles;
};

void addLine(PinShape &s, double u1, double v1, double u2, double v2,
             BoltLineKind kind = BoltLineKind::Object) {
    s.segments.append({ QPointF(u1, v1), QPointF(u2, v2), kind });
}

// 본 그림 너머의 끝면도: 바깥 원 outer, 끝면 모서리 원 inner. shift = 더 미는 거리
void addEndView(PinShape &s, double length, double outer, double inner, double shift, bool centerLine) {
    const double cv = length + kSideGap + shift + outer;
    s.circles.append({ QPointF(0.0, cv), outer, BoltLineKind::Object });
    if (inner < outer) s.circles.append({ QPointF(0.0, cv), inner, BoltLineKind::Object });
    if (!centerLine) return;
    const double reach = outer + kCenterExt;
    addLine(s, -reach, cv, reach, cv, BoltLineKind::Centerline);
    addLine(s, 0.0, cv - reach, 0.0, cv + reach, BoltLineKind::Centerline);
}

// 스프링 핀: 홈이 보는 사람 쪽을 향하게 그린다 → 본 그림에는 홈의 두 변, 끝면도에는 본 그림 쪽으로 열린 고리
PinShape buildSpringShape(const PinSize &size, bool inserted, double length, bool centerLine, bool endView) {
    PinShape s;
    const double a = crownOf(size, length);
    if (size.d <= 0.0 || size.s <= 0.0 || length <= 0.0) return s;
    const SpringPinShape p = springPinShape(size, inserted);
    const double r = p.outerD / 2.0, endR = p.endD / 2.0, g = p.slot / 2.0;
    const double v1 = length - a;

    addLine(s, -endR, 0.0, endR, 0.0);
    addLine(s, -endR, length, endR, length);
    for (int side = -1; side <= 1; side += 2) {
        addLine(s, side * endR, 0.0, side * r, a);
        addLine(s, side * r, a, side * r, v1);
        addLine(s, side * r, v1, side * endR, length);
        addLine(s, side * g, 0.0, side * g, length);         // 홈의 변
        addLine(s, side * g, a, side * r, a);                // 모따기 모서리는 홈에서 끊긴다
        addLine(s, side * g, v1, side * r, v1);
    }
    if (centerLine)
        addLine(s, 0.0, -kCenterExt, 0.0, length + kCenterExt, BoltLineKind::Centerline);
    if (!endView) return s;

    const double cv = length + kSideGap + r;
    const double radii[3] = { r, endR, p.innerD / 2.0 };
    for (int i = 0; i < 3; ++i) {
        const double down = std::sqrt(radii[i] * radii[i] - g * g);
        s.rings.append({ QPointF(0.0, cv), QPointF(g, cv - down), QPointF(-g, cv - down) });
    }
    const double outer = std::sqrt(r * r - g * g), inner = std::sqrt(radii[2] * radii[2] - g * g);
    addLine(s, g, cv - outer, g, cv - inner);                // 홈의 벽
    addLine(s, -g, cv - outer, -g, cv - inner);
    if (centerLine) {
        const double reach = r + kCenterExt;
        addLine(s, -reach, cv, reach, cv, BoltLineKind::Centerline);
        addLine(s, 0.0, cv - reach, 0.0, cv + reach, BoltLineKind::Centerline);
    }
    return s;
}

// 분할 핀: 기준점 = 고리 바로 아래(길이를 재기 시작하는 곳). 고리는 기준점 뒤쪽에 있다.
//   짧은 다리를 길이 치수가 놓이는 아래쪽(진행 방향의 오른쪽)에 둔다
PinShape buildSplitShape(const PinSize &size, double length, bool centerLine, bool endView, double shift) {
    PinShape s;
    if (size.b <= 0.0 || length <= 0.0) return s;
    const SplitPinShape p = splitPinShape(size);
    const double r = p.legD / 2.0, hole = p.holeD / 2.0, eye = p.eyeD / 2.0;
    const double tip = length + p.tail;

    // 고리: 바깥 원과 구멍. 둘 다 접선으로 다리에 이어진다 (구멍은 물방울 모양)
    const double radii[2] = { eye, hole };
    const double sides[2] = { r, 0.0 };
    for (int i = 0; i < 2; ++i) {
        const double t = splitPinNeckAngle(p.eyeAt, sides[i], radii[i]);
        const double u = radii[i] * std::sin(t), v = -p.eyeAt + radii[i] * std::cos(t);
        s.rings.append({ QPointF(0.0, -p.eyeAt), QPointF(-u, v), QPointF(u, v) });
        addLine(s, -u, v, -sides[i], 0.0);
        addLine(s, u, v, sides[i], 0.0);
    }

    addLine(s, 0.0, 0.0, 0.0, tip);                      // 두 다리 사이의 선. 끝은 긴 다리의 안쪽 모서리이다
    addLine(s, r, 0.0, r, length);                       // 짧은 다리
    addLine(s, r, length, 0.0, length);
    addLine(s, -r, 0.0, -r, tip - p.cut);                // 긴 다리: 끝을 비스듬히 자른다
    addLine(s, -r, tip - p.cut, 0.0, tip);
    if (centerLine) {
        // 다리의 중심은 두 다리 사이의 선과 겹치므로 고리에만 넣는다
        addLine(s, 0.0, -size.b - kCenterExt, 0.0, 0.0, BoltLineKind::Centerline);
        addLine(s, -eye - kCenterExt, -p.eyeAt, eye + kCenterExt, -p.eyeAt, BoltLineKind::Centerline);
    }
    if (!endView) return s;

    // 다리 끝에서 본 그림: 두 다리를 합친 원과 그 뒤로 보이는 고리 (폭 = 고리 폭, 두께 = 철사 너비)
    const double cv = tip + kSideGap + shift + r;
    s.circles.append({ QPointF(0.0, cv), r, BoltLineKind::Object });
    addLine(s, 0.0, cv - r, 0.0, cv + r);
    addLine(s, -hole, cv - r, hole, cv - r);
    addLine(s, -hole, cv + r, hole, cv + r);
    s.rings.append({ QPointF(hole, cv), QPointF(hole, cv - r), QPointF(hole, cv + r) });
    s.rings.append({ QPointF(-hole, cv), QPointF(-hole, cv + r), QPointF(-hole, cv - r) });
    if (centerLine)
        addLine(s, -eye - kCenterExt, cv, eye + kCenterExt, cv, BoltLineKind::Centerline);
    return s;
}

// 테이퍼 핀: 기준점 = 굵은 끝의 꼭짓점. 양 끝의 볼록한 원호는 모서리 두 점과 꼭짓점을 지난다
//   (규격의 r1 ≈ d 와 거의 같고, 이렇게 해야 전체 길이 L 과 볼록한 길이 a 가 정확하다)
PinShape buildTaperShape(const PinSize &size, double length, bool centerLine, bool endView, double shift) {
    PinShape s;
    const double a = crownOf(size, length);
    if (size.d <= 0.0 || length <= 0.0 || a <= 0.0) return s;
    const double thin = size.d / 2.0;
    const double thick = thickRadius(PinType::Taper, size, length);
    const double v1 = length - a;
    for (int side = -1; side <= 1; side += 2)
        addLine(s, side * thick, a, side * thin, v1);
    addLine(s, -thick, a, thick, a);
    addLine(s, -thin, v1, thin, v1);
    const double bigR = (thick * thick + a * a) / (2.0 * a);
    const double smallR = (thin * thin + a * a) / (2.0 * a);
    s.arcs.append({ QPointF(0.0, bigR), QPointF(-thick, a), QPointF(thick, a) });
    s.arcs.append({ QPointF(0.0, length - smallR), QPointF(-thin, v1), QPointF(thin, v1) });
    if (centerLine)
        addLine(s, 0.0, -kCenterExt, 0.0, length + kCenterExt, BoltLineKind::Centerline);
    if (endView) addEndView(s, length, thick, thin, shift, centerLine);
    return s;
}

// 나사붙이 테이퍼 핀: 기준점 = 나사가 있는 굵은 쪽 끝면의 중심
//   암나사 구멍은 숨은선(Phantom → 숨은선 레이어), 수나사 골지름은 골지름선 레이어에 그린다
PinShape buildThreadPinShape(PinType type, const PinSize &size, double length, bool centerLine, bool endView,
                             double shift) {
    PinShape s;
    if (size.d <= 0.0 || size.major <= 0.0 || length <= 0.0) return s;
    const ThreadPinShape p = threadPinShape(type, size, length);
    const double thin = size.d / 2.0, thick = p.thickD / 2.0, pilot = p.pilotD / 2.0;
    const double major = size.major / 2.0, minor = p.minorD / 2.0;
    const double v1 = length - p.tipA;
    const BoltLineKind hidden = BoltLineKind::Phantom;

    for (int side = -1; side <= 1; side += 2)
        addLine(s, side * thick, p.taperAt, side * thin, v1);
    addLine(s, -thick, p.taperAt, thick, p.taperAt);
    addLine(s, -thin, v1, thin, v1);
    if (p.tipA > 0.0) {
        const double radius = (thin * thin + p.tipA * p.tipA) / (2.0 * p.tipA);
        s.arcs.append({ QPointF(0.0, length - radius), QPointF(-thin, v1), QPointF(thin, v1) });
    }

    if (type == PinType::TaperInner) {
        const double face = p.faceD / 2.0;
        addLine(s, -face, 0.0, face, 0.0);
        for (int side = -1; side <= 1; side += 2) {
            addLine(s, side * face, 0.0, side * thick, p.taperAt);
            addLine(s, side * pilot, 0.0, side * pilot, p.pilotTo, hidden);      // 넓힌 입구
            addLine(s, side * major, p.pilotTo, side * major, p.threadTo, hidden);
            addLine(s, side * minor, p.pilotTo, side * minor, p.holeTo, hidden); // 드릴 구멍
            addLine(s, side * minor, p.holeTo, 0.0, p.coneTo, hidden);
        }
        addLine(s, -pilot, p.pilotTo, pilot, p.pilotTo, hidden);
        addLine(s, -major, p.threadTo, major, p.threadTo, hidden);               // 나사가 끝나는 선
        addLine(s, -minor, p.holeTo, minor, p.holeTo, hidden);
    } else {
        // 골지름선은 45° 모따기가 골지름을 지나는 자리에서 시작한다
        const double from = p.pilotTo + (p.shoulder - p.pilotTo) * (minor - pilot) / (major - pilot);
        for (int side = -1; side <= 1; side += 2) {
            addLine(s, side * pilot, p.crown, side * pilot, p.pilotTo);
            addLine(s, side * pilot, p.pilotTo, side * major, p.shoulder);
            addLine(s, side * major, p.shoulder, side * major, p.threadTo);
            addLine(s, side * major, p.threadTo, side * thick, p.taperAt);
            s.segments.append({ QPointF(side * minor, from), QPointF(side * minor, p.threadTo),
                                BoltLineKind::ThreadIndicator, true });
        }
        const double radius = (pilot * pilot + p.crown * p.crown) / (2.0 * p.crown);
        s.arcs.append({ QPointF(0.0, radius), QPointF(-pilot, p.crown), QPointF(pilot, p.crown) });
        addLine(s, -pilot, p.crown, pilot, p.crown);
        addLine(s, -pilot, p.pilotTo, pilot, p.pilotTo);
        addLine(s, -major, p.shoulder, major, p.shoulder);
        addLine(s, -major, p.threadTo, major, p.threadTo);
    }
    if (centerLine)
        addLine(s, 0.0, -kCenterExt, 0.0, length + kCenterExt, BoltLineKind::Centerline);
    if (endView) addEndView(s, length, thick, thin, shift, centerLine);
    return s;
}

// shift = 끝면도를 더 미는 거리, inserted = 스프링 핀을 구멍에 끼운 상태로
PinShape buildShape(PinType type, const PinSize &size, bool inserted, double length, bool centerLine,
                    bool endView, double shift) {
    if (type == PinType::Spring) return buildSpringShape(size, inserted, length, centerLine, endView);
    if (isThreadPin(type)) return buildThreadPinShape(type, size, length, centerLine, endView, shift);
    if (type == PinType::Split) return buildSplitShape(size, length, centerLine, endView, shift);
    if (type == PinType::Taper) return buildTaperShape(size, length, centerLine, endView, shift);
    PinShape s;
    if (size.d <= 0.0 || length <= 0.0) return s;
    const PinEnds e = endsOf(type, size, length);
    const double r = size.d / 2.0;
    const double v0 = e.baseChamfer + e.baseRound;       // 몸통(지름이 일정한 부분)의 시작
    const double v1 = length - e.tipChamfer;             // 몸통의 끝
    const double baseR = r - e.baseChamfer * e.slope - e.baseRound;   // 기준점 쪽 끝면의 반지름
    const double tipR = r - e.tipChamfer * e.slope;                   // 진행 방향 쪽 끝면의 반지름

    for (int side = -1; side <= 1; side += 2) {
        addLine(s, side * r, v0, side * r, v1);
        if (v1 < length) addLine(s, side * r, v1, side * tipR, length);
        if (e.baseRound > 0.0)
            s.arcs.append({ QPointF(side * baseR, v0), QPointF(side * r, v0), QPointF(side * baseR, 0.0) });
        else if (e.baseChamfer > 0.0)
            addLine(s, side * baseR, 0.0, side * r, v0);
    }
    addLine(s, -baseR, 0.0, baseR, 0.0);                 // 기준점 쪽 끝면
    if (v0 > 0.0) addLine(s, -r, v0, r, v0);             // 모따기·둥글기가 시작되는 모서리
    if (v1 < length) addLine(s, -r, v1, r, v1);
    addLine(s, -tipR, length, tipR, length);             // 진행 방향 쪽 끝면
    if (centerLine)
        addLine(s, 0.0, -kCenterExt, 0.0, length + kCenterExt, BoltLineKind::Centerline);

    if (endView) addEndView(s, length, r, tipR, shift, centerLine);
    return s;
}

// 도면 축척 (정해지지 않았으면 1)
double scaleOf(MyGraphicsScene *scene) {
    return (scene && scene->drawingScale() > 1e-9) ? scene->drawingScale() : 1.0;
}

// 치수선 방향을 -90 초과 90 이하로 맞춘다 (글자가 거꾸로 서지 않게)
double readableAngle(double deg) {
    double a = std::fmod(deg, 180.0);
    if (a > 90.0 + 1e-6) a -= 180.0;
    if (a <= -90.0 + 1e-6) a += 180.0;
    return a;
}
}

PinTool::PinTool(QObject *parent) : AbstractBoltPlacementTool(parent) {}

void PinTool::activate(MyGraphicsScene *scene) {
    AbstractTool::activate(scene);

    // 마지막으로 쓴 값을 도면(템플릿) 스코프 우선으로 되살린다
    ToolDefaults d("PinTool", scene);
    PinOptions o;
    o.type = static_cast<PinType>(std::clamp(d.getInt("Type", 0), 0, static_cast<int>(PinType::TaperOuter)));
    o.size = d.getString("Size", o.size);
    o.length = d.getDouble("Length", o.length);
    o.twoPoints = d.getBool("TwoPointMode", o.twoPoints);
    o.fit = d.getString("Fit", o.fit);
    o.centerLine = d.getBool("CenterLine", o.centerLine);
    o.endView = d.getBool("EndView", o.endView);
    o.dimensions = d.getBool("Dimensions", o.dimensions);
    o.outlineLayer = d.getString("OutlineLayer", QString());
    o.centerLayer = d.getString("CenterLayer", QString());
    o.dimLayer = d.getString("DimLayer", QString());
    o.hiddenLayer = d.getString("HiddenLayer", QString());
    o.threadLayer = d.getString("ThreadLayer", QString());

    IAppContext *ctx = getContext();
    PinSetupDialog dlg(ctx ? ctx->layerManager() : nullptr);
    dlg.setOptions(o);
    if (dlg.exec() != QDialog::Accepted) {
        cancelActivation();
        return;
    }
    o = dlg.options();
    d.put("Type", static_cast<int>(o.type));
    d.put("Size", o.size);
    d.put("Length", o.length);
    d.put("TwoPointMode", o.twoPoints);
    d.put("Fit", o.fit);
    d.put("CenterLine", o.centerLine);
    d.put("EndView", o.endView);
    d.put("Dimensions", o.dimensions);
    d.put("OutlineLayer", o.outlineLayer);
    d.put("CenterLayer", o.centerLayer);
    d.put("DimLayer", o.dimLayer);
    d.put("HiddenLayer", o.hiddenLayer);
    d.put("ThreadLayer", o.threadLayer);

    if (!prepare(scene, o)) cancelActivation();
}

bool PinTool::prepare(MyGraphicsScene *scene, const PinOptions &o) {
    m_scene = scene;
    m_options = o;
    m_size = PinSize();
    const QVector<PinSize> &sizes = kKsPins(o.type);
    for (int i = 0; i < sizes.size(); ++i) {
        if (sizes.at(i).label == o.size) m_size = sizes.at(i);
    }
    if (m_size.d <= 0.0 || o.length <= 0.0) return false;

    // 고르지 않은 레이어와 도면에 없는 이름을 실제로 쓸 이름으로 바꾼다
    IAppContext *ctx = getContext();
    DraftLayers wanted;
    wanted.outline = o.outlineLayer;
    wanted.center = o.centerLayer;
    wanted.dim = o.dimLayer;
    wanted.hidden = o.hiddenLayer;
    const DraftLayers layers = wanted.resolved(ctx ? ctx->layerManager() : nullptr, scene, currentLayerName());
    m_dimLayer = layers.dim;
    m_centerLayer = layers.center;
    m_hiddenLayer = layers.hidden;
    if (m_hiddenLayer.isEmpty() && o.type == PinType::TaperInner && ctx && ctx->layerManager())
        m_hiddenLayer = ProjectionView::hiddenLayerName(ctx);
    DraftLayers minorLine;                    // 골지름선: 고르지 않았으면 외형선과 같은 레이어
    minorLine.outline = o.threadLayer;

    m_length            = o.length;
    m_twoPointMode      = o.twoPoints;
    m_outlineLayerName  = layers.outline;
    m_threadLayerName   = minorLine.resolved(ctx ? ctx->layerManager() : nullptr, scene, layers.outline).outline;
    m_centerlineEnabled = o.centerLine;
    m_sideViewEnabled   = o.endView;

    if (o.twoPoints)
        finishActivation(tr("핀 배치 (Ø%1, 길이 = 두 점 사이 거리)").arg(m_size.label));
    else
        finishActivation(tr("핀 배치 (%1)").arg(designation(o.type, m_size, o.fit, o.length)));
    return true;
}

QString PinTool::designation(PinType type, const PinSize &size, const QString &fit, double length) {
    // 맞춤 핀(m6)과 테이퍼 핀(h10)은 공차가 하나뿐이라 이름에 적지 않는다
    if (type == PinType::TaperInner) return tr("암나사붙이 테이퍼 핀 %1x%2").arg(size.label).arg(length);
    if (type == PinType::TaperOuter) return tr("수나사붙이 테이퍼 핀 %1x%2").arg(size.label).arg(length);
    if (type == PinType::Spring) return tr("스프링 핀 %1x%2").arg(size.label).arg(length);
    if (type == PinType::Split) return tr("분할 핀 %1x%2").arg(size.label).arg(length);
    if (type == PinType::Taper) return tr("테이퍼 핀 %1x%2").arg(size.label).arg(length);
    if (type == PinType::Dowel) return tr("맞춤 핀 %1x%2").arg(size.label).arg(length);
    return tr("평행 핀 %1 %2x%3").arg(size.label, fit).arg(length);
}

QString PinTool::positionPromptText() const {
    if (m_options.type == PinType::Split) return tr(" 핀 삽입 기준점(고리 바로 아래의 중심) 지정: ");
    if (m_options.type == PinType::TaperOuter) return tr(" 핀 삽입 기준점(나사 끝의 중심) 지정: ");
    if (isTaperPin(m_options.type)) return tr(" 핀 삽입 기준점(굵은 끝의 중심) 지정: ");
    return m_options.type == PinType::Dowel ? tr(" 핀 삽입 기준점(둥근 끝의 중심) 지정: ")
                                            : tr(" 핀 삽입 기준점(한쪽 끝의 중심) 지정: ");
}

QString PinTool::toolMacroLabel() const {
    return tr("핀 배치");
}

QList<QGraphicsItem *> PinTool::buildPlacementGeometry(double length, const QPointF &origin,
                                                       double angleDeg) const {
    const double scale = scaleOf(m_scene);
    const PinShape s = buildShape(m_options.type, m_size, m_options.fit == kSpringInserted, length,
                                  m_centerlineEnabled, m_sideViewEnabled,
                                  endViewShift(m_options.type, m_options.dimensions, scale));
    QList<QGraphicsItem *> items = buildBoltGraphicsItems(s.segments, s.arcs, s.circles, origin, angleDeg,
                                                          /*gripsEnabled=*/true);
    for (int i = 0; i < s.rings.size(); ++i) {
        // ArcItem 은 start → end 반시계 (localToWorld 는 회전만 하므로 방향이 유지된다)
        const PinRing &ring = s.rings.at(i);
        ArcItem *arc = new ArcItem(MyVector(localToWorld(ring.center, origin, angleDeg)),
                                   MyVector(localToWorld(ring.start, origin, angleDeg)),
                                   MyVector(localToWorld(ring.end, origin, angleDeg)));
        arc->setGripsEnabled(true);
        items.append(arc);
    }
    IAppContext *ctx = getContext();
    EntityFactory *factory = ctx ? ctx->entityFactory() : nullptr;
    if (!m_options.dimensions || !factory) return items;

    const QList<MyDimension> dims = dimensions(m_options.type, m_size, m_options.fit, length, origin, angleDeg, scale);
    const QPen pen = getLayerPen(m_dimLayer);
    for (int i = 0; i < dims.size(); ++i) {
        QGraphicsItem *item = factory->createDimension(dims.at(i), pen);
        if (!item) continue;
        item->setData(kPinDimDataKey, true);
        items.append(item);
    }
    if (isTaperPin(m_options.type)) items.append(taperMark(length, origin, angleDeg, scale));
    return items;
}

QList<QGraphicsItem *> PinTool::taperMark(double length, const QPointF &origin, double angleDeg,
                                          double scale) const {
    const double height = (m_scene ? m_scene->dimensionStyle().textSize : 2.5) * scale;
    const QString text = QStringLiteral("1:50");
    const QString family = m_scene ? m_scene->dimensionStyle().fontFamily : QStringLiteral("Arial");
    QFont font(family);
    font.setPointSizeF(height);
    const QFontMetricsF fm(font);
    const double width = fm.horizontalAdvance(text);

    // 핀 위쪽(길이 치수의 반대쪽) 가운데에 삼각형과 글자를 나란히 둔다
    const double symbol = 2.0 * height;                    // 삼각형 길이 (높이는 글자 높이)
    const double gap = 0.6 * height;
    const double u = -(thickRadius(m_options.type, m_size, length) + 1.5 * height);
    const double v0 = (length - symbol - gap - width) / 2.0;
    const QPointF tip(u, v0 + symbol), left(u - height / 2.0, v0), right(u + height / 2.0, v0);
    QList<BoltSegment> lines;
    lines.append({ left, tip, BoltLineKind::Object });
    lines.append({ tip, right, BoltLineKind::Object });
    lines.append({ right, left, BoltLineKind::Object });
    QList<QGraphicsItem *> items = buildBoltGraphicsItems(lines, {}, {}, origin, angleDeg, /*gripsEnabled=*/true);

    // 글자 가운데를 정하고, 읽는 방향으로 돌린 글자의 기준선 왼쪽 점을 구한다
    const QPointF center = localToWorld(QPointF(u, v0 + symbol + gap + width / 2.0), origin, angleDeg);
    const double angle = readableAngle(angleDeg);
    const double rad = qDegreesToRadians(angle);
    const double dx = width / 2.0, dy = (fm.ascent() - fm.descent()) / 2.0;
    const QPointF pos(center.x() - dx * qCos(rad) + dy * qSin(rad), center.y() - dx * qSin(rad) - dy * qCos(rad));
    items.append(new TextItem(MyText(MyVector(pos), text, family, height, angle)));

    for (int i = 0; i < items.size(); ++i) items.at(i)->setData(kPinDimDataKey, true);
    return items;
}

QPainterPath PinTool::buildPlacementPreviewPath(double length, const QPointF &origin, double angleDeg) const {
    const PinShape s = buildShape(m_options.type, m_size, m_options.fit == kSpringInserted, length,
                                  m_centerlineEnabled, m_sideViewEnabled,
                                  endViewShift(m_options.type, m_options.dimensions, scaleOf(m_scene)));
    QPainterPath path = buildBoltWorldPath(s.segments, s.arcs, s.circles, origin, angleDeg);
    const int steps = 72;
    for (int i = 0; i < s.rings.size(); ++i) {
        const PinRing &ring = s.rings.at(i);
        const QPointF a = ring.start - ring.center, b = ring.end - ring.center;
        const double radius = std::hypot(a.x(), a.y());
        const double from = std::atan2(a.y(), a.x());
        double span = std::atan2(b.y(), b.x()) - from;
        if (span <= 0.0) span += 2.0 * M_PI;
        for (int k = 0; k <= steps; ++k) {
            const double t = from + span * k / steps;
            const QPointF p = localToWorld(ring.center + QPointF(radius * std::cos(t), radius * std::sin(t)),
                                           origin, angleDeg);
            if (k == 0) path.moveTo(p);
            else        path.lineTo(p);
        }
    }
    return path;
}

QList<MyDimension> PinTool::dimensions(PinType type, const PinSize &size, const QString &fit, double length,
                                       const QPointF &origin, double angleDeg, double scale) {
    const bool spring = (type == PinType::Spring);
    const bool inserted = (fit == kSpringInserted);
    const bool split = (type == PinType::Split);
    const SplitPinShape legs = splitPinShape(size);
    const double drawn = spring ? springPinShape(size, inserted).outerD : (split ? legs.legD : size.d);
    const double r = drawn / 2.0;
    const double away = kDimGap * (scale > 0.0 ? scale : 1.0);

    const bool taper = isTaperPin(type);
    const double side = taper ? thickRadius(type, size, length) : r;     // 길이 치수를 시작하는 옆면

    // 길이: 핀 아래쪽(진행 방향의 오른쪽)
    MyDimension along{MyVector(localToWorld(QPointF(side, 0.0), origin, angleDeg)),
                      MyVector(localToWorld(QPointF(side, length), origin, angleDeg)),
                      MyVector(localToWorld(QPointF(side + away, length / 2.0), origin, angleDeg)), QString()};
    along.fixedAngle = readableAngle(angleDeg);

    // 지름: 끝면도와 겹치지 않게 기준점 쪽. 테이퍼 핀의 호칭 지름은 가는 끝에서 잰다.
    //   분할 핀은 기준점 쪽에 고리가 있어 다리 끝에서 잰다
    //   끼워맞춤 기호는 축 도구처럼 꼬리말에 적는다
    const double at = (taper || split) ? length : 0.0;
    const double line = taper ? length + away : (split ? length + legs.tail + away : -away);   // 치수선의 자리
    MyDimension across{MyVector(localToWorld(QPointF(r, at), origin, angleDeg)),
                       MyVector(localToWorld(QPointF(-r, at), origin, angleDeg)),
                       MyVector(localToWorld(QPointF(0.0, line), origin, angleDeg)), QString()};
    across.fixedAngle = readableAngle(angleDeg + 90.0);
    if (split || (spring && !inserted)) {
        // 끼우기 전 바깥지름과 다리 굵기는 범위로만 정해져 있다
        across.text = QStringLiteral("Ø%1~%2").arg(size.d1Min).arg(size.d1Max);
    } else {
        across.prefix = QStringLiteral("Ø");
    }
    if (!spring && !split) {
        across.tolType = ToleranceType::FitCode;
        across.fitCode = fit;
        across.suffix = fit;
    }

    QList<MyDimension> dims;
    dims << along << across;
    if (isThreadPin(type)) {
        // 나사 호칭: 굵은 쪽 끝. 수나사는 나사산이 시작되는 자리에서 잰다
        const double from = type == PinType::TaperOuter ? threadPinShape(type, size, length).shoulder : 0.0;
        MyDimension thread{MyVector(localToWorld(QPointF(size.major / 2.0, from), origin, angleDeg)),
                           MyVector(localToWorld(QPointF(-size.major / 2.0, from), origin, angleDeg)),
                           MyVector(localToWorld(QPointF(0.0, -away), origin, angleDeg)),
                           QStringLiteral("M%1").arg(size.major)};
        thread.fixedAngle = across.fixedAngle;
        dims << thread;
    }
    for (int i = 0; i < dims.size(); ++i) {
        dims[i].dimensionType = DimensionType::Linear;
        dims[i].useFixedAngle = true;
    }
    return dims;
}

bool PinTool::mechPartInfo(double length, QString &type, QString &namePrefix,
                           QMap<QString, QVariant> &props) const {
    const PinEnds e = endsOf(m_options.type, m_size, length);
    type = QStringLiteral("MechPin");
    namePrefix = designation(m_options.type, m_size, m_options.fit, length);
    props[QStringLiteral("Kind")] = static_cast<int>(m_options.type);
    props[QStringLiteral("Label")] = m_size.label;
    props[QStringLiteral("d")] = m_size.d;
    props[QStringLiteral("L")] = length;
    props[QStringLiteral("fit")] = m_options.fit;
    if (m_options.type == PinType::Spring) {
        const SpringPinShape p = springPinShape(m_size, m_options.fit == kSpringInserted);
        props[QStringLiteral("a")] = crownOf(m_size, length);
        props[QStringLiteral("outerD")] = p.outerD;
        props[QStringLiteral("innerD")] = p.innerD;
        props[QStringLiteral("endD")] = p.endD;
        props[QStringLiteral("slot")] = p.slot;
        return true;
    }
    if (isThreadPin(m_options.type)) {
        // 규격 치수 그대로 적고, 그릴 모양은 3D 쪽에서 같은 함수(threadPinShape)로 구한다
        props[QStringLiteral("a")] = m_size.a;
        props[QStringLiteral("major")] = m_size.major;
        props[QStringLiteral("pitch")] = m_size.pitch;
        props[QStringLiteral("threadLen")] = m_size.threadLen;
        props[QStringLiteral("holeLen")] = m_size.holeLen;
        props[QStringLiteral("pilotD")] = m_size.pilotD;
        props[QStringLiteral("pilotLen")] = m_size.pilotLen;
        props[QStringLiteral("neck")] = m_size.neck;
        return true;
    }
    if (m_options.type == PinType::Split) {
        const SplitPinShape p = splitPinShape(m_size);
        props[QStringLiteral("legD")] = p.legD;
        props[QStringLiteral("eyeD")] = p.eyeD;
        props[QStringLiteral("holeD")] = p.holeD;
        props[QStringLiteral("eyeAt")] = p.eyeAt;
        props[QStringLiteral("tail")] = p.tail;
        props[QStringLiteral("cut")] = p.cut;
        return true;
    }
    if (m_options.type == PinType::Taper) {
        props[QStringLiteral("a")] = crownOf(m_size, length);
        return true;
    }
    props[QStringLiteral("baseChamfer")] = e.baseChamfer;
    props[QStringLiteral("baseRound")] = e.baseRound;
    props[QStringLiteral("tipChamfer")] = e.tipChamfer;
    return true;
}

bool PinTool::customLayerFor(QGraphicsItem *item, QString &layerName) const {
    if (!item) return false;
    if (item->data(kPinDimDataKey).toBool())
        layerName = m_dimLayer;
    else if (item->data(kBoltPhantomLayerDataKey).toBool())
        layerName = m_hiddenLayer;            // 나사 구멍 (이 도구의 가상선은 숨은선뿐이다)
    else if (item->data(kBoltCenterlineLayerDataKey).toBool())
        layerName = m_centerLayer;            // 고르지 않았으면 비어 있다 → 도면 설정의 중심선 레이어
    else
        return false;
    return !layerName.isEmpty();
}
