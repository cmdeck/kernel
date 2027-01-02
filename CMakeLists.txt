cmake_minimum_required(VERSION 3.21)
project(cmdeck_kernel VERSION 0.1.0 LANGUAGES CXX)

option(CMDECK_KERNEL_FREESTANDING "Build cmdeck_kernel without host OS/CRT/STL" OFF)
option(CMDECK_KERNEL_NO_EXCEPTIONS_RTTI "Compile cmdeck_kernel without C++ exceptions and RTTI" OFF)
option(CMDECK_KERNEL_WARNINGS_AS_ERRORS "Treat compiler warnings as errors in cmdeck_kernel" OFF)
option(CMDECK_KERNEL_BUILD_TESTS "Build cmdeck_kernel host unit tests" ${PROJECT_IS_TOP_LEVEL})

if(CMAKE_SYSTEM_NAME STREQUAL "Generic")
    set(CMDECK_KERNEL_FREESTANDING ON)
endif()

if(CMDECK_KERNEL_FREESTANDING AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND NOT CMAKE_DEPFILE_FLAGS_CXX)
    set(CMAKE_DEPFILE_FLAGS_CXX "-MD -MT <OBJECT> -MF <DEP_FILE>")
    set(CMAKE_CXX_DEPENDS_USE_COMPILER TRUE)
endif()

set(CMDECK_KERNEL_PORTABLE_SOURCES
    src/arch/x86_64/mtrr.cpp
    src/bus/pcie.cpp
    src/kernel/acpi.cpp
    src/kernel/console_log.cpp
    src/kernel/cpu.cpp
    src/kernel/device_manager.cpp
    src/kernel/dma.cpp
    src/kernel/driver_registry.cpp
    src/kernel/fdt.cpp
    src/kernel/ipc_kernel.cpp
    src/kernel/irq.cpp
    src/kernel/laptop_power.cpp
    src/kernel/mmu_common.cpp
    src/kernel/page_alloc.cpp
    src/kernel/process.cpp
    src/kernel/sched.cpp
    src/kernel/smp.cpp
    src/kernel/tls.cpp
    src/boards/board_registry.cpp
    src/boards/board_x86_64_uefi_pc.cpp
    src/boards/board_qemu_virt_aarch64.cpp
    src/boards/board_qemu_virt_riscv64.cpp
    src/boards/board_qemu_virt_loongarch64.cpp
    src/elf/elf_format.cpp
    src/elf/driver_loader.cpp
    src/fs/block_cache.cpp
    src/fs/exfat.cpp
    src/fs/fat32.cpp
    src/fs/partition.cpp
    src/fs/ram_block_device.cpp
    src/fs/vfs.cpp
    src/net_stack/loopback_net_device.cpp
    src/net_stack/net_core.cpp
    src/net_stack/tcp.cpp
    src/net_stack/udp_dhcp_dns.cpp
    src/video/builtin_mono_ttf.cpp
    src/video/edid.cpp
    src/video/fb_console.cpp
    src/video/gpu_compute_hal.cpp
    src/video/gpu_hal.cpp
    src/video/gpu_ir.cpp
)

