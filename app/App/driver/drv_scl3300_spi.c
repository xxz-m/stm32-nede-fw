/** @file drv_scl3300_spi.c
 * @brief Driver 层 SCL3300 错帧组帧、CRC8 和 SPI DMA 事务。
 * @details 来源：同工作区主工程 drv_scl3300.c，STM32F103C8T6 / QP/C QV。
 */
#include "app_config.h"

#if APP_CFG_SCL3300_ACTIVE
#include "drv_scl3300_internal.h"
#include "bsp.h"

/* NOTE (错帧协议)：本帧 MISO 对应上一条命令。传输一帧 4 字节，Mode 0，MSB 在前。
 * DMA 完成后还必须由 BSP_spiTake 确认 BSY 清除并释放 CS，才能开始帧间等待。 */
SclCmd const SCL_readStatus = { SCL_ADDR_STATUS,   0x0000U,           false };

/*--------------------------------------------------------------- CRC（手册 Figure 15） */
/** @brief CRC 的逐位推进；与手册 Figure 15 的 CRC8() 完全一致。 */
static uint8_t SCL_Crc8(uint8_t bit_value, uint8_t crc) {
    uint8_t temp = (uint8_t)(crc & 0x80U);
    if (bit_value == 0x01U) {
        temp ^= 0x80U;
    }
    crc = (uint8_t)(crc << 1);
    if (temp > 0U) {
        crc ^= 0x1DU;
    }
    return crc;
}

/**
* @brief 计算 32 位 dword 高 24 位的 CRC（低 8 位是 CRC 字段本身，不参与）。
* @param data32 待计算的值；只有 [31:8] 参与计算
* @return CRC 字节（结果已取反）
*/
static uint8_t SCL_CalcCrc(uint32_t data32) {
    uint8_t crc = 0xFFU;
    uint8_t i;
    for (i = 31U; i > 7U; --i) {
        crc = SCL_Crc8((uint8_t)((data32 >> i) & 0x01U), crc);
    }
    return (uint8_t)(~crc);
}

/**
* @brief 按手册 5.1.3 组装一条完整的 32 位命令帧。
* @param cmd 命令描述
* @param out 输出：4 字节，MSB first 的发送顺序
*/
static void SCL_BuildFrame(SclCmd const *cmd, uint8_t out[SCL_FRAME_LEN]) {
    uint32_t op = (uint32_t)((cmd->write ? 0x20U : 0x00U) | (cmd->addr & 0x1FU));
    /* 当前固定命令的 D 高字节均为 0；data 已包含动作字节的位置，不能再左移 8 位。
     * 例如读 ANG_X：地址 0x09 << 2 = 首字节 0x24，组帧后为 24 00 00 C7。 */
    uint32_t val = ((op << 26) | ((uint32_t)cmd->data & 0xFFFFU)) & 0xFFFFFF00UL;
    uint32_t frame = val | (uint32_t)SCL_CalcCrc(val);
    out[0] = (uint8_t)(frame >> 24);
    out[1] = (uint8_t)(frame >> 16);
    out[2] = (uint8_t)(frame >> 8);
    out[3] = (uint8_t)(frame);
}

/*--------------------------------------------------------------- 响应解析 */
/** @brief 取数据字段 D[23:8]：rx[1] 为高字节，rx[2] 为低字节，与 MCU 内存端序无关。 */
uint16_t SCL_RxData(void) {
    return (uint16_t)((uint16_t)SCL_device.rx[2] | ((uint16_t)SCL_device.rx[1] << 8));
}

/** @brief 取 MISO 的 RS 位（首字节低 2 位）：01 = 正常，11 = 错误。 */
uint8_t SCL_RxRs(void) {
    return (uint8_t)(SCL_device.rx[0] & 0x03U);
}

/** @brief 校验响应帧的 CRC（拿收到的整 32 位重算，与收到的 CRC 字节比）。 */
bool SCL_RxCrcOk(void) {
    uint32_t got = ((uint32_t)SCL_device.rx[0] << 24) | ((uint32_t)SCL_device.rx[1] << 16) |
                   ((uint32_t)SCL_device.rx[2] << 8) | (uint32_t)SCL_device.rx[3];
    return SCL_CalcCrc(got & 0xFFFFFF00UL) == SCL_device.rx[3];
}

/*--------------------------------------------------------------- 帧调度 */
/** @brief 帧间隔是否已满（CSB 高 ≥ 手册要求的 10 µs，这里按配置留足裕量）。 */
bool SCL_GapElapsed(void) {
    /* 用微秒时基避免毫秒分辨率导致 CS 高电平过短。 */
    return BSP_uptimeUs() - SCL_device.last_bus_us >= APP_CFG_SCL3300_FRAME_GAP_US;
}

/**
* @brief 发起一帧（一次 4 字节 SPI 事务），随后立刻返回。
* @param cmd 要发送的命令
* @param point 该响应归属的采样点；SCL_POINT_NONE = 与采样无关（初始化用）
* @param first true = 该点的第 1 帧（提交命令）；false = 第 2 帧（取数据）
* @return true = BSP 已受理，不表示数据已读回；false = 本拍未发出，后续 Process 再试
*/
bool SCL_Submit(SclCmd const *cmd, uint8_t point, bool first) {
    SCL_BuildFrame(cmd, SCL_device.tx);
    if (!BSP_spiStart(SCL_device.tx, SCL_FRAME_LEN)) {
        return false;
    }
    SCL_device.frame_ms = BSP_uptimeMs();
    SCL_device.point = point;
    SCL_device.point_first = first;
    SCL_device.frame_pending = true;
    return true;
}

/** @brief 取走已完成事务并释放 SPI 所有权；未完成返回 false，result 接收总线结果。 */
bool SCL_Collect(drv_status_t *result) {
    int const transfer = BSP_spiTake(SCL_device.rx, SCL_FRAME_LEN);
    if (transfer == 0 && BSP_uptimeMs() - SCL_device.frame_ms < APP_CFG_SCL3300_XFER_TIMEOUT_MS) {
        return false;
    }
    if (transfer <= 0) {
        BSP_spiCancel();
    }
    *result = transfer > 0 ? DRV_OK : (transfer == 0 ? DRV_ERR_TIMEOUT : DRV_ERR_BUS);
    SCL_device.last_bus_us = BSP_uptimeUs();
    SCL_device.frame_pending = false;
    return true;
}
#endif /* APP_CFG_SCL3300_ACTIVE */
