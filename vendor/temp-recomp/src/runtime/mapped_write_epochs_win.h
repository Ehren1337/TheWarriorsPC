#pragma once
// Windows-only physical-memory observation. Runtime opt-in;full byte checks remain.
// Caller must supply EVERY alias of the same backing, retain the mapped views,
// admit every host/kernel-mediated write for its full completion lifetime, and
// quiesce writers/captures/leases before teardown. Change view permissions only
// through this observer while it owns the mappings.
// An unchanged ticket proves no observed page write since the guarded callback;
// it is not a mapping token, frame counter, sampled hash or ownership lease.
#ifdef _WIN32
#include <windows.h>
#include <algorithm>
#include <array>
#include <bit>
#include <exception>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>
namespace temp_recomp {
class MappedWriteEpochs final {
    static_assert(std::atomic<uint64_t>::is_always_lock_free);
    static_assert(std::atomic<bool>::is_always_lock_free);
    static_assert(std::atomic<MappedWriteEpochs*>::is_always_lock_free);
    static constexpr uint64_t kArmed = 1;
    static constexpr uint8_t kFrontEdge = 1, kBackEdge = 2;
    static constexpr uint64_t kEpochStep = 2;
    static constexpr uint64_t kLastEpoch = UINT64_MAX & ~kArmed;
    // Retry protection soon enough to prove reuse after a hot page settles.
    // Frequently modified pages still take the full capture between retries.
    static constexpr uint8_t kMaxBackoffShift = 7;

    struct Page {
        // A writer clears the armed bit and advances the epoch together
        // before making either alias writable.
        std::atomic<uint64_t> stamp{kEpochStep};
        uint32_t external_writers = 0; // Guarded by gate. Armed pages have no admitted writers.
        uint8_t cooldown = 0;
        uint8_t readonly_views = 0;
        uint8_t backoff_shift = 3;
        std::atomic<bool> gate{false};
    };
    static_assert(sizeof(Page) == 16);

    struct PageRange {
        size_t first, end;
    };

    static void DeferObservation(Page& page) noexcept {
        page.cooldown = uint8_t(1u << page.backoff_shift);
        if (page.backoff_shift < kMaxBackoffShift) ++page.backoff_shift;
    }

