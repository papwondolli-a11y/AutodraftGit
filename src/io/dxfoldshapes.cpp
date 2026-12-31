#include "dxfoldshapes.h"
#include <QPolygonF>
#include <QSet>
#include <cstdlib>

namespace {

// POLYLINE 그룹 70 의 뜻
constexpr int kPolyClosed = 1;      // 닫힘 (그물면이면 M 방향 닫힘)
constexpr int kPolySmooth = 4;      // 스플라인 맞춤 (그물면이면 다듬은 면)
constexpr int kPolyMesh = 16;       // M × N 그물면
constexpr int kPolyClosedN = 32;    // 그물면의 N 방향 닫힘
constexpr int kPolyFace = 64;       // 다면체
// VERTEX 그룹 70 의 뜻
constexpr int kVertexFrame = 16;    // 스플라인 조정점 (그려지지 않는다)
constexpr int kVertexMesh = 64;     // 그물면·다면체의 좌표
constexpr int kVertexFace = 128;    // 다면체의 면 (64 가 함께 있으면 좌표)

// 두 점을 잇는 선을 더한다. 같은 자리의 선은 한 번만, 평면에서 점으로 보이는 선은 뺀다.
void addEdge(QList<QLineF> &lines, QSet<QString> &seen, const QPointF &a, const QPointF &b) {
    if (QLineF(a, b).length() < 1e-9)
        return;
    const QString p = QStringLiteral("%1,%2").arg(a.x(), 0, 'g', 12).arg(a.y(), 0, 'g', 12);
    const QString q = QStringLiteral("%1,%2").arg(b.x(), 0, 'g', 12).arg(b.y(), 0, 'g', 12);
    const QString key = (p < q) ? p + QLatin1Char('/') + q : q + QLatin1Char('/') + p;
    if (seen.contains(key))
        return;
    seen.insert(key);
    lines.append(QLineF(a, b));
}

} // namespace

bool DxfOldShapes::readCode(DxfEntityData &data, int code, const QString &value) {
    const bool vertex = (data.type == QLatin1String("VERTEX"));
    const bool polyline = (data.type == QLatin1String("POLYLINE"));
    const bool corners = (data.type == QLatin1String("SOLID") || data.type == QLatin1String("TRACE") ||
                          data.type == QLatin1String("3DFACE"));
    if (!vertex && !polyline && !corners)
        return false;

    if (code == 70) {
        data.oldFlags = value.toInt();
        return true;
    }
    if (code >= 71 && code <= 74) {
        data.oldIndex[code - 71] = value.toInt();
        return true;
    }
    if (code == 42 && vertex) {
        data.oldBulge = value.toDouble();
        return true;
    }
    if (code >= 10 && code <= 13) {
        data.oldCorner[code - 10].setX(value.toDouble());
        return true;
    }
    if (code >= 20 && code <= 23) {
        data.oldCorner[code - 20].setY(value.toDouble());
        return true;
    }
    return false;   // 레이어·색·핸들 등은 공통 코드가 읽는다
}

void DxfOldShapes::addVertex(DxfEntityData &polyline, const DxfEntityData &vertex) {
    const int flags = vertex.oldFlags;
    // 다면체의 면: 좌표가 아니라 꼭짓점 번호 네 개다
    if ((flags & kVertexFace) && !(flags & kVertexMesh)) {
        QList<int> face;
        for (int i = 0; i < 4; ++i)
            if (vertex.oldIndex[i] != 0)
                face.append(vertex.oldIndex[i]);
        polyline.oldFaces.append(face);
        return;
    }
    // 스플라인으로 다듬은 것이면 조정점은 화면에 그려지지 않는다
    if ((flags & kVertexFrame) && (polyline.oldFlags & kPolySmooth))
        return;
    polyline.polyVertices.push_back(MyVector(vertex.oldCorner[0]));
    polyline.polyBulges.push_back(vertex.oldBulge);
}

bool DxfOldShapes::isMesh(const DxfEntityData &polyline) {
    return (polyline.oldFlags & (kPolyMesh | kPolyFace)) != 0;
}

