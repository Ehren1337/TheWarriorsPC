#ifndef RECOMP_COLOR_FINISH_H
#define RECOMP_COLOR_FINISH_H
#include "material_graph.h"
/* Native saturating color finish over caller-defined scalar ports. Base RGB
 * and optional additive RGB are combined before clamping. Alpha is separate.
 * No register banks, console encodings, allocations or resource ownership. */
typedef struct {uint32_t base_rgb,add_rgb,alpha;} RecompColorFinish;
static int recomp_color_finish_graph(const RecompColorFinish *request,RecompMaterialGraph *out){
    if(!request || !out)return 0;RecompColorFinish v=*request;
    if(v.base_rgb>RECOMP_MATERIAL_INPUTS-3 || v.alpha>=RECOMP_MATERIAL_INPUTS ||
       (v.add_rgb!=UINT32_MAX && v.add_rgb>RECOMP_MATERIAL_INPUTS-3))return 0;
    RecompMaterialGraph graph={0};
    for(unsigned lane=0;lane<3;++lane){
        uint16_t x=recomp_material_input(&graph,v.base_rgb+lane);
        if(v.add_rgb!=UINT32_MAX)x=recomp_material_binary(&graph,RECOMP_MAT_ADD,
            recomp_material_input(&graph,v.add_rgb+lane),x);
        x=recomp_material_unary(&graph,RECOMP_MAT_MAX_ZERO,x);
        graph.output[lane]=recomp_material_unary(&graph,RECOMP_MAT_CLAMP01,x);
    }
    graph.output[3]=recomp_material_unary(&graph,RECOMP_MAT_CLAMP01,recomp_material_unary(&graph,RECOMP_MAT_MAX_ZERO,recomp_material_input(&graph,v.alpha)));
    if(!recomp_material_compact(&graph))return 0;*out=graph;return 1;
}
#endif
