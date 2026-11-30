/** @file drv_scl3300.c
 * @brief Driver 层 SCL3300-D01：错帧协议、初始化/自检、单组采样、状态与恢复。
 * @details 一帧承载一条命令，MISO 返回的是**上一条命令**的应答，因此每次读取都要
 *          「提交一帧 + 回读一帧」。本文件不接触 HAL/QP，只调用 BSP；所有等待都由
 *          拥有者 AO 用 Step 推进，驱动内部不做忙等。
 */
#include "app_config.h"

#if APP_CFG_SCL3300_ACTIVE

#include "drv_scl3300.h"
#include "bsp.h"
#include <string.h>

/*--------------------------------------------------------------- 私有常量 */
#define SCL_FRAME_BYTES 4U /**< 32 位命令/应答帧。 */
#define SCL_CLEAR_MAX 8U /**< 初始化/清状态最多读多少次摘要。 */
#define SCL_RECOVER_FRAMES 4U /**< 恢复流程至少收几帧 STATUS（手册 6.3.1 示例为 3～4 帧）。 */
#define SCL_POINT_NONE 0xFFU /**< 没有对应的采样点（丢弃残留应答）。 */
#define SCL_STATUS_INVALID 0xFFFFU /**< 还没读到过状态摘要。 */
#define SCL_CMD_MODE_MASK 0x0007U /**< CMD 的 MODE[1:0] 和 PD 位，测量时 PD 应为 0。 */

/** 采样点下标；与 kPointReg、storePoint 共用同一顺序。 */
enum
{
    SCL_POINT_ANG_X = 0, /**< 倾角 X。 */
    SCL_POINT_ANG_Y, /**< 倾角 Y。 */
    SCL_POINT_ANG_Z, /**< 倾角 Z。 */
    SCL_POINT_ACC_X, /**< 加速度 X。 */
    SCL_POINT_ACC_Y, /**< 加速度 Y。 */
    SCL_POINT_ACC_Z, /**< 加速度 Z。 */
    SCL_POINT_TEMP /**< 片内温度。 */
};

/** 私有状态机阶段；对外只暴露 Step 的返回值。 */
typedef enum
{
    SCL_PHASE_WAKE = 0, /**< 发模式写命令，退出可能残留的掉电态。 */
    SCL_PHASE_WAKE_WAIT, /**< 等唤醒命令收完并满足最小等待。 */
    SCL_PHASE_RESET, /**< 发软件复位。 */
    SCL_PHASE_RESET_WAIT, /**< 等手册要求的 3 ms。 */
    SCL_PHASE_MODE, /**< 写目标测量模式。 */
    SCL_PHASE_MODE_WAIT, /**< 收模式写命令的应答（内容丢弃）。 */
    SCL_PHASE_ANGLE, /**< 写 ANG_CTRL 使能角度输出。 */
    SCL_PHASE_ANGLE_WAIT, /**< 收 ANG_CTRL 的应答（内容丢弃）。 */
    SCL_PHASE_SETTLE, /**< 等该模式的稳定时间。 */
    SCL_PHASE_CLEAR_ECHO, /**< 发第一条 STATUS 读，用于吃掉 ANG_CTRL 回显。 */
    SCL_PHASE_CLEAR_READ, /**< 再发一条 STATUS 读，下一条应答才是摘要。 */
    SCL_PHASE_CLEAR_PARSE, /**< 解析摘要；未清零继续读，有真故障转恢复。 */
    SCL_PHASE_CLEAR_LOOP, /**< 再发一条 STATUS 读，提交成功才回到解析态。 */
    SCL_PHASE_ID_ECHO, /**< 发第一条 WHOAMI，吃掉上一条 STATUS 应答。 */
    SCL_PHASE_ID_READ, /**< 再发 WHOAMI，下一条应答才是身份。 */
    SCL_PHASE_ID_PARSE, /**< 校验身份后准备读回 CMD。 */
    SCL_PHASE_CMD_READ, /**< 发起 CMD 读请求。 */
    SCL_PHASE_CMD_CLOCK, /**< 发 WHOAMI 请求，收取上一帧 CMD 应答。 */
    SCL_PHASE_CMD_PARSE, /**< 核对实际模式和掉电位后进入 READY。 */
    SCL_PHASE_READY, /**< 空闲，等待请求。 */
    SCL_PHASE_SAMPLE_START, /**< 流水线起点：发第一条读命令。 */
    SCL_PHASE_SAMPLE_NEXT, /**< 收上一条命令的数据，随后发下一条命令。 */
    SCL_PHASE_SAMPLE_SUBMIT, /**< 帧间隔未到：单独一态重试提交，避免重复解析旧帧。 */
    SCL_PHASE_STATUS_ECHO, /**< 读状态请求：吃掉上一条应答。 */
    SCL_PHASE_STATUS_READ, /**< 再读一次，下一条才是摘要。 */
    SCL_PHASE_STATUS_PARSE, /**< 交付状态。 */
    SCL_PHASE_OP_ID_ECHO, /**< 读身份请求：吃掉上一条应答。 */
    SCL_PHASE_OP_ID_READ, /**< 再读 WHOAMI。 */
    SCL_PHASE_OP_ID_PARSE, /**< 交付身份。 */
    SCL_PHASE_OP_CLEAR_ECHO, /**< 清状态请求：吃掉上一条应答。 */
    SCL_PHASE_OP_CLEAR_READ, /**< 再读一次，下一条才是摘要。 */
    SCL_PHASE_OP_CLEAR_PARSE, /**< 未清零继续读，超限报错。 */
    SCL_PHASE_OP_CLEAR_LOOP, /**< 清状态请求的下一次读取。 */
    SCL_PHASE_RECOVER_ECHO, /**< 故障恢复：先吃掉坏帧。 */
    SCL_PHASE_RECOVER_READ, /**< 再发 STATUS 读，下一条是摘要。 */
    SCL_PHASE_RECOVER_PARSE, /**< 连续读清；读不干净转退避重启。 */
    SCL_PHASE_RECOVER_LOOP, /**< 恢复流程的下一次 STATUS 读。 */
    SCL_PHASE_RECOVER_WAIT /**< 退避等待后从唤醒重新初始化。 */
} SclPhase;

