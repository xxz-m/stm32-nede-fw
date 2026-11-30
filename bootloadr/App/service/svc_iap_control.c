/** @file svc_iap_control.c
 * @brief Service 层 IAP485 帧校验及只读配置解析；STM32F103C8，裸机。
 */
#include "svc_iap_control.h"

/** @brief 读取两个低字节在前的协议字节。 */
static uint16_t readU16(const uint8_t *data)
{
    return (uint16_t)((uint16_t)data[0] | ((uint16_t)data[1] << 8U));
}

/** @brief 按用户手册第 7 节计算 CRC16/MODBUS。 */
static uint16_t crc16(const uint8_t *data, uint8_t size)
{
    uint16_t crc = 0xFFFFU;
    for (uint8_t index = 0U; index < size; ++index) {
        crc ^= data[index];
        for (uint8_t bit = 0U; bit < 8U; ++bit) {
            uint16_t feedback = (crc & 1U) ? 0xA001U : 0U;
            crc = (uint16_t)((crc >> 1U) ^ feedback);
        }
    }
    return crc;
}

/** @brief 与 App 的 SCL3300 双页记录一致，拒绝半写和不支持的配置。 */
static int configValid(const uint8_t *record)
{
    if (!record || readU16(record) != 0x3301U || readU16(record + 10U) != 0xA55AU ||
        readU16(record + 8U) != crc16(record, 8U) || record[4] == 0U || record[5] > 3U) {
        return 0;
    }
    uint8_t mode = record[6];
    uint8_t lowPass = record[7];
    return ((mode == 0U || mode == 2U) && lowPass <= 6U) ||
           ((mode == 4U || mode == 8U) && lowPass <= 2U);
}

uint8_t SVC_IapAddress(const uint8_t *first, const uint8_t *second, uint8_t fallback)
{
    int firstValid = configValid(first);
    if (configValid(second)) {
        if (!firstValid) {
            return second[4];
        }
        uint16_t delta = (uint16_t)(readU16(second + 2U) - readU16(first + 2U));
        if (delta != 0U && delta < 0x8000U) {
            return second[4];
        }
    }
    return firstValid ? first[4] : fallback;
}

uint8_t SVC_IapCommand(const uint8_t *frame, uint8_t address)
{
    if (frame[0] != address || frame[1] != SVC_IAP_GROUP ||
        frame[2] < SVC_IAP_ENTER || frame[2] > SVC_IAP_INFO ||
        readU16(frame + 3U) != crc16(frame, 3U)) {
        return 0U;
    }
    return frame[2];
}

uint8_t SVC_IapFinishFrame(uint8_t *frame, uint8_t size)
{
    uint16_t crc = crc16(frame, size);
    frame[size] = (uint8_t)crc;
    frame[size + 1U] = (uint8_t)(crc >> 8U);
    return (uint8_t)(size + 2U);
}

void SVC_IapWriteU32(uint8_t *out, uint32_t value)
{
    for (uint8_t i = 0U; i < 4U; ++i) {
        out[i] = (uint8_t)(value >> (8U * i));
    }
}
