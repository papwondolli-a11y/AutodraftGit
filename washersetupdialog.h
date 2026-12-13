#ifndef WASHERSETUPDIALOG_H
#define WASHERSETUPDIALOG_H

#include "mechpartstandards.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class IAppContext;

// ─────────────────────────────────────────────────────────────────────────
// WasherSetupDialog — 와셔 배치 전 종류·호칭·레이어를 고르는 다이얼로그 (볼트·너트 설정창과 같은 구성)
//
// [종류]          평와셔 / 스프링 와셔 — 바꾸면 호칭 목록도 그 종류의 규격표로 바뀐다
// [호칭]          Data/mechparts/washer/*.json 목록 (안지름 x 바깥지름 x 두께 함께 표시)
// [외형선 레이어] 와셔 외형선
// [숨은선 레이어] 입면도의 구멍 선 2개
// [중심선] [측면] 중심선 / 평면도(원) 표시 여부
// ─────────────────────────────────────────────────────────────────────────
class WasherSetupDialog : public QDialog {
    Q_OBJECT
public:
    explicit WasherSetupDialog(IAppContext *ctx, QWidget *parent = nullptr);

    WasherType selectedType() const;
    WasherSize selectedSize() const;
    QString    selectedOutlineLayer() const;   // 빈 문자열 = 현재 레이어
    QString    selectedHiddenLayer() const;    // 빈 문자열 = 현재 레이어
    bool       centerlineEnabled() const;
    bool       sideViewEnabled() const;

    // 마지막으로 사용한 선택값 복원용
    void setInitialSelection(WasherType type, const QString &diameterLabel,
                             const QString &outlineLayer, const QString &hiddenLayer,
                             bool centerlineEnabled, bool sideViewEnabled);

private slots:
    // 종류를 바꾸면 호칭 목록을 다시 채운다 (같은 호칭이 있으면 유지).
    void onTypeChanged(int index);

private:
    void setupUI(IAppContext *ctx);
    void populateSizeCombo();
    void selectSize(const QString &label);
    const QVector<WasherSize> &currentTable() const;   // 현재 종류의 규격표
    void populateLayerCombo(IAppContext *ctx, QComboBox *combo);

    QComboBox *m_comboType;
    QComboBox *m_comboDiameter;
    QComboBox *m_comboOutlineLayer;
    QComboBox *m_comboHiddenLayer;
    QCheckBox *m_chkCenterline;
    QCheckBox *m_chkSideView;
};

#endif // WASHERSETUPDIALOG_H