    struct Lock {
        Page& page;
        explicit Lock(Page&p):page(p){while(page.gate.exchange(true, std::memory_order_acquire))YieldProcessor();}
        ~Lock(){page.gate.store(false, std::memory_order_release);}
    };
    static inline std::atomic<MappedWriteEpochs*> active_{nullptr};
    static inline std::atomic<uint64_t> serial_{0};
    std::array<uintptr_t,2> aliases_{};
    // Internal view boundaries, in pages relative to each alias. These stay
    // fixed for the observer's lifetime, even as page protections change.
    std::array<std::vector<size_t>, 2> view_boundaries_;
    size_t bytes_=0,page_size_=0,count_=0;
    unsigned page_shift_=0;
    uint64_t identity_=0;
    std::unique_ptr<Page[]> pages_;
    std::mutex capture_gate_;
    std::atomic<size_t> readonly_view_pages_{0};
    static inline thread_local const MappedWriteEpochs*active_observation_=nullptr;
    static inline thread_local bool publishing_=false;
    std::atomic<bool> failed_{false};
    std::atomic<uint64_t> faults_{0};
    void* handler_=nullptr;
    static uint64_t Identity(){
        auto n=serial_.load(std::memory_order_relaxed);
        for(;;){if(n==UINT64_MAX)throw std::overflow_error("Mapped write observer identity exhausted");
            if(serial_.compare_exchange_weak(n,n+1,std::memory_order_relaxed))return n+1;}
    }
    bool Offset(uintptr_t address,size_t length,size_t&offset)const noexcept{
        if(!length||length>bytes_)return false;
        for(auto alias:aliases_)if(address>=alias&&address-alias<=bytes_-length){offset=address-alias;return true;}
        return false;
    }
    PageRange WritablePages(size_t offset, size_t bytes) const noexcept {
        return {offset >> page_shift_, ((offset + bytes - 1) >> page_shift_) + 1};
    }
    size_t View(uintptr_t address) const noexcept {
        return size_t(address >= aliases_[1] && address - aliases_[1] < bytes_);
    }
    static bool GuestReadOnly(const Page& page, size_t view) noexcept {
        return (page.readonly_views & (1u << view)) != 0;
    }
    template<class Visit>
    bool ByViewSegment(size_t view, size_t first, size_t end, Visit&& visit) noexcept {
        const auto& boundaries = view_boundaries_[view];
        if (end - first > 1 && !boundaries.empty()) {
            for (auto it = std::upper_bound(boundaries.begin(), boundaries.end(), first);
                 it != boundaries.end() && *it < end; ++it) {
                if (!visit(first, *it)) return false;
                first = *it;
            }
        }
        return visit(first, end);
    }
    template<class Policy, class Visit>
    bool ByPolicyRun(size_t view, size_t first, size_t end, Policy&& policy, Visit&& visit) noexcept {
        return ByViewSegment(view, first, end, [&](size_t begin, size_t limit) {
            while (begin < limit) {
                const auto flags = policy(begin);
                size_t stop = begin + 1;
                while (stop < limit && policy(stop) == flags) ++stop;
                if (!visit(begin, stop, flags)) return false;
                begin = stop;
            }
            return true;
        });
    }
    bool ChangeView(size_t view, size_t first, size_t end, DWORD protection) noexcept {
        DWORD previous = 0;
        return VirtualProtect(reinterpret_cast<void*>(aliases_[view] + first * page_size_),
                              (end - first) * page_size_, protection, &previous) != FALSE;
    }
    bool Protect(size_t first, size_t pages, DWORD protection) noexcept {
        bool ok = true;
        const auto end = first + pages;
        const bool restore_guest = protection == PAGE_READWRITE && HasGuestProtection();
        for (size_t view = 0; view < aliases_.size(); ++view) {
            const auto apply = [&](size_t lo, size_t hi, DWORD flags) {
                if (!ChangeView(view, lo, hi, flags)) ok = false;
                return true;
            };
            if (restore_guest) {
                ByPolicyRun(view, first, end, [&](size_t index) {
                    return GuestReadOnly(pages_[index], view) ? DWORD(PAGE_READONLY) : DWORD(PAGE_READWRITE);
                }, apply);
            } else {
                ByViewSegment(view, first, end, [&](size_t lo, size_t hi) { return apply(lo, hi, protection); });
            }
        }
        if (!ok) failed_.store(true, std::memory_order_release);
        return ok;
    }
    bool WriteFault(uintptr_t address)noexcept{
        size_t offset=0;if(!Offset(address,1,offset)||failed_.load(std::memory_order_acquire))return false;
        const auto index=offset/page_size_;auto&page=pages_[index];Lock lock(page);
        if (GuestReadOnly(page, View(address))) return false;
        // Concurrent writers can deliver a second already-pending fault after
        // the first handler made both aliases writable. The old ticket is dirty.
        const auto stamp = page.stamp.load(std::memory_order_relaxed);
        if (!(stamp & kArmed)) return true;
        if (stamp == UINT64_MAX) { failed_.store(true, std::memory_order_release); return false; }
        DeferObservation(page);
        page.stamp.store((stamp & ~kArmed) + kEpochStep, std::memory_order_release);
        if(!Protect(index,1,PAGE_READWRITE))return false;
        faults_.fetch_add(1,std::memory_order_relaxed);return true;
    }
    void ReleaseExternalWrite(size_t first,size_t count)noexcept{
        std::lock_guard serialized(capture_gate_);
        for(size_t i=first;i<first+count;++i){auto&page=pages_[i];Lock lock(page);
            if (!page.external_writers) std::terminate();
            const auto stamp = page.stamp.load(std::memory_order_relaxed);
            if (stamp >= kLastEpoch) failed_.store(true, std::memory_order_release);
            else page.stamp.store(stamp + kEpochStep, std::memory_order_release);
            --page.external_writers;
        }
    }
    static LONG CALLBACK Exception(EXCEPTION_POINTERS* pointers)noexcept{
        if(!pointers||!pointers->ExceptionRecord)return EXCEPTION_CONTINUE_SEARCH;
        const auto&record=*pointers->ExceptionRecord;
        if(record.ExceptionCode!=EXCEPTION_ACCESS_VIOLATION||record.NumberParameters<2||record.ExceptionInformation[0]!=1)
            return EXCEPTION_CONTINUE_SEARCH;
        auto*owner=active_.load(std::memory_order_acquire);
        return owner&&owner->WriteFault(record.ExceptionInformation[1])?EXCEPTION_CONTINUE_EXECUTION:EXCEPTION_CONTINUE_SEARCH;
    }
public:
    // Kernel-mediated I/O may reject an RO buffer instead of delivering a
    // user-mode write fault. Hold this admission until REAL async completion,
    // not merely until ReadFile/another host API returns IO_PENDING.
    class ExternalWriteLease {
        friend class MappedWriteEpochs;
        MappedWriteEpochs*owner_=nullptr;size_t first_=0,count_=0;
        ExternalWriteLease(MappedWriteEpochs*owner,size_t first,size_t count):owner_(owner),first_(first),count_(count){}
    public:
        ExternalWriteLease()noexcept=default;
        ~ExternalWriteLease(){if(owner_)owner_->ReleaseExternalWrite(first_,count_);}
        ExternalWriteLease(const ExternalWriteLease&)=delete;
        ExternalWriteLease&operator=(const ExternalWriteLease&)=delete;
        ExternalWriteLease(ExternalWriteLease&&other)noexcept:owner_(std::exchange(other.owner_,nullptr)),first_(other.first_),count_(other.count_){}
        explicit operator bool()const noexcept{return owner_!=nullptr;}
    };
    struct Ticket {
        uint64_t observer=0;size_t offset=0,bytes=0,first=0;
        std::vector<uint64_t> versions;
        bool coherent=false,interior=false;
        // Partial tickets store any armed front/back stamps around the
        // mandatory interior stamps, in page order.
        uint8_t guarded_edges=0;
    };
    MappedWriteEpochs(void*first,void*second,size_t bytes):
        aliases_{reinterpret_cast<uintptr_t>(first),reinterpret_cast<uintptr_t>(second)},bytes_(bytes),identity_(Identity()){
        SYSTEM_INFO system{};GetSystemInfo(&system);page_size_=system.dwPageSize;
        if (!std::has_single_bit(page_size_))
            throw std::invalid_argument("Invalid mapped write page size");
        page_shift_ = std::countr_zero(page_size_);
        if(!first||!second||!bytes||bytes>128u*1024*1024||bytes%page_size_||aliases_[0]%page_size_||aliases_[1]%page_size_||
           aliases_[0]>UINTPTR_MAX-bytes||aliases_[1]>UINTPTR_MAX-bytes||
           (aliases_[0]<aliases_[1]+bytes&&aliases_[1]<aliases_[0]+bytes))
            throw std::invalid_argument("Invalid mapped write observer aliases/extent");
        for (size_t view = 0; view < aliases_.size(); ++view) {
            const auto alias = aliases_[view];
            uintptr_t allocation = 0;
            for (size_t offset = 0; offset < bytes;) {
                const auto address = alias + offset;
                MEMORY_BASIC_INFORMATION info{};
                if (VirtualQuery(reinterpret_cast<void*>(address), &info, sizeof(info)) != sizeof(info) ||
                    info.State != MEM_COMMIT || info.Type != MEM_MAPPED || info.Protect != PAGE_READWRITE)
                    throw std::invalid_argument("Mapped write observation requires retained writable section views");
                const auto base = reinterpret_cast<uintptr_t>(info.BaseAddress);
                const auto next_allocation = reinterpret_cast<uintptr_t>(info.AllocationBase);
                if (base > address || info.RegionSize > UINTPTR_MAX - base || base + info.RegionSize <= address ||
                    !next_allocation || next_allocation > base)
                    throw std::invalid_argument("Invalid mapped write region query");
                if (offset && next_allocation != allocation) {
                    if (next_allocation != address || offset % page_size_)
                        throw std::invalid_argument("Invalid mapped write view boundary");
                    view_boundaries_[view].push_back(offset / page_size_);
                }
                allocation = next_allocation;
                offset = std::min(bytes, size_t(base + info.RegionSize - alias));
            }
        }
        count_=bytes/page_size_;pages_=std::make_unique<Page[]>(count_);
        MappedWriteEpochs*expected=nullptr;
        if(!active_.compare_exchange_strong(expected,this,std::memory_order_acq_rel))
            throw std::logic_error("A physical-memory observer is already active");
        handler_=AddVectoredExceptionHandler(1,Exception);
        if(!handler_){active_.store(nullptr,std::memory_order_release);throw std::runtime_error("Cannot register mapped write observer");}
    }
    ~MappedWriteEpochs(){
        // The caller has joined all writers and stopped snapshot admission.
        // Remove only observer arming and retain guest permissions.
        if(!Protect(0,count_,PAGE_READWRITE))std::terminate();
        if(!RemoveVectoredExceptionHandler(handler_))std::terminate();
        active_.store(nullptr,std::memory_order_release);
    }
    MappedWriteEpochs(const MappedWriteEpochs&)=delete;
    MappedWriteEpochs&operator=(const MappedWriteEpochs&)=delete;
    enum class GuestChange { Applied, InvalidRange, Unsupported, Busy, NeedsGuestExclusion, HostRefused };

