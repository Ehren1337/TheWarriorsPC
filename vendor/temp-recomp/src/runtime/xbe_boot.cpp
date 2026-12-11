#include "xbe_boot.h"

#include "guest_thread_stack.h"
#include "xbe_preload.h"

namespace temp_recomp {

XbeBootResult XbeBootSession::Start(std::vector<uint8_t> bytes, uint32_t expected_entry,
                                    const XbeBootHost& host, void* context, const xbe::RuntimeImage** active_image) {
    return StartOwned(XbeImageBytes(std::move(bytes)), expected_entry, host, context, active_image);
}

XbeBootResult XbeBootSession::StartOwned(XbeImageBytes bytes, uint32_t expected_entry,
                                         const XbeBootHost& host, void* context, const xbe::RuntimeImage** active_image) {
    if (!host.initialize_memory(context)) return {XbeBootStatus::MemoryUnavailable};

    const bool can_pack_in_place = bytes.CanReuseForPacking();
    std::string error;
    xbe::RuntimeImage candidate;
    if (!candidate.ParseOwned(std::move(bytes), error)) return {XbeBootStatus::InvalidImage, 0, std::move(error)};
    if (candidate.entry != expected_entry) return {XbeBootStatus::WrongEntry, candidate.entry};

    const auto tls = candidate.tls_addr ? std::optional(XbeThreadLocalStorage{
        candidate.tls.data_start, candidate.tls.data_end, candidate.tls.zero_fill}) : std::nullopt;
    const auto entry_thread = PlanXbeEntryThread(candidate.stack_commit, tls);
    if (!entry_thread) return {XbeBootStatus::InvalidThreadLayout};
    host.describe_image(context, candidate);

    const size_t raw_bytes = candidate.RawSize();
    size_t retained_bytes = 0;
    std::span<uint8_t> guest_image;
    const auto reserve = [&](uint32_t base, uint32_t bytes) {
        // Preload layout is validated at this point. Drop the redundant raw
        // pages before making a second resident copy in guest memory.
        if (can_pack_in_place) retained_bytes = candidate.CompactRawStorage();
        guest_image = host.reserve_image(context, base, bytes);
        return guest_image;
    };
    if (!LoadXbePreloads(candidate, xbe::kPreload, reserve, error))
        return {XbeBootStatus::InvalidImage, 0, std::move(error)};
    // Check the original import words before publishing the image or running
    // kernel initialization. Addresses are resolved once the kernel is ready.
    const auto imports = XbeKernelImportTable::Inspect(guest_image, candidate.base, candidate.kernel_thunk);
    if (!imports) return {XbeBootStatus::InvalidImports};

    if (!can_pack_in_place) retained_bytes = candidate.CompactRawStorage();
    image_ = std::move(candidate);
    if (active_image) *active_image = &image_;
    host.publish_image(context, image_, raw_bytes, retained_bytes);
    host.initialize_kernel(context);

    const auto missing = imports->Bind([&](uint32_t ordinal) { return host.resolve_import(context, ordinal); });
    if (!host.prepare_launch(context, missing)) return {XbeBootStatus::LaunchStateFailed};

    const uint32_t status = host.launch_entry(context, image_.entry, entry_thread->stack_bytes, entry_thread->tls_bytes);
    return status ? XbeBootResult{XbeBootStatus::ThreadLaunchFailed, status} : XbeBootResult{XbeBootStatus::Started};
}

} // namespace temp_recomp
