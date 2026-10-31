/* BSP主机模型：执行真实4G UART关电代码；HAL/寄存器替身，不验证电气放电时间。 */
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define __STM32F1xx_HAL_H
#define __USART_H__
typedef struct { uint32_t CR1,SR,BRR; } USART_TypeDef;
typedef struct { USART_TypeDef *Instance; struct { uint32_t BaudRate; } Init; unsigned RxState,gState; uint16_t TxXferCount; } UART_HandleTypeDef;
typedef struct { unsigned id; uint32_t CRH,ODR,IDR,CRL; } GPIO_TypeDef;
typedef struct { uint32_t MAPR; } TestAfio;
static TestAfio afio;
#define AFIO (&afio)
typedef struct { uint32_t APB2ENR; } TestRcc;
typedef struct { uint32_t Pin,Mode,Pull,Speed; } GPIO_InitTypeDef;
typedef unsigned IRQn_Type;
typedef struct { uint32_t ISER[2]; } TestNvic;
static USART_TypeDef usart2,usart3;
static GPIO_TypeDef gpioA={.id=0},gpioB={.id=1};
static TestRcc rcc={.APB2ENR=(1U<<3U)};
static bool force_pb9_low;
#define RCC (&rcc)
#define RCC_APB2ENR_IOPBEN (1U<<3U)
static TestNvic nvic;
UART_HandleTypeDef huart2={.Instance=&usart2},huart3={.Instance=&usart3};
#define USART2 (&usart2)
#define USART3 (&usart3)
#define GPIOA (&gpioA)
#define GPIOB (&gpioB)
#define GPIO_PIN_0 (1U)
#define GPIO_PIN_1 (1U<<1U)
#define NVIC (&nvic)
#define GPIO_PIN_2 (1U<<2U)
#define GPIO_PIN_3 (1U<<3U)
#define GPIO_PIN_8 (1U<<8U)
#define GPIO_PIN_9 (1U<<9U)
#define GPIO_PIN_10 (1U<<10U)
#define GPIO_PIN_11 (1U<<11U)
#define GPIO_MODE_INPUT 0U
#define GPIO_MODE_AF_PP 1U
#define GPIO_MODE_ANALOG 2U
#define GPIO_MODE_OUTPUT_PP 3U
#define GPIO_NOPULL 0U
#define GPIO_PULLUP 1U
#define GPIO_SPEED_FREQ_HIGH 1U
#define GPIO_SPEED_FREQ_LOW 0U
#define GPIO_PIN_SET 1U
#define GPIO_PIN_RESET 0U
#define UART_FLAG_TC 1U
#define UART_FLAG_RXNE 2U
#define HAL_UART_STATE_BUSY_RX 1U
#define HAL_OK 0U
#define HAL_BUSY 2U
#define USART1_IRQn 37U
#define USART2_IRQn 38U
#define USART3_IRQn 39U
#define RESET 0U
#define __HAL_UART_CLEAR_OREFLAG(u) ((void)(u))
#define __HAL_UART_FLUSH_DRREGISTER(u) ((u)->Instance->SR&=~UART_FLAG_RXNE)
#define __HAL_UART_GET_FLAG(u,f) ((u)->Instance->SR&(f))
#define __HAL_UART_DISABLE(u) ((u)->Instance->CR1=0U)
static uint32_t irqMask;
static unsigned modes[2][16],pulls[2][16],pb1,pb8,pb9,receiveCalls,sinks;
static unsigned powerWritePin[128],powerWriteValue[128],powerWriteCount;
static unsigned hal_tx_result,tx_calls;
static uint8_t tx_bytes[64];
static unsigned tx_length;
static uint32_t __get_PRIMASK(void) { return irqMask; }
static void __set_PRIMASK(uint32_t value) { irqMask=value; }
static void __disable_irq(void) { irqMask=1U; }
#ifdef TEST_BLE_UART
static void __enable_irq(void) { irqMask=0U; }
#endif
static unsigned HAL_UART_Init(UART_HandleTypeDef *u) { u->Instance->CR1=1U; u->Instance->SR=UART_FLAG_TC; return HAL_OK; }
static unsigned HAL_UART_Abort(UART_HandleTypeDef *u) { u->RxState=u->gState=0U; return HAL_OK; }
static unsigned HAL_UART_Receive_IT(UART_HandleTypeDef *u,uint8_t *p,unsigned n) { (void)p; (void)n; u->RxState=HAL_UART_STATE_BUSY_RX; ++receiveCalls; return HAL_OK; }
static unsigned HAL_UART_Transmit_IT(UART_HandleTypeDef *u,uint8_t *p,unsigned n) {
    if(hal_tx_result!=HAL_OK) { return hal_tx_result; }
    ++tx_calls; tx_length=n; memcpy(tx_bytes,p,n<sizeof(tx_bytes)?n:sizeof(tx_bytes));
    u->TxXferCount=(uint16_t)n; u->gState=0x21U;
    u->Instance->SR&=~UART_FLAG_TC; return HAL_OK;
}
static uint32_t HAL_GetTick(void) { return 0U; }
static void HAL_GPIO_Init(GPIO_TypeDef *p,GPIO_InitTypeDef const *g) {
    unsigned i; for(i=0;i<16U;++i) { if(g->Pin&(1U<<i)) {
        modes[p->id][i]=g->Mode; pulls[p->id][i]=g->Pull;
        {
            unsigned shift=(i%8U)*4U;
            uint32_t *reg=i>=8U?&p->CRH:&p->CRL;
            unsigned cfg=g->Mode==GPIO_MODE_OUTPUT_PP?2U:g->Mode==GPIO_MODE_AF_PP?11U:g->Mode==GPIO_MODE_INPUT?4U:0U;
            *reg=(*reg&~(15U<<shift))|(cfg<<shift);
        }
    } }
}
static void HAL_GPIO_WritePin(GPIO_TypeDef *p,uint32_t pin,unsigned value) {
    if(value) { p->ODR|=pin; p->IDR|=pin; } else { p->ODR&=~pin; p->IDR&=~pin; }
    if(p==GPIOB && force_pb9_low) { p->IDR&=~GPIO_PIN_9; }
    if(p==GPIOB && pin==GPIO_PIN_1) { pb1=value; }
    if(p==GPIOB && (pin==GPIO_PIN_8 || pin==GPIO_PIN_9)) {
        if(powerWriteCount>=128U) { abort(); }
        powerWritePin[powerWriteCount]=pin; powerWriteValue[powerWriteCount++]=value;
        if(pin==GPIO_PIN_8) { pb8=value; } else { pb9=value; }
    }
}
#ifdef TEST_BLE_UART
#include "../../bsp/bsp_ble_uart.c"
#else
#include "../../bsp/bsp_modem_uart.c"
#endif
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"UART FAIL %d: %s\n",__LINE__,#x); exit(1); } } while(0)
static void sink(void) { ++sinks; }
#ifdef TEST_BLE_UART
int main(void) {
    BlePort p={0}; uint8_t byte=42U,out; unsigned rx;
    (void)nvic; (void)pb8; (void)pb9;
    (void)rcc;
    (void)afio;
    modes[1][0]=99U; modes[1][8]=98U; modes[1][9]=97U;
    BSP_bleUartSetSink(&sink); BSP_bleUartInit(&p,BSP_UART_2);
    CHECK(pb1 && l_enabled && modes[0][2]==GPIO_MODE_AF_PP && modes[0][3]==GPIO_MODE_INPUT);
    CHECK(p.write(p.context,&byte,1U)==BLE_PORT_OK && !BSP_bleTryPowerOff(false));
    usart2.SR|=UART_FLAG_TC; BSP_bleUartTxComplete(); CHECK(BSP_bleUartIdle());
    l_rxByte=9U; BSP_bleUartRxComplete(); CHECK(sinks==1U && !BSP_bleTryPowerOff(false));
    CHECK(p.read(p.context,&out,1U)==1U && out==9U);
    irqMask=1U; CHECK(BSP_bleTryPowerOff(false) && irqMask==1U); irqMask=0U;
    CHECK(!pb1 && !l_enabled && !usart2.CR1 && modes[0][2]==GPIO_MODE_ANALOG && modes[0][3]==GPIO_MODE_ANALOG);
    CHECK(pulls[0][2]==GPIO_NOPULL && pulls[0][3]==GPIO_NOPULL);
    rx=receiveCalls; BSP_bleUartRxComplete(); BSP_bleUartError(); BSP_bleUartTxComplete();
    CHECK(rx==receiveCalls && !BSP_bleUartIsInstance(BSP_UART_2));
    CHECK(p.read(p.context,&out,1U)==0U && p.write(p.context,&byte,1U)==BLE_PORT_ERROR);
    puts("PASS real BLE UART: TX/RX drain, PB1 off, high impedance, IRQ mask and disabled callbacks");
    usart2.SR|=UART_FLAG_RXNE; BSP_bleUartInit(&p,BSP_UART_2);
    CHECK(pb1 && BSP_bleUartIsInstance(BSP_UART_2) && !(usart2.SR&UART_FLAG_RXNE));
    CHECK(modes[0][2]==GPIO_MODE_AF_PP && pulls[0][3]==GPIO_PULLUP);
    l_rxByte=11U; BSP_bleUartRxComplete(); CHECK(sinks==2U && p.read(p.context,&out,1U)==1U && out==11U);
    CHECK(p.write(p.context,&byte,1U)==BLE_PORT_OK && BSP_bleTryPowerOff(true));
    CHECK(!pb1 && l_txHead==l_txTail && modes[1][0]==99U && modes[1][8]==98U && modes[1][9]==97U);
    puts("PASS real BLE UART: power/AF/baud/RX and sink restored; PB0 and 4G controls untouched");
    puts("BLE UART power tests: 2 groups passed"); return 0;
}
#else
int main(void) {
    (void)pb1;
    ModemPort p={0}; unsigned rx; uint8_t byte=42U,out=0U;
    BSP_modemUartSetSink(&sink); BSP_modemUartInit(&p,BSP_UART_3);
    CHECK(APP_CFG_MODEM_CORE_EN_ENABLE && !pb8 && modes[1][8]==GPIO_MODE_OUTPUT_PP);
    CHECK(powerWriteCount==2U && powerWritePin[0]==GPIO_PIN_9 && powerWriteValue[0]==GPIO_PIN_SET);
    CHECK(powerWritePin[1]==GPIO_PIN_8 && powerWriteValue[1]==GPIO_PIN_RESET);
    CHECK(pb9 && l_enabled && modes[1][10]==GPIO_MODE_AF_PP && modes[1][11]==GPIO_MODE_INPUT && pulls[1][11]==GPIO_PULLUP);
    {
        BspModemPowerDiag d; uint32_t crh=gpioB.CRH,odr=gpioB.ODR,idr=gpioB.IDR;
        BSP_modemPowerDiag(0); BSP_modemPowerDiag(&d);
        CHECK(d.clock_enabled && (d.crh&255U)==0x22U && d.odr==odr && d.idr==idr);
        CHECK(gpioB.CRH==crh && gpioB.ODR==odr && gpioB.IDR==idr && powerWriteCount==2U);
        force_pb9_low=true; gpioB.IDR&=~GPIO_PIN_9; BSP_modemPowerDiag(&d);
        CHECK((d.odr&GPIO_PIN_9)!=0U && (d.idr&GPIO_PIN_9)==0U && (d.crh&255U)==0x22U);
        rcc.APB2ENR=0U; BSP_modemPowerDiag(&d); CHECK(!d.clock_enabled && !d.crh && !d.odr && !d.idr);
        rcc.APB2ENR=RCC_APB2ENR_IOPBEN; force_pb9_low=false; gpioB.IDR=idr;
        gpioB.CRH=(crh&~0xF0U)|0x40U; BSP_modemPowerDiag(&d); CHECK(((d.crh>>4U)&15U)==4U);
        gpioB.CRH=crh;
        puts("PASS read-only power GPIO diagnosis: output/pad disagreement, changed mode and disabled clock");
    }
    CHECK(p.write(p.context,&byte,1U)==MODEM_PORT_OK && !BSP_modemTryPowerOff(false));
    CHECK(!pb8 && pb9 && powerWriteCount==2U);
    usart3.SR|=UART_FLAG_TC; BSP_modemUartTxComplete(); CHECK(BSP_modemUartIdle());
    l_rxByte=9U; BSP_modemUartRxComplete(); CHECK(sinks==1U && !BSP_modemTryPowerOff(false));
    CHECK(!pb8 && pb9 && powerWriteCount==2U);
    CHECK(p.read(p.context,&out,1U)==1U && out==9U);
    irqMask=1U; CHECK(BSP_modemTryPowerOff(false) && irqMask==1U); irqMask=0U;
    CHECK(pb8 && powerWritePin[powerWriteCount-2U]==GPIO_PIN_8 && powerWriteValue[powerWriteCount-2U]==GPIO_PIN_SET);
    CHECK(powerWritePin[powerWriteCount-1U]==GPIO_PIN_9 && powerWriteValue[powerWriteCount-1U]==GPIO_PIN_RESET);
    CHECK(!pb9 && !l_enabled && !usart3.CR1 && modes[1][10]==GPIO_MODE_ANALOG && modes[1][11]==GPIO_MODE_ANALOG);
    CHECK(pulls[1][10]==GPIO_NOPULL && pulls[1][11]==GPIO_NOPULL);
    rx=receiveCalls; BSP_modemUartRxComplete(); BSP_modemUartError(); BSP_modemUartTxComplete();
    CHECK(rx==receiveCalls && !BSP_modemUartIsInstance(BSP_UART_3) && p.read(p.context,&out,1U)==0U);
    CHECK(p.write(p.context,&byte,1U)==MODEM_PORT_ERROR);
    puts("PASS real UART: TX/RX drain, no early EN change, PB8 high before PB9 off, atomic mask and high-impedance UART");
    usart3.SR|=UART_FLAG_RXNE;
    BSP_modemUartInit(&p,BSP_UART_3); CHECK(pb9 && l_enabled && BSP_modemUartIsInstance(BSP_UART_3));
    CHECK(!pb8 && powerWritePin[powerWriteCount-2U]==GPIO_PIN_9 && powerWritePin[powerWriteCount-1U]==GPIO_PIN_8);
    CHECK((usart3.SR&UART_FLAG_RXNE)==0U);
    CHECK(modes[1][10]==GPIO_MODE_AF_PP && modes[1][11]==GPIO_MODE_INPUT && pulls[1][11]==GPIO_PULLUP);
    l_rxByte=11U; BSP_modemUartRxComplete(); CHECK(sinks==2U && p.read(p.context,&out,1U)==1U && out==11U);
    CHECK(p.write(p.context,&byte,1U)==MODEM_PORT_OK); CHECK(BSP_modemTryPowerOff(true));
    CHECK(l_txHead==l_txTail && !l_txBusy && !pb9 && pb8 && modes[0][2]==0U && modes[0][3]==0U);
    puts("PASS real UART: PB9 on before active-low PB8 EN, AF/baud/RX and sink restored; forced off preserves BLE pins");
    {
        BspModemTxDiag d; uint8_t const at[]={0x41U,0x54U,0x0DU,0x0AU}; unsigned calls=tx_calls;
        BSP_modemUartInit(&p,BSP_UART_3); BSP_modemTxDiag(0);
        hal_tx_result=HAL_BUSY; irqMask=1U;
        CHECK(p.write(p.context,at,sizeof(at))==MODEM_PORT_OK && irqMask==1U);
        BSP_modemTxDiag(&d); CHECK(irqMask==1U);
        CHECK(d.put==4U && !d.started && !d.done && d.queued==4U && !d.busy && d.last_status==HAL_BUSY && d.start_errors==1U);
        CHECK(d.tx_cfg==0xBU && !d.remap && tx_calls==calls);
        irqMask=0U; hal_tx_result=HAL_OK; (void)p.read(p.context,&out,0U);
        BSP_modemTxDiag(&d);
        CHECK(d.put==4U && d.started==4U && !d.done && d.queued==4U && d.busy && d.hal_left==4U);
        CHECK(tx_length==4U && !memcmp(tx_bytes,at,4U));
        huart3.TxXferCount=0U; huart3.gState=0x20U; usart3.SR|=UART_FLAG_TC; BSP_modemUartTxComplete();
        BSP_modemTxDiag(&d); CHECK(d.done==4U && !d.queued && !d.busy && !d.hal_left);
        BSP_modemUartTxComplete(); BSP_modemTxDiag(&d); CHECK(d.done==4U && !d.queued);
        afio.MAPR=0x10U; BSP_modemTxDiag(&d); CHECK(d.remap==1U); afio.MAPR=0U;
        puts("PASS real UART: HAL_BUSY retains exact AT CRLF, periodic retry without a new write, TC counts and IRQ mask");
        BSP_modemUartInit(&p,BSP_UART_3); l_txHead=l_txTail=APP_CFG_MODEM_TX_RING_SIZE-2U;
        CHECK(p.write(p.context,at,4U)==MODEM_PORT_OK && tx_length==2U && !memcmp(tx_bytes,at,2U));
        huart3.TxXferCount=0U; BSP_modemUartTxComplete();
        CHECK(tx_length==2U && !memcmp(tx_bytes,at+2U,2U));
        BSP_modemTxDiag(&d); CHECK(d.put==4U && d.started==4U && d.done==2U && d.queued==2U);
        huart3.TxXferCount=0U; BSP_modemUartTxComplete(); BSP_modemTxDiag(&d); CHECK(d.done==4U && !d.queued);
        CHECK(BSP_modemTryPowerOff(true)); (void)p.read(p.context,&out,0U);
        BSP_modemTxDiag(&d); CHECK(d.put==4U && d.done==4U && !d.busy);
        puts("PASS real UART: exact AT bytes survive ring wrap; disabled port cannot restart TX");
    }
    puts("modem UART power tests: 5 groups passed"); return 0;
}
#endif
