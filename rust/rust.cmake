# Rust (README "Rust"): rust/dodo_rs, a static library with a C ABI (rust/include/dodo_rs.h), built by cargo for this
# build's own target and linked into the player (nx_link_rust). NX_RUST=OFF, or no cargo: the player is built without
# it and uses the C++ it stands in for (every Rust function has its C++ twin, which stays). Included from
# CMakeLists.txt after NX_X86_LEVEL and NX_TESTS; links the player itself (_nx_rust_link_player, deferred).
#
#   NX_RUST         ON when cargo is found
#   NX_CARGO        the cargo program (rustup's ~/.cargo/bin is searched too)
#   NX_RUST_TARGET  the Rust target triple; empty: from the C++ target (Linux x86-64, Windows x64 MSVC/clang-cl or
#                   MinGW, macOS arm64, Android arm64-v8a)
#
# The code is built as the C++ beside it: x86-64 at NX_X86_LEVEL (target-cpu x86-64-v3, or x86-64-v2 for the compat
# player), macOS for the M1 and newer, Android at armv8.2-a with the crypto extensions (the runtime's -march).

# rustup's cargo first (its targets are the ones `rustup target add` installs), else any on the PATH.
set(_cargo_homes "")
foreach(_home "$ENV{CARGO_HOME}" "$ENV{HOME}/.cargo" "$ENV{USERPROFILE}/.cargo")
    if(_home AND NOT _home MATCHES "^/\\.cargo$|^\\.cargo$")  # (an unset variable: no "/bin" of the system)
        file(TO_CMAKE_PATH "${_home}/bin" _home)  # Windows: C:\Users\... with forward slashes
        list(APPEND _cargo_homes "${_home}")
    endif()
endforeach()
find_program(NX_CARGO cargo PATHS ${_cargo_homes} NO_DEFAULT_PATH)
find_program(NX_CARGO cargo)
if(NX_CARGO)
    set(_nx_rust_default ON)
else()
    set(_nx_rust_default OFF)
endif()
option(NX_RUST "Build the Rust pieces (rust/dodo_rs) into the player" ${_nx_rust_default})
set(NX_RUST_TARGET "" CACHE STRING "Rust target triple (empty: from the C++ target)")

# nx_link_rust(target): the Rust library linked into `target`, whose sources then see NX_HAVE_RUST (the hooks at the
# call sites). Does nothing without NX_RUST.
function(nx_link_rust target)
    if(TARGET dodo_rs)
        target_link_libraries(${target} PRIVATE dodo_rs)
        target_compile_definitions(${target} PRIVATE NX_HAVE_RUST)
    endif()
endfunction()

# NX_REQUIRE_RUST=1 in the environment (the release builds, .github/workflows/build.yml): no build without it.
if(NOT NX_RUST AND "$ENV{NX_REQUIRE_RUST}" STREQUAL "1")
    message(FATAL_ERROR "NX_REQUIRE_RUST=1 but NX_RUST is off (cargo: ${NX_CARGO})")
endif()
if(NOT NX_RUST)
    message(STATUS "Rust: off (NX_RUST=OFF or no cargo): the player uses the C++ paths only")
    return()
endif()
if(NOT NX_CARGO)
    message(FATAL_ERROR "NX_RUST=ON but cargo was not found (https://rustup.rs, or -DNX_CARGO=<path>)")
endif()

# The triple, from what the C++ is built for.
set(_rt "${NX_RUST_TARGET}")
string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" _proc)
if(CMAKE_OSX_ARCHITECTURES)
    string(TOLOWER "${CMAKE_OSX_ARCHITECTURES}" _proc)
endif()
if(_proc MATCHES "^(x86_64|amd64)$")
    set(_arch x86_64)
elseif(_proc MATCHES "^(aarch64|arm64|arm64-v8a)$")
    set(_arch aarch64)
else()
    set(_arch "${_proc}")
endif()
if(NOT _rt)
    if(ANDROID)
        if(NOT ANDROID_ABI STREQUAL "arm64-v8a")
            message(FATAL_ERROR "Rust: Android ${ANDROID_ABI} has no target here (arm64-v8a only); -DNX_RUST=OFF")
        endif()
        set(_rt aarch64-linux-android)
    elseif(APPLE)
        set(_rt ${_arch}-apple-darwin)
    elseif(WIN32)
        if(MSVC)  # cl and clang-cl: the MSVC ABI and C runtime (/MD), as the release's Windows build (build.yml)
            set(_rt ${_arch}-pc-windows-msvc)
        else()
            set(_rt ${_arch}-pc-windows-gnu)
        endif()
    else()
        set(_rt ${_arch}-unknown-linux-gnu)
    endif()
endif()

# What the code may use: the same CPU as the C++ beside it.
set(_rustflags "")
if(_rt MATCHES "^x86_64-(unknown-linux|pc-windows)")
    set(_rustflags "-Ctarget-cpu=x86-64-${NX_X86_LEVEL}")
elseif(_rt STREQUAL "aarch64-apple-darwin")
    set(_rustflags "-Ctarget-cpu=apple-m1")
