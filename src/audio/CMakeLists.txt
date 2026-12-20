add_library(EngineLabAudio STATIC
    src/AcousticExhaustNetwork.cpp
    src/AcousticIntakeNetwork.cpp
    src/ExhaustJetNoise.cpp
    src/ExportFiles.cpp
    src/MufflerFlowNoise.cpp
    src/ForcedInductionAcoustics.cpp
    src/FreeFieldObserver.cpp
    src/ImpulseResponseLoader.cpp
    src/ListeningRoom.cpp
    src/LoopPackExporter.cpp
    src/OfflineAudioExporter.cpp
    src/OfflineRenderChain.cpp
    src/PassByMicrophone.cpp
    src/PipeRadiationModel.cpp
    src/RealtimeEngineAudio.cpp
    src/RealtimeConvolutionBank.cpp
    src/StructuralModalRadiator.cpp)
add_library(EngineLab::Audio ALIAS EngineLabAudio)
target_include_directories(EngineLabAudio PUBLIC include)
target_link_libraries(EngineLabAudio PUBLIC EngineLab::Runtime EngineLabJuce
    PRIVATE nlohmann_json::nlohmann_json)
enginelab_set_warnings(EngineLabAudio)
