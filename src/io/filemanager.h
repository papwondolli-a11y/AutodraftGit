#ifndef FILEMANAGER_H
#define FILEMANAGER_H

#include <QGraphicsItem>
#include <QImage>
#include <QList>
#include <QObject>
#include <QSqlDatabase>
#include <QString>

class MyGraphicsScene;
class IAppContext;
class CadItem; // [수정] 클래스 밖으로 이동
class QProgressDialog;

class FileManager : public QObject {
  Q_OBJECT
public:
  explicit FileManager(IAppContext *ctx, QObject *parent = nullptr);
  ~FileManager();

  // 도면 저장 (파일 경로, 씬)
  bool saveDrawing(const QString &filePath, MyGraphicsScene *scene);

  // 도면 불러오기 (파일 경로, 씬)
  //   asTemplate=true : 템플릿(acad.dwt 개념)으로 여는 경우. 최근 파일 목록에
  //   추가하지 않고, 저장돼 있던 테마를 사용자 화면에 강제 적용하지 않는다.
  //   progress: 넘겨주면 엔티티 로딩 루프 중 주기적으로 갱신한다(응답 없음
  //   방지 — 큰 도면에서 DXF/DWG 가져오기와 동일한 방식).
  bool loadDrawing(const QString &filePath, MyGraphicsScene *scene,
                   bool asTemplate = false, QProgressDialog *progress = nullptr);

  // [신규] 선택된 아이템들만 내보내기 (WBLOCK)
  bool exportSelectedItems(const QString &filePath,
                           const QList<QGraphicsItem *> &items,
                           QPointF basePoint);

  // 최근 파일 리스트 관리
  void addRecentFile(const QString &filePath);
  void removeRecentFile(const QString &filePath);
  void clearRecentFiles();
  QStringList getRecentFiles() const;

  // [신규] 썸네일 불러오기
  QImage loadThumbnail(const QString &filePath);

  // [신규] 블록 불러오기 (객체 리스트 반환)
  QList<CadItem *> importBlock(const QString &filePath,
                               QString *originalLayerName = nullptr);

  // 미리보기 이미지 생성 (Scene -> PNG BLOB). 저장 시 내부적으로 쓰이지만,
  // 일괄 출력 다이얼로그 등에서 즉석 미리보기를 만들 때도 재사용한다.
  QByteArray capturePreview(MyGraphicsScene *scene);

  // 마지막 loadDrawing() 이 중간에 깨진 파일이라 읽을 수 있는 데까지만 열었는지
  bool lastLoadPartial() const { return m_lastLoadPartial; }

  // 두 객체가 같은 자리·같은 모양인지 (OVERKILL 중복 판정용, 저장되는 도형 데이터로 비교)
  bool isSameGeometry(CadItem *a, CadItem *b);

signals:
  void libraryChanged();

private:
  // 도면을 dbPath 파일에 쓴다 (커밋까지 성공해야 true)
  bool writeDrawing(const QString &dbPath, MyGraphicsScene *scene);
  // AutoDraft 도면 파일인지 확인
  static bool isDrawingFile(const QString &filePath);

  // 데이터베이스 초기화 및 스케마 생성
  bool initDatabase(const QString &dbPath);

  // [신규] 객체 직렬화/역직렬화 헬퍼
  void serializeCadItem(CadItem *item, QDataStream &out, QJsonObject &propObj,
                        QPointF offset = QPointF(0, 0));
  CadItem *deserializeCadItem(const QString &type, const QJsonObject &propObj,
                              QDataStream &in, const QPen &layerPen);

  IAppContext *m_ctx;
  bool m_lastLoadPartial = false;  // lastLoadPartial() 참고
  int m_loadStyleTolPrecision = -1; // 여는 중인 파일의 치수 스타일 공차 자릿수 (-1: 모름)
  int m_loadStylePrecision = -1;   // 여는 중인 파일의 치수 스타일 자릿수 (-1: 모름)
};

#endif // FILEMANAGER_H
