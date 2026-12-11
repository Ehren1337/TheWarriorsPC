// Opt-in diagnostic (XBE_SYNC_REPORT): state that reached a draw before its
// command did.
#pragma once
#include <bitset>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

namespace xdk {
// A primitive the command walker submits takes part of its state from the
// title's CPU tables (render states and texture stage states the library
// applies lazily). The title is paused while the walker consumes what it
// pushed, so every such primitive in one walk reads the tables as they stand
// at the end of that walk. A word whose table value differs from the previous
// walk's end, while no command that sends it has been walked yet, was set by
// the title after this primitive was pushed: the draw reads it early (PGR's car
// shadow and flyby fog colour). Reports each word once; changes nothing.
//
// XBE_SYNC_REPORT=1 lists only words this draw uses from the table.
// XBE_SYNC_REPORT=2 lists every watched word, including those the native path
// takes from the command stream or never reads, to check those decoders.
class SourceStateLag {
public:
    struct Range { uint16_t first, last; };  // inclusive command methods
    // How the native draw uses the table word.
    enum class Use : uint8_t {
        Always,       // every draw reads it from the table
        FixedVertex,  // fixed-function vertex draws read it (lighting, texture transforms)
        FixedPixel,   // draws without a command-built pixel program read it
        Commanded,    // the native path follows the command stream once it is sent
        Unused,       // no native consumer
    };
    struct Watch {
        std::string name;
        uint32_t offset;  // byte offset of the CPU word from its table's base
        bool texture;     // texture stage table, else render state table
        Use use;
        std::vector<Range> methods;
    };
    struct Finding { const Watch* watch; uint32_t was, now; };
    struct Context { bool fixed_vertex, fixed_pixel; };

    // 0 off, 1 words the draw uses, 2 every watched word.
    static int Requested() {
        static const int level = [] {
            const char* value = std::getenv("XBE_SYNC_REPORT");
            if (!value) return 0;
            if (!std::strcmp(value, "1")) return 1;
            if (!std::strcmp(value, "2")) return 2;
            return 0;
        }();
        return level;
    }

    // older: the 3925 table layout; else the later one. stage_words: words
    // per texture stage in the CPU texture state table.
    SourceStateLag(bool older, uint32_t stage_words, bool every_word = false) : every_(every_word) {
        AddRenderStates(older);
        AddTextureStages(older, stage_words);
        start_.assign(watch_.size(), 0);
        reported_.assign(watch_.size(), false);
    }

    const std::vector<Watch>& Watched() const { return watch_; }

    // Every method word the walker consumes, subchannel zero.
    void Command(uint32_t method) {
        if (method < 0x2000) seen_.set(method / 4);
    }
    // At the end of each walk: the tables now match what has been sent.
    template <class Read>
    void WalkEnd(Read&& read) {
        for (size_t i = 0; i < watch_.size(); ++i) start_[i] = read(watch_[i]);
        seen_.reset();
        started_ = true;
    }
    // Before a walker-submitted primitive's deferred state is read.
    template <class Read, class Report>
    void Draw(const Context& context, Read&& read, Report&& report) {
        if (!started_) return;
        for (size_t i = 0; i < watch_.size(); ++i) {
            if (reported_[i] || !Relevant(watch_[i].use, context)) continue;
            const uint32_t now = read(watch_[i]);
            if (now == start_[i] || Sent(watch_[i])) continue;
            reported_[i] = true;
            report(Finding{&watch_[i], start_[i], now});
        }
    }

private:
    std::vector<Watch> watch_;
    std::vector<uint32_t> start_;
    std::vector<bool> reported_;
    std::bitset<0x800> seen_;
    bool started_ = false, every_ = false;

    bool Relevant(Use use, const Context& context) const {
        if (every_) return true;
        switch (use) {
        case Use::Always: return true;
        case Use::FixedVertex: return context.fixed_vertex;
        case Use::FixedPixel: return context.fixed_pixel;
        default: return false;
        }
    }
    bool Sent(const Watch& w) const {
        for (const auto& r : w.methods)
            for (uint32_t m = r.first; m <= r.last; m += 4)
                if (seen_.test(m / 4)) return true;
        return false;
    }

