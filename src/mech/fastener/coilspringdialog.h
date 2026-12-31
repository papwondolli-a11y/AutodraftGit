#ifndef COILSPRINGDIALOG_H
#define COILSPRINGDIALOG_H

#include "coilspringshape.h"
#include "layerselectbox.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class CoilSpringPreview;
class LayerManager;

// 설정창에서 고르는 값
struct CoilSpringChoice {
    spring::Spec spec;
    DraftLayers  layers;        // 외형선·중심선·해칭·치수·표 레이어
};

// ─────────────────────────────────────────────────────────────────────────
// CoilSpringDialog — "기계 Tools" 탭 "스프링" 설정창 (압축 코일 스프링, KS B 0005 표시)
// ─────────────────────────────────────────────────────────────────────────
class CoilSpringDialog : public QDialog {
    Q_OBJECT
public:
    // drawingScale = 도면 축척 (미리보기의 글자·표 크기를 도면과 맞춘다)
    explicit CoilSpringDialog(LayerManager *mgr = nullptr, double drawingScale = 1.0, QWidget *parent = nullptr);

    void setChoice(const CoilSpringChoice &c);
    CoilSpringChoice choice() const;

private slots:
    void onMaterialChanged();   // 재료의 G 를 넣는다
    void onModulusChanged();    // G 를 고치면 재료를 "직접 입력"으로 바꾼다
    void onBaseChanged();       // 코일 지름 기준을 바꾸면 스프링은 그대로 두고 숫자만 바꾼다
    void refresh();             // 계산 값과 미리보기

private:
    QDoubleSpinBox *spin(double low, double high, int decimals, double step, const QString &suffix);

    QComboBox      *m_material, *m_base, *m_end, *m_hand, *m_view, *m_axis, *m_pick;
    QDoubleSpinBox *m_g, *m_wire, *m_coil, *m_active, *m_seat, *m_free, *m_len1, *m_len2;
    QCheckBox      *m_center, *m_shorten, *m_dims, *m_table;
    LayerSelectBox *m_layers;
    QLabel         *m_info, *m_message;
    QPushButton    *m_ok;
    CoilSpringPreview *m_preview;
    double m_scale;
    int    m_lastBase = spring::Spec::Outer;
    bool   m_updating = false;
};

#endif // COILSPRINGDIALOG_H
