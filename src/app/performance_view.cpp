#include "app/performance_view.hpp"
#include "app/clipboard.hpp"
#include "model/ui_text.hpp"
#include <shellapi.h>
#include <windowsx.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <iterator>
#include <span>
#include <stdexcept>
#include <system_error>

namespace TaskMambler {
namespace {

// Layout in logical units. The splitter right of the resource list is 8 wide. The list keeps at
// least 33, so list and splitter stay wider than 40.
constexpr int SplitterWidth = 8, ListMinimumWidth = 33;
// The application spaces the chart captions, the memory composition bar and the statistics with
// the paddings of its chart templates, which the controls get as margins. The captions and the
// statistics size themselves to their text. The detail view scrolls vertically like the scroll
// viewer. Its content is at least as high as the controls' minimums add up to, with the graphs at
// the 80 px height that the application requests for its charts. The charts of fixed height keep
// that height as their minimum, because the chart group passes on only the minimums of its
// controls.
constexpr int GraphMinimumHeight = 80, SecondGraphHeight = 67, CompositionHeight = 52;
// The application requests 80 px for the whole logical processor view including its captions.
constexpr int ProcessorsMinimumHeight = 49;
// A cell of the multiple engine view requests 104 px (padding, header and an 80 px chart) and its
// single engine view 100 px. Its measure counts only one of the two 5 px margins around the
// memory charts, so the engines get 5 px less than they request.
constexpr int EngineRowHeight = 104, SingleEngineHeight = 100, EngineMeasureShortfall = 5;
constexpr Dcl::TInsets DetailPadding{16, 10, 16, 20}, TitleMargins{0, 0, 0, 5};
// The application keeps its detail content at least 402 wide, 201 in the graph summary view, and
// scrolls it horizontally while the view is narrower. The width includes the content's 24 px
// right padding, so the parts between the paddings keep at least 378 and 177.
constexpr int ContentMinimumWidth = 402 - 24, SummaryContentMinimumWidth = 402 / 2 - 24;
constexpr Dcl::TInsets TopCaptionMargins{0, 0, 0, 3}, BottomCaptionMargins{0, 2, 0, 0};
constexpr Dcl::TInsets SecondTopMargins{0, 6, 0, 3}, CompositionCaptionMargins{0, 6, 0, 5};
constexpr Dcl::TInsets CompositionMargins{0, 0, 0, 14}, StatsMargins{0, 10, 0, 0};
// In the graph summary view the statistics are gone, and the bottom padding of the chart and
// title box (10) adds to the detail view's own (20).
constexpr Dcl::TInsets GraphSummaryPadding{DetailPadding.Left, DetailPadding.Top, DetailPadding.Right,
                                             DetailPadding.Bottom + StatsMargins.Top};
// The application hides the mini graphs when it starts with more resources than this.
constexpr std::size_t AutoHideGraphsAbove = 12;
// The memory charts of the GPU view: their group keeps 5 px from the engines and from the
// statistics, each chart pads its caption and graph 2 px, and the caption has a 3 px bottom
// padding.
constexpr Dcl::TInsets DedicatedCaptionMargins{2, 7, 2, 3}, SharedCaptionMargins{2, 2, 2, 3};
constexpr Dcl::TInsets DedicatedGraphMargins{2, 0, 2, 2}, SharedGraphMargins{2, 0, 2, 7};
// The multiple engine view shows the first four engines.
constexpr std::size_t EngineCells = 4;
const std::wstring_view TimeSpan = UiText(IDS_60_SECONDS);
constexpr std::uint64_t Mebibyte = 1 << 20;
// The explanations, the tooltips and help texts of the resource list's entries and of the large
// graphs.
const std::wstring_view DiskActiveDescription = UiText(IDS_ABOUT_DISK_ACTIVE_TIME);
const std::wstring_view DiskTransferDescription = UiText(IDS_ABOUT_DISK_TRANSFER_RATE);
// The application sets the label font of its scale reference lines explicitly.
const Dcl::TExplicitFont ReferenceFont{L"Segoe UI", 8 * 64, FW_NORMAL};

const Dcl::TTrendScale PercentScale{Dcl::TTrendScaleMode::Fixed, 0, 100};

// Disk transfer and network graphs use the model's scale tier.
Dcl::TTrendScale TierScale(const TScaleTier& Tier)
{
    return Dcl::TTrendScale{Dcl::TTrendScaleMode::Fixed, 0, Tier.Limit};
}

// The reference line of a scale tier in the resource's colors. The lowest tier has none at 100
// percent. The resource list's network graphs draw it without the label.
Dcl::TTrendReferenceLine ReferenceLine(TResourceKind Kind, const TScaleTier& Tier, bool Labelled)
{
    const auto& Colors = ActivePalette().Chart(Kind);
    return Dcl::TTrendReferenceLine{static_cast<double>(Tier.ReferencePercent), Colors.ReferenceLine,
                                    Labelled ? std::wstring(Tier.ReferenceLabel) : std::wstring(),
                                    Colors.ReferenceText};
}

// The title row is as high as the title or the resource name with its 3 px bottom padding, both
// at the bottom.
constexpr TCaptionStyle TitleStyle{TFontRole::ResourceTitle, TFontRole::ResourceName, TColorRole::ResourceTitle,
                                   TColorRole::ResourceName, true, true, false, 3};

// The divider stretches three images 8 px wide with the HALFTONE mode below 7 px of top padding:
// a 45 px top cap, a middle row and a 45 px bottom cap. They show the page background with a line
// in their left column, which starts at row 10 of the top cap and ends after row 40 of the bottom
// cap.
constexpr int DividerPaddingTop = 7, DividerCapHeight = 45;
constexpr int DividerImageWidth = 8, DividerCapLineStart = 10, DividerCapLineEnd = 41;

// Stretches a divider image of the given rows into Target. Its left column shows the line in
// rows LineStart to LineEnd (exclusive).
void StretchDividerImage(HDC Dc, const RECT& Target, int Rows, int LineStart, int LineEnd)
{
    const auto Pixel = [](Dcl::TRgbColor Color) {
        return std::uint32_t{Color.Red} << 16 | std::uint32_t{Color.Green} << 8 | Color.Blue;
    };
    const auto& Palette = ActivePalette();
    std::array<std::uint32_t, DividerImageWidth * DividerCapHeight> Pixels{};
    std::fill_n(Pixels.begin(), DividerImageWidth * Rows, Pixel(Palette.Background));
    for (int Row = LineStart; Row < LineEnd; ++Row) Pixels[Row * DividerImageWidth] = Pixel(Palette.Divider);
    BITMAPINFO Info{};
    Info.bmiHeader = {sizeof(BITMAPINFOHEADER), DividerImageWidth, -Rows, 1, 32, BI_RGB};
    StretchDIBits(Dc, Target.left, Target.top, Target.right - Target.left, Target.bottom - Target.top, 0, 0,
                  DividerImageWidth, Rows, Pixels.data(), &Info, DIB_RGB_COLORS, SRCCOPY);
}

} // namespace

// The splitter right of the resource list, drawn as the divider. A double click raises
// OnDoubleClick in place of starting a drag.
class TSidebarSplitter final : public Dcl::TSplitter {
public:
    explicit TSidebarSplitter(Dcl::TConstructionKey Key) : TSplitter(Key), OnDoubleClick_(*this) {}

    Dcl::TEvent<>& GetOnDoubleClick() noexcept { return OnDoubleClick_; }

protected:
    bool Input(const Dcl::TCustomInput& Value) override
    {
        if (Value.Kind != Dcl::TCustomInputKind::PointerDown || Value.Button != Dcl::TPointerButton::Left ||
            !Value.DoubleClick)
            return TSplitter::Input(Value);
        OnDoubleClick_.Invoke();
        return true;
    }

    void Paint(HDC Dc, const RECT&) override
    {
        RECT Client{};
        GetClientRect(GetHandle(), &Client);
        const auto Dpi = GetWindowDpi().value();
        const int Top = ScaleLength(DividerPaddingTop, Dpi);
        const int CapHeight = ScaleLength(DividerCapHeight, Dpi);
        FillSolid(Dc, RECT{0, 0, Client.right, Top}, ToColorRef(ActivePalette().Background));
        const int OldMode = SetStretchBltMode(Dc, HALFTONE);
        StretchDividerImage(Dc, RECT{0, Top, Client.right, Top + CapHeight}, DividerCapHeight, DividerCapLineStart,
                            DividerCapHeight);
        // The middle stretches over the space between the caps, which a short page leaves empty.
        if (Client.bottom - CapHeight > Top + CapHeight)
            StretchDividerImage(Dc, RECT{0, Top + CapHeight, Client.right, Client.bottom - CapHeight}, 1, 0, 1);
        StretchDividerImage(Dc, RECT{0, Client.bottom - CapHeight, Client.right, Client.bottom}, DividerCapHeight, 0,
                            DividerCapLineEnd);
        SetStretchBltMode(Dc, OldMode);
    }

private:
    Dcl::TEvent<> OnDoubleClick_;
};

namespace {

double Gigabytes(std::uint64_t Bytes)
{
    return static_cast<double>(Bytes) / (1ull << 30);
}

void FormatBytes(TShortText& Text, std::uint64_t Bytes)
{
    FormatScaled(Text, ScaleBytes(static_cast<double>(Bytes)));
}

// The memory line in the resource list, such as 7.1/15.8 GB (45%). The amount in use picks the
// unit and the decimals for both amounts. The percentage is computed from the amounts rounded to
// one decimal.
void FormatSidebarMemory(TShortText& Text, std::uint64_t Used, std::uint64_t Total)
{
    const auto Unit = SizeScale(static_cast<double>(Used));
    const double UsedScaled = static_cast<double>(Used) * Unit.Factor;
    const double TotalScaled = static_cast<double>(Total) * Unit.Factor;
    const int Decimals = SizeDecimals(UsedScaled, Unit);
    const auto RoundTenth = [](double Value) { return std::round(Value * 10) / 10; };
    Text.FormatIn(DecimalLocale(), L"{:.{}Lf}/{:.{}Lf} {} ({:.0f}%)", RoundForDisplay(UsedScaled, Decimals), Decimals,
                  RoundForDisplay(TotalScaled, Decimals), Decimals, Unit.Name,
                  100 * RoundTenth(UsedScaled) / RoundTenth(TotalScaled));
}

// The two values of the network line in the resource list, such as S: 0 R: 11.3 Kbps, each with
// the trailing space of its resource string. The larger rate picks the unit, which follows the
// receive rate. Each rate picks its decimals.
void FormatSidebarRates(TShortText& Send, TShortText& Receive, double SendBits, double ReceiveBits)
{
    const auto Unit = BitRateScale(std::max(SendBits, ReceiveBits));
    const double SendScaled = SendBits * Unit.Factor, ReceiveScaled = ReceiveBits * Unit.Factor;
    const int SendDecimals = RateDecimals(SendScaled), ReceiveDecimals = RateDecimals(ReceiveScaled);
    Send.FormatIn(DecimalLocale(), L"{:.{}Lf} ", RoundForDisplay(SendScaled, SendDecimals), SendDecimals);
    Receive.FormatIn(DecimalLocale(), L"{:.{}Lf} {} ", RoundForDisplay(ReceiveScaled, ReceiveDecimals),
                     ReceiveDecimals, Unit.Name);
}

// The lines below an entry's name as the sidebar elements: the CPU utilization and the speed 5 px
// apart, the memory in use, the media type and active time of a disk, the connection name and the
// rates of an adapter, and the description, utilization and temperature of a GPU.
std::vector<std::vector<TEntrySpan>> EntryLines(TResourceKind Kind)
{
    switch (Kind) {
    case TResourceKind::Cpu: return {{TEntrySpan{}, TEntrySpan{.Padding = 5}}};
    case TResourceKind::Memory: return {{TEntrySpan{}}};
    case TResourceKind::Network:
        return {{TEntrySpan{}}, {TEntrySpan{.Label = true}, TEntrySpan{}, TEntrySpan{.Label = true}, TEntrySpan{}}};
    case TResourceKind::Disk:
        return {{TEntrySpan{}}, {TEntrySpan{}}};
    case TResourceKind::Gpu: return {{TEntrySpan{}}, {TEntrySpan{}, TEntrySpan{.Padding = 5}}};
    }
    throw std::logic_error("Unknown resource kind.");
}

// Formats a date in the user's short date format.
void FormatDate(TShortText& Text, TDate Date)
{
    const SYSTEMTIME Time{.wYear = Date.Year, .wMonth = Date.Month, .wDay = Date.Day};
    std::array<wchar_t, TShortText::Capacity> Buffer{};
    const int Length = GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &Time, nullptr, Buffer.data(),
                                       static_cast<int>(Buffer.size()), nullptr);
    if (Length == 0) throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "GetDateFormatEx");
    Text.Assign({Buffer.data(), static_cast<std::size_t>(Length - 1)});
}

