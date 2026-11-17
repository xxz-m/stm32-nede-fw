/** @file drv_scl3300_init.c
 * @brief Driver 层 SCL3300 唤醒、模式配置与器件自检。
 * @details 来源：同工作区主工程 drv_scl3300.c，STM32F103C8T6 / QP/C QV。
 */
#include "app_config.h"

#if APP_CFG_SCL3300_ACTIVE
#include "drv_scl3300_internal.h"
#include "bsp.h"

static SclCmd const kReadWho    = { SCL_ADDR_WHOAMI,   0x0000U,           false };
static SclCmd const kSwReset    = { SCL_ADDR_CMD,      SCL_DATA_SW_RESET, true  };
static SclCmd const kAngEnable  = { SCL_ADDR_ANG_CTRL, SCL_DATA_ANG_EN,   true  };
static SclCmd const kMode1      = { SCL_ADDR_CMD,      SCL_DATA_MODE1,    true  };
static SclCmd const kMode2      = { SCL_ADDR_CMD,      SCL_DATA_MODE2,    true  };
static SclCmd const kMode3      = { SCL_ADDR_CMD,      SCL_DATA_MODE3,    true  };
static SclCmd const kMode4      = { SCL_ADDR_CMD,      SCL_DATA_MODE4,    true  };

