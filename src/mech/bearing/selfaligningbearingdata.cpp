#include "selfaligningbearingdata.h"
#include "deepgroovebearingdata.h"
#include "mechpartsjsonloader.h"

namespace {
struct Row {
    const char *name;
    double d, D, B, r;
};

// 하드코딩 기본값(fallback): Data/mechparts/bearing/selfaligningbearing.json 이 없거나 손상됐을 때만 쓰인다.
// 규격 추가/수정은 JSON 파일에서 한다.
// 호칭 / d / D / B / r(min)  — r 의 출처는 헤더 주석 참고
const Row kRows[] = {
    // ── 12 계열 ──
    {"1200", 10, 30, 9, 0.6},
    {"1201", 12, 32, 10, 0.6},
    {"1202", 15, 35, 11, 0.6},
    {"1203", 17, 40, 12, 0.6},
    {"1204", 20, 47, 14, 1},
    {"1205", 25, 52, 15, 1},
    {"1206", 30, 62, 16, 1},
    {"1207", 35, 72, 17, 1.1},
    {"1208", 40, 80, 18, 1.1},
    {"1209", 45, 85, 19, 1.1},
    {"1210", 50, 90, 20, 1.1},
    {"1211", 55, 100, 21, 1.5},
    {"1212", 60, 110, 22, 1.5},
    {"1213", 65, 120, 23, 1.5},
    {"1214", 70, 125, 24, 1.5},
    {"1215", 75, 130, 25, 1.5},
    {"1216", 80, 140, 26, 2},
    {"1217", 85, 150, 28, 2},
    {"1218", 90, 160, 30, 2},
    {"1219", 95, 170, 32, 2.1},
    {"1220", 100, 180, 34, 2.1},
    {"1221", 105, 190, 36, 2.1},
    {"1222", 110, 200, 38, 2.1},

    // ── 22 계열 ──
    {"2200", 10, 30, 14, 0.6},
    {"2201", 12, 32, 14, 0.6},
    {"2202", 15, 35, 14, 0.6},
    {"2203", 17, 40, 16, 0.6},
    {"2204", 20, 47, 18, 1},
    {"2205", 25, 52, 18, 1},
    {"2206", 30, 62, 20, 1},
    {"2207", 35, 72, 23, 1.1},
    {"2208", 40, 80, 23, 1.1},
    {"2209", 45, 85, 23, 1.1},
    {"2210", 50, 90, 23, 1.1},
    {"2211", 55, 100, 25, 1.5},
    {"2212", 60, 110, 28, 1.5},
    {"2213", 65, 120, 31, 1.5},
    {"2214", 70, 125, 31, 1.5},
    {"2215", 75, 130, 31, 1.5},
    {"2216", 80, 140, 33, 2},
    {"2217", 85, 150, 36, 2},
    {"2218", 90, 160, 40, 2},
    {"2219", 95, 170, 43, 2.1},
    {"2220", 100, 180, 46, 2.1},
    {"2221", 105, 190, 50, 2.1},
    {"2222", 110, 200, 53, 2.1},

    // ── 13 계열 ──
    {"1300", 10, 35, 11, 0.6},
    {"1301", 12, 37, 12, 1},
    {"1302", 15, 42, 13, 1},
    {"1303", 17, 47, 14, 1},
    {"1304", 20, 52, 15, 1.1},
    {"1305", 25, 62, 17, 1.1},
    {"1306", 30, 72, 19, 1.1},
    {"1307", 35, 80, 21, 1.5},
    {"1308", 40, 90, 23, 1.5},
    {"1309", 45, 100, 25, 1.5},
    {"1310", 50, 110, 27, 2},
    {"1311", 55, 120, 29, 2},
    {"1312", 60, 130, 31, 2.1},
    {"1313", 65, 140, 33, 2.1},
    {"1314", 70, 150, 35, 2.1},
    {"1315", 75, 160, 37, 2.1},
    {"1316", 80, 170, 39, 2.1},
    {"1317", 85, 180, 41, 3},
    {"1318", 90, 190, 43, 3},
    {"1319", 95, 200, 45, 3},
    {"1320", 100, 215, 47, 3},
    {"1321", 105, 225, 49, 3},
    {"1322", 110, 240, 50, 3},

    // ── 23 계열 ──
    {"2300", 10, 35, 17, 0.6},
    {"2301", 12, 37, 17, 1},
    {"2302", 15, 42, 17, 1},
    {"2303", 17, 47, 19, 1},
    {"2304", 20, 52, 21, 1.1},
    {"2305", 25, 62, 24, 1.1},
    {"2306", 30, 72, 27, 1.1},
    {"2307", 35, 80, 31, 1.5},
    {"2308", 40, 90, 33, 1.5},
    {"2309", 45, 100, 36, 1.5},
    {"2310", 50, 110, 40, 2},
    {"2311", 55, 120, 43, 2},
    {"2312", 60, 130, 46, 2.1},
    {"2313", 65, 140, 48, 2.1},
    {"2314", 70, 150, 51, 2.1},
    {"2315", 75, 160, 55, 2.1},
    {"2316", 80, 170, 58, 2.1},
    {"2317", 85, 180, 60, 3},
    {"2318", 90, 190, 64, 3},
    {"2319", 95, 200, 67, 3},
    {"2320", 100, 215, 73, 3},
    {"2321", 105, 225, 77, 3},
    {"2322", 110, 240, 80, 3},
};

QList<SelfAligningBearingSpec> buildAll() {
    QList<SelfAligningBearingSpec> list = loadSelfAligningBearingsFromJson();
    if (!list.isEmpty()) return list;
    for (const Row &row : kRows) {   // JSON 로드 실패 → 내장 기본값
        SelfAligningBearingSpec s;
        s.name = QString::fromLatin1(row.name);
        s.d = row.d;
        s.D = row.D;
        s.B = row.B;
        s.r = row.r;
        list.append(s);
    }
    return list;
}
}

const QList<SelfAligningBearingSpec> &SelfAligningBearingTable::all() {
    static const QList<SelfAligningBearingSpec> list = buildAll();
    return list;
}

SelfAligningBearingSpec SelfAligningBearingTable::find(const QString &name) {
    const QList<SelfAligningBearingSpec> &list = all();
    for (int i = 0; i < list.size(); ++i) {
        if (list.at(i).name == name) return list.at(i);
    }
    return SelfAligningBearingSpec();
}

QStringList SelfAligningBearingTable::families() {
    return QStringList() << QStringLiteral("12") << QStringLiteral("13")
                         << QStringLiteral("22") << QStringLiteral("23");
}

QString SelfAligningBearingTable::familyOf(const QString &name) {
    return name.left(2);
}

QList<SelfAligningBearingSpec> SelfAligningBearingTable::byFamily(const QString &family) {
    QList<SelfAligningBearingSpec> out;
    const QList<SelfAligningBearingSpec> &list = all();
    for (int i = 0; i < list.size(); ++i) {
        if (familyOf(list.at(i).name) == family) out.append(list.at(i));
    }
    return out;
}

double SelfAligningBearingTable::autoHatchScale(double d, double D) {
    return DeepGrooveBearingTable::autoHatchScale(d, D);
}
