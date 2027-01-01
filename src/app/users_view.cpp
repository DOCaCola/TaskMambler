#include "app/users_view.hpp"
#include "model/ui_text.hpp"
#include "app/resource_ids.h"
#include "app/send_message_form.hpp"
#include "app/shell_commands.hpp"
#include "app/task_commands.hpp"
#include <shobjidl.h>
#include <wincred.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <format>
#include <numeric>
#include <stdexcept>

namespace TaskMambler {
namespace {

// Indexed by TUserColumn.
const std::array<TColumnSpec, UserColumnCount> ColumnSpecs{{
    {UiText(IDS_USER), TCellAlignment::Left, false, false},
    {UiText(IDS_ID), TCellAlignment::Right, false, true},
    {UiText(IDS_SESSION), TCellAlignment::Left, false, false},
    {UiText(IDS_CLIENT_NAME), TCellAlignment::Left, false, false},
    {UiText(IDS_STATUS), TCellAlignment::Left, false, false},
    {UiText(IDS_CPU), TCellAlignment::Right, true, true, CpuColumnDescription, false, UtilizationColumnMinWidth},
    {UiText(IDS_MEMORY), TCellAlignment::Right, true, true, MemoryColumnDescription, false, UtilizationColumnMinWidth},
    {UiText(IDS_DISK), TCellAlignment::Right, true, true, DiskColumnDescription, false, UtilizationColumnMinWidth},
    {UiText(IDS_NETWORK), TCellAlignment::Right, true, true, NetworkColumnDescription, false,
     UtilizationColumnMinWidth},
    {UiText(IDS_GPU), TCellAlignment::Right, true, true, GpuColumnDescription, false, UtilizationColumnMinWidth},
    {UiText(IDS_GPU_ENGINE), TCellAlignment::Left, false, false},
    {UiText(IDS_NPU), TCellAlignment::Right, true, true, UiText(IDS_ABOUT_NPU),
     false, UtilizationColumnMinWidth},
    {UiText(IDS_NPU_ENGINE), TCellAlignment::Left, false, false},
}};

std::wstring_view StatusText(TSessionStatus Status)
{
    switch (Status) {
    case TSessionStatus::Active: return L"";
    case TSessionStatus::Disconnected: return UiText(IDS_DISCONNECTED);
    case TSessionStatus::Shadowing: return UiText(IDS_SHADOWING);
    }
    throw std::invalid_argument("Unknown session status.");
}

std::wstring_view CommandCaption(int Command)
{
    static const std::array<std::wstring_view, 4> Captions{UiText(IDS_END_TASK), UiText(IDS_SWITCH_USER), UiText(IDS_SIGN_OUT), UiText(IDS_DISCONNECT)};
    return Captions[static_cast<std::size_t>(Command)];
}

std::wstring_view CommandHint(int Command)
{
    static const std::array<std::wstring_view, 4> Hints{UiText(IDS_HINT_END_TASK), UiText(IDS_HINT_SWITCH_USER),
                                                        UiText(IDS_HINT_SIGN_OUT), UiText(IDS_HINT_DISCONNECT)};
    return Hints[static_cast<std::size_t>(Command)];
}

constexpr std::array CommandGlyphs{Glyphs::EndTask, Glyphs::SwitchUser, Glyphs::SignOut, Glyphs::Disconnect};

// The resources of a column, for the columns that show one.
std::optional<TResource> ResourceOf(TUserColumn Column)
{
    switch (Column) {
    case TUserColumn::Cpu: return TResource::Cpu;
    case TUserColumn::Memory: return TResource::Memory;
    case TUserColumn::Disk: return TResource::Disk;
    case TUserColumn::Network: return TResource::Network;
    case TUserColumn::Gpu: return TResource::Gpu;
    case TUserColumn::Npu: return TResource::Npu;
    default: return std::nullopt;
    }
}

int CompareUsage(TResource Resource, const TProcessUsage& A, const TProcessUsage& B)
{
    switch (Resource) {
    case TResource::Cpu: return Compare(A.Cpu, B.Cpu);
    case TResource::Memory: return Compare(A.PrivateWorkingSet, B.PrivateWorkingSet);
    case TResource::Disk: return Compare(A.DiskBytesPerSecond, B.DiskBytesPerSecond);
    case TResource::Network: return Compare(A.NetworkBytesPerSecond, B.NetworkBytesPerSecond);
    case TResource::Gpu: return Compare(A.Gpu, B.Gpu);
    case TResource::Npu: return Compare(A.Npu, B.Npu);
    }
    throw std::invalid_argument("Unknown resource.");
}

std::wstring ComputerName()
{
    std::array<wchar_t, MAX_COMPUTERNAME_LENGTH + 1> Name{};
    DWORD Size = static_cast<DWORD>(Name.size());
    if (!GetComputerNameW(Name.data(), &Size)) return {};
    return std::wstring(Name.data(), Size);
}

// An account picture at the list's icon size, or a null bitmap when the Shell cannot read it.
HBITMAP LoadPicture(const std::wstring& Path, int Width, int Height)
{
    Microsoft::WRL::ComPtr<IShellItemImageFactory> Factory;
    if (FAILED(SHCreateItemFromParsingName(Path.c_str(), nullptr, IID_PPV_ARGS(&Factory)))) return nullptr;
    HBITMAP Bitmap = nullptr;
    if (FAILED(Factory->GetImage({Width, Height}, SIIGBF_RESIZETOFIT | SIIGBF_BIGGERSIZEOK, &Bitmap))) return nullptr;
    return Bitmap;
}

} // namespace

TUsersView::TUsersView(Dcl::TConstructionKey Key, const TPageContext& Context)
    : TTablePage(Key, Context.Host, TTableKind::TotalsTree, MakeColumns(Context.Settings.Users, ColumnSpecs),
                 static_cast<std::uint32_t>(Context.Settings.Users.SortColumn), Context.Settings.Users.SortDescending),
      Model_(Context.Model), Actions_(Context.Actions), Settings_(Context.Settings), Icons_(Context.Icons),
      ComputerName_(ComputerName()),
      Pictures_(ImageList_Create(GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), ILC_COLOR32 | ILC_MASK,
                                 2, 2)),
      Menu_(Create<Dcl::TContextMenu>()), ExpandItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      ConnectItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      DisconnectItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      SignOffItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      SendMessageItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      SwitchUserItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      SessionSeparator_(Menu_.AddItem(Dcl::TMenuItemKind::Separator)),
      ManageAccountsItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      EndTaskItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      ProcessSeparator_(Menu_.AddItem(Dcl::TMenuItemKind::Separator)),
      OpenLocationItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      SearchItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      PropertiesItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)), ResourceValues_(Context.Settings.ResourceValues)
{
    if (!Pictures_) throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "ImageList_Create");
    int Width = 0, Height = 0;
    ImageList_GetIconSize(Pictures_.get(), &Width, &Height);
    const TIcon Icon(static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_DEFAULT_USER),
                                                   IMAGE_ICON, Width, Height, LR_DEFAULTCOLOR)));
    if (!Icon) throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "LoadImageW");
    DefaultPicture_ = ImageList_ReplaceIcon(Pictures_.get(), -1, Icon.get());

    Table_.GetOnDelete().Bind<&TUsersView::DeletePressed>(*this);
    ExpandItem_.GetOnClick().Bind<&TUsersView::ExpandClicked>(*this);
    ConnectItem_.SetCaption(UiText(IDS_CONNECT));
    ConnectItem_.GetOnClick().Bind<&TUsersView::ConnectClicked>(*this);
    DisconnectItem_.SetCaption(UiText(IDS_DISCONNECT_USER_MENU));
    DisconnectItem_.GetOnClick().Bind<&TUsersView::DisconnectClicked>(*this);
    SignOffItem_.SetCaption(UiText(IDS_SIGN_OFF));
    SignOffItem_.GetOnClick().Bind<&TUsersView::SignOffClicked>(*this);
    SendMessageItem_.SetCaption(UiText(IDS_SEND_MESSAGE));
    SendMessageItem_.GetOnClick().Bind<&TUsersView::SendMessageClicked>(*this);
    SwitchUserItem_.SetCaption(UiText(IDS_SWITCH_USER_ACCOUNT));
    SwitchUserItem_.GetOnClick().Bind<&TUsersView::SwitchUserClicked>(*this);
    ManageAccountsItem_.SetCaption(UiText(IDS_MANAGE_USER_ACCOUNTS));
    ManageAccountsItem_.GetOnClick().Bind<&TUsersView::ManageAccountsClicked>(*this);
    EndTaskItem_.SetCaption(UiText(IDS_END_TASK));
    EndTaskItem_.GetOnClick().Bind<&TUsersView::EndTaskClicked>(*this);
    OpenLocationItem_.SetCaption(UiText(IDS_OPEN_FILE_LOCATION));
    OpenLocationItem_.GetOnClick().Bind<&TUsersView::OpenLocationClicked>(*this);
    SearchItem_.SetCaption(UiText(IDS_SEARCH_ONLINE));
    SearchItem_.GetOnClick().Bind<&TUsersView::SearchClicked>(*this);
    PropertiesItem_.SetCaption(UiText(IDS_PROPERTIES));
    PropertiesItem_.GetOnClick().Bind<&TUsersView::PropertiesClicked>(*this);
    Menu_.GetOnOpening().Bind<&TUsersView::MenuOpening>(*this);
    auto& ColumnMenu = Table_.ColumnMenu();
    ColumnMenu.AddItem(Dcl::TMenuItemKind::Separator);
    ResourceValues_.Build<&TUsersView::ResourceValueClicked>(ColumnMenu.AddItem(Dcl::TMenuItemKind::Submenu),
                                                             UiText(IDS_DISK_MENU_I), *this);
    ColumnMenu.GetOnOpening().Bind<&TUsersView::ColumnMenuOpening>(*this);
}

