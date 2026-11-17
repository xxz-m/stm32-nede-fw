/** @file drv_scl3300_recovery.c
 * @brief Driver 层 SCL3300 在线故障的 STATUS 读清与退避。
 * @details 来源：同工作区主工程 drv_scl3300.c，STM32F103C8T6 / QP/C QV。
 */
#include "app_config.h"

#if APP_CFG_SCL3300_ACTIVE
#include "drv_scl3300_internal.h"
#include "bsp.h"

/** @brief 已收回事务后放弃本次样本，切换到 STATUS 清除流程。 */
void SCL_StartRecovery(drv_status_t error) {
    SCL_Finish(error);
    SCL_device.recovery_frame = 0U;
    SCL_device.recovery_reset = false;
    SCL_device.status_valid = false;
    /* 重做本点的中间状态必须一起清掉，否则恢复结束后会带着半截重做序列继续采样。 */
    SCL_device.retry_stage = 0U;
    SCL_device.point_retry = 0U;
    SCL_device.init = SCL_RECOVER_STATUS;
}

/** @brief 延迟重启传感器；此时没有未收取的 SPI 事务，片选保持释放。 */
void SCL_RetryLater(void) {
    SCL_device.reset_ms = BSP_uptimeMs();
    SCL_device.init = SCL_RECOVER_WAIT;
}

/** @brief 按手册 6.3.1 的四帧示例清除锁存错误；异常数据始终不向上提交。 */
void SCL_RecoverStep(void) {
    drv_status_t st;
    if (SCL_device.frame_pending) {
        if (!SCL_Collect(&st)) {
            return;
        }
        if (st != DRV_OK) {
            SCL_RetryLater();
            return;
        }
        ++SCL_device.recovery_frame;
        /* 第一帧仍属于之前的采样命令；后续帧才能解释为 STATUS。
         * 连续发送四帧：提交 STATUS → 收锁存值 → 收清除过渡值 → 检查最终状态。
         * 读清过程中旧错误仍可能出现在响应中，因此不要求中间帧的 RS 立即正常。 */
        if (SCL_device.recovery_frame > 1U) {
            if (!SCL_RxCrcOk() ||
                ((SCL_device.rx[0] & 0xFCU) != (SCL_ADDR_STATUS << 2))) {
                SCL_RetryLater();
                return;
            }
            SCL_device.status = SCL_RxData();
            SCL_device.status_valid = true;
            /* NOTE (判据改成故障位掩码，2026-10-14)：原先是「除 SAT 外任何位都判故障」，
             *   而实测锁存的正是 0x12 = PWR(bit4) + MODE_CHANGE(bit1)：
             *     - PWR：手册表 27 写明「复位后此标志置高，**无需操作**」；
             *     - MODE_CHANGE：手册表 27 定义为「模式已被改变」，而模式正是**我们自己**
             *       在初始化/重初始化里写的。
             *   两者都已经被读清（实测第三帧读到 0x0000），却因为这一条被当成器件故障，
             *   于是每一轮采样失败都要再整片重初始化一次——重初始化又会重新置位这两个位，
             *   形成永不收敛的循环。改成只看手册里「需要软件或硬件复位」的真故障位。 */
            if ((SCL_device.status & SCL_STATUS_FAULT_MASK) != 0U) {
                SCL_device.recovery_reset = true;
            }
        }
        if (SCL_device.recovery_frame == 4U) {
            if (!SCL_device.recovery_reset && SCL_RxRs() == SCL_RS_OK && SCL_device.status == 0U) {
                SCL_device.init = SCL_READY;
            } else {
                SCL_RetryLater();
            }
        }
        return;
    }
    if (SCL_GapElapsed()) {
        (void)SCL_Submit(&SCL_readStatus, SCL_POINT_NONE, true);
    }
}
#endif /* APP_CFG_SCL3300_ACTIVE */
