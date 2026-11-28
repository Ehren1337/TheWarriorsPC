// SPDX-License-Identifier: MIT
// Guest formatting and cdecl adapters carried forward from the bundled kernel.

static bool BoundedFields(std::string_view spec) {
    size_t cursor = 1;  // Skip '%'.
    while (cursor < spec.size() && std::string_view("-+ #0").find(spec[cursor]) != std::string_view::npos)
        ++cursor;
    const auto field = [&] {
        unsigned value = 0;
        while (cursor < spec.size() && spec[cursor] >= '0' && spec[cursor] <= '9') {
            if (value <= 1024)
                value = value * 10 + unsigned(spec[cursor] - '0');
            ++cursor;
        }
        return value <= 1024;
    };
    if (!field()) return false;
    if (cursor < spec.size() && spec[cursor] == '.') {
        ++cursor;
        if (!field()) return false;
    }
    return cursor == spec.size();
}

static std::string FormatGuest(uint32_t format, uint32_t arguments, bool trim) {
    const auto text = ReadCString(format);
    std::string output;
    for (size_t cursor = 0; cursor < text.size(); ++cursor) {
        if (text[cursor] != '%') {
            output += text[cursor];
            continue;
        }

        const size_t first = cursor++;
        std::string spec = "%";
        while (cursor < text.size() &&
               std::string_view("-+ #0123456789.lhI").find(text[cursor]) != std::string_view::npos) {
            const auto character = text[cursor++];
            if (character != 'l' && character != 'h' && character != 'I')
                spec += character;
        }
        if (cursor == text.size()) break;
        const char kind = text[cursor];

        if (kind == '%') {
            output += '%';
            continue;
        }
        if (kind == 's') {
            output += ReadCString(R32(arguments), 256);
            arguments += 4;
            continue;
        }

        // Build a single host conversion from validated syntax and pass only
        // the corresponding promoted C type. The original integer path
        // consumes one guest word irrespective of its size modifiers.
        if (!BoundedFields(spec) || std::string_view("diouxXpcfge").find(kind) == std::string_view::npos) {
            output.append(text, first);
            break;
        }
        spec += kind == 'p' ? 'x' : kind;
        char buffer[512];
        int used;
        if (kind == 'f' || kind == 'g' || kind == 'e') {
            double value;
            std::memcpy(&value, HostPtr(arguments), sizeof(value));
            arguments += 8;
            used = std::snprintf(buffer, sizeof(buffer), spec.c_str(), value);
        } else {
            const auto value = R32(arguments);
            arguments += 4;
            if (kind == 'd' || kind == 'i' || kind == 'c')
                used = std::snprintf(buffer, sizeof(buffer), spec.c_str(), static_cast<int32_t>(value));
            else
                used = std::snprintf(buffer, sizeof(buffer), spec.c_str(), value);
        }
        if (used > 0) output += buffer;
    }
    while (trim && !output.empty() && (output.back() == '\n' || output.back() == '\r'))
        output.pop_back();
    return output;
}

static void DbgPrintEntry(X86Context& ctx, uint8_t*) {
    LOGI("DbgPrint: %s", FormatGuest(R32(ctx.esp + 4), ctx.esp + 8, true).c_str());
    ctx.eax = 0;
    ctx.esp += 4;  // cdecl
}
static const bool kreg_DbgPrint = (RegisterExport(8, "DbgPrint", DbgPrintEntry), true);

static void SprintfEntry(X86Context& ctx, uint8_t*) {
    const auto output = FormatGuest(R32(ctx.esp + 8), ctx.esp + 12, false);
    std::memcpy(HostPtr(R32(ctx.esp + 4)), output.c_str(), output.size() + 1);
    ctx.eax = uint32_t(output.size());
    ctx.esp += 4;
}

static void SnprintfEntry(X86Context& ctx, uint8_t*) {
    const auto output = FormatGuest(R32(ctx.esp + 12), ctx.esp + 16, false);
    const uint32_t count = R32(ctx.esp + 8);
    const auto copy = std::min<size_t>(output.size() + 1, count);
    std::memcpy(HostPtr(R32(ctx.esp + 4)), output.c_str(), copy);
    // Xbox cdecl truncation fills the buffer and returns -1.
    ctx.eax = output.size() < count ? uint32_t(output.size()) : 0xffffffffu;
    ctx.esp += 4;
}
static const bool kreg_RtlSprintf = (RegisterExport(362, "RtlSprintf", SprintfEntry), true);
static const bool kreg_RtlSnprintf = (RegisterExport(361, "RtlSnprintf", SnprintfEntry), true);

