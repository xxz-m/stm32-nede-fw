/* BSP层：后备票存取及休眠GPIO精确恢复，不发送任何器件指令；STM32F103。 */
#include "bsp_reset_sleep_internal.h"
#include "stm32f1xx_hal.h"
static volatile uint32_t *backup(unsigned index) {
    unsigned n=index+3U;
    /* RM0008：DR1..10在0x04..28，DR11..42从0x40开始，中间是控制寄存器。 */
    return (volatile uint32_t *)(BKP_BASE+(n<=10U?n*4U:0x40U+(n-11U)*4U));
}
static void enableBackup(void) { RCC->APB1ENR|=RCC_APB1ENR_PWREN|RCC_APB1ENR_BKPEN;PWR->CR|=PWR_CR_DBP; }
void BSP_resetTicketClear(void) { enableBackup();*backup(0U)=0U;*backup(1U)=0U; }
void BSP_resetTicketLoad(BspResetSleepTicket *t) {
    unsigned i;uint8_t *p=(uint8_t *)t;enableBackup();
    for(i=0U;i<40U;++i) { uint32_t v=*backup(i);p[2U*i]=(uint8_t)v;p[2U*i+1U]=(uint8_t)(v>>8U); }
}
void BSP_resetTicketSave(BspResetSleepTicket const *t) {
    uint8_t const *p=(uint8_t const *)t;unsigned i;BSP_resetTicketClear();
    for(i=2U;i<40U;++i) { *backup(i)=(uint32_t)p[2U*i]|((uint32_t)p[2U*i+1U]<<8U); }
    __DSB();*backup(0U)=(uint32_t)p[0]|((uint32_t)p[1]<<8U);*backup(1U)=(uint32_t)p[2]|((uint32_t)p[3]<<8U);__DSB();
}
bool BSP_resetSleepSoftwareWatchdog(void) { return (FLASH->OBR&FLASH_OBR_IWDG_SW)!=0U; }
static uint32_t gpioClocks(void) {
    uint32_t old=RCC->APB2ENR;
    RCC->APB2ENR|=RCC_APB2ENR_IOPAEN|RCC_APB2ENR_IOPBEN|RCC_APB2ENR_IOPCEN|RCC_APB2ENR_IOPDEN|RCC_APB2ENR_AFIOEN;
    (void)RCC->APB2ENR;return old;
}
void BSP_resetSleepSavePins(BspResetSleepTicket *t) {
    GPIO_TypeDef *const ports[4]={GPIOA,GPIOB,GPIOC,GPIOD};unsigned i;uint32_t old=gpioClocks();
    for(i=0U;i<4U;++i) { t->config[2U*i]=ports[i]->CRL;t->config[2U*i+1U]=ports[i]->CRH;t->odr[i]=(uint16_t)ports[i]->ODR; }
    RCC->APB2ENR=old;
}
void BSP_resetSleepRestorePins(BspResetSleepTicket const *t) {
    GPIO_TypeDef *const ports[4]={GPIOA,GPIOB,GPIOC,GPIOD};unsigned i,pin;(void)gpioClocks();
    for(i=0U;i<4U;++i) {
        uint32_t mask=0U;
        for(pin=0U;pin<16U;++pin) {
            uint32_t nibble=(t->config[2U*i+(pin/8U)]>>(4U*(pin%8U)))&15U;
            if((nibble&3U) || nibble==8U) { mask|=1UL<<pin; }
        }
        /* 只恢复原输出/上下拉锁存，预装电平后再恢复模式，不覆盖全端口ODR。 */
        ports[i]->BSRR=(t->odr[i]&mask)|((~t->odr[i]&mask)<<16U);
        ports[i]->CRL=t->config[2U*i];ports[i]->CRH=t->config[2U*i+1U];
    }
}