void TUsersView::Apply(const std::shared_ptr<const TSnapshot>& Snapshot)
{
    Snapshot_ = Snapshot;
    Icons_.Update(TIconPage::Users, *Snapshot_);
    LoadPictures();
    if (Model_.Sampled()) Totals_ = MeasureTotals(*Snapshot_, Model_);
    BuildSessions();
    Sort();
    BuildRows();
    Table_.RowsChanged();
}

// The User column.
std::wstring TUsersView::SessionName(const TUserRow& User) const
{
    const bool Full = Settings_.ShowFullAccountName;
    if (User.Domain.empty()) return User.UserName;
    if (CompareText(User.Domain, ComputerName_) != 0) return Full ? User.Domain + L'\\' + User.UserName : User.UserName;
    const auto& Identity = User.InternetPrincipal.empty() ? User.UserName : User.InternetPrincipal;
    if (Full && !User.FullName.empty()) return std::format(L"{} ({})", User.FullName, Identity);
    return Identity;
}

// A session sums its processes' displayed CPU, memory, disk and network values. Its heat
// sums their heat values, capped at 100. Its GPU and NPU engines are the labels the model
// keeps for it (TMonitorModel::SessionGpuEngine and SessionNpuEngine).
void TUsersView::BuildSessions()
{
    const auto& Users = *Snapshot_->Users;
    const auto& Processes = *Snapshot_->Processes;
    Sessions_.resize(Users.size());
    for (std::size_t Index = 0; Index < Users.size(); ++Index) {
        auto& Session = Sessions_[Index];
        Session.User = Index;
        Session.Name = SessionName(Users[Index]);
        Session.Usage = {};
        Session.Members.clear();
    }
    for (std::size_t Process = 0; Process < Processes.size(); ++Process) {
        const auto& Row = Processes[Process];
        if (Row.ProcessId == 0) continue;
        const auto User = std::ranges::find(Users, Row.SessionId, &TUserRow::SessionId);
        if (User == Users.end()) continue;
        auto& Session = Sessions_[static_cast<std::size_t>(User - Users.begin())];
        const auto Usage = ProcessUsage(*Snapshot_, Model_, Process);
        Session.Members.push_back(Process);
        Session.Usage.Cpu += Usage.Cpu;
        Session.Usage.PrivateWorkingSet += Usage.PrivateWorkingSet;
        Session.Usage.DiskBytesPerSecond += Usage.DiskBytesPerSecond;
        Session.Usage.NetworkBytesPerSecond += Usage.NetworkBytesPerSecond;
        Session.Usage.MemoryHeat += Usage.MemoryHeat;
        Session.Usage.DiskHeat += Usage.DiskHeat;
        Session.Usage.NetworkHeat += Usage.NetworkHeat;
    }
    for (auto& Session : Sessions_) {
        Session.GpuEngine = Model_.SessionGpuEngine(User(Session).SessionId);
        Session.Usage.GpuEngine = Session.GpuEngine.get();
        Session.NpuEngine = Model_.SessionNpuEngine(User(Session).SessionId);
        Session.Usage.NpuEngine = Session.NpuEngine.get();
        for (auto* Heat : {&Session.Usage.MemoryHeat, &Session.Usage.DiskHeat, &Session.Usage.NetworkHeat})
            *Heat = std::min(*Heat, 100.0f);
        Session.Expandable = !Session.Members.empty() && (Actions_.Administrator() || OwnSession(User(Session)));
    }
    std::erase_if(ExpandedSessions_, [this, &Users](std::uint32_t Id) {
        const auto User = std::ranges::find(Users, Id, &TUserRow::SessionId);
        return User == Users.end() || !Sessions_[static_cast<std::size_t>(User - Users.begin())].Expandable;
    });
}

