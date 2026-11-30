/** @file svc_lp_filter.h
 * @brief 整机低通（三轴倾角 IIR）：按模式/档位/实际取样率算 α，Q15 系数 + Q8 状态。
 * @details 公式见手册 4.2.1；本模块只在配置变化时算一次系数，逐样本只做乘加。
 */
#ifndef SVC_LP_FILTER_H
#define SVC_LP_FILTER_H

#include <stdbool.h>
#include <stdint.h>

typedef struct
{
    int32_t y[3]; /**< 三轴滤波状态，单位 0.01°/256。 */
    int32_t alphaQ15; /**< Q15 平滑系数。 */
    bool bypass; /**< true 表示旁路（lp=00，或目标等于芯片硬件截止）。 */
    bool primed; /**< 是否已经用首个样本初始化。 */
} SvcLpFilter;

/**
 * @brief 按（档位、模式、取样率）配置滤波器。
 * @return true 已配置（可能是旁路）；false 表示该组合非法（应回错码 04）。
 */
bool SVC_Lp_Configure(SvcLpFilter *filter, uint8_t lpCode, uint8_t modeCode, uint16_t fsHz);
/** @brief 清状态；下一次 Apply 重新用首样本初始化。 */
void SVC_Lp_Reset(SvcLpFilter *filter);
/** @brief 输入三轴倾角（0.01°），输出滤波后的三轴倾角（0.01°）。 */
void SVC_Lp_Apply(SvcLpFilter *filter, const int32_t angleCdeg[3], int16_t out[3]);

#endif /* SVC_LP_FILTER_H */
