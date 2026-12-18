cmake_minimum_required(VERSION 3.20)

project(LucidScript VERSION 1.0.0 LANGUAGES C CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

function(lucid_set_warnings target)
    if (MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endfunction()

# Module format, validation, and hashing shared by the compiler and runtime.
add_library(lucid_format STATIC
    src/module.cpp
    src/module_io.cpp
    src/hash.cpp
)
target_include_directories(lucid_format PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
lucid_set_warnings(lucid_format)

# Embeddable runtime with the stable C API. No compiler dependency.
add_library(lucid_runtime STATIC
    src/vm.cpp
    src/runtime.cpp
    src/manifest.cpp
    src/snapshot_codec.cpp
    src/c_api_core.cpp
    src/c_api_instance.cpp
    src/c_api_call.cpp
    src/c_api_snapshot.cpp
    src/c_api_view_debug.cpp
)
target_include_directories(lucid_runtime PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)
target_include_directories(lucid_runtime PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(lucid_runtime PRIVATE lucid_format)
add_library(LucidScript::runtime ALIAS lucid_runtime)
set_target_properties(lucid_runtime PROPERTIES EXPORT_NAME runtime)
set_target_properties(lucid_format PROPERTIES EXPORT_NAME format)
lucid_set_warnings(lucid_runtime)

# Static runtime package: format is a transitive link dependency, not a public API.
set(lucid_cmake_install_dir "${CMAKE_INSTALL_LIBDIR}/cmake/LucidScript")
configure_package_config_file(
    cmake/LucidScriptConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/LucidScriptConfig.cmake"
    INSTALL_DESTINATION "${lucid_cmake_install_dir}"
)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/LucidScriptConfigVersion.cmake"
    VERSION "${PROJECT_VERSION}"
    COMPATIBILITY ExactVersion
)
install(TARGETS lucid_runtime lucid_format EXPORT LucidScriptTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
)
install(FILES include/lucid/lucid.h DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/lucid")
install(EXPORT LucidScriptTargets NAMESPACE LucidScript::
    DESTINATION "${lucid_cmake_install_dir}"
)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/LucidScriptConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/LucidScriptConfigVersion.cmake"
    DESTINATION "${lucid_cmake_install_dir}"
)

# LucidScript compiler front end and bytecode compiler.
add_library(lucid_compiler STATIC
    src/lexer.cpp
    src/parser.cpp
    src/compiler.cpp
    src/lsp.cpp
)
target_include_directories(lucid_compiler PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_include_directories(lucid_compiler PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(lucid_compiler PRIVATE lucid_format)
lucid_set_warnings(lucid_compiler)

# Command-line compiler and tooling entry point.
add_executable(lucid
    src/main.cpp
)
target_include_directories(lucid PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(lucid PRIVATE lucid_compiler lucid_runtime lucid_format)
lucid_set_warnings(lucid)

# Generic reference host. Links only the public runtime library and C API header.
add_executable(lucid_refhost
    src/refhost.cpp
)
target_include_directories(lucid_refhost PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(lucid_refhost PRIVATE lucid_runtime)
lucid_set_warnings(lucid_refhost)

enable_testing()

function(lucid_add_cpp_test name)
    add_executable(${name} tests/${name}.cpp)
    target_include_directories(${name} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/src
    )
    target_link_libraries(${name} PRIVATE lucid_compiler lucid_runtime lucid_format)
    lucid_set_warnings(${name})
    add_test(NAME ${name} COMMAND ${name})
endfunction()

lucid_add_cpp_test(compiler_tests)
lucid_add_cpp_test(syntax_tests)
lucid_add_cpp_test(runtime_tests)
lucid_add_cpp_test(value_tests)
lucid_add_cpp_test(module_tests)
lucid_add_cpp_test(snapshot_tests)
lucid_add_cpp_test(limit_tests)

add_executable(tool_tests tests/tool_tests.cpp)
target_include_directories(tool_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(tool_tests PRIVATE lucid_compiler lucid_runtime lucid_format)
lucid_set_warnings(tool_tests)
add_test(NAME tool_tests
    COMMAND tool_tests $<TARGET_FILE:lucid> $<TARGET_FILE:lucid_refhost>
)

# C11 host smoke test uses only the public header. It needs a compiled fixture.
add_executable(c_api_smoke tests/c_api_smoke.c)
target_include_directories(c_api_smoke PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(c_api_smoke PRIVATE lucid_runtime)
set_target_properties(c_api_smoke PROPERTIES LINKER_LANGUAGE CXX)
lucid_set_warnings(c_api_smoke)

add_test(NAME fixture_build_smoke
    COMMAND lucid build ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/smoke.luc
            -o ${CMAKE_CURRENT_BINARY_DIR}/smoke.lux
)
set_tests_properties(fixture_build_smoke PROPERTIES FIXTURES_SETUP smoke_lux)

add_test(NAME c_api_smoke
    COMMAND c_api_smoke ${CMAKE_CURRENT_BINARY_DIR}/smoke.lux
)
set_tests_properties(c_api_smoke PROPERTIES FIXTURES_REQUIRED smoke_lux)

if(NOT CMAKE_CROSSCOMPILING)
    add_test(NAME installed_runtime
        COMMAND "${CMAKE_COMMAND}"
            "-Dlucid_build=${CMAKE_CURRENT_BINARY_DIR}"
            "-Dlucid=$<TARGET_FILE:lucid>"
            "-Dexample=${CMAKE_CURRENT_SOURCE_DIR}/examples/game_host"
            "-Dctest=${CMAKE_CTEST_COMMAND}"
            "-Dconfig=$<CONFIG>"
            "-Dbuild_type=${CMAKE_BUILD_TYPE}"
            "-Dgenerator=${CMAKE_GENERATOR}"
            "-Dgenerator_platform=${CMAKE_GENERATOR_PLATFORM}"
            "-Dgenerator_toolset=${CMAKE_GENERATOR_TOOLSET}"
            "-Dgenerator_instance=${CMAKE_GENERATOR_INSTANCE}"
            "-Dtoolchain=${CMAKE_TOOLCHAIN_FILE}"
            "-Dc_compiler=${CMAKE_C_COMPILER}"
            "-Dcxx_compiler=${CMAKE_CXX_COMPILER}"
            "-Dmake_program=${CMAKE_MAKE_PROGRAM}"
            "-Dmsvc_runtime=${CMAKE_MSVC_RUNTIME_LIBRARY}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/installed_runtime.cmake"
    )
endif()
