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

// [최소, 최대] 배열 읽기 (모서리 R 범위)
static void readRange(const QJsonObject &o, const QString &key, double &lo, double &hi) {
    const QJsonArray a = o.value(key).toArray();
    lo = a.at(0).toDouble();
    hi = a.at(1).toDouble(lo);
}

QVector<VPulleyGroove> loadVPulleyGroovesFromJson(const QString &fileName) {
    QVector<VPulleyGroove> out;
    QJsonDocument doc = readMechPartsJson(fileName);
    if (!doc.isArray()) return out;
    const QJsonArray arr = doc.array();
    for (const QJsonValue &v : arr) {
        if (!v.isObject()) continue;
        const QJsonObject o = v.toObject();
        VPulleyGroove g;
        g.type  = o.value("type").toString();
        g.l0    = o.value("l0").toDouble();
        g.k     = o.value("k").toDouble();
        g.k0    = o.value("k0").toDouble();
        g.e     = o.value("e").toDouble();
        g.f     = o.value("f").toDouble();
        g.rim   = o.value("rim").toDouble();
        g.minDp = o.value("minDp").toDouble();
        readRange(o, QStringLiteral("r1"), g.r1Min, g.r1Max);
        readRange(o, QStringLiteral("r2"), g.r2Min, g.r2Max);
        readRange(o, QStringLiteral("r3"), g.r3Min, g.r3Max);
        bool anglesOk = true;
        const QJsonArray angles = o.value("angles").toArray();
        for (const QJsonValue &av : angles) {
            VPulleyAngleRange a;
            a.maxDp = av.toObject().value("maxDp").toDouble();
            a.deg   = av.toObject().value("deg").toDouble();
            if (a.deg <= 0.0 || a.deg >= 90.0) anglesOk = false;
            g.angles.append(a);
        }
        if (g.type.isEmpty() || g.l0 <= 0.0 || g.k <= 0.0 || g.k0 <= 0.0 || g.e < 0.0 || g.f <= 0.0 ||
            g.rim <= 0.0 || g.angles.isEmpty() || !anglesOk) continue;
        out.append(g);
    }
    return out;
}

QVector<VPulleyBody> loadVPulleyBodiesFromJson(const QString &fileName) {
    QVector<VPulleyBody> out;
    QJsonDocument doc = readMechPartsJson(fileName);
    if (!doc.isArray()) return out;
    const QJsonArray arr = doc.array();
    for (const QJsonValue &v : arr) {
        const QJsonObject o = v.toObject();
        VPulleyBody b;
        b.type      = o.value("type").toString();
        b.grooves   = o.value("grooves").toInt();
        b.hubDia    = o.value("hubDia").toDouble();
        b.hubLen    = o.value("hubLen").toDouble();
        b.rimHeight = o.value("rimHeight").toDouble();
        readRange(o, QStringLiteral("shaft"), b.shaftMin, b.shaftMax);
        const QJsonArray dps = o.value("dp").toArray();
        for (const QJsonValue &d : dps)
            b.dps.append(d.toDouble());
        const QJsonArray forms = o.value("forms").toArray();   // 허용하는 보스 위치 형 (기본으로 쓸 형이 먼저)
        for (const QJsonValue &f : forms)
            b.forms.append(f.toString());
        if (b.type.isEmpty() || b.grooves <= 0 || b.dps.isEmpty() || b.hubDia <= 0.0 || b.hubLen <= 0.0 ||
            b.rimHeight <= 0.0) continue;
        out.append(b);
    }
    return out;
}

