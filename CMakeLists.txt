cmake_minimum_required(VERSION 3.20)
project(LastBreath C)

# Last Breath Engine and its editor. Builds on its own, or inside a game's build
# (add_subdirectory) where the game adds its own targets next to these.
if (CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
    set(LB_TOP_LEVEL ON)
else()
    set(LB_TOP_LEVEL OFF)
endif()
option(LB_BUILD_EDITOR "Build the Last Breath Editor (lbeditor)" ON)
option(LB_BUILD_TESTS  "Build the engine tests"                  ON)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
if (LB_TOP_LEVEL)
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
endif()

find_package(raylib QUIET)
if (NOT raylib_FOUND)
    include(FetchContent)
    FetchContent_Declare(raylib
        GIT_REPOSITORY https://github.com/raysan5/raylib.git
        GIT_TAG 5.5)
    set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(BUILD_SHARED_LIBS ON CACHE BOOL "" FORCE)    # one raylib shared by editor, engine and game module
    FetchContent_MakeAvailable(raylib)
endif()

# Built at build/engine and build/editor whether this is the top project or not,
# so tools and docs can name one place.
add_subdirectory(engine ${CMAKE_BINARY_DIR}/engine)
if (LB_BUILD_TESTS)
    enable_testing()
    add_subdirectory(engine/tests ${CMAKE_BINARY_DIR}/engine/tests)
endif()
if (LB_BUILD_EDITOR)
    add_subdirectory(editor ${CMAKE_BINARY_DIR}/editor)
endif()