// Sessions and the processes of each session follow the sort column. Equal sessions keep
// the order of their IDs and equal processes the order of their names.
void TUsersView::Sort()
{
    const auto Column = Settings_.Users.SortColumn;
    const bool Descending = Settings_.Users.SortDescending;
    const auto Resource = ResourceOf(Column);
    Order_.resize(Sessions_.size());
    std::iota(Order_.begin(), Order_.end(), std::size_t{0});
    std::ranges::sort(Order_, [&](std::size_t IndexA, std::size_t IndexB) {
        const auto& A = Sessions_[IndexA];
        const auto& B = Sessions_[IndexB];
        const auto& UserA = User(A);
        const auto& UserB = User(B);
        int Order = 0;
        switch (Column) {
        case TUserColumn::User:
            Order = CompareNatural(A.Name, B.Name);
            if (Order == 0) Order = Compare(A.Members.size(), B.Members.size());
            break;
        case TUserColumn::Id: Order = Compare(UserA.SessionId, UserB.SessionId); break;
        case TUserColumn::Session: Order = CompareText(UserA.StationName, UserB.StationName); break;
        case TUserColumn::ClientName: Order = CompareText(UserA.ClientName, UserB.ClientName); break;
        case TUserColumn::Status: Order = Compare(UserA.Status, UserB.Status); break;
        case TUserColumn::GpuEngine: Order = CompareNatural(GpuEngineText(A.Usage), GpuEngineText(B.Usage)); break;
        case TUserColumn::NpuEngine: Order = CompareNatural(NpuEngineText(A.Usage), NpuEngineText(B.Usage)); break;
        default: Order = CompareUsage(Resource.value(), A.Usage, B.Usage); break;
        }
        if (Descending) Order = -Order;
        if (Order == 0) Order = Compare(UserA.SessionId, UserB.SessionId);
        return Order < 0;
    });

    const auto& Processes = *Snapshot_->Processes;
    for (auto& Session : Sessions_) {
        std::ranges::sort(Session.Members, [&](std::size_t A, std::size_t B) {
            int Order = 0;
            if (Column == TUserColumn::User)
                Order = CompareNatural(Processes[A].Text->Name, Processes[B].Text->Name);
            else if (Column == TUserColumn::GpuEngine)
                Order = CompareNatural(GpuEngineText(ProcessUsage(*Snapshot_, Model_, A)),
                                       GpuEngineText(ProcessUsage(*Snapshot_, Model_, B)));
            else if (Column == TUserColumn::NpuEngine)
                Order = CompareNatural(NpuEngineText(ProcessUsage(*Snapshot_, Model_, A)),
                                       NpuEngineText(ProcessUsage(*Snapshot_, Model_, B)));
            else if (Resource)
                Order = CompareUsage(*Resource, ProcessUsage(*Snapshot_, Model_, A), ProcessUsage(*Snapshot_, Model_, B));
            if (Descending) Order = -Order;
            if (Order == 0) Order = CompareNatural(Processes[A].Text->Name, Processes[B].Text->Name);
            if (Order == 0) Order = Compare(Processes[A].Key, Processes[B].Key);
            return Order < 0;
        });
    }
}

