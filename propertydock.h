#ifndef PROPERTYDOCK_H
#define PROPERTYDOCK_H

#include "scenesymbolregistry.h"
#include "holesectiongenerator.h"
#include <QDockWidget>
#include <QIcon>
#include <QMap>
#include <QPointer>
#include <QTableWidget>
#include <QVariant>

class SelectionManager;
class LayerManager;
class IAppContext;
class MyGraphicsScene;
class QGraphicsItem;
class QDoubleSpinBox;
class QComboBox;
class QPushButton;
class CadItem;

class PropertyDock : public QDockWidget {
    Q_OBJECT
public:
    explicit PropertyDock(IAppContext *appContext, QWidget *parent = nullptr);
    void setSelectionManager(SelectionManager *mgr);
    void onSelectionChanged(const QList<QGraphicsItem *> &items);

public slots:
    void onPropertyChanged(int row, int column);
    void onLayerChanged(const QString &layerName);
    // [신규] SymbolLayer/TextLayer처럼 객체 자체에 독립적으로 저장된 "레이어 이름" 값을
    // 콤보박스로 편집할 때 쓰는 범용 슬롯 (onLayerChanged와 달리 아이템의 layerName()/pen()이
    // 아니라 setProperty(key, ...)로 반영되는 개별 속성이다). index로 받아야
    // " 현재 레이어 "(빈 문자열 데이터) 항목을 텍스트가 아닌 itemData로 정확히 구분할 수 있다.
    void onLayerNamePropertyChanged(int index);
    void onBoolPropertyChanged(const QString &value);
    // [신규] Hole의 탭가공/카운터보어/카운터싱크 On-Off 체크박스 전용
    // (onBoolPropertyChanged는 QComboBox 전용이라 QCheckBox::toggled(bool) 시그니처와 안 맞음)
    void onCheckBoxPropertyChanged(bool checked);
    void onTolTypeChanged(int index);
    void onDoublePropertyChanged(double value);
    // [신규] 구멍 지름 스핀박스 전용 - 화살표 클릭마다 뜨면 안 되는 "연결된 구멍 단면"
    // 확인 다이얼로그를, 편집이 끝난 시점(포커스 아웃/Enter)에 한 번만 띄운다.
    void onHoleDiameterEditingFinished();

    void onPrefixChanged(const QString &text);
    void onPrecisionChanged(int index);
    void onFitCodeChanged(const QString &text); // [신규] 끼워맞춤 등급기호(FitCode) 편집 슬롯
    // [신규] 편집 가능한 콤보박스(현재는 ThreadSpec)를 위한 범용 텍스트 속성 편집 슬롯.
    // onFitCodeChanged와 달리 다른 필드에 부가 반영(Suffix 동기화 등) 없이 그 키 하나만 갱신한다.
    void onComboTextPropertyChanged(const QString &text);

