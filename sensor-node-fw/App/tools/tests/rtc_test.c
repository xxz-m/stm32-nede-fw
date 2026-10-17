/* 主机测试：以寄存器替身执行真实BSP RTC代码；不证明晶振电气或硬件精度。 */
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
/* 跳过HAL头主体，仅替换外设地址；位定义对应STM32F103 CMSIS，固件不使用本替身。 */
#define __STM32F1xx_HAL_H
typedef struct { volatile uint32_t APB1ENR,BDCR; } RccMock;
typedef struct { volatile uint32_t CR; } PwrMock;
typedef struct { volatile uint32_t CRL,CNTH,CNTL,DIVH,DIVL,PRLH,PRLL; } RtcMock;
typedef struct { volatile uint32_t DR1,DR2; } BkpMock;
static RccMock rcc;
static PwrMock pwr;
static RtcMock rtc;
static BkpMock bkp;
#define RCC (&rcc)
#define PWR (&pwr)
#define RTC (&rtc)
#define BKP (&bkp)
#define RCC_APB1ENR_PWREN 0x10000000U
#define RCC_APB1ENR_BKPEN 0x08000000U
#define PWR_CR_DBP 0x100U
#define RCC_BDCR_LSEON 1U
#define RCC_BDCR_LSERDY 2U
#define RCC_BDCR_RTCSEL 0x300U
#define RCC_BDCR_RTCSEL_LSE 0x100U
#define RCC_BDCR_RTCEN 0x8000U
#define RTC_CRL_RSF 8U
#define RTC_CRL_CNF 16U
#define RTC_CRL_RTOFF 32U
#include "../../bsp/bsp_rtc.c"
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"RTC FAIL line %d: %s\n",__LINE__,#x); exit(1); } } while(0)
int main(void) {
    uint64_t out,time=1791865200123ULL; uint32_t counter;
    BSP_rtcInit(); BSP_rtcProcess(); CHECK((rcc.BDCR&RCC_BDCR_RTCEN)==0 && !BSP_rtcNowMs(&out));
    rcc.BDCR|=RCC_BDCR_LSERDY; BSP_rtcProcess(); CHECK((rcc.BDCR&RCC_BDCR_RTCEN)!=0);
    CHECK(!BSP_rtcSetMs(time)); rtc.CRL=RTC_CRL_RSF|RTC_CRL_RTOFF; BSP_rtcProcess(); CHECK(!BSP_rtcNowMs(&out));
    puts("PASS nonblocking LSE/RTC synchronization and invalid cold-start time");
    CHECK(BSP_rtcSetMs(time)); rtc.CRL&=~RTC_CRL_RTOFF; CHECK(!BSP_rtcNowMs(&out));
    rtc.CRL|=RTC_CRL_RTOFF; rtc.DIVL=32767; CHECK(BSP_rtcNowMs(&out) && out==time);
    rtc.DIVL=16383; CHECK(BSP_rtcNowMs(&out) && out==time+500U);
    counter=(rtc.CNTH<<16U)|rtc.CNTL; ++counter; rtc.CNTH=counter>>16U; rtc.CNTL=counter&65535U; rtc.DIVL=32767;
    CHECK(BSP_rtcNowMs(&out) && out==time+1000U);
    CHECK(!BSP_rtcSetMs(0U) && !BSP_rtcSetMs(APP_CFG_TIME_MAX_MS));
    CHECK(BSP_rtcNowMs(&out) && out==time+1000U);
    rtc.CRL&=~RTC_CRL_RTOFF; CHECK(!BSP_rtcSetMs(time)); rtc.CRL|=RTC_CRL_RTOFF;
    puts("PASS UTC millisecond offset/divider, second progression, range/busy rejection without overwrite");
    BSP_rtcInit(); BSP_rtcProcess(); rtc.CRL|=RTC_CRL_RSF; BSP_rtcProcess();
    CHECK(BSP_rtcNowMs(&out) && out==time+1000U);
    bkp.DR1=0U; CHECK(!BSP_rtcNowMs(&out));
    puts("PASS warm-reset clock retention and lost-VBAT invalidation");
    puts("rtc tests: 3 groups passed"); return 0;
}
