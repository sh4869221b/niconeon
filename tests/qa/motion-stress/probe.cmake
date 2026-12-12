# Configure each immutable source archive without editing its CMake files.
function(add_motion_stress)
  add_executable(motion_stress "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/stress.cpp")
  target_link_libraries(motion_stress PRIVATE niconeon_services Qt6::Test psapi)
  target_compile_definitions(motion_stress PRIVATE MOTION_ARM=${MOTION_ARM})
endfunction()
cmake_language(DEFER CALL add_motion_stress)
