cmake_minimum_required(VERSION 3.20)
project(LucidGameHost LANGUAGES C CXX)

find_package(LucidScript CONFIG REQUIRED)

add_executable(game_host game_host.c)
set_target_properties(game_host PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF
    LINKER_LANGUAGE CXX
)
target_link_libraries(game_host PRIVATE LucidScript::runtime)
if(MSVC)
    target_compile_definitions(game_host PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

# Compile gameplay.luc with the external CLI before running this smoke test.
enable_testing()
add_test(NAME game_host_smoke COMMAND game_host "${CMAKE_CURRENT_BINARY_DIR}/gameplay.lux")
