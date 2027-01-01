#include "app/services_view.hpp"
#include "model/ui_text.hpp"
#include "app/shell_commands.hpp"
#include "app/task_commands.hpp"
#include "app/usage.hpp"
#include <shellapi.h>
#include <algorithm>
#include <array>
#include <format>
#include <functional>
#include <stdexcept>
#include <system_error>

namespace TaskMambler {
namespace {

using enum Dcl::THeaderAlignment;

// Indexed by TServiceColumn.
const std::array<TListColumnSpec, ServiceColumnCount> ColumnSpecs{{
    {UiText(IDS_NAME), Left, false, ShrinkableWidth, UiText(IDS_TIP_SERVICE_NAME)},
    {UiText(IDS_PID), Left, false, 50, UiText(IDS_TIP_SERVICE_PID)},
    {UiText(IDS_DESCRIPTION), Left, false, FillWidth, UiText(IDS_TIP_SERVICE_DESCRIPTION)},
    {UiText(IDS_STATUS), Left, false, FlexibleWidth, UiText(IDS_TIP_SERVICE_STATUS)},
    {UiText(IDS_GROUP), Left, false, FlexibleWidth, UiText(IDS_TIP_SERVICE_GROUP)},
}};

// The Services console, which Open Services opens. Its Shell icon marks the rows and the link.
constexpr std::wstring_view ServicesConsole = L"%SystemRoot%\\System32\\services.msc";

int CompareColumn(TServiceColumn Column, const TServiceRow& A, const TServiceRow& B)
{
    switch (Column) {
    case TServiceColumn::Name: return CompareText(A.Name, B.Name);
    case TServiceColumn::ProcessId: return Compare(A.ProcessId, B.ProcessId);
    case TServiceColumn::Description: return CompareText(A.Description, B.Description);
    case TServiceColumn::Status: return CompareText(ServiceStatusText(A.Status), ServiceStatusText(B.Status));
    case TServiceColumn::Group: return CompareText(A.Group, B.Group);
    }
    throw std::invalid_argument("Unknown Services column.");
}

std::wstring ExpandedPath(std::wstring_view Path)
{
    const std::wstring Source(Path);
    std::array<wchar_t, MAX_PATH> Buffer{};
    ExpandEnvironmentStringsW(Source.c_str(), Buffer.data(), static_cast<DWORD>(Buffer.size()));
    return Buffer.data();
}

// A copy of the Services console's small Shell icon in an image list of its own. The Shell
// may discard the entry of its own image list while the page lives.
TImageList ServicesConsoleIcon()
{
    const auto Path = ExpandedPath(ServicesConsole);
    SHFILEINFOW Information{};
    if (!SHGetFileInfoW(Path.c_str(), 0, &Information, sizeof(Information), SHGFI_ICON | SHGFI_SMALLICON))
        throw std::runtime_error("The Services console has no Shell icon.");
    const TIcon Icon(Information.hIcon);
    TImageList List(ImageList_Create(GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
                                     ILC_COLOR32 | ILC_MASK, 1, 0));
    if (!List) throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "ImageList_Create");
    if (ImageList_ReplaceIcon(List.get(), -1, Icon.get()) < 0)
        throw std::runtime_error("The Services console's icon cannot be added to the image list.");
    return List;
}

} // namespace

TServicesView::TServicesView(Dcl::TConstructionKey Key, const TPageContext& Context)
    : TListPage(Key, Context.Host, UiText(IDS_SERVICES), ColumnSpecs, {}, ToListLayout(Context.Settings.Services),
                ToListLayout(DefaultServicesSettings()), Context.Settings.FitListColumns),
      Actions_(Context.Actions), Settings_(Context.Settings), ServiceIcon_(ServicesConsoleIcon()),
      Menu_(Create<Dcl::TContextMenu>()), StartItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      StopItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)), RestartItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      OpenServicesItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      SearchItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      GoToDetailsItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command))
{
    SetRowImages(ServiceIcon_.get());
    StartItem_.SetCaption(UiText(IDS_START));
    StartItem_.GetOnClick().Bind<&TServicesView::StartClicked>(*this);
    StopItem_.SetCaption(UiText(IDS_STOP_SERVICE_MENU));
    StopItem_.GetOnClick().Bind<&TServicesView::StopClicked>(*this);
    RestartItem_.SetCaption(UiText(IDS_RESTART));
    RestartItem_.GetOnClick().Bind<&TServicesView::RestartClicked>(*this);
    Menu_.InsertItem(3, Dcl::TMenuItemKind::Separator);
    OpenServicesItem_.SetCaption(UiText(IDS_OPEN_SERVICES_SERVICES_MENU));
    OpenServicesItem_.GetOnClick().Bind<&TServicesView::OpenServicesClicked>(*this);
    SearchItem_.SetCaption(UiText(IDS_SEARCH_ONLINE_SERVICES_MENU));
    SearchItem_.GetOnClick().Bind<&TServicesView::SearchClicked>(*this);
    GoToDetailsItem_.SetCaption(UiText(IDS_GO_TO_DETAILS_SERVICES_MENU));
    GoToDetailsItem_.GetOnClick().Bind<&TServicesView::GoToDetailsClicked>(*this);
    Menu_.GetOnOpening().Bind<&TServicesView::MenuOpening>(*this);
    SetRowMenu(Menu_);
}

