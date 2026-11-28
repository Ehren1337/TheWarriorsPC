// Relocation-aware structural recognition. Addresses come from the input image;
// no title IDs, game addresses, manual hooks or original instruction payload.
#pragma once
#include "analysis.h"
#include <algorithm>
#include <optional>
#include <span>

namespace temp_recomp {
struct PollingPair {uint32_t reserve,release,sleep,sleep_ex,base,writer,consumer;};
class PollingRegions {
public:
    explicit PollingRegions(const Analysis& a):a_(a) {
        if(!a.cfg.native_polling_notifications)return;
        for(uint32_t f:a.functions) {
            auto code=Bytes(f,134);
            if(!Shape(code,{2,12,40,66,88,123,128},0x0d06454917d54dd5ull))continue;
            const uint32_t base=Word(code,2),writer=Word(code,12),consumer=Word(code,40);
            if((base&3)||uint64_t(base)+8>UINT32_MAX||writer!=base+4||consumer!=base+8||
               Word(code,66)!=writer||Word(code,128)!=writer||Word(code,88)!=consumer||!Writable(base,12))continue;
            const uint32_t sleep=f+127+Word(code,123);auto sw=Bytes(sleep,14);
            if(!Shape(sw,{7},0xf3618caf7774db32ull))continue;
            const uint32_t ex=sleep+11+Word(sw,7);auto ew=Bytes(ex,82);
            uint32_t ordinal=0;
            if(!Shape(ew,{14,45},0x22f2f4f0115bf5a4ull)||!a.img.Read32(Word(ew,45),ordinal)||ordinal!=0x80000063u)continue;
            if(!Whole(f,134)||!Whole(sleep,14)||!Whole(ex,82))continue;
            std::vector<uint32_t> release;
            for(uint32_t r:a.functions) {
                auto rc=Bytes(r,38);
                if(Shape(rc,{27},0x0c58c6f9f927e0ceull)&&Word(rc,27)==consumer&&Whole(r,38))release.push_back(r);
            }
            if(release.size()!=1)continue;
            PollingPair pair{f,release[0],sleep,ex,base,writer,consumer};
            candidates_.push_back(pair);
        }
        // All direct stores to a recognized cursor must be its matched release
        // or the original adjacent three-word initialization. One shared scan.
        std::set<uint32_t> rejected;
        if(candidates_.empty())return;
        for(const auto&[va,flow]:a.insns_) {
            ZydisDecodedInstruction in;ZydisDecodedOperand op[ZYDIS_MAX_OPERAND_COUNT];
            if(!a.Decode(va,in,op))continue;
            for(unsigned i=0;i<in.operand_count_visible;++i) {
                const auto&o=op[i];
                if(o.type!=ZYDIS_OPERAND_TYPE_MEMORY||!(o.actions&ZYDIS_OPERAND_ACTION_MASK_WRITE)||
                   o.mem.base!=ZYDIS_REGISTER_NONE||o.mem.index!=ZYDIS_REGISTER_NONE)continue;
                for(const auto&p:candidates_)if(uint64_t(uint32_t(o.mem.disp.value))<uint64_t(p.consumer)+4&&
                    uint64_t(uint32_t(o.mem.disp.value))+(o.size+7)/8>p.consumer) {
                    if(uint32_t(o.mem.disp.value)!=p.consumer||o.size!=32){rejected.insert(p.consumer);continue;}
                    if(va==p.release+25)continue;
                    const auto init=va>=10?Bytes(va-10,15):std::span<const uint8_t>{};
                    if(init.size()==15&&init[0]==0xa3&&init[5]==0xa3&&init[10]==0xa3&&
                       Word(init,1)==p.base&&Word(init,6)==p.writer&&Word(init,11)==p.consumer&&
                       a.InsnAt(va-10)&&a.InsnAt(va-5))continue;
                    rejected.insert(p.consumer);
                }
            }
        }
        for(const auto&p:candidates_)if(!rejected.count(p.consumer))pairs_.push_back(p);
    }
    const std::vector<PollingPair>& Pairs()const{return pairs_;}
    const PollingPair* Wait(uint32_t va)const {for(const auto&p:pairs_)if(va==p.reserve+122)return &p;return nullptr;}
    const PollingPair* Publish(uint32_t va)const {for(const auto&p:pairs_)if(va==p.release+25)return &p;return nullptr;}
private:
    std::span<const uint8_t> Bytes(uint32_t va,size_t n)const {
        auto offset=a_.img.Offset(va);auto*s=a_.img.SectionAt(va);
        if(offset<0||!s||uint64_t(offset)+n>a_.img.file.size()||uint64_t(va)+n>uint64_t(s->va)+s->rsize)return {};
        return {a_.img.file.data()+offset,n};
    }
    static uint32_t Word(std::span<const uint8_t>b,size_t at){return uint32_t(b[at])|uint32_t(b[at+1])<<8|uint32_t(b[at+2])<<16|uint32_t(b[at+3])<<24;}
    static bool Shape(std::span<const uint8_t>b,std::initializer_list<unsigned> reloc,uint64_t expected) {
        if(b.empty())return false;uint64_t hash=14695981039346656037ull;
        for(unsigned i=0;i<b.size();++i){bool masked=false;for(unsigned at:reloc)masked|=i>=at&&i<at+4;hash=(hash^(masked?0:b[i]))*1099511628211ull;}
        return hash==expected;
    }
    bool Writable(uint32_t va,uint32_t n)const {auto*s=a_.img.SectionAt(va);return s&&(s->flags&xbe::kWritable)&&uint64_t(va)+n<=uint64_t(s->va)+s->vsize;}
    bool Whole(uint32_t begin,uint32_t n)const {
        if(!a_.functions.count(begin)||a_.cfg.trace.count(begin))return false;
        auto body=a_.Body(begin);uint32_t next=begin;
        for(uint32_t at:body){auto*in=a_.InsnAt(at);if(at!=next||!in||!in->len)return false;next+=in->len;}
        if(next!=begin+n)return false;
        auto interior=[&](uint32_t at){return at>begin&&at<begin+n;};
        for(uint32_t at:a_.functions)if(interior(at))return false;
        for(uint32_t at:a_.continuations)if(interior(at))return false;
        for(const auto&[va,in]:a_.insns_)if((in.flow==Flow::Jcc||in.flow==Flow::Jmp||in.flow==Flow::Call)&&
            interior(in.target)&&!(va>=begin&&va<begin+n))return false;
        for(const auto&[va,jt]:a_.jump_tables)for(uint32_t at:jt.targets)if(interior(at))return false;
        for(const auto&[va,hook]:a_.cfg.hooks){
            if(va>=begin&&va<begin+n)return false;
            for(auto*e:{&hook.on_true,&hook.on_false})if(e->set&&!e->ret&&interior(e->to))return false;
        }
        for(const auto&[name,at]:a_.cfg.symbols)if(at>=begin&&at<begin+n)return false;
        for(const auto&[name,at]:a_.cfg.data)if(at>=begin&&at<begin+n)return false;
        return true;
    }
    const Analysis&a_;std::vector<PollingPair>candidates_,pairs_;
};
} // namespace temp_recomp
