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
#pragma once
// Host-side destination-write admission. Xbox exports/arguments/results remain
// unchanged. Native memory owns service registration. Bind/unbind only after
// quiescing callers;the service and its backing must outlive every issued lease.
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <exception>
#include <new>
#include <stdexcept>
#include <type_traits>
#include <utility>
namespace temp_recomp {
class HostWriteLease final {
    alignas(std::max_align_t) std::byte storage_[8*sizeof(void*)];
    void(*release_)(void*)noexcept=nullptr;
    void(*move_)(void*,void*)noexcept=nullptr;
    void Reset()noexcept{if(release_)release_(storage_);release_=nullptr;move_=nullptr;}
    void Take(HostWriteLease&other)noexcept{
        if(!other.move_)return;other.move_(storage_,other.storage_);
        release_=other.release_;move_=other.move_;other.release_=nullptr;other.move_=nullptr;
    }
public:
    HostWriteLease()noexcept=default;
    ~HostWriteLease(){Reset();}
    HostWriteLease(const HostWriteLease&)=delete;
    HostWriteLease&operator=(const HostWriteLease&)=delete;
    HostWriteLease(HostWriteLease&&other)noexcept{Take(other);}
    HostWriteLease&operator=(HostWriteLease&&other)noexcept{if(this!=&other){Reset();Take(other);}return*this;}
    template<class Guard>static HostWriteLease Own(Guard&&guard)noexcept{
        using T=std::remove_cvref_t<Guard>;
        static_assert(sizeof(T)<=sizeof(storage_)&&alignof(T)<=alignof(std::max_align_t));
        static_assert(std::is_nothrow_constructible_v<T,Guard&&>&&std::is_nothrow_move_constructible_v<T>&&std::is_nothrow_destructible_v<T>);
        HostWriteLease result;new(result.storage_)T(std::forward<Guard>(guard));
        result.release_=[](void*p)noexcept{std::launder(reinterpret_cast<T*>(p))->~T();};
        result.move_=[](void*to,void*from)noexcept{auto*old=std::launder(reinterpret_cast<T*>(from));new(to)T(std::move(*old));old->~T();};
        return result;
    }
};
struct ByteObservation {
    const uint64_t source_identity;
    const void* const expected_data;
    const size_t expected_bytes;
    ByteObservation(uint64_t identity,const void* expected,size_t bytes):
        source_identity(identity),expected_data(expected),expected_bytes(bytes){}
    virtual ~ByteObservation()=default;
    virtual bool Unchanged(const void*data,size_t bytes)const noexcept=0;
};
// A detached source version owns only write-tracking metadata, never the
// immutable comparison buffer. It can certify a native GPU image after that
// CPU buffer dies. Every use still checks the active service identity.
class SourceVersionProof {
protected:
    virtual bool CheckUnchanged(const void*,size_t)const noexcept=0;
public:
    const uint64_t source_identity;
    const size_t source_bytes;
    SourceVersionProof(uint64_t identity,size_t bytes):source_identity(identity),source_bytes(bytes){}
    virtual ~SourceVersionProof()=default;
    bool Unchanged(const void*data,size_t bytes)const noexcept;
    virtual size_t MetadataBytes()const noexcept=0;
};
struct ByteObservationStats {
    uint64_t comparisons=0,compared_bytes=0,predicted=0,predicted_bytes=0,deferred=0,untracked=0,misses=0,faults=0,metadata_bytes=0;
    uint64_t skipped=0,skipped_bytes=0,full_checks=0,full_check_bytes=0;
};
class HostWriteService {
    static inline std::atomic<uint64_t>serial_{0};
    const uint64_t identity_=NextIdentity();
    static uint64_t NextIdentity(){auto n=serial_.load(std::memory_order_relaxed);for(;;){
        if(n==UINT64_MAX)throw std::overflow_error("Host memory observer identity exhausted");
        if(serial_.compare_exchange_weak(n,n+1,std::memory_order_relaxed))return n+1;}}
public:
    HostWriteService()=default;
    HostWriteService(const HostWriteService&)=delete;
    HostWriteService&operator=(const HostWriteService&)=delete;
    uint64_t Identity()const noexcept{return identity_;}
    virtual ~HostWriteService()=default;
    virtual HostWriteLease Begin(void*destination,size_t bytes)=0;
    virtual bool Compare(const void*expected,const void*current,size_t bytes,std::shared_ptr<const ByteObservation>&observation){
        observation.reset();return !std::memcmp(expected,current,bytes);
    }
    virtual std::shared_ptr<const SourceVersionProof> DetachComparison(const std::shared_ptr<const ByteObservation>&,const void*,size_t){return{};}
    // A trusted producer executes its complete bounded read in this callback.
    // A returned version certifies that no tracked source write overlapped it;
    // it does not certify arbitrary memory outside this exact source extent.
    // Ordinary/untracked services execute the action once and issue no proof.
    virtual std::shared_ptr<const SourceVersionProof> CaptureSourceVersion(const void*,size_t,void(*capture)(void*),void*context){capture(context);return{};}

