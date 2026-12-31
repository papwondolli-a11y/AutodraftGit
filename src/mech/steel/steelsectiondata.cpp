#include "steelsectiondata.h"
#include "mechpartsjsonloader.h"

#include <QStringList>

namespace steel {
namespace {

QString num(double v) { return QString::number(v, 'g', 6); }

} // namespace

const QVector<Size> &kSizes()
{
    static const QVector<Size> table = loadSteelSectionsFromJson();
    return table;
}

QString designation(const Size &s)
{
    QString head;
    switch (s.kind) {
    case Kind::H:               head = QStringLiteral("H-"); break;
    case Kind::I:               head = QStringLiteral("I-"); break;
    case Kind::TaperChannel:
    case Kind::ParallelChannel: head = QStringLiteral("[-"); break;
    default:                    head = QStringLiteral("L-"); break;
    }
    QStringList v;
    v << num(s.H) << num(s.B) << num(s.t1);
    if (!s.isAngle() && s.kind != Kind::TaperChannel)
        v << num(s.t2);
    return head + v.join(QStringLiteral("×"));
}

QString sizeKey(const Size &s)
{
    return QStringLiteral("%1x%2x%3x%4").arg(num(s.H), num(s.B), num(s.t1), num(s.t2));
}

Size findSize(Kind kind, const QString &key)
{
    const QVector<Size> &t = kSizes();
    for (int i = 0; i < t.size(); ++i)
        if (t.at(i).kind == kind && sizeKey(t.at(i)) == key)
            return t.at(i);
    return Size();
}

} // namespace steel
