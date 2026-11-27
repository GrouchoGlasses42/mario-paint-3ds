cmake_minimum_required(VERSION 3.16)
project(mariopaint_native C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

# LakeSnes hardware layer (MIT), vendored in src/snes.
file(GLOB SNES_SRC src/snes/*.c)
add_library(snes STATIC ${SNES_SRC})
target_include_directories(snes PUBLIC src/snes)
target_compile_options(snes PRIVATE -O2 -w)

# Runtime + native game code (shared with the 3DS build later).
file(GLOB GAME_SRC src/game/*.c)
add_library(mpgame STATIC src/runtime/rt.c src/runtime/render.c src/runtime/movie.c src/runtime/png.c src/runtime/script.c src/runtime/trace.c ${GAME_SRC})
target_include_directories(mpgame PUBLIC src/runtime src/game)
target_link_libraries(mpgame PUBLIC snes)
target_compile_options(mpgame PRIVATE -Wall -Wextra -Wno-unused-parameter)

# Generated code (gen/, produced from the user's ROM by tools/gen/gen.sh).
# Without it, the build runs hand ports + interpreter only.
if(EXISTS ${CMAKE_SOURCE_DIR}/gen/gen_table.c)
  file(GLOB GEN_SRC ${CMAKE_SOURCE_DIR}/gen/*.c)
  message(STATUS "Using generated code from gen/")
else()
  set(GEN_SRC src/runtime/gen_empty.c)
endif()
add_library(mpgen STATIC ${GEN_SRC})
target_link_libraries(mpgen PUBLIC mpgame)
target_compile_options(mpgen PRIVATE -O1 -w)
find_package(Threads REQUIRED)
target_link_libraries(mpgame PUBLIC Threads::Threads)

# Desktop frontend.
find_package(SDL2)  # optional: without it the desktop tool is headless only
# MP3 encoder (LGPL, src/third_party/shine/COPYING)
file(GLOB SHINE_SRC src/third_party/shine/*.c)
add_library(shine STATIC ${SHINE_SRC})
target_include_directories(shine PUBLIC src/third_party/shine)
target_compile_options(shine PRIVATE -w)
add_executable(mp src/platform/sdl/main.c src/platform/ui.c src/platform/jpeg.c src/platform/photo.c src/platform/songrec.c src/platform/mp3.c src/platform/store.c)
target_include_directories(mp PRIVATE src/platform)
target_link_libraries(mp PRIVATE shine)
target_link_libraries(mp PRIVATE mpgen mpgame)
if(SDL2_FOUND)
  target_link_libraries(mp PRIVATE SDL2::SDL2)
else()
  message(STATUS "SDL2 not found: building the desktop tool headless only")
  target_compile_definitions(mp PRIVATE MP_NO_SDL)
endif()
target_compile_options(mp PRIVATE -Wall -Wextra -Wno-unused-parameter)
