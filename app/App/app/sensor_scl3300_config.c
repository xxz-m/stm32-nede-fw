/** @file sensor_scl3300_config.c
 * @brief STM32F103 独立版配置事务，QV Sensor AO 中推进模式读回、持久化与串口回填。
 */
#include "app_config.h"

#if APP_CFG_SCL3300_PROTOCOL
#include "sensor_scl3300_config.h"
#include "bsp.h"
#include "svc_log.h"
#include <string.h>

/** @brief 将协议档位换算为 SCL3300 驱动使用的模式编号。 */
static uint8_t modeNumber(uint8_t code)
{
    switch (code)
    {
    case 0x00U:
        return SCL3300_MODE_1;
    case 0x02U:
        return SCL3300_MODE_2;
    case 0x04U:
        return SCL3300_MODE_3;
    case 0x08U:
        return SCL3300_MODE_4;
    default:
        return 0U;
    }
}

/** @brief 用已生效的配置初始化驱动，也用于写模式失败后的回退。 */
static void initDriver(const SclConfig *config, DrvScl3300 *device, uint32_t now)
{
    DrvScl3300Config driver = {.mode = modeNumber(config->current.modeCode)};
    (void)DRV_Scl3300_InitConfigured(device, now, &driver);
}

/** @brief 在开启 USART2 接收之前，装载上一份完整的配置。 */
void SensorSclConfig_init(SclConfig *config, DrvScl3300 *device, uint32_t now)
{
    config->phase = SCL_CONFIG_IDLE;
    SVC_DeviceStore_Load(&config->store, &config->current);
    (void)BSP_rs485SetBaud(SVC_Device_Baud(config->current.baudCode));
    initDriver(config, device, now);
}

/** @brief 结束事务，成功回复已发出或本次失败已收尾。 */
static void releaseCommands(SclConfig *config)
{
    config->phase = SCL_CONFIG_IDLE;
    BSP_rs485BlockCommands(false);
}

/** @brief 保留原生效配置，必要时让驱动重新应用原模式。 */
static void cancelChange(SclConfig *config, DrvScl3300 *device, uint32_t now)
{
    if (config->pending.modeCode != config->current.modeCode)
    {
        initDriver(config, device, now);
    }
    releaseCommands(config);
}

/** @brief 保存回填的起始时间，后续事件有界推进发送。 */
static void queueReply(SclConfig *config, uint32_t now)
{
    config->replySince = now;
    config->phase = SCL_CONFIG_REPLY;
}

/** @brief 发起备用页写入，有有效记录且值相同时直接回填，避免无效擦写。 */
static void startSave(SclConfig *config, DrvScl3300 *device, uint32_t now)
{
    const SvcDeviceConfig *current = &config->current;
    const SvcDeviceConfig *pending = &config->pending;
    if ((config->store.activePage < 2U) && (current->address == pending->address) &&
        (current->baudCode == pending->baudCode) && (current->modeCode == pending->modeCode) &&
        (current->lpCode == pending->lpCode))
    {
        queueReply(config, now);
    }
    else if (SVC_DeviceStore_Begin(&config->store, pending))
    {
        config->phase = SCL_CONFIG_SAVE;
    }
    else
    {
        LOG_W("scl3300: config erase start failed");
        cancelChange(config, device, now);
    }
}

