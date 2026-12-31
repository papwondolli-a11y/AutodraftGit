#include "nuttool.h"
#include "arcitem.h"
#include "iappcontext.h"
#include "nutsetupdialog.h"
#include "tooldefaults.h"

#include <QtMath>

namespace {
const double kPlanGap   = 7.0;   // 너트 윗면과 평면도 사이 간격 (Lisp s1 의 7.0)
const double kCenterExt = 1.5;   // 중심선이 외형 밖으로 나오는 길이 (볼트 툴과 같음)

// 입면도 계산에 쓰는 치수 (Lisp 변수명은 괄호 안)
struct NutLayout {
    double halfE;   // 대각거리의 절반 (dg/2)
    double halfQ;   // 가운데 면 폭의 절반 (q/2)
    double halfD;   // 모따기 후 남는 평면의 절반 (d/2)
    double top;     // 윗면 높이 (h)
    double h1;      // 모따기 높이 (h1) — 30° 모따기
};

NutLayout layoutOf(const HexNutSize &size) {
    NutLayout l;
    l.halfE = size.e() / 2.0;
    l.halfQ = size.s / 2.0 * qTan(qDegreesToRadians(30.0));
    l.halfD = size.chamferD / 2.0;
    l.top   = size.m;
    l.h1    = (l.halfE - l.halfD) * qTan(qDegreesToRadians(30.0));
    return l;
}

// 모따기 한쪽 면의 호 3개 (가운데 면 1개, 양옆 면 2개).
//   yFace = 평면(윗면 또는 아랫면)의 높이, yEdge = 육각 모서리선이 끝나는 높이.
//   양옆 호는 육각볼트 머리와 같은 방식: 두 모서리 끝점과, 그 가운데에서 평면에 닿는 점을 지나는 3점호.
void appendFaceArcs(QList<BoltArcSpec> &arcs, const NutLayout &l, double yFace, double yEdge) {
    const QPointF midR(l.halfQ, yEdge), midL(-l.halfQ, yEdge);
    const QPointF outR(l.halfE, yEdge), outL(-l.halfE, yEdge);
    QPointF center;
    if (circumcenter3(midR, QPointF(0.0, yFace), midL, center))
        arcs.append({ center, midR, midL, BoltLineKind::Object });
    if (circumcenter3(midR, QPointF((l.halfQ + l.halfE) / 2.0, yFace), outR, center))
        arcs.append({ center, midR, outR, BoltLineKind::Object });
    if (circumcenter3(midL, QPointF(-(l.halfQ + l.halfE) / 2.0, yFace), outL, center))
        arcs.append({ center, midL, outL, BoltLineKind::Object });
}
}

NutTool::NutTool(QObject *parent)
    : AbstractBoltPlacementTool(parent)
{}

void NutTool::activate(MyGraphicsScene *scene) {
    AbstractTool::activate(scene);

    // 마지막으로 사용한 값을 도면(템플릿) 스코프 우선으로 복원한다 — 볼트 툴과 같은 방식.
    ToolDefaults nd("NutTool", scene);
    const QString    savedDiameter     = nd.getString("Diameter", "M10");
    const HexNutType savedType         = nd.getBool("Type2", false) ? HexNutType::Type2 : HexNutType::Type1;
    const QString    savedOutlineLayer = nd.getString("OutlineLayer", "");
    const QString    savedThreadLayer  = nd.getString("ThreadLayer", "");
    const bool       savedCenterline   = nd.getBool("CenterlineEnabled", true);
    const bool       savedSideView     = nd.getBool("SideViewEnabled", true);

    NutSetupDialog dlg(getContext());
    dlg.setInitialSelection(savedType, savedDiameter, savedOutlineLayer, savedThreadLayer,
                            savedCenterline, savedSideView);
    if (dlg.exec() != QDialog::Accepted) {
        cancelActivation();
        return;
    }

    m_type              = dlg.selectedType();
    m_size              = dlg.selectedSize();
    m_length            = m_size.m;      // 너트는 길이 선택이 없다 (높이는 규격값)
    m_twoPointMode      = false;
    m_outlineLayerName  = dlg.selectedOutlineLayer();
    m_threadLayerName   = dlg.selectedThreadLayer();
    m_centerlineEnabled = dlg.centerlineEnabled();
    m_sideViewEnabled   = dlg.sideViewEnabled();

    nd.put("Diameter", m_size.label);
    nd.put("Type2", m_type == HexNutType::Type2);
    nd.put("OutlineLayer", m_outlineLayerName);
    nd.put("ThreadLayer", m_threadLayerName);
    nd.put("CenterlineEnabled", m_centerlineEnabled);
    nd.put("SideViewEnabled", m_sideViewEnabled);

    finishActivation(tr("육각너트 %1 배치 (%2, 대변 %3, 높이 %4)")
                         .arg(m_type == HexNutType::Type2 ? tr("2종") : tr("1종"))
                         .arg(m_size.label).arg(m_size.s).arg(m_size.m));
}

