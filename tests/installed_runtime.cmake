cmake_minimum_required(VERSION 3.20)

# Stage the package, move it, then use it from an independent build.
function(run)
    execute_process(COMMAND ${ARGV} COMMAND_ERROR_IS_FATAL ANY)
endfunction()

set(work "${lucid_build}/installed-runtime-test/${config}")
set(stage "${work}/stage")
set(prefix "${work}/relocated prefix")
set(source "${work}/consumer")
set(build "${work}/build")
file(REMOVE_RECURSE "${work}")
file(MAKE_DIRECTORY "${stage}" "${build}")

set(config_args)
if(NOT config STREQUAL "")
    list(APPEND config_args --config "${config}")
endif()
run("${CMAKE_COMMAND}" --install "${lucid_build}" --prefix "${stage}" ${config_args})
file(RENAME "${stage}" "${prefix}")
file(COPY "${example}/CMakeLists.txt" "${example}/game_host.c" "${example}/gameplay.luc"
    DESTINATION "${source}"
)

set(generator_args -G "${generator}")
if(generator_platform)
    list(APPEND generator_args -A "${generator_platform}")
endif()
if(generator_toolset)
    list(APPEND generator_args -T "${generator_toolset}")
endif()
if(generator_instance)
    list(APPEND generator_args "-DCMAKE_GENERATOR_INSTANCE=${generator_instance}")
endif()
set(tool_args)
if(toolchain)
    list(APPEND tool_args "-DCMAKE_TOOLCHAIN_FILE=${toolchain}")
endif()
if(NOT generator MATCHES "^Visual Studio|^Xcode")
    list(APPEND tool_args "-DCMAKE_C_COMPILER=${c_compiler}" "-DCMAKE_CXX_COMPILER=${cxx_compiler}")
    if(make_program)
        list(APPEND tool_args "-DCMAKE_MAKE_PROGRAM=${make_program}")
    endif()
endif()
if(msvc_runtime)
    list(APPEND tool_args "-DCMAKE_MSVC_RUNTIME_LIBRARY=${msvc_runtime}")
endif()
run("${CMAKE_COMMAND}" -S "${source}" -B "${build}" ${generator_args} ${tool_args}
    "-DCMAKE_BUILD_TYPE=${build_type}" "-DCMAKE_PREFIX_PATH=${prefix}"
    -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF)

# Do not let an unrelated system installation satisfy this test.
file(STRINGS "${build}/CMakeCache.txt" package_dir REGEX "^LucidScript_DIR:PATH=")
string(REGEX REPLACE "^LucidScript_DIR:PATH=" "" package_dir "${package_dir}")
cmake_path(IS_PREFIX prefix "${package_dir}" NORMALIZE using_staged_package)
if(NOT using_staged_package)
    message(FATAL_ERROR "Expected LucidScript under ${prefix}, found ${package_dir}")
endif()

run("${lucid}" build "${source}/gameplay.luc" -o "${build}/gameplay.lux")
run("${CMAKE_COMMAND}" --build "${build}" ${config_args})

set(ctest_config)
if(config_args)
    set(ctest_config -C "${config}")
endif()
execute_process(
    COMMAND "${ctest}" --test-dir "${build}" ${ctest_config}
            --verbose --no-tests=error
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output
)
message("${output}")
if(NOT result STREQUAL "0" OR
   NOT output MATCHES "frame 1: score 10" OR
   NOT output MATCHES "frame 2: score 25")
    message(FATAL_ERROR "Installed game host did not complete both frames")
endif()
