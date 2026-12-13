#ifndef ANGULARCONTACTBEARINGDIALOG_H
#define ANGULARCONTACTBEARINGDIALOG_H

#include "angularcontactbearingdata.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;

// ─────────────────────────────────────────────────────────────────────────
// AngularContactBearingDialog — 호칭번호를 고르면 d/D/B/r/r1 이 채워지고, 값은 직접 고칠 수도 있다.
// ─────────────────────────────────────────────────────────────────────────
class AngularContactBearingDialog : public QDialog {
    Q_OBJECT
public:
    explicit AngularContactBearingDialog(QWidget *parent = nullptr);

    void setParams(const AngularContactBearingParams &params);
    AngularContactBearingParams params() const;

private slots:
    void onFamilyChanged(int index);
    void onSeriesChanged(int index);
    void updateAutoHatchScale();

private:
    void setupUI();

    QComboBox      *m_family;   // 계열 (70/72/73/74)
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

#endif // ANGULARCONTACTBEARINGDIALOG_H
