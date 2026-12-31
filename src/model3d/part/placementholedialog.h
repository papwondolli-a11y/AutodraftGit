#ifndef PLACEMENTHOLEDIALOG_H
#define PLACEMENTHOLEDIALOG_H

#include "partplacement.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QRadioButton;

// ─────────────────────────────────────────────────────────────────────────────
// PlacementHoleDialog — 부품 배치 때 하우징 구멍 설정 (조립 2단계)
//   배치한 축이 하우징 벽을 지나면 처음 한 번 뜬다. "다음부터 묻지 않고 이 설정 사용"(기본 켬)이면 이후로는 바로 만든다.
//   · 여유 구멍: 축 지름 + 여유(기본 1.0)   · 끼워맞춤: 축 지름 + 공차 표기(기본 H7)   · 만들지 않음
// ─────────────────────────────────────────────────────────────────────────────
class PlacementHoleDialog : public QDialog {
    Q_OBJECT
public:
    PlacementHoleDialog(const PartPlacement::HoleSpec &spec, int walls, QWidget *parent = nullptr);
    PartPlacement::HoleSpec spec() const;
    bool dontAskAgain() const;

private slots:
    void onModeToggled(bool checked);

private:
    QRadioButton *m_clear = nullptr;
    QRadioButton *m_fit = nullptr;
    QRadioButton *m_none = nullptr;
    QDoubleSpinBox *m_clearance = nullptr;
    QComboBox *m_tol = nullptr;
    QCheckBox *m_dontAsk = nullptr;
};

#endif // PLACEMENTHOLEDIALOG_H
