#pragma once

// Original layout and packet logic from runtime/xdk/source_fence.h.
// Device initialization from runtime/xdk/source_fence_state.inc.
// Copyright (c) 2026 TGP482
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#include <cstdint>
#include <span>
#include <stdexcept>

namespace xdk {
struct SourceFenceCpuLayout {
    uint32_t report,allocation,aux0,aux1,wait_callback;
    unsigned words,stamp_word;
    bool embedded_rings,before_increment;
    // Where the record keeps the push buffer's segment ring and its bounds.
    uint32_t ring_index=0x34,ring_mask=0x38,ring_table=0x48,push_begin=0x24,push_end=0x28,push_bytes=0x44;
};
// report is the layout's CDevice_FenceReport, UINT32_MAX where the table has none.
inline SourceFenceCpuLayout SourceFenceLayout(uint32_t version,uint32_t size,uint32_t time,uint32_t push,uint32_t threshold,
                                              uint32_t report=UINT32_MAX){
    if(push||threshold!=4)throw std::invalid_argument("Unsupported source fence push layout");
    if(version==5849&&size==0x24a0&&time==0x2c)
        return {0x30,0x2488,0x248c,0x2490,0x19fc,8,3,false,false};
    // 5455 has the 5849 code with a shorter record (MOH Rising Sun's device init and D3D_BlockOnTime).
    if(version==5849&&size==0x2080&&time==0x2c)
        return {0x30,0x2068,0x206c,0x2070,0x15dc,6,1,false,false};
    // 5344 has the 5455 code with the display record 0x10 lower (Burnout 2's device init and D3D_BlockOnTime).
    if(version==5849&&size==0x2070&&time==0x2c)
        return {0x30,0x2058,0x205c,0x2060,0x15dc,6,1,false,false};
    // The 5233 D3D8LTCG record is 0x40 shorter again (Brute Force's device init and D3D_BlockOnTime).
    if(version==5849&&size==0x2040&&time==0x2c)
        return {0x30,0x2028,0x202c,0x2030,0x15ac,6,1,false,false};
    // 4928 keeps the 5849 fields in a longer record that starts like 4134's: the time at 0x30 and the 4134 ring after
    // it, with a wait callback (Dead or Alive Xtreme's device init and D3D_BlockOnTime).
    if(version==5849&&size==0x2c30&&time==0x30)
        return {0x34,0x2c20,0x2c24,0x2c28,0x21ac,6,1,false,false,0x38,0x3c,0x4c,0x24,0x28,0x44};
    if(version==3925&&size==0x2b90&&time==0x1c)
        return {0x3f0,0x2b84,0x2b88,0x2b8c,UINT32_MAX,6,1,true,true};
    // 4361 has the 4134 code and record size with the fence fields eight bytes later (Burnout's device init).
    if(version==4134&&size==0x2ae0&&time==0x30&&(report==UINT32_MAX||report==0x2acc||report==0x2ad4)){
        const uint32_t at=report==UINT32_MAX?0x2acc:report;
        return {0x34,at,at+4,at+8,UINT32_MAX,6,1,false,false,0x38,0x3c,0x4c,0x24,0x28,0x44};
    }
    throw std::invalid_argument("Unsupported source fence CPU layout");
}
inline void RequireSourceFenceLayout5849(uint32_t version,uint32_t size,uint32_t time,uint32_t push,uint32_t threshold){
    if(version!=5849||push!=0||threshold!=4||
       !(((size==0x24a0||size==0x2080||size==0x2070||size==0x2040)&&time==0x2c)||(size==0x2c30&&time==0x30)))
        throw std::invalid_argument("Unsupported source fence CPU layout");
}
// The original SetFence writes this COMPLETE envelope. Partial/unrelated
// method traffic is never enough to publish completion.
inline bool SourceFencePacket5849(std::span<const uint32_t>w,uint32_t at,uint32_t control){
    if(w.size()!=8||w[0]!=0x4a310||w[2]!=0x41d70||w[4]!=0x41d90||w[5]||w[6]!=0x41d90||w[7])return false;
    return w[1]==(((at*8u|(w[3]&31u))<<2)|(control&3u));
}
inline bool SourceFencePacket3925(std::span<const uint32_t>w){
    return w.size()==6&&w[0]==0x41d70&&w[2]==0x41d90&&!w[3]&&w[4]==0x41d90&&!w[5];
}
// Older SetFence calls KickOff before advancing the CPU time. Admit that exact
// current stamp without publishing a future CPU time or acknowledging GPU work.
inline uint32_t SourceFenceAdmissionTime(const SourceFenceCpuLayout&layout,uint32_t stamp,uint32_t current){
    return layout.before_increment&&stamp==current?current+2:current;
}

// Populate the original device fields before the adapter submits the first
// real marker. The caller owns and clears the report and optional ring storage.
template<class WriteDevice, class WriteGuest>
void InitializeSourceFenceCpuState(const SourceFenceCpuLayout& layout,
                                  uint32_t time_field, uint32_t report, uint32_t segments,
                                  uint32_t scratch, uint32_t scratch_size,
                                  WriteDevice set_device, WriteGuest write_guest) {
    set_device(layout.report, report);
    set_device(layout.allocation, report);
    set_device(layout.aux0, report + 0x40);
    set_device(layout.aux1, report + 0x20);
    set_device(time_field, 5);
    write_guest(report, 3);

    if (layout.embedded_rings) {
        set_device(0x20, 0);
        set_device(0x3ec, 3);
        set_device(0x10, scratch);
        set_device(0x14, scratch + scratch_size);
        set_device(0x18, scratch);
    } else {
        set_device(layout.ring_index, 0);
        set_device(layout.ring_mask, 63);
        set_device(layout.ring_table, segments);
        set_device(layout.push_begin, scratch);
        set_device(layout.push_end, scratch + scratch_size);
        set_device(layout.push_bytes, scratch_size);
    }
}

} // namespace xdk
