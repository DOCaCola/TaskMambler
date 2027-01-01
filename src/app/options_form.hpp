#pragma once
#include "OptionsForm.hpp"
#include "model/settings.hpp"
#include "system/administrator_start.hpp"
#include "system/handles.hpp"
#include "system/task_manager.hpp"
#include <functional>
#include <optional>

namespace TaskMambler {

// The settings that the Preferences dialog shows. Reset all settings returns them to their
// defaults and leaves the rest, such as column layouts.
struct TOptions {
    TAppTheme AppTheme;
    std::optional<TPageId> DefaultPage;
    TUpdateSpeed UpdateSpeed;
    bool AlwaysOnTop;
    bool MinimizeOnUse;
    bool HideWhenMinimized;
    bool ShowFullAccountName;
    bool ShowAllProcessHistory;
    bool ConfirmEfficiencyMode;
    bool SmoothGraphs;
    bool ShowCpuFractions;
    bool HighlightNewProcesses;
    bool ShowExitedProcesses;
    TLiveDumpSettings LiveDump;
    bool operator==(const TOptions&) const = default;
};

// The Preferences dialog, a property sheet that gathers Task Mambler's settings. The changes take
// effect with OK or Apply, and Cancel keeps what Apply has already written, as in Windows
// property sheets.
class TOptionsForm final : public Dcl::TForm {
public:
    explicit TOptionsForm(Dcl::TConstructionKey Key) : TForm(Key) {}
    DclForm_OptionsForm::Fields FormFields;

    // Shows the options of Settings. Applied runs after the dialog has written its choices.
    // CanRestart tells whether a restart of this window would follow Always start as administrator.
    void Start(TSettings& Settings, std::function<void()> Applied, bool CanRestart);
    // Writes the chosen options to the settings when they differ from them.
    void Apply();
    TOptions Chosen() const;
    // Whether the user accepted the offer to restart as administrator.
    bool RestartChosen() const { return RestartChosen_; }

    void Handle_ChoiceChanged(Dcl::TComponent& Sender);
    void Handle_OptionChanged(Dcl::TComponent& Sender);
    void Handle_ResetClicked(Dcl::TComponent& Sender);
    void Handle_ApplyClicked(Dcl::TComponent& Sender);
    void Handle_FormKeyDown(Dcl::TComponent& Sender, Dcl::TKeyEventArgs& Args);
    void Handle_RefreshRegistrations(Dcl::TComponent& Sender);
    void Handle_DefaultClicked(Dcl::TComponent& Sender);
    void Handle_AdministratorStartChanged(Dcl::TComponent& Sender);

private:
    void Display(const TOptions& Options);
    void RefreshDefault();
    // Shows and returns the state of the scheduled task, which is separate from the options.
    TAdministratorStart RefreshAdministratorStart();
    // Calls AdministratorStartChangeEnded once the maintenance process ends.
    void AwaitAdministratorStartChange(TUniqueHandle Process, bool Enable);
    void AdministratorStartChangeEnded(bool Enable);
    // Include nonessential pages depends on Capture hypervisor pages, and Reset all settings
    // is available while an option differs from its default. Apply is available while the
    // choices differ from the settings.
    void UpdateStates();

    // The controls on the sheets. The generated fields cover only the form's own components,
    // and the generator makes each sheet own its contents.
    struct TSheetControls {
        Dcl::TComponentRef<Dcl::TComboBox> AppThemeCombo;
        Dcl::TComponentRef<Dcl::TComboBox> DefaultPageCombo;
        Dcl::TComponentRef<Dcl::TComboBox> UpdateSpeedCombo;
        Dcl::TComponentRef<Dcl::TCheckBox> AlwaysOnTopBox;
        Dcl::TComponentRef<Dcl::TCheckBox> MinimizeOnUseBox;
        Dcl::TComponentRef<Dcl::TCheckBox> HideWhenMinimizedBox;
        Dcl::TComponentRef<Dcl::TCheckBox> FullAccountNameBox;
        Dcl::TComponentRef<Dcl::TCheckBox> AllProcessHistoryBox;
        Dcl::TComponentRef<Dcl::TCheckBox> ConfirmEfficiencyBox;
        Dcl::TComponentRef<Dcl::TCheckBox> SmoothGraphsBox;
        Dcl::TComponentRef<Dcl::TCheckBox> CpuFractionsBox;
        Dcl::TComponentRef<Dcl::TCheckBox> NewProcessesBox;
        Dcl::TComponentRef<Dcl::TCheckBox> ExitedProcessesBox;
        Dcl::TComponentRef<Dcl::TCheckBox> AbortDumpBox;
        Dcl::TComponentRef<Dcl::TCheckBox> HypervisorPagesBox;
        Dcl::TComponentRef<Dcl::TCheckBox> NonEssentialPagesBox;
        Dcl::TComponentRef<Dcl::TCheckBox> UserPagesBox;
        Dcl::TComponentRef<Dcl::TLabel> DefaultStatus;
        Dcl::TComponentRef<Dcl::TLabel> DefaultDescription;
        Dcl::TComponentRef<Dcl::TButton> ChangeDefaultButton;
        Dcl::TComponentRef<Dcl::TCheckBox> AdministratorStartBox;
        Dcl::TComponentRef<Dcl::TLabel> AdministratorStartStatus;
    };
    TSheetControls Controls_;
    std::optional<TTaskManagerAction> DefaultAction_;
    bool AdministratorStart_ = false;
    bool ChangingAdministratorStart_ = false;
    bool CanRestart_ = false;
    bool RestartChosen_ = false;
    TSettings* Settings_ = nullptr;
    std::function<void()> Applied_;
};

// Shows the Preferences dialog over Owner. Each time it writes the chosen options to Settings,
// with Apply or OK, it runs Applied. Returns whether the user chose to restart as administrator,
// which CanRestart allows the dialog to offer.
bool EditOptions(Dcl::TForm& Owner, TSettings& Settings, std::function<void()> Applied, bool CanRestart);

// Separate interactive maintenance processes. No settings or monitor windows are opened.
int ConfirmTaskManagerChange(TTaskManagerAction Action);
int ConfirmAdministratorStartChange(bool Enable);

} // namespace TaskMambler
