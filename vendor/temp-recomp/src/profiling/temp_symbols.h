// Optional local host symbols. No game addresses or renderer dependencies.
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
int temp_symbols_init(void);
// Nonblocking on faults; reject calls inside DbgHelp and preserve outputs on failure.
int temp_symbols_name(uint64_t address,char *name,uint32_t capacity,uint64_t *displacement);
void temp_dbghelp_Init(void);
void temp_dbghelp_Lock(void);
void temp_dbghelp_Unlock(void);
#ifdef __cplusplus
}
#endif
