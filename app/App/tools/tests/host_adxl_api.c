/** @file host_adxl_api.c
 * @brief 公共驱动API测试接线；使用真实库及真实DMA BSP，模拟仅位于总线响应层。
 */
#include "drv_adxl355.h"
#include "bsp.h"
#include "svc_accel_format.h"
#include <string.h>
#define API __declspec(dllexport)
void host_reset(void); void host_sensor_present(int present);
void Host_addTime(uint32_t ms); int HostSpi_pump(void);
static DrvAdxl355 device;
API void host_api_init(void)
{
    host_reset(); host_sensor_present(1); DRV_Adxl355_Init(&device,BSP_uptimeMs());
    DRV_Adxl355_AutoRead(&device,false);
}
API int host_api_step(uint32_t ms)
{
    Host_addTime(ms);
    for (unsigned i=0;i<64;++i) {
        int code=DRV_Adxl355_Step(&device,BSP_uptimeMs());
        if (code) return code;
        if (!HostSpi_pump()) break;
    }
    return 0;
}
API int host_api_request(unsigned kind,int a,int b,int c)
{
    switch (kind) {
    case 1: return DRV_Adxl355_SetRange(&device,(DrvAccelRange)a);
    case 2: return DRV_Adxl355_SetFilter(&device,(DrvAccelOdr)a,(DrvAccelHpf)b);
    case 3: return DRV_Adxl355_SetHighPass(&device,(DrvAccelHpf)a);
    case 4: return DRV_Adxl355_SetFifoWatermark(&device,(uint8_t)a);
    case 5: return DRV_Adxl355_SetInterrupts(&device,(uint8_t)a,b!=0);
    case 6: return DRV_Adxl355_SetActivity(&device,(uint8_t)a,(uint16_t)b,(uint8_t)c);
    case 7: return DRV_Adxl355_SetOffsets(&device,(int16_t)a,(int16_t)b,(int16_t)c);
    case 8: return DRV_Adxl355_SetPower(&device,a!=0,b!=0,c!=0);
    case 9: return DRV_Adxl355_SetSync(&device,(DrvAccelSync)a);
    case 10: return DRV_Adxl355_SetSelfTest(&device,(DrvAccelSelfTest)a);
    case 11: return DRV_Adxl355_ReadSample(&device);
    case 12: return DRV_Adxl355_ReadTemperature(&device);
    case 13: return DRV_Adxl355_ReadStatus(&device);
    case 14: return DRV_Adxl355_ReadFifo(&device,(uint8_t)a);
    case 15: return DRV_Adxl355_SoftReset(&device);
    case 16: return DRV_Adxl355_ReadRegisters(&device,(uint8_t)a,(uint16_t)b);
    case 17: { uint8_t v=(uint8_t)b; return DRV_Adxl355_WriteRegisters(&device,(uint8_t)a,&v,1); }
    case 18: return DRV_Adxl355_ReadIdentity(&device);
    default: return DRV_API_ARGUMENT;
    }
}
API int host_api_take(uint8_t *out,uint32_t *meta)
{
    DrvAdxl355Result result;
    if (!DRV_Adxl355_TakeResult(&device,&result)) return INT32_MIN;
    memcpy(out,result.data,result.size); meta[0]=result.size; meta[1]=result.operation;
    meta[2]=result.status; meta[3]=result.fifoEntries; meta[4]=result.ms; meta[5]=result.fifoRemaining; return result.code;
}
API int host_api_ready(void) { return device.ready; }
API int host_fifo_decode(const uint8_t *bytes,uint16_t size,int32_t *out)
{
    DrvAccelSample samples[APP_CFG_ACCEL_FIFO_FRAMES]; uint8_t count=0;
    int code=DRV_Adxl355_FifoDecode(bytes,size,samples,APP_CFG_ACCEL_FIFO_FRAMES,&count);
    out[0]=count;
    for (unsigned i=0;i<count;++i) { out[1+i*3]=samples[i].x; out[2+i*3]=samples[i].y; out[3+i*3]=samples[i].z; }
    return code;
}
API void host_api_reinitialize(void) { DRV_Adxl355_Reinitialize(&device,BSP_uptimeMs()); }

API int host_api_config(uint8_t *out)
{
    DrvAdxl355Config c; int code=DRV_Adxl355_GetConfig(&device,&c);
    if (!code) { out[0]=c.range; out[1]=c.odr; out[2]=c.hpf; out[3]=c.watermark; }
    return code;
}

API uint32_t host_api_last_sample(void) { return device.lastSample; }
API uint32_t host_format_range(int32_t raw,uint8_t range,char *out)
{
    DrvAccelSample sample={raw,0,0,0};
    return (uint32_t)SVC_Accel_FormatRange(out,192,&sample,1,range);
}
