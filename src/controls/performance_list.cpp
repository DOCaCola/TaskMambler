#include "controls/performance_list.hpp"
#include "controls/accessibility.hpp"
#include "controls/bitmap_surface.hpp"
#include "controls/palette.hpp"
#include <vssym32.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace TaskMambler {
namespace {

// The sidebar layout in logical units. The scroll viewer pads the entries 3 px on the left and 7
// px on top, and each entry ends 3 px before the viewer's right edge. An entry pads its content
// 10 px left, 5 px top, 9 px right and 10 px bottom, and the content is at least 45 px high. The
// 60 px chart is padded 5 px on top and reaches the content bottom. The texts start 10 px right
// of it.
constexpr int ListLeft = 3, ListTop = 7, ListRight = 3;
constexpr int PaddingLeft = 10, PaddingTop = 5, PaddingRight = 9, PaddingBottom = 10;
constexpr int ContentMinimum = 45, GraphTop = 5, GraphWidth = 60;
// With Hide graphs a 16 px dot, padded 5 px on top, takes the place of the chart, and the
// content is at least 21 px high.
constexpr int DotContentMinimum = 21, DotTop = 5, DotSize = 16;
constexpr int TextGap = 10;
// One scroll bar line and one wheel notch move by the height of an entry with one line.
constexpr int ScrollStep = PaddingTop + ContentMinimum + PaddingBottom;
// Task Mambler's dot: a circle of 14 px in the 16 px box, outlined in the line color and
// filled with the graph's area color.
constexpr double DotDiameter = 14, DotOutline = 1;
// The hot state of the CommandModule theme class's button part, a light fill in a blue frame,
// which the sidebar buttons take under the pointer (dtb(CommandModule, 3, 2)).
constexpr int CommandModuleButton = 3, CommandModuleButtonHot = 2;

RECT GraphBounds(const RECT& EntryBounds, Dcl::TDpi Dpi)
{
    const int Left = EntryBounds.left + ScaleLength(PaddingLeft, Dpi);
    return RECT{Left, EntryBounds.top + ScaleLength(PaddingTop + GraphTop, Dpi),
                Left + ScaleLength(GraphWidth, Dpi), EntryBounds.bottom - ScaleLength(PaddingBottom, Dpi)};
}

// Blends a coverage of one premultiplied color into a pixel.
void Accumulate(std::array<double, 4>& Pixel, COLORREF Color, double Alpha)
{
    Pixel[0] += GetBValue(Color) * Alpha;
    Pixel[1] += GetGValue(Color) * Alpha;
    Pixel[2] += GetRValue(Color) * Alpha;
    Pixel[3] += 255 * Alpha;
}

// Draws the antialiased dot of a graph style into a premultiplied 32-bit top-down bitmap of
// Size x Size pixels.
void DrawDot(std::uint32_t* Bits, int Size, const Dcl::TTrendSeriesStyle& Series, Dcl::TDpi Dpi)
{
    const double Scale = Dpi.Value / 96.0;
    const double Radius = DotDiameter * Scale / 2, Inner = Radius - std::max(1.0, DotOutline * Scale);
    const double Center = Size / 2.0;
    // The page gives the graphs the palette's RGB colors.
    const auto Line = ToColorRef(std::get<Dcl::TRgbColor>(Series.LineColor));
    const auto Fill = ToColorRef(std::get<Dcl::TRgbColor>(Series.FillColor));
    const double FillAlpha = Series.Filled ? Series.FillOpacity / 100.0 : 0;
    for (int Y = 0; Y < Size; ++Y)
        for (int X = 0; X < Size; ++X) {
            const double Distance = std::hypot(X + 0.5 - Center, Y + 0.5 - Center);
            const double Outer = std::clamp(Radius - Distance + 0.5, 0.0, 1.0);
            const double Area = std::clamp(Inner - Distance + 0.5, 0.0, 1.0);
            std::array<double, 4> Pixel{};
            Accumulate(Pixel, Line, Outer - Area);
            Accumulate(Pixel, Fill, Area * FillAlpha);
            Bits[Y * Size + X] = static_cast<std::uint32_t>(std::lround(Pixel[0])) |
                                 static_cast<std::uint32_t>(std::lround(Pixel[1])) << 8 |
                                 static_cast<std::uint32_t>(std::lround(Pixel[2])) << 16 |
                                 static_cast<std::uint32_t>(std::lround(Pixel[3])) << 24;
        }
}

} // namespace