std::wstring_view VirtualizationText(TVirtualization Value)
{
    switch (Value) {
    case TVirtualization::Enabled: return UiText(IDS_ENABLED);
    case TVirtualization::Disabled: return UiText(IDS_DISABLED);
    case TVirtualization::NotCapable: return UiText(IDS_NOT_CAPABLE);
    }
    throw std::invalid_argument("Unknown virtualization state.");
}

// The application shows a dash for a missing address.
std::wstring_view AddressText(std::wstring_view Address)
{
    return Address.empty() ? L"-" : Address;
}

// Creates a control owned by Owner and aligns it in Parent. Extent is the width of a
// left-aligned control and the height of a top- or bottom-aligned one. Zero keeps the size
// of a control that sizes itself or fills the client area.
template <class T, class... TArguments>
T& Place(Dcl::TComponent& Owner, Dcl::TWinControl& Parent, Dcl::TAlign Align, int LayoutOrder, int Extent,
         bool Visible, TArguments&&... Arguments)
{
    auto& Control = Owner.Create<T>(std::forward<TArguments>(Arguments)...);
    const bool Vertical = Align == Dcl::TAlign::Left || Align == Dcl::TAlign::Right;
    if (Extent != 0)
        Control.SetGeometry(Dcl::TChildGeometry{{0, 0}, Vertical ? Extent : 100, Vertical ? 100 : Extent});
    Control.SetAlign(Align);
    Control.SetLayoutOrder(LayoutOrder);
    Control.SetVisible(Visible);
    Control.SetParent(&Parent);
    return Control;
}

void ApplyStyle(TPerformanceGraph& Graph, const Dcl::TTrendStyle& Style)
{
    Graph.SetSeries(Style.Series);
    Graph.SetScale(Style.Scale);
    Graph.SetScrollGrid(Style.ScrollGrid);
    Graph.SetBackgroundColor(Style.BackgroundColor);
    Graph.SetGridColor(Style.GridColor);
    Graph.SetFrameColor(Style.FrameColor);
    Graph.SetShowFrame(Style.ShowFrame);
    Graph.SetVisibleSamples(Style.VisibleSamples);
    Graph.SetRendering(Style.Rendering);
    Graph.SetReferenceLine(Style.ReferenceLine);
}

std::wstring_view ResourceName(TResourceKind Kind, std::size_t Device, const TSystemSample& System)
{
    switch (Kind) {
    case TResourceKind::Cpu: return UiText(IDS_CPU);
    case TResourceKind::Memory: return UiText(IDS_MEMORY);
    case TResourceKind::Disk: return System.Disks[Device].Name;
    case TResourceKind::Network: return System.Adapters[Device].Name;
    case TResourceKind::Gpu: return System.Gpus[Device].Name;
    }
    throw std::invalid_argument("Unknown resource kind.");
}

// The labels of a GPU's view by DXCore's hardware type. The application leaves GPU out of an
// NPU's and a media accelerator's memory labels.
struct TGpuLabels {
    unsigned Title, Activity, DedicatedUsage, SharedUsage, Dedicated, Shared, Total;
};

const TGpuLabels& GpuLabels(const TGpuSample& Gpu)
{
    static constexpr TGpuLabels Graphics{IDS_GPU,
                                         IDS_GPU_ACTIVITY,
                                         IDS_DEDICATED_GPU_MEMORY_USAGE,
                                         IDS_SHARED_GPU_MEMORY_USAGE,
                                         IDS_DEDICATED_GPU_MEMORY,
                                         IDS_SHARED_GPU_MEMORY,
                                         IDS_GPU_MEMORY};
    static constexpr TGpuLabels MediaAccelerator{IDS_MEDIA,
                                                 IDS_MEDIA_ACCELERATOR_ACTIVITY,
                                                 IDS_DEDICATED_MEMORY_USAGE,
                                                 IDS_SHARED_MEMORY_USAGE,
                                                 IDS_DEDICATED_MEMORY,
                                                 IDS_SHARED_MEMORY,
                                                 IDS_TOTAL_MEMORY};
    static constexpr TGpuLabels NeuralProcessor{IDS_NPU,
                                                IDS_NPU_ACTIVITY,
                                                IDS_DEDICATED_MEMORY_USAGE,
                                                IDS_SHARED_MEMORY_USAGE,
                                                IDS_DEDICATED_MEMORY,
                                                IDS_SHARED_MEMORY,
                                                IDS_TOTAL_MEMORY};
    if (Gpu.Npu) return NeuralProcessor;
    return Gpu.Media ? MediaAccelerator : Graphics;
}

std::wstring_view ResourceDescription(TResourceKind Kind, std::size_t Device, const TSystemSample& System)
{
    switch (Kind) {
    case TResourceKind::Cpu: return UiText(IDS_CPU_ACTIVITY);
    case TResourceKind::Memory: return UiText(IDS_IN_USE);
    case TResourceKind::Disk: return DiskActiveDescription;
    case TResourceKind::Network:
        // The collector names Bluetooth adapters by their physical medium.
        return System.Adapters[Device].Name == UiText(IDS_BLUETOOTH_PAN)
                   ? UiText(IDS_ABOUT_BLUETOOTH_THROUGHPUT)
                   : UiText(IDS_ABOUT_NETWORK_THROUGHPUT);
    case TResourceKind::Gpu: return UiText(GpuLabels(System.Gpus[Device]).Activity);
    }
    throw std::invalid_argument("Unknown resource kind.");
}

// The name of an entry's mini graph for UI Automation, the chart names.
std::wstring_view GraphName(TResourceKind Kind, std::size_t Device, const TSystemSample& System)
{
    switch (Kind) {
    case TResourceKind::Cpu: return UiText(IDS_CPU);
    case TResourceKind::Memory: return UiText(IDS_MEMORY);
    case TResourceKind::Disk: return UiText(IDS_DISK);
    case TResourceKind::Network: return UiText(IDS_NETWORK);
    case TResourceKind::Gpu: return UiText(GpuLabels(System.Gpus[Device]).Title);
    }
    throw std::invalid_argument("Unknown resource kind.");
}

} // namespace

