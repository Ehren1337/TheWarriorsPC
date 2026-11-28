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
#pragma once
#include "xbox_vertex_instructions.h"
#include <algorithm>
#include <bit>
#include <stdexcept>

namespace gpu {
// Default to the validated immutable per-program constant layout. Explicit 0
// retains full-bank uploads for comparisons; malformed selectors stay disabled.
inline bool UsePackedVertexConstants(const char* value) noexcept {
    return !value || !*value || (value[0] == '1' && value[1] == '\0');
}
// Immutable program-local packing. Relative/unknown reads retain all192 vectors.
// Plans contain no values, guest addresses, backend resources or global cache.
class VertexConstantLayout {
    struct Run {uint16_t source,destination,count;};
    VertexConstantReads reads_;
    std::vector<Run> runs_;
    uint16_t vectors_=192;
    uint16_t first_end_prefix_=0;
    bool packed_=false;
    struct Usage{VertexConstantReads reads;uint16_t first_end_prefix=0;};
    static Usage Inspect(const VertexInstructionReader&program){
        struct Observed final:VertexInstructionReader{
            const VertexInstructionReader&source;mutable size_t prefix=0;
            explicit Observed(const VertexInstructionReader&p):source(p){}
            size_t Size()const override{return source.Size();}
            VertexInstruction Read(size_t n)const override{
                const auto i=source.Read(n);if(i.end)prefix=n+1;return i;
            }
        }observed(program);
        Usage usage;if(!VertexConstantUsage(observed,usage.reads))usage.reads.relative=true;
        if(observed.prefix<=UINT16_MAX)usage.first_end_prefix=uint16_t(observed.prefix);
        return usage;
    }
    explicit VertexConstantLayout(Usage usage):VertexConstantLayout(usage.reads){first_end_prefix_=usage.first_end_prefix;}
public:
    VertexConstantLayout(VertexConstantReads reads,bool known=true):reads_(reads){
        if(!known||reads.relative||reads.FixedCount()==192){runs_.push_back({0,0,192});return;}
        packed_=true;vectors_=0;
        for(unsigned r=0;r<192;++r)if(reads.Contains(r)){
            if(!runs_.empty()&&unsigned(runs_.back().source+runs_.back().count)==r)++runs_.back().count;
            else runs_.push_back({uint16_t(r),vectors_,1});
            ++vectors_;
        }
    }
    explicit VertexConstantLayout(const VertexInstructionReader&program):VertexConstantLayout(Inspect(program)){}
    // Zero means no observed END (or an unrepresentable prefix),not a valid
    // empty program. This metadata belongs to the exact immutable reader used
    // to construct this layout. Direct reads-only layouts have no END proof.
    size_t FirstEndPrefixSize()const noexcept{return first_end_prefix_;}
    bool Packed()const noexcept{return packed_;}
    size_t MetadataBytes()const noexcept{return sizeof(*this)+runs_.capacity()*sizeof(Run);}
    unsigned Vectors()const noexcept{return vectors_;}
    unsigned Bytes()const noexcept{return std::max(1u,unsigned(vectors_))*16;}
    unsigned AlignedBytes()const noexcept{return (Bytes()+255)&~255u;}
    const VertexConstantReads& Reads()const noexcept{return reads_;}
    unsigned Map(unsigned r)const{
        if(r>=192)throw std::out_of_range("Native constant register");
        if(!packed_)return r;
        if(!reads_.Contains(r))throw std::logic_error("Unreferenced native constant mapping");
        const unsigned word = r / 64;
        const uint64_t preceding = (uint64_t{1} << (r % 64)) - 1;
        unsigned rank = std::popcount(reads_.fixed[word] & preceding);
        for (unsigned i = 0; i < word; ++i) rank += std::popcount(reads_.fixed[i]);
        return rank;
    }
    void Copy(void*destination,const void*bank)const{
        for(const auto&run:runs_)std::memcpy(static_cast<unsigned char*>(destination)+run.destination*16,
            static_cast<const unsigned char*>(bank)+run.source*16,run.count*16);
    }
};
// Original emitter/arithmetic retained. Layout must describe this exact reader.
// Shader hooks/extensions keep the ordinary full-bank contract at their caller.
std::string PackedVertexProgramHlsl(const VertexInstructionReader&,const VertexConstantLayout&,
                                  uint16_t regs,uint64_t decode=0,bool canonical=false);
}