    bool HasGuestProtection() const noexcept { return readonly_view_pages_.load(std::memory_order_relaxed) != 0; }

    DWORD GuestProtection(const void* data) noexcept {
        const auto address = reinterpret_cast<uintptr_t>(data);
        size_t offset = 0;
        if (!Offset(address, 1, offset)) return 0;
        auto& page = pages_[offset >> page_shift_];
        Lock lock(page);
        return GuestReadOnly(page, View(address)) ? PAGE_READONLY : PAGE_READWRITE;
    }

    // An update spanning several host protection calls needs exclusive guest
    // access, so a failed call can roll back before guest code sees it.
    GuestChange SetGuestProtection(void* data, size_t bytes, DWORD protection, bool guest_excluded = false) {
        const auto address = reinterpret_cast<uintptr_t>(data);
        size_t offset = 0;
        if (!Offset(address, bytes, offset)) return GuestChange::InvalidRange;
        if (protection != PAGE_READONLY && protection != PAGE_READWRITE) return GuestChange::Unsupported;
        if (publishing_) return GuestChange::Busy;
        if (failed_.load(std::memory_order_acquire)) return GuestChange::HostRefused;

        const auto [first, end] = WritablePages(offset, bytes);
        const auto view = View(address);
        const bool readonly = protection == PAGE_READONLY;
        struct LockedPages {
            Page* pages;
            size_t first, end;
            LockedPages(Page* pages, size_t first, size_t end) : pages(pages), first(first), end(end) {
                for (auto i = first; i < end; ++i)
                    while (pages[i].gate.exchange(true, std::memory_order_acquire)) YieldProcessor();
            }
            ~LockedPages() {
                for (auto i = first; i < end; ++i) pages[i].gate.store(false, std::memory_order_release);
            }
        } locked(pages_.get(), first, end);
        for (auto i = first; i < end; ++i) {
            const auto& page = pages_[i];
            if (GuestReadOnly(page, view) != readonly && page.external_writers) return GuestChange::Busy;
        }
        const auto policy = [&](size_t index) {
            const auto& page = pages_[index];
            const bool armed = (page.stamp.load(std::memory_order_relaxed) & kArmed) != 0;
            return std::pair{armed || GuestReadOnly(page, view), armed || readonly};
        };
        const bool target_readonly = policy(first).second;
        bool uniform = true, changes_host = false;
        for (auto i = first; i < end; ++i) {
            const auto [old, target] = policy(i);
            uniform &= target == target_readonly;
            changes_host |= old != target;
        }
        const auto& boundaries = view_boundaries_[view];
        const auto split = std::upper_bound(boundaries.begin(), boundaries.end(), first);
        if (changes_host && uniform && (split == boundaries.end() || *split >= end)) {
            if (!ChangeView(view, first, end, target_readonly ? PAGE_READONLY : PAGE_READWRITE))
                return GuestChange::HostRefused;
        } else if (changes_host) {
            if (!guest_excluded) {
                unsigned calls = 0;
                if (!ByPolicyRun(view, first, end, policy, [&](size_t, size_t, auto flags) {
                    return flags.first == flags.second || ++calls == 1;
                })) return GuestChange::NeedsGuestExclusion;
            }
            auto applied = first;
            if (!ByPolicyRun(view, first, end, policy, [&](size_t lo, size_t hi, auto flags) {
                if (flags.first != flags.second && !ChangeView(view, lo, hi, flags.second ? PAGE_READONLY : PAGE_READWRITE))
                    return false;
                applied = hi;
                return true;
            })) {
                if (applied != first && !ByPolicyRun(view, first, applied, policy, [&](size_t lo, size_t hi, auto flags) {
                    return flags.first == flags.second || ChangeView(view, lo, hi, flags.first ? PAGE_READONLY : PAGE_READWRITE);
                })) std::terminate(); // Ledger and host access can no longer agree.
                return GuestChange::HostRefused;
            }
        }
        // Armed pages stayed read-only through the update. Unarmed pages
        // cannot validate an observation ticket, so no write epoch changes.
        const auto bit = uint8_t(1u << view);
        size_t changed = 0;
        for (auto i = first; i < end; ++i) {
            if (GuestReadOnly(pages_[i], view) == readonly) continue;
            auto& flags = pages_[i].readonly_views;
            if (readonly) flags |= bit;
            else flags &= uint8_t(~bit);
            ++changed;
        }
        if (changed) {
            if (readonly) readonly_view_pages_.fetch_add(changed, std::memory_order_relaxed);
            else readonly_view_pages_.fetch_sub(changed, std::memory_order_relaxed);
        }
        return GuestChange::Applied;
    }

