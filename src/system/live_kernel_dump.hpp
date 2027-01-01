#pragma once
#include "model/task_actions.hpp"
#include <cstdint>
#include <memory>

// The live kernel memory dumps (Create live kernel memory dump file on the System process), which
// the kernel writes through NtSystemDebugControl.
namespace TaskMambler::LiveKernelDump {

// Whether CrashControl's FullLiveReportsMax is 0, read.
bool Disabled();
// Enables SeDebugPrivilege in the process token. Returns whether the token holds it.
bool EnableDebugPrivilege();
// Creates the dump file as ITaskActions::CreateLiveKernelDump describes.
std::unique_ptr<ILiveKernelDump> Create(std::int32_t& Error);

} // namespace TaskMambler::LiveKernelDump
