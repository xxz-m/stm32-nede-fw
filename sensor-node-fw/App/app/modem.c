/*============================================================================
* modem.c —— AO_Modem：4G 模组入网、云端 MQTT 维持与周期上报
* 层次定位：App 层；QP/QV 适配只存在于本文件，组件保持平台无关。
*
* 非阻塞推进方式（与 AO_Ble 同构）：
*   - MODEM_PROCESS_SIG：APP_CFG_MODEM_PROCESS_PERIOD_MS 的时间事件，周期调
*     Modem_Component_Process()，由组件内部按期限推进 AT 命令；
*   - MODEM_RX_SIG：模组串口（`APP_CFG_MODEM_UART_ID` 指定的那一路）收到字节时由
*     BSP 的 sink 投递，再调一次 Process 尽快吃掉；
*   - MODEM_MEASUREMENT_SIG：AO_Sensor 的采样快照，只更新组件里的数据字段；
*   - SYS_REPORT_REQUEST_SIG：所有业务来源的统一采样上报请求，最多保留一条待发。
* 各类事件都只做「喂进去 + 立刻返回」，没有任何就地等待。
*===========================================================================*/
#include "modem.h"
/* NOTE (顺序)：app_config.h 必须先于守卫被包含，否则 APP_CFG_MODEM_ENABLE 未定义、
* 在预处理里按 0 处理，开了功能也照样把整个模块编译掉。 */
#include "app_config.h"
#include "app_power.h"
#include "app_health.h"

/* 关掉 4G 时整个模块在编译期消失：bsp_modem_uart.h 同样只在
* APP_CFG_MODEM_ENABLE != 0 时声明接口，这里若不留守卫会出现隐式声明。
* 装配、事件池与采样快照投递的守卫在 app.c / sensor.c。 */
#if (APP_CFG_MODEM_ENABLE != 0U)

#include "app_prio.h"
#include "app_signals.h"
#include "app_command.h"
#include "bsp.h"
#include "command_dispatch.h"
#include "app_register.h"
#include "cloud_command.h"
#include "measurement_config.h"
#include "modem_history.h"
#include "modem_clock.h"
#include "modem_power.h"
#include "bsp_rtc.h"
#include "modem_component.h"
#include "store.h"
#include "svc_log.h"
#include "modem_report.h"
#include "modem_fault.h"
#include "report_period.h"
#include "drv_button.h"
#include "sensor.h"
#include "ble.h"

#include <string.h>

Q_DEFINE_THIS_MODULE("modem")
void Q_onAssert(char const * const module, int loc);

typedef struct {
    QActive super;
    QTimeEvt processEvt;
#if APP_CFG_STOP_ENABLE != 0U
    QTimeEvt periodEvt;
    uint32_t scheduleMs;
#endif
    ModemComponent component;
    ModemPort port;
    ModemConfig config;
    DrvButton button;
    ModemReportRequest manualReport;
    AppRegisterSnapshot registers;
    ModemHistory history;
    ModemClock clock;
    ModemPower power;
    bool scheduleStarted, roundSample, drainLogged, roundPending;
    uint32_t prepareStarted, prepareLogMs;
    uint32_t faultAttempted, cooldownUntil, drainDiagMs;
    bool reportWaiting, firstSample;
    bool measurementValid;
    bool samplePending;
    uint32_t signalRevision; /* 信号查询完成序号，用事件通知蓝牙最新 CSQ。 */
    uint32_t reportTicks;    /* 距离下次周期上报的 Process 计数 */
    uint32_t cellTicks;      /* 距离下次查小区信息的 Process 计数 */
    uint32_t sessionTicks;   /* 距离下次连接状态复核的 Process 计数 */
    uint16_t retryTicks;     /* 失败后距重连的 Process 计数     */
    uint8_t startupTicks;    /* 上电等待模组启动的 Process 计数 */
    uint8_t attempts;        /* 已尝试的连接次数                */
    bool started;
    bool failureLogged;
    bool readyLogged;
    bool identityLogged;     /* 已就"设备身份(SN)不可用"打过告警，避免每拍刷屏 */
} Modem;

static Modem l_modem;
QActive * const AO_Modem = &l_modem.super;
static QEvt const *l_queue[12];
/** @brief 先更新待发快照再检查下线期限，保护10秒补传边界与发送后的持久确认。 */
static void updatePower(Modem *me) {
    bool pending=me->component.report_enabled &&
        (!me->history.ready || me->history.available || me->history.save_pending ||
         me->history.complete_sequence || me->history.inflight_sequence ||
         me->samplePending || me->reportWaiting);
    App_ModemPower_Work(&me->power,pending);
    App_ModemPower_Tick(&me->power,BSP_uptimeMs());
}
/** @brief 投递采样请求，不调用另一个 AO 的状态机。 */
static void requestMeasurement(Modem *me) {
    uint64_t time;
    if(!BSP_rtcNowMs(&time)) {
        /* 尚未校时仍允许本地/BLE获得新数据；云端历史不能伪造绝对时间。 */
        if(me->reportWaiting) { (void)Sensor_RequestSample(SENSOR_TARGET_BLE); me->reportWaiting=false; }
        return;
    }
    if (!me->samplePending && !me->history.save_pending && me->history.ready && BSP_rtcNowMs(&time) && Sensor_RequestSample(SENSOR_TARGET_CLOUD)) {
        me->samplePending = true;
        me->roundSample = true;
        me->measurementValid = false;
        me->reportWaiting=false;
        if(Modem_Component_IsReady(&me->component)) { Modem_Component_RequestSignal(&me->component); }
    }
}
/** @brief 消费组件终态；成功打印实际冻结的 JSON，失败不打印测量数据。 */
static void consumeComponentResult(Modem *me) {
    bool success;
    App_ModemFault_Consume(&me->component,me->faultAttempted);
    char const *json = Modem_Component_TakeReportResult(&me->component, &success);
    if (json != (char const *)0) {
        BSP_faultCheckpoint(4U,MODEM_PROCESS_SIG,BSP_FAULT_STAGE_ACK,me->history.inflight_sequence);
        App_ModemHistory_Published(&me->history,success,BSP_uptimeMs());
        if (success) {
            App_ModemPower_Published(&me->power);
            LOG_WRITE("cloud> sent "); LOG_WRITE(json); LOG_WRITE("\r\n");
        } else { LOG_W("modem: publish failed reason=%u", (unsigned)me->component.failure); }
    }
#if APP_CFG_BLE_ENABLE != 0U
    if (me->signalRevision != me->component.signal_revision) {
        BleSignalEvt *evt = Q_NEW(BleSignalEvt, SYS_BLE_SIGNAL_SIG);
        me->signalRevision = me->component.signal_revision;
        evt->signal = me->component.data.signal_quality;
        QACTIVE_POST(AO_Ble, &evt->super, me);
    }
#endif
}

