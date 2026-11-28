// Framing-only preflight for older queued work. Caller owns stable mapped
// storage and serialization; accepted methods still execute in the real parser.
#pragma once
#include "runtime/uniform_record.h"
#include "xbox_method_packet.h"
namespace temp_recomp {
template<class Read>bool CompleteQueuedGraphicsPrefix(uint32_t p,uint32_t end,uint32_t vectors,uint32_t constant_push,uint32_t constant_method,Read read){
    if(p>end||((p|end)&3))return false;
    while(p<end){if(end-p<4)return false;const auto head=read(p);
        if(head==TEMP_UNIFORM_RECORD_KIND){if(end-p<12)return false;const auto n=temp_uniform_record_bytes(read(p+4),read(p+8),vectors);if(!n||(read(p+8)&3)||n>end-p)return false;p+=uint32_t(n);continue;}
        if(head==constant_push&&end-p>=12){const auto hdr=read(p+8),n=hdr>>18;if((hdr&0x1ffc)==constant_method&&uint64_t(n)*4<=end-p-12){p+=12+n*4;continue;}}
        const xdk::MethodPacket packet{head};
        if(!packet.Fits(end-p-4))return false;
        p+=4+packet.PayloadBytes();
    }return p==end;
}
}
