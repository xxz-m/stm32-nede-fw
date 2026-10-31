/* 主机测试层：执行真实SPI DMA所有权/中断源码；寄存器模型不代替板端电气验证。
 * 目标STM32F103/QV，使用实际BSP公共类型，模拟DMA标志与NVIC到达顺序。 */
#include "bsp.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"SPI IRQ FAIL %d: %s\n",__LINE__,#x); exit(1); } } while(0)
#define BSP_SPI_INTERNAL_H
typedef struct { unsigned level; } GPIO_TypeDef;
typedef struct { GPIO_TypeDef *port; uint16_t pin,cr1; bool ready; } BspSpiEntry;
BspSpiEntry BSP_spiDevices[BSP_SPI_DEVICE_COUNT];
typedef struct { uint32_t CR1,CR2,SR,DR; } TestSpi;
typedef struct { uint32_t CCR,CNDTR,CPAR,CMAR; } TestChannel;
typedef struct { uint32_t ISR,IFCR; } TestDma;
static TestSpi spi;
static TestChannel rxChannel,txChannel;
static TestDma dma;
static GPIO_TypeDef ports[2];
static uint32_t now,mask;
static unsigned notices,cs_changes,resets;
#define DMA_CCR_EN 1U
#define DMA_CCR_TCIE 2U
#define DMA_CCR_TEIE 8U
#define DMA_CCR_DIR 16U
#define DMA_CCR_MINC 128U
#define DMA_CCR_PL_1 8192U
#define DMA_ISR_TCIF2 (1U<<5)
#define DMA_ISR_TEIF2 (1U<<7)
#define DMA_ISR_TCIF3 (1U<<9)
#define DMA_ISR_TEIF3 (1U<<11)
#define DMA_IFCR_CGIF2 (1U<<4)
#define DMA_IFCR_CGIF3 (1U<<8)
#define SPI_CR2_RXDMAEN 1U
#define SPI_CR2_TXDMAEN 2U
#define SPI_CR1_SPE 64U
#define SPI_SR_BSY 128U
#define SPI_SR_OVR 64U
#define SPI_SR_MODF 32U
#define GPIO_PIN_RESET 0U
#define GPIO_PIN_SET 1U
static TestDma *dmaAccess(void) {
    if(dma.IFCR&DMA_IFCR_CGIF2) { dma.ISR &= ~0xF0U; }
    if(dma.IFCR&DMA_IFCR_CGIF3) { dma.ISR &= ~0xF00U; }
    dma.IFCR=0U; return &dma;
}
#define SPI1 (&spi)
#define DMA1 dmaAccess()
#define DMA1_Channel2 (&rxChannel)
#define DMA1_Channel3 (&txChannel)
#define __get_PRIMASK() mask
#define __disable_irq() ((void)(mask=1U))
#define __set_PRIMASK(m) ((void)(mask=(m)))
#define __HAL_RCC_SPI1_FORCE_RESET() ((void)(++resets))
#define __HAL_RCC_SPI1_RELEASE_RESET() ((void)0)
static void HAL_GPIO_WritePin(GPIO_TypeDef *p,uint16_t pin,unsigned level) {
    CHECK(pin==1U || pin==2U); p->level=level; ++cs_changes;
}
uint32_t BSP_uptimeMs(void) { return now; }
#include "../../bsp/bsp_spi_transfer.c"
static uint8_t tx[132],rx[132];
static void sink(void) { ++notices; }
static void begin(BspSpiDevice dev) {
    CHECK(BSP_spiTransferStart(dev,tx,rx,sizeof(tx))==BSP_OK);
    CHECK(BSP_spiIsBusy() && !ports[dev].level);
}
static void setup(void) {
    unsigned i;
    memset(&spi,0,sizeof(spi)); memset(&dma,0,sizeof(dma));
    memset(&rxChannel,0,sizeof(rxChannel)); memset(&txChannel,0,sizeof(txChannel));
    l_owned=l_done=l_notified=false; now=mask=notices=cs_changes=resets=0U;
    for(i=0U;i<2U;++i) {
        BSP_spiDevices[i]=(BspSpiEntry){&ports[i],(uint16_t)(1U<<i),0U,true};
        ports[i].level=1U; BSP_spiSetSink((BspSpiDevice)i,NULL);
    }
    BSP_spiSetSink(BSP_SPI_FLASH,sink);
}
static void testOwnership(void) {
    bsp_status_t result; unsigned edges;
    setup(); begin(BSP_SPI_FLASH); edges=cs_changes;
    CHECK((rxChannel.CCR&(DMA_CCR_TCIE|DMA_CCR_TEIE))==(DMA_CCR_TCIE|DMA_CCR_TEIE));
    CHECK((txChannel.CCR&DMA_CCR_TEIE) && !(txChannel.CCR&DMA_CCR_TCIE));
    DMA1->ISR=DMA_ISR_TCIF2|DMA_ISR_TCIF3; DMA1_Channel2_IRQHandler(); DMA1_Channel2_IRQHandler();
    CHECK(notices==1U && cs_changes==edges && !ports[0].level && BSP_spiIsBusy());
    CHECK(!(rxChannel.CCR&(DMA_CCR_TCIE|DMA_CCR_TEIE)) && !(txChannel.CCR&DMA_CCR_TEIE));
    CHECK(!BSP_spiResult(BSP_SPI_FLASH,&result));
    CHECK(BSP_spiTransferStart(BSP_SPI_SENSOR,tx,rx,4U)==BSP_ERR_BUSY);
    BSP_spiProcess(); CHECK(ports[0].level && BSP_spiIsBusy());
    CHECK(!BSP_spiResult(BSP_SPI_SENSOR,&result));
    CHECK(BSP_spiResult(BSP_SPI_FLASH,&result) && result==BSP_OK && !BSP_spiIsBusy());
    begin(BSP_SPI_FLASH); DMA1->ISR=DMA_ISR_TCIF2|DMA_ISR_TCIF3; DMA1_Channel2_IRQHandler();
    CHECK(notices==2U); BSP_spiProcess(); CHECK(BSP_spiResult(BSP_SPI_FLASH,&result));
    puts("PASS SPI IRQ: one notification per transaction, ISR retains CS/flags/ownership, original device alone consumes result");
}
static void testErrors(void) {
    bsp_status_t result; unsigned i;
    for(i=0U;i<2U;++i) {
        setup(); begin(BSP_SPI_FLASH); DMA1->ISR=i?DMA_ISR_TEIF3:DMA_ISR_TEIF2;
        if(i) { DMA1_Channel3_IRQHandler(); } else { DMA1_Channel2_IRQHandler(); }
        CHECK(notices==1U && resets==0U && !ports[0].level);
        BSP_spiProcess(); CHECK(resets==1U && BSP_spiResult(BSP_SPI_FLASH,&result) && result==BSP_ERR_IO);
    }
    puts("PASS SPI IRQ: RX/TX DMA errors only notify in ISR, owner receives failure and main context releases CS");
}
static void testOrderingAndFallback(void) {
    bsp_status_t result;
    setup(); begin(BSP_SPI_FLASH); DMA1->ISR=DMA_ISR_TCIF3; DMA1_Channel3_IRQHandler(); CHECK(notices==0U);
    spi.SR=SPI_SR_BSY; DMA1->ISR|=DMA_ISR_TCIF2; DMA1_Channel2_IRQHandler(); CHECK(notices==1U);
    BSP_spiProcess(); CHECK(!BSP_spiResult(BSP_SPI_FLASH,&result));
    spi.SR=0U; BSP_spiProcess(); CHECK(BSP_spiResult(BSP_SPI_FLASH,&result) && result==BSP_OK);
    setup(); begin(BSP_SPI_FLASH); DMA1->ISR=DMA_ISR_TCIF2|DMA_ISR_TCIF3;
    /* 完成中断丢失仍可由周期检查收回，不以收齐通知作为成功前提。 */
    BSP_spiProcess(); CHECK(notices==0U && BSP_spiResult(BSP_SPI_FLASH,&result) && result==BSP_OK);
    setup(); begin(BSP_SPI_FLASH); now=APP_CFG_SPI_TRANSFER_TIMEOUT_MS; BSP_spiProcess();
    CHECK(BSP_spiResult(BSP_SPI_FLASH,&result) && result==BSP_ERR_TIMEOUT);
    puts("PASS SPI IRQ: TX completion cannot run ahead of RX/wire idle; dropped IRQ and stuck DMA retain periodic success/timeout fallback");
}
static void testSensorUnchanged(void) {
    bsp_status_t result;
    setup(); begin(BSP_SPI_SENSOR);
    CHECK(!(rxChannel.CCR&(DMA_CCR_TCIE|DMA_CCR_TEIE)) && !(txChannel.CCR&DMA_CCR_TEIE));
    DMA1->ISR=DMA_ISR_TCIF2|DMA_ISR_TCIF3; BSP_spiProcess();
    CHECK(notices==0U && BSP_spiResult(BSP_SPI_SENSOR,&result) && result==BSP_OK);
    DMA1_Channel2_IRQHandler(); CHECK(notices==0U);
    puts("PASS SPI IRQ: unregistered sensor keeps polling and ownership, stale IRQ cannot notify Flash");
}
int main(void) {
    testOwnership(); testErrors(); testOrderingAndFallback(); testSensorUnchanged();
    puts("SPI DMA event tests: 4 groups passed (actual BSP source, register model)"); return 0;
}
