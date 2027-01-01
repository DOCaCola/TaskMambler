#include "controls/engine_graphs.hpp"
#include "controls/accessibility.hpp"
#include "controls/palette.hpp"
#include "controls/performance_graph.hpp"
#include <vssym32.h>
#include <algorithm>
#include <format>

namespace TaskMambler {
namespace {

// The engine chart template in logical units: the cell pads its content 2 px, the header line is
// 3 px above the chart, and the chart pads its plot 2 px. The selector's chevron is the ItemsView
// header's sort arrow pointing down.
constexpr int CellPadding = 2, HeaderGap = 3, PlotPadding = 2;

} // namespace

// The selectors exposed through UI Automation: buttons named with the engine that open the engine
// menu when invoked. Each graph is an image valued with the utilization.
class TEngineGraphsPeer final : public Dcl::TWinControlAccessiblePeer {
public:
    explicit TEngineGraphsPeer(TEngineGraphs& Graphs)
        : TWinControlAccessiblePeer(Graphs, Dcl::TAccessibleRole::Pane, true, false), Graphs_(Graphs)
    {
        CellsChanged();
        Graphs_.Peer_ = this;
    }
    ~TEngineGraphsPeer() override { Graphs_.Peer_ = nullptr; }

    // Gives cells that were added elements of their own.
    void CellsChanged()
    {
        while (Parts_.size() < 2 * Graphs_.Cells_.size()) Parts_.push_back(NewPartId());
        Parts_.resize(2 * Graphs_.Cells_.size());
    }

    void Changed(Dcl::TAccessibleChangeKind Kind)
    {
        const Dcl::TAccessibleChange Change{0, Kind};
        PublishChanges(std::span(&Change, 1));
    }

    // Even parts are a cell's engine selector, odd parts its graph.
    Dcl::TAccessiblePatternSet GetPatterns(Dcl::TAccessiblePartId Part) const override
    {
        if (Part == 0) return TWinControlAccessiblePeer::GetPatterns(0);
        const auto Index = static_cast<std::size_t>(std::ranges::find(Parts_, Part) - Parts_.begin());
        return Index % 2 == 0 ? Dcl::TAccessiblePatternSet{Dcl::TAccessiblePattern::Invoke}
                              : Dcl::TAccessiblePatternSet{Dcl::TAccessiblePattern::Value};
    }

    Dcl::TAccessibleSnapshot ReadState(Dcl::TAccessiblePartId Part) const override
    {
        if (Part == 0) return TWinControlAccessiblePeer::ReadState(0);
        const auto Index = static_cast<std::size_t>(std::ranges::find(Parts_, Part) - Parts_.begin());
        const auto Cell = Index / 2;
        const bool Selector = Index % 2 == 0;
        const auto Window = Graphs_.GetHandle();
        Dcl::TAccessibleSnapshot Snapshot;
        Snapshot.Name = Graphs_.EngineName(Cell);
        if (Selector) {
            Snapshot.Role = Dcl::TAccessibleRole::Button;
            Snapshot.Focusable = true;
            Snapshot.Focused = Cell == Graphs_.Focused_ && GetFocus() == Window;
        } else {
            Snapshot.Role = Dcl::TAccessibleRole::Image;
            Snapshot.Value = Graphs_.PercentText(Cell);
            Snapshot.ReadOnly = true;
        }
        RECT Client{};
        GetClientRect(Window, &Client);
        const auto Dc = GetDC(Window);
        const auto Layout = Graphs_.Layout(Cell, Dc, Graphs_.GetWindowDpi().value());
        ReleaseDC(Window, Dc);
        SetClientBounds(Snapshot, Window, Selector ? Layout.Selector : Layout.Plot, Client);
        return Snapshot;
    }

    std::vector<Dcl::TAccessibleReference> Children(Dcl::TAccessiblePartId Part) const override
    {
        if (Part != 0) return {};
        auto Result = TWinControlAccessiblePeer::Children(0);
        for (const auto Child : Parts_) Result.push_back({Dcl::TComponentRef<Dcl::TComponent>(Graphs_), Child});
        return Result;
    }