QString NutTool::positionPromptText() const {
    return tr(" 너트 삽입 기준점(자리면 중앙) 지정: ");
}

QString NutTool::toolMacroLabel() const {
    return tr("너트 배치");
}

QList<QGraphicsItem *> NutTool::buildPlacementGeometry(double, const QPointF &origin, double angleDeg) const {
    return buildGeometry(m_size, m_type, origin, angleDeg, m_centerlineEnabled, m_sideViewEnabled);
}

QPainterPath NutTool::buildPlacementPreviewPath(double, const QPointF &origin, double angleDeg) const {
    return buildWorldPath(m_size, m_type, origin, angleDeg, m_centerlineEnabled, m_sideViewEnabled);
}

QPointF NutTool::planCenter(const HexNutSize &size) {
    return QPointF(0.0, size.m + size.e() / 2.0 + kPlanGap);
}

QList<BoltSegment> NutTool::buildLocalSegments(const HexNutSize &size, HexNutType type,
                                               bool includeCenterline, bool includeSide) {
    QList<BoltSegment> segs;
    const NutLayout l = layoutOf(size);
    const bool both = (type == HexNutType::Type2);   // 2종: 아랫면도 모따기
    const double yTop = l.top - l.h1;                // 세로 모서리선 위쪽 끝
    const double yBot = both ? l.h1 : 0.0;           // 세로 모서리선 아래쪽 끝

    // ── 입면도: 세로 모서리선 4개 ──
    segs.append({ QPointF( l.halfE, yBot), QPointF( l.halfE, yTop), BoltLineKind::Object });
    segs.append({ QPointF(-l.halfE, yBot), QPointF(-l.halfE, yTop), BoltLineKind::Object });
    segs.append({ QPointF( l.halfQ, yBot), QPointF( l.halfQ, yTop), BoltLineKind::Object });
    segs.append({ QPointF(-l.halfQ, yBot), QPointF(-l.halfQ, yTop), BoltLineKind::Object });

    // ── 윗면: 평면 + 30° 모따기 2개 ──
    segs.append({ QPointF(-l.halfD, l.top), QPointF( l.halfD, l.top), BoltLineKind::Object });
    segs.append({ QPointF( l.halfE, yTop),  QPointF( l.halfD, l.top), BoltLineKind::Object });
    segs.append({ QPointF(-l.halfE, yTop),  QPointF(-l.halfD, l.top), BoltLineKind::Object });

    // ── 아랫면(자리면): 1종은 전체 폭의 평면, 2종은 윗면과 대칭 ──
    if (both) {
        segs.append({ QPointF(-l.halfD, 0.0),  QPointF( l.halfD, 0.0), BoltLineKind::Object });
        segs.append({ QPointF( l.halfE, yBot), QPointF( l.halfD, 0.0), BoltLineKind::Object });
        segs.append({ QPointF(-l.halfE, yBot), QPointF(-l.halfD, 0.0), BoltLineKind::Object });
    } else {
        segs.append({ QPointF(-l.halfE, 0.0), QPointF(l.halfE, 0.0), BoltLineKind::Object });
    }

    if (includeCenterline)
        segs.append({ QPointF(0.0, l.top + kCenterExt), QPointF(0.0, -kCenterExt), BoltLineKind::Centerline });

    // ── 평면도: 육각형(위·아래가 평평한 변) + 중심 십자선 ──
    if (includeSide) {
        const QPointF c = planCenter(size);
        QPointF corner[6];
        for (int i = 0; i < 6; ++i) {
            const double a = qDegreesToRadians(60.0 * i);
            corner[i] = c + QPointF(l.halfE * qCos(a), l.halfE * qSin(a));
        }
        for (int i = 0; i < 6; ++i)
            segs.append({ corner[i], corner[(i + 1) % 6], BoltLineKind::Object });
        if (includeCenterline) {
            const double ext = l.halfE + kCenterExt;
            segs.append({ c - QPointF(ext, 0.0), c + QPointF(ext, 0.0), BoltLineKind::Centerline });
            segs.append({ c - QPointF(0.0, ext), c + QPointF(0.0, ext), BoltLineKind::Centerline });
        }
    }
    return segs;
}