// Successive snapshots share the service list while no service changed, so the rows only
// change with a new list.
void TServicesView::Apply(const std::shared_ptr<const TSnapshot>& Snapshot)
{
    if (Snapshot->Services == Services_) return;
    const auto Keep = SelectionKeys();
    Services_ = Snapshot->Services;
    ShowRows(Keep);
}

void TServicesView::SetSearch(const TSearchQuery& Query)
{
    if (Query == Search_) return;
    Search_ = Query;
    if (Services_) ShowRows(SelectionKeys());
}

void TServicesView::ShowRows(const TSelectionKeys& Keep)
{
    Rows_.clear();
    for (const auto& Service : *Services_)
        if (Search_.MatchesText(Service.Name) || Search_.MatchesText(Service.Description) ||
            (Service.ProcessId != 0 && Search_.MatchesProcessId(Service.ProcessId)))
            Rows_.push_back(&Service);
    RowsChanged(Keep);
}

std::uint64_t TServicesView::RowKey(int Row) const
{
    return std::hash<std::wstring>{}(Rows_[static_cast<std::size_t>(Row)]->Name);
}

void TServicesView::Sort()
{
    const auto& Order = Layout();
    const auto Column = static_cast<TServiceColumn>(Order.SortColumn);
    std::ranges::stable_sort(Rows_, [&](const TServiceRow* A, const TServiceRow* B) {
        auto Result = CompareColumn(Column, *A, *B);
        if (Result == 0) Result = CompareText(A->Name, B->Name);
        return Order.SortDescending ? Result > 0 : Result < 0;
    });
}

void TServicesView::StoreLayout()
{
    Settings_.Services = FromListLayout<TServiceColumn>(Layout());
}

void TServicesView::FormatCell(int Row, std::uint32_t Column, std::wstring& Text) const
{
    const auto& Service = *Rows_[static_cast<std::size_t>(Row)];
    switch (static_cast<TServiceColumn>(Column)) {
    case TServiceColumn::Name: Text = Service.Name; break;
    case TServiceColumn::ProcessId:
        if (Service.ProcessId != 0) std::format_to(std::back_inserter(Text), L"{}", Service.ProcessId);
        break;
    case TServiceColumn::Description: Text = Service.Description; break;
    case TServiceColumn::Status: Text = ServiceStatusText(Service.Status); break;
    case TServiceColumn::Group: Text = Service.Group; break;
    }
}

std::vector<TPageCommand> TServicesView::Commands() const
{
    // Start applies when a selected service is not active, Stop, Restart and Go to details when
    // one is.
    const auto Rows = SelectedRows();
    const bool AnyActive = std::ranges::any_of(Rows, [this](int Row) { return Active(*Rows_[static_cast<std::size_t>(Row)]); });
    const bool AnyInactive =
        std::ranges::any_of(Rows, [this](int Row) { return !Active(*Rows_[static_cast<std::size_t>(Row)]); });
    using enum TCommandPlacement;
    return {
        {UiText(IDS_START), UiText(IDS_HINT_START_SERVICE), Glyphs::Start, AnyInactive},
        {UiText(IDS_STOP_SERVICE), UiText(IDS_HINT_STOP_SERVICE), Glyphs::Stop, AnyActive},
        {UiText(IDS_RESTART), UiText(IDS_HINT_RESTART_SERVICE), Glyphs::Restart, AnyActive},
        {UiText(IDS_OPEN_SERVICES), UiText(IDS_HINT_OPEN_SERVICES), Glyphs::OpenServices, true, Toolbar, true},
        {UiText(IDS_GO_TO_DETAILS), UiText(IDS_HINT_GO_TO_DETAILS), Glyphs::GoToDetails, AnyActive, Menu},
        {UiText(IDS_SEARCH_ONLINE), UiText(IDS_HINT_SEARCH_ONLINE), Glyphs::SearchOnline, !Rows.empty(), Menu},
    };
}

