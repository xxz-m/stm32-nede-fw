/** @file svc_lp_filter.c
 * @brief 整机低通系数计算与三轴 IIR；不依赖 libm（自带 cos/sqrt 近似）。
 */
#include "svc_lp_filter.h"

#include "svc_device_protocol.h"

#define SVC_LP_PI 3.14159265358979f

/** @brief cos 近似：利用 cos(π−x) = −cos(x) 把区间折到 [0, π/2]，再展开到 x^10。 */
static float cosApprox(float x)
{
    float sign = 1.0f;
    if (x > (SVC_LP_PI * 0.5f))
    {
        x = SVC_LP_PI - x;
        sign = -1.0f;
    }
    float x2 = x * x;
    float term = 1.0f;
    float sum = 1.0f;
    for (int n = 1; n <= 5; ++n)
    {
        term *= -x2 / (float)((2 * n - 1) * (2 * n));
        sum += term;
    }
    return sign * sum;
}

/** @brief 牛顿法开方；只在配置时调用一次，迭代 14 次足够。 */
static float sqrtApprox(float x)
{
    if (x <= 0.0f)
    {
        return 0.0f;
    }
    float y = (x > 1.0f) ? (x * 0.5f) : 1.0f;
    for (int i = 0; i < 14; ++i)
    {
        y = 0.5f * (y + x / y);
    }
    return y;
}

/** @brief 按测量模式和请求频率配置低通，下一组有效样本建立滤波初值。 */
bool SVC_Lp_Configure(SvcLpFilter *filter, uint8_t lpCode, uint8_t modeCode, uint16_t fsHz)
{
    if (filter == (SvcLpFilter *)0)
    {
        return false;
    }
    filter->bypass = false;
    filter->primed = false;
    filter->alphaQ15 = 0;
    uint8_t ft = SVC_Device_LpCutoff(lpCode);
    uint8_t fh = SVC_Device_HwCutoff(modeCode);
    if ((fsHz == 0U) || (fh == 0U))
    {
        return false;
    }
    /* 00 档、或目标等于芯片硬件截止频率：旁路软件低通（手册 4.2.1 的边界）。 */
    if ((lpCode == 0U) || (ft == 0U) || (ft >= fh))
    {
        filter->bypass = true;
        return true;
    }
    if ((uint32_t)ft * 2U >= fsHz)
    {
        return false;
    }
    float ratio = (float)ft / (float)fh;
    ratio *= ratio;
    float d = 1.0f - cosApprox((2.0f * SVC_LP_PI * (float)ft) / (float)fsHz);
    float b = d * (1.0f + ratio) / (1.0f - ratio);
    float alpha = sqrtApprox((b * b) + (2.0f * b)) - b;
    int32_t q15 = (int32_t)((alpha * 32768.0f) + 0.5f);
    filter->alphaQ15 = (q15 < 1) ? 1 : q15;
    return true;
}

/** @brief 清除三轴历史值并保留当前低通配置。 */
void SVC_Lp_Reset(SvcLpFilter *filter)
{
    if (filter != (SvcLpFilter *)0)
    {
        filter->primed = false;
        filter->y[0] = 0;
        filter->y[1] = 0;
        filter->y[2] = 0;
    }
}

/** @brief 推进三轴一阶低通，输入与输出均以 0.01° 表示。 */
void SVC_Lp_Apply(SvcLpFilter *filter, const int32_t angleCdeg[3], int16_t out[3])
{
    for (uint8_t axis = 0; axis < 3U; ++axis)
    {
        int32_t value = angleCdeg[axis];
        if (filter->bypass)
        {
            out[axis] = (int16_t)value;
            continue;
        }
        int32_t x = value * 256;
        if (!filter->primed)
        {
            filter->y[axis] = x;
        }
        else
        {
            /* 定点乘积用 64 位，避免倾角快速变化时溢出并触发错误的监听结果。 */
            int64_t update = (int64_t)filter->alphaQ15 * (x - filter->y[axis]);
            filter->y[axis] += (int32_t)((update + 16384) >> 15);
        }
        out[axis] = (int16_t)((filter->y[axis] + 128) >> 8);
    }
    filter->primed = true;
}
