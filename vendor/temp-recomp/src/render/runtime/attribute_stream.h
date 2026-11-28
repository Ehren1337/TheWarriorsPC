#ifndef TEMP_ATTRIBUTE_STREAM_H
#define TEMP_ATTRIBUTE_STREAM_H
#include "attribute_record.h"
/* Synchronous borrowed records; callback finishes before commit/recycle and
 * must not modify unread input. Completed prefix remains applied on failure.
 * No console/device addresses, allocation, retained pointers or shader math. */
typedef int (*TempAttributeVisit)(void *,size_t,uint32_t,uint32_t,const void *,size_t);
typedef enum {TEMP_ATTRIBUTE_OTHER,TEMP_ATTRIBUTE_MORE,TEMP_ATTRIBUTE_INVALID,
 TEMP_ATTRIBUTE_REJECTED,TEMP_ATTRIBUTE_LIMIT} TempAttributeStop;
typedef struct {size_t bytes;uint32_t records,headers;TempAttributeStop stop;} TempAttributeRun;
static inline TempAttributeRun temp_attribute_stream(const void *data,size_t mapped_bytes,
 size_t published_bytes,uint32_t max_records,size_t word_budget,TempAttributeVisit visit,void *context){
 TempAttributeRun out={0,0,0,TEMP_ATTRIBUTE_INVALID};
 if(!data || published_bytes>mapped_bytes || (uintptr_t)data>UINTPTR_MAX-mapped_bytes || !visit)return out;
 const unsigned char *input=(const unsigned char *)data;
 for(;;){
  if(out.records==max_records || out.bytes/4>=word_budget){out.stop=TEMP_ATTRIBUTE_LIMIT;return out;}
  if(published_bytes-out.bytes<4){out.stop=TEMP_ATTRIBUTE_MORE;return out;}
  uint32_t header;memcpy(&header,input+out.bytes,4);
  if((header&0xffffffu)!=TEMP_ATTRIBUTE_RECORD_KIND){out.stop=TEMP_ATTRIBUTE_OTHER;return out;}
  ++out.headers;uint32_t attribute=(header>>24)&15,format=header>>28;
  size_t payload=temp_attribute_payload_bytes(format),bytes=payload+4;
  if(!payload || bytes>mapped_bytes-out.bytes)return out;
  if(bytes>published_bytes-out.bytes){out.stop=TEMP_ATTRIBUTE_MORE;return out;}
  if(!visit(context,out.bytes,attribute,format,input+out.bytes+4,bytes)){
   out.stop=TEMP_ATTRIBUTE_REJECTED;return out;
  }
  out.bytes+=bytes;++out.records;
 }
}
#endif