// UI Automation exposes entries as buttons named with the resource and its readings, which select
// the resource when invoked. Task Mambler's names carry the current readings. A button contains
// its mini graph as a pane while the graphs are shown, the resource name as text and each element
// of its lines as an edit named with its text and an empty value. The dots of Hide graphs are not
// accessible, and an element without text, such as a missing GPU temperature, is hidden.
class TPerformanceListPeer final : public Dcl::TWinControlAccessiblePeer {
public:
    explicit TPerformanceListPeer(TPerformanceList& List)
        : TWinControlAccessiblePeer(List, Dcl::TAccessibleRole::Pane, true, false), List_(List)
    {
        EntriesChanged();
    }
    ~TPerformanceListPeer() override { List_.Peer_ = nullptr; }

    // Gives entries and line elements that were added elements of their own.
    void EntriesChanged()
    {
        Entries_.resize(List_.Entries_.size());
        for (std::size_t Index = 0; Index < Entries_.size(); ++Index) {
            auto& Parts = Entries_[Index];
            if (Parts.Entry == 0) Parts = {NewPartId(), NewPartId(), NewPartId(), {}};
            std::size_t Elements = 0;
            for (const auto& Line : List_.Entries_[Index].Lines) Elements += Line.size();
            while (Parts.Spans.size() < Elements) Parts.Spans.push_back(NewPartId());
            Parts.Spans.resize(Elements);
        }
    }

    void Changed(Dcl::TAccessibleChangeKind Kind)
    {
        const Dcl::TAccessibleChange Change{0, Kind};
        PublishChanges(std::span(&Change, 1));
    }

    Dcl::TAccessiblePatternSet GetPatterns(Dcl::TAccessiblePartId Part) const override
    {
        if (Part == 0) return TWinControlAccessiblePeer::GetPatterns(0);
        switch (Place(Part).Kind) {
        case TPartKind::Entry:
            return {Dcl::TAccessiblePattern::Invoke, Dcl::TAccessiblePattern::SelectionItem,
                    Dcl::TAccessiblePattern::ScrollItem};
        case TPartKind::Graph:
            return {};
        case TPartKind::Name:
        case TPartKind::Span:
            return {Dcl::TAccessiblePattern::Value};
        }
        return {};
    }

    Dcl::TAccessibleSnapshot ReadState(Dcl::TAccessiblePartId Part) const override
    {
        if (Part == 0) return TWinControlAccessiblePeer::ReadState(0);
        const auto Place = this->Place(Part);
        const auto& Entry = List_.Entries_[Place.Entry];
        RECT Client{};
        GetClientRect(List_.GetHandle(), &Client);
        const auto Bounds = List_.EntryBounds(Place.Entry, Client.right);
        Dcl::TAccessibleSnapshot Snapshot;
        switch (Place.Kind) {
        case TPartKind::Entry:
            Snapshot.Role = Dcl::TAccessibleRole::Button;
            Snapshot.Name = Entry.AccessibleName.View();
            Snapshot.Focusable = true;
            Snapshot.HelpText = Entry.Description;
            Snapshot.Selected = Place.Entry == List_.Selected_;
            Snapshot.Focused = Place.Entry == List_.Focused_ && GetFocus() == List_.GetHandle();
            SetClientBounds(Snapshot, List_.GetHandle(), Bounds, Client);
            break;
        case TPartKind::Graph:
            Snapshot.Name = Entry.GraphName;
            Snapshot.HelpText = Entry.GraphDescription;
            SetClientBounds(Snapshot, List_.GetHandle(), GraphBounds(Bounds, List_.GetWindowDpi().value()), Client);
            break;
        case TPartKind::Name:
        case TPartKind::Span: {
            const auto Texts = List_.TextBounds(Place.Entry, Client.right);
            Snapshot.Role = Place.Kind == TPartKind::Name ? Dcl::TAccessibleRole::Text : Dcl::TAccessibleRole::Edit;
            Snapshot.Name = Place.Kind == TPartKind::Name ? std::wstring_view(Entry.Name) : SpanText(Entry, Place.Span);
            Snapshot.ReadOnly = true;
            SetClientBounds(Snapshot, List_.GetHandle(), Texts[Place.Kind == TPartKind::Name ? 0 : Place.Span + 1],
                            Client);
            break;
        }
        }
        return Snapshot;
    }

