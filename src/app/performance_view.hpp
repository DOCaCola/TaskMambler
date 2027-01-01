#pragma once
#include "app/page_views.hpp"
#include "model/ui_text.hpp"
#include "controls/caption_bar.hpp"
#include "controls/engine_graphs.hpp"
#include "controls/painting.hpp"
#include "controls/palette.hpp"
#include "controls/performance_graph.hpp"
#include "controls/performance_list.hpp"
#include "controls/processor_graphs.hpp"
#include "controls/segment_bar.hpp"
#include "controls/stat_table.hpp"
#include <dcl/windows_application_events.hpp>
#include <dcl/windows_menus.hpp>
#include <dcl/windows_layout.hpp>
#include <dcl/windows_scrolling.hpp>
#include <dcl/windows_trend_graph.hpp>
#include <array>
#include <vector>

namespace TaskMambler {

class TSidebarSplitter;

// The Performance page: the resource list at the left and the detail view of the selected
// resource at the right, with the context menus of both and its summary views.
class TPerformanceView final : public Dcl::TPanel, public TPageView {
public:
    TPerformanceView(Dcl::TConstructionKey Key, const TPageContext& Context);

    void Apply(const std::shared_ptr<const TSnapshot>& Snapshot) override;
    bool CanCopy() const override;
    std::wstring CopyText() const override;
    void SetGraphRendering(Dcl::TTrendRendering Rendering) override;
    // The Copy and Resource Monitor in the See more menu.
    std::vector<TPageCommand> Commands() const override;
    void RunCommand(std::size_t Index) override;
    bool HasExpandableRows() const override { return false; }
    void SetAllExpanded(bool Expanded) override;
    // The dashboard leaves the keyboard focus where it is.
    void FocusView() override {}
    void ExitSummary() { SetSummary(TSummary::None); }

protected:
    // Recolors the page after a change of the system colors or the theme, such as high
    // contrast turned on or off.
    void PresentationChanged(const Dcl::TPresentationChange& Change) override;

private:
    // One entry of the resource list. Device is the index among the disks, adapters or GPUs.
    struct TResource {
        TResourceKind Kind;
        std::size_t Device;
        // A GPU's adapter, which tells a GPU that replaced another after a device restart
        // from the one it replaced.
        TGpuIdentity Gpu{};
        bool operator==(const TResource&) const = default;
    };
    // The engines that a GPU's detail view shows, as engine numbers, in each cell of the multiple
    // engine view and in the single engine view. The page keeps the user's choices while it runs,
    // and the defaults while it has none.
    struct TEngineChoice {
        std::vector<std::uint32_t> Multiple;
        std::uint32_t Single = 0;
    };
    // The summary views show the resource list (Summary view) or the detail view's title and
    // graphs (Graph summary view) alone in a small window. They are not saved.
    enum class TSummary { None, Sidebar, Graphs };

    void SynchronizeResources(const TSystemSample& System);
    void UpdateEntries(const TSystemSample& System);
    void ConfigureSelectedResource();
    void ShowSelectedResource();
    // Shows the chosen engines of a GPU in the engine graphs, after the default engines
    // replace choices that the engine list no longer has.
    void ShowEngines(std::size_t Device);
    void UpdateDetail(const TSystemSample& System);
    void UpdateCpu(const TSystemSample& System);
    void UpdateMemory(const TSystemSample& System);
    void UpdateDisk(const TSystemSample& System, std::size_t Device);
    void UpdateNetwork(const TSystemSample& System, std::size_t Device);
    void UpdateGpu(const TSystemSample& System, std::size_t Device);
    void UpdateAccessibleValue(const TShortText& Value);
    void SetSummary(TSummary Summary);
    // Shows the mini graphs or the dots in the resource list as the settings ask.
    void ApplyGraphsShown();
    // Colors the detail background and the memory composition bar from the active palette.
    void ApplyColors();
    // The mini graph style of a resource list entry.
    Dcl::TTrendStyle EntryStyle(const TResource& Resource) const;
    Dcl::TTrendStyle MakeStyle(TResourceKind Kind, std::size_t Series, const Dcl::TTrendScale& Scale,
                               bool Grid) const;
    // Nothing while the GPU view waits for a GPU.
    const TResource* SelectedResource() const;
    // Selects a resource as the View submenu does.
    void ViewResource(TResourceKind Kind);

