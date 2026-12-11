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
// Carried forward from the project's bundled runtime/gpu/native_capture_values.h.
// Optional frame capture (Insert) diagnostics only. Exact native scalar values and uploaded constants;
// no source program codec changes, host pointers, or rendering-policy changes.
#pragma once
#include "native_frame_archive.h"
#include "state_input_capture.h"
#include "native_shader_state.h"
#include <fstream>
#include <type_traits>
namespace gpu {
class NativeCaptureValues {
    bool enabled_=[] {const char*value=std::getenv("TEMP_RECOMP_CAPTURE_NATIVE_VALUES");if(!value||!std::strcmp(value,"0"))return false;if(!std::strcmp(value,"1"))return true;throw std::invalid_argument("TEMP_RECOMP_CAPTURE_NATIVE_VALUES must be0 or1");}();
    std::ofstream output_;
    uint64_t bytes_=0;
    uint32_t records_=0;
    static constexpr uint64_t Limit=64u<<20;
    void Word(uint32_t value){for(unsigned n=0;n<4;++n)output_.put(char(value>>(n*8)));}
    void Raw(std::span<const uint8_t>bytes){output_.write(reinterpret_cast<const char*>(bytes.data()),std::streamsize(bytes.size()));}
public:
    void Start(const std::filesystem::path&directory){
        if(!enabled_)return;
        if(output_.is_open())throw std::logic_error("Native capture values already open");
        output_.open(directory/"native-state.bin",std::ios::binary|std::ios::trunc);
        Word(0x3153434e);Word(1);Word(sizeof(DrawConstants));bytes_=12;records_=0;
        if(!output_)throw std::runtime_error("Native capture values header write failed");
    }
    void Draw(uint32_t ordinal,const State&state,const DrawConstants&constants){
        if(!enabled_)return;
        static_assert(std::is_trivially_copyable_v<DrawConstants> && sizeof(DrawConstants)%sizeof(float)==0);
        if(!output_.is_open())throw std::logic_error("Native capture values not open");
        auto input=temp_recomp::CaptureNativeStateInput(state);
        temp_recomp::archive_detail::Writer values(32768),references(8192);
        values.version=references.version=7;
        temp_recomp::archive_detail::Fields(values,input.values);
        temp_recomp::StateInputReferenceFields(references,input.references);
        const uint64_t size=16+values.bytes.size()+references.bytes.size()+sizeof(constants);
        if(records_>=8192||size>Limit-16||bytes_>Limit-16-size)throw std::length_error("Native capture values exceed64MiB/8192draws");
        Word(ordinal);Word(uint32_t(values.bytes.size()));Word(uint32_t(references.bytes.size()));Word(sizeof(constants));
        Raw(values.bytes);Raw(references.bytes);Raw({reinterpret_cast<const uint8_t*>(&constants),sizeof(constants)});
        if(!output_)throw std::runtime_error("Native capture values record write failed");
        bytes_+=size;++records_;
    }
    void Finish(FILE*text){
        if(!enabled_)return;
        Word(0x31444e45);Word(records_);Word(1);Word(0);output_.close();
        if(!output_)throw std::runtime_error("Native capture values final write failed");
        std::fprintf(text,"native state values schema 1 records %u complete 1 bytes %llu file native-state.bin\n",records_,static_cast<unsigned long long>(bytes_+16));
    }
};
}
