/** @file bsp_spi.c
 * @brief SPI1全双工DMA事务；RX通道2/TX通道3，ISR不等待BSY，不调用HAL阻塞收尾。
 */
#include "bsp_internal.h"
#include <string.h>
extern SPI_HandleTypeDef hspi1;
static uint8_t l_tx[APP_CFG_SPI_MAX_BYTES];
static uint8_t l_rx[APP_CFG_SPI_MAX_BYTES];
static uint16_t l_size;
static volatile bool l_busy;
static volatile bool l_error;
static volatile bool l_rxDone;
static volatile bool l_txDone;
static BspSink l_sink;
/** @brief 关闭SPI DMA请求/错误中断及两路DMA，不在ISR等待BSY。 */
static void stop(void)
{
    CLEAR_BIT(hspi1.Instance->CR2, SPI_CR2_RXDMAEN | SPI_CR2_TXDMAEN | SPI_CR2_ERRIE);
    CLEAR_BIT(DMA1_Channel2->CCR, DMA_CCR_EN);
    CLEAR_BIT(DMA1_Channel3->CCR, DMA_CCR_EN);
}

/** @brief 清除SPI两路DMA全部挂起标志，开始新事务前消除旧通知。 */
static void clearFlags(void)
{
    DMA1->IFCR = DMA_IFCR_CGIF2 | DMA_IFCR_CGIF3;
}

/** @brief 停止旧事务、清标志并复位状态，PA4片选保持释放。 */
void BSP_spiInit(void)
{
    stop();
    clearFlags();
    l_txDone = false;
    l_rxDone = false;
    l_error = false;
    l_busy = false;
    l_size = 0;
    l_sink = 0;
    HAL_GPIO_WritePin(GPIOA, GPIO_PIN_4, GPIO_PIN_SET);
}

/** @brief 注册SPI/传感器EXTI的合并通知函数；通知不携带解析后的样本。 */
void BSP_spiSetSink(BspSink sink)
{
    l_sink = sink;
}

/** @brief 复制size字节并启动全双工DMA；先装RX再装TX，true接受，false未启动。 */
bool BSP_spiStart(const uint8_t *tx, uint16_t size)
{
    if (!tx || !size || size > sizeof(l_tx))
    {
        return false;
    }
    uint32_t mask = BSP_lock();
    if (l_busy)
    {
        BSP_unlock(mask);
        return false;
    }
    stop();
    clearFlags();
    memcpy(l_tx, tx, size);
    l_size = size;
    l_txDone = false;
    l_rxDone = false;
    l_error = false;
    l_busy = true;
    /* 两路均为普通模式、字节对齐；先装RX，避免首字节产生OVR。 */
    DMA1_Channel2->CCR = DMA_CCR_MINC | DMA_CCR_PL_1 | DMA_CCR_TCIE | DMA_CCR_TEIE;
    DMA1_Channel3->CCR = DMA_CCR_MINC | DMA_CCR_DIR | DMA_CCR_PL_0 | DMA_CCR_TCIE | DMA_CCR_TEIE;
    DMA1_Channel2->CPAR = (uintptr_t)&hspi1.Instance->DR;
    DMA1_Channel3->CPAR = (uintptr_t)&hspi1.Instance->DR;
    DMA1_Channel2->CMAR = (uintptr_t)l_rx;
    DMA1_Channel3->CMAR = (uintptr_t)l_tx;
    DMA1_Channel2->CNDTR = size;
    DMA1_Channel3->CNDTR = size;
    __HAL_SPI_ENABLE(&hspi1);
    HAL_GPIO_WritePin(GPIOA, GPIO_PIN_4, GPIO_PIN_RESET);
    SET_BIT(DMA1_Channel2->CCR, DMA_CCR_EN);
    SET_BIT(DMA1_Channel3->CCR, DMA_CCR_EN);
    __DMB();
    SET_BIT(hspi1.Instance->CR2, SPI_CR2_RXDMAEN | SPI_CR2_TXDMAEN | SPI_CR2_ERRIE);
    BSP_unlock(mask);
    return true;
}

