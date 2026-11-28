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
// Carried forward from runtime/xdk/inline_pixel_program.h.
#pragma once
#include "simple_state.h"
#include "pixel_combiner_source.h"

#include <utility>
namespace xdk {
// Source packet adapter, not a GPU method bank. The owner supplies its existing
// readback words; queued states retain an immutable native program. Constant
// colours remain dynamic and never trigger shader recompilation.
class InlinePixelProgram {
    bool active_=false,dirty_=false;
    std::shared_ptr<gpu::PixelShader> selected_,api_selected_;
    static bool Range(uint32_t m,uint32_t first){return m>=first&&m<first+32;}
public:
    void Reset(){active_=dirty_=false;selected_.reset();api_selected_.reset();}
    gpu::PixelConstantBindings ConstantBindings(const gpu::State& state)const{
        // Hardware literals do not replace the CPU library's selected constant
        // index mapping. Keep that mapping when packets override draw colours.
        const auto& shader=active_&&state.ps==selected_?api_selected_:state.ps;
        if(!shader||!shader->native_combiner)
            throw std::invalid_argument("Pixel constant upload has no verified API binding map");
        return shader->native_combiner->Description().constants;
    }
    std::shared_ptr<gpu::PixelShader> PrepareDefaultFinal(const gpu::State&state,bool fog,bool specular)const{
        if(!state.ps)return {};
        if(!state.ps->native_combiner)throw std::invalid_argument("Default final has no native pixel program");
        if(!state.ps->native_combiner->Description().final.enabled)return state.ps;
        auto description=state.ps->native_combiner->Description();description.final={};
        auto next=std::make_shared<gpu::PixelShader>(*state.ps);
        next->native_combiner=gpu::CreateNativePixelCombiner(std::move(description));
        next->def[8]=fog?0x130c0300u+(specular?0x20000u:0u):specular?0xeu:0xcu;
        next->def[9]=0x1c80;return next;
    }
    void PublishDefaultFinal(gpu::State&state,std::span<uint32_t>source,
                             std::shared_ptr<gpu::PixelShader>prepared,bool fog,bool specular){
        if(source.size()<simple::kWordCount||(state.ps&&!prepared))
            throw std::invalid_argument("Incomplete native default-final publication");
        if(prepared!=state.ps){
            if(!active_)api_selected_=state.ps;
            selected_=std::move(prepared);active_=true;dirty_=false;
            state.ps=selected_;state.Mark(&state.ps,sizeof(state.ps));
        }
        // Readback mirrors only. No GPU commands are constructed or decoded.
        source[simple::kMPsFinalAbcd/4]=fog?0x130c0300u+(specular?0x20000u:0u):specular?0xeu:0xcu;
        source[simple::kMPsFinalEfgh/4]=0x1c80;
    }
    static bool ProgramMethod(uint32_t m){
        using namespace simple;
        if(m&3)return false;
        return Range(m,kMPsAlphaInputs)||Range(m,kMPsAlphaOutputs)||
            Range(m,kMPsRgbInputs)||Range(m,kMPsRgbOutputs)||
            m==kMPsFinalAbcd||m==kMPsFinalEfgh||m==kMPsCompareMode||
            m==kMPsCombinerCount||m==kMPsDotMapping||m==kMPsInputTexture||m==0x1e70;
    }
    bool Write(gpu::State& state,std::span<uint32_t> source,uint32_t method,uint32_t value){
        if((method&3)||method/4>=source.size())return false;
        const bool program=ProgramMethod(method);
        auto* field=simple::NativeField(state.controls,method);
        if(!program&&!field)return false;
        if(method==simple::kMPsCombinerCount&&(value&255)>8)
            throw std::invalid_argument("Inline pixel stage count exceeds eight");
        const bool changed=source[method/4]!=value;
        source[method/4]=value;
        if(field&&*field!=value){*field=value;state.Mark(field,sizeof(*field));}
        if(program){if(!active_)api_selected_=state.ps;active_=true;dirty_|=changed||!selected_;}
        return true;
    }
    void Publish(gpu::State& state,std::span<const uint32_t> source){
        if(!active_)return;
        if(source.size()<simple::kWordCount)throw std::invalid_argument("Short inline pixel source state");
        if(dirty_||!selected_){
            auto shader=std::make_shared<gpu::PixelShader>();
            auto copy=[&](unsigned at,uint32_t method){std::copy_n(source.begin()+method/4,8,shader->def+at);};
            auto word=[&](unsigned at,uint32_t method){shader->def[at]=source[method/4];};
            using namespace simple;
            copy(0,kMPsAlphaInputs);copy(10,kMPsConstant0);copy(18,kMPsConstant1);
            copy(26,kMPsAlphaOutputs);copy(34,kMPsRgbInputs);copy(45,kMPsRgbOutputs);
            word(8,kMPsFinalAbcd);word(9,kMPsFinalEfgh);word(42,kMPsCompareMode);
            word(43,kMPsFinalConstant0);word(44,kMPsFinalConstant1);word(53,kMPsCombinerCount);
            word(54,0x1e70);word(55,kMPsDotMapping);word(56,kMPsInputTexture);
            // Hardware receives literal colour words, not CPU constant-index bindings.
            shader->def[57]=shader->def[58]=shader->def[59]=0xffffffff;
            shader->native_combiner=gpu::CreateNativePixelCombiner(DecodePixelCombiner(shader->def,true));
            selected_=std::move(shader);dirty_=false;
        }
        if(state.ps!=selected_){state.ps=selected_;state.Mark(&state.ps,sizeof(state.ps));}
        const auto modes=DecodePixelTextureModes(source[0x1e70/4]);
        if(std::memcmp(&state.pixel_texture,&modes,sizeof(modes))){
            state.pixel_texture=modes;state.Mark(&state.pixel_texture,sizeof(state.pixel_texture));
        }
    }
};
} // namespace xdk
