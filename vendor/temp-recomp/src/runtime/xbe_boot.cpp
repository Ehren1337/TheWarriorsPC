#include "xbe_boot.h"

#include "guest_thread_stack.h"
#include "xbe_preload.h"

namespace temp_recomp {

XbeBootResult XbeBootSession::Start(std::vector<uint8_t> bytes, uint32_t expected_entry,
                                    const XbeBootHost& host, void* context, const xbe::RuntimeImage** active_image) {
    if (!host.initialize_memory(context)) return {XbeBootStatus::MemoryUnavailable};

    std::string error;
    if (!image_.Parse(std::move(bytes), error)) return {XbeBootStatus::InvalidImage, 0, std::move(error)};
    if (image_.entry != expected_entry) return {XbeBootStatus::WrongEntry, image_.entry};

    const auto tls = image_.tls_addr ? std::optional(XbeThreadLocalStorage{
        image_.tls.data_start, image_.tls.data_end, image_.tls.zero_fill}) : std::nullopt;
    const auto entry_thread = PlanXbeEntryThread(image_.stack_commit, tls);
    if (!entry_thread) return {XbeBootStatus::InvalidThreadLayout};
    host.describe_image(context, image_);

    std::span<uint8_t> guest_image;
    const auto reserve = [&](uint32_t base, uint32_t bytes) {
        guest_image = host.reserve_image(context, base, bytes);
        return guest_image;
    };
    if (!LoadXbePreloads(image_, xbe::kPreload, reserve, error))
        return {XbeBootStatus::InvalidImage, 0, std::move(error)};
    const size_t raw_bytes = image_.RawSize();
    const size_t retained_bytes = image_.CompactRawStorage();
    if (active_image) *active_image = &image_;
    host.publish_image(context, image_, raw_bytes, retained_bytes);
    host.initialize_kernel(context);

    const auto missing = BindXbeKernelImports(guest_image, image_.base, image_.kernel_thunk,
        [&](uint32_t ordinal) { return host.resolve_import(context, ordinal); });
    if (!missing) return {XbeBootStatus::InvalidImports};
    if (!host.prepare_launch(context, *missing)) return {XbeBootStatus::LaunchStateFailed};

    const uint32_t status = host.launch_entry(context, image_.entry, entry_thread->stack_bytes, entry_thread->tls_bytes);
    return status ? XbeBootResult{XbeBootStatus::ThreadLaunchFailed, status} : XbeBootResult{XbeBootStatus::Started};
}

} // namespace temp_recomp
