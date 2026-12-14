set(arch "${CMAKE_OSX_ARCHITECTURES}")
if(NOT arch)
    set(arch "${CMAKE_SYSTEM_PROCESSOR}")
endif()
if(NOT arch MATCHES "^(arm64|x86_64)$")
    message(FATAL_ERROR "Configure one build directory per architecture (arm64 or x86_64).")
endif()

set(algo "${PROJECT_SOURCE_DIR}/sdk/algo_core/src")
set(kit "${PROJECT_SOURCE_DIR}/sdk/clausewitz_kit/src")
if(NOT EXISTS "${algo}/bit_matrix.h" OR NOT EXISTS "${kit}/dual_end_lpt.h")
    message(FATAL_ERROR "Run git submodule update --init sdk/algo_core sdk/clausewitz_kit")
endif()

add_library(mac_options INTERFACE)
target_compile_features(mac_options INTERFACE cxx_std_20)
target_compile_options(mac_options INTERFACE -Wall -Wextra -fno-fast-math -ffp-contract=off)
target_include_directories(mac_options SYSTEM INTERFACE "${algo}" "${kit}")

# MSVC's intrin.h is only needed by these SDK translation units. In particular
# the runtime CPU check must never inherit AVX instructions from the fast path.
if(arch STREQUAL "x86_64")
    add_library(mac_scans STATIC
        "${algo}/text_scan_scalar.cpp" "${algo}/bitset_scan_scalar.cpp"
        "${algo}/parser_simd_avx2.cpp" "${algo}/var_simd_avx2.cpp")
    target_link_libraries(mac_scans PRIVATE mac_options)
    target_include_directories(mac_scans PRIVATE compat)
    set_source_files_properties("${algo}/text_scan_scalar.cpp" "${algo}/bitset_scan_scalar.cpp"
        PROPERTIES COMPILE_OPTIONS "-mxsave")
    set_source_files_properties("${algo}/parser_simd_avx2.cpp" "${algo}/var_simd_avx2.cpp"
        PROPERTIES COMPILE_OPTIONS "-mavx2;-mbmi;-mpopcnt")
endif()

add_library(mac_air STATIC air.cpp)
target_include_directories(mac_air PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(mac_air PUBLIC mac_options)

add_executable(hoi4_host host.cpp)
target_link_libraries(hoi4_host PRIVATE mac_options)
if(TARGET mac_scans)
    target_link_libraries(hoi4_host PRIVATE mac_scans)
endif()

if(arch STREQUAL "arm64")
    add_executable(hoi4_monitor monitor.cpp)
    target_link_libraries(hoi4_monitor PRIVATE mac_options)
    if(BUILD_TESTING)
        add_test(NAME counters COMMAND hoi4_monitor --self-test)
    endif()
endif()

add_library(mac_scenarios STATIC scenarios.cpp)
target_link_libraries(mac_scenarios PUBLIC mac_air)
add_executable(hoi4_air_bench bench.cpp)
target_link_libraries(hoi4_air_bench PRIVATE mac_scenarios)

if(BUILD_TESTING)
    find_package(Threads REQUIRED)
    find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
    add_test(NAME measure COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_measure.py")
    add_test(NAME runtime COMMAND "${Python3_EXECUTABLE}" -B -m unittest discover
        -s "${CMAKE_CURRENT_SOURCE_DIR}/runtime")
    add_executable(test_mac_sdk tests/sdk.cpp)
    target_link_libraries(test_mac_sdk PRIVATE mac_scenarios Threads::Threads)
    if(TARGET mac_scans)
        target_link_libraries(test_mac_sdk PRIVATE mac_scans)
    endif()
    add_executable(test_mac_air tests/air.cpp)
    target_link_libraries(test_mac_air PRIVATE mac_scenarios)
    add_test(NAME sdk COMMAND test_mac_sdk)
    add_test(NAME air COMMAND test_mac_air)
    add_test(NAME scenarios COMMAND hoi4_air_bench --check)
endif()

if(arch STREQUAL "arm64")
    enable_language(OBJCXX)
    set(CMAKE_OBJCXX_STANDARD 20)
    set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
    add_library(hoi4_reader STATIC warmup/reader.mm)
    target_include_directories(hoi4_reader PUBLIC warmup)
    target_compile_options(hoi4_reader PUBLIC -Wall -Wextra -fobjc-arc)
    target_link_libraries(hoi4_reader PUBLIC "-framework Foundation")
    if(BUILD_TESTING)
        add_executable(test_warmup tests/warmup.mm)
        target_link_libraries(test_warmup PRIVATE hoi4_reader)
        add_test(NAME warmup COMMAND test_warmup)
    endif()
    add_executable(hoi4_warmup MACOSX_BUNDLE warmup/menu.mm)
    set_target_properties(hoi4_warmup PROPERTIES OUTPUT_NAME "HOI4 Warmup"
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/warmup/Info.plist.in")
    target_link_libraries(hoi4_warmup PRIVATE hoi4_reader "-framework AppKit" "-framework ServiceManagement")
    add_custom_command(TARGET hoi4_warmup POST_BUILD
        COMMAND /usr/bin/codesign --force --sign - "$<TARGET_BUNDLE_DIR:hoi4_warmup>" VERBATIM)
endif()
