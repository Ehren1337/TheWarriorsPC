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
// Carried forward from runtime/xdk/inline_vertex_batch.h.
// Packed inline vertices become a native host-vertex draw. No GPU emulation.
#pragma once
#include "inline_indexed_inputs.h"
#include <stdexcept>
#include <utility>
#include <algorithm>
#include <vector>
#include <span>
#include <limits>
namespace xdk {
class InlineVertexBatch {
    static constexpr uint32_t kMaxBytes=4u<<20;
    std::vector<uint32_t> words_;
    std::shared_ptr<gpu::VertexShader> source_,view_;
    uint32_t handle_=0,primitive_=0,stride_=0;
public:
    bool Empty()const noexcept{return words_.empty();}
    void Reset(){words_.clear();source_.reset();view_.reset();stride_=handle_=primitive_=0;}
    template<class Read>void Append(const std::shared_ptr<gpu::VertexShader>&shader,uint32_t handle,uint32_t primitive,uint32_t words,Read read,const gpu::VertexLayoutDescription*source_layout=nullptr){
        if(!words)return;
        if(!primitive||!shader||!shader->native_layout)throw std::invalid_argument("Inline vertices require a selected native vertex layout");
        if(words>kMaxBytes/4-words_.size())throw std::length_error("Inline vertex batch exceeds bounded 4MiB capacity");
        if(!Empty()){
            if(shader!=source_||handle!=handle_||primitive!=primitive_)throw std::invalid_argument("Inline vertex layout changed within a primitive");
            if(source_layout){const auto&prior=view_->native_layout->Description();
                if(source_layout->pretransformed!=prior.pretransformed)throw std::invalid_argument("Inline source layout changed within a primitive");
                for(unsigned i=0;i<16;++i)if(source_layout->inputs[i].type!=prior.inputs[i].type)throw std::invalid_argument("Inline source layout changed within a primitive");
            }
        }else{
            const auto&native=shader->native_layout->Description();const auto&decl=source_layout?*source_layout:native;gpu::VertexLayoutDescription dense;dense.pretransformed=decl.pretransformed;
            uint32_t stride=0;bool same=decl.pretransformed==native.pretransformed;
            for(unsigned i=0;i<16;++i){const auto&in=decl.inputs[i];if(in.type==gpu::VertexFormat::None){same&=native.inputs[i].type==gpu::VertexFormat::None;continue;}
                const auto bytes=gpu::StorageOf(in.type).bytes;
                // Sub-dword packing needs separate qualification. Never guess
                // padding or silently truncate an unsupported attribute.
                if(!bytes||(bytes&3))throw std::invalid_argument("Inline vertex attribute is not word-aligned");
                dense.inputs[i]={0,stride,in.type};same&=native.inputs[i].stream==0&&native.inputs[i].offset==stride&&native.inputs[i].type==in.type;stride+=bytes;
            }
            if(!stride||dense.inputs[0].type==gpu::VertexFormat::None)throw std::invalid_argument("Inline vertices have no position/layout stride");
            dense.stream_stride[0]=stride;same&=native.stream_stride[0]==stride;
            for(unsigned i=1;i<16;++i)same&=native.stream_stride[i]==0;
            auto view=shader;
            if(!same){view=std::make_shared<gpu::VertexShader>(*shader);view->native_layout=gpu::CreateVertexLayout(dense);}
            source_=shader;view_=std::move(view);handle_=handle;primitive_=primitive;stride_=stride;
        }
        const auto old=words_.size();const size_t size=old+words;
        if(size>words_.capacity())words_.reserve(std::min<size_t>(kMaxBytes/4,std::max<size_t>(size,std::max<size_t>(64,words_.capacity()*2))));
        words_.resize(size);
        for(uint32_t i=0;i<words;++i)words_[old+i]=read(i);
    }
    uint32_t Count(const std::shared_ptr<gpu::VertexShader>&shader,uint32_t handle,uint32_t primitive)const{
        if(Empty()||source_!=shader||handle_!=handle||primitive_!=primitive||!stride_||(words_.size()*4)%stride_)throw std::invalid_argument("Incomplete or changed inline vertex batch");
        return uint32_t(words_.size()*4/stride_);
    }
    const std::shared_ptr<gpu::VertexShader>& View()const{return view_;}
    const void* Data()const{return words_.data();}
    uint32_t Stride()const{return stride_;}
};

template<class Read>
void AppendInlineVertexPacket(InlineVertexBatch& batch, const InlineVertexInputs& inputs,
                              const gpu::State& state, uint32_t primitive, uint32_t words,
                              bool conflicting_rows, Read&& read) {
    if (!primitive || conflicting_rows)
        throw std::invalid_argument("Inline array cannot mix with immediate vertex rows");
    if (!gpu::HasNativeVertexLayout(state))
        throw std::invalid_argument("Inline arrays require a selected native layout");
    const auto layout = inputs.InlineLayout(state.vs->native_layout->Description());
    batch.Append(state.vs, state.vs_handle, primitive, words, std::forward<Read>(read), &layout);
}

template<class SetShader, class Sync, class Trace, class Submit>
void SubmitInlineVertexPacket(InlineVertexBatch& batch, const gpu::State& state, uint32_t& primitive,
                              bool conflicting_rows, SetShader&& set_shader, Sync&& sync,
                              Trace&& trace, Submit&& submit) {
    if (conflicting_rows) throw std::invalid_argument("Inline array cannot mix with immediate vertex rows");
    const auto count = batch.Count(state.vs, state.vs_handle, primitive);
    struct Restore {
        std::shared_ptr<gpu::VertexShader> original;
        SetShader& set;
        ~Restore() { set(original); }
    } restore{state.vs, set_shader};
    set_shader(batch.View());
    sync();
    trace(count);
    if (!submit(primitive, count, batch.Data(), batch.Stride()))
        throw std::logic_error("Inline array requires native host vertex submission");
    batch.Reset();
    primitive = 0;
}


} // namespace xdk
