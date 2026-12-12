function(lifetime_probe)
  if(NOT WIN32 OR NOT TARGET niconeon)
    message(FATAL_ERROR "Windows application required")
  endif()
  # Replace only the test-process entry. Keep the actual QML resources and services.
  set_source_files_properties(src/app/main.cpp PROPERTIES HEADER_FILE_ONLY TRUE)
  target_sources(niconeon PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/live.cpp")
endfunction()
cmake_language(DEFER CALL lifetime_probe)
