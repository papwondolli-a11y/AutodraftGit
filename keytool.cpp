#include "keytool.h"
#include "arcitem.h"
#include "iappcontext.h"
#include "keysetupdialog.h"
#include "tooldefaults.h"

#include <QtMath>
#include <algorithm>

namespace {
const double kSideGap   = 7.0;   // 본 그림과 측면(끝에서 본 b x h) 사이 간격 (너트·와셔와 같음)
const double kCenterExt = 1.5;   // 중심선이 외형 밖으로 나오는 길이 (볼트·너트·와셔와 같음)

// 둥근 끝의 반원 — start 에서 end 까지 반시계. 공용 BoltArcSpec 은 180° 에서 방향이 정해지지 않아 따로 둔다.
struct KeyEndArc {
    QPointF center, start, end;
};

// 로컬 좌표계의 키 형상 전체
struct KeyShape {
    QList<BoltSegment> segments;
    QList<BoltArcSpec> arcs;      // 반달키의 둥근 바닥
    QList<KeyEndArc>   endArcs;   // 평행키의 둥근 끝
};

void addLine(KeyShape &s, double u1, double v1, double u2, double v2,
             BoltLineKind kind = BoltLineKind::Object) {
    s.segments.append({ QPointF(u1, v1), QPointF(u2, v2), kind });
}

void addRect(KeyShape &s, double u1, double v1, double u2, double v2) {
    addLine(s, u1, v1, u2, v1);
    addLine(s, u2, v1, u2, v2);
    addLine(s, u2, v2, u1, v2);
    addLine(s, u1, v2, u1, v1);
}

// 측면: 끝에서 본 사각형(네 모서리 모따기 c) + 중심 십자선. (cu, cv) = 중심, du x dv = 크기
void addEndView(KeyShape &s, double cu, double cv, double du, double dv, double c, bool centerline) {
    const double hu = du / 2.0, hv = dv / 2.0;
    const QPointF p[8] = {
        QPointF(cu - hu + c, cv - hv), QPointF(cu + hu - c, cv - hv),
        QPointF(cu + hu, cv - hv + c), QPointF(cu + hu, cv + hv - c),
        QPointF(cu + hu - c, cv + hv), QPointF(cu - hu + c, cv + hv),
        QPointF(cu - hu, cv + hv - c), QPointF(cu - hu, cv - hv + c)
    };
    for (int i = 0; i < 8; ++i)
        s.segments.append({ p[i], p[(i + 1) % 8], BoltLineKind::Object });
    if (centerline) {
        addLine(s, cu - hu - kCenterExt, cv, cu + hu + kCenterExt, cv, BoltLineKind::Centerline);
        addLine(s, cu, cv - hv - kCenterExt, cu, cv + hv + kCenterExt, BoltLineKind::Centerline);
    }
}

// 반달키 본 그림. 반환값 = 그림이 끝나는 v
double addWoodruff(KeyShape &s, const KeySize &size, KeyView view, bool centerline) {
    const double hb = size.b / 2.0;
    const double chord = size.chordLength();
    if (view == KeyView::Top) {
        addRect(s, -hb, 0.0, hb, chord);
        if (centerline) {
            addLine(s, 0.0, -kCenterExt, 0.0, chord + kCenterExt, BoltLineKind::Centerline);
            addLine(s, -hb - kCenterExt, chord / 2.0, hb + kCenterExt, chord / 2.0, BoltLineKind::Centerline);
        }
        return chord;
    }
    const QPointF a(-size.h, -chord / 2.0), b(-size.h, chord / 2.0);
    s.segments.append({ a, b, BoltLineKind::Object });                              // 윗면
    s.arcs.append({ QPointF(-size.d0 / 2.0, 0.0), a, b, BoltLineKind::Object });    // 둥근 바닥 (h < d0/2 라 짧은 쪽 호)
    if (centerline)
        addLine(s, kCenterExt, 0.0, -size.h - kCenterExt, 0.0, BoltLineKind::Centerline);
    return chord / 2.0;
}

// 평행키 본 그림. 반환값 = 그림이 끝나는 v
double addParallel(KeyShape &s, const KeySize &size, KeyType type, KeyView view, double length, bool centerline) {
    const double hb = size.b / 2.0;
    const bool top = (view == KeyView::Top);
    const bool roundStart = (type == KeyType::BothRound);
    const bool roundEnd   = (type != KeyType::BothSquare);
    // 2점 지정에서 아주 짧게 찍어도 둥근 끝이 서로 겹치지 않게 한다.
    const double L  = std::max(length, size.b);
    const double v0 = roundStart ? hb : 0.0;       // 곧은 옆변의 시작 (둥근 끝이면 호의 중심)
    const double v1 = roundEnd ? L - hb : L;       // 곧은 옆변의 끝
    const bool straight = (v1 - v0 > 1e-9);

    if (top) {
        if (straight) {
            addLine(s, -hb, v0, -hb, v1);
            addLine(s, hb, v0, hb, v1);
        }
        if (roundStart) s.endArcs.append({ QPointF(0.0, v0), QPointF(-hb, v0), QPointF(hb, v0) });
        else            addLine(s, -hb, 0.0, hb, 0.0);
        if (roundEnd)   s.endArcs.append({ QPointF(0.0, v1), QPointF(hb, v1), QPointF(-hb, v1) });
        else            addLine(s, -hb, L, hb, L);
    } else {
        addRect(s, -size.h, 0.0, 0.0, L);
    }

    if (centerline) {
        // 둥근 끝의 중심 위치 (KEY.LSP 와 같음), 윗면이면 길이 방향 중심선도
        const double uLo = top ? -hb - kCenterExt : -size.h - kCenterExt;
        const double uHi = top ? hb + kCenterExt : kCenterExt;
        if (top) addLine(s, 0.0, -kCenterExt, 0.0, L + kCenterExt, BoltLineKind::Centerline);
        if (roundStart) addLine(s, uLo, v0, uHi, v0, BoltLineKind::Centerline);
        if (roundEnd && (straight || !roundStart))
            addLine(s, uLo, v1, uHi, v1, BoltLineKind::Centerline);
    }
    return L;
}

// 본 그림 + 측면
KeyShape buildShape(const KeySize &size, KeyType type, KeyView view, double length,
                    bool centerline, bool side) {
    KeyShape s;
    const double vEnd = (type == KeyType::Woodruff) ? addWoodruff(s, size, view, centerline)
                                                    : addParallel(s, size, type, view, length, centerline);
    if (side) {
        // 폭 방향 치수는 본 그림과 맞추고(윗면 b, 옆면 h), 나머지 치수가 길이 방향으로 눕는다.
        if (view == KeyView::Top)
            addEndView(s, 0.0, vEnd + kSideGap + size.h / 2.0, size.b, size.h, size.c, centerline);
        else
            addEndView(s, -size.h / 2.0, vEnd + kSideGap + size.b / 2.0, size.h, size.b, size.c, centerline);
    }
    return s;
}
}

