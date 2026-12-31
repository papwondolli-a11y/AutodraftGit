#ifndef KEYSETUPDIALOG_H
#define KEYSETUPDIALOG_H

#include "mechpartstandards.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class IAppContext;

// ─────────────────────────────────────────────────────────────────────────
// KeySetupDialog — 키 배치 전 종류·호칭·길이·레이어를 고르는 다이얼로그 (볼트·너트·와셔 설정창과 같은 구성)
//
// [종류]          평행키 양쪽 둥근형 / 양쪽 네모형 / 한쪽 둥근형, 반달키
// [보는 방향]     윗면(b x L) / 옆면(h x L)
// [호칭]          Data/mechparts/key/*.json 목록 (적용 축지름 함께 표시)
// [길이 L]        표준 길이 계열 + "2점 지정" (반달키는 길이가 정해져 있어 꺼진다)
// [외형선 레이어] 키 외형선
// [중심선] [측면] 중심선 / 끝에서 본 b x h 그림 표시 여부
// ─────────────────────────────────────────────────────────────────────────
class KeySetupDialog : public QDialog {
    Q_OBJECT
public:
    explicit KeySetupDialog(IAppContext *ctx, QWidget *parent = nullptr);

    KeyType selectedType() const;
    KeyView selectedView() const;
    KeySize selectedSize() const;
    double  selectedLength() const;
    bool    twoPointMode() const;             // true면 클릭한 두 점 사이 거리가 길이(L)
    QString selectedOutlineLayer() const;     // 빈 문자열 = 현재 레이어
    bool    centerlineEnabled() const;
    bool    sideViewEnabled() const;

    // 마지막으로 사용한 선택값 복원용
    void setInitialSelection(KeyType type, KeyView view, const QString &sizeLabel, double length,
                             bool twoPointMode, const QString &outlineLayer,
                             bool centerlineEnabled, bool sideViewEnabled);

private slots:
    void onTypeChanged(int index);            // 평행키 ↔ 반달키면 호칭 목록을 바꾼다
    void onSizeChanged(int index);            // 그 호칭에 쓸 수 있는 길이만 남긴다
    void onTwoPointModeToggled(bool checked);

private:
    void setupUI(IAppContext *ctx);
    void populateLayerCombo(IAppContext *ctx, QComboBox *combo);
    void populateSizeCombo();
    void selectSize(const QString &label);
    void selectLength(double length);         // 목록에 없으면 그보다 긴 것 중 가장 짧은 길이
    void updateLengthEnabled();
    const QVector<KeySize> &currentTable() const;   // 현재 종류의 규격표

    QComboBox *m_comboType;
    QComboBox *m_comboView;
    QComboBox *m_comboSize;
    QComboBox *m_comboLength;
    QCheckBox *m_chkTwoPoint;
    QComboBox *m_comboOutlineLayer;
    QCheckBox *m_chkCenterline;
    QCheckBox *m_chkSideView;
    bool       m_listIsWoodruff = false;      // 지금 호칭 목록이 반달키 표인지
};

#endif // KEYSETUPDIALOG_H