// Start, Stop, Restart, Open Services, Go to details and Search online.
void TServicesView::RunCommand(std::size_t Index)
{
    switch (Index) {
    case 0: Control(TServiceCommand::Start); break;
    case 1: Control(TServiceCommand::Stop); break;
    case 2: Control(TServiceCommand::Restart); break;
    case 3: ShellCommands::OpenServices(); break;
    case 4: Host_.GoToProcess(TPageId::Details, FirstActiveSelected().ProcessId); break;
    case 5: SearchClicked(*this); break;
    }
}

void TServicesView::SelectProcess(std::uint32_t ProcessId)
{
    std::vector<std::uint64_t> Keys;
    for (int Row = 0; Row < RowCount(); ++Row)
        if (Rows_[static_cast<std::size_t>(Row)]->ProcessId == ProcessId) Keys.push_back(RowKey(Row));
    SelectKeys(Keys);
}

const TServiceRow& TServicesView::Selected() const
{
    return *Rows_[static_cast<std::size_t>(SelectedRows().front())];
}

const TServiceRow& TServicesView::FirstActiveSelected() const
{
    const auto Rows = SelectedRows();
    return *Rows_[static_cast<std::size_t>(
        *std::ranges::find_if(Rows, [this](int Row) { return Active(*Rows_[static_cast<std::size_t>(Row)]); }))];
}

bool TServicesView::Active(const TServiceRow& Service)
{
    return Service.Status == TServiceStatus::Running || Service.Status == TServiceStatus::Starting ||
           Service.Status == TServiceStatus::Continuing;
}

void TServicesView::Control(TServiceCommand Command)
{
    // Start applies to the selected services that are not active, Stop and Restart to those
    // that are. The names are taken first, since a failure's message box lets the next
    // snapshot replace the rows.
    const bool ForActive = Command != TServiceCommand::Start;
    std::vector<std::wstring> Names;
    for (const int Row : SelectedRows()) {
        const auto& Service = *Rows_[static_cast<std::size_t>(Row)];
        if (Active(Service) == ForActive) Names.push_back(Service.Name);
    }
    static const std::array<std::wstring_view, 3> Failures{UiText(IDS_SERVICE_NOT_STARTED), UiText(IDS_SERVICE_NOT_STOPPED),
                                                        UiText(IDS_SERVICE_NOT_RESTARTED)};
    for (const auto& ServiceName : Names)
        ReportFailure(GetHandle(), Failures[static_cast<std::size_t>(Command)],
                      Actions_.ControlService(ServiceName, Command));
    Host_.RefreshNow();
}

// The menu rules.
void TServicesView::MenuOpening(Dcl::TComponent&)
{
    const bool IsActive = Active(Selected());
    StartItem_.SetEnabled(!IsActive);
    StopItem_.SetEnabled(IsActive);
    RestartItem_.SetEnabled(IsActive);
    GoToDetailsItem_.SetEnabled(IsActive);
}

void TServicesView::StartClicked(Dcl::TComponent&)
{
    Control(TServiceCommand::Start);
}

void TServicesView::StopClicked(Dcl::TComponent&)
{
    Control(TServiceCommand::Stop);
}

void TServicesView::RestartClicked(Dcl::TComponent&)
{
    Control(TServiceCommand::Restart);
}

void TServicesView::OpenServicesClicked(Dcl::TComponent&)
{
    ShellCommands::OpenServices();
}

void TServicesView::SearchClicked(Dcl::TComponent&)
{
    const auto& Service = Selected();
    ShellCommands::SearchOnline(Service.Name + L' ' + Service.Description);
}

void TServicesView::GoToDetailsClicked(Dcl::TComponent&)
{
    Host_.GoToProcess(TPageId::Details, Selected().ProcessId);
}

} // namespace TaskMambler