    std::vector<Dcl::TAccessibleReference> Children(Dcl::TAccessiblePartId Part) const override
    {
        const Dcl::TComponentRef<Dcl::TComponent> Owner(List_);
        if (Part == 0) {
            auto Result = TWinControlAccessiblePeer::Children(0);
            for (const auto& Parts : Entries_) Result.push_back({Owner, Parts.Entry});
            return Result;
        }
        const auto Place = this->Place(Part);
        if (Place.Kind != TPartKind::Entry) return {};
        const auto& Parts = Entries_[Place.Entry];
        std::vector<Dcl::TAccessibleReference> Result;
        if (List_.ShowGraphs_) Result.push_back({Owner, Parts.Graph});
        Result.push_back({Owner, Parts.Name});
        for (std::size_t Span = 0; Span < Parts.Spans.size(); ++Span)
            if (!SpanText(List_.Entries_[Place.Entry], Span).empty()) Result.push_back({Owner, Parts.Spans[Span]});
        return Result;
    }

    std::optional<Dcl::TAccessibleReference> Parent(Dcl::TAccessiblePartId Part) const override
    {
        if (Part == 0) return TWinControlAccessiblePeer::Parent(0);
        const auto Place = this->Place(Part);
        return Dcl::TAccessibleReference{Dcl::TComponentRef<Dcl::TComponent>(List_),
                                         Place.Kind == TPartKind::Entry ? 0 : Entries_[Place.Entry].Entry};
    }

    std::vector<Dcl::TAccessibleReference> Selection(Dcl::TAccessiblePartId Part) const override
    {
        if (Part != 0 || Entries_.empty() || !List_.Selected_) return {};
        return {{Dcl::TComponentRef<Dcl::TComponent>(List_), Entries_[*List_.Selected_].Entry}};
    }

    void Execute(const Dcl::TAccessibleRequest& Request) override
    {
        if (Request.Part == 0) {
            TWinControlAccessiblePeer::Execute(Request);
            return;
        }
        const auto Place = this->Place(Request.Part);
        if (Place.Kind != TPartKind::Entry) return;
        switch (Request.Operation) {
        case Dcl::TAccessibleOperation::Invoke:
        case Dcl::TAccessibleOperation::Select:
        case Dcl::TAccessibleOperation::AddToSelection:
            List_.SelectByUser(Place.Entry);
            break;
        case Dcl::TAccessibleOperation::ScrollIntoView:
            List_.EnsureVisible(Place.Entry);
            break;
        default:
            break;
        }
    }

private:
    // The elements of an entry. The line elements are numbered line by line.
    struct TEntryParts {
        Dcl::TAccessiblePartId Entry = 0, Graph = 0, Name = 0;
        std::vector<Dcl::TAccessiblePartId> Spans;
    };
    enum class TPartKind { Entry, Graph, Name, Span };
    struct TPlace {
        std::size_t Entry;
        TPartKind Kind;
        std::size_t Span = 0;
    };

    TPlace Place(Dcl::TAccessiblePartId Part) const
    {
        for (std::size_t Index = 0; Index < Entries_.size(); ++Index) {
            const auto& Parts = Entries_[Index];
            if (Part == Parts.Entry) return {Index, TPartKind::Entry};
            if (Part == Parts.Graph) return {Index, TPartKind::Graph};
            if (Part == Parts.Name) return {Index, TPartKind::Name};
            const auto Span = std::ranges::find(Parts.Spans, Part);
            if (Span != Parts.Spans.end())
                return {Index, TPartKind::Span, static_cast<std::size_t>(Span - Parts.Spans.begin())};
        }
        throw std::out_of_range("The part of the resource list no longer exists.");
    }

    static std::wstring_view SpanText(const TPerformanceEntry& Entry, std::size_t Span)
    {
        for (const auto& Line : Entry.Lines) {
            if (Span < Line.size()) return Line[Span].Text.View();
            Span -= Line.size();
        }
        throw std::out_of_range("The line element of the resource list entry no longer exists.");
    }

    TPerformanceList& List_;
    // By entry index.
    std::vector<TEntryParts> Entries_;
};

TPerformanceList::TPerformanceList(Dcl::TConstructionKey Key, TPaintStyle& Style)
    : TCustomControl(Key, Dcl::TCustomPaintStyle::Opaque), Paint_(Style), OnSelect_(*this), OnOpen_(*this)
{
    SetTabStop(true);
    SetShowHint(true);
}

std::unique_ptr<Dcl::TAccessiblePeer> TPerformanceList::CreateAccessibilityPeer()
{
    auto Peer = std::make_unique<TPerformanceListPeer>(*this);
    Peer_ = Peer.get();
    return Peer;
}

