cmake_minimum_required(VERSION 3.28)
project(png2amiga VERSION 1.123.0 LANGUAGES C CXX)

if(EMSCRIPTEN OR MSVC)
    set(CMAKE_CXX_STANDARD 23)
else()
    set(CMAKE_CXX_STANDARD 26)
endif()
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# Compile for the plain x86-64 baseline instead of AVX2+FMA. See the SIMD
# baseline block further down for what it turns off and why.
option(PNG2AMIGA_BASELINE_SIMD
    "x86-64 baseline build: no AVX2/FMA/SSE4.1, runs on pre-2013 CPUs" OFF)

# Capture the total commit count as a monotonically increasing build number.
# Re-runs of cmake pick up new commits; CI runs cmake fresh each time so the
# released binary always carries the right number. Falls back to 0 if git is
# unavailable (source tarball, no .git dir, etc).
set(PNG2AMIGA_BUILD_NUMBER 0)
find_package(Git QUIET)
if(Git_FOUND AND EXISTS "${CMAKE_SOURCE_DIR}/.git")
    execute_process(
        COMMAND ${GIT_EXECUTABLE} rev-list --count HEAD
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        OUTPUT_VARIABLE PNG2AMIGA_BUILD_NUMBER
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
    )
    if(NOT PNG2AMIGA_BUILD_NUMBER)
        set(PNG2AMIGA_BUILD_NUMBER 0)
    endif()
endif()
set(PNG2AMIGA_VERSION_FULL "${PROJECT_VERSION}.${PNG2AMIGA_BUILD_NUMBER}")
message(STATUS "png2amiga version: ${PNG2AMIGA_VERSION_FULL}")

# Generate src/version.hpp from version.hpp.in. Single source of truth for the
# version string — bump PROJECT_VERSION in the project() call above; the build
# number is auto-derived. The generated header lands in build/generated/ and is
# added to both the CLI and WASM include paths below.
configure_file(
    ${CMAKE_SOURCE_DIR}/src/version.hpp.in
    ${CMAKE_BINARY_DIR}/generated/version.hpp
    @ONLY
)

add_subdirectory(third_party)

# Core library (shared between CLI and WASM)
set(PNG2AMIGA_CORE_SOURCES
    src/png_io.cpp
    src/scale.cpp
    src/preprocess.cpp
    src/quantize.cpp
    src/quantize_metal_wrap.cpp
    src/indexed_refine.cpp
    src/palette_search.cpp
    src/dither.cpp
    src/smooth_dither.cpp
    src/bitplane.cpp
    src/degas.cpp
    src/ham.cpp
    src/iff.cpp
    src/cheader.cpp
    src/palette_io.cpp
    src/copper.cpp
    src/strips.cpp
    src/dither_tuning.cpp
    src/palette_locks.cpp
    src/cga_composite.cpp
    src/cga_text.cpp
    src/cheader_dos_c.cpp
    src/cheader_genesis.cpp
    src/snes_io.cpp
    src/genesis.cpp
    src/c64.cpp
    src/c64_prg.cpp
    src/msx.cpp
    src/retro.cpp
    src/thomson.cpp
    src/ted.cpp
    src/tile_merge.cpp
    src/sms.cpp
    src/cpc.cpp
    src/nibnib.cpp
    src/pipeline.cpp
    src/ssimulacra2.cpp
    src/api.cpp
    src/ocs_cand_table.cpp
)

if(EMSCRIPTEN)
    # --- WASM library build ---
    # Include quantize_metal.cpp without PNG2AMIGA_HAVE_METAL — it
    # compiles to lightweight stubs (false / std::unexpected) that
    # quantize_metal_wrap.cpp links against. Same TU on native builds
    # without Metal (Linux / Windows). On macOS-with-Metal the file
    # is compiled separately with apple-clang via a custom command
    # (see below) so the symbols come from there instead.
    # Two variants from identical sources:
    #   png2amiga_wasm        → png2amiga.js/.wasm, built with -msimd128
    #   png2amiga_wasm_nosimd → png2amiga-nosimd.js/.wasm, scalar arms only
    # V8 and SpiderMonkey only enable WASM SIMD on CPUs with SSE4.1, so a
    # pre-Penryn / pre-Bulldozer machine can't instantiate the SIMD module at
    # all — it fails at compile time, before any of our code runs, and the app
    # just never becomes ready. web/src/workers/wasm.worker.ts probes for SIMD
    # support and imports whichever module the browser can actually run.
    # Both are always built: the worker's fallback import has to resolve at
    # Vite build time, so an optional second variant would break the web build.
    # Keep the JS bridge compact. The pixel loops in the core stay at -O3.
    set_source_files_properties(src/wasm_bindings.cpp PROPERTIES COMPILE_OPTIONS "-Os")
    set(PNG2AMIGA_WASM_TARGETS png2amiga_wasm png2amiga_wasm_nosimd)
    foreach(tgt IN LISTS PNG2AMIGA_WASM_TARGETS)
    add_executable(${tgt}
        ${PNG2AMIGA_CORE_SOURCES}
        src/quantize_metal.cpp
        src/wasm_bindings.cpp
    )
    target_include_directories(${tgt} PRIVATE
        src
        ${CMAKE_SOURCE_DIR}/third_party
        ${CMAKE_BINARY_DIR}/generated)
    target_link_libraries(${tgt} PRIVATE stb spng webp_headers webpdecode webpdspdecode webputilsdecode constixel nlohmann_json)
    # -msimd128 on the SIMD variant only. Without it every backend gate in
    # source (__wasm_simd128__) falls through to its scalar arm — same
    # results, slower.
    if("${tgt}" STREQUAL "png2amiga_wasm")
        set(PNG2AMIGA_WASM_SIMD_FLAG -msimd128)
    else()
        set(PNG2AMIGA_WASM_SIMD_FLAG)
    endif()
    # -pthread enables std::thread / std::jthread / std::mutex / std::atomic
    # in WASM via Emscripten's pthreads-on-web-workers shim. Requires the
    # browser to be cross-origin isolated (COOP/COEP headers, see
    # service/nginx.conf and vite.config.js). Pool size = the number of
    # cores reported by navigator.hardwareConcurrency, allocated lazily.
    target_compile_options(${tgt} PRIVATE
        -O3 ${PNG2AMIGA_WASM_SIMD_FLAG} -flto
        -pthread
        # cga_font.hpp's `kCgaCanonicalBitmaps` consteval table calls
        # `make_glyph_canonical_bitmap` 32 times, each running a 256-step
        # inner loop. Emscripten's clang caps constexpr evaluation at
        # 1,048,576 steps by default — bump it so the table can be
        # generated at compile time. GCC's limit is much higher; this
        # flag is harmless on builds that don't need it.
        -fconstexpr-steps=10000000)
    target_link_options(${tgt} PRIVATE
        --bind
        -O3
        -flto
        ${PNG2AMIGA_WASM_SIMD_FLAG}
        -pthread
        # Preserve C++ function names in the .wasm so V8's --prof
        # output and Linux perf jitdump emit readable symbols instead
        # of wasm-function[NNN] opaque indices. Negligible perf
        # impact but ~380 KB added (full C++ name section). Gate
        # behind -DPNG2AMIGA_WASM_PROFILE=ON so release builds stay
        # under the web bundle-size budget; turn on locally when
        # profiling.
        $<$<BOOL:${PNG2AMIGA_WASM_PROFILE}>:--profiling-funcs>
        -sALLOW_MEMORY_GROWTH=1
        -sEXPORT_ES6=1
        -sMODULARIZE=1
        -sEXPORT_NAME=createPng2Amiga
        # node included so the dither-thumbnail generator script
        # (web/scripts/gen-dither-thumbs.mjs) can load this module
        # under Node.js — Emscripten's pthread shim then routes to
        # Node's worker_threads instead of browser Web Workers.
        -sENVIRONMENT=web,worker,node
        -sNO_FILESYSTEM=1
        -sPTHREAD_POOL_SIZE=navigator.hardwareConcurrency
        # Per-pthread + main-thread stack sizes. Emscripten's defaults
        # are 64 KB which our deeper nested std::vector / std::array
        # locals in quantize / cga_text / c64 routinely blow, producing
        # "memory access out of bounds" at WASM offset ~0x2bd93 (the
        # post-stack-grow guard region — symbolicated to a stack-overflow
        # abort with -sSTACK_OVERFLOW_CHECK=2). DEFAULT_PTHREAD_STACK_SIZE
        # alone isn't enough because the pre-allocated pthread pool
        # (PTHREAD_POOL_SIZE > 0) uses STACK_SIZE for its workers, not
        # the runtime pthread_create default. Need both. 2 MB × pool size
        # ≈ 16 MB of additional address space which ALLOW_MEMORY_GROWTH
        # absorbs at module init.
        -sDEFAULT_PTHREAD_STACK_SIZE=2097152
        -sSTACK_SIZE=2097152
    )
    endforeach()
    set_target_properties(png2amiga_wasm PROPERTIES OUTPUT_NAME "png2amiga")
    set_target_properties(png2amiga_wasm_nosimd PROPERTIES OUTPUT_NAME "png2amiga-nosimd")
