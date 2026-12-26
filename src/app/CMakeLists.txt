juce_add_gui_app(EngineLabApp
    PRODUCT_NAME "EngineLab"
    COMPANY_NAME "EngineLab"
    BUNDLE_ID "com.enginelab.desktop"
    VERSION "${PROJECT_VERSION}")
juce_generate_juce_header(EngineLabApp)
# Barlow Semi Condensed and IBM Plex Mono, with Inter and JetBrains Mono as
# their fallbacks for symbols (all SIL OFL 1.1), are compiled into the
# executable so the interface looks the same on every machine.
juce_add_binary_data(EngineLabFonts
    HEADER_NAME EngineLabFonts.h
    NAMESPACE EngineLabFonts
    SOURCES
        resources/fonts/BarlowSemiCondensed-Regular.ttf resources/fonts/BarlowSemiCondensed-Medium.ttf
        resources/fonts/BarlowSemiCondensed-SemiBold.ttf
        resources/fonts/IBMPlexMono-Regular.ttf resources/fonts/IBMPlexMono-Medium.ttf
        resources/fonts/Inter-Regular.ttf resources/fonts/JetBrainsMono-Medium.ttf)
target_sources(EngineLabApp PRIVATE
    src/Main.cpp src/MainComponent.cpp src/ActionMap.cpp src/AudioWorkshopWindow.cpp src/EcuTunerWindow.cpp
    src/FuelEditing.cpp src/FuelWindow.cpp src/EquipmentWindow.cpp src/PassByWindow.cpp src/WavRecorder.cpp
    src/WhySoundWindow.cpp include/enginelab/app/WhySoundWindow.hpp
    src/EngineDesignerWindow.cpp src/ExhaustDesignerWindow.cpp
    src/Theme.cpp src/Widgets.cpp src/DashboardModel.cpp src/TopBar.cpp src/ControlPanel.cpp
    src/EngineViewport.cpp src/SceneBuildQueue.cpp src/EngineScene.cpp src/ReadoutStrip.cpp src/DynoPanel.cpp src/SidePanel.cpp src/StatusBar.cpp
    src/UnitFormat.cpp include/enginelab/app/UnitFormat.hpp
    src/ListeningRoomSettings.cpp include/enginelab/app/ListeningRoomSettings.hpp
    src/StartupOptions.cpp include/enginelab/app/StartupOptions.hpp
    src/AppLog.cpp include/enginelab/app/AppLog.hpp
    src/GraphicsProbe.cpp include/enginelab/app/GraphicsProbe.hpp
    src/HelpWindow.cpp include/enginelab/app/HelpWindow.hpp
    src/UiBench.cpp include/enginelab/app/UiBench.hpp
    src/TopMenus.cpp include/enginelab/app/TopMenus.hpp
    src/MainLayout.cpp include/enginelab/app/MainLayout.hpp
    src/DataLogViewerWindow.cpp include/enginelab/app/DataLogViewerWindow.hpp
    src/OffByDefaultWindow.cpp include/enginelab/app/OffByDefaultWindow.hpp
    src/AccuracySheetWindow.cpp include/enginelab/app/AccuracySheetWindow.hpp
    include/enginelab/app/MainComponent.hpp include/enginelab/app/ActionMap.hpp
    include/enginelab/app/AudioWorkshopWindow.hpp
    include/enginelab/app/EcuTunerWindow.hpp
    include/enginelab/app/FuelEditing.hpp include/enginelab/app/FuelWindow.hpp
    include/enginelab/app/EngineDesignerWindow.hpp include/enginelab/app/ExhaustDesignerWindow.hpp
    include/enginelab/app/Theme.hpp include/enginelab/app/Widgets.hpp
    include/enginelab/app/DashboardModel.hpp include/enginelab/app/TopBar.hpp
    include/enginelab/app/ControlPanel.hpp include/enginelab/app/EngineViewport.hpp
    include/enginelab/app/EngineScene.hpp
    include/enginelab/app/ReadoutStrip.hpp include/enginelab/app/DynoPanel.hpp
    include/enginelab/app/SidePanel.hpp include/enginelab/app/StatusBar.hpp)
target_include_directories(EngineLabApp PRIVATE include)
target_link_libraries(EngineLabApp PRIVATE
    EngineLab::Audio EngineLab::Runtime EngineLab::Diagnostics EngineLab::Serialization EngineLab::Catalog
    EngineLab::Calibration EngineLab::Render EngineLab::Scripting EngineLabFonts
    EngineLabJuce
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags)
target_compile_definitions(EngineLabApp PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    ENGINELAB_CATALOG_ROOT="${CMAKE_SOURCE_DIR}")
enginelab_set_warnings(EngineLabApp)
