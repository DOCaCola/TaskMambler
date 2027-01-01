#pragma once
#include "app/process_icons.hpp"
#include "app/resource_values_menu.hpp"
#include "app/table_page.hpp"
#include "app/usage.hpp"
#include <dcl/windows_menus.hpp>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace TaskMambler {

// The Users page: one row per user session with the summed resource use of its processes, which
// the row expands to for an administrator or for the own session. The toolbar and the session
// menu offer the session commands.
class TUsersView final : public TTablePage, public ISearchPage {
public:
    TUsersView(Dcl::TConstructionKey Key, const TPageContext& Context);

    void Apply(const std::shared_ptr<const TSnapshot>& Snapshot) override;
    void SetSearch(const TSearchQuery& Query) override;
    std::vector<TPageCommand> Commands() const override;
    void RunCommand(std::size_t Index) override;
    bool HasExpandableRows() const override { return true; }
    void SetAllExpanded(bool Expanded) override;

private:
    // The session commands, which lead the toolbar in its order.
    enum class TCommand { EndTask, SwitchUser, SignOut, Disconnect };
    struct TSession {
        std::size_t User; // in the snapshot's users
        std::wstring Name;
        // The summed use of the session's processes. GPU stays zero.
        TProcessUsage Usage;
        // The GPU engine label that the model keeps for the session, which Usage points to.
        std::shared_ptr<const std::wstring> GpuEngine;
        std::shared_ptr<const std::wstring> NpuEngine;
        // The session's processes in the order of their rows.
        std::vector<std::size_t> Members;
        bool Expandable;
    };
    struct TRow {
        bool IsSession;
        std::size_t Index; // the session, or the snapshot process of a process row
        std::size_t Session;
    };

    std::size_t RowCount() const override { return Rows_.size(); }
    TRowKind RowKind(std::size_t) const override { return TRowKind::Item; }
    int Depth(std::size_t Row) const override { return Rows_[Row].IsSession ? 0 : 1; }
    bool Expandable(std::size_t Row) const override;
    bool Expanded(std::size_t Row) const override;
    std::uint64_t Key(std::size_t Row) const override;
    // The page has no group rows.
    void FormatGroup(std::size_t, TShortText&) const override {}
    void FormatCell(std::size_t Row, std::uint32_t Column, TCellText& Cell) const override;
    bool FormatTotal(std::uint32_t Column, TCellText& Cell) const override;
    std::optional<std::uint32_t> ContendedColumn() const override;
    void SetExpanded(std::size_t Row, bool Expanded) override;
    Dcl::TContextMenu* RowMenu(std::size_t) override { return &Menu_; }
    void LayoutChanged(bool Sorted) override;

    const TUserRow& User(const TSession& Session) const { return (*Snapshot_->Users)[Session.User]; }
    // The name the User column shows, as Options > Show full account name chooses.
    std::wstring SessionName(const TUserRow& User) const;
    void BuildSessions();
    void Sort();
    void BuildRows();
    // Whether the search matches the session's user names.
    bool SessionMatches(const TSession& Session) const;
    bool SessionExpanded(const TSession& Session) const;
    // The session of the selected session row, or nothing for a process row or no selection.
    const TSession* SelectedSession() const;
    // The process of the selected process row.
    std::optional<std::size_t> SelectedProcess() const;
    bool OwnSession(const TUserRow& User) const { return User.SessionId == Actions_.OwnSessionId(); }
    // The disconnected state: a disconnected session that is not remote.
    static bool ShowsDisconnected(const TUserRow& User);
    std::vector<TCommand> AvailableCommands() const;
    std::optional<THeat> Heat(TUserColumn Column, const TProcessUsage& Usage) const;
    TListIcon SessionIcon(const TUserRow& User) const;
    // Adds the account pictures of new sessions to the own image list.
    void LoadPictures();

    void Disconnect(const TUserRow& User);
    void SignOut(const TUserRow& User);
    void Connect(const TUserRow& User);
    void SwitchTo(const TUserRow& User);
    void MessageSession(const TUserRow& User);
    // Shows a failed session command's result.
    void Report(TActionResult Result, std::wstring_view Failure) const;

    void DeletePressed(Dcl::TComponent& Sender);
    void MenuOpening(Dcl::TComponent& Sender);
    void ExpandClicked(Dcl::TComponent& Sender);
    void ConnectClicked(Dcl::TComponent& Sender);
    void DisconnectClicked(Dcl::TComponent& Sender);
    void SignOffClicked(Dcl::TComponent& Sender);
    void SendMessageClicked(Dcl::TComponent& Sender);
    void SwitchUserClicked(Dcl::TComponent& Sender);
    void ManageAccountsClicked(Dcl::TComponent& Sender);
    void EndTaskClicked(Dcl::TComponent& Sender);
    void OpenLocationClicked(Dcl::TComponent& Sender);
    void SearchClicked(Dcl::TComponent& Sender);
    void PropertiesClicked(Dcl::TComponent& Sender);
    void ColumnMenuOpening(Dcl::TComponent& Sender);
    void ResourceValueClicked(Dcl::TComponent& Sender);

    TMonitorModel& Model_;
    ITaskActions& Actions_;
    TSettings& Settings_;
    TProcessIcons& Icons_;
    std::wstring ComputerName_;
    std::shared_ptr<const TSnapshot> Snapshot_;
    // None before the first snapshot.
    std::optional<TResourceTotals> Totals_;
    std::vector<TSession> Sessions_;
    // The sessions in the order of their rows.
    std::vector<std::size_t> Order_;
    std::vector<TRow> Rows_;
    TSearchQuery Search_;
    // The IDs of the expanded sessions.
    std::vector<std::uint32_t> ExpandedSessions_;
    // Account pictures and the default user icon, by picture path.
    TImageList Pictures_;
    int DefaultPicture_;
    std::unordered_map<std::wstring, int> PictureIndices_;

    Dcl::TContextMenu& Menu_;
    Dcl::TMenuItem& ExpandItem_;
    Dcl::TMenuItem& ConnectItem_;
    Dcl::TMenuItem& DisconnectItem_;
    Dcl::TMenuItem& SignOffItem_;
    Dcl::TMenuItem& SendMessageItem_;
    Dcl::TMenuItem& SwitchUserItem_;
    Dcl::TMenuItem& SessionSeparator_;
    Dcl::TMenuItem& ManageAccountsItem_;
    Dcl::TMenuItem& EndTaskItem_;
    Dcl::TMenuItem& ProcessSeparator_;
    Dcl::TMenuItem& OpenLocationItem_;
    Dcl::TMenuItem& SearchItem_;
    Dcl::TMenuItem& PropertiesItem_;
    // The Resource values submenu of the column header menu.
    TResourceValuesItems ResourceValues_;
};

} // namespace TaskMambler
