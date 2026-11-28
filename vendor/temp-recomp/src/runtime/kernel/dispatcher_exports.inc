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

static int64_t TimeoutArg(uint32_t ptr) { return ptr ? int64_t(R64(ptr)) : INT64_MAX; }

// objects and waits

KERNEL_EXPORT(187, NtClose, 1) { return CloseHandle(a[0]) ? kSuccess : kInvalidHandle; }

KERNEL_EXPORT(197, NtDuplicateObject, 3) {
    uint32_t h = DuplicateHandle(a[0]);
    if (!h) return kInvalidHandle;
    W32(a[1], h);
    if (a[2] & 1) CloseHandle(a[0]);
    return kSuccess;
}

struct PoolDispatcherObject final : Object {
    explicit PoolDispatcherObject(ObjType type) : Object(type) {}
    ~PoolDispatcherObject() override {
        if (guest) {
            UnbindWeak(*this);
            mem::FreeSystem(guest);
        }
    }
};

static ObjectRef AllocateDispatcherObject(ObjType type, uint32_t size) {
    auto object = std::make_shared<PoolDispatcherObject>(type);
    object->guest = mem::AllocSystem(size);
    if (!object->guest) return {};
    return object;
}

static bool ValidObjectName(const std::string& name, bool absolute) {
    return !name.empty() && (name.front() == '\\') == absolute && name.back() != '\\' &&
           name.find("\\\\") == std::string::npos && name.find('\0') == std::string::npos;
}

template<class Factory>
static uint32_t CreateDispatcherHandle(uint32_t output, uint32_t attributes, ObjType type,
                                       const Factory& create) {
    const uint32_t object_name = attributes ? R32(attributes + 4) : 0;
    if (!object_name) {
        ObjectRef object = create();
        if (!object) return kNoMemory;
        W32(output, NewHandle(std::move(object)));
        return kSuccess;
    }

    std::string name = ReadAnsiString(object_name);
    const uint32_t root = R32(attributes);
    if (!ValidObjectName(name, root == 0)) return kObjectNameInvalid;
    if (root == 0xFFFFFFFC) name.insert(0, "\\Win32NamedObjects\\");
    else if (root == 0xFFFFFFFD) name.insert(0, "\\??\\");
    else if (root != 0) return kInvalidHandle;

    uint32_t handle = 0;
    const uint32_t status = CreateNamedHandle(std::move(name), type, R32(attributes + 8), create, handle);
    if (status == kSuccess || status == kObjectNameExists) W32(output, handle);
    return status;
}

KERNEL_EXPORT(189, NtCreateEvent, 4) {
    return CreateDispatcherHandle(a[0], a[1], ObjType::Event, [&]() -> ObjectRef {
        auto o = AllocateDispatcherObject(ObjType::Event, 16);
        if (!o) return {};
        const uint32_t body = o->guest;
        o->notification = a[2] == 0;
        o->signal = (a[3] & 0xFF) ? 1 : 0;
        G<uint8_t>(body) = uint8_t(a[2]);  // NotificationEvent or SynchronizationEvent
        G<uint8_t>(body + 2) = 4;
        W32(body + 4, uint32_t(o->signal));
        BindWeak(o, body);
        return o;
    });
}

KERNEL_EXPORT(225, NtSetEvent, 2) {
    ObjectRef o = FromHandle(a[0]);
    if (!o) return kInvalidHandle;
    int32_t prev = SetEvent(*o);
    if (a[1]) W32(a[1], uint32_t(prev));
    return kSuccess;
}

KERNEL_EXPORT(186, NtClearEvent, 1) {
    ObjectRef o = FromHandle(a[0]);
    if (!o) return kInvalidHandle;
    ResetEvent(*o);
    return kSuccess;
}

KERNEL_EXPORT(192, NtCreateMutant, 3) {
    return CreateDispatcherHandle(a[0], a[1], ObjType::Mutant, [&]() -> ObjectRef {
        auto o = AllocateDispatcherObject(ObjType::Mutant, 32);
        if (!o) return {};
        const uint32_t body = o->guest;
        G<uint8_t>(body) = 2;  // MutantObject
        G<uint8_t>(body + 2) = 8;
        if (a[2] & 0xFF) {
            o->owner = Current()->ethread;
            o->recursion = 1;
            o->signal = 0;
        } else {
            o->signal = 1;
        }
        W32(body + 4, uint32_t(o->signal));
        BindWeak(o, body);
        return o;
    });
}

