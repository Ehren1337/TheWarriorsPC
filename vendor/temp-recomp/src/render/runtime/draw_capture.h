// Single serialized render context. Bound metadata, never retain GPU resources.
#pragma once
#include <cstdint>
struct DrawCapture {
    static constexpr uint32_t MaxDraws=8192, MaxBytes=4*1024*1024;
    bool armed=false,active=false,disconnected=false;
    uint64_t frame=0;
    uint32_t seen=0,recorded=0,omitted=0,bytes=0,truncated=0;
    bool arm() {if(armed||active)return false;armed=true;return true;}
    // End current frame first, then start the next complete one.
    bool boundary(bool connected,uint64_t nextFrame) {
        bool finished=active;
        if(active) {disconnected=!connected;active=false;}
        if(armed&&connected) {
            armed=false;active=true;disconnected=false;frame=nextFrame;
            seen=recorded=omitted=bytes=truncated=0;
        }
        return finished;
    }
    bool reserve(bool connected) {
        if(!active)return false;
        ++seen;
        if(!connected||recorded>=MaxDraws||bytes>=MaxBytes) {++omitted;return false;}
        return true;
    }
    uint32_t capacity() const {return MaxBytes-bytes;}
    void commit(uint32_t length,bool clipped) {++recorded;bytes+=length;if(clipped)++truncated;}
};