TPerformanceView::TPerformanceView(Dcl::TConstructionKey Key, const TPageContext& Context)
    : TPanel(Key), Model_(Context.Model), Host_(Context.Host), Settings_(Context.Settings.Performance),
      Rendering_(Context.Rendering),
      List_(Place<TPerformanceList>(*this, *this, Dcl::TAlign::Left, 0,
                                    std::max(Settings_.SidebarWidth - SplitterWidth, ListMinimumWidth), true,
                                    Style_)),
      Splitter_(Place<TSidebarSplitter>(*this, *this, Dcl::TAlign::Left, 1, SplitterWidth, true)),
      Detail_(Place<Dcl::TScrollBox>(*this, *this, Dcl::TAlign::Client, 0, 0, true)),
      Title_(Place<TCaptionBar>(*this, Detail_, Dcl::TAlign::Top, 0, 0, true, Style_, TitleStyle)),
      Charts_(Place<Dcl::TPanel>(*this, Detail_, Dcl::TAlign::Client, 0, 0, true)),
      GraphTop_(Place<TCaptionBar>(*this, Charts_, Dcl::TAlign::Top, 1, 0, true, Style_,
                                   TCaptionStyle{})),
      Graph_(Place<TPerformanceGraph>(*this, Charts_, Dcl::TAlign::Client, 0, 0, true)),
      Processors_(Place<TProcessorGraphs>(*this, Charts_, Dcl::TAlign::Client, 0, 0, false)),
      Engines_(Place<TEngineGraphs>(*this, Charts_, Dcl::TAlign::Client, 0, 0, false, Style_)),
      GraphBottom_(Place<TCaptionBar>(*this, Charts_, Dcl::TAlign::Bottom, 18, 0, true, Style_,
                                      TCaptionStyle{})),
      SecondTop_(Place<TCaptionBar>(*this, Charts_, Dcl::TAlign::Bottom, 17, 0, false, Style_,
                                    TCaptionStyle{})),
      SecondGraph_(Place<TPerformanceGraph>(*this, Charts_, Dcl::TAlign::Bottom, 16, SecondGraphHeight, false)),
      SecondBottom_(Place<TCaptionBar>(*this, Charts_, Dcl::TAlign::Bottom, 15, 0, false, Style_,
                                       TCaptionStyle{})),
      ThirdTop_(Place<TCaptionBar>(*this, Charts_, Dcl::TAlign::Bottom, 14, 0, false, Style_, TCaptionStyle{})),
      ThirdGraph_(Place<TPerformanceGraph>(*this, Charts_, Dcl::TAlign::Bottom, 13, SecondGraphHeight, false)),
      CompositionCaption_(Place<TCaptionBar>(*this, Charts_, Dcl::TAlign::Bottom, 12, 0, false, Style_,
                                             TCaptionStyle{})),
      Composition_(Place<TSegmentBar>(*this, Charts_, Dcl::TAlign::Bottom, 11, CompositionHeight, false)),
      Stats_(Place<TStatTable>(*this, Detail_, Dcl::TAlign::Bottom, 10, 0, true, Style_)),
      Events_(Create<Dcl::TApplicationEvents>()), DetailMenu_(Create<Dcl::TContextMenu>()),
      ChangeGraphItem_(DetailMenu_.AddItem(Dcl::TMenuItemKind::Submenu)),
      OverallItem_(ChangeGraphItem_.AddItem(Dcl::TMenuItemKind::Command)),
      LogicalProcessorsItem_(ChangeGraphItem_.AddItem(Dcl::TMenuItemKind::Command)),
      NumaNodesItem_(ChangeGraphItem_.AddItem(Dcl::TMenuItemKind::Command)),
      SingleEngineItem_(ChangeGraphItem_.AddItem(Dcl::TMenuItemKind::Command)),
      MultipleEnginesItem_(ChangeGraphItem_.AddItem(Dcl::TMenuItemKind::Command)),
      KernelTimesItem_(DetailMenu_.AddItem(Dcl::TMenuItemKind::Command)),
      ChartSeparator_(DetailMenu_.AddItem(Dcl::TMenuItemKind::Separator)),
      GraphSummaryItem_(DetailMenu_.AddItem(Dcl::TMenuItemKind::Command)),
      ViewItem_(DetailMenu_.AddItem(Dcl::TMenuItemKind::Submenu)), SidebarMenu_(Create<Dcl::TContextMenu>()),
      SidebarSummaryItem_(SidebarMenu_.AddItem(Dcl::TMenuItemKind::Command)),
      ShowGraphsItem_(SidebarMenu_.AddItem(Dcl::TMenuItemKind::Command)),
      HideGraphsItem_(SidebarMenu_.AddItem(Dcl::TMenuItemKind::Command))
{
    SetBevelOuter(Dcl::TPanelBevel::None);
    SetShowCaption(false);
    // The page panes are raw UI Automation elements, so screen readers pass them.
    SetAccessibleView(Dcl::TAccessibleViewMembership::Raw);
    // The scroll viewer shows its scroll bars as needed and moves the content while a thumb is
    // dragged. The charts' minimum width sets the horizontal extent.
    Detail_.SetBorderStyle(Dcl::TBorderStyle::None);
    auto Horizontal = Detail_.GetHorzScrollBar();
    Horizontal.Tracking = true;
    Detail_.SetHorzScrollBar(Horizontal);
    auto Vertical = Detail_.GetVertScrollBar();
    Vertical.Tracking = true;
    Detail_.SetVertScrollBar(Vertical);
    Detail_.SetPadding(DetailPadding);
    Charts_.SetMinWidth(ContentMinimumWidth);
    // The chart group takes the keyboard focus without showing it, and its context menu key opens
    // the detail view's menu.
    Charts_.SetBevelOuter(Dcl::TPanelBevel::None);
    Charts_.SetShowCaption(false);
    Charts_.SetTabStop(true);
    Charts_.SetAccessibleRole(Dcl::TAccessibleRole::Group);
    Charts_.SetAccessibleName(Dcl::TExplicitAccessibleText{std::wstring(UiText(IDS_RESOURCE_GRAPHS))});

    List_.GetOnSelect().Bind<&TPerformanceView::ResourceSelected>(*this);
    List_.GetOnOpen().Bind<&TPerformanceView::SidebarSummaryClicked>(*this);
    List_.SetMinWidth(ListMinimumWidth);
    // The divider never takes the keyboard focus from the list.
    Splitter_.SetTabStop(false);
    // The application resizes the sidebar live while the divider is dragged.
    Splitter_.SetResizeStyle(Dcl::TResizeStyle::Update);
    Splitter_.SetPanes(Dcl::TComponentRef<Dcl::TControl>(List_), Dcl::TComponentRef<Dcl::TControl>(Detail_));
    Splitter_.GetOnMoved().Bind<&TPerformanceView::SplitterMoved>(*this);
    Splitter_.GetOnDoubleClick().Bind<&TPerformanceView::SplitterDoubleClicked>(*this);
    Graph_.SetMinHeight(GraphMinimumHeight);
    SecondGraph_.SetMinHeight(SecondGraphHeight);
    ThirdGraph_.SetMinHeight(SecondGraphHeight);
    Composition_.SetMinHeight(CompositionHeight);
    Processors_.SetMinHeight(ProcessorsMinimumHeight);
    Engines_.GetOnEngineChosen().Bind<&TPerformanceView::EngineChosen>(*this);
    for (const auto& [Control, Spacing] : std::initializer_list<std::pair<Dcl::TControl*, Dcl::TInsets>>{
             {&Title_, TitleMargins},
             {&GraphTop_, TopCaptionMargins},
             {&GraphBottom_, BottomCaptionMargins},
             {&SecondTop_, SecondTopMargins},
             {&SecondGraph_, {}},
             {&SecondBottom_, BottomCaptionMargins},
             {&ThirdTop_, SharedCaptionMargins},
             {&ThirdGraph_, SharedGraphMargins},
             {&CompositionCaption_, CompositionCaptionMargins},
             {&Composition_, CompositionMargins},
             {&Stats_, StatsMargins}}) {
        Control->SetAlignWithMargins(true);
        Control->SetMargins(Spacing);
    }
    // The reference line labels use Segoe UI 8 pt.
    Graph_.SetFont(ReferenceFont);
    SecondGraph_.SetFont(ReferenceFont);
    for (auto* Graph : {&Graph_, &SecondGraph_, &ThirdGraph_}) Graph->SetShowHint(true);
    GraphBottom_.SetTexts(TimeSpan, L"0");
    SecondBottom_.SetTexts(TimeSpan, L"0");
    ThirdTop_.SetTexts(UiText(IDS_SHARED_GPU_MEMORY_USAGE), L"");
    CompositionCaption_.SetTexts(UiText(IDS_MEMORY_COMPOSITION), L"");
    Composition_.SetAccessibleName(Dcl::TExplicitAccessibleText{std::wstring(UiText(IDS_MEMORY_COMPOSITION_CHART))});
    ApplyColors();

    // Context menus of the detail view and resource list.
    ChangeGraphItem_.SetCaption(UiText(IDS_CHANGE_GRAPH_TO));
    OverallItem_.SetCaption(UiText(IDS_OVERALL_UTILIZATION));
    OverallItem_.GetOnClick().Bind<&TPerformanceView::OverallClicked>(*this);
    LogicalProcessorsItem_.SetCaption(UiText(IDS_LOGICAL_PROCESSORS));
    LogicalProcessorsItem_.GetOnClick().Bind<&TPerformanceView::LogicalProcessorsClicked>(*this);
    // Task Mambler has no NUMA node view. Keep the choice disabled.
    NumaNodesItem_.SetCaption(UiText(IDS_NUMA_NODES));
    NumaNodesItem_.SetEnabled(false);
    SingleEngineItem_.SetCaption(UiText(IDS_SINGLE_ENGINE));
    SingleEngineItem_.GetOnClick().Bind<&TPerformanceView::SingleEngineClicked>(*this);
    MultipleEnginesItem_.SetCaption(UiText(IDS_MULTIPLE_ENGINES));
    MultipleEnginesItem_.GetOnClick().Bind<&TPerformanceView::MultipleEnginesClicked>(*this);
    // The application marks the current graph and the shown kind of resource with a bullet. The
    // CPU and the GPU choices are separate groups.
    for (auto* Item : {&OverallItem_, &LogicalProcessorsItem_, &NumaNodesItem_}) {
        Item->SetRadioItem(true);
        Item->SetGroupIndex(1);
    }
    for (auto* Item : {&SingleEngineItem_, &MultipleEnginesItem_}) {
        Item->SetRadioItem(true);
        Item->SetGroupIndex(2);
    }
    KernelTimesItem_.SetCaption(UiText(IDS_SHOW_KERNEL_TIMES));
    KernelTimesItem_.GetOnClick().Bind<&TPerformanceView::KernelTimesClicked>(*this);
    GraphSummaryItem_.SetCaption(UiText(IDS_GRAPH_SUMMARY_VIEW));
    GraphSummaryItem_.GetOnClick().Bind<&TPerformanceView::GraphSummaryClicked>(*this);
    ViewItem_.SetCaption(UiText(IDS_VIEW));
    static const std::array<std::wstring_view, 5> ViewCaptions{UiText(IDS_CPU_MENU), UiText(IDS_MEMORY_MENU), UiText(IDS_DISK_MENU), UiText(IDS_NETWORK_MENU), UiText(IDS_GPU_MENU)};
    for (std::size_t Index = 0; Index < ViewCaptions.size(); ++Index) {
        ViewItems_[Index] = &ViewItem_.AddItem(Dcl::TMenuItemKind::Command);
        ViewItems_[Index]->SetCaption(std::wstring(ViewCaptions[Index]));
        ViewItems_[Index]->SetRadioItem(true);
        ViewItems_[Index]->GetOnClick().Bind<&TPerformanceView::ViewClicked>(*this);
    }
    DetailMenu_.AddItem(Dcl::TMenuItemKind::Separator);
    DetailMenu_.AddItem(Dcl::TMenuItemKind::Command).SetAction(Dcl::TComponentRef<Dcl::TAction>(Context.CopyAction));
    DetailMenu_.GetOnOpening().Bind<&TPerformanceView::DetailMenuOpening>(*this);
    Detail_.SetContextMenu(Dcl::TComponentRef<Dcl::TContextMenu>(DetailMenu_));
    Charts_.SetContextMenu(Dcl::TComponentRef<Dcl::TContextMenu>(DetailMenu_));

    SidebarSummaryItem_.SetCaption(UiText(IDS_SUMMARY_VIEW));
    SidebarSummaryItem_.GetOnClick().Bind<&TPerformanceView::SidebarSummaryClicked>(*this);
    ShowGraphsItem_.SetCaption(UiText(IDS_SHOW_GRAPHS));
    ShowGraphsItem_.GetOnClick().Bind<&TPerformanceView::ShowGraphsClicked>(*this);
    HideGraphsItem_.SetCaption(UiText(IDS_HIDE_GRAPHS));
    HideGraphsItem_.GetOnClick().Bind<&TPerformanceView::HideGraphsClicked>(*this);
    SidebarMenu_.AddItem(Dcl::TMenuItemKind::Separator);
    SidebarMenu_.AddItem(Dcl::TMenuItemKind::Command).SetAction(Dcl::TComponentRef<Dcl::TAction>(Context.CopyAction));
    SidebarMenu_.GetOnOpening().Bind<&TPerformanceView::SidebarMenuOpening>(*this);
    List_.SetContextMenu(Dcl::TComponentRef<Dcl::TContextMenu>(SidebarMenu_));

    Events_.GetOnMessage().Bind<&TPerformanceView::MessageArrived>(*this);
    // Choose the visible charts and size the statistics before the notebook realizes the page.
    SynchronizeResources(Model_.Latest().System);
}

void TPerformanceView::Apply(const std::shared_ptr<const TSnapshot>& Snapshot)
{
    // Until the first snapshot arrives, the entries and the detail show no values.
    if (!Model_.Sampled()) return;
    const auto& System = Snapshot->System;
    SynchronizeResources(System);
    UpdateEntries(System);
    UpdateDetail(System);
}

std::vector<TPageCommand> TPerformanceView::Commands() const
{
    using enum TCommandPlacement;
    return {
        {UiText(IDS_COPY), UiText(IDS_HINT_COPY), Glyphs::Copy, CanCopy(), Menu},
        {UiText(IDS_RESOURCE_MONITOR), UiText(IDS_OPEN_RESOURCE_MONITOR), Glyphs::ResourceMonitor, true, Menu, true},
    };
}

// Copy, then Resource Monitor.
void TPerformanceView::RunCommand(std::size_t Index)
{
    if (Index == 0)
        CopyToClipboard(GetAncestor(GetHandle(), GA_ROOT), CopyText());
    else
        ShellExecuteW(nullptr, nullptr, L"resmon.exe", nullptr, nullptr, SW_SHOWNORMAL);
}

void TPerformanceView::SetAllExpanded(bool)
{
    throw std::logic_error("The Performance page has no expandable rows.");
}

