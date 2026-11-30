/* BSP层：STM32F103RCT6 STOP引脚/外设时钟保存恢复，所属内核QV。
 * 来源：ST RM0008 GPIO模拟输入、RCC门控、SPI/I2C使能章节；无等待或ISR。
 * NOTE (边界)：器件已由所有者休眠，本文只收拢接口，不发送器件命令。 */
#include "bsp_power_io.h"
#include "bsp_spi_internal.h"

#if APP_CFG_STOP_IO_ENABLE != 0U
enum { PORT_COUNT = 4 };
typedef struct { uint32_t crl, crh; } PortState;
static struct {
    PortState gpio[PORT_COUNT];
    uint32_t ahb, apb1, apb2, spi, i2c, blocked;
    bool active;
} l_io;

/** @brief 保留已登记片选，避免调整片选配置后被总线模拟化掩码覆盖。 */
static uint32_t csMask(GPIO_TypeDef const *port) {
    unsigned i;
    uint32_t mask=0U;
    for(i=0U;i<BSP_SPI_DEVICE_COUNT;++i) {
        if(BSP_spiDevices[i].ready && BSP_spiDevices[i].port==port) {
            mask |= BSP_spiDevices[i].pin;
        }
    }
    return mask;
}

/** @brief F1每脚四位；只收拢默认浮空输入及明确停用的总线，未知配置保持。 */
static uint32_t sleepConfig(uint32_t config, uint32_t keep, uint32_t analog) {
    unsigned i;
    for(i=0U;i<8U;++i) {
        uint32_t shift=4U*i, bit=1UL<<i;
        /* CNF=01/MODE=00是复位浮空输入，模拟输入的CNF/MODE均为00。 */
        if(!(keep&bit) && (((config>>shift)&15U)==4U || (analog&bit))) {
            config &= ~(15UL<<shift);
        }
    }
    return config;
}

/** @brief 软件空闲以外再查硬件，避免门控仍有尾包的外设；不清任何完成标志。 */
static uint32_t peripheralBlocked(void) {
    uint32_t blocked=0U;
    if((RCC->APB2ENR&RCC_APB2ENR_SPI1EN) && (SPI1->SR&SPI_SR_BSY)) { blocked |= BSP_POWER_BLOCK_SPI_WIRE; }
    if((RCC->AHBENR&RCC_AHBENR_DMA1EN) &&
       ((DMA1_Channel2->CCR|DMA1_Channel3->CCR)&DMA_CCR_EN)) { blocked |= BSP_POWER_BLOCK_DMA; }
    if((RCC->APB1ENR&RCC_APB1ENR_I2C1EN) && (I2C1->SR2&I2C_SR2_BUSY)) { blocked |= BSP_POWER_BLOCK_I2C_WIRE; }
    return blocked;
}
#endif

bool BSP_powerIoSuspend(void) {
#if APP_CFG_STOP_IO_ENABLE != 0U
    GPIO_TypeDef * const ports[PORT_COUNT]={GPIOA,GPIOB,GPIOC,GPIOD};
    uint32_t const keep[PORT_COUNT]={APP_CFG_STOP_GPIO_KEEP_A,APP_CFG_STOP_GPIO_KEEP_B,
        APP_CFG_STOP_GPIO_KEEP_C,APP_CFG_STOP_GPIO_KEEP_D};
    uint32_t const analog[PORT_COUNT]={APP_CFG_STOP_GPIO_ANALOG_A,APP_CFG_STOP_GPIO_ANALOG_B,0U,0U};
    unsigned i;
    l_io.blocked=l_io.active?BSP_POWER_BLOCK_IO:peripheralBlocked();
    if(l_io.blocked) { return false; }
    l_io.ahb=RCC->AHBENR; l_io.apb1=RCC->APB1ENR; l_io.apb2=RCC->APB2ENR;
    /* 临时开端口时钟只为保存/恢复模式，不复位GPIO，也不修改任何ODR。 */
    RCC->APB2ENR |= RCC_APB2ENR_IOPAEN|RCC_APB2ENR_IOPBEN|RCC_APB2ENR_IOPCEN|RCC_APB2ENR_IOPDEN;
    (void)RCC->APB2ENR;
    l_io.spi=0U; l_io.i2c=0U;
    if(l_io.apb2&RCC_APB2ENR_SPI1EN) { l_io.spi=SPI1->CR1; SPI1->CR1 &= ~SPI_CR1_SPE; }
    if(l_io.apb1&RCC_APB1ENR_I2C1EN) { l_io.i2c=I2C1->CR1; I2C1->CR1 &= ~I2C_CR1_PE; }
    for(i=0U;i<PORT_COUNT;++i) {
        uint32_t preserve=keep[i]|csMask(ports[i]);
        l_io.gpio[i].crl=ports[i]->CRL; l_io.gpio[i].crh=ports[i]->CRH;
        ports[i]->CRL=sleepConfig(l_io.gpio[i].crl,preserve,analog[i]);
        ports[i]->CRH=sleepConfig(l_io.gpio[i].crh,preserve>>8U,analog[i]>>8U);
    }
    /* STOP已停主时钟；显式收拢外设接口，保留唤醒/后备域、SWD及代码/栈访问。 */
    RCC->APB1ENR=l_io.apb1&(RCC_APB1ENR_PWREN|RCC_APB1ENR_BKPEN);
    RCC->APB2ENR=l_io.apb2&(RCC_APB2ENR_AFIOEN|RCC_APB2ENR_IOPAEN|RCC_APB2ENR_IOPBEN);
    RCC->AHBENR=l_io.ahb&(RCC_AHBENR_SRAMEN|RCC_AHBENR_FLITFEN);
    l_io.active=true;
#endif
    return true;
}

uint32_t BSP_powerIoBlocked(void) {
#if APP_CFG_STOP_IO_ENABLE != 0U
    return l_io.blocked;
#else
    return 0U;
#endif
}

void BSP_powerIoResume(void) {
#if APP_CFG_STOP_IO_ENABLE != 0U
    GPIO_TypeDef * const ports[PORT_COUNT]={GPIOA,GPIOB,GPIOC,GPIOD};
    unsigned i;
    if(!l_io.active) { return; }
    /* 先恢复总线访问，再恢复原模式；原输出锁存始终未动，不制造电源/CS毛刺。 */
    RCC->AHBENR=l_io.ahb; RCC->APB1ENR=l_io.apb1;
    RCC->APB2ENR=l_io.apb2|RCC_APB2ENR_IOPAEN|RCC_APB2ENR_IOPBEN|RCC_APB2ENR_IOPCEN|RCC_APB2ENR_IOPDEN;
    (void)RCC->APB2ENR;
    for(i=0U;i<PORT_COUNT;++i) { ports[i]->CRL=l_io.gpio[i].crl; ports[i]->CRH=l_io.gpio[i].crh; }
    if(l_io.apb2&RCC_APB2ENR_SPI1EN) { SPI1->CR1=l_io.spi; }
    if(l_io.apb1&RCC_APB1ENR_I2C1EN) { I2C1->CR1=l_io.i2c; }
    RCC->APB2ENR=l_io.apb2;
    l_io.active=false;
#endif
}
