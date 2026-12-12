cmake_minimum_required(VERSION 3.25)
project(candidate_callbacks LANGUAGES CXX)
if(NOT WIN32 OR NOT MINGW)
  message(FATAL_ERROR "Use Windows UCRT64")
endif()
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.12.1 EXACT REQUIRED COMPONENTS Core Sql Network Test)
foreach(arm IN ITEMS BASE PRODUCT CORRECTED)
  set(root "${SOURCE_DIR}/${arm}/src")
  add_executable(${arm}
    callbacks.cpp
    ${root}/app/CommentService.cpp
    ${root}/comments/CommentTimeline.cpp
    ${root}/comments/NiconicoFetcher.cpp
    ${root}/comments/SyntheticComments.cpp
    ${root}/domain/Domain.cpp
    ${root}/filters/FilterEngine.cpp
    ${root}/filters/FilterManager.cpp
    ${root}/storage/Store.cpp)
  target_compile_features(${arm} PRIVATE cxx_std_23)
  target_compile_definitions(${arm} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
  target_include_directories(${arm} PRIVATE "${root}")
  target_link_libraries(${arm} PRIVATE Qt6::Core Qt6::Sql Qt6::Network Qt6::Test shell32 ole32 uuid)
endforeach()
target_compile_definitions(PRODUCT PRIVATE EXPECT_CLOSED_GATE)
target_compile_definitions(CORRECTED PRIVATE EXPECT_CLOSED_GATE EXPECT_SCOPED_WARNINGS)
