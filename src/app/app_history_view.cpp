#include "app/app_history_view.hpp"
#include "model/ui_text.hpp"
#include "app/shell_commands.hpp"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <stdexcept>

namespace TaskMambler {
namespace {

// Indexed by TAppHistoryColumn.
const std::array<TColumnSpec, AppHistoryColumnCount> ColumnSpecs{{
    {UiText(IDS_NAME), TCellAlignment::Left, false, false},
    {UiText(IDS_CPU_TIME), TCellAlignment::Right, true, true, UiText(IDS_ABOUT_CPU_TIME)},
    {UiText(IDS_NETWORK), TCellAlignment::Right, true, true, UiText(IDS_ABOUT_NETWORK)},
    {UiText(IDS_METERED_NETWORK), TCellAlignment::Right, true, true, UiText(IDS_ABOUT_METERED_NETWORK)},
    {UiText(IDS_TILE_UPDATES), TCellAlignment::Right, true, true, UiText(IDS_ABOUT_TILE_UPDATES)},
    {UiText(IDS_NON_METERED_NETWORK), TCellAlignment::Right, false, true,
     UiText(IDS_ABOUT_NON_METERED_NETWORK)},
    {UiText(IDS_DOWNLOADS), TCellAlignment::Right, false, true, UiText(IDS_ABOUT_DOWNLOADS)},
    {UiText(IDS_UPLOADS), TCellAlignment::Right, false, true, UiText(IDS_ABOUT_UPLOADS)},
}};

// The strip above the table: a black line of body text at x 6 and y 16 and the link at x 8 and y
// 33, then the table at y 56. The page adds the first 8 px.
constexpr TCaptionStyle SinceStyle{TFontRole::Body, TFontRole::Body, TColorRole::StatValue, TColorRole::StatValue};
constexpr int StripLineHeight = 15;

constexpr double Mebibyte = 1 << 20;
constexpr std::int64_t TicksPerSecond = 10'000'000;

template <class T>
int Compare(const T& A, const T& B)
{
    return (B < A) - (A < B);
}

int CompareText(std::wstring_view A, std::wstring_view B)
{
    return CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_LINGUISTIC_CASING | LINGUISTIC_IGNORECASE, A.data(),
                           static_cast<int>(A.size()), B.data(), static_cast<int>(B.size()), nullptr, nullptr, 0) -
           CSTR_EQUAL;
}

bool IsPackagedApp(const TAppHistoryRow& Row)
{
    return Row.Kind != TAppHistoryKind::Program;
}

// A desktop program whose file is known.
bool IsProgram(const TAppHistoryRow& Row)
{
    return Row.Kind == TAppHistoryKind::Program && !Row.Target.empty();
}

// The value of a byte column in the units: MB of 2^20 bytes with one decimal, at least 0.1 for
// any traffic, and 0 MB without any.
void FormatMegabytes(TShortText& Text, std::uint64_t Bytes)
{
    if (Bytes == 0) {
        Text.Assign(UiText(IDS_0_MB));
        return;
    }
    Text.FormatText(IDS_MEGABYTES_FORMAT, std::max(0.1, static_cast<double>(Bytes) / Mebibyte));
}

// CPU time as h:mm:ss, at least one second for any use.
void FormatCpuTime(TShortText& Text, double Seconds)
{
    const auto Ticks = Seconds > 0 ? std::max<std::int64_t>(TicksPerSecond, std::llround(Seconds * TicksPerSecond)) : 0;
    std::array<wchar_t, 64> Buffer{};
    GetDurationFormatEx(LOCALE_NAME_USER_DEFAULT, 0, nullptr, static_cast<ULONGLONG>(Ticks), L"h:mm:ss",
                        Buffer.data(), static_cast<int>(Buffer.size()));
    Text.Assign(Buffer.data());
}

std::wstring ShortDate(std::uint64_t FileTime)
{
    const FILETIME Utc{static_cast<DWORD>(FileTime), static_cast<DWORD>(FileTime >> 32)};
    SYSTEMTIME UtcTime{}, Local{};
    FileTimeToSystemTime(&Utc, &UtcTime);
    SystemTimeToTzSpecificLocalTime(nullptr, &UtcTime, &Local);
    std::array<wchar_t, 128> Date{};
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &Local, nullptr, Date.data(),
                    static_cast<int>(Date.size()), nullptr);
    return Date.data();
}

// The amount of a heat column in the units of the heat thresholds.
double HeatAmount(const TAppHistoryRow& Row, TAppHistoryColumn Column)
{
    switch (Column) {
    case TAppHistoryColumn::CpuTime: return Row.CpuSeconds;
    case TAppHistoryColumn::Network: return static_cast<double>(Row.NetworkBytes);
    case TAppHistoryColumn::MeteredNetwork: return static_cast<double>(Row.MeteredNetworkBytes);
    case TAppHistoryColumn::TileUpdates: return static_cast<double>(Row.TileUpdateBytes);
    default: throw std::logic_error("The column has no heat.");
    }
}

