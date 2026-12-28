function(og_add_test name source)
  add_executable(${name} ${source})
  target_link_libraries(${name} PRIVATE og_engine)
  og_harden(${name})
  add_test(NAME ${name} COMMAND ${name})
endfunction()

og_add_test(test_hostile_data test_hostile_data.c)
og_add_test(test_hostile_net test_hostile_net.c)
og_add_test(test_core test_core.c)

foreach(fragment platform client multiplayer updates launch)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${fragment}.cmake")
    include("${CMAKE_CURRENT_SOURCE_DIR}/${fragment}.cmake")
  endif()
endforeach()

og_add_test(test_city city_test.c)
og_add_test(test_compat test_compat.c)