bool TUsersView::SessionExpanded(const TSession& Session) const
{
    return Session.Expandable && std::ranges::find(ExpandedSessions_, User(Session).SessionId) != ExpandedSessions_.end();
}

void TUsersView::SetSearch(const TSearchQuery& Query)
{
    if (Query == Search_) return;
    Search_ = Query;
    if (!Snapshot_) return;
    BuildRows();
    Table_.RowsChanged();
}

// A session shows when its user names or one of its processes match the search, and its
// processes when the session matches or they do.
void TUsersView::BuildRows()
{
    Rows_.clear();
    for (const auto Index : Order_) {
        const auto& Session = Sessions_[Index];
        const bool All = SessionMatches(Session);
        const auto ProcessShown = [&](std::size_t Process) {
            return All || Search_.MatchesProcess((*Snapshot_->Processes)[Process]);
        };
        if (!All && std::ranges::none_of(Session.Members, ProcessShown)) continue;
        Rows_.push_back({true, Index, Index});
        if (!SessionExpanded(Session)) continue;
        for (const auto Process : Session.Members)
            if (ProcessShown(Process)) Rows_.push_back({false, Process, Index});
    }
}

bool TUsersView::SessionMatches(const TSession& Session) const
{
    return Search_.MatchesText(Session.Name) || Search_.MatchesText(User(Session).UserName);
}

bool TUsersView::Expandable(std::size_t Row) const
{
    return Rows_[Row].IsSession && Sessions_[Rows_[Row].Index].Expandable;
}

bool TUsersView::Expanded(std::size_t Row) const
{
    return Rows_[Row].IsSession && SessionExpanded(Sessions_[Rows_[Row].Index]);
}

