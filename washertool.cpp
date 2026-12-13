#include "washertool.h"
#include "arcitem.h"
#include "iappcontext.h"
#include "tooldefaults.h"
#include "washersetupdialog.h"

#include <QtMath>

namespace {
const double kPlanGap   = 7.0;   // 와셔 윗면과 평면도 사이 간격 (너트와 같음)
const double kCenterExt = 1.5;   // 중심선이 외형 밖으로 나오는 길이 (볼트·너트와 같음)

// 평면도 중심
QPointF planCenter(const WasherSize &size) {
    return QPointF(0.0, size.t + size.outerD / 2.0 + kPlanGap);
}

// 스프링 와셔의 절개 폭 (Lisp dis1 = tn / 4)
double slitWidth(const WasherSize &size) {
    return size.t / 4.0;
}

// 평면도에서 반지름 r 인 원이 절개부 왼쪽 변(u = -절개 폭)과 만나는 점
QPointF slitLeftPoint(const WasherSize &size, double r) {
    const double g = slitWidth(size);
    return planCenter(size) + QPointF(-g, -qSqrt(r * r - g * g));
}

// 평면도에서 반지름 r 인 원이 절개부 오른쪽 변(u = 0)과 만나는 점
QPointF slitRightPoint(const WasherSize &size, double r) {
    return planCenter(size) + QPointF(0.0, -r);
}

// 평면도의 원 2개. 스프링 와셔는 절개부에서 끊긴 호이므로 여기서는 비운다.
QList<BoltCircleSpec> planCircles(const WasherSize &size, WasherType type, bool includeSide) {
    QList<BoltCircleSpec> circles;
    if (!includeSide || type != WasherType::Plain) return circles;
    circles.append({ planCenter(size), size.outerD / 2.0, BoltLineKind::Object });
    circles.append({ planCenter(size), size.holeD / 2.0, BoltLineKind::Object });
    return circles;
}
}

WasherTool::WasherTool(QObject *parent)
    : AbstractBoltPlacementTool(parent)
{}

void WasherTool::activate(MyGraphicsScene *scene) {
    AbstractTool::activate(scene);

    // 마지막으로 사용한 값을 도면(템플릿) 스코프 우선으로 복원한다 — 볼트·너트 툴과 같은 방식.
    ToolDefaults wd("WasherTool", scene);
    const QString    savedDiameter     = wd.getString("Diameter", "M10");
    const WasherType savedType         = wd.getBool("Spring", false) ? WasherType::Spring : WasherType::Plain;
    const QString    savedOutlineLayer = wd.getString("OutlineLayer", "");
    const QString    savedHiddenLayer  = wd.getString("HiddenLayer", "");
    const bool       savedCenterline   = wd.getBool("CenterlineEnabled", true);
    const bool       savedSideView     = wd.getBool("SideViewEnabled", true);

    WasherSetupDialog dlg(getContext());
    dlg.setInitialSelection(savedType, savedDiameter, savedOutlineLayer, savedHiddenLayer,
                            savedCenterline, savedSideView);
    if (dlg.exec() != QDialog::Accepted) {
        cancelActivation();
        return;
    }

    m_type              = dlg.selectedType();
    m_size              = dlg.selectedSize();
    m_length            = m_size.t;      // 길이 선택이 없다 (두께는 규격값)
    m_twoPointMode      = false;
    m_outlineLayerName  = dlg.selectedOutlineLayer();
    m_threadLayerName   = dlg.selectedHiddenLayer();   // 베이스의 두 번째 레이어 = 숨은선
    m_centerlineEnabled = dlg.centerlineEnabled();
    m_sideViewEnabled   = dlg.sideViewEnabled();

    wd.put("Diameter", m_size.label);
    wd.put("Spring", m_type == WasherType::Spring);
    wd.put("OutlineLayer", m_outlineLayerName);
    wd.put("HiddenLayer", m_threadLayerName);
    wd.put("CenterlineEnabled", m_centerlineEnabled);
    wd.put("SideViewEnabled", m_sideViewEnabled);

    finishActivation(tr("%1 배치 (%2, 안지름 %3, 바깥지름 %4, 두께 %5)")
                         .arg(m_type == WasherType::Spring ? tr("스프링 와셔") : tr("평와셔"))
                         .arg(m_size.label).arg(m_size.holeD).arg(m_size.outerD).arg(m_size.t));
}

QString WasherTool::positionPromptText() const {
    return tr(" 와셔 삽입 기준점(아랫면 중앙) 지정: ");
}

QString WasherTool::toolMacroLabel() const {
    return tr("와셔 배치");
}

QList<QGraphicsItem *> WasherTool::buildPlacementGeometry(double, const QPointF &origin, double angleDeg) const {
    return buildGeometry(m_size, m_type, origin, angleDeg, m_centerlineEnabled, m_sideViewEnabled);
}

QPainterPath WasherTool::buildPlacementPreviewPath(double, const QPointF &origin, double angleDeg) const {
    return buildWorldPath(m_size, m_type, origin, angleDeg, m_centerlineEnabled, m_sideViewEnabled);
}

