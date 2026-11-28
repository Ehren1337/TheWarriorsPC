#include "material_program.h"
#include "vertex_program.h"
#include <mutex>
#include <cstdlib>
#include <cstring>
#include <cstddef>
#include <limits>
namespace {
struct Slot { unsigned char *data=nullptr; uint64_t generation=0; uint32_t refs=0,bytes=0,exports=0,kind=0; };
#ifdef _MSC_VER
static_assert(sizeof(Slot)==32,"Existing program slot storage must not grow");
#endif
std::mutex guard;
Slot slots[TEMP_MATERIAL_PROGRAM_SLOTS];
struct Ticket {uint64_t program=0,generation=0;};
Ticket tickets[TEMP_MATERIAL_TICKET_SLOTS];
uint32_t pending=0;
TempMaterialProgramStats counters={};
TempRenderProgramLimits limits={TEMP_RENDER_PROGRAM_SLOTS,TEMP_RENDER_PROGRAM_BYTES};
const uint64_t max_generation=std::numeric_limits<uint64_t>::max()>>8;
Slot *lookup(TempMaterialProgram handle,unsigned kind=0) {
    unsigned index=(unsigned)(handle&255u);
    if(!index || index>TEMP_MATERIAL_PROGRAM_SLOTS || !(handle>>8))return nullptr;
    Slot &slot=slots[index-1];
    return slot.data && (slot.kind==kind || (!kind && slot.kind==2)) && slot.generation==(handle>>8)?&slot:nullptr;
}
TempMaterialProgram identifier(unsigned index){return (slots[index].generation<<8)|(index+1);}
}
extern "C" int temp_render_program_limits_configure(uint32_t count,uint32_t bytes) {
    std::lock_guard<std::mutex> lock(guard);
    if(!count || count>TEMP_RENDER_PROGRAM_SLOTS || !bytes || bytes>TEMP_RENDER_PROGRAM_BYTES || counters.created)return 0;
    limits={count,bytes};return 1;
}
extern "C" TempRenderProgramLimits temp_render_program_limits(void) {
    std::lock_guard<std::mutex> lock(guard);return limits;
}
/* Call only while guard is held. No extra retained factory metadata. */
static TempRenderProgramCreation creation_result(uint64_t program,unsigned failure,uint32_t bytes) {
    if(failure)++counters.rejected;
    return {program,failure,bytes,counters.live,counters.payload_bytes};
}
static TempRenderProgramCreation creation_failure(unsigned failure,uint32_t bytes=0) {
    std::lock_guard<std::mutex> lock(guard);return creation_result(0,failure,bytes);
}
static TempRenderProgramCreation create(const RecompMaterialGraph *input,const uint16_t *exports,unsigned count,int color=0) {
    /* Caller owns immutable input during this call; canonicalize dead nodes
     * before exact sharing. Allocation accounts requested payload, not opaque
     * allocator bookkeeping. No device/source types enter this registry. */
    if(!recomp_material_valid(input) || (count && (!exports || count>(color?124u:128u)))){
        return creation_failure(TEMP_RENDER_PROGRAM_INPUT);
    }
    RecompMaterialGraph graph=*input;
    uint16_t roots[128];
    if(count){
        unsigned offset=color?4:0;if(color)std::memcpy(roots,graph.output,8);
        std::memcpy(roots+offset,exports,count*2);
        if(!recomp_material_compact_roots(&graph,roots,count+offset))return creation_failure(TEMP_RENDER_PROGRAM_COMPACTION);
        if(color)std::memmove(roots,roots+4,count*2);
    }
    else if(!recomp_material_compact(&graph))return creation_failure(TEMP_RENDER_PROGRAM_COMPACTION);
    uint32_t body=(uint32_t)(offsetof(RecompMaterialGraph,nodes)+graph.count*sizeof(RecompMaterialNode));
    uint32_t bytes=body+count*2;
    std::lock_guard<std::mutex> lock(guard);
    unsigned available=limits.slots,kind=color&&count?2:0;
    for(unsigned i=0;i<limits.slots;++i){Slot &slot=slots[i];
        if(slot.data && slot.kind==kind && slot.exports==count && slot.bytes==bytes && !memcmp(slot.data,&graph,body) &&
           (!count || !memcmp(slot.data+body,roots,count*2))){
            if(slot.refs==UINT32_MAX)return creation_result(0,TEMP_RENDER_PROGRAM_REFERENCES,bytes);
            ++slot.refs;++counters.shared;return creation_result(identifier(i),TEMP_RENDER_PROGRAM_OK,bytes);
        }
        if(!slot.data && slot.generation<max_generation && available==limits.slots)available=i;
    }
    if(available==limits.slots)return creation_result(0,TEMP_RENDER_PROGRAM_SLOTS_FULL,bytes);
    if(bytes>limits.payload_bytes-counters.payload_bytes)return creation_result(0,TEMP_RENDER_PROGRAM_PAYLOAD_FULL,bytes);
    unsigned char *data=(unsigned char *)std::malloc(bytes);
    if(!data)return creation_result(0,TEMP_RENDER_PROGRAM_ALLOCATION,bytes);
    std::memcpy(data,&graph,body);if(count)std::memcpy(data+body,roots,count*2);Slot &slot=slots[available];
    slot.data=data;slot.bytes=bytes;slot.exports=count;slot.kind=kind;slot.refs=1;++slot.generation;
    ++counters.created;++counters.live;counters.payload_bytes+=bytes;
    return creation_result(identifier(available),TEMP_RENDER_PROGRAM_OK,bytes);
}
extern "C" TempRenderProgramCreation temp_material_program_create_checked(const RecompMaterialGraph *input){return create(input,nullptr,0);}
extern "C" TempRenderProgramCreation temp_material_function_create_checked(const RecompMaterialGraph *input,const uint16_t *exports,uint32_t count){
    return count?create(input,exports,count):creation_failure(TEMP_RENDER_PROGRAM_INPUT);
}
extern "C" TempRenderProgramCreation temp_material_program_create_exports_checked(const RecompMaterialGraph *input,const uint16_t *exports,uint32_t count){
    return count?create(input,exports,count,1):creation_failure(TEMP_RENDER_PROGRAM_INPUT);
}
extern "C" uint32_t temp_material_function_exports(TempMaterialProgram program){
    std::lock_guard<std::mutex> lock(guard);Slot *slot=lookup(program);return slot?slot->exports:0;
}
extern "C" TempMaterialProgram temp_material_program_create(const RecompMaterialGraph *input){return temp_material_program_create_checked(input).program;}
extern "C" TempMaterialProgram temp_material_function_create(const RecompMaterialGraph *input,const uint16_t *exports,uint32_t count){
    return count?temp_material_function_create_checked(input,exports,count).program:0;
}
extern "C" int temp_material_function_copy(TempMaterialProgram function,RecompMaterialGraph *graph,uint16_t *exports,uint32_t count){
    std::lock_guard<std::mutex> lock(guard);Slot *slot=lookup(function);
    if(!slot || !graph || !exports || slot->exports!=count || !count)return 0;
    uint32_t body=slot->bytes-count*2;
    std::memset(graph,0,sizeof(*graph));std::memcpy(graph,slot->data,body);
    std::memcpy(exports,slot->data+body,count*2);return 1;
}
extern "C" TempMaterialProgram temp_material_program_link(TempMaterialProgram prefix,TempMaterialProgram suffix,uint32_t inputs){
    RecompMaterialGraph first,last,linked;uint16_t roots[128];
    if(!inputs || inputs>128 || !temp_material_function_copy(prefix,&first,roots,inputs) ||
       !temp_material_program_copy(suffix,&last) || !recomp_material_link(&first,roots,inputs,&last,&linked))return 0;
    return temp_material_program_create(&linked);
}
static int program_retain(uint64_t program,unsigned kind){
    std::lock_guard<std::mutex> lock(guard);Slot *slot=lookup(program,kind);
    if(!slot || slot->refs==UINT32_MAX){++counters.rejected;return 0;}
    ++slot->refs;++counters.retained;return 1;
}
static int program_release(uint64_t program,unsigned kind){
    std::lock_guard<std::mutex> lock(guard);Slot *slot=lookup(program,kind);
    if(!slot){++counters.rejected;return 0;}
    ++counters.released;if(--slot->refs)return 1;
    counters.payload_bytes-=slot->bytes;--counters.live;
    std::free(slot->data);slot->data=nullptr;slot->bytes=0;slot->exports=0;return 1;
}
extern "C" int temp_material_program_copy(TempMaterialProgram program,RecompMaterialGraph *graph){
    std::lock_guard<std::mutex> lock(guard);Slot *slot=lookup(program);
    if(!slot || !graph || (slot->exports && slot->kind!=2)){++counters.rejected;return 0;}
    std::memset(graph,0,sizeof(*graph));std::memcpy(graph,slot->data,slot->bytes-slot->exports*2);
    /* Rendering needs only color roots. Optional exports remain owned by the
     * registry; unused export-only inputs must not enter shader binding. */
    return slot->kind==2?recomp_material_compact(graph):1;
}
static uint64_t program_enqueue(uint64_t program,unsigned kind){
    std::lock_guard<std::mutex> lock(guard);Slot *slot=lookup(program,kind);
    if(!slot || slot->refs==UINT32_MAX){++counters.rejected;return 0;}
    for(unsigned i=0;i<TEMP_MATERIAL_TICKET_SLOTS;++i){Ticket &ticket=tickets[i];
        if(ticket.program || ticket.generation>=max_generation)continue;
        ++slot->refs;++counters.retained;ticket.program=program;++ticket.generation;++pending;
        return (ticket.generation<<8)|(i+1);
    }
    ++counters.rejected;return 0;
}
static uint64_t program_take(uint64_t handle,unsigned kind){
    std::lock_guard<std::mutex> lock(guard);unsigned index=(unsigned)(handle&255u);
    if(!index || index>TEMP_MATERIAL_TICKET_SLOTS || !(handle>>8)){++counters.rejected;return 0;}
    Ticket &ticket=tickets[index-1];
    if(!ticket.program || ticket.generation!=(handle>>8) || !lookup(ticket.program,kind)){++counters.rejected;return 0;}
    uint64_t program=ticket.program;ticket.program=0;--pending;return program;
}
namespace {
uint64_t work_value(const void *work,unsigned offset){uint64_t v;std::memcpy(&v,(const unsigned char *)work+offset,8);return v;}
void work_write(void *work,unsigned offset,uint64_t v){std::memcpy((unsigned char *)work+offset,&v,8);}
bool queue_valid(const TempMaterialQueue *q){
    return q && q->issued>=q->consumed && q->issued<=TEMP_MATERIAL_QUEUE_MAX_SEQUENCE &&
        q->issued-q->consumed==q->pending &&
        (q->pending ? q->head && q->tail : !q->head && !q->tail);
}
}
static uint64_t queue_enqueue(TempProgramQueue *q,void *work,uint64_t program,unsigned kind){
    std::lock_guard<std::mutex> lock(guard);Slot *slot=lookup(program,kind);
    if(!queue_valid(q) || !work || ((uintptr_t)work&3) || !slot || slot->refs==UINT32_MAX ||
       q->issued==TEMP_MATERIAL_QUEUE_MAX_SEQUENCE || q->pending==UINT32_MAX ||
       work_value(work,0) || work_value(work,8)){++counters.rejected;return 0;}
    work_write(work,0,program);work_write(work,8,0);
    if(q->tail)work_write(q->tail,8,(uint64_t)(uintptr_t)work);else q->head=work;
    q->tail=work;++q->pending;++q->issued;++slot->refs;++counters.retained;return q->issued;
}
static uint64_t queue_take(TempProgramQueue *q,void *work,uint64_t expected,uint64_t sequence,unsigned kind){
    std::lock_guard<std::mutex> lock(guard);
    if(!queue_valid(q) || !q->pending || !work || q->head!=work || sequence!=q->consumed+1){++counters.rejected;return 0;}
    uint64_t actual=work_value(work,0);
    if(((kind==0 || expected) && actual!=expected) || !lookup(actual,kind)){++counters.rejected;return 0;}
    void *next=(void *)(uintptr_t)work_value(work,8);
    if((q->pending==1 && (work!=q->tail || next)) || (q->pending>1 && (!next || work==q->tail))){++counters.rejected;return 0;}
    q->head=next;if(!--q->pending)q->tail=nullptr;++q->consumed;
    work_write(work,0,0);work_write(work,8,0);return actual;
}
extern "C" uint64_t temp_material_queue_enqueue(TempMaterialQueue *q,void *w,TempMaterialProgram p){return queue_enqueue(q,w,p,0);}
extern "C" TempMaterialProgram temp_material_queue_take(TempMaterialQueue *q,void *w,TempMaterialProgram p,uint64_t s){return queue_take(q,w,p,s,0);}
extern "C" uint64_t temp_vertex_queue_enqueue(TempVertexQueue *q,void *w,TempVertexProgram p){return queue_enqueue(q,w,p,1);}
extern "C" TempVertexProgram temp_vertex_queue_take(TempVertexQueue *q,void *w,uint64_t s){return queue_take(q,w,0,s,1);}
extern "C" int temp_material_program_cancel(TempMaterialTicket ticket){
    uint64_t program=temp_material_program_take(ticket);return program?temp_material_program_release(program):0;
}
extern "C" uint32_t temp_material_program_pending(void){
    std::lock_guard<std::mutex> lock(guard);return pending;
}
extern "C" void temp_material_program_stats(TempMaterialProgramStats *out){
    if(!out)return;std::lock_guard<std::mutex> lock(guard);*out=counters;
}

