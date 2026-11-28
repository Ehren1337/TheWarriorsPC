#ifndef RECOMP_MATERIAL_GRAPH_H
#define RECOMP_MATERIAL_GRAPH_H
/* Source-independent scalar expression graph. No register banks, hardware
 * stages, source addresses, texture ownership or device APIs. Inputs must be
 * finite, and ODD's operand must lie in [0,255]. Operations retain order;
 * only exact structural sharing and dead-expression pruning are performed. */
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <stdio.h>
#include <stdarg.h>
#define RECOMP_MATERIAL_NODES 2048
#define RECOMP_MATERIAL_INPUTS 128
enum RecompMaterialOp {
    RECOMP_MAT_CONSTANT,RECOMP_MAT_INPUT,RECOMP_MAT_ADD,RECOMP_MAT_SUB,
    RECOMP_MAT_MUL,RECOMP_MAT_MAX_ZERO,RECOMP_MAT_CLAMP01,RECOMP_MAT_CLAMP11,
    RECOMP_MAT_NEGATE,RECOMP_MAT_GE,RECOMP_MAT_SELECT,RECOMP_MAT_ODD
};
typedef struct {uint16_t op,a,b,c;uint32_t payload;} RecompMaterialNode;
typedef struct {
    uint32_t count,failed;
    uint16_t output[4];
    RecompMaterialNode nodes[RECOMP_MATERIAL_NODES];
} RecompMaterialGraph;
static unsigned recomp_material_arity(unsigned op){
    if(op==RECOMP_MAT_CONSTANT || op==RECOMP_MAT_INPUT)return 0;
    if(op==RECOMP_MAT_SELECT)return 3;
    if(op==RECOMP_MAT_ADD || op==RECOMP_MAT_SUB || op==RECOMP_MAT_MUL || op==RECOMP_MAT_GE)return 2;
    return 1;
}
static int recomp_material_valid(const RecompMaterialGraph *p){
    if(!p || p->failed || !p->count || p->count>RECOMP_MATERIAL_NODES)return 0;
    for(unsigned i=0;i<p->count;++i){
        const RecompMaterialNode *n=&p->nodes[i];unsigned arity=recomp_material_arity(n->op);
        if(n->op>RECOMP_MAT_ODD || (arity>0?n->a>=i:n->a!=0) ||
           (arity>1?n->b>=i:n->b!=0) || (arity>2?n->c>=i:n->c!=0))return 0;
        if(n->op==RECOMP_MAT_INPUT){if(n->payload>=RECOMP_MATERIAL_INPUTS)return 0;}
        else if(n->op==RECOMP_MAT_CONSTANT){float v;memcpy(&v,&n->payload,4);if(!isfinite(v))return 0;}
        else if(n->payload)return 0;
    }
    for(unsigned j=0;j<4;++j)if(p->output[j]>=p->count)return 0;
    return 1;
}
static uint16_t recomp_material_node(RecompMaterialGraph *p,unsigned op,uint16_t a,uint16_t b,uint16_t c,uint32_t payload){
    if(p->failed)return 0;
    RecompMaterialNode n={(uint16_t)op,a,b,c,payload};
    unsigned arity=recomp_material_arity(op);
    if(op>RECOMP_MAT_ODD || (arity && a>=p->count) || (arity>1 && b>=p->count) ||
       (arity>2 && c>=p->count) || (!arity && a) || (arity<2 && b) || (arity<3 && c) ||
       (op==RECOMP_MAT_INPUT && payload>=RECOMP_MATERIAL_INPUTS) ||
       (op!=RECOMP_MAT_CONSTANT && op!=RECOMP_MAT_INPUT && payload)){p->failed=1;return 0;}
    if(op==RECOMP_MAT_CONSTANT){float v;memcpy(&v,&payload,4);if(!isfinite(v)){p->failed=1;return 0;}}
    for(unsigned i=0;i<p->count;++i)if(!memcmp(&p->nodes[i],&n,sizeof(n)))return (uint16_t)i;
    if(p->count==RECOMP_MATERIAL_NODES){p->failed=1;return 0;}
    p->nodes[p->count]=n;return (uint16_t)p->count++;
}
static uint16_t recomp_material_constant(RecompMaterialGraph *p,float v){uint32_t bits;memcpy(&bits,&v,4);return recomp_material_node(p,RECOMP_MAT_CONSTANT,0,0,0,bits);}
static uint16_t recomp_material_input(RecompMaterialGraph *p,unsigned slot){return recomp_material_node(p,RECOMP_MAT_INPUT,0,0,0,slot);}
static uint16_t recomp_material_unary(RecompMaterialGraph *p,unsigned op,uint16_t a){return recomp_material_node(p,op,a,0,0,0);}
static uint16_t recomp_material_binary(RecompMaterialGraph *p,unsigned op,uint16_t a,uint16_t b){return recomp_material_node(p,op,a,b,0,0);}
/* Compact any checked set of expression roots, including reusable functions.
 * The caller's root array is updated only after validation succeeds. */
