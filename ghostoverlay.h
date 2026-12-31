#ifndef GHOSTOVERLAY_H
#define GHOSTOVERLAY_H

#include "snaptypes.h"
#include <QPainterPath>
#include <QPixmap>
#include <QVector>
#include <QWidget>

class GhostOverlay : public QWidget {
  Q_OBJECT
public:
  enum SelectionMode { Mode_None, Mode_Window, Mode_Crossing };

  explicit GhostOverlay(QWidget *parent = nullptr);

  void setGhostLine(const QLineF &sceneLine, bool visible,
                    const QColor &color = Qt::gray,
                    const QVector<qreal> &dashPattern = {});

  void setGhostPath(const QPainterPath &scenePath, bool visible,
                    const QColor &color = Qt::gray, double width = 1.0,
                    const QVector<qreal> &dashPattern = {});

  // 블록 미리보기 등 (씬 좌표계 pos, 로컬 bbox blockRect, scale/rotation)
  void setGhostPixmap(const QPixmap &pixmap, const QPointF &pos,
                      const QRectF &blockRect, double scale, double rotation,
                      bool visible);

  void setSnapMarker(const QPointF &scenePos, SnapType type);

  void setSelectionRect(const QPointF &p1, const QPointF &p2,
                        SelectionMode mode);

  // 줌 윈도우용 점선 사각형 (scenePos 기준)
  void setDashRect(const QPointF &p1, const QPointF &p2, const QColor &color);

  // 초기화
  void clear();

  // 이번 그리기가 이 창(임시 선 등)만 바뀌어서 생긴 것인가. 뷰포트를 그리기 직전에 뷰가 부른다.
  //   region = 다시 그릴 영역, visible = 뷰포트에서 가려지지 않은 영역. 부르면 요청 기록은 비워진다.
  bool takeOverlayOnlyPaint(const QRegion &region, const QRegion &visible);

protected:
  void paintEvent(QPaintEvent *event) override;

private:
  // 다시 그리기 요청. update() 를 직접 부르지 말고 이것을 쓴다 (뷰가 임시 선만 바뀐 것을 알 수 있게)
  void requestRepaint();
  QRegion m_requested;   // 요청했고 아직 그려지지 않은 영역

  void drawSnapMarker(QPainter &painter, const QPointF &viewPos, SnapType type);

  // 고스트 라인 (씬 좌표계)
  bool m_ghostLineVisible = false;
  QLineF m_ghostSceneLine;
  QColor m_ghostLineColor = Qt::gray;
  QVector<qreal> m_ghostLineDashPattern;

  // 고스트 패스 (씬 좌표계)
  QPainterPath m_ghostScenePath;
  bool m_ghostPathVisible = false;
  QColor m_ghostPathColor = Qt::gray;
  double m_ghostPathWidth = 1.0;
  QVector<qreal> m_ghostPathDashPattern;

  // 고스트 픽스맵 (씬 좌표계)
  QPixmap m_ghostPixmap;
  QPointF m_ghostPixmapPos;
  QRectF m_ghostPixmapRect;
  double m_ghostPixmapScale = 1.0;
  double m_ghostPixmapRotation = 0.0;
  bool m_ghostPixmapVisible = false;

  // 스냅 (씬 좌표계)
  bool m_snapVisible = false;
  QPointF m_snapScenePos;
  SnapType m_snapType = SnapType::None;

  // 선택 박스 (씬 좌표계)
  QPointF m_selectionP1;
  QPointF m_selectionP2;
  SelectionMode m_selectionMode = Mode_None;

  // 줌 윈도우용 (씬 좌표계)
  bool m_dashRectVisible = false;
  QPointF m_dashP1;
  QPointF m_dashP2;
  QColor m_dashColor;
};

#endif // GHOSTOVERLAY_H