static QState active(Modem * const me, QEvt const * const e);

/* 时间参数统一由毫秒配置换算成 Process 周期数，避免散落裸数字。 */
#define MODEM_PROCESS_TICKS ((APP_CFG_MODEM_PROCESS_PERIOD_MS * BSP_TICKS_PER_SEC) / 1000U)
#define MODEM_PERIOD_TICKS(ms_) \
    (((ms_) + APP_CFG_MODEM_PROCESS_PERIOD_MS - 1U) / APP_CFG_MODEM_PROCESS_PERIOD_MS)
#define MODEM_STARTUP_TICKS MODEM_PERIOD_TICKS(APP_CFG_MODEM_STARTUP_DELAY_MS)
#define MODEM_RETRY_TICKS   MODEM_PERIOD_TICKS(APP_CFG_MODEM_RECONNECT_PERIOD_S * 1000U)
/* NOTE (2026-09-28 改为运行期取值)：周期上报的间隔**不再是编译期常量**——它现在是业务
 * 参数 `transintvl`（1~20 分钟，掉电保存在 EEPROM，可用 `AT+TRANSINTVL=<n>` 在线修改），
 * 因此原 `MODEM_REPORT_TICKS` 宏已由下面的 `reportIntervalTicks()` 取代。 */
#define MODEM_CELL_TICKS    MODEM_PERIOD_TICKS(APP_CFG_MODEM_CELL_REFRESH_PERIOD_S * 1000U)
#define MODEM_SESSION_TICKS MODEM_PERIOD_TICKS(APP_CFG_MODEM_SESSION_CHECK_PERIOD_S * 1000U)

/*--------------------------------------------------------------------------*/
/* 周期上报间隔（业务参数 `transintvl`，单位分钟） ---------------------------*/
/**
 * @brief 当前上报间隔（分钟）：取自参数影子，非法或越界时回落到出厂默认值。
 *
 * NOTE (为什么每个 Process 周期都读一次)：`transintvl` 的真相在参数影子（上电时被
 *   EEPROM 里的有效记录覆盖编译期默认值），而 `AT+TRANSINTVL=<n>` 只改影子就立刻返回。
 *   AO 在这里每拍读一次，就自然做到「改完立即生效、不必重启」；代价只是一次数组下标
 *   加一次短字符串解析，**不碰 I2C 总线**，放在 100 ms 周期里毫无压力。
 * NOTE (为什么还要夹一次范围)：介质里可能写着旧固件的值（那时上限是 1440），也可能被
 *   外部写坏。这里兜底，保证换算出的节奏永远是 1~20 分钟。
 */
static uint32_t reportIntervalMin(void) {
    return App_ReportPeriod_Minutes();
}

/** @brief 上报间隔换算成 Process 周期数（至少 1 拍：算出 0 会变成每拍都上报）。 */
#if APP_CFG_STOP_ENABLE == 0U
static uint32_t reportIntervalTicks(void) {
    uint32_t ticks = MODEM_PERIOD_TICKS(App_ReportPeriod_Milliseconds());

    return (ticks == 0U) ? 1U : ticks;
}
#endif

/** @brief 把可移植组件 trace 适配到现有异步日志。 */
static void componentTrace(void *context, char const *text) {
    (void)context;
    LOG_D("4g-core: %s", text);
}

/** @brief 设备身份（参数 `sn`）是否可用于拼 MQTT `clientId` 与主题。
*
* NOTE (为什么要有这道闸，2026-09-28)：`deviceId` 从编译期宏改成了**运行期取参数 `sn`**
*   （串口刷写、掉电保存），代价是"值可能不合法"。非法值的后果是**静默**的：
*   `sensor-product//command` 在 MQTT 里是合法主题，模组订阅照样回 `+MQTTSUBACK`，
*   只是永远收不到平台的消息——与 `08-改动日志` 里 `#51` 踩的是同一类坑。
*   所以宁可不启动 4G，也要把原因明确打到串口上。
*
* NOTE (判据在 Service 层)：`SVC_Param_CheckDeviceId()` 与命令层写参数时用的是
*   同一个函数，避免"写入放行、启动拒绝"这种两边不一致的偏差。
*/
static bool identityUsable(void) {
    return SVC_Param_CheckDeviceId(App_Store_Value(SVC_PARAM_BLE_SN),
                                   (uint8_t *)0) == SVC_DEVICE_ID_OK;
}

