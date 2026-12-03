#ifndef CYLINDERTOOL_H
#define CYLINDERTOOL_H

#include "abstracttool.h"
#include "cylinderpart.h"

#include <QDialog>
#include <QPointF>

class QDoubleSpinBox;
class QLineEdit;
class QComboBox;
class QRadioButton;

// ─────────────────────────────────────────────────────────────────────────────
// 원기둥 만들기 (메뉴 "3D 기계용 > 원기둥 만들기", 명령 cyl3d, 2026-12-03)
//   ① 설정창: 이름 · 지름 · 길이 · 양 끝 모따기 · 바깥 면 끼워맞춤 · 표시(외형선/단면)  — 도면마다 마지막 값 기억
//   ② 기준점 클릭(또는 좌표 입력). 고스트가 마우스를 따라옴.
//      B = 기준점 (시작 끝 → 가운데 → 끝), D = 방향 (가로 ↔ 세로)
//   만든 부품은 단면 회전체(MechRevolve) — 부품 배치·투상도·3D 가 그대로 동작 (CylinderPart)
// ─────────────────────────────────────────────────────────────────────────────
class CylinderDialog : public QDialog {
    Q_OBJECT
public:
    explicit CylinderDialog(const CylinderParams &p, QWidget *parent = nullptr);
    CylinderParams params() const;

private slots:
    void onAccept();

private:
    QLineEdit *m_name = nullptr;
    QDoubleSpinBox *m_d = nullptr;
    QDoubleSpinBox *m_l = nullptr;
    QDoubleSpinBox *m_c = nullptr;
    QComboBox *m_fit = nullptr;
    QRadioButton *m_outline = nullptr;
    QRadioButton *m_section = nullptr;
    bool m_vertical = false;
};

class CylinderTool : public AbstractTool {
    Q_OBJECT
public:
    explicit CylinderTool(QObject *parent = nullptr);
    void activate(MyGraphicsScene *scene) override;
    void deactivate() override;
    void mousePress(QPointF pos, Qt::MouseButton button) override;
    void mouseMove(QPointF pos) override;
    void keyPress(QKeyEvent *event) override;
    bool processCommand(const QString &command) override;

private slots:
    void openDialog();             // 활성화 직후 (이벤트 루프로 돌아온 뒤) 설정창

private:
    void showPrompt();
    void finishTool();
    void updateGhost(const QPointF &basePos);
    void placeAt(const QPointF &basePos);
    QString baseName() const;

    CylinderParams m_params;
    bool m_ready = false;          // 설정창을 확인했나
    int m_base = 0;                // 0 = 시작 끝, 1 = 가운데, 2 = 끝
    QPointF m_lastPos;
};

#endif // CYLINDERTOOL_H
