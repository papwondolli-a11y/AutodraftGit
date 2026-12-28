#include "revolvesymmetry.h"
#include "viewedits.h"
#include "projectionview.h"
#include "commanddock.h"
#include "hatchitem.h"
#include "iappcontext.h"
#include "mechpartdata.h"
#include "mygraphicsscene.h"
#include "revolveprofile.h"
#include "scenesymbolregistry.h"
#include <QAction>
#include <QCursor>
#include <QGraphicsItem>
#include <QMenu>
#include <QPainterPath>
#include <QUndoStack>
#include <QtMath>
#include <cmath>

namespace {
const char *kSymX = "RevSymX";
const char *kSymXc = "RevSymXc";
const char *kSymY = "RevSymY";

bool isHatchRevolve(const SymbolInfo &info)
{
    return info.type == QLatin1String("MechRevolve") &&
           info.props.value(QStringLiteral("Source")).toString() != QLatin1String("area");
}

// 축: 기준점 a0 (ox, oy), 방향 u, 왼쪽 법선 n
void axisOf(const SymbolInfo &info, QPointF &a0, QPointF &u, QPointF &n)
{
    const double ang = qDegreesToRadians(info.props.value(QStringLiteral("angleDeg")).toDouble());
    a0 = QPointF(info.props.value(QStringLiteral("ox")).toDouble(), info.props.value(QStringLiteral("oy")).toDouble());
    u = QPointF(std::cos(ang), std::sin(ang));
    n = QPointF(-std::sin(ang), std::cos(ang));
}

// 점 q 를 지나고 법선이 m 인 직선(면)에 대한 거울 변환
QTransform reflection(const QPointF &q, const QPointF &m)
{
    const double k = 2.0 * (q.x() * m.x() + q.y() * m.y());
    return QTransform(1.0 - 2.0 * m.x() * m.x(), -2.0 * m.x() * m.y(),
                      -2.0 * m.x() * m.y(), 1.0 - 2.0 * m.y() * m.y(),
                      k * m.x(), k * m.y());
}

double pathArea(const QPainterPath &p)
{
    double sum = 0.0;
    const QList<QPolygonF> polys = p.simplified().toSubpathPolygons();
    for (int i = 0; i < polys.size(); ++i) {
        const QPolygonF &q = polys.at(i);
        double a = 0.0;
        for (int k = 0; k < q.size(); ++k) {
            const QPointF &s = q.at(k), &e = q.at((k + 1) % q.size());
            a += s.x() * e.y() - e.x() * s.y();
        }
        sum += std::fabs(a) / 2.0;
    }
    return sum;
}

bool sameTransform(const QTransform &a, const QTransform &b)
{
    return std::fabs(a.m11() - b.m11()) < 1e-9 && std::fabs(a.m12() - b.m12()) < 1e-9 &&
           std::fabs(a.m21() - b.m21()) < 1e-9 && std::fabs(a.m22() - b.m22()) < 1e-9 &&
           std::fabs(a.dx() - b.dx()) < 1e-6 && std::fabs(a.dy() - b.dy()) < 1e-6;
}

void showMessage(IAppContext *ctx, const QString &msg, bool ok)
{
    if (!ctx)
        return;
    if (ctx->commandDock())
        ctx->commandDock()->logMessage(msg, ok ? CommandDock::Info : CommandDock::Warning);
    ctx->showStatusText(msg);
}
} // namespace

QString RevolveSymmetry::axisName(Axis axis)
{
    return axis == AxisX ? QObject::tr("좌우") : QObject::tr("상하");
}

QString RevolveSymmetry::partAt(MyGraphicsScene *scene, const QPointF &pos)
{
    if (!scene)
        return QString();
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const QList<QGraphicsItem *> items = scene->items(pos, Qt::IntersectsItemBoundingRect);
    for (int i = 0; i < items.size(); ++i) {
        HatchItem *h = dynamic_cast<HatchItem *>(items.at(i));
        if (!h || !h->isVisible())
            continue;
        const QString uuid = h->data(MECH_DATA_PART_ID).toString();
        if (uuid.isEmpty() || !reg->hasSymbol(uuid) || !isHatchRevolve(reg->symbolInfo(uuid)))
            continue;
        const QPainterPath area = h->sceneTransform().map(h->geometryPath());
        if (area.contains(pos))
            return uuid;
    }
    return QString();
}

