/** @file drv_scl3300.c
 * @brief Driver 层 SCL3300-D01 非阻塞作业接口和状态调度。
 * @details 来源：同工作区主工程 drv_scl3300.c，STM32F103C8T6 / QP/C QV。
 */
#include "app_config.h"

#if APP_CFG_SCL3300_ACTIVE
#include "drv_scl3300_internal.h"
#include "bsp.h"
#include <string.h>

SclDriver SCL_device;

/** @brief 作业收尾：记录错误码并进入终态；调用前必须已收回事务，本函数不释放 BSP 所有权。 */
void SCL_Finish(drv_status_t result) {
    SCL_device.last_error = result;
    SCL_device.job = (result == DRV_OK) ? SCL_JOB_DONE : SCL_JOB_FAILED;
    SCL_device.frame_pending = false;
    SCL_device.point = SCL_POINT_NONE;
}

/*--------------------------------------------------------------- 对外接口 */
/** @brief 重置软件上下文；仅在启动且无本驱动未收取 SPI 事务时调用，不同步复位硬件。 */
drv_status_t DRV_Sensor_Init(void) {
    (void)memset(&SCL_device, 0, sizeof(SCL_device));
    SCL_device.init = SCL_INIT_WAKE;
    SCL_device.job = SCL_JOB_NONE;
    SCL_device.mode = APP_CFG_SCL3300_MODE;
    SCL_device.last_error = DRV_OK;
    SCL_device.frame_pending = false;
    SCL_device.point = SCL_POINT_NONE;
    SCL_device.point_first = true;
    SCL_device.status = SCL_STATUS_INVALID;
    SCL_device.status_valid = false;
    return DRV_OK;
}

/** @brief 器件就绪后才能采样。 */
bool DRV_Sensor_IsReady(void) {
    return SCL_device.init == SCL_READY;
}

/** @brief 切换测量模式并重新初始化。 */
drv_status_t DRV_Sensor_SetMode(uint8_t mode) {
    if (mode < 1U || mode > 4U) { return DRV_ERR_PARAM; }
    if (mode == SCL_device.mode) { return DRV_OK; }
    if (SCL_device.init != SCL_READY || SCL_device.job != SCL_JOB_NONE || SCL_device.frame_pending) {
        return DRV_ERR_BUSY;
    }
    /* NOTE (模式边界)：复用复位、模式写入、等待、STATUS清除和自检流程。
     * 不直接重置整个上下文，避免覆盖 DMA 正在访问的缓冲或丢弃结果。 */
    SCL_device.mode = mode;
    SCL_device.init = SCL_INIT_RESET;
    SCL_device.status = SCL_STATUS_INVALID;
    SCL_device.status_valid = false;
    SCL_device.last_error = DRV_OK;
    return DRV_OK;
}
/** @brief 返回当前模式。 */
uint8_t DRV_Sensor_Mode(void) { return SCL_device.mode; }

/** @brief 推进恢复、初始化或采样其中一小步。 */
void DRV_Sensor_Process(void) {
    drv_status_t st;
    if (SCL_device.init == SCL_RECOVER_STATUS) {
        SCL_RecoverStep();
        return;
    }
    if (SCL_device.init == SCL_RECOVER_WAIT) {
        if ((uint32_t)(BSP_uptimeMs() - SCL_device.reset_ms) >=
            APP_CFG_SCL3300_RECOVERY_DELAY_MS) {
            SCL_device.init = SCL_INIT_WAKE;
        }
        return;
    }
    /* 作业整体期限由 JOB_TIMEOUT_MS 决定（当前 1500 ms），不等同于单帧 DMA 超时。 */
    if ((SCL_device.job == SCL_JOB_RUNNING) &&
        ((uint32_t)(BSP_uptimeMs() - SCL_device.job_ms) >=
         (uint32_t)APP_CFG_SCL3300_JOB_TIMEOUT_MS)) {
        /* 不能丢弃未收取的 BSP 所有权，否则片选无法释放。 */
        if (SCL_device.frame_pending && !SCL_Collect(&st)) {
            return;
        }
        SCL_Finish(DRV_ERR_TIMEOUT);
        SCL_RetryLater();
        return;
    }

    if (SCL_device.init != SCL_READY) {
        SCL_InitStep();
        return;
    }
    if (SCL_device.job == SCL_JOB_RUNNING) {
        SCL_JobStep();
    }
}

/** @brief 建立一份新采样作业，首帧由后续 Process 发起；调用方应先取走上次终态结果。 */
drv_status_t DRV_Sensor_StartSample(void) {
    if (!DRV_Sensor_IsReady()) {
        return DRV_ERR_NODEV;
    }
    if (SCL_device.job != SCL_JOB_NONE) {
        return DRV_ERR_BUSY;
    }
    SCL_device.job = SCL_JOB_RUNNING;
    SCL_device.job_ms = BSP_uptimeMs();
    SCL_device.last_error = DRV_OK;
    SCL_device.point = 0U;
    SCL_device.point_first = true;
    SCL_device.retry_stage = 0U;    /* 新作业从第一个点正常开始，不继承上一次的重做序列 */
    SCL_device.point_retry = 0U;
    SCL_device.sample.status_valid = false;
    return DRV_OK;
}

/** @brief 查询待消费的采样结果。 */
bool DRV_Sensor_IsDone(void) {
    return (SCL_device.job == SCL_JOB_DONE) || (SCL_device.job == SCL_JOB_FAILED);
}

/** @brief 消费成功快照或失败错误码；只有 DRV_OK 才写 out，消费后清除作业终态。 */
drv_status_t DRV_Sensor_GetSample(DrvSensorSample *out) {
    drv_status_t result;
    if (out == (DrvSensorSample *)0) {
        return DRV_ERR_PARAM;
    }
    if (SCL_device.job == SCL_JOB_FAILED) {
        /* 失败也必须消费；否则上层会反复看到同一终态，不能把失败误报为仍在 BUSY。 */
        result = SCL_device.last_error;
        SCL_device.job = SCL_JOB_NONE;
        return result;
    }
    if (SCL_device.job != SCL_JOB_DONE) {
        return DRV_ERR_BUSY;
    }
    *out = SCL_device.sample;
    SCL_device.job = SCL_JOB_NONE;
    return DRV_OK;
}

/** @brief 查询最近保存的错误，不消费作业；新采样或重新初始化时会重置，非永久故障记录。 */
drv_status_t DRV_Sensor_LastError(void) {
    return SCL_device.last_error;
}
#endif /* APP_CFG_SCL3300_ACTIVE */
