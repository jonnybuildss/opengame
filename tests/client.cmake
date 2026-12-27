# Included from the root tests build; paths are relative to this file.
get_filename_component(OG_CLIENT_TEST_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
add_executable(og_client_test "${OG_CLIENT_TEST_ROOT}/tests/client_test.c")
target_link_libraries(og_client_test PRIVATE og_engine)
og_harden(og_client_test)
add_test(NAME og_client_test COMMAND og_client_test)

add_test(NAME og_client_cli_help COMMAND opengame --help)
add_test(NAME og_client_cli_invalid COMMAND opengame --unknown-option)
set_tests_properties(og_client_cli_invalid PROPERTIES WILL_FAIL TRUE)
