cmake_minimum_required(VERSION 3.20)
project(Hermit VERSION 0.1.0 LANGUAGES CXX)

option(HERMIT_BUILD_TESTS "Build Hermit's Google Test suite" OFF)

if(NOT WIN32 AND NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    message(FATAL_ERROR "Hermit currently supports Windows, Linux, and macOS platform adapters.")
endif()

if(MSVC)
    message(FATAL_ERROR "Use GCC or Clang with a GNU Make generator; Visual Studio/MSVC is not a supported toolchain.")
endif()

find_package(Boost REQUIRED COMPONENTS program_options url nowide stacktrace log process filesystem)

file(GLOB_RECURSE HERMIT_LIBRARY_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Hermit/*.cpp")
# The legacy app/network/string amalgamation files include other .cpp files; compile their units only once.
list(REMOVE_ITEM HERMIT_LIBRARY_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/Hermit/main.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Hermit/app.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Hermit/network.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Hermit/string.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Hermit/public_websocket_adapter.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Hermit/platform/windows/public_winhttp_adapter.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Hermit/platform/windows/process_control.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Hermit/platform/posix/public_curl_websocket_adapter.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Hermit/platform/posix/public_curl_adapter.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Hermit/platform/posix/process_control.cpp")

add_library(hermit_core STATIC ${HERMIT_LIBRARY_SOURCES})
if(WIN32)
    target_sources(hermit_core PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Hermit/platform/windows/public_winhttp_adapter.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/Hermit/platform/windows/public_websocket_adapter.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/Hermit/platform/windows/process_control.cpp")
else()
    find_package(CURL 7.86 REQUIRED)
    target_sources(hermit_core PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Hermit/platform/posix/public_curl_websocket_adapter.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/Hermit/platform/posix/public_curl_adapter.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/Hermit/platform/posix/process_control.cpp")
    target_link_libraries(hermit_core PUBLIC CURL::libcurl)
    if(APPLE)
        target_link_libraries(hermit_core PUBLIC proc)
    endif()
endif()
target_include_directories(hermit_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/Hermit" "${CMAKE_CURRENT_SOURCE_DIR}/third_party")
target_compile_features(hermit_core PUBLIC cxx_std_20)
target_link_libraries(hermit_core PUBLIC Boost::program_options Boost::url Boost::nowide Boost::stacktrace Boost::log Boost::process Boost::filesystem)
if(WIN32)
    target_link_libraries(hermit_core PUBLIC ntdll winhttp ws2_32 mswsock bcrypt)
endif()

add_executable(hermit Hermit/main.cpp)
target_link_libraries(hermit PRIVATE hermit_core)

if(HERMIT_BUILD_TESTS)
    enable_testing()
    find_package(GTest REQUIRED)

    add_library(hermit_test_main OBJECT EXCLUDE_FROM_ALL "${CMAKE_CURRENT_SOURCE_DIR}/test/test_main.cpp")
    target_include_directories(hermit_test_main PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Hermit" "${CMAKE_CURRENT_SOURCE_DIR}/third_party")
    target_compile_features(hermit_test_main PRIVATE cxx_std_20)
    target_link_libraries(hermit_test_main PRIVATE GTest::gtest)

    file(GLOB HERMIT_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/test/test_*.cpp")
    list(REMOVE_ITEM HERMIT_TEST_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/test/test_main.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/test/test_core.cpp")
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

    set(HERMIT_TEST_TARGETS)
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
        endif()
        target_include_directories(${test_target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Hermit" "${CMAKE_CURRENT_SOURCE_DIR}/test" "${CMAKE_CURRENT_SOURCE_DIR}/third_party")
        target_compile_features(${test_target} PRIVATE cxx_std_20)
        target_link_libraries(${test_target} PRIVATE hermit_core GTest::gtest GTest::gmock)
        add_test(NAME ${test_target} COMMAND ${test_target})
        set_tests_properties(${test_target} PROPERTIES TIMEOUT 300 WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        list(APPEND HERMIT_TEST_TARGETS ${test_target})
    endforeach()

    add_custom_target(hermit_tests DEPENDS ${HERMIT_TEST_TARGETS})
endif()



