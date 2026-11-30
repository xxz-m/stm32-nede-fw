/** @file svc_device_store.c
 * @brief 配置掉电保护：先擦备用页，逐半字写入并读回，最后提交有效标志。
 */
#include "svc_device_store.h"

#if APP_CFG_DEVICE_PROTOCOL || APP_CFG_SCL3300_PROTOCOL
#include "bsp.h"

#if APP_CFG_SCL3300_PROTOCOL
#define STORE_MAGIC 0x3301U /**< SCL3300 配置格式版本 1，区分旧加速度传感器记录。 */
#else
#define STORE_MAGIC 0x3551U
#endif
#define STORE_COMMIT 0xA55AU
#define STORE_NO_PAGE 2U
#define STORE_CRC_INDEX 4U
#define STORE_COMMIT_INDEX 5U

/** @brief 按固定小端顺序覆盖格式标识、序号和四个配置字段。 */
static uint16_t recordCrc(const uint16_t *record)
{
    uint8_t bytes[2U * STORE_CRC_INDEX];
    for (unsigned i = 0; i < STORE_CRC_INDEX; ++i)
    {
        bytes[2U * i] = (uint8_t)record[i];
        bytes[2U * i + 1U] = (uint8_t)(record[i] >> 8);
    }
    return SVC_Device_Crc16(bytes, sizeof(bytes));
}

/** @brief 只接受标志、CRC 和业务取值都有效的配置页。 */
static bool readPage(uint8_t page, SvcDeviceConfig *config, uint16_t *sequence)
{
    uint16_t record[SVC_DEVICE_RECORD_WORDS];
    for (uint8_t i = 0; i < SVC_DEVICE_RECORD_WORDS; ++i)
    {
        record[i] = BSP_configFlashRead(page, i);
    }
    if (record[0] != STORE_MAGIC || record[STORE_COMMIT_INDEX] != STORE_COMMIT ||
        record[STORE_CRC_INDEX] != recordCrc(record))
    {
        return false;
    }
    *sequence = record[1];
    config->address = (uint8_t)record[2];
    config->baudCode = (uint8_t)(record[2] >> 8);
#if APP_CFG_SCL3300_PROTOCOL
    config->modeCode = (uint8_t)record[3];
    config->lpCode = (uint8_t)(record[3] >> 8);
    return (config->address != 0U) && (SVC_Device_Baud(config->baudCode) != 0U) &&
           SVC_Device_LpValid(config->lpCode, config->modeCode);
#else
    config->range = (uint8_t)record[3];
    config->hpf = (uint8_t)(record[3] >> 8);
    return SVC_Device_ConfigValid(config);
#endif
}

/** @brief 相邻提交的序号在模 65536 空间内比较，65535 后的 0 较新。 */
void SVC_DeviceStore_Load(SvcDeviceStore *store, SvcDeviceConfig *config)
{
    *store = (SvcDeviceStore){.activePage = STORE_NO_PAGE};
#if APP_CFG_SCL3300_PROTOCOL
    *config = (SvcDeviceConfig){APP_CFG_DEVICE_ADDRESS, APP_CFG_SCL3300_BAUD_CODE, 0x00U, 0x02U};
#else
    *config = (SvcDeviceConfig){APP_CFG_DEVICE_ADDRESS, APP_CFG_DEVICE_BAUD_CODE, 2U,
                                APP_CFG_ACCEL_HPF};
#endif
    for (uint8_t page = 0; page < STORE_NO_PAGE; ++page)
    {
        SvcDeviceConfig candidate;
        uint16_t sequence;
        if (readPage(page, &candidate, &sequence))
        {
            uint16_t delta = (uint16_t)(sequence - store->sequence);
            if (store->activePage == STORE_NO_PAGE || (delta && delta < 0x8000U))
            {
                store->activePage = page;
                store->sequence = sequence;
                *config = candidate;
            }
        }
    }
}

/** @brief 保留旧页，仅对备用页发起擦除。 */
bool SVC_DeviceStore_Begin(SvcDeviceStore *store, const SvcDeviceConfig *config)
{
    store->targetPage = store->activePage == 0U ? 1U : 0U;
    store->record[0] = STORE_MAGIC;
    store->record[1] = (uint16_t)(store->sequence + 1U);
    store->record[2] = (uint16_t)(config->address | ((uint16_t)config->baudCode << 8));
#if APP_CFG_SCL3300_PROTOCOL
    store->record[3] = (uint16_t)(config->modeCode | ((uint16_t)config->lpCode << 8));
#else
    store->record[3] = (uint16_t)(config->range | ((uint16_t)config->hpf << 8));
#endif
    store->record[STORE_CRC_INDEX] = recordCrc(store->record);
    store->record[STORE_COMMIT_INDEX] = STORE_COMMIT;
    store->written = 0U;
    store->erasing = true;
    return BSP_configFlashErase(store->targetPage);
}

/** @brief 每次最多发起一次编程，前一项读回正确才允许写下一项。 */
int SVC_DeviceStore_Step(SvcDeviceStore *store)
{
    int status = BSP_configFlashPoll();
    if (status <= 0)
    {
        return status;
    }
    if (store->erasing)
    {
        for (uint8_t i = 0; i < SVC_DEVICE_RECORD_WORDS; ++i)
        {
            if (BSP_configFlashRead(store->targetPage, i) != UINT16_MAX)
            {
                return -1;
            }
        }
        store->erasing = false;
    }
    else
    {
        if (BSP_configFlashRead(store->targetPage, store->written) != store->record[store->written])
        {
            return -1;
        }
        ++store->written;
    }
    if (store->written == SVC_DEVICE_RECORD_WORDS)
    {
        store->activePage = store->targetPage;
        store->sequence = store->record[1];
        return 1;
    }
    return BSP_configFlashProgram(store->targetPage, store->written, store->record[store->written])
               ? 0 : -1;
}
#endif