extern "C" int temp_material_program_live(TempMaterialProgram program){
    std::lock_guard<std::mutex> lock(guard);Slot *slot=lookup(program);return slot && (!slot->exports || slot->kind==2);
}
extern "C" size_t temp_material_program_shader(TempMaterialProgram program,int glsl,char *source,size_t capacity){
    if(!source || !capacity)return 0;source[0]=0;
    RecompMaterialGraph graph;
    if(!temp_material_program_copy(program,&graph))return 0;
    /* Retained D3D material generation permits compiler contraction. Keep the
     * graph/CPU arithmetic ordered, and validate this shader policy separately. */
    size_t length=recomp_material_shader_policy(&graph,glsl,0,source,capacity);if(!length)return 0;
    RecompMaterialWriter w={source,length,capacity,0};const char *type=glsl?"vec4":"float4";
    recomp_material_emit(&w,"%s temp_material_bound(%s diffuse,%s specular,float fog,%s t0,%s t1,%s t2,%s t3,%s constants[18],%s fog_color){float m[128];\n",type,type,type,type,type,type,type,type,type);
    unsigned char bound[128]={0};const char *lanes="rgba";
    for(unsigned i=0;i<graph.count;++i)if(graph.nodes[i].op==RECOMP_MAT_INPUT){
        unsigned slot=graph.nodes[i].payload;if(bound[slot])continue;bound[slot]=1;
        if(slot<4)recomp_material_emit(&w,"m[%u]=diffuse.%c;\n",slot,lanes[slot]);
        else if(slot<8)recomp_material_emit(&w,"m[%u]=specular.%c;\n",slot,lanes[slot-4]);
        else if(slot<12)recomp_material_emit(&w,"m[%u]=fog_color.%c;\n",slot,lanes[slot-8]);
        else if(slot<28)recomp_material_emit(&w,"m[%u]=t%u.%c;\n",slot,(slot-12)/4,lanes[(slot-12)%4]);
        else if(slot<100)recomp_material_emit(&w,"m[%u]=constants[%u].%c;\n",slot,(slot-28)/4,lanes[(slot-28)%4]);
        else if(slot==100)recomp_material_emit(&w,"m[100]=fog;\n");
        else w.failed=1;
    }
    recomp_material_emit(&w,"return temp_material(m);}\n");
    if(w.failed){source[0]=0;return 0;}return w.length;
}

