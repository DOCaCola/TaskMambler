#include "app/startup_view.hpp"
#include "model/ui_text.hpp"
#include "app/shell_commands.hpp"
#include "app/usage.hpp"
#include <algorithm>
#include <filesystem>
#include <format>
#include <functional>
#include <numeric>
#include <stdexcept>

namespace TaskMambler {
namespace {

// Indexed by TStartupColumn.
const std::array<TColumnSpec, StartupColumnCount> ColumnSpecs{{
    {UiText(IDS_NAME), TCellAlignment::Left, false, false},
    {UiText(IDS_PUBLISHER), TCellAlignment::Left, false, false},
    {UiText(IDS_STATUS), TCellAlignment::Left, false, false},
    {UiText(IDS_STARTUP_IMPACT), TCellAlignment::Left, false, false,
     UiText(IDS_ABOUT_STARTUP_IMPACT)},
    {UiText(IDS_STARTUP_TYPE), TCellAlignment::Left, false, false},
    {UiText(IDS_DISK_I_O_AT_STARTUP), TCellAlignment::Right, false, true,
     UiText(IDS_ABOUT_STARTUP_DISK)},
    {UiText(IDS_CPU_AT_STARTUP), TCellAlignment::Right, false, true,
     UiText(IDS_ABOUT_STARTUP_CPU)},
    {UiText(IDS_RUNNING_NOW), TCellAlignment::Left, false, false},
    {UiText(IDS_DISABLED_TIME), TCellAlignment::Left, false, false},
    {UiText(IDS_COMMAND_LINE), TCellAlignment::Left, false, false},
}};

// Indexed by TStartupImpact.
const std::array<std::wstring_view, 5> ImpactNames{UiText(IDS_NOT_MEASURED), UiText(IDS_NONE), UiText(IDS_LOW), UiText(IDS_MEDIUM), UiText(IDS_HIGH)};

// The band above the table: the label in the header color and the value in black, packed
// at the right edge with 7 px to the right, 7 px above and 20 px below.
constexpr TCaptionStyle BiosTimeStyle{TFontRole::Body, TFontRole::Body,  TColorRole::HeaderLabel,
                                      TColorRole::StatValue, false, false, true};
constexpr int BiosTimeLineHeight = 15;

bool SameFile(std::wstring_view A, std::wstring_view B)
{
    return CompareText(A, B) == 0;
}

// The application leaves the type of packaged apps' startup tasks blank.
std::wstring_view TypeText(TStartupType Type)
{
    switch (Type) {
    case TStartupType::Registry: return UiText(IDS_REGISTRY);
    case TStartupType::Folder: return UiText(IDS_FOLDER);
    case TStartupType::Package: return {};
    }
    throw std::logic_error("Unknown startup type.");
}

// The disabled time: the local long date and the time without seconds.
std::wstring FormatDisabledTime(std::uint64_t FileTime)
{
    if (FileTime == 0) return {};
    const FILETIME Utc{static_cast<DWORD>(FileTime), static_cast<DWORD>(FileTime >> 32)};
    SYSTEMTIME UtcTime{}, Local{};
    if (!FileTimeToSystemTime(&Utc, &UtcTime) || !SystemTimeToTzSpecificLocalTime(nullptr, &UtcTime, &Local))
        return {};
    std::array<wchar_t, 128> Date{}, Time{};
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_LONGDATE | DATE_AUTOLAYOUT, &Local, nullptr, Date.data(),
                    static_cast<int>(Date.size()), nullptr);
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &Local, nullptr, Time.data(),
                    static_cast<int>(Time.size()));
    return std::wstring(Date.data()) + L' ' + Time.data();
}

// The first item of a menu section that follows a separator.
Dcl::TMenuItem& AddSectionItem(Dcl::TContextMenu& Menu)
{
    Menu.AddItem(Dcl::TMenuItemKind::Separator);
    return Menu.AddItem(Dcl::TMenuItemKind::Command);
}

} // namespace