/** @brief 校验寄存器值并准备候选配置，保持原通信参数供回填。 */
void SensorSclConfig_request(SclConfig *config, DrvScl3300 *device,
                             SvcDeviceCommand command, uint16_t reg, uint16_t value,
                             const uint8_t frame[7], uint32_t now)
{
    if ((config->phase != SCL_CONFIG_IDLE) || !BSP_rs485Idle() || !DRV_Scl3300_Ready(device))
    {
        return;
    }
    SvcDeviceConfig pending = config->current;
    bool restart = false;
    if (command == SVC_CMD_SET_ADDRESS)
    {
        pending.address = (uint8_t)value;
        restart = true;
    }
    else
    {
        switch (reg)
        {
        case 0x1001U:
            if (value > 3U)
            {
                return;
            }
            pending.baudCode = (uint8_t)value;
            restart = true;
            break;
        case 0x1002U:
            if ((value > UINT8_MAX) || !SVC_Device_LpValid(pending.lpCode, (uint8_t)value))
            {
                return;
            }
            pending.modeCode = (uint8_t)value;
            break;
        case 0x1003U:
            if ((value > UINT8_MAX) || !SVC_Device_LpValid((uint8_t)value, pending.modeCode))
            {
                return;
            }
            pending.lpCode = (uint8_t)value;
            break;
        case 0x1004U:
            if (value != 1U)
            {
                return;
            }
            restart = true;
            break;
        default:
            return;
        }
    }

    bool modeChange = pending.modeCode != config->current.modeCode;
    if (modeChange && (DRV_Scl3300_SetMode(device, modeNumber(pending.modeCode)) != DRV_SCL_OK))
    {
        return;
    }
    config->pending = pending;
    config->restart = restart;
    config->communicationSaved = false;
    (void)memcpy(config->echo, frame, sizeof(config->echo));
    BSP_rs485BlockCommands(true);
    if (modeChange)
    {
        config->phase = SCL_CONFIG_MODE;
    }
    else if ((command == SVC_CMD_WRITE) && (reg == 0x1004U))
    {
        queueReply(config, now);
    }
    else
    {
        startSave(config, device, now);
    }
}

/** @brief 只有芯片读回确认目标模式，才开始保存新配置。 */
void SensorSclConfig_modeResult(SclConfig *config, DrvScl3300 *device,
                                const DrvScl3300Result *result, uint32_t now)
{
    if (config->phase != SCL_CONFIG_MODE)
    {
        return;
    }
    if ((result->code == DRV_SCL_OK) && (result->mode == modeNumber(config->pending.modeCode)))
    {
        startSave(config, device, now);
    }
    else
    {
        LOG_W("scl3300: mode verify failed code=%d", result->code);
        cancelChange(config, device, now);
    }
}

/** @brief 确认回复是否真正发完，通信配置已提交时避免故障后长留旧参数。 */
static void stepReply(SclConfig *config, uint32_t now)
{
    if (!BSP_rs485Idle() || !BSP_rs485WireIdle())
    {
        return;
    }
    BspRs485Stats stats;
    BSP_rs485Stats(&stats);
    if ((config->phase == SCL_CONFIG_WAIT_TC) && (stats.txFrames != config->txFrames) &&
        (stats.txDrops == config->txDrops))
    {
        if (config->restart)
        {
            BSP_systemReset();
        }
        releaseCommands(config);
    }
    else if ((uint32_t)(now - config->replySince) >= APP_CFG_DEVICE_TX_TIMEOUT_MS)
    {
        LOG_W("scl3300: config echo timeout");
        if (config->communicationSaved)
        {
            BSP_systemReset();
        }
        releaseCommands(config);
    }
    else
    {
        config->txFrames = stats.txFrames;
        config->txDrops = stats.txDrops;
        if (BSP_rs485Write(config->echo, sizeof(config->echo)))
        {
            config->phase = SCL_CONFIG_WAIT_TC;
            if (!config->restart)
            {
                BSP_rs485ReceiveAfterTx();
            }
        }
    }
}

/** @brief 每次只推进一次 Flash 或回填，采集业务由外层在事务期间屏蔽。 */
void SensorSclConfig_step(SclConfig *config, DrvScl3300 *device, uint32_t now)
{
    if (config->phase == SCL_CONFIG_SAVE)
    {
        int state = SVC_DeviceStore_Step(&config->store);
        if (state > 0)
        {
            config->communicationSaved = (config->pending.address != config->current.address) ||
                                         (config->pending.baudCode != config->current.baudCode);
            if (!config->communicationSaved)
            {
                config->current = config->pending;
            }
            queueReply(config, now);
        }
        else if (state < 0)
        {
            LOG_W("scl3300: config flash verify failed");
            cancelChange(config, device, now);
        }
    }
    else if ((config->phase == SCL_CONFIG_REPLY) || (config->phase == SCL_CONFIG_WAIT_TC))
    {
        stepReply(config, now);
    }
}
#endif /* APP_CFG_SCL3300_PROTOCOL */