KeyTool::KeyTool(QObject *parent)
    : AbstractBoltPlacementTool(parent)
{}

void KeyTool::activate(MyGraphicsScene *scene) {
    AbstractTool::activate(scene);

    // 마지막으로 사용한 값을 도면(템플릿) 스코프 우선으로 복원한다 — 볼트·너트·와셔 툴과 같은 방식.
    ToolDefaults kd("KeyTool", scene);
    KeySetupDialog dlg(getContext());
    dlg.setInitialSelection(static_cast<KeyType>(qBound(0, kd.getInt("Type", 0), 3)),
                            kd.getBool("FrontView", false) ? KeyView::Front : KeyView::Top,
                            kd.getString("Size", "10x8"), kd.getDouble("Length", 40.0),
                            kd.getBool("TwoPointMode", false), kd.getString("OutlineLayer", ""),
                            kd.getBool("CenterlineEnabled", true), kd.getBool("SideViewEnabled", true));
    if (dlg.exec() != QDialog::Accepted) {
        cancelActivation();
        return;
    }

    const bool woodruff = (dlg.selectedType() == KeyType::Woodruff);
    m_type              = dlg.selectedType();
    m_view              = dlg.selectedView();
    m_size              = dlg.selectedSize();
    m_length            = dlg.selectedLength();
    m_twoPointMode      = dlg.twoPointMode() && !woodruff;
    m_outlineLayerName  = dlg.selectedOutlineLayer();
    m_threadLayerName   = QString();                   // 키에는 두 번째 레이어로 가는 선이 없다
    m_centerlineEnabled = dlg.centerlineEnabled();
    m_sideViewEnabled   = dlg.sideViewEnabled();

    kd.put("Type", static_cast<int>(m_type));
    kd.put("FrontView", m_view == KeyView::Front);
    kd.put("Size", m_size.label);
    if (!woodruff) {   // 반달키를 썼다고 평행키의 길이 설정이 바뀌지 않게 한다
        kd.put("Length", m_length);
        kd.put("TwoPointMode", m_twoPointMode);
    }
    kd.put("OutlineLayer", m_outlineLayerName);
    kd.put("CenterlineEnabled", m_centerlineEnabled);
    kd.put("SideViewEnabled", m_sideViewEnabled);

    if (woodruff)
        finishActivation(tr("반달키 배치 (%1, 높이 %2)").arg(m_size.label).arg(m_size.h));
    else if (m_twoPointMode)
        finishActivation(tr("평행키 배치 (%1, 길이 = 두 점 사이 거리)").arg(m_size.label));
    else
        finishActivation(tr("평행키 배치 (%1 x %2)").arg(m_size.label).arg(m_length));
}

