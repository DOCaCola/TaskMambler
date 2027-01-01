#pragma once
#include "controls/painting.hpp"
#include "model/snapshot.hpp"
#include <dcl/windows_trend_graph.hpp>
#include <memory>
#include <vector>

namespace TaskMambler {

class TEngineGraphsPeer;

// The engine graphs of the GPU detail view in one window. Each cell shows one engine: a selector
// with a chevron and the engine's name, which opens a menu of all engines, the engine's latest
// utilization at the right and its trend graph below. Four cells form a 2 x 2 grid and two a row.
// One renderer batch paints the graphs.
class TEngineGraphs final : public Dcl::TCustomControl {
public:
    TEngineGraphs(Dcl::TConstructionKey Key, TPaintStyle& Paint);

    // Sets the engines with their histories in the same order, and the engine of each cell
    // as an index into them.
    void SetEngines(TSharedRows<TGpuEngine> Engines, std::vector<std::shared_ptr<const Dcl::TTrendHistory>> Histories,
                    std::vector<std::size_t> Cells);
    void SetStyle(const Dcl::TTrendStyle& Style);
    // Repaints after the histories received a sample.
    void HistoriesChanged();
    // Raised with the cell and the engine index after the user chose an engine from the menu
    // of a cell's selector.
    Dcl::TEvent<std::size_t, std::size_t>& GetOnEngineChosen() noexcept { return OnEngineChosen_; }

protected:
    void Paint(HDC Dc, const RECT& UpdateRect) override;
    // The renderer's cached plots are drawn again when the graphs show.
    void ReleaseHiddenPaintResources() noexcept override { Renderer_.Reset(); }
    bool Input(const Dcl::TCustomInput& Value) override;
    bool NativeMessage(UINT Message, WPARAM WParam, LPARAM LParam, LRESULT& Result) override;
    void PresentationChanged(const Dcl::TPresentationChange& Change) override;
    UINT GetDialogCode() const override;
    // A pane with a button for each selector and an image valued with the engine's
    // utilization for each graph.
    std::unique_ptr<Dcl::TAccessiblePeer> CreateAccessibilityPeer() override;

private:
    friend class TEngineGraphsPeer;

    // The client bounds of a cell's parts in device pixels.
    struct TCellLayout {
        RECT Chevron, Title, Percent, Selector, Plot;
    };
    TCellLayout Layout(std::size_t Cell, HDC Dc, Dcl::TDpi Dpi);
    std::size_t ColumnCount() const;
    // The latest utilization of a cell's engine, such as 12%.
    std::wstring PercentText(std::size_t Cell) const;
    std::wstring_view EngineName(std::size_t Cell) const { return (*Engines_)[Cells_[Cell]].Name; }
    void FocusCell(std::size_t Cell);
    // Shows the menu of all engines below a cell's selector and applies the choice.
    void OpenMenu(std::size_t Cell);

    TPaintStyle& Paint_;
    Dcl::TTrendRenderer Renderer_;
    Dcl::TTrendStyle Style_;
    TThemeData HeaderTheme_{L"ItemsView::Header", L"DarkMode_ItemsView::Header"};
    TSharedRows<TGpuEngine> Engines_;
    std::vector<std::shared_ptr<const Dcl::TTrendHistory>> Histories_;
    std::vector<std::size_t> Cells_;
    // The cell whose selector has the keyboard focus while the window has it.
    std::size_t Focused_ = 0;
    Dcl::TEvent<std::size_t, std::size_t> OnEngineChosen_;
    // The accessibility peer while UI Automation or Active Accessibility has one.
    TEngineGraphsPeer* Peer_ = nullptr;
};

} // namespace TaskMambler