/** @brief 身份不可用时每个周期检查一次，但**只告警一次**（避免刷屏）。
*
* NOTE (日志必须带原因，2026-09-28 当天补)：判据上线当天就被自己坑了一次——只打
*   "unusable" 看不出到底哪里不合法。现在带原因码、出错下标与那一个字节，
*   **仍然不打印值本身**（它决定 MQTT 主题，进日志等于把设备身份写进串口历史）。 */
static void noteIdentityUnusable(Modem *me) {
    if (!me->identityLogged) {
        char const *sn = App_Store_Value(SVC_PARAM_BLE_SN);
        uint8_t badIndex = 0U;
        SvcDeviceIdStatus const status = SVC_Param_CheckDeviceId(sn, &badIndex);

        me->identityLogged = true;
        LOG_E("modem: device SN unusable reason=%u pos=%u ch=0x%02X len=%u "
              "-> 4G disabled; provision it: AT+SN=\"<device-id>\"",
              (unsigned)status,
              (unsigned)badIndex,
              (unsigned)(uint8_t)sn[badIndex],
              (unsigned)strlen(sn));
    }
}

/** @brief 记录实际GPIO配置/锁存/输入，round on不再被误认为硬件反馈。 */
static void logPowerPins(char const *phase) {
    BspModemPowerDiag d;
    BSP_modemPowerDiag(&d);
    /* STM32F1 CRH每引脚4位：PB8偏移0、PB9偏移4；当前推挽2MHz为0x2。 */
    LOG_I("modem-power: gpio %s clk=%u pb9_cfg=0x%lX pb9_out=%lu pb9_in=%lu pb8_cfg=0x%lX pb8_out=%lu pb8_in=%lu",
          phase,(unsigned)d.clock_enabled,(unsigned long)((d.crh>>4U)&15U),
          (unsigned long)((d.odr>>9U)&1U),(unsigned long)((d.idr>>9U)&1U),
          (unsigned long)(d.crh&15U),(unsigned long)((d.odr>>8U)&1U),(unsigned long)((d.idr>>8U)&1U));
}
/** @brief 区分组件入队、HAL接受和UART完成；不把软件发送日志当成波形证据。 */
static void logTxState(char const *phase) {
    BspModemTxDiag d;
    BSP_modemTxDiag(&d);
    LOG_I("modem-tx: %s put=%lu start=%lu done=%lu queued=%u busy=%u left=%u hal=%lu status=%u errors=%lu cfg=0x%X level=%u remap=%u",
        phase,(unsigned long)d.put,(unsigned long)d.started,(unsigned long)d.done,
        (unsigned)d.queued,(unsigned)d.busy,(unsigned)d.hal_left,(unsigned long)d.hal_state,
        (unsigned)d.last_status,(unsigned long)d.start_errors,(unsigned)d.tx_cfg,(unsigned)d.tx_level,(unsigned)d.remap);
}
/** @brief 连接失败时打印一次诊断读数。 */
static void logFailure(Modem *me) {
    BspModemDiag diag;

    BSP_modemUartDiag(&diag);
    logPowerPins("failed");
    logTxState("failed");
    /* NOTE (寄存器快照，2026-09-30 加)：`rx=0` 光看计数**分不清四种原因**，现场为此在示波器上
    *   耗了很久。把外设状态一并打出来即可当场分开：
    *     ① `cr1` 的位 5（`RXNEIE`）= 0 → **接收根本没武装**（软件）；
    *     ② `nvic` = 0                  → **中断没使能**（软件）；
    *     ③ `brr`不是该速率的分频值 → 波特率没写进外设（PCLK1=24MHz，115200约0x00D0）；
    *     ④ 以上都正常而 rx 仍为 0        → **引脚上确实没有信号**（回到硬件查电平与接线）。
    *   读寄存器的动作在 BSP 层（`BSP_modemUartDiag()`）：App 层不得直接接触寄存器（AGENTS 5.1）。 */
    /* NOTE (rx 字段，2026-09-27 加)：uart_err 只能说明「收到了畸形字节」，
    *   区分不了「线上一片安静」和「对方根本不应答」——而波特率配错正好属于后者
    *   （模组听不懂就不会回，我们这边也收不到任何字节、uart_err 一直是 0）。
    *   加上 rx（累计收到字节数）后：rx=0 且 uart_err=0 = 线上一片安静；
    *   rx>0 且 uart_err>0 = 字节来了但成帧失败，优先怀疑波特率。 */
    LOG_W("modem: link failed reason=%u step=%u rx=%lu tx_ovf=%lu uart_err=%lu cr1=0x%04lX sr=0x%04lX brr=0x%04lX nvic=%u",
          (unsigned)me->component.failure,
          /* NOTE (step 口径，2026-09-27)：`failure_step` 存的是**从 0 开始**的计划下标，
           *   而 trace 打的是 `step k/N`（从 1 开始）。直接印会出现「trace 说第 18 步失败、
           *   这行却说 step=17」的矛盾，现场要核对半天。这里 +1 与 trace 对齐。 */
          (unsigned)me->component.failure_step + 1U,
          (unsigned long)BSP_modemUartRxCount(),
          (unsigned long)BSP_modemOverflowCount(),
          (unsigned long)BSP_modemErrorCount(),
          (unsigned long)diag.cr1,
          (unsigned long)diag.sr,
          (unsigned long)diag.brr,
          (unsigned)diag.nvic);
}