/*--------------------------------------------------------------- 数据 */
/** 采样点顺序：先三轴倾角，再三轴加速度，最后温度。 */
static uint8_t const kPointReg[SCL3300_POINT_COUNT] = {
    SCL3300_REG_ANG_X, SCL3300_REG_ANG_Y, SCL3300_REG_ANG_Z,
    SCL3300_REG_ACC_X, SCL3300_REG_ACC_Y, SCL3300_REG_ACC_Z,
    SCL3300_REG_TEMP
};

/*--------------------------------------------------------------- 帧与 CRC */
/** @brief 按手册 Figure 15 计算高 24 位的 CRC8，结果取反。 */
static uint8_t crcCalc(uint32_t frame)
{
    /* 多项式 0x1D，对高 4 位连续推进 4 次的余数。 */
    static const uint8_t remainder[16] = {
        0x00U, 0x1DU, 0x3AU, 0x27U, 0x74U, 0x69U, 0x4EU, 0x53U,
        0xE8U, 0xF5U, 0xD2U, 0xCFU, 0x9CU, 0x81U, 0xA6U, 0xBBU
    };
    uint8_t crc = 0xFFU;
    for (uint8_t shift = 28U; shift >= 8U; shift -= 4U)
    {
        uint8_t index = (uint8_t)(((frame >> shift) ^ (crc >> 4)) & 0x0FU);
        crc = (uint8_t)((crc << 4) ^ remainder[index]);
    }
    return (uint8_t)(~crc);
}

/** @brief 组装一帧：操作码（写位 + 地址）、动作字节、CRC。 */
static void frameBuild(uint8_t reg, uint8_t action, bool write, uint8_t out[SCL_FRAME_BYTES])
{
    uint32_t op = (uint32_t)((write ? SCL3300_OP_WRITE : 0U) | (reg & 0x1FU));
    /* NOTE (位布局)：操作码在 bit31..26，动作字节在 bit15..8，bit23..16 保持 0。
     * 不能把 action 左移 16：那会落进保留字段，器件按非法命令处理。 */
    uint32_t value = (op << 26) | ((uint32_t)action << 8);
    uint32_t frame = value | (uint32_t)crcCalc(value);
    out[0] = (uint8_t)(frame >> 24);
    out[1] = (uint8_t)(frame >> 16);
    out[2] = (uint8_t)(frame >> 8);
    out[3] = (uint8_t)frame;
}

/** @brief 应答帧 CRC 是否与重算结果一致。 */
static bool rxCrcOk(DrvScl3300 const *dev)
{
    uint32_t value = ((uint32_t)dev->rx[0] << 24) | ((uint32_t)dev->rx[1] << 16) |
                     ((uint32_t)dev->rx[2] << 8);
    return crcCalc(value) == dev->rx[3];
}

/** @brief 应答的地址字段（首字节 bit7..2）。 */
static uint8_t rxReg(DrvScl3300 const *dev)
{
    return (uint8_t)(dev->rx[0] >> 2);
}

/** @brief 应答的 RS 位（首字节 bit1..0）。 */
static uint8_t rxRs(DrvScl3300 const *dev)
{
    return (uint8_t)(dev->rx[0] & 0x03U);
}

/** @brief 应答数据字段 D[15:0]（rx[1] 高字节，rx[2] 低字节）。 */
static uint16_t rxData(DrvScl3300 const *dev)
{
    return (uint16_t)(((uint16_t)dev->rx[1] << 8) | (uint16_t)dev->rx[2]);
}

/** @brief 一条应答是否同时满足地址与 CRC；RS 由调用方按场景判断。 */
static bool responseOk(DrvScl3300 const *dev, uint8_t reg)
{
    return rxCrcOk(dev) && (rxReg(dev) == reg);
}

/*--------------------------------------------------------------- 总线推进 */
/** @brief 发起一帧；帧间隔不足或 BSP 忙时返回 false，由下次 Step 重试。 */
static bool submit(DrvScl3300 *dev, uint8_t reg, uint8_t action, bool write, uint32_t nowMs)
{
    /* CS 高电平期间先生成命令，只补足剩余的间隔。 */
    frameBuild(reg, action, write, dev->tx);
    uint32_t elapsed = BSP_uptimeUs() - dev->lastBusUs;

    /* NOTE (CS 高电平)：手册要求两次请求之间 CS 高 ≥10 µs。这里主动等满 12 µs，
     * 而不是等下一个 QP 节拍——10 ms 的节拍会把 8 帧/组拖成 80 ms。等待上限 12 µs，
     * 属于协议规定的死区，不是业务忙等。 */
    if (elapsed < APP_CFG_SCL3300_FRAME_GAP_US)
    {
        BSP_delayUs((uint16_t)(APP_CFG_SCL3300_FRAME_GAP_US - elapsed));
    }
    if (!BSP_spiStart(dev->tx, SCL_FRAME_BYTES))
    {
        return false;
    }
    dev->transaction = nowMs;
    dev->pending = true;
    return true;
}