TStartupView::TStartupView(Dcl::TConstructionKey Key, const TPageContext& Context)
    : TTablePage(Key, Context.Host, TTableKind::CaptionsTree, MakeColumns(Context.Settings.Startup, ColumnSpecs),
                 static_cast<std::uint32_t>(Context.Settings.Startup.SortColumn),
                 Context.Settings.Startup.SortDescending),
      Settings_(Context.Settings), Actions_(Context.Actions), Icons_(Context.Icons),
      BiosTime_(Create<TCaptionBar>(Style_, BiosTimeStyle)), Menu_(Create<Dcl::TContextMenu>()),
      ToggleItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      OpenLocationItem_(AddSectionItem(Menu_)),
      SearchItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)), PropertiesItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command))
{
    BiosTime_.SetGeometry(Dcl::TChildGeometry{{0, 0}, 100, BiosTimeLineHeight});
    BiosTime_.SetAlignWithMargins(true);
    BiosTime_.SetMargins({0, 7, 7, 20});
    BiosTime_.SetAlign(Dcl::TAlign::Top);
    BiosTime_.SetVisible(false);
    BiosTime_.SetParent(this);

    ToggleItem_.GetOnClick().Bind<&TStartupView::ToggleClicked>(*this);
    OpenLocationItem_.SetCaption(UiText(IDS_OPEN_FILE_LOCATION));
    OpenLocationItem_.GetOnClick().Bind<&TStartupView::OpenLocationClicked>(*this);
    SearchItem_.SetCaption(UiText(IDS_SEARCH_ONLINE));
    SearchItem_.GetOnClick().Bind<&TStartupView::SearchClicked>(*this);
    PropertiesItem_.SetCaption(UiText(IDS_PROPERTIES));
    PropertiesItem_.GetOnClick().Bind<&TStartupView::PropertiesClicked>(*this);
    Menu_.GetOnOpening().Bind<&TStartupView::MenuOpening>(*this);
}

void TStartupView::Apply(const std::shared_ptr<const TSnapshot>& Snapshot)
{
    const auto& Bios = Snapshot->System.LastBiosSeconds;
    BiosTime_.SetVisible(Bios.has_value());
    // The application formats the seconds with a period in every language.
    if (Bios) BiosTime_.SetTexts(UiText(IDS_LAST_BIOS_TIME), FormatUiText(IDS_SECONDS_FORMAT, *Bios));
    const bool Changed = Snapshot->Startup != Rows_;
    if (Changed) {
        Rows_ = Snapshot->Startup;
        TakeRows();
    }
    Icons_.UpdateFiles(TIconPage::Startup, Programs_);
    Icons_.UpdateLogos(Logos_);
    // Running now: a process runs the entry's program.
    for (std::size_t Index = 0; Index < Rows_->size(); ++Index)
        Running_[Index] = !Programs_[Index].empty() &&
                          std::ranges::any_of(*Snapshot->Processes, [&](const TProcessRow& Process) {
                              return SameFile(Process.Text->ImagePath, Programs_[Index]);
                          });
    Sort();
    Table_.RowsChanged();
    // The selected entry's state names the command.
    if (Changed) Host_.PageStateChanged();
}

void TStartupView::SetSearch(const TSearchQuery& Query)
{
    if (Query == Search_) return;
    Search_ = Query;
    if (!Rows_) return;
    Sort();
    Table_.RowsChanged();
    Host_.PageStateChanged();
}

void TStartupView::TakeRows()
{
    const auto& Rows = *Rows_;
    Keys_.clear();
    Programs_.clear();
    Logos_.clear();
    DisabledTimes_.clear();
    for (const auto& Row : Rows) {
        Keys_.push_back(std::hash<std::wstring>{}(Row.EntryId));
        Programs_.push_back(Row.ImagePath);
        if (Row.Type == TStartupType::Package) Logos_.push_back(Row.Logo);
        DisabledTimes_.push_back(FormatDisabledTime(Row.DisabledTime));
    }
    Running_.assign(Rows.size(), false);
}