    // 심볼 편집 슬롯
    void onSymbolSpinboxFinished();
    void onSymbolFrameTypeChanged(int index);
    void onSymbolDoorShapeClicked(int shapeIndex);   // 문 형태(5종) 치환
    void onSymbolWindowShapeClicked(int shapeIndex); // 창문 형태(7종) 치환
    void onSymbolWindowDoubleChanged(int index);     // 단창(0)/복창(1) 전환
    void onSymbolWindowGlassToggled(bool on);        // 유리 표현선 on/off
    void onDeleteSymbol();
    // [3D 기계용] 판 시작 높이·두께 스핀박스 편집 완료 (엔터·포커스 아웃)
    void onPlateHeightFinished();
    // [3D 기계용] 판 깊이 맞춤 방식 바꿈 (없음·가운데·앞면·뒷면·앞면에서 거리) / 거리 편집 완료
    void onPlateAlignChanged(int index);
    void onPlateAlignDistFinished();
    // [3D 기계용] 회전체(원기둥 포함) 속성 편집 (2026-12-03)
    void onRevolveCylFinished();                 // 원기둥 지름·길이·모따기 편집 완료
    void onRevolveCylComboChanged(int index);    // 원기둥 표시(외형선/단면) · 끼워맞춤 콤보
    void onRevolveCylFitEdited(const QString &text);
    void onRevolveFitEdited(const QString &text); // 일반 회전체 원통면 끼워맞춤 (콤보 property "fitKey")
    void onRevolveMirrorToggled(bool on);
    // [3D 기계용] 축 구간 끼워맞춤 공차 콤보 편집 (콤보 property "seg" = 구간 번호, 2026-12-08)
    void onShaftFitEdited(const QString &text);
    // [3D 기계용] 회전체 배치 깊이 (2026-12-03)
    void onPlacementDepthModeChanged(int index);
    void onPlacementDepthFinished();
    // [3D 기계용] 하우징 구멍 선의 구멍 지름 편집 완료 (2026-12-08)
    void onHousingHoleDiaFinished();

private:
    // [3D 기계용] 선 하나를 골랐고 그 선이 판(단독 돌출)의 경계 스케치나 투상도 선이면
    //   선 속성 아래(m_extTable2)에 판 높이·두께 편집 표를 덧붙인다. 구멍처럼 m_extTable2 를 쓰는 중이면 안 붙임
    void showPlateSection();
    // 판 표의 값들을 지금 기록으로 다시 채움 (편집 뒤)
    void refreshPlateValues();
    // 편집 값을 판 기록에 적용 — 투상도를 다시 만들면 선택·표가 바뀌어 스핀박스가 지워질 수 있으므로
    //   시그널 처리 중이 아니라 이벤트 루프로 돌아온 뒤(QTimer 0) 실행
    void applyPlateHeight();
    // 깊이 맞춤 편집 값을 기록에 적용 (applyPlateHeight 와 같은 이유로 이벤트 루프로 돌아온 뒤)
    void applyPlateAlign();
    void updateDisplay();
    void showSymbolProperties(const SymbolInfo &info);
    // [3D 기계용] 축: 마지막으로 클릭한 지점의 구간 + 구간 표
    void showShaftProperties(const SymbolInfo &info, const QString &uuid);
    // 축 구간 공차 콤보 값을 축 기록(Params)에 적용 — 되돌리기 가능.
    //   축 데이터(3D·간섭 검사용)만 바꾸고 도면 지름 치수 글은 그대로 둔다.
    //   표를 다시 그리므로 시그널 처리 중이 아니라 이벤트 루프로 돌아온 뒤(QTimer 0) 실행
    void applyShaftFits();
    // [3D 기계용] 회전체 (2026-12-03): 원기둥이면 지름·길이·모따기·끼워맞춤·표시 편집,
    //   일반 단면 회전체면 길이·최대 지름(읽기) + 원통면마다 끼워맞춤 · 미러 편집. 배치 수
    void showRevolveProperties(const SymbolInfo &info, const QString &uuid);
    // 편집 값 적용 — 다시 그리면 선택·표가 바뀌므로 이벤트 루프로 돌아온 뒤(QTimer 0)
    void applyRevolveCylinder();
    void applyRevolveFits();
    void applyRevolveMirror();
    // [3D 기계용] 배치 선 하나를 골랐을 때 배치 표 (원본·자리·깊이 기준·값·축 Z·뒤집기·하우징 구멍)
    void showPlacementProperties(const QString &placementUuid);
    void applyPlacementDepth();
    // [3D 기계용] 부품 배치가 낸 하우징 구멍 선이면 아래 표(m_bottomTable)에 3D 구멍 지름 표 덧붙임 (2026-12-08)
    void showHousingHoleSection();
    void applyHousingHoleDia();
    static QString formatSymbolType(const QString &type);
    void rebuildSymbol(MyGraphicsScene *scene, const QString &groupId,
                       const SymbolInfo &oldInfo, const SymbolInfo &newInfo);
    void clearTables();
    QString formatValue(const QVariant &val);
    QString translateKey(const QString &key);
    // 해칭 패턴 미리보기 아이콘 (패턴마다 한 번만 만들어 캐시)
    static QIcon hatchPatternIcon(class HatchPatternManager *pm, const QString &name);
    // [신규] Hole의 지름에 영향을 주는 속성(Diameter/ThreadSpec/CbDiameter/CsDiameter 및
    // 관련 On-Off 체크박스)이 바뀔 때, HoleTool이 함께 만든 중심선(HOLE_DATA_GROUP_ID로
    // 연결된 독립 LineItem)의 길이도 같이 재계산한다. ci가 연결된 중심선이 없으면 아무 일도 안 한다.
    void syncHoleCenterLines(CadItem *ci);

    // ci(Hole)의 속성이 바뀐 뒤 호출. 연결된 단면이 있으면 하이라이트하고 확인 다이얼로그를
    // 띄워 "예"를 누른 경우에만 기존 단면을 지우고 같은 위치/방향으로 다시 생성한다.
    // [수정] 속성 위젯(체크박스 등)의 시그널 처리 도중에 호출되므로 즉시 실행하지 않고 큐에
    // 쌓았다가 이벤트 루프로 돌아온 뒤(flushPendingSectionSync) 처리한다. 하이라이트가 선택을
    // 바꿔 updateDisplay()가 위젯을 삭제하기 때문.
    void confirmAndSyncHoleSections(CadItem *ci);
    void flushPendingSectionSync();
    // [3D 기계용] 바뀐 구멍(+ 대칭 짝) 자리와 겹치는 부품의 투상도를 다시 그림 (단면 정면·평면도 숨은선 등, 2026-12-08)
    void syncHoleProjections(const QList<CadItem *> &holes);

    // [신규] 켜져 있는 카운터보어/카운터싱크 지름을 구멍의 현재 탭 규격에 맞춰 갱신한다
    // (MyHole::suggestedCbDiameter/suggestedCsDiameter). cb/cs로 대상을 고른다.
    void syncHoleHeadDiameters(CadItem *ci, bool cb, bool cs);
    // [구멍 입력 검사] 구멍 설정창과 같은 규칙(HoleInputCheck).
    //   값 입력: key 를 value 로 바꾸면 구멍이 잘못되는가 → 문제 문구(빈 문자열이면 정상). 잘못되면 적용하지 않는다.
    QString holeValueProblem(CadItem *ci, const QString &key, const QString &value) const;
    //   켜기/관통→막힘 전환 뒤: 아직 0 인 값이 있으면 무엇을 입력해야 하는지 알린다
    void warnIncompleteHoles();

