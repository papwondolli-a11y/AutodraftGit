#ifndef HOLEDATA_H
#define HOLEDATA_H

// QGraphicsItem::setData() 키 — Hole과 HoleTool이 함께 생성하는 중심선(HoleItem의 도형이
// 아니라 전용 레이어의 독립 LineItem 2개)을 같은 세션 안에서 연결해, 지름/나사규격 등이
// 바뀔 때 중심선 길이도 같이 갱신할 수 있게 한다.
// 200번대는 multilinedata.h/planarchdata.h가 이미 사용 중이라 220 사용.
static constexpr int HOLE_DATA_GROUP_ID = 220; // QString UUID (같은 구멍 = 같은 ID)

// HoleSectionTool이 만드는 단면(HoleItem과 실시간 연동되지 않는 독립 LineItem들)을 원본
// 구멍과 연결하는 태그. HOLE_DATA_GROUP_ID(중심선용)와는 값이 같아도 역할이 다르므로
// 별도 role로 분리해 중심선 동기화 로직이 단면 선을 잘못 건드리지 않게 한다.
// 배치 정보(topCenter/direction/materialThickness)도 함께 저장해 두어야, 구멍 속성이
// 바뀌었을 때 같은 위치·방향으로 단면을 다시 생성(재계산)할 수 있다.
static constexpr int HOLE_SECTION_GROUP_ID = 221;             // QString UUID (원본 구멍의 HOLE_DATA_GROUP_ID)
static constexpr int HOLE_SECTION_TOP_X = 222;                 // double
static constexpr int HOLE_SECTION_TOP_Y = 223;                 // double
static constexpr int HOLE_SECTION_DIR_X = 224;                 // double
static constexpr int HOLE_SECTION_DIR_Y = 225;                 // double
static constexpr int HOLE_SECTION_MATERIAL_THICKNESS = 226;    // double

// 대칭 편집 2단계 (2026-12-05, HoleSymLink): 대칭 부품에서 거울 자리에 함께 만든 짝 구멍 묶음.
// 같은 값(UUID)을 가진 HoleItem 끼리 짝 — 속성·이동·지우기가 같이 따라감. 파일에 "holeSymGroup" 으로 저장
static constexpr int HOLE_DATA_SYM_GROUP = 227;                 // QString UUID

// 대칭 편집 — 판 측면도·평면도의 "뒷면 구멍" (2026-12-07, 사용자 보고: 측면도에 놓은 탭 구멍의 좌우 대칭면
// 짝이 생기지 않았음). 보는 방향과 수직인 대칭면의 거울 짝은 같은 도면 자리에 있지만 반대쪽(뒷)면에서 파고든다.
// 이 표시가 붙은 HoleItem 은 판 구멍 계산(PlateView::holes)에서 입구를 뷰의 뒷면으로 잡고,
// 그 뷰 화면에서는 늘 숨긴다(앞면 구멍과 겹치므로 — MECH_CONCEALED_HOLE). 파일에 "holeFarFace" 로 저장
static constexpr int HOLE_DATA_FAR_FACE = 228;                  // bool

#endif // HOLEDATA_H
