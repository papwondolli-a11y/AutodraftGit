#ifndef PINTOOL_H
#define PINTOOL_H

#include "abstractboltplacementtool.h"
#include "mechpartstandards.h"
#include "mydimension.h"
#include "pinsetupdialog.h"

#include <QList>
#include <QPainterPath>
#include <QPointF>
#include <QString>

class QGraphicsItem;

// ─────────────────────────────────────────────────────────────────────────
// PinTool — 평행 핀·맞춤 핀·테이퍼 핀·스프링 핀·분할 핀·나사붙이 테이퍼 핀 배치 툴 ("기계 Tools" 탭의 "핀", 명령 pin)
//
// 배치 흐름과 레이어·undo 처리는 볼트·키와 같은 AbstractBoltPlacementTool 이 맡는다.
//   기준점 지정 → 방향(각도) 지정. "2점 지정" 이면 두 점 사이 거리가 핀 길이가 된다.
//
// 로컬 좌표계: 원점 = 기준점 쪽 끝의 중심, +v = 핀 길이 방향 = 사용자가 지정하는 방향.
//   방향은 핀을 끼우는 방향이다 → 맞춤 핀은 먼저 들어가는 모따기 끝이 진행 방향에, 둥근 끝이 기준점에 온다.
//   테이퍼 핀도 가는 끝이 진행 방향에, 굵은 끝이 기준점에 온다.
//   끝면도는 진행 방향 너머에 그리고, 모따기한 끝(테이퍼 핀은 가는 끝)에서 본 모습이다 (3각법과 같다).
// ─────────────────────────────────────────────────────────────────────────
class PinTool : public AbstractBoltPlacementTool {
    Q_OBJECT
public:
    explicit PinTool(QObject *parent = nullptr);

    void activate(MyGraphicsScene *scene) override;
    // 설정창 없이 값을 받아 배치를 시작한다 (activate 가 설정창 다음에 부른다). 없는 호칭이면 false
    bool prepare(MyGraphicsScene *scene, const PinOptions &o);

    // 핀 이름: "평행 핀 6 m6x30", "맞춤 핀 6x30", "테이퍼 핀 6x30", "스프링 핀 6x30", "분할 핀 5x50",
    //          "암나사붙이 테이퍼 핀 10x50", "수나사붙이 테이퍼 핀 10x65"
    static QString designation(PinType type, const PinSize &size, const QString &fit, double length);

    // 길이·지름 치수 (scale = 도면 축척)
    static QList<MyDimension> dimensions(PinType type, const PinSize &size, const QString &fit, double length,
                                         const QPointF &origin, double angleDeg, double scale);

protected:
    QList<QGraphicsItem *> buildPlacementGeometry(double length, const QPointF &origin,
                                                  double angleDeg) const override;
    QPainterPath buildPlacementPreviewPath(double length, const QPointF &origin,
                                           double angleDeg) const override;
    QString positionPromptText() const override;
    QString toolMacroLabel() const override;
    bool mechPartInfo(double length, QString &type, QString &namePrefix,
                      QMap<QString, QVariant> &props) const override;
    bool customLayerFor(QGraphicsItem *item, QString &layerName) const override;

private:
    // 테이퍼 기호(가는 쪽을 가리키는 삼각형)와 "1:50" 글자. 치수선과 함께 넣는다
    QList<QGraphicsItem *> taperMark(double length, const QPointF &origin, double angleDeg, double scale) const;

    PinOptions m_options;
    PinSize m_size;               // 고른 호칭의 규격 치수
    QString m_dimLayer;           // 치수를 둘 레이어
    QString m_hiddenLayer;        // 암나사붙이 테이퍼 핀의 나사 구멍(숨은선)을 둘 레이어
    QString m_centerLayer;        // 중심선을 둘 레이어 (빈 문자열 = 도면 설정의 중심선 레이어)
};

#endif // PINTOOL_H
