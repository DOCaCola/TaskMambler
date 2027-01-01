#pragma once
#include "app/page_views.hpp"
#include "controls/command_icons.hpp"
#include <dcl/windows_actions.hpp>
#include <dcl/windows_bars.hpp>
#include <dcl/windows_menus.hpp>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace TaskMambler {

// The toolbar at the top of the page area, which takes the place of the command area below the
// pages. It shows Fewer details or More details unless the status bar holds it, Run new task and
// the page's commands with the icons and labels. The page's menu commands and the buttons that do
// not fit the bar's width go to the See more menu at the end of the bar, as in the command bar.
// The bar fits its buttons to its width whenever that changes.
class TCommandBar final : public Dcl::TToolBar {
public:
    struct TContent {
        // Fewer details or More details, when the bar shows it.
        std::optional<TPageCommand> Layout;
        bool RunNewTask = false;
        std::vector<TPageCommand> Commands;
    };

    // LayoutPressed runs for Fewer details and More details, CommandChosen for a command at a
    // position of the content's commands. Both run after the button's or menu item's click
    // has returned, since the commands may change the bar.
    TCommandBar(Dcl::TConstructionKey Key, Dcl::TForm& Form, Dcl::TAction& RunNewTask,
                std::function<void()> LayoutPressed, std::function<void(std::size_t)> CommandChosen);

    // Shows the content. The buttons are rebuilt only when their labels or order change.
    void SetContent(TContent Content);
    // The icons of the bar's image list, which other toolbars of the form share.
    TCommandIcons& Icons() noexcept { return Icons_; }

protected:
    void Resize(Dcl::TPixelSize ClientSize) override;
    void PresentationChanged(const Dcl::TPresentationChange& Change) override;

private:
    enum class TItemKind { Layout, Separator, RunNewTask, Command, More };
    struct TItem {
        TItemKind Kind;
        // The position in the content's commands of a Command item.
        std::size_t Command = 0;
        bool operator==(const TItem&) const = default;
    };

    static bool SameButtons(const TContent& A, const TContent& B);
    // The buttons that compete for the bar's width: Fewer details or More details when the
    // bar shows it, Run new task and the page's buttons.
    std::size_t CandidateCount() const;
    // The bar's items when the first Kept candidates show on it.
    std::vector<TItem> Plan(std::size_t Kept) const;
    std::optional<int> ItemWidth(const TItem& Item) const;
    // The most candidates that fit the bar, or nothing while a button's width is unknown.
    std::optional<std::size_t> FittingCount() const;
    // Builds the bar for the content, measuring the buttons first when their widths are
    // unknown. ContentChanged rebuilds the buttons even when the bar keeps its items, since
    // their labels changed.
    void ArrangeItems(bool ContentChanged);
    // Shows the items, keeping the first Kept buttons, which show the same items. The bar
    // drops and restores buttons at its end, so a new width mostly changes only the last ones.
    void BuildItems(const std::vector<TItem>& Items, std::size_t Kept);
    // Remembers the widths of the built items, once the bar has its window.
    void MeasureItems();
    void UpdateStates();
    Dcl::TToolBarButton& AddButton(const TPageCommand& Command);
    // Adds the command at the position of the content's commands to the See more menu or
    // to its submenu.
    void AddMenuCommand(Dcl::TMenuItem* Submenu, std::size_t Index);
    Dcl::TMenuItem& AddMenuItem(Dcl::TMenuItem* Submenu, const TPageCommand& Command);
    // Runs an action after the current message, since a click's command may rebuild the bar.
    void Later(std::function<void()> Action);
    // Fills the See more menu with the candidates that are not on the bar and the page's
    // menu commands and shows it below its button.
    void ShowOverflowMenu();

    Dcl::TForm& Form_;
    Dcl::TAction& RunNewTask_;
    std::function<void()> LayoutPressed_;
    std::function<void(std::size_t)> CommandChosen_;
    Dcl::TImageList& Images_;
    TCommandIcons Icons_;
    Dcl::TContextMenu& Menu_;
    TContent Content_;
    // The items on the bar, empty before the first SetContent.
    std::vector<TItem> Items_;
    // The bar's width in device pixels, unknown before its first resize.
    std::optional<int> Width_;
    // The measured widths in device pixels: of the buttons by label, of a separator, of See
    // more, and the space before the first button.
    std::unordered_map<std::wstring, int> Widths_;
    std::optional<int> SeparatorWidth_, MoreWidth_, Indent_;
};

} // namespace TaskMambler
