cmake_minimum_required(VERSION 3.10)

# Enable Hot Reload for MSVC compilers if supported.
if(POLICY CMP0141)
  cmake_policy(SET CMP0141 NEW)
  set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<IF:$<AND:$<C_COMPILER_ID:MSVC>,$<CXX_COMPILER_ID:MSVC>>,$<$<CONFIG:Debug,RelWithDebInfo>:EditAndContinue>,$<$<CONFIG:Debug,RelWithDebInfo>:ProgramDatabase>>")
endif()

project("MouseJiggler")

find_package(Git QUIET)
set(MOUSEJIGGLER_VERSION "0.0.0")
if(GIT_FOUND)
  execute_process(
    COMMAND "${GIT_EXECUTABLE}" describe --tags --always --dirty
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    OUTPUT_VARIABLE MOUSEJIGGLER_GIT_DESCRIBE
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
    RESULT_VARIABLE MOUSEJIGGLER_GIT_RESULT
  )
  if(MOUSEJIGGLER_GIT_RESULT EQUAL 0 AND NOT MOUSEJIGGLER_GIT_DESCRIBE STREQUAL "")
    string(REGEX REPLACE "^v" "" MOUSEJIGGLER_VERSION "${MOUSEJIGGLER_GIT_DESCRIBE}")
  endif()
endif()

file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/generated")
configure_file(version.h.in "${CMAKE_CURRENT_BINARY_DIR}/generated/version.h" @ONLY)

add_executable(MouseJiggler
  main.cpp
  resource.h
  version.h.in
  mousejiggler.rc
  mousejiggler.ico
  disabled.ico
  frequency.ico
  exit.ico
)

set_target_properties(MouseJiggler PROPERTIES
  CXX_STANDARD 20
  CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS OFF
)

# MouseJiggler lives in the notification area, so it is linked as a GUI
# subsystem executable and never opens a console window. The entry point stays
# main(), which keeps the command line handling unchanged.
set_target_properties(MouseJiggler PROPERTIES WIN32_EXECUTABLE TRUE)
if(MSVC)
  set_property(TARGET MouseJiggler APPEND_STRING PROPERTY LINK_FLAGS " /ENTRY:mainCRTStartup")
endif()
target_include_directories(MouseJiggler PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(MouseJiggler PRIVATE user32 shell32)
