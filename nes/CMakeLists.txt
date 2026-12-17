cmake_minimum_required(VERSION 3.20)
project(nes_hybrid CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_CXX_FLAGS_RELEASE "-O3 -march=native -DNDEBUG")

add_library(common STATIC src/common/cart.cpp)
add_library(video STATIC src/video/ntsc.cpp src/video/crt.cpp)
target_compile_options(video PRIVATE -fno-math-errno -fno-trapping-math)   # lets sqrt/floor loops vectorise
if(WIN32)
  add_executable(video_check src/tools/video_check.cpp)
  target_link_libraries(video_check video)
endif()
add_executable(crt_render src/tools/crt_render.cpp)
target_link_libraries(crt_render video)
add_library(switchsim STATIC src/switch/chip.cpp)
add_library(tlnes STATIC src/tlnes/board.cpp)
target_link_libraries(tlnes PUBLIC switchsim common)

# Optional profile-guided optimization of the transistor-level simulator
# (switchsim + tlnes, ~3-10% faster; results are identical either way).
#   -DSW_PGO=GEN            instrumented build (writes *.profraw when run)
#   -DSW_PGO=<file>.profdata use a merged profile
# tools/sw_pgo.sh does the whole cycle. Default (empty): no PGO.
set(SW_PGO "" CACHE STRING "GEN, or path to a .profdata file, for switchsim/tlnes PGO")
if(SW_PGO STREQUAL "GEN")
  foreach(t switchsim tlnes)
    target_compile_options(${t} PRIVATE -fprofile-instr-generate)
  endforeach()
  target_link_options(switchsim INTERFACE -fprofile-instr-generate)
elseif(SW_PGO)
  foreach(t switchsim tlnes)
    target_compile_options(${t} PRIVATE -fprofile-instr-use=${SW_PGO}
      -Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date -Wno-profile-instr-missing)
  endforeach()
endif()

# Simulator benchmark / PGO training driver (Windows: thread pinning and cycle counters).
if(WIN32)
  add_executable(switch_bench tests/switch_bench.cpp)
  target_link_libraries(switch_bench tlnes)
endif()

file(GLOB FAST_SRC CONFIGURE_DEPENDS src/fast/*.cpp)
add_library(fastnes STATIC ${FAST_SRC})
target_link_libraries(fastnes PUBLIC common)
# Link-time and profile-guided optimization of the fast core (tools/core_pgo.sh).
option(CORE_LTO "Link-time and profile-guided optimization of the fast core" ON)
if(CORE_LTO)
  target_compile_options(fastnes PRIVATE -flto -fprofile-instr-use=${CMAKE_SOURCE_DIR}/tools/pgo/fastcore.profdata
    -Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date -Wno-profile-instr-missing)
  target_link_options(fastnes INTERFACE -flto -fuse-ld=lld)
endif()

add_executable(tl_run src/tools/tl_run.cpp)
add_executable(tl_page src/tools/tl_page.cpp)
target_link_libraries(tl_page tlnes)
target_link_libraries(tl_run tlnes)

foreach(t fast_run lockstep accuracycoin mass_boot core_hash)
  if(EXISTS ${CMAKE_SOURCE_DIR}/src/tools/${t}.cpp)
    add_executable(${t} src/tools/${t}.cpp)
    target_link_libraries(${t} fastnes tlnes)
  endif()
endforeach()

file(GLOB FRONTEND_SRC CONFIGURE_DEPENDS src/frontend/*.cpp)
if(FRONTEND_SRC)
  add_executable(nes WIN32 ${FRONTEND_SRC})
  target_link_libraries(nes fastnes video gdi32 gdiplus winmm comdlg32 user32 shell32 ole32 uuid comctl32 dinput8 dxguid)
  target_compile_options(nes PRIVATE -municode)
  target_link_options(nes PRIVATE -static -municode)
endif()

# Unit tests for mappers, FDS and Zapper.
foreach(t test_fds test_mappers test_zapper test_input)
  add_executable(${t} tests/${t}.cpp)
  target_link_libraries(${t} fastnes)
endforeach()