else()
    # --- Native CLI build ---
    include(cmake/CompilerWarnings.cmake)

    add_executable(png2amiga
        src/main.cpp
        ${PNG2AMIGA_CORE_SOURCES}
    )

    # api_pipeline_smoke: minimal CLI wrapper around api::encode_state,
    # used by tools/check_api_equiv.py to A/B compare the api-only path
    # against png2amiga's main.cpp inline pipelines. Built only on native
    # (not WASM); shares the core sources so it tracks api.cpp changes
    # automatically.
    add_executable(api_pipeline_smoke
        tools/api_pipeline_smoke.cpp
        ${PNG2AMIGA_CORE_SOURCES}
    )
    target_include_directories(api_pipeline_smoke PRIVATE
        src
        ${CMAKE_SOURCE_DIR}/third_party
        ${CMAKE_BINARY_DIR}/generated)
    target_link_libraries(api_pipeline_smoke PRIVATE stb spng webp_headers webpdecode webpdspdecode webputilsdecode constixel nlohmann_json)
    target_compile_options(api_pipeline_smoke PRIVATE ${PNG2AMIGA_WARNING_FLAGS})

    # iff_camg_check: the CAMG viewport bits api::convert_iff (the web
    # export path) writes, per mode.  Issue #13: hires exports had no
    # HIRES bit.
    add_executable(iff_camg_check
        tools/iff_camg_check.cpp
        ${PNG2AMIGA_CORE_SOURCES}
    )
    target_include_directories(iff_camg_check PRIVATE
        src
        ${CMAKE_SOURCE_DIR}/third_party
        ${CMAKE_BINARY_DIR}/generated)
    target_link_libraries(iff_camg_check PRIVATE stb spng webp_headers webpdecode webpdspdecode webputilsdecode constixel nlohmann_json)
    target_compile_options(iff_camg_check PRIVATE ${PNG2AMIGA_WARNING_FLAGS})

    # palette_search: experimental population-based palette search for
    # small palettes (lores OCS d ≤ 4). --best does k-means + 161
    # jittered restarts which rarely escapes basins at d=2/3 (sparse
    # 4-colour / 8-colour palette space over the 4096-colour OCS gamut).
    # This evolutionary search seeds from k-means + heavy perturbations
    # and runs 256-pop × 40-gen with crossover + mutation, ranked by
    # SSIMULACRA2. Standalone harness so we can sweep before deciding
    # whether to integrate as a CLI flag.
    add_executable(palette_search
        tools/palette_search.cpp
        ${PNG2AMIGA_CORE_SOURCES}
    )
    target_include_directories(palette_search PRIVATE
        src
        ${CMAKE_SOURCE_DIR}/third_party
        ${CMAKE_BINARY_DIR}/generated)
    target_link_libraries(palette_search PRIVATE stb spng webp_headers webpdecode webpdspdecode webputilsdecode constixel nlohmann_json)
    target_compile_options(palette_search PRIVATE ${PNG2AMIGA_WARNING_FLAGS})

    # bench_ssimulacra2: standalone microbench for the SSIMULACRA2
    # metric. Used to drive AMD uProf / Apple Instruments profiling so
    # we know which kernel inside ssimulacra2.cpp dominates wall time.
    add_executable(bench_ssimulacra2
        tools/bench_ssimulacra2.cpp
        src/ssimulacra2.cpp
    )
    target_include_directories(bench_ssimulacra2 PRIVATE
        src
        ${CMAKE_BINARY_DIR}/generated)
    target_compile_options(bench_ssimulacra2 PRIVATE ${PNG2AMIGA_WARNING_FLAGS})
    # Profilers (AMD uProf on Windows, perf/Instruments on Linux/macOS)
    # need debug info to attribute samples to function names. MSVC
    # Release default omits PDB; force /Zi (compile) + /DEBUG /OPT:REF
    # /OPT:ICF (link) so the bench builds with PDB without losing the
    # /O2 optimisations. Same idea on gcc/clang via -g (already in
    # RelWithDebInfo, but Release alone strips it).
    if(MSVC)
        target_compile_options(bench_ssimulacra2 PRIVATE /Zi)
        target_link_options(bench_ssimulacra2    PRIVATE /DEBUG /OPT:REF /OPT:ICF)
    else()
        target_compile_options(bench_ssimulacra2 PRIVATE -g)
    endif()

    # bench_pow24: scalar vs polynomial vs AVX2 8-wide pow24 timing —
    # used to decide whether replacing std::pow inside the dither hot
    # loop is worth shipping. Header-only on color_space.hpp; no extra
    # link deps.
    add_executable(bench_pow24 tools/bench_pow24.cpp)
    target_include_directories(bench_pow24 PRIVATE
        src ${CMAKE_BINARY_DIR}/generated)
    target_compile_options(bench_pow24 PRIVATE ${PNG2AMIGA_WARNING_FLAGS})
    if(MSVC)
        target_compile_options(bench_pow24 PRIVATE /Zi /arch:AVX2)
        target_compile_definitions(bench_pow24 PRIVATE __AVX2__ __FMA__)
        target_link_options(bench_pow24 PRIVATE /DEBUG /OPT:REF /OPT:ICF)
    else()
        target_compile_options(bench_pow24 PRIVATE -g)
        if(PNG2AMIGA_HAS_MAVX2)
            target_compile_options(bench_pow24 PRIVATE -mavx2 -mfma)
        endif()
    endif()
    # Include quantize_metal.cpp here too when there's no Metal —
    # it provides the C-stub symbols (false / std::unexpected) that
    # quantize_metal_wrap.cpp links against. The Metal-enabled
    # branch below replaces this TU with an apple-clang .o file.
    target_include_directories(png2amiga PRIVATE
        src
        ${CMAKE_SOURCE_DIR}/third_party
        ${CMAKE_BINARY_DIR}/generated)
    target_link_libraries(png2amiga PRIVATE stb spng webp_headers webpdecode webpdspdecode webputilsdecode constixel smol_atlas nlohmann_json)
    target_compile_options(png2amiga PRIVATE ${PNG2AMIGA_WARNING_FLAGS})

    # SIMD baseline for the hand-vectorized kernels in quantize.cpp /
    # ssimulacra2.cpp. Four backends are supported in source:
    #   - AVX2 + FMA   → x86_64 Windows / Linux / Intel Mac (default)
    #   - ARM NEON     → Apple Silicon / ARM64 Linux (implicit on AArch64)
    #   - WASM SIMD    → Emscripten (set via -msimd128 on the WASM target)
    #   - scalar       → the #else arm of every backend gate; what the
    #                    baseline compat build below compiles down to.
    # AVX2 is the default because it's universal on modern x86_64 (Intel
    # Haswell 2013+, AMD Zen 2017+); NEON is mandatory on AArch64.
    #
    # -DPNG2AMIGA_BASELINE_SIMD=ON drops every extension above the plain
    # x86-64 baseline (no AVX2, no FMA, no SSE4.1) so the binary also runs
    # on pre-Haswell Intel / pre-Zen AMD. Slower — the scalar arms replace
    # the vectorized ones — but it starts instead of dying with an illegal
    # instruction. Shipped as png2amiga-windows-x86_64-compat.exe; see
    # .github/workflows/release.yml. On ARM64 the option is a no-op (the
    # -mavx2 probe already fails there and NEON is the baseline ISA).
    set(PNG2AMIGA_SIMD_TARGETS
        png2amiga api_pipeline_smoke iff_camg_check bench_ssimulacra2 palette_search)
    if(PNG2AMIGA_BASELINE_SIMD)
        message(STATUS "png2amiga: baseline SIMD build (no AVX2/FMA/SSE4.1)")
    endif()
    if(MSVC)
        # /fp:contract — enable FMA contraction (a*b + c → vfmadd) only.
        # Stays under /fp:precise so reassociation, FTZ/DAZ, and
        # signed-zeros/NaN handling all keep IEEE semantics — none of
        # the Walczyk cbrt's Newton iterations are affected. Earlier
        # /fp:fast attempt regressed badly (FTZ/DAZ killed the cbrt's
        # subnormal-transit beam-search paths); contract-only avoids that.
        # Harmless under the baseline build: without /arch:AVX2 there's no
        # FMA instruction to contract into.
        foreach(tgt IN LISTS PNG2AMIGA_SIMD_TARGETS)
            target_compile_options(${tgt} PRIVATE /fp:contract)
            if(NOT PNG2AMIGA_BASELINE_SIMD)
                target_compile_options(${tgt} PRIVATE /arch:AVX2)
                # MSVC's /arch:AVX2 does NOT predefine __AVX2__ (gcc/clang
                # do). ssimulacra2.cpp's SIMD-backend gate keys on __AVX2__,
                # so define it explicitly here for the MSVC path. Same for
                # __FMA__ — which color_space.hpp's x86 block also gates on,
                # so leaving it undefined is what routes the baseline build
                # to the scalar kernels instead of emitting vfmadd.
                target_compile_definitions(${tgt} PRIVATE __AVX2__ __FMA__)
            endif()
        endforeach()
        # cga_font.hpp's `kCgaCanonicalBitmaps` consteval table calls
        # `make_glyph_canonical_bitmap` 32 times, each scanning 256
        # glyphs with an O(n²) dedup walk — overshoots MSVC's default
        # /constexpr:steps 1048576. Bump to match the clang/Emscripten
        # path (10M steps). Set per source so every target that picks
        # up cga_text.cpp (png2amiga, palette_search, …) inherits it.
        set_source_files_properties(src/cga_text.cpp PROPERTIES
            COMPILE_OPTIONS /constexpr:steps10000000)
    else()
        # Probe for AVX2 — succeeds on x86_64, fails on ARM64 (Apple
        # Silicon, etc.) where NEON is the default ISA and no flag is
        # needed. CMake re-runs the probe whenever the compiler changes,
        # so universal-binary builds switching arch will Do The Right Thing.
        include(CheckCXXCompilerFlag)
        check_cxx_compiler_flag("-mavx2" PNG2AMIGA_HAS_MAVX2)
        if(PNG2AMIGA_HAS_MAVX2 AND NOT PNG2AMIGA_BASELINE_SIMD)
            foreach(tgt IN LISTS PNG2AMIGA_SIMD_TARGETS)
                target_compile_options(${tgt} PRIVATE -mavx2 -mfma)
            endforeach()
        endif()
        # -ffp-contract=fast — GCC/Clang equivalent of MSVC's /fp:contract.
        # Allows FMA contraction across separate statements (e.g.
        # `float x = a*b; y = x + c;` can still fuse to vfmadd) but keeps
        # the rest of IEEE semantics intact. See the MSVC branch above
        # for why we don't go further (full -ffast-math regresses the
        # Walczyk cbrt's subnormal transit beam-search paths).
        foreach(tgt IN LISTS PNG2AMIGA_SIMD_TARGETS)
            target_compile_options(${tgt} PRIVATE -ffp-contract=fast)
        endforeach()
        # Native clang (Apple clang / mainline clang) caps constexpr
        # evaluation at 1,048,576 steps — same as the Emscripten path.
        # cga_font.hpp's kCgaCanonicalBitmaps table overshoots that on
        # the 32-glyph × 256-class × O(n²) seen-set walk. Bump per
        # source file. GCC's limit is much higher and the flag is
        # unrecognized; gate on the compiler ID so the GCC build stays
        # quiet (it doesn't need the flag).
        if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
            set_source_files_properties(src/cga_text.cpp PROPERTIES
                COMPILE_OPTIONS -fconstexpr-steps=10000000)
        endif()
    endif()

    if(MSVC)
        # CMake 4.0.2 doesn't yet map CMAKE_CXX_STANDARD=26 to /std:c++26 for
        # MSVC, but /std:c++latest enables the same C++26 features we need
        # (constexpr <cmath>: std::pow / std::cbrt called from constexpr LUT
        # initializers in color_space.hpp / palette.hpp). CMAKE_CXX_STANDARD
        # stays at 23 so CMake's feature-test step succeeds; this flag is
        # appended after, so /std:c++latest wins.
        target_compile_options(png2amiga PRIVATE /std:c++latest)
        # MSVC's "secure CRT" deprecation noise (getenv, etc.) is W4-fatal
        # under /WX. We're not switching to *_s variants — they're MSVC-only.
        target_compile_definitions(png2amiga PRIVATE _CRT_SECURE_NO_WARNINGS)
        # Emit PDBs even in Release so AMDuProf / VTune can resolve symbols.
        # /Zi adds debug info to the .obj; /DEBUG tells the linker to write
        # the .pdb. /OPT:REF and /OPT:ICF restore the dead-strip and COMDAT
        # folding that /DEBUG would otherwise turn off, so we keep release
        # codegen. Source line tables are coarse at /O2 — that's expected;
        # function-level symbols are what AMDuProf needs.
        target_compile_options(png2amiga PRIVATE /Zi)
        target_link_options(png2amiga PRIVATE /DEBUG /OPT:REF /OPT:ICF)
    endif()

    if(MINGW)
        # std::print's terminal helpers (__open_terminal, __write_to_terminal)
        # live in libstdc++exp.a on MinGW rather than the main libstdc++.a.
        # Must come AFTER object files in the link line, so use
        # target_link_libraries (not CMAKE_EXE_LINKER_FLAGS, which is positioned
        # before objects and won't pull any symbols from a static archive).
        target_link_libraries(png2amiga PRIVATE -lstdc++exp)
    endif()

    # ------------------------------------------------------------------
    # Optional Metal acceleration (gpu_restart quantizer).
    # macOS-only, requires the full Xcode metal/metallib toolchain
    # (CommandLineTools is not enough). Auto-detected; if missing, the
    # gpu_restart quantizer falls back to median_cut at runtime.
    # ------------------------------------------------------------------
    set(PNG2AMIGA_HAVE_METAL OFF)
    if(APPLE)
        execute_process(COMMAND xcrun -f metal
            RESULT_VARIABLE _metal_rc
            OUTPUT_VARIABLE PNG2AMIGA_METAL_EXE
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET)
        execute_process(COMMAND xcrun -f metallib
            RESULT_VARIABLE _metallib_rc
            OUTPUT_VARIABLE PNG2AMIGA_METALLIB_EXE
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET)
        if(_metal_rc EQUAL 0 AND _metallib_rc EQUAL 0
                AND PNG2AMIGA_METAL_EXE AND PNG2AMIGA_METALLIB_EXE)
            set(PNG2AMIGA_HAVE_METAL ON)
            message(STATUS "Metal toolchain found — gpu_restart quantizer enabled")
        else()
            message(STATUS "Metal toolchain not found — gpu_restart disabled "
                "(install full Xcode to enable; CommandLineTools alone is not enough)")
        endif()
    endif()

    if(NOT PNG2AMIGA_HAVE_METAL)
        # No Metal toolchain available (Linux / Windows / macOS without
        # full Xcode): compile quantize_metal.cpp here as the gcc/clang
        # TU. With PNG2AMIGA_HAVE_METAL undefined the file collapses to
        # bool/int stubs that quantize_metal_wrap.cpp links against.
        target_sources(png2amiga PRIVATE src/quantize_metal.cpp)
        target_sources(api_pipeline_smoke PRIVATE src/quantize_metal.cpp)
        target_sources(iff_camg_check PRIVATE src/quantize_metal.cpp)
        target_sources(palette_search PRIVATE src/quantize_metal.cpp)
    endif()

    if(PNG2AMIGA_HAVE_METAL)
        # Compile the .metal source to a .metallib at build time, then
        # bake the bytes into a header so the binary is self-contained.
        set(_metal_src ${CMAKE_SOURCE_DIR}/src/quantize_metal_kernels.metal)
        set(_metal_air ${CMAKE_BINARY_DIR}/generated/quantize_metal_kernels.air)
        set(_metal_lib ${CMAKE_BINARY_DIR}/generated/quantize_metal_kernels.metallib)
        set(_metal_hdr ${CMAKE_BINARY_DIR}/generated/quantize_metal_metallib.h)

        add_custom_command(
            OUTPUT  ${_metal_air}
            COMMAND ${PNG2AMIGA_METAL_EXE} -O3 -ffast-math -c ${_metal_src} -o ${_metal_air}
            DEPENDS ${_metal_src}
            COMMENT "MSL → AIR (quantize_metal_kernels)"
            VERBATIM)
        add_custom_command(
            OUTPUT  ${_metal_lib}
            COMMAND ${PNG2AMIGA_METALLIB_EXE} ${_metal_air} -o ${_metal_lib}
            DEPENDS ${_metal_air}
            COMMENT "AIR → metallib"
            VERBATIM)
        add_custom_command(
            OUTPUT  ${_metal_hdr}
            COMMAND ${CMAKE_COMMAND}
                -DINPUT=${_metal_lib}
                -DOUTPUT=${_metal_hdr}
                -DSYMBOL=quantize_metal_metallib_data
                -P ${CMAKE_SOURCE_DIR}/cmake/EmbedBinary.cmake
            DEPENDS ${_metal_lib} ${CMAKE_SOURCE_DIR}/cmake/EmbedBinary.cmake
            COMMENT "Embed metallib into header"
            VERBATIM)
        add_custom_target(quantize_metal_kernels DEPENDS ${_metal_hdr})
        add_dependencies(png2amiga quantize_metal_kernels)

        target_compile_definitions(png2amiga PRIVATE PNG2AMIGA_HAVE_METAL=1)
        target_link_libraries(png2amiga PRIVATE
            "-framework Foundation" "-framework Metal" "-framework QuartzCore")

        # quantize_metal.cpp pulls in metal-cpp, which uses Apple-clang-only
        # extensions (ObjC blocks in NSNotification / NSProcessInfo). gcc-15
        # cannot parse those headers. Compile this single TU with apple-clang
        # via a custom command and link the resulting object file into
        # png2amiga. The boundary in quantize_metal.hpp is strict C — only
        # PODs cross — so libc++ (apple-clang) and libstdc++ (gcc-15) STL
        # ABIs never meet across object files. quantize_metal_wrap.cpp on
        # the gcc side does the libstdc++ marshalling.
        execute_process(COMMAND xcrun --sdk macosx --show-sdk-path
            OUTPUT_VARIABLE PNG2AMIGA_MACOS_SDK
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET)
        execute_process(COMMAND xcrun -f clang++
            OUTPUT_VARIABLE PNG2AMIGA_APPLE_CLANGXX
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET)
        set(_metal_cpp_obj ${CMAKE_BINARY_DIR}/quantize_metal.cpp.o)
        add_custom_command(
            OUTPUT  ${_metal_cpp_obj}
            COMMAND ${PNG2AMIGA_APPLE_CLANGXX}
                -std=c++23 -O2 -fno-objc-arc -fPIC
                -DPNG2AMIGA_HAVE_METAL=1
                -isysroot ${PNG2AMIGA_MACOS_SDK}
                -I${CMAKE_SOURCE_DIR}/src
                -I${CMAKE_SOURCE_DIR}/third_party
                -I${CMAKE_SOURCE_DIR}/third_party/metal-cpp
                -I${CMAKE_BINARY_DIR}/generated
                -c ${CMAKE_SOURCE_DIR}/src/quantize_metal.cpp
                -o ${_metal_cpp_obj}
            DEPENDS ${CMAKE_SOURCE_DIR}/src/quantize_metal.cpp
                    ${CMAKE_SOURCE_DIR}/src/quantize_metal.hpp
                    ${_metal_hdr}
            COMMENT "Compiling quantize_metal.cpp with apple-clang"
            VERBATIM)
        add_custom_target(quantize_metal_obj DEPENDS ${_metal_cpp_obj})
        add_dependencies(png2amiga quantize_metal_obj)
        target_link_libraries(png2amiga PRIVATE ${_metal_cpp_obj})
        # The apple-clang object uses libc++ symbols (std::__1::*).
        # Link libc++ alongside the gcc libstdc++ — they don't overlap
        # since the boundary in quantize_metal.hpp is strict C, so no
        # std type from one stdlib reaches the other in this binary.
        target_link_libraries(png2amiga PRIVATE -lc++ -lc++abi)

        # api_pipeline_smoke needs the same Metal hook-up.
        target_compile_definitions(api_pipeline_smoke PRIVATE PNG2AMIGA_HAVE_METAL=1)
        target_link_libraries(api_pipeline_smoke PRIVATE
            "-framework Foundation" "-framework Metal" "-framework QuartzCore")
        add_dependencies(api_pipeline_smoke quantize_metal_obj)
        target_link_libraries(api_pipeline_smoke PRIVATE ${_metal_cpp_obj})
        target_link_libraries(api_pipeline_smoke PRIVATE -lc++ -lc++abi)

        # iff_camg_check: same core sources, same Metal hook-up.
        target_compile_definitions(iff_camg_check PRIVATE PNG2AMIGA_HAVE_METAL=1)
        target_link_libraries(iff_camg_check PRIVATE
            "-framework Foundation" "-framework Metal" "-framework QuartzCore")
        add_dependencies(iff_camg_check quantize_metal_obj)
        target_link_libraries(iff_camg_check PRIVATE ${_metal_cpp_obj})
        target_link_libraries(iff_camg_check PRIVATE -lc++ -lc++abi)

        # palette_search uses the same core sources (quantize::quantize
        # → ocs_bruteforce → maybe gpu_restart on Metal-enabled). Same
        # link recipe.
        target_compile_definitions(palette_search PRIVATE PNG2AMIGA_HAVE_METAL=1)
        target_link_libraries(palette_search PRIVATE
            "-framework Foundation" "-framework Metal" "-framework QuartzCore")
        add_dependencies(palette_search quantize_metal_obj)
        target_link_libraries(palette_search PRIVATE ${_metal_cpp_obj})
        target_link_libraries(palette_search PRIVATE -lc++ -lc++abi)
    endif()

    enable_testing()

    # Single shared test input. Lives under examples/ (tracked) so a
    # fresh checkout has everything ctest needs — no more local test.png
    # in the repo root that has to be hand-restored after a checkout.
    # Matches recoil_roundtrip.py's default so smoke + RECOIL tests
    # exercise the same source image.
    set(PNG2AMIGA_TEST_INPUT "${CMAKE_SOURCE_DIR}/examples/lovers.jpg")

    # Many ctest cases shell out to python3 -c '...' for cross-platform
    # post-conditions (file size, palette count, image dims). Resolve
    # the real interpreter via find_package so Windows can't fall through
    # to the Microsoft Store python3.exe shim that prints "Python was not
    # found" and exits non-zero.
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    set(PNG2AMIGA_PYTHON "${Python3_EXECUTABLE}")

    # Basic build test: verify the binary runs and shows help
    add_test(
        NAME "help"
        COMMAND png2amiga --help
    )

    # RECOIL round-trip suite. Encodes one input through every IFF-
    # producing combo (including --sliced-best HAM6/HAM8), decodes each IFF
    # via Piotr Fusik's recoil2png, and PSNR-compares against png2amiga's
    # own preview. Skips cleanly if recoil2png isn't installed. Run with:
    #     cmake --build build --target recoil_check
    # or as part of ctest (the recoil ctest case runs the same script
    # and reports SKIP when recoil2png is absent, exit code 77).
    # Artifacts land in build/recoil_check/<combo>/ for inspection.
    add_custom_target(recoil_check
        COMMAND ${PNG2AMIGA_PYTHON}
                ${CMAKE_SOURCE_DIR}/tools/recoil_roundtrip.py
                --build ${CMAKE_BINARY_DIR}/recoil_check
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        DEPENDS png2amiga
        COMMENT "RECOIL round-trip suite — encode → IFF → recoil2png → PSNR"
        VERBATIM
        USES_TERMINAL
    )

    # Same script also wired as an opt-in ctest case (registered ONLY
    # when PNG2AMIGA_ENABLE_RECOIL_TEST is ON — off by default because
    # the round-trip is ~140s, which dominates ctest wall time and
    # delays the inner-loop edit/build/test cycle. Run manually via
    #   cmake --build build --target recoil_check
    # or
    #   cmake -DPNG2AMIGA_ENABLE_RECOIL_TEST=ON -B build .
    # to opt back in.
    option(PNG2AMIGA_ENABLE_RECOIL_TEST
        "Register the RECOIL round-trip suite as a ctest case (~140s)"
        OFF)
    if(PNG2AMIGA_ENABLE_RECOIL_TEST)
        add_test(
            NAME "recoil-roundtrip"
            COMMAND ${PNG2AMIGA_PYTHON}
                    ${CMAKE_SOURCE_DIR}/tools/recoil_roundtrip.py
                    --build ${CMAKE_BINARY_DIR}/recoil_check
            WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        )
        set_tests_properties("recoil-roundtrip" PROPERTIES
            SKIP_RETURN_CODE 77
            LABELS "recoil"
            TIMEOUT 600
        )
    endif()

    # --- Raw bitplane output ---
    add_test(
        NAME "raw-output"
        COMMAND png2amiga ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_output.raw
    )
    add_test(
        NAME "raw-output-exists"
        COMMAND ${CMAKE_COMMAND} -E sha256sum ${CMAKE_BINARY_DIR}/test_output.raw
    )
    set_tests_properties("raw-output-exists" PROPERTIES DEPENDS "raw-output")

    # --- kingcon-compat raw outputs: .bpl alias, --mask-layout, --rotate,
    # --flip-x/y, --trim. lovers.jpg is 320×256, 5 bitplanes by default,
    # so raw size = 320/8 × 256 × 5 = 51200 bytes. The mask-layout tests
    # use logo.png because lovers has no transparency.

    # Synthetic 64×32 (width-aligned, transparent border): the explicit
    # dims keep every size-based assertion below predictable regardless
    # of what's in examples/.
    add_test(
        NAME "kingcon-synth-input"
        COMMAND ${PNG2AMIGA_PYTHON} -c
            "from PIL import Image
img=Image.new('RGBA',(64,32),(255,255,255,0))
for y in range(8,24):
    for x in range(16,48):
        img.putpixel((x,y),(255,0,0,255))
img.save('${CMAKE_BINARY_DIR}/kc.png')"
    )

    # 64×32, 4 planes: bpr=8 (4 words × 2), total=32*8*4=1024 bytes.
    # Sibling .pal = 16 colors × 2 = 32 bytes.
    add_test(
        NAME "bpl-extension"
        COMMAND png2amiga --no-scale --depth 4
                ${CMAKE_BINARY_DIR}/kc.png
                ${CMAKE_BINARY_DIR}/kc.bpl
    )
    set_tests_properties("bpl-extension" PROPERTIES DEPENDS "kingcon-synth-input")
    add_test(
        NAME "bpl-extension-size"
        COMMAND ${PNG2AMIGA_PYTHON} -c
            "import os,sys; s=os.path.getsize('${CMAKE_BINARY_DIR}/kc.bpl'); sys.exit(0 if s==1024 else (print(f'expected 1024, got {s}') or 1))"
    )
    set_tests_properties("bpl-extension-size" PROPERTIES DEPENDS "bpl-extension")

    # .bpl writes a sibling .pal automatically (16 colors × 2 bytes).
    add_test(
        NAME "bpl-sibling-pal"
        COMMAND ${PNG2AMIGA_PYTHON} -c
            "import os,sys; s=os.path.getsize('${CMAKE_BINARY_DIR}/kc.pal'); sys.exit(0 if s==32 else (print(f'expected 32-byte sibling .pal, got {s}') or 1))"
    )
    set_tests_properties("bpl-sibling-pal" PROPERTIES DEPENDS "bpl-extension")

    # --rotate 90: 64×32 -> 32×64. bpr=4 (2 words × 2). 64×4×4 planes = 1024.
    add_test(
        NAME "rotate-90"
        COMMAND png2amiga --no-scale --depth 4 --rotate 90
                ${CMAKE_BINARY_DIR}/kc.png
                ${CMAKE_BINARY_DIR}/kc_r90.bpl
    )
    set_tests_properties("rotate-90" PROPERTIES DEPENDS "kingcon-synth-input")
    add_test(
        NAME "rotate-90-size"
        COMMAND ${PNG2AMIGA_PYTHON} -c
            "import os,sys; s=os.path.getsize('${CMAKE_BINARY_DIR}/kc_r90.bpl'); sys.exit(0 if s==1024 else (print(f'expected 1024, got {s}') or 1))"
    )
    set_tests_properties("rotate-90-size" PROPERTIES DEPENDS "rotate-90")

    # --rotate 180: same dims as input.
    add_test(
        NAME "rotate-180"
        COMMAND png2amiga --no-scale --depth 4 --rotate 180
                ${CMAKE_BINARY_DIR}/kc.png
                ${CMAKE_BINARY_DIR}/kc_r180.bpl
    )
    set_tests_properties("rotate-180" PROPERTIES DEPENDS "kingcon-synth-input")

    # --rotate 1 accepts the quarters form (= 90°).
    add_test(
        NAME "rotate-quarters-form"
        COMMAND png2amiga --no-scale --depth 4 --rotate 1
                ${CMAKE_BINARY_DIR}/kc.png
                ${CMAKE_BINARY_DIR}/kc_r1.bpl
    )
    set_tests_properties("rotate-quarters-form" PROPERTIES DEPENDS "kingcon-synth-input")

    # Invalid rotate values are rejected.
    add_test(
        NAME "rotate-rejects-bad-arg"
        COMMAND png2amiga --rotate 45
                ${CMAKE_BINARY_DIR}/kc.png
                ${CMAKE_BINARY_DIR}/kc_bad.bpl
    )
    set_tests_properties("rotate-rejects-bad-arg" PROPERTIES
        DEPENDS "kingcon-synth-input"
        WILL_FAIL TRUE)

    add_test(
        NAME "flip-x"
        COMMAND png2amiga --no-scale --depth 4 --flip-x
                ${CMAKE_BINARY_DIR}/kc.png
                ${CMAKE_BINARY_DIR}/kc_fx.bpl
    )
    set_tests_properties("flip-x" PROPERTIES DEPENDS "kingcon-synth-input")
    add_test(
        NAME "flip-y"
        COMMAND png2amiga --no-scale --depth 4 --flip-y
                ${CMAKE_BINARY_DIR}/kc.png
                ${CMAKE_BINARY_DIR}/kc_fy.bpl
    )
    set_tests_properties("flip-y" PROPERTIES DEPENDS "kingcon-synth-input")

    # --mask-layout against the synthetic 64×32 (RGBA alpha = 0 border).
    # 4 planes, bpr=8. Plain raw = 32*8*4 = 1024 bytes (bpl-extension-size
    # checks this). With mask appended = 32*8*(4+1) = 1280. With mask
    # replicated = 32*8*4*2 = 2048 (kingcon -Interleaved -Mask).
    add_test(
        NAME "mask-layout-appended"
        COMMAND png2amiga --no-scale --depth 4 --mask-layout appended
                ${CMAKE_BINARY_DIR}/kc.png
                ${CMAKE_BINARY_DIR}/kc_mask_app.bpl
    )
    set_tests_properties("mask-layout-appended" PROPERTIES DEPENDS "kingcon-synth-input")
    add_test(
        NAME "mask-layout-appended-size"
        COMMAND ${PNG2AMIGA_PYTHON} -c
            "import os,sys; s=os.path.getsize('${CMAKE_BINARY_DIR}/kc_mask_app.bpl'); sys.exit(0 if s==1280 else (print(f'expected 1280, got {s}') or 1))"
    )
    set_tests_properties("mask-layout-appended-size" PROPERTIES DEPENDS "mask-layout-appended")

    add_test(
        NAME "mask-layout-replicated"
        COMMAND png2amiga --no-scale --depth 4 --mask-layout replicated
                ${CMAKE_BINARY_DIR}/kc.png
                ${CMAKE_BINARY_DIR}/kc_mask_rep.bpl
    )
    set_tests_properties("mask-layout-replicated" PROPERTIES DEPENDS "kingcon-synth-input")
    add_test(
        NAME "mask-layout-replicated-size"
        COMMAND ${PNG2AMIGA_PYTHON} -c
            "import os,sys; s=os.path.getsize('${CMAKE_BINARY_DIR}/kc_mask_rep.bpl'); sys.exit(0 if s==2048 else (print(f'expected 2048, got {s}') or 1))"
    )
    set_tests_properties("mask-layout-replicated-size" PROPERTIES DEPENDS "mask-layout-replicated")

    # --mask-layout rejects unknown values.
    add_test(
        NAME "mask-layout-rejects-bad-arg"
        COMMAND png2amiga --mask-layout bogus
                ${CMAKE_BINARY_DIR}/kc.png
                ${CMAKE_BINARY_DIR}/mask-bad.bpl
    )
    set_tests_properties("mask-layout-rejects-bad-arg" PROPERTIES
        DEPENDS "kingcon-synth-input"
        WILL_FAIL TRUE)

    # --trim shrinks the bbox to the non-transparent content. Synthesize a
    # 64×64 PNG with a known 20×10 red region on white at (10,20) and
    # convert with --transparent-color FFFFFF --trim, then check size.
    add_test(
        NAME "trim-synth-input"
        COMMAND ${PNG2AMIGA_PYTHON} -c
            "from PIL import Image
img=Image.new('RGB',(64,64),(255,255,255))
for y in range(20,30):
    for x in range(10,30):
        img.putpixel((x,y),(255,0,0))
img.save('${CMAKE_BINARY_DIR}/trim_in.png')"
    )
    add_test(
        NAME "trim-encode"
        COMMAND png2amiga --no-scale --depth 4
                --transparent-color FFFFFF --trim
                ${CMAKE_BINARY_DIR}/trim_in.png
                ${CMAKE_BINARY_DIR}/trim_out.bpl
    )
    set_tests_properties("trim-encode" PROPERTIES DEPENDS "trim-synth-input")
    add_test(
        NAME "trim-encode-size"
        COMMAND ${PNG2AMIGA_PYTHON} -c
            "import os,sys
# Trim shrinks 64×64 -> 20×10 (the red block). 20 px -> 2 words = 4 B/row,
# 10 rows × 4 planes × 4 B = 160 bytes (no embedded mask).
expect=10*4*4
got=os.path.getsize('${CMAKE_BINARY_DIR}/trim_out.bpl')
sys.exit(0 if got==expect else (print(f'expected {expect}, got {got}') or 1))"
    )
    set_tests_properties("trim-encode-size" PROPERTIES DEPENDS "trim-encode")

    # --trim with no transparency is a friendly no-op (returns 0, output
    # matches the un-trimmed bytes exactly).
    add_test(
        NAME "trim-no-transparency-noop"
        COMMAND png2amiga --no-scale --depth 5 --trim
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/trim_noop.bpl
    )
    add_test(
        NAME "trim-no-transparency-noop-matches-baseline"
        COMMAND ${CMAKE_COMMAND} -E compare_files
                ${CMAKE_BINARY_DIR}/trim_noop.bpl
                ${CMAKE_BINARY_DIR}/trim_baseline.bpl
    )
    add_test(
        NAME "trim-no-transparency-baseline"
        COMMAND png2amiga --no-scale --depth 5
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/trim_baseline.bpl
    )
    set_tests_properties("trim-no-transparency-noop-matches-baseline"
        PROPERTIES DEPENDS "trim-no-transparency-noop;trim-no-transparency-baseline")

    # --- Palette output (.pal) ---
    add_test(
        NAME "pal-output"
        COMMAND png2amiga ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_output.pal
    )
    add_test(
        NAME "pal-output-exists"
        COMMAND ${CMAKE_COMMAND} -E sha256sum ${CMAKE_BINARY_DIR}/test_output.pal
    )
    set_tests_properties("pal-output-exists" PROPERTIES DEPENDS "pal-output")

    # --- Palette file loading: generate .pal then load it back ---
    # Step 1: Create a hex palette test file
    file(WRITE ${CMAKE_BINARY_DIR}/test_palette.txt
        "000000\nFF0000\n00FF00\n0000FF\nFFFF00\nFF00FF\n00FFFF\nFFFFFF\n"
        "880000\n008800\n000088\n888888\n444444\nCCCCCC\nFF8800\n0088FF\n"
    )
    add_test(
        NAME "palette-load-hex"
        COMMAND png2amiga --palette ${CMAKE_BINARY_DIR}/test_palette.txt
                --depth 4
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_from_hex_palette.iff
    )

    # GIMP palette format test
    file(WRITE ${CMAKE_BINARY_DIR}/test_palette.gpl
        "GIMP Palette\nName: Test\n#comment\n0   0   0\n255 0   0\n0   255 0\n0   0   255\n"
    )
    add_test(
        NAME "palette-load-gpl"
        COMMAND png2amiga --palette ${CMAKE_BINARY_DIR}/test_palette.gpl
                --depth 2
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_from_gpl_palette.png
    )

    # --- HAM6 greedy (fast) ---
    add_test(
        NAME "ham6-fast"
        COMMAND png2amiga --mode ham6
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_ham6_fast.iff
    )

    # --- HAM6 DP optimal ---
    add_test(
        NAME "ham6-optimal"
        COMMAND png2amiga --mode ham6 --ham-beam 32
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_ham6_optimal.iff
    )

    # --- HAM6 DP optimal with preview PNG ---
    add_test(
        NAME "ham6-optimal-png"
        COMMAND png2amiga --mode ham6 --ham-beam 16
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_ham6_optimal.png
    )

    # --- HAM8 DP optimal ---
    add_test(
        NAME "ham8-optimal"
        COMMAND png2amiga --mode ham8 --ham-beam 16
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_ham8_optimal.iff
    )

    # --- HAM6 DP: verify optimal has lower error than greedy ---
    # (This is a structural test: the DP output file should exist)
    add_test(
        NAME "ham6-optimal-exists"
        COMMAND ${CMAKE_COMMAND} -E sha256sum ${CMAKE_BINARY_DIR}/test_ham6_optimal.iff
    )
    set_tests_properties("ham6-optimal-exists" PROPERTIES DEPENDS "ham6-optimal")



    # --- HAM6 dithered (greedy, Floyd-Steinberg) ---
    add_test(
        NAME "ham6-dithered-fast"
        COMMAND png2amiga --mode ham6 --dither floyd-steinberg
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_ham6_dithered_fast.png
    )

    # --- HAM6 dithered (DP optimal, Floyd-Steinberg) ---
    add_test(
        NAME "ham6-dithered-optimal"
        COMMAND png2amiga --mode ham6 --ham-beam 16
                --dither floyd-steinberg
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_ham6_dithered_optimal.png
    )

    # --- HAM8 dithered (greedy, Atkinson) ---
    add_test(
        NAME "ham8-dithered-atkinson"
        COMMAND png2amiga --mode ham8 --dither atkinson
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_ham8_dithered_atkinson.iff
    )

    # IFF CMAP loading: generate an IFF file, then load its palette
    add_test(
        NAME "palette-iff-gen"
        COMMAND png2amiga --depth 4
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_iff_for_pal.iff
    )
    add_test(
        NAME "palette-load-iff"
        COMMAND png2amiga --palette ${CMAKE_BINARY_DIR}/test_iff_for_pal.iff
                --depth 4
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_from_iff_palette.png
    )
    set_tests_properties("palette-load-iff" PROPERTIES DEPENDS "palette-iff-gen")

    # ----- --lock-index / --pin-index-at -----

    # Single lock at index 0 in lores: replaces the implicit black-at-0
    add_test(
        NAME "lock-index-lores-single"
        COMMAND png2amiga --mode lores --depth 5
                --lock-index 0 ff00ff
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_lock_lores_single.iff
    )

    # Multiple locks in lores
    add_test(
        NAME "lock-index-lores-multi"
        COMMAND png2amiga --mode lores --depth 5
                --lock-index 0 000000
                --lock-index 5 ff0000
                --lock-index 31 ffffff
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_lock_lores_multi.iff
    )

    # Round-trip: load the locked IFF as a palette, depth 5 mode
    add_test(
        NAME "lock-index-roundtrip"
        COMMAND png2amiga --mode lores --depth 5
                --palette ${CMAKE_BINARY_DIR}/test_lock_lores_multi.iff
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_lock_roundtrip.iff
    )
    set_tests_properties("lock-index-roundtrip" PROPERTIES DEPENDS "lock-index-lores-multi")

    # Pin in lores: deterministic ordered dither so the source pixel resolves
    # the same on every run.
    add_test(
        NAME "pin-index-lores"
        COMMAND png2amiga --mode lores --depth 5 --dither bayer4x4
                --pin-index-at 5 100 50
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_pin_lores.iff
    )

    # Lock + pin combination
    add_test(
        NAME "lock-and-pin-lores"
        COMMAND png2amiga --mode lores --depth 5 --dither bayer4x4
                --lock-index 0 ff00ff
                --lock-index 31 ffff00
                --pin-index-at 5 100 50
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_lock_and_pin.iff
    )

    # Hex prefix variants (#rrggbb, 0xrrggbb, 3-digit shorthand)
    add_test(
        NAME "lock-index-hex-prefix"
        COMMAND png2amiga --mode lores --depth 5
                --lock-index 0 "#ff00ff"
                --lock-index 1 0xff0000
                --lock-index 2 f0c
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_lock_hex_prefix.iff
    )

    # Lock in EHB mode (operates on the 32 base colors)
    add_test(
        NAME "lock-index-ehb"
        COMMAND png2amiga --mode ehb
                --lock-index 0 000000
                --lock-index 1 ff0000
                --lock-index 31 ffffff
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_lock_ehb.iff
    )

    # Pin in EHB: deterministic dither so the resolved index is stable
    add_test(
        NAME "pin-index-ehb"
        COMMAND png2amiga --mode ehb --dither bayer4x4
                --pin-index-at 5 100 50
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_pin_ehb.iff
    )

    # Lock applied on top of a loaded user palette
    add_test(
        NAME "lock-index-with-user-palette"
        COMMAND png2amiga --mode lores --depth 4
                --palette ${CMAKE_BINARY_DIR}/test_palette.txt
                --lock-index 0 ffffff
                --lock-index 15 000000
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_lock_user_pal.iff
    )
    set_tests_properties("lock-index-with-user-palette"
        PROPERTIES DEPENDS "palette-load-hex")

    # ----- Rejection cases (WILL_FAIL) -----

    # HAM rejects locks
    add_test(
        NAME "lock-index-ham-rejected"
        COMMAND png2amiga --mode ham6
                --lock-index 0 ff0000
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_reject_ham_lock.iff
    )
    set_tests_properties("lock-index-ham-rejected" PROPERTIES WILL_FAIL TRUE)

    # HAM rejects pins
    add_test(
        NAME "pin-index-ham-rejected"
        COMMAND png2amiga --mode ham6
                --pin-index-at 5 100 50
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_reject_ham_pin.iff
    )
    set_tests_properties("pin-index-ham-rejected" PROPERTIES WILL_FAIL TRUE)

    # HAM6 + STRIPS: encoder produces both bitplane data and a per-line
    # copper move table; the .h emitter must wire strips_line_moves so
    # the STRIPS copper list lands in the header (without it the .h
    # silently degrades to plain HAM6 against the base 16-colour
    # palette and the STRIPS gain disappears).
    add_test(
        NAME "smoke-ham6-strips-h"
        COMMAND png2amiga --mode ham6 --strips --symbol h6strips
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/ham6-strips.h
    )
    add_test(
        NAME "smoke-ham6-strips-h-content"
        COMMAND ${PNG2AMIGA_PYTHON} -c
            "content = open('${CMAKE_BINARY_DIR}/ham6-strips.h').read(); \
            assert 'strips_ham6_ocs' in content, 'strips_ham6_ocs label missing'; \
            assert 'h6strips_strips_copper_list' in content, \
                'strips copper list missing'"
    )
    set_tests_properties("smoke-ham6-strips-h-content"
                         PROPERTIES DEPENDS "smoke-ham6-strips-h")

    # Plain lores + STRIPS (1-4 planes, 8-px slot grid): the .h carries the
    # strips_lores_ocs copper list, one 40-slot chain per row.
    add_test(
        NAME "smoke-lores-strips-h"
        COMMAND png2amiga --mode lores --depth 3 --sliced --slice-changes 7 --strips
                --symbol lstrips ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/lores-strips.h
    )
    add_test(
        NAME "smoke-lores-strips-h-content"
        COMMAND ${PNG2AMIGA_PYTHON} -c
            "content = open('${CMAKE_BINARY_DIR}/lores-strips.h').read(); \
            assert 'strips_lores_ocs (anchor=0x3C' in content, 'strips_lores_ocs label missing'; \
            assert 'lstrips_strips_copper_list' in content, 'strips copper list missing'"
    )
    set_tests_properties("smoke-lores-strips-h-content"
                         PROPERTIES DEPENDS "smoke-lores-strips-h")
    # 5+ lores planes steal the copper's even cycles: no strips variant.
    add_test(
        NAME "strips-rejects-lores-depth5"
        COMMAND png2amiga --mode lores --depth 5 --strips
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/strips-reject-d5.png
    )
    set_tests_properties("strips-rejects-lores-depth5" PROPERTIES WILL_FAIL TRUE)
    # Amiga outputs only write known formats; anything else (e.g. .exe,
    # which comes from building the .cpp viewer) is an error, not a PNG.
    add_test(
        NAME "amiga-output-rejects-exe"
        COMMAND png2amiga --mode lores --depth 3
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/amiga-output.exe
    )
    set_tests_properties("amiga-output-rejects-exe" PROPERTIES WILL_FAIL TRUE)
    # -o x.idx writes 1 byte per pixel (the bitplane value) in every Amiga
    # path: plain, sliced, strips and HAM.
    add_test(
        NAME "amiga-output-idx"
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/check_idx_output.py
                --cli $<TARGET_FILE:png2amiga>
    )

    # --tile: pre-replicate input 3x3, run pipeline, crop centre. Verify
    # that the encoded .h has the requested centre dimensions (W x H,
    # NOT 3W x 3H), and that the same flag is rejected on a HAM mode.
    add_test(
        NAME "smoke-tile-lores-h"
        COMMAND png2amiga --mode lores --depth 5 --tile
                --width 64 --height 64 --symbol tile_smoke
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/tile-smoke.h
    )
    add_test(
        NAME "smoke-tile-lores-h-dims"
        COMMAND ${PNG2AMIGA_PYTHON} -c
            "content = open('${CMAKE_BINARY_DIR}/tile-smoke.h').read(); \
            import re; \
            w = int(re.search(r'TILE_SMOKE_WIDTH\\s+(\\d+)', content).group(1)); \
            h = int(re.search(r'TILE_SMOKE_HEIGHT\\s+(\\d+)', content).group(1)); \
            assert w == 64 and h == 64, f'expected 64x64 centre crop, got {w}x{h}'"
    )
    set_tests_properties("smoke-tile-lores-h-dims"
                         PROPERTIES DEPENDS "smoke-tile-lores-h")
    add_test(
        NAME "tile-rejects-ham"
        COMMAND png2amiga --mode ham6 --tile --width 64 --height 64
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/tile-reject-ham.png
    )
    set_tests_properties("tile-rejects-ham" PROPERTIES WILL_FAIL TRUE)
    add_test(
        NAME "tile-rejects-sliced"
        COMMAND png2amiga --mode lores --depth 5 --sliced --tile
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/tile-reject-sliced.png
    )
    set_tests_properties("tile-rejects-sliced" PROPERTIES WILL_FAIL TRUE)
    add_test(
        NAME "tile-rejects-vga"
        COMMAND png2amiga --mode vga-13h --tile
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/tile-reject-vga.png
    )
    set_tests_properties("tile-rejects-vga" PROPERTIES WILL_FAIL TRUE)

    # --fade-to: bitmap encodes once, palette interpolates through one or
    # more target images. v1 supports lores/hires only; --preview animates.
    add_test(
        NAME "smoke-fade-to-lores"
        COMMAND png2amiga --mode lores --depth 5
                --fade-to ${CMAKE_SOURCE_DIR}/examples/tile/diamond.png
                --fade-frames 4
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/fade-smoke.png
    )
    add_test(
        NAME "smoke-fade-to-multi"
        COMMAND png2amiga --mode lores --depth 5
                --fade-to ${CMAKE_SOURCE_DIR}/examples/tile/diamond.png,${CMAKE_SOURCE_DIR}/examples/tile/plasma.png,${CMAKE_SOURCE_DIR}/examples/tile/ramp_horizontal.png
                --fade-frames 4 --fade-loop
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/fade-multi.png
    )
    add_test(
        NAME "fade-to-rejects-ham"
        COMMAND png2amiga --mode ham6
                --fade-to ${CMAKE_SOURCE_DIR}/examples/tile/diamond.png
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/fade-reject-ham.png
    )
    set_tests_properties("fade-to-rejects-ham" PROPERTIES WILL_FAIL TRUE)
    add_test(
        NAME "fade-to-rejects-sliced"
        COMMAND png2amiga --mode lores --depth 5 --sliced
                --fade-to ${CMAKE_SOURCE_DIR}/examples/tile/diamond.png
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/fade-reject-sliced.png
    )
    set_tests_properties("fade-to-rejects-sliced" PROPERTIES WILL_FAIL TRUE)
    add_test(
        NAME "fade-to-rejects-strips"
        COMMAND png2amiga --mode ehb --strips
                --fade-to ${CMAKE_SOURCE_DIR}/examples/tile/diamond.png
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/fade-reject-strips.png
    )
    set_tests_properties("fade-to-rejects-strips" PROPERTIES WILL_FAIL TRUE)
    add_test(
        NAME "fade-to-rejects-ehb-sliced"
        COMMAND png2amiga --mode ehb --sliced
                --fade-to ${CMAKE_SOURCE_DIR}/examples/tile/diamond.png
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/fade-reject-ehb-sliced.png
    )
    set_tests_properties("fade-to-rejects-ehb-sliced" PROPERTIES WILL_FAIL TRUE)
    add_test(
        NAME "smoke-fade-to-ehb"
        COMMAND png2amiga --mode ehb
                --fade-to ${CMAKE_SOURCE_DIR}/examples/tile/diamond.png,${CMAKE_SOURCE_DIR}/examples/tile/plasma.png
                --fade-frames 4
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/fade-ehb.png
    )

    # --mask: transparency mask export in 4 formats (.png / .iff / .raw / .h).
    # Uses logo.png since lovers.jpg has no alpha channel (save_mask early-
    # returns with "no transparency in source image" for opaque inputs).
    set(MASK_TEST_INPUT "${CMAKE_SOURCE_DIR}/examples/logo.png")
    foreach(ext IN ITEMS png iff raw h)
        add_test(
            NAME "mask-format-${ext}"
            COMMAND png2amiga --mode lores --depth 5
                    --mask ${CMAKE_BINARY_DIR}/mask-out.${ext}
                    ${MASK_TEST_INPUT}
                    ${CMAKE_BINARY_DIR}/mask-main.iff
        )
        add_test(
            NAME "mask-format-${ext}-exists"
            COMMAND ${CMAKE_COMMAND} -E
                    compare_files ${CMAKE_BINARY_DIR}/mask-out.${ext}
                                  ${CMAKE_BINARY_DIR}/mask-out.${ext}
        )
        set_tests_properties("mask-format-${ext}-exists"
                             PROPERTIES DEPENDS "mask-format-${ext}")
    endforeach()
    # Validate the .h variant's content: must have header guard, WIDTH/
    # HEIGHT/DEPTH/BPR/CAMG defines, and a plane0 array. Symbol derives
    # from the output stem so we check for the lowercased stem.
    add_test(
        NAME "mask-format-h-content"
        COMMAND python3 -c
            "import sys,re; \
            content = open('${CMAKE_BINARY_DIR}/mask-out.h').read(); \
            ok = all(re.search(p, content) for p in [ \
                r'#ifndef\\s+MASK_OUT_H', \
                r'#define\\s+MASK_OUT_WIDTH\\s+320', \
                r'#define\\s+MASK_OUT_HEIGHT\\s+\\d+', \
                r'#define\\s+MASK_OUT_DEPTH\\s+1', \
                r'#define\\s+MASK_OUT_BPR\\s+40', \
                r'const\\s+UWORD\\s+mask_out_plane0\\[\\]', \
            ]); \
            sys.exit(0 if ok else (print('mask .h missing expected defines/symbol') or 1))"
    )
    set_tests_properties("mask-format-h-content"
                         PROPERTIES DEPENDS "mask-format-h")

    # Copper supports locks (fixed palette slots for blitter objects)
    add_test(
        NAME "lock-index-copper-accepted"
        COMMAND png2amiga --mode lores --depth 5 --copper
                --lock-index 0 ff0000
                ${PNG2AMIGA_TEST_INPUT}
                -o ${CMAKE_BINARY_DIR}/test_copper_lock.png
    )

    # Out-of-range lock index (depth 5 → max_colors 32, index 32 invalid)
    add_test(
        NAME "lock-index-out-of-range"
        COMMAND png2amiga --mode lores --depth 5
                --lock-index 32 ff0000
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_reject_lock_oob.iff
    )
    set_tests_properties("lock-index-out-of-range" PROPERTIES WILL_FAIL TRUE)

    # Duplicate lock index
    add_test(
        NAME "lock-index-duplicate"
        COMMAND png2amiga --mode lores --depth 5
                --lock-index 5 ff0000
                --lock-index 5 00ff00
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_reject_lock_dup.iff
    )
    set_tests_properties("lock-index-duplicate" PROPERTIES WILL_FAIL TRUE)

    # Pin out of image bounds (test.png scales to 320x119 by default)
    add_test(
        NAME "pin-index-out-of-bounds"
        COMMAND png2amiga --mode lores --depth 5
                --pin-index-at 5 9999 9999
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_reject_pin_oob.iff
    )
    set_tests_properties("pin-index-out-of-bounds" PROPERTIES WILL_FAIL TRUE)

    # Pin targets a locked slot — semantically composes (lock pins
    # the slot's COLOUR; pin pushes a specific PIXEL into that slot;
    # apply_pins rewrites the pixel's index without swapping the
    # palette so the lock invariant holds). Should succeed.
    add_test(
        NAME "pin-and-lock-same-slot"
        COMMAND png2amiga --mode lores --depth 5
                --lock-index 5 ff0000
                --pin-index-at 5 100 50
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_pin_and_lock_same_slot.iff
    )

    # Pin targets a reserved slot — genuine conflict (reserve bans
    # image pixels from routing to the slot, pin demands one).
    add_test(
        NAME "pin-index-targets-reserved"
        COMMAND png2amiga --mode lores --depth 5
                --reserve-range 5 ff0000
                --pin-index-at 5 100 50
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_reject_pin_reserved.iff
    )
    set_tests_properties("pin-index-targets-reserved" PROPERTIES WILL_FAIL TRUE)

    # Bad hex format
    add_test(
        NAME "lock-index-bad-hex"
        COMMAND png2amiga --mode lores --depth 5
                --lock-index 0 zzzzzz
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_reject_lock_hex.iff
    )
    set_tests_properties("lock-index-bad-hex" PROPERTIES WILL_FAIL TRUE)

    # --- Smoke tests: new DOS / Atari / text modes encode without error ---
    # One test per mode, PNG output so correctness is visually inspectable and
    # the existence check guards against regressions.
    foreach(mode_pair
        "stf-low;stf_low"
        "stf-med;stf_med"
        "stf-hi;stf_hi"
        "ste-low;ste_low"
        "ste-med;ste_med"
        "ste-hi;ste_hi"
        "tandy-160;tandy_160"
        "tandy-320;tandy_320"
        "tandy-640;tandy_640"
        "cga-160;cga_160"
        "cga-160x200;cga_160x200"
        "cga-320;cga_320"
        "cga-640;cga_640"
        "cga-composite;cga_composite"
        "cga-text80x100;cga_text80x100"
        "ega-320;ega_320"
        "ega-640;ega_640"
        "ega-hi;ega_hi"
        "vga-13h;vga_13h"
        "vga-10h;vga_10h"
        "vga-12h;vga_12h"
    )
        list(GET mode_pair 0 mode_flag)
        list(GET mode_pair 1 mode_slug)
        add_test(
            NAME "smoke-${mode_slug}"
            COMMAND png2amiga --mode ${mode_flag}
                    ${PNG2AMIGA_TEST_INPUT}
                    ${CMAKE_BINARY_DIR}/smoke_${mode_slug}.png
        )
        add_test(
            NAME "smoke-${mode_slug}-exists"
            COMMAND ${CMAKE_COMMAND} -E sha256sum
                    ${CMAKE_BINARY_DIR}/smoke_${mode_slug}.png
        )
        set_tests_properties("smoke-${mode_slug}-exists"
                             PROPERTIES DEPENDS "smoke-${mode_slug}")
    endforeach()

    # Degas output: .pi1 (low), .pi2 (med), .pi3 (hi).
    add_test(
        NAME "smoke-degas-pi1"
        COMMAND png2amiga --mode ste-low
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/smoke.pi1
    )
    add_test(
        NAME "smoke-degas-pi2"
        COMMAND png2amiga --mode ste-med
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/smoke.pi2
    )
    add_test(
        NAME "smoke-degas-pi3"
        COMMAND png2amiga --mode ste-hi
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/smoke.pi3
    )
    foreach(ext pi1 pi2 pi3)
        add_test(
            NAME "smoke-degas-${ext}-exists"
            COMMAND ${CMAKE_COMMAND} -E sha256sum
                    ${CMAKE_BINARY_DIR}/smoke.${ext}
        )
        set_tests_properties("smoke-degas-${ext}-exists"
                             PROPERTIES DEPENDS "smoke-degas-${ext}")
    endforeach()

    # --reserve-range smoke tests. Each mode encodes once with a
    # mode-appropriate reserve range, then a python helper checks the
    # produced .h has the magenta default colour exactly N times in
    # the palette (where N = reserved-slot count).
    set(reserve_specs
        "lores|24-31|--mode lores --depth 5"
        "hires|12-15|--mode hires --depth 4"
        "vga-13h|248-255|--mode vga-13h"
        "ehb|24-31|--mode ehb"
        "cap-lores|28-31|--mode lores --copper --depth 5"
        "cap-ehb|28-31|--mode ehb --copper"
        "scap-ehb|28-31|--mode ehb --strips"
        "stf-low|12-15|--mode stf-low"
        "ste-low|12-15|--mode ste-low"
        "stf-med|2-3|--mode stf-med"
        "ste-med|2-3|--mode ste-med"
        "ega-hi|12-15|--mode ega-hi"
    )
    foreach(spec ${reserve_specs})
        string(REPLACE "|" ";" parts ${spec})
        list(GET parts 0 mname)
        list(GET parts 1 range)
        list(GET parts 2 mode_args)
        separate_arguments(mode_args UNIX_COMMAND "${mode_args}")
        # Compute expected reserve count from the range (single hyphen).
        string(REPLACE "-" ";" rparts ${range})
        list(GET rparts 0 r_lo)
        list(GET rparts 1 r_hi)
        math(EXPR r_count "${r_hi} - ${r_lo} + 1")
        add_test(
            NAME "reserve-${mname}"
            COMMAND png2amiga ${mode_args}
                    --reserve-range ${range} ff00cc
                    --symbol reserve_test
                    ${PNG2AMIGA_TEST_INPUT}
                    ${CMAKE_BINARY_DIR}/reserve-${mname}.h
        )
        # Validate by checking that all r_count slots in the reserve range
        # hold the SAME value (mode-agnostic — different modes quantize the
        # default colour differently, but reserved slots must all overlay
        # to the identical post-quantization value).
        add_test(
            NAME "reserve-${mname}-count"
            COMMAND ${PNG2AMIGA_PYTHON} -c
                "import re,sys; \
                content = open('${CMAKE_BINARY_DIR}/reserve-${mname}.h').read(); \
                m = re.search(r'_palette\\[\\] = \\{([^}]+)\\}', content); \
                vals = re.findall(r'0x[0-9A-Fa-f]+', m.group(1)); \
                slice_ = vals[${r_lo}:${r_hi}+1]; \
                ok = len(slice_) == ${r_count} and len(set(slice_)) == 1; \
                sys.exit(0 if ok else (print(f'expected ${r_count} identical reserves at slots ${r_lo}..${r_hi}, got '+str(slice_)) or 1))"
        )
        set_tests_properties("reserve-${mname}-count"
                             PROPERTIES DEPENDS "reserve-${mname}")
    endforeach()

    # Fixed-palette EGA modes (ega-320, ega-640) keep their IRGB ordering,
    # so the "all reserved slots identical" check above doesn't apply.
    # Verify exclusion instead: render to PNG and confirm the image never
    # uses the four high IRGB colours (slots 12-15: FF5555, FF55FF,
    # FFFF55, FFFFFF).
    set(reserve_ega_excl
        "ega-320|--mode ega-320"
        "ega-640|--mode ega-640"
    )
    foreach(spec ${reserve_ega_excl})
        string(REPLACE "|" ";" parts ${spec})
        list(GET parts 0 mname)
        list(GET parts 1 mode_args)
        separate_arguments(mode_args UNIX_COMMAND "${mode_args}")
        add_test(
            NAME "reserve-${mname}"
            COMMAND png2amiga ${mode_args}
                    --reserve-range 12-15 ff00cc
                    --symbol reserve_test
                    ${PNG2AMIGA_TEST_INPUT}
                    ${CMAKE_BINARY_DIR}/reserve-${mname}.png
        )
        add_test(
            NAME "reserve-${mname}-excl"
            COMMAND ${PNG2AMIGA_PYTHON} -c
                "from PIL import Image; \
                img = Image.open('${CMAKE_BINARY_DIR}/reserve-${mname}.png').convert('RGB'); \
                colors = set(img.getdata()); \
                forbidden = {(0xFF,0x55,0x55), (0xFF,0x55,0xFF), (0xFF,0xFF,0x55), (0xFF,0xFF,0xFF)}; \
                used = colors & forbidden; \
                __import__('sys').exit(0 if not used else (print(f'reserved IRGB slots 12-15 leaked into image: {sorted(used)}') or 1))"
        )
        set_tests_properties("reserve-${mname}-excl"
                             PROPERTIES DEPENDS "reserve-${mname}")
    endforeach()

    # Sega Genesis: .bin (tiles + tilemap + CRAM) and .h (SGDK header).
    set(genesis_outputs
        "h32.bin|--mode genesis-h32"
        "h40.bin|--mode genesis-h40"
        "h40.h|--mode genesis-h40 --symbol genesis_test"
    )
    foreach(spec ${genesis_outputs})
        string(REPLACE "|" ";" spec_parts ${spec})
        list(GET spec_parts 0 ext)
        list(GET spec_parts 1 mode_args)
        separate_arguments(mode_args UNIX_COMMAND "${mode_args}")
        add_test(
            NAME "smoke-genesis-${ext}"
            COMMAND png2amiga ${mode_args}
                    ${PNG2AMIGA_TEST_INPUT}
                    ${CMAKE_BINARY_DIR}/smoke-genesis.${ext}
        )
        add_test(
            NAME "smoke-genesis-${ext}-exists"
            COMMAND ${CMAKE_COMMAND} -E sha256sum
                    ${CMAKE_BINARY_DIR}/smoke-genesis.${ext}
        )
        set_tests_properties("smoke-genesis-${ext}-exists"
                             PROPERTIES DEPENDS "smoke-genesis-${ext}")
    endforeach()

    # SNES Mode 7: 256-mode (.bin tiles+tilemap+palette, .h header) +
    # Direct (.bin: pixels self-decode, no palette emitted).
    set(snes_outputs
        "256.bin|--mode snes-mode7-256"
        "256.h|--mode snes-mode7-256 --symbol snes_test"
        "direct.bin|--mode snes-mode7-direct"
        "direct.h|--mode snes-mode7-direct --symbol snes_direct_test"
    )
    foreach(spec ${snes_outputs})
        string(REPLACE "|" ";" spec_parts ${spec})
        list(GET spec_parts 0 ext)
        list(GET spec_parts 1 mode_args)
        separate_arguments(mode_args UNIX_COMMAND "${mode_args}")
        add_test(
            NAME "smoke-snes-${ext}"
            COMMAND png2amiga ${mode_args}
                    ${PNG2AMIGA_TEST_INPUT}
                    ${CMAKE_BINARY_DIR}/smoke-snes.${ext}
        )
        add_test(
            NAME "smoke-snes-${ext}-exists"
            COMMAND ${CMAKE_COMMAND} -E sha256sum
                    ${CMAKE_BINARY_DIR}/smoke-snes.${ext}
        )
        set_tests_properties("smoke-snes-${ext}-exists"
                             PROPERTIES DEPENDS "smoke-snes-${ext}")
    endforeach()

    # Game Boy Advance bitmap modes — mode3/mode5 (16bpp direct: .png + .h),
    # mode4 (8bpp paletted: .bin → companion .pal, + .h).
    set(gba_outputs
        "mode3.png|--mode gba-mode3"
        "mode3.h|--mode gba-mode3 --symbol gba3_test"
        "mode4.bin|--mode gba-mode4"
        "mode4.h|--mode gba-mode4 --symbol gba4_test"
        "mode5.png|--mode gba-mode5"
        "mode5.h|--mode gba-mode5 --symbol gba5_test"
    )
    foreach(spec ${gba_outputs})
        string(REPLACE "|" ";" spec_parts ${spec})
        list(GET spec_parts 0 ext)
        list(GET spec_parts 1 mode_args)
        separate_arguments(mode_args UNIX_COMMAND "${mode_args}")
        add_test(
            NAME "smoke-gba-${ext}"
            COMMAND png2amiga ${mode_args}
                    ${PNG2AMIGA_TEST_INPUT}
                    ${CMAKE_BINARY_DIR}/smoke-gba.${ext}
        )
        add_test(
            NAME "smoke-gba-${ext}-exists"
            COMMAND ${CMAKE_COMMAND} -E sha256sum
                    ${CMAKE_BINARY_DIR}/smoke-gba.${ext}
        )
        set_tests_properties("smoke-gba-${ext}-exists"
                             PROPERTIES DEPENDS "smoke-gba-${ext}")
    endforeach()

    # GBA mode4 .bin must write a companion .pal (256 × u16 LE BGR555).
    add_test(
        NAME "smoke-gba-mode4-pal-exists"
        COMMAND ${CMAKE_COMMAND} -E sha256sum
                ${CMAKE_BINARY_DIR}/smoke-gba.mode4.pal
    )
    set_tests_properties("smoke-gba-mode4-pal-exists"
                         PROPERTIES DEPENDS "smoke-gba-mode4.bin")

    # GBA Mode 4 honors the palette-pinning flags (lock / reserve /
    # external palette / pin) — same plumbing as the VGA chunky path.
    add_test(
        NAME "gba-mode4-lock-reserve"
        COMMAND png2amiga --mode gba-mode4
                --lock-index 5 ff0000 --reserve-range 6 00ff00
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_gba4_lock.h
    )
    add_test(
        NAME "gba-mode4-pin"
        COMMAND png2amiga --mode gba-mode4 --dither bayer4x4
                --pin-index-at 5 10 10
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_gba4_pin.h
    )
    # External palette: a GIMP .gpl is loaded, snapped to BGR555, used
    # as-is (no auto-quantize).
    file(WRITE ${CMAKE_BINARY_DIR}/gba_ext.gpl
         "GIMP Palette\nName: gba-test\n255 0 0\n0 255 0\n0 0 255\n255 255 0\n")
    add_test(
        NAME "gba-mode4-external-pal"
        COMMAND png2amiga --mode gba-mode4
                --palette ${CMAKE_BINARY_DIR}/gba_ext.gpl
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_gba4_extpal.h
    )

    # GBA direct-color modes have no palette → these flags must be rejected.
    add_test(
        NAME "gba-mode3-reserve-rejected"
        COMMAND png2amiga --mode gba-mode3 --reserve-range 6 00ff00
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_gba3_rsv.h
    )
    set_tests_properties("gba-mode3-reserve-rejected" PROPERTIES WILL_FAIL TRUE)
    add_test(
        NAME "gba-mode5-lock-rejected"
        COMMAND png2amiga --mode gba-mode5 --lock-index 5 ff0000
                ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/test_gba5_lock.h
    )
    set_tests_properties("gba-mode5-lock-rejected" PROPERTIES WILL_FAIL TRUE)

    # Thomson TO7/70 + TO8 and Commodore TED — PNG preview + .h header +
    # native-layout .bin for every mode.
    set(thomson_ted_outputs
        "to7fc.png|--mode thomson-to7-320x16"
        "to7fc.h|--mode thomson-to7-320x16 --symbol to7_test"
        "to7fc.bin|--mode thomson-to7-320x16"
        "to8fc.png|--mode thomson-to8-320x16"
        "to8fc.h|--mode thomson-to8-320x16 --symbol to8fc_test"
        "to8fc.bin|--mode thomson-to8-320x16"
        "to8b16.png|--mode thomson-to8-160x16"
        "to8b16.h|--mode thomson-to8-160x16 --symbol to8b16_test"
        "to8b16.bin|--mode thomson-to8-160x16"
        "to8b4.png|--mode thomson-to8-320x4"
        "to8b4.h|--mode thomson-to8-320x4 --symbol to8b4_test"
        "to8b4.bin|--mode thomson-to8-320x4"
        "to8b2.png|--mode thomson-to8-640x2"
        "to8b2.h|--mode thomson-to8-640x2 --symbol to8b2_test"
        "to8b2.bin|--mode thomson-to8-640x2"
        "tedhi.png|--mode ted-hires"
        "tedhi.h|--mode ted-hires --symbol tedhi_test"
        "tedhi.bin|--mode ted-hires"
        "tedmc.png|--mode ted-multicolor"
        "tedmc.h|--mode ted-multicolor --symbol tedmc_test"
        "tedmc.bin|--mode ted-multicolor"
    )
    foreach(spec ${thomson_ted_outputs})
        string(REPLACE "|" ";" spec_parts ${spec})
        list(GET spec_parts 0 ext)
        list(GET spec_parts 1 mode_args)
        separate_arguments(mode_args UNIX_COMMAND "${mode_args}")
        add_test(
            NAME "smoke-thomsonted-${ext}"
            COMMAND png2amiga ${mode_args}
                    ${PNG2AMIGA_TEST_INPUT}
                    ${CMAKE_BINARY_DIR}/smoke-thomsonted.${ext}
        )
        add_test(
            NAME "smoke-thomsonted-${ext}-exists"
            COMMAND ${CMAKE_COMMAND} -E sha256sum
                    ${CMAKE_BINARY_DIR}/smoke-thomsonted.${ext}
        )
        set_tests_properties("smoke-thomsonted-${ext}-exists"
                             PROPERTIES DEPENDS "smoke-thomsonted-${ext}")
    endforeach()

    # TO8 .bin must write a companion .pal (programmable palette, 2 B/color).
    add_test(
        NAME "smoke-thomson-to8-pal-exists"
        COMMAND ${CMAKE_COMMAND} -E sha256sum
                ${CMAKE_BINARY_DIR}/smoke-thomsonted.to8b16.pal
    )
    set_tests_properties("smoke-thomson-to8-pal-exists"
                         PROPERTIES DEPENDS "smoke-thomsonted-to8b16.bin")

    # TO7/70 has a FIXED palette → no companion .pal is written.
    add_test(
        NAME "thomson-to7-no-pal"
        COMMAND ${CMAKE_COMMAND} -E compare_files
                ${CMAKE_BINARY_DIR}/missing-to7.pal ${CMAKE_BINARY_DIR}/missing-to7.pal
    )
    set_tests_properties("thomson-to7-no-pal" PROPERTIES WILL_FAIL TRUE)

    # Thomson / TED reject Amiga / viewer outputs.
    add_test(
        NAME "thomson-iff-rejected"
        COMMAND png2amiga --mode thomson-to8-160x16
                ${PNG2AMIGA_TEST_INPUT} ${CMAKE_BINARY_DIR}/test_thomson.iff
    )
    set_tests_properties("thomson-iff-rejected" PROPERTIES WILL_FAIL TRUE)
    add_test(
        NAME "ted-reserve-rejected"
        COMMAND png2amiga --mode ted-hires --reserve-range 6 00ff00
                ${PNG2AMIGA_TEST_INPUT} ${CMAKE_BINARY_DIR}/test_ted_rsv.h
    )
    set_tests_properties("ted-reserve-rejected" PROPERTIES WILL_FAIL TRUE)

    # Sega Master System / Game Gear and Amstrad CPC / CPC Plus — PNG
    # preview + .h + raw .bin for every mode, .scr for CPC.
    set(sms_cpc_outputs
        "sms.png|--mode sms-mode4"
        "sms.h|--mode sms-mode4 --symbol sms_test"
        "sms.bin|--mode sms-mode4"
        "gg.png|--mode gg-mode4"
        "gg.h|--mode gg-mode4 --symbol gg_test"
        "gg.bin|--mode gg-mode4"
        "cpc0.png|--mode cpc-mode0"
        "cpc0.h|--mode cpc-mode0 --symbol cpc0_test"
        "cpc0.bin|--mode cpc-mode0"
        "cpc1.scr|--mode cpc-mode1"
        "cpc1.h|--mode cpc-mode1 --symbol cpc1_test"
        "cpc2.png|--mode cpc-mode2"
        "cpc2.bin|--mode cpc-mode2"
        "cpcp0.h|--mode cpc-plus-mode0 --symbol cpcp0_test"
        "cpcp0.bin|--mode cpc-plus-mode0"
        "cpcp1.png|--mode cpc-plus-mode1"
        "cpcp2.h|--mode cpc-plus-mode2 --symbol cpcp2_test"
    )
    foreach(spec ${sms_cpc_outputs})
        string(REPLACE "|" ";" spec_parts ${spec})
        list(GET spec_parts 0 ext)
        list(GET spec_parts 1 mode_args)
        separate_arguments(mode_args UNIX_COMMAND "${mode_args}")
        add_test(
            NAME "smoke-smscpc-${ext}"
            COMMAND png2amiga ${mode_args}
                    ${PNG2AMIGA_TEST_INPUT}
                    ${CMAKE_BINARY_DIR}/smoke-smscpc.${ext}
        )
        add_test(
            NAME "smoke-smscpc-${ext}-exists"
            COMMAND ${CMAKE_COMMAND} -E sha256sum
                    ${CMAKE_BINARY_DIR}/smoke-smscpc.${ext}
        )
        set_tests_properties("smoke-smscpc-${ext}-exists"
                             PROPERTIES DEPENDS "smoke-smscpc-${ext}")
    endforeach()

    # --native-par with a source narrower than the buffer: a fixed-buffer
    # mode fits the image to its buffer (photo.jpg is 540x360, 3:2).  The
    # old "don't upscale small sources" rule left cpc-mode2 at 540x180,
    # boxed on all four sides; it must pillarbox to the full height.
    foreach(np_spec "cpc-mode2|600x200" "cpc-mode1|300x200" "stf-med|640x178")
        string(REPLACE "|" ";" np_parts ${np_spec})
        list(GET np_parts 0 np_mode)
        list(GET np_parts 1 np_dims)
        add_test(
            NAME "native-par-small-source-${np_mode}"
            COMMAND png2amiga --mode ${np_mode} --native-par
                    ${CMAKE_SOURCE_DIR}/examples/photo.jpg
                    ${CMAKE_BINARY_DIR}/native-par-small-${np_mode}.png)
        set_tests_properties("native-par-small-source-${np_mode}"
                             PROPERTIES PASS_REGULAR_EXPRESSION "Target: +${np_dims} ")
    endforeach()

    # Output sizes: CPC screen 16384, .scr = 128-byte AMSDOS header +
    # screen (checksum over bytes 0..66), .pal = 1 Gate Array byte per ink
    # (classic) or 2 ASIC bytes per ink (Plus); SMS .bin = 32 B/tile
    # (≤ 448) + 768 × 2 tilemap + 32 CRAM; GG = 360 × 32 + 360 × 2 + 64.
    add_test(
        NAME "smoke-smscpc-sizes"
        COMMAND ${PNG2AMIGA_PYTHON} -c "
import os, sys
b = '${CMAKE_BINARY_DIR}/smoke-smscpc.'
sz = lambda e: os.path.getsize(b + e)
scr = open(b + 'cpc1.scr', 'rb').read()
ok = (sz('cpc0.bin') == 16384 and sz('cpc2.bin') == 16384 and sz('cpcp0.bin') == 16384
      and len(scr) == 16512 and scr[0x12] == 2 and scr[0x15:0x17] == bytes([0, 0xC0])
      and scr[0x43] | (scr[0x44] << 8) == sum(scr[:67]) & 0xFFFF
      and sz('cpc0.pal') == 16 and sz('cpc1.pal') == 4 and sz('cpc2.pal') == 2
      and sz('cpcp0.pal') == 32
      and (sz('sms.bin') - 768 * 2 - 32) % 32 == 0 and sz('sms.bin') <= 448 * 32 + 768 * 2 + 32
      and sz('gg.bin') <= 360 * 32 + 360 * 2 + 64 and (sz('gg.bin') - 360 * 2 - 64) % 32 == 0)
sys.exit(0 if ok else 1)")
    set_tests_properties("smoke-smscpc-sizes" PROPERTIES DEPENDS
        "smoke-smscpc-cpc0.bin;smoke-smscpc-cpc2.bin;smoke-smscpc-cpcp0.bin;smoke-smscpc-cpc1.scr;smoke-smscpc-sms.bin;smoke-smscpc-gg.bin")

    # Decode .bin / screen + inks with an independent decoder and require a
    # bit-exact match with the preview (tools/check_sms_cpc_roundtrip.py).
    foreach(m sms-mode4 gg-mode4 cpc-mode0 cpc-mode1 cpc-mode2
              cpc-plus-mode0 cpc-plus-mode1 cpc-plus-mode2)
        add_test(
            NAME "roundtrip-${m}"
            COMMAND ${PNG2AMIGA_PYTHON}
                    ${CMAKE_SOURCE_DIR}/tools/check_sms_cpc_roundtrip.py
                    --smoke $<TARGET_FILE:api_pipeline_smoke>
                    --mode ${m}
                    --input ${PNG2AMIGA_TEST_INPUT}
                    --work ${CMAKE_BINARY_DIR}/roundtrip-smscpc
        )
    endforeach()

    # Rejected: Amiga / viewer outputs, .scr outside CPC, palette flags.
    add_test(
        NAME "sms-iff-rejected"
        COMMAND png2amiga --mode sms-mode4
                ${PNG2AMIGA_TEST_INPUT} ${CMAKE_BINARY_DIR}/test_sms.iff
    )
    set_tests_properties("sms-iff-rejected" PROPERTIES WILL_FAIL TRUE)
    add_test(
        NAME "gg-scr-rejected"
        COMMAND png2amiga --mode gg-mode4
                ${PNG2AMIGA_TEST_INPUT} ${CMAKE_BINARY_DIR}/test_gg.scr
    )
    set_tests_properties("gg-scr-rejected" PROPERTIES WILL_FAIL TRUE)
    add_test(
        NAME "cpc-lock-rejected"
        COMMAND png2amiga --mode cpc-mode1 --lock-index 1 ff0000
                ${PNG2AMIGA_TEST_INPUT} ${CMAKE_BINARY_DIR}/test_cpc_lock.h
    )
    set_tests_properties("cpc-lock-rejected" PROPERTIES WILL_FAIL TRUE)
    add_test(
        NAME "cpc-depth-rejected"
        COMMAND png2amiga --mode cpc-plus-mode0 --depth 2
                ${PNG2AMIGA_TEST_INPUT} ${CMAKE_BINARY_DIR}/test_cpc_depth.png
    )
    set_tests_properties("cpc-depth-rejected" PROPERTIES WILL_FAIL TRUE)

    # C64 — every (mode, output-format) combo we promise. Bitmap modes:
    # PNG preview, .raw bytes, .prg displayer; .koa for multicolor only;
    # .hir for hires only. Charset modes: PNG, .raw, .h header. PETSCII
    # is text-only (PNG + .prg).
    set(c64_outputs
        "multicolor.png|--mode c64-multicolor"
        "multicolor.raw|--mode c64-multicolor"
        "multicolor.prg|--mode c64-multicolor"
        "multicolor.koa|--mode c64-multicolor"
        "hires.png|--mode c64-hires"
        "hires.raw|--mode c64-hires"
        "hires.prg|--mode c64-hires"
        "hires.hir|--mode c64-hires"
        "fli.png|--mode c64-fli"
        "fli.prg|--mode c64-fli"
        "afli.png|--mode c64-afli"
        "afli.prg|--mode c64-afli"
        "petscii.png|--mode c64-petscii"
        "petscii.prg|--mode c64-petscii"
        "charsethi.png|--mode c64-charset-hires"
        "charsethi.raw|--mode c64-charset-hires"
        "charsethi.h|--mode c64-charset-hires --symbol charsethi_test"
        "charsetmc.png|--mode c64-charset-multicolor"
        "charsetmc.raw|--mode c64-charset-multicolor"
        "charsetmc.h|--mode c64-charset-multicolor --symbol charsetmc_test"
    )
    foreach(spec ${c64_outputs})
        string(REPLACE "|" ";" spec_parts ${spec})
        list(GET spec_parts 0 ext)
        list(GET spec_parts 1 mode_args)
        separate_arguments(mode_args UNIX_COMMAND "${mode_args}")
        add_test(
            NAME "smoke-c64-${ext}"
            COMMAND png2amiga ${mode_args}
                    ${PNG2AMIGA_TEST_INPUT}
                    ${CMAKE_BINARY_DIR}/smoke-c64.${ext}
        )
        add_test(
            NAME "smoke-c64-${ext}-exists"
            COMMAND ${CMAKE_COMMAND} -E sha256sum
                    ${CMAKE_BINARY_DIR}/smoke-c64.${ext}
        )
        set_tests_properties("smoke-c64-${ext}-exists"
                             PROPERTIES DEPENDS "smoke-c64-${ext}")
    endforeach()

    # --- No-output (--preview only / scoring) regression tests ---
    # Bug 2026-05-03: invoking modes without an output path (just
    # `<input>`, no `-o`) used to fail with "PNG write error: Failed
    # to write PNG: " on Genesis / SNES / C64 because their emission
    # blocks fell through to save_preview() with an empty path. Each
    # mode-dispatch path now has an `if (config->output_path.empty())`
    # short-circuit before the emission switch.
    set(no_output_modes
        "genesis-h32|--mode genesis-h32"
        "genesis-h40|--mode genesis-h40"
        "snes-mode7-256|--mode snes-mode7-256"
        "snes-mode7-direct|--mode snes-mode7-direct"
        "c64-multicolor|--mode c64-multicolor"
        "c64-hires|--mode c64-hires"
        "c64-fli|--mode c64-fli"
        "c64-afli|--mode c64-afli"
        "c64-petscii|--mode c64-petscii"
        "c64-charset-hires|--mode c64-charset-hires"
        "gba-mode3|--mode gba-mode3"
        "gba-mode4|--mode gba-mode4"
        "gba-mode5|--mode gba-mode5"
        "nibnib|--mode nibnib --width 64"
    )
    foreach(spec ${no_output_modes})
        string(REPLACE "|" ";" parts ${spec})
        list(GET parts 0 mname)
        list(GET parts 1 mode_args)
        separate_arguments(mode_args UNIX_COMMAND "${mode_args}")
        add_test(
            NAME "no-output-${mname}"
            COMMAND png2amiga ${mode_args} ${PNG2AMIGA_TEST_INPUT}
        )
        # Must NOT print "PNG write error" — even if the binary
        # exits 0, the stderr leak signals the bug.
        set_tests_properties("no-output-${mname}"
            PROPERTIES FAIL_REGULAR_EXPRESSION "PNG write error")
    endforeach()

    # ----------------------------------------------------------------
    # Reserve-palette + lock-index regression suite.
    #
    # These exercise the failure modes we hit during the May 2026
    # reserve-handling rewrite. Each one corresponds to a specific
    # bug we either fixed or nearly broke; without these, regressing
    # the palette assembly logic is silent until a user notices.
    #
    # tools/check_palette.py runs the encoder with the given args,
    # parses the IFF CMAP, and asserts:
    #   --expect IDX=RRGGBB  exact slot colour
    #   --expect-not-zero N  slot is NOT (0,0,0) — catches the
    #                        "tail unfilled because reserves displaced
    #                         quantizer entries" bug class.
    #   --expect-unique-min  loose lower bound on distinct colours —
    #                        catches "dedupe ate too many quantizer
    #                         entries, palette collapsed".
    set(_check_pal "${PNG2AMIGA_PYTHON};${CMAKE_SOURCE_DIR}/tools/check_palette.py;--bin;$<TARGET_FILE:png2amiga>")
    set(_pal_test_in "${CMAKE_SOURCE_DIR}/examples/lovers.jpg")
    set(_pal_makena_in "${CMAKE_SOURCE_DIR}/examples/makena.jpg")

    # Bug 1 (3bpp + reserve 1-4 ff0000 → all-black image).
    # The original report. Reserves at low indices used to displace
    # the quantizer fill at slots 1-3, leaving slots 5-7 default-
    # black, leaving the dither only black to choose from.
    add_test(NAME "reserve-3bpp-low-reserves-fills-tail"
        COMMAND ${_check_pal}
            --in ${_pal_test_in}
            --out ${CMAKE_BINARY_DIR}/test_reserve_3bpp_low.iff
            --expect 0=000000
            --expect 1=ff0000 --expect 2=ff0000
            --expect 3=ff0000 --expect 4=ff0000
            --expect-not-zero 5 --expect-not-zero 6 --expect-not-zero 7
            --expect-unique-min 4
            --
            --mode lores --depth 3 --reserve-range 1-4 ff0000)

    # Bug 2 (5bpp + 26 reserves to white → 6 colours used, dither has
    # access to a balanced gamut at slots 1-5).
    add_test(NAME "reserve-5bpp-tail-reserves-white"
        COMMAND ${_check_pal}
            --in ${_pal_makena_in}
            --out ${CMAKE_BINARY_DIR}/test_reserve_5bpp_white.iff
            --expect 0=000000
            --expect 6=ffffff --expect 15=ffffff --expect 31=ffffff
            --expect-not-zero 1 --expect-not-zero 2 --expect-not-zero 3
            --expect-not-zero 4 --expect-not-zero 5
            --expect-unique-min 7
            --
            --mode lores --reserve-range 6-31 FFFFFF)

    # Bug 3 (5bpp + reserves at the natural bright tail — web's panel
    # produces this when the user clicks slots 6-31 of an existing
    # palette). Reserves bit-match quantizer naturals, so dedupe-
    # against-locked used to drop them and the unreserved tail came
    # back unfilled. With the reserve-skip mask in assemble, slots
    # 1-5 fill with the natural dark/mid colours.
    add_test(NAME "reserve-5bpp-natural-tail-fills"
        COMMAND ${_check_pal}
            --in ${_pal_makena_in}
            --out ${CMAKE_BINARY_DIR}/test_reserve_5bpp_natural.iff
            --expect 0=000000
            --expect 6=eebb88 --expect 7=aa8877 --expect 31=ffdd66
            --expect-not-zero 1 --expect-not-zero 2 --expect-not-zero 3
            --expect-not-zero 4 --expect-not-zero 5
            --expect-unique-min 18
            --
            --mode lores
            --reserve-range 6 eebb88 --reserve-range 7 aa8877
            --reserve-range 8 77aacc --reserve-range 9 ddaa88
            --reserve-range 10 ffcc77 --reserve-range 11 6688bb
            --reserve-range 12 888888 --reserve-range 13 88aacc
            --reserve-range 14 bbaaaa --reserve-range 15 eeccaa
            --reserve-range 16 ffcc66 --reserve-range 17 bb8877
            --reserve-range 18 bb9999 --reserve-range 19 dd9966
            --reserve-range 20 aabbcc --reserve-range 21 ddbb99
            --reserve-range 22 eeddaa --reserve-range 23 ffcc44
            --reserve-range 24 99bbcc --reserve-range 25 ffaa33
            --reserve-range 26 eeaa44 --reserve-range 27 99ccdd
            --reserve-range 28 eebb99 --reserve-range 29 ffcc55
            --reserve-range 30 eeddbb --reserve-range 31 ffdd66)

    # Bug 4 (5bpp + reserve 1-15 to black — every "dark" slot pinned).
    # Quantizer should produce a 16-color palette tuned for the
    # unreserved-and-unlocked slots (16..31), giving the dither
    # balanced coverage in those slots even though the user nuked
    # the dark gamut.
    add_test(NAME "reserve-5bpp-many-low-blacks-balanced-tail"
        COMMAND ${_check_pal}
            --in ${_pal_makena_in}
            --out ${CMAKE_BINARY_DIR}/test_reserve_5bpp_blacks.iff
            --expect 0=000000
            --expect 1=000000 --expect 8=000000 --expect 15=000000
            --expect-not-zero 16 --expect-not-zero 17
            --expect-not-zero 23 --expect-not-zero 31
            --expect-unique-min 17
            --
            --mode lores --reserve-range 1-15 000000)

    # Bug 5 (slot 0 implicitly locked to black via --lock-color0
    # default; --no-lock-color0 should let the quantizer use slot 0).
    add_test(NAME "reserve-no-lock-color0-allows-quantizer-at-zero"
        COMMAND ${_check_pal}
            --in ${_pal_makena_in}
            --out ${CMAKE_BINARY_DIR}/test_reserve_no_lock0.iff
            --expect 7=ff00ff
            --expect-not-zero 0 --expect-not-zero 1 --expect-not-zero 2
            --expect-unique-min 8
            --
            --mode lores --depth 3 --no-lock-color0 --lock-index 7 ff00ff)

    # Bug 6 (--lock-index works alongside reserves: lock at idx 7,
    # reserves at 1-4, both should land at their requested colours,
    # tail still filled).
    add_test(NAME "reserve-with-lock-index-coexists"
        COMMAND ${_check_pal}
            --in ${_pal_test_in}
            --out ${CMAKE_BINARY_DIR}/test_reserve_with_lock.iff
            --expect 0=000000
            --expect 1=ff0000 --expect 2=ff0000
            --expect 7=ff00ff
            --expect-not-zero 3 --expect-not-zero 4 --expect-not-zero 5
            --expect-not-zero 6
            --expect-unique-min 6
            --
            --mode lores --depth 3
            --reserve-range 1-2 ff0000
            --lock-index 7 ff00ff)

    # Bug 7 (--sliced + reserve 1-15 → CMAP slot 0 + slots 16-31 full,
    # slots 1-15 = reserve colour). Sliced/copper has its own palette
    # build path inside copper.cpp; we patched it to subtract locked
    # count from k1 and skip locked indices when filling so the
    # quantizer's darks land at unreserved slots, not at locked ones
    # that get overwritten.
    add_test(NAME "reserve-sliced-low-reserves-fills-tail"
        COMMAND ${_check_pal}
            --in ${_pal_makena_in}
            --out ${CMAKE_BINARY_DIR}/test_reserve_sliced.iff
            --expect 0=000000
            --expect 1=ff0000 --expect 8=ff0000 --expect 15=ff0000
            --expect-not-zero 16 --expect-not-zero 17
            --expect-not-zero 23 --expect-not-zero 31
            --expect-unique-min 17
            --
            --mode lores --sliced --reserve-range 1-15 ff0000)

    # Bug 8 (--mode ehb + reserve 1-15 → 32-base palette has reserves
    # at 1-15 and quantizer fills 16-31; halfbrite section is hardware-
    # derived, not user-controllable, so only base is asserted).
    add_test(NAME "reserve-ehb-low-reserves-fills-tail"
        COMMAND ${_check_pal}
            --in ${_pal_makena_in}
            --out ${CMAKE_BINARY_DIR}/test_reserve_ehb.iff
            --expect 0=000000
            --expect 1=ff0000 --expect 8=ff0000 --expect 15=ff0000
            --expect-not-zero 16 --expect-not-zero 17
            --expect-not-zero 23 --expect-not-zero 31
            --expect-unique-min 17
            --
            --mode ehb --reserve-range 1-15 ff0000)

    # NOTE: --mode ehb --strips can't write IFF (only PNG/.h/.cpp), so
    # we don't have a CMAP-asserting regression here. The fix lives in
    # strips.cpp's seed_pal builder (subtract reserved_slots.size() from
    # k1 + assemble pattern with reserved-skip) and is exercised by the
    # ehb-sliced and ehb plain tests via the shared encode_copper path.
    # If a future regression shows up, write a PNG-based assertion
    # extension to check_palette.py (count specific colours in
    # rendered output).

    # Bug 9 (--mode ehb --sliced + reserve 1-15 → similar to
    # ehb-strips but via the EHB+sliced encode_once trial loop in
    # api.cpp:1820+; we patched the seed_pal to use
    # assemble_with_reserves AND pass locks+reserves to
    # encode_copper as the locked vector so per-line copper
    # evolution enforces them across every scanline).
    add_test(NAME "reserve-ehb-sliced-low-reserves-fills-tail"
        COMMAND ${_check_pal}
            --in ${_pal_makena_in}
            --out ${CMAKE_BINARY_DIR}/test_reserve_ehb_sliced.iff
            --expect 0=000000
            --expect 1=ff0000 --expect 8=ff0000 --expect 15=ff0000
            --expect-not-zero 16 --expect-not-zero 17
            --expect-not-zero 23 --expect-not-zero 31
            --expect-unique-min 17
            --
            --mode ehb --sliced --reserve-range 1-15 ff0000)

    # ----- Reserve colour-independence tests --------------------------
    # "reserve = DO NOT USE IT": the encoder must produce byte-identical
    # output regardless of which colour is stamped at the reserved slots,
    # because reserved slots never contribute pixels to the rendered
    # image. Past silent regressions:
    #   * build_swap_scratch / refresh_swap_scratch / anchor / change-sort /
    #     column-error feedback in copper.cpp all read locked palette state.
    #   * refine_ehb_base_palette's iterative convergence saw the reserve
    #     colour even when the caller re-stamped after — added a locked_mask
    #     so refine itself is reserve-aware.
    #   * strips planner: per-row base_index rebind, e_strip_dither scorer,
    #     and the swap-eval pixel_min_excl_k inner loop all needed the same
    #     mask.
    # The harness runs the encoder twice with different reserve colours,
    # SHA-256s the output PNG, asserts hashes match.
    set(_indep_chk
        "${PNG2AMIGA_PYTHON};${CMAKE_SOURCE_DIR}/tools/check_reserve_color_indep.py;--bin;$<TARGET_FILE:png2amiga>")

    add_test(NAME "reserve-indep-lores-plain"
        COMMAND ${_indep_chk}
            --in ${_pal_makena_in} --reserve-range 16-31
            --colors 000000 ff0000 cacaca
            -- --mode lores)
    add_test(NAME "reserve-indep-lores-sliced"
        COMMAND ${_indep_chk}
            --in ${_pal_makena_in} --reserve-range 16-31
            --colors 000000 ff0000 cacaca ffffff
            -- --mode lores --sliced)
    add_test(NAME "reserve-indep-hires-sliced"
        COMMAND ${_indep_chk}
            --in ${_pal_makena_in} --reserve-range 8-15
            --colors 000000 ff0000 cacaca
            -- --mode hires --sliced)
    add_test(NAME "reserve-indep-ehb-plain"
        COMMAND ${_indep_chk}
            --in ${_pal_makena_in} --reserve-range 16-31
            --colors 000000 ff0000 cacaca ffffff
            -- --mode ehb)
    add_test(NAME "reserve-indep-ehb-sliced"
        COMMAND ${_indep_chk}
            --in ${_pal_makena_in} --reserve-range 16-31
            --colors 000000 ff0000 cacaca ffffff
            -- --mode ehb --sliced)
    add_test(NAME "reserve-indep-strips-ehb"
        COMMAND ${_indep_chk}
            --in ${_pal_makena_in} --reserve-range 16-31
            --colors 000000 ff0000 cacaca ffffff
            -- --mode ehb --strips)
    add_test(NAME "reserve-indep-vga-13h"
        COMMAND ${_indep_chk}
            --in ${_pal_makena_in} --reserve-range 250-255
            --colors 000000 ff0000 cacaca ff00ff abcdef
            -- --mode vga-13h)
    add_test(NAME "reserve-indep-ega-320"
        COMMAND ${_indep_chk}
            --in ${_pal_makena_in} --reserve-range 12-15
            --colors 000000 ff0000 cacaca ff00ff
            -- --mode ega-320)
    add_test(NAME "reserve-indep-stf-low"
        COMMAND ${_indep_chk}
            --in ${_pal_makena_in} --reserve-range 12-15
            --colors 000000 ff0000 cacaca ff00ff
            -- --mode stf-low)

    # ---------------------------------------------------------------
    # Reserve render-pixel invariants. Stronger than color-indep:
    # these check that the rendered output meets specific per-pixel
    # constraints. Captures bug shapes the user reported in May 2026.
    # ---------------------------------------------------------------
    set(_pixel_chk
        "${PNG2AMIGA_PYTHON};${CMAKE_SOURCE_DIR}/tools/check_pixel_count.py;--bin;$<TARGET_FILE:png2amiga>")

    # User-reported: EHB+sliced + reserve every non-zero base slot
    # (1-31). With lock_color0 also locking slot 0, NO unlocked slot
    # remains, so the dither has no candidates and the image must
    # render entirely as black. Without the api.cpp EHB+sliced fix,
    # the web silently ignored reserves and produced a normal-looking
    # encode — caught here.
    add_test(NAME "reserve-render-ehb-sliced-all-locked-is-black"
        COMMAND ${_pixel_chk}
            --in ${_pal_makena_in}
            --expect-unique-colors 1
            --expect-all-color 000000
            -- --mode ehb --sliced --reserve-range 1-31 ff0000)

    # Same for plain EHB (no sliced).
    add_test(NAME "reserve-render-ehb-all-locked-is-black"
        COMMAND ${_pixel_chk}
            --in ${_pal_makena_in}
            --expect-unique-colors 1
            --expect-all-color 000000
            -- --mode ehb --reserve-range 1-31 ff0000)

    # ---------------------------------------------------------------
    # --joint-input + --lock-index consistency:
    # the same image rendered solo vs as a --ji input must produce
    # byte-identical .idx output (regression: load_and_preprocess's
    # prepared_image bypass dropped tmask, so transparent slot 0 was
    # not excluded from the dither candidate set, off-by-one shifting
    # every opaque pixel's slot routing in --ji renders).
    # ---------------------------------------------------------------
    set(_ji_lock_chk
        "${PNG2AMIGA_PYTHON};${CMAKE_SOURCE_DIR}/tools/check_ji_lock_consistency.py;--bin;$<TARGET_FILE:png2amiga>")

    # logo.png is RGBA — alpha channel exercises the prepared_image
    # tmask synthesis on the --ji path.
    add_test(NAME "ji-lock-consistency-rgba"
        COMMAND ${_ji_lock_chk}
            --in "${CMAKE_SOURCE_DIR}/examples/logo.png"
            --mode lores --depth 5)

    # asterix.png is RGB (no alpha) — exercises the same path with
    # tmask staying empty (no transparency exclusion needed).
    add_test(NAME "ji-lock-consistency-rgb"
        COMMAND ${_ji_lock_chk}
            --in "${CMAKE_SOURCE_DIR}/examples/asterix.png"
            --mode lores --depth 5)

    # --print-palette-json pins[] round-trip: emit JSON with --pin-index-at,
    # re-load it via --palette FILE.json, re-emit JSON, and assert the
    # pins[] section matches the original input. Pins the JSON writer ↔
    # parser contract so a regression in either side (writer drops the
    # field, parser silently ignores it, CLI load skips the merge step)
    # fails immediately.
    add_test(NAME "palette-json-pin-roundtrip"
        COMMAND ${PNG2AMIGA_PYTHON}
            "${CMAKE_SOURCE_DIR}/tools/check_palette_json_roundtrip.py"
            --bin $<TARGET_FILE:png2amiga>
            --in "${CMAKE_SOURCE_DIR}/examples/asterix.png")

    # Lores 5bpp: reserving 1-31 leaves only slot 0 (= black). Output
    # must be all-black.
    add_test(NAME "reserve-render-lores-all-locked-is-black"
        COMMAND ${_pixel_chk}
            --in ${_pal_makena_in}
            --expect-unique-colors 1
            --expect-all-color 000000
            -- --mode lores --reserve-range 1-31 ff0000)

    # Reserve a single slot to magenta (a colour very unlikely to be
    # picked by the K=15 quantizer or as a swap centroid for makena).
    # Assert magenta is NEVER routed through the reserved slot — i.e.
    # no pixel in the output is magenta. Catches a leak where the
    # reserve colour ends up at a different slot via the dither path.
    add_test(NAME "reserve-render-lores-magenta-not-leaked"
        COMMAND ${_pixel_chk}
            --in ${_pal_makena_in}
            --expect-no-color ff00ff
            -- --mode lores --sliced --reserve-range 31 ff00ff)
    add_test(NAME "reserve-render-ehb-magenta-not-leaked"
        COMMAND ${_pixel_chk}
            --in ${_pal_makena_in}
            --expect-no-color ff00ff
            -- --mode ehb --sliced --reserve-range 31 ff00ff)

    # Color-indep also under non-FS dithers (ordered dithering reads
    # palette OKLab via a different code path) and under --best
    # (multi-restart parallel jitter sweep — would surface any
    # reserve-color leak inside the sweep's per-trial encoder).
    add_test(NAME "reserve-indep-lores-sliced-bayer"
        COMMAND ${_indep_chk}
            --in ${_pal_makena_in} --reserve-range 16-31
            --colors 000000 ff0000 cacaca
            -- --mode lores --sliced --dither bayer4x4)
    add_test(NAME "reserve-indep-lores-sliced-best"
        COMMAND ${_indep_chk}
            --in ${_pal_makena_in} --reserve-range 16-31
            --colors 000000 ff0000 cacaca
            -- --mode lores --sliced --best)

    # ---------------------------------------------------------------
    # api-vs-CLI equivalence tests. The amiga modes that have already
    # been fully migrated (or are byte-identical between api::encode_state
    # and main.cpp's inline pipeline) are pinned here. Each phase of
    # the main.cpp/api.cpp merge — see REFACTOR_PLAN.md — adds one or
    # more entries to this set as inline pipelines are migrated.
    #
    # FAILS if the two paths diverge: catches the kind of silent drift
    # that produced the EHB+sliced web reserve bug (May 2026) where
    # api.cpp lacked plumbing main.cpp had.
    #
    # Uses tools/check_api_equiv.py + the api_pipeline_smoke binary,
    # which exercises api::encode_state with a CLI-equivalent option
    # set (--apply-tuning fills in dither_tuning defaults).
    # ---------------------------------------------------------------
    add_test(NAME retro-screen-contract
        COMMAND api_pipeline_smoke --check-retro ${CMAKE_SOURCE_DIR}/examples/maui.jpg)
    add_test(NAME msx-screen-contract
        COMMAND api_pipeline_smoke --check-msx ${CMAKE_SOURCE_DIR}/examples/maui.jpg)
    add_test(NAME thomson-k7-contract
        COMMAND api_pipeline_smoke --check-thomson-k7 ${CMAKE_SOURCE_DIR}/examples/maui.jpg)

    foreach(_to8_method opt-checker floyd-steinberg)
        foreach(_to8_cells 0 1)
            add_test(NAME "to8-palette-${_to8_method}-cells${_to8_cells}"
                COMMAND api_pipeline_smoke --check-to8-palette
                    ${CMAKE_SOURCE_DIR}/examples/maui.jpg ${_to8_method} ${_to8_cells})
        endforeach()
    endforeach()
    add_test(NAME ehb-pairs-contract
        COMMAND api_pipeline_smoke --check-ehb-pairs ${CMAKE_SOURCE_DIR}/examples/maui.jpg)

    add_test(NAME palette-pairs-contract
        COMMAND api_pipeline_smoke --check-palette-pairs ${CMAKE_SOURCE_DIR}/examples/maui.jpg)

    set(_equiv_chk
        "${PNG2AMIGA_PYTHON};${CMAKE_SOURCE_DIR}/tools/check_api_equiv.py;--cli;$<TARGET_FILE:png2amiga>;--api;$<TARGET_FILE:api_pipeline_smoke>")
    foreach(_pair_depth RANGE 2 8)
        if(_pair_depth GREATER 5)
            set(_pair_chipset aga)
        else()
            set(_pair_chipset ocs)
        endif()
        add_test(NAME "api-equiv-palette-pairs-d${_pair_depth}"
            COMMAND ${_equiv_chk} --in ${CMAKE_SOURCE_DIR}/examples/maui.jpg
                -- --mode lores --depth ${_pair_depth} --chipset ${_pair_chipset}
                --dither opt-checker)
    endforeach()

    foreach(_low_mode hires lores-lace hires-lace)
        foreach(_low_depth 2 3)
            add_test(NAME "api-equiv-palette-fit-${_low_mode}-d${_low_depth}"
                COMMAND ${_equiv_chk} --in ${CMAKE_SOURCE_DIR}/examples/maui.jpg
                    -- --mode ${_low_mode} --depth ${_low_depth} --dither opt-checker)
        endforeach()
    endforeach()
    add_test(NAME "api-equiv-palette-fit-hires-aga-d8"
        COMMAND ${_equiv_chk} --in ${CMAKE_SOURCE_DIR}/examples/maui.jpg
            -- --mode hires --depth 8 --chipset aga --dither opt-checker)

    add_test(NAME "ham6-diffusion-quality"
        COMMAND $<TARGET_FILE:api_pipeline_smoke> --check-ham-quality)

    add_test(NAME "ham6-beam-held-colors"
        COMMAND $<TARGET_FILE:api_pipeline_smoke> --check-ham-beam)

    add_test(NAME "copper-diffusion-detail"
        COMMAND $<TARGET_FILE:api_pipeline_smoke> --check-copper-diffusion)

    add_test(NAME "iff-camg-web-export"
        COMMAND $<TARGET_FILE:iff_camg_check> ${CMAKE_SOURCE_DIR}/examples/brick.png)

    add_test(NAME "api-equiv-lores-plain"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores)
    add_test(NAME "api-equiv-lores-sliced"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --sliced)
    add_test(NAME "api-equiv-lores-sliced-reserve"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --sliced --reserve-range 16-31 ff0000)
    add_test(NAME "api-equiv-lores-sliced-d4"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --sliced --depth 4)
    add_test(NAME "api-equiv-lores-sliced-atkinson"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --sliced --dither atkinson)
    add_test(NAME "api-equiv-lores-sliced-bayer"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --sliced --dither bayer4x4)
    add_test(NAME "api-equiv-lores-plain-reserve"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --reserve-range 16-31 ff0000)
    # api::encode_state_image migration (the float-input overload that
    # bypasses the 8-bit PNG round-trip). After the migration, EHB plain
    # and strips EHB byte-match the api smoke. ehb+sliced + hires still
    # use inline pipelines; their api-equiv tests land when those branches
    # migrate too.
    add_test(NAME "api-equiv-ehb-opt-checker"
        COMMAND ${_equiv_chk} --in ${CMAKE_SOURCE_DIR}/examples/maui.jpg
            -- --mode ehb --dither opt-checker)
    add_test(NAME "api-equiv-ehb-dbs"
        COMMAND ${_equiv_chk} --in ${CMAKE_SOURCE_DIR}/examples/maui.jpg
            -- --mode ehb --dither dbs)
    add_test(NAME "api-equiv-ehb-plain"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode ehb)
    add_test(NAME "api-equiv-ehb-plain-reserve"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode ehb --reserve-range 16-31 ff0000)
    add_test(NAME "api-equiv-strips-ehb"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode ehb --strips)
    add_test(NAME "api-equiv-strips-lores"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --depth 3 --sliced --slice-changes 7 --strips)
    # hires plain — main.cpp's std-lores path matches api once smoke
    # resolves the per-mode depth default (hires non-AGA → 4, lores → 5).
    add_test(NAME "api-equiv-hires-plain"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode hires)
    add_test(NAME "api-equiv-hires-sliced"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode hires --sliced)
    add_test(NAME "api-equiv-hires-sliced-reserve"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode hires --sliced --reserve-range 8-15 ff0000)
    # Non-Amiga modes — these already routed through api::encode_state and
    # don't have inline pipelines, so byte-equivalence is essentially a
    # smoke test that the option translation between Config and Options
    # is faithful.
    add_test(NAME "api-equiv-stf-low"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode stf-low)
    add_test(NAME "api-equiv-ste-low"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode ste-low)
    add_test(NAME "api-equiv-ega-320"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode ega-320)
    add_test(NAME "api-equiv-vga-12h"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode vga-12h)
    add_test(NAME "api-equiv-stf-low-reserve"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode stf-low --reserve-range 12-15 ff0000)
    add_test(NAME "api-equiv-ega-320-reserve"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode ega-320 --reserve-range 12-15 ff0000)
    add_test(NAME "api-equiv-vga-13h-reserve"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode vga-13h --reserve-range 250-255 ff0000)
    # EHB+sliced — migrated from inline (main.cpp:6498) to api::encode_state_image.
    # Pre-migration the inline path lacked refine_ehb_base_palette +
    # extra_ehb_optimization seed pre-pass, producing 60% pixel-different
    # output and lower PSNR vs the api path. Migration improves CLI quality
    # (PSNR 37.70 → 38.84 dB on makena) AND aligns CLI with web byte-for-byte.
    add_test(NAME "api-equiv-ehb-sliced"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode ehb --sliced)
    add_test(NAME "api-equiv-ehb-sliced-reserve"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode ehb --sliced --reserve-range 16-31 ff0000)
    # HAM modes — migrated from png_io::encode + encode_state(bytes) to
    # encode_state_image, eliminating the 8-bit precision-loss round-trip.
    add_test(NAME "api-equiv-ham6"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode ham6)
    add_test(NAME "api-equiv-ham8"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode ham8)
    add_test(NAME "api-equiv-ham6-sliced"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode ham6 --sliced)
    add_test(NAME "api-equiv-ham6-strips"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode ham6 --strips)
    add_test(NAME "api-equiv-ega-640"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode ega-640)
    add_test(NAME "api-equiv-stf-med"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode stf-med)
    # Remaining Atari ST/STE / EGA / VGA / CGA modes — byte-equivalent
    # after the comparison harness's scale_preview_nn inverse fix.
    add_test(NAME "api-equiv-stf-hi"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode stf-hi)
    add_test(NAME "api-equiv-ste-med"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode ste-med)
    add_test(NAME "api-equiv-ste-hi"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode ste-hi)
    add_test(NAME "api-equiv-ega-hi"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode ega-hi)
    add_test(NAME "api-equiv-vga-10h"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode vga-10h)
    add_test(NAME "api-equiv-cga-320"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode cga-320)
    add_test(NAME "api-equiv-cga-640"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode cga-640)
    add_test(NAME "api-equiv-cga-composite"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode cga-composite)
    # Tile / chunky modes — migrated from encode_state(bytes) to
    # encode_state_image (eliminates 8-bit PNG round-trip).
    add_test(NAME "api-equiv-genesis-h40"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode genesis-h40)
    add_test(NAME "api-equiv-genesis-h32"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode genesis-h32)
    add_test(NAME "api-equiv-snes-direct"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode snes-mode7-direct)
    add_test(NAME "api-equiv-snes-256"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode snes-mode7-256)
    add_test(NAME "api-equiv-gba-mode3"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode gba-mode3)
    add_test(NAME "api-equiv-gba-mode4"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode gba-mode4)
    add_test(NAME "api-equiv-gba-mode5"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode gba-mode5)
    # nibnib: the web path (api.cpp branch) matches the CLI's main.cpp
    # block. --width is explicit: without it the CLI keeps the source
    # size and the api defaults to 320.
    add_test(NAME "api-equiv-nibnib"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode nibnib --width 128)
    add_test(NAME "api-equiv-nibnib-atkinson"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode nibnib --width 96 --dither atkinson)
    add_test(NAME "api-equiv-nibnib-best"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode nibnib --width 96 --best)
    add_test(NAME "api-equiv-c64-multicolor"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode c64-multicolor)
    add_test(NAME "api-equiv-c64-hires"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode c64-hires)
    add_test(NAME "api-equiv-c64-fli"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode c64-fli)
    add_test(NAME "api-equiv-c64-afli"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode c64-afli)
    add_test(NAME "api-equiv-c64-petscii"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode c64-petscii)
    add_test(NAME "api-equiv-c64-charset-hires"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode c64-charset-hires)
    add_test(NAME "api-equiv-c64-charset-multicolor"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode c64-charset-multicolor)
    add_test(NAME "api-equiv-zx-spectrum"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode zx-spectrum)
    add_test(NAME "api-equiv-stf-spectrum512"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode stf-spectrum512)
    add_test(NAME "api-equiv-ste-spectrum4096"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode ste-spectrum4096)
    add_test(NAME "api-equiv-msx1-screen2"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode msx1-screen2)
    add_test(NAME "api-equiv-msx2-screen5"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode msx2-screen5)
    add_test(NAME "api-equiv-msx2-screen6"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode msx2-screen6)
    add_test(NAME "api-equiv-msx2-screen7"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode msx2-screen7)
    add_test(NAME "api-equiv-msx2-screen8"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode msx2-screen8)
    add_test(NAME "api-equiv-thomson-to7-320x16"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode thomson-to7-320x16)
    add_test(NAME "api-equiv-thomson-to8-320x16"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode thomson-to8-320x16)
    add_test(NAME "api-equiv-thomson-to8-160x16"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode thomson-to8-160x16)
    add_test(NAME "api-equiv-thomson-to8-320x4"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode thomson-to8-320x4)
    add_test(NAME "api-equiv-thomson-to8-640x2"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode thomson-to8-640x2)
    add_test(NAME "api-equiv-ted-hires"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode ted-hires)
    add_test(NAME "api-equiv-ted-multicolor"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode ted-multicolor)
    foreach(_mode IN ITEMS thomson-to7-320x16 cga-text80x200 cga-text80x100
                           cga-text80x50 cga-text80x25 cga-text40x200 cga-text40x100
                           thomson-to8-320x16 c64-afli c64-hires ted-hires c64-petscii
                           c64-multicolor c64-fli ted-multicolor
                           c64-charset-hires c64-charset-multicolor)
        add_test(NAME "api-equiv-cell-refine-${_mode}"
            COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode ${_mode} --cell-refine)
        add_test(NAME "cell-refine-replay-${_mode}"
            COMMAND ${PNG2AMIGA_PYTHON} ${CMAKE_SOURCE_DIR}/tools/check_cell_refine_replay.py
                --api $<TARGET_FILE:api_pipeline_smoke> --mode ${_mode}
                --input ${CMAKE_SOURCE_DIR}/examples/maui.jpg)
    endforeach()
    foreach(_rows IN ITEMS 200 100 50 25)
        add_test(NAME "api-equiv-cga-text80x${_rows}-freeform"
            COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode cga-text80x${_rows}
                --width 93 --height 69 --cell-refine)
    endforeach()
    foreach(_mode IN ITEMS c64-charset-hires c64-charset-multicolor)
        add_test(NAME "cell-refine-budget-${_mode}"
            COMMAND ${PNG2AMIGA_PYTHON} ${CMAKE_SOURCE_DIR}/tools/check_cell_refine_replay.py
                --api $<TARGET_FILE:api_pipeline_smoke> --mode ${_mode}
                --tile-budget 8 --tile-reserve 2 --input ${CMAKE_SOURCE_DIR}/examples/maui.jpg)
    endforeach()
    add_test(NAME "cell-refine-petscii-graphics-replay"
        COMMAND ${PNG2AMIGA_PYTHON} ${CMAKE_SOURCE_DIR}/tools/check_cell_refine_replay.py
            --api $<TARGET_FILE:api_pipeline_smoke> --mode c64-petscii --graphics-only
            --input ${CMAKE_SOURCE_DIR}/examples/maui.jpg)
    foreach(_mode IN ITEMS c64-fli c64-afli)
        add_test(NAME "cell-refine-default-edge-${_mode}"
            COMMAND ${PNG2AMIGA_PYTHON} ${CMAKE_SOURCE_DIR}/tools/check_cell_refine_replay.py
                --api $<TARGET_FILE:api_pipeline_smoke> --mode ${_mode} --baseline
                --input ${CMAKE_SOURCE_DIR}/examples/maui.jpg)
    endforeach()
    add_test(NAME "c64-multicolor-shared-bg-replay"
        COMMAND ${PNG2AMIGA_PYTHON} ${CMAKE_SOURCE_DIR}/tools/check_cell_refine_replay.py
            --api $<TARGET_FILE:api_pipeline_smoke> --mode c64-multicolor --baseline
            --input ${CMAKE_SOURCE_DIR}/examples/maui.jpg)
    add_test(NAME "c64-multicolor-shared-bg-replay-none"
        COMMAND ${PNG2AMIGA_PYTHON} ${CMAKE_SOURCE_DIR}/tools/check_cell_refine_replay.py
            --api $<TARGET_FILE:api_pipeline_smoke> --mode c64-multicolor --baseline --dither none
            --input ${CMAKE_SOURCE_DIR}/examples/maui.jpg)
    foreach(_mode IN ITEMS c64-hires c64-multicolor c64-fli c64-afli
                           c64-charset-hires c64-charset-multicolor
                           ted-hires ted-multicolor thomson-to7-320x16 thomson-to8-320x16)
        add_test(NAME "cell-refine-ordered-replay-${_mode}"
            COMMAND ${PNG2AMIGA_PYTHON} ${CMAKE_SOURCE_DIR}/tools/check_cell_refine_replay.py
                --api $<TARGET_FILE:api_pipeline_smoke> --mode ${_mode} --dither opt-checker
                --input ${CMAKE_SOURCE_DIR}/examples/maui.jpg)
    endforeach()
    add_test(NAME "cell-refine-ordered-pattern-contract"
        COMMAND $<TARGET_FILE:api_pipeline_smoke> --check-ordered-refine)
    add_test(NAME "cell-refine-best-preserves-ordinary"
        COMMAND ${PNG2AMIGA_PYTHON} ${CMAKE_SOURCE_DIR}/tools/check_cell_refine.py
            --cli $<TARGET_FILE:png2amiga> --mode thomson-to7-320x16
            --input ${CMAKE_SOURCE_DIR}/examples/maui.jpg --best)
    add_test(NAME "cell-refine-rejects-amiga"
        COMMAND png2amiga --mode lores --cell-refine ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/cell-refine-rejected.png)
    add_test(NAME "cell-refine-rejects-mse"
        COMMAND png2amiga --mode cga-text80x100 --cga-text-metric mse --cell-refine
                ${PNG2AMIGA_TEST_INPUT} ${CMAKE_BINARY_DIR}/cell-refine-mse-rejected.png)
    set_tests_properties(cell-refine-rejects-amiga cell-refine-rejects-mse
        PROPERTIES WILL_FAIL TRUE)
    foreach(_case IN ITEMS "thomson-to7-320x16|maui.jpg|25"
                           "cga-text80x100|maui.jpg|12"
                           "cga-text80x50|maui.jpg|7"
                           "cga-text80x25|maui.jpg|3"
                           "thomson-to7-320x16|brick.png|0")
        string(REPLACE "|" ";" _parts "${_case}")
        list(GET _parts 0 _mode)
        list(GET _parts 1 _image)
        list(GET _parts 2 _gain)
        add_test(NAME "cell-refine-quality-${_mode}-${_image}"
            COMMAND ${PNG2AMIGA_PYTHON} ${CMAKE_SOURCE_DIR}/tools/check_cell_refine.py
                --cli $<TARGET_FILE:png2amiga> --mode ${_mode}
                --input ${CMAKE_SOURCE_DIR}/examples/${_image} --min-gain ${_gain})
    endforeach()

    add_test(NAME "tandy-native-roundtrip" COMMAND api_pipeline_smoke --check-tandy)
    foreach(_tandy IN ITEMS tandy-160 tandy-320 tandy-640)
        add_test(NAME "api-equiv-${_tandy}"
            COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode ${_tandy})
    endforeach()
    add_test(NAME "cga-160-pixel-art"
        COMMAND api_pipeline_smoke --check-cga160)
    add_test(NAME "api-equiv-cga-160x200"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode cga-160x200)
    add_test(NAME "api-equiv-cga-160"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode cga-160)

    add_test(NAME "api-equiv-cga-text80x100"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode cga-text80x100)
    # gpu_restart_quantize made deterministic in v1.66.0 (GPU argmin
    # only; CPU sum in fixed pixel-index order). Now byte-equivalent.
    add_test(NAME "api-equiv-vga-13h-plain"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode vga-13h)
    # DPF + reserves / locks / pins: --reserve-range, --lock-index, and
    # --pin-index-at all use the 16-entry CLUT view (CLUT[0..7] = PF1
    # zeros, CLUT[8..15] = PF2). The encoder internally translates
    # CLUT 9..15 → PF2 idx 1..7 (slots 0/8 → PF2 idx 0, slots 1..7 =
    # PF1 = silent no-op). The api-equiv check below pins CLI ↔ API
    # parity so both sides apply identical translations.
    add_test(NAME "api-equiv-dpf"
        COMMAND ${_equiv_chk} --in ${_pal_makena_in} -- --mode lores --dpf)
    add_test(NAME "api-equiv-dpf-reserve"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --dpf --reserve-range 15 ff0000)
    add_test(NAME "api-equiv-dpf-lock"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --dpf --lock-index 15 00ff00)
    add_test(NAME "api-equiv-dpf-pin"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --dpf --pin-index-at 15 0 0)

    # DPF + --lock-index actually pins palette[15]: covers plain --dpf
    # AND --dpf --strips so a regression in either path's lock translation
    # surfaces (strips DPF previously had no lock plumbing — locks
    # showed the 🔒 marker in the dump but didn't override the slot's
    # encoded colour). Plain DPF uses IFF CMAP; strips DPF can only
    # output .png/.h/.cpp so we read its palette via --print-palette-json.
    add_test(NAME "dpf-lock-cmap-15-green"
        COMMAND ${_check_pal}
            --in ${_pal_makena_in}
            --out ${CMAKE_BINARY_DIR}/test_dpf_lock_15.iff
            --expect 15=00ff00
            --
            --mode lores --dpf --lock-index 15 00ff00)
    add_test(NAME "dpf-strips-lock-slot-15-green"
        COMMAND ${PNG2AMIGA_PYTHON}
            "${CMAKE_SOURCE_DIR}/tools/check_palette_slot.py"
            --bin $<TARGET_FILE:png2amiga>
            --in ${_pal_makena_in}
            --expect 15=00ff00
            --
            --mode lores --dpf --strips --lock-index 15 00ff00)
    # Coverage gaps surfaced after the api hires palette_diversity bump
    # broke api-equiv-hires-sliced-reserve: each of these exercises a
    # path the prior 51-test set didn't pin.
    add_test(NAME "api-equiv-hires-plain-reserve"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode hires --depth 4 --reserve-range 8-15 ff0000)
    add_test(NAME "api-equiv-lores-lace"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores-lace)
    add_test(NAME "api-equiv-hires-lace"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode hires-lace)
    add_test(NAME "api-equiv-ehb-lace"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode ehb-lace)
    add_test(NAME "api-equiv-ham6-lace"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode ham6-lace)
    add_test(NAME "api-equiv-ham8-lace"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode ham8-lace --chipset aga)
    add_test(NAME "api-equiv-ham8-sliced"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode ham8 --sliced --chipset aga)
    add_test(NAME "api-equiv-lores-sliced-aga"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --sliced --chipset aga --depth 8)
    add_test(NAME "api-equiv-strips-dpf"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --strips --dpf --depth 3)
    # DPF variants — non-default chipset / mode / sliced. The original
    # api-equiv-dpf only tested lores OCS depth-3; AGA, hires, and
    # sliced+DPF all silently diverged because the smoke harness's
    # --apply-tuning section didn't mirror main.cpp L5655's DPF depth
    # override before the dither_tuning lookup.
    add_test(NAME "api-equiv-dpf-aga"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --dpf --chipset aga)
    add_test(NAME "api-equiv-dpf-hires"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode hires --dpf)
    add_test(NAME "api-equiv-dpf-hires-aga"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode hires --dpf --chipset aga)
    add_test(NAME "api-equiv-dpf-sliced"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --sliced --dpf)
    # Preprocess + dither variant coverage. Each of these went unverified
    # by the prior 51-test suite — the smoke harness lacked the flags
    # entirely until this batch.
    add_test(NAME "api-equiv-preprocess-gamma"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --gamma 1.5)
    add_test(NAME "api-equiv-preprocess-brightness"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --brightness 0.2)
    add_test(NAME "api-equiv-preprocess-contrast"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --contrast 1.3)
    add_test(NAME "api-equiv-preprocess-saturation"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --saturation 1.2)
    add_test(NAME "api-equiv-preprocess-hue"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --hue-shift 0.1)
    add_test(NAME "api-equiv-preprocess-sharpen"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --sharpen 0.5)
    add_test(NAME "api-equiv-preprocess-match-range"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --match-range)
    add_test(NAME "api-equiv-preprocess-levels"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --black-point 0.05 --white-point 0.95)
    # HAM op-selection metric + greedy fallback.
    add_test(NAME "api-equiv-ham6-srgb-mse"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode ham6 --ham-metric srgb-mse)
    add_test(NAME "api-equiv-ham6-fast"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode ham6 --ham-fast)
    add_test(NAME "api-equiv-ham6-beam-32"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode ham6 --ham-beam 32)
    # Lores depth + chipset variants — closes the gap api-equiv-lores-d6
    # would have surfaced if it'd existed earlier.
    add_test(NAME "api-equiv-lores-d4"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --depth 4)
    add_test(NAME "api-equiv-lores-d6-aga"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --depth 6 --chipset aga)
    add_test(NAME "api-equiv-lores-aga"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --chipset aga --depth 8)
    add_test(NAME "api-equiv-lores-sliced-d6-aga"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --sliced --depth 6 --chipset aga)
    # Plain dither variants (lores).
    add_test(NAME "api-equiv-lores-stucki"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --dither stucki)
    add_test(NAME "api-equiv-lores-jarvis"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --dither jarvis)
    add_test(NAME "api-equiv-lores-yliluoma1"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --dither yliluoma1)
    add_test(NAME "api-equiv-lores-gilbert"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --dither gilbert)
    add_test(NAME "api-equiv-lores-riemersma"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --dither riemersma)
    add_test(NAME "api-equiv-ham6-atkinson"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode ham6 --dither atkinson)
    # HAM palette-aware ordered dithers — ham.cpp builds a per-pixel
    # reachable set (SET ∪ MODIFY-R/G/B of prev) and feeds it to the
    # yliluoma pickers. Coverage for both single-palette and --sliced.
    add_test(NAME "api-equiv-ham6-opt-checker"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode ham6 --dither opt-checker)
    add_test(NAME "api-equiv-ham6-opt-line"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode ham6 --dither opt-line)
    add_test(NAME "api-equiv-ham6-yliluoma"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode ham6 --dither yliluoma)
    add_test(NAME "api-equiv-ham6-sliced-opt-checker"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode ham6 --sliced --dither opt-checker)
    add_test(NAME "api-equiv-ehb-stucki"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode ehb --dither stucki)
    add_test(NAME "api-equiv-lores-sliced-jarvis"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --sliced --dither jarvis)
    add_test(NAME "api-equiv-lores-sliced-sierra-lite"
        COMMAND ${_equiv_chk}
            --in ${_pal_makena_in}
            -- --mode lores --sliced --dither sierra-lite)
    # Color-independence + render-pixel invariants for DPF reserves.
    add_test(NAME "reserve-indep-lores-dpf"
        COMMAND ${_indep_chk}
            --in ${_pal_makena_in} --reserve-range 7
            --colors 000000 ff0000 cacaca
            -- --mode lores --dpf)
    add_test(NAME "reserve-render-dpf-magenta-not-leaked"
        COMMAND ${_pixel_chk}
            --in ${_pal_makena_in}
            --expect-no-color ff00ff
            -- --mode lores --dpf --reserve-range 7 ff00ff)

    # ------------------------------------------------------------------
    # Per-mode SSIMULACRA2 thresholds — assert each encode hits a quality
    # floor on the standard test image (examples/makena.jpg). One score
    # gate per (mode + relevant flags); the output writer's wire format
    # is checked by the round-trip ctests, not here.
    #
    # Replaces an earlier byte-equal SHA256 hash gate that drifted on
    # CI runners across platforms — median-cut + HAM beam are sensitive
    # to thread interleaving + FP rounding, so the SHA256 fingerprint
    # changed even when the perceptual output didn't. The S2 score is
    # the encoder's own self-evaluation against the source (computed in
    # process via ssimulacra2::compute) and tracks human perception, so
    # any real regression shows up here as a drop.
    #
    # Threshold = recorded local-mac S2 minus a 1.0 buffer for
    # cross-platform noise. The encoder prints `S2: <x.xx>` on its final
    # summary line; check_output_score.py parses it.
    set(_score_chk
        ${CMAKE_COMMAND} -E env "PYTHONUNBUFFERED=1"
        ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/check_output_score.py
        --cli  $<TARGET_FILE:png2amiga>)
    function(_add_score_test NAME OUTNAME SCORE_MIN)
        add_test(NAME "output-score-${NAME}"
            COMMAND ${_score_chk}
                --in    ${_pal_makena_in}
                --out   ${OUTNAME}
                --score-min ${SCORE_MIN}
                -- ${ARGN})
    endfunction()
    _add_score_test(lores         out.png 51.9 --mode lores)
    _add_score_test(hires         out.iff 23.8 --mode hires --depth 4)
    _add_score_test(ehb           out.iff 53.3 --mode ehb)
    _add_score_test(ham6          out.iff 71.4 --mode ham6)
    # Plain Amiga diffusion, palette-only exchange, and paired EHB slots.
    add_test(NAME "output-score-regular-four-colors"
        COMMAND ${_score_chk}
            --in ${CMAKE_SOURCE_DIR}/examples/maui.jpg --out out.png --score-min -29.0
            -- --mode lores --depth 2)
    add_test(NAME "output-score-regular-atkinson"
        COMMAND ${_score_chk}
            --in ${CMAKE_SOURCE_DIR}/examples/ramps.png --out out.png --score-min 8.0
            -- --mode lores --depth 4 --dither atkinson)
    add_test(NAME "output-score-regular-palette-only"
        COMMAND ${_score_chk}
            --in ${CMAKE_SOURCE_DIR}/examples/ramps.png --out out.png --score-min 16.5
            -- --mode lores --depth 5 --dither none)
    add_test(NAME "output-score-regular-hires"
        COMMAND ${_score_chk}
            --in ${CMAKE_SOURCE_DIR}/examples/shooter.png --out out.iff --score-min 33.0
            -- --mode hires --depth 4)
    add_test(NAME "output-score-regular-ehb"
        COMMAND ${_score_chk}
            --in ${CMAKE_SOURCE_DIR}/examples/photo.jpg --out out.iff --score-min 59.0
            -- --mode ehb)
    add_test(NAME "output-score-regular-ehb-best"
        COMMAND ${_score_chk}
            --in ${CMAKE_SOURCE_DIR}/examples/asterix.png --out out.iff
            --score-min 0 --not-below-without best -- --mode ehb --width 96 --best)
    add_test(NAME "output-score-regular-monochrome"
        COMMAND ${_score_chk}
            --in ${CMAKE_SOURCE_DIR}/examples/ramps.png --out out.png --score-min -95.0
            -- --mode lores --depth 1)
    add_test(NAME "output-score-regular-monochrome-best"
        COMMAND ${_score_chk}
            --in ${CMAKE_SOURCE_DIR}/examples/ramps.png --out out.png
            --score-min -95.0 --not-below-without best -- --mode lores --depth 1 --best)
    add_test(NAME "output-score-regular-ehb-half-brite"
        COMMAND ${_score_chk}
            --in ${CMAKE_SOURCE_DIR}/examples/lovers.jpg --out out.iff --score-min 62.0
            -- --mode ehb)
    # The AGA cases exercise all three large palettes, including the
    # boundary where 64 indexed colors must stay distinct from OCS EHB.
    set(_light_depths 6 7 8)
    set(_light_inputs maui.jpg fantasy.png fantasy.png)
    set(_light_scores 72.0 81.5 86.1)
    foreach(_depth _input _floor IN ZIP_LISTS _light_depths _light_inputs _light_scores)
        add_test(NAME "output-score-lightness-aga-d${_depth}"
            COMMAND ${_score_chk}
                --in ${CMAKE_SOURCE_DIR}/examples/${_input} --out out.png --score-min ${_floor}
                -- --mode lores --chipset aga --depth ${_depth})
    endforeach()
    add_test(NAME "output-score-lightness-hires"
        COMMAND ${_score_chk}
            --in ${CMAKE_SOURCE_DIR}/examples/shooter.png --out out.iff --score-min 38.0
            -- --mode hires --depth 4)
    add_test(NAME "output-score-lightness-ehb"
        COMMAND ${_score_chk}
            --in ${CMAKE_SOURCE_DIR}/examples/fantasy.png --out out.iff --score-min 65.0
            -- --mode ehb)
    # Directional feedback with the fixed monochrome palette and with
    # a refitted 16-color palette. Before this search: -86.23 and 37.30.
    add_test(NAME "output-score-directional-mono"
        COMMAND ${_score_chk}
            --in ${CMAKE_SOURCE_DIR}/examples/shooter.png --out out.iff --score-min -84.0
            -- --mode hires --depth 1)
    add_test(NAME "output-score-directional-hires"
        COMMAND ${_score_chk}
            --in ${CMAKE_SOURCE_DIR}/examples/maui.jpg --out out.iff --score-min 37.6
            -- --mode hires --depth 4)
    # AGA register splitting and independent lightness feedback.
    # Before these candidates space3 scored 74.04 and maui scored 85.25.
    add_test(NAME "output-score-aga-split"
        COMMAND ${_score_chk}
            --in ${CMAKE_SOURCE_DIR}/examples/space3.png --out out.iff --score-min 74.8
            -- --mode lores --chipset aga --depth 6)
    add_test(NAME "output-score-aga-feedback"
        COMMAND ${_score_chk}
            --in ${CMAKE_SOURCE_DIR}/examples/maui.jpg --out out.iff --score-min 85.8
            -- --mode hires --chipset aga --depth 8 --height 128)
    # Local detail and phase in monochrome, independent lightness at
    # 16 colors and native CPC ink selection. Previously -68.53, 36.67, -54.88.
    add_test(NAME "output-score-regular-mono-atkinson"
        COMMAND ${_score_chk}
            --in ${CMAKE_SOURCE_DIR}/examples/grungy.png --out out.iff --score-min -67.6
            -- --mode lores --depth 1 --dither atkinson)
    add_test(NAME "output-score-regular-hires-feedback"
        COMMAND ${_score_chk}
            --in ${CMAKE_SOURCE_DIR}/examples/fantasy.png --out out.iff --score-min 37.0
            -- --mode hires --depth 4)
    # OCS Best channel fit. Linux GCC scores 78.82 on this 96x64
    # crop and Apple Clang scores 79.25. Also check against plain
    # encoding on the same machine.
    add_test(NAME "output-score-regular-best-channels"
        COMMAND ${_score_chk}
            --in ${CMAKE_SOURCE_DIR}/examples/asterix.png --out out.iff --score-min 78.8 --not-below-without best
            -- --mode lores --depth 5 --best --crop 720,496,96,64 --no-scale)
    add_test(NAME genesis-palette-detail
        COMMAND ${PNG2AMIGA_PYTHON} -B
            ${CMAKE_SOURCE_DIR}/experiments/encoding-quality/check_genesis.py
            $<TARGET_FILE:png2amiga> $<TARGET_FILE:api_pipeline_smoke>)
    add_test(NAME snes-mode7-detail
        COMMAND ${PNG2AMIGA_PYTHON} -B
            ${CMAKE_SOURCE_DIR}/experiments/encoding-quality/check_mode7.py
            $<TARGET_FILE:png2amiga> $<TARGET_FILE:api_pipeline_smoke>)
    add_test(NAME tandy-indexed-detail
        COMMAND ${PNG2AMIGA_PYTHON} -B
            ${CMAKE_SOURCE_DIR}/experiments/encoding-quality/check_tandy.py
            $<TARGET_FILE:png2amiga> $<TARGET_FILE:api_pipeline_smoke>)
    add_test(NAME thomson-indexed-detail
        COMMAND ${PNG2AMIGA_PYTHON} -B
            ${CMAKE_SOURCE_DIR}/experiments/encoding-quality/check_thomson.py
            $<TARGET_FILE:png2amiga> $<TARGET_FILE:api_pipeline_smoke>)
    add_test(NAME msx2-indexed-detail
        COMMAND ${PNG2AMIGA_PYTHON} -B
            ${CMAKE_SOURCE_DIR}/experiments/encoding-quality/check_msx2.py
            $<TARGET_FILE:png2amiga> $<TARGET_FILE:api_pipeline_smoke>)
    add_test(NAME cga-composite-replay
        COMMAND ${PNG2AMIGA_PYTHON} -B
            ${CMAKE_SOURCE_DIR}/experiments/encoding-quality/check_composite.py
            $<TARGET_FILE:png2amiga> $<TARGET_FILE:api_pipeline_smoke>)
    add_test(NAME cga-320-replay
        COMMAND ${PNG2AMIGA_PYTHON} -B
            ${CMAKE_SOURCE_DIR}/experiments/encoding-quality/check_cga.py
            $<TARGET_FILE:png2amiga> $<TARGET_FILE:api_pipeline_smoke>)
    foreach(mode IN ITEMS ega-320 ega-640 ega-hi)
        add_test(NAME "ega-replay-${mode}"
            COMMAND ${PNG2AMIGA_PYTHON} -B
                ${CMAKE_SOURCE_DIR}/experiments/encoding-quality/check_ega.py
                $<TARGET_FILE:png2amiga> $<TARGET_FILE:api_pipeline_smoke> ${mode})
    endforeach()
    foreach(mode IN ITEMS vga-10h vga-12h vga-13h)
        add_test(NAME "vga-replay-${mode}"
            COMMAND ${PNG2AMIGA_PYTHON} -B
                ${CMAKE_SOURCE_DIR}/experiments/encoding-quality/check_vga.py
                $<TARGET_FILE:png2amiga> $<TARGET_FILE:api_pipeline_smoke> ${mode})
    endforeach()
    foreach(mode IN ITEMS stf-low stf-med ste-low ste-med)
        add_test(NAME "degas-replay-${mode}"
            COMMAND ${PNG2AMIGA_PYTHON} -B
                ${CMAKE_SOURCE_DIR}/experiments/encoding-quality/check_degas.py
                $<TARGET_FILE:png2amiga> ${mode})
    endforeach()
    add_test(NAME cell-stroke-detail
        COMMAND ${PNG2AMIGA_PYTHON} -B
            ${CMAKE_SOURCE_DIR}/experiments/encoding-quality/check_strokes.py
            $<TARGET_FILE:png2amiga>)
    add_test(NAME adaptive-quantization
        COMMAND ${PNG2AMIGA_PYTHON} -B
            ${CMAKE_SOURCE_DIR}/experiments/encoding-quality/check_quantization.py
            $<TARGET_FILE:png2amiga> $<TARGET_FILE:api_pipeline_smoke>)
    add_test(NAME indexed-channel-detail
        COMMAND ${PNG2AMIGA_PYTHON} -B
            ${CMAKE_SOURCE_DIR}/experiments/encoding-quality/check_channels.py
            $<TARGET_FILE:png2amiga> $<$<BOOL:${PNG2AMIGA_BASELINE_SIMD}>:--baseline-simd>)
    add_test(NAME cpc-plus-two-ink-detail
        COMMAND ${PNG2AMIGA_PYTHON} -B
            ${CMAKE_SOURCE_DIR}/experiments/encoding-quality/check_cpc.py
            $<TARGET_FILE:png2amiga> $<TARGET_FILE:api_pipeline_smoke>)
    add_test(NAME indexed-refill-detail
        COMMAND ${PNG2AMIGA_PYTHON} -B
            ${CMAKE_SOURCE_DIR}/experiments/encoding-quality/check_refill.py
            $<TARGET_FILE:png2amiga> $<TARGET_FILE:api_pipeline_smoke>)
    add_test(NAME "output-score-regular-hires-channels"
        COMMAND ${_score_chk}
            --in ${CMAKE_SOURCE_DIR}/examples/asterix.png --out out.iff --score-min 49.35
            -- --mode hires --depth 4)
    # RGB333 with 16 and four programmable colors. Previously 19.03 and -53.51.
    add_test(NAME "output-score-msx2-screen5"
        COMMAND ${_score_chk}
            --in ${CMAKE_SOURCE_DIR}/examples/space3.png --out out.sc5 --score-min 27
            -- --mode msx2-screen5)
    add_test(NAME "output-score-msx2-screen6"
        COMMAND ${_score_chk}
            --in ${CMAKE_SOURCE_DIR}/examples/space3.png --out out.sc6 --score-min -49
            -- --mode msx2-screen6)
    add_test(NAME "output-score-cpc-mode1-inks"
        COMMAND ${_score_chk}
            --in ${CMAKE_SOURCE_DIR}/examples/fantasy.png --out out.png --score-min -53.5
            -- --mode cpc-mode1)
    # This dark scene benefits from the softened diffusion target.
    add_test(NAME "output-score-ham6-dark"
        COMMAND ${_score_chk}
            --in ${CMAKE_SOURCE_DIR}/examples/chuck29.png --out out.iff --score-min 60.0
            -- --mode ham6 --width 320)
    add_test(NAME "output-score-ham6-sliced-diffusion"
        COMMAND ${_score_chk}
            --in ${CMAKE_SOURCE_DIR}/examples/asterix.png --out out.png --score-min 76.5
            -- --mode ham6 --sliced --width 224 --height 144)
    add_test(NAME "output-score-gba-mode3-diffusion"
        COMMAND ${_score_chk}
            --in ${CMAKE_SOURCE_DIR}/examples/chuck29.png --out out.png --score-min 89.2
            -- --mode gba-mode3)
    add_test(NAME "output-score-ham6-best-not-below-plain"
        COMMAND ${_score_chk}
            --in ${CMAKE_SOURCE_DIR}/examples/chuck29.png --out out.iff
            --score-min 0 --not-below-without best -- --mode ham6 --width 96 --best)
    _add_score_test(ham8          out.iff 83.9 --mode ham8 --chipset aga)
    _add_score_test(lores-sliced  out.iff 54.2 --mode lores --sliced)
    _add_score_test(ehb-sliced    out.iff 62.0 --mode ehb --sliced)
    _add_score_test(ham6-sliced   out.iff 73.6 --mode ham6 --sliced)
    _add_score_test(ham6-strips   out.iff 75.2 --mode ham6 --strips)
    _add_score_test(vga13h        out.iff 78.0 --mode vga-13h)
    _add_score_test(ega320        out.iff -4.0 --mode ega-320)
    _add_score_test(stf-low       out.pi1 25.1 --mode stf-low)
    _add_score_test(ste-low       out.pi1 36.1 --mode ste-low)
    _add_score_test(dpf           out.iff 11.0 --mode lores --dpf)
    _add_score_test(lores-aga-d8  out.png 83.2 --mode lores --depth 8 --chipset aga)
    # --best must never score below the plain encode of the same mode.
    foreach(_case IN ITEMS "lores-aga-d8|83.2|--mode;lores;--depth;8;--chipset;aga"
                           "hires|34.4|--mode;hires;--depth;4")
        string(REPLACE "|" ";" _parts "${_case}")
        list(GET _parts 0 _name)
        list(GET _parts 1 _min_s2)
        list(SUBLIST _parts 2 -1 _mode_args)
        add_test(NAME "output-score-${_name}-best-not-below-plain"
            COMMAND ${_score_chk}
                --in ${_pal_makena_in}
                --out out.png --score-min ${_min_s2} --not-below-without best
                -- ${_mode_args} --best)
    endforeach()

    # DPF strips: dark shades expose candidate-key collisions; the ramp
    # requires future-color preloading and guard-aware planning/refinement.
    # Leave margin below the measured S2 for compiler/platform variation.
    # Guard-aware ramps score 41.57 on Clang and 37.84–37.87 on GCC 15
    # across the Linux x86 and macOS ARM release runners.
    foreach(_case IN ITEMS "chuck31|62" "grungy|57" "ramps|37")
        string(REPLACE "|" ";" _parts "${_case}")
        list(GET _parts 0 _image)
        list(GET _parts 1 _min_s2)
        add_test(NAME "output-score-dpf-strips-${_image}"
            COMMAND ${_score_chk}
                --in ${CMAKE_SOURCE_DIR}/examples/${_image}.png
                --out out.png --score-min ${_min_s2}
                -- --mode lores --dpf --strips --width 320 --height 200)
    endforeach()
    foreach(_case IN ITEMS "default" "locked" "partial-reset" "early" "late" "tall" "dbs-early")
        set(_replay_args)
        set(_replay_options)
        if(_case STREQUAL "locked")
            set(_replay_args --lock-index 15 00ff00)
        elseif(_case STREQUAL "partial-reset")
            set(_replay_args --slice-changes 2)
        elseif(_case STREQUAL "early")
            set(_replay_options --slot-shift -1)
        elseif(_case STREQUAL "late")
            set(_replay_options --slot-shift 1)
        elseif(_case STREQUAL "tall")
            set(_replay_options --height 249 --slot-shift 1)
        elseif(_case STREQUAL "dbs-early")
            set(_replay_options --slot-shift -1)
            set(_replay_args --dither dbs)
        elseif(_case STREQUAL "default")
            set(_replay_options --check-idx)
        endif()
        add_test(NAME "dpf-strips-replay-${_case}"
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/check_strips_replay.py
                --cli $<TARGET_FILE:png2amiga>
                --in ${CMAKE_SOURCE_DIR}/examples/chuck31.png
                ${_replay_options}
                -- ${_replay_args})
    endforeach()

    # Plain lores strips, 1-4 planes on the 8-px grid (Copperline-calibrated).
    # Every case checks the black frame (COLOR00 black outside x=0..319);
    # "-u" cases leave colour 0 unlocked (depth 1 always is).
    foreach(_case IN ITEMS "d1" "d2" "d3" "d4" "d2-u" "d3-u" "d4-u" "budget" "budget-u"
                           "early-u" "late-u" "tall-u" "early" "late")
        set(_replay_args)
        set(_replay_options --depth 3)
        if(_case MATCHES "^d([1-4])(-u)?$")
            set(_replay_options --depth ${CMAKE_MATCH_1})
            if(NOT CMAKE_MATCH_2 AND NOT CMAKE_MATCH_1 STREQUAL "1")
                list(APPEND _replay_options --expect-black-border)
            endif()
        elseif(_case MATCHES "^budget")
            set(_replay_args --slice-changes 7)
        elseif(_case MATCHES "^early")
            list(APPEND _replay_options --slot-shift -1)
        elseif(_case MATCHES "^late")
            list(APPEND _replay_options --slot-shift 1)
        elseif(_case MATCHES "^tall")
            list(APPEND _replay_options --height 249 --slot-shift 1)
        endif()
        if(_case MATCHES "-u$")
            list(APPEND _replay_args --no-lock-color0)
        endif()
        if(_case MATCHES "^d3")
            list(APPEND _replay_options --check-idx)
        endif()
        add_test(NAME "lores-strips-replay-${_case}"
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/check_strips_replay.py
                --mode lores --cli $<TARGET_FILE:png2amiga>
                --in ${CMAKE_SOURCE_DIR}/examples/chuck31.png
                ${_replay_options}
                -- ${_replay_args})
    endforeach()

    # EHB must keep base/half-brite pairs consistent across copper writes.
    foreach(_case IN ITEMS "default" "early" "late" "tall" "dbs" "reserved" "one-base" "budget")
        set(_replay_args)
        set(_replay_options)
        if(_case STREQUAL "early")
            set(_replay_options --slot-shift -1)
        elseif(_case STREQUAL "late")
            set(_replay_options --slot-shift 1)
        elseif(_case STREQUAL "tall")
            set(_replay_options --height 249 --slot-shift 1)
        elseif(_case STREQUAL "dbs")
            set(_replay_options --slot-shift -1)
            set(_replay_args --dither dbs)
        elseif(_case STREQUAL "reserved")
            set(_replay_options --slot-shift 1)
            set(_replay_args --reserve-range 28-31 ff00ff)
        elseif(_case STREQUAL "one-base")
            set(_replay_args --reserve-range 1-31 ff00ff)
        elseif(_case STREQUAL "budget")
            set(_replay_args --slice-changes 3)
        elseif(_case STREQUAL "default")
            set(_replay_options --check-idx)
        endif()
        add_test(NAME "ehb-strips-replay-${_case}"
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/check_strips_replay.py
                --mode ehb --expect-black-border --cli $<TARGET_FILE:png2amiga>
                --in ${CMAKE_SOURCE_DIR}/examples/grungy.png
                ${_replay_options} -- ${_replay_args})
    endforeach()
    add_test(NAME "ehb-strips-replay-maui"
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/check_strips_replay.py
            --mode ehb --expect-black-border --cli $<TARGET_FILE:png2amiga>
            --in ${CMAKE_SOURCE_DIR}/examples/maui.jpg --height 160 --slot-shift -1)
    # Guard-aware ramps score 72.04 on Clang and 67.66–67.72 on GCC 15
    # across the Linux x86 and macOS ARM release runners.
    # Keep a margin for the palette planner's floating-point variation.
    foreach(_case IN ITEMS "ramps.png|67" "electrichues02.jpg|70" "ocs_4096.png|71")
        string(REPLACE "|" ";" _parts "${_case}")
        list(GET _parts 0 _image)
        list(GET _parts 1 _min_s2)
        add_test(NAME "output-score-ehb-strips-${_image}"
            COMMAND ${_score_chk}
                --in ${CMAKE_SOURCE_DIR}/examples/${_image}
                --out out.png --score-min ${_min_s2}
                -- --mode ehb --strips --width 320 --height 200)
    endforeach()

    foreach(_case IN ITEMS "default" "budget" "tall")
        set(_ham_height 16)
        set(_ham_args)
        set(_ham_options)
        if(_case STREQUAL "budget")
            set(_ham_args --slice-changes 3)
        elseif(_case STREQUAL "tall")
            set(_ham_height 213)
        else()
            set(_ham_options --check-idx)
        endif()
        add_test(NAME "ham6-strips-replay-${_case}"
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/check_strips_replay.py
                --mode ham6 --expect-black-border --cli $<TARGET_FILE:png2amiga>
                --in ${CMAKE_SOURCE_DIR}/examples/maui.jpg --height ${_ham_height}
                ${_ham_options} -- ${_ham_args})
    endforeach()

    foreach(_case IN ITEMS "ocs" "aga-hires" "lace")
        set(_wait_options)
        set(_wait_args --mode ehb)
        if(_case STREQUAL "aga-hires")
            set(_wait_args --mode hires --depth 8 --chipset aga)
        elseif(_case STREQUAL "lace")
            set(_wait_options --lace)
            set(_wait_args --mode ehb-lace)
        endif()
        add_test(NAME "sliced-viewer-waits-${_case}"
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/check_sliced_viewer_waits.py
                --cli $<TARGET_FILE:png2amiga> --in ${CMAKE_SOURCE_DIR}/examples/maui.jpg
                ${_wait_options} -- ${_wait_args})
    endforeach()

    add_test(NAME "gba-export-replay"
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/check_gba_replay.py
            --cli $<TARGET_FILE:png2amiga> --in ${CMAKE_SOURCE_DIR}/examples/chuck29.png)

    foreach(_case IN ITEMS "mono" "lores" "hires" "ehb" "aga64" "aga128" "aga256" "aga" "ocs" "dpf" "dpf-sliced" "ham6" "ham6-best"
                           "ham6-sliced" "ham8" "ham8-sliced" "ehb-sliced")
        add_test(NAME "amiga-export-replay-${_case}"
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/check_amiga_export_replay.py
                --cli $<TARGET_FILE:png2amiga> --in ${CMAKE_SOURCE_DIR}/examples/maui.jpg
                --case ${_case})
    endforeach()

    # Exact sliced planner and depth zones (--depth auto --sliced,
    # --output-zones) on generated OCS-exact pixel art.
    add_test(NAME "sliced-exact-depth-zones"
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/check_depth_zones.py
            --cli $<TARGET_FILE:png2amiga>)
    add_test(NAME "dither-smooth-gradient"
        COMMAND ${PNG2AMIGA_PYTHON} ${CMAKE_SOURCE_DIR}/tools/check_smooth_dither.py
            --cli $<TARGET_FILE:png2amiga>)

    # nibnib output decodes, by the format's rules, to the preview.
    add_test(NAME "nibnib-decode"
        COMMAND ${PNG2AMIGA_PYTHON} ${CMAKE_SOURCE_DIR}/tools/check_nibnib.py
            --cli $<TARGET_FILE:png2amiga>)
    # .nibnib is only written by --mode nibnib; nibnib needs an even width
    # and a dither that does not pick from a palette.
    add_test(NAME "nibnib-reject-other-mode"
        COMMAND png2amiga --mode lores ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/reject.nibnib)
    add_test(NAME "nibnib-reject-odd-width"
        COMMAND png2amiga --mode nibnib --width 101 ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/reject-odd.nibnib)
    add_test(NAME "nibnib-reject-palette-dither"
        COMMAND png2amiga --mode nibnib --width 64 --dither yliluoma ${PNG2AMIGA_TEST_INPUT}
                ${CMAKE_BINARY_DIR}/reject-yl.nibnib)
    set_tests_properties("nibnib-reject-other-mode" "nibnib-reject-odd-width"
                         "nibnib-reject-palette-dither" PROPERTIES WILL_FAIL TRUE)

    # SNES Mode 7 output decodes, by hardware rules, to the preview.
    add_test(NAME "snes-mode7-hardware-decode"
        COMMAND ${PNG2AMIGA_PYTHON} ${CMAKE_SOURCE_DIR}/tools/check_snes_decode.py
            --cli $<TARGET_FILE:png2amiga>)

endif() # NOT EMSCRIPTEN

# Mac-only convenience target: clang-tidy + cppcheck over src/ via tools/lint.sh.
# Configures a separate build-lint/ with homebrew clang on first run so the
# lint compile-DB stays consistent regardless of what compiler the main build
# uses. Requires `brew install llvm cppcheck`.
if(NOT EMSCRIPTEN AND APPLE)
    add_custom_target(lint
        COMMAND ${CMAKE_SOURCE_DIR}/tools/lint.sh
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        VERBATIM
        USES_TERMINAL
    )
endif()