void TPerformanceList::SetEntries(std::vector<TPerformanceEntry> Entries)
{
    Entries_ = std::move(Entries);
    if (Selected_) Selected_ = std::min(*Selected_, Entries_.empty() ? 0 : Entries_.size() - 1);
    Focused_ = std::min(Focused_, Entries_.empty() ? 0 : Entries_.size() - 1);
    Hot_.reset();
    LayoutDpi_ = 0;
    if (HandleAllocated()) UpdateScrollBar();
    Invalidate();
    RefreshHint();
    if (Peer_) {
        Peer_->EntriesChanged();
        Peer_->Changed(Dcl::TAccessibleChangeKind::Structure);
    }
}

void TPerformanceList::EntriesChanged()
{
    Invalidate();
    if (Peer_) Peer_->Changed(Dcl::TAccessibleChangeKind::Properties);
}

void TPerformanceList::SetShowGraphs(bool Show)
{
    if (Show == ShowGraphs_) return;
    ShowGraphs_ = Show;
    LayoutDpi_ = 0;
    if (HandleAllocated()) UpdateScrollBar();
    Invalidate();
    if (Peer_) Peer_->Changed(Dcl::TAccessibleChangeKind::Structure);
}

void TPerformanceList::SetSelected(std::optional<std::size_t> Index)
{
    Selected_ = Index;
    if (Index) {
        Focused_ = *Index;
        EnsureVisible(*Index);
    }
    Invalidate();
    if (Peer_) Peer_->Changed(Dcl::TAccessibleChangeKind::Selection);
}

int TPerformanceList::EntriesHeight() const
{
    const auto& Tops = this->Tops();
    return Tops.back() - Tops.front();
}

int TPerformanceList::FittingWidth() const
{
    const auto Dpi = GetWindowDpi().value();
    const auto Scale = [Dpi](int Logical) { return ScaleLength(Logical, Dpi); };
    const auto Dc = GetDC(GetHandle());
    int Column = 0;
    for (const auto& Entry : Entries_) Column = std::max(Column, MeasureTexts(Dc, Entry, Dpi).Column);
    ReleaseDC(GetHandle(), Dc);
    RECT Window{}, Client{};
    GetWindowRect(GetHandle(), &Window);
    GetClientRect(GetHandle(), &Client);
    const int Frame = Window.right - Window.left - Client.right;
    return Scale(ListLeft + PaddingLeft + (ShowGraphs_ ? GraphWidth : DotSize) + TextGap) + Column +
           Scale(PaddingRight + ListRight) + Frame;
}

void TPerformanceList::Layout(Dcl::TDpi Dpi) const
{
    const auto Scale = [Dpi](int Logical) { return ScaleLength(Logical, Dpi); };
    EntryLeft_ = Scale(ListLeft);
    EntryRightGap_ = Scale(ListRight);
    NameHeight_ = FontHeight(Paint_.Font(TFontRole::Heading, Dpi));
    LineHeight_ = FontHeight(Paint_.Font(TFontRole::StatLabel, Dpi));
    const int Minimum = Scale(ShowGraphs_ ? ContentMinimum : DotContentMinimum);
    Tops_.assign(1, Scale(ListTop));
    for (const auto& Entry : Entries_) {
        const int Text = NameHeight_ + static_cast<int>(Entry.Lines.size()) * LineHeight_;
        Tops_.push_back(Tops_.back() + Scale(PaddingTop) + std::max(Minimum, Text) + Scale(PaddingBottom));
    }
    LayoutDpi_ = Dpi.Value;
}

const std::vector<int>& TPerformanceList::Tops() const
{
    const auto Dpi = GetWindowDpi().value();
    if (Dpi.Value != LayoutDpi_) Layout(Dpi);
    return Tops_;
}

int TPerformanceList::ScrollPixelStep() const
{
    return ScaleLength(ScrollStep, GetWindowDpi().value());
}

int TPerformanceList::ClientHeight() const
{
    RECT Client{};
    GetClientRect(GetHandle(), &Client);
    return Client.bottom;
}

std::optional<std::size_t> TPerformanceList::EntryAt(int ClientY) const
{
    const auto& Tops = this->Tops();
    const auto Next = std::ranges::upper_bound(Tops, ClientY + ScrollOffset_);
    if (Next == Tops.begin() || Next == Tops.end()) return std::nullopt;
    return static_cast<std::size_t>(Next - Tops.begin() - 1);
}

std::optional<Dcl::TControlHint> TPerformanceList::GetHintAt(Dcl::TPixelPoint ClientPoint) const
{
    const auto Index = EntryAt(ClientPoint.Y);
    if (!Index || Entries_[*Index].Description.empty()) return std::nullopt;
    RECT Client{};
    GetClientRect(GetHandle(), &Client);
    return Dcl::TControlHint{std::wstring(Entries_[*Index].Description), PixelBounds(EntryBounds(*Index, Client.right)),
                             std::nullopt, static_cast<std::int64_t>(*Index)};
}