std::wstring TPerformanceView::CopyText() const
{
    // The copy of a detail view: the resource list's name, such as GPU 0 for the GPU view's title
    // GPU, the indented device name, then the view's statistics in its own order as indented
    // label and value rows, and an empty line.
    struct TCopyRow {
        std::wstring_view Label;
        // An empty line precedes the row, which starts the second group.
        bool StartsGroup = false;
        // The row is copied when its value is empty, too.
        bool Always = false;
    };
    static const TCopyRow CpuRows[]{
        {UiText(IDS_BASE_SPEED)},          {UiText(IDS_SOCKETS)},           {UiText(IDS_CORES)},          {UiText(IDS_LOGICAL_PROCESSORS_LABEL)},
        {UiText(IDS_VIRTUALIZATION)},      {UiText(IDS_L1_CACHE)},          {UiText(IDS_L2_CACHE)},       {UiText(IDS_L3_CACHE)},
        {UiText(IDS_UTILIZATION), true, true}, {UiText(IDS_SPEED), false, true}, {UiText(IDS_UP_TIME), false, true},
        {UiText(IDS_PROCESSES), false, true},  {UiText(IDS_THREADS), false, true}, {UiText(IDS_HANDLES), false, true}};
    static const TCopyRow MemoryRows[]{
        {UiText(IDS_SPEED_LABEL)}, {UiText(IDS_SLOTS_USED)}, {UiText(IDS_FORM_FACTOR)}, {UiText(IDS_HARDWARE_RESERVED)},
        {UiText(IDS_AVAILABLE), true, true}, {UiText(IDS_CACHED), false, true}, {UiText(IDS_COMMITTED), false, true},
        {UiText(IDS_PAGED_POOL), false, true}, {UiText(IDS_NON_PAGED_POOL), false, true}, {UiText(IDS_IN_USE_COMPRESSED), false, true}};
    static const TCopyRow DiskRows[]{
        {UiText(IDS_CAPACITY)},      {UiText(IDS_FORMATTED)},   {UiText(IDS_SYSTEM_DISK)}, {UiText(IDS_PAGE_FILE)},
        {UiText(IDS_TYPE_LABEL)},          {UiText(IDS_READ_SPEED), true}, {UiText(IDS_WRITE_SPEED)}, {UiText(IDS_ACTIVE_TIME)},
        {UiText(IDS_AVERAGE_RESPONSE_TIME)}};
    static const TCopyRow NetworkRows[]{
        {UiText(IDS_ADAPTER_NAME)}, {UiText(IDS_SSID)}, {UiText(IDS_DNS_NAME)}, {UiText(IDS_CONNECTION_TYPE)}, {UiText(IDS_IPV4_ADDRESS)},
        {UiText(IDS_IPV6_ADDRESS)}, {UiText(IDS_RECEIVE), false, true}, {UiText(IDS_SEND), false, true}};
    const auto* Selected = SelectedResource();
    if (!Selected) return {};
    const auto& Gpus = Model_.Latest().System.Gpus;
    const auto& Labels = GpuLabels(Selected->Kind == TResourceKind::Gpu ? Gpus[Selected->Device] : TGpuSample{});
    const TCopyRow GpuRows[]{
        {UiText(IDS_DRIVER_VERSION), false, true},    {UiText(IDS_DRIVER_DATE), false, true},
        {UiText(IDS_DIRECTX_VERSION), false, true},   {UiText(IDS_PHYSICAL_LOCATION), false, true},
        {UiText(IDS_UTILIZATION), true, true},         {UiText(Labels.Dedicated), false, true},
        {UiText(Labels.Shared), false, true},          {UiText(Labels.Total), false, true}};

    std::span<const TCopyRow> Rows;
    switch (Selected->Kind) {
    case TResourceKind::Cpu: Rows = CpuRows; break;
    case TResourceKind::Memory: Rows = MemoryRows; break;
    case TResourceKind::Disk: Rows = DiskRows; break;
    case TResourceKind::Network: Rows = NetworkRows; break;
    case TResourceKind::Gpu: Rows = GpuRows; break;
    }
    std::wstring Text(List_.Entry(*List_.GetSelected()).Name);
    Text += L"\r\n\r\n\t";
    Text += Title_.RightText();
    Text += L"\r\n\r\n";
    for (const auto& Row : Rows) {
        const auto Value = Stats_.ValueOf(Row.Label);
        if (Value.empty() && !Row.Always) continue;
        if (Row.StartsGroup) Text += L"\r\n";
        Text += L'\t';
        Text += Row.Label;
        Text += L'\t';
        Text += Value;
        Text += L"\r\n";
    }
    Text += L"\r\n";
    return Text;
}

// Rebuilds the list when devices appear, disappear or change.
void TPerformanceView::SynchronizeResources(const TSystemSample& System)
{
    std::vector<TResource> Resources{{TResourceKind::Cpu, 0}, {TResourceKind::Memory, 0}};
    for (std::size_t Device = 0; Device < System.Disks.size(); ++Device) Resources.push_back({TResourceKind::Disk, Device});
    for (std::size_t Device = 0; Device < System.Adapters.size(); ++Device)
        Resources.push_back({TResourceKind::Network, Device});
    for (std::size_t Device = 0; Device < System.Gpus.size(); ++Device)
        Resources.push_back({TResourceKind::Gpu, Device, System.Gpus[Device].Identity});

    bool Unchanged = Resources == Resources_ && ProcessorCount_ == System.ProcessorLoads.size();
    for (std::size_t Index = 0; Unchanged && Index < Resources.size(); ++Index)
        Unchanged = List_.Entry(Index).Name == ResourceName(Resources[Index].Kind, Resources[Index].Device, System);
    if (Unchanged) return;

    // The selection stays with its resource. When the selected GPU is gone, the application
    // selects the first GPU in the list, and without one its GPU view waits with nothing selected
    // until a GPU appears. When a device of another kind is gone, the selection keeps its place
    // in the list.
    const bool WaitingForGpu = !Resources_.empty() && !List_.GetSelected();
    const auto* Selected = Resources_.empty() ? nullptr : SelectedResource();
    const auto Previous = Selected ? std::optional(*Selected) : std::nullopt;
    Resources_ = std::move(Resources);
    ProcessorCount_ = System.ProcessorLoads.size();
    EngineChoices_.assign(System.Gpus.size(), {});
    std::vector<TPerformanceEntry> Entries;
    for (const auto& Resource : Resources_) {
        TPerformanceEntry Entry;
        Entry.Name = ResourceName(Resource.Kind, Resource.Device, System);
        // The application describes every GPU entry as GPU activity and gives the GPU's own
        // description to its chart only, the other charts having none.
        const auto Description = ResourceDescription(Resource.Kind, Resource.Device, System);
        const bool Gpu = Resource.Kind == TResourceKind::Gpu;
        Entry.Description = Gpu ? UiText(IDS_GPU_ACTIVITY) : Description;
        Entry.GraphName = GraphName(Resource.Kind, Resource.Device, System);
        Entry.GraphDescription = Gpu ? Description : std::wstring_view();
        Entry.GraphStyle = EntryStyle(Resource);
        Entry.Lines = EntryLines(Resource.Kind);
        switch (Resource.Kind) {
        case TResourceKind::Cpu:
            Entry.History = Model_.CpuHistory();
            break;
        case TResourceKind::Memory:
            Entry.History = Model_.MemoryHistory();
            break;
        case TResourceKind::Disk:
            Entry.History = Model_.DiskHistories()[Resource.Device].History;
            break;
        case TResourceKind::Network:
            Entry.History = Model_.AdapterHistories()[Resource.Device].History;
            break;
        case TResourceKind::Gpu:
            Entry.History = Model_.GpuHistories()[Resource.Device].Utilization;
            break;
        }
        Entries.push_back(std::move(Entry));
    }
    List_.SetEntries(std::move(Entries));
    const auto Index = [this](auto Position) { return static_cast<std::size_t>(Position - Resources_.begin()); };
    const auto Kept = Previous ? std::ranges::find(Resources_, *Previous) : Resources_.end();
    if (Kept != Resources_.end()) {
        List_.SetSelected(Index(Kept));
    } else if (WaitingForGpu || (Previous && Previous->Kind == TResourceKind::Gpu)) {
        const auto FirstGpu = std::ranges::find(Resources_, TResourceKind::Gpu, &TResource::Kind);
        List_.SetSelected(FirstGpu == Resources_.end() ? std::nullopt : std::optional(Index(FirstGpu)));
    }
    if (!AutoHideGraphs_) AutoHideGraphs_ = !Settings_.AutoHideOverridden && Resources_.size() > AutoHideGraphsAbove;
    ApplyGraphsShown();
    ConfigureSelectedResource();
}

void TPerformanceView::UpdateEntries(const TSystemSample& System)
{
    // Accessible names combine the resource name with the utilization, or with the send and
    // receive rates of the detail view.
    for (std::size_t Index = 0; Index < Resources_.size(); ++Index) {
        auto& Entry = List_.Entry(Index);
        auto& Lines = Entry.Lines;
        const auto Device = Resources_[Index].Device;
        const auto Kind = Resources_[Index].Kind;
        if (!System.HardwareAvailable && Kind != TResourceKind::Cpu && Kind != TResourceKind::Memory) {
            Entry.AccessibleName.Assign(Entry.Name);
            for (auto& Span : Lines[1]) Span.Text.Assign(L"");
            continue;
        }
        switch (Kind) {
        case TResourceKind::Cpu:
            Lines[0][0].Text.Format(L"{:.0f}%", System.Cpu * 100);
            if (System.HardwareAvailable)
                Lines[0][1].Text.FormatTextIn(DecimalLocale(), IDS_GIGAHERTZ_FORMAT, System.CpuGigahertz);
            else
                Lines[0][1].Text.Assign(L"");
            Entry.AccessibleName.Format(L"{} {}", Entry.Name, Lines[0][0].Text.View());
            break;
        case TResourceKind::Memory:
            FormatSidebarMemory(Lines[0][0].Text, UsedMemory(System.Memory), System.Memory.Total);
            Entry.AccessibleName.Format(L"{} {}", Entry.Name, Lines[0][0].Text.View());
            break;
        case TResourceKind::Disk:
            Lines[0][0].Text.Assign(System.Disks[Device].Type);
            Lines[1][0].Text.Format(L"{:.0f}%", System.Disks[Device].ActiveTime * 100);
            Entry.AccessibleName.Format(L"{} {}", Entry.Name, Lines[1][0].Text.View());
            break;
        case TResourceKind::Network: {
            const auto& Adapter = System.Adapters[Device];
            Lines[0][0].Text.Assign(Adapter.ConnectionName);
            Lines[1][0].Text.Assign(L"S: ");
            Lines[1][2].Text.Assign(L"R: ");
            FormatSidebarRates(Lines[1][1].Text, Lines[1][3].Text, Adapter.SendBitsPerSecond,
                               Adapter.ReceiveBitsPerSecond);
            TShortText Send, Receive;
            FormatBitRate(Send, Adapter.SendBitsPerSecond);
            FormatBitRate(Receive, Adapter.ReceiveBitsPerSecond);
            Entry.AccessibleName.Format(L"{} {} {} {} {}", Entry.Name, UiText(IDS_SEND), Send.View(),
                                        UiText(IDS_RECEIVE), Receive.View());
            const auto& Tier = Model_.AdapterTier(Device);
            Entry.GraphStyle.Scale = TierScale(Tier);
            Entry.GraphStyle.ReferenceLine = ReferenceLine(TResourceKind::Network, Tier, false);
            break;
        }
        case TResourceKind::Gpu: {
            const auto& Gpu = System.Gpus[Device];
            Lines[0][0].Text.Assign(Gpu.Description);
            Lines[1][0].Text.Format(L"{:.0f}%", Gpu.Utilization * 100);
            Entry.AccessibleName.Format(L"{} {}", Entry.Name, Lines[1][0].Text.View());
            // The application hides the temperature when the driver gives none.
            if (Gpu.Temperature != 0)
                Lines[1][1].Text.Format(L"({} °C)", Gpu.Temperature);
            else
                Lines[1][1].Text.Assign(L"");
            break;
        }
        }
    }
    List_.EntriesChanged();
}

