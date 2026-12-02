file(GLOB_RECURSE ENGINE_SOURCES CONFIGURE_DEPENDS src/*.c)
find_package(Threads REQUIRED)

# The engine is built two ways from the same sources:
#   engine         a static library: linked into a shipped game, one self-contained program
#   engine_shared  a shared library: the editor and the game module it loads both use this
#                  ONE copy, so they share the engine's state (shaders, the loaded terrain...)
function(engine_target name kind)
    add_library(${name} ${kind} ${ENGINE_SOURCES})
    target_include_directories(${name} PUBLIC include)
    target_include_directories(${name} PUBLIC src/third_party/cjson)
    target_link_libraries(${name} PUBLIC raylib Threads::Threads)   # jobs.c, thread.c
    if(WIN32)
        target_link_libraries(${name} PUBLIC ws2_32)
    else()
        target_link_libraries(${name} PUBLIC m)
    endif()
    if(MSVC)
        target_compile_options(${name} PRIVATE /W4)
    else()
        target_compile_options(${name} PRIVATE -Wall -Wextra)
    endif()
endfunction()

engine_target(engine STATIC)
engine_target(engine_shared SHARED)
set_target_properties(engine_shared PROPERTIES OUTPUT_NAME lbengine WINDOWS_EXPORT_ALL_SYMBOLS ON)
