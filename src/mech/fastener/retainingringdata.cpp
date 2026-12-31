#include "retainingringdata.h"
#include "mechpartsjsonloader.h"

const QVector<RetainingRingSize> &kRetainingRings()
{
    static const QVector<RetainingRingSize> table = loadRetainingRingsFromJson();
    return table;
}

RetainingRingSize retainingRing(bool shaft, double d)
{
    const QVector<RetainingRingSize> &t = kRetainingRings();
    for (int i = 0; i < t.size(); ++i)
        if (t.at(i).shaft == shaft && qAbs(t.at(i).d - d) < 1e-6)
            return t.at(i);
    return RetainingRingSize();
}
