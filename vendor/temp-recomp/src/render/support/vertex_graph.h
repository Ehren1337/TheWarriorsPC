#ifndef RECOMP_VERTEX_GRAPH_H
#define RECOMP_VERTEX_GRAPH_H
/* Ordered scalar SSA expressions. No source instruction/register layout,
 * device objects, source addresses or shader cache. IEEE edge policy is explicit;
 * no algebraic reassociation/folding. Caller owns bounded temporary storage. */
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <stdio.h>
#include <stdarg.h>
#define RECOMP_VERTEX_NODES 4096
#define RECOMP_VERTEX_ATTRIBUTES 16
#define RECOMP_VERTEX_UNIFORMS 192
#define RECOMP_VERTEX_OUTPUTS 16
enum RecompVertexOp {
    RECOMP_VERTEX_CONSTANT, RECOMP_VERTEX_ATTRIBUTE, RECOMP_VERTEX_UNIFORM,
    RECOMP_VERTEX_ADD, RECOMP_VERTEX_MUL, RECOMP_VERTEX_MUL_ZERO,
    RECOMP_VERTEX_DIV, RECOMP_VERTEX_MIN, RECOMP_VERTEX_MAX,
    RECOMP_VERTEX_LT, RECOMP_VERTEX_GE, RECOMP_VERTEX_SELECT,
    RECOMP_VERTEX_NEGATE, RECOMP_VERTEX_ABS, RECOMP_VERTEX_SQRT,
    RECOMP_VERTEX_LOG2, RECOMP_VERTEX_EXP2, RECOMP_VERTEX_ISNAN,
    RECOMP_VERTEX_COPY_SIGN
};
typedef struct {uint16_t op,a,b,c;uint32_t payload;} RecompVertexNode;
typedef struct {
    uint32_t count,failed;
    uint16_t outputs[RECOMP_VERTEX_OUTPUTS][4];
    RecompVertexNode nodes[RECOMP_VERTEX_NODES];
} RecompVertexGraph;
static unsigned recomp_vertex_arity(unsigned op) {
    if(op<=RECOMP_VERTEX_UNIFORM)return 0;
    if(op==RECOMP_VERTEX_SELECT)return 3;
    if(op>=RECOMP_VERTEX_NEGATE && op<=RECOMP_VERTEX_ISNAN)return 1;
    return 2;
}
static int recomp_vertex_graph_valid(const RecompVertexGraph *g) {
    if(!g || g->failed || !g->count || g->count>RECOMP_VERTEX_NODES)return 0;
    for(unsigned i=0;i<g->count;++i) {
        const RecompVertexNode *n=&g->nodes[i];unsigned arity=recomp_vertex_arity(n->op);
        if(n->op>RECOMP_VERTEX_COPY_SIGN || (arity?n->a>=i:n->a!=0) ||
           (arity>1?n->b>=i:n->b!=0) || (arity>2?n->c>=i:n->c!=0))return 0;
        if(n->op==RECOMP_VERTEX_ATTRIBUTE && n->payload>=RECOMP_VERTEX_ATTRIBUTES*4)return 0;
        if(n->op==RECOMP_VERTEX_UNIFORM && n->payload>=RECOMP_VERTEX_UNIFORMS*4)return 0;
        if(arity && n->payload)return 0;
    }
    for(unsigned i=0;i<RECOMP_VERTEX_OUTPUTS;++i)for(unsigned j=0;j<4;++j)
        if(g->outputs[i][j]>=g->count)return 0;
    return 1;
}
static uint16_t recomp_vertex_node(RecompVertexGraph *g,unsigned op,uint16_t a,uint16_t b,uint16_t c,uint32_t payload) {
    if(g->failed)return 0;
    unsigned arity=recomp_vertex_arity(op);
    if(op>RECOMP_VERTEX_COPY_SIGN || (arity?a>=g->count:a!=0) ||
       (arity>1?b>=g->count:b!=0) || (arity>2?c>=g->count:c!=0) || (arity && payload) ||
       (op==RECOMP_VERTEX_ATTRIBUTE && payload>=RECOMP_VERTEX_ATTRIBUTES*4) ||
       (op==RECOMP_VERTEX_UNIFORM && payload>=RECOMP_VERTEX_UNIFORMS*4)) {g->failed=1;return 0;}
    RecompVertexNode n={(uint16_t)op,a,b,c,payload};
    for(unsigned i=0;i<g->count;++i)if(!memcmp(&n,&g->nodes[i],sizeof(n)))return (uint16_t)i;
    if(g->count==RECOMP_VERTEX_NODES){g->failed=1;return 0;}
    g->nodes[g->count]=n;return (uint16_t)g->count++;
}
static uint16_t recomp_vertex_constant(RecompVertexGraph *g,float value) {
    uint32_t bits;memcpy(&bits,&value,4);return recomp_vertex_node(g,RECOMP_VERTEX_CONSTANT,0,0,0,bits);
}
static uint16_t recomp_vertex_unary(RecompVertexGraph *g,unsigned op,uint16_t a) {
    return recomp_vertex_node(g,op,a,0,0,0);
}
static uint16_t recomp_vertex_binary(RecompVertexGraph *g,unsigned op,uint16_t a,uint16_t b) {
    return recomp_vertex_node(g,op,a,b,0,0);
}
static int recomp_vertex_graph_compact(RecompVertexGraph *g) {
    if(!recomp_vertex_graph_valid(g))return 0;
    uint8_t live[RECOMP_VERTEX_NODES]={0};uint16_t remap[RECOMP_VERTEX_NODES];
    for(unsigned i=0;i<RECOMP_VERTEX_OUTPUTS;++i)for(unsigned j=0;j<4;++j)live[g->outputs[i][j]]=1;
    for(unsigned i=g->count;i-->0;)if(live[i]) {
        const RecompVertexNode *n=&g->nodes[i];unsigned arity=recomp_vertex_arity(n->op);
        if(arity)live[n->a]=1;if(arity>1)live[n->b]=1;if(arity>2)live[n->c]=1;
    }
    unsigned count=0;
    for(unsigned i=0;i<g->count;++i)if(live[i]) {
        RecompVertexNode n=g->nodes[i];unsigned arity=recomp_vertex_arity(n.op);
        if(arity)n.a=remap[n.a];if(arity>1)n.b=remap[n.b];if(arity>2)n.c=remap[n.c];
        remap[i]=(uint16_t)count;g->nodes[count++]=n;
    }
    for(unsigned i=0;i<RECOMP_VERTEX_OUTPUTS;++i)for(unsigned j=0;j<4;++j)g->outputs[i][j]=remap[g->outputs[i][j]];
    g->count=count;return recomp_vertex_graph_valid(g);
}
/* Validated immutable expressions can be evaluated directly from compact owner
 * storage. No graph copy, source opcodes, persistent scratch or heap allocation. */
