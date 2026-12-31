#include "vpulleygroovedata.h"
#include "mechpartsjsonloader.h"

namespace {

// 기본 표 한 줄을 만드는 도우미 (각도 구간은 따로 붙인다)
VPulleyGroove row(const char *type, double l0, double k, double k0, double e, double f, double r2Min, double r2Max,
                  double r3Min, double r3Max, double rim, double minDp)
{
    VPulleyGroove g;
    g.type = QString::fromLatin1(type);
    g.l0 = l0;
    g.k = k;
    g.k0 = k0;
    g.e = e;
    g.f = f;
    g.r1Min = 0.2;        // r1 은 모든 형이 0.2 ~ 0.5
    g.r1Max = 0.5;
    g.r2Min = r2Min;
    g.r2Max = r2Max;
    g.r3Min = r3Min;
    g.r3Max = r3Max;
    g.rim = rim;
    g.minDp = minDp;
    return g;
}

void addAngle(VPulleyGroove &g, double maxDp, double deg)
{
    VPulleyAngleRange a;
    a.maxDp = maxDp;
    a.deg = deg;
    g.angles.append(a);
}

// JSON 이 없거나 손상됐을 때 쓰는 표 (vgroove.json 과 같은 값)
QVector<VPulleyGroove> defaultGrooves()
{
    QVector<VPulleyGroove> t;
    VPulleyGroove m = row("M", 8.0, 2.7, 6.3, 0.0, 9.5, 0.5, 1.0, 1.0, 2.0, 5.0, 50.0);
    addAngle(m, 71.0, 34.0);
    addAngle(m, 90.0, 36.0);
    addAngle(m, 0.0, 38.0);
    VPulleyGroove a = row("A", 9.2, 4.5, 8.0, 15.0, 10.0, 0.5, 1.0, 1.0, 2.0, 6.0, 71.0);
    addAngle(a, 100.0, 34.0);
    addAngle(a, 125.0, 36.0);
    addAngle(a, 0.0, 38.0);
    VPulleyGroove b = row("B", 12.5, 5.5, 9.5, 19.0, 12.5, 0.5, 1.0, 1.0, 2.0, 7.5, 125.0);
    addAngle(b, 169.0, 34.0);
    addAngle(b, 200.0, 36.0);
    addAngle(b, 0.0, 38.0);
    VPulleyGroove c = row("C", 16.9, 7.0, 12.0, 25.5, 17.0, 1.0, 1.6, 2.0, 3.0, 9.0, 200.0);
    addAngle(c, 250.0, 34.0);
    addAngle(c, 315.0, 36.0);
    addAngle(c, 0.0, 38.0);
    VPulleyGroove d = row("D", 24.6, 9.5, 15.5, 37.0, 24.0, 1.6, 2.0, 3.0, 4.0, 12.0, 355.0);
    addAngle(d, 450.0, 36.0);
    addAngle(d, 0.0, 38.0);
    VPulleyGroove e = row("E", 28.7, 12.7, 19.3, 44.5, 29.0, 1.6, 2.0, 4.0, 5.0, 15.0, 500.0);
    addAngle(e, 630.0, 36.0);
    addAngle(e, 0.0, 38.0);
    t << m << a << b << c << d << e;
    return t;
}

QVector<VPulleyGroove> computeGrooves()
{
    const QVector<VPulleyGroove> loaded = loadVPulleyGroovesFromJson();
    return loaded.isEmpty() ? defaultGrooves() : loaded;
}

} // namespace

double VPulleyGroove::angleFor(double dp) const
{
    for (int i = 0; i < angles.size(); ++i)
        if (angles.at(i).maxDp <= 0.0 || dp <= angles.at(i).maxDp + 1e-9)
            return angles.at(i).deg;
    return angles.isEmpty() ? 38.0 : angles.last().deg;
}

const QVector<VPulleyGroove> &kVPulleyGrooves()
{
    static const QVector<VPulleyGroove> cache = computeGrooves();
    return cache;
}

int vPulleyGrooveIndex(const QString &type)
{
    const QVector<VPulleyGroove> &t = kVPulleyGrooves();
    for (int i = 0; i < t.size(); ++i)
        if (t.at(i).type == type)
            return i;
    return -1;
}

const VPulleyBody *vPulleyKsBody(const QString &type, int grooves, double dp)
{
    static const QVector<VPulleyBody> table = loadVPulleyBodiesFromJson();
    for (int i = 0; i < table.size(); ++i) {
        const VPulleyBody &b = table.at(i);
        if (b.type != type || b.grooves != grooves)
            continue;
        for (int k = 0; k < b.dps.size(); ++k)
            if (qAbs(b.dps.at(k) - dp) < 1e-6)
                return &b;
    }
    return nullptr;
}