QList<QLineF> DxfOldShapes::meshEdges(const DxfEntityData &polyline) {
    QList<QLineF> lines;
    QSet<QString> seen;
    const std::vector<MyVector> &v = polyline.polyVertices;
    const int count = static_cast<int>(v.size());

    if (polyline.oldFlags & kPolyFace) {
        // 면마다 꼭짓점을 차례로 잇는다. 번호가 음수면 그 번호에서 시작하는 변은 안 보이는 변이다.
        for (int i = 0; i < polyline.oldFaces.size(); ++i) {
            const QList<int> &face = polyline.oldFaces.at(i);
            for (int k = 0; k < face.size(); ++k) {
                if (face.at(k) < 0)
                    continue;
                const int a = std::abs(face.at(k)) - 1;
                const int b = std::abs(face.at((k + 1) % face.size())) - 1;
                if (a < count && b < count)
                    addEdge(lines, seen, v[a].toPointF(), v[b].toPointF());
            }
        }
        return lines;
    }

    // M × N 그물면: 꼭짓점은 N 방향으로 먼저 적혀 있다. 다듬은 면은 그 개수가 73·74 에 있다.
    int m = polyline.oldIndex[0], n = polyline.oldIndex[1];
    if ((polyline.oldFlags & kPolySmooth) && polyline.oldIndex[2] > 0 && polyline.oldIndex[3] > 0) {
        m = polyline.oldIndex[2];
        n = polyline.oldIndex[3];
    }
    if (m < 1 || n < 1 || m > count || n > count || static_cast<qint64>(m) * n > count)
        return lines;
    const bool closedM = (polyline.oldFlags & kPolyClosed) != 0;
    const bool closedN = (polyline.oldFlags & kPolyClosedN) != 0;
    for (int i = 0; i < m; ++i) {
        for (int j = 0; j < n; ++j) {
            const QPointF p = v[i * n + j].toPointF();
            if (j + 1 < n || closedN)
                addEdge(lines, seen, p, v[i * n + (j + 1) % n].toPointF());
            if (i + 1 < m || closedM)
                addEdge(lines, seen, p, v[((i + 1) % m) * n + j].toPointF());
        }
    }
    return lines;
}

void DxfOldShapes::applyFlippedPlane(DxfEntityData &polyline) {
    if (polyline.extZ >= 0.0)
        return;
    // 뒤집힌 면의 좌표는 X 가 반대이고, 호가 불룩한 쪽도 반대가 된다
    for (size_t i = 0; i < polyline.polyVertices.size(); ++i)
        polyline.polyVertices[i].x = -polyline.polyVertices[i].x;
    for (size_t i = 0; i < polyline.polyBulges.size(); ++i)
        polyline.polyBulges[i] = -polyline.polyBulges[i];
}

QPainterPath DxfOldShapes::solidPath(const DxfEntityData &data) {
    // 점 순서는 1-2-4-3 이다 (3·4 가 엇갈림). 삼각형이면 3번과 4번이 같다.
    const double sx = (data.extZ < 0.0) ? -1.0 : 1.0;
    const int order[4] = {0, 1, 3, 2};
    QPolygonF polygon;
    for (int i = 0; i < 4; ++i) {
        const QPointF p(data.oldCorner[order[i]].x() * sx, data.oldCorner[order[i]].y());
        if (polygon.isEmpty() || QLineF(polygon.last(), p).length() > 1e-9)
            polygon << p;
    }
    QPainterPath path;
    if (polygon.size() < 3)
        return path;
    path.addPolygon(polygon);
    path.closeSubpath();
    return path;
}

QList<QLineF> DxfOldShapes::faceEdges(const DxfEntityData &data) {
    QList<QLineF> lines;
    QSet<QString> seen;
    for (int i = 0; i < 4; ++i) {
        // 70 의 1·2·4·8 = 첫째~넷째 변을 숨김
        if (data.oldFlags & (1 << i))
            continue;
        addEdge(lines, seen, data.oldCorner[i], data.oldCorner[(i + 1) % 4]);
    }
    return lines;
}
