cmake_minimum_required(VERSION 3.10)

# Enable Hot Reload for MSVC compilers if supported.
if(POLICY CMP0141)
  cmake_policy(SET CMP0141 NEW)
  set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<IF:$<AND:$<C_COMPILER_ID:MSVC>,$<CXX_COMPILER_ID:MSVC>>,$<$<CONFIG:Debug,RelWithDebInfo>:EditAndContinue>,$<$<CONFIG:Debug,RelWithDebInfo>:ProgramDatabase>>")
endif()

project("MouseJiggler")

add_executable(MouseJiggler
  main.cpp
  resource.h
  MouseJiggler.rc
  MouseJiggler.ico
  mousejigglerdisabled.ico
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
target_link_libraries(MouseJiggler PRIVATE user32 shell32)
