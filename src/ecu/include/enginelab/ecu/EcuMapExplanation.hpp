#pragma once

#include <enginelab/foundation/EngineTypes.hpp>

#include <string>
#include <string_view>

namespace enginelab {

/** One line on a map being tuned: its value where the engine runs, what the
 *  ECU applies, and why the two differ ("Map 28.0 deg, applied 22.5: knock
 *  limit -4.0, knock control -1.5"). UTF-8. Spark, mixture and boost maps;
 *  empty for any other entry, and with the engine stopped. */
[[nodiscard]] std::string explainAppliedValue(std::string_view calibrationId, const EngineConfig& config,
                                              const EngineState& state);

} // namespace enginelab