// The heat level of an App history cell: the highest level whose minimum the column total exceeds
// and whose minimum share the cell's share of the total exceeds, else level 1. CPU time counts in
// whole seconds and traffic in bytes. The level is the index into the heat palette, so App
// history uses its five lightest colors, and it is also the dark heat level.
struct THeatThreshold {
    double Amount, Share;
};
constexpr std::array<THeatThreshold, 4> CpuThresholds{{{10, 0.0}, {20, 0.1}, {30, 0.3}, {40, 0.5}}};
constexpr std::array<THeatThreshold, 4> ByteThresholds{
    {{7 * Mebibyte, 0.0}, {12 * Mebibyte, 0.1}, {19 * Mebibyte, 0.3}, {26 * Mebibyte, 0.5}}};

THeat HistoryHeat(TAppHistoryColumn Column, double Amount, double Total)
{
    const auto& Thresholds = Column == TAppHistoryColumn::CpuTime ? CpuThresholds : ByteThresholds;
    const double Share = Amount / Total;
    for (std::size_t Index = Thresholds.size(); Index-- > 0;) {
        const int Level = static_cast<int>(Index) + 2;
        if (Share > Thresholds[Index].Share && Total > Thresholds[Index].Amount) return {Level, Level};
    }
    // The first table entry, a total above 1 second or 0 bytes, also gives level 1.
    return {1, 1};
}

constexpr std::array HeatColumns{TAppHistoryColumn::CpuTime, TAppHistoryColumn::Network,
                                 TAppHistoryColumn::MeteredNetwork, TAppHistoryColumn::TileUpdates};

std::size_t HeatSlot(TAppHistoryColumn Column)
{
    return static_cast<std::size_t>(std::ranges::find(HeatColumns, Column) - HeatColumns.begin());
}

} // namespace

TAppHistoryView::TAppHistoryView(Dcl::TConstructionKey Key, const TPageContext& Context)
    : TTablePage(Key, Context.Host, TTableKind::CaptionsTree, MakeColumns(Context.Settings.AppHistory, ColumnSpecs),
                 static_cast<std::uint32_t>(Context.Settings.AppHistory.SortColumn),
                 Context.Settings.AppHistory.SortDescending),
      Settings_(Context.Settings), Actions_(Context.Actions), Icons_(Context.Icons),
      Since_(Create<TCaptionBar>(Style_, SinceStyle)), Delete_(Create<Dcl::TLinkLabel>()),
      Menu_(Create<Dcl::TContextMenu>()), SwitchToItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      SearchItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)), PropertiesItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command))
{
    Since_.SetGeometry(Dcl::TChildGeometry{{0, 0}, 100, StripLineHeight});
    Since_.SetAlignWithMargins(true);
    Since_.SetMargins({6, 8, 0, 0});
    Since_.SetAlign(Dcl::TAlign::Top);
    Since_.SetParent(this);
    Delete_.SetCaption(UiText(IDS_A_DELETE_USAGE_HISTORY_A));
    Delete_.SetGeometry(Dcl::TChildGeometry{{0, 30}, 100, StripLineHeight});
    Delete_.SetAlignWithMargins(true);
    Delete_.SetMargins({8, 2, 0, 8});
    Delete_.SetAlign(Dcl::TAlign::Top);
    Delete_.SetParent(this);
    // The Tab order visits the link above the table before the table.
    Delete_.SetTabOrder(Table_.GetTabOrder());
    Delete_.GetOnLinkClick().Bind<&TAppHistoryView::DeleteClicked>(*this);

    SwitchToItem_.SetCaption(UiText(IDS_SWITCH_TO));
    SwitchToItem_.GetOnClick().Bind<&TAppHistoryView::SwitchToClicked>(*this);
    SearchItem_.SetCaption(UiText(IDS_SEARCH_ONLINE));
    SearchItem_.GetOnClick().Bind<&TAppHistoryView::SearchClicked>(*this);
    PropertiesItem_.SetCaption(UiText(IDS_PROPERTIES));
    PropertiesItem_.GetOnClick().Bind<&TAppHistoryView::PropertiesClicked>(*this);
    Menu_.GetOnOpening().Bind<&TAppHistoryView::MenuOpening>(*this);
    Actions_.StartAppHistory(Settings_.AppHistoryBegin);
    // The application renders the page as soon as its SRUM registration has returned the history
    // so far, whatever the update speed, so the history shows while paused too.
    Host_.RefreshNow();
}

