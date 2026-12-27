cmake_minimum_required(VERSION 3.16)

# ── force MinGW g++ on Windows before project() detects compilers ─────────
if(WIN32)
    if(EXISTS "C:/ProgramData/mingw64/mingw64/bin/g++.exe")
        set(CMAKE_C_COMPILER   "C:/ProgramData/mingw64/mingw64/bin/gcc.exe" CACHE STRING "" FORCE)
        set(CMAKE_CXX_COMPILER "C:/ProgramData/mingw64/mingw64/bin/g++.exe" CACHE STRING "" FORCE)
    endif()
endif()

project(novac CXX C)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)

# ── compiler flags ────────────────────────────────────────────────────────
if(MSVC)
    add_compile_options(/O2 /EHsc /utf-8)
else()
    add_compile_options(
        -O2
        -fcoroutines
        -fexec-charset=UTF-8
        -finput-charset=UTF-8
    )
endif()

# ════════════════════════════════════════════════════════════════════════════
#  platform libs
# ════════════════════════════════════════════════════════════════════════════

if(WIN32)
    # Support local MinGW, CI MSYS2 MinGW64, and MSYS2 clangarm64 (Windows ARM64)
    if(EXISTS "C:/msys64/clangarm64/include")
        set(MINGW_LIB "C:/msys64/clangarm64/lib")
        set(MINGW_INC "C:/msys64/clangarm64/include")
    elseif(EXISTS "C:/tools/msys64/mingw64/include")
        set(MINGW_LIB "C:/tools/msys64/mingw64/lib")
        set(MINGW_INC "C:/tools/msys64/mingw64/include")
    elseif(EXISTS "C:/ProgramData/mingw64/mingw64/include")
        set(MINGW_LIB "C:/ProgramData/mingw64/mingw64/lib")
        set(MINGW_INC "C:/ProgramData/mingw64/mingw64/include")
    else()
        set(MINGW_LIB "")
        set(MINGW_INC "")
    endif()
    set(PLATFORM_INCLUDE_DIRS ${MINGW_INC})
    set(PLATFORM_LINK_DIRS    ${MINGW_LIB})
    # static OpenSSL needs ws2_32 / crypt32 / bcrypt, and they must come AFTER ssl+crypto on the link line
    set(PLATFORM_LIBS         ffi ssl crypto ws2_32 crypt32 bcrypt secur32 ole32 oleaut32 uuid user32 gdi32 comctl32 comdlg32 winmm)
elseif(APPLE)
    find_package(PkgConfig QUIET)
    # Homebrew OpenSSL (arm64: /opt/homebrew, x86: /usr/local)
    if(EXISTS "/opt/homebrew/opt/openssl")
        set(OPENSSL_ROOT_DIR "/opt/homebrew/opt/openssl")
    elseif(EXISTS "/usr/local/opt/openssl")
        set(OPENSSL_ROOT_DIR "/usr/local/opt/openssl")
    endif()
    find_package(OpenSSL QUIET)
    if(PKG_CONFIG_FOUND)
        pkg_check_modules(FFI libffi)
    endif()
    if(FFI_FOUND)
        set(PLATFORM_INCLUDE_DIRS ${FFI_INCLUDE_DIRS} ${OPENSSL_INCLUDE_DIR})
        set(PLATFORM_LINK_DIRS    "")
        set(PLATFORM_LIBS         ${FFI_LIBRARIES} OpenSSL::SSL OpenSSL::Crypto "-framework Security" "-framework CoreFoundation" "-framework AudioToolbox")
    else()
        set(PLATFORM_INCLUDE_DIRS /usr/local/include /opt/homebrew/include ${OPENSSL_INCLUDE_DIR})
        set(PLATFORM_LINK_DIRS    /usr/local/lib /opt/homebrew/lib)
        set(PLATFORM_LIBS         ffi OpenSSL::SSL OpenSSL::Crypto "-framework Security" "-framework CoreFoundation" "-framework AudioToolbox")
    endif()
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(FFI REQUIRED libffi)
    find_package(OpenSSL REQUIRED)
    set(PLATFORM_INCLUDE_DIRS ${FFI_INCLUDE_DIRS} ${OPENSSL_INCLUDE_DIR})
    set(PLATFORM_LINK_DIRS    "")
    set(PLATFORM_LIBS         ${FFI_LIBRARIES} OpenSSL::SSL OpenSSL::Crypto)
