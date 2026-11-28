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
// Carried forward from the project's bundled runtime/gpu/d3d12_native_replay_benchmark.inc.
// Optional fixed-State experiment. Ordinary rendering never enters this path.
void D3D12Backend::BenchmarkNativeRecording(temp_recomp::NativeRecording&recording,uint32_t first,
    const std::vector<std::shared_ptr<const temp_recomp::TargetSnapshot>>&expected,std::ostream&out){
    if(const char*policy=std::getenv("TEMP_RECOMP_NATIVE_REPLAY_POLICY");policy&&*policy){
        if(std::strcmp(policy,"history"))throw std::invalid_argument("TEMP_RECOMP_NATIVE_REPLAY_POLICY must be history or unset");
        BenchmarkNativeDescriptors(recording,first,expected,out);return;
    }
    struct Row{unsigned pair,ordinal;bool packed,warmup;double cpu_submit=0,cpu_complete=0,gpu=0;uint64_t gpu_begin=0,gpu_end=0,spills=0,submissions=0,shader_misses=0,pso_misses=0,compared=0,different=0,upload_used=0,arena_capacity=0;};
    std::vector<Row>rows;rows.reserve(22);std::string error;const auto initial_capacity=CurrentFrame().capacity;
    temp_recomp::D3D12BatchTimers timers;
    using Clock=std::chrono::steady_clock;
    const auto tracing=[] {
#ifdef TEMP_RECOMP_TRACY
        return bool(TracyIsConnected);
#else
        return false;
#endif
    };
    struct Restore{bool&value;bool saved;~Restore(){value=saved;}}restore{full_vertex_constant_reference_,full_vertex_constant_reference_};
    try{
        if(!packed_vertex_constants_||ext_||g_shader_hooks||PerfTimingOn()||gpu_timers_||tracing())
            throw std::logic_error("Replay benchmark requires packing support,unextended shaders,and CPU/Tracy timing off");
        if(FAILED(timers.Initialize(dev_.Get(),queue_.Get(),fence_.Get())))throw std::runtime_error("Replay GPU timers unavailable");
        for(unsigned pair=0;pair<11;++pair)for(unsigned ordinal=0;ordinal<2;++ordinal){
            // Three warm-up pairs, then eight measured pairs. AB/BA/BA/AB
            // order balances position without selecting favourable samples.
            if(tracing())throw std::runtime_error("Tracy attached during replay benchmark");
            Row row;row.pair=pair;row.ordinal=ordinal;row.warmup=pair<3;
            const unsigned measured=pair>=3?pair-3:pair;
            const bool reverse=(measured%4==1||measured%4==2);
            row.packed=bool(ordinal)^reverse;
            full_vertex_constant_reference_=!row.packed;
            Clock::time_point begin;uint64_t fence_before=0,spills_before=0;size_t shader_before=0,pso_before=0;
            bool query_active=false;unsigned collected=0;const uint64_t tag=pair*2+ordinal+1;
            try{
                auto bindings=recording.Record()->Replay(*this,first,[&]{
                    // Snapshot restoration/allocation and its GPU work are not
                    // counted as recorded frame operations. No arena resizing.
                    Flush();fence_before=fence_.Submitted();spills_before=g_perf.overflow;
                    shader_before=shader_bytecode_.VariantCount();pso_before=psos_.size();row.arena_capacity=CurrentFrame().capacity;
                    if(!timers.Begin(cl_.Get(),tag))throw std::runtime_error("Replay timer begin rejected");
                    query_active=true;begin=Clock::now();
                },[&]{
                    const auto submitted=Clock::now();
                    row.cpu_submit=std::chrono::duration<double,std::milli>(submitted-begin).count();
                    row.spills=g_perf.overflow-spills_before;row.submissions=fence_.Submitted()-fence_before;
                    row.shader_misses=shader_bytecode_.VariantCount()-shader_before;row.pso_misses=psos_.size()-pso_before;
                    row.upload_used=CurrentFrame().used;
                    if(!timers.End(cl_.Get()))throw std::runtime_error("Replay timer end rejected");
                    Flush();
                    row.cpu_complete=std::chrono::duration<double,std::milli>(Clock::now()-begin).count();
                    if(!timers.Submitted(fence_.Submitted()))throw std::runtime_error("Replay timer fence rejected");
                    const auto hr=timers.Collect([&](const auto&sample){if(sample.tag!=tag)throw std::runtime_error("Replay timer tag mismatch");row.gpu=sample.milliseconds;row.gpu_begin=sample.begin;row.gpu_end=sample.end;++collected;});
                    if(hr!=S_OK||collected!=1||timers.Pending()||timers.Dropped())throw std::runtime_error("Replay timer missing or invalid sample");
                    query_active=false;
                });
                if(tracing())throw std::runtime_error("Tracy attached during replay sample");
                // Every sample is checked. These readbacks are outside all
                // recorded timings and never modify live game targets.
                for(size_t i=0;i<recording.Targets().size();++i){const auto&t=recording.Targets()[i];auto actual=ExportTarget(bindings[t.handle],t.depth,temp_recomp::TargetSnapshot::DefaultLimit);
                    if(actual->Description()!=expected[i]->Description())throw std::runtime_error("Benchmark target metadata differs");
                    for(unsigned p=0;p<2;++p){const auto&a=actual->Plane(p);const auto&b=expected[i]->Plane(p);if(a.size()!=b.size())throw std::runtime_error("Benchmark target size differs");row.compared+=a.size();for(size_t n=0;n<a.size();++n)row.different+=a[n]!=b[n];}
                }
                rows.push_back(row);
                if(row.different)throw std::runtime_error("Benchmark target pixels differ");
                // Let ordinary completed-frame retirement honor any adaptive
                // growth requested by warm-up. No budget override or resizing
                // inside a measured pair. Both variants use the same arena.
                if(row.warmup&&ordinal==1){Submit(false);ResetFrame();}

            }catch(...){
                // Retire query references before timer objects leave scope,
                // including a failed replay between its begin/end callbacks.
                if(query_active){timers.End(cl_.Get());Flush();timers.Submitted(fence_.Submitted());timers.Collect([](const auto&){});}
                throw;
            }
        }
    }catch(const std::exception&e){error=e.what();}
    bool complete=error.empty()&&rows.size()==22;
    for(const auto&row:rows)if(!row.warmup&&(row.spills||row.submissions||row.shader_misses||row.pso_misses||row.different||!row.compared))complete=false;
    out.precision(12);
    out<<"{\"schema\":1,\"complete\":"<<(complete?"true":"false")<<",\"error\":"<<NativeRecordingJsonString(error)
       <<",\"scope\":\"Fixed native-State replay dispatch and frame operations; initialization/readback excluded; synchronous completion is latency,not game FPS.\""
       <<",\"draws\":"<<recording.Draws()<<",\"operations\":"<<recording.Record()->Operations()<<",\"warmup_pairs\":3,\"measured_pairs\":8"
       <<",\"upload_arena_initial_capacity\":"<<initial_capacity<<",\"normal_resets_between_warmups\":true,\"upload_arena_capacity\":"<<CurrentFrame().capacity<<",\"timer_readback_allocation_bytes\":"<<timers.ReadbackAllocationBytes()<<",\"gpu_timestamp_frequency\":"<<timers.Frequency()<<",\"timer_drops\":"<<timers.Dropped()<<",\"samples\":[";
    bool first_row=true;for(const auto&row:rows){if(!first_row)out<<',';first_row=false;
        out<<"{\"pair\":"<<row.pair<<",\"ordinal\":"<<row.ordinal<<",\"packed\":"<<(row.packed?"true":"false")<<",\"warmup\":"<<(row.warmup?"true":"false")
           <<",\"cpu_submit_ms\":"<<row.cpu_submit<<",\"cpu_complete_ms\":"<<row.cpu_complete<<",\"gpu_ms\":"<<row.gpu<<",\"gpu_begin\":"<<row.gpu_begin<<",\"gpu_end\":"<<row.gpu_end<<",\"upload_spills\":"<<row.spills
           <<",\"mid_submissions\":"<<row.submissions<<",\"shader_misses\":"<<row.shader_misses<<",\"pso_misses\":"<<row.pso_misses
           <<",\"arena_capacity\":"<<row.arena_capacity<<",\"compared_bytes\":"<<row.compared<<",\"different_bytes\":"<<row.different<<",\"upload_arena_used\":"<<row.upload_used<<'}';
    }out<<"]}\n";
}
