# The Nintendo Switch (Horizon homebrew) layer of the WiiCompiled runtime build.
#
# wiicompiled/runtime/CMakeLists.txt includes this right after it recognises the devkitPro Switch
# toolchain (CMAKE_SYSTEM_NAME NintendoSwitch), and calls the spm_switch_* functions below at the few
# points where the Switch differs. Everything Switch-specific lives under switch/; the upstream tree
# only carries those hook calls and a handful of `__SWITCH__` branches (switch/README.md lists them).
#
# Compilers: devkitA64's GCC stays CMake's compiler, so it drives every link with libnx's specs. Dawn
# (with abseil) and the SDL 3 shim are configured first and compile with GCC, exactly as SwitchWaker
# proved them. Every target created after this file (Crypto++, pugixml, Aurora and its extern
# libraries, the runtime, the translated game) compiles with clang through cmake/clang-launcher.sh,
# because WiiCompiled only supports Clang. Both use devkitA64's newlib and libstdc++ headers, so the
# objects link together.
#
# SPM_SWITCH_AUDIT=ON with MKW_BUILD_PRODUCTS=OFF skips Dawn, the SDL shim and Aurora and compiles
# just the runtime's own sources for the Switch (mkw_switch_audit), which needs no network and no
# translated game: the quick check that the runtime still builds for Horizon after an upstream merge.

cmake_path(GET CMAKE_CURRENT_LIST_DIR PARENT_PATH SPM_SWITCH_DIR)
# Included from wiicompiled/runtime/CMakeLists.txt, so this is the runtime's directory.
set(MKW_RUNTIME_DIR_FOR_SWITCH "${CMAKE_CURRENT_SOURCE_DIR}")

option(SPM_SWITCH_AUDIT "Switch: compile only the runtime's sources (no Dawn, SDL shim or Aurora)" OFF)
set(SPM_SWITCH_NRO_NAME "spm-nx" CACHE STRING "Switch: file name of the NRO and its ELF")
set(SPM_SWITCH_SDL3_HEADERS "" CACHE PATH
    "Switch: an SDL 3.4.4 source tree for its headers (empty: download the pinned release)")
set(SPM_SWITCH_IMGUI_DIR "" CACHE PATH
    "Switch audit only: an ImGui v1.91.9b-docking tree for its headers (empty: download it)")

set(DEVKITPRO_ROOT "$ENV{DEVKITPRO}" CACHE PATH "devkitPro installation root")
if(NOT DEVKITPRO_ROOT)
    set(DEVKITPRO_ROOT "/opt/devkitpro")
endif()
set(SWITCH_PORTLIBS "${DEVKITPRO_ROOT}/portlibs/switch")

include(FetchContent)
# HostContext's context switch is assembly (spm_switch_runtime_sources); enable_language only works
# at directory scope, so here rather than in the function.
enable_language(ASM)

# ---- SDL 3 headers (Aurora's pin) ---------------------------------------------------------------
if(SPM_SWITCH_SDL3_HEADERS)
    set(SPM_SWITCH_SDL3_INCLUDE "${SPM_SWITCH_SDL3_HEADERS}/include")
else()
    FetchContent_Declare(spm_sdl3_headers
        URL https://github.com/libsdl-org/SDL/archive/refs/tags/release-3.4.4.tar.gz
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        SOURCE_SUBDIR do-not-build)
    FetchContent_MakeAvailable(spm_sdl3_headers)
    set(SPM_SWITCH_SDL3_INCLUDE "${spm_sdl3_headers_SOURCE_DIR}/include")
endif()