/** @brief 进入在线态时打印一次。 */
static void logReady(Modem *me) {
    LOG_I("modem: cloud link ready, report every %lu s",
          (unsigned long)(reportIntervalMin() * 60U));
    LOG_I("modem: signal=%ld cell_tac=%s cell_id=%s",
          (long)me->component.data.signal_quality,
          (me->component.data.tac[0] != '\0') ? me->component.data.tac : "-",
          (me->component.data.cell_id[0] != '\0') ? me->component.data.cell_id : "-");
}

/** @brief 云端仅开放基础命令与新寄存器接口，诊断参数命令保留在串口。 */
static void serveDownlinkCommand(Modem *me) {
    struct ModemCommandRequest wire;
    AppCommandResult result;
    if (!Modem_Component_TakeCommand(&me->component, &wire)) { return; }
    me->registers.time_sync_status=me->clock.status;
    App_CloudCommand_Dispatch(&wire, &me->registers, &result);
    Modem_Component_CompleteCommand(&me->component, wire.id, wire.command,
                                    result.raw);
}

/** @brief 仅OFF接受唤醒；手动/蓝牙请求不重置独立的正常周期。 */
static void wakeRound(Modem *me) {
    /* NOTE (STOP/离线)：过程轮询可能停了数分钟，先补单调时间再建立本轮联网预算。 */
    updatePower(me);
    if(!App_ModemPower_Wake(&me->power)) { return; }
    BSP_modemUartInit(&me->port,(bsp_uart_id_t)APP_CFG_MODEM_UART_ID);
    me->port.trace=&componentTrace;
    me->started=false; me->startupTicks=0U; me->attempts=0U;
    me->roundPending=false; me->drainLogged=false; me->faultAttempted=0U;
    LOG_I("modem-power: round on budget_ms=%lu attempts=%u",(unsigned long)APP_CFG_MODEM_ROUND_BUDGET_MS,(unsigned)APP_CFG_MODEM_CONNECT_ATTEMPTS);
    logPowerPins("on");
}
/** @brief 所属AO内合并统一采样；周期到点不自投延迟事件，避免收尾后意外立即上电。 */
static void requestRound(Modem *me) {
    if(me->power.state==MODEM_POWER_OFF) {
        if(!App_Store_ConfigResolved() || !identityUsable()) { return; }
        if(!me->roundPending) {
            me->roundPending=true; me->prepareStarted=BSP_uptimeMs(); me->roundSample=false;
            me->prepareLogMs=me->prepareStarted;
            me->component.data.signal_quality=99;
            LOG_I("modem-power: preparing with radio off");
        }
        /* 同一轮在准备/保存期间收到多个来源请求，只合并一批。 */
        if(me->roundSample) { return; }
    }
    LOG_I("report: unified sample requested");
    me->reportWaiting=true; requestMeasurement(me);
}

/** @brief 等待Store恢复及有效UTC批次落盘才开4G；无UTC仅在恢复后开机校时。 */
static void prepareRound(Modem *me) {
    uint64_t time;
    uint32_t now=BSP_uptimeMs(); bool time_valid;
    if(!me->roundPending || me->power.state!=MODEM_POWER_OFF) { return; }
    time_valid=BSP_rtcNowMs(&time);
    if(now-me->prepareLogMs>=APP_CFG_MODEM_PREPARE_LOG_MS) {
        me->prepareLogMs=now;
        LOG_I("modem-power: prepare wait history=%u sample=%u save=%u rtc=%u elapsed_ms=%lu",
            (unsigned)me->history.ready,(unsigned)me->samplePending,(unsigned)me->history.save_pending,
            (unsigned)time_valid,(unsigned long)(now-me->prepareStarted));
    }
    if(now-me->prepareStarted>=APP_CFG_MODEM_PREPARE_TIMEOUT_MS) {
        me->reportWaiting=false;
        /* 满队列可能要先发送旧记录才有空间保存新批；不能形成保存/上电互等。 */
        if(me->history.ready && me->history.available) {
            LOG_W("modem-power: prepare timeout, sending persisted FIFO before pending save");
            wakeRound(me);
        } else {
            me->roundPending=false;
            LOG_W("modem-power: prepare timeout, waiting for next period or manual request");
        }
        return;
    }
    if(!me->history.ready) { return; }
    if(!time_valid) {
        me->reportWaiting=false; wakeRound(me); return;
    }
    if(!me->roundSample) { me->reportWaiting=true; requestMeasurement(me); return; }
    if(me->samplePending || me->history.save_pending) { return; }
    me->reportWaiting=false;
    if(me->measurementValid || me->history.available) { wakeRound(me); }
    else {
        me->roundPending=false;
        LOG_W("modem-power: no valid sample or history, radio remains off");
    }
}

