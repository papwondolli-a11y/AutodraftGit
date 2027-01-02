#ifndef LAYERSELECTBOX_H
#define LAYERSELECTBOX_H

#include <QGroupBox>
#include <QString>

class LayerManager;
class MyGraphicsScene;
class QComboBox;

// 부품 도구가 쓰는 레이어 이름 묶음. 빈 문자열 = 기본값
struct DraftLayers {
    QString outline;    // 외형선 (기본 = 현재 레이어)
    QString hatch;      // 단면 해칭 (기본 = 해치 명령에서 마지막에 쓴 레이어)
    QString dim;        // 치수 (기본 = 치수 스타일의 치수선 레이어)
    QString hidden;     // 숨은선 (쓰는 도구만. 기본 = "숨은선" 레이어, resolved() 뒤에도 비어 있을 수 있다)

    QString center;     // 중심선 (고르게 한 도구만. resolved() 뒤에 비어 있으면 도면 설정의 중심선 레이어를 쓴다)
    QString table;      // 요목표 (고르게 한 도구만. 기본 = 외형선과 같은 레이어)

    // 빈 이름과 도면에 없는 이름을 실제로 쓸 레이어 이름으로 바꾼다 (current = 현재 레이어)
    DraftLayers resolved(LayerManager *mgr, MyGraphicsScene *scene, const QString &current) const;
};

// ─────────────────────────────────────────────────────────────────────────
// LayerSelectBox — 설정창에 넣는 "레이어" 묶음 (외형선·해칭·치수 콤보박스)
//   기계 부품 설정창이 함께 쓴다. 새 설정창을 만들 때도 이것을 넣는다.
//   중심선은 도면 설정의 중심선 레이어를 따르므로 기본으로는 없다. 따로 고르게 할 도구는 addCenter() 를 부른다.
// ─────────────────────────────────────────────────────────────────────────
class LayerSelectBox : public QGroupBox {
    Q_OBJECT
public:
    // withHidden = 숨은선 콤보박스도 넣는다 (길이 방향 그림을 그리는 도구)
    explicit LayerSelectBox(LayerManager *mgr, QWidget *parent = nullptr, bool withHidden = false);

    void addCenter(LayerManager *mgr);      // 중심선 콤보박스를 더한다
    void addTable(LayerManager *mgr);       // 표(요목표) 콤보박스를 더한다

    void setLayers(const DraftLayers &l);   // 도면에 없는 이름이면 기본값으로 둔다
    DraftLayers layers() const;

    // 레이어 콤보박스 하나만 필요한 설정창도 같은 모양으로 쓰게 한다 (데이터 = 레이어 이름, 첫 줄 = 빈 문자열)
    static void fill(QComboBox *combo, LayerManager *mgr, const QString &defaultText);
    static void select(QComboBox *combo, const QString &name);   // 없는 이름이면 첫 줄

public slots:
    void setHatchEnabled(bool on);          // 해칭이 그려지지 않을 때 끈다
    void setDimEnabled(bool on);            // 치수를 넣지 않을 때 끈다
    void setHiddenEnabled(bool on);         // 숨은선을 그리지 않을 때 끈다
    void setCenterEnabled(bool on);         // 중심선을 그리지 않을 때 끈다
    void setTableEnabled(bool on);          // 표를 넣지 않을 때 끈다

private:
    QComboBox *m_outline, *m_hatch, *m_dim;
    QComboBox *m_hidden = nullptr;          // withHidden 일 때만
    QComboBox *m_center = nullptr;          // addCenter() 를 부른 뒤에만
    QComboBox *m_table = nullptr;           // addTable() 을 부른 뒤에만
};

#endif // LAYERSELECTBOX_H
