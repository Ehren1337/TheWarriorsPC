// Object lifetime and handle logic carried forward from the modified
// XboxXBERecomp runtime/kernel/objects.cpp.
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
#include "kernel_status.h"

#include <array>
#include <bitset>
#include <mutex>
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace temp_recomp {

class KernelObjectTable {
    using Object = kernel::Object;
    using ObjectRef = kernel::ObjectRef;
    using ObjType = kernel::ObjType;

public:
    uint32_t NewHandle(ObjectRef obj, bool direct) {
        ObjectRef released;
        std::lock_guard lock(handles_lock_);
        return InsertHandle(std::move(obj), direct, released);
    }

    ObjectRef FromHandle(uint32_t handle, bool direct) {
        std::lock_guard lock(handles_lock_);
        return LookupHandle(handle, direct);
    }

    uint32_t DuplicateHandle(uint32_t handle, bool direct) {
        ObjectRef released;
        std::lock_guard lock(handles_lock_);
        ObjectRef object = LookupHandle(handle, direct);
        return object ? InsertHandle(std::move(object), direct, released) : 0;
    }

    bool CloseHandle(uint32_t handle, bool direct) {
        // Closing a handle may run an object's destructor. It can re-enter the table.
        ObjectRef released;
        std::lock_guard lock(handles_lock_);
        const uint32_t slot = SmallSlot(handle);
        if (direct && slot < small_handles_.size()) {
            if (!small_present_.test(slot)) return false;
            released = std::move(small_handles_[slot]);
            small_present_.reset(slot);
        } else {
            const auto found = handles_.find(handle);
            if (found == handles_.end()) return false;
            released = std::move(found->second);
            handles_.erase(found);
        }
        ReleaseNamedHandle(released);
        return true;
    }

    void ReferenceGuestObject(const ObjectRef& obj) {
        if (!obj || !obj->guest) throw std::invalid_argument("Guest object reference has no body");
        std::lock_guard lock(references_lock_);
        auto& binding = references_.try_emplace(obj->guest, GuestReference{obj, 0}).first->second;
        if (binding.obj.get() != obj.get())
            throw std::logic_error("Guest object identity changed with outstanding references");
        if (binding.count == UINT32_MAX)
            throw std::overflow_error("Guest object reference count overflow");
        ++binding.count;
    }

    void DereferenceGuestObject(uint32_t guest) {
        ObjectRef released;
        std::lock_guard lock(references_lock_);
        const auto found = references_.find(guest);
        // Some strongly bound objects have an initial reference outside this table.
        if (found == references_.end()) return;
        if (--found->second.count == 0) {
            released = std::move(found->second.obj);
            references_.erase(found);
        }
    }

    template<class Memory>
    void BindStrong(const ObjectRef& obj, uint32_t guest, const Memory& memory) {
        ObjectRef released;
        std::lock_guard lock(pointers_lock_);
        auto& binding = strong_[guest];
        const uint32_t serial = next_serial_++;
        obj->guest = guest;
        released = std::exchange(binding.obj, obj);
        binding.serial = serial;
        weak_.erase(guest);
        Stamp(guest, serial, memory);
    }

    template<class Memory>
    void BindWeak(const ObjectRef& obj, uint32_t guest, const Memory& memory) {
        ObjectRef released;
        std::lock_guard lock(pointers_lock_);
        auto& binding = weak_[guest];
        const uint32_t serial = next_serial_++;
        obj->guest = guest;
        binding = {obj, obj.get(), serial};
        const auto found = strong_.find(guest);
        if (found != strong_.end()) {
            released = std::move(found->second.obj);
            strong_.erase(found);
        }
        Stamp(guest, serial, memory);
    }

    void UnbindWeak(const Object& obj) {
        std::lock_guard lock(pointers_lock_);
        const auto found = weak_.find(obj.guest);
        if (found != weak_.end() && found->second.identity == &obj) weak_.erase(found);
    }

    void UnbindStrong(const Object& obj) {
        ObjectRef released;
        std::lock_guard lock(pointers_lock_);
        const auto found = strong_.find(obj.guest);
        if (found != strong_.end() && found->second.obj.get() == &obj) {
            released = std::move(found->second.obj);
            strong_.erase(found);
        }
    }

    template<class Memory>
    ObjectRef FromPointer(uint32_t guest, const Memory& memory) {
        if (!guest) return nullptr;
        // Retain a weak owner while reading its guest storage. The lock always
        // unwinds before either a stale owner or a replaced binding is released.
        ObjectRef released;
        ObjectRef weak_owner;
        std::lock_guard lock(pointers_lock_);
        const auto strong = strong_.find(guest);
        if (strong == strong_.end()) {
            const auto weak = weak_.find(guest);
            if (weak != weak_.end()) {
                weak_owner = weak->second.obj.lock();
                return weak_owner && IsStamped(guest, weak->second.serial, memory) ? weak_owner : nullptr;
            }
        } else if (IsStamped(guest, strong->second.serial, memory)) {
            return strong->second.obj;
        }

        const uint8_t type = memory.ReadType(guest);
        const int32_t signal = static_cast<int32_t>(memory.ReadWord(guest + 4));
        if (type == 6 && strong != strong_.end()) return strong->second.obj;
        ObjectRef obj;
        switch (type) {
            case 0:
            case 1:
                obj = std::make_shared<Object>(ObjType::Event);
                obj->notification = type == 0;
                break;
            case 2:
                obj = std::make_shared<Object>(ObjType::Mutant);
                break;
            case 5:
                obj = std::make_shared<Object>(ObjType::Semaphore);
                obj->limit = static_cast<int32_t>(memory.ReadWord(guest + 0x10));
                break;
            case 8:
            case 9:
                obj = std::make_shared<Object>(ObjType::Timer);
                obj->notification = type == 8;
                break;
            case 6:
                obj = std::make_shared<Object>(ObjType::Other);
                break;
            default:
                memory.UnknownType(type, guest);
                obj = std::make_shared<Object>(ObjType::Event);
                obj->notification = true;
                break;
        }
        if (type != 6) obj->signal = signal;
        auto& binding = strong == strong_.end() ? strong_[guest] : strong->second;
        const uint32_t serial = next_serial_++;
        obj->guest = guest;
        released = std::exchange(binding.obj, obj);
        binding.serial = serial;
        Stamp(guest, serial, memory);
        return obj;
    }

    ObjectRef FindNamed(std::string name) {
        FoldObjectName(name);
        std::lock_guard lock(handles_lock_);
        const auto found = names_.find(name);
        return found == names_.end() ? nullptr : found->second.object;
    }

    template<class Factory>
    uint32_t CreateNamedHandle(std::string name, ObjType type, uint32_t attributes,
                               bool direct, const Factory& create, uint32_t& handle) {
        constexpr uint32_t kPermanent = 0x10;
        constexpr uint32_t kOpenIf = 0x80;
        FoldObjectName(name);
        ObjectRef released;
        ObjectRef object;
        std::lock_guard lock(handles_lock_);
        const auto found = names_.find(name);
        if (found != names_.end()) {
            if (!(attributes & kOpenIf)) return kernel::kObjectNameCollision;
            if (found->second.object->type != type) return kernel::kObjectTypeMismatch;
            handle = InsertHandle(found->second.object, direct, released);
            return kernel::kObjectNameExists;
        }

        object = create();
        if (!object) return kernel::kNoMemory;
        object->name = std::move(name);
        const auto entry = names_.try_emplace(object->name, NamedObject{object, 0, bool(attributes & kPermanent)}).first;
        try {
            handle = InsertHandle(object, direct, released);
        } catch (...) {
            names_.erase(entry);
            throw;
        }
        return kernel::kSuccess;
    }

    void MakeTemporary(uint32_t guest) {
        ObjectRef released;
        std::lock_guard lock(handles_lock_);
        for (auto it = names_.begin(); it != names_.end(); ++it) {
            auto& name = it->second;
            if (name.object->guest != guest) continue;
            name.permanent = false;
            if (name.handles == 0) {
                released = std::move(name.object);
                names_.erase(it);
            }
            return;
        }
    }

private:
    friend struct KernelObjectTableTest;

    static constexpr uint32_t kFirstHandle = 0x1000;
    static constexpr uint32_t kSmallHandles = 256;
    static constexpr uint32_t kStamp = 0x4A424F4B;

    static uint32_t SmallSlot(uint32_t handle) {
        const uint32_t relative = handle - kFirstHandle;
        return handle & 3u ? kSmallHandles : relative / 4;
    }

    static void FoldObjectName(std::string& name) {
        for (char& ch : name)
            if (ch >= 'A' && ch <= 'Z') ch = char(ch + ('a' - 'A'));
    }

    ObjectRef LookupHandle(uint32_t handle, bool direct) const {
        const uint32_t slot = SmallSlot(handle);
        if (direct && slot < small_handles_.size()) {
            return std::as_const(small_present_)[slot] ? small_handles_[slot] : ObjectRef{};
        }
        const auto found = handles_.find(handle);
        return found == handles_.end() ? nullptr : found->second;
    }

    uint32_t InsertHandle(ObjectRef obj, bool direct, ObjectRef& released) {
        NamedObject* binding = nullptr;
        if (obj && !obj->name.empty()) {
            const auto name = names_.find(obj->name);
            if (name != names_.end() && name->second.object == obj) binding = &name->second;
        }

        const uint32_t handle = next_handle_;
        const uint32_t slot = SmallSlot(handle);
        if (direct && slot < small_handles_.size()) {
            released = std::exchange(small_handles_[slot], std::move(obj));
            small_present_.set(slot);
        } else {
            released = std::exchange(handles_[handle], std::move(obj));
        }
        next_handle_ += 4;
        if (binding) ++binding->handles;
        ReleaseNamedHandle(released);
        return handle;
    }

    void ReleaseNamedHandle(const ObjectRef& obj) {
        if (!obj || obj->name.empty()) return;
        const auto name = names_.find(obj->name);
        if (name == names_.end() || name->second.object != obj) return;
        if (--name->second.handles == 0 && !name->second.permanent) names_.erase(name);
    }

    template<class Memory>
    static void Stamp(uint32_t guest, uint32_t serial, const Memory& memory) {
        // Serial in WaitListHead.Flink, registry stamp in WaitListHead.Blink.
        memory.WriteWord(guest + 8, serial);
        memory.WriteWord(guest + 12, kStamp);
    }

    template<class Memory>
    static bool IsStamped(uint32_t guest, uint32_t serial, const Memory& memory) {
        return memory.ReadWord(guest + 12) == kStamp && memory.ReadWord(guest + 8) == serial;
    }

    struct StrongBinding { ObjectRef obj; uint32_t serial; };
    struct WeakBinding { std::weak_ptr<Object> obj; const Object* identity; uint32_t serial; };
    struct GuestReference { ObjectRef obj; uint32_t count; };

    // Guest-backed owners unregister on destruction. Keep the weak index and
    // its lock alive until the owning tables below have released their entries.
    std::mutex pointers_lock_;
    std::unordered_map<uint32_t, WeakBinding> weak_;
    uint32_t next_serial_ = 1;
    std::unordered_map<uint32_t, StrongBinding> strong_;

    std::mutex handles_lock_;
    std::unordered_map<uint32_t, ObjectRef> handles_;
    // Direct slots replace the map for low handles. The bitmap distinguishes
    // an open handle holding a null or aliasing reference from a closed handle.
    std::array<ObjectRef, kSmallHandles> small_handles_{};
    std::bitset<kSmallHandles> small_present_;
    uint32_t next_handle_ = kFirstHandle;

    struct NamedObject {
        ObjectRef object;
        size_t handles;
        bool permanent;
    };
    // A name and its handle count are published under the same lock.
    std::unordered_map<std::string, NamedObject> names_;

    std::mutex references_lock_;
    std::unordered_map<uint32_t, GuestReference> references_;
};

} // namespace temp_recomp
