#pragma once
#include <cstdint>

namespace temp_recomp {
// Backend-independent local floating stack. State supplies Top/SetTop,Read/
// Write and Status;no XboxXBERecomp types,headers,decoder or runtime are needed.
// Arithmetic and precision policy stay with the caller. All eight values,
// including popped slots,are published at explicit calls and ordinary exits.
template<class State>class LocalX87Stack {
    State state_;
    double values_[8];
    uint32_t origin_,top_;
    bool valid_,moved_;
public:
    explicit LocalX87Stack(State state)noexcept:state_(state){Reload();}
    LocalX87Stack(const LocalX87Stack&)=delete;
    LocalX87Stack&operator=(const LocalX87Stack&)=delete;
    ~LocalX87Stack(){if(valid_)Flush();}
    void Reload()noexcept{
        origin_=state_.Top();top_=0;moved_=false;
        for(unsigned i=0;i<8;++i)values_[i]=state_.Read((origin_+i)&7);
        valid_=true;
    }
    void Flush()noexcept{
        for(unsigned i=0;i<8;++i)state_.Write((origin_+i)&7,values_[i]);
        state_.SetTop(moved_?((origin_+top_)&7):origin_);
    }
    void BeforeCall()noexcept{
        Flush();
        // A throwing/resuming callee owns the published state. Never overwrite
        // it while unwinding;reload only after an ordinary successful return.
        valid_=false;
    }
    double&St(unsigned i)noexcept{return values_[(top_+i)&7];}
    void Push(double value)noexcept{top_=(top_-1)&7;values_[top_]=value;moved_=true;}
    void Pop()noexcept{top_=(top_+1)&7;moved_=true;}
    uint16_t Status()const noexcept{return uint16_t((state_.Status()&~0x3800)|(((origin_+top_)&7)<<11));}
};
}