// Session rows use their session ID plus one. Process keys are larger, because they hold a
// creation stamp from 1 in their upper half.
std::uint64_t TUsersView::Key(std::size_t Row) const
{
    const auto& Item = Rows_[Row];
    if (Item.IsSession) return std::uint64_t{User(Sessions_[Item.Index]).SessionId} + 1;
    return (*Snapshot_->Processes)[Item.Index].Key;
}

TListIcon TUsersView::SessionIcon(const TUserRow& User) const
{
    const auto Picture = PictureIndices_.find(User.PicturePath);
    return {Pictures_.get(), Picture == PictureIndices_.end() ? DefaultPicture_ : Picture->second};
}

void TUsersView::LoadPictures()
{
    int Width = 0, Height = 0;
    ImageList_GetIconSize(Pictures_.get(), &Width, &Height);
    for (const auto& User : *Snapshot_->Users) {
        if (User.PicturePath.empty() || PictureIndices_.contains(User.PicturePath)) continue;
        const auto Bitmap = LoadPicture(User.PicturePath, Width, Height);
        const int Added = Bitmap ? ImageList_Add(Pictures_.get(), Bitmap, nullptr) : -1;
        PictureIndices_[User.PicturePath] = Added >= 0 ? Added : DefaultPicture_;
        if (Bitmap) DeleteObject(Bitmap);
    }
}

std::optional<THeat> TUsersView::Heat(TUserColumn Column, const TProcessUsage& Usage) const
{
    switch (Column) {
    case TUserColumn::Cpu: return PercentHeat(std::min(Usage.Cpu, 100.0f));
    case TUserColumn::Memory: return PercentHeat(Usage.MemoryHeat, true);
    case TUserColumn::Disk: return PercentHeat(Usage.DiskHeat);
    case TUserColumn::Network: return PercentHeat(Usage.NetworkHeat);
    case TUserColumn::Gpu: return PercentHeat(Usage.Gpu);
    case TUserColumn::Npu: return PercentHeat(Usage.Npu);
    default: return std::nullopt;
    }
}

void TUsersView::FormatCell(std::size_t RowIndex, std::uint32_t ColumnId, TCellText& Cell) const
{
    const auto& Row = Rows_[RowIndex];
    const auto Column = static_cast<TUserColumn>(ColumnId);
    const auto& Session = Sessions_[Row.Session];
    const auto Usage = Row.IsSession ? Session.Usage : ProcessUsage(*Snapshot_, Model_, Row.Index);
    Cell.Heat = Heat(Column, Usage);
    // The application dims every cell but the name of a process in Efficiency mode, a suspended
    // process and a process that does not respond.
    if (!Row.IsSession && Column != TUserColumn::User) {
        const auto& Process = (*Snapshot_->Processes)[Row.Index];
        Cell.Dimmed = Process.EfficiencyMode || Process.Status != TProcessStatus::Running;
    }
    switch (Column) {
    case TUserColumn::User:
        if (!Row.IsSession) {
            const auto& Process = (*Snapshot_->Processes)[Row.Index];
            Cell.Text.Assign(Process.Text->Name);
            Cell.Icon = Icons_.ProcessIcon(Process);
        } else {
            Cell.Icon = SessionIcon(User(Session));
            if (Session.Expandable && Session.Members.size() > 1)
                Cell.Text.Format(L"{} ({})", Session.Name, Session.Members.size());
            else
                Cell.Text.Assign(Session.Name);
        }
        break;
    case TUserColumn::Id:
        if (Row.IsSession) Cell.Text.Format(L"{}", User(Session).SessionId);
        break;
    case TUserColumn::Session:
        if (Row.IsSession) Cell.Text.Assign(User(Session).StationName);
        break;
    case TUserColumn::ClientName:
        if (Row.IsSession) Cell.Text.Assign(User(Session).ClientName);
        break;
    case TUserColumn::Status:
        if (Row.IsSession) Cell.Text.Assign(StatusText(User(Session).Status));
        break;
    case TUserColumn::Cpu: FormatPercent(Cell.Text, Usage.Cpu); break;
    case TUserColumn::Memory: FormatMemoryUse(Cell.Text, Usage, Settings_.ResourceValues); break;
    case TUserColumn::Disk: FormatDiskUse(Cell.Text, Usage, Settings_.ResourceValues); break;
    case TUserColumn::Network: FormatNetworkUse(Cell.Text, Usage, Settings_.ResourceValues); break;
    case TUserColumn::Gpu:
        if (Snapshot_->System.HardwareAvailable) FormatPercent(Cell.Text, Usage.Gpu);
        break;
    case TUserColumn::GpuEngine:
        if (Snapshot_->System.HardwareAvailable) Cell.Text.Assign(GpuEngineText(Usage));
        break;
    case TUserColumn::Npu:
        if (Snapshot_->System.HardwareAvailable) FormatPercent(Cell.Text, Usage.Npu);
        break;
    case TUserColumn::NpuEngine:
        if (Snapshot_->System.HardwareAvailable) Cell.Text.Assign(NpuEngineText(Usage));
        break;
    }
}

