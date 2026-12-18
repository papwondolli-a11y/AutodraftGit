#ifndef REVOLVESYMMETRY_H
#define REVOLVESYMMETRY_H

#include <QList>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QTransform>

class IAppContext;
class MyGraphicsScene;

// ─────────────────────────────────────────────────────────────────────────────
// RevolveSymmetry — 회전체 단면 대칭 편집 (2026-12-17, 사용자 요청: 판 단면도처럼 오른쪽 클릭에서 좌우·상하 대칭)
//
//   해칭 방식 회전체(MechRevolve, 평행축기어 포함)의 단면(해칭) 위에서 오른쪽 클릭 → [대칭 편집]
//   · 좌우 대칭 (X) : 축 방향 가운데의 축에 수직인 면 (예: 기어 이폭 가운데) — 켤 때 단면이 실제로 좌우 대칭인지 확인
//   · 상하 대칭 (Y) : 회전축 (단면 위·아래 반쪽)
//   켜져 있으면 FILLET·CHAMFER 가 단면 모서리 하나를 다듬을 때 거울 자리 모서리에도 같은 값으로 넣는다.
//   기록 = 부품 props RevSymX(bool), RevSymXc(축 기준점 ox,oy 에서 축 방향으로 잰 대칭면 위치), RevSymY(bool)
// ─────────────────────────────────────────────────────────────────────────────
class RevolveSymmetry {
public:
    enum Axis { AxisX = 0, AxisY = 1 };

    // pos 에 단면(해칭)이 있는 해칭 방식 회전체 UUID (없으면 빈 문자열)
    static QString partAt(MyGraphicsScene *scene, const QPointF &pos);
    // 오른쪽 클릭 메뉴 [대칭 편집] — 회전체 단면 위가 아니면 false (메뉴를 띄우지 않음)
    static bool execContextMenu(IAppContext *ctx, MyGraphicsScene *scene, const QPointF &pos);
    // 대칭면 켜기/끄기 (좌우는 켤 때 판별, 실패하면 why). undo 한 단계
    static bool set(IAppContext *ctx, MyGraphicsScene *scene, const QString &uuid, Axis axis, bool on,
                    QString *why = nullptr);
    static bool isOn(MyGraphicsScene *scene, const QString &uuid, Axis axis);
    // 좌우 대칭면 판별: 단면을 축 방향 가운데로 뒤집어 겹쳐 봄 — center = 대칭면 위치 (ox,oy 에서 축 방향)
    static bool detectX(MyGraphicsScene *scene, const QString &uuid, double &center, QString *why = nullptr);
    // area(도면 영역)에 단면이 걸친, 대칭이 켜진 회전체들의 거울 변환 (좌우, 상하, 둘 다) — 같은 변환은 한 번만
    static QList<QTransform> mirrorsNear(MyGraphicsScene *scene, const QRectF &area);
    static QString axisName(Axis axis);
};

#endif // REVOLVESYMMETRY_H