if(NOT SPM_SWITCH_AUDIT)
    # ---- Dawn: Null backend + Tint's GLSL writer, patched for Horizon (switch/dawn) --------------
    include("${SPM_SWITCH_DIR}/dawn/dawn.cmake")

    # ---- deko3d renderer (switch/deko): takes Aurora's wgpu calls over at link time ------------
    # Vendored deko3d 0.5.0 and uam 1.1.0 build from their own CMakeLists, then the interposer as
    # spm_deko. Still GCC scope like Dawn above: the clang launcher is only set further down.
    # uam's CMakeLists keys its Switch path (no Threads package, no host tool) off NX_ROOT.
    if(NOT DEFINED NX_ROOT)
        set(NX_ROOT "${DEVKITPRO_ROOT}")
    endif()
    add_subdirectory("${SPM_SWITCH_DIR}/deko3d" "${CMAKE_BINARY_DIR}/spm_deko3d")
    add_subdirectory("${SPM_SWITCH_DIR}/uam" "${CMAKE_BINARY_DIR}/spm_uam")
    file(GLOB _spm_deko_sources CONFIGURE_DEPENDS "${SPM_SWITCH_DIR}/deko/*.cpp")
    add_library(spm_deko STATIC ${_spm_deko_sources})
    target_compile_features(spm_deko PUBLIC cxx_std_20)
    # Dawn's own tree for the "src/tint/..." includes in the shader translation; the generated
    # webgpu headers land in Dawn's binary dir (the tint targets also carry these transitively).
    target_include_directories(spm_deko PRIVATE
        "${dawn_SOURCE_DIR}" "${dawn_BINARY_DIR}/gen/include" "${dawn_BINARY_DIR}/gen")
    target_link_libraries(spm_deko PUBLIC
        deko3d_release uamlib
        tint_api tint_lang_glsl_writer tint_lang_wgsl_reader tint_lang_wgsl_inspector
        nx)

    # ---- SDL 3 as the libnx shim (switch/sdl3_shim) ----------------------------------------------
    file(GLOB _spm_shim_sources CONFIGURE_DEPENDS "${SPM_SWITCH_DIR}/sdl3_shim/*.c")
    add_library(SDL3-static STATIC ${_spm_shim_sources})
    add_library(SDL3::SDL3-static ALIAS SDL3-static)
    target_include_directories(SDL3-static PUBLIC "${SPM_SWITCH_SDL3_INCLUDE}")
    # PUBLIC so the runtime can include sdl3_shim.h (the pad form query), one declaration.
    target_include_directories(SDL3-static PUBLIC "${SPM_SWITCH_DIR}/sdl3_shim")
    target_link_libraries(SDL3-static PUBLIC nx)

    # ---- Tracy: Aurora's profiler is off, and its client has no Horizon port ("Unsupported
    # platform!"). A headers-only TracyClient from Aurora's own pinned Tracy keeps Aurora's no-op
    # profiling macros compiling; Aurora skips its own Tracy when the target exists (as SwitchWaker).
    FetchContent_Declare(tracy
        URL https://github.com/wolfpld/tracy/archive/a64b9a20294d59421a2f57aeca3c6383d8c48169.tar.gz
        URL_HASH SHA256=24d342b5127d7f659dc3cf94f24347b348cc736f25b17a691fd7f69541937658
        DOWNLOAD_EXTRACT_TIMESTAMP FALSE
        SOURCE_SUBDIR do-not-build)
    FetchContent_MakeAvailable(tracy)
    add_library(TracyClient INTERFACE)
    target_include_directories(TracyClient INTERFACE "${tracy_SOURCE_DIR}/public")
    add_library(Tracy::TracyClient ALIAS TracyClient)

    # Aurora's providers find the targets above and use them as they are.
    set(AURORA_SDL3_PROVIDER vendor CACHE STRING "" FORCE)
    set(AURORA_SDL3_LINKAGE static CACHE STRING "" FORCE)
    set(AURORA_DAWN_PROVIDER vendor CACHE STRING "" FORCE)
    set(AURORA_DAWN_LINKAGE static CACHE STRING "" FORCE)
    # No zstd for the cache entries on Horizon, as in SwitchWaker.
    set(AURORA_CACHE_USE_ZSTD OFF CACHE BOOL "" FORCE)
    set(AURORA_SDL3_LIBUSB OFF CACHE BOOL "" FORCE)
endif()

# mbed TLS (fetched later by the runtime for its guest TLS): Horizon's entropy, clock and socket
# pieces instead of the Unix ones (include/spm_mbedtls_config.h, runtime/horizon_mbedtls.c). The
# config define is PUBLIC on mbed TLS's targets, so the runtime's TLS code sees the same config.
set(MBEDTLS_USER_CONFIG_FILE "${SPM_SWITCH_DIR}/include/spm_mbedtls_config.h" CACHE FILEPATH "" FORCE)

# ---- From here on, every target compiles with clang ----------------------------------------------
# CMAKE_<LANG>_COMPILER_LAUNCHER seeds the property of each target created after this point.
set(CMAKE_C_COMPILER_LAUNCHER "${SPM_SWITCH_DIR}/cmake/clang-launcher.sh")
set(CMAKE_CXX_COMPILER_LAUNCHER "${SPM_SWITCH_DIR}/cmake/clang-launcher.sh")
# The launcher's code generation flags (native TLS through TPIDR_EL0, runtime/horizon_tls.c; direct
# access to external data) are not on the command line CMake sees, so a change to them would not
# rebuild anything. Bump this revision whenever they change, and every clang object rebuilds.
add_compile_definitions(SPM_SWITCH_LAUNCHER_REV=2)

# Guest memory: a flat 4 GiB window with the Wii's mirrors aliased onto one store each
# (runtime/guest_flat_memory_horizon.cpp). ON goes back to the bring-up mode: no window, every guest
# access checked against the page tables. Slower, but it needs none of the window's SVCs and reports
# a bad guest access with the guest's CPU state instead of a data abort.
option(SPM_SWITCH_CHECKED_GUEST_MEMORY "Switch: check every guest memory access (no flat window)" OFF)

# Instrumented-PGO capture build (test build spec E): the translated shards (and, with
# SPM_PGO_ALL, the runtime and Aurora too) count every block they run, and
# switch/source/pgo_instr_switch.c writes the counts to UserData/pgo. A capture build only:
# its frame rates are never quoted, and no profile is used in this change.
option(SPM_PGO_INSTRUMENT "Switch: instrumented PGO capture build (counts to UserData/pgo)" OFF)
option(SPM_PGO_ALL "Switch: with SPM_PGO_INSTRUMENT, also instrument the runtime and Aurora" OFF)
# The trainer build: a PGO capture build that lives in its own card folder
# (/switch/spm-nx-trainer) with its own UserData, so it can sit beside the normal
# build on a contributor's card and never read or write the normal build's saves,
# settings, caches or logs. Its updater is disabled (updater_horizon.cpp), and its
# NACP name and version say Trainer. SPM_APP_ROOT is the one definition every
# card path in the Switch layer hangs off (default: the normal folder).
option(SPM_TRAINER "Switch: trainer build (own card folder, updater disabled)" OFF)
if(SPM_TRAINER)
    add_compile_definitions(SPM_TRAINER=1)
    add_compile_definitions(SPM_APP_ROOT="/switch/spm-nx-trainer")
