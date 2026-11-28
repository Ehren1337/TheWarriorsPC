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
// Carried forward from the project's bundled runtime/gpu/d3d12_native_recording.inc.
namespace {
std::string NativeRecordingJsonString(const std::string&value){std::string out="\"";const char*hex="0123456789abcdef";for(unsigned char c:value){if(c=='"'||c=='\\'){out+='\\';out+=char(c);}else if(c<32){out+="\\u00";out+=hex[c>>4];out+=hex[c&15];}else out+=char(c);}return out+'"';}
}
#include "d3d12_native_descriptor_benchmark.inc"
#include "d3d12_native_replay_benchmark.inc"
void D3D12Backend::BeginNativeRecording(size_t limit){
    if(native_recording_||!SupportsTargetSnapshots()||sampler_source_||pipeline_source_||fragment_source_||fixed_vertex_source_||pixel_source_||cap_)throw std::logic_error("Native recording requires an idle direct-native state consumer");
    FlushStripBatch();
    auto target=[this](const Surface&s,bool depth){ValidateNativeSurface(s,true,depth);auto*t=FindTarget(s,depth);if(!t)t=EnsureTarget(s,depth);if(!t)throw std::runtime_error("Native recording target unavailable");Surface only;only.native={t->data,t->gw,t->gh,0};only.storage.depth_format=NativeDepthFormat(t->depth_storage);return temp_recomp::RecordingTargetInfo{only,depth,reinterpret_cast<uintptr_t>(t->res.Get())};};
    auto image=[this](const ImageView&v)->std::optional<temp_recomp::RecordingTargetInfo>{const auto&d=v.description;auto it=targets_.find(SizedTargetKey(v.identity,d.shadow!=0,d.width,d.height));if(it==targets_.end()||(d.flags&ImageCube)||d.depth!=1||ImageCompressed(d.format))return {};auto&t=it->second;Surface only;only.native={t.data,t.gw,t.gh,0};only.storage.depth_format=NativeDepthFormat(t.depth_storage);return temp_recomp::RecordingTargetInfo{only,t.depth,reinterpret_cast<uintptr_t>(t.res.Get())};};
    std::pair<VisibilityReport,uint32_t>boundary{};
    if(visibility_reports_.Active()){Flush();boundary=visibility_reports_.CaptureBoundary(fence_->GetCompletedValue());}
    visibility_reports_.BeginCapture();
    try{native_recording_=std::make_unique<temp_recomp::NativeRecording>(*this,std::move(target),std::move(image),limit);if(boundary.first.value)native_recording_->VisibilityContinued(boundary.first.value,boundary.second);}catch(...){visibility_reports_.EndCapture();throw;}
}
std::unique_ptr<temp_recomp::NativeRecording> D3D12Backend::EndNativeRecording(const Surface&front){
    if(!native_recording_)throw std::logic_error("No native recording is active");if(SurfaceBound(front))native_recording_->ObserveOutput(front);
    if(native_recording_->VisibilityActive()&&!native_recording_->Failed()){
        {temp_recomp::NativeRecording::InternalScope internal(native_recording_.get());Flush();}
        const auto boundary=visibility_reports_.CaptureBoundary(fence_->GetCompletedValue());native_recording_->VisibilityBoundaryEnded(boundary.first.value,boundary.second);
    }
    visibility_reports_.Collect(fence_->GetCompletedValue());native_recording_->Seal();visibility_reports_.EndCapture();return std::move(native_recording_);
}
void D3D12Backend::NativeRecordedUpload(Target&t){Surface only;only.native={t.data,t.gw,t.gh,0};only.storage.depth_format=NativeDepthFormat(t.depth_storage);native_recording_->Uploaded(only,t.depth);}
NativeRecordingCheck D3D12Backend::VerifyNativeRecording(temp_recomp::NativeRecording&recording,std::ostream*benchmark){
    NativeRecordingCheck result;if(recording.Failed())throw std::runtime_error(recording.Error().empty()?"Native recording failed":recording.Error());
    // Reserve disjoint CPU-image and replay-target identities before any replay
    // call. Never overwrite a live game's resource just to obtain a comparison.
    for(const auto&image:recording.Images()){const auto id=image->View().identity;for(const auto&[key,target]:targets_)if(target.data==id)throw std::runtime_error("Recorded CPU image aliases a live GPU target");for(const auto&[key,texture]:textures_)if(uint32_t(key)==id)throw std::runtime_error("Recorded CPU image aliases a live texture");}
    uint32_t first=0xe0000000;bool found=false;
    for(unsigned attempt=0;attempt<256&&!found;++attempt){found=true;for(const auto&[key,target]:targets_)if(target.data>=first&&uint64_t(target.data)-first<recording.Targets().size())found=false;for(const auto&[key,texture]:textures_)if(uint32_t(key)>=first&&uint64_t(uint32_t(key))-first<recording.Targets().size())found=false;if(!found)first+=0x10000;}
    if(!found)throw std::runtime_error("No disjoint native replay identity range");std::vector<std::shared_ptr<const temp_recomp::TargetSnapshot>>expected;
    for(const auto&target:recording.Targets())expected.push_back(ExportTarget(target.surface,target.depth,temp_recomp::TargetSnapshot::DefaultLimit));
    std::vector<Surface>bindings;
    auto clean=[&]{Flush();for(auto it=targets_.begin();it!=targets_.end();){if(it->second.data>=first&&uint64_t(it->second.data)-first<recording.Targets().size()){auto erase=it++;ReleaseTarget(erase);}else ++it;}
        for(const auto&image:recording.Images())for(auto it=textures_.begin();it!=textures_.end();){if(uint32_t(it->first)==image->View().identity){if(it->second.res)CurrentFrame().garbage.push_back(it->second.res);it=textures_.erase(it);}else ++it;}
        for(size_t i=0;i<recording.Targets().size();++i)target_usage_.Forget(first+uint32_t(i));bound_rt_=bound_ds_=draw_rt_=draw_ds_=nullptr;InvalidateSrvTables();Flush();};
    // Replay through the ordinary full bank, even when original game draws
    // used packing. This checks different upload layouts on identical State.
    struct RestorePacking{bool&value;bool saved;~RestorePacking(){value=saved;}} restore_packing{full_vertex_constant_reference_,full_vertex_constant_reference_};
    full_vertex_constant_reference_=true;
    auto suspended=visibility_reports_.SuspendCapture(OrderedList());if(suspended.value)device_work_dirty_=true;
    auto restore_query=[&]{if(suspended.value){visibility_reports_.ResumeCapture(suspended,OrderedList(),fence_->GetCompletedValue(),[&](uint64_t value){WaitFence(value,GpuWaitReason::DeviceFence);});suspended={};device_work_dirty_=true;}};
    try{if(suspended.value)Flush();bindings=recording.Record()->Replay(*this,first);
        auto compare=[&](const temp_recomp::TargetSnapshot&a,const temp_recomp::TargetSnapshot&b,bool original){if(a.Description()!=b.Description())throw std::runtime_error("Native replay target metadata differs");for(unsigned p=0;p<2;++p){if(a.Plane(p).size()!=b.Plane(p).size())throw std::runtime_error("Native replay target plane size differs");for(size_t i=0;i<a.Plane(p).size();++i)if(a.Plane(p)[i]!=b.Plane(p)[i]){if(original)++result.original_different_bytes;else ++result.different_bytes;}if(!original)result.compared_bytes+=a.Plane(p).size();}};
        for(size_t i=0;i<recording.Targets().size();++i){const auto&t=recording.Targets()[i];auto actual=ExportTarget(bindings[t.handle],t.depth,temp_recomp::TargetSnapshot::DefaultLimit);compare(*expected[i],*actual,false);++result.targets;}
        if(benchmark)BenchmarkNativeRecording(recording,first,expected,*benchmark);
        for(size_t i=0;i<recording.Targets().size();++i){const auto&t=recording.Targets()[i];auto original=ExportTarget(t.surface,t.depth,temp_recomp::TargetSnapshot::DefaultLimit);compare(*expected[i],*original,true);}
        clean();
    }catch(...){try{clean();}catch(...){restore_query();throw;}restore_query();throw;}
    restore_query();
    result.same=!result.different_bytes&&!result.original_different_bytes;
    if(const char*save=std::getenv("TEMP_RECOMP_NATIVE_RECORD_SAVE");save&&*save){
        if(std::strcmp(save,"1")||!native_record_control_)throw std::invalid_argument("Frame saving requires the explicit recording directory and value1");
        if(!result.same)throw std::runtime_error("Refusing to save a frame that failed exact replay");
        temp_recomp::RenderArchive::Save(native_record_control_->directory/"frame.trframe",*recording.Record(),expected);
    }
    return result;
}
void D3D12Backend::ConfigureNativeRecording(){
    if(const char*history=std::getenv("TEMP_RECOMP_DRAW_STATE_HISTORY_DIR");history&&*history){
        if(UsesSourceStateTables())throw std::invalid_argument("Draw history requires native state inputs");
        draw_history_.Configure(std::filesystem::absolute(history));
    }
    const char*value=std::getenv("TEMP_RECOMP_NATIVE_RECORD_DIR");if(!value||!*value)return;auto control=std::make_unique<NativeRecordingControl>();control->directory=std::filesystem::absolute(value);
    if(!std::filesystem::is_directory(control->directory)||std::filesystem::exists(control->directory/"result.json")||std::filesystem::exists(control->directory/"started.json")||std::filesystem::exists(control->directory/"vertex-constants.json")||std::filesystem::exists(control->directory/"vertex-constants.json.tmp")||std::filesystem::exists(control->directory/"replay-benchmark.json")||std::filesystem::exists(control->directory/"frame.trframe")||std::filesystem::exists(control->directory/"frame.trframe.tmp")||std::filesystem::exists(control->directory/"replay-benchmark.json.tmp"))throw std::invalid_argument("Native recording requires an existing unused directory");native_record_control_=std::move(control);
}
void D3D12Backend::PollNativeRecording(){
    if(native_record_control_->started)return;if(!std::filesystem::exists(native_record_control_->directory/"capture.request"))return;
    BeginNativeRecording(temp_recomp::RenderRecord::DefaultLimit);native_record_control_->started=true;std::ofstream status(native_record_control_->directory/"started.json",std::ios::binary);status<<"{\"recording\":true,\"frame\":"<<frame_<<"}\n";LOGR("native recording: capturing next target-command frame");
}
void D3D12Backend::FinishNativeRecording(const Surface&front){
    auto recording=EndNativeRecording(front);NativeRecordingCheck check;std::string error=recording->Error();
    const char*bench_value=std::getenv("TEMP_RECOMP_NATIVE_RECORD_BENCH");const bool bench=bench_value&&bench_value[0]=='1'&&!bench_value[1];
    const auto bench_path=native_record_control_->directory/"replay-benchmark.json",bench_temporary=native_record_control_->directory/"replay-benchmark.json.tmp";std::ofstream bench_out;
    if(bench){if(std::filesystem::exists(bench_path)||std::filesystem::exists(bench_temporary))throw std::runtime_error("Replay benchmark report already exists");bench_out.open(bench_temporary,std::ios::binary);if(!bench_out)throw std::runtime_error("Replay benchmark output unavailable");}
    try{if(!recording->Failed())check=VerifyNativeRecording(*recording,bench?&bench_out:nullptr);}catch(const std::exception&e){error=e.what();}
    if(bench){if(bench_out.tellp()==std::streampos(0))bench_out<<"{\"complete\":false,\"error\":\"Verification failed before benchmark\"}\n";bench_out.close();if(!bench_out)throw std::runtime_error("Replay benchmark write failed");std::filesystem::rename(bench_temporary,bench_path);}
    const bool success=error.empty()&&!recording->Failed()&&check.same;const auto root=native_record_control_->directory;const auto path=root/"result.json",temporary=root/"result.json.tmp";if(std::filesystem::exists(path)||std::filesystem::exists(temporary))throw std::runtime_error("Native recording report already exists");
    const auto usage=root/"vertex-constants.json",usage_temporary=root/"vertex-constants.json.tmp";
    if(std::filesystem::exists(usage)||std::filesystem::exists(usage_temporary))throw std::runtime_error("Native vertex-constant report already exists");
    std::ofstream usage_out(usage_temporary,std::ios::binary);recording->WriteVertexConstantUsage(usage_out,ext_!=nullptr);usage_out.close();
    if(!usage_out)throw std::runtime_error("Native vertex-constant report write failed");std::filesystem::rename(usage_temporary,usage);
    std::ofstream out(temporary,std::ios::binary);out<<"{\"schema\":1,\"complete\":"<<(success?"true":"false")<<",\"target_stream_only\":true,\"presentation_captured\":false,\"error\":"<<NativeRecordingJsonString(error)<<",\"frame\":"<<frame_<<",\"draws\":"<<recording->Draws()<<",\"clears\":"<<recording->Clears()<<",\"gpu_copies\":"<<recording->Copies()<<",\"target_uploads\":"<<recording->Updates()<<",\"unique_cpu_images\":"<<recording->Images().size()<<",\"visibility_queries\":"<<recording->Record()->VisibilityQueries()<<",\"visibility_observations\":"<<recording->Record()->VisibilityObservations()<<",\"visibility_deferred\":"<<recording->Record()->DeferredVisibility()<<",\"visibility_count_checks\":"<<recording->Record()->VisibilityCountChecks()<<",\"visibility_begin_fragments\":"<<recording->Record()->VisibilityBeginFragments()<<",\"visibility_end_fragments\":"<<recording->Record()->VisibilityEndFragments()<<",\"recorded_flushes\":"<<recording->Record()->Flushes()<<",\"operations\":"<<recording->Record()->Operations()<<",\"retained_bytes\":"<<recording->Record()->Bytes()<<",\"target_count\":"<<check.targets<<",\"compared_bytes\":"<<check.compared_bytes<<",\"different_bytes\":"<<check.different_bytes<<",\"original_different_bytes\":"<<check.original_different_bytes<<",\"vertex_constant_upload_bytes\":"<<recording->VertexUploadBytes()<<",\"vertex_constant_upload_aligned_bytes\":"<<recording->VertexUploadAlignedBytes()<<",\"vertex_constant_upload_calls\":"<<recording->VertexUploadCalls()<<",\"full_bank_reference_replay\":true,\"vertex_constant_usage_file\":\"vertex-constants.json\",\"replay_benchmark_file\":"<<NativeRecordingJsonString(bench?"replay-benchmark.json":"")<<"}\n";out.close();if(!out)throw std::runtime_error("Native recording report write failed");std::filesystem::rename(temporary,path);native_record_control_->finished=true;
    LOGR("native recording: %s, draws %llu targets %llu bytes %llu different %llu original_different %llu%s%s",success?"verified":"failed",(unsigned long long)recording->Draws(),(unsigned long long)check.targets,(unsigned long long)check.compared_bytes,(unsigned long long)check.different_bytes,(unsigned long long)check.original_different_bytes,error.empty()?"":": ",error.c_str());
}
