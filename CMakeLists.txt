cmake_minimum_required(VERSION 3.20)
project(ps2-web-recomp CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(PS2_GENERATED "" CACHE PATH "Folder with the C++ generated for a game")
option(PS2_DEVELOPER_TOOLS "Include diagnostics, Web machine snapshots and Wasm profiling names" OFF)
option(PS2_RUNTIME_TESTS "Build asset-free runtime and code-generation regression tests" OFF)
option(PS2_WEB_WORKER "Dedicated-worker game renderer (Asyncify only)" OFF)
option(PS2_GPU_TESTS "Build browser WebGPU regression fixtures without game assets" OFF)

# Keep every indirect game entry point registered. Let the linker remove only
# host/runtime sections that have no references; playthrough coverage alone
# cannot prove that a game function is dead.
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    add_compile_options(-ffunction-sections -fdata-sections -fno-rtti)
    if(EMSCRIPTEN OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_link_options(-Wl,--gc-sections)
    endif()
endif()

if(EMSCRIPTEN)
    set(PS2_WEB_ASYNC "jspi" CACHE STRING "Browser suspension mechanism: jspi or asyncify")
    set_property(CACHE PS2_WEB_ASYNC PROPERTY STRINGS jspi asyncify)
    if(PS2_WEB_ASYNC STREQUAL "jspi")
        set(PS2_WEB_MODE_FLAGS -mtail-call -fwasm-exceptions -sWASM_LEGACY_EXCEPTIONS=0)
        set(PS2_WEB_SUSPEND_FLAGS -sJSPI)
    elseif(PS2_WEB_ASYNC STREQUAL "asyncify")
        # PS2_GENERATED must come from --no-tail-calls.
        # The IPU decoder is exception-free, so Asyncify builds disable C++
        # exceptions to avoid JS invoke_* trampolines and extra Wasm size.
        set(PS2_WEB_MODE_FLAGS -mno-tail-call -fno-exceptions)
        set(PS2_WEB_SUSPEND_FLAGS -sASYNCIFY -sASYNCIFY_STACK_SIZE=1048576)
    else()
        message(FATAL_ERROR "PS2_WEB_ASYNC must be jspi or asyncify")
    endif()
    # This callback-based EM_JS import can suspend in either browser mode.
    list(APPEND PS2_WEB_SUSPEND_FLAGS -sASYNCIFY_IMPORTS=ps2_browser_yield)
    add_compile_options(-msimd128 ${PS2_WEB_MODE_FLAGS} -pthread)
    add_link_options(-msimd128 ${PS2_WEB_MODE_FLAGS} -pthread)
endif()

if(NOT EMSCRIPTEN)
    add_executable(eerecomp recomp/main.cpp recomp/r5900.cpp recomp/elf.cpp recomp/analysis.cpp recomp/codegen.cpp
                            recomp/snr2.cpp)
    target_compile_options(eerecomp PRIVATE -Wall -Wextra)

    add_executable(vujit_dump recomp/vujit_dump.cpp runtime/src/vu_jit.cpp)
    target_include_directories(vujit_dump PRIVATE runtime/include runtime/src)
    add_executable(vurecomp recomp/vurecomp.cpp)
    target_include_directories(vurecomp PRIVATE runtime/include)
    target_compile_options(vurecomp PRIVATE -Wall -Wextra)
endif()

add_library(
    ps2runtime STATIC
    runtime/src/memory.cpp
    runtime/src/dispatch.cpp
    runtime/src/warmup.cpp
    runtime/src/system.cpp
    runtime/src/kernel.cpp
    runtime/src/hw.cpp
    runtime/src/cop.cpp
    runtime/src/disc.cpp
    runtime/src/dmac.cpp
    runtime/src/vif.cpp
    runtime/src/vu_micro.cpp
    runtime/src/vu_jit.cpp
    runtime/src/vu_jit_web.cpp
    runtime/src/ipu/ipu.cpp
    runtime/src/gs/gs.cpp
    runtime/src/gs/gif.cpp
    runtime/src/gs/queue.cpp
    runtime/src/iop/cpu.cpp
    runtime/src/iop/kernel.cpp
    runtime/src/iop/libs.cpp
    runtime/src/iop/hw.cpp
    runtime/src/iop/spu2.cpp
    runtime/src/iop/sio2.cpp
    runtime/src/iop/io.cpp
    runtime/src/iop/cdvd.cpp
    runtime/src/iop/sif.cpp
    runtime/src/iop/cdvdfsv.cpp)
if(NOT EMSCRIPTEN OR PS2_DEVELOPER_TOOLS)
    target_sources(ps2runtime PRIVATE runtime/src/gs/raster.cpp)
endif()
target_include_directories(ps2runtime PUBLIC runtime/include)
target_compile_options(ps2runtime PRIVATE -Wall -Wextra)
if(PS2_DEVELOPER_TOOLS)
    # Public memory helpers must select the same watchpoint API in generated code.
    target_compile_definitions(ps2runtime PUBLIC PS2_DEVELOPER_TOOLS)
endif()
if(EMSCRIPTEN)
    # Optimize cold control/setup paths for size in browser builds while keeping
    # hot inner-loop runtime files at -O3.
    set_property(
        SOURCE runtime/src/vu_jit.cpp
               runtime/src/iop/libs.cpp
               runtime/src/iop/sif.cpp
               runtime/src/kernel.cpp
               runtime/src/iop/kernel.cpp
               runtime/src/iop/sio2.cpp
               runtime/src/iop/cdvd.cpp
               runtime/src/iop/cdvdfsv.cpp
        APPEND
        PROPERTY COMPILE_OPTIONS "$<$<CONFIG:Release>:-Os>")
endif()
if(EMSCRIPTEN AND PS2_WEB_ASYNC STREQUAL "asyncify")
    # The deferred wait-promise workaround is for the compatibility renderer.
    # JSPI keeps the original native queue notification path.
    set_property(SOURCE runtime/src/gs/queue.cpp APPEND PROPERTY COMPILE_DEFINITIONS PS2_RENDER_PROXY_WAKE)
endif()

set(PS2_WGPU_DIR "${CMAKE_SOURCE_DIR}/third_party/wgpu-native" CACHE PATH "wgpu-native release folder")
if(EMSCRIPTEN OR EXISTS "${PS2_WGPU_DIR}/lib/libwgpu_native.a")
    set(PS2_GS_WGSL "${CMAKE_BINARY_DIR}/gs_wgsl.cpp")
    add_custom_command(
        OUTPUT "${PS2_GS_WGSL}"
        COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_SOURCE_DIR}/runtime/src/gs/gpu/gs.wgsl -DOUT=${PS2_GS_WGSL}
                -DNAME=kGsShader -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
        COMMENT "Embed GS compute shader"
        DEPENDS runtime/src/gs/gpu/gs.wgsl cmake/embed.cmake)
    set(PS2_BLIT_WGSL "${CMAKE_BINARY_DIR}/blit_wgsl.cpp")
    add_custom_command(
        OUTPUT "${PS2_BLIT_WGSL}"
        COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_SOURCE_DIR}/runtime/src/gs/gpu/blit.wgsl -DOUT=${PS2_BLIT_WGSL}
                -DNAME=kBlitShader -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
        COMMENT "Embed presentation shader"
        DEPENDS runtime/src/gs/gpu/blit.wgsl cmake/embed.cmake)
    target_sources(ps2runtime PRIVATE runtime/src/gs/gpu/gpu.cpp "${PS2_GS_WGSL}" "${PS2_BLIT_WGSL}")
    target_compile_definitions(ps2runtime PUBLIC PS2_GPU)
    if(EMSCRIPTEN)
        target_compile_options(ps2runtime PUBLIC --use-port=emdawnwebgpu)
        target_link_options(ps2runtime PUBLIC --use-port=emdawnwebgpu)
    else()
        target_include_directories(ps2runtime PRIVATE "${PS2_WGPU_DIR}/include")
        target_link_libraries(ps2runtime PUBLIC "${PS2_WGPU_DIR}/lib/libwgpu_native.a" dl pthread m)
        if(APPLE)
            target_link_libraries(
                ps2runtime
                PUBLIC "-framework Metal"
                       "-framework QuartzCore"
                       "-framework Foundation"
                       "-framework CoreFoundation"
                       "-framework IOKit"
                       "-framework IOSurface"
                       objc)
        endif()
    endif()