    ExternalWriteLease AdmitExternalWrite(void*data,size_t bytes){
        std::lock_guard serialized(capture_gate_);size_t offset=0;
        if(!Offset(reinterpret_cast<uintptr_t>(data),bytes,offset))throw std::invalid_argument("External write is outside mapped views");
        if(failed_.load(std::memory_order_acquire))throw std::runtime_error("Mapped write observer failed");
        const auto first=offset/page_size_,end=(offset+bytes-1)/page_size_+1;
        for(size_t i=first;i<end;++i)while(pages_[i].gate.exchange(true, std::memory_order_acquire))YieldProcessor();
        const auto unlock=[&]{for(size_t i=first;i<end;++i)pages_[i].gate.store(false, std::memory_order_release);};
        for(size_t i=first;i<end;++i)if(pages_[i].stamp.load(std::memory_order_relaxed)>=kLastEpoch||pages_[i].external_writers==UINT32_MAX){
            unlock();throw std::overflow_error("Mapped external-write epoch exhausted");}
        // These page gates also serialize fault handling and arming. An
        // unarmed page already has its guest permissions;invalidate its epoch
        // and retain the full write lease without another Windows protection call.
        // A mixed span still changes both aliases if ANY page remains armed.
        // Admission removes observer arming only. OS I/O still enforces guest
        // access and a partial write must invalidate the writable pages too.
        bool protection_required = false;
        for (size_t i = first; i < end; ++i) {
            auto& page = pages_[i];
            const auto stamp = page.stamp.load(std::memory_order_relaxed);
            protection_required |= (stamp & kArmed) != 0;
            page.stamp.store((stamp & ~kArmed) + kEpochStep, std::memory_order_release);
            if (!page.external_writers) DeferObservation(page);
        }
        if(protection_required&&!Protect(first,end-first,PAGE_READWRITE)){unlock();throw std::runtime_error("Cannot admit mapped external write");}
        for (size_t i = first; i < end; ++i) ++pages_[i].external_writers;
        unlock();return ExternalWriteLease(this,first,end-first);
    }

