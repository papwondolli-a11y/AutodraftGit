#ifndef MYGRAPHICSVIEW_H
#define MYGRAPHICSVIEW_H

#include <QGraphicsView>
#include <QTimer>

class CanvasViewport;
class GhostOverlay;

class MyGraphicsView : public QGraphicsView {
  Q_OBJECT
public:
  explicit MyGraphicsView(QWidget *parent = nullptr);
  void setupBottomLeftOrigin();
  void updateTheme(class ThemeManager *tm);
  void setCustomCrossCursor();
  void applyArrowCursorOutside();
  void zoomAll();
  void zoomExtend();
  void zoomWindow(const QRectF &rect);
  void zoomToRect(const QRectF &rect);

  // 고스트 라인/패스/픽스맵, 스냅 마커, 선택 박스, 대시 사각형을 그리는 투명
  // 오버레이 위젯. QGraphicsScene/QGraphicsView를 전혀 건드리지 않고 이
  // 위젯만 갱신되므로 도면 크기와 무관하게 항상 가볍다.
  GhostOverlay *ghostOverlay() const { return m_ghostOverlay; }

  // [신규] 분리/도킹 시 OpenGL 컨텍스트 소멸을 방지하고 m_ghostOverlay를 안전하게 보존하며 뷰포트를 재연결
  void recreateOpenGLViewport();

  // [AI get_context] 도면 화면 위에서 마지막으로 있던 커서 / 마지막 왼쪽 클릭 위치
  // (씬 = 도면 좌표, mm). 사용자가 Claude 창에 입력하는 동안에도 값이 남아 있다.
  bool hasLastCursor() const { return m_hasLastCursor; }
  QPointF lastCursorScenePos() const { return m_lastCursorScenePos; }
  bool hasLastClick() const { return m_hasLastClick; }
  QPointF lastClickScenePos() const { return m_lastClickScenePos; }

  // 도면을 실제로 다시 그린 횟수 (속도 점검용 — 임시 선만 움직일 때는 늘지 않아야 한다)
  quint64 contentPaintCount() const { return m_contentPaintCount; }

  // 도면 한 번 그리는 데 걸린 시간이 이 값(ms)을 넘을 때만 빠른 이동 / 빠른 확대를 쓴다.
  // 작은 도면은 예전처럼 매번 정확히 그린다.
  void setSlowPaintLimits(double shiftMs, double previewMs);

private slots:
  void refineView();          // 확대를 멈춘 뒤 정확히 다시 그리기

signals:
  // 좌표값 표시(상태바) 용도로만 사용 (로직용 아님)
  void mouseMoved(QPointF pos);

protected:
  void mousePressEvent(QMouseEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  void mouseReleaseEvent(QMouseEvent *event) override;
  void wheelEvent(QWheelEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;
  void focusInEvent(QFocusEvent *event) override;
  void setCursor(const QCursor &cursor);
  bool viewportEvent(QEvent *event) override;
  void showEvent(QShowEvent *event) override;
  void leaveEvent(QEvent *event) override;
  void hideEvent(QHideEvent *event) override;
  void paintEvent(QPaintEvent *event) override;
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
  void enterEvent(QEnterEvent *event) override;
#else
  void enterEvent(QEvent *event) override;
#endif

private:
  bool m_hasLastCursor = false;
  QPointF m_lastCursorScenePos;
  bool m_hasLastClick = false;
  QPointF m_lastClickScenePos;
  bool m_isPanning = false;
  QPointF m_lastPanPosF;
  QPointF m_lastPanScenePos;
  QCursor m_cachedCursor;
  QColor m_lastCacheColor;
  bool m_isInternalCursorChange = false;

  // [핵심] showEvent()의 기본 A3 화면 설정을 "최초 1회"에만 적용하기 위한 플래그.
  // 이 플래그가 없으면 최소화 후 복구 등으로 위젯이 재표시(hide/show)될 때마다
  // 매번 기본 화면으로 리셋되어, zoomAll() 등 다른 줌 상태를 덮어써 버린다.
  bool m_initialShowDone = false;

  GhostOverlay *m_ghostOverlay = nullptr;

  // 보관한 도면 그림을 그렸을 때의 확대·이동 상태와 다시 그린 횟수 (paintEvent)
  QTransform m_pictureTransform;
  quint64 m_contentPaintCount = 0;

  // 큰 도면의 빠른 이동·확대 (paintEvent 위의 설명 참고)
  bool beginViewMove();                       // 화면을 옮기기 직전. 빠른 방법을 쓸 수 있으면 true
  void endViewMove();                         // 옮긴 직후 바로 화면에 반영
  bool paintMovedView(CanvasViewport *canvas);
  void drawStretchedPicture(CanvasViewport *canvas);
  void paintContent(CanvasViewport *canvas);  // 도면 전체를 새로 그려 보관

  bool m_movingView = false;      // endViewMove() 가 그리게 한 것
  bool m_showingPreview = false;  // 보관한 그림을 늘여서 보여 주는 중
  bool m_shiftedPicture = false;  // 끄는 동안 그림을 밀어 쓴 적이 있음
  double m_contentPaintMs = 0.0;  // 도면 전체를 그리는 데 걸린 시간
  double m_shiftFromMs = 10.0;
  double m_previewFromMs = 30.0;
  QTimer m_refineTimer;
};

#endif // MYGRAPHICSVIEW_H
