#include "mechpartsjsonloader.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QIODevice>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>

QString resolveMechPartsDataDir() {
    QString dir = QCoreApplication::applicationDirPath() + "/Data/mechparts";
    if (!QDir(dir).exists()) {
        QString alt = QDir::cleanPath(QCoreApplication::applicationDirPath() + "/../Data/mechparts");
        if (QDir(alt).exists()) {
            dir = alt;
        }
#ifdef APP_SOURCE_PATH
        else {
            QString devDir = QDir::cleanPath(APP_SOURCE_PATH) + QDir::separator()
                            + "Data" + QDir::separator() + "mechparts";
            if (QDir(devDir).exists())
                dir = devDir;
        }
#endif
    }
    return dir;
}

// <resolveMechPartsDataDir()>/<fileName>을 읽어 QJsonDocument로 반환한다.
// 파일이 없거나 열 수 없으면 isNull() 상태의 빈 문서를 반환한다.
static QJsonDocument readMechPartsJson(const QString &fileName) {
    QFile f(QDir(resolveMechPartsDataDir()).filePath(fileName));
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return QJsonDocument();
    return QJsonDocument::fromJson(f.readAll());
}

QVector<HexNutSize> loadHexNutSizesFromJson(const QString &fileName) {
    QVector<HexNutSize> out;
    QJsonDocument doc = readMechPartsJson(fileName);
    if (!doc.isArray()) return out;
    const QJsonArray arr = doc.array();
    for (const QJsonValue &v : arr) {
        if (!v.isObject()) continue;
        QJsonObject o = v.toObject();
        HexNutSize sz;
        sz.label    = o.value("label").toString();
        sz.d        = o.value("d").toDouble();
        sz.pitch    = o.value("pitch").toDouble();
        sz.s        = o.value("s").toDouble();
        sz.m        = o.value("m").toDouble();
        sz.chamferD = o.value("chamferD").toDouble();
        if (sz.label.isEmpty() || sz.d <= 0.0 || sz.s <= sz.d || sz.m <= 0.0) continue;
        out.append(sz);
    }
    return out;
}

QVector<WasherSize> loadWasherSizesFromJson(const QString &fileName) {
    QVector<WasherSize> out;
    QJsonDocument doc = readMechPartsJson(fileName);
    if (!doc.isArray()) return out;
    const QJsonArray arr = doc.array();
    for (const QJsonValue &v : arr) {
        if (!v.isObject()) continue;
        QJsonObject o = v.toObject();
        WasherSize sz;
        sz.label  = o.value("label").toString();
        sz.d      = o.value("d").toDouble();
        sz.holeD  = o.value("holeD").toDouble();
        sz.outerD = o.value("outerD").toDouble();
        sz.t      = o.value("t").toDouble();
        if (sz.label.isEmpty() || sz.holeD <= 0.0 || sz.outerD <= sz.holeD || sz.t <= 0.0) continue;
        out.append(sz);
    }
    return out;
}

QVector<KeySize> loadKeySizesFromJson(const QString &fileName, bool woodruff) {
    QVector<KeySize> out;
    QJsonDocument doc = readMechPartsJson(fileName);
    if (!doc.isArray()) return out;
    const QJsonArray arr = doc.array();
    for (const QJsonValue &v : arr) {
        if (!v.isObject()) continue;
        QJsonObject o = v.toObject();
        KeySize sz;
        sz.label    = o.value("label").toString();
        sz.b        = o.value("b").toDouble();
        sz.h        = o.value("h").toDouble();
        sz.d0       = o.value("d0").toDouble();
        sz.c        = o.value("c").toDouble();
        sz.shaftMin = o.value("shaftMin").toDouble();
        sz.shaftMax = o.value("shaftMax").toDouble();
        if (sz.label.isEmpty() || sz.b <= 0.0 || sz.h <= 0.0) continue;
        if (sz.c < 0.0 || 2.0 * sz.c >= qMin(sz.b, sz.h)) continue;
        if (woodruff && 2.0 * sz.h >= sz.d0) continue;
        out.append(sz);
    }
    return out;
}