// Configures the detail view for the selected resource: graphs, histories, visible parts
// and the statistics layout.
void TPerformanceView::ConfigureSelectedResource()
{
    // The GPU view that waits for a GPU keeps what it shows.
    const auto* Selected = SelectedResource();
    if (!Selected) return;
    const auto& Resource = *Selected;
    const auto Kind = Resource.Kind;
    const bool LogicalProcessors = Kind == TResourceKind::Cpu && Settings_.CpuGraph == TCpuGraphMode::LogicalProcessors;
    const bool Disk = Kind == TResourceKind::Disk, Memory = Kind == TResourceKind::Memory;
    const bool Gpu = Kind == TResourceKind::Gpu;

    Detail_.BeginLayoutUpdate();
    Charts_.BeginLayoutUpdate();
    GraphTop_.SetVisible(!Gpu);
    Graph_.SetVisible(!LogicalProcessors && !Gpu);
    Processors_.SetVisible(LogicalProcessors);
    Engines_.SetVisible(Gpu);
    GraphBottom_.SetVisible(!Gpu);
    // The logical processor view keeps the line below its graphs blank.
    if (LogicalProcessors)
        GraphBottom_.SetTexts(L"", L"");
    else
        GraphBottom_.SetTexts(TimeSpan, L"0");
    SecondTop_.SetVisible(Disk);
    SecondGraph_.SetVisible(Disk);
    SecondTop_.SetMargins(Gpu ? DedicatedCaptionMargins : SecondTopMargins);
    SecondGraph_.SetMargins(Gpu ? DedicatedGraphMargins : Dcl::TInsets{});
    SecondBottom_.SetVisible(Disk);
    ThirdTop_.SetVisible(false);
    ThirdGraph_.SetVisible(false);
    CompositionCaption_.SetVisible(Memory);
    Composition_.SetVisible(Memory);
    // The large graphs' tooltips. Its overall CPU graph is not covered.
    Graph_.SetHint(Kind == TResourceKind::Cpu ? L"" : ResourceDescription(Kind, Resource.Device, Model_.Latest().System));
    if (Disk) SecondGraph_.SetHint(DiskTransferDescription);
    switch (Kind) {
    case TResourceKind::Cpu: {
        const auto Style = MakeStyle(Kind, Settings_.ShowKernelTimes ? 2 : 1, PercentScale, true);
        ApplyStyle(Graph_, Style);
        Graph_.SetHistory(Model_.CpuHistory());
        Graph_.SetAccessibleName(Dcl::TExplicitAccessibleText{std::wstring(UiText(IDS_CPU_UTILIZATION))});
        const auto& Histories = Model_.ProcessorHistories();
        Processors_.SetHistories({Histories.begin(), Histories.end()});
        Processors_.SetStyle(Style);
        Stats_.SetLayout(TStatArrangement::Rows,
                         {{UiText(IDS_UTILIZATION), UiText(IDS_SPEED)}, {UiText(IDS_PROCESSES), UiText(IDS_THREADS), UiText(IDS_HANDLES)}, {UiText(IDS_UP_TIME)}},
                         {UiText(IDS_BASE_SPEED), UiText(IDS_SOCKETS), UiText(IDS_CORES), UiText(IDS_LOGICAL_PROCESSORS_LABEL), UiText(IDS_VIRTUALIZATION),
                          UiText(IDS_L1_CACHE), UiText(IDS_L2_CACHE), UiText(IDS_L3_CACHE)});
        break;
    }
    case TResourceKind::Memory:
        ApplyStyle(Graph_, MakeStyle(Kind, 1, PercentScale, true));
        Graph_.SetHistory(Model_.MemoryHistory());
        Graph_.SetAccessibleName(Dcl::TExplicitAccessibleText{std::wstring(UiText(IDS_MEMORY_USAGE))});
        Stats_.SetLayout(TStatArrangement::Rows,
                         {{UiText(IDS_IN_USE_COMPRESSED), UiText(IDS_AVAILABLE)}, {UiText(IDS_COMMITTED), UiText(IDS_CACHED)},
                          {UiText(IDS_PAGED_POOL), UiText(IDS_NON_PAGED_POOL)}},
                         {UiText(IDS_SPEED_LABEL), UiText(IDS_SLOTS_USED), UiText(IDS_FORM_FACTOR), UiText(IDS_HARDWARE_RESERVED)});
        break;
    case TResourceKind::Disk:
        ApplyStyle(Graph_, MakeStyle(Kind, 1, PercentScale, true));
        Graph_.SetHistory(Model_.DiskHistories()[Resource.Device].History);
        Graph_.SetAccessibleName(Dcl::TExplicitAccessibleText{std::wstring(UiText(IDS_DISK_ACTIVE_TIME))});
        ApplyStyle(SecondGraph_, MakeStyle(Kind, 2, TierScale(Model_.DiskTransferTier(Resource.Device)), true));
        SecondGraph_.SetHistory(Model_.DiskTransferHistories()[Resource.Device].History);
        SecondGraph_.SetAccessibleName(Dcl::TExplicitAccessibleText{std::wstring(UiText(IDS_DISK_TRANSFER_RATE))});
        Stats_.SetLayout(TStatArrangement::Rows, {{UiText(IDS_ACTIVE_TIME), UiText(IDS_AVERAGE_RESPONSE_TIME)}, {UiText(IDS_READ_SPEED), UiText(IDS_WRITE_SPEED)}},
                         {UiText(IDS_CAPACITY), UiText(IDS_FORMATTED), UiText(IDS_SYSTEM_DISK), UiText(IDS_PAGE_FILE), UiText(IDS_TYPE_LABEL)});
        Stats_.SetLegend(2, TStatLegend::Solid, ActivePalette().Chart(Kind).Line);
        Stats_.SetLegend(3, TStatLegend::Dotted, ActivePalette().Chart(Kind).SecondLine);
        break;
    case TResourceKind::Network:
        ApplyStyle(Graph_, MakeStyle(Kind, 2, TierScale(Model_.AdapterTier(Resource.Device)), true));
        Graph_.SetHistory(Model_.AdapterHistories()[Resource.Device].History);
        Graph_.SetAccessibleName(Dcl::TExplicitAccessibleText{std::wstring(UiText(IDS_NETWORK_THROUGHPUT))});
        Stats_.SetLayout(TStatArrangement::Rows, {{UiText(IDS_SEND)}, {UiText(IDS_RECEIVE)}},
                         {UiText(IDS_ADAPTER_NAME), UiText(IDS_SSID), UiText(IDS_DNS_NAME), UiText(IDS_CONNECTION_TYPE), UiText(IDS_IPV4_ADDRESS),
                          UiText(IDS_IPV6_ADDRESS)});
        Stats_.SetLegend(0, TStatLegend::Dotted, ActivePalette().Chart(Kind).SecondLine);
        Stats_.SetLegend(1, TStatLegend::Solid, ActivePalette().Chart(Kind).Line);
        break;
    case TResourceKind::Gpu: {
        // The application plots the memory in use against the memory's size and leaves out the
        // chart of a memory that the GPU does not have.
        const auto Style = MakeStyle(Kind, 1, PercentScale, true);
        const auto& Histories = Model_.GpuHistories()[Resource.Device];
        const auto& Sample = Model_.Latest().System.Gpus[Resource.Device];
        const auto& Labels = GpuLabels(Sample);
        Engines_.SetStyle(Style);
        ShowEngines(Resource.Device);
        TShortText Dedicated, Shared;
        FormatSize(Dedicated, static_cast<double>(Sample.DedicatedTotal));
        FormatSize(Shared, static_cast<double>(Sample.SharedTotal));
        SecondTop_.SetTexts(UiText(Labels.DedicatedUsage), Dedicated.View());
        ThirdTop_.SetTexts(UiText(Labels.SharedUsage), Shared.View());
        ApplyStyle(SecondGraph_, Style);
        SecondGraph_.SetHistory(Histories.DedicatedMemory);
        SecondGraph_.SetAccessibleName(Dcl::TExplicitAccessibleText{std::wstring(UiText(Labels.DedicatedUsage))});
        SecondGraph_.SetHint(UiText(Labels.DedicatedUsage));
        ApplyStyle(ThirdGraph_, Style);
        ThirdGraph_.SetHistory(Histories.SharedMemory);
        ThirdGraph_.SetAccessibleName(Dcl::TExplicitAccessibleText{std::wstring(UiText(Labels.SharedUsage))});
        ThirdGraph_.SetHint(UiText(Labels.SharedUsage));
        SecondTop_.SetVisible(Sample.DedicatedTotal != 0);
        SecondGraph_.SetVisible(Sample.DedicatedTotal != 0);
        ThirdTop_.SetVisible(Sample.SharedTotal != 0);
        ThirdGraph_.SetVisible(Sample.SharedTotal != 0);
        Stats_.SetLayout(TStatArrangement::Columns,
                         {{UiText(IDS_UTILIZATION), UiText(Labels.Total)},
                          {UiText(Labels.Dedicated), UiText(Labels.Shared), UiText(IDS_GPU_TEMPERATURE)}},
                         {UiText(IDS_DRIVER_VERSION), UiText(IDS_DRIVER_DATE), UiText(IDS_DIRECTX_VERSION), UiText(IDS_PHYSICAL_LOCATION),
                          UiText(IDS_HARDWARE_RESERVED_MEMORY)});
        break;
    }
    }
    Charts_.EndLayoutUpdate();
    Detail_.EndLayoutUpdate();
    AccessibleValue_ = {};
}

void TPerformanceView::ShowSelectedResource()
{
    ConfigureSelectedResource();
    if (Model_.Sampled()) UpdateDetail(Model_.Latest().System);
}

