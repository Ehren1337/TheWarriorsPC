// SPDX-License-Identifier: MIT
// From the project's modified XboxXBERecomp recompiler. See LICENSE.

#pragma once
#include <filesystem>
#include <map>
#include <set>
#include <string>

#include "analysis.h"
#include "indexed_source_sites.h"
#include "native_device_io_regions.h"
#include "vertex_attribute_groups.h"
#include "presentation_setup_regions.h"
#include "polling_regions.h"
#include "memory_poll_regions.h"
#include "movie_wait_recognition.h"
#include "present_throttle_recognition.h"
#include "crt_decimal_recognition.h"
#include "crt_case_inlining.h"
#include "flag_returns.h"
#include "crt_buffered_output_recognition.h"
#include "plain_decimal_recognition.h"
#include "inflate_tokens_recognition.h"
#include "inflate_table_recognition.h"
#include "crc32_recognition.h"
#include "signed_vertex_quantization_recognition.h"
#include "buffered_field_group_recognition.h"
#include "control_word_decoder_recognition.h"
#include "unit_remainder_recognition.h"
#include "packed_vertex_batch_recognition.h"
#include "constant_header_trace_sites.h"
#include "uniform_preparation_metadata.h"
#include "primitive_loop_metadata.h"
#include "gather_primitive_metadata.h"
#include <memory>

class CodeGen {
public:
    CodeGen(const Analysis& an, std::filesystem::path out,
            std::map<uint32_t, temp_recomp::IndexedSourceSite> indexed_source_sites = {})
        : an_(an), out_(std::move(out)), indexed_source_sites_(std::move(indexed_source_sites)),
        attribute_groups_(an.cfg.native_attribute_batches?std::make_unique<temp_recomp::VertexAttributeGroups>(an):nullptr),
        presentation_regions_(an.cfg.native_presentation_setup?std::make_unique<temp_recomp::PresentationSetupRegions>(an):nullptr),
        polling_regions_(an.cfg.native_polling_notifications?std::make_unique<temp_recomp::PollingRegions>(an):nullptr),
        device_io_regions_(std::make_unique<temp_recomp::NativeDeviceIoRegions>(an)),
        memory_poll_regions_(std::make_unique<temp_recomp::MemoryPollRegions>(an)),
        constant_header_sites_(temp_recomp::FindConstantHeaderTraceSites(an)) {
        if(polling_regions_)for(const auto&pair:polling_regions_->Pairs())memory_poll_regions_->Exclude(pair.consumer);
    }
    bool Run();

private:
    struct Op {
        const ZydisDecodedOperand* o = nullptr;
        std::string ea;  // name of the address temp when memory
    };

    std::string EmitFunction(uint32_t entry);
    bool CheckHooks(const std::vector<uint32_t>& funcs) const;
    int RetBytes(const std::vector<uint32_t>& body) const;  // the one ret n of a body, or -1
    void EmitHooks(uint32_t va, bool after);
    void EmitInsn(uint32_t va, const ZydisDecodedInstruction& in, const ZydisDecodedOperand* ops,
                  uint32_t next_body, std::optional<uint32_t> crt_policy_entry = {});

    // operand helpers
    std::string RegRead(ZydisRegister r) const;
    std::string RegWrite(ZydisRegister r, const std::string& v) const;
    std::string AddrExpr(const ZydisDecodedOperand& o, bool with_segment = true) const;
    std::string Read(const ZydisDecodedOperand& o, const std::string& ea) const;
    std::string Write(const ZydisDecodedOperand& o, const std::string& ea, const std::string& v) const;
    std::string Mem(unsigned bits, const std::string& ea) const;
    std::string CType(unsigned bits, bool is_signed = false) const;

    std::string Cond(ZydisMnemonic m);
    std::string Target(uint32_t t);  // goto or tail call
    std::string Hex(uint32_t v) const;
    std::string FuncName(uint32_t va) const;
    void Line(const std::string& s) { body_ += s; body_ += '\n'; }
    void Unimpl(uint32_t va, const ZydisDecodedInstruction& in, const ZydisDecodedOperand* ops);
    std::string Text(uint32_t va, const ZydisDecodedInstruction& in, const ZydisDecodedOperand* ops) const;

    // instruction groups
    bool EmitInteger(uint32_t va, const ZydisDecodedInstruction& in, const ZydisDecodedOperand* ops);
    bool EmitString(uint32_t va, const ZydisDecodedInstruction& in, const ZydisDecodedOperand* ops);
    bool EmitX87(uint32_t va, const ZydisDecodedInstruction& in, const ZydisDecodedOperand* ops);
    bool EmitX87FloatCopy(const ZydisDecodedInstruction& load, const ZydisDecodedOperand* source,
                          uint32_t store_va, uint32_t following_va);
    struct X87FloatCopies {
        std::set<uint32_t> loads;
        std::map<uint32_t, uint32_t> stores;
    };
    X87FloatCopies PlanX87FloatCopies(uint32_t entry, const std::vector<uint32_t>& body) const;
    bool EmitSse(uint32_t va, const ZydisDecodedInstruction& in, const ZydisDecodedOperand* ops);
    bool EmitMmx(uint32_t va, const ZydisDecodedInstruction& in, const ZydisDecodedOperand* ops);