static int recomp_vertex_expressions_evaluate(const RecompVertexNode *nodes,unsigned count,
                                      const uint16_t roots[16][4],const float attributes[16][4],
                                      const float uniforms[192][4],float outputs[16][4]) {
    if(!nodes || !roots || !attributes || !uniforms || !outputs || !count || count>RECOMP_VERTEX_NODES)return 0;
    float values[RECOMP_VERTEX_NODES];
    for(unsigned i=0;i<count;++i) {
        const RecompVertexNode *n=&nodes[i];unsigned arity=recomp_vertex_arity(n->op);
        float a=arity?values[n->a]:0,b=arity>1?values[n->b]:0,c=arity>2?values[n->c]:0,value=0;
        switch(n->op) {
        case RECOMP_VERTEX_CONSTANT:memcpy(&value,&n->payload,4);break;
        case RECOMP_VERTEX_ATTRIBUTE:value=attributes[n->payload/4][n->payload%4];break;
        case RECOMP_VERTEX_UNIFORM:value=uniforms[n->payload/4][n->payload%4];break;
        case RECOMP_VERTEX_ADD:value=a+b;break;case RECOMP_VERTEX_MUL:value=a*b;break;
        case RECOMP_VERTEX_MUL_ZERO:value=a==0 || b==0?0:a*b;break;
        case RECOMP_VERTEX_DIV:value=a/b;break;case RECOMP_VERTEX_MIN:value=fminf(a,b);break;
        case RECOMP_VERTEX_MAX:value=fmaxf(a,b);break;case RECOMP_VERTEX_LT:value=a<b?1:0;break;
        case RECOMP_VERTEX_GE:value=a>=b?1:0;break;case RECOMP_VERTEX_SELECT:value=a!=0?b:c;break;
        case RECOMP_VERTEX_NEGATE:value=-a;break;case RECOMP_VERTEX_ABS:value=fabsf(a);break;
        case RECOMP_VERTEX_SQRT:value=sqrtf(a);break;case RECOMP_VERTEX_LOG2:value=log2f(a);break;
        case RECOMP_VERTEX_EXP2:value=exp2f(a);break;case RECOMP_VERTEX_ISNAN:value=isnan(a)?1:0;break;
        case RECOMP_VERTEX_COPY_SIGN:value=copysignf(a,b);break;default:return 0;
        }
        values[i]=value;
    }
    for(unsigned i=0;i<16;++i)for(unsigned j=0;j<4;++j)outputs[i][j]=values[roots[i][j]];
    return 1;
}
static int recomp_vertex_graph_evaluate(const RecompVertexGraph *g,const float attributes[16][4],
                                      const float uniforms[192][4],float outputs[16][4]) {
    if(!recomp_vertex_graph_valid(g))return 0;
    return recomp_vertex_expressions_evaluate(g->nodes,g->count,g->outputs,attributes,uniforms,outputs);
}

