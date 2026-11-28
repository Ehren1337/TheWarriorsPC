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
// Carried forward from the project's bundled runtime/gpu/native_draw_history.h.
// Explicit diagnostic only: retain CPU-visible draw inputs before a trigger.
// No GPU readback, queue flush, source writes, replay or rendering-policy changes.
#pragma once
#include "vertex_assembly.h"
#include "state_input_capture.h"
#include "native_shader_state.h"
#include <chrono>
#include <bit>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>

namespace gpu {
class NativeDrawHistory {
    static constexpr size_t FrameLimit=32u<<20, RetainedLimit=192u<<20, ShaderLimit=16u<<20;
    struct Frame {uint64_t number=0,begin=0,end=0;uint32_t draws=0,omitted=0;std::vector<uint8_t> bytes;};
    std::filesystem::path directory_;
    bool enabled_=false;
    Frame current_;
    std::deque<Frame> frames_;
    size_t retained_=0,shader_bytes_=0;
    std::map<std::string,std::string> shaders_;
    temp_recomp::archive_detail::Writer values_{32768},references_{8192},geometry_{16384};
    static uint64_t Clock(){return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();}
    static void Word(std::vector<uint8_t>& out,uint32_t v){for(unsigned n=0;n<4;++n)out.push_back(uint8_t(v>>(n*8)));}
    static void Long(std::vector<uint8_t>& out,uint64_t v){Word(out,uint32_t(v));Word(out,uint32_t(v>>32));}
    static void Raw(std::vector<uint8_t>&out,const void*data,size_t bytes){if(bytes){const auto*p=static_cast<const uint8_t*>(data);out.insert(out.end(),p,p+bytes);}}
    static void File(const std::filesystem::path&path,std::span<const uint8_t>bytes){
        std::ofstream f(path,std::ios::binary);f.write(reinterpret_cast<const char*>(bytes.data()),std::streamsize(bytes.size()));f.close();if(!f)throw std::runtime_error("Draw history write failed");
    }
    void Failure()noexcept{
        enabled_=false;frames_.clear();current_={};shaders_.clear();
        try{std::ofstream out(directory_/"result.json");out<<"{\"complete\":false,\"scope\":\"Draw-state observation failed;not renderer evidence\"}\n";}catch(...){}
    }
    void Geometry(const Assembled&a,uint32_t primitive,uint32_t count){
        // Each draw is an independent payload. A cleared writer must not reuse
        // archive blob references from an earlier draw. Schema2 uses literals.
        auto&w=geometry_;w.bytes.clear();w.version=2;
        w(uint32_t(2),primitive,count,a.vertex_count,a.index_count,a.draw_count,uint32_t(a.topology),a.strip,a.pretransformed,a.native_fetch,a.regs,a.decode,a.base_vertex);
        if(!a.native_fetch){const size_t n=std::min<size_t>(a.vertices.size(),4u*std::popcount(a.regs)*4u);w.Blob({reinterpret_cast<const uint8_t*>(a.vertices.data()),n*sizeof(float)});return;}
        w.Count(std::popcount(a.regs));
        for(unsigned r=0;r<16;++r)if(a.regs>>r&1){const auto&e=a.elements[r];w(r,e.format,e.buffer,e.offset);}
        const auto buffers=std::min<uint32_t>(a.buffer_count,uint32_t(a.buffers.size()));w(buffers);
        for(unsigned b=0;b<buffers;++b)w(a.buffers[b].stride,a.buffers[b].bytes);
        const unsigned submitted=std::min(4u,a.index_count?a.index_count:a.draw_count);w(submitted);
        for(unsigned v=0;v<submitted;++v){
            int64_t index=v;bool available=true;
            if(a.index_count){uint32_t raw=0;const unsigned bytes=a.index16?2:4;if(!a.index_src)available=false;else{std::memcpy(&raw,static_cast<const uint8_t*>(a.index_src)+size_t(v)*bytes,bytes);index=int64_t(raw)+a.base_vertex;}}
            available=available&&index>=0&&uint64_t(index)<a.vertex_count;w(available,index);
            for(unsigned b=0;b<buffers;++b){const auto&buffer=a.buffers[b];size_t size=0;uint64_t offset=0;
                if(available&&buffer.src){offset=uint64_t(index)*buffer.stride;if(offset<buffer.bytes)size=size_t(std::min<uint64_t>(64,std::min<uint64_t>(buffer.stride?buffer.stride:buffer.bytes,buffer.bytes-offset)));}
                w.Blob(size?std::span<const uint8_t>(buffer.src+offset,size):std::span<const uint8_t>{});
            }
        }
    }
    template<class Factory>void Shader(const char*kind,uint64_t key,Factory&factory,bool vertex){
        char name[48];std::snprintf(name,sizeof(name),"%s_%016llX.hlsl",kind,static_cast<unsigned long long>(key));
        if(shaders_.contains(name))return;auto text=factory(vertex);
        if(text.size()>ShaderLimit-shader_bytes_)throw std::length_error("Draw history shader limit");shader_bytes_+=text.size();shaders_.emplace(name,std::move(text));
    }
    void Dump(){
        auto program_directory=directory_/"shaders";std::filesystem::create_directory(program_directory);
        for(const auto&[name,text]:shaders_)File(program_directory/name,{reinterpret_cast<const uint8_t*>(text.data()),text.size()});
        std::ofstream report(directory_/"result.json");report<<"{\"schema\":1,\"complete\":true,\"scope\":\"CPU-visible draw states and at most four submitted input rows per draw,retained before trigger. Not GPU pixels,full geometry or a replay archive. Unavailable rows and omitted draws remain explicit. Native state codec version7.\",\"frames\":[";
        bool first=true;
        for(const auto&frame:frames_){
            const auto name="frame-"+std::to_string(frame.number)+".bin";std::vector<uint8_t>header;
            Word(header,0x31485244);Word(header,1);Word(header,sizeof(DrawConstants));Long(header,frame.number);Long(header,frame.begin);Long(header,frame.end);Word(header,frame.draws);Word(header,frame.omitted);
            std::ofstream file(directory_/name,std::ios::binary);file.write(reinterpret_cast<const char*>(header.data()),std::streamsize(header.size()));file.write(reinterpret_cast<const char*>(frame.bytes.data()),std::streamsize(frame.bytes.size()));file.close();if(!file)throw std::runtime_error("Draw history frame write failed");
            if(!first)report<<',';first=false;report<<"{\"frame\":"<<frame.number<<",\"file\":\""<<name<<"\",\"draws\":"<<frame.draws<<",\"omitted_draws\":"<<frame.omitted<<",\"payload_bytes\":"<<frame.bytes.size()<<",\"begin_perf_ns\":"<<frame.begin<<",\"end_perf_ns\":"<<frame.end<<'}';
        }
        report<<"],\"retained_payload_bytes\":"<<retained_<<",\"shaders\":"<<shaders_.size()<<"}\n";report.close();if(!report)throw std::runtime_error("Draw history report write failed");
        enabled_=false;frames_.clear();current_={};shaders_.clear();
    }
public:
    bool Enabled()const noexcept{return enabled_;}
    void Configure(const std::filesystem::path& directory){
        if(enabled_||!directory.is_absolute()||!std::filesystem::is_directory(directory)||!std::filesystem::is_empty(directory))throw std::invalid_argument("Draw history needs an unused absolute directory");
        directory_=directory;enabled_=true;
    }
    template<class Factory>void Draw(uint64_t frame,const State&state,const Assembled&a,uint32_t primitive,uint32_t count,uint64_t vertex_key,uint64_t pixel_key,const DrawConstants&constants,Factory&&factory)noexcept{
        if(!enabled_)return;
        try{
            if(!current_.draws&&!current_.omitted){current_.number=frame;current_.begin=Clock();}
            if(current_.number!=frame)throw std::logic_error("Draw history boundary missing");
            if(current_.draws+current_.omitted>=8192){++current_.omitted;return;}
            auto input=temp_recomp::CaptureNativeStateInput(state);values_.bytes.clear();references_.bytes.clear();values_.version=references_.version=7;
            temp_recomp::archive_detail::Fields(values_,input.values);temp_recomp::StateInputReferenceFields(references_,input.references);Geometry(a,primitive,count);
            const size_t size=36+values_.bytes.size()+references_.bytes.size()+sizeof(constants)+geometry_.bytes.size();
            if(size>FrameLimit||current_.bytes.size()>FrameLimit-size){++current_.omitted;return;}
            Shader("vs",vertex_key,factory,true);Shader("ps",pixel_key,factory,false);
            auto&out=current_.bytes;Word(out,current_.draws);Word(out,uint32_t(values_.bytes.size()));Word(out,uint32_t(references_.bytes.size()));Word(out,sizeof(constants));Word(out,uint32_t(geometry_.bytes.size()));Long(out,vertex_key);Long(out,pixel_key);
            Raw(out,values_.bytes.data(),values_.bytes.size());Raw(out,references_.bytes.data(),references_.bytes.size());Raw(out,&constants,sizeof(constants));Raw(out,geometry_.bytes.data(),geometry_.bytes.size());++current_.draws;
        }catch(...){Failure();}
    }
    void EndFrame(uint64_t frame)noexcept{
        if(!enabled_)return;
        try{
            if(!current_.draws&&!current_.omitted){current_.number=frame;current_.begin=Clock();}
            if(current_.number!=frame)throw std::logic_error("Draw history boundary mismatch");current_.end=Clock();
            Frame reuse;
            if(frames_.size()>=8){reuse=std::move(frames_.front());retained_-=reuse.bytes.size();frames_.pop_front();reuse.bytes.clear();reuse.draws=reuse.omitted=0;}
            retained_+=current_.bytes.size();frames_.push_back(std::move(current_));current_=std::move(reuse);
            while(retained_>RetainedLimit&&!frames_.empty()){retained_-=frames_.front().bytes.size();frames_.pop_front();}
            if(std::filesystem::exists(directory_/"capture.request"))Dump();
        }catch(...){Failure();}
    }
};
} // namespace gpu
