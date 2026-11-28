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
// Carried forward from the project's bundled runtime/gpu/target_input_capture.h.
// Developer-only target-transfer values. Reads existing immutable owners only.
#pragma once
#include "consumer_input_capture.h"
#include "target_snapshot.h"
namespace temp_recomp {
inline std::vector<uint8_t> EncodeTargetInput(const std::shared_ptr<const TargetSnapshot>&snapshot,size_t limit=ConsumerInputTrace::MaxBytes){
 if(limit>ConsumerInputTrace::MaxBytes)throw std::length_error("Target input byte cap");
 const size_t overhead=snapshot?34:5;if(limit<overhead||(snapshot&&snapshot->Bytes()>limit-overhead))throw std::length_error("Target input budget");
 archive_detail::Writer out(limit);out(uint32_t(1),bool(snapshot));if(snapshot){out(snapshot->Description());for(unsigned n=0;n<2;++n)out.Blob(snapshot->Plane(n));}return std::move(out.bytes);
}
inline std::shared_ptr<const TargetSnapshot> DecodeTargetInput(std::span<const uint8_t>bytes,size_t limit=ConsumerInputTrace::MaxBytes){
 if(limit>ConsumerInputTrace::MaxBytes||bytes.size()>limit)throw std::length_error("Target input byte cap");
 archive_detail::Reader in(bytes,limit);uint32_t schema;bool present;in(schema,present);if(schema!=1)throw std::invalid_argument("Target input schema");
 std::shared_ptr<const TargetSnapshot>result;if(present){TargetSnapshotDescription d;in(d);const auto sizes=TargetSnapshot::PlaneBytes(d);if(sizes[0]>limit||sizes[1]>limit-sizes[0])throw std::length_error("Target input decoded cap");std::array<std::vector<uint8_t>,2>planes;
  for(unsigned n=0;n<2;++n){const auto size=in.Count();if(size!=sizes[n])throw std::invalid_argument("Target input plane length");const auto source=in.Raw(size);in.Allocate(size);planes[n].assign(source.begin(),source.end());}
  result=std::make_shared<const TargetSnapshot>(d,std::move(planes),limit);
 }if(in.Remaining())throw std::invalid_argument("Trailing target input");return result;
}
// kind1 import input,kind2 export output,kind3 success,kind4 caught failure.
// Caught transfer failures complete the command normally while its future fails.
inline void ObserveTargetInput(ConsumerOperationScope&scope,uint32_t kind,const std::shared_ptr<const TargetSnapshot>&snapshot={})noexcept{
 auto*sink=scope.sink;if(!sink||!scope.sequence||!sink->SessionActive())return;
 try{if(kind<=2){const auto remaining=sink->RemainingPayloadBytes();const auto bytes=EncodeTargetInput(snapshot,remaining);sink->OperationPayload(scope.sequence,12,kind,bytes);}else sink->OperationPayload(scope.sequence,12,kind,{});}
 catch(const std::length_error&){sink->Finish(1);}catch(...){sink->Finish(2);}
}
} // namespace temp_recomp
