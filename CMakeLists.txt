cmake_minimum_required(VERSION 3.16)
project(QDiskSurfaceCheck VERSION 1.0.0 LANGUAGES CXX)

include(GNUInstallDirs)
if(WIN32)
    set(QDISK_INSTALL_BINDIR ".")
    set(QDISK_INSTALL_DOCDIR "licenses")
else()
    set(QDISK_INSTALL_BINDIR "${CMAKE_INSTALL_BINDIR}")
    set(QDISK_INSTALL_DOCDIR "${CMAKE_INSTALL_DATAROOTDIR}/doc/qdisksurfacecheck")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(QDISK_SURFACE_CHECK_QT_MAJOR "6" CACHE STRING "Major Qt version for the GUI (5 or 6)")
set_property(CACHE QDISK_SURFACE_CHECK_QT_MAJOR PROPERTY STRINGS 5 6)
if(NOT QDISK_SURFACE_CHECK_QT_MAJOR MATCHES "^[56]$")
    message(FATAL_ERROR "QDISK_SURFACE_CHECK_QT_MAJOR must be 5 or 6")
endif()
if(MSVC)
    add_compile_options(/utf-8)
endif()
if(WIN32 AND QDISK_SURFACE_CHECK_QT_MAJOR STREQUAL "5")
    add_compile_definitions(WINVER=0x0601 _WIN32_WINNT=0x0601)
endif()

add_library(qdisk_surface_check_core STATIC src/device.cpp src/scan.cpp src/smart.cpp)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_compile_definitions(qdisk_surface_check_core PRIVATE _FILE_OFFSET_BITS=64)
endif()

set(qt_package "Qt${QDISK_SURFACE_CHECK_QT_MAJOR}")
if(QDISK_SURFACE_CHECK_QT_MAJOR STREQUAL "5")
    find_package(Qt5 5.15 REQUIRED COMPONENTS Widgets Concurrent Svg)
else()
    find_package(Qt6 REQUIRED COMPONENTS Widgets Concurrent Svg)
endif()
get_target_property(qdisk_qmake ${qt_package}::qmake IMPORTED_LOCATION)
get_filename_component(qdisk_qt_bin "${qdisk_qmake}" DIRECTORY)
find_program(QDISK_LRELEASE NAMES lrelease lrelease-qt${QDISK_SURFACE_CHECK_QT_MAJOR}
    HINTS "/usr/lib/qt${QDISK_SURFACE_CHECK_QT_MAJOR}/bin" "/usr/lib64/qt${QDISK_SURFACE_CHECK_QT_MAJOR}/bin" "${qdisk_qt_bin}"
    NO_DEFAULT_PATH)
find_program(QDISK_LRELEASE NAMES lrelease-qt${QDISK_SURFACE_CHECK_QT_MAJOR} lrelease)
if(NOT QDISK_LRELEASE)
    message(FATAL_ERROR "Install Qt Linguist tools (lrelease) for the GUI translations")
endif()
configure_file(src/translations.qrc.in translations.qrc COPYONLY)
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/qdisk_ru.qm"
    "${CMAKE_CURRENT_BINARY_DIR}/qdisk_translations.cpp"
    COMMAND "${QDISK_LRELEASE}" "${CMAKE_CURRENT_SOURCE_DIR}/translations/qdisk_ru.ts"
        -qm "${CMAKE_CURRENT_BINARY_DIR}/qdisk_ru.qm"
    COMMAND ${qt_package}::rcc --name qdisk_translations -o qdisk_translations.cpp translations.qrc
    DEPENDS translations/qdisk_ru.ts "${CMAKE_CURRENT_BINARY_DIR}/translations.qrc"
    VERBATIM)
add_executable(qdisksurfacecheck WIN32
    src/mainwindow.cpp src/speedgraph.cpp src/smart_view.cpp src/language.cpp src/authorized_disk.cpp src/privileged_client.cpp
    src/mainwindow.ui src/app_documents.qrc "${CMAKE_CURRENT_BINARY_DIR}/qdisk_translations.cpp")
if(WIN32)
    target_sources(qdisksurfacecheck PRIVATE data/windows/qdisksurfacecheck.rc)
endif()
set_target_properties(qdisksurfacecheck PROPERTIES AUTOUIC ON AUTORCC ON)
target_link_libraries(qdisksurfacecheck PRIVATE
    qdisk_surface_check_core ${qt_package}::Widgets ${qt_package}::Concurrent ${qt_package}::Svg)
if(MSVC)
    target_link_options(qdisksurfacecheck PRIVATE "/MANIFESTUAC:level='requireAdministrator' uiAccess='false'")
endif()
target_compile_definitions(qdisksurfacecheck PRIVATE
    QDISK_VERSION="${PROJECT_VERSION}"
)
install(TARGETS qdisksurfacecheck RUNTIME DESTINATION "${QDISK_INSTALL_BINDIR}")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(qdisksurfacecheck-helper src/privileged_helper.cpp)
    target_link_libraries(qdisksurfacecheck-helper PRIVATE qdisk_surface_check_core)
    install(TARGETS qdisksurfacecheck-helper RUNTIME DESTINATION "${CMAKE_INSTALL_LIBEXECDIR}")

    set(QDISK_POLKIT_HELPER_PATH "/usr/${CMAKE_INSTALL_LIBEXECDIR}/qdisksurfacecheck-helper")
    configure_file(packaging/org.qdisk.surface-check.policy.in
        "${CMAKE_CURRENT_BINARY_DIR}/org.qdisk.surface-check.policy" @ONLY)
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/org.qdisk.surface-check.policy"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/polkit-1/actions")
endif()

install(FILES LICENSE THIRD_PARTY_NOTICES.md
        DESTINATION "${QDISK_INSTALL_DOCDIR}")

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    install(FILES data/linux/qdisksurfacecheck.desktop
            DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
    install(FILES data/icons/qdisksurfacecheck.svg
            DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps")
    install(FILES packaging/copyright DESTINATION "${QDISK_INSTALL_DOCDIR}")

    set(CPACK_GENERATOR "DEB;RPM")
    set(CPACK_PACKAGE_NAME "qdisksurfacecheck")
    set(CPACK_PACKAGE_VENDOR "QDisk Surface Check contributors")
    set(CPACK_PACKAGE_CONTACT "QDisk Surface Check contributors")
    set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Disk surface diagnostics, SMART and sector viewing")
    set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
    set(CPACK_PACKAGING_INSTALL_PREFIX "/usr")
    set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
    set(CPACK_DEBIAN_PACKAGE_SECTION "utils")
    set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
    set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "smartmontools, pkexec")
    if(QDISK_DEB_TARGET)
        set(CPACK_DEBIAN_PACKAGE_RELEASE "1~${QDISK_DEB_TARGET}")
    endif()
    set(CPACK_RPM_FILE_NAME RPM-DEFAULT)
    set(CPACK_RPM_PACKAGE_RELEASE_DIST ON)
    set(CPACK_RPM_PACKAGE_LICENSE "GPL-3.0-only")
    set(CPACK_RPM_PACKAGE_RECOMMENDS "smartmontools, polkit")
    set(CPACK_RPM_PACKAGE_AUTOREQ ON)
    set(CPACK_RPM_USER_FILELIST "%license ${CPACK_PACKAGING_INSTALL_PREFIX}/${QDISK_INSTALL_DOCDIR}/LICENSE")
    include(CPack)
endif()