HCURSOR TPerformanceList::GetClientCursor() const
{
    POINT Pointer{};
    GetCursorPos(&Pointer);
    ScreenToClient(GetHandle(), &Pointer);
    return EntryAt(Pointer.y) ? LoadCursorW(nullptr, IDC_HAND) : nullptr;
}

void TPerformanceList::SelectByUser(std::size_t Index)
{
    const bool Changed = Index != Selected_;
    Selected_ = Index;
    Focused_ = Index;
    Invalidate();
    if (Peer_) Peer_->Changed(Dcl::TAccessibleChangeKind::Selection);
    if (Changed) OnSelect_.Invoke();
}

void TPerformanceList::FocusEntry(std::size_t Index)
{
    Focused_ = Index;
    EnsureVisible(Index);
    Invalidate();
    if (Peer_) Peer_->Changed(Dcl::TAccessibleChangeKind::Selection);
}

void TPerformanceList::EnsureVisible(std::size_t Index)
{
    if (!HandleAllocated()) return;
    const auto& Tops = this->Tops();
    if (Tops[Index] < ScrollOffset_)
        ScrollTo(Tops[Index]);
    else if (Tops[Index + 1] > ScrollOffset_ + ClientHeight())
        ScrollTo(Tops[Index + 1] - ClientHeight());
}

void TPerformanceList::ScrollTo(int Offset)
{
    Offset = std::clamp(Offset, 0, std::max(0, Tops().back() - ClientHeight()));
    if (Offset == ScrollOffset_) return;
    ScrollOffset_ = Offset;
    SetScrollPos(GetHandle(), SB_VERT, ScrollOffset_, TRUE);
    Invalidate();
    RefreshHint();
}

// The standard vertical scroll bar appears only while the entries exceed the height.
void TPerformanceList::UpdateScrollBar()
{
    const int Content = Tops().back();
    const int Page = ClientHeight();
    ScrollOffset_ = std::clamp(ScrollOffset_, 0, std::max(0, Content - Page));
    SCROLLINFO Info{};
    Info.cbSize = sizeof(Info);
    Info.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    Info.nMax = std::max(0, Content - 1);
    Info.nPage = static_cast<UINT>(Page);
    Info.nPos = ScrollOffset_;
    SetScrollInfo(GetHandle(), SB_VERT, &Info, TRUE);
}

void TPerformanceList::Scrolled(WORD Request)
{
    switch (Request) {
    case SB_LINEUP: ScrollTo(ScrollOffset_ - ScrollPixelStep()); break;
    case SB_LINEDOWN: ScrollTo(ScrollOffset_ + ScrollPixelStep()); break;
    case SB_PAGEUP: ScrollTo(ScrollOffset_ - ClientHeight()); break;
    case SB_PAGEDOWN: ScrollTo(ScrollOffset_ + ClientHeight()); break;
    case SB_TOP: ScrollTo(0); break;
    case SB_BOTTOM: ScrollTo(Tops().back()); break;
    case SB_THUMBTRACK:
    case SB_THUMBPOSITION: {
        SCROLLINFO Info{};
        Info.cbSize = sizeof(Info);
        Info.fMask = SIF_TRACKPOS;
        GetScrollInfo(GetHandle(), SB_VERT, &Info);
        ScrollTo(Info.nTrackPos);
        break;
    }
    }
}