endif()

if(PS2_GPU_TESTS)
    if(NOT EMSCRIPTEN)
        message(FATAL_ERROR "PS2_GPU_TESTS requires an Emscripten browser build")
    endif()
    add_executable(gpu_copy_readback tests/gpu_copy_readback.cpp)
    target_include_directories(gpu_copy_readback PRIVATE runtime/src)
    target_link_libraries(gpu_copy_readback PRIVATE ps2runtime)
    target_link_options(
        gpu_copy_readback
        PRIVATE
        ${PS2_WEB_SUSPEND_FLAGS}
        -sALLOW_MEMORY_GROWTH=1
        -sINITIAL_MEMORY=268435456
        -sSTACK_SIZE=16777216
        -sENVIRONMENT=web
        -sALLOW_TABLE_GROWTH=1
        -sEXPORTED_RUNTIME_METHODS=FS,callMain
        "SHELL:--js-library \"${CMAKE_CURRENT_SOURCE_DIR}/web/frame-presentation.js\""
        "SHELL:--js-library \"${CMAKE_CURRENT_SOURCE_DIR}/web/staged-uploads.js\""
        "SHELL:--shell-file \"${CMAKE_CURRENT_SOURCE_DIR}/tests/gpu_probe_shell.html\"")
    set_target_properties(
        gpu_copy_readback
        PROPERTIES
            SUFFIX ".html"
            LINK_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/gpu_probe_shell.html;${CMAKE_CURRENT_SOURCE_DIR}/web/frame-presentation.js;${CMAKE_CURRENT_SOURCE_DIR}/web/staged-uploads.js"
    )
    if(PS2_WEB_ASYNC STREQUAL "asyncify")
        # Exercise the same synchronous command preparation as the player.
        target_link_options(gpu_copy_readback PRIVATE
                            "-sASYNCIFY_REMOVE=@${CMAKE_CURRENT_SOURCE_DIR}/web/sync-game-functions.json")
        set_property(TARGET gpu_copy_readback APPEND
                     PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/web/sync-game-functions.json")
    endif()
endif()

if(PS2_GENERATED)
    file(GLOB PS2_UNITS CONFIGURE_DEPENDS "${PS2_GENERATED}/*.cpp")
    add_library(ps2game STATIC ${PS2_UNITS})
    target_include_directories(ps2game PRIVATE "${PS2_GENERATED}")
    target_link_libraries(ps2game PUBLIC ps2runtime)
    target_compile_options(ps2game PRIVATE -Wno-unused-label -Wno-unused-variable -fno-exceptions)
    if(EMSCRIPTEN)
        if(NOT PS2_DEVELOPER_TOOLS AND EXISTS "${PS2_GENERATED}/iop_loops.inc")
            set_property(SOURCE runtime/src/iop/cpu.cpp APPEND PROPERTY COMPILE_DEFINITIONS PS2_IOP_LOOPS)
            set_property(SOURCE runtime/src/iop/cpu.cpp APPEND PROPERTY INCLUDE_DIRECTORIES "${PS2_GENERATED}")
        endif()
        # Keep units with profiled hot blocks (inline_mem::) at Release -O3 and
        # optimize the remaining cold units for size. Unprofiled builds apply
        # -Os to every unit.
        file(GLOB PS2_EE_UNITS CONFIGURE_DEPENDS "${PS2_GENERATED}/unit_*.cpp")
        set(PS2_EE_COLD_UNITS "")
        foreach(ee_unit IN LISTS PS2_EE_UNITS)
            file(STRINGS "${ee_unit}" has_hot_block LIMIT_COUNT 1 REGEX "inline_mem::")
            if(NOT has_hot_block)
                list(APPEND PS2_EE_COLD_UNITS "${ee_unit}")
            endif()
        endforeach()
        if(PS2_EE_COLD_UNITS)
            set_property(SOURCE ${PS2_EE_COLD_UNITS} APPEND PROPERTY COMPILE_OPTIONS "$<$<CONFIG:Release>:-Os>")
        endif()
    endif()

    if(EMSCRIPTEN)
        set(PS2_WEB_ELF "" CACHE FILEPATH "Game executable preloaded as /game/core.elf")
        set(PS2_WEB_BOOT_FILE "" CACHE FILEPATH
                                       "Text file holding the argv[0] the game sees, preloaded as /game/boot.txt")
        set(PS2_WEB_PATCHES "" CACHE FILEPATH
                                     "Patch list the runtime writes into memory, preloaded as /game/patches.txt")
        add_executable(ps2web host/web.cpp)
        if(PS2_WEB_ASYNC STREQUAL "asyncify")
            # Game execution, IOP jobs and VIF/VU transfers use synchronous
            # worker waits. Their excluded function families must not suspend;
            # GPU/render queue waits retain Asyncify on the rendering runtime.
            # Reject asynchronous imports before entering either game worker,
            # rather than allowing an uninstrumented unwind.
            # Guest load/store wrappers run synchronously on the game workers.
            # Keep the slow MMIO handlers and rendering waits instrumented.
            # Vertex processing also stays synchronous: it builds renderer
            # commands and performs synchronous uploads. Its allocator/proxy
            # callbacks must not suspend. The same contract applies to the
            # GPU draw, emit_all and queue_upload functions: CPU command
            # building and synchronous cache writes only. GPU submission,
            # readback and render queue waits remain instrumented.
            target_compile_definitions(ps2web PRIVATE PS2_WEB_SYNC_GAME_WORKERS)
            target_link_options(ps2web PRIVATE
                                "-sASYNCIFY_REMOVE=@${CMAKE_CURRENT_SOURCE_DIR}/web/sync-game-functions.json")
            target_link_options(ps2web PRIVATE
                                "SHELL:--js-library \"${CMAKE_CURRENT_SOURCE_DIR}/web/sync-game-workers.js\"")
        endif()
        if(PS2_WEB_BOOT_FILE)
            target_link_options(ps2web PRIVATE "SHELL:--preload-file \"${PS2_WEB_BOOT_FILE}@/game/boot.txt\"")
        endif()
        if(PS2_WEB_PATCHES)
            target_compile_definitions(ps2web PRIVATE PS2_WEB_HAS_PATCHES)
            target_link_options(ps2web PRIVATE "SHELL:--preload-file \"${PS2_WEB_PATCHES}@/game/patches.txt\"")
        endif()
        target_link_libraries(ps2web PRIVATE ps2game ps2runtime)
        if(PS2_DEVELOPER_TOOLS)
            target_link_options(ps2web PRIVATE --profiling-funcs)
        else()
            target_link_options(ps2web PRIVATE -Wl,--strip-debug)
        endif()
        if(NOT PS2_WEB_WORKER)
            target_link_options(ps2web PRIVATE -sENVIRONMENT=web)
        endif()
        set(PS2_WEB_WORKER_ENABLED false)
        if(PS2_WEB_WORKER)
            if(NOT PS2_WEB_ASYNC STREQUAL "asyncify")
                message(FATAL_ERROR "PS2_WEB_WORKER currently requires PS2_WEB_ASYNC=asyncify")
            endif()
            set(PS2_WEB_WORKER_ENABLED true)
            find_package(Python3 REQUIRED COMPONENTS Interpreter)
            execute_process(
                COMMAND
                    "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/export_frame_clock.py"
                    "${CMAKE_CURRENT_SOURCE_DIR}/web/frame-presentation.js"
                    "${CMAKE_CURRENT_BINARY_DIR}/frame-clock.js" COMMAND_ERROR_IS_FATAL ANY)
            set_property(
                DIRECTORY APPEND
                PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/web/frame-presentation.js"
                         "${CMAKE_CURRENT_SOURCE_DIR}/scripts/export_frame_clock.py")
            # Retain the SDK's incoming Module hooks plus the explicit compiled
            # script URL used to start nested EE/VU pthread workers.
            target_link_options(
                ps2web
                PRIVATE
                -sENVIRONMENT=web,worker
                -sOFFSCREENCANVAS_SUPPORT=1
                -sINCOMING_MODULE_JS_API=ENVIRONMENT,arguments,canvas,dynamicLibraries,elementPointerLock,instantiateWasm,locateFile,monitorRunDependencies,noExitRuntime,noInitialRun,onAbort,onExit,onRuntimeInitialized,postRun,preInit,preRun,print,printErr,setStatus,statusMessage,stderr,stdin,stdout,thisProgram,wasm,websocket,mainScriptUrlOrBlob
            )
            foreach(worker_asset worker-runtime-bridge.js game-runtime-worker.js game-runtime-client.js
                                 pixel-producer.js pixel-presenter-worker.js readback-progress.js)
                configure_file("web/${worker_asset}" "${CMAKE_CURRENT_BINARY_DIR}/${worker_asset}" COPYONLY)
            endforeach()
            file(
                WRITE "${CMAKE_CURRENT_BINARY_DIR}/ps2web-worker-assets.json"
                "{\"version\":1,\"files\":[\"worker-runtime-bridge.js\",\"game-runtime-worker.js\",\"game-runtime-client.js\",\"pixel-producer.js\",\"pixel-presenter-worker.js\",\"readback-progress.js\",\"frame-clock.js\"]}\n"
            )
        else()
            file(REMOVE "${CMAKE_CURRENT_BINARY_DIR}/ps2web-worker-assets.json")
        endif()
        set(PS2_WEB_SNAPSHOTS_ENABLED false)
        if(PS2_DEVELOPER_TOOLS)
            set(PS2_WEB_SNAPSHOTS_ENABLED true)
        endif()
        configure_file(web/shell.html "${CMAKE_CURRENT_BINARY_DIR}/ps2-shell.html" @ONLY)
        target_link_options(ps2web PRIVATE "SHELL:--js-library \"${CMAKE_CURRENT_SOURCE_DIR}/web/jspi-lifecycle.js\"")
        target_link_options(ps2web PRIVATE
                            "SHELL:--js-library \"${CMAKE_CURRENT_SOURCE_DIR}/web/frame-presentation.js\"")
        target_link_options(ps2web PRIVATE "SHELL:--js-library \"${CMAKE_CURRENT_SOURCE_DIR}/web/staged-uploads.js\"")
        target_link_options(
            ps2web
            PRIVATE
            ${PS2_WEB_SUSPEND_FLAGS}
            -sALLOW_MEMORY_GROWTH=1
            -sINITIAL_MEMORY=268435456
            "-sPTHREAD_POOL_SIZE=Module['deferPthreads']?0:1"
            -sALLOW_TABLE_GROWTH=1
            -lidbfs.js
            -sSTACK_SIZE=4194304
            -sEXPORTED_FUNCTIONS=_main,_ps2web_pad_input,_ps2web_resize,_ps2web_gpu_ms,_ps2web_frames,_ps2web_primitives,_ps2web_audio_ring,_ps2web_audio_queued_ms,_ps2web_idle_ms,_ps2web_vu_interpreted
            -sEXPORTED_RUNTIME_METHODS=callMain,addRunDependency,removeRunDependency,HEAPU8,ENV
            --shell-file
            ${CMAKE_CURRENT_BINARY_DIR}/ps2-shell.html
            --preload-file
            ${PS2_WEB_ELF}@/game/core.elf)
        set_target_properties(
            ps2web
            PROPERTIES
                SUFFIX ".html"
                LINK_DEPENDS
                "${CMAKE_CURRENT_BINARY_DIR}/ps2-shell.html;${CMAKE_CURRENT_SOURCE_DIR}/web/jspi-lifecycle.js;${CMAKE_CURRENT_SOURCE_DIR}/web/frame-presentation.js;${CMAKE_CURRENT_SOURCE_DIR}/web/staged-uploads.js"
        )
        if(PS2_WEB_ASYNC STREQUAL "asyncify")
            set_property(
                TARGET ps2web APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/web/sync-game-workers.js"
                                              "${CMAKE_CURRENT_SOURCE_DIR}/web/sync-game-functions.json")
        endif()
        return()
    endif()

    add_executable(ps2run host/main.cpp)
    target_link_libraries(ps2run PRIVATE ps2game ps2runtime)
    if(PS2_DEVELOPER_TOOLS AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
        target_sources(ps2run PRIVATE host/profile.cpp)
        target_compile_definitions(ps2run PRIVATE PS2_PROFILE)
    endif()
    find_package(SDL2 QUIET)
    if(SDL2_FOUND AND NOT EMSCRIPTEN)
        target_sources(ps2run PRIVATE host/window.cpp)
        target_compile_definitions(ps2run PRIVATE PS2_WINDOW)
        target_link_libraries(ps2run PRIVATE SDL2::SDL2)
    endif()
endif()

if(PS2_RUNTIME_TESTS AND NOT EMSCRIPTEN)
    enable_testing()
    add_executable(ps2fpu_tests tests/fpu.cpp)
    target_include_directories(ps2fpu_tests PRIVATE runtime/include)
    add_test(NAME fpu-arithmetic COMMAND ps2fpu_tests)
    add_executable(ps2binary_file_tests tests/binary_file.cpp)
    target_include_directories(ps2binary_file_tests PRIVATE runtime/src)
    add_test(NAME binary-file-io COMMAND ps2binary_file_tests)
    add_executable(ps2disc_transfer_tests tests/disc_transfer.cpp)
    target_include_directories(ps2disc_transfer_tests PRIVATE runtime/src runtime/include)
    add_test(NAME disc-transfer COMMAND ps2disc_transfer_tests)
    add_executable(ps2audio_resampler_tests tests/audio_resampler.cpp)
    add_test(NAME audio-rate-conversion COMMAND ps2audio_resampler_tests)
    add_executable(ps2audio_source_clock_tests tests/audio_source_clock.cpp)
    add_test(NAME audio-source-clock COMMAND ps2audio_source_clock_tests)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME compact_game_assets COMMAND "${Python3_EXECUTABLE}"
                                              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_asset_pack.py")
    add_test(NAME compact_game_assets_http COMMAND "${Python3_EXECUTABLE}"
                                                   "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_asset_pack_http.py")
    add_test(NAME frame-counter-publication
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_frame_counter.py" --cxx
                     "${CMAKE_CXX_COMPILER}")
    add_test(NAME audio-producer-backpressure
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_audio_producer.py" --cxx
                     "${CMAKE_CXX_COMPILER}")
    add_test(NAME audio-pause-backpressure
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_audio_pacing.py" --cxx
                     "${CMAKE_CXX_COMPILER}")
    add_test(NAME gpu-tile-coverage
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_gpu_tile_headers.py" --cxx
                     "${CMAKE_CXX_COMPILER}")
    add_test(NAME gpu-upload-cache
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_gpu_upload_cache.py" --cxx
                     "${CMAKE_CXX_COMPILER}")
    add_test(NAME web-disc-cache
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_disc_cache.py" --cxx
                     "${CMAKE_CXX_COMPILER}")
    add_test(NAME web-disc-dispatch
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_disc_dispatch.py" --cxx
                     "${CMAKE_CXX_COMPILER}")
    add_test(NAME optional-visuals
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_optional_visuals.py" --cxx
                     "${CMAKE_CXX_COMPILER}")
    add_test(NAME ssx3-startup
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_ssx3_startup.py" --cxx
                     "${CMAKE_CXX_COMPILER}")
    find_package(Threads REQUIRED)
    set(IOP_FIXTURE "${CMAKE_CURRENT_BINARY_DIR}/codegen-iop")
    add_custom_command(
        OUTPUT "${IOP_FIXTURE}/iop_loops.inc" "${IOP_FIXTURE}/program.inc"
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_iop_loops.py" "${IOP_FIXTURE}"
        DEPENDS scripts/test_iop_loops.py scripts/iop_loops.py
        COMMENT "Generate IOP compiled loop test fixtures"
        VERBATIM)
    add_executable(ps2iop_tests tests/iop_loops.cpp runtime/src/iop/cpu.cpp "${IOP_FIXTURE}/iop_loops.inc"
                                "${IOP_FIXTURE}/program.inc")
    target_include_directories(ps2iop_tests PRIVATE runtime/src "${IOP_FIXTURE}")
    target_compile_definitions(ps2iop_tests PRIVATE PS2_IOP_LOOPS)
    target_link_libraries(ps2iop_tests PRIVATE ps2runtime Threads::Threads)
    add_test(NAME iop-compiled-loops COMMAND ps2iop_tests)
    add_executable(ps2queue_tests tests/queue.cpp runtime/src/gs/queue.cpp)
    target_include_directories(ps2queue_tests PRIVATE runtime/src)
    target_link_libraries(ps2queue_tests PRIVATE Threads::Threads)
    add_test(NAME render-queue COMMAND ps2queue_tests)
    add_executable(ps2queue_large_tests tests/queue_large.cpp runtime/src/gs/queue.cpp)
    target_include_directories(ps2queue_large_tests PRIVATE runtime/src)
    target_link_libraries(ps2queue_large_tests PRIVATE Threads::Threads)
    add_test(NAME render-queue-large-commands COMMAND ps2queue_large_tests)
    set_tests_properties(render-queue-large-commands PROPERTIES TIMEOUT 30)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_test(NAME queue-notification-interleavings
                 COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_queue_notifications.py"
                         --cxx "${CMAKE_CXX_COMPILER}")
    endif()
    add_executable(ps2vu_counter_tests tests/vu_counters.cpp)
    target_include_directories(ps2vu_counter_tests PRIVATE runtime/src)
    target_link_libraries(ps2vu_counter_tests PRIVATE ps2runtime Threads::Threads)
    add_test(NAME vu-instruction-counters
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_vu_counters.py"
                     "$<TARGET_FILE:ps2vu_counter_tests>")
    add_executable(ps2memory_alias_tests tests/memory_aliases.cpp runtime/src/memory.cpp)
    target_include_directories(ps2memory_alias_tests PRIVATE runtime/include runtime/src)
    add_test(NAME memory-aliases COMMAND ps2memory_alias_tests)
    add_executable(ps2vu_code_write_tests tests/vu_code_writes.cpp)
    target_include_directories(ps2vu_code_write_tests PRIVATE runtime/src)
    target_link_libraries(ps2vu_code_write_tests PRIVATE ps2runtime Threads::Threads)
    add_test(NAME vu-code-writes COMMAND ps2vu_code_write_tests)
    add_test(NAME vu-program-discovery
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_vu_recording.py"
                     "$<TARGET_FILE:ps2vu_code_write_tests>" "$<TARGET_FILE:vurecomp>")
    add_executable(ps2vif_unpack_tests tests/vif_unpack.cpp)
    target_include_directories(ps2vif_unpack_tests PRIVATE runtime/src)
    target_link_libraries(ps2vif_unpack_tests PRIVATE ps2runtime Threads::Threads)
    add_test(NAME vif-masked-unpack COMMAND ps2vif_unpack_tests)
    add_executable(ps2runtime_tests tests/runtime.cpp)
    target_include_directories(ps2runtime_tests PRIVATE runtime/src)
    target_link_libraries(ps2runtime_tests PRIVATE ps2runtime)
    add_test(NAME runtime-regressions COMMAND ps2runtime_tests)
    add_test(NAME memory-card-partial-read COMMAND ps2runtime_tests --partial-card)
    set_tests_properties(runtime-regressions PROPERTIES ENVIRONMENT "PS2_GS=software")
    add_executable(ps2elf_loader_tests tests/elf_loader.cpp)
    target_link_libraries(ps2elf_loader_tests PRIVATE ps2runtime)
    add_test(NAME elf-loader COMMAND ps2elf_loader_tests)
    add_executable(ps2recovery_log_tests tests/recovery_log.cpp)
    target_include_directories(ps2recovery_log_tests PRIVATE runtime/src)
    add_test(NAME recovery-log COMMAND ps2recovery_log_tests)
    add_executable(ps2raster_flat_tests tests/raster_flat.cpp)
    target_include_directories(ps2raster_flat_tests PRIVATE runtime/src)
    target_link_libraries(ps2raster_flat_tests PRIVATE ps2runtime)
    add_test(NAME raster-flat-attributes COMMAND ps2raster_flat_tests)
    set_tests_properties(raster-flat-attributes PROPERTIES ENVIRONMENT "PS2_GS=software")
    add_executable(ps2present_ack_tests tests/present_ack.cpp)
    target_include_directories(ps2present_ack_tests PRIVATE runtime/src)
    target_link_libraries(ps2present_ack_tests PRIVATE ps2runtime)
    add_test(NAME prepared-copy-ack COMMAND ps2present_ack_tests)
    set_tests_properties(prepared-copy-ack PROPERTIES ENVIRONMENT "PS2_GS=software")
    add_executable(ps2spu2_tests tests/spu2.cpp)
    target_include_directories(ps2spu2_tests PRIVATE runtime/src)
    target_link_libraries(ps2spu2_tests PRIVATE ps2runtime)
    add_test(NAME spu2-audio COMMAND ps2spu2_tests)
    add_executable(ps2ipu_tests tests/ipu.cpp)
    target_include_directories(ps2ipu_tests PRIVATE runtime/src)
    target_link_libraries(ps2ipu_tests PRIVATE ps2runtime)
    add_test(NAME ipu-streaming COMMAND ps2ipu_tests)
    add_executable(ps2ipu_idct_tests tests/ipu_idct.cpp)
    target_include_directories(ps2ipu_idct_tests PRIVATE runtime/src)
    add_test(NAME ipu-idct-exact COMMAND ps2ipu_idct_tests)
    add_executable(ps2ipu_coefficients_tests tests/ipu_coefficients.cpp)
    target_include_directories(ps2ipu_coefficients_tests PRIVATE runtime/include runtime/src)
    add_test(NAME ipu-coefficients-exact COMMAND ps2ipu_coefficients_tests)
    add_executable(ps2codegen_fixture tests/codegen_fixture.cpp recomp/r5900.cpp recomp/elf.cpp recomp/analysis.cpp
                                      recomp/codegen.cpp recomp/snr2.cpp)
    target_include_directories(ps2codegen_fixture PRIVATE recomp)
    foreach(mode tail trampoline profile)
        set(fixture "${CMAKE_CURRENT_BINARY_DIR}/codegen-${mode}")
        set(fixture_sources "${fixture}/table.cpp")
        foreach(unit 0000 0001 0002 0003 0004 0005)
            list(APPEND fixture_sources "${fixture}/unit_${unit}.cpp")
        endforeach()
        add_custom_command(
            OUTPUT ${fixture_sources} "${fixture}/units.hpp"
            COMMAND ps2codegen_fixture "${fixture}" "${mode}"
            COMMENT "Generate ${mode} codegen fixtures"
            DEPENDS ps2codegen_fixture)
        add_executable(ps2codegen_${mode}_tests tests/codegen_run.cpp ${fixture_sources})
        target_include_directories(ps2codegen_${mode}_tests PRIVATE "${fixture}")
        target_link_libraries(ps2codegen_${mode}_tests PRIVATE ps2runtime)
        if(mode STREQUAL "profile")
            add_test(NAME codegen-profile
                     COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_block_profile.py"
                             "$<TARGET_FILE:ps2codegen_profile_tests>" "${fixture}" "$<TARGET_FILE:ps2codegen_fixture>")
        else()
            add_test(NAME codegen-${mode} COMMAND ps2codegen_${mode}_tests)
        endif()
    endforeach()
    add_executable(ps2vu_fixture tests/vu_codegen_fixture.cpp)
    target_include_directories(ps2vu_fixture PRIVATE runtime/include)
    set(vu_fixture "${CMAKE_CURRENT_BINARY_DIR}/codegen-vu")
    add_custom_command(
        OUTPUT "${vu_fixture}/vu1_000.cpp" "${vu_fixture}/vu1_table.cpp" "${vu_fixture}/vu0_table.cpp"
        COMMAND ${CMAKE_COMMAND} -E rm -rf "${vu_fixture}/recorded"
        COMMAND ps2vu_fixture "${vu_fixture}/recorded"
        COMMAND vurecomp "${vu_fixture}/recorded" "${vu_fixture}" --vu0-straightline "${vu_fixture}/recorded/vu0"
        COMMENT "Generate VU fixtures"
        DEPENDS ps2vu_fixture vurecomp)
    add_executable(ps2vu_codegen_tests tests/vu_codegen_run.cpp runtime/src/warmup.cpp "${vu_fixture}/vu1_000.cpp"
                                       "${vu_fixture}/vu1_table.cpp" "${vu_fixture}/vu0_table.cpp")
    target_include_directories(ps2vu_codegen_tests PRIVATE runtime/include)
    add_test(NAME codegen-vu-warmup COMMAND ps2vu_codegen_tests)
    add_executable(ps2vu0_codegen_tests tests/vu0_codegen.cpp)
    target_include_directories(ps2vu0_codegen_tests PRIVATE runtime/include)
    target_compile_options(ps2vu0_codegen_tests PRIVATE -Wall -Wextra)
    add_test(NAME codegen-vu0-admission COMMAND ps2vu0_codegen_tests)
endif()
