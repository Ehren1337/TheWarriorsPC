#ifndef TEMP_SCALAR_STATE_STREAM_H
#define TEMP_SCALAR_STATE_STREAM_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
/* Address-free borrowed scalar records: low 24-bit type, high 8-bit kind,
 * followed by four raw value bytes. Owner supplies the accepted type catalog.
 * Visitor finishes before publication/recycle; it must not modify unread data
 * or the catalog. No allocation, retained pointers, state coalescing or GPU IO. */
/* Producer counterpart: one raw scalar record, with no publication, allocation
 * or retained pointer. Validation finishes before even an unaligned output is
 * changed. The owner supplies a native type and its kind range. */
static inline int temp_scalar_state_record(void *out,uint32_t tag,uint32_t kind,
 uint32_t value,uint8_t first,uint8_t last) {
 if(!out || (uintptr_t)out>UINTPTR_MAX-8 || !tag || tag>0xffffffu ||
    first>last || kind<first || kind>last)return 0;
 uint32_t record[2]={tag|(kind<<24),value};memcpy(out,record,8);return 1;
}
typedef struct {uint32_t tag;uint8_t first,last;} TempScalarType;
typedef int (*TempScalarVisit)(void *,size_t,uint32_t,uint32_t,const void *);
typedef enum {TEMP_SCALAR_OTHER,TEMP_SCALAR_MORE,TEMP_SCALAR_INVALID,
 TEMP_SCALAR_REJECTED,TEMP_SCALAR_LIMIT} TempScalarStop;
typedef struct {size_t bytes;uint32_t records,headers;TempScalarStop stop;} TempScalarRun;
static inline TempScalarRun temp_scalar_state_stream(const void *data,size_t mapped,
 size_t published,const TempScalarType *types,size_t type_count,uint32_t max_records,
 size_t word_budget,TempScalarVisit visit,void *context){
 TempScalarRun out={0,0,0,TEMP_SCALAR_INVALID};
 if(!data || published>mapped || (uintptr_t)data>UINTPTR_MAX-mapped || !visit ||
    !types || !type_count || type_count>8 ||
    (uintptr_t)types>UINTPTR_MAX-type_count*sizeof(*types))return out;
 for(size_t i=0;i<type_count;++i){
  if(!types[i].tag || types[i].tag>0xffffffu || types[i].first>types[i].last)return out;
  for(size_t j=0;j<i;++j)if(types[i].tag==types[j].tag)return out;
 }
 const unsigned char *input=(const unsigned char *)data;
 for(;;){
  if(out.records==max_records || out.bytes/4>=word_budget){out.stop=TEMP_SCALAR_LIMIT;return out;}
  if(published-out.bytes<4){out.stop=TEMP_SCALAR_MORE;return out;}
  uint32_t header;memcpy(&header,input+out.bytes,4);size_t type=0;
  while(type<type_count && types[type].tag!=(header&0xffffffu))++type;
  if(type==type_count){out.stop=TEMP_SCALAR_OTHER;return out;}
  ++out.headers;uint32_t kind=header>>24;
  if(kind<types[type].first || kind>types[type].last || mapped-out.bytes<8)return out;
  if(published-out.bytes<8){out.stop=TEMP_SCALAR_MORE;return out;}
  if(!visit(context,out.bytes,types[type].tag,kind,input+out.bytes+4)){
   out.stop=TEMP_SCALAR_REJECTED;return out;
  }
  out.bytes+=8;++out.records;
 }
}
#endif
