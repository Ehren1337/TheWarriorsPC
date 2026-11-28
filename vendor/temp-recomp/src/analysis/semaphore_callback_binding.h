// Conservative automatic candidates; live virtual dispatch and object ownership
// still require checking before any native callback replacement can execute.
#pragma once
#include "analysis.h"
#include "semaphore_callback_shape.h"
#include <sstream>
#include <iomanip>
namespace temp_recomp {
struct SemaphoreCallbackBindings {
    std::vector<SemaphoreCallbackMethod>methods;
    std::vector<SemaphoreCallbackDispatch>dispatches;
};
inline SemaphoreCallbackBindings FindSemaphoreCallbackBindings(const Analysis&a){
    using namespace semaphore_callback_detail;SemaphoreCallbackBindings out;
    auto bytes=[&](uint32_t va,uint32_t n)->std::span<const uint8_t>{auto*s=a.img.SectionAt(va);const auto offset=a.img.Offset(va);
        if(va<0x10000||!s||offset<0||uint64_t(va)+n>uint64_t(s->va)+s->rsize||uint64_t(offset)+n>a.img.file.size())return {};return {a.img.file.data()+offset,n};};
    // Validate the whole terminated table before accepting either referenced cell.
    std::map<uint32_t,uint32_t>imports;bool terminated=false;
    if(a.img.kernel_thunk%4)return out;
    for(uint32_t n=0;n<4096;++n){const uint64_t va=uint64_t(a.img.kernel_thunk)+n*4;if(va>UINT32_MAX)break;auto b=bytes(uint32_t(va),4);if(b.size()!=4)break;auto ordinal=Word(b,0);if(!ordinal){terminated=true;break;}if((ordinal&0xffff0000u)!=0x80000000u)break;imports.emplace(uint32_t(va),ordinal&0xffffu);}
    auto import=[&](uint32_t va,uint32_t ordinal){return terminated&&imports.contains(va)&&imports.at(va)==ordinal;};
    auto body=[&](uint32_t begin,uint32_t size){
        auto*s=a.img.SectionAt(begin);if(!s||!(s->flags&xbe::kExecutable)||!a.functions.contains(begin)||a.speculative_gap_entries.contains(begin)||a.cfg.trace.contains(begin)||bytes(begin,size).size()!=size)return false;
        uint32_t next=begin;for(auto at:a.Body(begin)){auto*in=a.InsnAt(at);if(at!=next||!in||!in->len)return false;ZydisDecodedInstruction decoded;ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];if(!a.Decode(at,decoded,ops)||decoded.length!=in->len)return false;next+=in->len;}if(uint64_t(next)!=uint64_t(begin)+size)return false;
        auto interior=[&](uint32_t va){return va>begin&&uint64_t(va)<uint64_t(begin)+size;};
        for(auto va:a.functions)if(interior(va))return false;for(auto va:a.continuations)if(interior(va))return false;
        for(const auto&[at,in]:a.insns_)if(interior(in.target)&&(at<begin||uint64_t(at)>=uint64_t(begin)+size)&&(in.flow==Flow::Call||in.flow==Flow::Jmp||in.flow==Flow::Jcc))return false;
        for(const auto&[at,jt]:a.jump_tables)for(auto target:jt.targets)if(interior(target))return false;
        for(const auto&[at,h]:a.cfg.hooks){if(at>=begin&&uint64_t(at)<uint64_t(begin)+size)return false;for(auto*e:{&h.on_true,&h.on_false})if(e->set&&!e->ret&&interior(e->to))return false;}
        for(const auto&[name,at]:a.cfg.symbols)if(at>=begin&&uint64_t(at)<uint64_t(begin)+size)return false;
        for(const auto&[name,at]:a.cfg.data)if(at>=begin&&uint64_t(at)<uint64_t(begin)+size)return false;
        return true;
    };
    const auto tls=a.img.tls.index_addr;auto*section=a.img.SectionAt(tls);const bool tls_valid=section&&(section->flags&xbe::kWritable)&&uint64_t(tls)+4<=uint64_t(section->va)+section->vsize;
    for(auto entry:a.functions){
        if(auto dispatch=RecognizeSemaphoreCallbackDispatch(entry,bytes(entry,sizeof(Dispatch)));dispatch&&body(entry,sizeof(Dispatch)))out.dispatches.push_back(*dispatch);
        if(!tls_valid)continue;auto candidate=RecognizeSemaphoreCallbackMethod(entry,tls,bytes,import);if(!candidate)continue;
        if(body(candidate->method,sizeof(Method))&&body(candidate->release,sizeof(Release))&&body(candidate->convert,sizeof(Convert))&&body(candidate->set_error,sizeof(SetError)))out.methods.push_back(*candidate);
    }
    return out;
}
inline std::string SemaphoreCallbackMetadata(const SemaphoreCallbackBindings&bindings){
    std::ostringstream s;s<<"#pragma once\n#include <array>\n#include <cstdint>\n// Candidates only. No native callback replacement is enabled by this header.\n";
    s<<"struct ImageSemaphoreCallbackMethod {uint32_t method,release,convert,set_error,release_import,convert_import,tls_index,handle_offset;};\n";
    s<<"struct ImageSemaphoreCallbackDispatch {uint32_t entry,vtable_offset;};\n";
    s<<"inline constexpr std::array<ImageSemaphoreCallbackMethod,"<<bindings.methods.size()<<"> image_semaphore_callback_methods{{\n";
    for(const auto&m:bindings.methods)s<<'{'<<m.method<<"u,"<<m.release<<"u,"<<m.convert<<"u,"<<m.set_error<<"u,"<<m.release_import<<"u,"<<m.convert_import<<"u,"<<m.tls_index<<"u,"<<m.handle_offset<<"u},\n";
    s<<"}};\ninline constexpr std::array<ImageSemaphoreCallbackDispatch,"<<bindings.dispatches.size()<<"> image_semaphore_callback_dispatches{{\n";
    for(const auto&d:bindings.dispatches)s<<'{'<<d.entry<<"u,"<<d.vtable_offset<<"u},\n";s<<"}};\n";return s.str();
}
inline std::set<uint32_t> SemaphoreCallbackEntries(const SemaphoreCallbackBindings&bindings){
    std::set<uint32_t>entries;for(const auto&m:bindings.methods)for(auto pc:{m.method,m.release,m.convert,m.set_error})entries.insert(pc);for(const auto&d:bindings.dispatches)entries.insert(d.entry);return entries;
}
inline std::string SemaphoreCallbackRoutingMetadata(const SemaphoreCallbackBindings&bindings){
    std::ostringstream s;s<<"#pragma once\n#include \"image_native_callbacks.h\"\n#include \"cpu/x86_context.h\"\n";
    const auto entries=SemaphoreCallbackEntries(bindings);
    auto name=[](uint32_t pc){std::ostringstream n;n<<"sub_"<<std::uppercase<<std::hex<<std::setfill('0')<<std::setw(8)<<pc;return n.str();};
    for(auto pc:entries){const auto n=name(pc);s<<"extern \"C\" void "<<n<<"(X86Context&,uint8_t*);\nextern \"C\" bool x86_native_identity_"<<n<<"();\n";}
    s<<"struct ImageNativeCallbackRoute {uint32_t guest;X86Func*host;bool(*original)();};\ninline const std::array<ImageNativeCallbackRoute,"<<entries.size()<<"> image_native_callback_routes{{\n";
    for(auto pc:entries){const auto n=name(pc);s<<'{'<<pc<<"u,&"<<n<<",&x86_native_identity_"<<n<<"},\n";}s<<"}};\n";return s.str();
}
}