void TStartupView::Sort()
{
    const auto& Rows = *Rows_;
    // The search shows the entries whose name or publisher matches.
    Order_.clear();
    for (std::size_t Index = 0; Index < Rows.size(); ++Index)
        if (Search_.MatchesText(Rows[Index].Name) || Search_.MatchesText(Rows[Index].Publisher))
            Order_.push_back(Index);
    const auto Column = Settings_.Startup.SortColumn;
    const bool Descending = Settings_.Startup.SortDescending;
    std::ranges::sort(Order_, [&](std::size_t IndexA, std::size_t IndexB) {
        const auto& A = Rows[IndexA];
        const auto& B = Rows[IndexB];
        int Order = 0;
        switch (Column) {
        case TStartupColumn::Name: Order = CompareText(A.Name, B.Name); break;
        case TStartupColumn::Publisher: Order = CompareText(A.Publisher, B.Publisher); break;
        case TStartupColumn::Status: Order = Compare(A.Enabled, B.Enabled); break;
        case TStartupColumn::Impact: Order = Compare(A.Impact, B.Impact); break;
        case TStartupColumn::Type: Order = CompareText(TypeText(A.Type), TypeText(B.Type)); break;
        case TStartupColumn::DiskAtStartup:
        case TStartupColumn::CpuAtStartup: break;
        case TStartupColumn::RunningNow: Order = Compare<bool>(Running_[IndexA], Running_[IndexB]); break;
        case TStartupColumn::DisabledTime: Order = Compare(A.DisabledTime, B.DisabledTime); break;
        case TStartupColumn::CommandLine: Order = CompareText(A.CommandLine, B.CommandLine); break;
        }
        if (Descending) Order = -Order;
        if (Order == 0) Order = CompareText(A.Name, B.Name);
        if (Order == 0) Order = Compare(A.EntryId, B.EntryId);
        return Order < 0;
    });
}

std::uint64_t TStartupView::Key(std::size_t Row) const
{
    return Keys_[Order_[Row]];
}

void TStartupView::FormatGroup(std::size_t, TShortText&) const
{
    throw std::logic_error("The Startup page has no group rows.");
}

// The application leaves the startup measurements blank without the boot diagnostics data.
void TStartupView::FormatCell(std::size_t Row, std::uint32_t ColumnId, TCellText& Cell) const
{
    const auto Index = Order_[Row];
    const auto& Item = (*Rows_)[Index];
    switch (static_cast<TStartupColumn>(ColumnId)) {
    case TStartupColumn::Name:
        Cell.Icon = Item.Type == TStartupType::Package ? Icons_.TileIcon(Item.Logo) : Icons_.FileIcon(Programs_[Index]);
        Cell.Text.Assign(Item.Name);
        break;
    case TStartupColumn::Publisher: Cell.Text.Assign(Item.Publisher); break;
    case TStartupColumn::Status: Cell.Text.Assign(Item.Enabled ? UiText(IDS_ENABLED) : UiText(IDS_DISABLED)); break;
    case TStartupColumn::Impact:
        Cell.Text.Assign(ImpactNames[static_cast<std::size_t>(Item.Impact)]);
        // The tooltip of an unmeasured impact.
        if (Item.Impact == TStartupImpact::NotMeasured)
            Cell.Description = UiText(IDS_STARTUP_IMPACT_NOT_MEASURED);
        break;
    case TStartupColumn::Type: Cell.Text.Assign(TypeText(Item.Type)); break;
    case TStartupColumn::DiskAtStartup:
    case TStartupColumn::CpuAtStartup: break;
    case TStartupColumn::RunningNow:
        if (Running_[Index]) Cell.Text.Assign(UiText(IDS_RUNNING));
        break;
    case TStartupColumn::DisabledTime: Cell.Text.Assign(DisabledTimes_[Index]); break;
    case TStartupColumn::CommandLine: Cell.Text.Assign(Item.CommandLine); break;
    }
}

void TStartupView::SetExpanded(std::size_t, bool)
{
    throw std::logic_error("Startup entries do not expand.");
}

void TStartupView::SetAllExpanded(bool)
{
    throw std::logic_error("Startup entries do not expand.");
}

void TStartupView::LayoutChanged(bool Sorted)
{
    StoreTableLayout(Settings_.Startup, Table_);
    if (!Sorted) return;
    Sort();
    Table_.RowsChanged();
}

bool TStartupView::SelectedDisabled() const
{
    const auto Row = Table_.Selected();
    return Row && !Entry(*Row).Enabled;
}

