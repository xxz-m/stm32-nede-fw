/* 主机测试层：STOP引脚/时钟寄存器模型及恢复断言，目标STM32F103/QV。
 * 由stop_hardware_test.c包含，共用其RCC模型并执行真实bsp_power_io.c；不入MDK。 */
typedef struct { volatile uint32_t CRL,CRH,ODR; } GPIO_TypeDef;
typedef struct { volatile uint32_t CR1,SR,SR2; } TestPeripheral;
typedef struct { volatile uint32_t CCR; } TestDmaChannel;
static GPIO_TypeDef gpioA,gpioB,gpioC,gpioD;
static TestPeripheral spi1,i2c1;
static TestDmaChannel dma2,dma3;
#define RCC_AHBENR_DMA1EN 1U
#define RCC_AHBENR_SRAMEN 4U
#define RCC_AHBENR_FLITFEN 16U
#define RCC_APB2ENR_AFIOEN 1U
#define RCC_APB2ENR_IOPAEN 4U
#define RCC_APB2ENR_IOPBEN 8U
#define RCC_APB2ENR_IOPCEN 16U
#define RCC_APB2ENR_IOPDEN 32U
#define RCC_APB2ENR_ADC1EN (1UL<<9)
#define RCC_APB2ENR_SPI1EN (1UL<<12)
#define RCC_APB1ENR_I2C1EN (1UL<<21)
#define RCC_APB1ENR_BKPEN (1UL<<27)
#define RCC_APB1ENR_PWREN (1UL<<28)
#define SPI_CR1_SPE (1UL<<6)
#define SPI_SR_BSY (1UL<<7)
#define I2C_CR1_PE 1U
#define I2C_SR2_BUSY 2U
#define DMA_CCR_EN 1U
#define GPIOA (&gpioA)
#define GPIOB (&gpioB)
#define GPIOC (&gpioC)
#define GPIOD (&gpioD)
#define SPI1 (&spi1)
#define I2C1 (&i2c1)
#define DMA1_Channel2 (&dma2)
#define DMA1_Channel3 (&dma3)
#include "../../bsp/bsp_spi_internal.h"
BspSpiEntry BSP_spiDevices[BSP_SPI_DEVICE_COUNT];
#include "../../bsp/bsp_power_io.c"

