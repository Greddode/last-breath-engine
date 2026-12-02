file(GLOB_RECURSE ENGINE_SOURCES CONFIGURE_DEPENDS src/*.c)

add_library(engine STATIC ${ENGINE_SOURCES})
target_include_directories(engine PUBLIC include)
target_include_directories(engine PUBLIC src/third_party/cjson)
target_link_libraries(engine PUBLIC raylib)

if(WIN32)
  target_link_libraries(engine PUBLIC ws2_32)
else()
  target_link_libraries(engine PUBLIC m)
endif()

if(MSVC)
  target_compile_options(engine PRIVATE /W4)
else()
  target_compile_options(engine PRIVATE -Wall -Wextra)
endif()