    struct WriteRange {
        const void* data;
        size_t bytes;
    };
    static constexpr size_t kMaximumWriteRanges = 4;

    // The mapping and indirect writers are excluded by the caller. Keep
    // the observer and page gates through the synchronous write.
    bool TryPublishWritable(void* data, size_t bytes, void (*publish)(void*) noexcept,
                            void* context) noexcept {
        size_t offset = 0;
        if (!Offset(reinterpret_cast<uintptr_t>(data), bytes, offset)) return false;
        const auto range = WritablePages(offset, bytes);
        const WriteRange write{data, bytes};
        return TryPublishPageRanges(std::span<const PageRange, 1>(&range, 1), std::span(&write, 1), publish, context);
    }

    // Convert both aliases to the same page space before acquiring any gates.
    bool TryPublishWritable(std::span<const WriteRange> writes, void (*publish)(void*) noexcept,
                            void* context) noexcept {
        if (writes.empty() || writes.size() > kMaximumWriteRanges) return false;
        std::array<PageRange, kMaximumWriteRanges> pages;
        for (size_t i = 0; i < writes.size(); ++i) {
            const auto& [data, bytes] = writes[i];
            size_t offset = 0;
            if (!Offset(reinterpret_cast<uintptr_t>(data), bytes, offset)) return false;
            pages[i] = WritablePages(offset, bytes);
        }
        std::sort(pages.begin(), pages.begin() + writes.size(),
                  [](const PageRange& a, const PageRange& b) { return a.first < b.first; });
        size_t merged = 0;
        for (const auto page : std::span(pages.data(), writes.size())) {
            if (merged && page.first <= pages[merged - 1].end) {
                pages[merged - 1].end = std::max(pages[merged - 1].end, page.end);
            } else {
                pages[merged++] = page;
            }
        }
        if (merged == 1)
            return TryPublishPageRanges(std::span<const PageRange, 1>(pages.data(), 1), writes, publish, context);
        return TryPublishPageRanges(std::span<const PageRange>(pages.data(), merged), writes, publish, context);
    }
private:
    template<size_t Extent>
    bool TryPublishPageRanges(std::span<const PageRange, Extent> ranges, std::span<const WriteRange> writes,
                              void (*publish)(void*) noexcept, void* context) noexcept {
        if (active_observation_ || publishing_ || !publish) return false;
        const std::unique_lock serialized(capture_gate_, std::try_to_lock);
        if (!serialized || failed_.load(std::memory_order_acquire)) return false;

        const auto unlock_range = [&](size_t first, size_t end) {
            for (auto index = first; index < end; ++index)
                pages_[index].gate.store(false, std::memory_order_release);
        };
        size_t locked_ranges = 0;
        for (const auto& [first, end] : ranges) {
            auto index = first;
            for (; index < end; ++index)
                if (pages_[index].gate.exchange(true, std::memory_order_acquire)) break;
            if (index != end) {
                unlock_range(first, index);
                for (const auto& range : ranges.first(locked_ranges))
                    unlock_range(range.first, range.end);
                return false;
            }
            ++locked_ranges;
        }
        if (HasGuestProtection()) {
            for (const auto& [data, bytes] : writes) {
                const auto address = reinterpret_cast<uintptr_t>(data);
                const auto view = View(address);
                const auto [first, end] = WritablePages(address - aliases_[view], bytes);
                for (auto i = first; i < end; ++i) {
                    if (GuestReadOnly(pages_[i], view)) {
                        for (const auto& range : ranges) unlock_range(range.first, range.end);
                        return false;
                    }
                }
            }
        }
        for (const auto& [first, end] : ranges) {
            for (auto index = first; index < end; ++index) {
                const auto& page = pages_[index];
                const auto stamp = page.stamp.load(std::memory_order_relaxed);
                if ((stamp & kArmed) || page.external_writers || stamp > kLastEpoch - 2 * kEpochStep) {
                    for (const auto& range : ranges) unlock_range(range.first, range.end);
                    return false;
                }
            }
        }
        for (const auto& [first, end] : ranges) {
            for (auto index = first; index < end; ++index) {
                auto& page = pages_[index];
                DeferObservation(page);
                page.stamp.store(page.stamp.load(std::memory_order_relaxed) + kEpochStep,
                                 std::memory_order_release);
            }
        }
        publishing_ = true;
        publish(context);
        publishing_ = false;
        for (const auto& [first, end] : ranges) {
            for (auto index = first; index < end; ++index) {
                auto& stamp = pages_[index].stamp;
                stamp.store(stamp.load(std::memory_order_relaxed) + kEpochStep, std::memory_order_release);
            }
        }
        for (const auto& range : ranges) unlock_range(range.first, range.end);
        return true;
    }
public:
    // Observe is the strict mechanism probe. Runtime eligibility should use
    // ObserveStable:frequently written pages keep the ordinary capture callback
    // and retry protection after bounded exponential observation-count backoff.
    template<class Capture>Ticket Observe(const void*data,size_t bytes,Capture&&capture){return ObserveImpl(data,bytes,std::forward<Capture>(capture),false);}
    template<class Capture>Ticket ObserveStable(const void*data,size_t bytes,Capture&&capture,bool* deferred=nullptr){
        return ObserveImpl(data,bytes,std::forward<Capture>(capture),true,deferred);
    }
private:
    // The capture gate excludes other observers and host-writer admissions.
    // WriteFault publishes cooldown before clearing the armed bit. After an
    // acquire sees an unarmed page, only this observer can age its cooldown.
    unsigned AgeDeferredPages(size_t first, size_t end) noexcept {
        unsigned defer = 0;
        for (size_t i = first; i < end; ++i) {
            auto& page = pages_[i];
            defer |= page.external_writers ? 1u : 0u;
            if (!(page.stamp.load(std::memory_order_acquire) & kArmed) && page.cooldown) {
                --page.cooldown;
                defer |= 2u;
            }
        }
        return defer;
    }

