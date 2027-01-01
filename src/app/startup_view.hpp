#pragma once
#include "app/process_icons.hpp"
#include "app/table_page.hpp"
#include "controls/caption_bar.hpp"
#include <dcl/windows_menus.hpp>
#include <memory>
#include <string>
#include <vector>

namespace TaskMambler {

// The Startup page: the programs Windows starts at sign-in, from the Run keys, the Startup
// folders and the packaged apps' startup tasks, which the page enables and disables. A band above the table shows the
// firmware's start time when the system records it.
class TStartupView final : public TTablePage, public ISearchPage {
public:
    TStartupView(Dcl::TConstructionKey Key, const TPageContext& Context);

    void Apply(const std::shared_ptr<const TSnapshot>& Snapshot) override;
    void SetSearch(const TSearchQuery& Query) override;
    // The commands: Enable for a disabled entry, Disable for an enabled one, Properties, and Open
    // file location and Search online in the See more menu.
    std::vector<TPageCommand> Commands() const override;
    void RunCommand(std::size_t Index) override;
    bool HasExpandableRows() const override { return false; }
    void SetAllExpanded(bool Expanded) override;

private:
    bool SelectedDisabled() const;
    bool SelectedChangeable() const;
    void Toggle();
    std::size_t RowCount() const override { return Order_.size(); }
    TRowKind RowKind(std::size_t) const override { return TRowKind::Item; }
    int Depth(std::size_t) const override { return 0; }
    bool Expandable(std::size_t) const override { return false; }
    bool Expanded(std::size_t) const override { return false; }
    std::uint64_t Key(std::size_t Row) const override;
    void FormatGroup(std::size_t Row, TShortText& Text) const override;
    void FormatCell(std::size_t Row, std::uint32_t Column, TCellText& Cell) const override;
    // The page shows no system totals.
    bool FormatTotal(std::uint32_t, TCellText&) const override { return false; }
    std::optional<std::uint32_t> ContendedColumn() const override { return std::nullopt; }
    void SetExpanded(std::size_t Row, bool Expanded) override;
    Dcl::TContextMenu* RowMenu(std::size_t) override { return &Menu_; }
    void LayoutChanged(bool Sorted) override;

    const TStartupRow& Entry(std::size_t Row) const { return (*Rows_)[Order_[Row]]; }
    // Reads the entries again after they changed: their icons, keys and disabled times.
    void TakeRows();
    void Sort();
    void MenuOpening(Dcl::TComponent& Sender);
    void ToggleClicked(Dcl::TComponent& Sender);
    void OpenLocationClicked(Dcl::TComponent& Sender);
    void SearchClicked(Dcl::TComponent& Sender);
    void PropertiesClicked(Dcl::TComponent& Sender);

    TSettings& Settings_;
    ITaskActions& Actions_;
    TProcessIcons& Icons_;
    TSharedRows<TStartupRow> Rows_;
    // Per entry: its key, its image file, its disabled time as text and whether it runs now.
    std::vector<std::uint64_t> Keys_;
    std::vector<std::wstring> Programs_;
    // The tile logos of the packaged apps' startup tasks.
    std::vector<TLogo> Logos_;
    std::vector<std::wstring> DisabledTimes_;
    std::vector<bool> Running_;
    // The entries in the order of the rows.
    std::vector<std::size_t> Order_;
    TSearchQuery Search_;

    TCaptionBar& BiosTime_;
    Dcl::TContextMenu& Menu_;
    Dcl::TMenuItem& ToggleItem_;
    Dcl::TMenuItem& OpenLocationItem_;
    Dcl::TMenuItem& SearchItem_;
    Dcl::TMenuItem& PropertiesItem_;
};

} // namespace TaskMambler