else()
    add_compile_definitions(SPM_APP_ROOT="/switch/spm-nx")
endif()
# The other half of spec E: a build that consumes a trained profile. SPM_PGO_PROFILE is the
# merged .profdata (llvm-profdata output over the capture build's .profraw files), given as a
# path the build machine sees; build-switch.sh's pgo-use variant merges into the build tree
# and passes /work/pgo/spm.profdata. The profile's manifest.txt (written next to the raw
# profiles by the capture build: region, tree commit, clang major, scope, shards fingerprint)
# must sit in the same directory: a profile with no provenance is refused, in the shape of
# SwitchWakerHD's manifest fit check. Function-level staleness inside the profile is clang's
# per-function hash job; build-switch.sh counts its out-of-date warnings after the build and
# fails the variant when too much of the profile no longer fits (see pgo-fit-check.py).
option(SPM_PGO_USE "Switch: build with a trained PGO profile (SPM_PGO_PROFILE)" OFF)
set(SPM_PGO_PROFILE "" CACHE FILEPATH
    "Switch: merged .profdata for SPM_PGO_USE, with its manifest.txt beside it")
if(SPM_PGO_USE AND SPM_SWITCH_AUDIT)
    message(FATAL_ERROR
        "spm-nx: SPM_PGO_USE with SPM_SWITCH_AUDIT compiles nothing the profile covers; "
        "the audit target takes no PGO flags. Build a product variant instead.")
endif()
if(SPM_PGO_USE AND SPM_PGO_INSTRUMENT)
    message(FATAL_ERROR
        "spm-nx: SPM_PGO_USE and SPM_PGO_INSTRUMENT are opposite builds (one consumes a "
        "profile, the other records one); enable exactly one.")
endif()
if(SPM_SWITCH_CHECKED_GUEST_MEMORY)
    add_compile_definitions(SPM_SWITCH_CHECKED_GUEST_MEMORY=1)
endif()

# Single-precision rounding as a bare fcvt (runtime/include/isa/ppc_isa_float.h,
# PpcForceSingleValueInline): drops the NI threshold mask, relying on FPCR.FZ's pre-round
# flush instead. Off until the console's fcvtcheck (the debug server) has shown the two
# forms agree bit for bit; the pgo-use-fcvt variant of build-switch.sh turns it on.
option(SPM_FCVT_FZ "Switch: single rounding as a bare fcvt, NI carried by FPCR.FZ alone" OFF)
if(SPM_FCVT_FZ)
    add_compile_definitions(MKW_SINGLE_ROUND_HOST_FZ=1)
endif()

# The Dawn backend toggles the runtime's aurora block reads: only the Null device exists here.
macro(spm_switch_dawn_backends)
    set(DAWN_ENABLE_D3D12 OFF CACHE BOOL "" FORCE)
    set(DAWN_ENABLE_VULKAN OFF CACHE BOOL "" FORCE)
    set(DAWN_ENABLE_METAL OFF CACHE BOOL "" FORCE)
    set(DAWN_ENABLE_NULL ON CACHE BOOL "" FORCE)
    set(TINT_BUILD_HLSL_WRITER OFF CACHE BOOL "" FORCE)
endmacro()

# Called where the runtime applies its project-wide definitions (right after Aurora): the shims in
# switch/include come before every other include directory of the project's own targets, and
# spm_switch_compat.h is force-included into each of their translation units.
macro(spm_switch_enter_project_scope)
    include_directories(BEFORE SYSTEM "${SPM_SWITCH_DIR}/include")
    # C and C++ only: the context-switch assembly must not see C declarations.
    add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:SHELL:-include ${SPM_SWITCH_DIR}/include/spm_switch_compat.h>")
    if(TARGET aurora_core)
        foreach(_spm_t aurora_core aurora_gx aurora_pad aurora_si aurora_mtx aurora_vi aurora_main)
            if(TARGET ${_spm_t})
                target_include_directories(${_spm_t} SYSTEM BEFORE PRIVATE "${SPM_SWITCH_DIR}/include")
                target_include_directories(${_spm_t} PRIVATE "${SWITCH_PORTLIBS}/include")
                # So lib/webgpu/gpu.cpp and lib/aurora.cpp find "deko/dk_aurora.h".
                target_include_directories(${_spm_t} PRIVATE "${SPM_SWITCH_DIR}")
            endif()
        endforeach()
        target_link_libraries(aurora_core PUBLIC nx)
    endif()
    # sqlite (Aurora's caches), as SwitchWaker builds it: no WAL or memory-mapped files (Horizon has
    # no mmap, and these drop sqlite's <sys/mman.h> use), exclusive locking in one process, temp files
    # in memory, and aurora/sqlite_horizon.c for the lock-free VFS and the POSIX calls newlib lacks.
    if(TARGET sqlite3)
        target_compile_definitions(sqlite3 PRIVATE SQLITE_OMIT_WAL=1 SQLITE_MAX_MMAP_SIZE=0
            SQLITE_OMIT_LOAD_EXTENSION=1 SQLITE_THREADSAFE=1 SQLITE_DEFAULT_LOCKING_MODE=1
            SQLITE_TEMP_STORE=3)
        target_sources(sqlite3 PRIVATE "${SPM_SWITCH_DIR}/aurora/sqlite_horizon.c")
        get_target_property(_spm_sqlite_sources sqlite3 SOURCES)
        list(GET _spm_sqlite_sources 0 _spm_sqlite_amalgamation)
        get_filename_component(_spm_sqlite_dir "${_spm_sqlite_amalgamation}" DIRECTORY)
        target_include_directories(sqlite3 PRIVATE "${_spm_sqlite_dir}")
    endif()
    # ImGui without its SDL backends: the shim has no windows, cursors or SDL_Renderer, so
    # aurora/imgui_sdl_backends_horizon.cpp stands in for imgui_impl_sdl3 and imgui_impl_sdlrenderer3
    # (as SwitchWaker). ImGui's default "open in shell" needs fork/exec/waitpid, which Horizon lacks.
    if(TARGET imgui_backends)
        get_target_property(_spm_imgui_backends imgui_backends SOURCES)
        list(FILTER _spm_imgui_backends EXCLUDE REGEX "imgui_impl_sdl(renderer)?3\\.cpp$")
        list(APPEND _spm_imgui_backends "${SPM_SWITCH_DIR}/aurora/imgui_sdl_backends_horizon.cpp")
        set_property(TARGET imgui_backends PROPERTY SOURCES ${_spm_imgui_backends})
    endif()
    if(TARGET imgui)
        target_compile_definitions(imgui PUBLIC IMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS)
    endif()
