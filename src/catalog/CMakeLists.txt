add_library(EngineLabCatalog STATIC src/EngineCatalog.cpp src/EngineDesign.cpp src/SavedEngines.cpp
    src/SessionRecovery.cpp)
add_library(EngineLab::Catalog ALIAS EngineLabCatalog)
target_include_directories(EngineLabCatalog PUBLIC include)
target_link_libraries(EngineLabCatalog PUBLIC EngineLab::Foundation EngineLab::Serialization EngineLab::Calibration
    EngineLab::Exhaust
    yaml-cpp::yaml-cpp)
target_compile_features(EngineLabCatalog PUBLIC cxx_std_20)
enginelab_set_warnings(EngineLabCatalog)
