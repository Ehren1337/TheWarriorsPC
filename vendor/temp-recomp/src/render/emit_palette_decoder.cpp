#include "decode_and_expand_palette.h"

#include <fstream>
#include <iostream>
#include <string_view>

static bool WriteShader(const char* path, std::string_view source) {
    std::ofstream output(path, std::ios::binary);
    output << source;
    output.close();
    return bool(output);
}

int main(int argc, char** argv) {
    if (argc != 3 && argc != 5 && argc != 7) {
        std::cerr << "Expected palette outputs, optionally followed by array and image outputs\n";
        return 1;
    }
    if (!WriteShader(argv[1], temp_recomp::DecodeAndExpandPaletteShader("1")) ||
        !WriteShader(argv[2], temp_recomp::DecodeAndExpandPaletteShader("0"))) {
        std::cerr << "Unable to write the palette decoder shaders\n";
        return 1;
    }
    if (argc >= 5 && (!WriteShader(argv[3], temp_recomp::GpuImageDecodeArraySliceShader("1")) ||
                      !WriteShader(argv[4], temp_recomp::GpuImageDecodeArraySliceShader("0")))) {
        std::cerr << "Unable to write the array decoder shaders\n";
        return 1;
    }
    if (argc == 7 && (!WriteShader(argv[5], temp_recomp::GpuImageDecodeShader("1")) ||
                     !WriteShader(argv[6], temp_recomp::GpuImageDecodeShader("0")))) {
        std::cerr << "Unable to write the image decoder shaders\n";
        return 1;
    }
}
