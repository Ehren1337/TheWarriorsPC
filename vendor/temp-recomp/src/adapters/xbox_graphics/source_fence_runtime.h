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
// Carried forward from runtime/xdk/source_fence_state.inc.
#pragma once

#include "source_fence_storage.h"
#include "../../render/native_source_fence_timeline.h"
#include "../../render/queue_capture_scope.h"

#include <cstring>
#include <utility>

namespace temp_recomp {

// Called by the serialized producer. Complete only the visibility prefix
// required by this marker, whether the publisher is local or external.
template<class Visibility, class Backend, class Publish>
void CompleteSourceFencePublication(const xdk::SourcePublicationDependency& dependency,
                                    Visibility& visibility, const Backend& backend, Publish publish) {
    if (visibility.OwnsPublication(dependency)) {
        if (!backend) throw std::logic_error("Visibility publication without native backend");
        visibility.DrainPublication(dependency, *backend, publish);
    }
    dependency.Wait();
}

template<class ReadDevice, class WriteGuest>
void PublishSourceFencePassed(const xdk::SourceFenceCpuLayout& layout, uint32_t report,
                              const xdk::SourceFenceTimeline& timeline, ReadDevice read, WriteGuest write) {
    if (!report || read(layout.report) != report)
        throw std::logic_error("Source fence report identity changed");
    write(report, timeline.Passed());
}

template<class Backend, class PollVisibility, class Publish>
void PollSourceFenceRuntime(uint32_t report, xdk::SourceFenceTimeline& timeline,
                            const Backend& backend, PollVisibility poll_visibility, Publish publish) {
    if (!report) return;
    if (!backend || !backend->SupportsGpuWorkMarkers())
        throw std::logic_error("Native source fence backend unavailable");
    poll_visibility();
    timeline.Poll(*backend);
    publish();
}

template<class Backend, class Walk, class Poll, class ReadDevice, class ReadLayout,
         class Insert, class Service, class Publish>
void WaitSourceFenceRuntime(uint32_t stamp, uint32_t time_field, uint32_t report,
                            xdk::SourceFenceTimeline& timeline, const Backend& backend,
                            Walk walk, Poll poll, ReadDevice read, ReadLayout get_layout,
                            Insert insert, Service service, Publish publish) {
    if (!report || !backend) throw std::logic_error("Source fence wait before device initialization");
    walk();
    // The ordinary walker polled already. Reobserve after the optional capture.
    if (queue_capture_sink.load(std::memory_order_relaxed)) poll();
    if (!xdk::SourceFenceTimeline::Pending(stamp, read(time_field), timeline.Passed())) return;
    const auto layout = get_layout();
    if (layout.wait_callback != UINT32_MAX && read(layout.wait_callback))
        throw std::logic_error("Source wait callback contract requires native support");

    if (stamp == read(time_field)) {
        // The original writer can submit work after the walker's poll.
        insert();
        timeline.Wait(stamp, read(time_field), *backend, service);
    } else {
        timeline.WaitAfterPoll(stamp, read(time_field), *backend, service);
    }
    publish();
}

template<class Backend, class Walk, class DrainVisibility, class Service, class ReleaseReturns>
void ReleaseSourceFenceRuntime(uint32_t& report, uint32_t& segments, xdk::SourceFenceTimeline& timeline,
                               const Backend& backend, Walk walk, DrainVisibility drain_visibility,
                               Service service, ReleaseReturns release_returns) {
    if (report) {
        walk();
        drain_visibility();
        timeline.Drain(*backend, service);
        mem::FreeContiguous(report);
    }
    release_returns();
    if (segments) mem::FreeSystem(segments);
    report = segments = 0;
    timeline.Reset();
}

template<class Backend, class MapGuest, class WriteDevice, class WriteGuest>
void AdoptSourceFenceStorage(const xdk::SourceFenceCpuLayout& layout, uint32_t time_field,
                             uint32_t scratch, uint32_t scratch_size, const Backend& backend,
                             PendingSourceFenceStorage& storage, uint32_t& report, uint32_t& segments,
                             xdk::SourceFenceTimeline& timeline, MapGuest map,
                             WriteDevice set_device, WriteGuest write) {
    if (!backend || !backend->SupportsGpuWorkMarkers())
        throw std::logic_error("Required native source-fence backend unavailable");
    if (report) throw std::logic_error("Source fence initialization without retirement");
    if (!storage.report || bool(storage.segments) == layout.embedded_rings)
        throw std::logic_error("Incomplete native source fence storage");

    report = std::exchange(storage.report, 0);
    segments = std::exchange(storage.segments, 0);
    timeline.Reset();
    std::memset(map(report), 0, PendingSourceFenceStorage::ReportBytes);
    if (segments) std::memset(map(segments), 0, PendingSourceFenceStorage::SegmentBytes);
    // These are CPU compatibility records. Only a real completed marker can
    // advance the source report after initialization.
    xdk::InitializeSourceFenceCpuState(layout, time_field, report, segments,
                                       scratch, scratch_size, set_device, write);
}

} // namespace temp_recomp
