// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
// Push buffers a title records with the device the runtime replaces (native_push_recording.h). The original 5849
// functions redirect the library's command stream into the title's buffer; that device has no such stream, so these
// record what the calls in between wrote to the device state and the draws among them, and run that instead.
// D3DPushBuffer: +4 Data, +12 Size (bytes in use, with the jump back the console appends at its end).
#if !TEMP_SOURCE_DEVICE && HAS_D3DDevice_BeginPushBuffer && HAS_D3DDevice_EndPushBuffer && HAS_D3DDevice_RunPushBuffer

namespace d3d { namespace {
// The Size EndPushBuffer leaves: only the jump back. A buffer that was made again since has Size 0.
constexpr uint32_t kRecordedPushBytes = 4;
std::unordered_map<uint32_t, std::shared_ptr<const xdk::NativePushRecording>> g_push_recordings;

const xdk::NativePushRecording* RecordedPushBuffer(uint32_t buffer) {
    const auto it = g_push_recordings.find(buffer);
    if (it == g_push_recordings.end()) return nullptr;
    if (it->second->Data() != R32(buffer + 4) || R32(buffer + 12) != kRecordedPushBytes) return nullptr;
    return it->second.get();
}

// Buffers the title released and made elsewhere since: the map keeps only buffers that still are what was recorded.
void ForgetReplacedPushBuffers() {
    if (g_push_recordings.size() < 64) return;
    std::erase_if(g_push_recordings, [](const auto& entry) {
        return entry.second->Data() != R32(entry.first + 4) || R32(entry.first + 12) != kRecordedPushBytes;
    });
}

void ApplyRecordedWrite(const xdk::NativePushRecording& recording, const xdk::NativePushRecording::Op& op) {
    using Kind = xdk::NativePushRecording::Kind;
    switch (op.kind) {
    case Kind::Bytes: {
        auto* at = reinterpret_cast<uint8_t*>(&g_state_data) + op.offset;
        std::memcpy(at, recording.Copy(op.data), op.bytes);
        g_state.Mark(at, op.bytes);
        break;
    }
    case Kind::VertexShader: Set(g_state.vs, op.vs); break;
    case Kind::PixelShader: Set(g_state.ps, op.ps); break;
    case Kind::FixedPixel: Set(g_state.fixed_pixel, op.fixed_pixel); break;
    default: throw std::logic_error("Recorded push buffer write kind");
    }
}
} }  // namespace d3d

HLE_STDCALL(D3DDevice_BeginPushBuffer, 1) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    HleScope hle;
    RequireNoNativePushRecording("BeginPushBuffer");
    const uint32_t buffer = a[0];
    if (!buffer || R32(buffer + 4) & 3) throw std::invalid_argument("BeginPushBuffer buffer");
    // What the title set before belongs to the commands ahead of the buffer, as the library flushes it first.
    Walk(Dev(kDevPush));
    SyncDeferred();
    g_push_recording = std::make_shared<xdk::NativePushRecording>(g_state, buffer, R32(buffer + 4));
    {
        std::lock_guard<std::mutex> target(g_push_write_observer.mutex);
        g_push_write_observer.target = g_push_recording;
    }
    g_push_write_observer.state = &g_state;
    gpu::g_state_write_observer.store(&g_push_write_observer, std::memory_order_release);
    return 0;
}

HLE_STDCALL(D3DDevice_EndPushBuffer, 0) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    HleScope hle;
    if (!g_push_recording) throw std::logic_error("EndPushBuffer without BeginPushBuffer");
    Walk(Dev(kDevPush));  // state the title wrote inline since its last draw is part of the buffer
    gpu::g_state_write_observer.store(nullptr, std::memory_order_release);
    {
        std::lock_guard<std::mutex> target(g_push_write_observer.mutex);
        g_push_write_observer.target.reset();
    }
    auto recording = std::move(g_push_recording);
    recording->Finish();
    W32(recording->Buffer() + 12, kRecordedPushBytes);
    LOG_FIRST(8, "d3d: push buffer %08X recorded: %zu state writes, %zu draws", recording->Buffer(),
              recording->Writes(), recording->Draws());
    ForgetReplacedPushBuffers();
    const uint32_t buffer = recording->Buffer();
    g_push_recordings[buffer] = std::move(recording);
    return 0;
}

HLE_STDCALL(D3DDevice_RunPushBuffer, 2) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    HleScope hle;
    RequireNoNativePushRecording("RunPushBuffer");
    const uint32_t buffer = a[0], fixup = a[1];
    const auto* found = RecordedPushBuffer(buffer);
    if (!found) {
        LOGE("d3d: RunPushBuffer %08X was not recorded with BeginPushBuffer (data %08X, size %u)", buffer,
             R32(buffer + 4), R32(buffer + 12));
        throw std::invalid_argument("Push buffer not recorded by the native device");
    }
    if (fixup) {
        LOGE("d3d: RunPushBuffer %08X with fixup %08X: fixups of natively recorded buffers are unsupported", buffer, fixup);
        throw std::invalid_argument("Push buffer fixup on the native device");
    }
    const std::shared_ptr<const xdk::NativePushRecording> recording = g_push_recordings.at(buffer);
    // The library flushes the state the title set before the run, then the buffer sets what it recorded over it.
    Walk(Dev(kDevPush));
    SyncDeferred();
    using Kind = xdk::NativePushRecording::Kind;
    for (const auto& op : recording->Ops()) {
        if (op.kind == Kind::Draw) {
            if (!g_backend) continue;
            if (op.count) g_indexed_carryover.Invalidate();
            g_backend->Draw(g_state, op.primitive, op.start, op.count, op.indexed ? recording->Copy(op.data) : nullptr);
        } else if (op.kind == Kind::UserVertices) {
            if (g_backend && op.count) DrawPreparedUp(op.primitive, op.count, recording->Copy(op.data), op.stride);
        } else {
            ApplyRecordedWrite(*recording, op);
        }
    }
    return 0;
}

#endif
