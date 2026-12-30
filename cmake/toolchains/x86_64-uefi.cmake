# Toolchain for x86_64 UEFI bare-metal targets (QEMU OVMF, modern UEFI PCs)
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(_KEEL_LLVM_HINTS
    "C:/Program Files/Microsoft Visual Studio/2022/Professional/VC/Tools/Llvm/x64/bin"
    "C:/Program Files/Microsoft Visual Studio/2022/Community/VC/Tools/Llvm/x64/bin"
    "C:/Program Files/Microsoft Visual Studio/2022/Enterprise/VC/Tools/Llvm/x64/bin"
    "C:/Program Files/LLVM/bin"
)

find_program(KEEL_CLANGXX NAMES clang++ clang++.exe HINTS ${_KEEL_LLVM_HINTS})
find_program(KEEL_CLANG NAMES clang clang.exe HINTS ${_KEEL_LLVM_HINTS})
find_program(KEEL_LLD_LINK NAMES lld-link lld-link.exe HINTS ${_KEEL_LLVM_HINTS})
find_program(KEEL_AR NAMES llvm-ar llvm-ar.exe HINTS ${_KEEL_LLVM_HINTS})

if(NOT KEEL_CLANGXX OR NOT KEEL_LLD_LINK)
    message(FATAL_ERROR "x86_64-uefi toolchain requires clang++ and lld-link.")
endif()

set(CMAKE_C_COMPILER "${KEEL_CLANG}")
set(CMAKE_CXX_COMPILER "${KEEL_CLANGXX}")
if(KEEL_AR)
    set(CMAKE_AR "${KEEL_AR}")
endif()
set(CMAKE_LINKER "${KEEL_LLD_LINK}")

# Use x86_64-unknown-windows-gnu (PE/COFF + ms_abi + Itanium C++ ABI) to avoid Clang 19's
# x86_64-unknown-uefi explicit-target data layout mismatch bug while supporting standard
# Itanium RTTI & zero-cost .pdata/.xdata C++ exception unwinding.
set(CMAKE_C_COMPILER_TARGET x86_64-unknown-windows-gnu)
set(CMAKE_CXX_COMPILER_TARGET x86_64-unknown-windows-gnu)
set(CMAKE_DEPFILE_FLAGS_C "-MD -MT <OBJECT> -MF <DEP_FILE>")
set(CMAKE_DEPFILE_FLAGS_CXX "-MD -MT <OBJECT> -MF <DEP_FILE>")

set(_KEEL_UEFI_COMMON_FLAGS
    "--target=x86_64-unknown-windows-gnu -ffreestanding -funwind-tables -fno-stack-protector -mno-stack-arg-probe -mno-red-zone -msse4.2 -fno-math-errno -fshort-wchar"
)
set(CMAKE_C_FLAGS_INIT "${_KEEL_UEFI_COMMON_FLAGS} -nostdlib")
set(CMAKE_CXX_FLAGS_INIT "${_KEEL_UEFI_COMMON_FLAGS} -fno-exceptions -fno-rtti -nostdlib -nostdinc++")
set(CMAKE_C_FLAGS_DEBUG_INIT "-O0 -g")
set(CMAKE_CXX_FLAGS_DEBUG_INIT "-O0 -g")
set(CMAKE_C_FLAGS_RELEASE_INIT "-O3 -DNDEBUG")
set(CMAKE_CXX_FLAGS_RELEASE_INIT "-O3 -DNDEBUG")
set(CMAKE_C_FLAGS_RELWITHDEBINFO_INIT "-O2 -g -DNDEBUG")
set(CMAKE_CXX_FLAGS_RELWITHDEBINFO_INIT "-O2 -g -DNDEBUG")
set(CMAKE_C_FLAGS_MINSIZEREL_INIT "-Os -DNDEBUG")
set(CMAKE_CXX_FLAGS_MINSIZEREL_INIT "-Os -DNDEBUG")
set(CMAKE_EXE_LINKER_FLAGS_INIT "/lldmingw /subsystem:efi_application /entry:efi_main /nodefaultlib")
set(CMAKE_C_LINK_EXECUTABLE "<CMAKE_LINKER> /nologo /lldmingw <OBJECTS> /out:<TARGET> <LINK_FLAGS> <LINK_LIBRARIES>")
set(CMAKE_CXX_LINK_EXECUTABLE "<CMAKE_LINKER> /nologo /lldmingw <OBJECTS> /out:<TARGET> <LINK_FLAGS> <LINK_LIBRARIES>")
if(DEFINED CACHE{CMAKE_EXE_LINKER_FLAGS})
    set(CMAKE_EXE_LINKER_FLAGS "/lldmingw /subsystem:efi_application /entry:efi_main /nodefaultlib" CACHE STRING "" FORCE)
endif()
if(DEFINED CACHE{CMAKE_CXX_FLAGS} AND NOT "${CMAKE_CXX_FLAGS}" MATCHES "-funwind-tables")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -funwind-tables" CACHE STRING "" FORCE)
endif()
if(DEFINED CACHE{CMAKE_C_FLAGS} AND NOT "${CMAKE_C_FLAGS}" MATCHES "-funwind-tables")
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -funwind-tables" CACHE STRING "" FORCE)
endif()

if(DEFINED CACHE{CMAKE_C_FLAGS_RELEASE} AND "${CMAKE_C_FLAGS_RELEASE}" STREQUAL "")
    set(CMAKE_C_FLAGS_RELEASE "-O3 -DNDEBUG" CACHE STRING "Flags used by the C compiler during RELEASE builds." FORCE)
endif()
if(DEFINED CACHE{CMAKE_CXX_FLAGS_RELEASE} AND "${CMAKE_CXX_FLAGS_RELEASE}" STREQUAL "")
    set(CMAKE_CXX_FLAGS_RELEASE "-O3 -DNDEBUG" CACHE STRING "Flags used by the CXX compiler during RELEASE builds." FORCE)
endif()

set(CMDECK_ARCH "x86_64" CACHE INTERNAL "Target bare-metal architecture")
set(CMDECK_KERNEL_FREESTANDING ON CACHE BOOL "Build cmdeck_kernel in freestanding mode" FORCE)