bool TUsersView::FormatTotal(std::uint32_t ColumnId, TCellText& Cell) const
{
    const auto Resource = ResourceOf(static_cast<TUserColumn>(ColumnId));
    if (!Resource) return false;
    if (Totals_ && Totals_->Available(*Resource)) FormatTotalPercent(Cell, Totals_->Of(*Resource));
    return true;
}

std::optional<std::uint32_t> TUsersView::ContendedColumn() const
{
    if (!Totals_) return std::nullopt;
    const auto Resource = ContendedResource(*Totals_);
    if (!Resource) return std::nullopt;
    return static_cast<std::uint32_t>(TUserColumn::Cpu) + static_cast<std::uint32_t>(*Resource);
}

void TUsersView::SetExpanded(std::size_t Row, bool Expanded)
{
    const auto Id = User(Sessions_[Rows_[Row].Index]).SessionId;
    std::erase(ExpandedSessions_, Id);
    if (Expanded) ExpandedSessions_.push_back(Id);
    BuildRows();
}

void TUsersView::SetAllExpanded(bool Expanded)
{
    ExpandedSessions_.clear();
    if (Expanded)
        for (const auto& Session : Sessions_)
            if (Session.Expandable) ExpandedSessions_.push_back(User(Session).SessionId);
    BuildRows();
    Table_.RowsChanged();
}

void TUsersView::LayoutChanged(bool Sorted)
{
    StoreTableLayout(Settings_.Users, Table_);
    if (!Sorted) return;
    Sort();
    BuildRows();
    Table_.RowsChanged();
}

const TUsersView::TSession* TUsersView::SelectedSession() const
{
    const auto Row = Table_.Selected();
    if (!Row || !Rows_[*Row].IsSession) return nullptr;
    return &Sessions_[Rows_[*Row].Index];
}

std::optional<std::size_t> TUsersView::SelectedProcess() const
{
    const auto Row = Table_.Selected();
    if (!Row || Rows_[*Row].IsSession) return std::nullopt;
    return Rows_[*Row].Index;
}

bool TUsersView::ShowsDisconnected(const TUserRow& User)
{
    return !User.Remote && User.Status == TSessionStatus::Disconnected;
}

// The command area: End task for a process, Disconnect for no selection and the own session, and
// Switch user, Sign out and Disconnect for another session as far as they apply.
std::vector<TUsersView::TCommand> TUsersView::AvailableCommands() const
{
    if (SelectedProcess()) return {TCommand::EndTask};
    const auto* Session = SelectedSession();
    if (!Session || OwnSession(User(*Session))) return {TCommand::Disconnect};
    const auto& Target = User(*Session);
    std::vector<TCommand> Available;
    if (Actions_.CanSwitchUsers() && !Target.Remote) Available.push_back(TCommand::SwitchUser);
    if (Actions_.Administrator()) Available.push_back(TCommand::SignOut);
    if (Actions_.Administrator() && !ShowsDisconnected(Target)) Available.push_back(TCommand::Disconnect);
    return Available;
}

std::vector<TPageCommand> TUsersView::Commands() const
{
    const auto* Session = SelectedSession();
    const auto Process = SelectedProcess();
    std::vector<TPageCommand> Result;
    for (const auto Command : AvailableCommands()) {
        const bool Usable =
            Command != TCommand::Disconnect || (Session && !ShowsDisconnected(User(*Session)));
        const auto Index = static_cast<int>(Command);
        Result.push_back({CommandCaption(Index), CommandHint(Index), CommandGlyphs[static_cast<std::size_t>(Index)], Usable});
    }
    // The Manage user accounts, and its Open file location and Search online for a process row in
    // the See more menu.
    const bool HasFile = Process && !(*Snapshot_->Processes)[*Process].Text->ImagePath.empty();
    using enum TCommandPlacement;
    Result.push_back({UiText(IDS_MANAGE_USER_ACCOUNTS), UiText(IDS_HINT_MANAGE_USER_ACCOUNTS), Glyphs::ManageUserAccounts, true});
    Result.push_back({UiText(IDS_OPEN_FILE_LOCATION), UiText(IDS_HINT_OPEN_FILE_LOCATION), Glyphs::OpenFileLocation, HasFile, Menu});
    Result.push_back({UiText(IDS_SEARCH_ONLINE), UiText(IDS_HINT_SEARCH_ONLINE), Glyphs::SearchOnline, Process.has_value(), Menu});
    return Result;
}

