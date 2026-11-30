/** @file bsp_sample_timer.c
 * @brief TIM2 采样时基：按请求频率产生到期通知，ISR 只调用注册的 sink。
 * @details TIM2 不在 .ioc 中，由 BSP 独占初始化。APB1 = 36 MHz，定时器时钟 72 MHz：
 *          16 Hz 及以上用 1 µs 计数（PSC=71），更低频率改用 100 µs 计数（PSC=7199）。
 *          NOTE (再生成)：CubeMX 不会生成 TIM2 及其中断；若以后把 TIM2 加进 .ioc，
 *          必须删掉本文件的初始化与 TIM2_IRQHandler，避免重复定义或重复配置。
 */
#include "bsp_internal.h"

static BspSink l_sink;

/** @brief 按频率重装 PSC/ARR；hz 已由调用方校验在 1..1000000。 */
static void applyRate(uint32_t hz)
{
    uint32_t tickHz;
    if (hz >= 16U)
    {
        TIM2->PSC = 71U; /* 72 MHz / 72 = 1 MHz */
        tickHz = 1000000U;
    }
    else
    {
        TIM2->PSC = 7199U; /* 72 MHz / 7200 = 10 kHz */
        tickHz = 10000U;
    }
    TIM2->ARR = (tickHz / hz) - 1U;
    TIM2->EGR = TIM_EGR_UG; /* 立刻装入新周期 */
    TIM2->SR = 0U;
}

void BSP_sampleTimerInit(void)
{
    __HAL_RCC_TIM2_CLK_ENABLE();
    TIM2->CR1 = 0U;
    TIM2->DIER = TIM_DIER_UIE;
    TIM2->PSC = 71U;
    TIM2->ARR = 4999U; /* 200 Hz 的默认周期；Start 时再按实际频率重装 */
    TIM2->EGR = TIM_EGR_UG;
    TIM2->SR = 0U;
    /* 本函数在 QF_init 之后执行；抢占优先级数值 ≥3 才是 QF-aware，回调里才能投事件。 */
    HAL_NVIC_SetPriority(TIM2_IRQn, 5U, 0U);
    HAL_NVIC_ClearPendingIRQ(TIM2_IRQn);
    HAL_NVIC_EnableIRQ(TIM2_IRQn);
}

bool BSP_sampleTimerStart(uint32_t hz)
{
    if ((hz == 0U) || (hz > 1000000U))
    {
        return false;
    }
    applyRate(hz);
    TIM2->CR1 |= TIM_CR1_CEN;
    return true;
}

void BSP_sampleTimerStop(void)
{
    TIM2->CR1 &= ~TIM_CR1_CEN;
    TIM2->SR = 0U;
}

void BSP_sampleTimerSetSink(BspSink sink)
{
    l_sink = sink;
}

/** @brief TIM2 更新中断：清更新标志后只通知，不做业务、不打印。 */
void TIM2_IRQHandler(void)
{
    if ((TIM2->SR & TIM_SR_UIF) != 0U)
    {
        TIM2->SR = (uint16_t)~TIM_SR_UIF;
        if (l_sink != 0)
        {
            l_sink();
        }
    }
}
