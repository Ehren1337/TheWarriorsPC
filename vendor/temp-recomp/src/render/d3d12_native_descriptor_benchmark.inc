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
// Carried forward from the project's bundled runtime/gpu/d3d12_native_descriptor_benchmark.inc.
// Optional fixed-State comparison of existing descriptor history policies.
// No per-draw timing hooks or policy changes during ordinary rendering.
void D3D12Backend::BenchmarkNativeDescriptors(temp_recomp::NativeRecording&recording,uint32_t first,
    const std::vector<std::shared_ptr<const temp_recomp::TargetSnapshot>>&expected,std::ostream&out){
    struct Row{
        unsigned capacity=0,pair=0,ordinal=0;bool candidate=false,warmup=false;
        double cpu_submit=0,cpu_complete=0,gpu=0;
        uint64_t gpu_begin=0,gpu_end=0,spills=0,submissions=0,shader_misses=0,pso_misses=0;
        uint64_t compared=0,different=0,upload_used=0,arena_capacity=0,srv_slots=0,srv_spills=0,metadata=0;
    };
    std::vector<Row>rows;rows.reserve(44);std::string error;
    const auto initial_capacity=CurrentFrame().capacity;
    temp_recomp::D3D12BatchTimers timers;
    using Clock=std::chrono::steady_clock;
    const auto tracing=[] {
#ifdef TEMP_RECOMP_TRACY
        return bool(TracyIsConnected);
#else
        return false;
#endif
    };
    try{
        if(ext_||g_shader_hooks||PerfTimingOn()||gpu_timers_||tracing()||packed_vertex_constants_||
           srv_history_||use_srv_sources_||!ReuseSrvTables())
            throw std::logic_error("Descriptor comparison requires simple SRV reuse,full constants,and CPU/Tracy timing off");
        if(FAILED(timers.Initialize(dev_.Get(),queue_.Get(),fence_.Get())))throw std::runtime_error("Descriptor GPU timers unavailable");
        // The caller entered with no history. Restoring this exact policy is
        // required even when recording, allocation, timing or pixels fail.
        struct Restore{
            D3D12Backend&backend;
            ~Restore(){backend.srv_history_.reset();backend.srv_table_.Invalidate();}
        }restore{*this};
        for(unsigned capacity:{16u,64u})for(unsigned pair=0;pair<11;++pair)for(unsigned ordinal=0;ordinal<2;++ordinal){
            if(tracing())throw std::runtime_error("Tracy attached during descriptor comparison");
            Row row;row.capacity=capacity;row.pair=pair;row.ordinal=ordinal;row.warmup=pair<3;
            const unsigned measured=pair>=3?pair-3:pair;
            row.candidate=bool(ordinal)^bool(measured%4==1||measured%4==2);
            srv_table_.Invalidate();srv_history_.reset();
            if(row.candidate){
                srv_history_=std::make_unique<temp_recomp::D3D12SrvHistory>(capacity);
                row.metadata=srv_history_->MetadataBytes();
            }
            Clock::time_point begin;
            uint64_t fence_before=0,spills_before=0;size_t shader_before=0,pso_before=0,srv_spills_before=0;
            uint32_t srv_before=0;
            bool query_active=false;unsigned collected=0;
            const uint64_t tag=(capacity==64?22:0)+pair*2+ordinal+1;
            try{
                auto bindings=recording.Record()->Replay(*this,first,[&]{
                    // Target restoration and cache invalidation precede clocks.
                    // Flush resets both policies at an identical list boundary.
                    Flush();fence_before=fence_.Submitted();spills_before=g_perf.overflow;
                    shader_before=shader_bytecode_.VariantCount();pso_before=psos_.size();
                    row.arena_capacity=CurrentFrame().capacity;srv_before=CurrentFrame().srv.used;
                    srv_spills_before=CurrentFrame().srv_spills.size();
                    if(!timers.Begin(cl_.Get(),tag))throw std::runtime_error("Descriptor timer begin rejected");
                    query_active=true;begin=Clock::now();
                },[&]{
                    row.cpu_submit=std::chrono::duration<double,std::milli>(Clock::now()-begin).count();
                    row.spills=g_perf.overflow-spills_before;row.submissions=fence_.Submitted()-fence_before;
                    row.shader_misses=shader_bytecode_.VariantCount()-shader_before;row.pso_misses=psos_.size()-pso_before;
                    row.upload_used=CurrentFrame().used;
                    row.srv_spills=CurrentFrame().srv_spills.size()-srv_spills_before;
                    if(!row.srv_spills&&CurrentFrame().srv.used>=srv_before)row.srv_slots=CurrentFrame().srv.used-srv_before;
                    if(!timers.End(cl_.Get()))throw std::runtime_error("Descriptor timer end rejected");
                    Flush();row.cpu_complete=std::chrono::duration<double,std::milli>(Clock::now()-begin).count();
                    if(!timers.Submitted(fence_.Submitted()))throw std::runtime_error("Descriptor timer fence rejected");
                    const auto hr=timers.Collect([&](const auto&sample){
                        if(sample.tag!=tag)throw std::runtime_error("Descriptor timer tag mismatch");
                        row.gpu=sample.milliseconds;row.gpu_begin=sample.begin;row.gpu_end=sample.end;++collected;
                    });
                    if(hr!=S_OK||collected!=1||timers.Pending()||timers.Dropped())throw std::runtime_error("Descriptor timestamp sample invalid");
                    query_active=false;
                });
                if(tracing())throw std::runtime_error("Tracy attached during descriptor sample");
                for(size_t i=0;i<recording.Targets().size();++i){
                    const auto&t=recording.Targets()[i];auto actual=ExportTarget(bindings[t.handle],t.depth,temp_recomp::TargetSnapshot::DefaultLimit);
                    if(actual->Description()!=expected[i]->Description())throw std::runtime_error("Descriptor target metadata differs");
                    for(unsigned p=0;p<2;++p){const auto&a=actual->Plane(p);const auto&b=expected[i]->Plane(p);
                        if(a.size()!=b.size())throw std::runtime_error("Descriptor target size differs");
                        row.compared+=a.size();for(size_t n=0;n<a.size();++n)row.different+=a[n]!=b[n];
                    }
                }
                rows.push_back(row);
                if(row.different)throw std::runtime_error("Descriptor target pixels differ");
                if(row.warmup&&ordinal==1){Submit(false);ResetFrame();}
            }catch(...){
                if(query_active){timers.End(cl_.Get());Flush();timers.Submitted(fence_.Submitted());timers.Collect([](const auto&){});}
                throw;
            }
        }
    }catch(const std::exception&e){error=e.what();}
    bool complete=error.empty()&&rows.size()==44;
    for(const auto&row:rows)if(!row.warmup&&(row.spills||row.submissions||row.shader_misses||row.pso_misses||row.srv_spills||row.different||!row.compared))complete=false;
    out.precision(12);
    out<<"{\"schema\":1,\"experiment\":\"srv_history\",\"complete\":"<<(complete?"true":"false")<<",\"error\":"<<NativeRecordingJsonString(error)
       <<",\"scope\":\"Identical native-State replay,16/64-table history versus simple reuse; initialization/readbacks excluded;synchronous completion is latency,not game FPS.\""
       <<",\"draws\":"<<recording.Draws()<<",\"operations\":"<<recording.Record()->Operations()<<",\"warmup_pairs_per_capacity\":3,\"measured_pairs_per_capacity\":8"
       <<",\"upload_arena_initial_capacity\":"<<initial_capacity<<",\"normal_resets_between_warmups\":true,\"upload_arena_capacity\":"<<CurrentFrame().capacity
       <<",\"timer_readback_allocation_bytes\":"<<timers.ReadbackAllocationBytes()<<",\"gpu_timestamp_frequency\":"<<timers.Frequency()<<",\"timer_drops\":"<<timers.Dropped()<<",\"samples\":[";
    bool first_row=true;for(const auto&row:rows){if(!first_row)out<<',';first_row=false;
        out<<"{\"capacity\":"<<row.capacity<<",\"pair\":"<<row.pair<<",\"ordinal\":"<<row.ordinal<<",\"candidate\":"<<(row.candidate?"true":"false")<<",\"warmup\":"<<(row.warmup?"true":"false")
           <<",\"cpu_submit_ms\":"<<row.cpu_submit<<",\"cpu_complete_ms\":"<<row.cpu_complete<<",\"gpu_ms\":"<<row.gpu<<",\"gpu_begin\":"<<row.gpu_begin<<",\"gpu_end\":"<<row.gpu_end
           <<",\"upload_spills\":"<<row.spills<<",\"mid_submissions\":"<<row.submissions<<",\"shader_misses\":"<<row.shader_misses<<",\"pso_misses\":"<<row.pso_misses
           <<",\"arena_capacity\":"<<row.arena_capacity<<",\"compared_bytes\":"<<row.compared<<",\"different_bytes\":"<<row.different<<",\"upload_arena_used\":"<<row.upload_used
           <<",\"srv_slots\":"<<row.srv_slots<<",\"srv_spills\":"<<row.srv_spills<<",\"history_metadata_bytes\":"<<row.metadata<<'}';
    }out<<"]}\n";
}