/** @brief 收取已完成帧：1 成功、0 仍在等、-1 超时或总线错误（已释放片选）。 */
static int collect(DrvScl3300 *dev, uint32_t nowMs)
{
    int transfer = BSP_spiTake(dev->rx, SCL_FRAME_BYTES);

    /* NOTE (DMA 尾部)：允许短暂等 BSY 释放。若 SPI 还没完成则让 AO 先返回，
     * 等完成事件或后备节拍处理，传输异常仍按毫秒超时判定。 */
    if (transfer == 0)
    {
        uint32_t start = BSP_uptimeUs();
        while ((transfer == 0) &&
               ((uint32_t)(BSP_uptimeUs() - start) < APP_CFG_SCL3300_TAKE_SPIN_US))
        {
            BSP_delayUs(2U);
            transfer = BSP_spiTake(dev->rx, SCL_FRAME_BYTES);
        }
    }
    if (transfer > 0)
    {
        dev->pending = false;
        dev->lastBusUs = BSP_uptimeUs();
        return 1;
    }
    if ((transfer == 0) &&
        ((uint32_t)(nowMs - dev->transaction) < APP_CFG_SCL3300_XFER_TIMEOUT_MS))
    {
        return 0;
    }
    BSP_spiCancel();
    dev->pending = false;
    dev->lastBusUs = BSP_uptimeUs();
    return -1;
}

/*--------------------------------------------------------------- 配置与换算 */
/** @brief 模式 → CMD 动作码。 */
static uint8_t actionForMode(uint8_t mode)
{
    switch (mode)
    {
    case 2U:
        return SCL3300_ACTION_MODE2;
    case 3U:
        return SCL3300_ACTION_MODE3;
    case 4U:
        return SCL3300_ACTION_MODE4;
    default:
        return SCL3300_ACTION_MODE1;
    }
}

/** @brief 模式 → 写模式后的稳定等待（毫秒）；取值来自手册的上电/滤波建立时间。 */
static uint32_t settleMs(uint8_t mode)
{
    if (mode == 2U)
    {
        return APP_CFG_SCL3300_SETTLE_MODE2_MS;
    }
    if (mode >= 3U)
    {
        return APP_CFG_SCL3300_SETTLE_MODE34_MS;
    }
    return APP_CFG_SCL3300_SETTLE_MODE1_MS;
}

/** @brief 倾角原始码 → 0.01°；先做 16 位符号扩展，避免负小角度变成接近 360°。 */
int32_t DRV_Scl3300_AngleCdeg(uint16_t raw)
{
    int32_t value = (raw < 0x8000U) ? (int32_t)raw : ((int32_t)raw - 65536);
    return (value * APP_CFG_SCL3300_ANG_CDEG_NUM) / APP_CFG_SCL3300_ANG_DIV;
}

/** @brief 加速度原始码 → mg；LSB/g 随模式变化（6000/3000/12000）。 */
int32_t DRV_Scl3300_AccMg(int16_t raw, uint8_t mode)
{
    int32_t lsbPerG = (mode == 2U) ? 3000 : ((mode >= 3U) ? 12000 : 6000);
    return ((int32_t)raw * 1000) / lsbPerG;
}

/** @brief 温度原始码 → 0.01 °C；T = raw / 18.9 − 273，按整数先乘后除保留精度。 */
int32_t DRV_Scl3300_TempCc(uint16_t raw)
{
    int32_t value = (int32_t)(int16_t)raw;
    return ((value * APP_CFG_SCL3300_TEMP_CC_NUM) / APP_CFG_SCL3300_TEMP_DIV) -
           APP_CFG_SCL3300_TEMP_CC_OFF;
}

/** @brief 提取需要复位的真故障位；SAT/TEMP_SAT 等量程位不算器件故障。 */
uint16_t DRV_Scl3300_FaultBits(uint16_t status)
{
    return (uint16_t)(status & SCL3300_STATUS_FAULT_MASK);
}

/*--------------------------------------------------------------- 结果交付 */
/** @brief 结束一次请求并置结果就绪；调用后 api.op 归零，等待 TakeResult。 */
static void finish(DrvScl3300 *dev, int code, uint8_t operation, uint32_t nowMs)
{
    dev->api.result.code = code;
    dev->api.result.ms = nowMs;
    dev->api.result.operation = operation;
    dev->api.result.mode = dev->mode;
    dev->api.result.status = dev->status;
    dev->api.result.statusValid = dev->statusValid;
    dev->api.result.identity = dev->identity;
    if ((code == DRV_SCL_OK) && (operation == DRV_SCL_OP_SAMPLE))
    {
        dev->api.result.sample = dev->sample;
    }
    dev->api.op = DRV_SCL_OP_NONE;
    dev->api.done = true;
}

/**
 * @brief 收尾当前请求并进入恢复流程。
 * @note 先取走 api.op 再 finish，否则 finish 归零后无法把结果交给正确的请求种类。
 *       在途事务必须由这里取消，片选不能留在低电平。
 */
static void fail(DrvScl3300 *dev, int code, uint32_t nowMs)
{
    uint8_t operation = dev->api.op;

    dev->fault = (uint8_t)((code < 0) ? -code : 0);
    if (dev->pending)
    {
        BSP_spiCancel();
        dev->pending = false;
        dev->lastBusUs = BSP_uptimeUs();
    }
    dev->statusValid = false;
    dev->initialized = false;
    dev->clearReads = 0U;
    dev->recoverFrames = 0U;
    dev->inflightPoint = SCL_POINT_NONE;
    dev->expectPoint = SCL_POINT_NONE;
    dev->sampleSent = 0U;
    dev->retry = nowMs;
    if ((operation != DRV_SCL_OP_NONE) && !dev->api.done)
    {
        finish(dev, code, operation, nowMs);
    }
    dev->phase = SCL_PHASE_RECOVER_ECHO;
}

