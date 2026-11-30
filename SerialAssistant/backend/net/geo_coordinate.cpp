/**
 * @file geo_coordinate.cpp
 * @brief GeoCoordinate 实现；采用公开的 GCJ-02 偏移算法。
 */
#include "geo_coordinate.h"

#include <cmath>

namespace {
constexpr double kPi = 3.14159265358979323846;
/** 克拉索夫斯基椭球长半轴与偏心率平方，算法本身要求的常数。 */
constexpr double kAxis = 6378245.0;
constexpr double kEccentricitySquared = 0.00669342162296594323;

bool outsideChina(double lon, double lat)
{
    return lon < 72.004 || lon > 137.8347 || lat < 0.8293 || lat > 55.8271;
}

double offsetLat(double x, double y)
{
    double value = -100.0 + 2.0 * x + 3.0 * y + 0.2 * y * y + 0.1 * x * y
                   + 0.2 * std::sqrt(std::fabs(x));
    value += (20.0 * std::sin(6.0 * x * kPi) + 20.0 * std::sin(2.0 * x * kPi)) * 2.0 / 3.0;
    value += (20.0 * std::sin(y * kPi) + 40.0 * std::sin(y / 3.0 * kPi)) * 2.0 / 3.0;
    value += (160.0 * std::sin(y / 12.0 * kPi) + 320.0 * std::sin(y * kPi / 30.0)) * 2.0 / 3.0;
    return value;
}

double offsetLon(double x, double y)
{
    double value = 300.0 + x + 2.0 * y + 0.1 * x * x + 0.1 * x * y
                   + 0.1 * std::sqrt(std::fabs(x));
    value += (20.0 * std::sin(6.0 * x * kPi) + 20.0 * std::sin(2.0 * x * kPi)) * 2.0 / 3.0;
    value += (20.0 * std::sin(x * kPi) + 40.0 * std::sin(x / 3.0 * kPi)) * 2.0 / 3.0;
    value += (150.0 * std::sin(x / 12.0 * kPi) + 300.0 * std::sin(x / 30.0 * kPi)) * 2.0 / 3.0;
    return value;
}
}  // namespace

void GeoCoordinate::wgs84ToGcj02(double lon, double lat, double* outLon, double* outLat)
{
    if (outLon == nullptr || outLat == nullptr)
        return;

    if (outsideChina(lon, lat)) {
        *outLon = lon;
        *outLat = lat;
        return;
    }

    double deltaLat = offsetLat(lon - 105.0, lat - 35.0);
    double deltaLon = offsetLon(lon - 105.0, lat - 35.0);

    const double radLat = lat / 180.0 * kPi;
    double magic = std::sin(radLat);
    magic = 1.0 - kEccentricitySquared * magic * magic;
    const double sqrtMagic = std::sqrt(magic);

    deltaLat = (deltaLat * 180.0) / ((kAxis * (1.0 - kEccentricitySquared)) / (magic * sqrtMagic) * kPi);
    deltaLon = (deltaLon * 180.0) / (kAxis / sqrtMagic * std::cos(radLat) * kPi);

    *outLon = lon + deltaLon;
    *outLat = lat + deltaLat;
}