#if APP_CFG_STOP_ENABLE != 0U
/** @brief 统一周期用单调期限；手动请求不改起点，跨过多周期只合并一次。 */
static void schedule(Modem *me) {
    uint32_t now=BSP_uptimeMs(), period=reportIntervalMin()*60000UL;
    if(!App_Store_ConfigResolved() || !identityUsable()) { return; }
    if(!me->scheduleStarted) {
        uint32_t deadline;bool enabled;
        me->scheduleStarted=true;me->scheduleMs=now;
        if(BSP_resetSleepResume(&deadline,&enabled)) {
            me->component.report_enabled=enabled;
            me->scheduleMs=deadline-period;
            if((int32_t)(now-deadline)>=0) { me->scheduleMs=deadline;if(enabled) { requestRound(me); } }
            else if(BSP_resetSleepButton()) { requestRound(me); }
        } else {
            me->cooldownUntil=BSP_faultCooldownMs(period);
            if(!me->cooldownUntil) { requestRound(me); }
        }
    } else if(me->cooldownUntil) {
        if((int32_t)(now-me->cooldownUntil)>=0) { me->cooldownUntil=0U;me->scheduleMs=now;requestRound(me); }
    } else if(me->component.report_enabled && now-me->scheduleMs>=period) {
        me->scheduleMs=now; App_Power_Activity(); requestRound(me);
    }
}
static bool buttonBusy(Modem const *me) {
    return BSP_buttonIsPressed() || me->button.candidate || me->button.stable;
}
static bool quiet(Modem const *me) {
    return me->power.state==MODEM_POWER_OFF && me->scheduleStarted &&
        !me->roundPending && !me->samplePending && !me->reportWaiting && !me->history.save_pending &&
        !me->history.complete_sequence && me->clock.status!=MODEM_CLOCK_PENDING &&
        !buttonBusy(me) && BSP_modemUartIdle();
}
/** @brief 恢复或修改周期后仍从本轮起点计算；16位时间事件可提前分段唤醒。 */
static void periodWait(Modem *me) {
    if(me->scheduleStarted) { BSP_resetSleepSchedule(me->cooldownUntil?me->cooldownUntil:me->scheduleMs+reportIntervalMin()*60000UL,me->component.report_enabled); }
    if(me->scheduleStarted && me->component.report_enabled) {
        uint32_t period=reportIntervalMin()*60000UL, elapsed=BSP_uptimeMs()-me->scheduleMs;
        if(me->cooldownUntil) { App_Power_Wait(&me->periodEvt,(int32_t)(me->cooldownUntil-BSP_uptimeMs())>0?me->cooldownUntil-BSP_uptimeMs():1U); return; }
        App_Power_Wait(&me->periodEvt,elapsed>=period?1U:period-elapsed);
    } else { (void)QTimeEvt_disarm(&me->periodEvt); }
}
#endif

/** @brief 有界网络收尾；存储继续供电，超时只允许在当前Flash事务结束后切4G。 */
static void drainRound(Modem *me) {
    BSP_faultCheckpoint(4U,MODEM_PROCESS_SIG,BSP_FAULT_STAGE_DRAIN,me->history.head.sequence);
    bool expired=me->power.now>=me->power.drain_until;
    bool stored=!me->samplePending && !me->history.save_pending && !me->history.complete_sequence &&
        me->clock.status!=MODEM_CLOCK_PENDING && App_Store_IsIdle();
    if(!me->drainLogged) { LOG_I("modem-power: draining network_ms=%lu",(unsigned long)APP_CFG_MODEM_DRAIN_MS); me->drainLogged=true; }
    if(expired || !Modem_Component_IsReady(&me->component)) {
        Modem_Component_Stop(&me->component); consumeComponentResult(me);
        App_ModemClock_ProcessGated(&me->clock,&me->component,BSP_uptimeMs(),false);
    }
    if(expired) { stored=!me->samplePending && App_Store_TransactionIdle(); }
    if(expired && (!stored || !BSP_modemUartIdle()) && (uint32_t)(BSP_uptimeMs()-me->drainDiagMs)>=APP_CFG_STOP_DIAG_INTERVAL_MS) {
        me->drainDiagMs=BSP_uptimeMs();
        LOG_W("modem-power: drain wait sample=%u save=%u ack=%u store_idle=%u transaction_idle=%u uart_idle=%u",
            (unsigned)me->samplePending,(unsigned)me->history.save_pending,(unsigned)(me->history.complete_sequence!=0U),
            (unsigned)App_Store_IsIdle(),(unsigned)App_Store_TransactionIdle(),(unsigned)BSP_modemUartIdle());
    }
    if(stored && (expired || Modem_Component_IsIdle(&me->component)) && BSP_modemTryPowerOff(expired)) {
        if(me->history.save_pending || me->history.complete_sequence) { LOG_W("modem-power: storage pending retained in powered MCU/Store"); }
        Modem_Component_Stop(&me->component); App_ModemPower_Off(&me->power);
        LOG_I("modem-power: off, waiting for next period or manual request");
        logPowerPins("off");
    }
}

/** @brief 发起一次连接（首次启动与失败重连共用）。 */
static void connect(Modem *me) {
    me->component.data.tac[0] = '\0';
    me->component.data.cell_id[0] = '\0';
    me->component.data.location_valid = false;
    me->cellTicks = 0U;
    me->sessionTicks = 0U;
    me->retryTicks = 0U;
    me->failureLogged = false;
    me->readyLogged = false;
    logPowerPins("probe");
    BSP_faultCheckpoint(4U,MODEM_PROCESS_SIG,BSP_FAULT_STAGE_CONNECT,0U);
    Modem_Component_Start(&me->component);
    logTxState("queued");
}

static QState initial(Modem * const me, void const * const par) {
    (void)par;
    return Q_TRAN(&active);
}

