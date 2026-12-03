#ifndef RECTANGLEDIALOG_H
#define RECTANGLEDIALOG_H

#include <QDialog>

class QLineEdit;
class QCheckBox;
class QComboBox;
class QRadioButton;
class IAppContext;

// ─────────────────────────────────────────────────────────────────────────
// RectangleDialog — "사각형 그리기" 설정 대화상자
//
//   X 크기 / Y 크기 : 사각형의 가로·세로 길이(mm)
//   [R] 그룹
//      R값          : 모서리 필렛(라운드) 반지름
//      전체          : 체크하면 네 모서리(좌상·좌하·우상·우하)가 모두 체크된다
//      좌상/좌하/우상/우하 : 체크된 모서리만 R값으로 필렛한다
//   중심선          : 체크하면 사각형 중앙에 가로·세로 중심선을 함께 그린다
//   사각형 레이어    : 사각형 외곽선이 들어갈 레이어 (" 현재 레이어 " = 현재 레이어)
//   생성 객체        : 폴리라인(닫힌 폴리라인 1개) / 라인(LINE 4개 + 필렛 모서리마다 ARC)
// ─────────────────────────────────────────────────────────────────────────
class RectangleDialog : public QDialog {
    Q_OBJECT
public:
    explicit RectangleDialog(IAppContext *ctx, QWidget *parent = nullptr);

    // ── 결과값 조회 ──────────────────────────────────────────
    double  sizeX() const;           // X 크기 (가로)
    double  sizeY() const;           // Y 크기 (세로)
    double  radius() const;          // R값 (0 이면 필렛 없음)
    bool    filletTopLeft() const;   // 좌상 모서리 필렛 여부
    bool    filletBottomLeft() const;// 좌하 모서리 필렛 여부
    bool    filletTopRight() const;  // 우상 모서리 필렛 여부
    bool    filletBottomRight() const;// 우하 모서리 필렛 여부
    bool    centerlineEnabled() const;// 중심선 생성 여부
    QString selectedLayer() const;   // 사각형 레이어 이름 (빈 문자열 = 현재 레이어)
    // 생성 객체 종류: true = 라인(LINE 4개 + 필렛 ARC), false = 닫힌 폴리라인 1개
    bool    useLines() const;

    // ── 마지막 사용값 복원 ───────────────────────────────────
    void setInitialValues(double sizeX, double sizeY, double radius,
                          bool topLeft, bool bottomLeft, bool topRight, bool bottomRight,
                          bool centerline, const QString &layerName, bool useLines);

public slots:
    // 확인 버튼 — 입력값을 검증한 뒤 문제없으면 accept()
    void accept() override;

private slots:
    // "전체" 체크박스를 직접 눌렀을 때 → 네 모서리 체크박스를 한꺼번에 켜거나 끈다
    void onAllCornersClicked(bool checked);
    // 개별 모서리 체크박스가 바뀌었을 때 → "전체" 체크 상태를 네 모서리와 맞춘다
    void onCornerToggled(bool checked);

private:
    void setupUI(IAppContext *ctx);
    void populateLayerCombo(IAppContext *ctx);
    // 네 모서리가 모두 켜져 있는지 확인해 "전체" 체크박스에 반영 (시그널 차단 상태로)
    void syncAllCheckBox();
    // 문자열 → 실수 변환 (실패 시 ok=false)
    static double parseNumber(const QLineEdit *edit, bool *ok);

    QLineEdit *m_editX;         // X 크기 입력
    QLineEdit *m_editY;         // Y 크기 입력
    QLineEdit *m_editR;         // R값 입력
    QCheckBox *m_chkAll;        // 전체
    QCheckBox *m_chkTopLeft;    // 좌상
    QCheckBox *m_chkBottomLeft; // 좌하
    QCheckBox *m_chkTopRight;   // 우상
    QCheckBox *m_chkBottomRight;// 우하
    QCheckBox *m_chkCenterline; // 중심선
    QComboBox *m_comboLayer;    // 사각형 레이어
    QRadioButton *m_radioPolyline; // 생성 객체: 폴리라인
    QRadioButton *m_radioLine;     // 생성 객체: 라인
};

#endif // RECTANGLEDIALOG_H
