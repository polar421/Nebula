cmake_minimum_required(VERSION 3.22)
project(nebula VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_INCLUDE_CURRENT_DIR ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

option(NEBULA_BUILD_TESTS "Build the test suite" ON)
option(NEBULA_INSTALL_LOCAL
       "Install each build into a per-user prefix so the application menu starts the newest build" ON)
set(NEBULA_USER_PREFIX "$ENV{HOME}/.local" CACHE PATH
    "Per-user install prefix used when NEBULA_INSTALL_LOCAL is ON")

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Qml Quick QuickControls2 Svg Concurrent DBus Network Test)
find_package(KF6GlobalAccel QUIET)
find_package(LayerShellQt QUIET)
find_package(PkgConfig REQUIRED)
pkg_check_modules(PIPEWIRE REQUIRED IMPORTED_TARGET libpipewire-0.3 libspa-0.2)
pkg_check_modules(AV REQUIRED IMPORTED_TARGET libavformat libavcodec libavutil libswscale libswresample)

qt_standard_project_setup()

file(GLOB_RECURSE NEBULA_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
list(FILTER NEBULA_SOURCES EXCLUDE REGEX ".*/main\\.cpp$")
file(GLOB_RECURSE NEBULA_QML CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/qml/*.qml")
foreach(qml_file ${NEBULA_QML})
    file(RELATIVE_PATH qml_alias "${CMAKE_CURRENT_SOURCE_DIR}/src/qml" "${qml_file}")
    set_source_files_properties("${qml_file}" PROPERTIES QT_RESOURCE_ALIAS "${qml_alias}")
endforeach()
file(GLOB_RECURSE NEBULA_ICONS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/resources/icons/*.svg")

add_library(nebula_core STATIC ${NEBULA_SOURCES})
target_include_directories(nebula_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(nebula_core PUBLIC
    Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::Concurrent Qt6::Svg Qt6::DBus Qt6::Network
    PkgConfig::PIPEWIRE PkgConfig::AV
    ${CMAKE_DL_LIBS} pthread)
target_compile_options(nebula_core PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
if(KF6GlobalAccel_FOUND)
    target_link_libraries(nebula_core PUBLIC KF6::GlobalAccel)
    target_compile_definitions(nebula_core PUBLIC NEBULA_HAVE_KGLOBALACCEL=1)
endif()
if(LayerShellQt_FOUND)
    target_link_libraries(nebula_core PUBLIC LayerShellQt::Interface)
    target_compile_definitions(nebula_core PUBLIC NEBULA_HAVE_LAYERSHELLQT=1)
endif()

qt_add_executable(nebula src/main.cpp)
target_link_libraries(nebula PRIVATE nebula_core Qt6::QuickControls2)

set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/src/qml/Theme.qml"
    PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/src/qml/Nav.qml"
    PROPERTIES QT_QML_SINGLETON_TYPE TRUE)

qt_add_qml_module(nebula
    URI Nebula
    VERSION 1.0
    RESOURCE_PREFIX "/qt/qml"
    QML_FILES ${NEBULA_QML}
    SOURCES ${NEBULA_SOURCES}
)
list(REMOVE_DUPLICATES NEBULA_ICONS)
qt_add_resources(nebula "icons" PREFIX "/icons" BASE "${CMAKE_CURRENT_SOURCE_DIR}/src/resources/icons"
    FILES ${NEBULA_ICONS})

install(TARGETS nebula RUNTIME DESTINATION bin)
install(FILES packaging/nebula.desktop DESTINATION share/applications)
install(FILES src/resources/icons/nebula.svg DESTINATION share/icons/hicolor/scalable/apps RENAME nebula.svg)

# A normal build also replaces the installed copy for the current user, so the
# application menu entry always starts the newest binary. Packaging turns this off.
if(NEBULA_INSTALL_LOCAL)
    add_custom_command(TARGET nebula POST_BUILD
        COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/packaging/install-local.sh"
                "${CMAKE_BINARY_DIR}" "${NEBULA_USER_PREFIX}"
        COMMENT "Replacing the installed copy in ${NEBULA_USER_PREFIX} for the application menu"
        VERBATIM)
endif()

if(NEBULA_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
