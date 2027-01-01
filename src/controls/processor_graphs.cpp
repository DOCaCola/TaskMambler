#include "controls/processor_graphs.hpp"
#include "model/ui_text.hpp"
#include "controls/accessibility.hpp"
#include "controls/painting.hpp"
#include "controls/palette.hpp"
#include "controls/performance_graph.hpp"
#include <algorithm>
#include <cmath>
#include <format>

namespace TaskMambler {
namespace {

struct TGrid {
    int Columns, Rows;
};

TGrid ChooseGrid(int Cells, int Width, int Height, int Gap)
{
    const double Target = static_cast<double>(Width) / Height;
    TGrid Best{Cells, 1};
    double BestDistance = INFINITY;
    for (int Columns = 1; Columns <= Cells; ++Columns) {
        const int Rows = (Cells + Columns - 1) / Columns;
        const double CellWidth = static_cast<double>(Width - Gap * (Columns - 1)) / Columns;
        const double CellHeight = static_cast<double>(Height - Gap * (Rows - 1)) / Rows;
        if (CellWidth <= 0 || CellHeight <= 0) continue;
        const double Distance = std::abs(std::log(CellWidth / CellHeight / Target));
        if (Distance < BestDistance) {
            BestDistance = Distance;
            Best = {Columns, Rows};
        }
    }
    return Best;
}

// The application stops the grid of its processor charts from moving when it shows more than
// eight of them.
constexpr std::size_t MovingGridCells = 8;

} // namespace

// The control keeps its picture in a retained trend image, which every refresh updates cell by
// cell and copies to the window in one step.
TProcessorGraphs::TProcessorGraphs(Dcl::TConstructionKey Key)
    : TCustomControl(Key, Dcl::TCustomPaintStyle::Opaque, Dcl::TCustomPaintBuffering::Direct)
{
    SetShowHint(true);
}

void TProcessorGraphs::SetHistories(std::vector<std::shared_ptr<const Dcl::TTrendHistory>> Histories)
{
    Histories_ = std::move(Histories);
    Invalidate();
    if (Peer_) Peer_->Update(Histories_.size());
}

void TProcessorGraphs::SetStyle(const Dcl::TTrendStyle& Style)
{
    Style_ = Style;
    Invalidate();
}

void TProcessorGraphs::HistoriesChanged()
{
    Invalidate();
    if (Peer_) Peer_->Update(Histories_.size());
}

void TProcessorGraphs::SetParked(std::vector<bool> Parked)
{
    if (Parked == Parked_) return;
    Parked_ = std::move(Parked);
    RefreshHint();
    if (Peer_) Peer_->Update(Histories_.size());
}

std::wstring TProcessorGraphs::CellHint(std::size_t Cell) const
{
    const bool Parked = Cell < Parked_.size() && Parked_[Cell];
    return Parked ? FormatUiText(IDS_CPU_PARKED, Cell) : FormatUiText(IDS_CPU_NUMBER, Cell);
}

RECT TProcessorGraphs::CellBounds(std::size_t Cell, const RECT& Client, Dcl::TDpi Dpi) const
{
    const int Gap = ScaleLength(4, Dpi);
    const auto Grid = ChooseGrid(static_cast<int>(Histories_.size()), Client.right, Client.bottom, Gap);
    const int Column = static_cast<int>(Cell) % Grid.Columns, Row = static_cast<int>(Cell) / Grid.Columns;
    return RECT{(Client.right + Gap) * Column / Grid.Columns, (Client.bottom + Gap) * Row / Grid.Rows,
                (Client.right + Gap) * (Column + 1) / Grid.Columns - Gap,
                (Client.bottom + Gap) * (Row + 1) / Grid.Rows - Gap};
}

std::optional<Dcl::TControlHint> TProcessorGraphs::GetHintAt(Dcl::TPixelPoint ClientPoint) const
{
    RECT Client{};
    GetClientRect(GetHandle(), &Client);
    const auto Dpi = GetWindowDpi().value();
    for (std::size_t Cell = 0; Cell < Histories_.size(); ++Cell) {
        const auto Bounds = CellBounds(Cell, Client, Dpi);
        if (ClientPoint.X >= Bounds.left && ClientPoint.X < Bounds.right && ClientPoint.Y >= Bounds.top &&
            ClientPoint.Y < Bounds.bottom)
            return Dcl::TControlHint{CellHint(Cell), PixelBounds(Bounds), std::nullopt, static_cast<std::int64_t>(Cell)};
    }
    return std::nullopt;
}

void TProcessorGraphs::Paint(HDC Dc, const RECT& UpdateRect)
{
    RECT Client{};
    GetClientRect(GetHandle(), &Client);
    const auto Background = ToColorRef(ActivePalette().Background);
    const bool Resized = Image_.Resize({Client.right, Client.bottom});
    if (Client.right <= 0 || Client.bottom <= 0) return;
    const auto Dpi = GetWindowDpi().value();
    std::vector<RECT> Cells;
    Cells.reserve(Histories_.size());
    for (std::size_t Cell = 0; Cell < Histories_.size(); ++Cell) Cells.push_back(CellBounds(Cell, Client, Dpi));
    // The cells cover the image apart from the gaps between them, which only need the background
    // again when the image or the layout is new or the background color changed.
    const bool SameCells = std::ranges::equal(Cells, ImageCells_, [](const RECT& Left, const RECT& Right) {
        return EqualRect(&Left, &Right) != FALSE;
    });
    if (Resized || !SameCells || Background != ImageBackground_) {
        Image_.Clear(Background);
        ImageCells_ = Cells;
        ImageBackground_ = Background;
    }
    if (!Cells.empty()) {
        const auto& First = Cells.front();
        const bool Moving = Histories_.size() <= MovingGridCells;
        const auto Grid =
            FitTrendGrid(First.right - First.left, First.bottom - First.top, Style_.VisibleSamples, Dpi, Moving);
        Style_.GridRows = Grid.Rows;
        Style_.GridSpacingSamples = Grid.SpacingSamples;
        Style_.ScrollGrid = Moving;
        auto Batch = Image_.Begin(Style_.Rendering, Dpi);
        for (std::size_t Cell = 0; Cell < Histories_.size(); ++Cell) Batch.Paint(Cells[Cell], *Histories_[Cell], Style_);
        Batch.End();
    }
    Image_.Present(Dc, UpdateRect);
}

void TProcessorGraphs::PresentationChanged(const Dcl::TPresentationChange& Change)
{
    TCustomControl::PresentationChanged(Change);
    Image_.Reset();
    Invalidate();
}

std::unique_ptr<Dcl::TAccessiblePeer> TProcessorGraphs::CreateAccessibilityPeer()
{
    return std::make_unique<TPartListPeer>(
        *this, Peer_, Histories_.size(), [this](std::size_t Cell, Dcl::TAccessibleSnapshot& Snapshot) {
            const auto& History = *Histories_[Cell];
            Snapshot.Name = FormatUiText(IDS_CPU_NUMBER, Cell);
            Snapshot.HelpText = CellHint(Cell);
            if (History.Count() != 0) {
                Snapshot.Value = std::format(L"{:.0f}%", History.Sample(0, History.Count() - 1));
                Snapshot.ReadOnly = true;
            }
            RECT Client{};
            GetClientRect(GetHandle(), &Client);
            if (Client.right <= 0 || Client.bottom <= 0) return RECT{};
            return CellBounds(Cell, Client, GetWindowDpi().value());
        },
        [this](std::size_t Cell) {
            return Histories_[Cell]->Count() != 0 ? Dcl::TAccessiblePatternSet{Dcl::TAccessiblePattern::Value}
                                                  : Dcl::TAccessiblePatternSet{};
        });
}

} // namespace TaskMambler