/*--------------------------------------------------------------- 状态机 */
/** @brief 初始化阶段推进；返回 0 表示继续等待。 */
static int stepInit(DrvScl3300 *dev, uint32_t nowMs)
{
    switch (dev->phase)
    {
    case SCL_PHASE_WAKE:
        if (submit(dev, SCL3300_REG_CMD, actionForMode(dev->target.mode), true, nowMs))
        {
            dev->since = nowMs;
            dev->phase = SCL_PHASE_WAKE_WAIT;
        }
        break;

    case SCL_PHASE_WAKE_WAIT:
        if ((uint32_t)(nowMs - dev->since) >= APP_CFG_SCL3300_WAKE_WAIT_MS)
        {
            dev->phase = SCL_PHASE_RESET;
        }
        break;

    case SCL_PHASE_RESET:
        dev->status = SCL_STATUS_INVALID;
        dev->statusValid = false;
        if (submit(dev, SCL3300_REG_CMD, SCL3300_ACTION_SW_RESET, true, nowMs))
        {
            dev->since = nowMs;
            dev->phase = SCL_PHASE_RESET_WAIT;
        }
        break;

    case SCL_PHASE_RESET_WAIT:
        if ((uint32_t)(nowMs - dev->since) >= APP_CFG_SCL3300_RESET_WAIT_MS)
        {
            dev->phase = SCL_PHASE_MODE;
        }
        break;

    case SCL_PHASE_MODE:
        if (submit(dev, SCL3300_REG_CMD, actionForMode(dev->target.mode), true, nowMs))
        {
            dev->phase = SCL_PHASE_MODE_WAIT;
        }
        break;

    case SCL_PHASE_MODE_WAIT:
        dev->phase = SCL_PHASE_ANGLE;
        break;

    case SCL_PHASE_ANGLE:
        /* NOTE (角度输出)：不写 ANG_CTRL 时角度寄存器读不到有效值，必须显式使能。 */
        if (submit(dev, SCL3300_REG_ANG_CTRL, SCL3300_ACTION_ANGLE_EN, true, nowMs))
        {
            dev->phase = SCL_PHASE_ANGLE_WAIT;
        }
        break;

    case SCL_PHASE_ANGLE_WAIT:
        dev->since = nowMs;
        dev->phase = SCL_PHASE_SETTLE;
        break;

    case SCL_PHASE_SETTLE:
        if ((uint32_t)(nowMs - dev->since) >= settleMs(dev->target.mode))
        {
            dev->phase = SCL_PHASE_CLEAR_ECHO;
        }
        break;

    case SCL_PHASE_CLEAR_ECHO:
        if (submit(dev, SCL3300_REG_STATUS, 0U, false, nowMs))
        {
            dev->phase = SCL_PHASE_CLEAR_READ;
        }
        break;

    case SCL_PHASE_CLEAR_READ:
        if (submit(dev, SCL3300_REG_STATUS, 0U, false, nowMs))
        {
            dev->clearReads = 0U;
            dev->phase = SCL_PHASE_CLEAR_PARSE;
        }
        break;

    case SCL_PHASE_CLEAR_PARSE:
        if (!responseOk(dev, SCL3300_REG_STATUS))
        {
            if (++dev->clearReads >= SCL_CLEAR_MAX)
            {
                fail(dev, DRV_SCL_VERIFY, nowMs);
            }
            else
            {
                dev->phase = SCL_PHASE_CLEAR_LOOP;
            }
            break;
        }
        dev->status = rxData(dev);
        dev->statusValid = true;
        if (DRV_Scl3300_FaultBits(dev->status) != 0U)
        {
            fail(dev, DRV_SCL_STATUS, nowMs);
            break;
        }
        if ((dev->status == 0U) && (rxRs(dev) == SCL3300_RS_OK))
        {
            dev->phase = SCL_PHASE_ID_ECHO;
            break;
        }
        if (++dev->clearReads >= SCL_CLEAR_MAX)
        {
            fail(dev, DRV_SCL_STATUS, nowMs);
            break;
        }
        dev->phase = SCL_PHASE_CLEAR_LOOP;
        break;

    case SCL_PHASE_CLEAR_LOOP:
        /* NOTE (为什么单独一态)：解析态里直接 submit 时，若帧间隔未到或 BSP 忙，
         * 提交失败而相位不变，下一次 Step 会拿旧 rx 重复解析。只有真正提交成功
         * 才切回解析态，提交失败就停在本态等下一拍重试。 */
        if (submit(dev, SCL3300_REG_STATUS, 0U, false, nowMs))
        {
            dev->phase = SCL_PHASE_CLEAR_PARSE;
        }
        break;

    case SCL_PHASE_ID_ECHO:
        if (submit(dev, SCL3300_REG_WHOAMI, 0U, false, nowMs))
        {
            dev->phase = SCL_PHASE_ID_READ;
        }
        break;

    case SCL_PHASE_ID_READ:
        if (submit(dev, SCL3300_REG_WHOAMI, 0U, false, nowMs))
        {
            dev->phase = SCL_PHASE_ID_PARSE;
        }
        break;

    case SCL_PHASE_ID_PARSE:
        if (!responseOk(dev, SCL3300_REG_WHOAMI) || (rxRs(dev) != SCL3300_RS_OK))
        {
            fail(dev, DRV_SCL_VERIFY, nowMs);
            break;
        }
        dev->identity = rxData(dev);
        if (dev->identity != SCL3300_WHOAMI_VALUE)
        {
            fail(dev, DRV_SCL_DEVICE, nowMs);
            break;
        }
        dev->phase = SCL_PHASE_CMD_READ;
        break;

    case SCL_PHASE_CMD_READ:
        if (submit(dev, SCL3300_REG_CMD, 0U, false, nowMs))
        {
            dev->phase = SCL_PHASE_CMD_CLOCK;
        }
        break;

    case SCL_PHASE_CMD_CLOCK:
        if (submit(dev, SCL3300_REG_WHOAMI, 0U, false, nowMs))
        {
            dev->phase = SCL_PHASE_CMD_PARSE;
        }
        break;

    case SCL_PHASE_CMD_PARSE:
        if (!responseOk(dev, SCL3300_REG_CMD) || (rxRs(dev) != SCL3300_RS_OK) ||
            ((rxData(dev) & SCL_CMD_MODE_MASK) != actionForMode(dev->target.mode)))
        {
            fail(dev, DRV_SCL_VERIFY, nowMs);
            /* 清状态不能纠正模式不符，下一次恢复重新应用配置。 */
            dev->phase = SCL_PHASE_RECOVER_WAIT;
            break;
        }
        dev->mode = dev->target.mode;
        dev->config = dev->target;
        dev->initialized = true;
        dev->phase = SCL_PHASE_READY;
        if ((dev->api.op == DRV_SCL_OP_MODE) || (dev->api.op == DRV_SCL_OP_RESET))
        {
            finish(dev, DRV_SCL_OK, dev->api.op, nowMs);
        }
        else
        {
            dev->initDone = true;
        }
        break;

    default:
        break;
    }
    return 0;
}