static int recomp_material_compact_roots(RecompMaterialGraph *p,uint16_t *roots,unsigned count){
    if(!recomp_material_valid(p) || !roots || !count || count>128)return 0;
    uint8_t live[RECOMP_MATERIAL_NODES]={0};uint16_t remap[RECOMP_MATERIAL_NODES];
    for(unsigned j=0;j<count;++j){if(roots[j]>=p->count)return 0;live[roots[j]]=1;}
    for(unsigned i=p->count;i-->0;)if(live[i]){
        RecompMaterialNode *n=&p->nodes[i];unsigned arity=recomp_material_arity(n->op);
        if(arity)live[n->a]=1;if(arity>1)live[n->b]=1;if(arity>2)live[n->c]=1;
    }
    unsigned next=0;
    for(unsigned i=0;i<p->count;++i)if(live[i]){
        RecompMaterialNode n=p->nodes[i];unsigned arity=recomp_material_arity(n.op);
        if(arity)n.a=remap[n.a];if(arity>1)n.b=remap[n.b];if(arity>2)n.c=remap[n.c];
        remap[i]=(uint16_t)next;p->nodes[next++]=n;
    }
    for(unsigned j=0;j<count;++j)roots[j]=remap[roots[j]];
    for(unsigned j=0;j<4;++j)p->output[j]=roots[j%count];
    p->count=next;return recomp_material_valid(p);
}
/* Prefix exports substitute the suffix's first N input ports. Other suffix
 * inputs remain dynamic, in the same caller ABI. No source types enter linking.
 * Failure leaves the destination unchanged. No arithmetic reassociation. */
static int recomp_material_link(const RecompMaterialGraph *prefix,const uint16_t *exports,unsigned count,
    const RecompMaterialGraph *suffix,RecompMaterialGraph *out){
    if(!out || !recomp_material_valid(prefix) || !recomp_material_valid(suffix) ||
       !exports || !count || count>128)return 0;
    for(unsigned i=0;i<count;++i)if(exports[i]>=prefix->count)return 0;
    RecompMaterialGraph result=*prefix;uint16_t remap[RECOMP_MATERIAL_NODES];
    for(unsigned i=0;i<suffix->count;++i){const RecompMaterialNode *n=&suffix->nodes[i];
        unsigned arity=recomp_material_arity(n->op);
        remap[i]=n->op==RECOMP_MAT_INPUT && n->payload<count?exports[n->payload]:
            recomp_material_node(&result,n->op,arity?remap[n->a]:0,arity>1?remap[n->b]:0,
                arity>2?remap[n->c]:0,n->payload);
        if(result.failed)return 0;
    }
    for(unsigned i=0;i<4;++i)result.output[i]=remap[suffix->output[i]];
    if(!recomp_material_compact_roots(&result,result.output,4))return 0;
    *out=result;return 1;
}
static int recomp_material_compact(RecompMaterialGraph *p){
    if(!recomp_material_valid(p))return 0;
    uint8_t live[RECOMP_MATERIAL_NODES]={0};uint16_t remap[RECOMP_MATERIAL_NODES];
    for(unsigned j=0;j<4;++j)live[p->output[j]]=1;
    for(unsigned i=p->count;i-->0;)if(live[i]){
        RecompMaterialNode *n=&p->nodes[i];unsigned arity=recomp_material_arity(n->op);
        if(arity)live[n->a]=1;if(arity>1)live[n->b]=1;if(arity>2)live[n->c]=1;
    }
    unsigned next=0;
    for(unsigned i=0;i<p->count;++i)if(live[i]){
        RecompMaterialNode n=p->nodes[i];unsigned arity=recomp_material_arity(n.op);
        if(arity)n.a=remap[n.a];if(arity>1)n.b=remap[n.b];if(arity>2)n.c=remap[n.c];
        remap[i]=(uint16_t)next;p->nodes[next++]=n;
    }
    for(unsigned j=0;j<4;++j)p->output[j]=remap[p->output[j]];
    p->count=next;return recomp_material_valid(p);
}
static int recomp_material_evaluate(const RecompMaterialGraph *p,const float inputs[RECOMP_MATERIAL_INPUTS],float out[4]){
    if(!inputs || !out || !recomp_material_valid(p))return 0;
    float v[RECOMP_MATERIAL_NODES];
    for(unsigned i=0;i<p->count;++i){
        const RecompMaterialNode *n=&p->nodes[i];float a=0,b=0,c=0;unsigned arity=recomp_material_arity(n->op);
        if(arity)a=v[n->a];if(arity>1)b=v[n->b];if(arity>2)c=v[n->c];
        switch(n->op){
        case RECOMP_MAT_CONSTANT:memcpy(&v[i],&n->payload,4);break;
        case RECOMP_MAT_INPUT:if(!isfinite(inputs[n->payload]))return 0;v[i]=inputs[n->payload];break;
        case RECOMP_MAT_ADD:v[i]=a+b;break;case RECOMP_MAT_SUB:v[i]=a-b;break;case RECOMP_MAT_MUL:v[i]=a*b;break;
        case RECOMP_MAT_MAX_ZERO:v[i]=a>0?a:0;break;
        case RECOMP_MAT_CLAMP01:v[i]=!(a>=0)?0:a>1?1:a;break;
        case RECOMP_MAT_CLAMP11:v[i]=!(a>=-1)?-1:a>1?1:a;break;
        case RECOMP_MAT_NEGATE:v[i]=-a;break;case RECOMP_MAT_GE:v[i]=a>=b?1:0;break;
        case RECOMP_MAT_SELECT:v[i]=a!=0?b:c;break;
        case RECOMP_MAT_ODD:if(!(a>=0 && a<=255))return 0;v[i]=(float)((unsigned)a&1);break;
        default:return 0;
        }
    }
    for(unsigned j=0;j<4;++j)out[j]=v[p->output[j]];return 1;
}
typedef struct {char *text;size_t length,capacity;int failed;} RecompMaterialWriter;
static void recomp_material_emit(RecompMaterialWriter *w,const char *format,...){
    if(w->failed)return;va_list args;va_start(args,format);
    int length=vsnprintf(w->text+w->length,w->capacity-w->length,format,args);va_end(args);
    if(length<0 || (size_t)length>=w->capacity-w->length)w->failed=1;else w->length+=(size_t)length;
}
/* Emits a source-independent function over caller-supplied scalar inputs.
 * Uniform values remain outside graph identity. HLSL arithmetic is precise;
 * GLSL's statement ordering still requires backend numerical validation. */
