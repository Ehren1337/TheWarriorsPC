// Bounded native-buffer suballocation. Leases may retire on any CPU thread;
// the renderer must retain each lease through real GPU completion.
#pragma once
#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <vector>
namespace temp_recomp {
class GeometryRanges:public std::enable_shared_from_this<GeometryRanges> {
    static constexpr size_t Granularity=256;
    mutable std::mutex mutex_;std::vector<uint64_t>used_;size_t pages_,hint_=0,live_=0,leases_=0,lease_limit_,failed_at_least_=SIZE_MAX;
    template<class Action>static void Words(size_t first,size_t count,Action&&action){
        while(count){const auto bits=std::min<size_t>(count,64-first%64);const auto mask=(~uint64_t(0)>>(64-bits))<<(first%64);action(first/64,mask);first+=bits;count-=bits;}
    }
    void Release(size_t first,size_t count)noexcept{
        std::lock_guard lock(mutex_);
        if(first>pages_||count>pages_-first||count>live_)std::terminate();
        Words(first,count,[&](size_t word,uint64_t mask){if((used_[word]&mask)!=mask)std::terminate();used_[word]&=~mask;});
        live_-=count;--leases_;hint_=std::min(hint_,first);failed_at_least_=SIZE_MAX;
    }
public:
    class Lease {
        friend class GeometryRanges;std::shared_ptr<GeometryRanges>owner_;size_t first_=0,count_=0;
    public:
        explicit Lease(std::shared_ptr<GeometryRanges>owner):owner_(std::move(owner)){}
        ~Lease(){if(count_)owner_->Release(first_,count_);}
        Lease(const Lease&)=delete;Lease&operator=(const Lease&)=delete;
        size_t Offset()const{return first_*Granularity;}size_t Bytes()const{return count_*Granularity;}
    };
    explicit GeometryRanges(size_t bytes,size_t lease_limit=SIZE_MAX):pages_(bytes/Granularity),lease_limit_(lease_limit){
        if(!bytes||bytes%Granularity||!lease_limit)throw std::invalid_argument("Native geometry range extent");used_.resize((pages_+63)/64);
    }
    std::shared_ptr<const Lease>Reserve(size_t bytes){
        if(!bytes||bytes>pages_*Granularity)return{};const size_t wanted=(bytes+Granularity-1)/Granularity;
        std::lock_guard lock(mutex_);if(wanted>pages_-live_||leases_>=lease_limit_||wanted>=failed_at_least_)return{};
        size_t found=pages_;
        // Skip whole bit runs/words rather than visiting every256-byte page.
        auto scan=[&](size_t begin,size_t end){size_t run=0;
            for(size_t at=begin;at<end;){const auto bits=used_[at/64]>>(at%64);const auto available=std::min<size_t>(64-at%64,end-at);
                if(bits&1){run=0;at+=std::min<size_t>(available,std::countr_one(bits));}
                else{const auto free=std::min<size_t>(available,std::countr_zero(bits));if(free>=wanted-run){found=at-run;return;}run+=free;at+=free;}
            }
        };
        scan(hint_,pages_);if(found==pages_)scan(0,std::min(pages_,hint_+wanted-1));
        // Further allocations cannot create a larger hole. A release clears
        // this exact failed-size bound,including releases on other threads.
        if(found==pages_){failed_at_least_=std::min(failed_at_least_,wanted);return{};}
        // Allocate the inactive lease first. Failure cannot leak a reservation
        // or run its release path while the allocation lock is held.
        auto lease=std::make_shared<Lease>(shared_from_this());
        Words(found,wanted,[&](size_t word,uint64_t mask){if(used_[word]&mask)std::terminate();used_[word]|=mask;});
        lease->first_=found;lease->count_=wanted;live_+=wanted;++leases_;hint_=(found+wanted)%pages_;return lease;
    }
    size_t Used()const{std::lock_guard lock(mutex_);return live_*Granularity;}
    size_t MetadataBytes()const{return sizeof(*this)+used_.capacity()*sizeof(uint64_t);}
};
}
