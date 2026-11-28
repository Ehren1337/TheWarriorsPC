// Bounded description of a complete native vertex row. No payload is read or retained.
#pragma once
#include <array>
#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
namespace temp_recomp {
struct NativeVertexRowField {uint64_t source=0;uint32_t stride=0,extent=0,bytes=0;};
struct NativeVertexRow {uint64_t source=0;uint32_t stride=0,extent=0;std::array<uint16_t,16>offsets{};};
// Caller supplies original validated spans,with each field at that span's base.
// A complete row is usable only through its unchanged original base span.
inline std::optional<NativeVertexRow> DescribeNativeVertexRow(std::span<const NativeVertexRowField>fields){
 if(fields.size()<2||fields.size()>16)return {};
 NativeVertexRow row;row.source=fields.front().source;row.stride=fields.front().stride;row.extent=fields.front().extent;
 if(!row.stride||(row.stride&3)||row.stride>UINT16_MAX||row.extent<row.stride||row.extent%row.stride)return {};
 // When the declaration already lists a contiguous row, validate and
 // describe it in one pass. Other orders and exact aliases use the same
 // general validation below.
 unsigned next=0;
 for(unsigned n=0;n<fields.size();++n){
  const auto&field=fields[n];
  if(field.stride!=row.stride||field.extent!=row.extent||field.bytes<4||field.bytes>row.stride-next||
     field.source>UINT64_MAX-field.extent||field.source!=row.source+next||(next&3))break;
  row.offsets[n]=uint16_t(next);next+=field.bytes;
  if(n+1==fields.size()&&next==row.stride)return row;
 }
 for(const auto&field:fields){
  if(field.stride!=row.stride||field.extent!=row.extent||!field.bytes||field.bytes>row.stride||field.source>UINT64_MAX-field.extent)return {};
  row.source=std::min(row.source,field.source);
 }
 std::array<unsigned,16>order{};uint64_t sum=0;
 for(unsigned n=0;n<fields.size();++n){
  const auto&field=fields[n];const auto at=field.source-row.source;
  if(at>=row.stride||field.bytes>row.stride-at||at%std::min(field.bytes,4u))return {};
  row.offsets[n]=uint16_t(at);order[n]=n;sum+=field.bytes;
 }
 if(sum<row.stride)return {};
 std::sort(order.begin(),order.begin()+fields.size(),[&](unsigned a,unsigned b){return row.offsets[a]<row.offsets[b];});
 // Registers can read the same field through separate source streams. Count
 // an identical interval once and preserve the original offset for each use.
 unsigned end=0,previous=0;
 for(unsigned n=0;n<fields.size();++n){
  const auto index=order[n];
  const unsigned offset=row.offsets[index],next=offset+fields[index].bytes;
  if(offset!=end){if(offset!=previous||next!=end)return {};continue;}
  previous=offset;end=next;
 }
 if(end!=row.stride)return {};return row;
}
}
