# Add the same standalone probe to a pristine and a diagnostic scratch build.
function(add_pages8_probe)
  add_executable(pages8_probe EXCLUDE_FROM_ALL "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/probe.cpp")
  target_link_libraries(pages8_probe PRIVATE niconeon_domain niconeon_render)
  if(EXISTS "${PROJECT_SOURCE_DIR}/src/receipts.hpp")
    target_compile_definitions(pages8_probe PRIVATE QA_INSTRUMENTED)
  endif()
endfunction()
cmake_language(DEFER CALL add_pages8_probe)