// The multiple engine view shows the first four engines of the list in a 2 x 2 grid, the first
// two of two or three engines, and its single engine view engine 0 or else the first engine.
void TPerformanceView::ShowEngines(std::size_t Device)
{
    const auto& Gpu = Model_.GpuHistories()[Device];
    const auto& Engines = *Gpu.EngineList;
    const auto IndexOf = [&Engines](std::uint32_t Number) {
        return static_cast<std::size_t>(std::ranges::find(Engines, Number, &TGpuEngine::Number) - Engines.begin());
    };
    const auto Listed = [&](std::uint32_t Number) { return IndexOf(Number) < Engines.size(); };
    const auto CellCount = Engines.size() >= EngineCells ? EngineCells : std::min<std::size_t>(Engines.size(), 2);
    auto& Choice = EngineChoices_[Device];
    if (Choice.Multiple.size() != CellCount || !std::ranges::all_of(Choice.Multiple, Listed) ||
        (!Engines.empty() && !Listed(Choice.Single))) {
        Choice.Multiple.clear();
        for (std::size_t Cell = 0; Cell < CellCount; ++Cell) Choice.Multiple.push_back(Engines[Cell].Number);
        Choice.Single = Engines.empty() || Listed(0) ? 0 : Engines.front().Number;
    }
    std::vector<std::size_t> Cells;
    if (Settings_.GpuGraph == TGpuGraphMode::MultipleEngines)
        for (const auto Number : Choice.Multiple) Cells.push_back(IndexOf(Number));
    else if (!Engines.empty())
        Cells.push_back(IndexOf(Choice.Single));
    const int Requested = Settings_.GpuGraph == TGpuGraphMode::MultipleEngines
                              ? EngineRowHeight * static_cast<int>(CellCount > 2 ? 2 : 1)
                              : SingleEngineHeight;
    Engines_.SetMinHeight(Requested - EngineMeasureShortfall);
    ShownEngines_ = Gpu.EngineList;
    Engines_.SetEngines(Gpu.EngineList, {Gpu.Engines.begin(), Gpu.Engines.end()}, std::move(Cells));
}

void TPerformanceView::UpdateDetail(const TSystemSample& System)
{
    const auto* Selected = SelectedResource();
    if (!Selected) return;
    const auto& Resource = *Selected;
    switch (Resource.Kind) {
    case TResourceKind::Cpu: UpdateCpu(System); break;
    case TResourceKind::Memory: UpdateMemory(System); break;
    case TResourceKind::Disk: UpdateDisk(System, Resource.Device); break;
    case TResourceKind::Network: UpdateNetwork(System, Resource.Device); break;
    case TResourceKind::Gpu: UpdateGpu(System, Resource.Device); break;
    }
    Stats_.ValuesChanged();
}

void TPerformanceView::UpdateCpu(const TSystemSample& System)
{
    Title_.SetTexts(UiText(IDS_CPU), System.ProcessorName);
    GraphTop_.SetTexts(UiText(IDS_PERCENT_UTILIZATION), L"100%");
    if (Settings_.CpuGraph == TCpuGraphMode::LogicalProcessors)
        Processors_.HistoriesChanged();
    else
        Graph_.HistoryChanged();
    Stats_.Dynamic(0).Format(L"{:.0f}%", System.Cpu * 100);
    if (System.HardwareAvailable)
        Stats_.Dynamic(1).FormatText(IDS_GIGAHERTZ_FORMAT, System.CpuGigahertz);
    else
        Stats_.Dynamic(1).Assign(L"");
    if (const auto& Counts = System.ProcessCounts) {
        Stats_.Dynamic(2).Format(L"{}", Counts->Processes);
        Stats_.Dynamic(3).Format(L"{}", Counts->Threads);
        Stats_.Dynamic(4).Format(L"{}", Counts->Handles);
    } else {
        Stats_.Dynamic(2).Assign(L"");
        Stats_.Dynamic(3).Assign(L"");
        Stats_.Dynamic(4).Assign(L"");
    }
    FormatUpTime(Stats_.Dynamic(5), System.UpTimeSeconds);
    Stats_.Static(0).FormatText(IDS_GIGAHERTZ_FORMAT, System.ProcessorBaseGigahertz);
    Stats_.Static(1).Format(L"{}", System.ProcessorSockets);
    Stats_.Static(2).Format(L"{}", System.ProcessorCores);
    Stats_.Static(3).Format(L"{}", System.ProcessorLoads.size());
    Stats_.Static(4).Assign(VirtualizationText(System.Virtualization));
    FormatBytes(Stats_.Static(5), System.L1CacheBytes);
    FormatBytes(Stats_.Static(6), System.L2CacheBytes);
    FormatBytes(Stats_.Static(7), System.L3CacheBytes);
    // The application leaves out the L2 and L3 rows of processors without those caches.
    Stats_.SetStaticVisible(6, System.L2CacheBytes != 0);
    Stats_.SetStaticVisible(7, System.L3CacheBytes != 0);
    Processors_.SetParked(System.ProcessorParked);
    TShortText Value;
    Value.FormatText(IDS_CPU_PERCENT, System.Cpu * 100);
    UpdateAccessibleValue(Value);
}

void TPerformanceView::UpdateMemory(const TSystemSample& System)
{
    const auto& Memory = System.Memory;
    // The title shows the installed memory and the graph the usable memory.
    TShortText Installed, Total;
    FormatSize(Installed, static_cast<double>(Memory.Total + Memory.HardwareReserved));
    FormatScaled(Total, ScaleBytes(static_cast<double>(Memory.Total)));
    Title_.SetTexts(UiText(IDS_MEMORY), Installed.View());
    GraphTop_.SetTexts(UiText(IDS_MEMORY_USAGE), Total.View());
    Graph_.HistoryChanged();

    static const std::array<std::wstring_view, TSegmentBar::SegmentCount> Names{UiText(IDS_IN_USE), UiText(IDS_MODIFIED), UiText(IDS_STANDBY),
                                                                             UiText(IDS_FREE)};
    // The segment tooltips give the sizes in whole megabytes and explain the segments.
    static const std::array<std::wstring_view, TSegmentBar::SegmentCount> Explanations{
        UiText(IDS_ABOUT_MEMORY_IN_USE),
        UiText(IDS_ABOUT_MEMORY_MODIFIED),
        UiText(IDS_ABOUT_MEMORY_STANDBY),
        UiText(IDS_ABOUT_MEMORY_FREE)};
    const auto Megabytes = [](std::uint64_t Bytes) { return static_cast<double>(Bytes) / Mebibyte; };
    const std::array Parts{Memory.InUse, Memory.Modified, Memory.Standby, Memory.Free};
    for (std::size_t Index = 0; Index < Parts.size(); ++Index) {
        auto& Segment = Composition_.Segment(Index);
        Segment.Value = static_cast<double>(Parts[Index]);
        Segment.Name = Names[Index];
        Segment.Hint.clear();
        AppendFormattedUiText(Segment.Hint, IDS_MEMORY_SEGMENT_HINT, Names[Index],
                       Megabytes(Parts[Index]), Explanations[Index]);
    }
    // The estimate scales the compressed memory by the store's compression ratio.
    auto& InUseHint = Composition_.Segment(0).Hint;
    if (Memory.Store) {
        const auto& Store = *Memory.Store;
        const double Ratio = Store.CompressedBytes != 0 && Store.DataBytes > Store.CompressedBytes
                                 ? static_cast<double>(Store.DataBytes) / static_cast<double>(Store.CompressedBytes)
                                 : 1.0;
        const double Compressed = Megabytes(Memory.Compressed), Estimate = Compressed * Ratio;
        AppendFormattedUiText(InUseHint, IDS_ABOUT_MEMORY_COMPRESSED,
                       Compressed, Estimate, Estimate - Compressed);
    } else {
        InUseHint += UiText(IDS_ABOUT_MEMORY_COMPRESSION_OFF);
    }
    Composition_.SegmentsChanged();

    TShortText InUse, Compressed;
    FormatSize(InUse, static_cast<double>(UsedMemory(Memory)));
    FormatSize(Compressed, static_cast<double>(Memory.Compressed));
    Stats_.Dynamic(0).Format(L"{} ({})", InUse.View(), Compressed.View());
    FormatSize(Stats_.Dynamic(1), static_cast<double>(AvailableMemory(Memory)));
    FormatSizePair(Stats_.Dynamic(2), static_cast<double>(Memory.Committed), static_cast<double>(Memory.CommitLimit));
    FormatSize(Stats_.Dynamic(3), static_cast<double>(Memory.Modified + Memory.Standby));
    FormatSize(Stats_.Dynamic(4), static_cast<double>(Memory.PagedPool));
    FormatSize(Stats_.Dynamic(5), static_cast<double>(Memory.NonPagedPool));
    const auto& Modules = System.MemoryModules;
    const auto& Slots = *Modules.Slots;
    Stats_.Static(0).FormatText(IDS_MEGATRANSFERS_FORMAT, Modules.SpeedMegatransfers);
    Stats_.Static(1).FormatText(IDS_SLOTS_USED_FORMAT, std::ranges::count_if(Slots, [](const TMemorySlot& Slot) { return Slot.Bytes != 0; }),
                            Slots.size());
    Stats_.Static(2).Assign(Modules.FormFactor);
    FormatSize(Stats_.Static(3), static_cast<double>(Memory.HardwareReserved));
    Stats_.SetStaticVisible(0, Modules.SpeedMegatransfers != 0);
    Stats_.SetStaticVisible(1, !Slots.empty());
    Stats_.SetStaticVisible(2, !Modules.FormFactor.empty());
    // The slot list names nine slots and ends with an ellipsis from the tenth on.
    constexpr std::size_t ListedSlots = 9;
    SlotsHint_.clear();
    for (std::size_t Slot = 0; Slot < std::min(Slots.size(), ListedSlots + 1); ++Slot) {
        if (Slot != 0) SlotsHint_ += L"\r\n";
        if (Slot == ListedSlots) {
            SlotsHint_ += L"...";
        } else if (Slots[Slot].Bytes == 0) {
            AppendFormattedUiText(SlotsHint_, IDS_SLOT_EMPTY, Slot + 1);
        } else {
            TShortText Size;
            FormatSize(Size, static_cast<double>(Slots[Slot].Bytes));
            AppendFormattedUiText(SlotsHint_, IDS_SLOT_MTS, Slot + 1, Size.View(),
                           Slots[Slot].SpeedMegatransfers);
        }
    }
    Stats_.SetStaticHint(1, SlotsHint_);
    TShortText Value;
    Value.FormatText(IDS_MEMORY_PERCENT_IN_USE,
                 100.0 * static_cast<double>(UsedMemory(Memory)) / static_cast<double>(Memory.Total));
    UpdateAccessibleValue(Value);
}

void TPerformanceView::UpdateDisk(const TSystemSample& System, std::size_t Device)
{
    const auto& Disk = System.Disks[Device];
    Title_.SetTexts(Disk.Name, Disk.Model);
    GraphTop_.SetTexts(UiText(IDS_ACTIVE_TIME), L"100%");
    Graph_.HistoryChanged();
    const auto& Tier = Model_.DiskTransferTier(Device);
    SecondGraph_.SetScale(TierScale(Tier));
    SecondGraph_.SetReferenceLine(ReferenceLine(TResourceKind::Disk, Tier, true));
    SecondGraph_.HistoryChanged();
    SecondTop_.SetTexts(UiText(IDS_DISK_TRANSFER_RATE), Tier.Caption);

    if (System.HardwareAvailable) {
        Stats_.Dynamic(0).Format(L"{:.0f}%", Disk.ActiveTime * 100);
        const double Response = Disk.AverageResponseMilliseconds;
        FormatNumber(Stats_.Dynamic(1), Response, Response >= 0.05 && Response < 99.95 ? 1 : 0, UiText(IDS_MS));
        FormatByteRate(Stats_.Dynamic(2), Disk.ReadBytesPerSecond);
        FormatByteRate(Stats_.Dynamic(3), Disk.WriteBytesPerSecond);
    } else {
        for (std::size_t Index = 0; Index < 4; ++Index) Stats_.Dynamic(Index).Assign(L"");
    }
    // The application cuts the sizes to whole megabytes first.
    const auto Capacity = Disk.CapacityBytes / Mebibyte * Mebibyte;
    FormatSize(Stats_.Static(0), static_cast<double>(Capacity));
    FormatSize(Stats_.Static(1), static_cast<double>(Disk.FormattedBytes / Mebibyte * Mebibyte));
    Stats_.Static(2).Assign(Disk.SystemDisk ? UiText(IDS_YES) : UiText(IDS_NO));
    Stats_.Static(3).Assign(Disk.PageFile ? UiText(IDS_YES) : UiText(IDS_NO));
    Stats_.Static(4).Assign(Disk.Type);
    // The application leaves out the capacity of a disk that reports none.
    Stats_.SetStaticVisible(0, Capacity != 0);
    TShortText Value;
    if (System.HardwareAvailable) Value.FormatText(IDS_ACTIVE_TIME_PERCENT, Disk.ActiveTime * 100);
    UpdateAccessibleValue(Value);
}

