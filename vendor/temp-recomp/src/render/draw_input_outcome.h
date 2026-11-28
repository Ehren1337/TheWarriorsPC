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
// Carried forward from the project's bundled runtime/gpu/draw_input_outcome.h.
// Primary draw command outcomes,developer capture only.
#pragma once
#include "consumer_input_capture.h"
namespace temp_recomp {
enum class InputDrawReason:uint32_t{None,AssemblyEmpty,MissingTarget,MissingShader,MissingPipeline,EmptyScissor,VertexUpload,IndexUpload,DepthAlias,UnreportedReturn,Exception};
struct ConsumerDrawOutcome;
inline thread_local ConsumerDrawOutcome*consumer_draw_outcome=nullptr;
struct ConsumerDrawOutcome{
 ConsumerInputScope*scope;ConsumerOperationScope*operation=nullptr;ConsumerDrawOutcome*previous;uint32_t calls=0,indexed=0;InputDrawReason reason=InputDrawReason::UnreportedReturn;int exceptions=std::uncaught_exceptions();
 ConsumerDrawOutcome():scope(consumer_input_scope),previous(consumer_draw_outcome){if(!scope||!scope->sink||scope->kind>=4||!scope->sink->Active())scope=nullptr;if(!scope){auto*op=consumer_operation_scope;if(op&&!op->ended&&op->opcode==11&&op->sequence&&op->sink&&op->sink->SessionActive())operation=op;}consumer_draw_outcome=this;}
 ~ConsumerDrawOutcome(){consumer_draw_outcome=previous;if(!scope&&!operation)return;const bool failed=std::uncaught_exceptions()!=exceptions;const uint32_t status=failed?3u:reason==InputDrawReason::DepthAlias?2u:calls?0u:reason==InputDrawReason::UnreportedReturn?4u:1u;const auto why=failed?InputDrawReason::Exception:calls&&status==0?InputDrawReason::None:reason;if(scope)scope->sink->Note(scope->ticket,12,{status,uint32_t(why),calls,indexed},{});else operation->sink->GeometryOutcome(operation->sequence,status,uint32_t(why),calls,indexed);}
 ConsumerDrawOutcome(const ConsumerDrawOutcome&)=delete;ConsumerDrawOutcome&operator=(const ConsumerDrawOutcome&)=delete;
};
inline void ObservedDrawIssued(bool indexed)noexcept{if(auto*p=consumer_draw_outcome;p&&(p->scope||p->operation)){++p->calls;p->indexed+=indexed;}}
inline void ObservedDrawSkip(InputDrawReason why)noexcept{if(auto*p=consumer_draw_outcome;p&&(p->scope||p->operation))p->reason=why;}
} // namespace temp_recomp
