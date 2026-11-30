/** @file bsp.c
 * @brief QP 钩子、时基、HAL 回调装配；F103C8/QV，按源框架接口精简移植。
 */
#include "bsp_internal.h"
#include "qpc.h"
/** @brief 兼容QP断言入口，把模块名和位置转交统一错误处理。 */
void Q_onAssert(char const *const module, int loc);
/** @brief 在HAL初始化前设置本镜像VTOR，随后执行屏障保证向量表切换生效。 */
void BSP_vectorInit(void)
{
    SCB->VTOR = APP_CFG_APP_BASE;
    __DSB();
    __ISB();
}

/** @brief QF_init之后恢复工程IRQ优先级，建立QP时基并初始化BSP缓冲，暂不开放接收。 */
void BSP_init(void)
{
    /* QV_init 会重设优先级，必须在 QF_init 之后再次应用本工程约定。 */
    HAL_NVIC_SetPriority(USART1_IRQn, 5, 0);
    HAL_NVIC_SetPriority(USART2_IRQn, 5, 0);
    HAL_NVIC_SetPriority(DMA1_Channel6_IRQn, 5, 0);
    HAL_NVIC_SetPriority(DMA1_Channel7_IRQn, 5, 0);
    HAL_NVIC_SetPriority(TIM1_UP_IRQn, 15, 0);
    HAL_NVIC_SetPriority(SPI1_IRQn, 5, 0);
    HAL_NVIC_SetPriority(DMA1_Channel2_IRQn, 5, 0);
    HAL_NVIC_SetPriority(DMA1_Channel3_IRQn, 5, 0);
    HAL_NVIC_SetPriority(EXTI0_IRQn, 5, 0);
    HAL_NVIC_SetPriority(EXTI1_IRQn, 5, 0);
    HAL_NVIC_SetPriority(EXTI15_10_IRQn, 5, 0);
#if APP_CFG_SCL3300_ACTIVE
    /* 图上仅 SCL3300 的 SPI 信号已接线；屏蔽原 ADXL355 的浮空通知输入。 */
    HAL_NVIC_DisableIRQ(EXTI0_IRQn);
    HAL_NVIC_DisableIRQ(EXTI1_IRQn);
    HAL_NVIC_DisableIRQ(EXTI15_10_IRQn);
#endif
    (void)SysTick_Config(SystemCoreClock / BSP_TICKS_PER_SEC);
    HAL_NVIC_SetPriority(SysTick_IRQn, 15, 0);
    BSP_debugInit();
    BSP_rs485Init();
    BSP_spiInit();
#if APP_CFG_SCL3300_ACTIVE
    /* TIM2 不在 .ioc 里，由 BSP 独占初始化；CubeMX 再生成不会覆盖它。 */
    BSP_sampleTimerInit();
#endif
}

/** @brief AO及通知函数装配完成后启动两路UART接收。 */
void BSP_startIO(void)
{
    BSP_debugStart();
    BSP_rs485Start();
}

/** @brief 返回HAL单调毫秒计数；本工程不进入STOP。 */
uint32_t BSP_uptimeMs(void)
{
    return HAL_GetTick();
}

/** @brief 复用TIM1既有1MHz计数；短临界区内处理计数回绕和待服务更新标志。 */
uint32_t BSP_uptimeUs(void)
{
    extern TIM_HandleTypeDef htim1;
    uint32_t mask = BSP_lock();
    uint32_t milliseconds = HAL_GetTick();
    uint32_t counter = __HAL_TIM_GET_COUNTER(&htim1);
    if (__HAL_TIM_GET_FLAG(&htim1, TIM_FLAG_UPDATE))
    {
        /* TIM1中断尚未递增HAL毫秒，此时重新取回绕后的子计数。 */
        ++milliseconds;
        counter = __HAL_TIM_GET_COUNTER(&htim1);
    }
    BSP_unlock(mask);
    return milliseconds * 1000U + counter;
}

