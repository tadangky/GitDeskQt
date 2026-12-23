cmake_minimum_required(VERSION 3.21)

project(GitDeskQt VERSION 1.0.2 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 6.4 so it builds with the distro Qt on Ubuntu 24.04 LTS; newer-only APIs are guarded in code.
find_package(Qt6 6.4 REQUIRED COMPONENTS Widgets Network Svg)

qt_standard_project_setup()

# QtKeychain stores hosting tokens in the OS credential store (Windows Credential Manager,
# Secret Service / KWallet on Linux, Keychain on macOS). Use the system package when there is one,
# otherwise build the pinned release from source as a static library.
find_package(Qt6Keychain CONFIG QUIET)
if(NOT Qt6Keychain_FOUND)
    include(FetchContent)
    set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
    set(BUILD_WITH_QT6 ON CACHE BOOL "" FORCE)
    set(BUILD_TRANSLATIONS OFF CACHE BOOL "" FORCE)
    set(BUILD_TEST_APPLICATION OFF CACHE BOOL "" FORCE)
    set(BUILD_SHARED_LIBS OFF)
    set(_qtkeychain_exclude)
    if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.28)
        set(_qtkeychain_exclude EXCLUDE_FROM_ALL) # keep its install rules out of ours
    endif()
    FetchContent_Declare(qtkeychain
        # Pinned by hash so a changed upstream archive fails the build instead of being compiled in.
        URL https://github.com/frankosterfeld/qtkeychain/archive/refs/tags/v0.14.0.tar.gz
        URL_HASH SHA256=ad78f2d9e0a5ee80f40cbaace4f55d11c2557bc6e930cf4a9479e39a7d78bb60
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        ${_qtkeychain_exclude}
    )
    FetchContent_MakeAvailable(qtkeychain)
    target_compile_definitions(qt6keychain PUBLIC QT6KEYCHAIN_STATIC_DEFINE)
    target_include_directories(qt6keychain PUBLIC
        $<BUILD_INTERFACE:${qtkeychain_SOURCE_DIR}>
        $<BUILD_INTERFACE:${qtkeychain_BINARY_DIR}>
    )
    add_library(Qt6Keychain::Qt6Keychain ALIAS qt6keychain)
endif()

# Everything but main.cpp, shared with the tests.
set(GITDESK_SOURCES
    src/dialogs/BlameDialog.cpp
    src/dialogs/BlameDialog.h
    src/dialogs/CloneDialog.cpp
    src/dialogs/CloneDialog.h
    src/dialogs/CommitBrowser.cpp
    src/dialogs/CommitBrowser.h
    src/dialogs/GitConfigDialog.cpp
    src/dialogs/GitConfigDialog.h
    src/dialogs/MergeEditor.cpp
    src/dialogs/MergeEditor.h
    src/diff/CodePane.cpp
    src/diff/CodePane.h
    src/diff/DiffView.cpp
    src/diff/DiffView.h
    src/diff/ImageDiffView.cpp
    src/diff/ImageDiffView.h
    src/diff/Syntax.cpp
    src/diff/Syntax.h
    src/git/CommitGraph.cpp
    src/git/CommitGraph.h
    src/git/GitRunner.cpp
    src/git/GitRunner.h
    src/git/GitTypes.cpp
    src/git/GitTypes.h
    src/git/Patch.cpp
    src/git/Patch.h
    src/hosting/Hosting.cpp
    src/hosting/Hosting.h
    src/hosting/HostingDialogs.cpp
    src/hosting/HostingDialogs.h
    src/mainwindow/MainWindow.cpp
    src/mainwindow/MainWindow.h
    src/mainwindow/MainWindowBranches.cpp
    src/mainwindow/MainWindowChangelists.cpp
    src/mainwindow/MainWindowChanges.cpp
    src/mainwindow/MainWindowCommit.cpp
    src/mainwindow/MainWindowConflicts.cpp
    src/mainwindow/MainWindowFiles.cpp
    src/mainwindow/MainWindowHistory.cpp
    src/mainwindow/MainWindowPatches.cpp
    src/mainwindow/MainWindowRemote.cpp
    src/mainwindow/MainWindowRepositories.cpp
    src/mainwindow/MainWindowRewrite.cpp
    src/mainwindow/MainWindowShared.cpp
    src/mainwindow/MainWindowShared.h
    src/ui/CommitHeader.cpp
    src/ui/CommitHeader.h
    src/ui/Icons.cpp
    src/ui/Icons.h
    src/ui/Theme.cpp
    src/ui/Theme.h
    src/ui/Widgets.cpp
    src/ui/Widgets.h
)

