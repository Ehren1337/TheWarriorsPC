#ifndef RECOMP_FRAME_SEQUENCE_H
#define RECOMP_FRAME_SEQUENCE_H
#include <stdint.h>
#include <string.h>
/* Renderer-owner state; no resources, scanout assumptions or retained callback.
 * Submitted and completed boundaries are distinct. Completion must establish
 * prior work/visibility before publishing. Duplicate completion is permitted.
 * Counter overflow matches unsigned 32-bit arithmetic before modulo. */
typedef struct {uint32_t presented,submitted,modulus,frames;} RecompFrameSequence;
/* Reconfigure boundaries without advancing, completing, resetting the frame
 * counter or retaining any caller storage. Values are full-width unsigned. */
typedef struct {uint32_t presented,submitted,modulus;} RecompFrameSetup;
static inline int recomp_frame_sequence_setup(RecompFrameSequence *s,const RecompFrameSetup *setup) {
    if(!s || !setup)return 0;
    RecompFrameSetup next;memcpy(&next,setup,sizeof next);
    s->presented=next.presented;s->submitted=next.submitted;s->modulus=next.modulus;return 1;
}
enum RecompFrameEvent {RECOMP_FRAME_ADVANCE=1,RECOMP_FRAME_COMPLETE,
    RECOMP_FRAME_SET_PRESENTED,RECOMP_FRAME_SET_SUBMITTED,RECOMP_FRAME_SET_MODULUS};
static inline int recomp_frame_event_valid(uint32_t kind,uint32_t value) {
    return kind>=RECOMP_FRAME_ADVANCE && kind<=RECOMP_FRAME_SET_MODULUS &&
        (kind>RECOMP_FRAME_COMPLETE || !value);
}
static inline int recomp_frame_sequence_write(RecompFrameSequence *s,uint32_t kind,uint32_t value) {
    if(!s || !recomp_frame_event_valid(kind,value) || kind==RECOMP_FRAME_COMPLETE)return 0;
    if(kind==RECOMP_FRAME_ADVANCE){uint32_t next=s->submitted+1u;s->submitted=s->modulus?next%s->modulus:next;++s->frames;}
    else if(kind==RECOMP_FRAME_SET_PRESENTED)s->presented=value;
    else if(kind==RECOMP_FRAME_SET_SUBMITTED)s->submitted=value;
    else s->modulus=value;
    return 1;
}
/* finish is borrowed only during this call. Failure does not publish state;
 * effects performed by finish itself are the caller's responsibility. */
static inline int recomp_frame_sequence_complete(RecompFrameSequence *s,int (*finish)(void *),void *context) {
    if(!s || !finish || !finish(context))return 0;
    s->presented=s->submitted;return 1;
}
#endif
