add_executable(test_platform ${CMAKE_CURRENT_LIST_DIR}/test_platform.c)
target_link_libraries(test_platform PRIVATE og_engine)
if(COMMAND og_harden)
  og_harden(test_platform)
endif()
add_test(NAME test_platform COMMAND test_platform)
set_tests_properties(test_platform PROPERTIES TIMEOUT 120)

og_add_test(test_router test_router.c)
og_add_test(test_internet test_internet.c)

# Several homes on a simulated internet: the network code once more, with another clock,
# other sockets, and other chance. The linker takes the rest from the engine.
foreach(source networking/compat networking/discovery networking/game networking/relay networking/router
    networking/session networking/transport distributed/authority)
  list(APPEND homes_sources ${CMAKE_CURRENT_LIST_DIR}/../src/${source}.c)
endforeach()
og_add_test(test_homes "test_homes.c;${homes_sources}")
foreach(function time unix_time sleep_ms random local_ip gateway_ip udp_open udp_close udp_port udp_send
    udp_recv tcp_open)
  target_compile_definitions(test_homes PRIVATE og_${function}=homes_${function})
endforeach()
set_tests_properties(test_router test_internet test_homes PROPERTIES TIMEOUT 120)
