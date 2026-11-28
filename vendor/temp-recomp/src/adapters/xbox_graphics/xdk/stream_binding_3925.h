#pragma once
#include <cstdint>
#include <stdexcept>
namespace xdk {
struct StreamBinding3925 {uint32_t buffer,stride;};
// The older original setter publishes stride,+4 opaque cache,buffer. Read only
// the two fields owned by the public stream API;never copy the opaque cache.
template<class IO>
StreamBinding3925 ReadStreamBinding3925(IO&io,uint32_t table,uint32_t index,
    uint32_t record_size,uint32_t stride_offset,uint32_t buffer_offset){
    if(index>=16||record_size!=12||stride_offset!=0||buffer_offset!=8||
       table>UINT32_MAX-16*12)throw std::invalid_argument("Unsupported older native stream layout");
    const auto at=table+index*12;
    io.Require(at,12);
    const auto buffer=io.Read(at+8),stride=io.Read(at);
    if(buffer)io.Require(buffer,12);
    return {buffer,stride};
}
} // namespace xdk