    // [신규] 탭가공된 구멍의 기본(드릴)지름이 바뀔 때(텍스트 편집/스핀박스 공용) 호출.
    // 기존 규격의 피치는 유지한 채 호칭지름(=골지름선 위치)을 새 드릴지름 + 피치로 다시
    // 계산해 ThreadSpec을 갱신한다 — onComboTextPropertyChanged의 ThreadSpec→Diameter
    // 갱신(탭드릴 근사식: 드릴지름 = 호칭지름 - 피치)을 역으로 적용한 것.
    void syncThreadedHoleMajorDiameter(CadItem *ci, double newDrillDiameter);

    IAppContext  *m_appContext;
    QTableWidget *m_topTable;
    QTableWidget *m_bottomTable;
    QTableWidget *m_extTable;
    QTableWidget *m_extTable2; // [신규] Hole 전용 3번째 그룹(탭가공/카운터보어/카운터싱크 중 3번째 활성 항목)
    QPushButton  *m_deleteSymbolBtn = nullptr;
    QList<QGraphicsItem *> m_selectedItems;
    QPointer<SelectionManager> m_currentManager;
    bool    m_isUpdating  = false;
    QList<CadItem *> m_pendingSectionSync;
    QString m_currentGroupId;   // 현재 선택된 심볼 UUID

    // [3D 기계용] 판 높이·두께 편집 표
    QString m_plateUuid;                        // 표에 띄운 판 (없으면 빈 문자열)
    QPointer<MyGraphicsScene> m_plateScene;     // 그 판의 도면 (편집 중 선택 선이 지워져도 쓸 수 있게 따로 둠)
    QPointer<QDoubleSpinBox> m_plateBottom;     // 시작 높이 (밑면) — 표를 다시 그리면 지워지므로 QPointer
    QPointer<QDoubleSpinBox> m_plateThick;      // 두께
    int m_plateTopRow = -1;                     // 윗면 높이(읽기 전용) 줄
    double m_pendingBottom = 0.0;               // 편집 완료 시 값 (적용은 이벤트 루프로 돌아온 뒤)
    double m_pendingThick = 0.0;
    // 깊이 맞춤 (기준 판이 있을 때만 콤보·거리 칸)
    QPointer<QComboBox> m_plateAlign;           // 없음 · 가운데 · 앞면 · 뒷면 · 앞면에서 거리
    QPointer<QDoubleSpinBox> m_plateAlignDist;  // 앞면에서 거리
    QString m_plateAlignHost;                   // 기준 판 UUID
    int m_pendingAlignIndex = 0;
    double m_pendingAlignDist = 0.0;

    // [3D 기계용] 회전체 표 (2026-12-03)
    QString m_revUuid;                          // 표에 띄운 회전체
    QPointer<MyGraphicsScene> m_revScene;
    QPointer<QDoubleSpinBox> m_revD, m_revL, m_revC;   // 원기둥 지름·길이·모따기
    QPointer<QComboBox> m_revFit;               // 원기둥 바깥 면 끼워맞춤
    QPointer<QComboBox> m_revView;              // 원기둥 표시: 0 외형선 / 1 단면
    QList<QPointer<QComboBox>> m_revFitBoxes;   // 일반 회전체 원통면 끼워맞춤 (property "fitKey")
    bool m_revPendingMirror = false;
    bool m_revApplyQueued = false;              // 적용 예약 중 (같은 편집이 여러 번 오지 않게)

    // [3D 기계용] 축 구간 공차 편집 (2026-12-08)
    QString m_shaftUuid;                        // 표에 띄운 축
    QPointer<MyGraphicsScene> m_shaftScene;
    QList<QPointer<QComboBox>> m_shaftFitBoxes; // 구간별 끼워맞춤 콤보 (property "seg")
    bool m_shaftApplyQueued = false;            // 적용 예약 중

    // [3D 기계용] 배치 표 (2026-12-03)
    QString m_plcUuid;
    QPointer<MyGraphicsScene> m_plcScene;
    QPointer<QComboBox> m_plcMode;              // 가운데 · 앞면 · 뒷면 · 절대
    QPointer<QDoubleSpinBox> m_plcVal;
    bool m_plcApplyQueued = false;

    // [3D 기계용] 하우징 구멍 선 표 (2026-12-08)
    QString m_hhPlacement;                      // 구멍을 낸 배치
    QPointer<MyGraphicsScene> m_hhScene;
    QPointer<QDoubleSpinBox> m_hhSpin;          // 구멍 지름
    double m_hhPartD = 0.0;                     // 그 자리 부품 지름 (고침 값 키)
    double m_hhPendingDia = 0.0;
    double m_hhShownDia = 0.0;                  // 표에 띄운 지름 (같은 값이면 적용 안 함)
    bool m_hhApplyQueued = false;
};

#endif // PROPERTYDOCK_H