bool TPerformanceList::Input(const Dcl::TCustomInput& Value)
{
    using Kind = Dcl::TCustomInputKind;
    switch (Value.Kind) {
    case Kind::PointerDown: {
        if (Value.Button != Dcl::TPointerButton::Left) break;
        SetFocus(GetHandle());
        const auto Index = EntryAt(Value.ClientPosition.Y);
        if (!Index) return true;
        SelectByUser(*Index);
        if (Value.DoubleClick) OnOpen_.Invoke();
        return true;
    }
    case Kind::PointerMove: {
        const auto Hot = EntryAt(Value.ClientPosition.Y);
        if (Hot != Hot_) {
            Hot_ = Hot;
            Invalidate();
        }
        if (!TrackingLeave_) {
            TRACKMOUSEEVENT Track{sizeof(Track), TME_LEAVE, GetHandle(), 0};
            TrackingLeave_ = TrackMouseEvent(&Track) != FALSE;
        }
        break;
    }
    case Kind::Wheel:
        ScrollTo(ScrollOffset_ - Value.WheelDelta * ScrollPixelStep() / WHEEL_DELTA);
        return true;
    case Kind::KeyDown: {
        if (Entries_.empty()) break;
        const auto Last = Entries_.size() - 1;
        const auto PageEntries = static_cast<std::size_t>(std::max(1, ClientHeight() / ScrollPixelStep()));
        const auto Previous = Focused_ == 0 ? 0 : Focused_ - 1, Next = std::min(Focused_ + 1, Last);
        std::size_t Target = Focused_;
        switch (Value.Key) {
        case VK_SPACE:
        case VK_RETURN:
            SelectByUser(Focused_);
            return true;
        // Tab reaches the list only while the next entry in its direction exists (WM_GETDLGCODE).
        case VK_TAB: Target = GetKeyState(VK_SHIFT) < 0 ? Previous : Next; break;
        case VK_UP: Target = Previous; break;
        case VK_DOWN: Target = Next; break;
        case VK_HOME: Target = 0; break;
        case VK_END: Target = Last; break;
        case VK_PRIOR: Target = Focused_ > PageEntries ? Focused_ - PageEntries : 0; break;
        case VK_NEXT: Target = std::min(Focused_ + PageEntries, Last); break;
        default: return TCustomControl::Input(Value);
        }
        // The keyboard moves the focus without selecting and scrolls the focused entry into view,
        // and a click selects a partly visible entry where it is.
        FocusEntry(Target);
        return true;
    }
    default:
        break;
    }
    return TCustomControl::Input(Value);
}

bool TPerformanceList::NativeMessage(UINT Message, WPARAM WParam, LPARAM LParam, LRESULT& Result)
{
    switch (Message) {
    case WM_GETDLGCODE: {
        // The list takes the arrow keys. Like the entries, which are focus stops of their own, it
        // also keeps Tab and Shift+Tab while they move to another entry. At the ends they leave
        // the list.
        Result = DLGC_WANTARROWS;
        const auto* Key = reinterpret_cast<const MSG*>(LParam);
        if (Key && Key->message == WM_KEYDOWN && Key->wParam == VK_TAB && GetKeyState(VK_CONTROL) >= 0) {
            const bool Backward = GetKeyState(VK_SHIFT) < 0;
            if (Backward ? Focused_ > 0 : Focused_ + 1 < Entries_.size()) Result |= DLGC_WANTTAB;
        }
        return true;
    }
    case WM_VSCROLL:
        Scrolled(LOWORD(WParam));
        Result = 0;
        return true;
    case WM_MOUSELEAVE:
        TrackingLeave_ = false;
        if (Hot_) {
            Hot_.reset();
            Invalidate();
        }
        break;
    case WM_SETFOCUS:
        // Tab enters the list at its first entry and Shift+Tab at its last.
        if (GetKeyState(VK_TAB) < 0) {
            Focused_ = GetKeyState(VK_SHIFT) < 0 ? Entries_.size() - 1 : 0;
            EnsureVisible(Focused_);
        }
        if (Peer_) Peer_->Changed(Dcl::TAccessibleChangeKind::Selection);
        Invalidate();
        break;
    case WM_KILLFOCUS:
        if (Peer_) Peer_->Changed(Dcl::TAccessibleChangeKind::Selection);
        Invalidate();
        break;
    }
    return TCustomControl::NativeMessage(Message, WParam, LParam, Result);
}

void TPerformanceList::Resize(Dcl::TPixelSize ClientSize)
{
    TCustomControl::Resize(ClientSize);
    UpdateScrollBar();
}

void TPerformanceList::PresentationChanged(const Dcl::TPresentationChange& Change)
{
    TCustomControl::PresentationChanged(Change);
    Renderer_.Reset();
    ListTheme_.Close();
    CommandTheme_.Close();
    LayoutDpi_ = 0;
    UpdateScrollBar();
    Invalidate();
}