/*--------------------------------------------------------------- 初始化推进 */
/**
* @brief 推进器件上电时序（手册 4.2）。
*
* 流程：SW Reset → 收帧 → 等 3 ms → 设模式 → 收帧 → 写 ANG_CTRL → 收帧
*       → 等模式稳定 → 连续读 STATUS → 读 WHOAMI（判 C1h）→ READY
* NOTE (状态含义)：发帧后有些状态已提前切到下一阶段；进入函数先看 frame_pending，
*   收掉上一笔事务再决定是否推进。不能仅凭枚举名称认定 rx 对应哪条命令。
*/
void SCL_InitStep(void) {
    drv_status_t st;

    /* 第一步：如果有一笔事务在飞，先把它收掉 */
    if (SCL_device.frame_pending) {
        if (!SCL_Collect(&st)) {
            return;                       /* 还没完成，下一拍再来 */
        }
        if (st != DRV_OK) {
            SCL_device.last_error = st;
            SCL_RetryLater();
            return;
        }
        switch (SCL_device.init) {
            case SCL_INIT_WAKE_WAIT:
                SCL_device.reset_ms = BSP_uptimeMs();
                return;
            case SCL_INIT_WHOAMI:
                /* WHOAMI 第一帧只提交读取命令，响应仍属于上一条命令。 */
                SCL_device.init = SCL_INIT_WHOAMI_RESP;
                return;
            case SCL_INIT_WHOAMI_RESP:
                /* 手册 6.7：第二帧返回 WHOAMI，固定应为 C1h。 */
                if (!SCL_RxCrcOk() || SCL_RxRs() != SCL_RS_OK ||
                    (SCL_device.rx[0] & 0xFCU) != (SCL_ADDR_WHOAMI << 2) ||
                    SCL_RxData() != SCL_WHOAMI_VALUE) {
                    SCL_device.last_error = DRV_ERR_NODEV;
                    SCL_RetryLater();
                } else {
                    SCL_device.init = SCL_READY;
                }
                return;
            case SCL_INIT_STATUS2: {
                /* 错帧协议：这里收到的是**上一条命令**的应答。第一次进入时上一条是 ANG_CTRL
                 * 写命令（回显地址是 0x0C），从第二次起才是 STATUS 摘要本身。
                 *
                 * NOTE (为什么读到 0 才罢休，2026-10-14 现场实测 + 手册 6.3.1)：只要状态摘要
                 *   里还有**任何**一位，器件就会在**每一条**应答里返回 RS=11（手册 5.1.5），
                 *   于是采样的第一个数据帧必然被判成错误。实测 0x12 = PWR(bit4)+MODE_CHANGE
                 *   (bit1)，两帧回显旧值、第三帧才回到 0x0000。旧实现只发三次读，并且把最后
                 *   那个「已经清零」的应答丢在 WHOAMI 那一拍（错帧协议下它晚到一步），
                 *   因此 READY 时摘要仍可能是脏的，而 status 记的是清除前的旧值。 */
                bool const isStatus = SCL_RxCrcOk() &&
                    ((SCL_device.rx[0] & 0xFCU) == (uint8_t)(SCL_ADDR_STATUS << 2));
                if (!isStatus) {
                    /* 不是 STATUS 的应答（ANG_CTRL 回显、或本帧 CRC 坏）：不算有效读，继续读。 */
                    if (SCL_device.status_reads >= SCL_STATUS_READ_MAX) {
                        SCL_device.last_error = DRV_ERR_BUS;
                        SCL_RetryLater();
                        return;
                    }
                    SCL_device.init = SCL_INIT_STATUS;
                    return;
                }
                SCL_device.status = SCL_RxData();
                SCL_device.status_valid = true;
                if ((SCL_device.status == 0U) && (SCL_RxRs() == SCL_RS_OK)) {
                    SCL_device.init = SCL_INIT_WHOAMI;      /* 摘要干净，去核对器件身份 */
                    return;
                }
                if (((SCL_device.status & SCL_STATUS_FAULT_MASK) != 0U) ||
                    (SCL_device.status_reads >= SCL_STATUS_READ_MAX)) {
                    /* 真故障位，或读满上限仍未清零：交给恢复流程重新初始化器件。 */
                    SCL_device.last_error = DRV_ERR_BUS;
                    SCL_RetryLater();
                    return;
                }
                SCL_device.init = SCL_INIT_STATUS;          /* 还有残留标志（例如复位后的 PWR）：再读一次 */
                return;
            }
            case SCL_INIT_ANG_EN_RESP:
                /* ANG_CTRL 写命令的响应属于上一帧，不能当作 WHOAMI。 */
                SCL_device.reset_ms = BSP_uptimeMs();
                SCL_device.init = SCL_INIT_DISCARD;
                return;
            default:
                /* RESET / SET_MODE / ANG_EN：写命令，直接进入下一阶段 */
                break;
        }
    }

    if (!SCL_GapElapsed()) {
        return;
    }

    switch (SCL_device.init) {
        case SCL_INIT_WAKE:
            if (SCL_Submit(&kMode1, SCL_POINT_NONE, true)) {
                SCL_device.init = SCL_INIT_WAKE_WAIT;
            }
            break;

        case SCL_INIT_WAKE_WAIT:
            if (BSP_uptimeMs() - SCL_device.reset_ms >= APP_CFG_SCL3300_WAKE_WAIT_MS) {
                SCL_device.init = SCL_INIT_RESET;
            }
            break;

        case SCL_INIT_RESET:
            SCL_device.status = SCL_STATUS_INVALID;
            SCL_device.status_valid = false;
            SCL_device.last_error = DRV_OK;
            if (SCL_Submit(&kSwReset, SCL_POINT_NONE, true)) {
                SCL_device.reset_ms = BSP_uptimeMs();
                SCL_device.init = SCL_INIT_AFTER_RESET;
            }
            break;

        case SCL_INIT_AFTER_RESET:
            /* 手册 4.2 第 3 步：SW Reset 后等 3 ms（存储器读取 + 信号路径稳定） */
            if ((uint32_t)(BSP_uptimeMs() - SCL_device.reset_ms) >=
                (uint32_t)APP_CFG_SCL3300_RESET_WAIT_MS) {
                SCL_device.init = SCL_INIT_SET_MODE;
            }
            break;

        case SCL_INIT_SET_MODE: {
            SclCmd const *cmd;
            switch (SCL_device.mode) {
                case 1U:
                    cmd = &kMode1;
                    break;
                case 2U:
                    cmd = &kMode2;
                    break;
                case 4U:
                    cmd = &kMode4;
                    break;
                default:
                    cmd = &kMode3;  /* Mode 3 */
                    break;
            }
            if (SCL_Submit(cmd, SCL_POINT_NONE, true)) {
                SCL_device.init = SCL_INIT_ANG_EN;
            }
            break;
        }

        case SCL_INIT_ANG_EN:
            /* 手册 6.6：不写 ANG_CTRL 就读不到角度输出 */
            if (SCL_Submit(&kAngEnable, SCL_POINT_NONE, true)) {
                SCL_device.init = SCL_INIT_ANG_EN_RESP;
            }
            break;

        case SCL_INIT_WHOAMI:
            (void)SCL_Submit(&kReadWho, SCL_POINT_NONE, true);
            break;

        case SCL_INIT_WHOAMI_RESP:
            /* 第二帧取回真正的 WHOAMI 数据。 */
            (void)SCL_Submit(&kReadWho, SCL_POINT_NONE, false);
            break;

        case SCL_INIT_DISCARD: {
            /* 此状态只检查模式稳定期限；reset_ms 在 ANG_CTRL 事务收回后更新，
             * 因此此处计时起点与软件复位后的 3 ms 等待不同。 */
            uint32_t wait = (SCL_device.mode == 1U) ? 25U :
                            (SCL_device.mode == 2U) ? 15U : 100U;
            if ((uint32_t)(BSP_uptimeMs() - SCL_device.reset_ms) >= wait) {
                SCL_device.status_reads = 0U;   /* 读清计数从进入 STATUS 阶段起算 */
                SCL_device.init = SCL_INIT_STATUS;
            }
            break;
        }
        case SCL_INIT_STATUS:
            /* 每次只提交一条 STATUS 读；清零判定放在下一拍收到的应答上，读到 0 为止。 */
            if (SCL_Submit(&SCL_readStatus, SCL_POINT_NONE, true)) {
                ++SCL_device.status_reads;
                SCL_device.init = SCL_INIT_STATUS2;
            }
            break;
        case SCL_INIT_STATUS2:
            /* 提交分支不会停在判读态（判读态恒有一笔在飞）；留空以防意外落到这里。 */
            break;

        default:
            break;
    }
}
#endif /* APP_CFG_SCL3300_ACTIVE */