void TPerformanceView::UpdateNetwork(const TSystemSample& System, std::size_t Device)
{
    const auto& Adapter = System.Adapters[Device];
    Title_.SetTexts(Adapter.Name, Adapter.Description);
    const auto& Tier = Model_.AdapterTier(Device);
    Graph_.SetScale(TierScale(Tier));
    Graph_.SetReferenceLine(ReferenceLine(TResourceKind::Network, Tier, true));
    Graph_.HistoryChanged();
    GraphTop_.SetTexts(UiText(IDS_THROUGHPUT), Tier.Caption);

    if (System.HardwareAvailable) {
        FormatBitRate(Stats_.Dynamic(0), Adapter.SendBitsPerSecond);
        FormatBitRate(Stats_.Dynamic(1), Adapter.ReceiveBitsPerSecond);
    } else {
        for (std::size_t Index = 0; Index < 2; ++Index) Stats_.Dynamic(Index).Assign(L"");
    }
    // The application shows the address rows always and the others when the adapter has them.
    const std::array<std::wstring_view, 4> Optional{Adapter.ConnectionName, Adapter.Ssid, Adapter.DnsName,
                                                    Adapter.ConnectionType};
    for (std::size_t Row = 0; Row < Optional.size(); ++Row) {
        Stats_.Static(Row).Assign(Optional[Row]);
        Stats_.SetStaticVisible(Row, !Optional[Row].empty());
    }
    Stats_.Static(4).Assign(AddressText(Adapter.Ipv4Address));
    Stats_.Static(5).Assign(AddressText(Adapter.Ipv6Address));
    TShortText Value;
    if (System.HardwareAvailable) Value.FormatText(IDS_SEND_RECEIVE, Stats_.Dynamic(0).View(), Stats_.Dynamic(1).View());
    UpdateAccessibleValue(Value);
}

void TPerformanceView::UpdateGpu(const TSystemSample& System, std::size_t Device)
{
    const auto& Gpu = System.Gpus[Device];
    // The GPU view is titled GPU or Compute accelerator, and the resource list numbers the
    // adapters.
    Title_.SetTexts(UiText(GpuLabels(Gpu).Title), Gpu.Description);
    if (Model_.GpuHistories()[Device].EngineList != ShownEngines_) ShowEngines(Device);
    Engines_.HistoriesChanged();
    SecondGraph_.HistoryChanged();
    ThirdGraph_.HistoryChanged();

    if (System.HardwareAvailable) {
        Stats_.Dynamic(0).Format(L"{:.0f}%", Gpu.Utilization * 100);
        FormatSizePair(Stats_.Dynamic(1), static_cast<double>(Gpu.DedicatedUsed + Gpu.SharedUsed),
                       static_cast<double>(Gpu.DedicatedTotal + Gpu.SharedTotal));
        FormatSizePair(Stats_.Dynamic(2), static_cast<double>(Gpu.DedicatedUsed), static_cast<double>(Gpu.DedicatedTotal));
        FormatSizePair(Stats_.Dynamic(3), static_cast<double>(Gpu.SharedUsed), static_cast<double>(Gpu.SharedTotal));
        Stats_.Dynamic(4).Format(L"{} °C", Gpu.Temperature);
    } else {
        for (std::size_t Index = 0; Index < 5; ++Index) Stats_.Dynamic(Index).Assign(L"");
    }
    Stats_.SetDynamicVisible(4, System.HardwareAvailable && Gpu.Temperature != 0);
    const bool HasDriverDate = Gpu.DriverDate.Year != 0;
    Stats_.Static(0).Assign(Gpu.DriverVersion);
    if (HasDriverDate) FormatDate(Stats_.Static(1), Gpu.DriverDate);
    Stats_.Static(2).Assign(Gpu.DirectXVersion);
    Stats_.Static(3).Assign(Gpu.PhysicalLocation);
    FormatSize(Stats_.Static(4), static_cast<double>(Gpu.HardwareReserved));
    Stats_.SetStaticVisible(0, !Gpu.DriverVersion.empty());
    Stats_.SetStaticVisible(1, HasDriverDate);
    Stats_.SetStaticVisible(2, !Gpu.DirectXVersion.empty());
    Stats_.SetStaticVisible(3, !Gpu.PhysicalLocation.empty());
    Stats_.SetStaticVisible(4, Gpu.HardwareReserved != 0);
    TShortText Value;
    if (System.HardwareAvailable) Value.FormatText(IDS_GPU_PERCENT, Gpu.Utilization * 100);
    UpdateAccessibleValue(Value);
}

// Updates the spoken value of the large graph when its text changes.
void TPerformanceView::UpdateAccessibleValue(const TShortText& Value)
{
    if (Value == AccessibleValue_) return;
    AccessibleValue_ = Value;
    Graph_.SetAccessibleValue(Dcl::TExplicitAccessibleText{std::wstring(Value.View())});
}

// Enters or leaves a summary view. The host takes the pane out of the page and sizes the window
// from the pane and the height of its content: the entries of the list, or the detail view's
// title and graphs up to the statistics.
void TPerformanceView::SetSummary(TSummary Summary)
{
    // Moving the list to another parent takes the keyboard focus away from it.
    const bool ListFocused = List_.HandleAllocated() && GetFocus() == List_.GetHandle();
    switch (Summary_) {
    case TSummary::None: break;
    case TSummary::Sidebar:
        List_.SetAlign(Dcl::TAlign::Left);
        List_.SetParent(this);
        Splitter_.SetVisible(true);
        Host_.LeaveSummary();
        break;
    case TSummary::Graphs:
        Detail_.BeginLayoutUpdate();
        Stats_.SetVisible(true);
        Detail_.SetPadding(DetailPadding);
        Charts_.SetMinWidth(ContentMinimumWidth);
        Detail_.EndLayoutUpdate();
        Detail_.SetParent(this);
        Host_.LeaveSummary();
        break;
    }
    Summary_ = Summary;
    switch (Summary) {
    case TSummary::None: break;
    case TSummary::Sidebar:
        Splitter_.SetVisible(false);
        Host_.EnterSummary(List_, List_.EntriesHeight());
        break;
    case TSummary::Graphs: {
        RECT Title{}, Statistics{};
        GetWindowRect(Title_.GetHandle(), &Title);
        GetWindowRect(Stats_.GetHandle(), &Statistics);
        Host_.EnterSummary(Detail_, Statistics.top - Title.top);
        Detail_.BeginLayoutUpdate();
        Stats_.SetVisible(false);
        Detail_.SetPadding(GraphSummaryPadding);
        Charts_.SetMinWidth(SummaryContentMinimumWidth);
        Detail_.EndLayoutUpdate();
        break;
    }
    }
    if (ListFocused) SetFocus(List_.GetHandle());
}

void TPerformanceView::ApplyGraphsShown()
{
    List_.SetShowGraphs(!Settings_.HideGraphs && !AutoHideGraphs_.value_or(false));
}

void TPerformanceView::PresentationChanged(const Dcl::TPresentationChange& Change)
{
    TPanel::PresentationChanged(Change);
    if ((Change.Flags & (Dcl::TPresentationChangeFlags::Colors | Dcl::TPresentationChangeFlags::Theme)) ==
        Dcl::TPresentationChangeFlags::None)
        return;
    // The page's own paint style holds the high contrast state that the palette reads.
    Style_.Reset();
    ApplyColors();
    if (Resources_.empty()) return;
    for (std::size_t Index = 0; Index < Resources_.size(); ++Index)
        List_.Entry(Index).GraphStyle = EntryStyle(Resources_[Index]);
    List_.EntriesChanged();
    ShowSelectedResource();
}

void TPerformanceView::ApplyColors()
{
    const auto& Palette = ActivePalette();
    Detail_.SetBackgroundColor(Palette.Background);
    Charts_.SetBackgroundColor(Palette.Background);
    const auto& Colors = Palette.Composition;
    Composition_.SetLineColors(Colors.Frame, Colors.Separator);
    Composition_.Segment(0).Fill = Colors.InUse;
    Composition_.Segment(1).Fill = Colors.Modified;
    Composition_.Segment(2).Fill = Colors.Available;
    Composition_.Segment(3).Fill = Colors.Available;
    Composition_.SegmentsChanged();
}

Dcl::TTrendStyle TPerformanceView::EntryStyle(const TResource& Resource) const
{
    Dcl::TTrendStyle Style;
    if (Resource.Kind == TResourceKind::Network) {
        const auto& Tier = Model_.AdapterTier(Resource.Device);
        Style = MakeStyle(Resource.Kind, 2, TierScale(Tier), false);
        Style.ReferenceLine = ReferenceLine(Resource.Kind, Tier, false);
    } else {
        Style = MakeStyle(Resource.Kind, 1, PercentScale, false);
    }
    if (Dcl::IsDarkModeEnabled()) Style.BackgroundColor = DarkMiniGraphBackground;
    return Style;
}

// The detail graphs have a grid whose vertical lines move left with the data, and its mini graphs
// have none. The graphs fit the grid rows and spacing to their size. The second series (kernel
// time, send or write) is a dashed line in the second line color. The application fills it only
// on the CPU graphs, the overall one and the logical processors, with the second fill part, so
// kernel time shows as a darker area. In high contrast the application draws no area under the
// lines.
Dcl::TTrendStyle TPerformanceView::MakeStyle(TResourceKind Kind, std::size_t Series, const Dcl::TTrendScale& Scale,
                                             bool Grid) const
{
    const auto& Colors = ActivePalette().Chart(Kind);
    Dcl::TTrendStyle Style;
    Style.Series = {Dcl::TTrendSeriesStyle{.LineColor = Colors.Line,
                                           .FillColor = Colors.Fill,
                                           .Filled = !HighContrast(),
                                           .FillOpacity = Colors.FillOpacity}};
    if (Series == 2)
        Style.Series.push_back(Dcl::TTrendSeriesStyle{.LineColor = Colors.SecondLine,
                                                      .FillColor = Colors.SecondFill,
                                                      .Filled = Kind == TResourceKind::Cpu && !HighContrast(),
                                                      .LineStyle = Dcl::TTrendLineStyle::Dashed,
                                                      .FillOpacity = Colors.SecondFillOpacity});
    Style.Scale = Scale;
    Style.GridRows = Grid ? 10 : 0;
    Style.GridSpacingSamples = Grid ? 3 : 0;
    Style.ScrollGrid = true;
    Style.BackgroundColor = Colors.Background;
    Style.GridColor = Colors.Grid;
    Style.FrameColor = Colors.Frame;
    Style.ShowFrame = true;
    Style.VisibleSamples = static_cast<int>(TMonitorModel::HistoryCapacity);
    Style.Rendering = Rendering_;
    return Style;
}

