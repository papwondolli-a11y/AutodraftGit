#ifndef SLOT2DIALOG_H
#define SLOT2DIALOG_H

#include <QDialog>
#include <QString>

class LayerManager;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QRadioButton;

// 장공2 설정창에서 고르는 값
struct Slot2Options {
    // 기준점: 왼쪽 반원 중심 / 오른쪽 반원 중심 / 장공 중앙 / 입력한 두 점의 가운데(장공 중앙)
    enum Base { Left = 0, Right, Center, TwoPoints };

    double  width = 10.0;        // 장공 폭 = 반원 지름 (mm)
    double  length = 30.0;       // 장공 길이 = 두 반원 중심 사이 거리 (mm)
    int     base = Left;
    bool    centerLine = true;   // 중심선 넣기 (도면 설정의 중심선 레이어)
    bool    dimensions = true;   // 치수선 넣기 (중심 거리, 폭)
    QString layer;               // 장공 레이어. 빈 문자열 = 현재 레이어
    QString dimLayer;            // 치수 레이어. 빈 문자열 = 치수 스타일의 치수선 레이어
};

// Slot2Dialog — 그리기 탭 "장공2" 설정창
class Slot2Dialog : public QDialog {
    Q_OBJECT
public:
    explicit Slot2Dialog(LayerManager *mgr = nullptr, QWidget *parent = nullptr);

    void setOptions(const Slot2Options &o);
    Slot2Options options() const;

private:
    QDoubleSpinBox *m_width, *m_length;
    QRadioButton   *m_left, *m_right, *m_center, *m_twoPoints;
    QCheckBox      *m_centerLine, *m_dimensions;
    QComboBox      *m_layer, *m_dimLayer;
};

#endif // SLOT2DIALOG_H
