/** @file drv_scl3300_sample.c
 * @brief Driver 层 SCL3300 逐帧轮询和倾角、加速度、温度换算。
 * @details 来源：同工作区主工程 drv_scl3300.c，STM32F103C8T6 / QP/C QV。
 */
#include "app_config.h"

#if APP_CFG_SCL3300_ACTIVE
#include "drv_scl3300_internal.h"
#include "bsp.h"

static SclCmd const kReadAccX   = { SCL_ADDR_ACC_X,    0x0000U,           false };
static SclCmd const kReadAccY   = { SCL_ADDR_ACC_Y,    0x0000U,           false };
static SclCmd const kReadAccZ   = { SCL_ADDR_ACC_Z,    0x0000U,           false };
static SclCmd const kReadTemp   = { SCL_ADDR_TEMP,     0x0000U,           false };
static SclCmd const kReadAngX   = { SCL_ADDR_ANG_X,    0x0000U,           false };
static SclCmd const kReadAngY   = { SCL_ADDR_ANG_Y,    0x0000U,           false };
static SclCmd const kReadAngZ   = { SCL_ADDR_ANG_Z,    0x0000U,           false };

/*! 采样点顺序；`SCL_PointCmd()` 与 `SCL_StorePoint()` 必须共用同一套索引。 */
typedef enum {
    SCL_IDX_ANG_X = 0, /* 倾角 X */
    SCL_IDX_ANG_Y, /* 倾角 Y */
    SCL_IDX_ANG_Z, /* 倾角 Z */
    SCL_IDX_ACC_X, /* 加速度 X */
    SCL_IDX_ACC_Y, /* 加速度 Y */
    SCL_IDX_ACC_Z, /* 加速度 Z */
    SCL_IDX_TEMP /* 片内温度 */
} SclPointIndex;

/*--------------------------------------------------------------- 数据换算 */
/** @brief 倾角换算：16位补码先符号扩展，再按 raw * 9000 / 16384 输出0.01°。
*  NOTE (过零)：必须在批内平均前保留负号；否则负小角度变成约360°，四点平均会产生90°假跳变。
*  显式减65536避免无符号转窄有符号的实现相关行为，不做零点扣除或范围裁剪。 */
static int32_t SCL_RawToAngleCdeg(uint16_t raw) {
    int32_t signed_raw = raw < 0x8000U ? (int32_t)raw : (int32_t)raw - 65536;
    return (signed_raw * APP_CFG_SCL3300_ANG_CDEG_NUM) / APP_CFG_SCL3300_ANG_DIV;
}

/** @brief 加速度换算：按当前测量模式选灵敏度，输出 mg（1 g = 1000 mg）。 */
static int32_t SCL_RawToAccMg(int16_t raw) {
    int32_t lsb_per_g;
    switch (SCL_device.mode) {
        case 1U:
            lsb_per_g = 6000;  /* 手册表 2：Mode 1 = 6000 LSB/g  */
            break;
        case 2U:
            lsb_per_g = 3000;  /* Mode 2 = 3000 LSB/g            */
            break;
        default:
            lsb_per_g = 12000;  /* Mode 3/4 = 12000 LSB/g         */
            break;
    }
    return ((int32_t)raw * 1000) / lsb_per_g;
}

/** @brief 温度换算：`T[°C] = TEMP / 18.9 - 273`，输出 0.01 °C。
*  NOTE (16 位补码)：当前按完整 int16_t 解释 TEMP，不能截成 12 位。
*  整数公式为 raw * 10000 / 1890 - 27300；分母少一个 0 会出现数千度假读数。
*  例如 raw=5634 → 2509，即 25.09°C；先乘后除保留小数精度，最终整数除法截断。 */
static int32_t SCL_RawToTempCC(uint16_t raw) {
    int32_t v = (int32_t)(int16_t)raw;
    return ((v * APP_CFG_SCL3300_TEMP_CC_NUM) / APP_CFG_SCL3300_TEMP_DIV)
           - APP_CFG_SCL3300_TEMP_CC_OFF;
}

/** @brief 采样点索引 → 命令。 */
static SclCmd const *SCL_PointCmd(uint8_t index) {
    switch (index) {
        case SCL_IDX_ANG_X: return &kReadAngX;
        case SCL_IDX_ANG_Y: return &kReadAngY;
        case SCL_IDX_ANG_Z: return &kReadAngZ;
        case SCL_IDX_ACC_X: return &kReadAccX;
        case SCL_IDX_ACC_Y: return &kReadAccY;
        case SCL_IDX_ACC_Z: return &kReadAccZ;
        default:            return &kReadTemp;
    }
}