endif()

# ════════════════════════════════════════════════════════════════════════════
#  novac
# ════════════════════════════════════════════════════════════════════════════

set(NOVAC_SOURCES
    src/lex/lexer.cpp
    src/parse/parser.cpp
    src/runtime/scope.cpp
    src/runtime/type_registry.cpp
    src/runtime/fetch.cpp
    src/runtime/kitpath.cpp
    src/stdx/std_ext.cpp
    src/stdx/std_crypto.cpp
    src/stdx/std_date.cpp
    src/stdx/std_dev.cpp
    src/stdx/std_os.cpp
    src/stdx/std_mail.cpp
    src/stdx/std_inputmgr.cpp
    src/stdx/std_numerical.cpp
    src/stdx/std_numerical_math.cpp
    src/stdx/std_codegen.cpp
    src/stdx/std_sig.cpp
    src/stdx/std_collections.cpp
    src/stdx/std_methods.cpp
    src/stdx/std_stubs.cpp
    src/vm/vm.cpp
    src/cli/cli.cpp
    src/cli/cli_dump.cpp
    src/cli/cli_misc.cpp
    src/cli/cli_kits.cpp
    bin/main.cpp
)

add_executable(novac ${NOVAC_SOURCES})
# native kits (kits/*) are shared libraries that call back into the interpreter, so novac must export its symbols
set_target_properties(novac PROPERTIES ENABLE_EXPORTS ON)
if(WIN32 AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    # MinGW (GNU ld): export novac's own symbols so kits can link against the exe (-> libnovac.dll.a).
    # CMake links the novac objects through an archive (objects.a), so --exclude-libs,ALL would drop novac itself:
    # name the third-party static libraries instead, which keeps the table under the PE limit of 65535 exports.
    # (clang/lld builds, e.g. Windows ARM64, skip this: lld has no --exclude-libs, so no kit support there.)
    target_link_options(novac PRIVATE -Wl,--export-all-symbols
        "-Wl,--exclude-libs,libstdc++.a:libgcc.a:libgcc_eh.a:libssl.a:libcrypto.a:libffi.a:libwinpthread.a:libpthread.a:libmingw32.a:libmingwex.a:libmoldname.a:libmsvcrt.a:libucrt.a")
endif()

target_include_directories(novac PRIVATE
    src
    .
    ${PLATFORM_INCLUDE_DIRS}
)

target_compile_definitions(novac PRIVATE NOVA_HAVE_LIBFFI NOVAC_SOURCE_DIR="${CMAKE_SOURCE_DIR}")

target_compile_definitions(novac PRIVATE NOVA_HAVE_LIBFFI UNICODE _UNICODE)
if(WIN32)
    target_compile_definitions(novac PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

if(PLATFORM_LINK_DIRS)
    target_link_directories(novac PRIVATE ${PLATFORM_LINK_DIRS})
endif()

target_link_libraries(novac PRIVATE ${PLATFORM_LIBS})

# ════════════════════════════════════════════════════════════════════════════
#  nv+
# ════════════════════════════════════════════════════════════════════════════

add_executable(nvplus bin/nv+.cpp)

target_include_directories(nvplus PRIVATE
    src
    .
    ${PLATFORM_INCLUDE_DIRS}
)

target_compile_definitions(nvplus PRIVATE NOVA_HAVE_LIBFFI)

target_compile_definitions(nvplus PRIVATE NOVA_HAVE_LIBFFI UNICODE _UNICODE)
if(WIN32)
    target_compile_definitions(nvplus PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

if(PLATFORM_LINK_DIRS)
    target_link_directories(nvplus PRIVATE ${PLATFORM_LINK_DIRS})
endif()

if(WIN32)
    # ole32/oleaut32/uuid added for Std.Windows.COM, matching the novac target
    target_link_libraries(nvplus PRIVATE ws2_32 secur32 wininet ffi ole32 oleaut32 uuid user32 gdi32 comctl32 comdlg32)
else()
    target_link_libraries(nvplus PRIVATE ${PLATFORM_LIBS})
endif()

# output as nv+ not nvplus
set_target_properties(nvplus PROPERTIES OUTPUT_NAME "nv+")

# ════════════════════════════════════════════════════════════════════════════
#  native kits (optional):  cmake --build . --target kits
#  Same result as `novac init kits --all`, but through CMake. Each kit lands in kits/<name>/out/main.(so|dll).
#    -DNOVAC_SDL2_INCLUDE=/path/to/SDL2/include -DNOVAC_SDL2_LIBRARY=/path/to/libSDL2.so   (manual override)
# ════════════════════════════════════════════════════════════════════════════

add_custom_target(kits COMMENT "native kits")

function(novac_add_kit name)
    add_library(novac_kit_${name} MODULE EXCLUDE_FROM_ALL kits/${name}/main.cpp)
    target_compile_features(novac_kit_${name} PRIVATE cxx_std_20)
    target_include_directories(novac_kit_${name} PRIVATE src kits/${name})
    set_target_properties(novac_kit_${name} PROPERTIES
        PREFIX "" OUTPUT_NAME main CXX_VISIBILITY_PRESET hidden POSITION_INDEPENDENT_CODE ON
        LIBRARY_OUTPUT_DIRECTORY ${CMAKE_SOURCE_DIR}/kits/${name}/out
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_SOURCE_DIR}/kits/${name}/out)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        target_compile_options(novac_kit_${name} PRIVATE -fcoroutines)
    endif()
    if(APPLE)
        target_link_options(novac_kit_${name} PRIVATE -undefined dynamic_lookup)
    elseif(WIN32)
        target_link_libraries(novac_kit_${name} PRIVATE novac)   # novac exports its symbols (ENABLE_EXPORTS) -> import library
    endif()
    add_dependencies(kits novac_kit_${name})
endfunction()

# SDL (Std.SDL)
set(NOVAC_SDL2_INCLUDE "" CACHE PATH "SDL2 include dir (contains SDL.h)")
set(NOVAC_SDL2_LIBRARY "" CACHE FILEPATH "SDL2 library file")
set(_novac_sdl_ok FALSE)
if(NOVAC_SDL2_INCLUDE AND NOVAC_SDL2_LIBRARY)
    novac_add_kit(sdl)
    target_include_directories(novac_kit_sdl PRIVATE ${NOVAC_SDL2_INCLUDE})
    target_link_libraries(novac_kit_sdl PRIVATE ${NOVAC_SDL2_LIBRARY})
    set(_novac_sdl_ok TRUE)
else()
    find_package(SDL2 CONFIG QUIET)
    if(TARGET SDL2::SDL2)
        novac_add_kit(sdl)
        target_link_libraries(novac_kit_sdl PRIVATE SDL2::SDL2)
        set(_novac_sdl_ok TRUE)
    else()
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(NOVAC_SDL2 QUIET IMPORTED_TARGET sdl2)
            if(NOVAC_SDL2_FOUND)
                novac_add_kit(sdl)
                target_link_libraries(novac_kit_sdl PRIVATE PkgConfig::NOVAC_SDL2)
                set(_novac_sdl_ok TRUE)
            endif()
        endif()
    endif()
endif()

# Python (Std.Python)
find_package(Python3 QUIET COMPONENTS Interpreter Development.Embed)
if(Python3_Development.Embed_FOUND)
    novac_add_kit(python)
    target_link_libraries(novac_kit_python PRIVATE Python3::Python)
    set(_novac_py_ok TRUE)
else()
    set(_novac_py_ok FALSE)
endif()

# ════════════════════════════════════════════════════════════════════════════
#  install
# ════════════════════════════════════════════════════════════════════════════

install(TARGETS novac nvplus DESTINATION bin)

# ════════════════════════════════════════════════════════════════════════════
#  summary
# ════════════════════════════════════════════════════════════════════════════

message(STATUS "")
message(STATUS "novac build configuration:")
message(STATUS "  Platform : ${CMAKE_SYSTEM_NAME}")
message(STATUS "  Compiler : ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
message(STATUS "  Standard : C++${CMAKE_CXX_STANDARD}")
message(STATUS "  Targets  : novac, nv+")
message(STATUS "  Kits     : sdl=${_novac_sdl_ok} python=${_novac_py_ok}  (build with: --target kits, or `novac init kits --all`)")
message(STATUS "")