void TPerformanceList::Paint(HDC Dc, const RECT&)
{
    RECT Client{};
    GetClientRect(GetHandle(), &Client);
    FillSolid(Dc, Client, ToColorRef(ActivePalette().Background));
    // The entries from the one at the top edge to the last one starting above the bottom edge.
    const auto& Tops = this->Tops();
    const auto Below = std::ranges::upper_bound(Tops, ScrollOffset_) - Tops.begin();
    const auto First = static_cast<std::size_t>(std::max<std::ptrdiff_t>(Below, 1) - 1);
    const auto End = std::min(Entries_.size(), static_cast<std::size_t>(
        std::ranges::lower_bound(Tops, ScrollOffset_ + Client.bottom) - Tops.begin()));
    if (First >= End) return;
    const auto Dpi = GetWindowDpi().value();
    const bool Focused = GetFocus() == GetHandle();
    for (auto Index = First; Index < End; ++Index)
        PaintEntry(Dc, EntryBounds(Index, Client.right), Index, Dpi, Focused);

    if (!ShowGraphs_) {
        PaintDots(Dc, First, End, Client.right, Dpi);
        return;
    }
    // The GDI drawing of the entries is complete, so one renderer batch paints all mini graphs.
    // The page gives every entry the same rendering.
    auto GraphArea = GraphBounds(EntryBounds(First, Client.right), Dpi);
    GraphArea.bottom = GraphBounds(EntryBounds(End - 1, Client.right), Dpi).bottom;
    auto Batch = Renderer_.Begin(Dc, GraphArea, Entries_[First].GraphStyle.Rendering, Dpi);
    for (auto Index = First; Index < End; ++Index)
        Batch.Paint(GraphBounds(EntryBounds(Index, Client.right), Dpi), *Entries_[Index].History,
                    Entries_[Index].GraphStyle);
    Batch.End();
}

void TPerformanceList::PaintDots(HDC Dc, std::size_t First, std::size_t End, int Width, Dcl::TDpi Dpi)
{
    const int Size = ScaleLength(DotSize, Dpi);
    TBitmapSurface Surface(Dc, Size);
    const BLENDFUNCTION Blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    for (auto Index = First; Index < End; ++Index) {
        GdiFlush();
        DrawDot(Surface.Pixels(), Size, Entries_[Index].GraphStyle.Series.front(), Dpi);
        const auto Bounds = EntryBounds(Index, Width);
        GdiAlphaBlend(Dc, Bounds.left + ScaleLength(PaddingLeft, Dpi),
                      Bounds.top + ScaleLength(PaddingTop + DotTop, Dpi), Size, Size, Surface.Dc(), 0, 0,
                      Size, Size, Blend);
    }
}

RECT TPerformanceList::EntryBounds(std::size_t Index, int Width) const
{
    const auto& Tops = this->Tops();
    return RECT{EntryLeft_, Tops[Index] - ScrollOffset_, Width - EntryRightGap_, Tops[Index + 1] - ScrollOffset_};
}

TPerformanceList::TTextWidths TPerformanceList::MeasureTexts(HDC Dc, const TPerformanceEntry& Entry,
                                                             Dcl::TDpi Dpi) const
{
    const auto ValueFont = Paint_.Font(TFontRole::StatLabel, Dpi);
    TTextWidths Result;
    Result.Elements.push_back(MeasureLine(Dc, Entry.Name, Paint_.Font(TFontRole::Heading, Dpi)));
    Result.Column = Result.Elements.front();
    for (const auto& Line : Entry.Lines) {
        int LineWidth = 0;
        for (const auto& Span : Line) {
            Result.Elements.push_back(ScaleLength(Span.Padding, Dpi) + MeasureLine(Dc, Span.Text.View(), ValueFont));
            LineWidth += Result.Elements.back();
        }
        Result.Column = std::max(Result.Column, LineWidth);
    }
    return Result;
}

std::vector<RECT> TPerformanceList::TextBounds(std::size_t Index, int Width) const
{
    const auto Dpi = GetWindowDpi().value();
    const auto Scale = [Dpi](int Logical) { return ScaleLength(Logical, Dpi); };
    const auto Bounds = EntryBounds(Index, Width);
    const int Left = Bounds.left + Scale(PaddingLeft + (ShowGraphs_ ? GraphWidth : DotSize) + TextGap);
    const int Right = Bounds.right - Scale(PaddingRight);
    const auto& Entry = Entries_[Index];
    // As in the sidebar, the name and the lines of one element stretch to the widest name or
    // line, and the elements of a longer line keep their widths.
    const auto Dc = GetDC(GetHandle());
    const auto Widths = MeasureTexts(Dc, Entry, Dpi);
    ReleaseDC(GetHandle(), Dc);

    const int ColumnRight = std::min(Left + Widths.Column, Right);
    int Top = Bounds.top + Scale(PaddingTop);
    std::vector<RECT> Result{RECT{Left, Top, ColumnRight, Top + NameHeight_}};
    Top += NameHeight_;
    auto Element = Widths.Elements.begin() + 1;
    for (const auto& Line : Entry.Lines) {
        int SpanLeft = Left;
        for (std::size_t Span = 0; Span < Line.size(); ++Span, ++Element) {
            const int SpanRight = Line.size() == 1 ? ColumnRight : std::min(SpanLeft + *Element, Right);
            Result.push_back(RECT{SpanLeft, Top, SpanRight, Top + LineHeight_});
            SpanLeft += *Element;
        }
        Top += LineHeight_;
    }
    return Result;
}

