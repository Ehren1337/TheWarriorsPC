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
// Carried forward from runtime/xdk/inline_fog_state.h.
#pragma once
#include "../../render/fragment_state.h"
#include "../../render/native_graphics_state.h"
#include "deferred_fog_state.h"
#include <bit>
#include <cstring>
#include <optional>
#include <stdexcept>
namespace xdk {
// Effective producer state, independent of the CPU API's requested table. A
// complete native group and the raw adapter publish to this same small record.
// No source addresses, command bank, image buffers or borrowed storage.
class InlineFogState {
    enum:uint32_t { Enable=1,Equation=2,Input=4,First=8,Second=16,Third=32 };
    uint32_t known_=0,enabled_=0;
    gpu::FogEquation equation_=gpu::FogEquation::ApiParameters;
    gpu::FogInput input_=gpu::FogInput::SpecularAlpha;
    gpu::FogFinal final_=gpu::FogFinal::Inherit;
    std::array<uint32_t,3>parameters_{};
    std::optional<uint32_t>colour_;  // native ARGB, as the hardware last received it
public:
    void Reset(){*this=InlineFogState{};}
    void ResetDevice(){
        // A new graphics context starts disabled,linear and specular-alpha.
        // Keep coefficient validity separate: a later partial write must not
        // invent coefficients or infer its mode from the CPU request table.
        Reset();known_=Enable|Equation|Input;equation_=gpu::FogEquation::Linear;
    }
    static bool Method(uint32_t m){return m==0x29c||m==0x2a0||m==0x2a4||m==0x9c0||m==0x9c4||m==0x9c8;}
    void Write(uint32_t method,uint32_t value){
        if(method==0x29c){
            gpu::FogEquation curve;
            switch(value){
            case 0x2601:curve=gpu::FogEquation::Linear;break;
            case 0x800:curve=gpu::FogEquation::Exponential;break;
            case 0x801:curve=gpu::FogEquation::ExponentialSquared;break;
            case 0x802:curve=gpu::FogEquation::AbsoluteExponential;break;
            case 0x803:curve=gpu::FogEquation::AbsoluteExponentialSquared;break;
            case 0x804:curve=gpu::FogEquation::AbsoluteLinear;break;
            default:throw std::invalid_argument("Unsupported inline fog curve");
            }
            equation_=curve;known_|=Equation;
        }else if(method==0x2a0){
            gpu::FogInput input;
            switch(value){
            case 0:input=gpu::FogInput::SpecularAlpha;break;
            case 1:input=gpu::FogInput::RadialDistance;break;
            case 2:input=gpu::FogInput::PlanarDepth;break;
            case 3:input=gpu::FogInput::AbsolutePlanarDepth;break;
            case 6:input=gpu::FogInput::Attribute;break;
            default:throw std::invalid_argument("Unsupported inline fog coordinate");
            }
            input_=input;known_|=Input;
        }else if(method==0x2a4){
            if(value>1)throw std::invalid_argument("Invalid inline fog enable");
            enabled_=value;known_|=Enable;
        }else if(method>=0x9c0&&method<=0x9c8&&!(method&3)){
            const auto n=(method-0x9c0)/4;parameters_[n]=value;known_|=First<<n;
        }else throw std::invalid_argument("Unknown inline fog method");
    }
    void Publish(const DeferredFogPlan5849&plan){
        if(plan.parameters_written!=plan.enabled||plan.curve>FogCurve5849::ExponentialSquared||plan.coordinate>FogCoordinate5849::PlanarDepth)
            throw std::invalid_argument("Invalid complete native fog plan");
        enabled_=plan.enabled;known_|=Enable;
        if(plan.parameters_written){
            equation_=plan.curve==FogCurve5849::Linear?gpu::FogEquation::Linear:
                plan.curve==FogCurve5849::Exponential?gpu::FogEquation::Exponential:gpu::FogEquation::ExponentialSquared;
            input_=gpu::FogInput(uint32_t(plan.coordinate));parameters_=plan.parameters;
            known_|=Equation|Input|First|Second|Third;
        }
    }
    // NV097_SET_FOG_COLOR or the API setter that stands in for it. The older
    // library's CPU table can run ahead of the command stream: a title sets the
    // next pass's colour before the primitives already pushed are consumed.
    void WriteColour(uint32_t argb){colour_=argb;}
    // Older libraries, after the CPU table refresh: the colour the hardware
    // draws with. Unknown keeps the table's. Only the native snapshot changes.
    void ApplyColour(gpu::State&state)const{
        auto&colour=state.rs[gpu::kRsFogColor];
        if(!colour_||colour==*colour_)return;
        colour=*colour_;state.Mark(&colour,sizeof(colour));
    }
    void PublishFinal(bool fog,bool specular){
        final_=fog?(specular?gpu::FogFinal::FogDiffuseSpecular:gpu::FogFinal::FogDiffuse):
                   (specular?gpu::FogFinal::DiffuseSpecular:gpu::FogFinal::Diffuse);
    }
    gpu::FragmentState Apply(gpu::FragmentState state)const{
        state.fog_final=final_;
        if(!known_)return state;
        if(!(known_&Enable))throw std::invalid_argument("Effective fog enable is unknown");
        state.fog.enabled=enabled_;
        if(!enabled_)return state;
        if((known_&(Equation|Input|First|Second))!=(Equation|Input|First|Second))
            throw std::invalid_argument("Incomplete effective fog coefficients");
        state.fog_equation=equation_;state.fog_input=input_;
        std::memcpy(&state.fog.start,parameters_.data(),sizeof(parameters_));
        return state;
    }
};
} // namespace xdk
