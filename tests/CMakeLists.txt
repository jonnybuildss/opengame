function(og_add_test name source)
  add_executable(${name} ${source})
  target_link_libraries(${name} PRIVATE og_engine)
  og_harden(${name})
  add_test(NAME ${name} COMMAND ${name})
endfunction()

og_add_test(test_core test_core.c)

foreach(fragment platform client multiplayer updates launch)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${fragment}.cmake")
    include("${CMAKE_CURRENT_SOURCE_DIR}/${fragment}.cmake")
  endif()
endforeach()

if(WIN32)
  add_library(planted MODULE planted.c)
  add_test(NAME planted_libraries COMMAND ${CMAKE_COMMAND} -DGAME=$<TARGET_FILE:opengame>
    -DPLANTED=$<TARGET_FILE:planted> "-DDIR=${CMAKE_CURRENT_BINARY_DIR}/planted"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/planted.cmake")
  set_tests_properties(planted_libraries PROPERTIES TIMEOUT 120)
endif()

og_add_test(test_city city_test.c)
og_add_test(test_compat test_compat.c)