if(NOT CMDECK_KERNEL_FREESTANDING)
    if(NOT TARGET keel::keel)
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../../keelcpp/keel/CMakeLists.txt")
            add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../keelcpp/keel" "${CMAKE_CURRENT_BINARY_DIR}/keel" EXCLUDE_FROM_ALL)
        else()
            find_package(keel REQUIRED CONFIG)
        endif()
    endif()

    add_library(cmdeck_kernel STATIC ${CMDECK_KERNEL_PORTABLE_SOURCES} src/kernel/host_random.cpp)
    add_library(cmdeck::kernel ALIAS cmdeck_kernel)
    target_compile_features(cmdeck_kernel PUBLIC cxx_std_20)
    set_target_properties(cmdeck_kernel PROPERTIES
        CXX_STANDARD 20
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
        POSITION_INDEPENDENT_CODE ON
    )
    target_include_directories(cmdeck_kernel PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    )
    target_link_libraries(cmdeck_kernel PUBLIC keel::keel)

    if(CMDECK_KERNEL_BUILD_TESTS)
        enable_testing()
        add_executable(test_kernel_host tests/test_kernel_host.cpp)
        target_link_libraries(test_kernel_host PRIVATE cmdeck::kernel)
        add_test(NAME test_kernel_host COMMAND test_kernel_host)

        if(WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 8)
            set(_CMDECK_EH_LLVM_HINTS
                "C:/Program Files/Microsoft Visual Studio/2022/Professional/VC/Tools/Llvm/x64/bin"
                "C:/Program Files/Microsoft Visual Studio/2022/Community/VC/Tools/Llvm/x64/bin"
                "C:/Program Files/Microsoft Visual Studio/2022/Enterprise/VC/Tools/Llvm/x64/bin"
                "C:/Program Files/LLVM/bin"
            )
            find_program(CMDECK_TEST_CLANGXX NAMES clang++ clang++.exe HINTS ${_CMDECK_EH_LLVM_HINTS})
            find_program(CMDECK_TEST_LLD_LINK NAMES lld-link lld-link.exe HINTS ${_CMDECK_EH_LLVM_HINTS})
            if(CMDECK_TEST_CLANGXX AND CMDECK_TEST_LLD_LINK)
                set(_EH_TEST_DIR "${CMAKE_CURRENT_BINARY_DIR}/freestanding_eh_test")
                set(_EH_KEEL_INC "${CMAKE_CURRENT_SOURCE_DIR}/../../keelcpp/keel/include")
                set(_EH_OBJ_RUNTIME "${_EH_TEST_DIR}/cxx_eh_rtti.obj")
                set(_EH_OBJ_HELPER  "${_EH_TEST_DIR}/test_freestanding_eh_comdat_helper.obj")
                set(_EH_OBJ_MAIN    "${_EH_TEST_DIR}/test_freestanding_eh_rtti.obj")
                set(_EH_EXE         "${_EH_TEST_DIR}/test_freestanding_eh_rtti.exe")
                set(_EH_COMMON_FLAGS
                    --target=x86_64-unknown-windows-gnu
                    -std=gnu++20
                    -ffreestanding
                    -funwind-tables
                    -fno-stack-protector
                    -mno-stack-arg-probe
                    -mno-red-zone
                    -msse4.2
                    -fno-math-errno
                    -fshort-wchar
                    -fexceptions
                    -frtti
                    -nostdlib
                    -nostdinc++
                    -DKEEL_FREESTANDING=1
                    -isystem "${CMAKE_CURRENT_SOURCE_DIR}/src/freestanding_cxx"
                    "-I${CMAKE_CURRENT_SOURCE_DIR}/include"
                    "-I${_EH_KEEL_INC}"
                    "-I${CMAKE_CURRENT_SOURCE_DIR}/tests/freestanding_eh"
                )
                add_custom_command(
                    OUTPUT "${_EH_EXE}"
                    COMMAND "${CMAKE_COMMAND}" -E make_directory "${_EH_TEST_DIR}"
                    COMMAND "${CMDECK_TEST_CLANGXX}" ${_EH_COMMON_FLAGS} -O3 -DNDEBUG
                        -c "${CMAKE_CURRENT_SOURCE_DIR}/src/pal/cxx_eh_rtti.cpp"
                        -o "${_EH_OBJ_RUNTIME}"
                    COMMAND "${CMDECK_TEST_CLANGXX}" ${_EH_COMMON_FLAGS} -Os -DNDEBUG
                        -c "${CMAKE_CURRENT_SOURCE_DIR}/tests/freestanding_eh/test_freestanding_eh_comdat_helper.cpp"
                        -o "${_EH_OBJ_HELPER}"
                    COMMAND "${CMDECK_TEST_CLANGXX}" ${_EH_COMMON_FLAGS} -Os -DNDEBUG
                        -c "${CMAKE_CURRENT_SOURCE_DIR}/tests/freestanding_eh/test_freestanding_eh_rtti.cpp"
                        -o "${_EH_OBJ_MAIN}"
                    COMMAND "${CMDECK_TEST_LLD_LINK}" /nologo /lldmingw /subsystem:console
                        /entry:mainCRTStartup /nodefaultlib
                        "/out:${_EH_EXE}"
                        "${_EH_OBJ_HELPER}"
                        "${_EH_OBJ_MAIN}"
                        "${_EH_OBJ_RUNTIME}"
                    DEPENDS
                        "${CMAKE_CURRENT_SOURCE_DIR}/src/pal/cxx_eh_rtti.cpp"
                        "${CMAKE_CURRENT_SOURCE_DIR}/src/freestanding_cxx/typeinfo"
                        "${CMAKE_CURRENT_SOURCE_DIR}/tests/freestanding_eh/comdat_throw_helper.hpp"
                        "${CMAKE_CURRENT_SOURCE_DIR}/tests/freestanding_eh/test_freestanding_eh_comdat_helper.cpp"
                        "${CMAKE_CURRENT_SOURCE_DIR}/tests/freestanding_eh/test_freestanding_eh_rtti.cpp"
                    COMMENT "Building freestanding x86_64 PE32+ Itanium EH & RTTI test"
                    VERBATIM
                )
                add_custom_target(build_test_freestanding_eh_rtti ALL DEPENDS "${_EH_EXE}")
                add_test(NAME test_freestanding_eh_rtti COMMAND "${_EH_EXE}")
            endif()
        endif()

        if(COMMAND keel_enforce_guidelines)
            keel_enforce_guidelines(cmdeck_kernel
                SCOPE ALL
                BAN_STL ON
                BAN_RAW_INTS ALL
                BAN_RAW_FLOATS ALL
                BAN_ARITHMETIC_STATIC_CAST ALL
                BAN_VOID_CAST ALL
                ALLOW_STDEXCEPT OFF
                HEADERS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/include"
                SCAN_DIRS
                    "${CMAKE_CURRENT_SOURCE_DIR}/src/kernel"
                    "${CMAKE_CURRENT_SOURCE_DIR}/src/bus"
                    "${CMAKE_CURRENT_SOURCE_DIR}/src/boards"
                    "${CMAKE_CURRENT_SOURCE_DIR}/src/elf"
                    "${CMAKE_CURRENT_SOURCE_DIR}/src/fs"
                    "${CMAKE_CURRENT_SOURCE_DIR}/src/net_stack"
                    "${CMAKE_CURRENT_SOURCE_DIR}/src/video"
                STANDALONE_HEADERS ON
                TEST_NAME test_kernel_guidelines_headers
                WARNINGS ON
                WARNINGS_AS_ERRORS ${CMDECK_KERNEL_WARNINGS_AS_ERRORS}
            )
            keel_enforce_guidelines(test_kernel_host
                SCOPE ALL
                BAN_STL ON
                BAN_RAW_INTS ALL
                BAN_RAW_FLOATS ALL
                BAN_ARITHMETIC_STATIC_CAST ALL
                BAN_VOID_CAST ALL
                ALLOW_STDEXCEPT OFF
                SCAN_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/tests"
                WARNINGS ON
                WARNINGS_AS_ERRORS ${CMDECK_KERNEL_WARNINGS_AS_ERRORS}
            )
        endif()
    endif()
