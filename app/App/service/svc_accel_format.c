/** @file svc_accel_format.c
 * @brief Service层ADXL355打印格式；F103C8/QV，定点mg、无printf浮点。
 */
#include "svc_accel_format.h"
#include "app_config.h"
#include <stdio.h>
/** @brief 按实际量程将原始计数转为微g，再输出三位小数mg，避免printf浮点支持。 */
static void formatMg(char text[20], int32_t raw, uint8_t range)
{
    int32_t microG = DRV_Adxl355_MicroG(raw, range);
    unsigned long magnitude = (unsigned long)(microG < 0 ? -microG : microG);
    (void)snprintf(text, 20, "%s%lu.%03lu", microG < 0 ? "-" : "", magnitude / 1000UL,
                   magnitude % 1000UL);
}

/** @brief 使用默认量程生成整行ASCII；返回完整字节数，截断/失败返回0。 */
size_t SVC_Accel_Format(char *line, size_t capacity, const DrvAccelSample *sample,
                        uint32_t sequence)
{
    return SVC_Accel_FormatRange(line, capacity, sample, sequence, APP_CFG_ACCEL_RANGE);
}

/** @brief 按采样时生效的量程格式化XYZ；capacity单位字节，仅完整行返回非零长度。 */
size_t SVC_Accel_FormatRange(char *line, size_t capacity, const DrvAccelSample *sample,
                             uint32_t sequence, uint8_t range)
{
    if (!line || !sample || range < 1 || range > 3)
    {
        return 0;
    }
    char x[20];
    char y[20];
    char z[20];
    formatMg(x, sample->x, range);
    formatMg(y, sample->y, range);
    formatMg(z, sample->z, range);
    int written = snprintf(line, capacity, "ADXL355 seq=%lu ms=%lu raw=%ld,%ld,%ld mg=%s,%s,%s\r\n",
                           (unsigned long)sequence, (unsigned long)sample->ms, (long)sample->x,
                           (long)sample->y, (long)sample->z, x, y, z);
    return written > 0 && (size_t)written < capacity ? (size_t)written : 0;
}
