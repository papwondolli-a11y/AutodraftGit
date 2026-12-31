#ifndef BOOLTOOL_H
#define BOOLTOOL_H

#include "abstracttool.h"

#include <QDialog>
#include <QList>
#include <QPainterPath>
#include <QPointF>
#include <QString>
#include <QTransform>
#include "holefeature.h"          // PlateHole

class QGraphicsItem;
struct ExtrudeInfo;
class QLabel;
class QLineEdit;
class QRadioButton;

// ─────────────────────────────────────────────────────────────────────────────
// 부품 합치기 (메뉴 "3D 기계용 > 부품 합치기", 명령 bool3d)
//   ① 남길 판 A 클릭 → ② 도구 판 B 클릭 → 설정창(합치기 A∪B / 빼기 A−B / 겹침 A∩B, 이름)
//   B 로 판 부품 배치(부품 배치로 놓은 판)도 고를 수 있다 (2026-12-03): 배치 기록 BoolInto = A,
//     계산은 PartPlacement::prismMembers (합친 판 B 처럼). 설정창 [배치 선] = 하우징 외형에 흡수(기본) / 조립 선으로 남김.
//     A 와 닿지 않으면 경고하고 허용 (떨어진 덩어리 두 개인 한 부품)
//   도면에 A 주황 · B 파란 점선 · 결과 회색 채움 미리보기. 스케치 선은 그대로 (선을 고치면 결과도 따라감)
//   계산은 ExtrudeFeature::setBool / resolve (Z 범위가 같으면 평면 모양 하나, 다르면 Blender 불리언)
// 부품 합치기 풀기 (bool3dclear): 합친 판(A 또는 B)을 클릭하면 원래 두 판으로
// ─────────────────────────────────────────────────────────────────────────────
class BoolDialog : public QDialog {
    Q_OBJECT
public:
    BoolDialog(const QString &aText, const QString &bText, const QString &aName, QWidget *parent = nullptr);
    int op() const;                // ExtrudeFeature::BoolOp
    QString partName() const;
    void setNote(const QString &text);
    // B 가 배치(판 부품 배치)일 때 (2026-12-03): 겹침 남기기는 막고 [배치 선] 선택을 보임
    void setPlacementMode(bool on);
    bool keepPlacementLines() const;   // true = 조립 선으로 남김, false = 하우징 외형에 흡수(기본)

signals:
    void previewChanged();

private slots:
    void onToggled(bool on);

private:
    QRadioButton *m_union = nullptr;
    QRadioButton *m_subtract = nullptr;
    QRadioButton *m_intersect = nullptr;
    QLineEdit *m_name = nullptr;
    QLabel *m_note = nullptr;
    QWidget *m_linesRow = nullptr;     // [배치 선] 줄 (배치일 때만)
    QLabel *m_linesLabel = nullptr;
    QRadioButton *m_absorb = nullptr;  // 하우징 외형에 흡수
    QRadioButton *m_keep = nullptr;    // 조립 선으로 남김
};

class BoolTool : public AbstractTool {
    Q_OBJECT
public:
    explicit BoolTool(QObject *parent = nullptr);

    void activate(MyGraphicsScene *scene) override;
    void deactivate() override;
    void mousePress(QPointF pos, Qt::MouseButton button) override;
    void keyPress(QKeyEvent *event) override;

private slots:
    void updatePreview();          // 설정창의 방법이 바뀜 → 결과 미리보기 다시

private:
    void showPrompt();
    void finish();
    void cancelTool();
    void clearPreview();
    void drawPicked();             // 고른 A·B 강조
    // B 배치의 정면 모양 / 깊이 범위 / 회전체인가 — B 가 아직 배치되지 않은 원본(m_bSource)이면 그린 자리 기준으로 계산
    QPainterPath bPlacedShape() const;
    bool bZRange(double &z0, double &z1) const;
    bool bIsRevolve() const;

    // A 의 정면 모양 (판 묶음, 또는 단면 원기둥이면 원기둥 외곽)
    QPainterPath aShape() const;

