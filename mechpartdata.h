#ifndef MECHPARTDATA_H
#define MECHPARTDATA_H

#include <QGraphicsItem>

// QGraphicsItem::setData() 키 — 기계 부품(파라메트릭 3D) 식별용
//   기계 Tools 가 부품을 배치할 때 외형 폴리라인(닫힘)에 SceneSymbolRegistry UUID 를 붙인다.
//   레지스트리 항목: type "MechShaft" …, props "Params"(JSON) + 배치 기준(refX/refY).
//   .cdb 저장 시 Polyline 의 "mechPartId" 로 보존된다.
static constexpr int MECH_DATA_PART_ID = 240; // QString UUID
// 투상도(3D 기계용 > 투상도 만들기)로 생성된 선·원: 뷰 UUID (.cdb "mechViewId")
static constexpr int MECH_VIEW_ID = 241;
// 투상도에 그린 돌출(ExtrudeFeature) 선: 돌출 부품 UUID (깊이 이동에서 클릭으로 고르기)
static constexpr int MECH_EXTRUDE_ID = 242;
// 숨긴 투상도(3D 기계용 > 투상도 숨기기) 안에 있어 화면에서 숨긴 구멍(HoleItem) 표시 — bool (저장 안 함, 불러올 때 다시 계산)
static constexpr int MECH_CONCEALED_HOLE = 243;

// 반쪽 보기에서 숨는 쪽에 있어 화면에서만 숨긴 스케치 선 — bool (MECH_CONCEALED_HOLE 과 함께 붙음, 2026-12-25. .cdb "mechHalfSketch", 2026-12-28)
//   화면에만 안 보일 뿐 돌출·리브 공간의 경계로는 계속 쓴다 (isHalfHiddenSketch 로 확인)
static constexpr int MECH_HALF_SKETCH = 244;
// 회전체 측면도 반쪽 보기에서, 대칭선에 걸친 사용자 선(피치원·구멍 중심선 등) 대신 그린 잘린 사본 — bool (.cdb "mechHalfCopy", 2026-12-27)
//   원래 선은 화면에서만 숨김. 돌출 공간을 찾을 때는 원래 선을 쓰므로 사본은 경계가 아님
static constexpr int MECH_HALF_COPY = 245;
// Ctrl+C·Ctrl+V 로 붙여넣은 돌출·파내기 스케치 선 — "돌출 UUID#선 수;…" (저장 안 함, 2026-12-28)
//   구멍은 "hole" (HoleSymLink::pastedHolesIn — 대칭 짝용)
//   붙여넣기는 원본과 같은 자리에 겹쳐 생기므로, 그 선들을 옮길 때 새 자리에 같은 값의 돌출을 만든다
static constexpr int MECH_PASTE_EXTRUDE = 246;

// 반쪽 보기로 숨긴 스케치 선인가 (레이어까지 꺼졌으면 false — 보이는 선과 같은 조건)
inline bool isHalfHiddenSketch(const QGraphicsItem *it)
{
    return it && it->data(MECH_HALF_SKETCH).toBool() && (!it->parentItem() || it->parentItem()->isVisible());
}

#endif // MECHPARTDATA_H
