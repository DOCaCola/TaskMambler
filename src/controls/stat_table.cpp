#include "controls/stat_table.hpp"
#include "controls/accessibility.hpp"
#include "controls/palette.hpp"
#include <algorithm>
#include <array>
#include <unordered_map>

namespace TaskMambler {
namespace {

// Metrics in logical units from the statistic templates: the gap between dynamic statistics in a
// row or column, the gap between rows or between the items of a column, the gap before the static
// block, the gap after the static labels and the bottom padding of a static row.
constexpr int ItemGap = 20, RowGap = 8, BlockGap = 10, LabelGap = 10, StaticBottom = 3;
// The legend mark is two device pixels wide, 6 logical pixels before the label. It starts 3
// device pixels below the statistic's top and ends 1 above its bottom. A dotted mark repeats 3
// pixels drawn and 3 left out.
constexpr int LegendWidth = 2, LegendGap = 6, LegendTop = 3, LegendBottom = 1, LegendDot = 3;

// Draws one line of text at a point, clipped to Clip, without an ellipsis.
void DrawClipped(HDC Dc, int X, int Y, const RECT& Clip, std::wstring_view Text)
{
    ExtTextOutW(Dc, X, Y, ETO_CLIPPED, &Clip, Text.data(), static_cast<UINT>(Text.size()), nullptr);
}

// The distance from a dynamic statistic's left edge to its text.
int TextInset(TStatLegend Legend, Dcl::TDpi Dpi)
{
    return Legend == TStatLegend::None ? 0 : LegendWidth + ScaleLength(LegendGap, Dpi);
}

void DrawLegend(HDC Dc, const RECT& Bounds, TStatLegend Legend, COLORREF Color)
{
    const int Top = Bounds.top + LegendTop, Bottom = Bounds.bottom - LegendBottom;
    const int Step = Legend == TStatLegend::Dotted ? 2 * LegendDot : Bottom - Top;
    const int Length = Legend == TStatLegend::Dotted ? LegendDot : Bottom - Top;
    for (int Y = Top; Y < Bottom; Y += Step)
        FillSolid(Dc, RECT{Bounds.left, Y, Bounds.left + LegendWidth, std::min(Y + Length, Bottom)}, Color);
}

} // namespace

// The statistics exposed through UI Automation: a text element for each label, followed by a
// read-only edit named with the value.
class TStatTablePeer final : public Dcl::TWinControlAccessiblePeer {
public:
    explicit TStatTablePeer(TStatTable& Table) : TWinControlAccessiblePeer(Table, Dcl::TAccessibleRole::Pane, false, false), Table_(Table)
    {
        LayoutChanged();
    }
    ~TStatTablePeer() override { Table_.Peer_ = nullptr; }

