#pragma once
#include "controls/painting.hpp"
#include "model/format.hpp"
#include <dcl/windows_trend_graph.hpp>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace TaskMambler {

class TPerformanceListPeer;

// One text element of an entry line. The application lays out the elements of a line side by
// side, each after its left padding.
struct TEntrySpan {
    TShortText Text;
    // Prefixes such as S: and R: use the statistic label color, values the window text color.
    bool Label = false;
    int Padding = 1;
};

struct TPerformanceEntry {
    std::wstring Name;
    // The explanation of the resource, the entry's tooltip and help text, for example "CPU
    // activity". A string literal.
    std::wstring_view Description;
    // The mini graph's name and help text for UI Automation, the chart element of the entry, for
    // example "CPU". String literals, the help text empty for none.
    std::wstring_view GraphName, GraphDescription;
    std::shared_ptr<const Dcl::TTrendHistory> History;
    Dcl::TTrendStyle GraphStyle;
    // The lines below the name. The page sizes them when it sets the entries and updates
    // their texts in place on each refresh.
    std::vector<std::vector<TEntrySpan>> Lines;
    // The entry's name for UI Automation, the resource with its readings in the format. The page
    // updates it with the lines.
    TShortText AccessibleName;
};

// The resource list of the Performance page. One window paints every entry with its mini graph,
// name and values. The page updates the entries in place on each refresh. The layout follows the
// sidebar. Entry heights depend on the number of lines and the font heights at the window's DPI.
// The keyboard moves a focus of its own through the entries, Tab and Shift+Tab included, and
// Space or Enter selects the focused entry.
class TPerformanceList final : public Dcl::TCustomControl {
public:
    TPerformanceList(Dcl::TConstructionKey Key, TPaintStyle& Style);

    // Replaces all entries and keeps the selection within range. The number of lines of an
    // entry stays fixed until the next call.
    void SetEntries(std::vector<TPerformanceEntry> Entries);
    std::size_t EntryCount() const { return Entries_.size(); }
    TPerformanceEntry& Entry(std::size_t Index) { return Entries_.at(Index); }
    // Repaints after the page changed entry values or histories.
    void EntriesChanged();
    // Shows the mini graphs, or colored dots in the line colors of the graphs. The entries become
    // lower and their texts move left.
    void SetShowGraphs(bool Show);
    // The height of all entries in device pixels, without the space above the first one.
    int EntriesHeight() const;
    // The window width in device pixels at which every name and line of the current entries
    // shows in full, with the vertical scroll bar if the list shows one.
    int FittingWidth() const;

    // Nothing is selected while the page waits for a resource to show.
    std::optional<std::size_t> GetSelected() const { return Selected_; }
    // Selects and focuses an entry, or selects none, without raising OnSelect.
    void SetSelected(std::optional<std::size_t> Index);
    // Raised after the user selected another entry.
    Dcl::TEvent<>& GetOnSelect() noexcept { return OnSelect_; }
    // Raised after the user double-clicked an entry.
    Dcl::TEvent<>& GetOnOpen() noexcept { return OnOpen_; }

protected:
    void Paint(HDC Dc, const RECT& UpdateRect) override;
    // The renderer's cached plots are drawn again when the list shows.
    void ReleaseHiddenPaintResources() noexcept override { Renderer_.Reset(); }
    bool Input(const Dcl::TCustomInput& Value) override;
    bool NativeMessage(UINT Message, WPARAM WParam, LPARAM LParam, LRESULT& Result) override;
    void Resize(Dcl::TPixelSize ClientSize) override;
    void PresentationChanged(const Dcl::TPresentationChange& Change) override;
    // The description of the entry under the pointer.
    std::optional<Dcl::TControlHint> GetHintAt(Dcl::TPixelPoint ClientPoint) const override;
    // The hand over an entry, as over the sidebar buttons.
    HCURSOR GetClientCursor() const override;
    std::unique_ptr<Dcl::TAccessiblePeer> CreateAccessibilityPeer() override;

private:
    friend class TPerformanceListPeer;

    // Computes the entry positions from the fonts at the given DPI.
    void Layout(Dcl::TDpi Dpi) const;
    // The top of each entry and, last, the end of the content in device pixels. They are
    // laid out at the window's DPI on first use after the entries, the DPI or the theme
    // changed.
    const std::vector<int>& Tops() const;
    int ScrollPixelStep() const;
    int ClientHeight() const;
    std::optional<std::size_t> EntryAt(int ClientY) const;
    // Selects and focuses an entry and raises OnSelect when the selection changed.
    void SelectByUser(std::size_t Index);
    // Moves the keyboard focus to an entry and scrolls it into view.
    void FocusEntry(std::size_t Index);
    void EnsureVisible(std::size_t Index);
    void ScrollTo(int Offset);
    void UpdateScrollBar();
    void Scrolled(WORD Request);
    RECT EntryBounds(std::size_t Index, int Width) const;
    // The widths of an entry's texts with their left padding, the name first and then the
    // elements line by line, and the width of the text column, the widest of the name and the
    // lines.
    struct TTextWidths {
        std::vector<int> Elements;
        int Column = 0;
    };
    TTextWidths MeasureTexts(HDC Dc, const TPerformanceEntry& Entry, Dcl::TDpi Dpi) const;
    // The client bounds of an entry's texts as PaintEntry places them, within the entry:
    // the name first, then the elements line by line.
    std::vector<RECT> TextBounds(std::size_t Index, int Width) const;
    void PaintEntry(HDC Dc, const RECT& Bounds, std::size_t Index, Dcl::TDpi Dpi, bool Focused);
    // Paints the dots of the given entries in place of their mini graphs.
    void PaintDots(HDC Dc, std::size_t First, std::size_t End, int Width, Dcl::TDpi Dpi);

    TPaintStyle& Paint_;
    Dcl::TTrendRenderer Renderer_;
    TThemeData ListTheme_{L"Explorer::ListView", L"DarkMode_Explorer::ListView"};
    TThemeData CommandTheme_{L"CommandModule", L"DarkMode::CommandModule"};
    std::vector<TPerformanceEntry> Entries_;
    // The layout cache of Tops, with the left edge of the entries, their distance from the
    // right edge and the line heights of the fonts in device pixels. A LayoutDpi_ of 0 marks
    // it outdated.
    mutable std::vector<int> Tops_;
    mutable int EntryLeft_ = 0, EntryRightGap_ = 0, NameHeight_ = 0, LineHeight_ = 0;
    mutable unsigned LayoutDpi_ = 0;
    std::optional<std::size_t> Selected_ = 0;
    // The entry with the keyboard focus while the list has it.
    std::size_t Focused_ = 0;
    // The entry under the pointer.
    std::optional<std::size_t> Hot_;
    bool ShowGraphs_ = true;
    bool TrackingLeave_ = false;
    int ScrollOffset_ = 0; // device pixels
    Dcl::TEvent<> OnSelect_, OnOpen_;
    // The accessibility peer while UI Automation or Active Accessibility has one.
    TPerformanceListPeer* Peer_ = nullptr;
};

} // namespace TaskMambler
