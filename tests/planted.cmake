# Start the game in a folder that contains libraries with the names of Windows' own,
# as a downloads folder might. Windows would prefer those by default.
file(REMOVE_RECURSE "${DIR}")
file(MAKE_DIRECTORY "${DIR}/data")
configure_file("${GAME}" "${DIR}/opengame.exe" COPYONLY)
foreach(name winhttp winmm bcrypt ws2_32 iphlpapi winnsi dhcpcsvc dwmapi uxtheme version textshaping dbghelp
        profapi cryptbase xinput1_4 hid cfgmgr32 devobj mmdevapi audioses avrt ole32
        opengl32 glu32 ddraw dciman32 dxgi d3d9 d3d11 d3d12 dcomp dxcore setupapi powrprof wtsapi32)
  configure_file("${PLANTED}" "${DIR}/${name}.dll" COPYONLY)
endforeach()

execute_process(COMMAND "${DIR}/opengame.exe" --data-dir "${DIR}/data" --no-updates --seconds 2
  WORKING_DIRECTORY "${DIR}" RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output TIMEOUT 60)
file(GLOB loaded "${DIR}/*.loaded")
if(loaded)
  message(SEND_ERROR "The game ran planted libraries: ${loaded}")
endif()
if(NOT result EQUAL 0)
  message(SEND_ERROR "The game did not start next to planted libraries: ${result}\n${output}")
endif()
message(STATUS "Result ${result}. ${output}")
