cmake_minimum_required(VERSION 3.20)
project(Hermit VERSION 0.1.0 LANGUAGES CXX)

option(HERMIT_BUILD_TESTS "Build Hermit's Google Test suite" OFF)
option(HERMIT_BUILD_SHARED "Build the loadable Hermit library" ON)
option(HERMIT_STRIP_RELEASE "Strip release executable and DLL symbols" ON)

if(NOT WIN32 AND NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    message(FATAL_ERROR "Hermit currently supports Windows, Linux, and macOS platform adapters.")
endif()

if(MSVC)
    message(FATAL_ERROR "Use GCC or Clang with a GNU Make generator; Visual Studio/MSVC is not a supported toolchain.")
endif()

find_package(Boost REQUIRED COMPONENTS program_options url nowide log filesystem)

file(GLOB_RECURSE HERMIT_LIBRARY_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Hermit/*.cpp")
# Compile executable and platform-specific sources only through their explicit targets.
list(REMOVE_ITEM HERMIT_LIBRARY_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/Hermit/main.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Hermit/platform/windows/public_winhttp_adapter.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Hermit/platform/posix/public_curl_websocket_adapter.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Hermit/platform/posix/public_curl_adapter.cpp")

add_library(hermit_core STATIC ${HERMIT_LIBRARY_SOURCES})
if(NOT WIN32)
    set_target_properties(hermit_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()
if(WIN32)
    target_sources(hermit_core PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Hermit/platform/windows/public_winhttp_adapter.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/Hermit/platform/windows/public_websocket_adapter.cpp")
else()
    find_package(CURL 7.86 REQUIRED)
    target_sources(hermit_core PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Hermit/platform/posix/public_curl_websocket_adapter.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/Hermit/platform/posix/public_curl_adapter.cpp")
    target_link_libraries(hermit_core PUBLIC CURL::libcurl)
endif()
target_include_directories(hermit_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/Hermit" "${CMAKE_CURRENT_SOURCE_DIR}/third_party")
target_compile_features(hermit_core PUBLIC cxx_std_20)
target_link_libraries(hermit_core PUBLIC Boost::program_options Boost::url Boost::nowide Boost::log Boost::filesystem)
if(WIN32)
    target_link_libraries(hermit_core PUBLIC ntdll winhttp ws2_32 mswsock bcrypt)
endif()

add_executable(hermit Hermit/main.cpp)
target_link_libraries(hermit PRIVATE hermit_core)
if(WIN32)
    enable_language(RC)
    target_sources(hermit PRIVATE Hermit/platform/windows/hermit.rc)
    target_include_directories(hermit PRIVATE "$<$<COMPILE_LANGUAGE:RC>:${CMAKE_CURRENT_SOURCE_DIR}/assets/branding>")
    set_property(SOURCE Hermit/platform/windows/hermit.rc APPEND PROPERTY
        OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/branding/hermit-app.ico")
endif()
if(WIN32 AND MINGW AND HERMIT_STRIP_RELEASE)
    target_link_options(hermit PRIVATE "$<$<CONFIG:Release>:-s>")
endif()

include(GNUInstallDirs)
install(TARGETS hermit RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES docs/TUTORIAL.md docs/WORKFLOW_TUTORIAL.md docs/MEDIA_WORKFLOW_TUTORIAL.md docs/SPECIFICATION.md
    DESTINATION "${CMAKE_INSTALL_DATADIR}/Hermit/docs")

if(HERMIT_BUILD_SHARED)
    add_library(hermit_shared SHARED library/hermit_library.cpp library/operation_dispatch.cpp)
    add_library(hermit::library ALIAS hermit_shared)
    set_target_properties(hermit_shared PROPERTIES OUTPUT_NAME hermit_library PREFIX "")
    target_link_libraries(hermit_shared PRIVATE hermit_core)
    if(WIN32 AND MINGW AND HERMIT_STRIP_RELEASE)
        target_link_options(hermit_shared PRIVATE "$<$<CONFIG:Release>:-s>")
    endif()
    target_include_directories(hermit_shared PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/library/include")
    target_compile_features(hermit_shared PRIVATE cxx_std_20)
    include(GNUInstallDirs)
    if(WIN32)
        set(HERMIT_LIBRARY_INSTALL_DIR "${CMAKE_INSTALL_BINDIR}")
    else()
        set(HERMIT_LIBRARY_INSTALL_DIR "${CMAKE_INSTALL_LIBDIR}")
    endif()
    add_library(hermit_cpp INTERFACE)
    add_library(hermit::cpp ALIAS hermit_cpp)
    set_target_properties(hermit_cpp PROPERTIES EXPORT_NAME cpp)
    set_target_properties(hermit_shared PROPERTIES EXPORT_NAME library)
    target_compile_features(hermit_cpp INTERFACE cxx_std_20)
    target_include_directories(hermit_cpp INTERFACE
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/library/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
    target_link_libraries(hermit_cpp INTERFACE Boost::filesystem)
    include(CMakePackageConfigHelpers)
    configure_package_config_file(library/HermitConfig.cmake.in
        "${CMAKE_CURRENT_BINARY_DIR}/HermitConfig.cmake"
        INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/Hermit")
    write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/HermitConfigVersion.cmake"
        VERSION ${PROJECT_VERSION} COMPATIBILITY SameMajorVersion)
    install(TARGETS hermit_shared hermit_cpp EXPORT HermitTargets
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
    install(DIRECTORY library/include/hermit DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
    install(DIRECTORY library/contracts DESTINATION "${CMAKE_INSTALL_DATADIR}/Hermit")
    install(FILES library/SDK_GUIDE.md library/validate.cjs DESTINATION "${CMAKE_INSTALL_DATADIR}/Hermit")
    install(FILES library/examples/requests.jsonl library/examples/invalid-requests.jsonl
        DESTINATION "${CMAKE_INSTALL_DATADIR}/Hermit/examples")
    install(FILES library/examples/CMakeLists.txt library/examples/abi_example.c library/examples/main.cpp
        library/examples/execute.cpp library/examples/stream.cpp library/examples/websocket.cpp library/examples/repeated_models.cpp
        library/examples/example_errors.hpp library/examples/validate_request.cjs library/examples/discover_operations.cjs DESTINATION "${CMAKE_INSTALL_DATADIR}/Hermit/examples")
    install(DIRECTORY library/reference DESTINATION "${CMAKE_INSTALL_DATADIR}/Hermit")
    install(FILES LICENSE THIRD_PARTY_NOTICES.md
        DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/Hermit")
    install(DIRECTORY LICENSES
        DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/Hermit")
    install(EXPORT HermitTargets NAMESPACE hermit:: DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/Hermit")
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/HermitConfig.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/HermitConfigVersion.cmake"
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/Hermit")
endif()

add_executable(hermit_backend_replay EXCLUDE_FROM_ALL tools/backend_replay.cpp)
target_link_libraries(hermit_backend_replay PRIVATE hermit_core)
add_executable(hermit_performance_benchmark EXCLUDE_FROM_ALL tools/performance_benchmark.cpp)
target_link_libraries(hermit_performance_benchmark PRIVATE hermit_core)

if(HERMIT_BUILD_TESTS)
    enable_language(C)
    find_program(HERMIT_NODE_EXECUTABLE NAMES node)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    add_library(hermit_abi_example OBJECT library/examples/abi_example.c test/abi_layout.c)
    target_include_directories(hermit_abi_example PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/library/include")
    target_compile_features(hermit_abi_example PRIVATE c_std_11)
    enable_testing()
    if(Python3_Interpreter_FOUND)
        add_test(NAME hermit_live_evidence_checks
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/test-live-evidence-groups.py")
        add_test(NAME hermit_live_gap_checks
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/test-live-operation-gaps.py")
        add_test(NAME hermit_live_probe_case_checks
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/test-live-probe-cases.py")
        add_test(NAME hermit_api_inventory_tests
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/check-api-test-execution-list.py"
                "${CMAKE_CURRENT_BINARY_DIR}/api-inventory-tests-$<CONFIG>.txt" --run)
        set_tests_properties(hermit_api_inventory_tests PROPERTIES TIMEOUT 600)
        add_test(NAME hermit_openapi_inventory_checks
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/test-openapi-inventory.py")
        add_test(NAME hermit_comfy_inventory_checks
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/test-comfy-source-inventory.py")
        add_test(NAME hermit_ollama_inventory_checks
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/test-ollama-source-inventory.py")
          add_test(NAME hermit_style_bert_inventory_checks
              COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/test-style-bert-source-inventory.py")
          add_test(NAME hermit_textgen_inventory_checks
              COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/test-textgen-source-inventory.py")
    endif()
    if(HERMIT_NODE_EXECUTABLE)
        add_test(NAME hermit_sdk_example_inventory
            COMMAND "${HERMIT_NODE_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/generate_sdk_examples.cjs" --check)
        add_test(NAME hermit_sdk_contracts
            COMMAND "${HERMIT_NODE_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/check_dll_documentation.cjs")
    endif()
    find_package(GTest REQUIRED)

    if(HERMIT_BUILD_SHARED)
        add_executable(hermit_test_library EXCLUDE_FROM_ALL test/test_library.cpp)
        target_include_directories(hermit_test_library PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/library/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/test" "${CMAKE_CURRENT_SOURCE_DIR}/third_party")
        target_compile_features(hermit_test_library PRIVATE cxx_std_20)
        target_link_libraries(hermit_test_library PRIVATE hermit_cpp GTest::gtest GTest::gmock)
        if(WIN32)
            target_link_libraries(hermit_test_library PRIVATE ws2_32 mswsock)
        endif()
        add_dependencies(hermit_test_library hermit_shared)
        add_test(NAME hermit_test_library COMMAND hermit_test_library
            "$<TARGET_FILE:hermit_shared>")
        set_tests_properties(hermit_test_library PROPERTIES TIMEOUT 60)
        list(APPEND HERMIT_TEST_TARGETS hermit_test_library)
        configure_file(library/test_package.cmake.in "${CMAKE_CURRENT_BINARY_DIR}/test_library_package.cmake" @ONLY)
        add_test(NAME hermit_library_package
            COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_BINARY_DIR}/test_library_package.cmake")
        set_tests_properties(hermit_library_package PROPERTIES TIMEOUT 180)
    endif()

    add_library(hermit_test_main OBJECT EXCLUDE_FROM_ALL "${CMAKE_CURRENT_SOURCE_DIR}/test/test_main.cpp")
    target_include_directories(hermit_test_main PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Hermit" "${CMAKE_CURRENT_SOURCE_DIR}/third_party")
    target_compile_features(hermit_test_main PRIVATE cxx_std_20)
    target_link_libraries(hermit_test_main PRIVATE GTest::gtest)

    file(GLOB HERMIT_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/test/test_*.cpp")
    list(REMOVE_ITEM HERMIT_TEST_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/test/test_main.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test/test_core.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/test/test_library.cpp")
    list(APPEND HERMIT_TEST_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/test/test_core.cpp")

    file(GLOB HERMIT_CORE_CLI_TEST_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/test/core/cli*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test/core/config.cpp")
    file(GLOB HERMIT_CORE_FOUNDATION_TEST_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/test/core/foundation_*.cpp")
    file(GLOB HERMIT_CORE_RUNTIME_TEST_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/test/core/*_api.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test/core/text_media.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test/core/runtime.cpp")
    list(REMOVE_ITEM HERMIT_CORE_RUNTIME_TEST_SOURCES ${HERMIT_CORE_CLI_TEST_SOURCES})

    # Preserve the shared-library test target registered above.
    foreach(test_source IN LISTS HERMIT_TEST_SOURCES)
        get_filename_component(test_name "${test_source}" NAME_WE)
        string(REGEX REPLACE "^test_" "" test_module "${test_name}")
        set(test_target "hermit_test_${test_module}")
        if(test_module STREQUAL "core")
            add_executable(${test_target} EXCLUDE_FROM_ALL
                "${test_source}" ${HERMIT_CORE_FOUNDATION_TEST_SOURCES} $<TARGET_OBJECTS:hermit_test_main>)
            add_executable(hermit_test_core_cli EXCLUDE_FROM_ALL
                ${HERMIT_CORE_CLI_TEST_SOURCES} $<TARGET_OBJECTS:hermit_test_main>)
            add_executable(hermit_test_core_runtime EXCLUDE_FROM_ALL
                ${HERMIT_CORE_RUNTIME_TEST_SOURCES} $<TARGET_OBJECTS:hermit_test_main>)
            foreach(core_target IN ITEMS hermit_test_core_cli hermit_test_core_runtime)
                target_include_directories(${core_target} PRIVATE
                    "${CMAKE_CURRENT_SOURCE_DIR}/Hermit"
                    "${CMAKE_CURRENT_SOURCE_DIR}/test"
                    "${CMAKE_CURRENT_SOURCE_DIR}/third_party")
                target_compile_features(${core_target} PRIVATE cxx_std_20)
                target_link_libraries(${core_target} PRIVATE hermit_core GTest::gtest GTest::gmock)
                add_test(NAME ${core_target} COMMAND ${core_target})
                set_tests_properties(${core_target} PROPERTIES TIMEOUT 300 WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
                list(APPEND HERMIT_TEST_TARGETS ${core_target})
            endforeach()
        else()
            add_executable(${test_target} EXCLUDE_FROM_ALL "${test_source}" $<TARGET_OBJECTS:hermit_test_main>)
            if(test_module STREQUAL "llm_backend")
                file(GLOB HERMIT_LLM_BACKEND_TEST_SOURCES CONFIGURE_DEPENDS
                    "${CMAKE_CURRENT_SOURCE_DIR}/test/llm_backend/*.cpp")
                target_sources(${test_target} PRIVATE ${HERMIT_LLM_BACKEND_TEST_SOURCES})
            endif()
            if(test_module STREQUAL "public_api")
                target_sources(${test_target} PRIVATE test/public_api_websocket_fragments.cpp)
            endif()
        endif()
        target_include_directories(${test_target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Hermit" "${CMAKE_CURRENT_SOURCE_DIR}/test" "${CMAKE_CURRENT_SOURCE_DIR}/third_party")
        target_compile_features(${test_target} PRIVATE cxx_std_20)
        if(test_module STREQUAL "adapter_prototype")
            # The prototype exercises shared header contracts without building the production core.
            target_link_libraries(${test_target} PRIVATE GTest::gtest GTest::gmock)
        else()
            target_link_libraries(${test_target} PRIVATE hermit_core GTest::gtest GTest::gmock)
        endif()
        add_test(NAME ${test_target} COMMAND ${test_target})
        set_tests_properties(${test_target} PROPERTIES TIMEOUT 300 WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        list(APPEND HERMIT_TEST_TARGETS ${test_target})
    endforeach()

    # Each CTest process gets its own writable working and temporary directories.
    # Tests use fixed filenames within these directories.
    foreach(test_target IN LISTS HERMIT_TEST_TARGETS)
        set(test_workspace "${CMAKE_CURRENT_BINARY_DIR}/test-work/${test_target}")
        file(MAKE_DIRECTORY "${test_workspace}/tmp")
        set_tests_properties(${test_target} PROPERTIES
            WORKING_DIRECTORY "${test_workspace}"
            ENVIRONMENT "TMP=${test_workspace}/tmp;TEMP=${test_workspace}/tmp;TMPDIR=${test_workspace}/tmp")
    endforeach()

    set(inventory_test_executables "")
    foreach(test_target IN LISTS HERMIT_TEST_TARGETS)
        if(NOT test_target STREQUAL "hermit_test_library")
            string(APPEND inventory_test_executables "$<TARGET_FILE:${test_target}>\n")
        endif()
    endforeach()
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/api-inventory-tests-$<CONFIG>.txt"
        CONTENT "${inventory_test_executables}")

    add_custom_target(hermit_tests DEPENDS ${HERMIT_TEST_TARGETS})
    add_dependencies(hermit_tests hermit_abi_example hermit)
endif()



