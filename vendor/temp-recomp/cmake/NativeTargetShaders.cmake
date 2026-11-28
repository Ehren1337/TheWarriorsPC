include_guard(GLOBAL)

function(_temp_recomp_compile_target_shader target input output profile entry symbol)
    get_filename_component(output_dir "${output}" DIRECTORY)
    set(compile_flags ${ARGN})
    if(NOT compile_flags)
        set(compile_flags /O3 /Ges)
    endif()
    add_custom_command(OUTPUT "${output}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${output_dir}"
        COMMAND "${TEMP_RECOMP_FXC}" /nologo ${compile_flags} /T "${profile}" /E "${entry}"
            /Vn "${symbol}" /Fh "${output}" "${input}"
        DEPENDS "${input}" "${TEMP_RECOMP_FXC}" VERBATIM)
    target_sources(${target} PRIVATE "${output}")
endfunction()

function(_temp_recomp_configure_image_decoders target shader_dir output_dir)
    if(NOT TARGET temp_recomp_emit_palette_decoder)
        add_executable(temp_recomp_emit_palette_decoder EXCLUDE_FROM_ALL
            "${shader_dir}/emit_palette_decoder.cpp")
        target_compile_features(temp_recomp_emit_palette_decoder PRIVATE cxx_std_20)
    endif()

    set(fast_source "${output_dir}/decode-expand-fast.hlsl")
    set(reference_source "${output_dir}/decode-expand-reference.hlsl")
    set(array_fast_source "${output_dir}/decode-array-fast.hlsl")
    set(array_reference_source "${output_dir}/decode-array-reference.hlsl")
    set(image_fast_source "${output_dir}/decode-image-fast.hlsl")
    set(image_reference_source "${output_dir}/decode-image-reference.hlsl")
    add_custom_command(OUTPUT "${fast_source}" "${reference_source}" "${array_fast_source}" "${array_reference_source}"
                              "${image_fast_source}" "${image_reference_source}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${output_dir}"
        COMMAND temp_recomp_emit_palette_decoder "${fast_source}" "${reference_source}" "${array_fast_source}" "${array_reference_source}"
                                                "${image_fast_source}" "${image_reference_source}"
        DEPENDS temp_recomp_emit_palette_decoder VERBATIM)
    _temp_recomp_compile_target_shader(${target} "${fast_source}"
        "${output_dir}/decode-expand-fast.generated.h" cs_5_0 main DecodeExpandFast)
    _temp_recomp_compile_target_shader(${target} "${reference_source}"
        "${output_dir}/decode-expand-reference.generated.h" cs_5_0 main DecodeExpandReference)
    _temp_recomp_compile_target_shader(${target} "${array_fast_source}"
        "${output_dir}/decode-array-fast.generated.h" cs_5_0 main DecodeArrayFast)
    _temp_recomp_compile_target_shader(${target} "${array_reference_source}"
        "${output_dir}/decode-array-reference.generated.h" cs_5_0 main DecodeArrayReference)
    _temp_recomp_compile_target_shader(${target} "${image_fast_source}"
        "${output_dir}/decode-image-fast.generated.h" cs_5_0 main DecodeImageFast)
    _temp_recomp_compile_target_shader(${target} "${image_reference_source}"
        "${output_dir}/decode-image-reference.generated.h" cs_5_0 main DecodeImageReference)
    _temp_recomp_compile_target_shader(${target} "${shader_dir}/packed_palette_mip_chain.hlsl"
        "${output_dir}/packed-palette-mip-chain.generated.h" cs_5_1 main PackedPaletteMipChainCS)
    _temp_recomp_compile_target_shader(${target} "${shader_dir}/packed_palette_mip_chain.hlsl"
        "${output_dir}/packed-palette-128.generated.h" cs_5_1 main PackedPalette128CS
        /O3 /Ges /D TEMP_RECOMP_PACKED_PALETTE_128=1)
endfunction()

