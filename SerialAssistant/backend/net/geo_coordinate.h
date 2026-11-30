/**
 * @file geo_coordinate.h
 * @brief WGS-84 与 GCJ-02 坐标换算。
 * @note 设备上报的是 WGS-84；高德等国内底图用 GCJ-02（俗称火星坐标），
 *       两者在大陆范围内有 300~600 米量级的非线性偏移，底图与标记必须统一到同一坐标系。
 */
#ifndef SERIAL_ASSISTANT_GEO_COORDINATE_H
#define SERIAL_ASSISTANT_GEO_COORDINATE_H

/**
 * 坐标系换算工具。
 */
class GeoCoordinate final
{
public:
    /**
     * @brief 把 WGS-84 坐标转成 GCJ-02。
     * @param lon [in] WGS-84 经度，单位度。
     * @param lat [in] WGS-84 纬度，单位度。
     * @param outLon [out] GCJ-02 经度；中国大陆以外原样返回。
     * @param outLat [out] GCJ-02 纬度；中国大陆以外原样返回。
     */
    static void wgs84ToGcj02(double lon, double lat, double* outLon, double* outLat);
};

#endif // SERIAL_ASSISTANT_GEO_COORDINATE_H