void TAppHistoryView::Apply(const std::shared_ptr<const TSnapshot>& Snapshot)
{
    if (Snapshot->AppHistoryBegin != Begin_ || ShowingAll_ != Settings_.ShowAllProcessHistory) {
        Begin_ = Snapshot->AppHistoryBegin;
        ShowingAll_ = Settings_.ShowAllProcessHistory;
        // An administrator who shows all processes sees the system accounts' usage too.
        const auto Accounts = ShowingAll_ && Actions_.Administrator() ? UiText(IDS_YOUR_ACCOUNT_AND_SYSTEM_ACCOUNTS)
                                                                      : UiText(IDS_YOUR_ACCOUNT);
        Since_.SetTexts(Begin_ == 0 ? std::wstring() : FormatUiText(IDS_USAGE_SINCE_FOR, ShortDate(Begin_), Accounts),
                        {});
        Rows_ = nullptr;
    }
    if (Snapshot->AppHistory != Rows_) {
        Rows_ = Snapshot->AppHistory;
        IconFiles_.clear();
        IconLogos_.clear();
        // Only the rows the page can show need icons, so the desktop programs hidden while
        // Show history for all processes is off get theirs when it is turned on.
        for (const auto& Row : *Rows_) {
            if (Row.Hidden && !ShowingAll_) continue;
            if (IsProgram(Row)) IconFiles_.push_back(Row.Target);
            if (!Row.Logo.Empty()) IconLogos_.push_back(Row.Logo);
        }
        ShowRows();
    }
    // Also takes over the icons the worker resolved since the previous snapshot.
    Icons_.UpdateFiles(TIconPage::AppHistory, IconFiles_);
    Icons_.UpdateLogos(IconLogos_);
    Table_.RowsChanged();
}

void TAppHistoryView::SetSearch(const TSearchQuery& Query)
{
    if (Query == Search_) return;
    Search_ = Query;
    if (!Rows_) return;
    ShowRows();
    Table_.RowsChanged();
}

void TAppHistoryView::ShowRows()
{
    const auto& Rows = *Rows_;
    Order_.clear();
    // The totals start at 1 and cover all apps when it shows all processes and the packaged apps
    // otherwise.
    HeatTotals_.fill(1);
    for (std::size_t Index = 0; Index < Rows.size(); ++Index) {
        if (ShowingAll_ || IsPackagedApp(Rows[Index]))
            for (const auto Column : HeatColumns) HeatTotals_[HeatSlot(Column)] += HeatAmount(Rows[Index], Column);
        if (Rows[Index].Hidden && !ShowingAll_) continue;
        if (!Search_.MatchesText(Rows[Index].Name)) continue;
        Order_.push_back(Index);
    }
    // The application converts the CPU total to whole seconds.
    auto& CpuTotal = HeatTotals_[HeatSlot(TAppHistoryColumn::CpuTime)];
    CpuTotal = std::floor(CpuTotal);
    Sort();
}

void TAppHistoryView::Sort()
{
    const auto& Rows = *Rows_;
    const auto Column = Settings_.AppHistory.SortColumn;
    const bool Descending = Settings_.AppHistory.SortDescending;
    std::ranges::sort(Order_, [&](std::size_t IndexA, std::size_t IndexB) {
        const auto& A = Rows[IndexA];
        const auto& B = Rows[IndexB];
        int Order = 0;
        switch (Column) {
        case TAppHistoryColumn::Name: Order = CompareText(A.Name, B.Name); break;
        case TAppHistoryColumn::CpuTime: Order = Compare(A.CpuSeconds, B.CpuSeconds); break;
        case TAppHistoryColumn::Network: Order = Compare(A.NetworkBytes, B.NetworkBytes); break;
        case TAppHistoryColumn::MeteredNetwork: Order = Compare(A.MeteredNetworkBytes, B.MeteredNetworkBytes); break;
        case TAppHistoryColumn::TileUpdates: Order = Compare(A.TileUpdateBytes, B.TileUpdateBytes); break;
        case TAppHistoryColumn::NonMeteredNetwork:
            Order = Compare(A.NonMeteredNetworkBytes, B.NonMeteredNetworkBytes);
            break;
        case TAppHistoryColumn::Downloads: Order = Compare(A.DownloadBytes, B.DownloadBytes); break;
        case TAppHistoryColumn::Uploads: Order = Compare(A.UploadBytes, B.UploadBytes); break;
        }
        if (Descending) Order = -Order;
        if (Order == 0) Order = CompareText(A.Name, B.Name);
        if (Order == 0) Order = Compare(A.Key, B.Key);
        return Order < 0;
    });
}

void TAppHistoryView::FormatGroup(std::size_t, TShortText&) const
{
    throw std::logic_error("The App history page has no group rows.");
}