static QState handle(Modem * const me, QEvt const * const e) {
    switch (e->sig) {
        case Q_ENTRY_SIG:
            QTimeEvt_armX(&me->processEvt, MODEM_PROCESS_TICKS, MODEM_PROCESS_TICKS);
            /* NOTE (打印实际生效值)：这里读的是外设句柄里的速率（BSP_modemUartBaud()），
            *   不是 APP_CFG_MODEM_UART_BAUD 宏。2026-09-27 之前打的是宏，而宏从未被写进
            *   外设——日志写着 9600、硬件跑 115200，把真正的故障掩盖了整整一轮排查。 */
            LOG_I("modem: %s on USART%u %lu 8N1, waiting for module startup",
                  APP_CFG_MODEM_BACKEND_NAME,
                  (unsigned)APP_CFG_MODEM_UART_ID,
                  (unsigned long)BSP_modemUartBaud());
            return Q_HANDLED();
        case MODEM_PROCESS_SIG: {
            updatePower(me);
            Modem_Component_SetDraining(&me->component,me->power.state==MODEM_POWER_DRAIN);
            BSP_rtcProcess();
            App_ModemClock_ProcessGated(&me->clock,&me->component,BSP_uptimeMs(),me->power.state!=MODEM_POWER_DRAIN && me->power.state!=MODEM_POWER_OFF);
            App_ModemHistory_ProcessGated(&me->history,&me->component,BSP_uptimeMs(),me->power.state!=MODEM_POWER_DRAIN && me->power.state!=MODEM_POWER_OFF);
            if(me->power.state==MODEM_POWER_ONLINE && me->power.published && !me->history.complete_sequence && !me->history.inflight_sequence) { App_ModemFault_Try(&me->component,&me->faultAttempted); }
            if(me->reportWaiting) { requestMeasurement(me); }
            (void)Modem_Component_SetReportMask(&me->component, App_MeasurementConfig_ReportMask());
            /* 连接等待与断电重连期间也处理按键，最多保留一次待发请求。 */
#if (APP_CFG_BUTTON_ENABLE != 0U)
            if (DRV_Button_Poll(&me->button)) {
                /* 业务事件映射只在 App 层；以后换功能只替换此处目标和事件。 */
                LOG_I("button: pressed");
                (void)Modem_RequestReport();
#if APP_CFG_BLE_ENABLE != 0U
                Ble_RequestAdvertising();
#endif
            }
#endif
            /* 离线也按参数周期采集，待发快照最多保留一份。 */
#if APP_CFG_STOP_ENABLE != 0U
            schedule(me);
#else
            if(!me->scheduleStarted && App_Store_ConfigResolved() && identityUsable()) {
                me->scheduleStarted=true; requestRound(me);
            }
            if (App_Store_ConfigResolved() && identityUsable() && me->component.report_enabled &&
                (++me->reportTicks >= reportIntervalTicks())) {
                me->reportTicks=0U; requestRound(me);
            }
#endif
            prepareRound(me);
            if(me->power.state==MODEM_POWER_OFF) { return Q_HANDLED(); }
            Modem_Component_SetDraining(&me->component,me->power.state==MODEM_POWER_DRAIN);
            if(me->power.state==MODEM_POWER_DRAIN) {
                if(Modem_Component_IsReady(&me->component)) {
                    Modem_Component_Process(&me->component); consumeComponentResult(me); serveDownlinkCommand(me);
                }
                if(me->power.state==MODEM_POWER_DRAIN) { drainRound(me); }
                return Q_HANDLED();
            }
            if (!me->started) {
                if (!App_Store_ConfigResolved()) { return Q_HANDLED(); }
                if (!identityUsable()) { noteIdentityUnusable(me); return Q_HANDLED(); }
                if (++me->startupTicks < MODEM_STARTUP_TICKS) { return Q_HANDLED(); }
                me->started=true; me->attempts=1U; connect(me);
            }
            BSP_faultCheckpoint(4U,MODEM_PROCESS_SIG,BSP_FAULT_STAGE_WAIT,me->history.inflight_sequence);
            Modem_Component_Process(&me->component);
            consumeComponentResult(me); serveDownlinkCommand(me);
            App_ModemPower_Link(&me->power,Modem_Component_IsReady(&me->component));
            if (me->component.state == MODEM_COMPONENT_FAILED) {
                if(!me->failureLogged) { logFailure(me); me->failureLogged=true; }
                if(me->attempts>=APP_CFG_MODEM_CONNECT_ATTEMPTS) { App_ModemPower_Drain(&me->power); }
                else if(++me->retryTicks>=MODEM_RETRY_TICKS) { ++me->attempts; connect(me); }
                return Q_HANDLED();
            }
            if (!Modem_Component_IsReady(&me->component)) {
                return Q_HANDLED();
            }
            if (!me->readyLogged) {
                me->readyLogged = true;
                /* 把存储里的业务参数同步进组件的只读镜像：旧云属性通道 `sample_interval`
                 * 自 2026-09-28 起**不再驱动**上报周期（真节奏见 reportIntervalMin()），
                 * 但对它的**读取**应当与设备实际节奏一致——否则平台会读到 1 分钟，
                 * 而设备其实每 20 分钟才发一次。写它不会改变节奏（下一段代码说了算）。 */
                me->component.sample_interval_min = reportIntervalMin();
                logReady(me);
                /* 首次上线与重新上线先采再发，不发布组件的初始化缓存。 */
                me->firstSample=true;
                App_History_RequestHead();
            }
            me->component.sample_interval_min = reportIntervalMin();
#if (APP_CFG_MODEM_SESSION_CHECK_PERIOD_S != 0U)
            if (++me->sessionTicks >= MODEM_SESSION_TICKS) {
                me->sessionTicks = 0U;
                Modem_Component_RequestSessionCheck(&me->component);
            }
#endif
            if(me->firstSample && me->history.ready) {
                uint64_t time;
                if(!BSP_rtcNowMs(&time)) { return Q_HANDLED(); }
                if(!me->roundSample && !me->samplePending && !me->history.save_pending && me->component.report_enabled) { me->reportWaiting=true; }
                me->firstSample=false;
            }
            if (++me->cellTicks >= MODEM_CELL_TICKS) {
                me->cellTicks = 0U;
                Modem_Component_RequestCellInfo(&me->component);
                /* 用户取消位置业务：只刷新小区信息，不再请求LBS定位。 */
            }
            return Q_HANDLED();
        }
        case MODEM_RX_SIG:
            updatePower(me);
            if(me->power.state==MODEM_POWER_OFF) { return Q_HANDLED(); }
            Modem_Component_SetDraining(&me->component,me->power.state==MODEM_POWER_DRAIN);
            if(me->power.state==MODEM_POWER_DRAIN && !Modem_Component_IsReady(&me->component)) { return Q_HANDLED(); }
            (void)Modem_Component_SetReportMask(&me->component, App_MeasurementConfig_ReportMask());
            Modem_Component_Process(&me->component);
            consumeComponentResult(me);
            App_ModemClock_ProcessGated(&me->clock,&me->component,BSP_uptimeMs(),me->power.state!=MODEM_POWER_DRAIN);
            serveDownlinkCommand(me);
            return Q_HANDLED();
        case SYS_MODEM_SIGNAL_REQUEST_SIG:
            if (me->power.state!=MODEM_POWER_DRAIN && Modem_Component_IsReady(&me->component)) { Modem_Component_RequestSignal(&me->component); }
            return Q_HANDLED();
        case SYS_MODEM_TIME_SYNC_SIG:
            if(!App_ModemClock_Request(&me->clock,&me->component)) { LOG_W("rtc: calibration request busy or unavailable"); }
            return Q_HANDLED();
        case SYS_REPORT_REQUEST_SIG:
            updatePower(me);
            requestRound(me);
            return Q_HANDLED();
        case SYS_HISTORY_HEAD_SIG: {
            HistoryHeadEvt const *head=(HistoryHeadEvt const *)e;
            App_ModemHistory_Head(&me->history,head,BSP_uptimeMs());
            me->registers.history_ready=head->ready;
            me->registers.history_head=head->available?head->record.sequence:0U;
            me->registers.history_acked=head->acknowledged;
            return Q_HANDLED();
        }
        case MODEM_MEASUREMENT_SIG: {
            ModemMeasurementEvt const *snapshot = (ModemMeasurementEvt const *)e;
            me->registers.temperature_cC = snapshot->temperature_cC;
            me->registers.angle_cdeg[0] = snapshot->angle_x_cdeg;
            me->registers.angle_cdeg[1] = snapshot->angle_y_cdeg;
            me->registers.angle_cdeg[2] = snapshot->angle_z_cdeg;
            memcpy(me->registers.acc_mg, snapshot->acc_mg, sizeof(me->registers.acc_mg));
            me->registers.battery_mV = snapshot->battery_mV;
            me->registers.battery_valid = snapshot->battery_valid;
            me->registers.valid = snapshot->valid;
            if (!snapshot->cloud_requested) { return Q_HANDLED(); }
            me->samplePending = false;
            me->measurementValid = snapshot->valid;
            if (!snapshot->valid) {
                me->manualReport.pending = false;
                LOG_W("modem: fresh sample unavailable, report skipped");
                return Q_HANDLED();
            }
            me->component.data.temperature_cC = snapshot->temperature_cC;
            me->component.data.angle_x_cdeg = snapshot->angle_x_cdeg;
            me->component.data.angle_y_cdeg = snapshot->angle_y_cdeg;
            me->component.data.angle_z_cdeg = snapshot->angle_z_cdeg;
            memcpy(me->component.data.acc_mg, snapshot->acc_mg, sizeof(me->component.data.acc_mg));
            me->component.data.battery_mV = snapshot->battery_mV;
            me->component.data.battery_valid = snapshot->battery_valid;
            if(!App_ModemHistory_Capture(&me->history,snapshot,&me->component,snapshot->report_mask)) {
                LOG_W("history: sample has no valid UTC or save is pending; not published");
                if(!snapshot->time_valid) { me->reportWaiting=true; }
            }
            return Q_HANDLED();
        }
        default:
            return Q_SUPER(&QHsm_top);
    }
}