    virtual ByteObservationStats Stats()const noexcept{return{};}
};
namespace host_write_detail {inline std::atomic<HostWriteService*>service{nullptr};}
class HostWriteBinding final {
    HostWriteService*service_;
public:
    explicit HostWriteBinding(HostWriteService&service):service_(&service){
        HostWriteService*expected=nullptr;
        if(!host_write_detail::service.compare_exchange_strong(expected,service_,std::memory_order_acq_rel))
            throw std::logic_error("A host memory-write service is already bound");
    }
    ~HostWriteBinding(){auto*expected=service_;if(!host_write_detail::service.compare_exchange_strong(expected,nullptr,std::memory_order_acq_rel))std::terminate();}
    HostWriteBinding(const HostWriteBinding&)=delete;
    HostWriteBinding&operator=(const HostWriteBinding&)=delete;
};
inline HostWriteLease AdmitHostWrite(void*destination,size_t bytes){
    if(!bytes)return{};
    auto*service=host_write_detail::service.load(std::memory_order_acquire);
    return service?service->Begin(destination,bytes):HostWriteLease{};
}
} // namespace temp_recomp

namespace temp_recomp {
// Expected storage is immutable and alive for the entire proof lifetime. The
// owning nonmovable InlineTextureRecord enforces that contract in production.
// Ordinary/untracked calls compare all bytes. The opt-in runtime may reuse only
// an unchanged proof bound to this exact expected storage and source extent.
inline bool CompareHostBytes(const void*expected,const void*current,size_t bytes,std::shared_ptr<const ByteObservation>&observation){
    auto*service=host_write_detail::service.load(std::memory_order_acquire);
    if(service)return service->Compare(expected,current,bytes,observation);
    observation.reset();return !std::memcmp(expected,current,bytes);
}
inline bool SourceVersionProof::Unchanged(const void*data,size_t bytes)const noexcept{
    auto*service=host_write_detail::service.load(std::memory_order_acquire);
    return service&&service->Identity()==source_identity&&bytes==source_bytes&&CheckUnchanged(data,bytes);
}
inline std::shared_ptr<const SourceVersionProof> DetachHostComparison(const std::shared_ptr<const ByteObservation>&observation,const void*current,size_t bytes){
    auto*service=host_write_detail::service.load(std::memory_order_acquire);
    if(!service||!observation||observation->source_identity!=service->Identity()||observation->expected_bytes!=bytes)return{};
    return service->DetachComparison(observation,current,bytes);
}
template<class Capture>inline std::shared_ptr<const SourceVersionProof> CaptureHostSourceVersion(const void*source,size_t bytes,Capture&&capture){
    auto action=[&]{std::forward<Capture>(capture)();};
    using Action=decltype(action);
    auto*service=host_write_detail::service.load(std::memory_order_acquire);
    if(!service){action();return{};}
    auto invoke=[](void*context){(*static_cast<Action*>(context))();};
    return service->CaptureSourceVersion(source,bytes,invoke,std::addressof(action));
}
inline ByteObservationStats HostByteObservationStats()noexcept{
    auto*service=host_write_detail::service.load(std::memory_order_acquire);return service?service->Stats():ByteObservationStats{};
}
}
