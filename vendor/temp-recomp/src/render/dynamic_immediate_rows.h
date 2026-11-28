// Compact native float4 rows with late attribute-mask expansion.
// Uses the caller's existing vector; no guest/GPU state or extra image storage.
#pragma once
#include <array>
#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <vector>
namespace temp_recomp {
class DynamicImmediateRows {
    std::array<float,64> initial_{};
    uint16_t mask_=0;
    uint32_t count_=0;
    struct Run{uint8_t from,words;};
    std::array<Run,16> runs_{};
    uint8_t words_=0,used_=0;
    static void Disjoint(std::span<const float>input,const std::vector<float>&rows){
        if(!rows.capacity()||input.empty())return;
        const auto source=reinterpret_cast<uintptr_t>(input.data()),target=reinterpret_cast<uintptr_t>(rows.data());
        const auto bytes=rows.capacity()*sizeof(float);
        if((source>=target&&source-target<bytes)||(target>=source&&target-source<input.size_bytes()))
            throw std::invalid_argument("Native row input aliases destination storage");
    }
    void Shape(const std::vector<float>&rows)const{
        if(rows.size()!=size_t(count_)*Words())throw std::logic_error("Native row shape changed externally");
    }
    void Expand(uint16_t next,std::vector<float>&rows){
        Shape(rows);
        if(mask_&~next)throw std::invalid_argument("Native row mask cannot shrink");
        if(next==mask_)return;
        const unsigned old_words=Words(),new_words=std::popcount(next)*4;
        if(new_words&&count_>rows.max_size()/new_words)throw std::length_error("Native row expansion overflow");
        rows.resize(size_t(count_)*new_words);
        for(size_t r=count_;r--;){
            unsigned old_column=old_words,new_column=new_words;
            for(unsigned slot=16;slot--;){
                if(!(next&(1u<<slot)))continue;
                new_column-=4;
                auto*to=rows.data()+r*new_words+new_column;
                if(mask_&(1u<<slot)){old_column-=4;std::memmove(to,rows.data()+r*old_words+old_column,16);}
                else std::memcpy(to,initial_.data()+slot*4,16);
            }
        }
        mask_=next;words_=uint8_t(new_words);used_=0;
        for(uint32_t bits=mask_;bits;){const unsigned first=std::countr_zero(bits),run=std::countr_one(bits>>first);
            runs_[used_++]={uint8_t(first*4),uint8_t(run*4)};bits&=~(((1u<<run)-1)<<first);}

    }
public:
    unsigned Words()const noexcept{return words_;}
    uint16_t Mask()const noexcept{return mask_;}
    uint32_t Count()const noexcept{return count_;}
    void Begin(std::span<const float,64>attributes,std::vector<float>&rows){
        std::memcpy(initial_.data(),attributes.data(),sizeof(initial_));mask_=0;count_=0;words_=used_=0;rows.clear();
    }
    // Adopt an already validated full-row snapshot for independent CPU replay.
    void Adopt(std::span<const float,64>attributes,uint16_t mask,std::span<const float>full,std::vector<float>&rows){
        if(full.size()%64||full.size()/64>UINT32_MAX)throw std::invalid_argument("Invalid native row seed");
        Disjoint(full,rows);Disjoint(attributes,rows);Begin(attributes,rows);
        for(size_t r=0;r<full.size()/64;++r)Append(std::span<const float,64>(full.data()+r*64,64),mask,rows);
        Finish(mask,rows);
    }
private:
    void AppendDisjoint(std::span<const float,64>attributes,uint16_t mask,std::vector<float>&rows){
        if(!(mask&1))throw std::invalid_argument("Native vertex requires position slot");
        if(count_==UINT32_MAX)throw std::length_error("Native vertex count overflow");
        Expand(mask,rows);const auto before=rows.size();const unsigned words=Words();
        if(words>rows.max_size()-before)throw std::length_error("Native row append overflow");
        rows.resize(before+words);unsigned column=0;
        for(unsigned i=0;i<used_;++i){const auto run=runs_[i];auto*to=rows.data()+before+column;const auto*from=attributes.data()+run.from;
            switch(run.words){
                case 4:std::memcpy(to,from,16);break;case 8:std::memcpy(to,from,32);break;
                case 12:std::memcpy(to,from,48);break;case 16:std::memcpy(to,from,64);break;
                case 64:std::memcpy(to,from,256);break;
                default:std::memcpy(to,from,size_t(run.words)*4);break;
            }
            column+=run.words;
        }
        ++count_;
    }
public:
    void Append(std::span<const float,64>attributes,uint16_t mask,std::vector<float>&rows){
        Disjoint(attributes,rows);AppendDisjoint(attributes,mask,rows);
    }
    // Complete array objects cannot alias the default-allocator vector's owned
    // float allocation. Native register files avoid a redundant span alias test.
    void Append(const std::array<float,64>&attributes,uint16_t mask,std::vector<float>&rows){AppendDisjoint(attributes,mask,rows);}
    void Append(const float(&attributes)[64],uint16_t mask,std::vector<float>&rows){AppendDisjoint(attributes,mask,rows);}
    // Include slots first written after the final position emission as well.
    void Finish(uint16_t mask,std::vector<float>&rows){Expand(mask,rows);}
};
} // namespace temp_recomp