/** @brief 把一次读到的原始值换算并存入结果快照。 */
static void SCL_StorePoint(uint8_t index, uint16_t raw) {
    switch (index) {
        case SCL_IDX_ANG_X:
            SCL_device.sample.angle_cdeg[DRV_SENSOR_AXIS_X] = SCL_RawToAngleCdeg(raw);
            break;
        case SCL_IDX_ANG_Y:
            SCL_device.sample.angle_cdeg[DRV_SENSOR_AXIS_Y] = SCL_RawToAngleCdeg(raw);
            break;
        case SCL_IDX_ANG_Z:
            SCL_device.sample.angle_cdeg[DRV_SENSOR_AXIS_Z] = SCL_RawToAngleCdeg(raw);
            break;
        case SCL_IDX_ACC_X:
            SCL_device.sample.acc_mg[DRV_SENSOR_AXIS_X] = SCL_RawToAccMg((int16_t)raw);
            break;
        case SCL_IDX_ACC_Y:
            SCL_device.sample.acc_mg[DRV_SENSOR_AXIS_Y] = SCL_RawToAccMg((int16_t)raw);
            break;
        case SCL_IDX_ACC_Z:
            SCL_device.sample.acc_mg[DRV_SENSOR_AXIS_Z] = SCL_RawToAccMg((int16_t)raw);
            break;
        case SCL_IDX_TEMP:
            SCL_device.sample.temp_cC = SCL_RawToTempCC(raw);
            break;
        default: break;
    }
}

/*--------------------------------------------------------------- 采样推进 */
/**
* @brief 推进一次采样作业：逐点按错帧协议「提交命令 → 取数据」。
*
* 每个采样点两帧：
*   第 1 帧 point_first = true  → 提交命令，其响应属于**上一条**命令，丢弃；
*   第 2 帧 point_first = false → 该响应才是本点的数据，校验 CRC 后换算。
*/
void SCL_JobStep(void) {
    drv_status_t st;

    /* 先收上一笔事务 */
    if (SCL_device.frame_pending) {
        if (!SCL_Collect(&st)) {
            return;
        }
        if (st != DRV_OK) {
            SCL_StartRecovery(st);
            return;
        }
        if (!SCL_device.point_first) {
            /* 先验证 CRC：帧内不一致属于总线/信号完整性问题，重做本点没有意义，直接走恢复。 */
            if (!SCL_RxCrcOk() || (SCL_device.rx[0] & 0xFCU) != (uint8_t)(SCL_PointCmd(SCL_device.point)->addr << 2)) {
                SCL_StartRecovery(DRV_ERR_BUS);
                return;
            }
            if (SCL_RxRs() != SCL_RS_OK) {
                /* NOTE (RS≠01 不再直接作废整批，2026-10-14 现场实测)：手册 5.1.5 规定
                 *   「状态摘要寄存器中有**任何**标志活动时，RS 位显示错误（'11'）」，
                 *   而摘要里可能只锁存了我们自己造成的位——复位后的 PWR（表 27：置位属
                 *   正常、无需处理）与改模式后的 MODE_CHANGE。手册 6.3 又说明摘要读一次
                 *   即复位。旧实现一遇到 RS≠01 就判整批失败，于是每个上报周期都白丢一次
                 *   采样（用户实测就是这个现象）。这里改成：先插一条 STATUS 读把摘要读清，
                 *   再重做本点，最多 SCL_POINT_RETRY_MAX 次；仍失败才进恢复流程。 */
                if (SCL_device.point_retry < SCL_POINT_RETRY_MAX) {
                    ++SCL_device.point_retry;
                    SCL_device.retry_stage = 1U;
                    return;
                }
                SCL_StartRecovery(DRV_ERR_BUS);
                return;
            }
            SCL_device.point_retry = 0U;    /* 本点成功，重做预算清零 */
            SCL_StorePoint(SCL_device.point, SCL_RxData());
            ++SCL_device.point;
            /* NOTE (必须复位 point_first)：下一个点又是「先提交命令」。
             * 忘记复位会把上一个寄存器的响应存入下一个量；旧响应的 CRC 仍可能正确，
             * 因此 CRC 通过只能证明帧内一致，不能证明命令与数据对应正确。 */
            SCL_device.point_first = true;
            if (SCL_device.point >= SCL_POINT_COUNT) {
                SCL_device.sample.status = SCL_device.status;
                SCL_device.sample.status_valid = SCL_device.status_valid;
                SCL_Finish(DRV_OK);
            }
        } else {
            /* 第一帧收完才能切换为取数据帧。 */
            SCL_device.point_first = false;
        }
        return;
    }

    /* 再发起下一帧 */
    if (!SCL_GapElapsed()) {
        return;
    }
    /* 重做本点的三帧序列：① STATUS 读（把摘要读清，其应答在下一帧被丢弃）
     * ② 本点命令帧（回显丢弃）③ 本点数据帧（真正判读）。错帧协议下缺一不可。 */
    switch (SCL_device.retry_stage) {
        case 1U:
            if (SCL_Submit(&SCL_readStatus, SCL_device.point, true)) {
                SCL_device.retry_stage = 2U;
            }
            return;
        case 2U:
            if (SCL_Submit(SCL_PointCmd(SCL_device.point), SCL_device.point, true)) {
                SCL_device.retry_stage = 3U;
            }
            return;
        case 3U:
            if (SCL_Submit(SCL_PointCmd(SCL_device.point), SCL_device.point, false)) {
                SCL_device.retry_stage = 0U;
            }
            return;
        default:
            break;
    }
    (void)SCL_Submit(SCL_PointCmd(SCL_device.point), SCL_device.point, SCL_device.point_first);

}
#endif /* APP_CFG_SCL3300_ACTIVE */