QList<BoltArcSpec> NutTool::buildLocalArcs(const HexNutSize &size, HexNutType type) {
    QList<BoltArcSpec> arcs;
    const NutLayout l = layoutOf(size);
    appendFaceArcs(arcs, l, l.top, l.top - l.h1);
    if (type == HexNutType::Type2)
        appendFaceArcs(arcs, l, 0.0, l.h1);
    return arcs;
}

QList<BoltCircleSpec> NutTool::buildLocalCircles(const HexNutSize &size, bool includeSide) {
    QList<BoltCircleSpec> circles;
    if (!includeSide) return circles;
    const QPointF c = planCenter(size);
    circles.append({ c, size.chamferD / 2.0, BoltLineKind::Object });     // 모따기 원
    circles.append({ c, size.minorD() / 2.0, BoltLineKind::Object });     // 암나사 안지름 (Lisp gd)
    return circles;
}

// 암나사의 골지름(= 호칭경)은 평면도에 3/4 원으로 표시하고 골지름선 레이어에 둔다 (Lisp e15/e19, "lin-r").
// 공용 BoltArcSpec 은 180° 이하의 호만 다루므로 이 호만 아래 두 함수에서 직접 만든다.
QList<QGraphicsItem *> NutTool::buildGeometry(const HexNutSize &size, HexNutType type,
                                              const QPointF &origin, double angleDeg,
                                              bool includeCenterline, bool includeSide) {
    // 육각볼트(BoltTool)와 같이 그립 편집을 켜 둔다.
    QList<QGraphicsItem *> items =
        buildBoltGraphicsItems(buildLocalSegments(size, type, includeCenterline, includeSide),
                               buildLocalArcs(size, type),
                               buildLocalCircles(size, includeSide),
                               origin, angleDeg, /*gripsEnabled=*/true);
    if (includeSide) {
        const QPointF c = planCenter(size);
        const double r = size.d / 2.0;
        // 0° → 270° 반시계 (localToWorld 는 회전만 하므로 방향이 유지된다)
        ArcItem *thread = new ArcItem(MyVector(localToWorld(c, origin, angleDeg)),
                                      MyVector(localToWorld(c + QPointF(r, 0.0), origin, angleDeg)),
                                      MyVector(localToWorld(c - QPointF(0.0, r), origin, angleDeg)));
        applyBoltLineKindStyle(thread, BoltLineKind::ThreadIndicator);
        thread->setData(kBoltThreadDiaLayerDataKey, true);
        thread->setGripsEnabled(true);
        items.append(thread);
    }
    return items;
}

QPainterPath NutTool::buildWorldPath(const HexNutSize &size, HexNutType type,
                                     const QPointF &origin, double angleDeg,
                                     bool includeCenterline, bool includeSide) {
    QPainterPath path = buildBoltWorldPath(buildLocalSegments(size, type, includeCenterline, includeSide),
                                           buildLocalArcs(size, type),
                                           buildLocalCircles(size, includeSide),
                                           origin, angleDeg);
    if (includeSide) {
        const QPointF c = planCenter(size);
        const double r = size.d / 2.0;
        const int steps = 54;   // 5° 간격
        for (int i = 0; i <= steps; ++i) {
            const double a = qDegreesToRadians(270.0 * i / steps);
            const QPointF p = localToWorld(c + QPointF(r * qCos(a), r * qSin(a)), origin, angleDeg);
            if (i == 0) path.moveTo(p);
            else        path.lineTo(p);
        }
    }
    return path;
}
