#ifndef PLACEPARTTOOL_H
#define PLACEPARTTOOL_H

#include "abstracttool.h"
#include "partplacement.h"

#include <QLineF>
#include <QList>
#include <QPainterPath>
#include <QPointF>
#include <QString>
#include <QStringList>

// ─────────────────────────────────────────────────────────────────────────────
// PlacePartTool — 부품 배치 (메뉴 3D 기계용 > 부품 배치, 명령 place3d) — 조립 1단계
//
//   ① 배치할 부품(축·베어링·단면 회전체)을 클릭 → ② 모양 고스트가 마우스를 따라옴 → ③ 클릭(또는 좌표 입력)한 점에 놓음
//   · B : 기준점 바꾸기 (1구간 중앙 → 2구간 중앙 → … 축선 위 구간 중앙점을 차례로. 베어링·회전체는 가운데 하나)
//   · F : 뒤집기 (축 방향 좌우 반전)
//   · 스냅(중심선·끝점 등)은 일반 그리기와 같음. 놓은 뒤에도 같은 부품을 계속 놓을 수 있고 Enter/Esc/오른쪽 클릭으로 끝.
//   · 조립 3단계 맞춤: 놓인 축선 가까이 오면 축선 높이에 붙고(축선 맞춤), 그 축선의 턱 면(축 단·베어링 옆면·하우징 벽 면)
//     가까이 오면 부품 끝면이 그 면에 붙는다(턱 붙임). 턱에 붙은 상태에서 숫자만 입력하면 그 면에서 그만큼 띄워 놓는다.
//   단면 정면도 기초 하우징(가운데 기준 대칭 돌출)에 놓으면 깊이는 자동으로 Z 0(하우징 깊이 가운데).
//   판형 부품(단독 돌출 판, 2026-12-02): 기준점(B) = 외곽 상자의 왼쪽 아래 → 오른쪽 아래 → 가운데 → 왼쪽 위 → 오른쪽 위,
//     F = 좌우 뒤집기. 다른 판(하우징)의 세로 변·가로 변 가까이 오면 상자 변이 그 면에 붙고(면 맞춤),
//     붙은 상태에서 숫자만 입력하면 그 면에서 그만큼 띄워 놓는다. 깊이(Z)는 원본 그대로.
//   원기둥 부품(2026-12-05): 판형처럼 외곽 상자(길이 × 지름) 기준점(B) = 가운데 → 왼쪽 아래 → 오른쪽 아래 → 왼쪽 위
//     → 오른쪽 위 → 왼쪽 끝 중심 → 오른쪽 끝 중심, 다른 판의 세로·가로 변에 상자 변이 붙는 면 맞춤 + 숫자 = 띄울 거리.
//     회전체 맞춤(축선·턱 면)이 먼저이고, 축선에 붙으면 세로 변(X)만, 턱에 붙으면 가로 변(Y)만 판 면에 맞춘다.
//     깊이(Z)·하우징 구멍은 회전체 배치 그대로.
//   실제 기록·선·3D 는 PartPlacement 가 처리한다.
// ─────────────────────────────────────────────────────────────────────────────
class PlacePartTool : public AbstractTool {
    Q_OBJECT
public:
    explicit PlacePartTool(QObject *parent = nullptr);

    void activate(MyGraphicsScene *scene) override;
    void deactivate() override;
    void mousePress(QPointF pos, Qt::MouseButton button) override;
    void mouseMove(QPointF pos) override;
    void keyPress(QKeyEvent *event) override;
    bool processCommand(const QString &command) override;

private:
    enum State { PickPart, Place };

    void showPrompt();
    void finishTool();
    QPointF snapped(const QPointF &pos) const;
    // 마우스(기준점) 위치 → 축 왼쪽 끝면 중심 (놓을 자리)
    QPointF originFor(const QPointF &basePos) const;
    void updateGhost(const QPointF &basePos);
    void placeAt(const QPointF &basePos);
    QString baseName() const;
    // 왼쪽 끝 중심(원점)에서 현재 기준점(고른 구간 중앙)까지 축 방향 거리 — 뒤집으면 L - 중앙
    double baseOffset() const;
    // 조립 맞춤: 축선 맞춤·턱 붙임을 적용한 기준점 (맞춤 상태는 m_axisSnap/m_face* 에 남김)
    QPointF assemblySnap(const QPointF &basePos);
    // 축선·턱 면 후보 다시 읽기 (부품을 고른 뒤·놓은 뒤)
    void reloadSnapTargets();
    // 원점(왼쪽 끝 중심) → 기준점 (originFor 의 반대)
    QPointF baseFor(const QPointF &origin) const;
    // 판형 부품: 현재 기준점의 원점(상자 왼쪽 아래)에서의 위치
    QPointF prismOffset() const;
    // 판형 부품 면 맞춤: 상자 왼쪽·오른쪽 변을 세로 변에, 아래·위 변을 가로 변에 붙인 기준점 (상태는 m_xSnap/m_ySnap…)
    QPointF prismSnap(const QPointF &basePos);
    // 상자(왼쪽 아래 lb, 폭 m_length × 높이 m_height) 면 맞춤 — allowX/allowY 로 붙일 방향을 제한, 붙으면 lb 를 고침
    //   (상태는 m_xSnap/m_ySnap/m_xFace/m_yFace/m_xLeft/m_yBottom)
    void boxSnap(QPointF &lb, bool allowX, bool allowY);
    // 원기둥: 원점(왼쪽 끝 중심) − 이 값 = 상자 왼쪽 아래 (= 반지름만큼 아래)
    QPointF cylinderBoxShift() const { return QPointF(0.0, m_height * 0.5); }
    // 상자 기준점(m_baseOffsets)을 쓰는 부품인가 (판형·원기둥)
    bool usesBoxBase() const { return m_isPrism || m_isCylinder; }
    // 깊이(Z) 안내 글자 ("가운데에서 0" 등)
    QString depthText() const;

