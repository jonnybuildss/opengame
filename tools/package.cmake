# CMake script that creates a self-contained desktop download.
foreach(required BINARY SOURCE_DIR OUTPUT_DIR PLATFORM)
  if(NOT DEFINED ${required})
    message(FATAL_ERROR "Missing packaging argument: ${required}")
  endif()
endforeach()

set(stage "${OUTPUT_DIR}/${PLATFORM}")
file(REMOVE_RECURSE "${stage}")
file(MAKE_DIRECTORY "${stage}")

if(PLATFORM STREQUAL "windows")
  file(COPY "${BINARY}" DESTINATION "${stage}")
  file(COPY "${SOURCE_DIR}/LICENSE" DESTINATION "${stage}")
  set(archive "${OUTPUT_DIR}/OpenGame-windows.zip")
  set(format zip)
elseif(PLATFORM STREQUAL "macos")
  set(bundle "${stage}/OpenGame.app")
  file(MAKE_DIRECTORY "${bundle}/Contents/MacOS" "${bundle}/Contents/Resources")
  file(COPY "${BINARY}" DESTINATION "${bundle}/Contents/MacOS")
  file(COPY "${SOURCE_DIR}/LICENSE" DESTINATION "${bundle}/Contents/Resources")
  file(WRITE "${bundle}/Contents/Info.plist"
"<?xml version=\"1.0\" encoding=\"UTF-8\"?>
<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">
<plist version=\"1.0\">
<dict>
  <key>CFBundleDevelopmentRegion</key><string>en</string>
  <key>CFBundleExecutable</key><string>opengame</string>
  <key>CFBundleIdentifier</key><string>io.github.jonnybuildss.opengame</string>
  <key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
  <key>CFBundleName</key><string>OpenGame</string>
  <key>CFBundleDisplayName</key><string>OpenGame</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>${VERSION}</string>
  <key>CFBundleVersion</key><string>${VERSION}</string>
  <key>NSHighResolutionCapable</key><true/>
  <key>NSLocalNetworkUsageDescription</key>
  <string>OpenGame finds worlds in your home and asks your router to let friends on the internet join.</string>
  <key>NSPrincipalClass</key><string>NSApplication</string>
</dict>
</plist>
")
  file(WRITE "${bundle}/Contents/PkgInfo" "APPL????")
  if(CMAKE_HOST_APPLE)
    execute_process(COMMAND codesign --force --sign - "${bundle}" RESULT_VARIABLE signed)
    if(NOT signed EQUAL 0)
      message(FATAL_ERROR "Could not ad-hoc sign the macOS application bundle")
    endif()
  endif()
  set(archive "${OUTPUT_DIR}/OpenGame-macos.zip")
  set(format zip)
elseif(PLATFORM STREQUAL "linux")
  file(COPY "${BINARY}" DESTINATION "${stage}")
  file(COPY "${SOURCE_DIR}/LICENSE" DESTINATION "${stage}")
  file(WRITE "${stage}/README.txt"
"OpenGame

Open the opengame file from your file manager to play.
If your file manager asks, allow the file to run as a program.
The game stores worlds and settings in your user data directory.
")
  set(archive "${OUTPUT_DIR}/OpenGame-linux.tar.gz")
  set(format gnutar)
else()
  message(FATAL_ERROR "Unknown platform: ${PLATFORM}")
endif()

file(REMOVE "${archive}")
file(GLOB entries RELATIVE "${stage}" "${stage}/*")
if(PLATFORM STREQUAL "linux")
  execute_process(COMMAND "${CMAKE_COMMAND}" -E tar czf "${archive}" --format=gnutar ${entries}
                  WORKING_DIRECTORY "${stage}" RESULT_VARIABLE packed)
else()
  execute_process(COMMAND "${CMAKE_COMMAND}" -E tar cf "${archive}" --format=zip ${entries}
                  WORKING_DIRECTORY "${stage}" RESULT_VARIABLE packed)
endif()
if(NOT packed EQUAL 0)
  message(FATAL_ERROR "Could not create ${archive}")
endif()
message(STATUS "Created ${archive}")
