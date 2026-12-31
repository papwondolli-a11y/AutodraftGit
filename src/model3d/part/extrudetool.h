#ifndef EXTRUDETOOL_H
#define EXTRUDETOOL_H

#include "abstracttool.h"
#include "extrudefeature.h"
#include "extrudetarget.h"

#include <QDialog>
#include <QList>
#include <QPainterPath>
#include <QPointF>
#include <QRectF>

class QCheckBox;
class QDoubleSpinBox;
class QLineEdit;

// ─────────────────────────────────────────────────────────────────────────────
// ExtrudeTool — 메뉴 "3D 기계용 > 돌출" (명령 ext3d)
//   ① 공간 고르기: 경계 객체 선택(클릭·윈도우·크로싱, 엔터) → 내부 공간 클릭(여러 곳, 엔터)
//      닫힌 객체(원·전체 타원·닫힌 폴리라인) 하나만 고르면 내부 공간 클릭 없이 그 모양 그대로
//      단면 회전체의 좌·우측면도에 그린 공간 (투상 원도 경계)
//   ② 설정창: 대상 · 방향 · 이름 · 시작 · 깊이 · [합치기] (ExtrudeDialog — 도면에 대상 강조·방향 화살표 미리보기)
//   ③ (새 판이고 도면에 다른 판이 있으면) 깊이를 맞출 기준 판 클릭 → 깊이 맞춤 창(가운데·앞면·뒷면·거리), 엔터 = 건너뛰기
//   → ExtrudeFeature 등록 → 3D·다른 투상도 갱신
// ─────────────────────────────────────────────────────────────────────────────
class QComboBox;
class QGraphicsItem;
class QLabel;

// 돌출·파내기 설정창: 대상(어느 부품의 어느 뷰) · 방향(대상에 따라 정해짐, 읽기 전용) · 이름 · 시작 · 깊이 · 합치기/대칭/관통
//   대상의 첫 항목 = 자동 판단값. 대상이나 값이 바뀌면 previewChanged → 도구가 도면 미리보기를 다시 그린다.
class ExtrudeDialog : public QDialog {
    Q_OBJECT
public:
    // canKeep = 고른 선으로 윤곽을 만들 수 있음, keepOnly = 내부 점을 고르지 않음 (윤곽 안쪽만 남기기만 가능)
    ExtrudeDialog(MyGraphicsScene *scene, const QList<ExtrudeTarget> &targets, bool cut, QWidget *parent = nullptr,
                  bool canKeep = false, bool keepOnly = false);
    ExtrudeTarget target() const;
    ExtrudeValues values() const;   // 시작·깊이·대칭·관통
    QString partName() const;
    bool merge() const;

signals:
    void previewChanged();

private slots:
    int keepTwin() const;                  // 합친 판의 측면도: 같은 뷰의 판 ↔ 회전체 대상 번호 (없으면 -1)
    void onTargetChanged(int index);
    void onValueChanged();
    void onInsideToggled(bool on);      // 안쪽에서 시작(판 돌기): 시작 거리 칸 보이기
    void onKeepToggled(bool on);        // 고른 윤곽 안쪽만 남기기: 관통 칸 보이기 (처음 켜면 관통도 켬)
    void onSymmetricToggled(bool on);   // 가운데 기준(대칭): 시작 높이 칸 이름·값 바꿈

private:
    QString defaultName(const ExtrudeTarget &t) const;

    MyGraphicsScene *m_scene = nullptr;
    QList<ExtrudeTarget> m_targets;
    bool m_cut = false;
    bool m_canKeep = false;          // 고른 선으로 윤곽을 만들 수 있음
    bool m_keepOnly = false;         // 내부 점이 없어 윤곽 안쪽만 남기기만 됨
    bool m_keepAsked = false;        // 윤곽 남기기를 한 번이라도 켰음 (관통 기본값은 처음 한 번만)
    int m_lastType = -1;             // 바로 앞 대상 종류 (종류가 바뀔 때만 시작값을 기본값으로)
    QString m_autoName;              // 자동으로 넣은 이름 (사용자가 고쳤으면 그대로 둠)
    QComboBox *m_target = nullptr;
    QLabel *m_direction = nullptr;
    QLabel *m_warning = nullptr;     // 공간이 대상 측면도와 떨어져 있음
    QLineEdit *m_name = nullptr;
    QLabel *m_offsetLabel = nullptr; // 시작 거리 ↔ 시작 높이
    QLabel *m_depthLabel = nullptr;  // 깊이 ↔ 두께 (새 판)
    QDoubleSpinBox *m_offset = nullptr;
    QLabel *m_startNote = nullptr;   // 시작 Z 자동 설명
    QDoubleSpinBox *m_depth = nullptr;
    QCheckBox *m_merge = nullptr;
    QCheckBox *m_inside = nullptr;      // 안쪽에서 시작 (판 돌기 — 리브)
    QCheckBox *m_through = nullptr;
    QCheckBox *m_keep = nullptr;     // 고른 윤곽 안쪽만 남기기 (회전체 측면도 파내기)
    // 새 판(대상 없음)만: 가운데 기준(대칭) — 켜면 시작 높이 = 두께의 가운데 Z (조립: 하우징 깊이 가운데 = Z 0 = 축선)
    QCheckBox *m_symmetric = nullptr;
};

