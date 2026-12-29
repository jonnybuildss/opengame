# Included by the top-level tests/CMakeLists.txt.
get_filename_component(OG_MULTIPLAYER_TEST_DIR "${CMAKE_CURRENT_LIST_DIR}" ABSOLUTE)

add_executable(test_persistence "${OG_MULTIPLAYER_TEST_DIR}/test_persistence.c")
target_link_libraries(test_persistence PRIVATE og_engine)
og_harden(test_persistence)
add_test(NAME persistence COMMAND test_persistence)

add_executable(test_multiplayer "${OG_MULTIPLAYER_TEST_DIR}/test_multiplayer.c")
target_link_libraries(test_multiplayer PRIVATE og_engine)
og_harden(test_multiplayer)
add_test(NAME multiplayer COMMAND test_multiplayer)
set_tests_properties(multiplayer PROPERTIES TIMEOUT 120)

add_executable(test_hosts "${OG_MULTIPLAYER_TEST_DIR}/test_hosts.c")
target_link_libraries(test_hosts PRIVATE og_engine)
og_harden(test_hosts)
add_test(NAME hosts COMMAND test_hosts)
set_tests_properties(hosts PROPERTIES TIMEOUT 180)