    // Gives the statistics of a new layout new elements.
    void LayoutChanged()
    {
        Parts_.clear();
        Entries_.resize(Table_.Dynamic_.size() + Table_.Static_.size());
        for (std::size_t Index = 0; Index < Entries_.size(); ++Index)
            for (std::size_t Value = 0; Value < 2; ++Value) {
                Entries_[Index][Value] = NewPartId();
                Parts_.emplace(Entries_[Index][Value], TPart{Index, Value == 1});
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
        return Parts_.at(Part).Value ? Dcl::TAccessiblePatternSet{Dcl::TAccessiblePattern::Value}
                                     : Dcl::TAccessiblePatternSet{};
    }

    Dcl::TAccessibleSnapshot ReadState(Dcl::TAccessiblePartId Part) const override
    {
        if (Part == 0) return TWinControlAccessiblePeer::ReadState(0);
        const auto [Index, IsValue] = Parts_.at(Part);
        const auto& Entry = this->Entry(Index);
        Dcl::TAccessibleSnapshot Snapshot;
        if (IsValue) {
            Snapshot.Role = Dcl::TAccessibleRole::Edit;
            Snapshot.Name = Entry.Shown.View();
            Snapshot.Value = Entry.Shown.View();
            Snapshot.HelpText = Entry.Hint;
            Snapshot.ReadOnly = true;
        } else {
            Snapshot.Role = Dcl::TAccessibleRole::Text;
            Snapshot.Name = Entry.Label;
        }
        RECT Client{};
        GetClientRect(Table_.GetHandle(), &Client);
        SetClientBounds(Snapshot, Table_.GetHandle(), Bounds(Index, IsValue, Client), Client);
        return Snapshot;
    }

    std::vector<Dcl::TAccessibleReference> Children(Dcl::TAccessiblePartId Part) const override
    {
        if (Part != 0) return {};
        auto Result = TWinControlAccessiblePeer::Children(0);
        for (std::size_t Index = 0; Index < Entries_.size(); ++Index)
            if (Entry(Index).Visible)
                for (const auto Child : Entries_[Index])
                    Result.push_back({Dcl::TComponentRef<Dcl::TComponent>(Table_), Child});
        return Result;
    }

    std::optional<Dcl::TAccessibleReference> Parent(Dcl::TAccessiblePartId Part) const override
    {
        if (Part == 0) return TWinControlAccessiblePeer::Parent(0);
        return Dcl::TAccessibleReference{Dcl::TComponentRef<Dcl::TComponent>(Table_), 0};
    }

private:
    struct TPart {
        std::size_t Entry; // dynamic statistics first, then static rows
        bool Value;
    };

    const TStatTable::TEntry& Entry(std::size_t Index) const
    {
        const auto Dynamic = Table_.Dynamic_.size();
        return Index < Dynamic ? Table_.Dynamic_[Index] : Table_.Static_[Index - Dynamic];
    }

    // Where the statistic's label or value lies, as Paint places them.
    RECT Bounds(std::size_t Index, bool IsValue, const RECT& Client) const
    {
        const auto Dynamic = Table_.Dynamic_.size();
        if (Index >= Dynamic) return Table_.StaticBounds(Index - Dynamic, IsValue, Client);
        auto Bounds = Table_.Dynamic_[Index].Bounds;
        (IsValue ? Bounds.top : Bounds.bottom) = Bounds.top + Table_.Metrics_.LabelHeight;
        return Bounds;
    }

    TStatTable& Table_;
    std::vector<std::array<Dcl::TAccessiblePartId, 2>> Entries_;
    std::unordered_map<Dcl::TAccessiblePartId, TPart> Parts_;
};

TStatTable::TStatTable(Dcl::TConstructionKey Key, TPaintStyle& Style) : TCustomControl(Key, Dcl::TCustomPaintStyle::Opaque), Paint_(Style)
{
    SetShowHint(true);
}

RECT TStatTable::StaticBounds(std::size_t Row, bool IsValue, const RECT& Client) const
{
    int Top = 0;
    for (std::size_t Above = 0; Above < Row; ++Above)
        if (Static_[Above].Visible) Top += Metrics_.StaticRowHeight;
    return RECT{IsValue ? StaticValueLeft_ : StaticLeft_, Top, IsValue ? Client.right : StaticValueLeft_,
                Top + Metrics_.StaticRowHeight};
}

void TStatTable::SetStaticHint(std::size_t Index, std::wstring_view Hint)
{
    auto& Row = Static_.at(Index);
    if (Row.Hint == Hint) return;
    Row.Hint = Hint;
    RefreshHint();
    if (Peer_) Peer_->Changed(Dcl::TAccessibleChangeKind::Properties);
}

std::optional<Dcl::TControlHint> TStatTable::GetHintAt(Dcl::TPixelPoint ClientPoint) const
{
    RECT Client{};
    GetClientRect(GetHandle(), &Client);
    for (std::size_t Row = 0; Row < Static_.size(); ++Row) {
        if (!Static_[Row].Visible || Static_[Row].Hint.empty()) continue;
        const auto Bounds = StaticBounds(Row, true, Client);
        if (ClientPoint.X >= Bounds.left && ClientPoint.X < Bounds.right && ClientPoint.Y >= Bounds.top &&
            ClientPoint.Y < Bounds.bottom)
            return Dcl::TControlHint{Static_[Row].Hint, PixelBounds(Bounds), std::nullopt,
                                     static_cast<std::int64_t>(Row)};
    }
    return std::nullopt;
}

std::unique_ptr<Dcl::TAccessiblePeer> TStatTable::CreateAccessibilityPeer()
{
    auto Peer = std::make_unique<TStatTablePeer>(*this);
    Peer_ = Peer.get();
    return Peer;
}

void TStatTable::SetLayout(TStatArrangement Arrangement,
                           std::initializer_list<std::initializer_list<std::wstring_view>> Dynamic,
                           std::initializer_list<std::wstring_view> Static)
{
    Arrangement_ = Arrangement;
    Dynamic_.clear();
    Static_.clear();
    Lines_ = Dynamic.size();
    std::size_t Line = 0;
    for (const auto& Labels : Dynamic) {
        for (const auto Label : Labels) Dynamic_.push_back({Label, Line});
        ++Line;
    }
    for (const auto Label : Static) Static_.push_back({Label});
    ArrangedDpi_ = 0;
    DynamicWidth_ = 0;
    FitHeight();
    Invalidate();
    if (Peer_) {
        Peer_->LayoutChanged();
        Peer_->Changed(Dcl::TAccessibleChangeKind::Structure);
    }
}

void TStatTable::SetStaticVisible(std::size_t Index, bool Visible)
{
    auto& Row = Static_.at(Index);
    if (Row.Visible == Visible) return;
    Row.Visible = Visible;
    // The rows below move and the widest label can change, which moves the values.
    FitHeight();
    Invalidate();
    if (Peer_) Peer_->Changed(Dcl::TAccessibleChangeKind::Structure);
}

void TStatTable::SetLegend(std::size_t Index, TStatLegend Legend, Dcl::TRgbColor Color)
{
    auto& Entry = Dynamic_.at(Index);
    Entry.Legend = Legend;
    Entry.LegendColor = Color;
    ArrangedDpi_ = 0;
    Invalidate();
}

void TStatTable::SetDynamicVisible(std::size_t Index, bool Visible)
{
    auto& Entry = Dynamic_.at(Index);
    if (Entry.Visible == Visible) return;
    Entry.Visible = Visible;
    if (HandleAllocated()) InvalidateRect(GetHandle(), &Entry.Bounds, FALSE);
    if (Peer_) Peer_->Changed(Dcl::TAccessibleChangeKind::Structure);
}

void TStatTable::ValuesChanged()
{
    for (auto* Entries : {&Dynamic_, &Static_})
        for (auto& Entry : *Entries) {
            Entry.Changed = Entry.Value != Entry.Shown;
            Entry.Shown = Entry.Value;
        }
    if (Peer_) Peer_->Changed(Dcl::TAccessibleChangeKind::Properties);
    // Without a window there is nothing to repaint yet. Its first paint arranges and shows all,
    // with the values measured again.
    if (!HandleAllocated()) {
        ArrangedDpi_ = 0;
        return;
    }
    const auto Dpi = GetWindowDpi().value();
    const auto Window = GetHandle();
    const auto Dc = GetDC(Window);
    for (auto& Entry : Dynamic_) Entry.Previous = Entry.Bounds;
    const int StaticLeft = StaticLeft_, StaticValueLeft = StaticValueLeft_;
    const bool Arranged = ArrangedDpi_ == Dpi.Value;
    Arrange(Dc, Dpi);
    ReleaseDC(Window, Dc);
    if (!Arranged) {
        Invalidate();
        return;
    }

    // Each InvalidateRect is a system call of 15 to 35 µs on a loaded machine, so neighboring
    // statistics that changed share one call. The rectangle between them holds only background.
    RECT Pending{};
    const auto Flush = [&] {
        if (!IsRectEmpty(&Pending)) InvalidateRect(Window, &Pending, FALSE);
        Pending = {};
    };
    // A wider reading moves the statistics after it in its row and can widen the dynamic
    // block, which moves the static block.
    std::size_t PendingLine = 0;
    for (const auto& Entry : Dynamic_) {
        if (!Entry.Changed && EqualRect(&Entry.Bounds, &Entry.Previous)) {
            Flush();
            continue;
        }
        if (Entry.Line != PendingLine) Flush();
        PendingLine = Entry.Line;
        UnionRect(&Pending, &Pending, &Entry.Previous);
        UnionRect(&Pending, &Pending, &Entry.Bounds);
    }
    Flush();
    RECT Client{};
    GetClientRect(Window, &Client);
    if (StaticLeft != StaticLeft_ || StaticValueLeft != StaticValueLeft_) {
        const RECT Block{std::min(StaticLeft, StaticLeft_), 0, Client.right, Client.bottom};
        InvalidateRect(Window, &Block, FALSE);
        return;
    }
    int Top = 0;
    for (const auto& Row : Static_) {
        if (!Row.Visible) continue;
        if (Row.Changed) {
            const RECT Value{StaticValueLeft_, Top, Client.right, Top + Metrics_.StaticRowHeight};
            UnionRect(&Pending, &Pending, &Value);
        } else {
            Flush();
        }
        Top += Metrics_.StaticRowHeight;
    }
    Flush();
}

int TStatTable::ContentHeight() const
{
    const auto Dpi = GetWindowDpi().value_or(Dcl::TDpi(96));
    const auto Dc = GetDC(nullptr);
    const auto Metrics = this->Metrics(Dc, Dpi);
    ReleaseDC(nullptr, Dc);

    // The most statistics stacked above each other: one per row, or the longest column.
    std::size_t Stacked = Arrangement_ == TStatArrangement::Rows ? Lines_ : 0;
    if (Arrangement_ == TStatArrangement::Columns)
        for (std::size_t Line = 0; Line < Lines_; ++Line)
            Stacked = std::max<std::size_t>(Stacked, std::ranges::count(Dynamic_, Line, &TEntry::Line));
    const int ItemHeight = Metrics.LabelHeight + Metrics.ValueHeight;
    const int DynamicHeight =
        Stacked == 0 ? 0 : static_cast<int>(Stacked) * (ItemHeight + ScaleLength(RowGap, Dpi)) - ScaleLength(RowGap, Dpi);
    const auto StaticRows = std::ranges::count(Static_, true, &TEntry::Visible);
    const int StaticHeight = static_cast<int>(StaticRows) * Metrics.StaticRowHeight;
    // Rounded up, so the scaled height shows the last line completely.
    const int Height = std::max(DynamicHeight, StaticHeight);
    return (Height * 96 + static_cast<int>(Dpi.Value) - 1) / static_cast<int>(Dpi.Value);
}

void TStatTable::FitHeight()
{
    SetGeometry(Dcl::TChildGeometry{{0, 0}, 100, ContentHeight()});
}

std::wstring_view TStatTable::ValueOf(std::wstring_view Label) const
{
    for (const auto* Entries : {&Dynamic_, &Static_})
        for (const auto& Entry : *Entries)
            if (Entry.Label == Label) return Entry.Visible ? Entry.Value.View() : std::wstring_view{};
    return {};
}

TStatTable::TMetrics TStatTable::Metrics(HDC Dc, Dcl::TDpi Dpi) const
{
    TEXTMETRICW Label{}, Value{};
    const auto Previous = SelectObject(Dc, Paint_.Font(TFontRole::StatLabel, Dpi));
    GetTextMetricsW(Dc, &Label);
    SelectObject(Dc, Paint_.Font(TFontRole::DynamicValue, Dpi));
    GetTextMetricsW(Dc, &Value);
    SelectObject(Dc, Previous);
    return {Label.tmHeight, Value.tmHeight, Label.tmHeight + ScaleLength(StaticBottom, Dpi),
            TextOverhang(Paint_.Font(TFontRole::StatLabel, Dpi))};
}

// A dynamic statistic is as wide as its label or its value, whichever is wider. Rows place
// their statistics side by side, and each row starts below the previous one. Columns stack
// their statistics, and each column starts right of the widest statistic of the previous one.
void TStatTable::Arrange(HDC Dc, Dcl::TDpi Dpi)
{
    const auto LabelFont = Paint_.Font(TFontRole::StatLabel, Dpi);
    const auto ValueFont = Paint_.Font(TFontRole::DynamicValue, Dpi);
    // The labels and metrics change only with the DPI, the layout or the fonts, which all
    // lead to a new measurement.
    const bool Measured = Dpi.Value == ArrangedDpi_;
    if (!Measured) {
        ArrangedDpi_ = Dpi.Value;
        DynamicWidth_ = 0;
        Metrics_ = Metrics(Dc, Dpi);
        for (auto* Entries : {&Dynamic_, &Static_})
            for (auto& Entry : *Entries) Entry.LabelWidth = MeasureLine(Dc, Entry.Label, LabelFont);
    }
    const int ItemHeight = Metrics_.LabelHeight + Metrics_.ValueHeight;
    const int ItemPixelGap = ScaleLength(ItemGap, Dpi), RowPixelGap = ScaleLength(RowGap, Dpi);
    const bool Rows = Arrangement_ == TStatArrangement::Rows;

    int Width = 0;
    int LineStart = 0; // the top of a row or the left edge of a column
    auto Entry = Dynamic_.begin();
    for (std::size_t Line = 0; Line < Lines_; ++Line) {
        int Position = 0; // the left edge in a row or the top in a column
        int ColumnWidth = 0;
        for (; Entry != Dynamic_.end() && Entry->Line == Line; ++Entry) {
            if (!Measured || Entry->Changed) Entry->ValueWidth = MeasureLine(Dc, Entry->Shown.View(), ValueFont);
            const int ItemWidth = TextInset(Entry->Legend, Dpi) + std::max(Entry->LabelWidth, Entry->ValueWidth);
            if (Rows) {
                Entry->Bounds = RECT{Position, LineStart, Position + ItemWidth, LineStart + ItemHeight};
                Position += ItemWidth + ItemPixelGap;
            } else {
                Entry->Bounds = RECT{LineStart, Position, LineStart + ItemWidth, Position + ItemHeight};
                Position += ItemHeight + RowPixelGap;
                ColumnWidth = std::max(ColumnWidth, ItemWidth);
            }
            Width = std::max(Width, static_cast<int>(Entry->Bounds.right));
        }
        LineStart += Rows ? ItemHeight + RowPixelGap : ColumnWidth + ItemPixelGap;
    }
    DynamicWidth_ = std::max(DynamicWidth_, Width);

    int LabelWidth = 0;
    for (const auto& Row : Static_)
        if (Row.Visible) LabelWidth = std::max(LabelWidth, Row.LabelWidth);
    StaticLeft_ = Dynamic_.empty() ? 0 : DynamicWidth_ + ScaleLength(BlockGap, Dpi);
    StaticValueLeft_ = StaticLeft_ + LabelWidth + 2 * Metrics_.Overhang + ScaleLength(LabelGap, Dpi);
}

void TStatTable::Paint(HDC Dc, const RECT& UpdateRect)
{
    RECT Client{};
    GetClientRect(GetHandle(), &Client);
    FillSolid(Dc, UpdateRect, ToColorRef(ActivePalette().Background));
    const auto Dpi = GetWindowDpi().value();
    if (ArrangedDpi_ != Dpi.Value) Arrange(Dc, Dpi);
    const auto& Metrics = Metrics_;
    const auto LabelFont = Paint_.Font(TFontRole::StatLabel, Dpi);
    const auto LabelColor = Paint_.Color(TColorRole::StatLabel, Dpi);

    const int Saved = SaveDC(Dc);
    SetBkMode(Dc, TRANSPARENT);
    for (const auto& Entry : Dynamic_) {
        // A refresh invalidates only the statistics that changed or moved.
        if (!Entry.Visible || !RectVisible(Dc, &Entry.Bounds)) continue;
        if (Entry.Legend != TStatLegend::None) DrawLegend(Dc, Entry.Bounds, Entry.Legend, ToColorRef(Entry.LegendColor));
        const int Left = Entry.Bounds.left + TextInset(Entry.Legend, Dpi);
        SelectObject(Dc, LabelFont);
        ::SetTextColor(Dc, LabelColor);
        DrawClipped(Dc, Left, Entry.Bounds.top, Client, Entry.Label);
        SelectObject(Dc, Paint_.Font(TFontRole::DynamicValue, Dpi));
        ::SetTextColor(Dc, Paint_.Color(TColorRole::DynamicValue, Dpi));
        DrawClipped(Dc, Left, Entry.Bounds.top + Metrics.LabelHeight, Client, Entry.Shown.View());
    }
    RestoreDC(Dc, Saved);

    // Static labels and values end with an ellipsis when they do not fit their boxes.
    const auto ValueFont = Paint_.Font(TFontRole::StatValue, Dpi);
    const auto ValueColor = Paint_.Color(TColorRole::StatValue, Dpi);
    const int LabelRight = StaticValueLeft_ - ScaleLength(LabelGap, Dpi) - Metrics.Overhang;
    int Top = -Metrics.StaticRowHeight;
    for (const auto& Row : Static_) {
        if (!Row.Visible) continue;
        Top += Metrics.StaticRowHeight;
        const RECT Line{StaticLeft_, Top, Client.right, Top + Metrics.StaticRowHeight};
        if (!RectVisible(Dc, &Line)) continue;
        const int Bottom = Top + Metrics.LabelHeight;
        DrawLine(Dc, RECT{StaticLeft_ + Metrics.Overhang, Top, LabelRight, Bottom}, Row.Label, LabelFont,
                 LabelColor, DT_LEFT | DT_TOP | DT_END_ELLIPSIS);
        DrawLine(Dc, RECT{StaticValueLeft_ + Metrics.Overhang, Top, Client.right - Metrics.Overhang, Bottom},
                 Row.Shown.View(), ValueFont, ValueColor, DT_LEFT | DT_TOP | DT_END_ELLIPSIS);
    }
}

void TStatTable::Resize(Dcl::TPixelSize ClientSize)
{
    TCustomControl::Resize(ClientSize);
    // The window's DPI is known from here on. Heights measured before the window existed used
    // 96 DPI fonts, which are relatively shorter than the fonts of a higher DPI.
    FitHeight();
    // Static values that do not fit end with an ellipsis at the right edge.
    Invalidate();
}

void TStatTable::PresentationChanged(const Dcl::TPresentationChange& Change)
{
    TCustomControl::PresentationChanged(Change);
    Paint_.Reset();
    ArrangedDpi_ = 0;
    // Resize, which follows the DPI change, fits the height to the new fonts.
    Invalidate();
}

} // namespace TaskMambler