void TUsersView::RunCommand(std::size_t Index)
{
    const auto Available = AvailableCommands();
    if (Index >= Available.size()) {
        constexpr std::array Others{&TUsersView::ManageAccountsClicked, &TUsersView::OpenLocationClicked,
                                    &TUsersView::SearchClicked};
        (this->*Others[Index - Available.size()])(*this);
        return;
    }
    switch (Available[Index]) {
    case TCommand::EndTask: EndTaskClicked(*this); break;
    case TCommand::SwitchUser: SwitchTo(User(*SelectedSession())); break;
    case TCommand::SignOut: SignOut(User(*SelectedSession())); break;
    case TCommand::Disconnect: Disconnect(User(*SelectedSession())); break;
    }
}

void TUsersView::Report(TActionResult Result, std::wstring_view Failure) const
{
    if (Result == TActionResult::Completed) return;
    const auto Text = Result == TActionResult::Denied ? std::wstring(UiText(IDS_ACCESS_IS_DENIED)) : std::wstring(Failure);
    MessageBoxW(GetAncestor(GetHandle(), GA_ROOT), Text.c_str(), AppTitle.data(), MB_OK | MB_ICONWARNING);
}

void TUsersView::Disconnect(const TUserRow& User)
{
    if (!ConfirmCommand(GetHandle(), UiText(IDS_CONFIRM_DISCONNECT_USERS).data(),
                 nullptr, UiText(IDS_DISCONNECT_USER).data()))
        return;
    Report(Actions_.DisconnectSession(User.SessionId), UiText(IDS_THE_USER_COULD_NOT_BE_DISCONNECTED).data());
    Host_.RefreshNow();
}

void TUsersView::SignOut(const TUserRow& User)
{
    if (!ConfirmCommand(GetHandle(), UiText(IDS_CONFIRM_SIGN_OUT_USERS).data(),
                 UiText(IDS_SIGN_OUT_WARNING).data(), UiText(IDS_SIGN_OUT_USER).data()))
        return;
    Report(Actions_.SignOutSession(User.SessionId), UiText(IDS_THE_USER_COULD_NOT_BE_SIGNED_OUT).data());
    Host_.RefreshNow();
}

// First without a password, then asking for the user's password until it is right or the user
// cancels.
void TUsersView::Connect(const TUserRow& User)
{
    auto Result = Actions_.ConnectSession(User.SessionId, L"");
    DWORD Flags = CREDUI_FLAGS_KEEP_USERNAME | CREDUI_FLAGS_GENERIC_CREDENTIALS | CREDUI_FLAGS_ALWAYS_SHOW_UI |
                  CREDUI_FLAGS_DO_NOT_PERSIST;
    while (Result == TActionResult::LogonFailed) {
        std::array<wchar_t, CREDUI_MAX_USERNAME_LENGTH + 1> AccountName{};
        std::array<wchar_t, 256> Password{};
        User.UserName.copy(AccountName.data(), AccountName.size() - 1);
        CREDUI_INFOW Info{sizeof(Info), GetAncestor(GetHandle(), GA_ROOT), UiText(IDS_ENTER_PASSWORD_OF_USER).data(),
                          AppTitle.data(), nullptr};
        const auto Answer = CredUIPromptForCredentialsW(&Info, User.UserName.c_str(), nullptr, ERROR_LOGON_FAILURE,
                                                        AccountName.data(), static_cast<ULONG>(AccountName.size()), Password.data(),
                                                        static_cast<ULONG>(Password.size()), nullptr, Flags);
        if (Answer != NO_ERROR) return;
        Result = Actions_.ConnectSession(User.SessionId, Password.data());
        SecureZeroMemory(Password.data(), Password.size() * sizeof(wchar_t));
        Flags |= CREDUI_FLAGS_INCORRECT_PASSWORD;
    }
    Report(Result, UiText(IDS_SESSION_NOT_CONNECTED));
    Host_.RefreshNow();
}

void TUsersView::SwitchTo(const TUserRow& User)
{
    Report(Actions_.SwitchToSession(User.SessionId), UiText(IDS_THE_USER_ACCOUNT_COULD_NOT_BE_SWITCHED_TO));
    Host_.RefreshNow();
}

void TUsersView::MessageSession(const TUserRow& User)
{
    const auto Message = AskSessionMessage(Host_.Form());
    if (!Message) return;
    Report(Actions_.SendSessionMessage(User.SessionId, Message->Title, Message->Text),
           FormatUiText(IDS_MESSAGE_NOT_SENT, User.SessionId));
}

