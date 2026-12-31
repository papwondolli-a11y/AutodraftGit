#ifndef STEELSECTIONDATA_H
#define STEELSECTIONDATA_H

#include <QString>
#include <QVector>

// ─────────────────────────────────────────────────────────────────────────
// steelsectiondata.h — 열간 압연 형강 규격 (KS D 3502)
//   값은 Data/mechparts/steelsection/ksd3502.json 에서만 읽는다 (파일이 없으면 설정창이 안내한다)
// ─────────────────────────────────────────────────────────────────────────
namespace steel {

enum class Kind {
    H = 0,              // H형강
    I,                  // I형강 (플랜지 안쪽이 웨브와 98°)
    TaperChannel,       // ㄷ형강, 경사 플랜지 (95°)
    ParallelChannel,    // ㄷ형강, 평행 플랜지
    EqualAngle,         // 등변 ㄱ형강
    UnequalAngle        // 부등변 ㄱ형강
};

struct Size {
    Kind   kind = Kind::H;
    double H = 0.0, B = 0.0;        // 높이·폭 (ㄱ형강은 KS 의 A·B 변) [mm]
    double t1 = 0.0, t2 = 0.0;      // 웨브·플랜지 두께 (ㄱ형강은 둘 다 t)
    double r1 = 0.0, r2 = 0.0;      // 안쪽 구석 R, 끝 R (없으면 0)
    double area = 0.0;              // 단면적 [cm²]
    double mass = 0.0;              // 단위 무게 [kg/m]
    double cx = 0.0, cy = 0.0;      // 도심: 왼쪽 면·아래쪽 면에서의 거리 [cm]. 0 = 그 방향은 가운데
    double ix = 0.0, iy = 0.0;      // 단면 2차 모멘트 [cm⁴] (x = 가로축, y = 세로축)
    double zx = 0.0, zy = 0.0;      // 단면계수 [cm³]
    bool   special = false;         // KS 표의 * 표시: 범용품이 아닌 치수
    QString note;                   // 이 크기에만 보이는 안내

    bool isValid() const { return H > 0.0; }
    bool isAngle() const { return kind == Kind::EqualAngle || kind == Kind::UnequalAngle; }
    bool isChannel() const { return kind == Kind::TaperChannel || kind == Kind::ParallelChannel; }
};

// 규격표 전체 (처음 부를 때 JSON 을 읽어 기억)
const QVector<Size> &kSizes();
// 도면에 쓰는 이름. 예) H-200×100×5.5×8 (경사 ㄷ형강은 KS 규정대로 t1 까지만 적는다)
QString designation(const Size &s);
// 크기를 하나로 가리키는 글자 (기억·검색용). 이름과 달리 늘 t2 까지 들어간다
QString sizeKey(const Size &s);
// 종류와 sizeKey 로 찾기 (없으면 isValid() == false)
Size findSize(Kind kind, const QString &key);

} // namespace steel

#endif // STEELSECTIONDATA_H
