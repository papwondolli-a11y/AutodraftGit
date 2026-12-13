#ifndef SELFALIGNINGBEARINGDIALOG_H
#define SELFALIGNINGBEARINGDIALOG_H

#include "selfaligningbearingdata.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;

// ─────────────────────────────────────────────────────────────────────────
// SelfAligningBearingDialog — 호칭번호를 고르면 d/D/B/r 이 채워지고, 값은 직접 고칠 수도 있다.
// ─────────────────────────────────────────────────────────────────────────
class SelfAligningBearingDialog : public QDialog {
    Q_OBJECT
public:
    explicit SelfAligningBearingDialog(QWidget *parent = nullptr);

    void setParams(const SelfAligningBearingParams &params);
    SelfAligningBearingParams params() const;

private slots:
    void onFamilyChanged(int index);
    void onSeriesChanged(int index);
    void updateAutoHatchScale();

private:
    void setupUI();

    QComboBox      *m_family;   // 계열 (12/13/22/23)
    QComboBox      *m_series;   // 호칭번호
    QDoubleSpinBox *m_d;
    QDoubleSpinBox *m_D;
    QDoubleSpinBox *m_B;
    QDoubleSpinBox *m_r;
    QCheckBox      *m_dims;
    QCheckBox      *m_center;
    QCheckBox      *m_hatch;
    QDoubleSpinBox *m_hatchScale;
    QCheckBox      *m_full;
};

#endif // SELFALIGNINGBEARINGDIALOG_H
