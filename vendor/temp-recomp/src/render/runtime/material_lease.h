#ifndef TEMP_MATERIAL_LEASE_H
#define TEMP_MATERIAL_LEASE_H
/* Direct native binding ownership. The caller keeps borrowed uniform storage
 * alive until finish; begin acquires a separate immutable program reference.
 * No source GPU state, command decoder, allocation or uniform duplication.
 * Serialize access to a binding. Failed begin leaves it unchanged. */
#include "material_program.h"
#include "material_binding.h"
#include <string.h>
static inline int temp_material_binding_begin_dependent(RecompMaterialBinding *out,
    TempMaterialProgram program,const float *constants,const float *fog,
    const uint8_t modes[4],const RecompDependentSample *dependent) {
    if(!out || out->program || !modes)return 0;
    RecompMaterialBinding next={0};next.program=program;
    next.constants=constants;next.fog_color=fog;next.dependent=dependent;memcpy(next.texture_mode,modes,4);
    if(!recomp_material_binding_valid(&next) || !temp_material_program_retain(program))return 0;
    if(!temp_material_program_live(program)){temp_material_program_release(program);return 0;}
    *out=next;return 1;
}
static inline int temp_material_binding_begin(RecompMaterialBinding *out,
    TempMaterialProgram program,const float *constants,const float *fog,const uint8_t modes[4]){
    return temp_material_binding_begin_dependent(out,program,constants,fog,modes,NULL);
}
static inline void temp_material_binding_finish(RecompMaterialBinding *binding) {
    if(!binding)return;uint64_t program=binding->program;
    memset(binding,0,sizeof(*binding));if(program)temp_material_program_release(program);
}
#endif