/** @brief OFF后不再20ms轮询；期限、按键和业务事件重启原有推进链。 */
static QState active(Modem * const me, QEvt const * const e) {
    static uint32_t health_progress;
    static bool health_needed;
    bool health_need=me->power.state!=MODEM_POWER_OFF || me->roundPending || me->samplePending;
    if((health_need && !health_needed) || e->sig==SYS_POWER_RESUME_SIG || e->sig==Q_ENTRY_SIG) { health_progress=BSP_uptimeMs(); }
    health_needed=health_need;
    if(App_Health_Request(e,4U,health_need,health_progress)) { return Q_HANDLED(); }
    if(e->sig==MODEM_PROCESS_SIG) { health_progress=BSP_uptimeMs(); }
    if(e->sig>=Q_USER_SIG && e->sig!=SYS_POWER_PREPARE_SIG && e->sig!=SYS_POWER_RESUME_SIG) { BSP_faultCheckpoint(4U,e->sig,BSP_FAULT_STAGE_EVENT,0U); }
    /* NOTE (QP内部探测)：父状态查询/INIT不发Activity、不启动过程或期限时间事件。 */
    if(e->sig<Q_USER_SIG && e->sig!=Q_ENTRY_SIG) { return handle(me,e); }
#if APP_CFG_STOP_ENABLE != 0U
    if(e->sig==SYS_POWER_PREPARE_SIG) {
        bool ready=quiet(me), timed=me->scheduleStarted && me->component.report_enabled;
        if(ready) { (void)QTimeEvt_disarm(&me->processEvt); (void)QTimeEvt_disarm(&me->periodEvt); }
        App_Power_Vote(e,APP_POWER_MODEM,ready,timed,me->cooldownUntil?me->cooldownUntil:me->scheduleMs+reportIntervalMin()*60000UL);
        return Q_HANDLED();
    }
    if(e->sig==SYS_POWER_RESUME_SIG || e->sig==MODEM_PERIOD_SIG) {
        /* 唤醒后先收下真实边沿，消抖由后续20ms推进；长按只触发一次。 */
        if(DRV_Button_Poll(&me->button)) {
            (void)Modem_RequestReport();
#if APP_CFG_BLE_ENABLE != 0U
            Ble_RequestAdvertising();
#endif
        }
        schedule(me); periodWait(me);
        App_Power_Timer(&me->processEvt,!quiet(me),MODEM_PROCESS_TICKS);
        if(e->sig==SYS_POWER_RESUME_SIG) { App_Power_Resumed(APP_POWER_MODEM); }
        return Q_HANDLED();
    }
    if(e->sig!=Q_ENTRY_SIG && e->sig!=Q_EXIT_SIG && e->sig!=MODEM_PROCESS_SIG) { App_Power_Activity(); }
#endif
    {
        QState state=handle(me,e);
#if APP_CFG_STOP_ENABLE != 0U
        App_Power_Timer(&me->processEvt,!quiet(me),MODEM_PROCESS_TICKS); periodWait(me);
#endif
        return state;
    }
}
void Modem_uartRxIsrSink(void) {
    static QEvt const event = {(QSignal)MODEM_RX_SIG, 0U, 0U};
    (void)QACTIVE_POST_X(AO_Modem, &event, 0U, 0U);
}