    QString m_a;
    // A 가 단면 원기둥 (2026-12-05) — B 는 판형 배치만, 결과는 배치 props CylInto (PartPlacement::setCylinderBool)
    bool m_aCylinder = false;
    QString m_b;
    bool m_bPlacement = false;     // B 가 판 부품 배치 (2026-12-03)
    // B 가 배치 없이 판 옆에 직접 그린 원본 축·단면 회전체 (2026-12-04) — 확인하면 그린 자리에 배치를 만든 뒤 합침.
    //   이때 m_b 는 비어 있고 m_bPlacement = true
    QString m_bSource;
    BoolDialog *m_dialog = nullptr;
    QList<QGraphicsItem *> m_preview;
};

// 선택 모드에서 오른쪽 클릭: 합친 판이면 [스케치선 켜기 / 스케치선 끄기 / 합치기 풀기] 메뉴. 처리했으면 true
class BoolMenu {
public:
    static bool exec(IAppContext *ctx, MyGraphicsScene *scene, const QPointF &pos);
    // 합치기 풀기 (undo 매크로 포함) — 풀린 판 수
    static int unbool(IAppContext *ctx, MyGraphicsScene *scene, const QString &uuid);
    // 스케치선 끄기(hide) / 보기 — 끄면 결과 외형선만 그려 두고 스케치 선은 숨김 (undo 매크로 포함)
    static void setSketch(IAppContext *ctx, MyGraphicsScene *scene, const QString &a, bool hide);
    // 정면에서 결과 외형(drawOutline)이 구멍 단면 선으로 그리는 측면도·평면도 구멍들 — 정면 투상도는 이 구멍의 숨은선을
    //   그리지 않음 (같은 구멍이 숨은선과 외형선으로 두 번 그려졌음, 2026-12-27)
    static QList<PlateHole> frontSectionHoles(MyGraphicsScene *scene, const QString &a);
    // 합친 판 A 가 "단면"인가: A 와 합쳐진 판 B 들의 Z 범위가 모두 스케치 면(Z = 0)을 사이에 둠 (가운데 기준 대칭 돌출 등)
    static bool isSection(MyGraphicsScene *scene, const QString &a);
    // 스케치선 끈 합친 판의 결과 외형을 지금 모양으로 다시 그림 (부품 배치 구멍이 바뀌었을 때 등, undo 가능)
    static void refreshOutline(IAppContext *ctx, MyGraphicsScene *scene, const QString &a);
    // 재생성 레이어 기억 (2026-12-06, 사용자 요청: 절단·구멍 추가로 도면을 다시 그리면 레이어가 Default 로 바뀌었음)
    //   스케치를 숨긴 부품은 원본 선이 없어 현재 레이어로 그렸음 → 다시 그리기 직전에 지금 그려진 부품 선
    //   (투상도·결과 외형·단면도 — 선·호·원, 중심선·숨은선·치수선 레이어 제외) 중 가장 많은 레이어를 묶음별로 기억.
    //   rememberedLayer = 기억한 레이어 (묶음 A 기준, 없으면 빈 값) — 원본 스케치 레이어를 못 찾았을 때만 씀
    static void rememberLayer(IAppContext *ctx, MyGraphicsScene *scene, const QString &uuid);
    static QString rememberedLayer(IAppContext *ctx, MyGraphicsScene *scene, const QString &uuid);
    //   레이어 이름이 바뀌면 기억한 이름도 바꿈 (이 도면의 부품만)
    static void renameRememberedLayer(MyGraphicsScene *scene, const QString &oldName, const QString &newName);
    // 부품 합치기 직후: 단면이면 스케치선을 자동으로 끄고 단면 외형을 그린다 (사용자 요청 2026-11-28). 껐으면 true
    static bool autoSectionOutline(IAppContext *ctx, MyGraphicsScene *scene, const QString &a);
    // 스케치선을 끈 합친 부품 A 를 통째로 지움: 숨긴 스케치 선 + A·B 기록(투상도·붙은 돌기·파내기 포함). undo 매크로 안에서
    //   결과 외형선을 모두 지웠을 때 (ProjectionView::syncAfterErase) — 기록이 남으면 저장 모양으로 3D 에 계속 나옴
    static void deletePart(IAppContext *ctx, MyGraphicsScene *scene, const QString &a);
    // 결과 외형을 정면 단면(Z = 0 에서 자른 해칭)으로 / 정면도(기본)로 — props FrontSection (undo 매크로 포함)
    static void setFrontSection(IAppContext *ctx, MyGraphicsScene *scene, const QString &a, bool on);
    // [정면 단면으로 보기]의 절단 깊이 = 합친 부품 Z 범위(평면도 깊이)의 가운데. 3D 는 이 깊이 앞쪽을 잘라 보여 줌
    static bool frontSectionDepth(MyGraphicsScene *scene, const QString &a, double &zMid);
    // 판 측면·보조 투상도에서 붙인 돌기·파내기(plateBoss)를 Z 띠 조각(정면 도면 모양 × Z 구간)으로 (2026-12-08)
    //   정면 단면과 같은 계산 — 3D 보기 창의 Z 구간 모양(커터를 빼지 않는 화면용)에도 씀. paths/z0s/z1s 는 같은 길이
    static void bossBands(const ExtrudeInfo &boss, QList<QPainterPath> &paths, QList<double> &z0s, QList<double> &z1s);
    // 단면도 (단면도 만들기 C-C): 합친 부품(또는 판) A 를 Z = z 평면에서 자른 재료 (정면 좌표, 구멍 자리 뺌)
    //   zLo/zHi = 부품 전체 Z 범위. 재료가 없으면 false
    static bool cutRegion(MyGraphicsScene *scene, const QString &a, double z, QPainterPath &region, double *zLo = nullptr,
                          double *zHi = nullptr);
    // 단면도 그리기: 잘린 면 = 외형 + 해칭, 절단면 뒤(−Z 쪽) 판의 보이는 모서리 = 실선.
    //   정면 자리에서 offset 만큼 옮겨 그리고 선마다 뷰 태그 tag. undo 매크로 안에서
    static bool drawCut(IAppContext *ctx, MyGraphicsScene *scene, const QString &a, double z, const QPointF &offset,
                        const QString &tag);

