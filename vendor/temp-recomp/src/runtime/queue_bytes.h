#pragma once
// Moved from the bundled runtime/gpu/queue_bytes.h. The existing project
// implementation and its changes retain the bundled runtime's MIT terms.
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

// Native command payload storage. Only alignment gaps are zeroed; callers fill
// each payload completely before it becomes visible or the vector grows again.
#include <memory>
#include <new>
#include <type_traits>
#include <utility>
#include <vector>
#include <cstdint>
#include <cstring>
#include <stdexcept>

namespace temp_recomp {
namespace detail {
template<class T> struct QueueByteAllocator : std::allocator<T> {
    using value_type=T;
    template<class U>struct rebind{using other=QueueByteAllocator<U>;};
    QueueByteAllocator()=default;
    template<class U>QueueByteAllocator(const QueueByteAllocator<U>&) noexcept{}
    template<class U,class... Args>void construct(U* p,Args&&...args){
        if constexpr(sizeof...(Args)==0){static_assert(std::is_same_v<U,uint8_t>);::new(static_cast<void*>(p)) U;}
        else std::construct_at(p,std::forward<Args>(args)...);
    }
};
template<class T,class U>bool operator==(const QueueByteAllocator<T>&,const QueueByteAllocator<U>&) noexcept{return true;}
}
class QueueBytes {
    std::vector<uint8_t,detail::QueueByteAllocator<uint8_t>> bytes_;
public:
    size_t size()const noexcept{return bytes_.size();}
    size_t capacity()const noexcept{return bytes_.capacity();}
    bool empty()const noexcept{return bytes_.empty();}
    uint8_t* data()noexcept{return bytes_.data();}
    const uint8_t* data()const noexcept{return bytes_.data();}
    void clear()noexcept{bytes_.clear();}
    void Truncate(size_t size) {
        if (size > bytes_.size()) throw std::out_of_range("Invalid native queue byte truncation");
        bytes_.resize(size);
    }
    // Offsets remain bounded by command uint32s.
    template<class Writer>uint32_t Append(size_t n,size_t alignment,Writer&& write){
        const size_t old=bytes_.size();
        if(!alignment||(alignment&(alignment-1))||alignment>UINT32_MAX||old>UINT32_MAX-(alignment-1))
            throw std::length_error("Invalid native queue byte alignment");
        const size_t at=(old+alignment-1)&~(alignment-1);
        if(n>UINT32_MAX-at)throw std::length_error("Native queue byte offset overflow");
        bytes_.resize(at+n);
        if(at>old)std::memset(bytes_.data()+old,0,at-old);
        uint8_t* payload=bytes_.data();if(at)payload+=at;
        try{std::forward<Writer>(write)(payload);}
        catch(...){bytes_.resize(old);throw;}
        return uint32_t(at);
    }
    void Align(size_t alignment){Append(0,alignment,[](uint8_t*)noexcept{});}

    template<class Value>
    uint32_t Store(const Value& value) {
        static_assert(std::is_trivially_copyable_v<Value>);
        return Append(sizeof(Value), 1, [&](uint8_t* dest) {
            std::memcpy(dest, &value, sizeof(Value));
        });
    }

    template<class Value>
    Value Load(uint32_t offset) const {
        static_assert(std::is_trivially_copyable_v<Value>);
        if (offset > bytes_.size() || sizeof(Value) > bytes_.size() - offset)
            throw std::out_of_range("Native queue value exceeds payload");
        Value value;
        std::memcpy(&value, bytes_.data() + offset, sizeof(Value));
        return value;
    }
};
}
