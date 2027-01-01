#pragma once
#include "DumpProgressForm.hpp"
#include "DumpResultForm.hpp"
#include "model/snapshot.hpp"
#include "model/task_actions.hpp"

namespace TaskMambler {

// The Dumping process dialog while the dump is written. It closes when the dump is done, and
// Cancel stops the dump.
class TDumpProgressForm final : public Dcl::TForm {
public:
    explicit TDumpProgressForm(Dcl::TConstructionKey Key) : TForm(Key) {}
    DclForm_DumpProgressForm::Fields FormFields;

    void Finish(TActionResult Result)
    {
        Result_ = Result;
        FinishModal(Dcl::TModalResult::Accepted);
    }
    TActionResult Result() const { return Result_; }

private:
    TActionResult Result_ = TActionResult::Failed;
};

// The report of a written dump: the file's path, OK and Open file location.
class TDumpResultForm final : public Dcl::TForm {
public:
    explicit TDumpResultForm(Dcl::TConstructionKey Key) : TForm(Key) {}
    DclForm_DumpResultForm::Fields FormFields;

    void Handle_OpenLocationClicked(Dcl::TComponent& Sender);
};

// The Create dump file: writes a full memory dump of the process to the temporary folder on the
// thread pool while the progress dialog shows, then reports the file. A failed dump reports
// nothing.
void CreateDumpFile(Dcl::TForm& Owner, ITaskActions& Actions, const TProcessRow& Process);

} // namespace TaskMambler
