#pragma once
#include "app/command_line.hpp"

namespace TaskMambler {

class TMeasurement;
class TSingleInstance;

int RunRecovery(TLaunchMode Mode, TSingleInstance* Instance, TMeasurement* Measurement,
                std::optional<std::uint32_t> MeasureSeconds);

} // namespace TaskMambler
