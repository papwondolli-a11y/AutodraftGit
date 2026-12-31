#ifndef STEELSECTIONDIALOG_H
#define STEELSECTIONDIALOG_H

#include "layerselectbox.h"
#include "steelsectionshape.h"

#include <QDialog>
#include <QString>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class LayerManager;
class SteelSectionPreview;

// 설정창에서 고르는 값
struct SteelSectionChoice {
    steel::Kind    kind = steel::Kind::H;
    QString        sizeKey = QStringLiteral("200x100x5.5x8");
    steel::Options draw;
    DraftLayers    layers;      // 외형선·숨은선·해칭·치수 레이어
};

// ─────────────────────────────────────────────────────────────────────────
// SteelSectionDialog — "기계 Tools" 탭 "구조형강" 설정창 (열간 압연 형강, KS D 3502)
// ─────────────────────────────────────────────────────────────────────────
class SteelSectionDialog : public QDialog {
    Q_OBJECT
public:
    explicit SteelSectionDialog(LayerManager *mgr = nullptr, QWidget *parent = nullptr);

    void setChoice(const SteelSectionChoice &c);
    SteelSectionChoice choice() const;

private slots:
    void onKindChanged();       // 종류가 바뀌면 크기 목록을 다시 채운다
    void refresh();             // KS 값과 미리보기

private:
    void fillSizes(const QString &keepKey, double keepHeight);   // 같은 크기 → 없으면 높이가 가까운 크기

    QComboBox      *m_kind, *m_size, *m_pick, *m_quarter, *m_fill;
    QDoubleSpinBox *m_length;
    QCheckBox      *m_mirror, *m_section, *m_front, *m_plan, *m_hidden, *m_shorten, *m_dims, *m_name;
    LayerSelectBox *m_layers;
    QLabel         *m_info, *m_message;
    QPushButton    *m_ok;
    SteelSectionPreview *m_preview;
    bool m_updating = false;
};

#endif // STEELSECTIONDIALOG_H
