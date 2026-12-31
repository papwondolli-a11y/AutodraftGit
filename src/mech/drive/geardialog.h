#ifndef GEARDIALOG_H
#define GEARDIALOG_H

#include "gearcalc.h"
#include "gearsection.h"
#include "layerselectbox.h"

#include <QDialog>

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QSpinBox;
class QTabWidget;
class QTextBrowser;
class GearPreview;
class LayerManager;

// ─────────────────────────────────────────────────────────────────────────
// GearDialog — "기계 Tools" 탭 "평행축기어" 설정창
//   치형(모듈·압력각·잇수·전위) + 단면(구멍·키홈·보스·웹·림) + 요목표 입력
//   → 즉시 계산·검사 결과와 단면/맞물림 미리보기
// ─────────────────────────────────────────────────────────────────────────
class GearDialog : public QDialog {
    Q_OBJECT
public:
    explicit GearDialog(LayerManager *mgr = nullptr, QWidget *parent = nullptr);

    void setInitial(const gear::PairSpec &s, const gear::SectionParams &sec1, const gear::SectionParams &sec2,
                    bool autoSection, bool place1, bool place2, bool dataTable,
                    const gear::TableOptions &table, int sideTeeth, int partialTeeth);

    gear::PairSpec      spec() const;
    gear::PairResult    result() const { return m_res; }
    gear::SectionParams section(int index) const;      // 1 = 피니언, 2 = 기어
    bool                placeGear(int index) const;
    bool                autoSection() const;
    bool                dataTable() const;
    gear::TableOptions  tableOptions() const;
    int                 sideTeeth() const;            // gear::SideTeeth (0 표시안함, 1 전체, 2 일부)
    int                 partialTeeth() const;         // 일부 표시 때 그릴 이 수

    // 치수선 옵션 (켜면 단면 각 부분에 치수 — 축 도구와 같은 배치)
    void                setDimensionOptions(bool on, double gap, double step);
    bool                dimensions() const;
    double              dimGap() const;
    double              dimStep() const;

    // 외형선·해칭·치수 레이어 (빈 이름 = 기본값)
    void                setLayers(const DraftLayers &l);
    DraftLayers         layers() const;

private slots:
    void recalc();
    void onAutoToggled(bool on);
    void onAccept();
    void onSideTeethChanged();
    void onDimensionsToggled(bool on);

private:
    struct SectionInputs {
        QDoubleSpinBox *bore, *hubDia, *hubLen, *webThk, *rimInner;
        QCheckBox      *keyway, *place;
    };

    QDoubleSpinBox *makeSpin(double lo, double hi, double v, int dec, double step, const QString &suffix);
    void makeSectionInputs(SectionInputs &in, double bore);
    void applyAuto();
    void setSectionValues(SectionInputs &in, const gear::SectionParams &p);
    void updateInfo(const gear::PairSpec &s);

    QDoubleSpinBox *m_mn, *m_alpha, *m_beta, *m_b, *m_x1, *m_x2;
    QSpinBox       *m_z1, *m_z2;
    SectionInputs   m_s1, m_s2;
    QCheckBox      *m_auto, *m_table, *m_anim;
    QComboBox      *m_finish;
    QSpinBox       *m_grade;
    QButtonGroup   *m_sideTeeth;
    QSpinBox       *m_partialTeeth;
    QCheckBox      *m_dims;
    QDoubleSpinBox *m_dimGap, *m_dimStep;
    LayerSelectBox *m_layers;
    QTabWidget     *m_tabs;
    QTextBrowser   *m_info;
    GearPreview    *m_sectionPreview;
    GearPreview    *m_meshPreview;
    gear::PairResult   m_res;
    gear::SectionShape m_shape1, m_shape2;
    bool            m_updating = false;
};

#endif // GEARDIALOG_H
