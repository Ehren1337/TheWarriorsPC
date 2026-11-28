/*
MIT License

Copyright (c) 2026 TGP482

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/
// Carried forward from runtime/xdk/command_stream_cursor.h, added in 4a770d5.
#pragma once
#include <cstdint>
#include <set>
#include <stdexcept>
#include <tuple>
namespace xdk {
// Only command-buffer routing,not an emulated GPU. Routed packets still call
// the existing native adapters. Complete bounded graphs must return to PUT.
// One CALL slot matches this source protocol;nesting and missing RETURN reject.
class CommandStreamCursor {
    uint32_t begin_,end_,arena_,arena_bytes_,physical_low_,physical_bytes_;
    uint32_t return_=0,words_=0;
    bool call_=false;
    std::set<std::tuple<uint32_t,uint32_t,uint32_t>>visited_;
    void CheckRoot(uint32_t target)const{
        if(target>=arena_&&uint64_t(target)<uint64_t(arena_)+arena_bytes_&&
           (target<begin_||target>end_))
            throw std::invalid_argument("Command jump enters unpublished scratch bytes");
    }
public:
    CommandStreamCursor(uint32_t begin,uint32_t end,uint32_t arena,uint32_t bytes,uint32_t low,uint32_t physical):
        begin_(begin),end_(end),arena_(arena),arena_bytes_(bytes),physical_low_(low),physical_bytes_(physical){
        if((begin|end|arena|bytes)&3||begin>end||begin<arena||uint64_t(end)>uint64_t(arena)+bytes||
           physical<=low||physical>0x40000000u)
            throw std::invalid_argument("Invalid native command-stream extent");
    }
    static bool Control(uint32_t head){
        return (head&3)==1||(head&3)==2||head==0x20000||(head&0xe0000003u)==0x20000000;
    }
    void Consume(uint32_t words){
        if(words>(1u<<20)-words_)throw std::length_error("Native command-stream word budget exceeded");
        words_+=words;
    }
    bool Root(uint32_t at)const{return at>=begin_&&at<=end_;}
    template<class Normalize,class Contains>uint32_t Follow(uint32_t head,uint32_t at,Normalize&&normalize,Contains&&contains){
        if(!Control(head)||(at&3))throw std::invalid_argument("Invalid command-buffer control word");
        if(visited_.size()>=4096||!visited_.insert({at,head,call_?return_:0}).second)
            throw std::invalid_argument("Cyclic/excessive native command-buffer routing");
        Consume(1);
        const bool ret=head==0x20000,call=(head&3)==2;
        uint32_t target=0;
        if(ret){
            if(!call_)throw std::invalid_argument("Command RETURN without CALL");
            target=return_;
        }else{
            if(call&&call_)throw std::invalid_argument("Nested command CALL");
            const uint32_t physical=(head&3)?head&~3u:head&0x1ffffffcu;
            if(physical<physical_low_||physical>physical_bytes_-4)
                throw std::invalid_argument("Command target outside supported physical memory");
            target=normalize(physical);
        }
        CheckRoot(target);
        if(target!=end_&&!contains(target,4))throw std::invalid_argument("Unmapped command-buffer target");
        if(call){return_=at+4;call_=true;}
        else if(ret){return_=0;call_=false;}
        if(target==end_&&call_)throw std::invalid_argument("Command stream ends with active CALL");
        return target;
    }
    void Finish(uint32_t at)const{
        if(at!=end_||call_)throw std::invalid_argument("Command graph did not return to submitted PUT");
    }
};
}
