#pragma once
#include <cstdint>
#include <stdexcept>
namespace xdk {
// Position only; values live in the existing native constant bank. Complete
// vectors may arrive in separate packets/drains without repeating LOAD.
class InlineConstantCursor {
    uint32_t next_=0;
    bool positioned_=false;
public:
    static constexpr uint32_t Slots=192;
    void Reset(){next_=0;positioned_=false;}
    void Seek(uint32_t first){
        if(first>=Slots)throw std::out_of_range("Inline constant load exceeds bank");
        next_=first;positioned_=true;
    }
    uint32_t Next()const{return next_;}
    bool Positioned()const{return positioned_;}
    // Existing paired/native writers retain their range handling. Unknown or
    // wrapping writes invalidate continuation rather than guessing a cursor.
    void Observe(uint32_t first,uint32_t words){
        if((words&3)||first>=Slots||words/4>Slots-first){Reset();return;}
        next_=first+words/4;positioned_=true;
    }
    uint32_t Plan(uint32_t head,uint32_t words)const{
        const auto method=head&0x1ffcu;
        if(!positioned_||method<0xb80||method>=0xc00||(method&15)||
           head!=((words<<18)|method)||!words||(words&3)||words>(0xc00-method)/4||
           next_>Slots||words/4>Slots-next_)
            throw std::invalid_argument("Unsupported split inline constant packet/range");
        return next_;
    }
    void Commit(uint32_t words){next_+=words/4;}
};
} // namespace xdk
