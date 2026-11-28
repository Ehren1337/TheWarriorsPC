#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace temp_recomp {
// Metadata only;does not allocate,commit,decommit or read the represented pages.
// The owning memory manager serializes writers and performs OS transitions.
// Individual-page readers may run concurrently. Consistent range queries need
// the same external writer lock. Atomic words prevent races between neighbors.
template<size_t PageCount>
class PageCommitState final {
    static_assert(PageCount>0&&PageCount<=std::numeric_limits<size_t>::max()-63);
    static_assert(std::atomic<uint64_t>::is_always_lock_free);
    std::array<std::atomic<uint64_t>,(PageCount+63)/64> words_{};
    static constexpr uint64_t All=~uint64_t(0);
    static constexpr uint64_t Left(size_t first)noexcept{return All<<(first&63);}
    static constexpr uint64_t Right(size_t last)noexcept{return All>>(63-((last-1)&63));}
    void AssignWord(size_t word,uint64_t mask,bool value)noexcept{
        // Writers are externally serialized;no locked read-modify-write is
        // needed. Release publication follows the caller's real OS transition.
        const auto old=words_[word].load(std::memory_order_relaxed);
        words_[word].store(value?old|mask:old&~mask,std::memory_order_release);
    }
public:
    constexpr PageCommitState()noexcept=default;
    static constexpr size_t Pages=PageCount,StorageBytes=sizeof(words_);
    bool Test(size_t page)const noexcept{
        return page<PageCount&&(words_[page/64].load(std::memory_order_acquire)&(uint64_t(1)<<(page&63)));
    }
    // Bounds errors preserve all state. Empty valid ranges are accepted.
    bool Assign(size_t first,size_t count,bool value)noexcept{
        if(first>PageCount||count>PageCount-first)return false;
        if(!count)return true;
        const size_t last=first+count,a=first/64,b=(last-1)/64;
        if(a==b){AssignWord(a,Left(first)&Right(last),value);return true;}
        AssignWord(a,Left(first),value);
        for(size_t word=a+1;word<b;++word)
            words_[word].store(value?All:uint64_t(0),std::memory_order_release);
        AssignWord(b,Right(last),value);return true;
    }
    bool Contains(size_t first,size_t count)const noexcept{
        if(first>PageCount||count>PageCount-first)return false;
        if(!count)return true;
        const size_t last=first+count,a=first/64,b=(last-1)/64;
        if(a==b){const auto mask=Left(first)&Right(last);return (words_[a].load(std::memory_order_acquire)&mask)==mask;}
        if((words_[a].load(std::memory_order_acquire)&Left(first))!=Left(first)||
           (words_[b].load(std::memory_order_acquire)&Right(last))!=Right(last))return false;
        return std::all_of(words_.begin()+a+1,words_.begin()+b,[](const auto&word){return word.load(std::memory_order_acquire)==All;});
    }
};
}
