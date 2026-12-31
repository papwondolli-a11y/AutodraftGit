#ifndef DIMTEXTEDITTOOL_H
#define DIMTEXTEDITTOOL_H

#include "abstracttool.h"

class BaseDimensionItem;
struct DimTextEditData;

class DimTextEditTool : public AbstractTool {
    Q_OBJECT
public:
    explicit DimTextEditTool(QObject *parent = nullptr);

    void activate(MyGraphicsScene *scene) override;
    void deactivate() override;

    void mousePress(QPointF pos, Qt::MouseButton button) override;
    void mouseMove(QPointF pos) override;
    void mouseRelease(QPointF pos, Qt::MouseButton button) override;

    bool processCommand(const QString &command) override;

    // 대화상자에서 바뀐 항목만 치수에 적용하고 실행 취소에 남긴다. 바뀐 것이 없으면 false.
    bool applyEdit(BaseDimensionItem *dim, const DimTextEditData &before, const DimTextEditData &after);

protected:
    void onFinish() override;
    void onCancel() override;
};

#endif // DIMTEXTEDITTOOL_H