    const Analysis& an_;
    std::filesystem::path out_;
    std::map<uint32_t, temp_recomp::IndexedSourceSite> indexed_source_sites_;
    std::unique_ptr<temp_recomp::VertexAttributeGroups> attribute_groups_;
    std::vector<temp_recomp::PrimitiveLoopEffects> primitive_regions_;
    std::map<uint32_t,temp_recomp::VertexAttributeWriterKind>primitive_calls_;
    std::map<uint32_t,size_t>primitive_prepared_calls_;
    std::map<uint32_t,size_t>stack_uniform_direct24_calls_;
    std::map<uint32_t,size_t>stack_source_calls_;
    std::vector<temp_recomp::GatherPrimitiveRegion>gather_regions_;
    std::map<uint32_t,temp_recomp::VertexAttributeWriterKind>gather_calls_;
    std::map<uint32_t,size_t>gather_prepared_calls_;
    std::vector<temp_recomp::UniformPreparationEffects> preparation_regions_;
    std::map<uint32_t,uint32_t>preparation_calls_;
    std::set<uint32_t>preparation_helpers_;
    std::set<uint32_t>callback_identity_entries_;
    size_t attribute_batch_count_ = 0;
    size_t presentation_setup_count_ = 0;
    size_t polling_waits_=0,polling_publications_=0;
    std::set<uint32_t> polling_partition_words_;
    std::unique_ptr<temp_recomp::PollingRegions> polling_regions_;
    std::unique_ptr<temp_recomp::PresentationSetupRegions> presentation_regions_;
    std::unique_ptr<temp_recomp::NativeDeviceIoRegions> device_io_regions_;
    std::unique_ptr<temp_recomp::MemoryPollRegions> memory_poll_regions_;
    std::set<uint32_t> memory_poll_partition_words_;
    std::map<uint32_t,temp_recomp::ConstantHeaderTraceSite>constant_header_sites_;
    enum class MovieOp { None, Retry, Refuse, AudioGuard, AudioStart, AudioQuery, AudioClock, AudioRecovery,
                         AudioFill, AudioEmptyPrevious, AudioEmptyAvailable, Compare, IdleStore,
                         Service, Acquire, Release, WaitImport, ReleaseImport, FrameRetry, FrameCompare };
    std::optional<temp_recomp::MovieWaitCandidate> movie_wait_;
    std::optional<temp_recomp::MovieFrameWaitCandidate> movie_frame_wait_;
    std::optional<temp_recomp::PresentThrottle> present_throttle_;
    bool PresentThrottleCall(uint32_t at) const { return present_throttle_ && at == present_throttle_->delay_call; }
    std::optional<temp_recomp::CrtCaseCompare> crt_case_compare_;
    std::map<uint32_t, std::set<uint32_t>> crt_buffered_writers_;
    std::set<uint32_t> crt_inline_byte_writers_;
    std::map<uint32_t, temp_recomp::DecimalCoefficientRoutine> decimal_prefixes_;
    std::map<uint32_t, temp_recomp::DecimalProductRoutine> decimal_products_;
    std::map<uint32_t, temp_recomp::PlainDecimalCall> plain_decimals_;
    std::map<uint32_t, temp_recomp::InflateTokensRoutine> inflate_tokens_;
    std::set<uint32_t> inflate_table_builders_;
    std::map<uint32_t, temp_recomp::Crc32Routine> crc32_;
    std::map<uint32_t, temp_recomp::SignedVertexQuantizationRoutine> signed_vertex_quantization_;
    std::map<uint32_t, temp_recomp::BufferedFieldReader> buffered_field_groups_;
    std::map<uint32_t, temp_recomp::ControlWordDecoder> control_word_decoders_;
    std::map<uint32_t, temp_recomp::UnitRemainderRoutine> unit_remainders_;
    std::map<uint32_t, temp_recomp::PackedVertexBatchPlan> packed_vertex_batches_;
    std::map<uint32_t,MovieOp> movie_sites_;
    MovieOp MovieOperation(uint32_t at) const {
        const auto it=movie_sites_.find(at);
        return it==movie_sites_.end() ? MovieOp::None : it->second;
    }
    std::set<uint32_t>emitted_constant_stores_;
    std::string native_io_read_,native_io_write_;
    size_t native_device_polls_=0,native_cache_requests_=0,native_framebuffer_stores_=0,native_hdtv_clocks_=0;
    std::string body_;
    uint32_t entry_ = 0;
    std::set<uint32_t> body_set_;
    std::set<uint32_t> labels_;
    temp_recomp::FlagReturns flag_returns_;
    // cmp/test peephole
    struct Pending {
        bool valid = false;
        bool is_test = false;
        unsigned bits = 32;
    } pending_;
    std::map<std::string, size_t> unimpl_;
    size_t insn_count_ = 0;
    int ret_bytes_ = -1;
    bool local_x87_ = false;
    X87FloatCopies x87_float_copies_;
};
