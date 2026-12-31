#ifndef EXTRUDEALIGNDIALOG_H
#define EXTRUDEALIGNDIALOG_H

#include <QDialog>
#include <QString>
#include <QWidget>

class QDoubleSpinBox;
class QLabel;
class QRadioButton;

// ─────────────────────────────────────────────────────────────────────────────
// 깊이 맞춤 (2026-11-28) — 돌출(새 판) 뒤 정면도에서 기준 판을 클릭하면 뜨는 작은 창
//   가운데 맞춤 / 앞면 맞춤 / 뒷면 맞춤 / 앞면에서 거리 — 옆에서 본 모습(깊이 Z 방향) 미리보기
//   결과는 ExtrudeFeature::DepthAlign(관계)로 저장되어 기준 판 두께·높이가 바뀌면 따라간다.
// ─────────────────────────────────────────────────────────────────────────────

// 옆에서 본 모습: 기준 판(파랑)과 새 판(주황)의 깊이 범위 — 왼쪽 = 앞(+Z, 보는 쪽), 오른쪽 = 뒤
class ExtrudeAlignPreview : public QWidget {
    Q_OBJECT
public:
    explicit ExtrudeAlignPreview(QWidget *parent = nullptr);
    // 기준 판 Z 범위 h0~h1, 새 판 Z 범위 z0~z1
    void setRanges(double h0, double h1, double z0, double z1);
    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    double m_h0 = 0.0, m_h1 = 1.0, m_z0 = 0.0, m_z1 = 1.0;
};

class ExtrudeAlignDialog : public QDialog {
    Q_OBJECT
public:
    // hostName = 기준 판 이름, h0~h1 = 기준 판 Z 범위, depth = 새 판 두께, mode·dist = 처음 값
    ExtrudeAlignDialog(const QString &hostName, double h0, double h1, double depth, const QString &mode, double dist,
                       QWidget *parent = nullptr);
    QString mode() const;   // center | front | back | offset
    double dist() const;

private slots:
    void onChanged();

private:
    double m_h0, m_h1, m_depth;
    QRadioButton *m_center = nullptr;
    QRadioButton *m_front = nullptr;
    QRadioButton *m_back = nullptr;
    QRadioButton *m_offset = nullptr;
    QDoubleSpinBox *m_dist = nullptr;
    QLabel *m_result = nullptr;
    ExtrudeAlignPreview *m_preview = nullptr;
};

#endif // EXTRUDEALIGNDIALOG_H