    std::optional<Dcl::TAccessibleReference> Parent(Dcl::TAccessiblePartId Part) const override
    {
        if (Part == 0) return TWinControlAccessiblePeer::Parent(0);
        return Dcl::TAccessibleReference{Dcl::TComponentRef<Dcl::TComponent>(Graphs_), 0};
    }

    void Execute(const Dcl::TAccessibleRequest& Request) override
    {
        const auto Index = static_cast<std::size_t>(std::ranges::find(Parts_, Request.Part) - Parts_.begin());
        if (Request.Part != 0 && Index % 2 == 0 && Request.Operation == Dcl::TAccessibleOperation::Invoke)
            Graphs_.OpenMenu(Index / 2);
        else
            TWinControlAccessiblePeer::Execute(Request);
    }

private:
    TEngineGraphs& Graphs_;
    // The selector and the graph of each cell.
    std::vector<Dcl::TAccessiblePartId> Parts_;
};

TEngineGraphs::TEngineGraphs(Dcl::TConstructionKey Key, TPaintStyle& Paint)
    : TCustomControl(Key, Dcl::TCustomPaintStyle::Opaque), Paint_(Paint), OnEngineChosen_(*this)
{
}

void TEngineGraphs::SetEngines(TSharedRows<TGpuEngine> Engines,
                               std::vector<std::shared_ptr<const Dcl::TTrendHistory>> Histories,
                               std::vector<std::size_t> Cells)
{
    Engines_ = std::move(Engines);
    Histories_ = std::move(Histories);
    Cells_ = std::move(Cells);
    Focused_ = std::min(Focused_, Cells_.empty() ? 0 : Cells_.size() - 1);
    Invalidate();
    if (Peer_) {
        Peer_->CellsChanged();
        Peer_->Changed(Dcl::TAccessibleChangeKind::Structure);
    }
}

void TEngineGraphs::SetStyle(const Dcl::TTrendStyle& Style)
{
    Style_ = Style;
    Invalidate();
}

void TEngineGraphs::HistoriesChanged()
{
    Invalidate();
    if (Peer_) Peer_->Changed(Dcl::TAccessibleChangeKind::Properties);
}

std::size_t TEngineGraphs::ColumnCount() const
{
    return Cells_.size() >= 2 ? 2 : 1;
}

std::wstring TEngineGraphs::PercentText(std::size_t Cell) const
{
    const auto& History = *Histories_[Cells_[Cell]];
    return std::format(L"{:.0f}%", History.Count() == 0 ? 0.0f : History.Sample(0, History.Count() - 1));
}

// The header line is one line of the engine name's font. The chevron is centered in it, the name
// follows the chevron, and the utilization is centered at the right edge. Both texts keep the
// overhang from the edges of their boxes (TextOverhang).
TEngineGraphs::TCellLayout TEngineGraphs::Layout(std::size_t Cell, HDC Dc, Dcl::TDpi Dpi)
{
    RECT Client{};
    GetClientRect(GetHandle(), &Client);
    const auto Columns = static_cast<LONG>(ColumnCount());
    const auto Rows = static_cast<LONG>((Cells_.size() + ColumnCount() - 1) / ColumnCount());
    const auto Column = static_cast<LONG>(Cell) % Columns, Row = static_cast<LONG>(Cell) / Columns;
    RECT Inner{Client.right * Column / Columns, Client.bottom * Row / Rows, Client.right * (Column + 1) / Columns,
               Client.bottom * (Row + 1) / Rows};
    InflateRect(&Inner, -ScaleLength(CellPadding, Dpi), -ScaleLength(CellPadding, Dpi));

    const auto TitleFont = Paint_.Font(TFontRole::EngineTitle, Dpi);
    const auto PercentFont = Paint_.Font(TFontRole::ChartCaption, Dpi);
    const int LineHeight = FontHeight(TitleFont);
    SIZE Glyph{};
    GetThemePartSize(HeaderTheme_.Get(Dpi), Dc, HP_HEADERSORTARROW, HSAS_SORTEDDOWN, nullptr, TS_TRUE,
                     &Glyph);
    TCellLayout Layout{};
    const int GlyphTop = Inner.top + (LineHeight - Glyph.cy) / 2;
    Layout.Chevron = {Inner.left, GlyphTop, Inner.left + Glyph.cx, GlyphTop + Glyph.cy};
    const int PercentWidth = MeasureLine(Dc, PercentText(Cell), PercentFont) + 2 * TextOverhang(PercentFont);
    Layout.Percent = {Inner.right - PercentWidth, Inner.top, Inner.right, Inner.top + LineHeight};
    const int TitleLeft = Layout.Chevron.right;
    const int TitleWidth = MeasureLine(Dc, EngineName(Cell), TitleFont) + 2 * TextOverhang(TitleFont);
    Layout.Title = {TitleLeft, Inner.top, std::min<LONG>(TitleLeft + TitleWidth, Layout.Percent.left),
                    Inner.top + LineHeight};
    Layout.Selector = {Inner.left, Inner.top, Layout.Title.right, Layout.Title.bottom};
    const int PlotPixelPadding = ScaleLength(PlotPadding, Dpi);
    Layout.Plot = {Inner.left + PlotPixelPadding, Layout.Title.bottom + ScaleLength(HeaderGap, Dpi) + PlotPixelPadding,
                   Inner.right - PlotPixelPadding, Inner.bottom - PlotPixelPadding};
    return Layout;
}

void TEngineGraphs::Paint(HDC Dc, const RECT&)
{
    RECT Client{};
    GetClientRect(GetHandle(), &Client);
    FillSolid(Dc, Client, ToColorRef(ActivePalette().Background));
    if (Cells_.empty()) return;
    const auto Dpi = GetWindowDpi().value();
    const auto Theme = HeaderTheme_.Get(Dpi);
    const auto TitleFont = Paint_.Font(TFontRole::EngineTitle, Dpi);
    const auto PercentFont = Paint_.Font(TFontRole::ChartCaption, Dpi);
    const int TitleOverhang = TextOverhang(TitleFont), PercentOverhang = TextOverhang(PercentFont);
    const bool ShowFocus = GetFocus() == GetHandle() &&
                           (SendMessageW(GetHandle(), WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS) == 0;
    std::vector<RECT> Plots;
    for (std::size_t Cell = 0; Cell < Cells_.size(); ++Cell) {
        const auto Layout = this->Layout(Cell, Dc, Dpi);
        DrawThemeBackground(Theme, Dc, HP_HEADERSORTARROW, HSAS_SORTEDDOWN, &Layout.Chevron, nullptr);
        RECT Title = Layout.Title;
        InflateRect(&Title, -TitleOverhang, 0);
        DrawLine(Dc, Title, EngineName(Cell), TitleFont, PageTextColor(), DT_LEFT | DT_END_ELLIPSIS);
        RECT Percent = Layout.Percent;
        InflateRect(&Percent, -PercentOverhang, 0);
        DrawLine(Dc, Percent, PercentText(Cell), PercentFont, Paint_.Color(TColorRole::ChartCaption, Dpi),
                 DT_RIGHT | DT_VCENTER);
        if (ShowFocus && Cell == Focused_) {
            ::SetTextColor(Dc, PageTextColor());
            SetBkColor(Dc, ToColorRef(ActivePalette().Background));
            DrawFocusRect(Dc, &Layout.Selector);
        }
        Plots.push_back(Layout.Plot);
    }
    const auto& First = Plots.front();
    const auto Grid = FitTrendGrid(First.right - First.left, First.bottom - First.top, Style_.VisibleSamples, Dpi, true);
    Style_.GridRows = Grid.Rows;
    Style_.GridSpacingSamples = Grid.SpacingSamples;
    auto Batch = Renderer_.Begin(Dc, Client, Style_.Rendering, Dpi);
    for (std::size_t Cell = 0; Cell < Cells_.size(); ++Cell) Batch.Paint(Plots[Cell], *Histories_[Cells_[Cell]], Style_);
    Batch.End();
}

bool TEngineGraphs::Input(const Dcl::TCustomInput& Value)
{
    using Kind = Dcl::TCustomInputKind;
    switch (Value.Kind) {
    case Kind::PointerDown: {
        if (Value.Button != Dcl::TPointerButton::Left) break;
        SetFocus(GetHandle());
        const POINT Point{Value.ClientPosition.X, Value.ClientPosition.Y};
        const auto Dc = GetDC(GetHandle());
        const auto Dpi = GetWindowDpi().value();
        std::optional<std::size_t> Hit;
        for (std::size_t Cell = 0; Cell < Cells_.size() && !Hit; ++Cell)
            if (const auto Selector = Layout(Cell, Dc, Dpi).Selector; PtInRect(&Selector, Point)) Hit = Cell;
        ReleaseDC(GetHandle(), Dc);
        if (!Hit) return true;
        FocusCell(*Hit);
        OpenMenu(*Hit);
        return true;
    }
    case Kind::KeyDown:
        if (Cells_.empty()) break;
        switch (Value.Key) {
        case VK_SPACE:
        case VK_RETURN: OpenMenu(Focused_); return true;
        // The dialog code asks for Tab only while it moves to another selector.
        case VK_TAB: FocusCell(GetKeyState(VK_SHIFT) < 0 ? Focused_ - 1 : Focused_ + 1); return true;
        default: break;
        }
        break;
    default:
        break;
    }
    return TCustomControl::Input(Value);
}

bool TEngineGraphs::NativeMessage(UINT Message, WPARAM WParam, LPARAM LParam, LRESULT& Result)
{
    switch (Message) {
    case WM_SETFOCUS:
        // Tab enters at the first selector and Shift+Tab at the last, as between the selector
        // buttons.
        if (GetKeyState(VK_TAB) < 0 && !Cells_.empty()) Focused_ = GetKeyState(VK_SHIFT) < 0 ? Cells_.size() - 1 : 0;
        [[fallthrough]];
    case WM_KILLFOCUS:
        if (Peer_) Peer_->Changed(Dcl::TAccessibleChangeKind::State);
        Invalidate();
        break;
    case WM_UPDATEUISTATE:
        Invalidate();
        break;
    }
    return TCustomControl::NativeMessage(Message, WParam, LParam, Result);
}

UINT TEngineGraphs::GetDialogCode() const
{
    const bool Backward = GetKeyState(VK_SHIFT) < 0;
    const bool TabStaysInside = Backward ? Focused_ > 0 : Focused_ + 1 < Cells_.size();
    return TCustomControl::GetDialogCode() | (TabStaysInside ? DLGC_WANTTAB : 0);
}

void TEngineGraphs::FocusCell(std::size_t Cell)
{
    Focused_ = Cell;
    Invalidate();
    if (Peer_) Peer_->Changed(Dcl::TAccessibleChangeKind::State);
}

void TEngineGraphs::OpenMenu(std::size_t Cell)
{
    const auto Dc = GetDC(GetHandle());
    const auto Selector = Layout(Cell, Dc, GetWindowDpi().value()).Selector;
    ReleaseDC(GetHandle(), Dc);
    const auto Menu = CreatePopupMenu();
    for (std::size_t Index = 0; Index < Engines_->size(); ++Index)
        AppendMenuW(Menu, MF_STRING, Index + 1, (*Engines_)[Index].Name.c_str());
    POINT Anchor{Selector.left, Selector.bottom};
    ClientToScreen(GetHandle(), &Anchor);
    const auto Command = TrackPopupMenuEx(Menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, Anchor.x, Anchor.y,
                                          GetHandle(), nullptr);
    DestroyMenu(Menu);
    if (Command != 0) OnEngineChosen_.Invoke(Cell, static_cast<std::size_t>(Command - 1));
}

void TEngineGraphs::PresentationChanged(const Dcl::TPresentationChange& Change)
{
    TCustomControl::PresentationChanged(Change);
    HeaderTheme_.Close();
    Renderer_.Reset();
    Invalidate();
}

std::unique_ptr<Dcl::TAccessiblePeer> TEngineGraphs::CreateAccessibilityPeer()
{
    return std::make_unique<TEngineGraphsPeer>(*this);
}

} // namespace TaskMambler
