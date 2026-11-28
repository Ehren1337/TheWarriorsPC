#ifndef RECOMP_VERTEX_BINDING_H
#define RECOMP_VERTEX_BINDING_H
#include <stdint.h>
/* Borrowed immutable program and 192 float4 uniforms, valid through submission.
 * attributes describes packed stream locations, including any dead inputs.
 * No source instruction memory, device objects or ownership transfer here. */
typedef struct {
    uint64_t program;
    const float *constants;
    uint32_t attributes;
} RecompVertexBinding;
static inline int recomp_vertex_binding_valid(const RecompVertexBinding *b){
    return b && b->program && b->constants && !(b->attributes&~65535u);
}
#endif
