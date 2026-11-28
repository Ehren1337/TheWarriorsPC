#ifndef TEMP_PROGRAM_QUEUE_H
#define TEMP_PROGRAM_QUEUE_H
#include <stdint.h>
/* Caller-backed, synchronized ownership cells. Zero-initialize queue once;
 * never reset/copy it. Serialize publication and keep each16-byte cell alive
 * until ordered take returns. All private cell access stays inside the API.
 * Four-byte cell alignment is sufficient; no node allocation or ticket cap. */
#define TEMP_PROGRAM_WORK_BYTES 16u
#define TEMP_PROGRAM_QUEUE_MAX_SEQUENCE UINT64_C(0xffffffffffff)
typedef struct {void *head,*tail;uint64_t issued,consumed;uint32_t pending;} TempProgramQueue;
#endif