// Paints the background and the texts of one entry. Paint adds the mini graph. The background
// follows the sidebar button states, where a later rule wins over an earlier one. The selected
// entry has the Explorer list view item's selected state while it has the keyboard focus and its
// unfocused state otherwise. The entry under the pointer (mousefocused) has the CommandModule
// button's hot state, and the entry with the keyboard focus (keywithin) the list view item's hot
// state. The application draws no focus rectangle on them. The dark mode washes the selected and
// hot entries alike and outlines the keyboard focus.
void TPerformanceList::PaintEntry(HDC Dc, const RECT& Bounds, std::size_t Index, Dcl::TDpi Dpi, bool Focused)
{
    const auto& Entry = Entries_[Index];
    const bool Selected = Index == Selected_;
    const bool HasFocus = Focused && Index == Focused_;
    const bool Dark = Dcl::IsDarkModeEnabled();
    if (Dark) {
        const bool Washed = Selected || Hot_ == Index;
        if (Washed) FillSolid(Dc, Bounds, DarkWash);
        if (HasFocus) {
            const int Line = ScaleLength(1, Dpi);
            const auto Outline = ComposeColor(DarkDivider, Washed ? DarkWash : PageColor(), DarkDividerAlpha);
            for (const RECT& Edge : {RECT{Bounds.left, Bounds.top, Bounds.right, Bounds.top + Line},
                                     RECT{Bounds.left, Bounds.bottom - Line, Bounds.right, Bounds.bottom},
                                     RECT{Bounds.left, Bounds.top + Line, Bounds.left + Line, Bounds.bottom - Line},
                                     RECT{Bounds.right - Line, Bounds.top + Line, Bounds.right, Bounds.bottom - Line}})
                FillSolid(Dc, Edge, Outline);
        }
    } else if (Selected)
        DrawThemeBackground(ListTheme_.Get(Dpi), Dc, LVP_LISTITEM,
                            HasFocus ? LISS_SELECTED : LISS_SELECTEDNOTFOCUS, &Bounds, nullptr);
    else if (Hot_ == Index)
        DrawThemeBackground(CommandTheme_.Get(Dpi), Dc, CommandModuleButton, CommandModuleButtonHot,
                            &Bounds, nullptr);
    else if (HasFocus)
        DrawThemeBackground(ListTheme_.Get(Dpi), Dc, LVP_LISTITEM, LISS_HOT, &Bounds, nullptr);

    const auto Scale = [Dpi](int Logical) { return ScaleLength(Logical, Dpi); };
    const int Left = Bounds.left + Scale(PaddingLeft + (ShowGraphs_ ? GraphWidth : DotSize) + TextGap);
    const int Right = Bounds.right - Scale(PaddingRight);
    // The name and the values use the window text color and prefixes the statistic label color.
    // In high contrast a selected entry has the highlight text color. In dark mode the name is
    // white and the values are #CDCDCD like the prefixes. A line of one element ends in an
    // ellipsis when it does not fit, and the last of several elements is clipped.
    const bool SelectedContrast = Selected && HighContrast();
    const auto NameColor = SelectedContrast ? Dcl::SystemColor(COLOR_HIGHLIGHTTEXT) : PageTextColor();
    const auto LabelColor = SelectedContrast ? NameColor : Paint_.Color(TColorRole::StatLabel, Dpi);
    const auto Reading = Dark ? LabelColor : NameColor;
    int Top = Bounds.top + Scale(PaddingTop);
    DrawLine(Dc, RECT{Left, Top, Right, Top + NameHeight_}, Entry.Name, Paint_.Font(TFontRole::Heading, Dpi),
             NameColor, DT_LEFT | DT_TOP | DT_END_ELLIPSIS);
    Top += NameHeight_;
    const auto ValueFont = Paint_.Font(TFontRole::StatLabel, Dpi);
    for (const auto& Line : Entry.Lines) {
        const UINT Overflow = Line.size() == 1 ? DT_END_ELLIPSIS : 0;
        int SpanLeft = Left;
        for (const auto& Span : Line) {
            SpanLeft += Scale(Span.Padding);
            DrawLine(Dc, RECT{SpanLeft, Top, Right, Top + LineHeight_}, Span.Text.View(), ValueFont,
                     Span.Label ? LabelColor : Reading, DT_LEFT | DT_TOP | Overflow);
            SpanLeft += MeasureLine(Dc, Span.Text.View(), ValueFont);
        }
        Top += LineHeight_;
    }
}

} // namespace TaskMambler
