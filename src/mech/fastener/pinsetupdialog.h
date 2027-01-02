#ifndef PINSETUPDIALOG_H
#define PINSETUPDIALOG_H

#include "mechpartstandards.h"

#include <QDialog>
#include <QString>

class LayerManager;
class QCheckBox;
class QComboBox;

// 스프링 핀을 그릴 상태 (PinOptions::fit 에 들어가는 값)
inline const QString kSpringFree = QStringLiteral("free");           // 끼우기 전: 바깥지름 d1
inline const QString kSpringInserted = QStringLiteral("inserted");   // 구멍에 끼운 상태: 바깥지름 = 구멍 지름

// 핀 도구가 설정창에서 받는 값
struct PinOptions {
    PinType type = PinType::Parallel;
    QString size = QStringLiteral("6");   // 호칭 지름
    double  length = 30.0;                // 길이 L (mm)
    bool    twoPoints = false;            // 누른 두 점 사이 거리를 길이로 쓴다
    QString fit = QStringLiteral("m6");   // 끼워맞춤 기호. 스프링 핀은 kSpringFree / kSpringInserted
    bool    centerLine = true;
    bool    endView = true;               // 모따기한 끝(테이퍼 핀은 가는 끝)에서 본 그림
    bool    dimensions = false;
    QString outlineLayer;                 // 빈 문자열 = 현재 레이어
    QString centerLayer;                  // 빈 문자열 = 도면 설정의 중심선 레이어
    QString dimLayer;                     // 빈 문자열 = 치수 스타일의 레이어
    QString hiddenLayer;                  // 암나사붙이 테이퍼 핀의 나사 구멍. 빈 문자열 = "숨은선" 레이어
    QString threadLayer;                  // 수나사붙이 테이퍼 핀의 골지름선. 빈 문자열 = 외형선과 같은 레이어
};

// ─────────────────────────────────────────────────────────────────────────
// PinSetupDialog — 핀 배치 전 종류·지름·길이·공차·레이어를 고르는 설정창
//
// [종류]      평행 핀 (KS B ISO 2338) / 맞춤 핀 (KS B ISO 8734) / 테이퍼 핀 (KS B ISO 2339) / 스프링 핀 (KS B ISO 8752) /
//             분할 핀 (KS B ISO 1234) / 암나사붙이·수나사붙이 테이퍼 핀 (KS B 1308)
// [호칭 지름] Data/mechparts/pin/*.json 목록
// [길이 L]    그 지름의 권장 길이 범위에 드는 표준 길이 + "2점 지정"
// [끼워맞춤]  평행 핀 m6·h8, 맞춤 핀 m6, 테이퍼 핀 h10 (가는 쪽 지름의 허용차)
//             스프링 핀은 공차 대신 그릴 상태: 끼우기 전 / 구멍에 끼운 상태. 분할 핀은 헐겁게 끼우므로 고를 것이 없다
// ─────────────────────────────────────────────────────────────────────────
class PinSetupDialog : public QDialog {
    Q_OBJECT
public:
    explicit PinSetupDialog(LayerManager *mgr, QWidget *parent = nullptr);

    void setOptions(const PinOptions &o);
    PinOptions options() const;
    PinSize selectedSize() const;             // 고른 호칭의 규격 치수

private slots:
    void onTypeChanged(int index);            // 지름·공차 목록을 그 종류의 것으로 바꾼다
    void onSizeChanged(int index);            // 그 지름에 쓸 수 있는 길이만 남긴다

private:
    PinType selectedType() const;
    void selectData(QComboBox *combo, const QString &data, int fallback);
    void selectLength(double length);         // 목록에 없으면 그보다 긴 것 중 가장 짧은 길이

    QComboBox *m_type;
    QComboBox *m_size;
    QComboBox *m_length;
    QCheckBox *m_twoPoints;
    QComboBox *m_fit;
    QCheckBox *m_centerLine;
    QCheckBox *m_endView;
    QCheckBox *m_dimensions;
    QComboBox *m_outlineLayer;
    QComboBox *m_centerLayer;
    QComboBox *m_dimLayer;
    QComboBox *m_hiddenLayer;
    QComboBox *m_threadLayer;
};

#endif // PINSETUPDIALOG_H