    // ── 단면 평면 (2026-12-04, 사용자 요청: 정면도에서 단면선을 지정하여 단면 평면 생성) ──
    //   정면도 높이 y 의 가로 평면으로 자르고 위에서 내려다본 모양. 평면 좌표 = (X = 도면 X, Z = 깊이, + = 앞)
    // 정면도의 점 pos 를 품은 부품 → 묶음 A (판·합친 판 B·합친 배치 자리). 없으면 빈 문자열
    static QString frontPartAt(MyGraphicsScene *scene, const QPointF &pos);
    // 묶음 A 정면 범위 (도면 X, Y — 판·합친 판·회전체·돌기 모두)
    static bool frontBox(MyGraphicsScene *scene, const QString &a, QRectF &box);
    // 높이 y 에서 자른 재료 (평면 좌표, 구멍·회전체 속 빈 곳 뺌). yLo/yHi = 부품 정면 높이 범위. 재료가 없으면 false
    static bool planCutRegion(MyGraphicsScene *scene, const QString &a, double y, QPainterPath &region,
                              double *yLo = nullptr, double *yHi = nullptr);
    // 단면 평면 그리기: 잘린 면 = 외형 + 해칭, 절단면 아래로 보이는 판·회전체 모서리 = 실선.
    //   map = 평면 좌표 → 도면 (보통 X 그대로, 도면 Y = 기준 − Z). 선마다 뷰 태그 tag. undo 매크로 안에서
    //   layerHint = 외형선 레이어 (다시 그릴 때 이전 선의 레이어를 따라가게, 2026-12-06). 비었거나 없는 레이어면 예전 규칙
    static bool drawPlanCut(IAppContext *ctx, MyGraphicsScene *scene, const QString &a, double y, const QTransform &map,
                            const QString &tag, const QString &layerHint = QString());

private:
    // 결과 외형선 (뷰 태그 "boolout:<A>") 그리기 / 지우기 — undo 매크로 안에서
    static void drawOutline(IAppContext *ctx, MyGraphicsScene *scene, const QString &a);

public:
    // 판 a 의 결과 외형선(boolout:<a>)·정면 단면 절단선 지우기 (undo) — 부품 합치기에서 B 혼자 외형을 지울 때도 씀
    static void removeOutline(IAppContext *ctx, MyGraphicsScene *scene, const QString &a);
};

class UnboolTool : public AbstractTool {
    Q_OBJECT
public:
    explicit UnboolTool(QObject *parent = nullptr);

    void activate(MyGraphicsScene *scene) override;
    void mousePress(QPointF pos, Qt::MouseButton button) override;
    void keyPress(QKeyEvent *event) override;
};

#endif // BOOLTOOL_H
