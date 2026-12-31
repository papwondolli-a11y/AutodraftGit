#ifndef RETAININGRINGDIALOG_H
#define RETAININGRINGDIALOG_H

#include "layerselectbox.h"
#include "retainingringdata.h"

#include <QDialog>
#include <QPointF>
#include <QString>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class LayerManager;
class RetainingRingPreview;

// 설정창에서 고르는 값
struct RetainingRingOptions {
    // 축 끝(구멍 입구) 방향. Pick = 도면에서 두 번째 클릭이나 각도 입력으로 정함
    enum Direction { Right = 0, Left, Up, Down, Pick };
    // 클릭하는 곳: 부품 끝면이 축·구멍 표면과 만나는 모서리(위쪽) / 축선과 만나는 점
    enum Origin { Corner = 0, Axis };

    bool   shaft = true;
    double d = 20.0;
    int    direction = Right;
    int    origin = Corner;
    bool   section = true;      // 조립 단면
    bool   side = true;         // 측면도
    bool   part = false;        // 부품도
    bool   dims = true;         // 치수 넣기
    DraftLayers layers;         // 외형선·해칭·치수 레이어
};

// ─────────────────────────────────────────────────────────────────────────
// RetainingRingDialog — "기계 Tools" 탭 "리테이닝링" 설정창 (C형 멈춤링, KS B 1336)
// ─────────────────────────────────────────────────────────────────────────
class RetainingRingDialog : public QDialog {
    Q_OBJECT
public:
    explicit RetainingRingDialog(LayerManager *mgr = nullptr, QWidget *parent = nullptr);

    void setOptions(const RetainingRingOptions &o);
    RetainingRingOptions options() const;

private slots:
    void onKindChanged();       // 축용 ↔ 구멍용: 호칭 목록을 다시 채운다
    void refresh();             // 치수 글과 미리보기

private:
    void fillSizes(double keep);   // keep = 되도록 유지할 호칭

    QComboBox *m_kind, *m_size, *m_direction, *m_origin;
    QCheckBox *m_section, *m_side, *m_part, *m_dims;
    LayerSelectBox *m_layers;
    QLabel    *m_info, *m_message;
    QPushButton *m_ok;
    RetainingRingPreview *m_preview;
    bool m_updating = false;
};

#endif // RETAININGRINGDIALOG_H