elseif(_rt STREQUAL "aarch64-linux-android")
    set(_rustflags "-Ctarget-feature=+lse,+rdm,+crc,+aes,+sha2")  # -march=armv8.2-a+crypto (its v8.1 features, stable)
endif()

set(_dir "${CMAKE_BINARY_DIR}/rust")
if(_rt MATCHES "-windows-msvc$")
    set(_lib "${_dir}/${_rt}/release/dodo_rs.lib")
else()
    set(_lib "${_dir}/${_rt}/release/libdodo_rs.a")
endif()
set(_env "CARGO_TARGET_DIR=${_dir}" "RUSTFLAGS=${_rustflags}")
if(ANDROID)
    # The NDK's clang as the linker of anything cargo links for the phone (nothing for a static library, but a
    # dependency's tests or examples would be).
    string(TOUPPER "${_rt}" _rt_env)
    string(REPLACE "-" "_" _rt_env "${_rt_env}")
    set(_ndk_clang "${ANDROID_TOOLCHAIN_ROOT}/bin/${_rt}${ANDROID_PLATFORM_LEVEL}-clang")
    if(EXISTS "${_ndk_clang}")
        list(APPEND _env "CARGO_TARGET_${_rt_env}_LINKER=${_ndk_clang}")
    endif()
endif()

file(GLOB_RECURSE _rust_sources CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/rust/dodo_rs/src/*.rs")
add_custom_command(
    OUTPUT "${_lib}"
    COMMAND ${CMAKE_COMMAND} -E env ${_env}
            "${NX_CARGO}" build --release --locked --target ${_rt} -p dodo_rs
            --manifest-path "${CMAKE_SOURCE_DIR}/rust/Cargo.toml"
    DEPENDS ${_rust_sources} "${CMAKE_SOURCE_DIR}/rust/Cargo.toml" "${CMAKE_SOURCE_DIR}/rust/Cargo.lock"
            "${CMAKE_SOURCE_DIR}/rust/dodo_rs/Cargo.toml"
    COMMENT "cargo: dodo_rs for ${_rt} ${_rustflags}"
    USES_TERMINAL
    VERBATIM)
add_custom_target(dodo_rs_cargo DEPENDS "${_lib}")

# The player (${NX_GAME}, made further down CMakeLists.txt) linked with it once the whole file has been read.
function(_nx_rust_link_player)
    if(TARGET ${NX_GAME})
        nx_link_rust(${NX_GAME})
    endif()
endfunction()
cmake_language(DEFER CALL _nx_rust_link_player)

# What the Rust standard library needs from the system (cargo rustc -- --print native-static-libs).
if(_rt MATCHES "-windows-msvc$")
    set(_native kernel32 ntdll userenv ws2_32 dbghelp synchronization)
elseif(_rt MATCHES "-windows-gnu$")
    set(_native kernel32 ntdll userenv ws2_32 dbghelp synchronization)
elseif(_rt MATCHES "-android$")
    set(_native dl log m)
elseif(_rt MATCHES "-apple-darwin$")
    set(_native System m)
else()
    set(_native gcc_s util rt pthread m dl)
endif()

add_library(dodo_rs STATIC IMPORTED GLOBAL)
set_target_properties(dodo_rs PROPERTIES
    IMPORTED_LOCATION "${_lib}"
    INTERFACE_INCLUDE_DIRECTORIES "${CMAKE_SOURCE_DIR}/rust/include"
    INTERFACE_LINK_LIBRARIES "${_native}")
add_dependencies(dodo_rs dodo_rs_cargo)
message(STATUS "Rust: dodo_rs for ${_rt} (${_rustflags}) with ${NX_CARGO}")

if(NX_TESTS AND NOT ANDROID)
    enable_testing()
    # The C++ and the Rust side by side (tests/rust_compare.cpp): the same bytes from both on many synthetic inputs;
    # `rust_compare --bench` times them. The C++ is compiled here without NX_HAVE_RUST (its own paths) and with the
    # player's CPU flags, so that the timings compare what the player runs.
    add_executable(rust_compare tests/rust_compare.cpp runtime/src/nvn/nvn_tiling.cpp runtime/src/nvn/nvn_astc.cpp)
    target_include_directories(rust_compare PRIVATE runtime/src/nvn)
    target_link_libraries(rust_compare PRIVATE dodo_rs)
    if(_rt MATCHES "^x86_64-(unknown-linux|pc-windows)")
        if(MSVC AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
            target_compile_options(rust_compare PRIVATE /clang:-march=${NX_X86_MARCH})
        elseif(NOT MSVC)
            target_compile_options(rust_compare PRIVATE -march=${NX_X86_MARCH})
        endif()
    endif()
    if(NOT CMAKE_CROSSCOMPILING)
        add_test(NAME rust_compare COMMAND rust_compare --test)
        # The crate's own tests (cargo test), on this machine's target, in a target folder of their own.
        add_test(NAME rust_cargo_test COMMAND ${CMAKE_COMMAND} -E env "CARGO_TARGET_DIR=${_dir}/host-tests"
                 "${NX_CARGO}" test --locked --manifest-path "${CMAKE_SOURCE_DIR}/rust/Cargo.toml")
        set_tests_properties(rust_cargo_test PROPERTIES TIMEOUT 900)
    endif()
endif()
