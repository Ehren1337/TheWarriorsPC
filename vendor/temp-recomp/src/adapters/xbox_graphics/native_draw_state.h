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
// Carried forward from runtime/xdk/native_draw_state.h.
#pragma once
#include <cstring>
#include <optional>
#include <type_traits>
#include "sampler_state.h"
#include "../../render/native_sampler_refresh.h"
#include "pipeline_state.h"
#include "inline_raster_state.h"
#include "fragment_state.h"
#include "inline_fog_state.h"
#include "inline_specular_state.h"
#include "inline_lighting_state.h"
#include "lighting.h"
#include "pixel_key_source.h"
namespace xdk {
// Producer-owned. Publish after deferred source state is refreshed and before
// recording a draw. Consumers only read the captured native fields. Source
// tables remain available for getters and unsupported-program fallback.
class NativeDrawStatePublisher {
    NativeSamplerSource samplers_;
    gpu::SamplerArray sampler_values_{};
    NativePipelineSource pipeline_;
    temp_recomp::NativeSamplerRefresh sampler_refresh_;
    bool pipeline_publication_pending_=true;
    template<class T> static void Publish(gpu::State& state,T& field,const T& value) {
        static_assert(std::is_trivially_copyable_v<T>);
        if(!std::memcmp(&field,&value,sizeof(T)))return;
        std::memcpy(&field,&value,sizeof(T));state.Mark(&field,sizeof(T));
    }
public:
    void CapturePipeline(gpu::State& state,const InlineRasterState* raster=nullptr) {
        pipeline_publication_pending_=true;
        auto key=ReadPipelineKey(state);
        if(raster)raster->ApplyTo(key);
        Publish(state,state.pipeline,pipeline_.CaptureKey(key));
    }
    // Call after replacing the producer's State. Retain decoded keys and
    // values so republishing a prior key preserves its original FP results.
    void InvalidatePublication() noexcept {
        sampler_refresh_.Invalidate();
        pipeline_publication_pending_=true;
    }

    // Some source setters publish the raw word before SyncDeferred, so a
    // later comparison of the title and host copies cannot see that change.
    void SamplerStageChanged(unsigned stage) noexcept { sampler_refresh_.Mark(uint8_t(1u<<stage)); }

    void CaptureOwned(gpu::State& state,uint8_t refreshed,
                      const InlineRasterState* raster=nullptr,const InlineFogState* fog=nullptr,
                      const InlineSpecularState* specular=nullptr,
                      const InlineBumpEnvironment* bump=nullptr,
                      std::optional<uint8_t> alpha_kill = {},
                      const InlineLightingState* lighting=nullptr) {
        const auto shadow=state.rs[gpu::kRsShadowFunc];
        const uint8_t stages=sampler_refresh_.Required(refreshed,shadow);
        if(stages){
            const bool decoded=samplers_.CaptureSource(state,sampler_values_,stages);
            if(decoded||sampler_refresh_.NeedsPublication())Publish(state,state.samplers,sampler_values_);
        }
        sampler_refresh_.Accept(shadow);
        auto key=ReadPipelineKey(state);
        if(raster)raster->ApplyTo(key);
        const bool pipeline_changed=pipeline_.RefreshKey(key);
        if(pipeline_changed||pipeline_publication_pending_)
            Publish(state,state.pipeline,pipeline_.Prepared());
        pipeline_publication_pending_=false;
        CaptureOtherFields(state,fog,specular,bump,alpha_kill,lighting);
    }

    // Arbitrary snapshots can contain replaced native fields. Preserve the
    // full comparison for callers without exclusive publication ownership.
    void Capture(gpu::State& state,const InlineRasterState* raster=nullptr,
                 const InlineFogState* fog=nullptr,const InlineSpecularState* specular=nullptr) {
        InvalidatePublication();
        samplers_.Capture(state,nullptr,sampler_values_);
        Publish(state,state.samplers,sampler_values_);
        CapturePipeline(state,raster);
        CaptureOtherFields(state,fog,specular);
    }

private:
    void CaptureOtherFields(gpu::State& state,const InlineFogState* fog,
                            const InlineSpecularState* specular, const InlineBumpEnvironment* bump = nullptr,
                            std::optional<uint8_t> alpha_kill = {},
                            const InlineLightingState* lighting = nullptr) {
        Publish(state,state.pipeline_dynamic,pipeline_.Dynamic(state));
        auto fragment = ReadFragmentState(state, bump);
        if (fog) fragment = fog->Apply(fragment);
        if(specular)fragment=specular->Apply(fragment);
        Publish(state,state.fragment,fragment);
        if(!gpu::UsesProgrammableVertexShader(state)) {
            auto vertex=ReadFixedVertexControls(state);
            if(lighting)vertex=lighting->Apply(vertex);
            Publish(state,state.fixed_vertex,vertex);
        }
        auto pixel = ReadPixelControls(state);
        if (alpha_kill) pixel.alpha_kill_mask = *alpha_kill;
        Publish(state,state.pixel_controls,pixel);
    }
};
} // namespace xdk