KERNEL_EXPORT(221, NtReleaseMutant, 2) {
    ObjectRef o = FromHandle(a[0]);
    if (!o) return kInvalidHandle;
    uint32_t st;
    int32_t prev = ReleaseMutant(*o, st);
    if (a[1]) W32(a[1], uint32_t(prev));
    return st;
}

KERNEL_EXPORT(193, NtCreateSemaphore, 4) {
    int32_t count = int32_t(a[2]), limit = int32_t(a[3]);
    if (limit <= 0 || count < 0 || count > limit) return kInvalidParameter;
    return CreateDispatcherHandle(a[0], a[1], ObjType::Semaphore, [&]() -> ObjectRef {
        auto o = AllocateDispatcherObject(ObjType::Semaphore, 20);
        if (!o) return {};
        const uint32_t body = o->guest;
        o->signal = count;
        o->limit = limit;
        G<uint8_t>(body) = 5;  // SemaphoreObject
        G<uint8_t>(body + 2) = 5;
        W32(body + 4, uint32_t(count));
        W32(body + 0x10, uint32_t(limit));
        BindWeak(o, body);
        return o;
    });
}

KERNEL_EXPORT(222, NtReleaseSemaphore, 3) {
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    static_assert(uint32_t(ObjType::Semaphore)==1&&uint32_t(ObjType::Other)==9,"Update callback kernel receipt type schema");
    temp_recomp::KernelSignalCapture signal_receipt(222,a[0],a[1],a[2]);
#endif
    ObjectRef o = FromHandle(a[0]);
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    signal_receipt.Object(o,o?o->guest:0,o?uint32_t(o->type):0xffffffffu,!o?kInvalidHandle:o->type!=ObjType::Semaphore?kObjectTypeMismatch:kSuccess);
#endif
    if (!o) return kInvalidHandle;
    if (o->type != ObjType::Semaphore) return kObjectTypeMismatch;
    uint32_t st;
    int32_t prev = ReleaseSemaphore(*o, int32_t(a[1]), st);
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    signal_receipt.Result(prev,st);
#endif
    if (a[2] && st == kSuccess) W32(a[2], uint32_t(prev));
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    signal_receipt.Finish();
#endif
    return st;
}

// dispatcher headers the guest owns: written like the console does, FromPointer rebuilds its object from them
static void InitHeader(uint32_t p, uint8_t type, uint8_t dwords, int32_t state) {
    std::memset(HostPtr(p), 0, dwords * 4u);
    G<uint8_t>(p) = type;
    G<uint8_t>(p + 2) = dwords;
    W32(p + 4, uint32_t(state));
    W32(p + 8, p + 8);
    W32(p + 12, p + 8);
}

KERNEL_EXPORT(108, KeInitializeEvent, 3) {
    InitHeader(a[0], uint8_t(a[1]), 4, a[2] & 0xFF);
    return 0;
}
KERNEL_EXPORT(138, KeResetEvent, 1) { return uint32_t(ResetEvent(*FromPointer(a[0]))); }
KERNEL_EXPORT(123, KePulseEvent, 3) { return uint32_t(PulseEvent(*FromPointer(a[0]))); }
KERNEL_EXPORT(146, KeSetEventBoostPriority, 2) {
    SetEvent(*FromPointer(a[0]));
    return 0;
}

KERNEL_EXPORT(205, NtPulseEvent, 2) {
    ObjectRef o = FromHandle(a[0]);
    if (!o) return kInvalidHandle;
    int32_t prev = PulseEvent(*o);
    if (a[1]) W32(a[1], uint32_t(prev));
    return kSuccess;
}

KERNEL_EXPORT(112, KeInitializeSemaphore, 3) {
    InitHeader(a[0], 5, 5, int32_t(a[1]));  // SemaphoreObject
    W32(a[0] + 0x10, a[2]);  // Limit
    return 0;
}

KERNEL_EXPORT(132, KeReleaseSemaphore, 4) {
    uint32_t st;
    int32_t prev = ReleaseSemaphore(*FromPointer(a[0]), int32_t(a[2]), st);
    if (st != kSuccess) LOG_FIRST(8, "KeReleaseSemaphore %08X over its limit", a[0]);
    return uint32_t(prev);
}

