#ifndef PULLEYDIALOG_H
#define PULLEYDIALOG_H

#include "layerselectbox.h"
#include "pulleysection.h"

#include <QDialog>
#include <QList>
#include <QString>

class LayerManager;
class PulleyPreview;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QSpinBox;
class QTextBrowser;
class QToolButton;

// ─────────────────────────────────────────────────────────────────────────
// PulleyDialog — "기계 Tools" 탭 "V벨트풀리" 설정창
//   홈(형·호칭지름·홈 수) + 본체(구멍·키홈·형식·보스·웹·림) + 치수선 옵션
//   → 즉시 계산 결과와 단면·측면 미리보기
// ─────────────────────────────────────────────────────────────────────────
class PulleyDialog : public QDialog {
    Q_OBJECT
public:
    explicit PulleyDialog(LayerManager *mgr = nullptr, QWidget *parent = nullptr);

    void setInitial(const pulley::Spec &s, bool autoSize);
    void setDimensionOptions(bool on, double gap, double step);
    void setLayers(const DraftLayers &l);
    DraftLayers layers() const;                 // 외형선·해칭·치수 레이어

    pulley::Spec  spec() const;                 // 입력값 (자동 치수 반영)
    pulley::Shape shape() const { return m_shape; }
    bool   autoSize() const;                    // 보스·웹·림 치수 자동
    bool   dimensions() const;
    double dimGap() const;
    double dimStep() const;

private slots:
    void recalc();
    void onTypeChanged();
    void onAutoToggled(bool on);
    void onHubPosChosen();                      // 보스 위치 칸에서 직접 고름
    void onFormButton(int pos);                 // 형 그림 단추를 누름 (pos = HubPos)
    void onAccept();

private:
    QDoubleSpinBox *makeSpin(double lo, double hi, double v, double step);
    void updateGrooveLimit();                   // 피치 규격이 없는 형은 홈 1개로 제한
    void updateInfo();
    // 보스 위치
    QList<pulley::HubPos> hubChoices() const;   // 지금 크기에서 고를 수 있는 위치 (첫 번째 = 기본)
    QString sizeId() const;                     // 형·홈 수·호칭지름을 묶은 이름 (크기가 바뀌었는지 비교용)
    pulley::HubPos hubPos() const;
    void selectHubPos(pulley::HubPos p);
    void updateHubChoices();                    // 고를 수 있는 위치 목록을 다시 채우고 선택을 정한다
    void updateFormButtons();                   // 형 그림 단추의 그림·사용 가능·선택 표시

    QComboBox      *m_type, *m_body;
    QSpinBox       *m_count;
    QDoubleSpinBox *m_dp, *m_bore, *m_hubLen, *m_hubDia, *m_webThk, *m_rimInner;
    QComboBox      *m_hubPos;
    QDoubleSpinBox *m_hubOut;
    QCheckBox      *m_hubFlip;
    QList<QToolButton *> m_formButtons;         // I·II·III·IV·V·가운데
    QCheckBox      *m_keyway, *m_auto, *m_dims;
    QDoubleSpinBox *m_dimGap, *m_dimStep;
    LayerSelectBox *m_layers;
    PulleyPreview  *m_preview;
    QTextBrowser   *m_info;
    pulley::Shape   m_shape;
    bool            m_ksBody = false;           // 보스 길이까지 KS 표 값으로 채운 상태
    QString         m_sizeId;                   // 보스 위치를 정할 때의 크기
    bool            m_posDefault = true;        // 보스 위치가 그 크기의 기본값 그대로인 상태
    pulley::HubPos  m_posBeforeManual = pulley::HubPos::Auto;   // 치수 자동을 끄기 전의 형 (다시 켜면 되돌림)
    bool            m_updating = false;         // 값을 코드로 바꾸는 중 → 다시 계산하지 않음
};

#endif // PULLEYDIALOG_H