    void AddRenderStates(bool older) {
        // Native render state index -> CPU table index: 3925 keeps fewer
        // deferred slots and refreshes complex states from its own order.
        const auto table = [older](unsigned rs) -> int {
            if (!older) return rs <= 135 ? int(rs) : -1;
            if (rs >= 92 && rs <= 123) return int(rs - 10);
            if (rs >= 136 && rs <= 154) return int(rs - 20);
            if (rs >= 156 && rs <= 164) return int(rs - 21);
            return -1;
        };
        const auto add = [&](unsigned rs, std::string name, Use use, std::initializer_list<Range> methods) {
            const int index = table(rs);
            if (index >= 0) watch_.push_back({std::move(name), uint32_t(index) * 4, false, use, methods});
        };
        constexpr Range kFogParams{0x9c0, 0x9c8};
        const auto Fog = Use::Commanded, Lit = Use::FixedVertex, Raster = Use::Commanded;
        add(92, "D3DRS_FOGENABLE", Fog, {{0x2a4, 0x2a4}});
        add(93, "D3DRS_FOGTABLEMODE", Fog, {{0x29c, 0x2a0}, kFogParams});
        add(94, "D3DRS_FOGSTART", Fog, {kFogParams});
        add(95, "D3DRS_FOGEND", Fog, {kFogParams});
        add(96, "D3DRS_FOGDENSITY", Fog, {kFogParams});
        add(97, "D3DRS_RANGEFOGENABLE", Fog, {{0x2a0, 0x2a0}});
        for (unsigned s = 0; s < 4; ++s) {
            const auto address = uint16_t(0x1b08 + s * 0x40);
            add(98 + s, "D3DRS_WRAP" + std::to_string(s), Use::Unused, {{address, address}});
        }
        // The older path follows the sent lighting switch (InlineLightingState).
        add(102, "D3DRS_LIGHTING", older ? Use::Commanded : Lit, {{0x314, 0x314}});
        add(103, "D3DRS_SPECULARENABLE", Lit, {{0x3b8, 0x3b8}, {0x294, 0x294}});
        add(104, "D3DRS_LOCALVIEWER", Lit, {{0x294, 0x294}});
        add(105, "D3DRS_COLORVERTEX", Lit, {{0x298, 0x298}});
        for (unsigned rs = 106; rs <= 109; ++rs) add(rs, "D3DRS_BACK*MATERIALSOURCE", Use::Unused, {{0x298, 0x298}});
        for (unsigned rs = 110; rs <= 113; ++rs) add(rs, "D3DRS_*MATERIALSOURCE", Lit, {{0x298, 0x298}});
        add(114, "D3DRS_BACKAMBIENT", Use::Unused, {{0x17a0, 0x17bc}});
        add(115, "D3DRS_AMBIENT", Lit, {{0xa10, 0xa1c}, {0x3a8, 0x3b4}, {0x1000, 0x13fc}});
        add(116, "D3DRS_POINTSIZE", Use::Unused, {{0x43c, 0x43c}});
        for (unsigned rs = 117; rs <= 123; ++rs) add(rs, "D3DRS_POINT*", Use::Unused, {{0x318, 0x318}, {0xa1c, 0xa5c}});
        add(136, "D3DRS_PSTEXTUREMODES", Use::FixedPixel, {{0x1e70, 0x1e70}});
        // The older path follows the sent skin mode (InlineLightingState).
        add(137, "D3DRS_VERTEXBLEND", older ? Use::Commanded : Lit, {{0x328, 0x328}});
        // The older path draws with the colour last sent (InlineFogState).
        add(138, "D3DRS_FOGCOLOR", older ? Use::Commanded : Use::Always, {{0x2a8, 0x2a8}});
        add(139, "D3DRS_FILLMODE", Use::Always, {{0x38c, 0x38c}});
        add(140, "D3DRS_BACKFILLMODE", Use::Unused, {{0x390, 0x390}});
        add(141, "D3DRS_TWOSIDEDLIGHTING", Use::Always, {{0x17c4, 0x17c4}});
        add(142, "D3DRS_NORMALIZENORMALS", Lit, {{0x3a4, 0x3a4}});
        add(143, "D3DRS_ZENABLE", Raster, {{0x30c, 0x30c}, {0x1d78, 0x1d78}});
        add(144, "D3DRS_STENCILENABLE", Raster, {{0x32c, 0x32c}});
        add(145, "D3DRS_STENCILFAIL", Raster, {{0x370, 0x370}});
        add(146, "D3DRS_FRONTFACE", Raster, {{0x3a0, 0x3a0}});
        add(147, "D3DRS_CULLMODE", Raster, {{0x308, 0x308}, {0x39c, 0x39c}});
        add(148, "D3DRS_TEXTUREFACTOR", Use::FixedPixel, {{0xa60, 0xa9c}, {0x1e20, 0x1e24}});
        // Depth bias reaches the pipeline through the command-built draw controls.
        add(149, "D3DRS_ZBIAS", Use::Unused, {{0x330, 0x338}, {0x384, 0x388}});
        add(150, "D3DRS_LOGICOP", Use::Unused, {{0x17bc, 0x17c0}});
        add(151, "D3DRS_EDGEANTIALIAS", Use::Unused, {{0x320, 0x324}});
        add(152, "D3DRS_MULTISAMPLEANTIALIAS", Use::Unused, {{0x1d7c, 0x1d7c}});
        add(153, "D3DRS_MULTISAMPLEMASK", Use::Unused, {{0x1d7c, 0x1d7c}});
        add(154, "D3DRS_MULTISAMPLEMODE", Use::Unused, {{0x1d7c, 0x1d7c}, {0x200, 0x20c}});
        // The table refresh replaces the command-written comparison.
        add(156, "D3DRS_SHADOWFUNC", Use::Always, {{0x1e6c, 0x1e6c}});
        add(157, "D3DRS_LINEWIDTH", Use::Unused, {{0x380, 0x380}});
        add(158, "D3DRS_SAMPLEALPHA", Use::Unused, {{0x1d7c, 0x1d7c}});
        for (unsigned rs = 159; rs <= 164; ++rs)
            add(rs, "render state " + std::to_string(rs), Use::Unused, {});
    }