// Only an administrator changes the entries that start for every user.
bool TStartupView::SelectedChangeable() const
{
    const auto Row = Table_.Selected();
    return Row && (!Entry(*Row).MachineWide || Actions_.Administrator());
}

std::vector<TPageCommand> TStartupView::Commands() const
{
    // A packaged task's executable is no file that Open file location or Properties could
    // show.
    const auto Row = Table_.Selected();
    const bool HasProgram = Row && Entry(*Row).Type != TStartupType::Package;
    const bool Changeable = SelectedChangeable();
    const bool Disabled = SelectedDisabled();
    using enum TCommandPlacement;
    return {
        {UiText(IDS_ENABLE), UiText(IDS_HINT_ENABLE_STARTUP), Glyphs::Enable, Changeable && Disabled},
        {UiText(IDS_DISABLE), UiText(IDS_HINT_DISABLE_STARTUP), Glyphs::Disable, Changeable && !Disabled},
        {UiText(IDS_PROPERTIES), UiText(IDS_HINT_APP_PROPERTIES), Glyphs::Properties, HasProgram},
        {UiText(IDS_OPEN_FILE_LOCATION), UiText(IDS_HINT_OPEN_FILE_LOCATION), Glyphs::OpenFileLocation, HasProgram, Menu},
        {UiText(IDS_SEARCH_ONLINE), UiText(IDS_HINT_SEARCH_ONLINE), Glyphs::SearchOnline, Row.has_value(), Menu},
    };
}

// Enable, Disable, Properties, Open file location and Search online.
void TStartupView::RunCommand(std::size_t Index)
{
    switch (Index) {
    case 0:
    case 1: Toggle(); break;
    case 2: PropertiesClicked(*this); break;
    case 3: OpenLocationClicked(*this); break;
    case 4: SearchClicked(*this); break;
    }
}

void TStartupView::Toggle()
{
    const auto& Item = Entry(Table_.Selected().value());
    const auto Result = Actions_.SetStartupEnabled(Item.EntryId, !Item.Enabled);
    if (Result == TActionResult::Denied)
        MessageBoxW(GetAncestor(GetHandle(), GA_ROOT), UiText(IDS_ACCESS_IS_DENIED_THE_STARTUP_ENTRY_WAS_NOT).data(),
                    UiText(IDS_TASK_MAMBLER).data(), MB_OK | MB_ICONWARNING);
    else if (Result == TActionResult::Failed)
        MessageBoxW(GetAncestor(GetHandle(), GA_ROOT), UiText(IDS_THE_STARTUP_ENTRY_COULD_NOT_BE_CHANGED).data(), UiText(IDS_TASK_MAMBLER).data(),
                    MB_OK | MB_ICONWARNING);
    Host_.RefreshNow();
}

void TStartupView::MenuOpening(Dcl::TComponent&)
{
    // A packaged task's executable is no file that Open file location or Properties could
    // show.
    const auto Row = Table_.Selected();
    const bool HasProgram = Row && Entry(*Row).Type != TStartupType::Package;
    ToggleItem_.SetCaption(SelectedDisabled() ? UiText(IDS_ENABLE_MENU) : UiText(IDS_DISABLE_MENU));
    ToggleItem_.SetEnabled(SelectedChangeable());
    OpenLocationItem_.SetEnabled(HasProgram);
    SearchItem_.SetEnabled(Row.has_value());
    PropertiesItem_.SetEnabled(HasProgram);
}

void TStartupView::ToggleClicked(Dcl::TComponent&)
{
    Toggle();
}

void TStartupView::OpenLocationClicked(Dcl::TComponent&)
{
    ShellCommands::OpenFileLocation(Entry(Table_.Selected().value()).Program);
}

// The words are the program's file name and the entry's name, as for processes.
void TStartupView::SearchClicked(Dcl::TComponent&)
{
    const auto& Item = Entry(Table_.Selected().value());
    ShellCommands::SearchOnline(std::filesystem::path(Item.Program).filename().wstring() + L' ' + Item.Name);
}

void TStartupView::PropertiesClicked(Dcl::TComponent&)
{
    ShellCommands::ShowProperties(GetHandle(), Entry(Table_.Selected().value()).Program);
}

} // namespace TaskMambler
