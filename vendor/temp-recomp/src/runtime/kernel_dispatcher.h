// Dispatcher readiness and wait registration carried forward from the modified
// XboxXBERecomp runtime/kernel/objects.cpp and dispatcher_waits.inc.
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

#include "kernel_object.h"

#include <algorithm>
#include <condition_variable>
#include <optional>
#include <span>

namespace temp_recomp {

// Reserve a real wait result while holding the dispatcher lock. Wait-all must
// observe every object ready before making any changes to their signal states.
template<class PublishSignal>
std::optional<uint32_t> TakeReadyWait(std::span<const kernel::ObjectRef> objects, bool all,
                                      uint32_t me, const PublishSignal& publish) {
    using kernel::ObjType;
    const auto ready = [me](const kernel::ObjectRef& object) {
        return object && (object->signal > 0 || (object->type == ObjType::Mutant && object->owner == me));
    };
    const auto take = [&](kernel::Object& object) {
        switch (object.type) {
            case ObjType::Event:
            case ObjType::Timer:
                if (!object.notification) publish(object, 0);
                break;
            case ObjType::Semaphore:
                publish(object, object.signal - 1);
                break;
            case ObjType::Mutant:
                if (object.owner == me) {
                    ++object.recursion;
                } else {
                    object.owner = me;
                    object.recursion = 1;
                    publish(object, 0);
                }
                break;
            default:
                break;
        }
    };
    if (all) {
        if (!std::all_of(objects.begin(), objects.end(), ready)) return std::nullopt;
        for (const auto& object : objects) take(*object);
        return 0;
    }
    for (size_t index = 0; index < objects.size(); ++index) {
        if (ready(objects[index])) {
            take(*objects[index]);
            return static_cast<uint32_t>(index);
        }
    }
    return std::nullopt;
}

class KernelWaitRegistration;

// Every operation, including attaching and destroying a registration, runs
// under the same dispatcher lock. The adapter owns the lock and guest stores.
class KernelWaitRegistry {
public:
    KernelWaitRegistry() = default;
    KernelWaitRegistry(const KernelWaitRegistry&) = delete;
    KernelWaitRegistry& operator=(const KernelWaitRegistry&) = delete;

    size_t WaiterCount() const noexcept { return count_; }
    size_t FileWaiterCount() const noexcept { return file_count_; }

    template<class PublishSignal>
    void NotifyObject(const kernel::Object& object, const PublishSignal& publish);

    template<class PublishSignal>
    void NotifyAll(const PublishSignal& publish);

    void WakeAll() const;

private:
    friend class KernelWaitRegistration;
    KernelWaitRegistration* front_ = nullptr;
    size_t count_ = 0;
    size_t file_count_ = 0;
};

class KernelWaitRegistration {
public:
    explicit KernelWaitRegistration(KernelWaitRegistry& registry) noexcept : registry_(registry) {}
    KernelWaitRegistration(const KernelWaitRegistration&) = delete;
    KernelWaitRegistration& operator=(const KernelWaitRegistration&) = delete;
    ~KernelWaitRegistration() { Detach(); }

    void Attach(std::span<const kernel::ObjectRef> objects, bool all, uint32_t me,
                std::condition_variable& wake, std::condition_variable** apc_wake) {
        objects_ = objects;
        all_ = all;
        me_ = me;
        wake_ = &wake;
        apc_wake_ = apc_wake;
        waits_for_file_ = std::any_of(objects.begin(), objects.end(), [](const auto& object) {
            return object && object->type == kernel::ObjType::File;
        });
        registry_.file_count_ += waits_for_file_;
        if (auto* front = registry_.front_) {
            previous_ = front->previous_;
            next_ = front;
            previous_->next_ = this;
            front->previous_ = this;
        } else {
            previous_ = next_ = this;
            registry_.front_ = this;
        }
        ++registry_.count_;
        if (apc_wake_) *apc_wake_ = wake_;
    }

    void Detach() noexcept {
        if (!Attached()) return;
        if (apc_wake_ && *apc_wake_ == wake_) *apc_wake_ = nullptr;
        if (next_ == this) {
            registry_.front_ = nullptr;
        } else {
            previous_->next_ = next_;
            next_->previous_ = previous_;
            if (registry_.front_ == this) registry_.front_ = next_;
        }
        registry_.file_count_ -= waits_for_file_;
        --registry_.count_;
        next_ = nullptr;
    }

    bool Attached() const noexcept { return next_ != nullptr; }
    std::optional<uint32_t> Result() const noexcept { return result_; }

private:
    friend class KernelWaitRegistry;

    bool Includes(const kernel::Object& object) const {
        return std::any_of(objects_.begin(), objects_.end(), [&](const auto& entry) {
            return entry.get() == &object;
        });
    }

    template<class PublishSignal>
    bool CompleteIfReady(const PublishSignal& publish) {
        result_ = TakeReadyWait(objects_, all_, me_, publish);
        if (!result_) return false;
        Detach();
        wake_->notify_one();
        return true;
    }

    KernelWaitRegistry& registry_;
    KernelWaitRegistration* previous_ = nullptr;
    KernelWaitRegistration* next_ = nullptr;
    std::span<const kernel::ObjectRef> objects_;
    std::condition_variable* wake_ = nullptr;
    std::condition_variable** apc_wake_ = nullptr;
    std::optional<uint32_t> result_;
    uint32_t me_ = 0;
    bool all_ = false;
    bool waits_for_file_ = false;
};

template<class PublishSignal>
void KernelWaitRegistry::NotifyObject(const kernel::Object& object, const PublishSignal& publish) {
    if (object.type == kernel::ObjType::File && !file_count_) return;
    auto* waiter = front_;
    for (size_t left = count_; left; --left) {
        auto* next = waiter->next_;
        if (waiter->Includes(object)) waiter->CompleteIfReady(publish);
        waiter = next;
    }
}

inline void KernelWaitRegistry::WakeAll() const {
    auto* waiter = front_;
    for (size_t left = count_; left; --left, waiter = waiter->next_)
        waiter->wake_->notify_one();
}

template<class PublishSignal>
void KernelWaitRegistry::NotifyAll(const PublishSignal& publish) {
    auto* waiter = front_;
    for (size_t left = count_; left; --left) {
        auto* next = waiter->next_;
        if (!waiter->CompleteIfReady(publish)) waiter->wake_->notify_one();
        waiter = next;
    }
}

} // namespace temp_recomp