static size_t recomp_material_shader_policy(const RecompMaterialGraph *p,int glsl,int precise,char *text,size_t capacity){
    if(!text || !capacity)return 0;text[0]=0;
    if(!recomp_material_valid(p) || (glsl!=0 && glsl!=1) || (precise!=0 && precise!=1) || (glsl && precise))return 0;
    RecompMaterialWriter w={text,0,capacity,0};
    recomp_material_emit(&w,"%s temp_material(float m[128]) {\n",glsl?"vec4":"float4");
    for(unsigned i=0;i<p->count;++i){const RecompMaterialNode *n=&p->nodes[i];
        recomp_material_emit(&w,"%sfloat n%u=",precise?"precise ":"",i);
        switch(n->op){
        case RECOMP_MAT_CONSTANT:recomp_material_emit(&w,"%s(0x%08Xu)",glsl?"uintBitsToFloat":"asfloat",n->payload);break;
        case RECOMP_MAT_INPUT:recomp_material_emit(&w,"m[%u]",n->payload);break;
        case RECOMP_MAT_ADD:case RECOMP_MAT_SUB:case RECOMP_MAT_MUL:recomp_material_emit(&w,"n%u%cn%u",n->a,n->op==RECOMP_MAT_ADD?'+':n->op==RECOMP_MAT_SUB?'-':'*',n->b);break;
        case RECOMP_MAT_MAX_ZERO:recomp_material_emit(&w,"max(n%u,0.0)",n->a);break;
        case RECOMP_MAT_CLAMP01:case RECOMP_MAT_CLAMP11:recomp_material_emit(&w,"clamp(n%u,%s,1.0)",n->a,n->op==RECOMP_MAT_CLAMP01?"0.0":"-1.0");break;
        case RECOMP_MAT_NEGATE:recomp_material_emit(&w,"-n%u",n->a);break;
        case RECOMP_MAT_GE:recomp_material_emit(&w,"(n%u>=n%u?1.0:0.0)",n->a,n->b);break;
        case RECOMP_MAT_SELECT:recomp_material_emit(&w,"(n%u!=0.0?n%u:n%u)",n->a,n->b,n->c);break;
        case RECOMP_MAT_ODD:recomp_material_emit(&w,"float(uint(n%u)&1u)",n->a);break;
        default:w.failed=1;break;
        }
        recomp_material_emit(&w,";\n");
    }
    recomp_material_emit(&w,"return %s(n%u,n%u,n%u,n%u);\n}\n",glsl?"vec4":"float4",p->output[0],p->output[1],p->output[2],p->output[3]);
    if(w.failed){text[0]=0;return 0;}return w.length;
}
/* Existing ordered-HLSL reference remains unchanged. Native backends can select
 * the retained compiler's contraction policy explicitly, then validate pixels. */
static size_t recomp_material_shader(const RecompMaterialGraph *p,int glsl,char *text,size_t capacity){
    return recomp_material_shader_policy(p,glsl,!glsl,text,capacity);
}
#endif