void TAppHistoryView::FormatCell(std::size_t Row, std::uint32_t ColumnId, TCellText& Cell) const
{
    const auto& Item = App(Row);
    const auto Column = static_cast<TAppHistoryColumn>(ColumnId);
    switch (Column) {
    case TAppHistoryColumn::Name:
        Cell.Icon = IsPackagedApp(Item) ? Icons_.TileIcon(Item.Logo) : Icons_.FileIcon(Item.Target);
        Cell.Text.Assign(Item.Name);
        return;
    case TAppHistoryColumn::CpuTime: FormatCpuTime(Cell.Text, Item.CpuSeconds); break;
    case TAppHistoryColumn::Network: FormatMegabytes(Cell.Text, Item.NetworkBytes); break;
    case TAppHistoryColumn::MeteredNetwork: FormatMegabytes(Cell.Text, Item.MeteredNetworkBytes); break;
    case TAppHistoryColumn::TileUpdates: FormatMegabytes(Cell.Text, Item.TileUpdateBytes); break;
    case TAppHistoryColumn::NonMeteredNetwork: FormatMegabytes(Cell.Text, Item.NonMeteredNetworkBytes); return;
    case TAppHistoryColumn::Downloads: FormatMegabytes(Cell.Text, Item.DownloadBytes); return;
    case TAppHistoryColumn::Uploads: FormatMegabytes(Cell.Text, Item.UploadBytes); return;
    }
    Cell.Heat = HistoryHeat(Column, HeatAmount(Item, Column), HeatTotals_[HeatSlot(Column)]);
}

void TAppHistoryView::SetExpanded(std::size_t, bool)
{
    throw std::logic_error("App history rows do not expand.");
}

void TAppHistoryView::SetAllExpanded(bool)
{
    throw std::logic_error("App history rows do not expand.");
}

std::vector<TPageCommand> TAppHistoryView::Commands() const
{
    const auto Row = Table_.Selected();
    const bool SingleApp = Row && App(*Row).Kind == TAppHistoryKind::App;
    return {{UiText(IDS_OPEN_APP), UiText(IDS_HINT_OPEN_APP), Glyphs::OpenApp, SingleApp, TCommandPlacement::Menu}};
}

void TAppHistoryView::RunCommand(std::size_t)
{
    SwitchToClicked(*this);
}

void TAppHistoryView::LayoutChanged(bool Sorted)
{
    StoreTableLayout(Settings_.AppHistory, Table_);
    if (!Sorted) return;
    Sort();
    Table_.RowsChanged();
}

// The application deletes without asking and keeps the new begin in its settings.
void TAppHistoryView::DeleteClicked(Dcl::TComponent&, const std::wstring&, Dcl::TSysLinkType)
{
    Settings_.AppHistoryBegin = Actions_.DeleteAppHistory();
    Host_.RefreshNow();
}

// Switch to starts the app of a package of one app. Search online and Properties apply to desktop
// programs.
void TAppHistoryView::MenuOpening(Dcl::TComponent&)
{
    const auto Row = Table_.Selected();
    const bool Packaged = Row && IsPackagedApp(App(*Row));
    const bool Program = Row && IsProgram(App(*Row));
    const bool SingleApp = Row && App(*Row).Kind == TAppHistoryKind::App;
    SwitchToItem_.SetEnabled(SingleApp);
    // The application makes an enabled Switch to the default command.
    SwitchToItem_.SetDefault(SingleApp);
    SearchItem_.SetVisible(!Packaged);
    SearchItem_.SetEnabled(Program);
    PropertiesItem_.SetVisible(!Packaged);
    PropertiesItem_.SetEnabled(Program);
}

void TAppHistoryView::SwitchToClicked(Dcl::TComponent&)
{
    const auto& Item = App(Table_.Selected().value());
    if (!ShellCommands::ActivateApp(Item.Target)) {
        MessageBoxW(GetAncestor(GetHandle(), GA_ROOT), FormatUiText(IDS_COULD_NOT_BE_STARTED, Item.Name).c_str(),
                    UiText(IDS_TASK_MAMBLER).data(), MB_OK | MB_ICONWARNING);
        return;
    }
    Host_.SwitchedToWindow();
}

void TAppHistoryView::SearchClicked(Dcl::TComponent&)
{
    const auto& Item = App(Table_.Selected().value());
    ShellCommands::SearchOnline(std::filesystem::path(Item.Target).filename().wstring() + L' ' + Item.Name);
}

void TAppHistoryView::PropertiesClicked(Dcl::TComponent&)
{
    ShellCommands::ShowProperties(GetHandle(), App(Table_.Selected().value()).Target);
}

} // namespace TaskMambler
