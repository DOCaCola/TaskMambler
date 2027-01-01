#pragma once
#include "model/settings.hpp"
#include "model/snapshot.hpp"
#include "model/task_actions.hpp"
#include <dcl/windows.hpp>

namespace TaskMambler {

// Whether the application offers its live kernel memory dumps on the process, which it does for
// the System process only.
bool OffersLiveKernelDump(const TProcessRow& Process);

// The Create live kernel memory dump file: checks the rights, captures the dump on a worker
// thread while the progress dialog shows, and reports the file or the failure. A failed capture
// can be tried again up to five times in all.
void CreateLiveKernelDump(Dcl::TForm& Owner, ITaskActions& Actions, TLiveDumpKind Kind,
                          const TLiveDumpSettings& Settings);

} // namespace TaskMambler
