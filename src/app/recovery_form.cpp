#include "app/recovery_form.hpp"
#include "RecoveryForm.hpp"
#include "app/com_apartment.hpp"
#include "app/measurement.hpp"
#include "app/single_instance.hpp"
#include "app/snapshot_worker.hpp"
#include "app/task_commands.hpp"
#include "model/format.hpp"
#include "system/recovery_source.hpp"
#include "system/windows_system.hpp"
#include <dcl/windows_application_events.hpp>
#include <dcl/windows_timer.hpp>
#include <algorithm>
#include <compare>
#include <numeric>

namespace TaskMambler {
namespace {

enum TField { NameField, Pid, Memory };

class TRecoveryRows final : public Dcl::TDataGridSource {
public:
    TSharedRows<TRecoveryProcess> Processes;
    TLaunchMode Mode = TLaunchMode::Normal;
    int SortField = Memory;
    bool Descending = true;

    int GetRowCount() const override { return static_cast<int>(Order_.size()); }
    const TRecoveryProcess& At(int Row) const { return (*Processes)[Order_[Row]]; }
    std::uint64_t GetRowId(int Row) const override { return At(Row).Key; }

    void GetValue(int Row, int Field, Dcl::TDataGridValue& Value) const override
    {
        const auto& Process = At(Row);
        switch (Field) {
        case NameField: Value.SetText(Process.ImageName); break;
        case Pid: Value.SetText(std::to_wstring(Process.ProcessId)); break;
        case Memory: Value.SetText(std::format(UserLocale(), L"{:L} K", Bytes(Process) / 1024)); break;
        }
    }

    void Sort()
    {
        Order_.resize(Processes->size());
        std::iota(Order_.begin(), Order_.end(), 0);
        std::ranges::sort(Order_, [&](int Left, int Right) {
            const auto& A = (*Processes)[Left];
            const auto& B = (*Processes)[Right];
            const auto Order = Compare(A, B);
            if (Order == 0) return A.ProcessId < B.ProcessId;
            return Descending ? Order > 0 : Order < 0;
        });
    }

private:
    std::uint64_t Bytes(const TRecoveryProcess& Row) const
    {
        return Mode == TLaunchMode::MemoryPressure ? Row.PrivateBytes : Row.PrivateWorkingSet;
    }

    std::strong_ordering Compare(const TRecoveryProcess& A, const TRecoveryProcess& B) const
    {
        if (SortField == NameField) return _wcsicmp(A.ImageName.c_str(), B.ImageName.c_str()) <=> 0;
        if (SortField == Pid) return A.ProcessId <=> B.ProcessId;
        return Bytes(A) <=> Bytes(B);
    }

    std::vector<int> Order_;
};

class TRecoveryForm final : public Dcl::TForm {
public:
    explicit TRecoveryForm(Dcl::TConstructionKey Key) : TForm(Key) {}
    DclForm_RecoveryForm::Fields FormFields;

    void Start(TLaunchMode Mode, TMeasurement* Measurement, std::optional<std::uint32_t> MeasureSeconds)
    {
        Measurement_ = Measurement;
        ChooseMode(Mode);
        Grid().SetSearchColumn(NameField);
        Grid().GetOnSelectionChange().Bind<&TRecoveryForm::SelectionChanged>(*this);
        Grid().GetOnColumnClick().Bind<&TRecoveryForm::ColumnClicked>(*this);
        FormFields.Field_EndTask.Get()->GetOnClick().Bind<&TRecoveryForm::EndTask>(*this);
        Create<Dcl::TApplicationEvents>().GetOnMessage().Bind<&TRecoveryForm::MessageArrived>(*this);

        Show(SW_SHOWNORMAL);
        if (IsIconic(GetHandle()) || !IsWindowVisible(GetHandle())) Show(SW_RESTORE);
        ::SetFocus(Grid().GetHandle());
        UpdateWindow(GetHandle());
        Worker_.emplace(Source_, GetContext().GetDispatcher(), Dcl::TComponentRef<Dcl::TComponent>(*this),
                        TSnapshotRequest{}, [this](const TCollectedSnapshot& Data) { Receive(Data); });
        if (Measurement_) Measurement_->LogFirstPaint();
        auto& Timer = Create<Dcl::TTimer>();
        Timer.SetInterval(1000);
        Timer.GetOnTimer().BindRuntime(*this, [this](Dcl::TComponent&) { Worker_->Request(); });
        if (MeasureSeconds) {
            auto& CloseTimer = Create<Dcl::TTimer>();
            CloseTimer.SetInterval(*MeasureSeconds * 1000);
            CloseTimer.GetOnTimer().BindRuntime(*this, [this](Dcl::TComponent&) { Close(); });
        }
    }

private:
    Dcl::TDataGrid& Grid() { return *FormFields.Field_Processes.Get(); }

    void ChooseMode(TLaunchMode Mode)
    {
        if (Rows_->Mode == Mode) return;
        Rows_->Mode = Mode;
        Rows_->SortField = Memory;
        Rows_->Descending = true;
        const auto Heading = UiText(Mode == TLaunchMode::MemoryPressure ? IDS_COMMIT_SIZE : IDS_MEMORY);
        const Dcl::TDataGridColumn Columns[]{
            {.Caption = std::wstring(UiText(IDS_NAME)), .Width = 188, .Frozen = true, .Field = NameField},
            {.Caption = std::wstring(UiText(IDS_PID)), .Width = 70, .Field = Pid},
            {.Caption = std::wstring(Heading), .Width = 120, .Alignment = Dcl::THeaderAlignment::Right, .Field = Memory},
        };
        Grid().SetColumns(Dcl::TDataGridColumns(Columns));
        Grid().SetSortIndicator(Memory, Dcl::TListSortIndicator::Descending);
        if (Rows_->Processes) Refresh(Rows_->Processes);
    }

