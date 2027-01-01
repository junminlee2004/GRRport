# SPDX-FileCopyrightText: Copyright 2026 GRRport
# SPDX-License-Identifier: GPL-2.0-or-later

if (WIN32)
    target_sources(grrport PRIVATE
        ${CMAKE_CURRENT_LIST_DIR}/art.cpp
        ${CMAKE_CURRENT_LIST_DIR}/art.h
        ${CMAKE_CURRENT_LIST_DIR}/audio_devices.cpp
        ${CMAKE_CURRENT_LIST_DIR}/audio_devices.h
        ${CMAKE_CURRENT_LIST_DIR}/folder_picker.cpp
        ${CMAKE_CURRENT_LIST_DIR}/folder_picker.h
        ${CMAKE_CURRENT_LIST_DIR}/input_config.cpp
        ${CMAKE_CURRENT_LIST_DIR}/input_config.h
        ${CMAKE_CURRENT_LIST_DIR}/key_bindings.cpp
        ${CMAKE_CURRENT_LIST_DIR}/key_bindings.h
        ${CMAKE_CURRENT_LIST_DIR}/launcher.cpp
        ${CMAKE_CURRENT_LIST_DIR}/launcher.h
        ${CMAKE_CURRENT_LIST_DIR}/pad_commands.cpp
        ${CMAKE_CURRENT_LIST_DIR}/pad_commands.h
        ${CMAKE_CURRENT_LIST_DIR}/pad_navigation.cpp
        ${CMAKE_CURRENT_LIST_DIR}/pad_navigation.h
        ${CMAKE_CURRENT_LIST_DIR}/pad_test.cpp
        ${CMAKE_CURRENT_LIST_DIR}/pad_test.h
        ${CMAKE_CURRENT_LIST_DIR}/pad_test_dialog.cpp
        ${CMAKE_CURRENT_LIST_DIR}/pad_test_dialog.h
        ${CMAKE_CURRENT_LIST_DIR}/save_import.cpp
        ${CMAKE_CURRENT_LIST_DIR}/save_import.h
        ${CMAKE_CURRENT_LIST_DIR}/setup_dialog.cpp
        ${CMAKE_CURRENT_LIST_DIR}/setup_dialog.h
        ${CMAKE_CURRENT_LIST_DIR}/setup_layout.h
        ${CMAKE_CURRENT_LIST_DIR}/trophy_viewer.cpp
        ${CMAKE_CURRENT_LIST_DIR}/trophy_viewer.h
        ${CMAKE_CURRENT_LIST_DIR}/updater.cpp
        ${CMAKE_CURRENT_LIST_DIR}/updater.h)

    target_link_libraries(grrport PRIVATE comctl32 gdiplus shlwapi)

    # The game's name, and a Windows program: the launcher is its first window, with no console.
    set_target_properties(grrport PROPERTIES OUTPUT_NAME "Gravity Rush Remastered™" WIN32_EXECUTABLE TRUE)
    if (MSVC)
        # The Setup dialog's controls take the themed look of version 6 of the common controls.
        string(CONCAT GRRPORT_COMMON_CONTROLS
            "/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' "
            "version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' "
            "language='*'")
        target_link_options(grrport PRIVATE /ENTRY:mainCRTStartup "${GRRPORT_COMMON_CONTROLS}")
    endif()
elseif (UNIX AND NOT ANDROID)
    # The same launcher with Qt's widgets, on Linux and macOS. Its classes need no moc.
    find_package(Qt6 6.4 REQUIRED COMPONENTS Widgets)
    target_sources(grrport PRIVATE
        ${CMAKE_CURRENT_LIST_DIR}/audio_devices.cpp
        ${CMAKE_CURRENT_LIST_DIR}/audio_devices.h
        ${CMAKE_CURRENT_LIST_DIR}/input_config.cpp
        ${CMAKE_CURRENT_LIST_DIR}/input_config.h
        ${CMAKE_CURRENT_LIST_DIR}/launcher.h
        ${CMAKE_CURRENT_LIST_DIR}/pad_commands.cpp
        ${CMAKE_CURRENT_LIST_DIR}/pad_commands.h
        ${CMAKE_CURRENT_LIST_DIR}/pad_test.cpp
        ${CMAKE_CURRENT_LIST_DIR}/pad_test.h
        ${CMAKE_CURRENT_LIST_DIR}/qt/art.cpp
        ${CMAKE_CURRENT_LIST_DIR}/qt/art.h
        ${CMAKE_CURRENT_LIST_DIR}/qt/displays.cpp
        ${CMAKE_CURRENT_LIST_DIR}/qt/displays.h
        ${CMAKE_CURRENT_LIST_DIR}/qt/key_bindings.cpp
        ${CMAKE_CURRENT_LIST_DIR}/qt/key_bindings.h
        ${CMAKE_CURRENT_LIST_DIR}/qt/launcher.cpp
        ${CMAKE_CURRENT_LIST_DIR}/qt/pad_navigation.cpp
        ${CMAKE_CURRENT_LIST_DIR}/qt/pad_navigation.h
        ${CMAKE_CURRENT_LIST_DIR}/qt/pad_test_dialog.cpp
        ${CMAKE_CURRENT_LIST_DIR}/qt/pad_test_dialog.h
        ${CMAKE_CURRENT_LIST_DIR}/qt/recompile.cpp
        ${CMAKE_CURRENT_LIST_DIR}/qt/recompile.h
        ${CMAKE_CURRENT_LIST_DIR}/qt/setup_dialog.cpp
        ${CMAKE_CURRENT_LIST_DIR}/qt/setup_dialog.h
        ${CMAKE_CURRENT_LIST_DIR}/qt/style.cpp
        ${CMAKE_CURRENT_LIST_DIR}/qt/style.h
        ${CMAKE_CURRENT_LIST_DIR}/qt/text.cpp
        ${CMAKE_CURRENT_LIST_DIR}/qt/text.h
        ${CMAKE_CURRENT_LIST_DIR}/qt/trophy_viewer.cpp
        ${CMAKE_CURRENT_LIST_DIR}/qt/trophy_viewer.h
        ${CMAKE_CURRENT_LIST_DIR}/qt/video_card.cpp
        ${CMAKE_CURRENT_LIST_DIR}/qt/video_card.h
        ${CMAKE_CURRENT_LIST_DIR}/save_import.cpp
        ${CMAKE_CURRENT_LIST_DIR}/save_import.h
        ${CMAKE_CURRENT_LIST_DIR}/setup_layout.h
        ${CMAKE_CURRENT_LIST_DIR}/updater.cpp
        ${CMAKE_CURRENT_LIST_DIR}/updater.h)
    target_link_libraries(grrport PRIVATE Qt6::Widgets)
    target_compile_definitions(grrport PRIVATE QT_NO_KEYWORDS)
endif()