qt_add_executable(GitDeskQt
    WIN32 MACOSX_BUNDLE
    src/main.cpp
    ${GITDESK_SOURCES}
)

qt_add_resources(GitDeskQt "ui_images"
    PREFIX "/ui"
    BASE resources
    FILES
        resources/check.png
        resources/partial.png
        resources/icons/gitdesk-qt-16.png
        resources/icons/gitdesk-qt-24.png
        resources/icons/gitdesk-qt-32.png
        resources/icons/gitdesk-qt-48.png
        resources/icons/gitdesk-qt-64.png
        resources/icons/gitdesk-qt-128.png
        resources/icons/gitdesk-qt-256.png
)

if(WIN32)
    # Embeds the icon shown by Explorer, the taskbar and shortcuts.
    target_sources(GitDeskQt PRIVATE resources/icons/gitdesk-qt.rc)
    # Rebuild the resource when the icon changes (the .rc itself does not change).
    set_source_files_properties(resources/icons/gitdesk-qt.rc PROPERTIES
        OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/gitdesk-qt.ico"
    )
endif()

target_include_directories(GitDeskQt PRIVATE src)

target_compile_definitions(GitDeskQt
    PRIVATE
        GITDESK_VERSION="${PROJECT_VERSION}"
)

target_link_libraries(GitDeskQt
    PRIVATE
        Qt6::Widgets
        Qt6::Network
        Qt6::Svg
        Qt6Keychain::Qt6Keychain
)

install(TARGETS GitDeskQt
    BUNDLE DESTINATION .
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

# End-to-end tests: drive the real main window against throw-away repositories.
# cmake -DGITDESK_BUILD_TESTS=ON …, then ctest (or run GitDeskQtTests directly).
option(GITDESK_BUILD_TESTS "Build the GitDesk Qt tests" OFF)
if(GITDESK_BUILD_TESTS)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    enable_testing()
    qt_add_executable(GitDeskQtTests
        tests/tst_operations.cpp
        ${GITDESK_SOURCES}
    )
    qt_add_resources(GitDeskQtTests "test_ui_images"
        PREFIX "/ui"
        BASE resources
        FILES
            resources/check.png
            resources/partial.png
            resources/icons/gitdesk-qt-256.png
    )
    target_include_directories(GitDeskQtTests PRIVATE src)
    target_compile_definitions(GitDeskQtTests PRIVATE GITDESK_VERSION="${PROJECT_VERSION}")
    target_link_libraries(GitDeskQtTests
        PRIVATE
            Qt6::Widgets
            Qt6::Network
            Qt6::Svg
            Qt6::Test
            Qt6Keychain::Qt6Keychain
    )
    add_test(NAME GitDeskQtTests COMMAND GitDeskQtTests)
endif()

if(UNIX AND NOT APPLE)
    install(FILES packaging/linux/gitdesk-qt.desktop
        DESTINATION ${CMAKE_INSTALL_DATADIR}/applications
    )
    foreach(size 16 24 32 48 64 128 256 512)
        install(FILES resources/icons/gitdesk-qt-${size}.png
            DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/${size}x${size}/apps
            RENAME gitdesk-qt.png
        )
    endforeach()
    install(FILES resources/icons/gitdesk-qt.svg
        DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps
    )
endif()
