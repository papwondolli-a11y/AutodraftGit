#ifndef NUTSETUPDIALOG_H
#define NUTSETUPDIALOG_H

#include "mechpartstandards.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class IAppContext;

// ─────────────────────────────────────────────────────────────────────────
// NutSetupDialog — 육각너트 배치 전 종류·호칭경·레이어를 고르는 다이얼로그 (볼트 설정창과 같은 구성)
//
// [종류]            1종(한쪽 모따기, hnut.lsp) / 2종(양쪽 모따기, hnut2.lsp)
// [호칭경]          Data/mechparts/nut/hexnut.json 목록 (대변 × 높이 함께 표시)
// [외형선 레이어]   너트 외형선
// [골지름선 레이어] 평면도의 암나사 골지름(3/4 원)
// [중심선] [측면]   중심선 / 평면도(육각형) 표시 여부
// ─────────────────────────────────────────────────────────────────────────
class NutSetupDialog : public QDialog {
    Q_OBJECT
public:
    explicit NutSetupDialog(IAppContext *ctx, QWidget *parent = nullptr);

    HexNutType selectedType() const;
    HexNutSize selectedSize() const;
    QString    selectedOutlineLayer() const;   // 빈 문자열 = 현재 레이어
    QString    selectedThreadLayer() const;    // 빈 문자열 = 현재 레이어
    bool       centerlineEnabled() const;
    bool       sideViewEnabled() const;

    // 마지막으로 사용한 선택값 복원용
    void setInitialSelection(HexNutType type, const QString &diameterLabel,
                             const QString &outlineLayer, const QString &threadLayer,
                             bool centerlineEnabled, bool sideViewEnabled);

private slots:
    // "측면"을 끄면 골지름선(평면도에만 있음)도 없으므로 그 레이어 콤보를 비활성화한다.
    void onSideViewToggled(bool checked);

private:
    void setupUI(IAppContext *ctx);
    void populateLayerCombo(IAppContext *ctx, QComboBox *combo);

    QComboBox *m_comboType;
    QComboBox *m_comboDiameter;
    QComboBox *m_comboOutlineLayer;
    QComboBox *m_comboThreadLayer;
    QCheckBox *m_chkCenterline;
    QCheckBox *m_chkSideView;
};

#endif // NUTSETUPDIALOG_H
