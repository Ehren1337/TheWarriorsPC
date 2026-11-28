#ifndef TEMP_UNIFORM_STREAM_H
#define TEMP_UNIFORM_STREAM_H
#include "uniform_record.h"
/* Serialized borrowed native transport. Callback must finish reading payload
 * before returning and must not alter unread input. Commit/recycle only on
 * success. Completed prefix remains applied when a later record fails.
 * mapped_bytes is a hard storage boundary; published_bytes may be smaller.
 * No allocation, retained pointer, source-console method or graphics API. */
typedef int (*TempUniformVisit)(void *,size_t,uint32_t,const void *,uint32_t,size_t);
typedef enum {TEMP_UNIFORM_OTHER,TEMP_UNIFORM_MORE,TEMP_UNIFORM_INVALID,
    TEMP_UNIFORM_REJECTED,TEMP_UNIFORM_LIMIT} TempUniformStop;
typedef struct {size_t bytes;uint32_t records,headers;TempUniformStop stop;} TempUniformRun;
static inline TempUniformRun temp_uniform_stream(const void *data,size_t mapped_bytes,
    size_t published_bytes,uint32_t vectors,uint32_t max_words,uint32_t max_records,
    size_t word_budget,TempUniformVisit visit,void *context) {
    TempUniformRun out={0,0,0,TEMP_UNIFORM_INVALID};
    if(!data || published_bytes>mapped_bytes || (uintptr_t)data>UINTPTR_MAX-mapped_bytes ||
       !vectors || !max_words || !visit)return out;
    const unsigned char *input=(const unsigned char *)data;
    for(;;){
        if(out.records==max_records || out.bytes/4>=word_budget){out.stop=TEMP_UNIFORM_LIMIT;return out;}
        if(published_bytes-out.bytes<4){out.stop=TEMP_UNIFORM_MORE;return out;}
        uint32_t kind;memcpy(&kind,input+out.bytes,4);
        if(kind!=TEMP_UNIFORM_RECORD_KIND){out.stop=TEMP_UNIFORM_OTHER;return out;}
        ++out.headers;
        /* A short published header is pending even at the storage boundary.
         * Validate payload storage only after its complete header is visible. */
        if(published_bytes-out.bytes<12){out.stop=TEMP_UNIFORM_MORE;return out;}
        TempUniformRecord record;memcpy(&record,input+out.bytes,12);
        size_t bytes=temp_uniform_record_bytes(record.first,record.words,vectors);
        if(!bytes || record.words>max_words || bytes>mapped_bytes-out.bytes)return out;
        if(bytes>published_bytes-out.bytes){out.stop=TEMP_UNIFORM_MORE;return out;}
        if(!visit(context,out.bytes,record.first,input+out.bytes+12,record.words,bytes)){
            out.stop=TEMP_UNIFORM_REJECTED;return out;
        }
        out.bytes+=bytes;++out.records;
    }
}
#endif