endmacro()

# The runtime's source list on Horizon: the Horizon guest-memory layer replaces the desktop one, and
# HostContext uses the AArch64 ELF context switch Android already has (x18 left alone, which suits
# Horizon too). `list_var` is the runtime's SOURCES variable.
function(spm_switch_runtime_sources list_var)
    set(_sources ${${list_var}})
    list(REMOVE_ITEM _sources
        "${MKW_RUNTIME_DIR_FOR_SWITCH}/src/guest_flat_memory.cpp"
        "${MKW_RUNTIME_DIR_FOR_SWITCH}/src/guest_flat_memory_macos.cpp"
        # The desktop updater checks GitHub and hands over to a shell script that
        # overwrites the program folder; neither exists on Horizon. updater_horizon.cpp
        # below is the Switch backend for the same interface, over the shared
        # self-updater core (source/self_updater.cpp): menu-triggered only.
        "${MKW_RUNTIME_DIR_FOR_SWITCH}/src/updater.cpp")
    list(APPEND _sources
        "${MKW_RUNTIME_DIR_FOR_SWITCH}/src/platform/android/co_switch.S"
        "${SPM_SWITCH_DIR}/runtime/guest_flat_memory_horizon.cpp"
        "${SPM_SWITCH_DIR}/runtime/horizon_flat_base.c"
        "${SPM_SWITCH_DIR}/runtime/horizon_mman.c"
        "${SPM_SWITCH_DIR}/runtime/horizon_net.c"
        "${SPM_SWITCH_DIR}/runtime/horizon_mbedtls.c"
        "${SPM_SWITCH_DIR}/runtime/horizon_unistd.c"
        "${SPM_SWITCH_DIR}/runtime/horizon_pthread.c"
        "${SPM_SWITCH_DIR}/runtime/horizon_tls.c"
        "${SPM_SWITCH_DIR}/runtime/horizon_sdl.cpp"
        "${SPM_SWITCH_DIR}/runtime/updater_horizon.cpp"
        "${SPM_SWITCH_DIR}/source/spm_switch_init.cpp"
        "${SPM_SWITCH_DIR}/source/debug_server.cpp"
        "${SPM_SWITCH_DIR}/source/spm_debug_server.cpp"
        "${SPM_SWITCH_DIR}/source/self_updater.cpp")
    # The debug server core is one shared file across the ports (SwitchWakerHD's shape: it
    # knows nothing of the game and is copied on, not forked): it stays out of the unity
    # build so the translation unit that ships is the one the host test compiles.
    set_source_files_properties("${SPM_SWITCH_DIR}/source/debug_server.cpp"
        PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
    # The self-updater core is the same kind of shared file (game-agnostic, copied on):
    # out of the unity build for the same reason, and SELFUPD_TRANSPORT_CURL selects its
    # libcurl transport (file-scoped: the define is the core's own seam, not a build-wide
    # flag). Prerequisite: switch-curl in the portlibs (DESIGN.md §3).
    set_source_files_properties("${SPM_SWITCH_DIR}/source/self_updater.cpp"
        PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON
                   COMPILE_DEFINITIONS SELFUPD_TRANSPORT_CURL)
    # The runtime's precompiled header is C++ (mkw_pch.h); these are the only C files in its targets.
    # They also stay out of its unity build: CMake would merge them into a generated unity_*_c.c
    # file that still gets the PCH, whatever these files' own SKIP_PRECOMPILE_HEADERS says.
    set_source_files_properties(
        "${SPM_SWITCH_DIR}/runtime/horizon_flat_base.c"
        "${SPM_SWITCH_DIR}/runtime/horizon_mman.c"
        "${SPM_SWITCH_DIR}/runtime/horizon_net.c"
        "${SPM_SWITCH_DIR}/runtime/horizon_mbedtls.c"
        "${SPM_SWITCH_DIR}/runtime/horizon_unistd.c"
        "${SPM_SWITCH_DIR}/runtime/horizon_pthread.c"
        "${SPM_SWITCH_DIR}/runtime/horizon_tls.c"
        PROPERTIES SKIP_PRECOMPILE_HEADERS ON SKIP_UNITY_BUILD_INCLUSION ON)
    # The guest-memory layer needs <switch.h> for its SVCs, which declares Thread, Mutex, Event and
    # the like at global scope; on its own it can't collide with the guest_system unity batch
    # (memory.cpp, the OS HLE) that its file name would otherwise put it in.
    set_source_files_properties("${SPM_SWITCH_DIR}/runtime/guest_flat_memory_horizon.cpp"
        PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
    set(${list_var} ${_sources} PARENT_SCOPE)
endfunction()

# MKW_BUILD_PRODUCTS=OFF: the compile-only audit of the runtime's sources, modelled on the runtime's
# own macOS audit (mkw_macos_native_compile). abi_bridge.cpp and os_alarm.cpp need the translator's
# generated/RuntimeConfig.h and stay out, as they do there.
function(spm_switch_add_audit_target sources)
    set(_audit ${sources})
    list(REMOVE_ITEM _audit
        "${MKW_RUNTIME_DIR_FOR_SWITCH}/src/abi_bridge.cpp"
        "${MKW_RUNTIME_DIR_FOR_SWITCH}/src/hle/os/os_alarm.cpp")
    if(SPM_SWITCH_IMGUI_DIR)
        set(_imgui "${SPM_SWITCH_IMGUI_DIR}")
    else()
        FetchContent_Declare(spm_imgui_headers
            URL https://github.com/ocornut/imgui/archive/refs/tags/v1.91.9b-docking.tar.gz
            URL_HASH SHA256=466fdef9b18de15f0bb6e288e3d00ffa3d82200ec458ce5e4f724a161d9528a5
            DOWNLOAD_EXTRACT_TIMESTAMP FALSE
            SOURCE_SUBDIR do-not-build)
        FetchContent_MakeAvailable(spm_imgui_headers)
        set(_imgui "${spm_imgui_headers_SOURCE_DIR}")
    endif()
    add_library(mkw_switch_audit OBJECT ${_audit})
    target_include_directories(mkw_switch_audit PRIVATE
        "${MKW_RUNTIME_DIR_FOR_SWITCH}/include" "${MKW_RUNTIME_DIR_FOR_SWITCH}/src"
        "${MKW_RUNTIME_DIR_FOR_SWITCH}/.." "${MKW_RUNTIME_DIR_FOR_SWITCH}/../aurora-main/include"
        "${SPM_SWITCH_DIR}/include" "${SPM_SWITCH_DIR}/source")
    # xxHash comes from devkitPro's portlibs here; the full build gets Aurora's pinned copy.
    target_include_directories(mkw_switch_audit SYSTEM PRIVATE
        "${SPM_SWITCH_SDL3_INCLUDE}" "${_imgui}" "${SWITCH_PORTLIBS}/include")
    target_compile_features(mkw_switch_audit PRIVATE cxx_std_20)
    target_compile_definitions(mkw_switch_audit PRIVATE SDL_MAIN_HANDLED TARGET_PC)
    target_link_libraries(mkw_switch_audit PRIVATE mkw::pugixml mkw::toml11 mkw::cryptopp mkw::mbedtls)
    set_target_properties(mkw_switch_audit PROPERTIES UNITY_BUILD OFF)
endfunction()

# After cmake/PublicProducts.cmake: the game links libnx and deko3d and becomes an NRO.
function(spm_switch_configure_products)
    if(NOT TARGET WiiCompiled)
        return()
    endif()
    # The translated game and the runtime link into this one NRO and nothing else: no other
    # binary consumes their symbols and nothing looks them up by name at runtime, so the
    # first-party targets below compile with hidden visibility, as SwitchWakerHD's do. The GOT
    # loads it was meant to remove are the clang launcher's job now (switch/cmake/clang-launcher.sh:
    # -fPIE and -fdirect-access-external-data): hidden visibility only covered globals defined in
    # the same file, never ones declared from another, and calls to the ~9.9k extern "C" guest
    # functions are direct branches in a static link either way.
    # Dawn, Aurora, deko3d and the third-party libraries keep their own settings: they are not
    # guest code, and their symbols cross between their own targets.
    foreach(_spm_visibility_target IN ITEMS
            mkw_base_shared mkw_base_sensitive mkw_retro_sensitive mkw_retro_rewind_functions
            mkw_runtime_common WiiCompiled RetroRewind)
        if(TARGET ${_spm_visibility_target})
            target_compile_options(${_spm_visibility_target} PRIVATE -fvisibility=hidden)
        endif()
    endforeach()
    # Instrumented PGO (spec E3): flags verbatim from KartPadNX's FullApp, whose capture build
    # runs on this same toolchain family. Counter promotion stays off: it goes superlinear on
    # translated loop nests. Game+runtime from day one (SPM_PGO_ALL): WakerHD priced a
    # game-only profile at +0.11 fps against +1.95 for game+runtime. Never spm_deko, Dawn,
    # deko3d or uam: they compile in GCC scope before the clang launcher is set and cannot
    # take Clang PGO.
    if(SPM_PGO_INSTRUMENT)
        # Language-gated (COMPILE_LANGUAGE C,CXX): the -mllvm options are Clang-only, and
        # targets in scope (mkw_runtime_common) carry .S sources that the GCC assembler
        # driver compiles: applied unconditionally, the first capture build died with
        # "unrecognized command-line option '-mllvm'" on data_sections_init_blobs.S and
        # co_switch.S. C/CXX compile lines are unchanged: the full KartPadNX set, in order.
        set(_spm_pgo_flags
            "$<$<COMPILE_LANGUAGE:C,CXX>:-fprofile-generate>"
            "$<$<COMPILE_LANGUAGE:C,CXX>:SHELL:-mllvm -disable-vp=true>"
            "$<$<COMPILE_LANGUAGE:C,CXX>:SHELL:-mllvm -static-func-full-module-prefix=false>"
            "$<$<COMPILE_LANGUAGE:C,CXX>:SHELL:-mllvm -do-counter-promotion=false>")
        foreach(_spm_pgo_target IN ITEMS
                mkw_base_shared mkw_base_sensitive mkw_retro_sensitive mkw_retro_rewind_functions)
            if(TARGET ${_spm_pgo_target})
                target_compile_options(${_spm_pgo_target} PRIVATE ${_spm_pgo_flags})
            endif()
        endforeach()
        if(SPM_PGO_ALL)
            foreach(_spm_pgo_target IN ITEMS
                    mkw_runtime_common WiiCompiled RetroRewind
                    aurora_core aurora_gx aurora_pad aurora_si aurora_mtx aurora_vi aurora_main)
                if(TARGET ${_spm_pgo_target})
                    target_compile_options(${_spm_pgo_target} PRIVATE ${_spm_pgo_flags})
                endif()
            endforeach()
        endif()
        target_sources(WiiCompiled PRIVATE "${SPM_SWITCH_DIR}/source/pgo_instr_switch.c")
        set_source_files_properties("${SPM_SWITCH_DIR}/source/pgo_instr_switch.c"
            PROPERTIES SKIP_PRECOMPILE_HEADERS ON SKIP_UNITY_BUILD_INCLUSION ON)
        message(STATUS "spm-nx: instrumented PGO capture build (SPM_PGO_ALL=${SPM_PGO_ALL})")
    endif()
    # PGO use (spec E, the consuming half): the trained profile applies to the same scope the
    # capture build records (shards + runtime + Aurora, always: a game-only profile is the
    # measured ~0-gain shape, so there is no SPM_PGO_ALL split on this side and the manifest
    # check below refuses a profile trained without the runtime half). The two -mllvm options
    # match the capture side so function names and the (absent) value profiles line up with
    # what the writer recorded. Fit is checked here at the provenance level (manifest beside
    # the profile: right region, right scope, recorded at all) and in build-switch.sh after
    # the build at the function level (clang's out-of-date warnings counted against the
    # profile's function total; too stale fails the build instead of shipping quietly).
    if(SPM_PGO_USE)
        if(NOT SPM_PGO_PROFILE)
            message(FATAL_ERROR
                "spm-nx: SPM_PGO_USE needs SPM_PGO_PROFILE=<merged .profdata>; "
                "build-switch.sh --variant pgo-use sets it after merging the raw profiles.")
        endif()
        if(NOT EXISTS "${SPM_PGO_PROFILE}")
            message(FATAL_ERROR
                "spm-nx: SPM_PGO_PROFILE does not exist: ${SPM_PGO_PROFILE}. Merge the "
                "capture build's .profraw files first (build-switch.sh --variant pgo-use "
                "does this from the repo's pgo/ folder).")
        endif()
        cmake_path(GET SPM_PGO_PROFILE PARENT_PATH _spm_pgo_dir)
        set(_spm_pgo_manifest "${_spm_pgo_dir}/manifest.txt")
        if(NOT EXISTS "${_spm_pgo_manifest}")
            message(FATAL_ERROR
                "spm-nx: no manifest.txt beside the profile (${_spm_pgo_manifest}). A "
                "profile without provenance is not used: it could belong to another tree, "
                "region or compiler and clang would apply only the parts that still hash, "
                "silently. The --variant pgo capture build writes the manifest into the "
                "repo's pgo/ folder; keep it with the raw profiles.")
        endif()
        file(READ "${_spm_pgo_manifest}" _spm_pgo_manifest_text)
        foreach(_spm_pgo_key IN ITEMS region commit clang_major scope)
            string(REGEX MATCH "(^|\n)${_spm_pgo_key}=([^\r\n]*)" _spm_pgo_m
                "${_spm_pgo_manifest_text}")
            if(NOT CMAKE_MATCH_2)
                message(FATAL_ERROR
                    "spm-nx: the profile manifest (${_spm_pgo_manifest}) has no "
                    "${_spm_pgo_key}= line; it is not a manifest this build can check. "
                    "Re-run the --variant pgo capture build to regenerate it.")
            endif()
            set(_spm_pgo_${_spm_pgo_key} "${CMAKE_MATCH_2}")
        endforeach()
        if(NOT _spm_pgo_region STREQUAL "R8PE01-USA")
            message(FATAL_ERROR
                "spm-nx: the profile was trained for region '${_spm_pgo_region}', but the "
                "Switch build is the USA game (R8PE01) only: generated code differs per "
                "region, so this profile cannot fit. Train a USA profile.")
        endif()
        if(NOT _spm_pgo_scope MATCHES "game\\+runtime\\+aurora")
            message(FATAL_ERROR
                "spm-nx: the profile's scope is '${_spm_pgo_scope}', not "
                "game+runtime+aurora. A game-only profile is the shape SwitchWakerHD "
                "measured at +0.11 fps against +1.95 for game+runtime; refusing it rather "
                "than shipping a PGO build that cannot gain. Re-train with SPM_PGO_ALL.")
        endif()
        if(NOT _spm_pgo_clang_major STREQUAL "19")
            message(FATAL_ERROR
                "spm-nx: the profile was recorded with clang major "
                "'${_spm_pgo_clang_major}', but this build's toolchain is clang 19 "
                "(switch/scripts/Containerfile): raw profile formats are version-locked. "
                "Re-train with the current toolchain.")
        endif()
        # Same COMPILE_LANGUAGE gating as the capture side: this block applies to the same
        # targets, so ungated -mllvm options would fail the pgo-use build on the same GCC
        # assembler sources.
        # A retrained profile lands at the same path, so the flags above would not change and
        # ninja would relink old objects built from the previous profile (round 11 on Nov 7:
        # an 8-step "pgo-use" build that was mostly the old profile, while the fit check
        # still passed). The profile is a configure dependency, and its hash rides on every
        # PGO compile line as a define, so new profile contents recompile everything it
        # covers and the same contents recompile nothing.
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${SPM_PGO_PROFILE}")
        file(SHA256 "${SPM_PGO_PROFILE}" _spm_pgo_profile_sha)
        string(SUBSTRING "${_spm_pgo_profile_sha}" 0 16 _spm_pgo_profile_sha)
        set(_spm_pgo_use_flags
            "$<$<COMPILE_LANGUAGE:C,CXX>:-fprofile-instr-use=${SPM_PGO_PROFILE}>"
            "$<$<COMPILE_LANGUAGE:C,CXX>:-DSPM_PGO_PROFILE_SHA=0x${_spm_pgo_profile_sha}ull>"
            "$<$<COMPILE_LANGUAGE:C,CXX>:SHELL:-mllvm -disable-vp=true>"
            "$<$<COMPILE_LANGUAGE:C,CXX>:SHELL:-mllvm -static-func-full-module-prefix=false>")
        foreach(_spm_pgo_target IN ITEMS
                mkw_base_shared mkw_base_sensitive mkw_retro_sensitive mkw_retro_rewind_functions
                mkw_runtime_common WiiCompiled RetroRewind
                aurora_core aurora_gx aurora_pad aurora_si aurora_mtx aurora_vi aurora_main)
            if(TARGET ${_spm_pgo_target})
                target_compile_options(${_spm_pgo_target} PRIVATE ${_spm_pgo_use_flags})
            endif()
        endforeach()
        message(STATUS
            "spm-nx: PGO USE build: profile ${SPM_PGO_PROFILE} sha ${_spm_pgo_profile_sha} (trained on tree "
            "${_spm_pgo_commit}, clang ${_spm_pgo_clang_major}, scope ${_spm_pgo_scope}); "
            "build-switch.sh enforces the function-level fit check after the build")
    endif()
    # The updater glue (a runtime source, compiled into mkw_runtime_common) includes the
    # shared self-updater core's header from switch/source, beside the debug server core.
    # The core's own translation unit (also compiled into mkw_runtime_common) includes
    # <minizip/unzip.h> and, under SELFUPD_TRANSPORT_CURL, <curl/curl.h>: both live in the
    # Switch portlibs, whose include dir the aurora targets get in
    # spm_switch_enter_project_scope and the audit target gets in
    # spm_switch_add_audit_target, but mkw_runtime_common got neither, so the core failed
    # with 'minizip/unzip.h' file not found. The toolchain prefix covers the portlibs lib
    # dir at link time (WiiCompiled's curl/minizip/z above); only the include dir was missing.
    # The portlibs dir goes in as SYSTEM, not beside the source dir: the portlibs ship their
    # own mbed TLS 2.28 headers, and as a plain include it would sit ahead of the fetched
    # mbed TLS 3.6.7 (a link-interface include) and shadow it — horizon_mbedtls.c then saw
    # the 2.28 platform_time.h, which has no mbedtls_ms_time_t, and every other mbedtls/*
    # header in this target mixed 2.28 with 3.6.7. As a system include it lands after the
    # fetched headers (the audit target's form, which never broke), so this target keeps
    # the 3.6.7 headers it links against and portlibs only supplies what nothing else
    # does (curl, minizip). self_updater.cpp's <mbedtls/sha256.h> is the same story.
    if(TARGET mkw_runtime_common)
        target_include_directories(mkw_runtime_common PRIVATE "${SPM_SWITCH_DIR}/source")
        target_include_directories(mkw_runtime_common SYSTEM PRIVATE "${SWITCH_PORTLIBS}/include")
    endif()
    set_target_properties(WiiCompiled PROPERTIES OUTPUT_NAME "${SPM_SWITCH_NRO_NAME}" SUFFIX ".elf")
    # The game links the vendored deko3d (through spm_deko) instead of devkitPro's libdeko3d.
    target_link_libraries(WiiCompiled PRIVATE SDL3::SDL3-static spm_deko deko3d_release nx curl minizip z)
    # The renderer takes over Aurora's WebGPU calls at link time: every __wrap_wgpu* defined in
    # switch/deko/wgpu_objects.cpp and switch/deko/wgpu_encode.cpp needs its --wrap here, or that
    # call silently goes to Dawn only. This list is generated, not typed:
    #   grep -ho '__wrap_wgpu[A-Za-z]*' switch/deko/*.cpp | sort -u | sed 's/__wrap_//'
    # (64 functions; re-run it when switch/deko changes.)
    set(_spm_dk_wraps
        wgpuBindGroupAddRef
        wgpuBindGroupLayoutAddRef
        wgpuBindGroupLayoutRelease
        wgpuBindGroupRelease
        wgpuBufferAddRef
        wgpuBufferGetConstMappedRange
        wgpuBufferGetMappedRange
        wgpuBufferMapAsync
        wgpuBufferRelease
        wgpuCommandBufferAddRef
        wgpuCommandBufferRelease
        wgpuCommandEncoderAddRef
        wgpuCommandEncoderBeginComputePass
        wgpuCommandEncoderBeginRenderPass
        wgpuCommandEncoderCopyBufferToBuffer
        wgpuCommandEncoderCopyBufferToTexture
        wgpuCommandEncoderCopyTextureToBuffer
        wgpuCommandEncoderCopyTextureToTexture
        wgpuCommandEncoderFinish
        wgpuCommandEncoderRelease
        wgpuComputePassEncoderAddRef
        wgpuComputePassEncoderDispatchWorkgroups
        wgpuComputePassEncoderEnd
        wgpuComputePassEncoderRelease
        wgpuComputePassEncoderSetBindGroup
        wgpuComputePassEncoderSetPipeline
        wgpuComputePipelineAddRef
        wgpuComputePipelineRelease
        wgpuDeviceCreateBindGroup
        wgpuDeviceCreateBindGroupLayout
        wgpuDeviceCreateBuffer
        wgpuDeviceCreateCommandEncoder
        wgpuDeviceCreateComputePipeline
        wgpuDeviceCreateRenderPipeline
        wgpuDeviceCreateSampler
        wgpuDeviceCreateShaderModule
        wgpuDeviceCreateTexture
        wgpuQueueSubmit
        wgpuQueueWriteBuffer
        wgpuQueueWriteTexture
        wgpuRenderPassEncoderAddRef
        wgpuRenderPassEncoderDraw
        wgpuRenderPassEncoderDrawIndexed
        wgpuRenderPassEncoderEnd
        wgpuRenderPassEncoderRelease
        wgpuRenderPassEncoderSetBindGroup
        wgpuRenderPassEncoderSetBlendConstant
        wgpuRenderPassEncoderSetIndexBuffer
        wgpuRenderPassEncoderSetPipeline
        wgpuRenderPassEncoderSetScissorRect
        wgpuRenderPassEncoderSetStencilReference
        wgpuRenderPassEncoderSetVertexBuffer
        wgpuRenderPassEncoderSetViewport
        wgpuRenderPipelineAddRef
        wgpuRenderPipelineRelease
        wgpuSamplerAddRef
        wgpuSamplerRelease
        wgpuShaderModuleAddRef
        wgpuShaderModuleRelease
        wgpuTextureAddRef
        wgpuTextureCreateView
        wgpuTextureRelease
        wgpuTextureViewAddRef
        wgpuTextureViewRelease)
    foreach(_spm_dk_fn IN LISTS _spm_dk_wraps)
        target_link_options(WiiCompiled PRIVATE "LINKER:--wrap=${_spm_dk_fn}")
    endforeach()
    # Every pthread and std::thread gets a 4 MiB stack and the application cores, and detaching one
    # works (runtime/horizon_pthread.c): libnx's default 128 KiB overflows in Tint, and libnx has no
    # pthread_detach, so std::thread::detach() threw and ended the game.
    target_link_options(WiiCompiled PRIVATE "LINKER:--wrap=pthread_create" "LINKER:--wrap=pthread_detach")
    # Every thread starts with TPIDR_EL0 set to libnx's thread pointer, which clang's thread_locals
    # read (runtime/horizon_tls.c, cmake/clang-launcher.sh).
    target_link_options(WiiCompiled PRIVATE "LINKER:--wrap=threadCreate")
    # rename() over an existing file, which Horizon refuses and the NAND saves rely on
    # (runtime/horizon_unistd.c).
    target_link_options(WiiCompiled PRIVATE "LINKER:--wrap=rename")
    # The version's single source: the NACP string (display-only) and the baked version
    # the self-updater compares against both come from this one variable, so they cannot
    # drift (DESIGN.md §2). The definition is a bare token; the glue stringizes it.
    set(SPM_VERSION "0.6.0")
    target_compile_definitions(WiiCompiled PRIVATE SPM_BAKED_VERSION=${SPM_VERSION})
    # The runtime sources (updater_horizon.cpp included) compile into mkw_runtime_common,
    # whose objects WiiCompiled only pulls in -- a definition on WiiCompiled alone would
    # never reach the glue's translation unit, so the same definition goes there too.
    target_compile_definitions(mkw_runtime_common PRIVATE SPM_BAKED_VERSION=${SPM_VERSION})
    set(SPM_NACP_NAME "Super Paper Mario NX")
    set(SPM_NACP_VERSION "${SPM_VERSION}")
    if(SPM_TRAINER)
        set(SPM_NACP_NAME "Super Paper Mario NX (Trainer)")
        set(SPM_NACP_VERSION "${SPM_VERSION}-trainer")
    endif()
    nx_generate_nacp("${CMAKE_BINARY_DIR}/${SPM_SWITCH_NRO_NAME}.nacp"
        NAME "${SPM_NACP_NAME}" AUTHOR "Eladerino + josiahg2502-glitch" VERSION "${SPM_NACP_VERSION}")
    nx_create_nro(WiiCompiled
        OUTPUT "${CMAKE_BINARY_DIR}/${SPM_SWITCH_NRO_NAME}.nro"
        NACP "${CMAKE_BINARY_DIR}/${SPM_SWITCH_NRO_NAME}.nacp")
endfunction()