QVector<HexBoltSize> loadHexBoltSizesFromJson(const QString &fileName) {
    QVector<HexBoltSize> out;
    QJsonDocument doc = readMechPartsJson(fileName);
    if (!doc.isArray()) return out;
    const QJsonArray arr = doc.array();
    for (const QJsonValue &v : arr) {
        if (!v.isObject()) continue;
        QJsonObject o = v.toObject();
        HexBoltSize sz;
        sz.label       = o.value("label").toString();
        sz.d           = o.value("d").toDouble();
        sz.pitch       = o.value("pitch").toDouble();
        sz.s           = o.value("s").toDouble();
        sz.k           = o.value("k").toDouble();
        sz.chamferD    = o.value("chamferD").toDouble();
        sz.filletConst = o.value("filletConst").toDouble();
        if (sz.label.isEmpty()) continue; // 필수 필드(label) 누락 시 건너뜀
        out.append(sz);
    }
    return out;
}

QVector<WrenchBoltSize> loadWrenchBoltSizesFromJson(const QString &fileName) {
    QVector<WrenchBoltSize> out;
    QJsonDocument doc = readMechPartsJson(fileName);
    if (!doc.isArray()) return out;
    const QJsonArray arr = doc.array();
    for (const QJsonValue &v : arr) {
        if (!v.isObject()) continue;
        QJsonObject o = v.toObject();
        WrenchBoltSize sz;
        sz.label       = o.value("label").toString();
        sz.d           = o.value("d").toDouble();
        sz.pitch       = o.value("pitch").toDouble();
        sz.headD       = o.value("headD").toDouble();
        sz.headH       = o.value("headH").toDouble();
        sz.chamferE    = o.value("chamferE").toDouble();
        sz.socketWidth = o.value("socketWidth").toDouble();
        sz.socketDepth = o.value("socketDepth").toDouble();
        sz.filletR     = o.value("filletR").toDouble();
        if (sz.label.isEmpty()) continue;
        out.append(sz);
    }
    return out;
}

QVector<HHBoltSize> loadHHBoltSizesFromJson(const QString &fileName) {
    QVector<HHBoltSize> out;
    QJsonDocument doc = readMechPartsJson(fileName);
    if (!doc.isArray()) return out;
    const QJsonArray arr = doc.array();
    for (const QJsonValue &v : arr) {
        if (!v.isObject()) continue;
        QJsonObject o = v.toObject();
        HHBoltSize sz;
        sz.label        = o.value("label").toString();
        sz.d            = o.value("d").toDouble();
        sz.pitch        = o.value("pitch").toDouble();
        sz.tipChamferK  = o.value("tipChamferK").toDouble();
        sz.headD        = o.value("headD").toDouble();
        sz.headH        = o.value("headH").toDouble();
        sz.socketDepth  = o.value("socketDepth").toDouble();
        sz.cornerH      = o.value("cornerH").toDouble();
        sz.socketWidth  = o.value("socketWidth").toDouble();
        if (sz.label.isEmpty()) continue;
        out.append(sz);
    }
    return out;
}

QVector<HBBoltSize> loadHBBoltSizesFromJson(const QString &fileName) {
    QVector<HBBoltSize> out;
    QJsonDocument doc = readMechPartsJson(fileName);
    if (!doc.isArray()) return out;
    const QJsonArray arr = doc.array();
    for (const QJsonValue &v : arr) {
        if (!v.isObject()) continue;
        QJsonObject o = v.toObject();
        HBBoltSize sz;
        sz.label       = o.value("label").toString();
        sz.d           = o.value("d").toDouble();
        sz.pitch       = o.value("pitch").toDouble();
        sz.tipChamferK = o.value("tipChamferK").toDouble();
        sz.headD       = o.value("headD").toDouble();
        sz.headH       = o.value("headH").toDouble();
        sz.socketDepth = o.value("socketDepth").toDouble();
        sz.socketWidth = o.value("socketWidth").toDouble();
        sz.neckLen     = o.value("neckLen").toDouble();
        if (sz.label.isEmpty()) continue;
        out.append(sz);
    }
    return out;
}

