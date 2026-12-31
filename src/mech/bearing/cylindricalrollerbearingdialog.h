#ifndef CYLINDRICALROLLERBEARINGDIALOG_H
#define CYLINDRICALROLLERBEARINGDIALOG_H

#include "cylindricalrollerbearingdata.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;

// ─────────────────────────────────────────────────────────────────────────
// CylindricalRollerBearingDialog — 호칭번호를 고르면 d/D/B/r/r1 이 채워지고, 값은 직접 고칠 수도 있다.
// ─────────────────────────────────────────────────────────────────────────
class CylindricalRollerBearingDialog : public QDialog {
    Q_OBJECT
public:
    explicit CylindricalRollerBearingDialog(QWidget *parent = nullptr);

    void setParams(const CylindricalRollerBearingParams &params);
    CylindricalRollerBearingParams params() const;

private slots:
    void onFamilyChanged(int index);
    void onSeriesChanged(int index);
    void updateAutoHatchScale();

private:
    void setupUI();

    QComboBox      *m_family;   // 계열 (NU2/NU3/NU4/NU10/NU22/NU23/NU30)
    QComboBox      *m_series;   // 호칭번호
    QDoubleSpinBox *m_d;
    QDoubleSpinBox *m_D;
    QDoubleSpinBox *m_B;
    QDoubleSpinBox *m_r;
    QDoubleSpinBox *m_r1;
    QCheckBox      *m_dims;
    QCheckBox      *m_center;
    QCheckBox      *m_hatch;
    QDoubleSpinBox *m_hatchScale;
    QCheckBox      *m_full;
};

#endif // CYLINDRICALROLLERBEARINGDIALOG_H