/** @brief 把一条已校验的应答按点号换算并存入样本。 */
static void storePointValue(DrvScl3300 *dev, uint8_t point)
{
    switch (point)
    {
    case SCL_POINT_ANG_X:
        dev->sample.angleCdeg[0] = DRV_Scl3300_AngleCdeg(rxData(dev));
        break;
    case SCL_POINT_ANG_Y:
        dev->sample.angleCdeg[1] = DRV_Scl3300_AngleCdeg(rxData(dev));
        break;
    case SCL_POINT_ANG_Z:
        dev->sample.angleCdeg[2] = DRV_Scl3300_AngleCdeg(rxData(dev));
        break;
    case SCL_POINT_ACC_X:
        dev->sample.accMg[0] = DRV_Scl3300_AccMg((int16_t)rxData(dev), dev->mode);
        break;
    case SCL_POINT_ACC_Y:
        dev->sample.accMg[1] = DRV_Scl3300_AccMg((int16_t)rxData(dev), dev->mode);
        break;
    case SCL_POINT_ACC_Z:
        dev->sample.accMg[2] = DRV_Scl3300_AccMg((int16_t)rxData(dev), dev->mode);
        break;
    default:
        dev->sample.tempCc = DRV_Scl3300_TempCc(rxData(dev));
        break;
    }
}

/**
 * @brief 发下一条采样命令：前 7 条读 7 个量，第 8 条是收尾帧。
 * @note 错帧协议里本帧 MISO 是上一条命令的数据，所以提交第 k 条命令时，
 *       下一次应答对应第 k-1 条命令；expectPoint 记录的就是它。第 8 条命令
 *       再读一次 ACC_X，只为把第 7 条（温度）的应答顶出来，它自己的数据在
 *       下一组采样的第一帧被当作残留应答丢弃。
 */
static bool sampleSubmitNext(DrvScl3300 *dev, uint32_t nowMs)
{
    uint8_t point = (dev->sampleSent < SCL3300_POINT_COUNT) ? dev->sampleSent : 0U;
    uint8_t previous = dev->inflightPoint;

    if (!submit(dev, kPointReg[point], 0U, false, nowMs))
    {
        return false;
    }
    if (dev->sampleSent == 0U)
    {
        dev->sample.us = BSP_uptimeUs();
    }
    dev->inflightPoint = point;
    dev->expectPoint = previous;
    ++dev->sampleSent;
    return true;
}

/** @brief 采样推进：7 条读命令 + 1 条收尾帧共 8 帧（旧写法每点两帧要 14 帧）。 */
static int stepSample(DrvScl3300 *dev, uint32_t nowMs)
{
    switch (dev->phase)
    {
    case SCL_PHASE_SAMPLE_START:
        if (sampleSubmitNext(dev, nowMs))
        {
            dev->phase = SCL_PHASE_SAMPLE_NEXT;
        }
        break;

    case SCL_PHASE_SAMPLE_NEXT:
        if (dev->expectPoint != SCL_POINT_NONE)
        {
            if (!responseOk(dev, kPointReg[dev->expectPoint]))
            {
                fail(dev, DRV_SCL_VERIFY, nowMs);
                break;
            }
            if (rxRs(dev) != SCL3300_RS_OK)
            {
                /* NOTE (RS≠01)：宁可丢这一组并让恢复流程读清摘要，也不把带标志的数据
                 * 当有效值上报。初始化已把摘要清到 0，稳态下这条路径很少触发。 */
                fail(dev, DRV_SCL_STATUS, nowMs);
                break;
            }
            storePointValue(dev, dev->expectPoint);
            if (dev->expectPoint == (SCL3300_POINT_COUNT - 1U))
            {
                dev->sample.status = dev->status;
                dev->sample.statusValid = dev->statusValid;
                finish(dev, DRV_SCL_OK, DRV_SCL_OP_SAMPLE, nowMs);
                dev->phase = SCL_PHASE_READY;
                break;
            }
        }
        if (sampleSubmitNext(dev, nowMs))
        {
            dev->phase = SCL_PHASE_SAMPLE_NEXT;
        }
        else
        {
            dev->phase = SCL_PHASE_SAMPLE_SUBMIT;
        }
        break;

    case SCL_PHASE_SAMPLE_SUBMIT:
        if (sampleSubmitNext(dev, nowMs))
        {
            dev->phase = SCL_PHASE_SAMPLE_NEXT;
        }
        break;

    default:
        break;
    }
    return 0;
}