QVector<RetainingRingSize> loadRetainingRingsFromJson(const QString &fileName) {
    QVector<RetainingRingSize> out;
    QJsonDocument doc = readMechPartsJson(fileName);
    if (!doc.isArray()) return out;
    const QJsonArray arr = doc.array();
    for (const QJsonValue &v : arr) {
        const QJsonObject o = v.toObject();
        const QString kind = o.value("kind").toString();
        RetainingRingSize r;
        r.shaft  = (kind == QLatin1String("shaft"));
        r.d      = o.value("d").toDouble();
        r.column = o.value("col").toInt(1);
        r.d3     = o.value("d3").toDouble();
        r.d3Tol  = o.value("d3tol").toDouble();
        r.t      = o.value("t").toDouble();
        r.tTol   = o.value("tTol").toDouble();
        r.b      = o.value("b").toDouble();
        r.a      = o.value("a").toDouble();
        r.d0     = o.value("d0").toDouble();
        r.d5     = o.value("d5").toDouble();
        r.d2     = o.value("d2").toDouble();
        r.d2Tol  = o.value("d2tol").toDouble();
        r.m      = o.value("m").toDouble();
        r.mTol   = o.value("mTol").toDouble();
        r.n      = o.value("n").toDouble();
        r.note   = o.value("note").toString();
        // 축용은 자유 상태 d3 < 홈 d2 < 축 d, 구멍용은 그 반대여야 끼울 수 있다
        const bool order = r.shaft ? (r.d3 < r.d2 && r.d2 < r.d) : (r.d3 > r.d2 && r.d2 > r.d);
        if ((!r.shaft && kind != QLatin1String("bore")) || r.d <= 0.0 || r.d3 <= 0.0 || !order || r.t <= 0.0 ||
            r.m < r.t || r.b <= 0.0 || r.a <= r.d0 || r.d0 <= 0.0 || r.n <= 0.0) continue;
        out.append(r);
    }
    return out;
}

