#pragma once
#include "controls/painting.hpp"
#include "model/format.hpp"
#include <dcl/windows_custom.hpp>
#include <initializer_list>
#include <memory>
#include <string>
#include <vector>

namespace TaskMambler {

class TStatTablePeer;

// How the dynamic statistics are grouped: in rows from left to right, or in columns from top to
// bottom (the GPU page).
enum class TStatArrangement { Rows, Columns };

// The mark the application draws left of a rate statistic to show its line in the graph.
enum class TStatLegend { None, Solid, Dotted };

// The statistics below a Performance graph, laid out. Dynamic statistics show a small gray label
// above a large value and stand in rows or columns. Static statistics follow on the right as
// "label:" and value rows. The page sets the layout once per resource and then updates the values
// in place, so a refresh allocates nothing and repaints only the statistics that changed or
// moved. The control keeps its height at the height of its content.
class TStatTable final : public Dcl::TCustomControl {
public:
    TStatTable(Dcl::TConstructionKey Key, TPaintStyle& Style);

    // Replaces the layout. Dynamic holds the labels of each row or column, Static the labels
    // of the static rows with their colons. Labels are string literals. All values start
    // empty.
    void SetLayout(TStatArrangement Arrangement, std::initializer_list<std::initializer_list<std::wstring_view>> Dynamic,
                   std::initializer_list<std::wstring_view> Static);
    // A dynamic value, counted through the rows or columns in their declared order.
    TShortText& Dynamic(std::size_t Index) { return Dynamic_.at(Index).Value; }
    // Draws a legend mark in the given color left of a dynamic statistic. SetLayout clears
    // the marks.
    void SetLegend(std::size_t Index, TStatLegend Legend, Dcl::TRgbColor Color);
    // Shows or hides a dynamic statistic. A hidden one keeps its place.
    void SetDynamicVisible(std::size_t Index, bool Visible);
    TShortText& Static(std::size_t Index) { return Static_.at(Index).Value; }
    // Shows or hides a static row. The page hides the rows a device has no data for. A hidden row
    // takes no space.
    void SetStaticVisible(std::size_t Index, bool Visible);
    // The tooltip of a static row's value, also its help text for accessibility clients, for
    // example the memory slots over Slots used. Empty for none. SetLayout clears it.
    void SetStaticHint(std::size_t Index, std::wstring_view Hint);
    // Repaints the statistics whose values the page changed and those they moved.
    void ValuesChanged();
    // The value of the dynamic or static statistic with this label, or an empty text when
    // the statistic is hidden or not part of the layout.
    std::wstring_view ValueOf(std::wstring_view Label) const;

protected:
    void Paint(HDC Dc, const RECT& UpdateRect) override;
    void Resize(Dcl::TPixelSize ClientSize) override;
    void PresentationChanged(const Dcl::TPresentationChange& Change) override;
    // The hint of the static value under the pointer.
    std::optional<Dcl::TControlHint> GetHintAt(Dcl::TPixelPoint ClientPoint) const override;
    std::unique_ptr<Dcl::TAccessiblePeer> CreateAccessibilityPeer() override;

private:
    friend class TStatTablePeer;

    struct TEntry {
        std::wstring_view Label;
        // The row or column of a dynamic statistic.
        std::size_t Line = 0;
        TShortText Value;
        // The value as the window shows it or will show it with the pending paint.
        TShortText Shown;
        // Set by ValuesChanged for a value that differs from the shown one.
        bool Changed = false;
        // False for a hidden statistic.
        bool Visible = true;
        std::wstring Hint;
        TStatLegend Legend = TStatLegend::None;
        Dcl::TRgbColor LegendColor{};
        // The widths of the label and of the shown value as the last Arrange measured them.
        // Static statistics use only the label's.
        int LabelWidth = 0, ValueWidth = 0;
        // Where a dynamic statistic is drawn after the last Arrange, and before it.
        RECT Bounds{}, Previous{};
    };
    // The vertical metrics of the statistics and the horizontal inset of static text, in
    // device pixels.
    struct TMetrics {
        int LabelHeight, ValueHeight, StaticRowHeight, Overhang;
    };

    TMetrics Metrics(HDC Dc, Dcl::TDpi Dpi) const;
    // Where a static row's label or value lies, as Paint places them.
    RECT StaticBounds(std::size_t Row, bool IsValue, const RECT& Client) const;
    // The height that shows every statistic.
    int ContentHeight() const;
    // Sets the height to ContentHeight.
    void FitHeight();
    // Places the statistics for the shown values. At the DPI of the previous Arrange it
    // measures only the values that changed, and at another DPI all texts and the metrics.
    void Arrange(HDC Dc, Dcl::TDpi Dpi);

    TPaintStyle& Paint_;
    TStatArrangement Arrangement_ = TStatArrangement::Rows;
    std::vector<TEntry> Dynamic_, Static_;
    std::size_t Lines_ = 0;
    // The DPI of the last Arrange, zero before the first one and after the layout, the fonts
    // or the values changed without a window to measure them.
    unsigned ArrangedDpi_ = 0;
    // The metrics at the DPI of the last Arrange.
    TMetrics Metrics_{};
    // The width of the dynamic statistics. It never shrinks while the layout stays, so the static
    // block does not move back with shorter readings.
    int DynamicWidth_ = 0;
    // The left edges of the static label and value boxes.
    int StaticLeft_ = 0, StaticValueLeft_ = 0;
    // The accessibility peer while UI Automation or Active Accessibility has one.
    TStatTablePeer* Peer_ = nullptr;
};

} // namespace TaskMambler