/* Vertex and material graphs share the same slot, payload and ticket budgets.
 * A program's kind is part of identity validation, never inferred from bytes. */
extern "C" int temp_material_program_retain(TempMaterialProgram p){return program_retain(p,0);}
extern "C" int temp_material_program_release(TempMaterialProgram p){return program_release(p,0);}
extern "C" TempMaterialTicket temp_material_program_enqueue(TempMaterialProgram p){return program_enqueue(p,0);}
extern "C" TempMaterialProgram temp_material_program_take(TempMaterialTicket t){return program_take(t,0);}
extern "C" TempRenderProgramCreation temp_vertex_program_create_checked(const RecompVertexGraph *input){
    if(!recomp_vertex_graph_valid(input)){
        return creation_failure(TEMP_RENDER_PROGRAM_INPUT);
    }
    RecompVertexGraph graph=*input;
    if(!recomp_vertex_graph_compact(&graph))return creation_failure(TEMP_RENDER_PROGRAM_COMPACTION);
    uint32_t bytes=(uint32_t)(offsetof(RecompVertexGraph,nodes)+graph.count*sizeof(RecompVertexNode));
    std::lock_guard<std::mutex> lock(guard);unsigned available=limits.slots;
    for(unsigned i=0;i<limits.slots;++i){Slot &slot=slots[i];
        if(slot.data && slot.kind==1 && slot.bytes==bytes && !memcmp(slot.data,&graph,bytes)){
            if(slot.refs==UINT32_MAX)return creation_result(0,TEMP_RENDER_PROGRAM_REFERENCES,bytes);
            ++slot.refs;++counters.shared;return creation_result(identifier(i),TEMP_RENDER_PROGRAM_OK,bytes);
        }
        if(!slot.data && slot.generation<max_generation && available==limits.slots)available=i;
    }
    if(available==limits.slots)return creation_result(0,TEMP_RENDER_PROGRAM_SLOTS_FULL,bytes);
    if(bytes>limits.payload_bytes-counters.payload_bytes)return creation_result(0,TEMP_RENDER_PROGRAM_PAYLOAD_FULL,bytes);
    unsigned char *data=(unsigned char *)std::malloc(bytes);
    if(!data)return creation_result(0,TEMP_RENDER_PROGRAM_ALLOCATION,bytes);
    std::memcpy(data,&graph,bytes);Slot &slot=slots[available];
    slot.data=data;slot.bytes=bytes;slot.exports=0;
    for(unsigned i=0;i<graph.count;++i)if(graph.nodes[i].op==RECOMP_VERTEX_ATTRIBUTE)
        slot.exports|=1u<<(graph.nodes[i].payload/4);
    slot.kind=1;slot.refs=1;++slot.generation;
    ++counters.created;++counters.live;counters.payload_bytes+=bytes;return creation_result(identifier(available),TEMP_RENDER_PROGRAM_OK,bytes);
}
extern "C" TempVertexProgram temp_vertex_program_create(const RecompVertexGraph *input){return temp_vertex_program_create_checked(input).program;}
extern "C" int temp_vertex_program_retain(TempVertexProgram p){return program_retain(p,1);}
extern "C" int temp_vertex_program_release(TempVertexProgram p){return program_release(p,1);}
extern "C" int temp_vertex_program_live(TempVertexProgram p){
    std::lock_guard<std::mutex> lock(guard);return lookup(p,1)!=nullptr;
}
extern "C" int temp_vertex_program_attributes(TempVertexProgram p,uint32_t *attributes){
    std::lock_guard<std::mutex> lock(guard);Slot *slot=lookup(p,1);
    if(!slot || !attributes){++counters.rejected;return 0;}
    *attributes=slot->exports;return 1;
}
extern "C" int temp_vertex_program_copy(TempVertexProgram p,RecompVertexGraph *graph){
    std::lock_guard<std::mutex> lock(guard);Slot *slot=lookup(p,1);
    if(!slot || !graph){++counters.rejected;return 0;}
    std::memset(graph,0,sizeof(*graph));std::memcpy(graph,slot->data,slot->bytes);return 1;
}
extern "C" int temp_vertex_program_evaluate(TempVertexProgram p,const float attributes[16][4],
                                                const float uniforms[192][4],float outputs[16][4]) {
    if(!attributes || !uniforms || !outputs)return 0;
    const unsigned char *data;
    {
        std::lock_guard<std::mutex> lock(guard);Slot *slot=lookup(p,1);
        if(!slot || slot->refs==UINT32_MAX){++counters.rejected;return 0;}
        ++slot->refs;data=slot->data;
    }
    // An extra temporary ref keeps immutable payload alive outside the registry
    // lock, even when the producer/cache retires during software execution.
    struct Header {uint32_t count,failed;uint16_t outputs[16][4];} header;
    static_assert(sizeof(Header)==offsetof(RecompVertexGraph,nodes),"compact vertex header");
    std::memcpy(&header,data,sizeof(header));
    const auto *nodes=reinterpret_cast<const RecompVertexNode *>(data+sizeof(header));
    int result=recomp_vertex_expressions_evaluate(nodes,header.count,header.outputs,attributes,uniforms,outputs);
    program_release(p,1);return result;
}
extern "C" size_t temp_vertex_program_shader(TempVertexProgram p,int glsl,char *source,size_t capacity){
    if(!source || !capacity)return 0;source[0]=0;RecompVertexGraph graph;
    if(!temp_vertex_program_copy(p,&graph))return 0;
    return recomp_vertex_graph_shader(&graph,glsl!=0,source,capacity);
}
extern "C" TempVertexTicket temp_vertex_program_enqueue(TempVertexProgram p){return program_enqueue(p,1);}
extern "C" TempVertexProgram temp_vertex_program_take(TempVertexTicket t){return program_take(t,1);}
extern "C" int temp_vertex_program_cancel(TempVertexTicket t){
    uint64_t p=program_take(t,1);return p?program_release(p,1):0;
}
extern "C" uint32_t temp_vertex_program_pending(void){return temp_material_program_pending();}
extern "C" void temp_vertex_program_stats(TempRenderProgramStats *out){temp_material_program_stats(out);}
