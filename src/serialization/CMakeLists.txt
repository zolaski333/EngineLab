add_library(EngineLabSerialization STATIC src/JsonEngineSerializer.cpp src/YamlEngineSerializer.cpp
    src/EngineEditScope.cpp src/EngineFileVersion.cpp src/YamlJson.cpp)
add_library(EngineLab::Serialization ALIAS EngineLabSerialization)
target_include_directories(EngineLabSerialization PUBLIC include)
target_link_libraries(EngineLabSerialization PUBLIC EngineLab::Foundation nlohmann_json::nlohmann_json yaml-cpp::yaml-cpp)
# Written into every engine file (`enginelab_version`); only this file reads
# it, so a version bump recompiles one translation unit.
set_source_files_properties(src/EngineFileVersion.cpp PROPERTIES
    COMPILE_DEFINITIONS "ENGINELAB_VERSION=\"${PROJECT_VERSION}\"")
enginelab_set_warnings(EngineLabSerialization)
