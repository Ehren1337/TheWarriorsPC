// Sparse float4 capture into caller-owned storage for one admitted primitive.
// No payload owner, allocation, source arithmetic or command interpretation.
#pragma once
#include "vertex_layout.h"
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <vector>
namespace temp_recomp {
class PrimitiveRegisterCapture {
    struct Run {uint8_t from,to,words;};
    std::array<Run,8>runs_{};
    uint16_t planned_=0,stored_=0;
    uint8_t used_=0,words_=0;
    uint32_t count_=0;
public:
    void Reset()noexcept{planned_=stored_=0;used_=words_=0;count_=0;}
    bool Planned()const noexcept{return planned_!=0;}
    bool Active()const noexcept{return stored_!=0;}
    uint16_t StoredMask()const noexcept{return stored_;}
    unsigned RowWords()const noexcept{return Active()?words_:64;}
    void Plan(uint16_t mask){
        if(Planned()||!(mask&1))throw std::invalid_argument("Invalid native capture plan");
        planned_=mask;
    }
    // Activate only AFTER older work was consumed, before the first native store.
    // Older work may add active slots not listed by the owned loop schedules.
    void Prepare(uint16_t carried_mask,std::span<const float>rows){
        if(!Planned())throw std::logic_error("Native capture not planned");
        if(Active()){
            if(carried_mask&~stored_)throw std::logic_error("Native capture mask expanded");
            return;
        }
        if(!rows.empty())throw std::logic_error("Native capture cannot mix row formats");
        auto next=*this;next.stored_=uint16_t(planned_|carried_mask);
        unsigned offset=0;
        for(uint32_t bits=next.stored_;bits;){
            const unsigned first=std::countr_zero(bits),slots=std::countr_one(bits>>first),words=slots*4;
            next.runs_[next.used_++]={uint8_t(first*4),uint8_t(offset),uint8_t(words)};
            offset+=words;bits&=~(((1u<<slots)-1)<<first);
        }
        next.words_=uint8_t(offset);*this=next;
    }
    uint32_t Count(std::span<const float>rows)const{
        if(Active()){
            if(rows.size()!=size_t(count_)*words_)throw std::logic_error("Incomplete native capture rows");
            return count_;
        }
        if(rows.size()%64||rows.size()/64>UINT32_MAX)throw std::logic_error("Incomplete native capture rows");
        return uint32_t(rows.size()/64);
    }
    // External replay may adopt already-captured rows after validating the shape.
    // Live producers use Append; changing vector size externally then fails Count.
    void Adopt(std::span<const float>rows){
        if(!Active()||rows.size()%words_||rows.size()/words_>UINT32_MAX)throw std::invalid_argument("Invalid captured replay rows");
        count_=uint32_t(rows.size()/words_);
    }
    void Append(std::span<const float,64>registers,uint16_t active_mask,std::vector<float>&rows){
        if(!Active()||(active_mask&~stored_)||rows.size()!=size_t(count_)*words_)throw std::logic_error("Native capture row contract rejected");
        const auto source=reinterpret_cast<uintptr_t>(registers.data()),target=reinterpret_cast<uintptr_t>(rows.data());
        const auto capacity=rows.capacity()*sizeof(float);
        if(capacity&&((source>=target&&source-target<capacity)||(target>=source&&target-source<64*sizeof(float))))throw std::invalid_argument("Aliased native capture input");
        const auto before=rows.size();if(count_==UINT32_MAX||words_>rows.max_size()-before)throw std::length_error("Native capture size overflow");
        rows.resize(before+words_);
        for(unsigned i=0;i<used_;++i){auto run=runs_[i];auto*to=rows.data()+before+run.to;auto*from=registers.data()+run.from;
            switch(run.words){
                case 4:std::memcpy(to,from,16);break;
                case 8:std::memcpy(to,from,32);break;
                case 12:std::memcpy(to,from,48);break;
                case 16:std::memcpy(to,from,64);break;
                case 64:std::memcpy(to,from,256);break;
                default:std::memcpy(to,from,size_t(run.words)*sizeof(float));break;
            }
        }
        ++count_;
    }
    gpu::VertexLayoutDescription Layout(uint16_t active_mask)const{
        if(!Active()||!(active_mask&1)||(active_mask&~stored_))throw std::invalid_argument("Native capture layout rejected");
        gpu::VertexLayoutDescription layout;unsigned offset=0;
        for(unsigned slot=0;slot<16;++slot)if(stored_>>slot&1){
            if(active_mask>>slot&1)layout.inputs[slot]={0,offset,gpu::VertexFormat::Float4};
            offset+=16;
        }
        layout.stream_stride[0]=offset;return layout;
    }
};
} // namespace temp_recomp