/** @brief 用实际F1模式位建立板级现场，额外输出/上下拉输入用于验证保守保留。 */
static void ioConfig(GPIO_TypeDef *port,unsigned pin,uint32_t value) {
    volatile uint32_t *reg=pin<8U?&port->CRL:&port->CRH;
    unsigned shift=4U*(pin%8U);
    *reg=(*reg&~(15UL<<shift))|(value<<shift);
}
#if APP_CFG_STOP_IO_ENABLE != 0U
static uint32_t ioMode(GPIO_TypeDef const *port,unsigned pin) {
    return ((pin<8U?port->CRL:port->CRH)>>(4U*(pin%8U)))&15U;
}
#endif
static void ioSetup(void) {
    GPIO_TypeDef * const ports[4]={GPIOA,GPIOB,GPIOC,GPIOD};
    unsigned i;
    for(i=0U;i<4U;++i) { ports[i]->CRL=ports[i]->CRH=0x44444444U; ports[i]->ODR=0xA5A5U+i; }
    ioConfig(GPIOA,4U,2U); ioConfig(GPIOA,8U,2U);
    ioConfig(GPIOA,5U,11U); ioConfig(GPIOA,7U,11U); ioConfig(GPIOA,9U,11U);
    ioConfig(GPIOA,13U,8U); ioConfig(GPIOA,14U,8U);
    ioConfig(GPIOB,1U,2U); ioConfig(GPIOB,8U,2U); ioConfig(GPIOB,9U,2U);
    ioConfig(GPIOB,6U,15U); ioConfig(GPIOB,7U,15U);
    ioConfig(GPIOC,1U,2U); ioConfig(GPIOC,2U,2U); ioConfig(GPIOC,3U,8U);
    rcc.AHBENR=RCC_AHBENR_DMA1EN|RCC_AHBENR_SRAMEN|RCC_AHBENR_FLITFEN;
    rcc.APB1ENR=RCC_APB1ENR_PWREN|RCC_APB1ENR_BKPEN|RCC_APB1ENR_I2C1EN|1U;
    rcc.APB2ENR=RCC_APB2ENR_AFIOEN|RCC_APB2ENR_IOPAEN|RCC_APB2ENR_IOPBEN|
        RCC_APB2ENR_IOPCEN|RCC_APB2ENR_IOPDEN|RCC_APB2ENR_SPI1EN|RCC_APB2ENR_ADC1EN;
    rcc.BDCR=0x8101U;
    spi1.CR1=SPI_CR1_SPE|0x324U; i2c1.CR1=I2C_CR1_PE|0x400U;
    spi1.SR=i2c1.SR2=dma2.CCR=dma3.CCR=0U;
    BSP_spiDevices[0]=(BspSpiEntry){GPIOA,1U<<8U,0U,true};
    BSP_spiDevices[1]=(BspSpiEntry){GPIOA,1U<<4U,0U,true};
}
/** @brief 对照睡前完整现场，确保供电控制、未启用端口时钟及ODR精确保留。 */
static void ioTests(void) {
    GPIO_TypeDef * const ports[4]={GPIOA,GPIOB,GPIOC,GPIOD};
    GPIO_TypeDef saved[4];
    uint32_t ahb,apb1,apb2,spi,i2c;
    unsigned i,n;
    ioSetup();
    /* GPIOD原本关时钟也必须能保存恢复，不得恢复时意外永久开启。 */
    rcc.APB2ENR &= ~RCC_APB2ENR_IOPDEN;
    for(i=0U;i<4U;++i) { saved[i]=*ports[i]; }
    ahb=rcc.AHBENR; apb1=rcc.APB1ENR; apb2=rcc.APB2ENR; spi=spi1.CR1; i2c=i2c1.CR1;
#if APP_CFG_STOP_IO_ENABLE != 0U
    spi1.SR=SPI_SR_BSY; CHECK(!BSP_powerIoSuspend()); spi1.SR=0U;
    dma2.CCR=DMA_CCR_EN; CHECK(!BSP_powerIoSuspend()); dma2.CCR=0U;
    dma3.CCR=DMA_CCR_EN; CHECK(!BSP_powerIoSuspend()); dma3.CCR=0U;
    i2c1.SR2=I2C_SR2_BUSY; CHECK(!BSP_powerIoSuspend()); i2c1.SR2=0U;
    CHECK(rcc.AHBENR==ahb && rcc.APB1ENR==apb1 && rcc.APB2ENR==apb2);
    for(i=0U;i<4U;++i) { CHECK(memcmp(&saved[i],ports[i],sizeof(saved[i]))==0); }
    puts("PASS physical SPI tail/DMA RX/DMA TX/I2C busy veto leaves GPIO and clocks untouched");
#endif
    for(n=0U;n<100U;++n) {
        CHECK(BSP_powerIoSuspend());
#if APP_CFG_STOP_IO_ENABLE != 0U
        CHECK(!BSP_powerIoSuspend());
        CHECK(ioMode(GPIOA,0U)==0U && ioMode(GPIOA,5U)==0U && ioMode(GPIOA,6U)==0U && ioMode(GPIOA,9U)==0U);
        CHECK(ioMode(GPIOB,6U)==0U && ioMode(GPIOB,7U)==0U && ioMode(GPIOB,10U)==0U);
        CHECK(ioMode(GPIOA,4U)==2U && ioMode(GPIOA,8U)==2U);
        CHECK(ioMode(GPIOA,13U)==8U && ioMode(GPIOA,14U)==8U);
        CHECK(ioMode(GPIOB,0U)==4U && ioMode(GPIOB,15U)==4U);
        CHECK(ioMode(GPIOB,1U)==2U && ioMode(GPIOB,8U)==2U && ioMode(GPIOB,9U)==2U);
        CHECK(ioMode(GPIOC,1U)==2U && ioMode(GPIOC,2U)==2U && ioMode(GPIOC,3U)==8U);
        CHECK(ioMode(GPIOC,14U)==4U && ioMode(GPIOC,15U)==4U && ioMode(GPIOD,0U)==4U && ioMode(GPIOD,1U)==4U);
        CHECK(rcc.APB1ENR==(apb1&(RCC_APB1ENR_PWREN|RCC_APB1ENR_BKPEN)));
        CHECK(rcc.APB2ENR==(apb2&(RCC_APB2ENR_AFIOEN|RCC_APB2ENR_IOPAEN|RCC_APB2ENR_IOPBEN)));
        CHECK(rcc.AHBENR==(ahb&(RCC_AHBENR_SRAMEN|RCC_AHBENR_FLITFEN)));
#endif
        for(i=0U;i<4U;++i) { CHECK(ports[i]->ODR==saved[i].ODR); }
        CHECK(rcc.BDCR==0x8101U);
        BSP_powerIoResume(); BSP_powerIoResume();
        CHECK(rcc.AHBENR==ahb && rcc.APB1ENR==apb1 && rcc.APB2ENR==apb2);
        CHECK(spi1.CR1==spi && i2c1.CR1==i2c);
        for(i=0U;i<4U;++i) { CHECK(memcmp(&saved[i],ports[i],sizeof(saved[i]))==0); }
    }
    puts("PASS 100 IO cycles preserve SWD/RTC/wake/power/CS/ODR and restore exact modes, enables and original gates");
#if APP_CFG_STOP_IO_ENABLE != 0U
    BSP_spiDevices[0]=(BspSpiEntry){GPIOB,1U<<6U,0U,true};
    CHECK(BSP_powerIoSuspend() && ioMode(GPIOB,6U)==15U); BSP_powerIoResume();
    puts("PASS registered alternate CS overrides analog mask; unknown outputs and pull inputs remain unchanged");
#if APP_CFG_I2C_ENABLE == 0U
    ioSetup(); rcc.APB1ENR &= ~RCC_APB1ENR_I2C1EN; i2c1.CR1=0U; i2c1.SR2=I2C_SR2_BUSY;
    CHECK(BSP_powerIoSuspend()); BSP_powerIoResume();
    CHECK(!(rcc.APB1ENR&RCC_APB1ENR_I2C1EN) && !i2c1.CR1);
    puts("PASS disabled I2C with stale BUSY allows STOP and stays disabled after profile restore");
#endif
#endif
    ioSetup();
}
