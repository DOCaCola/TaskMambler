#pragma once
#include "app/process_icons.hpp"
#include "app/table_page.hpp"
#include "controls/caption_bar.hpp"
#include <dcl/windows_menus.hpp>
#include <dcl/windows_text_controls.hpp>
#include <array>
#include <memory>
#include <string>
#include <vector>

namespace TaskMambler {

// The App history page: the CPU time and network traffic of the apps since the history
// began, as SRUM recorded them. A strip above the table names the begin date and offers
// Delete usage history. Desktop programs show only with Show history for all processes.
// The page starts the collection when it is first created.
class TAppHistoryView final : public TTablePage, public ISearchPage {
public:
    TAppHistoryView(Dcl::TConstructionKey Key, const TPageContext& Context);

    void Apply(const std::shared_ptr<const TSnapshot>& Snapshot) override;
    void SetSearch(const TSearchQuery& Query) override;
    // The Open app in the See more menu.
    std::vector<TPageCommand> Commands() const override;
    void RunCommand(std::size_t Index) override;
    bool HasExpandableRows() const override { return false; }
    void SetAllExpanded(bool Expanded) override;

private:
    std::size_t RowCount() const override { return Order_.size(); }
    TRowKind RowKind(std::size_t) const override { return TRowKind::Item; }
    int Depth(std::size_t) const override { return 0; }
    bool Expandable(std::size_t) const override { return false; }
    bool Expanded(std::size_t) const override { return false; }
    std::uint64_t Key(std::size_t Row) const override { return App(Row).Key; }
    void FormatGroup(std::size_t Row, TShortText& Text) const override;
    void FormatCell(std::size_t Row, std::uint32_t Column, TCellText& Cell) const override;
    // The page shows no totals in its headers.
    bool FormatTotal(std::uint32_t, TCellText&) const override { return false; }
    std::optional<std::uint32_t> ContendedColumn() const override { return std::nullopt; }
    void SetExpanded(std::size_t Row, bool Expanded) override;
    Dcl::TContextMenu* RowMenu(std::size_t) override { return &Menu_; }
    void LayoutChanged(bool Sorted) override;

    const TAppHistoryRow& App(std::size_t Row) const { return (*Rows_)[Order_[Row]]; }
    // Chooses the shown rows, sums their heat columns and sorts them.
    void ShowRows();
    void Sort();
    void DeleteClicked(Dcl::TComponent& Sender, const std::wstring& Link, Dcl::TSysLinkType Type);
    void MenuOpening(Dcl::TComponent& Sender);
    void SwitchToClicked(Dcl::TComponent& Sender);
    void SearchClicked(Dcl::TComponent& Sender);
    void PropertiesClicked(Dcl::TComponent& Sender);

    TSettings& Settings_;
    ITaskActions& Actions_;
    TProcessIcons& Icons_;
    TSharedRows<TAppHistoryRow> Rows_;
    bool ShowingAll_ = false;
    std::uint64_t Begin_ = 0;
    // The programs' files and the packaged apps' logos whose icons the rows show.
    std::vector<std::wstring> IconFiles_;
    std::vector<TLogo> IconLogos_;
    // The shown apps in the order of the rows.
    std::vector<std::size_t> Order_;
    TSearchQuery Search_;
    // The sums of the shown rows' CPU time, network, metered network and tile updates.
    std::array<double, 4> HeatTotals_{};

    TCaptionBar& Since_;
    Dcl::TLinkLabel& Delete_;
    Dcl::TContextMenu& Menu_;
    Dcl::TMenuItem& SwitchToItem_;
    Dcl::TMenuItem& SearchItem_;
    Dcl::TMenuItem& PropertiesItem_;
};

} // namespace TaskMambler
