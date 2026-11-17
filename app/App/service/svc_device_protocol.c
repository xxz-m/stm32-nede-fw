/** @file svc_device_protocol.c
 * @brief Service 层 V0.4 线上协议及准入计算，独立 App / F103C8 / QV。
 */
#include "svc_device_protocol.h"
#include "svc_accel_stream.h"

static const uint32_t l_baud[] = {9600U, 115200U, 256000U, 460800U};

/** @brief 显式解码小端字段，避免依赖指针对齐。 */
static uint16_t readU16(const uint8_t *data)
{
    return (uint16_t)((uint16_t)data[0] | (uint16_t)data[1] << 8);
}

/** @brief 在指定帧尾追加小端 CRC。 */
static void appendCrc(uint8_t *data, uint16_t payload)
{
    uint16_t crc = SVC_AccelStream_Crc16(data, payload);
    data[payload] = (uint8_t)crc;
    data[payload + 1U] = (uint8_t)(crc >> 8);
}

/** @brief 返回手册档位对应的 bps。 */
uint32_t SVC_Device_Baud(uint8_t baudCode)
{
    return baudCode < sizeof(l_baud) / sizeof(l_baud[0]) ? l_baud[baudCode] : 0U;
}

/** @brief 发现地址不允许存作设备地址，芯片量程及高通拒绝保留值。 */
bool SVC_Device_ConfigValid(const SvcDeviceConfig *config)
{
    return config->address && SVC_Device_Baud(config->baudCode) &&
           (config->range == 2U || config->range == 4U || config->range == 8U) &&
           config->hpf <= 6U;
}

/** @brief 解析一个空闲封段，只接受对应帧型的完整长度和 CRC。 */
SvcDeviceCommand SVC_Device_Parse(const uint8_t *data, uint16_t size, uint8_t address,
                                  SvcDeviceRequest *request)
{
    if ((size != SVC_DEVICE_CONFIG_BYTES && size != SVC_DEVICE_START_BYTES &&
         size != SVC_DEVICE_ARM_BYTES) ||
        SVC_AccelStream_Crc16(data, size - 2U) != readU16(data + size - 2U))
    {
        return SVC_DEVICE_INVALID;
    }
    if (size == SVC_DEVICE_ARM_BYTES)
    {
        if (data[0] != address || data[1] != 3U || data[2] != 4U)
        {
            return SVC_DEVICE_INVALID;
        }
        request->hz = readU16(data + 3);
        request->groups = data[5];
        request->axes = data[6];
        request->thresholdMg = readU16(data + 7);
        request->hits = data[9];
        request->durationSeconds = readU16(data + 10);
        return SVC_DEVICE_ARM;
    }
    if (size == SVC_DEVICE_START_BYTES)
    {
        if (data[0] != address || data[1] != 3U || data[2] != 0U)
        {
            return SVC_DEVICE_INVALID;
        }
        request->hz = readU16(data + 3);
        request->total = readU16(data + 5) | (uint32_t)readU16(data + 7) << 16;
        request->groups = data[9];
        return SVC_DEVICE_START;
    }
    if (data[1] == 2U && data[2] == 0U && data[3] == 0U)
    {
        if (data[0] == 2U)
        {
            if (data[4] == 0U)
            {
                return SVC_DEVICE_DISCOVER;
            }
            return data[4] == address ? SVC_DEVICE_INFO : SVC_DEVICE_INVALID;
        }
        if (data[0] == 1U && data[4])
        {
            request->value = data[4];
            return SVC_DEVICE_SET_ADDRESS;
        }
    }
    if (data[0] != address)
    {
        return SVC_DEVICE_INVALID;
    }
    request->reg = readU16(data + 1);
    request->value = readU16(data + 3);
    if (request->reg == SVC_DEVICE_REG_RESET)
    {
        return request->value == 1U ? SVC_DEVICE_RESET : SVC_DEVICE_INVALID;
    }
    if (request->reg == SVC_DEVICE_REG_BAUD || request->reg == SVC_DEVICE_REG_RANGE ||
        request->reg == SVC_DEVICE_REG_HPF)
    {
        return SVC_DEVICE_WRITE;
    }
    return SVC_DEVICE_INVALID;
}

/** @brief 发现回复与主动/查询信息帧统一按当前配置生成。 */
void SVC_Device_Report(uint8_t *out, const SvcDeviceConfig *config, bool discovery)
{
    out[0] = discovery ? 2U : config->address;
    out[1] = discovery ? 2U : 0x43U;
    out[2] = discovery ? 0U : config->baudCode;
    out[3] = discovery ? 0U : config->range;
    out[4] = discovery ? config->address : config->hpf;
    appendCrc(out, 5U);
}

/** @brief 错误帧只用于采集请求准入，和波形帧按第三字节区分。 */
void SVC_Device_Error(uint8_t *out, uint8_t address, uint8_t error, uint16_t limit)
{
    out[0] = address;
    out[1] = 3U;
    out[2] = 2U;
    out[3] = error;
    out[4] = (uint8_t)limit;
    out[5] = (uint8_t)(limit >> 8);
    appendCrc(out, 6U);
}

/** @brief 监听状态与采集错误使用不同的子命令，主机可按固定长度解析。 */
void SVC_Device_MonitorStatus(uint8_t *out, uint8_t address, uint8_t status)
{
    out[0] = address;
    out[1] = 3U;
    out[2] = 5U;
    out[3] = status;
    appendCrc(out, 4U);
}

/** @brief 先核对 85% 单机带宽与档位上限，再匹配实际的 ADXL355 ODR。 */
uint8_t SVC_Device_CheckStart(const SvcDeviceRequest *request, uint8_t baudCode,
                              uint8_t *odr, uint16_t *limit)
{
    static const uint16_t caps[] = {40U, 500U, 1000U, 2000U};
    /* 低于125 Hz时，协议整数是名义档号，时间戳使用硬件档位实际周期。 */
    static const uint16_t rates[] = {2000U, 1000U, 500U, 250U, 125U, 63U, 31U, 16U, 8U, 4U};
    *limit = 0;
    if (!request->hz || !request->groups || request->groups > APP_CFG_DEVICE_FRAME_MAX_GROUPS ||
        baudCode >= sizeof(caps) / sizeof(caps[0]))
    {
        return 2U;
    }
    uint32_t frameBits = 10U * (5U + APP_CFG_STREAM_SAMPLE_BYTES * request->groups);
    uint32_t wireLimit = 85U * l_baud[baudCode] * request->groups / (100U * frameBits);
    uint16_t allowed = wireLimit < caps[baudCode] ? (uint16_t)wireLimit : caps[baudCode];
    if (request->hz > allowed)
    {
        *limit = allowed;
        return 1U;
    }
    for (uint8_t index = 0; index < sizeof(rates) / sizeof(rates[0]); ++index)
    {
        if (rates[index] == request->hz)
        {
            *odr = index + ADXL355_ODR_2000;
            return 0U;
        }
    }
    return 3U;
}