/** @brief 读状态 / 读身份 / 清状态三个短请求的推进。 */
static int stepRequests(DrvScl3300 *dev, uint32_t nowMs)
{
    switch (dev->phase)
    {
    case SCL_PHASE_STATUS_ECHO:
        if (submit(dev, SCL3300_REG_STATUS, 0U, false, nowMs))
        {
            dev->phase = SCL_PHASE_STATUS_READ;
        }
        break;

    case SCL_PHASE_STATUS_READ:
        if (submit(dev, SCL3300_REG_STATUS, 0U, false, nowMs))
        {
            dev->phase = SCL_PHASE_STATUS_PARSE;
        }
        break;

    case SCL_PHASE_STATUS_PARSE:
        if (!responseOk(dev, SCL3300_REG_STATUS))
        {
            fail(dev, DRV_SCL_VERIFY, nowMs);
            break;
        }
        dev->status = rxData(dev);
        dev->statusValid = true;
        finish(dev, DRV_SCL_OK, DRV_SCL_OP_STATUS, nowMs);
        dev->phase = SCL_PHASE_READY;
        break;

    case SCL_PHASE_OP_ID_ECHO:
        if (submit(dev, SCL3300_REG_WHOAMI, 0U, false, nowMs))
        {
            dev->phase = SCL_PHASE_OP_ID_READ;
        }
        break;

    case SCL_PHASE_OP_ID_READ:
        if (submit(dev, SCL3300_REG_WHOAMI, 0U, false, nowMs))
        {
            dev->phase = SCL_PHASE_OP_ID_PARSE;
        }
        break;

    case SCL_PHASE_OP_ID_PARSE:
        if (!responseOk(dev, SCL3300_REG_WHOAMI) || (rxRs(dev) != SCL3300_RS_OK))
        {
            fail(dev, DRV_SCL_VERIFY, nowMs);
            break;
        }
        dev->identity = rxData(dev);
        if (dev->identity != SCL3300_WHOAMI_VALUE)
        {
            fail(dev, DRV_SCL_DEVICE, nowMs);
            break;
        }
        finish(dev, DRV_SCL_OK, DRV_SCL_OP_IDENTITY, nowMs);
        dev->phase = SCL_PHASE_READY;
        break;

    case SCL_PHASE_OP_CLEAR_ECHO:
        if (submit(dev, SCL3300_REG_STATUS, 0U, false, nowMs))
        {
            dev->clearReads = 0U;
            dev->phase = SCL_PHASE_OP_CLEAR_READ;
        }
        break;

    case SCL_PHASE_OP_CLEAR_READ:
        if (submit(dev, SCL3300_REG_STATUS, 0U, false, nowMs))
        {
            dev->phase = SCL_PHASE_OP_CLEAR_PARSE;
        }
        break;

    case SCL_PHASE_OP_CLEAR_PARSE:
        if (!responseOk(dev, SCL3300_REG_STATUS))
        {
            fail(dev, DRV_SCL_VERIFY, nowMs);
            break;
        }
        dev->status = rxData(dev);
        dev->statusValid = true;
        if ((DRV_Scl3300_FaultBits(dev->status) != 0U) || (dev->status != 0U) ||
            (rxRs(dev) != SCL3300_RS_OK))
        {
            if (++dev->clearReads >= SCL_CLEAR_MAX)
            {
                finish(dev, DRV_SCL_STATUS, DRV_SCL_OP_CLEAR, nowMs);
                dev->phase = SCL_PHASE_READY;
                break;
            }
            dev->phase = SCL_PHASE_OP_CLEAR_LOOP;
            break;
        }
        finish(dev, DRV_SCL_OK, DRV_SCL_OP_CLEAR, nowMs);
        dev->phase = SCL_PHASE_READY;
        break;

    case SCL_PHASE_OP_CLEAR_LOOP:
        if (submit(dev, SCL3300_REG_STATUS, 0U, false, nowMs))
        {
            dev->phase = SCL_PHASE_OP_CLEAR_PARSE;
        }
        break;

    default:
        break;
    }
    return 0;
}