const TPerformanceView::TResource* TPerformanceView::SelectedResource() const
{
    const auto Index = List_.GetSelected();
    return Index ? &Resources_.at(*Index) : nullptr;
}

bool TPerformanceView::CanCopy() const
{
    return List_.GetSelected().has_value();
}

void TPerformanceView::SetGraphRendering(Dcl::TTrendRendering Rendering)
{
    Rendering_ = Rendering;
    for (std::size_t Index = 0; Index < Resources_.size(); ++Index) List_.Entry(Index).GraphStyle.Rendering = Rendering;
    List_.EntriesChanged();
    ShowSelectedResource();
}

void TPerformanceView::ResourceSelected(Dcl::TComponent&)
{
    ShowSelectedResource();
}

// The detail menu offers the graph choices of the CPU and GPU views, and the kernel times only
// when opened on the CPU graph. The View submenu marks the shown kind of resource and disables
// network and GPU without such a resource.
void TPerformanceView::DetailMenuOpening(Dcl::TComponent&)
{
    // While the GPU view waits for a GPU, the menu marks the GPU view and offers no graph.
    const auto* Selected = SelectedResource();
    const auto Kind = Selected ? Selected->Kind : TResourceKind::Gpu;
    const bool Cpu = Kind == TResourceKind::Cpu, Gpu = Selected && Kind == TResourceKind::Gpu;
    const auto Position = GetMessagePos();
    const POINT Point{GET_X_LPARAM(Position), GET_Y_LPARAM(Position)};
    RECT Top{}, Bottom{};
    GetWindowRect(GraphTop_.GetHandle(), &Top);
    GetWindowRect(GraphBottom_.GetHandle(), &Bottom);
    const RECT Chart{Top.left, Top.top, Bottom.right, Bottom.bottom};
    ChangeGraphItem_.SetVisible(Cpu || Gpu);
    OverallItem_.SetVisible(Cpu);
    OverallItem_.SetChecked(Settings_.CpuGraph == TCpuGraphMode::Overall);
    LogicalProcessorsItem_.SetVisible(Cpu);
    LogicalProcessorsItem_.SetChecked(Settings_.CpuGraph == TCpuGraphMode::LogicalProcessors);
    LogicalProcessorsItem_.SetEnabled(ProcessorCount_ > 1);
    NumaNodesItem_.SetVisible(Cpu);
    SingleEngineItem_.SetVisible(Gpu);
    SingleEngineItem_.SetChecked(Settings_.GpuGraph == TGpuGraphMode::SingleEngine);
    MultipleEnginesItem_.SetVisible(Gpu);
    MultipleEnginesItem_.SetChecked(Settings_.GpuGraph == TGpuGraphMode::MultipleEngines);
    KernelTimesItem_.SetVisible(Cpu && PtInRect(&Chart, Point));
    KernelTimesItem_.SetChecked(Settings_.ShowKernelTimes);
    ChartSeparator_.SetVisible(Cpu || Gpu);
    GraphSummaryItem_.SetChecked(Summary_ == TSummary::Graphs);
    for (std::size_t Index = 0; Index < ViewItems_.size(); ++Index) {
        const auto ItemKind = static_cast<TResourceKind>(Index);
        // Without a system disk Disk shows the CPU.
        const bool Available = ItemKind == TResourceKind::Disk ||
                               std::ranges::any_of(Resources_, [ItemKind](const TResource& Resource) {
                                   return Resource.Kind == ItemKind;
                               });
        ViewItems_[Index]->SetChecked(ItemKind == Kind);
        ViewItems_[Index]->SetEnabled(Available);
    }
}

void TPerformanceView::SidebarMenuOpening(Dcl::TComponent&)
{
    const bool Hidden = Settings_.HideGraphs || AutoHideGraphs_.value_or(false);
    SidebarSummaryItem_.SetChecked(Summary_ == TSummary::Sidebar);
    ShowGraphsItem_.SetVisible(Hidden);
    HideGraphsItem_.SetVisible(!Hidden);
}

void TPerformanceView::SidebarSummaryClicked(Dcl::TComponent&)
{
    SetSummary(Summary_ == TSummary::Sidebar ? TSummary::None : TSummary::Sidebar);
}

void TPerformanceView::GraphSummaryClicked(Dcl::TComponent&)
{
    SetSummary(Summary_ == TSummary::Graphs ? TSummary::None : TSummary::Graphs);
}

// Show graphs under the automatic hiding ends it for good, and otherwise both commands switch the
// saved choice.
void TPerformanceView::ShowGraphsClicked(Dcl::TComponent&)
{
    if (AutoHideGraphs_.value_or(false)) {
        AutoHideGraphs_ = false;
        Settings_.AutoHideOverridden = true;
    } else {
        Settings_.HideGraphs = false;
    }
    ApplyGraphsShown();
}

void TPerformanceView::HideGraphsClicked(Dcl::TComponent&)
{
    Settings_.HideGraphs = true;
    ApplyGraphsShown();
}

void TPerformanceView::ViewClicked(Dcl::TComponent& Sender)
{
    ViewResource(static_cast<TResourceKind>(std::ranges::find(ViewItems_, &Sender) - ViewItems_.begin()));
}

// The View submenu shows the system disk, the last one with the system flag, or the CPU without
// one, and the first adapter or GPU.
void TPerformanceView::ViewResource(TResourceKind Kind)
{
    TResource Target{Kind, 0};
    if (Kind == TResourceKind::Disk) {
        const auto& Disks = Model_.Latest().System.Disks;
        const auto System = std::ranges::find_if(Disks.rbegin(), Disks.rend(),
                                                 [](const TDiskSample& Disk) { return Disk.SystemDisk; });
        Target = System == Disks.rend()
                     ? TResource{TResourceKind::Cpu, 0}
                     : TResource{Kind, static_cast<std::size_t>(Disks.rend() - System - 1)};
    }
    const auto Found = std::ranges::find_if(Resources_, [&Target](const TResource& Resource) {
        return Resource.Kind == Target.Kind && Resource.Device == Target.Device;
    });
    List_.SetSelected(static_cast<std::size_t>(Found - Resources_.begin()));
    ShowSelectedResource();
}

void TPerformanceView::SplitterMoved(Dcl::TComponent&)
{
    Settings_.SidebarWidth = std::get<Dcl::TChildGeometry>(List_.GetGeometry()).Width.value() + SplitterWidth;
}

void TPerformanceView::SplitterDoubleClicked(Dcl::TComponent&)
{
    // The list can take the detail view's width down to the detail view's minimum, as a drag
    // of the splitter can.
    const auto Dpi = GetWindowDpi().value();
    const auto ListBounds = List_.GetNativeBounds().value();
    const auto DetailBounds = Detail_.GetNativeBounds().value();
    const int Room = ListBounds.Width + DetailBounds.Width - ScaleLength(Detail_.GetMinWidth(), Dpi);
    const int Pixels = std::min(List_.FittingWidth(), Room);
    // Rounded up, so the width in device pixels is not below the fitting width.
    const int Logical = (Pixels * 96 + static_cast<int>(Dpi.Value) - 1) / static_cast<int>(Dpi.Value);
    auto Geometry = std::get<Dcl::TChildGeometry>(List_.GetGeometry());
    Geometry.Width = std::max(Logical, ListMinimumWidth);
    List_.SetGeometry(Geometry);
    SplitterMoved(Splitter_);
}

void TPerformanceView::MessageArrived(Dcl::TComponent&, const MSG& Message, bool&)
{
    if (Message.message == WM_MOUSEMOVE) {
        if (!DragStart_ || (Message.wParam & MK_LBUTTON) == 0) return;
        const bool Moved = std::abs(Message.pt.x - DragStart_->x) > GetSystemMetrics(SM_CXDRAG) ||
                           std::abs(Message.pt.y - DragStart_->y) > GetSystemMetrics(SM_CYDRAG);
        if (!Moved) return;
        DragStart_.reset();
        ReleaseCapture();
        SendMessageW(Host_.Form().GetHandle(), WM_SYSCOMMAND, SC_MOVE | HTCAPTION, 0);
        return;
    }
    // The page's windows exist once it was shown.
    if ((Message.message != WM_LBUTTONDOWN && Message.message != WM_LBUTTONDBLCLK) || !Detail_.HandleAllocated())
        return;
    const auto Detail = Detail_.GetHandle();
    const bool OnDetail = Message.hwnd == Detail || IsChild(Detail, Message.hwnd);
    if (!OnDetail && Message.hwnd != List_.GetHandle()) return;
    // The window class may report the second press as WM_LBUTTONDOWN, so the double click is
    // recognized from the time and the distance of the presses.
    const bool Double = OnDetail && DetailPress_ &&
                        Message.time - DetailPress_->time <= GetDoubleClickTime() &&
                        std::abs(Message.pt.x - DetailPress_->pt.x) <= GetSystemMetrics(SM_CXDOUBLECLK) / 2 &&
                        std::abs(Message.pt.y - DetailPress_->pt.y) <= GetSystemMetrics(SM_CYDOUBLECLK) / 2;
    DetailPress_.reset();
    if (OnDetail && !Double) DetailPress_ = Message;
    // A double click does not start a move.
    DragStart_.reset();
    if (Summary_ != TSummary::None && Message.message == WM_LBUTTONDOWN && !Double) DragStart_ = Message.pt;
    if (Double) SetSummary(Summary_ == TSummary::Graphs ? TSummary::None : TSummary::Graphs);
}

void TPerformanceView::OverallClicked(Dcl::TComponent&)
{
    Settings_.CpuGraph = TCpuGraphMode::Overall;
    ShowSelectedResource();
}

void TPerformanceView::LogicalProcessorsClicked(Dcl::TComponent&)
{
    Settings_.CpuGraph = TCpuGraphMode::LogicalProcessors;
    ShowSelectedResource();
}

void TPerformanceView::KernelTimesClicked(Dcl::TComponent&)
{
    Settings_.ShowKernelTimes = !Settings_.ShowKernelTimes;
    ShowSelectedResource();
}

void TPerformanceView::SingleEngineClicked(Dcl::TComponent&)
{
    Settings_.GpuGraph = TGpuGraphMode::SingleEngine;
    ShowEngines(SelectedResource()->Device);
}

void TPerformanceView::MultipleEnginesClicked(Dcl::TComponent&)
{
    Settings_.GpuGraph = TGpuGraphMode::MultipleEngines;
    ShowEngines(SelectedResource()->Device);
}

void TPerformanceView::EngineChosen(Dcl::TComponent&, std::size_t Cell, std::size_t Engine)
{
    // The GPU view that waits for a GPU keeps its engine choices.
    const auto* Selected = SelectedResource();
    if (!Selected) return;
    const auto Device = Selected->Device;
    auto& Choice = EngineChoices_[Device];
    const auto Number = (*ShownEngines_)[Engine].Number;
    if (Settings_.GpuGraph == TGpuGraphMode::SingleEngine)
        Choice.Single = Number;
    else
        Choice.Multiple[Cell] = Number;
    ShowEngines(Device);
}

} // namespace TaskMambler
