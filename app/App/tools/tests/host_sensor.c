/** @file host_sensor.c
 * @brief 测试端只模拟DMA寄存器与ADXL355总线响应，不复制生产DMA/驱动算法。
 */
#include "bsp_internal.h"
#include "drv_adxl355.h"
#include <string.h>
#define API __declspec(dllexport)
static SPI_TypeDef spi;
SPI_HandleTypeDef hspi1={&spi};
GPIO_TypeDef host_gpio_a={0},host_gpio_b={1};
DMA_Channel_TypeDef host_dma_ch2,host_dma_ch3;
DMA_TypeDef host_dma1;
static uint8_t sensor_regs[128],spi_trace[512],fifo_data[288],factory[5];
static uint32_t spi_trace_size,sensor_tick,fifo_size,fifo_pos;
static int sensor_present,cs_high,drdy,spi_stall,spi_bsy,spi_bad_config,temp_flip,reset_bad,reset_count;
HAL_StatusTypeDef HAL_SPI_Init(SPI_HandleTypeDef *h)
{ h->Instance->CR1=h->Instance->CR2=0; h->Instance->SR=SPI_SR_TXE; return HAL_OK; }
void HAL_GPIO_WritePin(GPIO_TypeDef *gpio,uint16_t pin,GPIO_PinState value)
{ (void)gpio; (void)pin; cs_high=value; }
GPIO_PinState HAL_GPIO_ReadPin(GPIO_TypeDef *gpio,uint16_t pin)
{ (void)gpio; (void)pin; return drdy?GPIO_PIN_SET:GPIO_PIN_RESET; }
static void resetSensor(void)
{
    memset(sensor_regs+0x1E,0,0x11); sensor_regs[0x27]=1; sensor_regs[0x29]=96;
    sensor_regs[0x2C]=0x81; sensor_regs[0x2D]=1; sensor_regs[5]=0;
    memcpy(sensor_regs+0x50,factory,5); ++reset_count;
    if (reset_bad) { sensor_regs[0x50]^=1; if (reset_bad>0) --reset_bad; }
    fifo_size=fifo_pos=0;
}
int HostSpi_pump(void)
{
    if (cs_high || spi_stall || !(spi.CR2&SPI_CR2_RXDMAEN) ||
        !(host_dma_ch2.CCR&DMA_CCR_EN) || !(host_dma_ch3.CCR&DMA_CCR_EN)) return 0;
    host_dma1.ISR &= ~host_dma1.IFCR; host_dma1.IFCR=0;
    uint8_t *rx=(uint8_t *)host_dma_ch2.CMAR;
    const uint8_t *tx=(const uint8_t *)host_dma_ch3.CMAR;
    unsigned size=host_dma_ch2.CNDTR; uint8_t command=tx[0],address=command>>1;
    bool read=(command&1U)!=0;
    if (spi_trace_size<sizeof(spi_trace)) spi_trace[spi_trace_size++]=command;
    rx[0]=0;
    if (read && address==4) sensor_regs[4]=(uint8_t)((sensor_regs[4]&~2U)|((sensor_regs[5]>=sensor_regs[0x29])?2U:0U));
    for (unsigned i=1;i<size;++i) {
        unsigned a=address+i-1U;
        if (read) {
            if (address==ADXL355_REG_FIFO_DATA) rx[i]=fifo_pos<fifo_size?fifo_data[fifo_pos++]:2;
            else rx[i]=sensor_present && a<sizeof(sensor_regs)?sensor_regs[a]:0xFF;
        } else if (sensor_present && a<sizeof(sensor_regs) && !(spi_bad_config && a==0x28)) {
            sensor_regs[a]=tx[i];
            if (a==0x2F && tx[i]==0x52) resetSensor();
            if (a==0x2D && (tx[i]&1U)) { fifo_pos=fifo_size=0; sensor_regs[5]=0; }
        }
    }
    if (read && address==0x06 && size==3 && temp_flip) {
        ++sensor_regs[0x06]; sensor_regs[0x06]&=15U; if (temp_flip>0) --temp_flip;
    }
    if (read && address==0x04) sensor_regs[4]&=(uint8_t)~0x0DU;
    if (read && address==0x11) sensor_regs[5]=(uint8_t)((fifo_size-fifo_pos)/3U);
    if (read && (address==0x08 || address==0x11)) drdy=0;
    host_dma_ch2.CNDTR=host_dma_ch3.CNDTR=0;
    spi.SR=SPI_SR_TXE|(spi_bsy?SPI_SR_BSY:0U);
    host_dma1.ISR=DMA_ISR_TCIF2|DMA_ISR_TCIF3; BSP_spiDmaIRQ();
    host_dma1.ISR &= ~host_dma1.IFCR; host_dma1.IFCR=0; return 1;
}
void HostSpi_tick(uint32_t time)
{
    if (sensor_present && !(sensor_regs[0x2D]&1U) && time-sensor_tick>=40) {
        drdy=!(sensor_regs[0x2D]&4U); sensor_regs[4]|=1U; sensor_tick=time;
    }
}
void HostSpi_reset(void)
{
    memset(&spi,0,sizeof(spi)); spi.SR=SPI_SR_TXE; memset(sensor_regs,0,sizeof(sensor_regs));
    memset(&host_dma_ch2,0,sizeof(host_dma_ch2)); memset(&host_dma_ch3,0,sizeof(host_dma_ch3));
    memset(&host_dma1,0,sizeof(host_dma1));
    sensor_present=drdy=spi_stall=spi_bsy=spi_bad_config=temp_flip=reset_bad=reset_count=0;
    sensor_tick=spi_trace_size=fifo_pos=fifo_size=0; cs_high=1;
}
API void host_sensor_present(int present)
{
    sensor_present=present; sensor_regs[0]=0xAD; sensor_regs[1]=0x1D; sensor_regs[2]=0xED; sensor_regs[3]=1;
    sensor_regs[0x2D]=1; sensor_regs[0x29]=96; sensor_regs[0x2C]=0x81; sensor_regs[0x27]=1;
    for (unsigned i=0;i<5;++i) factory[i]=sensor_regs[0x50+i]=(uint8_t)(0x30+i);
}
API void host_sensor_xyz(int32_t x,int32_t y,int32_t z)
{
    int32_t values[]={x,y,z};
    for (unsigned i=0;i<3;++i) {
        uint32_t v=((uint32_t)values[i]&0xFFFFFU)<<4;
        sensor_regs[8+i*3]=(uint8_t)(v>>16); sensor_regs[9+i*3]=(uint8_t)(v>>8); sensor_regs[10+i*3]=(uint8_t)v;
    }
}
API void host_sensor_reg(uint8_t address,uint8_t value) { if (address<128) sensor_regs[address]=value; }
API int host_sensor_reg_get(uint8_t address) { return address<128?sensor_regs[address]:-1; }
API void host_spi_stall(int v) { spi_stall=v; }
API void host_spi_busy(int v) { spi_bsy=v; if (v) spi.SR|=SPI_SR_BSY; else spi.SR&=~SPI_SR_BSY; }
API void host_spi_bad_config(int v) { spi_bad_config=v; }
API void host_spi_error(void) { spi.SR=SPI_SR_OVR; BSP_spiIRQ(); }
API void host_sensor_drdy_disable(void) { drdy=0; sensor_present=0; }
API int host_spi_cs(void) { return cs_high; }
API uint32_t host_spi_trace(uint8_t *out) { memcpy(out,spi_trace,spi_trace_size); return spi_trace_size; }
API int32_t host_decode(const uint8_t *b) { return DRV_Adxl355_Decode(b); }
API int32_t host_microg(int32_t raw,uint8_t range) { return DRV_Adxl355_MicroG(raw,range); }
API int32_t host_temperature(uint16_t raw) { return DRV_Adxl355_TemperatureMilliC(raw); }
API void host_fifo(const uint8_t *bytes,uint32_t size)
{
    if (size>sizeof(fifo_data)) return;
    memcpy(fifo_data,bytes,size); fifo_size=size; fifo_pos=0; sensor_regs[5]=(uint8_t)(size/3U);
}
API void host_temp_flip(int v) { temp_flip=v; }
API void host_reset_bad(int v) { reset_bad=v; }
API int host_sensor_reset_count(void) { return reset_count; }
API void host_dma_error(int tx)
{
    host_dma1.ISR=tx?DMA_ISR_TEIF3:DMA_ISR_TEIF2; BSP_spiDmaIRQ();
    host_dma1.ISR &= ~host_dma1.IFCR; host_dma1.IFCR=0;
}
API void host_dma_done(int tx)
{
    if (tx) host_dma_ch3.CNDTR=0; else host_dma_ch2.CNDTR=0;
    host_dma1.ISR=tx?DMA_ISR_TCIF3:DMA_ISR_TCIF2; BSP_spiDmaIRQ();
    host_dma1.ISR &= ~host_dma1.IFCR; host_dma1.IFCR=0;
}
API int host_spi_start(const uint8_t *bytes,uint16_t size) { return BSP_spiStart(bytes,size); }
API int host_spi_take(uint8_t *out,uint16_t size) { return BSP_spiTake(out,size); }
API void host_spi_cancel(void) { BSP_spiCancel(); }

API void host_sensor_event(void) { drdy=1; sensor_regs[4]|=1U; BSP_accelIRQ(GPIO_PIN_0); }

/* 模拟连续采样应追加FIFO，不能像寄存器测试的host_fifo那样替换未读历史。 */
API void host_fifo_append(const uint8_t *bytes, uint32_t size)
{
    uint32_t remaining = fifo_size - fifo_pos;
    if (size > sizeof(fifo_data)) return;
    if (remaining + size > sizeof(fifo_data)) {
        uint32_t lost = remaining + size - sizeof(fifo_data);
        /* 本测试只追加完整XYZ组，按整组模拟覆盖，并置FIFO_OVR。 */
        memmove(fifo_data, fifo_data + fifo_pos + lost, remaining - lost);
        remaining -= lost; sensor_regs[4] |= 4U;
    } else {
        memmove(fifo_data, fifo_data + fifo_pos, remaining);
    }
    memcpy(fifo_data + remaining, bytes, size);
    fifo_size = remaining + size; fifo_pos = 0;
    sensor_regs[5] = (uint8_t)(fifo_size / 3U);
}
