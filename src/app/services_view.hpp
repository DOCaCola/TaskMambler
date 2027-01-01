#pragma once
#include "app/list_page.hpp"
#include "app/process_icons.hpp"
#include <memory>
#include <string>
#include <vector>

namespace TaskMambler {

// The Services page: one row per service with its name, process, display name, state and group.
// The row menu starts, stops and restarts a single selected service, the toolbar every selected
// service it applies to, and the toolbar opens the Services console.
class TServicesView final : public TListPage, public IProcessPage, public ISearchPage {
public:
    TServicesView(Dcl::TConstructionKey Key, const TPageContext& Context);

    void Apply(const std::shared_ptr<const TSnapshot>& Snapshot) override;
    std::vector<TPageCommand> Commands() const override;
    void RunCommand(std::size_t Index) override;
    void SelectProcess(std::uint32_t ProcessId) override;
    void SetSearch(const TSearchQuery& Query) override;

private:
    int RowCount() const override { return static_cast<int>(Rows_.size()); }
    std::uint64_t RowKey(int Row) const override;
    void FormatCell(int Row, std::uint32_t Column, std::wstring& Text) const override;
    TListIcon RowIcon(int) const override { return {ServiceIcon_.get(), 0}; }
    void Sort() override;
    void StoreLayout() override;
    bool RowMenuAvailable() const override { return SelectedRows().size() == 1; }

    // Shows the services the search matches by name, display name or process ID, keeping
    // the rows with the given keys selected.
    void ShowRows(const TSelectionKeys& Keep);
    const TServiceRow& Selected() const;
    // The first selected service that is active, which Go to details shows.
    const TServiceRow& FirstActiveSelected() const;
    // Running, Starting and Continuing count as active for Start, Stop and Restart.
    static bool Active(const TServiceRow& Service);
    // Starts the selected services that are not active, or stops or restarts those that are.
    void Control(TServiceCommand Command);

    void MenuOpening(Dcl::TComponent& Sender);
    void StartClicked(Dcl::TComponent& Sender);
    void StopClicked(Dcl::TComponent& Sender);
    void RestartClicked(Dcl::TComponent& Sender);
    void OpenServicesClicked(Dcl::TComponent& Sender);
    void SearchClicked(Dcl::TComponent& Sender);
    void GoToDetailsClicked(Dcl::TComponent& Sender);

    ITaskActions& Actions_;
    TSettings& Settings_;
    TSharedRows<TServiceRow> Services_;
    // The snapshot's services in the order of the rows.
    std::vector<const TServiceRow*> Rows_;
    TSearchQuery Search_;
    // The Services console's icon, alone in its image list.
    TImageList ServiceIcon_;

    Dcl::TContextMenu& Menu_;
    Dcl::TMenuItem& StartItem_;
    Dcl::TMenuItem& StopItem_;
    Dcl::TMenuItem& RestartItem_;
    Dcl::TMenuItem& OpenServicesItem_;
    Dcl::TMenuItem& SearchItem_;
    Dcl::TMenuItem& GoToDetailsItem_;
};

} // namespace TaskMambler