KERNEL_EXPORT(110, KeInitializeMutant, 2) {
    bool owned = a[1] & 0xFF;
    InitHeader(a[0], 2, 8, owned ? 0 : 1);  // MutantObject, signalled while unowned
    if (owned) {
        ObjectRef o = FromPointer(a[0]);
        std::lock_guard<std::mutex> lock(DispatchLock());
        o->owner = Current()->ethread;
        o->recursion = 1;
    }
    return 0;
}

KERNEL_EXPORT(131, KeReleaseMutant, 4) {
    uint32_t st;
    return uint32_t(ReleaseMutant(*FromPointer(a[0]), st));
}

// signals by type: event set, semaphore released once, mutant released
KERNEL_EXPORT(230, NtSignalAndWaitForSingleObjectEx, 5) {
    ObjectRef s = FromHandle(a[0]), w = FromHandle(a[1]);
    if (!s || !w) return kInvalidHandle;
    uint32_t st = kSuccess;
    switch (s->type) {
        case ObjType::Event: SetEvent(*s); break;
        case ObjType::Semaphore: ReleaseSemaphore(*s, 1, st); break;
        case ObjType::Mutant: ReleaseMutant(*s, st); break;
        default: return kObjectTypeMismatch;
    }
    if (st != kSuccess) return st;
    return Wait({w}, false, TimeoutArg(a[4]), a[3] & 0xFF);
}

KERNEL_EXPORT(233, NtWaitForSingleObject, 3) {
    ObjectRef o = FromHandle(a[0]);
    if (!o) return kInvalidHandle;
    return WaitOne(o, TimeoutArg(a[2]), a[1] & 0xFF);
}

KERNEL_EXPORT(234, NtWaitForSingleObjectEx, 4) {
    ObjectRef o = FromHandle(a[0]);
    if (!o) return kInvalidHandle;
    return WaitOne(o, TimeoutArg(a[3]), a[2] & 0xFF);
}

KERNEL_EXPORT(235, NtWaitForMultipleObjectsEx, 6) {
    std::vector<ObjectRef> objs;
    for (uint32_t i = 0; i < a[0]; i++) {
        ObjectRef o = FromHandle(R32(a[1] + i * 4));
        if (!o) return kInvalidHandle;
        objs.push_back(o);
    }
    return Wait(objs, a[2] == 0, TimeoutArg(a[5]), a[4] & 0xFF);
}

KERNEL_EXPORT(159, KeWaitForSingleObject, 5) {
    ObjectRef o = FromPointer(a[0]);
    return WaitOne(o, TimeoutArg(a[4]), a[3] & 0xFF);
}

KERNEL_EXPORT(158, KeWaitForMultipleObjects, 8) {
    std::vector<ObjectRef> objs;
    for (uint32_t i = 0; i < a[0]; i++) objs.push_back(FromPointer(R32(a[1] + i * 4)));
    return Wait(objs, a[2] == 0, TimeoutArg(a[6]), a[5] & 0xFF);
}

KERNEL_EXPORT(145, KeSetEvent, 3) { return uint32_t(SetEvent(*FromPointer(a[0]))); }

KERNEL_EXPORT(246, ObReferenceObjectByHandle, 3) {
    uint32_t h = a[0];
    ObjectRef o = h == 0xFFFFFFFE ? CurrentRef() : FromHandle(h);
    if (!o) return kInvalidHandle;
    if (!o->guest) {
        uint32_t body = mem::AllocSystem(32);
        if (!body) return kNoMemory;
        Bind(o, body);
    }
    ReferenceGuestObject(o);
    W32(a[2], o->guest);
    return kSuccess;
}

KERNEL_EXPORT(242, ObMakeTemporaryObject, 1) {
    MakeTemporaryObject(a[0]);
    return 0;
}

KERNEL_EXPORT(247, ObReferenceObjectByName, 5) {
    if (!a[4]) return kInvalidParameter;
    std::string name = ReadAnsiString(a[0]);
    W32(a[4], 0);
    if (!ValidObjectName(name, true)) return kObjectNameInvalid;

    ObjectRef object = FindNamed(std::move(name));
    if (!object) return kObjectNameNotFound;
    if (a[2]) {
        uint32_t ordinal = 0;
        switch (object->type) {
            case ObjType::Event: ordinal = 16; break;
            case ObjType::Mutant: ordinal = 22; break;
            case ObjType::Semaphore: ordinal = 30; break;
            case ObjType::Timer: ordinal = 31; break;
            default: return kObjectTypeMismatch;
        }
        if (DataAddress(ordinal) != a[2]) return kObjectTypeMismatch;
    }

    ReferenceGuestObject(object);
    W32(a[4], object->guest);
    return kSuccess;
}