    template<class Capture>Ticket ObserveImpl(const void*data,size_t bytes,Capture&&capture,bool stable_only,bool* fell_back=nullptr){
        // A callback cannot recursively observe this same tracker. Reject before
        // taking its nonrecursive lock instead of hanging the renderer/loader.
        if(active_observation_==this)throw std::logic_error("Recursive mapped source observation");
        struct Active {const MappedWriteEpochs*&slot;const MappedWriteEpochs*previous;~Active(){slot=previous;}};
        std::lock_guard serialized(capture_gate_);Active restore{active_observation_,active_observation_};active_observation_=this;size_t offset=0;
        if(!Offset(reinterpret_cast<uintptr_t>(data),bytes,offset))throw std::invalid_argument("Observed bytes are outside mapped views");
        if(failed_.load(std::memory_order_acquire))throw std::runtime_error("Mapped write observer failed");
        Ticket ticket;ticket.observer=identity_;ticket.offset=offset;ticket.bytes=bytes;ticket.first=offset/page_size_;
        const auto end=(offset+bytes-1)/page_size_+1;
        if (const auto delay=stable_only?AgeDeferredPages(ticket.first,end):0; delay) {
            if(fell_back)*fell_back=delay==2;
            std::forward<Capture>(capture)();
            return ticket;
        }
        // Lock every affected page across the protection calls. A prior
        // fault handler cannot make an alias writable after a new epoch is armed.
        for(size_t i=ticket.first;i<end;++i)while(pages_[i].gate.exchange(true, std::memory_order_acquire))YieldProcessor();
        const auto unlock=[&]{for(size_t i=ticket.first;i<end;++i)pages_[i].gate.store(false, std::memory_order_release);};
        bool busy=false,arm=false,deferred=false;for(size_t i=ticket.first;i<end;++i){
            auto& page = pages_[i];
            busy |= page.external_writers != 0;
            const bool unarmed = !(page.stamp.load(std::memory_order_relaxed) & kArmed);
            arm |= unarmed;
            if(stable_only&&unarmed&&page.cooldown){--page.cooldown;deferred=true;}
        }
        if(busy||deferred){unlock();if(fell_back)*fell_back=deferred&&!busy;std::forward<Capture>(capture)();return ticket;}
        // Hot/busy buffers return before allocating ticket metadata. Reserve
        // only admitted snapshots;release all page gates on allocation failure.
        try{ticket.versions.reserve(end-ticket.first);}catch(...){unlock();throw;}
        if(arm&&!Protect(ticket.first,end-ticket.first,PAGE_READONLY)){unlock();throw std::runtime_error("Cannot arm mapped write observation");}
        for (size_t i = ticket.first; i < end; ++i) {
            auto& page = pages_[i];
            const auto stamp = page.stamp.load(std::memory_order_relaxed);
            page.stamp.store(stamp | kArmed, std::memory_order_release);
            ticket.versions.push_back(stamp & ~kArmed);
        }
        unlock();std::forward<Capture>(capture)();ticket.coherent=true;
        if(!Unchanged(ticket,data,bytes))ticket.coherent=false;
        return ticket;
    }
public:
    bool Unchanged(const Ticket&ticket,const void*data,size_t bytes)const noexcept{
        if(!ticket.coherent||!MatchesTicket(ticket,data,bytes)||
           ticket.versions.size()!=PageCount(ticket))return false;
        for (size_t n = 0; n < ticket.versions.size(); ++n) {
            if (pages_[ticket.first + n].stamp.load(std::memory_order_acquire) != (ticket.versions[n] | kArmed))
                return false;
        }
        return true;
    }
    // Called during a deferred comparison under this tracker's capture gate.
    // Merely records already armed pages, without changing their protection.
    // The caller must prove an exact match and recheck the stamps after its read.
    Ticket SampleArmedInterior(const void* data, size_t bytes) const {
        Ticket ticket;
        if (active_observation_ != this || failed_.load(std::memory_order_acquire) ||
            !Offset(reinterpret_cast<uintptr_t>(data), bytes, ticket.offset)) return {};
        ticket.observer = identity_;
        ticket.bytes = bytes;
        ticket.first = ticket.offset / page_size_;
        const size_t count = PageCount(ticket);
        if (count < 3) return {};
        if (!(pages_[ticket.first + 1].stamp.load(std::memory_order_acquire) & kArmed)) return {};
        const auto front = pages_[ticket.first].stamp.load(std::memory_order_acquire);
        const auto back = pages_[ticket.first + count - 1].stamp.load(std::memory_order_acquire);
        if (front & kArmed) ticket.guarded_edges |= kFrontEdge;
        if (back & kArmed) ticket.guarded_edges |= kBackEdge;
        ticket.versions.reserve(count - 2 + std::popcount(ticket.guarded_edges));
        if (ticket.guarded_edges & kFrontEdge) ticket.versions.push_back(front & ~kArmed);
        for (size_t index = 1; index + 1 < count; ++index) {
            const auto stamp = pages_[ticket.first + index].stamp.load(std::memory_order_acquire);
            if (!(stamp & kArmed)) return {};
            ticket.versions.push_back(stamp & ~kArmed);
        }
        if (ticket.guarded_edges & kBackEdge) ticket.versions.push_back(back & ~kArmed);
        ticket.interior = true;
        return ticket;
    }