/** @brief 微秒级忙等；按 TIM1 的 1 MHz 子计数轮询，最长 1 ms。 */
void BSP_delayUs(uint16_t us)
{
    uint32_t start = BSP_uptimeUs();
    while ((uint32_t)(BSP_uptimeUs() - start) < (uint32_t)us)
    {
    }
}

/** @brief QP启动钩子；所需IO已由装配阶段开启，此处无需额外动作。 */
void QF_onStartup(void)
{
}

/** @brief QP退出钩子；本裸机应用无退出资源处理。 */
void QF_onCleanup(void)
{
}

/** @brief 按QV端口约定原子进入空闲休眠，不在空闲钩子处理业务。 */
void QV_onIdle(void)
{
    QV_CPU_SLEEP();
}

/** @brief 断言终止路径：关闭中断停在现场供调试器检查，不在异常上下文打印。 */
Q_NORETURN Q_onError(char const *const module, int_t const id)
{
    (void)module;
    (void)id;
    __disable_irq();
    /* NOTE (断言)：可设断点观察参数；禁止在异常/ISR 路径格式化日志。 */
    for (;;)
    {
    }
}

/** @brief 兼容QP断言入口，把模块名和位置转交统一错误处理。 */
Q_NORETURN Q_onAssert(char const *const module, int loc)
{
    Q_onError(module, (int_t)loc);
}

/** @brief HAL接收完成分派：只搬运/维护BSP状态并通知拥有者AO，不解析命令。 */
void HAL_UART_RxCpltCallback(UART_HandleTypeDef *uart)
{
    if (uart->Instance == USART1)
    {
        BSP_debugRxIRQ();
    }
    else if (uart->Instance == USART2)
    {
        BSP_rs485RxIRQ();
    }
}

/** @brief USART2循环DMA半传输通知，仅搬运增量，不提前封段回发。 */
void HAL_UART_RxHalfCpltCallback(UART_HandleTypeDef *uart)
{
    if (uart->Instance == USART2)
    {
        BSP_rs485RxIRQ();
    }
}

/** @brief UART最终TC完成分派；BSP到此才释放发送缓冲并恢复半双工接收。 */
void HAL_UART_TxCpltCallback(UART_HandleTypeDef *uart)
{
    if (uart->Instance == USART1)
    {
        BSP_debugTxIRQ();
    }
    else if (uart->Instance == USART2)
    {
        BSP_rs485TxIRQ();
    }
}

/** @brief UART错误分派，记录恢复请求，恢复流程由后续AO事件推进。 */
void HAL_UART_ErrorCallback(UART_HandleTypeDef *uart)
{
    if (uart->Instance == USART1)
    {
        BSP_debugErrorIRQ();
    }
    else if (uart->Instance == USART2)
    {
        BSP_rs485ErrorIRQ();
    }
}

/** @brief 系统普通复位；调用前必须确保最后一条回填已经发完。 */
void BSP_systemReset(void)
{
    __DSB();
    NVIC_SystemReset();
}

/** @brief 显式IAP构建中写一次性备份寄存器标志并复位；独立App不启用。 */
void BSP_bootRequestUpgrade(void)
{
#if APP_CFG_IAP_ENABLE
    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_RCC_BKP_CLK_ENABLE();
    HAL_PWR_EnableBkUpAccess();
    BKP->DR1 = APP_CFG_BOOT_REQUEST;
    HAL_PWR_DisableBkUpAccess();
    __DSB();
    NVIC_SystemReset();
#endif
}

#if APP_CFG_DEVICE_PROTOCOL
/** @brief 保留 .ioc 的串口格式和DMA接线，仅在接收启动前覆盖实际波特率。 */
bool BSP_deviceBaud(uint32_t baud)
{
    huart2.Init.BaudRate = baud;
    return HAL_UART_Init(&huart2) == HAL_OK;
}

/** @brief 请求系统普通复位，配置记录已在调用前提交。 */
void BSP_deviceReset(void)
{
    __DSB();
    NVIC_SystemReset();
}
#endif

/** @brief 集中转发ADXL355引脚通知，不在EXTI中读取器件或解析样本。 */
void HAL_GPIO_EXTI_Callback(uint16_t pin)
{
    BSP_accelIRQ(pin);
}