QVector<int> loadBoltLengthsFromJson(const QString &fileName) {
    QVector<int> out;
    QJsonDocument doc = readMechPartsJson(fileName);
    if (!doc.isArray()) return out;
    const QJsonArray arr = doc.array();
    for (const QJsonValue &v : arr) {
        if (v.isDouble()) out.append(v.toInt());
    }
    return out;
}

QList<DeepGrooveBearingSpec> loadDeepGrooveBearingsFromJson(const QString &fileName) {
    QList<DeepGrooveBearingSpec> out;
    QJsonDocument doc = readMechPartsJson(fileName);
    if (!doc.isArray()) return out;
    const QJsonArray arr = doc.array();
    for (const QJsonValue &v : arr) {
        if (!v.isObject()) continue;
        QJsonObject o = v.toObject();
        DeepGrooveBearingSpec s;
        s.name = o.value("name").toString();
        s.d = o.value("d").toDouble();
        s.D = o.value("D").toDouble();
        s.B = o.value("B").toDouble();
        s.r = o.value("r").toDouble();
        if (s.name.isEmpty() || s.d <= 0.0 || s.D <= s.d || s.B <= 0.0) continue;
        out.append(s);
    }
    return out;
}

QList<AngularContactBearingSpec> loadAngularContactBearingsFromJson(const QString &fileName) {
    QList<AngularContactBearingSpec> out;
    QJsonDocument doc = readMechPartsJson(fileName);
    if (!doc.isArray()) return out;
    const QJsonArray arr = doc.array();
    for (const QJsonValue &v : arr) {
        if (!v.isObject()) continue;
        QJsonObject o = v.toObject();
        AngularContactBearingSpec s;
        s.name = o.value("name").toString();
        s.d = o.value("d").toDouble();
        s.D = o.value("D").toDouble();
        s.B = o.value("B").toDouble();
        s.r = o.value("r").toDouble();
        s.r1 = o.value("r1").toDouble();
        if (s.name.isEmpty() || s.d <= 0.0 || s.D <= s.d || s.B <= 0.0) continue;
        out.append(s);
    }
    return out;
}

QList<SelfAligningBearingSpec> loadSelfAligningBearingsFromJson(const QString &fileName) {
    QList<SelfAligningBearingSpec> out;
    QJsonDocument doc = readMechPartsJson(fileName);
    if (!doc.isArray()) return out;
    const QJsonArray arr = doc.array();
    for (const QJsonValue &v : arr) {
        if (!v.isObject()) continue;
        QJsonObject o = v.toObject();
        SelfAligningBearingSpec s;
        s.name = o.value("name").toString();
        s.d = o.value("d").toDouble();
        s.D = o.value("D").toDouble();
        s.B = o.value("B").toDouble();
        s.r = o.value("r").toDouble();
        if (s.name.isEmpty() || s.d <= 0.0 || s.D <= s.d || s.B <= 0.0) continue;
        out.append(s);
    }
    return out;
}

QList<CylindricalRollerBearingSpec> loadCylindricalRollerBearingsFromJson(const QString &fileName) {
    QList<CylindricalRollerBearingSpec> out;
    QJsonDocument doc = readMechPartsJson(fileName);
    if (!doc.isArray()) return out;
    const QJsonArray arr = doc.array();
    for (const QJsonValue &v : arr) {
        if (!v.isObject()) continue;
        QJsonObject o = v.toObject();
        CylindricalRollerBearingSpec s;
        s.name = o.value("name").toString();
        s.d = o.value("d").toDouble();
        s.D = o.value("D").toDouble();
        s.B = o.value("B").toDouble();
        s.r = o.value("r").toDouble();
        s.r1 = o.value("r1").toDouble();
        if (s.name.isEmpty() || s.d <= 0.0 || s.D <= s.d || s.B <= 0.0) continue;
        out.append(s);
    }
    return out;
}

