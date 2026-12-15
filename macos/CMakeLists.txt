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

add_library(mac_routes STATIC routes.cpp)
target_include_directories(mac_routes PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(mac_routes PUBLIC mac_options)
add_executable(hoi4_rail_bench route_bench.cpp)
target_link_libraries(hoi4_rail_bench PRIVATE mac_routes)
if(BUILD_TESTING)
    add_executable(test_mac_routes tests/routes.cpp)
    target_link_libraries(test_mac_routes PRIVATE mac_routes)
    add_test(NAME routes COMMAND test_mac_routes)
    add_test(NAME railway_inputs COMMAND hoi4_rail_bench --check)
endif()

add_library(mac_naval STATIC naval.cpp)
target_include_directories(mac_naval PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(mac_naval PUBLIC mac_options)
if(BUILD_TESTING)
    add_executable(test_mac_naval tests/naval.cpp)
    target_link_libraries(test_mac_naval PRIVATE mac_naval mac_scenarios)
    add_test(NAME naval COMMAND test_mac_naval)
endif()
add_executable(hoi4_naval_bench naval_bench.cpp)
target_link_libraries(hoi4_naval_bench PRIVATE mac_naval mac_scenarios)

# Host-facing C ABI. Only the entry point is public, including when the SDK
# archives contain symbols built with default visibility.
add_library(hoi4_compute SHARED native/compute.cpp)
target_link_libraries(hoi4_compute PRIVATE mac_air mac_routes mac_naval)
target_include_directories(hoi4_compute PUBLIC native)
set_target_properties(hoi4_compute PROPERTIES CXX_VISIBILITY_PRESET hidden)
target_link_options(hoi4_compute PRIVATE "LINKER:-exported_symbol,_hpa_get_api")
if(BUILD_TESTING)
    add_executable(test_compute_host tests/compute_host.c)
    target_compile_features(test_compute_host PRIVATE c_std_11)
    target_compile_options(test_compute_host PRIVATE -Wall -Wextra)
    target_include_directories(test_compute_host PRIVATE native)
    target_link_libraries(test_compute_host PRIVATE ${CMAKE_DL_LIBS})
    add_dependencies(test_compute_host hoi4_compute)
    add_test(NAME native_host COMMAND test_compute_host "$<TARGET_FILE:hoi4_compute>")

    add_executable(test_compute_scenarios tests/compute_scenarios.cpp)
    target_link_libraries(test_compute_scenarios PRIVATE hoi4_compute mac_scenarios Threads::Threads)
    add_test(NAME native_scenarios COMMAND test_compute_scenarios)

    add_executable(test_compute_capacity tests/compute_capacity.cpp)
    target_link_libraries(test_compute_capacity PRIVATE hoi4_compute mac_options)
    add_test(NAME native_capacity COMMAND test_compute_capacity)
endif()

# This loader belongs to the opt-in host. It has no link-time dependency on
# the compute dylib and can fall back cleanly if the package is incomplete.
add_library(mac_air_loader STATIC native/air_loader.cpp)
target_include_directories(mac_air_loader PUBLIC native)
target_link_libraries(mac_air_loader PRIVATE mac_options ${CMAKE_DL_LIBS})
set_target_properties(mac_air_loader PROPERTIES CXX_VISIBILITY_PRESET hidden)

add_library(hoi4_air_adapter SHARED native/air_adapter.cpp)
target_include_directories(hoi4_air_adapter PUBLIC native)
target_link_libraries(hoi4_air_adapter PRIVATE mac_options mac_air_loader)
set_target_properties(hoi4_air_adapter PROPERTIES CXX_VISIBILITY_PRESET hidden)
target_link_options(hoi4_air_adapter PRIVATE "LINKER:-exported_symbol,_hpa_get_air_adapter")
add_dependencies(hoi4_air_adapter hoi4_compute)

add_library(mac_air_snapshot STATIC native/air_snapshot.cpp)
target_include_directories(mac_air_snapshot PUBLIC native)
target_compile_features(mac_air_snapshot PUBLIC cxx_std_20)
target_link_libraries(mac_air_snapshot PRIVATE mac_options)

add_executable(hoi4_air_adapter_bench EXCLUDE_FROM_ALL air_adapter_bench.cpp)
target_link_libraries(hoi4_air_adapter_bench PRIVATE mac_air_snapshot hoi4_air_adapter mac_scenarios)

if(BUILD_TESTING)
    add_library(bad_compute SHARED tests/bad_compute.c)
    target_include_directories(bad_compute PRIVATE native)
    add_executable(test_air_loader tests/air_loader.cpp)
    target_link_libraries(test_air_loader PRIVATE mac_air_loader mac_options)
    add_dependencies(test_air_loader hoi4_compute bad_compute)
    add_test(NAME native_loader COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/air_loader.py" "$<TARGET_FILE:test_air_loader>"
        "$<TARGET_FILE:hoi4_compute>" "$<TARGET_FILE:bad_compute>"
        "$<TARGET_FILE:test_adapter_host>" "$<TARGET_FILE:hoi4_air_adapter>")

    add_executable(test_adapter_host tests/adapter_host.c)
    target_compile_features(test_adapter_host PRIVATE c_std_11)
    target_compile_options(test_adapter_host PRIVATE -Wall -Wextra)
    target_include_directories(test_adapter_host PRIVATE native)
    target_link_libraries(test_adapter_host PRIVATE ${CMAKE_DL_LIBS})
    add_dependencies(test_adapter_host hoi4_air_adapter)
    add_dependencies(test_air_loader test_adapter_host)
    add_test(NAME native_adapter COMMAND test_adapter_host "$<TARGET_FILE:hoi4_air_adapter>")

    add_executable(test_air_parallel tests/air_parallel.cpp)
    target_link_libraries(test_air_parallel PRIVATE mac_air_snapshot hoi4_air_adapter
        mac_scenarios Threads::Threads)
    set_target_properties(test_air_parallel PROPERTIES BUILD_WITH_INSTALL_RPATH TRUE
        INSTALL_RPATH "@loader_path")
    add_test(NAME native_parallel COMMAND test_air_parallel)
    set_tests_properties(native_parallel PROPERTIES TIMEOUT 90)
endif()

# Independent of the real-time ABI. Output is standard game script text.
add_executable(hoi4_state_compiler native/state_compiler.cpp)
target_link_libraries(hoi4_state_compiler PRIVATE mac_options)
if(BUILD_TESTING)
    add_test(NAME state_compiler COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/state_compiler.py" "$<TARGET_FILE:hoi4_state_compiler>")
endif()