else()
    set(CMDECK_KERNEL_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}" CACHE INTERNAL "Root directory of cmdeck/kernel")
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/CmdeckBootImage.cmake")

    if(NOT DEFINED KEEL_ROOT_DIR OR NOT EXISTS "${KEEL_ROOT_DIR}/include/keel/core.h")
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../../keelcpp/keel/include/keel/core.h")
            set(KEEL_ROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../keelcpp/keel" CACHE PATH "" FORCE)
        else()
            message(FATAL_ERROR "cmdeck/kernel freestanding build requires KEEL_ROOT_DIR.")
        endif()
    endif()
    if(NOT COMMAND keel_enforce_guidelines AND EXISTS "${KEEL_ROOT_DIR}/cmake/KeelGuidelines.cmake")
        include("${KEEL_ROOT_DIR}/cmake/KeelGuidelines.cmake")
    endif()

    execute_process(
        COMMAND "${CMAKE_CXX_COMPILER}" ${KEEL_CXX_SUBCMD} -print-resource-dir
        OUTPUT_VARIABLE _CLANG_RESOURCE_DIR
        OUTPUT_STRIP_TRAILING_WHITESPACE
        RESULT_VARIABLE _RES_RC
    )
    get_filename_component(_CXX_COMPILER_DIR "${CMAKE_CXX_COMPILER}" DIRECTORY)
    if(_RES_RC EQUAL 0 AND EXISTS "${_CLANG_RESOURCE_DIR}/include")
        set(_CLANG_BUILTIN_INC "${_CLANG_RESOURCE_DIR}/include")
    else()
        set(_CLANG_BUILTIN_INC "${_CXX_COMPILER_DIR}/lib/include")
    endif()
    set(CMDECK_FREESTANDING_SYS_INCS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/freestanding_cxx"
        "${_CLANG_BUILTIN_INC}"
        CACHE INTERNAL "Freestanding system include dirs"
    )

    set(_KEEL_CORE_SOURCES
        "${KEEL_ROOT_DIR}/src/atomic.cpp"
        "${KEEL_ROOT_DIR}/src/calendar.cpp"
        "${KEEL_ROOT_DIR}/src/complex.cpp"
        "${KEEL_ROOT_DIR}/src/core.cpp"
        "${KEEL_ROOT_DIR}/src/format.cpp"
        "${KEEL_ROOT_DIR}/src/fs_watch.cpp"
        "${KEEL_ROOT_DIR}/src/math.cpp"
        "${KEEL_ROOT_DIR}/src/number.cpp"
        "${KEEL_ROOT_DIR}/src/tensor_layout.cpp"
        "${KEEL_ROOT_DIR}/src/utf8.cpp"
    )

    add_library(cmdeck_kernel_runtime STATIC
        ${_KEEL_CORE_SOURCES}
        src/pal/cxx_abi.cpp
        src/pal/cxx_eh_rtti.cpp
        src/pal/freestanding_math.cpp
        src/pal/keel_dynlib_pal.cpp
        src/pal/keel_freestanding.cpp
        src/pal/keel_fs_io_pal.cpp
        src/pal/keel_process_pal.cpp
        src/pal/keel_sync_thread_pal.cpp
    )
    set_source_files_properties(
        src/pal/cxx_abi.cpp
        src/pal/freestanding_math.cpp
        PROPERTIES COMPILE_OPTIONS "-fno-builtin;-Wall;-Wextra;-Wpedantic"
    )
    set_source_files_properties(
        src/pal/cxx_eh_rtti.cpp
        PROPERTIES COMPILE_OPTIONS "-fexceptions;-funwind-tables;-frtti;-Wall;-Wextra;-Wpedantic"
    )
    target_compile_features(cmdeck_kernel_runtime PUBLIC cxx_std_20)
    target_include_directories(cmdeck_kernel_runtime PUBLIC
        "$<BUILD_INTERFACE:${KEEL_ROOT_DIR}/include>"
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    )
    foreach(_SYS_INC IN LISTS CMDECK_FREESTANDING_SYS_INCS)
        target_include_directories(cmdeck_kernel_runtime SYSTEM PUBLIC "$<BUILD_INTERFACE:${_SYS_INC}>")
    endforeach()
    target_compile_definitions(cmdeck_kernel_runtime PUBLIC KEEL_FREESTANDING=1)
    if(NOT TARGET keel::keel)
        add_library(keel::keel ALIAS cmdeck_kernel_runtime)
    endif()

    add_library(cmdeck_kernel STATIC ${CMDECK_KERNEL_PORTABLE_SOURCES} src/kernel/host_random.cpp)
    add_library(cmdeck::kernel ALIAS cmdeck_kernel)
    target_compile_features(cmdeck_kernel PUBLIC cxx_std_20)
    target_include_directories(cmdeck_kernel PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
        "$<BUILD_INTERFACE:${KEEL_ROOT_DIR}/include>"
    )
    target_link_libraries(cmdeck_kernel PUBLIC cmdeck_kernel_runtime)
    if(KEEL_CRYPTO_ROOT_DIR AND EXISTS "${KEEL_CRYPTO_ROOT_DIR}/include/keel/crypto/curve25519.h")
        target_sources(cmdeck_kernel PRIVATE
            "${KEEL_CRYPTO_ROOT_DIR}/src/ct.cpp"
            "${KEEL_CRYPTO_ROOT_DIR}/src/curve25519.cpp"
            "${KEEL_CRYPTO_ROOT_DIR}/src/digest.cpp"
            "${KEEL_CRYPTO_ROOT_DIR}/src/sha3.cpp"
        )
        target_compile_definitions(cmdeck_kernel PUBLIC CMDECK_HAS_KEEL_CRYPTO=1)
        target_include_directories(cmdeck_kernel PRIVATE "${KEEL_CRYPTO_ROOT_DIR}/include")
    endif()
    target_compile_options(cmdeck_kernel PRIVATE -Wall -Wextra -Wpedantic)
    if(CMDECK_KERNEL_WARNINGS_AS_ERRORS)
        target_compile_options(cmdeck_kernel PRIVATE -Werror)
    endif()

    # Optional freestanding Highway SIMD runtime target (`hwy`).
    if(DEFINED CMDECK_HWY_SRC_DIR AND EXISTS "${CMDECK_HWY_SRC_DIR}/hwy/highway.h" AND NOT TARGET hwy)
        add_library(cmdeck_kernel_hwy STATIC src/pal/hwy_freestanding.cpp)
        add_library(hwy ALIAS cmdeck_kernel_hwy)
        target_compile_features(cmdeck_kernel_hwy PUBLIC cxx_std_20)
        target_include_directories(cmdeck_kernel_hwy SYSTEM PUBLIC
            "$<BUILD_INTERFACE:${CMDECK_HWY_SRC_DIR}>"
            "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/freestanding_hwy_inc>"
        )
        foreach(_SYS_INC IN LISTS CMDECK_FREESTANDING_SYS_INCS)
            target_include_directories(cmdeck_kernel_hwy SYSTEM PUBLIC "$<BUILD_INTERFACE:${_SYS_INC}>")
        endforeach()
        target_include_directories(cmdeck_kernel_hwy PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${KEEL_ROOT_DIR}/include"
        )
        target_compile_definitions(cmdeck_kernel_hwy PUBLIC HWY_NO_LIBCXX=1 HWY_STATIC_DEFINE=1 PRIVATE KEEL_FREESTANDING=1)
        if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
            target_compile_options(cmdeck_kernel_hwy PUBLIC -Wno-gnu-zero-variadic-macro-arguments)
        endif()
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
            target_compile_definitions(cmdeck_kernel_hwy PUBLIC
                "HWY_DISABLED_TARGETS=(HWY_AVX3|HWY_AVX3_DL|HWY_AVX3_ZEN4|HWY_AVX3_SPR)"
            )
        elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
            target_compile_definitions(cmdeck_kernel_hwy PUBLIC HWY_HAVE_RUNTIME_DISPATCH=0 HWY_COMPILE_ONLY_STATIC=1)
        else()
            target_compile_definitions(cmdeck_kernel_hwy PUBLIC HWY_HAVE_RUNTIME_DISPATCH=0 HWY_COMPILE_ONLY_EMU128=1)
        endif()
    endif()

    set(_CMDECK_EXPORT_TARGETS cmdeck_kernel_runtime cmdeck_kernel)
    if(TARGET cmdeck_kernel_hwy)
        list(APPEND _CMDECK_EXPORT_TARGETS cmdeck_kernel_hwy)
    endif()
    if(TARGET cmdeck_kernel_font)
        list(APPEND _CMDECK_EXPORT_TARGETS cmdeck_kernel_font)
    endif()
    install(TARGETS ${_CMDECK_EXPORT_TARGETS}
        EXPORT cmdeck_kernelTargets
        ARCHIVE DESTINATION lib
        LIBRARY DESTINATION lib
        RUNTIME DESTINATION bin
    )
    install(EXPORT cmdeck_kernelTargets
        FILE cmdeck_kernelTargets.cmake
        NAMESPACE cmdeck::
        DESTINATION lib/cmake/cmdeck_kernel
    )

    # Optional freestanding keel ecosystem libs (net, crypto, bignum, http, ftp, font).
    set(_ECO_SOURCES "")
    set(_ECO_INCS "")
    if(KEEL_FONT_ROOT_DIR AND EXISTS "${KEEL_FONT_ROOT_DIR}/src/font.cpp" AND NOT TARGET keel::font)
        add_library(cmdeck_kernel_font STATIC "${KEEL_FONT_ROOT_DIR}/src/font.cpp")
        add_library(keel::font ALIAS cmdeck_kernel_font)
        target_compile_features(cmdeck_kernel_font PUBLIC cxx_std_20)
        target_include_directories(cmdeck_kernel_font PUBLIC "$<BUILD_INTERFACE:${KEEL_FONT_ROOT_DIR}/include>")
        target_link_libraries(cmdeck_kernel_font PUBLIC cmdeck_kernel_runtime)
        target_compile_definitions(cmdeck_kernel_font PUBLIC CMDECK_HAS_KEEL_FONT=1)
    endif()
    if(KEEL_NET_ROOT_DIR AND EXISTS "${KEEL_NET_ROOT_DIR}/src/uri.cpp")
        list(APPEND _ECO_SOURCES
            src/pal/keel_net_pal.cpp
            "${KEEL_NET_ROOT_DIR}/src/uri.cpp"
            "${KEEL_NET_ROOT_DIR}/src/tls_common.cpp"
        )
        list(APPEND _ECO_INCS "${KEEL_NET_ROOT_DIR}/include" "${KEEL_NET_ROOT_DIR}/src")
        if(KEEL_CRYPTO_ROOT_DIR AND KEEL_BIGNUM_ROOT_DIR)
            list(APPEND _ECO_SOURCES
                "${KEEL_CRYPTO_ROOT_DIR}/src/aes.cpp"
                "${KEEL_CRYPTO_ROOT_DIR}/src/argon2.cpp"
                "${KEEL_CRYPTO_ROOT_DIR}/src/blake.cpp"
                "${KEEL_CRYPTO_ROOT_DIR}/src/box.cpp"
                "${KEEL_CRYPTO_ROOT_DIR}/src/chacha20.cpp"
                "${KEEL_CRYPTO_ROOT_DIR}/src/hmac.cpp"
                "${KEEL_CRYPTO_ROOT_DIR}/src/kdf.cpp"
                "${KEEL_CRYPTO_ROOT_DIR}/src/p256.cpp"
                "${KEEL_CRYPTO_ROOT_DIR}/src/random.cpp"
                "${KEEL_BIGNUM_ROOT_DIR}/src/bigint.cpp"
                "${KEEL_BIGNUM_ROOT_DIR}/src/rational.cpp"
                "${KEEL_NET_ROOT_DIR}/src/x509.cpp"
                "${KEEL_NET_ROOT_DIR}/src/tls_native.cpp"
            )
            list(APPEND _ECO_INCS "${KEEL_CRYPTO_ROOT_DIR}/include" "${KEEL_BIGNUM_ROOT_DIR}/include")
        endif()
        if(KEEL_FTP_ROOT_DIR AND EXISTS "${KEEL_FTP_ROOT_DIR}/src/protocol.cpp")
            list(APPEND _ECO_SOURCES
                "${KEEL_FTP_ROOT_DIR}/src/protocol.cpp"
                "${KEEL_FTP_ROOT_DIR}/src/vfs.cpp"
                "${KEEL_FTP_ROOT_DIR}/src/client.cpp"
                "${KEEL_FTP_ROOT_DIR}/src/server.cpp"
                "${KEEL_FTP_ROOT_DIR}/src/server_session.cpp"
            )
            list(APPEND _ECO_INCS "${KEEL_FTP_ROOT_DIR}/include" "${KEEL_FTP_ROOT_DIR}/src")
        endif()
        if(KEEL_HTTP_ROOT_DIR AND EXISTS "${KEEL_HTTP_ROOT_DIR}/src/http.cpp")
            list(APPEND _ECO_SOURCES "${KEEL_HTTP_ROOT_DIR}/src/http.cpp")
            list(APPEND _ECO_INCS "${KEEL_HTTP_ROOT_DIR}/include")
        endif()
        add_library(cmdeck_kernel_ecosystem STATIC ${_ECO_SOURCES})
        target_compile_features(cmdeck_kernel_ecosystem PUBLIC cxx_std_20)
        target_include_directories(cmdeck_kernel_ecosystem PUBLIC ${_ECO_INCS})
        target_link_libraries(cmdeck_kernel_ecosystem PUBLIC cmdeck_kernel)
        if(TARGET cmdeck_kernel_font)
            target_link_libraries(cmdeck_kernel_ecosystem PUBLIC cmdeck_kernel_font)
        endif()
        target_compile_definitions(cmdeck_kernel_ecosystem PUBLIC CMDECK_HAS_KEEL_NET=1)
        if(NOT TARGET keel::net)
            add_library(keel::net ALIAS cmdeck_kernel_ecosystem)
        endif()
        if(KEEL_CRYPTO_ROOT_DIR AND KEEL_BIGNUM_ROOT_DIR)
            target_compile_definitions(cmdeck_kernel_ecosystem PUBLIC CMDECK_HAS_KEEL_CRYPTO=1)
            if(NOT TARGET keel::crypto)
                add_library(keel::crypto ALIAS cmdeck_kernel_ecosystem)
            endif()
        endif()
        if(KEEL_FTP_ROOT_DIR AND EXISTS "${KEEL_FTP_ROOT_DIR}/src/protocol.cpp")
            target_compile_definitions(cmdeck_kernel_ecosystem PUBLIC CMDECK_HAS_KEEL_FTP=1)
        endif()
        if(KEEL_HTTP_ROOT_DIR AND EXISTS "${KEEL_HTTP_ROOT_DIR}/src/http.cpp")
            target_compile_definitions(cmdeck_kernel_ecosystem PRIVATE KEEL_HTTP_USE_KEEL_NET=1 PUBLIC CMDECK_HAS_KEEL_HTTP=1)
            if(NOT TARGET keel::http)
                add_library(keel::http ALIAS cmdeck_kernel_ecosystem)
            endif()
        endif()
    endif()
    if(KEEL_HWINFO_ROOT_DIR AND EXISTS "${KEEL_HWINFO_ROOT_DIR}/src/hwinfo_common.cpp" AND NOT TARGET keel::hwinfo)
        add_library(cmdeck_kernel_hwinfo STATIC
            "${KEEL_HWINFO_ROOT_DIR}/src/hwinfo_common.cpp"
            src/pal/keel_hwinfo_pal.cpp
        )
        add_library(keel::hwinfo ALIAS cmdeck_kernel_hwinfo)
        target_compile_features(cmdeck_kernel_hwinfo PUBLIC cxx_std_20)
        target_include_directories(cmdeck_kernel_hwinfo
            PUBLIC "$<BUILD_INTERFACE:${KEEL_HWINFO_ROOT_DIR}/include>"
            PRIVATE "${KEEL_HWINFO_ROOT_DIR}/src"
        )
        target_link_libraries(cmdeck_kernel_hwinfo PUBLIC cmdeck_kernel)
    endif()
endif()
