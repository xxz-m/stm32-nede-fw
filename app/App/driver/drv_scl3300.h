/** @file drv_scl3300.h
 * @brief Driver 层 SCL3300-D01 三轴倾角仪，STM32F103C8T6 / QP/C QV。
 * @details 移植自同工作区主工程，由 Sensor AO 独占调用。
 */
#ifndef DRV_SCL3300_H
#define DRV_SCL3300_H

#include <stdint.h>
#include <stdbool.h>

/* Driver 层公共类型（drv_status_t）。 */
#include "drv_types.h"

/*--------------------------------------------------------------- 物理量标度 */
/*! 倾角标度：0.01°（例如 1234 表示 12.34°）。
*  NOTE (类型与实现)：原始值按16位补码符号扩展，再换算；
*  下列范围宏不参与驱动裁剪，只表示 Mode 3/4 的范围。 */
#define DRV_SENSOR_ANGLE_CDEG_MIN   (-1000)   /* Mode 3/4 量程 ±10.00° */
#define DRV_SENSOR_ANGLE_CDEG_MAX   ( 1000)

/*! 温度标度：0.01 °C（例如 2350 表示 23.50 °C）。
*  NOTE：这是**芯片自身温度**（SCL3300 内部温度传感器），用作温度补偿与诊断，
*  不是环境气温——芯片自热会让它略高于环境。 */
#define DRV_SENSOR_TEMP_CC_SCALE    (100)

/*! 加速度标度：毫 g（mg，1 g = 1000 mg，表示加速度而非质量）。有符号。 */
#define DRV_SENSOR_ACC_MG_SCALE     (1000)

/*! 三轴编号：与器件 X/Y/Z 对应。 */
typedef enum {
    DRV_SENSOR_AXIS_X = 0, /* 轴与轴数 */
    DRV_SENSOR_AXIS_Y, /* 轴与轴数 */
    DRV_SENSOR_AXIS_Z, /* 轴与轴数 */
    DRV_SENSOR_AXIS_COUNT /* 轴与轴数 */
} drv_scl3300_axis_t;

/*! 一次采样的结果快照（全部为已换算的工程量，可直接上报）。 */
typedef struct {
    int32_t angle_cdeg[DRV_SENSOR_AXIS_COUNT]; /*!< 三轴倾角，0.01°        */
    int32_t acc_mg[DRV_SENSOR_AXIS_COUNT];     /*!< 三轴加速度，mg         */
    int32_t temp_cC;                           /*!< 片内温度，0.01 °C      */
    uint16_t status;                           /*!< 最近一次读到的 STATUS  */
    bool    status_valid;                      /*!< 是否已取得 STATUS；有效不等于无故障 */
} DrvSensorSample;

/*--------------------------------------------------------------- 生命周期 */
/** @brief 重置软件状态；调用方必须先取消或收回旧 SPI 事务。 */
drv_status_t DRV_Sensor_Init(void);
/** @brief 记录模式 1～4 并重新自检；只能在驱动就绪且空闲时更改。 */
drv_status_t DRV_Sensor_SetMode(uint8_t mode);
/** @brief 读取本轮测量模式。 */
uint8_t DRV_Sensor_Mode(void);
/** @brief 按 SPI 通知和周期时间事件推进初始化、采样或恢复。 */
void DRV_Sensor_Process(void);
/** @brief 查询是否已自检通过，可以发起采样。 */
bool DRV_Sensor_IsReady(void);

/*--------------------------------------------------------------- 采样作业 */
/** @brief 发起一次采样（非阻塞）；调用方应先取走上一份成功或失败结果。
* @return DRV_OK = 已受理；DRV_ERR_BUSY = 上一次作业还没结束；
*         DRV_ERR_NODEV = 器件未就绪
*/
drv_status_t DRV_Sensor_StartSample(void);

/** @brief 作业是否进入成功或失败终态；true 不表示采样一定成功，需调用 GetSample 判定。 */
bool DRV_Sensor_IsDone(void);

/** @brief 取走成功快照或失败错误码；两种终态消费后 IsDone 都返回 false。
* @param out 输出：仅返回 DRV_OK 时写入完整快照，其他返回值保持原缓冲不变
* @return DRV_OK = 成功；DRV_ERR_PARAM = 空指针；DRV_ERR_BUSY = 无成功/失败结果可取；
*         DRV_ERR_BUS / DRV_ERR_TIMEOUT = 当前作业失败，错误已消费
*/
drv_status_t DRV_Sensor_GetSample(DrvSensorSample *out);

/** @brief 查询最近保存的错误码，不消费结果；新采样或重新初始化会重置，不是历史错误计数。 */
drv_status_t DRV_Sensor_LastError(void);

#endif /* DRV_SCL3300_H */
