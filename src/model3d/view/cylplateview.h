#ifndef CYLPLATEVIEW_H
#define CYLPLATEVIEW_H

#include "extrudefeature.h"
#include "projectionview.h"
#include "revolveprofile.h"
#include <QList>
#include <QPointF>
#include <QString>

class MyGraphicsScene;

// ─────────────────────────────────────────────────────────────────────────────
// CylPlateView — 판을 합친(뺀) 원기둥의 투상도 선 (2026-12-27)
//
//   부품 합치기에서 A = 단면 원기둥, B = 판형 배치이면 합친 판은 배치 기록(CylInto)에만 있어서
//   예전 투상도에는 원기둥만 나왔다. 여기서는 최종 입체
//        (원기둥 ∪ 합친 판들) − 뺀 판들
//   의 모서리 후보(원기둥 원·윤곽, 판 모서리, 원기둥 면과 판 면이 만나는 선)를 3D 로 만들고,
//   점마다 ① 진짜 모서리인가(둘레 16 방향 재료) ② 보는 쪽 시선이 재료를 지나는가를 보아
//   실선 / 숨은선 / 없음 구간으로 나눠 투상한다.
//
//   부품 좌표: x = 축 방향(축 시작 = 0), y = 정면도 위쪽, z = 정면도 앞(보는 쪽). 원기둥 축 = y 0, z 0.
// ─────────────────────────────────────────────────────────────────────────────
class CylPlateView
{
public:
    // 이 회전체에 합친·뺀 판이 있고 이 투상(좌·우측면도, 평면도)을 여기서 그리는가
    static bool applies(MyGraphicsScene *scene, const QString &uuid, int kind);

    // 투상도 선·원·호 (숨은선 포함). loops = 원기둥 단면, a0·angleDeg = 축 시작점·축 방향,
    //   noChamfer = 측면도에 모따기선을 그리지 않음
    static ProjDrawing build(MyGraphicsScene *scene, const QString &uuid, const QList<RevolveLoop> &loops, int kind,
                             const QPointF &a0, double angleDeg, double param, bool noChamfer);
};

#endif // CYLPLATEVIEW_H