    void MessageArrived(Dcl::TComponent&, const MSG& Message, bool& Handled)
    {
        if (Message.hwnd != GetHandle() || Message.message != TSingleInstance::ActivateMessage()) return;
        const auto Mode = static_cast<TLaunchMode>(Message.wParam);
        if (IsRecovery(Mode)) ChooseMode(Mode);
        if (GetWindowState() == Dcl::TWindowState::Minimized) Show(SW_RESTORE);
        SetForegroundWindow(GetHandle());
        Handled = true;
    }

    void ColumnClicked(Dcl::TComponent&, int Column, bool& Handled)
    {
        Handled = true;
        const int Field = Grid().GetColumns().Get(Column).Field;
        Rows_->Descending = Field == Rows_->SortField ? !Rows_->Descending : Field == Memory;
        Rows_->SortField = Field;
        Grid().SetSortIndicator(Column, Rows_->Descending ? Dcl::TListSortIndicator::Descending
                                                         : Dcl::TListSortIndicator::Ascending);
        if (Rows_->Processes) Refresh(Rows_->Processes);
    }

    void Receive(const TCollectedSnapshot& Data)
    {
        if (Measurement_) Measurement_->BeginRefresh();
        Refresh(Data.Snapshot->RecoveryProcesses);
        if (Measurement_) {
            RedrawWindow(GetHandle(), nullptr, nullptr, RDW_UPDATENOW | RDW_ALLCHILDREN);
            Measurement_->EndRefresh(Data.Snapshot->Sequence, "recovery", true, Data.CollectionCycles);
        }
    }

    void Refresh(TSharedRows<TRecoveryProcess> Processes)
    {
        const auto Selection = Grid().GetSelectedRows();
        const auto Keep = Selection.empty() ? 0 : Rows_->GetRowId(Selection.front());
        Rows_->Processes = std::move(Processes);
        Rows_->Sort();
        Grid().SetSource(Rows_);
        // The grid selects the first row when bound. Only an explicit selection
        // should enable End task, including after a selected process disappears.
        int Row = 0;
        while (Keep && Row < Rows_->GetRowCount() && Rows_->GetRowId(Row) != Keep) ++Row;
        if (Keep && Row < Rows_->GetRowCount())
            Grid().SetSelectedRows(std::span(&Row, 1));
        else
            Grid().SetSelectedRows({});
        InvalidateRect(Grid().GetHandle(), nullptr, FALSE);
        SelectionChanged(Grid());
    }

    const TRecoveryProcess* Selected()
    {
        const auto SelectedRows = Grid().GetSelectedRows();
        if (SelectedRows.empty()) return nullptr;
        const auto& Row = Rows_->At(SelectedRows.front());
        if (Row.ProcessId <= 4 || Row.ProcessId == GetCurrentProcessId()) return nullptr;
        return &Row;
    }

    void SelectionChanged(Dcl::TComponent&)
    {
        FormFields.Field_EndTask.Get()->SetEnabled(Selected() != nullptr);
    }

    void EndTask(Dcl::TComponent&)
    {
        const auto* Row = Selected();
        if (!Row) return;
        // A refresh can reorder or remove the row during the modal confirmation.
        const TProcessIdentity Identity{Row->ProcessId, Row->CreateTime};
        const auto Target = std::format(L"{} (PID {})", Row->ImageName, Row->ProcessId);
        if (!ConfirmCommand(GetHandle(), FormatUiText(IDS_CONFIRM_END_PROCESS, Target).c_str(),
                            UiText(IDS_END_PROCESS_WARNING).data(),
                            UiText(IDS_END_PROCESS).data()))
            return;
        const auto Result = EndRecoveryProcess(Identity);
        if (Result != TActionResult::NotFound) ReportFailure(GetHandle(), UiText(IDS_PROCESS_NOT_ENDED), Result);
        Worker_->Request();
    }

    TMeasurement* Measurement_ = nullptr;
    std::shared_ptr<TRecoveryRows> Rows_ = std::make_shared<TRecoveryRows>();
    TRecoverySource Source_;
    std::optional<TSnapshotWorker> Worker_;
};

} // namespace

int RunRecovery(TLaunchMode Mode, TSingleInstance* Instance, TMeasurement* Measurement,
                std::optional<std::uint32_t> MeasureSeconds)
{
    TComApartment Apartment;
    Dcl::TUiContext Context;
    Dcl::TApplication Application(Context);
    const auto Adapter = DclForm_RecoveryForm::MakeAdapter<TRecoveryForm>();
    Dcl::TCompiledFormLoadOptions Options;
    Options.RuntimeAdapter = &Adapter;
    auto Loaded = DclForm_RecoveryForm::Load(Context, Options);
    auto& Form = dynamic_cast<TRecoveryForm&>(Loaded.GetRoot());
    Form.Start(Mode, Measurement, MeasureSeconds);
    if (Instance) Instance->Publish(Form.GetHandle());
    const auto Result = Application.Run(Form);
    if (const auto Error = Application.GetLastException()) std::rethrow_exception(Error);
    return Result;
}

} // namespace TaskMambler