QList<SphericalRollerBearingSpec> loadSphericalRollerBearingsFromJson(const QString &fileName) {
    QList<SphericalRollerBearingSpec> out;
    QJsonDocument doc = readMechPartsJson(fileName);
    if (!doc.isArray()) return out;
    const QJsonArray arr = doc.array();
    for (const QJsonValue &v : arr) {
        if (!v.isObject()) continue;
        QJsonObject o = v.toObject();
        SphericalRollerBearingSpec s;
        s.name = o.value("name").toString();
        s.d = o.value("d").toDouble();
        s.D = o.value("D").toDouble();
        s.B = o.value("B").toDouble();
        s.r = o.value("r").toDouble();
        if (s.name.isEmpty() || s.d <= 0.0 || s.D <= s.d || s.B <= 0.0) continue;
        out.append(s);
    }
    return out;
}

QList<TaperedRollerBearingSpec> loadTaperedRollerBearingsFromJson(const QString &fileName) {
    QList<TaperedRollerBearingSpec> out;
    QJsonDocument doc = readMechPartsJson(fileName);
    if (!doc.isArray()) return out;
    const QJsonArray arr = doc.array();
    for (const QJsonValue &v : arr) {
        if (!v.isObject()) continue;
        QJsonObject o = v.toObject();
        TaperedRollerBearingSpec s;
        s.name = o.value("name").toString();
        s.d = o.value("d").toDouble();
        s.D = o.value("D").toDouble();
        s.B = o.value("B").toDouble();
        s.T = o.value("T").toDouble();
        s.C = o.value("C").toDouble();
        s.r = o.value("r").toDouble();
        s.R = o.value("R").toDouble();
        if (s.name.isEmpty() || s.d <= 0.0 || s.D <= s.d || s.B <= 0.0 || s.T <= 0.0 || s.C <= 0.0) continue;
        out.append(s);
    }
    return out;
}

QList<ThrustBearingSpec> loadThrustBearingsFromJson(const QString &fileName) {
    QList<ThrustBearingSpec> out;
    QJsonDocument doc = readMechPartsJson(fileName);
    if (!doc.isArray()) return out;
    const QJsonArray arr = doc.array();
    for (const QJsonValue &v : arr) {
        if (!v.isObject()) continue;
        QJsonObject o = v.toObject();
        ThrustBearingSpec s;
        s.name = o.value("name").toString();
        s.d = o.value("d").toDouble();
        s.de = o.value("de").toDouble();
        s.D = o.value("D").toDouble();
        s.H = o.value("H").toDouble();
        s.c = o.value("c").toDouble();
        if (s.name.isEmpty() || s.d <= 0.0 || s.D <= s.d || s.de <= 0.0 || s.H <= 0.0) continue;
        out.append(s);
    }
    return out;
}

QList<ThrustBearingSpec> loadDoubleThrustBearingsFromJson(const QString &fileName) {
    QList<ThrustBearingSpec> out;
    QJsonDocument doc = readMechPartsJson(fileName);
    if (!doc.isArray()) return out;
    const QJsonArray arr = doc.array();
    for (const QJsonValue &v : arr) {
        if (!v.isObject()) continue;
        QJsonObject o = v.toObject();
        ThrustBearingSpec s;
        s.name = o.value("name").toString();
        s.d = o.value("d").toDouble();
        s.di = o.value("di").toDouble();
        s.D = o.value("D").toDouble();
        s.H = o.value("H").toDouble();
        s.a = o.value("a").toDouble();
        s.c = o.value("c").toDouble();
        s.c1 = o.value("c1").toDouble();
        s.de = s.d;      // 복식은 바깥 두 와셔 안지름이 같다
        s.dbl = true;
        if (s.name.isEmpty() || s.d <= 0.0 || s.D <= s.d || s.di <= 0.0 || s.H <= 0.0 || s.a <= 0.0) continue;
        out.append(s);
    }
    return out;
}
