#ifndef PARTSYMMETRY_H
#define PARTSYMMETRY_H

#include <QList>
#include <QPointF>
#include <QString>
#include <QStringList>
#include <QTransform>

class IAppContext;
class MyGraphicsScene;

// ─────────────────────────────────────────────────────────────────────────────
// PartSymmetry — 부품 대칭 편집 (2026-12-05, 사용자 요청: 좌우·상하 대칭 부품에서 한쪽에 넣은 R·구멍이
//   반대쪽에도 같은 값으로 들어가게)
//
//   대칭은 뷰가 아니라 부품(판 묶음 A)의 속성 — 3D 대칭면:
//   · X = 좌우 (정면 외형의 세로 대칭면, 도면 X = 일정)   → 정면도·평면도 좌우
//   · Y = 상하 (정면 외형의 가로 대칭면, 도면 Y = 일정)   → 정면도·측면도 상하
//   · Z = 앞뒤 (깊이 가운데, Z = 일정)                     → 평면도 상하·측면도 좌우
//   기록 = 판 A 의 props SymX / SymY (판 기준점 a0 에서 잰 대칭면 위치 — MOVE 로 판을 옮겨도 따라감), SymZ (깊이).
//   없으면 꺼짐.
//
//   1단계: 정면 모서리 R (EdgeFillet::fromViewLines) — 거울 자리 꼭짓점에도 같은 R 기록을 만들고 두 기록에
//   SymGroup(같은 UUID) 을 붙인다. 한쪽 호를 지우면 짝도 지워지고, R 값을 바꾸면 양쪽이 바뀐다.
//   대칭면 위(거울 자리가 같은 곳)는 하나만.
// ─────────────────────────────────────────────────────────────────────────────
class PartSymmetry {
public:
    enum Axis { AxisX = 0, AxisY = 1, AxisZ = 2 };

    struct Planes {
        bool x = false, y = false, z = false;
        double xc = 0.0, yc = 0.0, zc = 0.0;    // 도면 X·Y (절대), 깊이 Z
        bool any() const { return x || y || z; }
    };

    // 거울 자리 하나: 점 + 사분면 부호 뒤집기 (X 대칭 = sx −1, Y 대칭 = sy −1)
    struct Mirror {
        QPointF pt;
        int sx = 1, sy = 1;
    };

    // 측면도·평면도(판 뷰) 꼭짓점의 거울 자리 하나 (3단계, 2026-12-05)
    //   판 뷰 좌표: s = 뷰 가로(u) 방향, z = 부품 깊이, w = 모서리가 뻗은 법선(n) 방향 (판 기준점 a0 에서)
    //   정면 대칭면(X·Y)은 정면 도면에서 u·n 을 ±로 바꾸고, 앞뒤(Z)는 z 를 뒤집음
    struct ViewMirror {
        int eu = 1, en = 1;      // u·n 방향 부호 (거울이 u 를 뒤집으면 −1)
        double ku = 0.0, kn = 0.0;   // s' = ku + eu·s, w' = kn + en·w
        bool zflip = false;      // z' = 2·zc − z
        double zc = 0.0;
    };

    // 판 묶음 A 의 켜진 대칭면 (B 판 UUID 를 줘도 A 로 찾아감)
    static Planes planesOf(MyGraphicsScene *scene, const QString &plate);
    // 대칭면 axis 로 이 부품이 실제 대칭인가 — center = 찾은 대칭면 위치 (X·Y = 도면 절대, Z = 깊이)
    //   정면 외형(A ∪ 합친 판 − 뺀 판)을 거울로 뒤집어 겹쳐 본다. Z 는 묶음 판마다 깊이 범위가 가운데 기준 대칭인지
    static bool detect(MyGraphicsScene *scene, const QString &plate, Axis axis, double &center, QString *why = nullptr);
    // 대칭면 켜기/끄기 (켤 때 detect 로 확인, 실패하면 why). undo 한 단계
    static bool set(IAppContext *ctx, MyGraphicsScene *scene, const QString &plate, Axis axis, bool on,
                    QString *why = nullptr);
    // 정면(도면 X, Y) 점 pt 의 거울 자리들 (X·Y 면만, 대칭면 위라 같은 자리는 뺌)
    static QList<Mirror> frontMirrors(const Planes &pl, const QPointF &pt);
    // 판 뷰(법선 n, 가로 u, 판 기준점 a0)에서 켜진 대칭면 조합마다의 거울 자리 (X, Y, Z 와 그 조합).
    //   뷰에서 모서리 방향이 바뀌는 조합(비스듬한 보조 투상도 등)은 뺌
    static QList<ViewMirror> viewMirrors(const Planes &pl, const QPointF &a0, const QPointF &n, const QPointF &u);
    // 뷰 좌표 (s, z, w0~w1, 사분면 ds·dz) 의 거울 자리
    static void mirrorView(const ViewMirror &m, double s, double z, double w0, double w1, int ds, int dz, double &s2,
                           double &z2, double &w02, double &w12, int &ds2, int &dz2);
    // 뷰 도면 점 → 거울 자리 도면 점 변환 (뷰 기준점 center, P = center + u·s − n·z). 미리보기용
    static QTransform viewTransform(const ViewMirror &m, const QPointF &center, const QPointF &n, const QPointF &u);
    // 대칭 묶음 SymGroup 이 같은 다른 기록들 (자기 자신 제외)
    static QStringList partners(MyGraphicsScene *scene, const QString &recordUuid);
    static QString axisName(Axis axis);
};

#endif // PARTSYMMETRY_H