    State m_state = PickPart;
    QString m_part;            // 고른 원본 축 UUID
    QString m_partName;
    double m_length = 0.0;     // 축 길이
    int m_base = 0;            // 기준점 = 몇 번째 구간 중앙 (0~)
    QList<double> m_segCenters;   // 구간 중앙 (왼쪽 끝에서 거리, 뒤집지 않은 상태)
    QList<double> m_segDiameters; // 구간 지름 (안내문용, 0 = 축 아님)
    bool m_flip = false;       // 뒤집기
    QPainterPath m_ghost[2];   // 고스트 (왼쪽 끝 중심 = 0,0) — [0] 그대로, [1] 뒤집기 (한 번만 만들어 평행이동)
    QPointF m_lastPos;
    bool m_isShaft = true;     // 축이면 하우징 구멍 설정창

    // 조립 맞춤 후보 (reloadSnapTargets)
    QList<double> m_axes;              // 놓인 축선 Y
    QList<QList<double>> m_axisFaces;  // 축선마다 턱 면 X
    // 마지막 맞춤 상태
    bool m_axisSnap = false;
    bool m_faceSnap = false;
    double m_face = 0.0;       // 붙은 턱 면 X
    bool m_faceLeft = true;    // 부품의 왼쪽 끝면이 붙었나 (false = 오른쪽 끝면)
    QPointF m_lastOrigin;      // 마지막 맞춤 뒤 원점

    // ── 판형 부품 (2026-12-02) ── 원점 = 놓은 외곽 상자의 왼쪽 아래, m_length = 상자 폭
    bool m_isPrism = false;
    double m_height = 0.0;             // 상자 높이
    QList<QPointF> m_baseOffsets;      // 기준점 후보 (원점에서) — 왼쪽 아래·오른쪽 아래·가운데·왼쪽 위·오른쪽 위
    QStringList m_baseNames;
    QList<QLineF> m_vEdges, m_hEdges;  // 면 맞춤 후보 (다른 판의 세로 변·가로 변)
    bool m_xSnap = false, m_ySnap = false;
    double m_xFace = 0.0, m_yFace = 0.0;   // 붙은 세로 변 X · 가로 변 Y
    bool m_xLeft = true;               // 상자 왼쪽 변이 붙었나 (false = 오른쪽 변)
    bool m_yBottom = true;             // 상자 아래 변이 붙었나 (false = 위 변)

    // ── 원기둥 부품 (2026-12-05) ── 판형처럼 상자 기준점·면 맞춤. 원점은 회전체 그대로 왼쪽 끝 중심이고
    //    m_baseOffsets 는 그 원점에서 잰 기준점, m_height = 지름 (상자 = 길이 × 지름)
    bool m_isCylinder = false;

    // ── 배치 깊이 Z (회전체, 2026-12-03) ── Z 로 기준·값을 물음 (0 = 묻지 않음, 1 = 기준, 2 = 값)
    PartPlacement::DepthSpec m_depth;
    int m_depthAsk = 0;
};

// ─────────────────────────────────────────────────────────────────────────────
// PlacePartHideTool — 배치된 부품 안보이기 (메뉴 3D 기계용, 명령 place3dhide)
//   배치된 부품의 선을 클릭하면 그 배치를 화면에서 감춘다 (여러 번, Enter/Esc 끝). [모두(A)] = 전부 감춤.
//   기록은 남아 하우징 구멍·3D 는 그대로이고, 숨김 상태는 파일에 저장된다.
// ─────────────────────────────────────────────────────────────────────────────
class PlacePartHideTool : public AbstractTool {
    Q_OBJECT
public:
    explicit PlacePartHideTool(QObject *parent = nullptr);
    void activate(MyGraphicsScene *scene) override;
    void deactivate() override;
    void mousePress(QPointF pos, Qt::MouseButton button) override;
    void keyPress(QKeyEvent *event) override;
    bool processCommand(const QString &command) override;

private:
    void showPrompt();
    void finishTool();
    // 클릭 위치의 배치 (선 위·화면 5픽셀 근처). 못 찾으면 빈 문자열
    QString pickPlacement(const QPointF &pos);
};

// ─────────────────────────────────────────────────────────────────────────────
// PlacePartShowTool — 배치된 부품 보이기 (메뉴 3D 기계용, 명령 place3dshow)
//   숨긴 배치 목록에서 골라 다시 보인다 (하나뿐이면 바로, 여러 개면 "모두" + 하나씩).
// ─────────────────────────────────────────────────────────────────────────────
class PlacePartShowTool : public AbstractTool {
    Q_OBJECT
public:
    explicit PlacePartShowTool(QObject *parent = nullptr);
    void activate(MyGraphicsScene *scene) override;

private slots:
    void runNow();
};

#endif // PLACEPARTTOOL_H