/** @brief 只处理两路完成/错误标志并通知AO，最终BSY检查和释放片选留给Take。 */
void BSP_spiDmaIRQ(void)
{
    uint32_t flags = DMA1->ISR;
    DMA1->IFCR = flags & (DMA_ISR_TCIF2 | DMA_ISR_HTIF2 | DMA_ISR_TEIF2 | DMA_ISR_TCIF3 |
                          DMA_ISR_HTIF3 | DMA_ISR_TEIF3);
    /* NOTE (共用 ISR)：一路已经清掉两路标志时，另一路挂起的 IRQ 不再次通知。 */
    if (!l_busy || l_error ||
        !(flags & (DMA_ISR_TCIF2 | DMA_ISR_TCIF3 | DMA_ISR_TEIF2 | DMA_ISR_TEIF3)))
    {
        return;
    }
    if (flags & (DMA_ISR_TEIF2 | DMA_ISR_TEIF3))
    {
        l_error = true;
        stop();
        if (l_sink)
        {
            l_sink();
        }
        return;
    }
    if (flags & DMA_ISR_TCIF2)
    {
        l_rxDone = true;
        CLEAR_BIT(DMA1_Channel2->CCR, DMA_CCR_EN);
    }
    if (flags & DMA_ISR_TCIF3)
    {
        l_txDone = true;
        CLEAR_BIT(DMA1_Channel3->CCR, DMA_CCR_EN);
    }
    if (l_rxDone && l_txDone)
    {
        stop();
        __DMB();
        if (l_sink)
        {
            l_sink();
        }
    }
}

/** @brief SPI错误ISR停DMA并登记失败，不格式化日志、不等待硬件完成。 */
void BSP_spiIRQ(void)
{
    if (l_busy && (hspi1.Instance->SR & (SPI_SR_OVR | SPI_SR_MODF | SPI_SR_CRCERR)))
    {
        l_error = true;
        stop();
        if (l_sink)
        {
            l_sink();
        }
    }
}
/* .ioc禁止生成这三个handler；DMA标志由本BSP唯一管理。 */
void DMA1_Channel2_IRQHandler(void)
{
    BSP_spiDmaIRQ();
    __DSB();
}

/** @brief SPI TX DMA唯一中断入口，转发BSP处理后执行退出屏障。 */
void DMA1_Channel3_IRQHandler(void)
{
    BSP_spiDmaIRQ();
    __DSB();
}

/** @brief SPI错误唯一中断入口；.ioc禁用重复生成，处理后执行退出屏障。 */
void SPI1_IRQHandler(void)
{
    BSP_spiIRQ();
    __DSB();
}

/** @brief AO收取DMA结果：0等待、1复制完成、-1失败；TXE且非BSY后才释放CS。 */
int BSP_spiTake(uint8_t *rx, uint16_t size)
{
    uint32_t mask = BSP_lock();
    if (!rx || !l_busy || size != l_size || l_error ||
        (hspi1.Instance->SR & (SPI_SR_OVR | SPI_SR_MODF | SPI_SR_CRCERR)))
    {
        BSP_unlock(mask);
        return -1;
    }
    if (!l_rxDone || !l_txDone || DMA1_Channel2->CNDTR || DMA1_Channel3->CNDTR ||
        !(hspi1.Instance->SR & SPI_SR_TXE) || (hspi1.Instance->SR & SPI_SR_BSY))
    {
        BSP_unlock(mask);
        return 0;
    }
    __DMB();
    memcpy(rx, l_rx, size);
    HAL_GPIO_WritePin(GPIOA, GPIO_PIN_4, GPIO_PIN_SET);
    l_busy = false;
    BSP_unlock(mask);
    return 1;
}

/** @brief AO中取消事务、清错误并恢复SPI配置及片选；中断中不执行该恢复流程。 */
void BSP_spiCancel(void)
{
    uint32_t mask = BSP_lock();
    stop();
    clearFlags();
    __HAL_SPI_DISABLE(&hspi1);
    volatile uint32_t discard = hspi1.Instance->DR;
    discard = hspi1.Instance->SR;
    (void)discard;
    CLEAR_BIT(hspi1.Instance->SR, SPI_SR_CRCERR);
    HAL_GPIO_WritePin(GPIOA, GPIO_PIN_4, GPIO_PIN_SET);
    l_txDone = false;
    l_rxDone = false;
    l_error = false;
    l_busy = false;
    l_size = 0;
    (void)HAL_SPI_Init(&hspi1);
    BSP_unlock(mask);
}

/** @brief 读取PB0专用DRDY电平，不执行SPI寄存器访问。 */
bool BSP_accelDataReady(void)
{
    return HAL_GPIO_ReadPin(GPIOB, GPIO_PIN_0) == GPIO_PIN_SET;
}

/** @brief 仅对已登记的DRDY/INT引脚变化发通知，采样由Sensor事件决定。 */
void BSP_accelIRQ(uint16_t pin)
{
    if ((pin & (GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_10)) && l_sink)
    {
        l_sink();
    }
}
