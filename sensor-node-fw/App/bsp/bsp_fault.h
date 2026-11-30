/* BSP层：F103故障现场/健康检查硬件接口，QV；不依赖应用对象。 */
#ifndef BSP_FAULT_H
#define BSP_FAULT_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "app_config.h"
enum { BSP_FAULT_HARD=1, BSP_FAULT_MEMORY, BSP_FAULT_BUS, BSP_FAULT_USAGE,
    BSP_FAULT_NMI, BSP_FAULT_ASSERT, BSP_FAULT_HAL, BSP_FAULT_WATCHDOG, BSP_FAULT_HEALTH };
enum { BSP_FAULT_STAGE_EVENT=1, BSP_FAULT_STAGE_CONNECT, BSP_FAULT_STAGE_PREPARE,
    BSP_FAULT_STAGE_SUBMIT, BSP_FAULT_STAGE_WAIT, BSP_FAULT_STAGE_ACK, BSP_FAULT_STAGE_DRAIN,
    BSP_FAULT_STAGE_BOOT, BSP_FAULT_STAGE_IWDG_LSI, BSP_FAULT_STAGE_IWDG_UPDATE };
typedef struct {
    uint32_t owner, signal, stage, uptime, sequence_lo, sequence_hi;
} BspFaultContext;
typedef struct {
    uint32_t magic, sequence, reason, flags, reset, uptime, owner, signal, stage;
    uint32_t pc, lr, sp, exc_return, registers[8];
    uint32_t cfsr, hfsr, dfsr, afsr, mmfar, bfar, sequence_lo, sequence_hi, line;
    char module[24], build[32];
    uint32_t crc;
} BspFaultRecord;
/** @brief 在HAL/时钟初始化之前保存复位原因并启动有界IWDG。 */
void BSP_faultEarlyInit(void);
void BSP_watchdogFeed(void);
bool BSP_watchdogRunning(void);
bool BSP_watchdogHealthy(void);
void BSP_faultCheckpoint(uint32_t owner,uint32_t signal,uint32_t stage,uint64_t sequence);
void BSP_faultWatchdog(uint32_t missing);
void BSP_faultHealthy(void);
uint32_t BSP_faultCooldownMs(uint32_t period_ms);
bool BSP_faultRead(BspFaultRecord *out,bool pending);
/** @brief 模组诊断发布终态成功后，只清除匹配序号；未发/新产生的现场保持。 */
void BSP_faultReported(uint32_t sequence);
void BSP_faultClear(void);
void BSP_faultPrintBoot(void);
bool BSP_faultQuery(unsigned page,char *out,size_t cap);
bool BSP_faultFrameValid(uint32_t address,uint32_t exc,uint32_t cfsr);
bool BSP_faultTest(char const *kind);
void BSP_faultAssert(char const *module,uint32_t line);
void BSP_faultHal(void);
void BSP_faultHardEntry(void);
void BSP_faultMemoryEntry(void);
void BSP_faultBusEntry(void);
void BSP_faultUsageEntry(void);
void BSP_faultNmiEntry(void);
#endif