QString KeyTool::positionPromptText() const {
    if (m_view == KeyView::Top) return tr(" 키 삽입 기준점(한쪽 끝 중앙) 지정: ");
    if (m_type == KeyType::Woodruff) return tr(" 키 삽입 기준점(둥근 바닥의 가장 낮은 점) 지정: ");
    return tr(" 키 삽입 기준점(바닥 모서리 끝) 지정: ");
}

QString KeyTool::toolMacroLabel() const {
    return tr("키 배치");
}

QList<QGraphicsItem *> KeyTool::buildPlacementGeometry(double length, const QPointF &origin,
                                                       double angleDeg) const {
    return buildGeometry(m_size, m_type, m_view, length, origin, angleDeg, m_centerlineEnabled, m_sideViewEnabled);
}

QPainterPath KeyTool::buildPlacementPreviewPath(double length, const QPointF &origin, double angleDeg) const {
    return buildWorldPath(m_size, m_type, m_view, length, origin, angleDeg, m_centerlineEnabled, m_sideViewEnabled);
}

QList<QGraphicsItem *> KeyTool::buildGeometry(const KeySize &size, KeyType type, KeyView view, double length,
                                              const QPointF &origin, double angleDeg,
                                              bool includeCenterline, bool includeSide) {
    const KeyShape s = buildShape(size, type, view, length, includeCenterline, includeSide);
    QList<QGraphicsItem *> items = buildBoltGraphicsItems(s.segments, s.arcs, QList<BoltCircleSpec>(),
                                                          origin, angleDeg, /*gripsEnabled=*/true);
    for (int i = 0; i < s.endArcs.size(); ++i) {
        // ArcItem 은 start → end 반시계 (localToWorld 는 회전만 하므로 방향이 유지된다)
        const KeyEndArc &a = s.endArcs.at(i);
        ArcItem *arc = new ArcItem(MyVector(localToWorld(a.center, origin, angleDeg)),
                                   MyVector(localToWorld(a.start, origin, angleDeg)),
                                   MyVector(localToWorld(a.end, origin, angleDeg)));
        arc->setGripsEnabled(true);
        items.append(arc);
    }
    return items;
}

QPainterPath KeyTool::buildWorldPath(const KeySize &size, KeyType type, KeyView view, double length,
                                     const QPointF &origin, double angleDeg,
                                     bool includeCenterline, bool includeSide) {
    const KeyShape s = buildShape(size, type, view, length, includeCenterline, includeSide);
    QPainterPath path = buildBoltWorldPath(s.segments, s.arcs, QList<BoltCircleSpec>(), origin, angleDeg);
    const int steps = 36;   // 5° 간격
    for (int i = 0; i < s.endArcs.size(); ++i) {
        const KeyEndArc &a = s.endArcs.at(i);
        const QPointF d = a.start - a.center;   // 시작점을 반시계로 180° 돌린다
        for (int k = 0; k <= steps; ++k) {
            const double t = M_PI * k / steps;
            const QPointF p = a.center + QPointF(d.x() * qCos(t) - d.y() * qSin(t),
                                                 d.x() * qSin(t) + d.y() * qCos(t));
            if (k == 0) path.moveTo(localToWorld(p, origin, angleDeg));
            else        path.lineTo(localToWorld(p, origin, angleDeg));
        }
    }
    return path;
}
