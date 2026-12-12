cmake_minimum_required(VERSION 3.25)
project(MotionOwnershipProbe LANGUAGES CXX)
if(NOT WIN32 OR NOT MINGW)
  message(FATAL_ERROR "Run this diagnostic on MSYS2 UCRT64 Windows")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.12.1 EXACT REQUIRED COMPONENTS Core Gui Test)

# Each executable sees headers, moc output and implementations from one tree only.
function(add_arm name root bounded)
  set(src "${root}/src/danmaku")
  add_library(${name}_motion STATIC
    "${src}/DanmakuController.cpp"
    "${src}/DanmakuSimdUpdater.cpp"
    "${src}/DanmakuSpatialGrid.cpp"
    "${src}/DanmakuTextSpriteCache.cpp"
    "${src}/DanmakuUpdateWorker.cpp")
  target_include_directories(${name}_motion PUBLIC "${root}/src")
  target_link_libraries(${name}_motion PUBLIC Qt6::Core Qt6::Gui)

  add_executable(${name} entry.cpp)
  target_compile_definitions(${name} PRIVATE ENTRY_ARM=${bounded})
  target_link_libraries(${name} PRIVATE ${name}_motion Qt6::Test)
endfunction()

add_arm(baseline "${BASELINE_ROOT}" 0)
add_arm(candidate "${CANDIDATE_ROOT}" 1)
if(FIXED_ROOT)
  add_arm(fixed "${FIXED_ROOT}" 2)
  foreach(arm IN ITEMS candidate fixed)
    add_executable(${arm}_check "${FIXED_ROOT}/tests/unit/danmaku_motion_queue_test.cpp")
    target_link_libraries(${arm}_check PRIVATE ${arm}_motion Qt6::Test)
  endforeach()
endif()
