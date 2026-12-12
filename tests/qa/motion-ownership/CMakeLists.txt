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

  add_executable(${name} motion_probe.cpp)
  target_compile_definitions(${name} PRIVATE BOUNDED_REFERENCE=${bounded})
  target_link_libraries(${name} PRIVATE ${name}_motion Qt6::Test)
endfunction()

get_filename_component(current "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
add_arm(current "${current}" 0)
add_arm(reference "${REFERENCE_ROOT}" 1)
add_executable(reference_suite "${REFERENCE_ROOT}/tests/unit/danmaku_motion_queue_test.cpp")
target_link_libraries(reference_suite PRIVATE reference_motion Qt6::Test)
