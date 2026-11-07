set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Optimization flags for Release build type
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} -O3 -mtune=native -ffast-math -fomit-frame-pointer")
endif()

set(SOURCES
    window.hpp
    window.cpp

    material_manager.hpp
    material_manager.cpp

    sanitize.hpp

    set_manager.hpp
    set_manager.cpp

    save_manager.hpp
    save_manager.cpp

    grid.hpp
    grid.cpp

    icon_manager.hpp
    icon_manager.cpp

    ui.hpp
    ui.cpp

    ui_widgets.hpp
    ui_widgets.cpp

    ui_theme.hpp
    ui_theme.cpp

    ui_modals.hpp
    ui_modals.cpp

    ui_thumbnails.hpp
    ui_thumbnails.cpp

    ui_shortcuts.hpp
    ui_shortcuts.cpp

    ui_advanced.hpp
    ui_advanced.cpp

    ui_workshop.hpp
    ui_workshop.cpp

    ui_tutorial.hpp
    ui_tutorial.cpp

    ui_onboarding.hpp
    ui_onboarding.cpp

    ui_rule_editor.hpp
    ui_rule_editor.cpp

    ui_material_editor.hpp
    ui_material_editor.cpp

    ui_set_manager.hpp
    ui_set_manager.cpp

    ui_save_manager.hpp
    ui_save_manager.cpp

    undo_manager.hpp
    undo_manager.cpp

    config_manager.hpp
    config_manager.cpp

    shortcut_manager.hpp
    shortcut_manager.cpp

    vulkan.hpp
    vulkan.cpp

    workshop_cache.hpp
    workshop_cache.cpp

    workshop_client.hpp
    workshop_client.cpp

    toast_manager.hpp
    toast_manager.cpp

    workshop_item_editor.hpp
    workshop_item_editor.cpp

    sha256.hpp
    sha256.cpp

    miniz.h
    zip_util.hpp
    zip_util.cpp

    ipc.hpp
    ipc.cpp

    main.cpp
)

set(RESOURCES
    resources/icons_embedded.h
    resources/roboto_ttf.h
    resources/sand3_png.h
    resources/simulation_spv.h
)

find_package(Threads REQUIRED)

if (WIN32)
    set(RESOURCES ${RESOURCES} "resources/sand3.rc")
endif()

add_executable(sand3 ${SOURCES} ${RESOURCES})

target_link_libraries(sand3 PRIVATE fmt::fmt SDL3::SDL3-static Threads::Threads imgui nlohmann_json::nlohmann_json volk::volk CURL::libcurl)
target_compile_definitions(sand3 PRIVATE HAVE_CURL)
if (WIN32)
    target_link_libraries(sand3 PRIVATE ws2_32 crypt32 secur32 bcrypt)
endif()
target_include_directories(sand3 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} "${PROJECT_SOURCE_DIR}/third_party/volk")

if(WIN32)
    set_target_properties(sand3 PROPERTIES WIN32_EXECUTABLE TRUE)
    target_link_options(sand3 PRIVATE -static -mwindows)
endif()

set_property(TARGET sand3 PROPERTY CXX_STANDARD 20)