QList<BoltSegment> WasherTool::buildLocalSegments(const WasherSize &size, WasherType type,
                                                  bool includeCenterline, bool includeSide) {
    QList<BoltSegment> segs;
    const double R = size.outerD / 2.0;
    const double r = size.holeD / 2.0;
    const double t = size.t;
    const double g = slitWidth(size);
    const bool spring = (type == WasherType::Spring);

    // ── 입면도: 외곽 사각형 (Lisp o2-o2a-o3a-o3) ──
    segs.append({ QPointF(-R, t),   QPointF(R, t),    BoltLineKind::Object });
    segs.append({ QPointF(-R, 0.0), QPointF(R, 0.0),  BoltLineKind::Object });
    segs.append({ QPointF(-R, t),   QPointF(-R, 0.0), BoltLineKind::Object });
    segs.append({ QPointF(R, t),    QPointF(R, 0.0),  BoltLineKind::Object });

    // ── 구멍 선: 숨은선 레이어 (Lisp o4-o5, "hid-r") ──
    segs.append({ QPointF(-r, t), QPointF(-r, 0.0), BoltLineKind::ThreadIndicator, true });
    segs.append({ QPointF(r, t),  QPointF(r, 0.0),  BoltLineKind::ThreadIndicator, true });

    // ── 스프링 와셔 절개부 사선 2개 (Lisp p1-p6, p1a-pt) ──
    if (spring) {
        segs.append({ QPointF(0.0, t), QPointF(g, 0.0),   BoltLineKind::Object });
        segs.append({ QPointF(-g, t),  QPointF(0.0, 0.0), BoltLineKind::Object });
    }

    if (includeCenterline)
        segs.append({ QPointF(0.0, t + kCenterExt), QPointF(0.0, -kCenterExt), BoltLineKind::Centerline });

    // ── 평면도: 절개부 변 2개 + 중심 십자선 (원·호는 buildGeometry / buildWorldPath) ──
    if (includeSide) {
        // 절개부는 입면도 쪽(아래)에 있다 — 입면도 윗면에서 u = -g ~ 0 인 틈과 같은 위치
        if (spring) {
            segs.append({ slitLeftPoint(size, r),  slitLeftPoint(size, R),  BoltLineKind::Object });
            segs.append({ slitRightPoint(size, r), slitRightPoint(size, R), BoltLineKind::Object });
        }
        if (includeCenterline) {
            const QPointF c = planCenter(size);
            const double ext = R + kCenterExt;
            segs.append({ c - QPointF(ext, 0.0), c + QPointF(ext, 0.0), BoltLineKind::Centerline });
            segs.append({ c - QPointF(0.0, ext), c + QPointF(0.0, ext), BoltLineKind::Centerline });
        }
    }
    return segs;
}

// 스프링 와셔 평면도의 호는 180° 를 넘어 공용 BoltArcSpec(짧은 쪽 호)으로 그릴 수 없으므로 직접 만든다.
QList<QGraphicsItem *> WasherTool::buildGeometry(const WasherSize &size, WasherType type,
                                                 const QPointF &origin, double angleDeg,
                                                 bool includeCenterline, bool includeSide) {
    QList<QGraphicsItem *> items =
        buildBoltGraphicsItems(buildLocalSegments(size, type, includeCenterline, includeSide),
                               QList<BoltArcSpec>(), planCircles(size, type, includeSide),
                               origin, angleDeg, /*gripsEnabled=*/true);
    if (includeSide && type == WasherType::Spring) {
        const double radii[2] = { size.outerD / 2.0, size.holeD / 2.0 };
        for (int i = 0; i < 2; ++i) {
            // 절개부 오른쪽 변 → 왼쪽 변, 반시계 (localToWorld 는 회전만 하므로 방향이 유지된다)
            ArcItem *arc = new ArcItem(MyVector(localToWorld(planCenter(size), origin, angleDeg)),
                                       MyVector(localToWorld(slitRightPoint(size, radii[i]), origin, angleDeg)),
                                       MyVector(localToWorld(slitLeftPoint(size, radii[i]), origin, angleDeg)));
            arc->setGripsEnabled(true);
            items.append(arc);
        }
    }
    return items;
}

QPainterPath WasherTool::buildWorldPath(const WasherSize &size, WasherType type,
                                        const QPointF &origin, double angleDeg,
                                        bool includeCenterline, bool includeSide) {
    QPainterPath path = buildBoltWorldPath(buildLocalSegments(size, type, includeCenterline, includeSide),
                                           QList<BoltArcSpec>(), planCircles(size, type, includeSide),
                                           origin, angleDeg);
    if (includeSide && type == WasherType::Spring) {
        const QPointF c = planCenter(size);
        const double radii[2] = { size.outerD / 2.0, size.holeD / 2.0 };
        const int steps = 72;   // 약 5° 간격
        for (int i = 0; i < 2; ++i) {
            const double r = radii[i];
            const double span = 2.0 * M_PI - qAsin(slitWidth(size) / r);
            for (int k = 0; k <= steps; ++k) {
                const double a = -M_PI / 2.0 + span * k / steps;
                const QPointF p = localToWorld(c + QPointF(r * qCos(a), r * qSin(a)), origin, angleDeg);
                if (k == 0) path.moveTo(p);
                else        path.lineTo(p);
            }
        }
    }
    return path;
}