QVector<steel::Size> loadSteelSectionsFromJson(const QString &fileName) {
    QVector<steel::Size> out;
    QJsonDocument doc = readMechPartsJson(fileName);
    if (!doc.isArray()) return out;
    // JSON 의 종류 이름 (steel::Kind 순서)
    static const char *const kKinds[] = {"H", "I", "C", "PC", "L", "LU"};
    const QJsonArray arr = doc.array();
    for (const QJsonValue &v : arr) {
        const QJsonObject o = v.toObject();
        const QString kind = o.value("kind").toString();
        int k = -1;
        for (int i = 0; i < 6; ++i)
            if (kind == QLatin1String(kKinds[i])) k = i;
        if (k < 0) continue;
        steel::Size s;
        s.kind = steel::Kind(k);
        s.H  = o.value("H").toDouble();
        s.B  = o.value("B").toDouble();
        s.t1 = o.value("t1").toDouble();
        s.t2 = o.value("t2").toDouble();
        s.r1 = o.value("r1").toDouble();
        s.r2 = o.value("r2").toDouble();
        s.area = o.value("area").toDouble();
        s.mass = o.value("mass").toDouble();
        s.cx = o.value("cx").toDouble();
        s.cy = o.value("cy").toDouble();
        s.ix = o.value("ix").toDouble();
        s.iy = o.value("iy").toDouble();
        s.zx = o.value("zx").toDouble();
        s.zy = o.value("zy").toDouble();
        s.special = o.value("special").toBool(false);
        s.note = o.value("note").toString();
        if (s.t1 <= 0.0 || s.t2 <= 0.0 || s.B <= s.t1 || s.H <= 2.0 * s.t2 || s.r1 < 0.0 || s.r2 < 0.0 ||
            s.area <= 0.0 || s.mass <= 0.0) continue;
        out.append(s);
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

namespace {
// 값 하나(key) 또는 범위(keyMin ~ keyMax)의 가운데. 없으면 0
double midValue(const QJsonObject &o, const QString &key) {
    if (o.contains(key)) return o.value(key).toDouble();
    return (o.value(key + QStringLiteral("Min")).toDouble() + o.value(key + QStringLiteral("Max")).toDouble()) / 2.0;
}
}

QVector<PinSize> loadPinSizesFromJson(const QString &fileName) {
    QVector<PinSize> out;
    QJsonDocument doc = readMechPartsJson(fileName);
    if (!doc.isArray()) return out;
    const QJsonArray arr = doc.array();
    for (const QJsonValue &v : arr) {
        if (!v.isObject()) continue;
        QJsonObject o = v.toObject();
        PinSize sz;
        sz.label = o.value("label").toString();
        sz.d     = o.value("d").toDouble();
        sz.c     = o.value("c").toDouble();
        sz.a     = o.value("a").toDouble();
        if (o.contains("aMin")) sz.a = (o.value("aMin").toDouble() + o.value("aMax").toDouble()) / 2.0;
        sz.s     = o.value("s").toDouble();
        sz.d1Min = o.value("d1Min").toDouble();
        sz.d1Max = o.value("d1Max").toDouble();
        sz.b     = o.value("b").toDouble();
        sz.eyeMin = o.value("eyeMin").toDouble();
        sz.eyeMax = o.value("eyeMax").toDouble();
        sz.major = o.value("M").toDouble();
        if (sz.major > 0.0) {
            sz.pitch     = o.value("P").toDouble();
            sz.threadLen = o.contains("t1") ? o.value("t1").toDouble() : midValue(o, QStringLiteral("b"));
            sz.holeLen   = o.value("t2").toDouble();
            sz.pilotD    = midValue(o, QStringLiteral("d3"));
            sz.pilotLen  = o.contains("t3") ? o.value("t3").toDouble() : midValue(o, QStringLiteral("z"));
            sz.neck      = o.value("neck").toDouble();
        }
        sz.r1Min = o.value("r1Min").toDouble();
        sz.r1Max = o.value("r1Max").toDouble();
        sz.lMin  = o.value("lMin").toDouble();
        sz.lMax  = o.value("lMax").toDouble();
        if (sz.label.isEmpty() || sz.d <= 0.0 || sz.c < 0.0) continue;
        if (sz.r1Min < 0.0 || sz.r1Max < sz.r1Min || sz.lMin <= 0.0 || sz.lMax < sz.lMin) continue;
        // 모따기와 둥글기는 반지름보다 작아야 하고, 가장 짧은 핀에서도 양 끝이 겹치지 않아야 한다
        if (2.0 * sz.chamferDrop() >= sz.d || 2.0 * sz.r1() >= sz.d || 2.0 * sz.c >= sz.lMin) continue;
        if (sz.a < 0.0) continue;
        if (sz.b > 0.0) {
            // 분할 핀: 다리는 구멍보다 가늘고, 고리는 다리보다 넓고, 고리 길이는 고리 폭보다 길어야 한다
            if (sz.a <= 0.0 || sz.d1Min <= 0.0 || sz.d1Max < sz.d1Min || sz.d1Max >= sz.d) continue;
            if (sz.eyeMin <= sz.d1Max || sz.eyeMax < sz.eyeMin || sz.b < sz.eyeMax) continue;
        } else if (2.0 * sz.a >= sz.d || 2.0 * sz.a >= sz.lMin) {
            continue;
        }
        // 나사붙이 테이퍼 핀: 나사가 가장 짧은 핀 안에 들고, 넓힌 입구·가는 끝이 나사와 맞아야 한다
        if (sz.major > 0.0) {
            if (sz.pitch <= 0.0 || sz.pitch >= 0.5 * sz.major || sz.pilotD <= 0.0 || sz.pilotLen <= 0.0) continue;
            if (sz.threadLen <= sz.pilotLen || sz.major > sz.d) continue;
            if (sz.holeLen > 0.0 && (sz.pilotD < sz.major || sz.pilotD >= sz.d || sz.holeLen < sz.threadLen
                                     || sz.holeLen + sz.a >= sz.lMin)) continue;
            if (sz.holeLen <= 0.0 && (sz.pilotD >= sz.major || sz.neck <= 0.0
                                      || sz.threadLen + sz.neck >= sz.lMin)) continue;
        }
        // 스프링 핀: 두께가 구멍보다 얇고, 끼우기 전 바깥지름이 구멍보다 커야 한다
        if (sz.s > 0.0 && (2.0 * sz.s >= sz.d || sz.d1Min <= sz.d || sz.d1Max < sz.d1Min)) continue;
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
