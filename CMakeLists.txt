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
add_library(mpgame STATIC src/runtime/rt.c src/runtime/movie.c src/runtime/png.c ${GAME_SRC})
target_include_directories(mpgame PUBLIC src/runtime src/game)
target_link_libraries(mpgame PUBLIC snes)
target_compile_options(mpgame PRIVATE -Wall -Wextra -Wno-unused-parameter)

# Desktop frontend.
find_package(SDL2 REQUIRED)
add_executable(mp src/platform/sdl/main.c)
target_link_libraries(mp PRIVATE mpgame SDL2::SDL2)
target_compile_options(mp PRIVATE -Wall -Wextra -Wno-unused-parameter)
