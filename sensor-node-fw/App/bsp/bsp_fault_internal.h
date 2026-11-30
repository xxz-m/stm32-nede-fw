/* BSP内部：保留区布局与纯C校验；STM32F103，主机模型复用同一实现。 */
#ifndef BSP_FAULT_INTERNAL_H
#define BSP_FAULT_INTERNAL_H
#include "bsp_fault.h"
typedef union { BspFaultRecord record; uint8_t bytes[192]; } BspFaultSlot;
typedef struct {
    uint32_t magic, version, overwritten, streak, fatal_pending, reported[2], next_sequence;
    BspFaultContext live, trace[1];
    char live_build[32];
    BspFaultSlot slots[2];
} BspFaultState;
typedef union { BspFaultState state; uint64_t align; uint8_t bytes[1024]; } BspFaultRetained;
extern BspFaultRetained BSP_faultRetained;
void BSP_faultStoreBoot(bool cold,bool watchdog,uint32_t reset);
void BSP_faultStoreCommit(BspFaultRecord *r);
bool BSP_faultRecordValid(BspFaultRecord const *r);
#endif
