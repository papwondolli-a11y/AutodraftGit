#ifndef RECTANGLETOOL_H
#define RECTANGLETOOL_H

#include "abstracttool.h"
#include "myvector.h"

#include <QPointF>
#include <QLineF>
#include <QPainterPath>
#include <QString>
#include <QList>
#include <QPen>
#include <vector>

class QGraphicsItem;

// ─────────────────────────────────────────────────────────────────────────
// RectangleTool — "그리기" 탭의 사각형(RECTANGLE) 툴
//
// 흐름
//   1) 툴을 켜면 RectangleDialog(사각형 그리기 설정창)가 뜬다.
//        X 크기 / Y 크기 / R값 + 필렛할 모서리(전체·좌상·좌하·우상·우하)
//        중심선 여부 / 사각형 레이어
//   2) 확인 → 마우스를 따라 사각형 미리보기(고스트)가 움직인다.
//      클릭(또는 좌표 입력)한 점이 사각형의 "중심"이 된다.
//   3) 배치 후에도 같은 설정으로 계속 배치할 수 있고, Enter/Esc/우클릭으로 끝낸다.
//
// 결과물
//   - 사각형 외곽선 : 설정창의 "생성 객체" 선택에 따라
//        폴리라인 → 닫힌 폴리라인 1개 (필렛 모서리는 90° bulge 호)
//        라인     → LINE 4개 + 필렛 모서리마다 90° ARC 1개
//   - 중심선(선택)  : 가로·세로 LineItem 2개, 도면설정의 전역 중심선 레이어에 들어간다
//                     (지정이 없으면 현재 레이어). 사각형 밖으로 조금 튀어나오게 그린다.
// ─────────────────────────────────────────────────────────────────────────
class RectangleTool : public AbstractTool {
    Q_OBJECT
public:
    explicit RectangleTool(QObject *parent = nullptr);
    ~RectangleTool();

    void activate(MyGraphicsScene *scene) override;
    void deactivate() override;

    bool processCommand(const QString &command) override;
    void mousePress(QPointF pos, Qt::MouseButton button) override;
    void mouseMove(QPointF pos) override;
    void keyPress(QKeyEvent *event) override;

    // 필렛 사각형 꼭짓점·bulge 계산 (외부에서도 재사용할 수 있게 static)
    //   center      : 사각형 중심
    //   w, h        : 가로(X)·세로(Y) 크기
    //   rTL,rTR,rBR,rBL : 좌상·우상·우하·좌하 모서리 반지름 (0 이면 직각)
    //   bulges      : [출력] 각 꼭짓점에서 다음 꼭짓점으로 가는 구간의 bulge
    //   반환값       : 왼쪽 위에서 시작해 시계 방향으로 도는 꼭짓점 목록 (Y 위쪽 + 좌표계)
    static std::vector<MyVector> computeRoundedRect(const QPointF &center, double w, double h,
                                                    double rTL, double rTR, double rBR, double rBL,
                                                    std::vector<double> &bulges);

private slots:
    // 설정창에서 취소했을 때 이벤트 루프로 미뤄 툴을 끝낸다
    // (activate() 시점에는 toolFinished 가 아직 연결 전이라 바로 emit 하면 무시됨)
    void finishDeferred();

private:
    void showPositionPrompt();
    // 클릭/입력한 중심점에 사각형(+중심선)을 실제로 만들어 Undo 스택에 넣는다
    void placeRectangle(const QPointF &center);
    // 외곽선 생성 — 폴리라인 방식: 닫힌 폴리라인 1개 (필렛은 bulge 호)
    void createOutlineAsPolyline(const QPointF &center, const QString &layerName,
                                 const QPen &pen, QList<QGraphicsItem *> &created);
    // 외곽선 생성 — 라인 방식: LINE 4개 + 필렛 모서리마다 ARC 1개
    void createOutlineAsLines(const QPointF &center, const QString &layerName,
                              const QPen &pen, QList<QGraphicsItem *> &created);
    // 생성한 아이템에 레이어를 지정하고 레이어 폴더 밑에 넣은 뒤 created 목록에 추가
    void addToLayer(QGraphicsItem *item, const QString &layerName,
                    QList<QGraphicsItem *> &created);
    // 마우스 위치를 중심으로 하는 미리보기 경로를 갱신한다
    void updateGhost(const QPointF &center);
    // 미리보기용 경로 (외곽선 + 중심선)
    QPainterPath buildPreviewPath(const QPointF &center) const;
    // 모서리별 실제 반지름 (체크 안 된 모서리는 0)
    void cornerRadii(double &rTL, double &rTR, double &rBR, double &rBL) const;
    // 중심선 두 줄(가로/세로) 계산 — 사각형 밖으로 m_centerExt 만큼 연장
    QLineF horizontalCenterLine(const QPointF &center) const;
    QLineF verticalCenterLine(const QPointF &center) const;
    double centerlineExtension() const;
    void   endTool();

    // ── 설정값 (대화상자에서 받음) ──────────────────────────
    double  m_sizeX;          // X 크기
    double  m_sizeY;          // Y 크기
    double  m_radius;         // R값
    bool    m_filletTL;       // 좌상 필렛
    bool    m_filletBL;       // 좌하 필렛
    bool    m_filletTR;       // 우상 필렛
    bool    m_filletBR;       // 우하 필렛
    bool    m_centerline;     // 중심선 생성 여부
    QString m_layerName;      // 사각형 레이어 (빈 문자열 = 현재 레이어)
    bool    m_useLines;       // true = 라인+호로 생성, false = 폴리라인으로 생성

    QPointF m_currentPos;     // 현재 마우스 위치 (스냅 적용)
    bool    m_cancelled;      // 설정창에서 취소됨 → 입력 무시하고 종료 대기
};

#endif // RECTANGLETOOL_H
