#ifndef DXFOLDSHAPES_H
#define DXFOLDSHAPES_H

#include "dxfcommon.h"
#include <QLineF>
#include <QList>
#include <QPainterPath>
#include <QString>

// =============================================================================
// DxfOldShapes — 옛 형식 객체 읽기 (POLYLINE + VERTEX, SOLID, TRACE, 3DFACE)
//
// 이 객체들은 AutoDraft 에 같은 종류가 없어서 선·호·채움으로 바꿔 들여온다.
//  - POLYLINE : 꼭짓점이 VERTEX 라는 별도 객체로 이어지고 SEQEND 로 끝난다.
//               일반 폴리라인 외에 그물면(mesh)·다면체(polyface)도 같은 이름을 쓴다.
//  - SOLID / TRACE : 3·4번째 점의 순서가 엇갈려 있는 채움 사각형(삼각형)
//  - 3DFACE   : 3D 가구 블록 등에 쓰인 면. 평면에서는 테두리 선으로 보인다.
// =============================================================================
namespace DxfOldShapes {

// 위 종류의 그룹 코드를 읽는다. 읽었으면 true (호출한 쪽은 다음 줄로 넘어간다)
bool readCode(DxfEntityData &data, int code, const QString &value);

// VERTEX 하나를 앞에서 시작한 POLYLINE 에 붙인다
void addVertex(DxfEntityData &polyline, const DxfEntityData &vertex);

// 그물면·다면체인가 (아니면 일반 폴리라인)
bool isMesh(const DxfEntityData &polyline);

// 그물면·다면체의 모서리 선 (겹치는 선은 한 번만, 평면에서 점이 되는 선은 뺌)
QList<QLineF> meshEdges(const DxfEntityData &polyline);

// 일반 폴리라인을 뒤집힌 면(230 = -1)에서 도면 좌표로 옮긴다
void applyFlippedPlane(DxfEntityData &polyline);

// SOLID / TRACE 의 채움 영역
QPainterPath solidPath(const DxfEntityData &data);

// 3DFACE 의 보이는 테두리 선
QList<QLineF> faceEdges(const DxfEntityData &data);

} // namespace DxfOldShapes

#endif // DXFOLDSHAPES_H