    bool InteriorUnchanged(const Ticket& ticket, const void* data, size_t bytes) const noexcept {
        if (!ticket.interior || !MatchesTicket(ticket, data, bytes)) return false;
        const size_t count = PageCount(ticket);
        if (count < 3 || ticket.versions.size() != count - 2 + std::popcount(ticket.guarded_edges)) return false;
        return InteriorStampsMatch(ticket, count);
    }

    bool HasUnalignedBoundary(const void* data, size_t bytes) const noexcept {
        return reinterpret_cast<uintptr_t>(data) % page_size_ != 0 || bytes % page_size_ != 0;
    }

    enum class EdgeComparison { Refused, Match, Different };

    // The expected bytes must remain alive and immutable. A match relies on
    // the exact edge reads plus all skipped stamps, checked before and after.
    // It never issues a detached source version.
    template<class Compare>
    EdgeComparison CompareGuardedEdges(const Ticket& ticket, const void* data,
                                       size_t bytes, const Compare& compare) const {
        if ((!ticket.coherent && !ticket.interior) || !MatchesTicket(ticket, data, bytes))
            return EdgeComparison::Refused;
        const size_t count = PageCount(ticket);
        if (count < 3 || ticket.versions.size() !=
            (ticket.interior ? count - 2 + std::popcount(ticket.guarded_edges) : count))
            return EdgeComparison::Refused;

        const auto front_unchanged = [&] {
            return pages_[ticket.first].stamp.load(std::memory_order_acquire) ==
                   (ticket.versions.front() | kArmed);
        };
        const auto back_unchanged = [&] {
            return pages_[ticket.first + count - 1].stamp.load(std::memory_order_acquire) ==
                   (ticket.versions.back() | kArmed);
        };
        // A boundary with the same armed stamp has had no write since it
        // was sampled before the complete read that established this ticket.
        const bool front_guarded = (!ticket.interior || (ticket.guarded_edges & kFrontEdge)) && front_unchanged();
        const bool back_guarded = (!ticket.interior || (ticket.guarded_edges & kBackEdge)) && back_unchanged();
        const size_t prefix = page_size_ - ticket.offset % page_size_;
        const size_t suffix = (ticket.offset + bytes - 1) % page_size_ + 1;
        if ((!front_guarded && !compare(0, prefix)) ||
            (!back_guarded && !compare(bytes - suffix, suffix))) return EdgeComparison::Different;
        if (!InteriorStampsMatch(ticket, count) || (front_guarded && !front_unchanged()) ||
            (back_guarded && !back_unchanged()) || failed_.load(std::memory_order_acquire))
            return EdgeComparison::Refused;
        return EdgeComparison::Match;
    }

private:
    bool MatchesTicket(const Ticket& ticket, const void* data, size_t bytes) const noexcept {
        size_t offset = 0;
        return ticket.observer == identity_ && !failed_.load(std::memory_order_acquire) &&
               Offset(reinterpret_cast<uintptr_t>(data), bytes, offset) && offset == ticket.offset &&
               bytes == ticket.bytes && ticket.first == offset / page_size_;
    }

    size_t PageCount(const Ticket& ticket) const noexcept {
        return (ticket.offset + ticket.bytes - 1) / page_size_ + 1 - ticket.first;
    }

    bool InteriorStampsMatch(const Ticket& ticket, size_t count) const noexcept {
        const size_t start = !ticket.interior || (ticket.guarded_edges & kFrontEdge);
        for (size_t index = 0; index + 2 < count; ++index)
            if (pages_[ticket.first + 1 + index].stamp.load(std::memory_order_acquire) !=
                (ticket.versions[start + index] | kArmed)) return false;
        return true;
    }

public:

    uint64_t Faults()const noexcept{return faults_.load(std::memory_order_relaxed);}
    size_t MetadataBytes() const noexcept {
        return sizeof(*this) + count_ * sizeof(Page) +
            (view_boundaries_[0].capacity() + view_boundaries_[1].capacity()) * sizeof(size_t);
    }
};
} // namespace temp_recomp
#endif