bool Modem_IsUplinkIdle(void) {
    /* QV只读检查，不把尚未处理的接收/发布/完成事件当作已经收尾。 */
    return !l_modem.history.save_pending && !l_modem.history.complete_sequence &&
        Modem_Component_IsIdle(&l_modem.component) && BSP_modemUartIdle();
}

void Modem_ctor(void) {
    Modem *me = &l_modem;

    QActive_ctor(&me->super, Q_STATE_CAST(&initial));
    QTimeEvt_ctorX(&me->processEvt, &me->super, MODEM_PROCESS_SIG, 0U);
#if APP_CFG_STOP_ENABLE != 0U
    QTimeEvt_ctorX(&me->periodEvt,&me->super,MODEM_PERIOD_SIG,0U);
#endif
    /* NOTE (凭据)：这里只把凭据交给组件，绝不写进任何日志。 */
    me->config = (ModemConfig){APP_CFG_MODEM_HOST, APP_CFG_MODEM_PORT,
                               APP_CFG_MODEM_PRODUCT_ID,
                               App_Store_Value(SVC_PARAM_BLE_SN),
                               APP_CFG_MODEM_USERNAME, APP_CFG_MODEM_PASSWORD,
                               APP_CFG_MODEM_KEEP_ALIVE_S, APP_CFG_MODEM_REPORT_PERIOD_S};
    me->reportTicks = 0U;
    me->cellTicks = 0U;
    me->sessionTicks = 0U;
    me->retryTicks = 0U;
    me->startupTicks = 0U;
    me->attempts = 0U;
    me->started = false;
    me->failureLogged = false;
    me->readyLogged = false;
    me->identityLogged = false;
    BSP_modemUartInit(&me->port, (bsp_uart_id_t)APP_CFG_MODEM_UART_ID);
    me->port.trace = &componentTrace;
    Modem_Component_Init(&me->component, &me->port, &me->config);
    BSP_modemPowerSet(false);
    App_ModemPower_Init(&me->power,BSP_uptimeMs());
    me->scheduleStarted=false; me->roundSample=false; me->drainLogged=false; me->roundPending=false;
    me->prepareStarted=0U; me->prepareLogMs=0U;
    me->measurementValid = false; me->samplePending = false; me->signalRevision = 0U;
    memset(&me->registers, 0, sizeof(me->registers));
    me->registers.online_context=&me->power;
    me->registers.online_remaining=&App_ModemPower_Remaining;
    me->registers.online_hold=&App_ModemPower_Hold;
    App_ModemReport_Init(&me->manualReport);
    App_ModemHistory_Init(&me->history); me->reportWaiting=false; me->firstSample=false;
    App_ModemClock_Init(&me->clock);
#if (APP_CFG_BUTTON_ENABLE != 0U)
    DRV_Button_Init(&me->button);
#endif
}

void Modem_start(void) {
    QACTIVE_START(AO_Modem, APP_MODEM_PRIO, l_queue, Q_DIM(l_queue),
                  (void *)0, 0U, (QEvt *)0);
}



bool Modem_RequestReport(void) {
    static QEvt const event = {(QSignal)SYS_REPORT_REQUEST_SIG, 0U, 0U};
    return QACTIVE_POST_X(AO_Modem, &event, 0U, (void *)0);
}

void Modem_RequestSignal(void) {
    static QEvt const evt = {(QSignal)SYS_MODEM_SIGNAL_REQUEST_SIG, 0U, 0U};
    (void)QACTIVE_POST_X(AO_Modem, &evt, 0U, (void *)0);
}

bool Modem_RequestTimeSync(void) {
    static QEvt const event={(QSignal)SYS_MODEM_TIME_SYNC_SIG,0U,0U};
    return QACTIVE_POST_X(AO_Modem,&event,0U,(void *)0);
}

#endif /* APP_CFG_MODEM_ENABLE != 0U */
