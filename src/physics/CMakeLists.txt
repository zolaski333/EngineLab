add_library(EngineLabPhysics STATIC
    src/SimplifiedGasolinePhysics.cpp
    src/ConservativeGasSystem.cpp
    src/BurnedGasDissociation.cpp
    src/FlamePhysicsModel.cpp
    src/CompressionIgnitionModel.cpp
    src/FuelInjectionModel.cpp
    src/EndGasKnockModel.cpp
    src/MechanicalKinematics.cpp
    src/CylinderHeatTransferModel.cpp
    src/DuctWallHeatTransferModel.cpp)
target_sources(EngineLabPhysics PRIVATE src/IndicatedWorkModel.cpp)
target_sources(EngineLabPhysics PRIVATE src/ValveTrainModel.cpp src/HelmholtzRunnerModel.cpp)
target_sources(EngineLabPhysics PRIVATE src/CarburettorModel.cpp)
add_library(EngineLab::Physics ALIAS EngineLabPhysics)
target_include_directories(EngineLabPhysics PUBLIC include)
target_link_libraries(EngineLabPhysics PUBLIC EngineLab::Foundation)
enginelab_set_warnings(EngineLabPhysics)