/** @brief 故障恢复：有界读清摘要，读不干净就退避后整片重新初始化。 */
static int stepRecovery(DrvScl3300 *dev, uint32_t nowMs)
{
    switch (dev->phase)
    {
    case SCL_PHASE_RECOVER_ECHO:
        if (submit(dev, SCL3300_REG_STATUS, 0U, false, nowMs))
        {
            dev->recoverFrames = 0U;
            dev->phase = SCL_PHASE_RECOVER_READ;
        }
        break;

    case SCL_PHASE_RECOVER_READ:
        if (submit(dev, SCL3300_REG_STATUS, 0U, false, nowMs))
        {
            dev->phase = SCL_PHASE_RECOVER_PARSE;
        }
        break;

    case SCL_PHASE_RECOVER_PARSE:
        if (!responseOk(dev, SCL3300_REG_STATUS))
        {
            dev->phase = SCL_PHASE_RECOVER_WAIT;
            dev->retry = nowMs;
            break;
        }
        ++dev->recoverFrames;
        dev->status = rxData(dev);
        dev->statusValid = true;
        if (DRV_Scl3300_FaultBits(dev->status) != 0U)
        {
            dev->phase = SCL_PHASE_RECOVER_WAIT;
            dev->retry = nowMs;
            break;
        }
        if ((dev->recoverFrames >= 2U) && (dev->status == 0U) &&
            (rxRs(dev) == SCL3300_RS_OK))
        {
            dev->initialized = true;
            dev->phase = SCL_PHASE_READY;
            break;
        }
        if (dev->recoverFrames >= SCL_RECOVER_FRAMES)
        {
            dev->phase = SCL_PHASE_RECOVER_WAIT;
            dev->retry = nowMs;
            break;
        }
        dev->phase = SCL_PHASE_RECOVER_LOOP;
        break;

    case SCL_PHASE_RECOVER_LOOP:
        if (submit(dev, SCL3300_REG_STATUS, 0U, false, nowMs))
        {
            dev->phase = SCL_PHASE_RECOVER_PARSE;
        }
        break;

    case SCL_PHASE_RECOVER_WAIT:
        if ((uint32_t)(nowMs - dev->retry) >= APP_CFG_SCL3300_RECOVERY_DELAY_MS)
        {
            dev->phase = SCL_PHASE_WAKE;
        }
        break;

    default:
        break;
    }
    return 0;
}

/** @brief 总调度：先收帧，再按阶段推进；每次最多发起一帧。 */
static void stepEngine(DrvScl3300 *dev, uint32_t nowMs)
{
    if (dev->pending)
    {
        int result = collect(dev, nowMs);
        if (result == 0)
        {
            return;
        }
        if (result < 0)
        {
            fail(dev, DRV_SCL_IO, nowMs);
            return;
        }
    }

    switch (dev->phase)
    {
    case SCL_PHASE_READY:
        /* 请求函数已经把 phase 指向对应序列；READY 只表示空闲。 */
        break;
    case SCL_PHASE_SAMPLE_START:
    case SCL_PHASE_SAMPLE_NEXT:
    case SCL_PHASE_SAMPLE_SUBMIT:
        (void)stepSample(dev, nowMs);
        break;
    case SCL_PHASE_STATUS_ECHO:
    case SCL_PHASE_STATUS_READ:
    case SCL_PHASE_STATUS_PARSE:
    case SCL_PHASE_OP_ID_ECHO:
    case SCL_PHASE_OP_ID_READ:
    case SCL_PHASE_OP_ID_PARSE:
    case SCL_PHASE_OP_CLEAR_ECHO:
    case SCL_PHASE_OP_CLEAR_READ:
    case SCL_PHASE_OP_CLEAR_PARSE:
    case SCL_PHASE_OP_CLEAR_LOOP:
        (void)stepRequests(dev, nowMs);
        break;
    case SCL_PHASE_RECOVER_ECHO:
    case SCL_PHASE_RECOVER_READ:
    case SCL_PHASE_RECOVER_PARSE:
    case SCL_PHASE_RECOVER_LOOP:
    case SCL_PHASE_RECOVER_WAIT:
        (void)stepRecovery(dev, nowMs);
        break;
    default:
        (void)stepInit(dev, nowMs);
        break;
    }
}

/*--------------------------------------------------------------- 对外接口 */
void DRV_Scl3300_DefaultConfig(DrvScl3300Config *config)
{
    if (config != (DrvScl3300Config *)0)
    {
        config->mode = APP_CFG_SCL3300_MODE;
    }
}

bool DRV_Scl3300_ConfigValid(const DrvScl3300Config *config)
{
    return (config != (DrvScl3300Config *)0) && (config->mode >= 1U) && (config->mode <= 4U);
}

void DRV_Scl3300_Init(DrvScl3300 *device, uint32_t nowMs)
{
    DrvScl3300Config config;

    DRV_Scl3300_DefaultConfig(&config);
    (void)DRV_Scl3300_InitConfigured(device, nowMs, &config);
}

bool DRV_Scl3300_InitConfigured(DrvScl3300 *device, uint32_t nowMs, const DrvScl3300Config *config)
{
    if ((device == (DrvScl3300 *)0) || !DRV_Scl3300_ConfigValid(config))
    {
        return false;
    }
    (void)memset(device, 0, sizeof(*device));
    device->mode = config->mode;
    device->config = *config;
    device->target = *config;
    device->status = SCL_STATUS_INVALID;
    device->phase = SCL_PHASE_WAKE;
    device->since = nowMs;
    device->api.since = nowMs;
    return true;
}

void DRV_Scl3300_Reinitialize(DrvScl3300 *device, uint32_t nowMs)
{
    if ((device == (DrvScl3300 *)0) || device->api.done)
    {
        return;
    }
    if (device->pending)
    {
        BSP_spiCancel();
        device->pending = false;
        device->lastBusUs = BSP_uptimeUs();
    }
    device->target = device->config;
    device->status = SCL_STATUS_INVALID;
    device->statusValid = false;
    device->initialized = false;
    device->fault = 0U;
    device->initDone = false;
    device->api.op = DRV_SCL_OP_NONE;
    device->phase = SCL_PHASE_WAKE;
    device->since = nowMs;
}

int DRV_Scl3300_Step(DrvScl3300 *device, uint32_t nowMs)
{
    if (device == (DrvScl3300 *)0)
    {
        return -1;
    }
    if (device->api.done)
    {
        return 3;
    }
    if ((device->api.op != DRV_SCL_OP_NONE) &&
        ((uint32_t)(nowMs - device->api.since) >= APP_CFG_SCL3300_JOB_TIMEOUT_MS))
    {
        fail(device, DRV_SCL_TIMEOUT, nowMs);
        return device->api.done ? 3 : 0;
    }
    stepEngine(device, nowMs);
    if (device->api.done)
    {
        return 3;
    }
    if (device->initDone)
    {
        device->initDone = false;
        return 2;
    }
    return 0;
}