    void AddTextureStages(bool older, uint32_t stage_words) {
        // Native texture stage word -> CPU word in its stage.
        const auto source = [older](unsigned n) -> int {
            if (!older) return n <= 21 ? int(n) : -1;
            if (n <= 10) return int(n + 10);
            if (n == 11) return 21;
            if (n <= 21) return int(n - 12);
            return n <= 30 ? int(n) : -1;
        };
        static const char* const kNames[31] = {
            "ADDRESSU", "ADDRESSV", "ADDRESSW", "MAGFILTER", "MINFILTER", "MIPFILTER", "MIPMAPLODBIAS",
            "MAXMIPLEVEL", "MAXANISOTROPY", "COLORKEYOP", "COLORSIGN", "ALPHAKILL", "COLOROP", "COLORARG0",
            "COLORARG1", "COLORARG2", "ALPHAOP", "ALPHAARG0", "ALPHAARG1", "ALPHAARG2", "RESULTARG",
            "TEXTURETRANSFORMFLAGS", "BUMPENVMAT00", "BUMPENVMAT01", "BUMPENVMAT11", "BUMPENVMAT10",
            "BUMPENVLSCALE", "BUMPENVLOFFSET", "TEXCOORDINDEX", "BORDERCOLOR", "COLORKEYCOLOR"};
        const std::vector<Range> kCombiner = {{0x260, 0x28c}, {0xa60, 0xadc}, {0x1e40, 0x1e78}};
        for (unsigned s = 0; s < 4; ++s) {
            const auto base = uint16_t(0x1b00 + s * 0x40);
            for (unsigned n = 0; n < 31; ++n) {
                const int index = source(n);
                if (index < 0) continue;
                std::vector<Range> methods;
                // Sampler, alpha kill, bump and border words follow the
                // stage's texture commands once sent (InlineTextureBindings).
                Use use = Use::Commanded;
                if (n <= 2) methods = {{uint16_t(base + 0x08), uint16_t(base + 0x08)}};
                else if (n <= 6 || n == 10) methods = {{uint16_t(base + 0x14), uint16_t(base + 0x14)}};
                else if (n <= 11) methods = {{uint16_t(base + 0x0c), uint16_t(base + 0x0c)}};
                else if (n <= 20) {
                    methods = kCombiner;
                    use = Use::FixedPixel;
                }
                else if (n == 21) {
                    methods = {{uint16_t(0x420 + s * 4), uint16_t(0x420 + s * 4)},
                               {uint16_t(0x6c0 + s * 64), uint16_t(0x6fc + s * 64)}};
                    // The older path follows the sent matrix enable (InlineTextureCoordinateState).
                    use = older ? Use::Commanded : Use::FixedVertex;
                }
                else if (n <= 25) methods = {{uint16_t(base + 0x28), uint16_t(base + 0x34)}};
                else if (n <= 27) methods = {{uint16_t(base + 0x38), uint16_t(base + 0x3c)}};
                else if (n == 28) methods = {{uint16_t(0x3c0 + s * 16), uint16_t(0x3cc + s * 16)}, {0x1760, 0x179c}};
                else if (n == 29) methods = {{uint16_t(base + 0x24), uint16_t(base + 0x24)}};
                else {
                    methods = {{0xae0, 0xaec}};
                    use = Use::FixedPixel;
                }
                watch_.push_back({"stage " + std::to_string(s) + " D3DTSS_" + kNames[n],
                                  (s * stage_words + uint32_t(index)) * 4, true, use, std::move(methods)});
            }
        }
    }
};
} // namespace xdk