class ExtrudeTool : public AbstractTool {
    Q_OBJECT
public:
    explicit ExtrudeTool(QObject *parent = nullptr);

    void activate(MyGraphicsScene *scene) override;
    void deactivate() override;
    void onUndoApplied() override; // 취소돼 사라진 객체를 놓음
    void mousePress(QPointF pos, Qt::MouseButton button) override;
    void mouseMove(QPointF pos) override;
    void keyPress(QKeyEvent *event) override;
    bool processCommand(const QString &command) override;

protected:
    bool m_cut = false;      // 파내기 도구 (CutTool)

private slots:
    void updatePreview();    // 설정창의 대상·값이 바뀜 → 도면 미리보기 다시

private:
    enum State { SelectObjects, AreaPick, AlignPick };

    void showPrompt();
    // 고른 윤곽 안쪽만 남기기 (파내기, 2026-12-27): 내부 점 없이 엔터 → 고른 선들의 바깥 테두리로 설정창
    void finishOutline();
    // ① 경계 객체 선택 끝 (엔터·오른쪽 클릭): 닫힌 객체 하나면 바로 돌출, 아니면 내부 공간 고르기로
    void finishSelection();
    // 고른 객체 하나를 선택 목록에 넣거나 뺌 (다시 클릭하면 빠짐)
    void toggleSelected(CadItem *item);
    // 고른 객체 표시를 지우고 목록 비움
    void clearSelected();
    // 고른 객체만 경계로, picks 점들을 둘러싼 공간 (해칭·안 보이는 객체·중심선 레이어는 경계가 아님)
    QPainterPath selectedRegion(const QList<QPointF> &picks) const;
    QList<CadItem *> boundaryItems() const;
    // 고른 내부 점으로 찾은 공간을 돌출·파내기 (복합모양 B 는 없앰 — 사각 안 아무 선이나 판이 되어 지운 판이 되살아남)
    void finishArea();
    // 같은 공간을 다른 대상으로 돌출한 옛 기록을 어떻게 할지 물어봄. false = 취소. remove = 지울 기록
    bool askOldRecords(const ExtrudeTarget &t, QWidget *parent, QStringList &remove);
    void clearPreview();
    void cancelTool();
    // 설정창 값(m_pend*)으로 실제 등록 — align.host 가 있으면 새 판의 깊이를 그 판에 맞춤
    void commitExtrude(const ExtrudeFeature::DepthAlign &align);
    // AlignPick: 클릭한 기준 판으로 깊이 맞춤 창 → 확인이면 등록
    void pickAlignHost(const QPointF &pos);

    State m_state = SelectObjects;
    QList<CadItem *> m_selected;              // 고른 경계 객체
    QSet<CadItem *> m_clicked;                // 그중 하나씩 클릭해 고른 것 (투상 원도 남길 윤곽으로 씀)
    bool m_boxDragging = false;               // 빈 곳 클릭 → 윈도우(→)/크로싱(←) 사각 두번째 점 기다리는 중
    QPointF m_box1;                           // 그 사각의 첫 점
    QRectF m_box;                             // 기록용 경계 사각 = 고른 객체들을 감싸는 사각
    QList<QPointF> m_picks;
    QPainterPath m_region;
    QPainterPath m_outline;                   // 고른 선들을 합친 바깥 테두리 (파내기: 윤곽 안쪽만 남기기)
    ExtrudeDialog *m_dialog = nullptr;        // 설정창이 열려 있는 동안만
    // 설정창을 닫은 뒤 등록 전까지 (깊이 맞춤 기준 판 고르는 동안) 들고 있는 값
    ExtrudeTarget m_pendTarget;
    ExtrudeValues m_pendValues;
    QString m_pendName;
    bool m_pendMerge = false;
    QStringList m_pendOld;                    // 지울 옛 기록
    QList<QGraphicsItem *> m_preview;         // 임시 미리보기 도형
};

// CutTool — 메뉴 "3D 기계용 > 파내기" (명령 cut3d): 돌출과 같은 공간 고르기, 재료를 뺀다
//   판의 측면도·보조 투상도 안 = 그 면에서 안쪽으로, 판 정면(판 공간 안 닫힌 모양) = 앞면에서 −Z, 회전체 측면도 = 끝면에서 홈
class CutTool : public ExtrudeTool {
    Q_OBJECT
public:
    explicit CutTool(QObject *parent = nullptr);
};

#endif // EXTRUDETOOL_H
