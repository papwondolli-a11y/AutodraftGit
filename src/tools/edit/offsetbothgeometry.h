#ifndef OFFSETBOTHGEOMETRY_H
#define OFFSETBOTHGEOMETRY_H

#include "myentity.h"
#include "myvector.h"

#include <QPainterPath>
#include <vector>

// ─────────────────────────────────────────────────────────────
// OffsetBothGeometry : "양쪽 옵셋"의 순수 기하 계산 모음
//  - 화면(씬)·도구 상태와 무관하게, 원본 형상과 거리만으로 옵셋 형상을 만든다.
//  - 지원 형상: 선, 원, 호, 폴리라인(둥근 모서리 = bulge 포함)
// ─────────────────────────────────────────────────────────────
class OffsetBothGeometry {
public:
  // 계산 결과 구분
  enum Result {
    Ok,          // 정상
    Unsupported, // 지원하지 않는 객체 종류 (문자, 치수, 스플라인 등)
    TooLarge,    // 거리가 너무 커서 이 쪽 형상이 사라짐 (원 반지름보다 큼 등)
    BadCorner    // 직선과 호가 접선으로 이어지지 않은 폴리라인 (정확한 옵셋 불가)
  };

  // 옵셋된 형상 한 개 (type 에 따라 사용하는 값이 다르다)
  struct Shape {
    EntityType type = EntityType::Line;
    std::vector<MyVector> vertices; // 선(2점) / 폴리라인 꼭짓점
    std::vector<double> bulges;     // 폴리라인 구간별 곡률 (직선만 있으면 비어 있음)
    bool closed = false;            // 폴리라인 닫힘 여부
    MyVector center;                // 원·호 중심
    double radius = 0.0;            // 원·호 반지름
    double startAngle = 0.0;        // 호 시작각 (도)
    double spanAngle = 0.0;         // 호 사잇각 (도)
  };

  // 원본(entity)을 signedDist 만큼 옵셋한다.
  //  선·폴리라인 : + = 진행 방향의 왼쪽, - = 오른쪽
  //  원·호       : + = 바깥쪽,          - = 안쪽
  static Result offset(const MyEntity *entity, double signedDist, Shape &out);

  // 미리보기용 그리기 경로로 변환
  static QPainterPath toPath(const Shape &shape);

private:
  // 폴리라인 전용 계산 (꼭짓점마다 양옆 구간의 법선으로 모서리 위치를 구함)
  static Result offsetPolyline(const std::vector<MyVector> &srcVertices,
                               const std::vector<double> &srcBulges,
                               bool closed, double signedDist, Shape &out);
};

#endif // OFFSETBOTHGEOMETRY_H