bool RevolveSymmetry::isOn(MyGraphicsScene *scene, const QString &uuid, Axis axis)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(uuid))
        return false;
    const SymbolInfo info = scene->symbolRegistry()->symbolInfo(uuid);
    return info.props.value(QLatin1String(axis == AxisX ? kSymX : kSymY)).toBool();
}

bool RevolveSymmetry::detectX(MyGraphicsScene *scene, const QString &uuid, double &center, QString *why)
{
    QList<QPainterPath> paths;
    QPointF ref;
    if (!scene || !RevolveProfile::partPaths(scene, uuid, paths, ref) || paths.isEmpty()) {
        if (why)
            *why = QObject::tr("회전체 단면을 찾지 못했습니다.");
        return false;
    }
    const SymbolInfo info = scene->symbolRegistry()->symbolInfo(uuid);
    QPointF a0, u, n;
    axisOf(info, a0, u, n);
    QPainterPath all;
    for (int i = 0; i < paths.size(); ++i) {
        QPainterPath p = paths.at(i);
        p.setFillRule(Qt::OddEvenFill);
        all = all.isEmpty() ? p : all.united(p);
    }
    // 축 방향 범위의 가운데 = 대칭면 후보
    double sMin = 1e300, sMax = -1e300;
    const QList<QPolygonF> polys = all.toSubpathPolygons();
    for (int i = 0; i < polys.size(); ++i)
        for (int k = 0; k < polys.at(i).size(); ++k) {
            const QPointF d = polys.at(i).at(k) - a0;
            const double s = d.x() * u.x() + d.y() * u.y();
            sMin = std::min(sMin, s);
            sMax = std::max(sMax, s);
        }
    if (sMax <= sMin) {
        if (why)
            *why = QObject::tr("회전체 단면을 찾지 못했습니다.");
        return false;
    }
    center = (sMin + sMax) / 2.0;
    const QPainterPath mirrored = reflection(a0 + u * center, u).map(all);
    const double area = pathArea(all);
    const double diff = pathArea(all.subtracted(mirrored)) + pathArea(mirrored.subtracted(all));
    if (diff > area * 1e-3 + 1e-2) {
        if (why)
            *why = QObject::tr("좌우 대칭이 아닙니다 — 단면을 축 방향 가운데로 뒤집어 겹치면 %1 mm² 가 어긋납니다.")
                       .arg(diff, 0, 'f', 2);
        return false;
    }
    return true;
}

bool RevolveSymmetry::set(IAppContext *ctx, MyGraphicsScene *scene, const QString &uuid, Axis axis, bool on,
                          QString *why)
{
    if (!scene || !scene->symbolRegistry()->hasSymbol(uuid))
        return false;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    const SymbolInfo oldInfo = reg->symbolInfo(uuid);
    SymbolInfo info = oldInfo;
    if (axis == AxisX) {
        if (on) {
            double c = 0.0;
            if (!detectX(scene, uuid, c, why))
                return false;
            info.props[QLatin1String(kSymX)] = true;
            info.props[QLatin1String(kSymXc)] = c;
        } else {
            info.props.remove(QLatin1String(kSymX));
            info.props.remove(QLatin1String(kSymXc));
        }
    } else {
        // 상하(회전축)는 회전체라면 늘 대칭 — 판별 없이 켬 (단면에 그린 키홈 등 한쪽 표시는 그대로 둠)
        if (on)
            info.props[QLatin1String(kSymY)] = true;
        else
            info.props.remove(QLatin1String(kSymY));
    }
    if (ctx && ctx->undoStack())
        ctx->undoStack()->push(new UpdateRegistryCommand(reg, uuid, oldInfo, info));
    else
        reg->registerSymbol(uuid, info);
    return true;
}

