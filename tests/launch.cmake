# Open the real game against a local update server. Only its window and its
# trusted update key are replaced, so this also runs without a display.
add_executable(og_launch_game "${PROJECT_SOURCE_DIR}/src/gameplay/main.c"
  "${CMAKE_CURRENT_LIST_DIR}/launch_stubs.c")
target_link_libraries(og_launch_game PRIVATE og_engine)
og_harden(og_launch_game)
if(WIN32)
  # Match the released game, which is started without a console.
  set_target_properties(og_launch_game PROPERTIES WIN32_EXECUTABLE TRUE)
  if(MSVC)
    target_link_options(og_launch_game PRIVATE /ENTRY:mainCRTStartup)
  else()
    target_link_options(og_launch_game PRIVATE -mwindows)
  endif()
endif()

add_executable(test_launch "${CMAKE_CURRENT_LIST_DIR}/test_launch.c")
target_link_libraries(test_launch PRIVATE og_engine)
og_harden(test_launch)
foreach(scenario updates relative repair unavailable late settings player)
  add_test(NAME launch_${scenario} COMMAND test_launch $<TARGET_FILE:og_launch_game> ${scenario})
  set_tests_properties(launch_${scenario} PROPERTIES TIMEOUT 300)
endforeach()
