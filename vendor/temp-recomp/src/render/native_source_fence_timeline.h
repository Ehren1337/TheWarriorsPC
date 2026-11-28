#pragma once

// Moved from the bundled runtime/xdk/source_fence.h without changing its types or behavior.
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

#include "native_device_progress.h"
#include "native_source_publication.h"
#include <array>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace xdk {
struct WaitSourcePublication {void operator()(const SourcePublicationDependency&dependency)const{dependency.Wait();}};
class SourceFenceTimeline {
    struct Entry{uint32_t stamp=0;gpu::GpuWorkMarker marker;SourcePublicationDependency publication;};
    std::array<Entry,64>entries_{};
    unsigned head_=0,count_=0,publications_=0;
    uint32_t passed_=3,submitted_=3;
    uint64_t native_=0;
    const Entry&At(unsigned i)const{return entries_[(head_+i)%entries_.size()];}
    void Pop(){auto&entry=entries_[head_];passed_=entry.stamp;if(entry.publication.progress)--publications_;entry={};head_=(head_+1)%entries_.size();--count_;}
public:
    static bool Pending(uint32_t requested,uint32_t current,uint32_t passed){
        return uint32_t(current-requested)<uint32_t(current-passed);
    }
    uint32_t Passed()const{return passed_;}
    unsigned Outstanding()const{return count_;}
    bool Full()const{return count_==entries_.size();}
    void Reset(uint32_t passed=3){
        if(count_)throw std::logic_error("Reset of unretired source fences");
        head_=0;passed_=submitted_=passed;native_=0;
    }
    template<class Backend>uint32_t Poll(Backend&b){
        if(!count_)return passed_;
        // One completed last marker retires all earlier markers in this queue.
        bool data_ready=true;
        if(publications_)for(unsigned i=0;i<count_;++i)if(!At(i).publication.Ready()){data_ready=false;break;}
        if(data_ready&&!b.GpuWorkPending(At(count_-1).marker)){while(count_)Pop();return passed_;}
        while(count_>1&&At(0).publication.Ready()&&!b.GpuWorkPending(At(0).marker))Pop();
        return passed_;
    }
    template<class Backend,class Service=WaitSourcePublication>gpu::GpuWorkMarker Submit(uint32_t stamp,uint32_t current,Backend&b,SourcePublicationDependency publication={},Service service={}){
        publication.Validate();
        if(!b.SupportsGpuWorkMarkers())throw std::logic_error("Required native GPU fences unavailable");
        const auto distance=uint32_t(current-stamp);
        if(stamp!=uint32_t(submitted_+2)||distance<2||distance>=0x80000000u)
            throw std::invalid_argument("Source fence sequence/current time mismatch:stamp="+std::to_string(stamp)+",current="+std::to_string(current)+",submitted="+std::to_string(submitted_)+",passed="+std::to_string(passed_));
        Poll(b);
        if(count_==entries_.size()){b.WaitGpuWorkMarker(At(0).marker);service(At(0).publication);Poll(b);}
        if(count_==entries_.size())throw std::runtime_error("Native GPU wait did not retire source fence");
        const auto marker=b.InsertGpuWorkMarker();
        if(marker.value<native_)throw std::runtime_error("Native GPU fence domain moved backwards");
        entries_[(head_+count_)%entries_.size()]={stamp,marker,publication};++count_;if(publication.progress)++publications_;
        submitted_=stamp;native_=marker.value;return marker;
    }
    template<class Backend,class Service=WaitSourcePublication>uint32_t Wait(uint32_t requested,uint32_t current,Backend&b,Service service={}){
        Poll(b);
        return WaitAfterPoll(requested,current,b,service);
    }

    // The serialized caller just polled and has issued no new source fence.
    // Still wait for the exact target and revalidate completion and publication.
    template<class Backend,class Service=WaitSourcePublication>
    uint32_t WaitAfterPoll(uint32_t requested,uint32_t current,Backend& b,Service&& service={}) {
        if(!Pending(requested,current,passed_))return passed_;
        const auto distance=uint32_t(requested-passed_);
        for(unsigned i=0;i<count_;++i)if(uint32_t(At(i).stamp-passed_)>=distance){
            b.WaitGpuWorkMarker(At(i).marker);for(unsigned j=0;j<=i;++j)service(At(j).publication);Poll(b);
            if(Pending(requested,current,passed_))throw std::runtime_error("Native GPU wait left source fence pending");
            return passed_;
        }
        throw std::invalid_argument("Pending source time has no submitted native marker");
    }
    template<class Backend,class Service=WaitSourcePublication>void Drain(Backend&b,Service service={}){if(count_){b.WaitGpuWorkMarker(At(count_-1).marker);for(unsigned i=0;i<count_;++i)service(At(i).publication);Poll(b);}}
};
} // namespace xdk