function(_temp_recomp_configure_fullscreen_shader target shader_dir output_dir literal name symbol)
    # Reuse the SDK shader text for the source-only fallback and the build-time
    # compiler. Extract the raw literal without changing any shader bytes.
    set(header "${shader_dir}/d3d12_fullscreen_pipelines.h")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${header}")
    file(READ "${header}" contents)
    set(begin "inline constexpr char ${literal}[] = R\"(")
    string(FIND "${contents}" "${begin}" first)
    if(first EQUAL -1)
        message(FATAL_ERROR "Native fullscreen shader ${literal} is missing")
    endif()
    string(LENGTH "${begin}" length)
    math(EXPR first "${first} + ${length}")
    string(SUBSTRING "${contents}" ${first} -1 tail)
    string(FIND "${tail}" ")\";" last)
    if(last LESS 1)
        message(FATAL_ERROR "Native fullscreen shader ${literal} is incomplete")
    endif()
    string(SUBSTRING "${tail}" 0 ${last} shader_text)
    set(input "${output_dir}/${name}.hlsl")
    file(CONFIGURE OUTPUT "${input}" CONTENT "@shader_text@" @ONLY)
    _temp_recomp_compile_target_shader(${target} "${input}"
        "${output_dir}/${name}-vs.generated.h" vs_5_0 vs "${symbol}VS" ${ARGN})
    _temp_recomp_compile_target_shader(${target} "${input}"
        "${output_dir}/${name}-ps.generated.h" ps_5_0 psmain "${symbol}PS" ${ARGN})
endfunction()

# For targets compiling the renderer directly, pass its source to scope the generated include path.
function(temp_recomp_configure_target_shaders target sdk_root)
    set(sdk_bin "$ENV{WindowsSdkVerBinPath}/x64")
    set(sdk_root_bin "$ENV{WindowsSdkDir}")
    if(NOT sdk_root_bin)
        set(sdk_root_bin "$ENV{ProgramFiles\(x86\)}/Windows Kits/10")
    endif()
    file(GLOB installed_compilers LIST_DIRECTORIES FALSE "${sdk_root_bin}/bin/*/x64/fxc.exe")
    list(SORT installed_compilers COMPARE NATURAL ORDER DESCENDING)
    foreach(compiler IN LISTS installed_compilers)
        get_filename_component(compiler_dir "${compiler}" DIRECTORY)
        list(APPEND sdk_bin "${compiler_dir}")
    endforeach()
    find_program(TEMP_RECOMP_FXC NAMES fxc HINTS ${sdk_bin} REQUIRED)

    set(shader_dir "${sdk_root}/src/render")
    set(output_dir "${CMAKE_CURRENT_BINARY_DIR}/native-target-shaders/${target}")
    _temp_recomp_configure_image_decoders(${target} "${shader_dir}" "${output_dir}")
    _temp_recomp_configure_fullscreen_shader(${target} "${shader_dir}" "${output_dir}"
        kUnscaledHlsl unscaled-present kUnscaledPresent)
    _temp_recomp_configure_fullscreen_shader(${target} "${shader_dir}" "${output_dir}"
        kLinearPresentHlsl linear-present kLinearPresent)
    # Match the runtime DXBC shader prepare flags for scaling and premultiplied blits.
    _temp_recomp_configure_fullscreen_shader(${target} "${shader_dir}" "${output_dir}"
        kBlitHlsl fullscreen-blit kFullscreenBlit /O1)
    set(projection "${shader_dir}/retained_target_projection.hlsl")
    _temp_recomp_compile_target_shader(${target} "${shader_dir}/linear_depth_pack.hlsl"
        "${output_dir}/linear_depth_pack.generated.h" cs_5_0 PackDepth kLinearDepthPackCS)
    _temp_recomp_compile_target_shader(${target} "${projection}"
        "${output_dir}/retained_projection_vs.generated.h" vs_5_0 vs kRetainedProjectionVS)
    _temp_recomp_compile_target_shader(${target} "${projection}"
        "${output_dir}/retained_projection_color.generated.h" ps_5_0 CopyColor kRetainedColorPS)
    _temp_recomp_compile_target_shader(${target} "${projection}"
        "${output_dir}/retained_projection_depth.generated.h" ps_5_0 CopyDepth kRetainedDepthPS)
    _temp_recomp_compile_target_shader(${target} "${projection}"
        "${output_dir}/retained_projection_stencil.generated.h" ps_5_0 CopyStencilBit kRetainedStencilPS)
    if(ARGC GREATER 2)
        set_property(SOURCE "${ARGV2}" TARGET_DIRECTORY "${target}" APPEND PROPERTY
            INCLUDE_DIRECTORIES "${output_dir}")
    endif()
endfunction()
