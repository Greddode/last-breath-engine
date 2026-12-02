# Last Breath Editor: the engine's own editing application. It uses only the engine's public
# headers, plus raygui (third_party/raygui.h, zlib licence) for its interface.
file(GLOB EDITOR_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.c)
add_executable(lbeditor ${EDITOR_SOURCES})
target_include_directories(lbeditor PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
target_link_libraries(lbeditor PRIVATE engine_shared ${CMAKE_DL_LIBS})

if (MSVC)
    target_compile_options(lbeditor PRIVATE /W4)
else()
    target_compile_options(lbeditor PRIVATE -Wall -Wextra)
endif()

if (WIN32)
    target_link_options(lbeditor PRIVATE -static $<$<CONFIG:Release>:-mwindows>)
endif()