    void ResourceSelected(Dcl::TComponent& Sender);
    void DetailMenuOpening(Dcl::TComponent& Sender);
    void SidebarMenuOpening(Dcl::TComponent& Sender);
    // Toggles the summary view of the resource list, from its menu or a double click on it.
    void SidebarSummaryClicked(Dcl::TComponent& Sender);
    // Toggles the graph summary view, from the detail menu or a double click on the detail view.
    void GraphSummaryClicked(Dcl::TComponent& Sender);
    void ShowGraphsClicked(Dcl::TComponent& Sender);
    void HideGraphsClicked(Dcl::TComponent& Sender);
    void ViewClicked(Dcl::TComponent& Sender);
    void OverallClicked(Dcl::TComponent& Sender);
    void LogicalProcessorsClicked(Dcl::TComponent& Sender);
    void KernelTimesClicked(Dcl::TComponent& Sender);
    void SingleEngineClicked(Dcl::TComponent& Sender);
    void MultipleEnginesClicked(Dcl::TComponent& Sender);
    void EngineChosen(Dcl::TComponent& Sender, std::size_t Cell, std::size_t Engine);
    // Stores the resource list width after the user dragged the splitter.
    void SplitterMoved(Dcl::TComponent& Sender);
    // Widens or narrows the resource list after a double click on the splitter until every
    // name and line of the list shows in full, as far as the page has room.
    void SplitterDoubleClicked(Dcl::TComponent& Sender);
    // Turns a double click on the detail view into the graph summary view and a drag on a summary
    // view's content into a move of the window.
    void MessageArrived(Dcl::TComponent& Sender, const MSG& Message, bool& Handled);

    TMonitorModel& Model_;
    IPageHost& Host_;
    TPerformanceSettings& Settings_;
    Dcl::TTrendRendering Rendering_;
    TPaintStyle Style_;
    std::vector<TResource> Resources_;
    // By GPU.
    std::vector<TEngineChoice> EngineChoices_;
    // The engine list the engine graphs show.
    TSharedRows<TGpuEngine> ShownEngines_;
    std::size_t ProcessorCount_ = 0;
    TSummary Summary_ = TSummary::None;
    // The application hides the mini graphs when it starts with more than 12 resources, unless
    // the user chose Show graphs once.
    std::optional<bool> AutoHideGraphs_;
    // The last press of the left button on the detail view, which a second press within the
    // double-click time and area makes a double click.
    std::optional<MSG> DetailPress_;
    // A press on a summary view's content that moving the mouse turns into a window move.
    std::optional<POINT> DragStart_;
    TShortText AccessibleValue_;
    // The Slots used tooltip, formatted in place.
    std::wstring SlotsHint_;

    TPerformanceList& List_;
    TSidebarSplitter& Splitter_;
    Dcl::TScrollBox& Detail_;
    TCaptionBar& Title_;
    // The captions and charts between the title and the statistics, a focus stop of its own named
    // Resource Chart View.
    Dcl::TPanel& Charts_;
    TCaptionBar& GraphTop_;
    TPerformanceGraph& Graph_;
    TProcessorGraphs& Processors_;
    TEngineGraphs& Engines_;
    TCaptionBar& GraphBottom_;
    TCaptionBar& SecondTop_;
    TPerformanceGraph& SecondGraph_;
    TCaptionBar& SecondBottom_;
    TCaptionBar& ThirdTop_;
    TPerformanceGraph& ThirdGraph_;
    TCaptionBar& CompositionCaption_;
    TSegmentBar& Composition_;
    TStatTable& Stats_;

    Dcl::TApplicationEvents& Events_;
    Dcl::TContextMenu& DetailMenu_;
    Dcl::TMenuItem& ChangeGraphItem_;
    Dcl::TMenuItem& OverallItem_;
    Dcl::TMenuItem& LogicalProcessorsItem_;
    Dcl::TMenuItem& NumaNodesItem_;
    Dcl::TMenuItem& SingleEngineItem_;
    Dcl::TMenuItem& MultipleEnginesItem_;
    Dcl::TMenuItem& KernelTimesItem_;
    Dcl::TMenuItem& ChartSeparator_;
    Dcl::TMenuItem& GraphSummaryItem_;
    Dcl::TMenuItem& ViewItem_;
    // CPU, Memory, Disk, Network and GPU, in TResourceKind order.
    std::array<Dcl::TMenuItem*, 5> ViewItems_{};
    Dcl::TContextMenu& SidebarMenu_;
    Dcl::TMenuItem& SidebarSummaryItem_;
    Dcl::TMenuItem& ShowGraphsItem_;
    Dcl::TMenuItem& HideGraphsItem_;
};

} // namespace TaskMambler