void TUsersView::DeletePressed(Dcl::TComponent&)
{
    if (SelectedProcess()) EndTaskClicked(*this);
}

// The application drops the session commands that do not apply. Process rows show the process
// commands.
void TUsersView::MenuOpening(Dcl::TComponent&)
{
    const auto* Session = SelectedSession();
    const auto Process = SelectedProcess();
    const auto Row = Table_.Selected();
    const bool Expandable = Row && this->Expandable(*Row);
    ExpandItem_.SetVisible(Expandable);
    // The application makes the first shown Expand, Collapse or Switch to command the default.
    ExpandItem_.SetDefault(Expandable);
    if (Expandable) ExpandItem_.SetCaption(Expanded(*Row) ? UiText(IDS_COLLAPSE) : UiText(IDS_EXPAND));
    const bool Other = Session && !OwnSession(User(*Session));
    const bool Admin = Actions_.Administrator();
    ConnectItem_.SetVisible(Other);
    DisconnectItem_.SetVisible(Session && (Admin || !Other) && !ShowsDisconnected(User(*Session)));
    SignOffItem_.SetVisible(Other && Admin);
    SendMessageItem_.SetVisible(Other && Admin);
    SwitchUserItem_.SetVisible(Other && Actions_.CanSwitchUsers() && !User(*Session).Remote);
    SessionSeparator_.SetVisible(Session != nullptr);
    ManageAccountsItem_.SetVisible(Session != nullptr);
    const bool HasFile = Process && !(*Snapshot_->Processes)[*Process].Text->ImagePath.empty();
    EndTaskItem_.SetVisible(Process.has_value());
    ProcessSeparator_.SetVisible(Process.has_value());
    OpenLocationItem_.SetVisible(Process.has_value());
    OpenLocationItem_.SetEnabled(HasFile);
    SearchItem_.SetVisible(Process.has_value());
    PropertiesItem_.SetVisible(Process.has_value());
    PropertiesItem_.SetEnabled(HasFile);
}

void TUsersView::ExpandClicked(Dcl::TComponent&)
{
    const auto Row = Table_.Selected().value();
    SetExpanded(Row, !Expanded(Row));
    Table_.RowsChanged();
}

void TUsersView::ConnectClicked(Dcl::TComponent&)
{
    Connect(User(*SelectedSession()));
}

void TUsersView::DisconnectClicked(Dcl::TComponent&)
{
    Disconnect(User(*SelectedSession()));
}

void TUsersView::SignOffClicked(Dcl::TComponent&)
{
    SignOut(User(*SelectedSession()));
}

void TUsersView::SendMessageClicked(Dcl::TComponent&)
{
    MessageSession(User(*SelectedSession()));
}

void TUsersView::SwitchUserClicked(Dcl::TComponent&)
{
    SwitchTo(User(*SelectedSession()));
}

void TUsersView::ManageAccountsClicked(Dcl::TComponent&)
{
    Microsoft::WRL::ComPtr<IOpenControlPanel> Panel;
    if (SUCCEEDED(CoCreateInstance(CLSID_OpenControlPanel, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&Panel))))
        Panel->Open(L"Microsoft.UserAccounts", nullptr, nullptr);
}

void TUsersView::EndTaskClicked(Dcl::TComponent&)
{
    const std::array Process{SelectedProcess().value()};
    EndTasks(GetHandle(), Actions_, *Snapshot_, Process);
    Host_.RefreshNow();
}

void TUsersView::OpenLocationClicked(Dcl::TComponent&)
{
    ShellCommands::OpenFileLocation((*Snapshot_->Processes)[SelectedProcess().value()].Text->ImagePath);
}

void TUsersView::SearchClicked(Dcl::TComponent&)
{
    ShellCommands::SearchOnline(SearchWords((*Snapshot_->Processes)[SelectedProcess().value()]));
}

void TUsersView::PropertiesClicked(Dcl::TComponent&)
{
    ShellCommands::ShowProperties(GetAncestor(GetHandle(), GA_ROOT),
                                  (*Snapshot_->Processes)[SelectedProcess().value()].Text->ImagePath);
}

void TUsersView::ColumnMenuOpening(Dcl::TComponent&)
{
    ResourceValues_.Show();
    const bool Npu = NpuPresent(*Snapshot_);
    for (const auto Column : {TUserColumn::Npu, TUserColumn::NpuEngine})
        Table_.ColumnItem(static_cast<std::uint32_t>(Column)).SetVisible(Npu);
}

void TUsersView::ResourceValueClicked(Dcl::TComponent& Sender)
{
    ResourceValues_.Choose(Sender);
    Host_.RefreshNow();
}

} // namespace TaskMambler