/** @brief 三个短请求的公共准入：已就绪且没有在途请求/结果。 */
static int beginRequest(DrvScl3300 *dev, uint8_t operation, uint8_t phase)
{
    if (dev->phase != SCL_PHASE_READY)
    {
        return DRV_SCL_NOT_READY;
    }
    if (dev->api.done || (dev->api.op != DRV_SCL_OP_NONE))
    {
        return DRV_SCL_BUSY;
    }
    dev->api.op = operation;
    dev->api.since = BSP_uptimeMs();
    dev->fault = 0U;
    dev->phase = phase;
    return DRV_SCL_OK;
}

int DRV_Scl3300_SetMode(DrvScl3300 *device, uint8_t mode)
{
    if ((device == (DrvScl3300 *)0) || (mode < 1U) || (mode > 4U))
    {
        return DRV_SCL_ARGUMENT;
    }
    if (device->phase != SCL_PHASE_READY)
    {
        return DRV_SCL_NOT_READY;
    }
    if (device->api.done || (device->api.op != DRV_SCL_OP_NONE))
    {
        return DRV_SCL_BUSY;
    }
    device->target.mode = mode;
    device->api.op = DRV_SCL_OP_MODE;
    device->api.since = BSP_uptimeMs();
    device->fault = 0U;
    device->phase = SCL_PHASE_RESET;
    return DRV_SCL_OK;
}

int DRV_Scl3300_ReadSample(DrvScl3300 *device)
{
    int status;
    if (device == (DrvScl3300 *)0)
    {
        return DRV_SCL_ARGUMENT;
    }
    status = beginRequest(device, DRV_SCL_OP_SAMPLE, SCL_PHASE_SAMPLE_START);
    if (status == DRV_SCL_OK)
    {
        device->inflightPoint = SCL_POINT_NONE;
        device->expectPoint = SCL_POINT_NONE;
        device->sampleSent = 0U;
        device->sample.statusValid = false;
    }
    return status;
}

int DRV_Scl3300_ReadStatus(DrvScl3300 *device)
{
    if (device == (DrvScl3300 *)0)
    {
        return DRV_SCL_ARGUMENT;
    }
    return beginRequest(device, DRV_SCL_OP_STATUS, SCL_PHASE_STATUS_ECHO);
}

int DRV_Scl3300_ClearStatus(DrvScl3300 *device)
{
    if (device == (DrvScl3300 *)0)
    {
        return DRV_SCL_ARGUMENT;
    }
    return beginRequest(device, DRV_SCL_OP_CLEAR, SCL_PHASE_OP_CLEAR_ECHO);
}

int DRV_Scl3300_ReadIdentity(DrvScl3300 *device)
{
    if (device == (DrvScl3300 *)0)
    {
        return DRV_SCL_ARGUMENT;
    }
    return beginRequest(device, DRV_SCL_OP_IDENTITY, SCL_PHASE_OP_ID_ECHO);
}

int DRV_Scl3300_SoftReset(DrvScl3300 *device)
{
    if (device == (DrvScl3300 *)0)
    {
        return DRV_SCL_ARGUMENT;
    }
    if (device->phase != SCL_PHASE_READY)
    {
        return DRV_SCL_NOT_READY;
    }
    if (device->api.done || (device->api.op != DRV_SCL_OP_NONE))
    {
        return DRV_SCL_BUSY;
    }
    device->api.op = DRV_SCL_OP_RESET;
    device->api.since = BSP_uptimeMs();
    device->fault = 0U;
    device->phase = SCL_PHASE_RESET;
    return DRV_SCL_OK;
}

bool DRV_Scl3300_TakeResult(DrvScl3300 *device, DrvScl3300Result *result)
{
    if ((device == (DrvScl3300 *)0) || (result == (DrvScl3300Result *)0))
    {
        return false;
    }
    if (!device->api.done)
    {
        return false;
    }
    *result = device->api.result;
    device->api.done = false;
    return true;
}

int DRV_Scl3300_GetConfig(const DrvScl3300 *device, DrvScl3300Config *config)
{
    if ((device == (DrvScl3300 *)0) || (config == (DrvScl3300Config *)0))
    {
        return DRV_SCL_ARGUMENT;
    }
    if (device->phase != SCL_PHASE_READY)
    {
        return DRV_SCL_NOT_READY;
    }
    *config = device->config;
    return DRV_SCL_OK;
}

bool DRV_Scl3300_Ready(const DrvScl3300 *device)
{
    return (device != (DrvScl3300 *)0) && device->initialized;
}

int DRV_Scl3300_Fault(const DrvScl3300 *device)
{
    if (device == (DrvScl3300 *)0)
    {
        return DRV_SCL_ARGUMENT;
    }
    return (device->fault == 0U) ? (int)DRV_SCL_OK : -(int)device->fault;
}

uint16_t DRV_Scl3300_LastStatus(const DrvScl3300 *device, bool *valid)
{
    if (device == (DrvScl3300 *)0)
    {
        if (valid != (bool *)0)
        {
            *valid = false;
        }
        return SCL_STATUS_INVALID;
    }
    if (valid != (bool *)0)
    {
        *valid = device->statusValid;
    }
    return device->status;
}

#endif /* APP_CFG_SCL3300_ACTIVE */