QList<QTransform> RevolveSymmetry::mirrorsOf(MyGraphicsScene *scene, const QStringList &uuids)
{
    QList<QTransform> out;
    if (!scene)
        return out;
    SceneSymbolRegistry *reg = scene->symbolRegistry();
    for (int i = 0; i < uuids.size(); ++i) {
        if (!reg->hasSymbol(uuids.at(i)))
            continue;
        const SymbolInfo info = reg->symbolInfo(uuids.at(i));
        if (!isHatchRevolve(info))
            continue;
        const bool sx = info.props.value(QLatin1String(kSymX)).toBool();
        const bool sy = info.props.value(QLatin1String(kSymY)).toBool();
        if (!sx && !sy)
            continue;
        QPointF a0, u, n;
        axisOf(info, a0, u, n);
        QList<QTransform> ts;
        const QTransform tx = reflection(a0 + u * info.props.value(QLatin1String(kSymXc)).toDouble(), u);
        const QTransform ty = reflection(a0, n);
        if (sx) ts << tx;
        if (sy) ts << ty;
        if (sx && sy) ts << tx * ty;
        for (int k = 0; k < ts.size(); ++k) {
            bool dup = false;
            for (int j = 0; j < out.size() && !dup; ++j)
                dup = sameTransform(out.at(j), ts.at(k));
            if (!dup)
                out << ts.at(k);
        }
    }
    return out;
}

bool RevolveSymmetry::execContextMenu(IAppContext *ctx, MyGraphicsScene *scene, const QPointF &pos)
{
    const QString uuid = partAt(scene, pos);
    if (uuid.isEmpty())
        return false;
    const SymbolInfo info = scene->symbolRegistry()->symbolInfo(uuid);
    QMenu menu;
    menu.addSection(info.name);
    QMenu *sym = menu.addMenu(QObject::tr("대칭 편집"));
    QAction *actX = sym->addAction(QObject::tr("좌우 대칭 (X)"));
    QAction *actY = sym->addAction(QObject::tr("상하 대칭 (Y, 회전축)"));
    actX->setCheckable(true);
    actY->setCheckable(true);
    actX->setChecked(isOn(scene, uuid, AxisX));
    actY->setChecked(isOn(scene, uuid, AxisY));
    sym->addSeparator();
    QAction *off = sym->addAction(QObject::tr("대칭 끄기"));
    off->setEnabled(actX->isChecked() || actY->isChecked());
    // 정면 단면의 숨은선 끄기·켜기 (2026-12-28)
    QAction *frontHide = nullptr, *frontShow = nullptr;
    ProjectionView::addFrontHiddenActions(menu, scene, uuid, frontHide, frontShow);
    QAction *chosen = menu.exec(QCursor::pos());
    if (!chosen || ViewEdits::execAction(ctx, scene, chosen))
        return true;
    if (chosen == frontHide || chosen == frontShow) {
        ProjectionView::setFrontHidden(ctx, scene, uuid, chosen == frontShow);
        return true;
    }
    if (chosen == off) {
        QUndoStack *undo = ctx ? ctx->undoStack() : nullptr;
        if (undo)
            undo->beginMacro(QObject::tr("대칭 끄기"));
        set(ctx, scene, uuid, AxisX, false);
        set(ctx, scene, uuid, AxisY, false);
        if (undo)
            undo->endMacro();
        showMessage(ctx, QObject::tr("대칭 편집을 껐습니다."), true);
        return true;
    }
    const Axis axis = chosen == actX ? AxisX : AxisY;
    const bool turnOn = chosen->isChecked();
    QString why;
    if (set(ctx, scene, uuid, axis, turnOn, &why))
        showMessage(ctx,
                    turnOn ? QObject::tr("%1 대칭 켬 — 단면 모서리 R·C 가 거울 자리에도 들어갑니다").arg(axisName(axis))
                           : QObject::tr("%1 대칭 끔").arg(axisName(axis)),
                    true);
    else
        showMessage(ctx, why.isEmpty() ? QObject::tr("대칭면을 설정하지 못했습니다.") : why, false);
    return true;
}
