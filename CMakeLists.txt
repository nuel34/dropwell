cmake_minimum_required(VERSION 3.21)
project(dropwell LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2 DBus)

# Everything but main.cpp, shared by the app and the tests, so each source
# compiles once and a new file in src/ needs no line here.
file(GLOB dropwell_sources CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM dropwell_sources ${CMAKE_SOURCE_DIR}/src/main.cpp)
add_library(dropwell_core STATIC ${dropwell_sources})
target_include_directories(dropwell_core PUBLIC src)
target_link_libraries(dropwell_core PUBLIC
  Qt6::Core Qt6::Gui Qt6::Network Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::DBus)
target_compile_options(dropwell_core PUBLIC -Wall -Wextra)

add_executable(dropwell src/main.cpp src/resources.qrc)
target_link_libraries(dropwell PRIVATE dropwell_core)

# The tests load the real Main.qml, so they carry the resources too.
option(BUILD_TESTING "Build the tests" ON)
if(BUILD_TESTING)
enable_testing()
find_package(Qt6 REQUIRED COMPONENTS Test)
add_executable(dropwell_tests tests/dropwell_tests.cpp src/resources.qrc)
target_link_libraries(dropwell_tests PRIVATE dropwell_core Qt6::Test Qt6::Network)
add_test(NAME dropwell_tests COMMAND dropwell_tests)
set_tests_properties(dropwell_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)
endif()

# `cmake --install build --prefix ~/.local` puts the app in the launcher
# before it is packaged; a package installs the same files under /usr.
include(GNUInstallDirs)
install(TARGETS dropwell RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES share/dropwell.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES share/dropwell.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/dropwell)