KERNEL_FASTCALL(250, ObfDereferenceObject) { DereferenceGuestObject(ctx.ecx); return 0; }

// timers, DPCs, interrupts

KERNEL_EXPORT(113, KeInitializeTimerEx, 2) {
    uint32_t t = a[0];
    std::memset(HostPtr(t), 0, 0x28);
    G<uint8_t>(t) = uint8_t(8 + a[1]);  // TimerNotificationObject or TimerSynchronizationObject
    G<uint8_t>(t + 2) = 10;
    W32(t + 8, t + 8);
    W32(t + 12, t + 8);
    return 0;
}

KERNEL_EXPORT(150, KeSetTimerEx, 5) {
    ObjectRef t = FromPointer(a[0]);
    bool was = CancelTimer(*t);
    int64_t due = int64_t(uint64_t(a[1]) | uint64_t(a[2]) << 32);
    W32(a[0] + 0x20, a[4]);  // KTIMER.Dpc
    W32(a[0] + 0x24, a[3]);  // KTIMER.Period
    SetTimer(t, due, int32_t(a[3]), a[4]);
    return was;
}

KERNEL_EXPORT(149, KeSetTimer, 4) {
    ObjectRef t = FromPointer(a[0]);
    bool was = CancelTimer(*t);
    int64_t due = int64_t(uint64_t(a[1]) | uint64_t(a[2]) << 32);
    SetTimer(t, due, 0, a[3]);
    return was;
}

KERNEL_EXPORT(97, KeCancelTimer, 1) { return CancelTimer(*FromPointer(a[0])); }

KERNEL_EXPORT(194, NtCreateTimer, 3) {
    return CreateDispatcherHandle(a[0], a[1], ObjType::Timer, [&]() -> ObjectRef {
        auto o = AllocateDispatcherObject(ObjType::Timer, 0x28);
        if (!o) return {};
        const uint32_t body = o->guest;
        o->notification = a[2] == 0;
        InitHeader(body, uint8_t(8 + (a[2] & 1)), 10, 0);  // TimerNotificationObject or TimerSynchronizationObject
        BindWeak(o, body);
        return o;
    });
}

// timer, due, apc routine, apc mode, apc context, resume, period ms, previous state
KERNEL_EXPORT(229, NtSetTimerEx, 8) {
    ObjectRef o = FromHandle(a[0]);
    if (!o) return kInvalidHandle;
    if (o->type != ObjType::Timer) return kObjectTypeMismatch;
    if (a[7]) G<uint8_t>(a[7]) = o->signal > 0;
    CancelTimer(*o);
    SetTimer(o, int64_t(R64(a[1])), int32_t(a[6]), 0, a[2] ? CurrentRef() : nullptr, a[2], a[4]);
    return kSuccess;
}

KERNEL_EXPORT(185, NtCancelTimer, 2) {
    ObjectRef o = FromHandle(a[0]);
    if (!o) return kInvalidHandle;
    if (a[1]) G<uint8_t>(a[1]) = o->signal > 0;
    CancelTimer(*o);
    return kSuccess;
}

KERNEL_EXPORT(107, KeInitializeDpc, 3) {
    InitializeDpc(a[0], a[1], a[2]);
    return 0;
}

KERNEL_EXPORT(119, KeInsertQueueDpc, 3) {
    return InsertDpc(a[0], a[1], a[2]);
}

KERNEL_EXPORT(137, KeRemoveQueueDpc, 1) {
    return RemoveDpc(a[0]);
}

KERNEL_EXPORT(248, ObReferenceObjectByPointer, 2) {
    ObjectRef object = FromPointer(a[0]);
    if (!object) return kInvalidParameter;
    ReferenceGuestObject(object);
    return kSuccess;
}
KERNEL_FASTCALL(251, ObfReferenceObject) {
    ReferenceGuestObject(FromPointer(ctx.ecx));
    return 0;
}

bool NativeSemaphoreReleaseExportOriginal() {
    return ExportMatches(222, kentry_NtReleaseSemaphore);
}
