#ifndef MECHPARTSJSONLOADER_H
#define MECHPARTSJSONLOADER_H

#include "angularcontactbearingdata.h"
#include "deepgroovebearingdata.h"
#include "mechpartstandards.h"
#include "selfaligningbearingdata.h"
#include "cylindricalrollerbearingdata.h"
#include "sphericalrollerbearingdata.h"
#include "taperedrollerbearingdata.h"
#include "thrustbearingdata.h"
#include "vpulleygroovedata.h"
#include "retainingringdata.h"
#include "steelsectiondata.h"

#include <QList>
#include <QString>
#include <QVector>

// ─────────────────────────────────────────────────────────────────────────
// mechpartsjsonloader.h — 기계부품 규격표를 외부 JSON 파일에서 읽어오는 로더.
// 재컴파일 없이 사용자가 Data/mechparts/{bolt,bearing}/*.json 파일을 직접 편집해 규격을
// 추가/수정할 수 있게 하기 위한 것 (gdtdialog.cpp의 resolveGdtDataDir() +
// QJsonDocument 프리셋 저장/불러오기 패턴을 그대로 따름).
//
// 여기 있는 함수들은 순수하게 "파일 읽기/JSON 파싱"만 담당한다 — 파일이 없거나
// 손상됐을 때 어떤 기본값으로 대체할지는 mechpartstandards.cpp의 공개 접근자
// 함수(kKsB1002HexBolts() 등)가 결정한다(항상 빈 QVector를 반환해 실패를 알림).
// ─────────────────────────────────────────────────────────────────────────

// Data/mechparts 폴더 위치 탐색: 1) exe 옆 Data/mechparts, 2) 상위 폴더의
// Data/mechparts(qmake debug/release 빌드), 3) 소스 루트의 Data/mechparts
// (개발 환경, APP_SOURCE_PATH가 정의된 디버그 빌드에서만).
QString resolveMechPartsDataDir();

// 각 규격표를 <resolveMechPartsDataDir()>/<fileName> 에서 읽어 반환한다.
// 파일이 없거나 JSON 파싱에 실패하거나(배열이 아니거나) 배열이 비어있으면
// 빈 QVector를 반환한다 — 호출부가 하드코딩된 기본값으로 대체해야 한다.
QVector<HexBoltSize>    loadHexBoltSizesFromJson(const QString &fileName = QStringLiteral("bolt/hexbolt.json"));
QVector<WrenchBoltSize> loadWrenchBoltSizesFromJson(const QString &fileName = QStringLiteral("bolt/wrenchbolt.json"));
QVector<HHBoltSize>     loadHHBoltSizesFromJson(const QString &fileName = QStringLiteral("bolt/hhbolt.json"));
QVector<HBBoltSize>     loadHBBoltSizesFromJson(const QString &fileName = QStringLiteral("bolt/hbbolt.json"));
// 육각너트 — 치수가 성립하지 않는 행(d <= 0, s <= d, m <= 0)은 건너뛴다.
QVector<HexNutSize>     loadHexNutSizesFromJson(const QString &fileName = QStringLiteral("nut/hexnut.json"));
// 일반 V벨트 풀리 홈 (M·A~E) — 치수가 성립하지 않는 행(폭·깊이·각도)은 건너뛴다.
QVector<VPulleyGroove>  loadVPulleyGroovesFromJson(const QString &fileName = QStringLiteral("pulley/vgroove.json"));
QVector<VPulleyBody>    loadVPulleyBodiesFromJson(const QString &fileName = QStringLiteral("pulley/vbody.json"));
// C형 멈춤링 (KS B 1336) — 홈·링 치수의 크기 순서가 맞지 않는 행은 건너뛴다.
QVector<RetainingRingSize> loadRetainingRingsFromJson(const QString &fileName = QStringLiteral("retainingring/ctype.json"));
// 형강 (KS D 3502)
QVector<steel::Size> loadSteelSectionsFromJson(const QString &fileName = QStringLiteral("steelsection/ksd3502.json"));
// 와셔 — 평와셔·스프링 와셔가 같은 형식이라 파일 이름만 다르다.
// 치수가 성립하지 않는 행(안지름 <= 0, 바깥지름 <= 안지름, 두께 <= 0)은 건너뛴다.
QVector<WasherSize>     loadWasherSizesFromJson(const QString &fileName);
// 키 — woodruff 가 true 면 반달키(d0 필요), false 면 평행키.
// 치수가 성립하지 않는 행(b, h <= 0, 모따기가 너무 큼, 반달키의 h 가 반지름 이상)은 건너뛴다.
QVector<KeySize>        loadKeySizesFromJson(const QString &fileName, bool woodruff);
// 핀 — 모든 종류가 같은 형식 (r1Min·r1Max 는 맞춤 핀, a 는 테이퍼 핀, aMin·aMax·s·d1Min·d1Max 는 스프링 핀, b·eyeMin·eyeMax 는 분할 핀, M·P·d3 등은 나사붙이 테이퍼 핀에만 있다).
// 호칭이 없거나(출처를 적은 줄) 치수가 성립하지 않는 행은 건너뛴다.
QVector<PinSize>        loadPinSizesFromJson(const QString &fileName);
// kKsPreferredBoltLengths는 구조체 배열이 아니라 정수 배열이라 JSON 형태가 다르다
// (예: [10, 12, 16, ...]) — 별도 파서로 분리.
QVector<int>            loadBoltLengthsFromJson(const QString &fileName = QStringLiteral("bolt/boltlengths.json"));

// 베어링 규격표 — 기본값 대체는 각 *bearingdata.cpp 의 all() 쪽에서 한다.
// 호칭(name)이 없거나 치수가 성립하지 않는 행(d <= 0, D <= d, 폭/높이 <= 0)은 건너뛴다.
QList<DeepGrooveBearingSpec>    loadDeepGrooveBearingsFromJson(const QString &fileName = QStringLiteral("bearing/deepgroovebearing.json"));
QList<TaperedRollerBearingSpec> loadTaperedRollerBearingsFromJson(const QString &fileName = QStringLiteral("bearing/taperedrollerbearing.json"));
QList<AngularContactBearingSpec> loadAngularContactBearingsFromJson(const QString &fileName = QStringLiteral("bearing/angularcontactbearing.json"));
QList<SelfAligningBearingSpec>  loadSelfAligningBearingsFromJson(const QString &fileName = QStringLiteral("bearing/selfaligningbearing.json"));
QList<CylindricalRollerBearingSpec> loadCylindricalRollerBearingsFromJson(const QString &fileName = QStringLiteral("bearing/cylindricalrollerbearing.json"));
QList<SphericalRollerBearingSpec> loadSphericalRollerBearingsFromJson(const QString &fileName = QStringLiteral("bearing/sphericalrollerbearing.json"));
// 스러스트: 단식(511~514)과 복식(522~524)은 필드가 달라 파일을 나눈다.
QList<ThrustBearingSpec>        loadThrustBearingsFromJson(const QString &fileName = QStringLiteral("bearing/thrustbearing.json"));
QList<ThrustBearingSpec>        loadDoubleThrustBearingsFromJson(const QString &fileName = QStringLiteral("bearing/thrustbearing_double.json"));

#endif // MECHPARTSJSONLOADER_H