typedef struct {char *text;size_t length,capacity;int failed;} RecompVertexWriter;
static void recomp_vertex_emit(RecompVertexWriter *w,const char *format,...) {
    if(w->failed)return;va_list args;va_start(args,format);
    int n=vsnprintf(w->text+w->length,w->capacity-w->length,format,args);va_end(args);
    if(n<0 || (size_t)n>=w->capacity-w->length)w->failed=1;else w->length+=(size_t)n;
}
/* Language 0=HLSL, 1=GLSL. GPU numerical parity is a backend obligation. */
static size_t recomp_vertex_graph_shader(const RecompVertexGraph *g,int glsl,char *text,size_t capacity) {
    if(!text || !capacity)return 0;text[0]=0;
    if((glsl!=0 && glsl!=1) || !recomp_vertex_graph_valid(g))return 0;
    RecompVertexWriter w={text,0,capacity,0};
    recomp_vertex_emit(&w,"float temp_vmul(float a,float b){return a==0.0||b==0.0?0.0:a*b;}\n"
        "float temp_vmin(float a,float b){return isnan(a)?b:isnan(b)?a:min(a,b);}\n"
        "float temp_vmax(float a,float b){return isnan(a)?b:isnan(b)?a:max(a,b);}\n"
        "float temp_vsign(float a,float b){return %s;}\n"
        "void temp_vertex(in %s attributes[16],in %s uniforms[192],out %s outputs[16]){\n",
        glsl?"uintBitsToFloat((floatBitsToUint(b)&0x80000000u)|(floatBitsToUint(a)&0x7fffffffu))":
             "asfloat((asuint(b)&0x80000000u)|(asuint(a)&0x7fffffffu))",
        glsl?"vec4":"float4",glsl?"vec4":"float4",glsl?"vec4":"float4");
    for(unsigned i=0;i<g->count;++i) {
        const RecompVertexNode *n=&g->nodes[i];recomp_vertex_emit(&w,"precise float n%u=",i);
        switch(n->op) {
        case RECOMP_VERTEX_CONSTANT:recomp_vertex_emit(&w,"%s(0x%08xu)",glsl?"uintBitsToFloat":"asfloat",n->payload);break;
        case RECOMP_VERTEX_ATTRIBUTE:case RECOMP_VERTEX_UNIFORM:
            recomp_vertex_emit(&w,"%s[%u].%c",n->op==RECOMP_VERTEX_ATTRIBUTE?"attributes":"uniforms",n->payload/4,"xyzw"[n->payload%4]);break;
        case RECOMP_VERTEX_ADD:case RECOMP_VERTEX_MUL:case RECOMP_VERTEX_DIV:
            recomp_vertex_emit(&w,"n%u%cn%u",n->a,n->op==RECOMP_VERTEX_ADD?'+':n->op==RECOMP_VERTEX_MUL?'*':'/',n->b);break;
        case RECOMP_VERTEX_MUL_ZERO:case RECOMP_VERTEX_MIN:case RECOMP_VERTEX_MAX:case RECOMP_VERTEX_COPY_SIGN:
            recomp_vertex_emit(&w,"temp_v%s(n%u,n%u)",n->op==RECOMP_VERTEX_MUL_ZERO?"mul":n->op==RECOMP_VERTEX_MIN?"min":n->op==RECOMP_VERTEX_MAX?"max":"sign",n->a,n->b);break;
        case RECOMP_VERTEX_LT:case RECOMP_VERTEX_GE:recomp_vertex_emit(&w,"(n%u%s n%u?1.0:0.0)",n->a,n->op==RECOMP_VERTEX_LT?"<":">=",n->b);break;
        case RECOMP_VERTEX_SELECT:recomp_vertex_emit(&w,"(n%u!=0.0?n%u:n%u)",n->a,n->b,n->c);break;
        case RECOMP_VERTEX_NEGATE:recomp_vertex_emit(&w,"-n%u",n->a);break;
        case RECOMP_VERTEX_ABS:case RECOMP_VERTEX_SQRT:case RECOMP_VERTEX_LOG2:case RECOMP_VERTEX_EXP2:case RECOMP_VERTEX_ISNAN:
            recomp_vertex_emit(&w,"%s(n%u)%s",n->op==RECOMP_VERTEX_ABS?"abs":n->op==RECOMP_VERTEX_SQRT?"sqrt":n->op==RECOMP_VERTEX_LOG2?"log2":n->op==RECOMP_VERTEX_EXP2?"exp2":"isnan",n->a,n->op==RECOMP_VERTEX_ISNAN?"?1.0:0.0":"");break;
        default:w.failed=1;break;
        }
        recomp_vertex_emit(&w,";\n");
    }
    for(unsigned i=0;i<16;++i)recomp_vertex_emit(&w,"outputs[%u]=%s(n%u,n%u,n%u,n%u);\n",i,glsl?"vec4":"float4",g->outputs[i][0],g->outputs[i][1],g->outputs[i][2],g->outputs[i][3]);
    recomp_vertex_emit(&w,"}\n");if(w.failed){text[0]=0;return 0;}return w.length;
}
#endif
