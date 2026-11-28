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
// Carried forward from the project's bundled runtime/gpu/input_snapshot.cpp.inc.
// Inside gpu namespace,after D3D12Backend and ConsumedTextureResource.
// Developer capture only. Copies are ordered before the original consuming draw;
// CPU mapping is deferred until its Present submission fence has completed.
void D3D12Backend::SnapshotInputResource(ID3D12Resource*source,D3D12_RESOURCE_STATES state,uint32_t role,bool force)noexcept{
 if(!source||!temp_recomp::ObservingConsumerInput())return;auto&scope=*temp_recomp::consumer_input_scope;
 try{
  const auto id=ConsumedTextureResource(source);if(!id||!scope.sink->Active())return;const auto d=source->GetDesc();
  if(d.Dimension<D3D12_RESOURCE_DIMENSION_TEXTURE1D||d.SampleDesc.Count!=1||!d.MipLevels)throw std::runtime_error("Unsupported snapshot resource");
  D3D12_FEATURE_DATA_FORMAT_INFO format{d.Format};if(FAILED(dev_->CheckFeatureSupport(D3D12_FEATURE_FORMAT_INFO,&format,sizeof(format)))||!format.PlaneCount)throw std::runtime_error("Snapshot plane query failed");
  const uint32_t arrays=d.Dimension==D3D12_RESOURCE_DIMENSION_TEXTURE3D?1u:d.DepthOrArraySize;
  const uint64_t count=uint64_t(arrays)*d.MipLevels*format.PlaneCount;if(count>8192)throw std::runtime_error("Snapshot subresource cap");
  for(uint32_t sub=0;sub<count&&scope.sink->Active();++sub){
   const uint32_t mip=sub%d.MipLevels,array=sub/d.MipLevels%arrays,plane=sub/(arrays*d.MipLevels);
   if(scope.sink->PlannedPoint(id,sub,scope.ticket,role))continue;
   if(!force&&(scope.sink->PlannedSubresource(id,sub)||(plane==0&&scope.sink->CapturedLevel(id,array,mip))))continue;
   D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};UINT rows=0;UINT64 row_bytes=0,bytes=0;dev_->GetCopyableFootprints(&d,sub,1,0,&fp,&rows,&row_bytes,&bytes);
   if(!bytes||bytes>temp_recomp::ConsumerInputTrace::MaxBytes||input_readbacks_.size()>=8192){scope.sink->Finish(1);return;}
   const auto buffer=BufferDesc(bytes);const auto allocation=dev_->GetResourceAllocationInfo(0,1,&buffer);
   if(allocation.SizeInBytes>temp_recomp::ConsumerInputTrace::MaxBytes||input_readback_bytes_>temp_recomp::ConsumerInputTrace::MaxBytes-allocation.SizeInBytes){scope.sink->Finish(1);return;}
   if(!rows||!fp.Footprint.Depth||!row_bytes||row_bytes>UINT32_MAX||fp.Offset||!temp_recomp::ImageRegionFits(size_t(bytes),fp.Footprint.RowPitch,size_t(row_bytes),rows,fp.Footprint.Depth))throw std::runtime_error("Unsupported snapshot footprint");
   InputReadback job;job.source=source;job.sink=scope.sink;job.bytes=bytes;D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_READBACK};
   if(FAILED(dev_->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&buffer,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&job.buffer))))throw std::runtime_error("Snapshot readback allocation failed");
   job.request=scope.sink->PlanSnapshot(scope.ticket,id,sub,role,{fp.Footprint.RowPitch,rows,fp.Footprint.Depth,uint32_t(row_bytes),uint32_t(fp.Footprint.Format),fp.Footprint.Width,fp.Footprint.Height,fp.Footprint.Depth});if(!job.request)return;
   // Reserve ownership before issuing GPU work. No allocation may throw between
   // CopyTextureRegion and retaining its readback/source resource owners.
   input_readbacks_.push_back(std::move(job));input_readback_bytes_+=allocation.SizeInBytes;input_readback_peak_=std::max(input_readback_peak_,input_readback_bytes_);auto&pending=input_readbacks_.back();
   auto current=state;Transition(source,current,D3D12_RESOURCE_STATE_COPY_SOURCE);
   D3D12_TEXTURE_COPY_LOCATION to{pending.buffer.Get(),D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};to.PlacedFootprint=fp;D3D12_TEXTURE_COPY_LOCATION from{source,D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};from.SubresourceIndex=sub;cl_->CopyTextureRegion(&to,0,0,0,&from,nullptr);Transition(source,current,state);
  }
 }catch(...){scope.sink->Finish(2);}
}
void D3D12Backend::SnapshotInputDestination(Target&target)noexcept{
 if(!temp_recomp::ObservingConsumerInput())return;auto&scope=*temp_recomp::consumer_input_scope;const auto id=ConsumedTextureResource(target.res.Get());
 scope.sink->Note(scope.ticket,11,{id,uint32_t(target.depth),target.data,0},{});if(scope.sink->FirstDestination(id))SnapshotInputResource(target.res.Get(),target.state,target.depth?3u:2u,true);
}
void D3D12Backend::DrainInputSnapshots(uint64_t fence)noexcept{
 if(input_readbacks_.empty())return;
 // If completion fails,retain owners;the normal backend shutdown/retry must
 // retire GPU work before any outstanding readback storage can be released.
 try{WaitFence(fence,GpuWaitReason::Capture);}catch(...){for(auto&job:input_readbacks_)job.sink->Finish(2);return;}
 ++input_snapshot_waits_;
 try{for(auto&job:input_readbacks_){
   if(!job.sink->Active())continue;uint8_t*mapped=nullptr;D3D12_RANGE read{0,size_t(job.bytes)};
   if(FAILED(job.buffer->Map(0,&read,reinterpret_cast<void**>(&mapped))))throw std::runtime_error("Snapshot readback mapping failed");
   ++input_snapshot_maps_;job.sink->SnapshotRows(job.request,{mapped,size_t(job.bytes)});D3D12_RANGE written{0,0};job.buffer->Unmap(0,&written);
  }}catch(...){for(auto&job:input_readbacks_)job.sink->Finish(2);}
 input_readbacks_.clear();input_readback_bytes_=0;
}
