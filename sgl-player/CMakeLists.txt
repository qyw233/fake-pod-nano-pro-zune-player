cmake_minimum_required(VERSION 3.10)
project(sgl_player C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/output)

set(SGL_DIR ${CMAKE_CURRENT_SOURCE_DIR}/sgl)
set(SGL_SRC ${SGL_DIR}/source)
set(SDL2_ROOT "G:/sgl界面/tools/SDL2-2.30.9/i686-w64-mingw32" CACHE PATH "SDL2 root")

configure_file(${CMAKE_CURRENT_SOURCE_DIR}/demo/sgl_config.h ${SGL_SRC}/sgl_config.h COPYONLY)

file(GLOB SGL_CORE    ${SGL_SRC}/core/*.c)
file(GLOB SGL_TIMER   ${SGL_SRC}/components/timer/*.c)
file(GLOB SGL_DRAW    ${SGL_SRC}/draw/*.c)
file(GLOB SGL_FONTS   ${SGL_SRC}/fonts/*.c)
file(GLOB SGL_MM      ${SGL_SRC}/mm/lwmem/*.c)
file(GLOB SGL_WIDGETS ${SGL_SRC}/widgets/*/*.c)

add_library(sgl STATIC ${SGL_CORE} ${SGL_TIMER} ${SGL_DRAW} ${SGL_FONTS} ${SGL_MM} ${SGL_WIDGETS})
target_include_directories(sgl PUBLIC ${SGL_SRC} ${SGL_SRC}/include)
target_compile_options(sgl PRIVATE
    -Wno-error=implicit-function-declaration
    -Wno-error=implicit-int
    -Wno-error=int-conversion)

add_executable(sgl_player
    demo/main.c
    demo/app.c
    demo/model.c
    demo/pages.c
    demo/tour.c
    demo/ui.c
    demo/ui_rgb888.c
    demo/unicode_font.c
    demo/assets.c
    demo/sgl_port_sdl2.c
    demo/assets/fonts.c
    demo/assets/asset_table.c)

target_include_directories(sgl_player PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/demo
    ${CMAKE_CURRENT_SOURCE_DIR}/demo/assets
    ${CMAKE_CURRENT_SOURCE_DIR}/../tools/sgl_image_conv_cli/source
    ${SDL2_ROOT}/include/SDL2)
target_link_directories(sgl_player PRIVATE ${SDL2_ROOT}/lib)
target_link_libraries(sgl_player sgl mingw32 SDL2main SDL2)

target_compile_options(sgl_player PRIVATE
    -Wno-error=implicit-function-declaration
    -Wno-error=int-conversion)

add_custom_command(TARGET sgl_player POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${SDL2_ROOT}/bin/SDL2.dll
        $<TARGET_FILE_DIR:sgl_player>
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_CURRENT_SOURCE_DIR}/demo/assets
        $<TARGET_FILE_DIR:sgl_player>/assets
    COMMENT "Copy SDL2.dll and assets next to sgl_player.exe")
