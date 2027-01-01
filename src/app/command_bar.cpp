#include "app/command_bar.hpp"
#include "model/ui_text.hpp"
#include <algorithm>
#include <ranges>
#include <utility>

namespace TaskMambler {

TCommandBar::TCommandBar(Dcl::TConstructionKey Key, Dcl::TForm& Form, Dcl::TAction& RunNewTask,
                         std::function<void()> LayoutPressed, std::function<void(std::size_t)> CommandChosen)
    : TToolBar(Key), Form_(Form), RunNewTask_(RunNewTask), LayoutPressed_(std::move(LayoutPressed)),
      CommandChosen_(std::move(CommandChosen)), Images_(Form.Create<Dcl::TImageList>()), Icons_(Images_),
      Menu_(Form.Create<Dcl::TContextMenu>())
{
    SetAlign(Dcl::TAlign::Top);
    // Paint the page surface and center the icon-only See more button in its hit area.
    SetDrawingStyle(Dcl::TBarDrawingStyle::Flat);
    // The command bar is a tab stop, as the command bar is.
    SetTabStop(true);
    SetShowCaptions(true);
    SetImages(Dcl::TComponentRef<Dcl::TImageList>(Images_));
    Menu_.SetImages(Dcl::TComponentRef<Dcl::TImageList>(Images_));
}

bool TCommandBar::SameButtons(const TContent& A, const TContent& B)
{
    const auto SameButton = [](const TPageCommand& X, const TPageCommand& Y) {
        return X.Caption == Y.Caption && X.Glyph == Y.Glyph && X.Placement == Y.Placement &&
               X.SeparatorBefore == Y.SeparatorBefore;
    };
    const bool SameLayout =
        A.Layout.has_value() == B.Layout.has_value() && (!A.Layout || SameButton(*A.Layout, *B.Layout));
    return A.RunNewTask == B.RunNewTask && SameLayout && std::ranges::equal(A.Commands, B.Commands, SameButton);
}

void TCommandBar::SetContent(TContent Content)
{
    const bool Rebuild = Items_.empty() || !SameButtons(Content_, Content);
    Content_ = std::move(Content);
    if (Rebuild)
        ArrangeItems(true);
    else
        UpdateStates();
}

void TCommandBar::Resize(Dcl::TPixelSize ClientSize)
{
    TToolBar::Resize(ClientSize);
    // The bar's height follows its buttons, so only a new width needs a new arrangement.
    if (Width_ == ClientSize.Width) return;
    Width_ = ClientSize.Width;
    if (!Items_.empty()) ArrangeItems(false);
}

void TCommandBar::PresentationChanged(const Dcl::TPresentationChange& Change)
{
    TToolBar::PresentationChanged(Change);
    using enum Dcl::TPresentationChangeFlags;
    if ((Change.Flags & (Colors | Theme)) != None) Icons_.Recolor();
    if ((Change.Flags & (Dpi | Font)) != None) {
        Widths_.clear();
        SeparatorWidth_.reset();
        MoreWidth_.reset();
        Indent_.reset();
        if (!Items_.empty()) ArrangeItems(false);
    }
}

std::size_t TCommandBar::CandidateCount() const
{
    const auto Buttons = std::ranges::count(Content_.Commands, TCommandPlacement::Toolbar, &TPageCommand::Placement);
    return (Content_.Layout ? 1 : 0) + (Content_.RunNewTask ? 1 : 0) + static_cast<std::size_t>(Buttons);
}

// Fewer details, then Run new task and the page's buttons, each group after a separator, and See
// more when the page has menu commands or not every button fits.
std::vector<TCommandBar::TItem> TCommandBar::Plan(std::size_t Kept) const
{
    std::vector<TItem> Items;
    std::size_t Candidate = 0;
    if (Content_.Layout && Candidate++ < Kept) Items.push_back({TItemKind::Layout});
    if (Content_.RunNewTask && Candidate++ < Kept) {
        if (!Items.empty()) Items.push_back({TItemKind::Separator});
        Items.push_back({TItemKind::RunNewTask});
    }
    bool FirstButton = true;
    for (std::size_t Index = 0; Index < Content_.Commands.size() && Candidate < Kept; ++Index) {
        const auto& Command = Content_.Commands[Index];
        if (Command.Placement != TCommandPlacement::Toolbar) continue;
        ++Candidate;
        if ((FirstButton || Command.SeparatorBefore) && !Items.empty()) Items.push_back({TItemKind::Separator});
        FirstButton = false;
        Items.push_back({TItemKind::Command, Index});
    }
    const bool MenuCommands = std::ranges::any_of(
        Content_.Commands, [](const TPageCommand& Command) { return Command.Placement != TCommandPlacement::Toolbar; });
    if (Kept < CandidateCount() || MenuCommands) Items.push_back({TItemKind::More});
    return Items;
}

std::optional<int> TCommandBar::ItemWidth(const TItem& Item) const
{
    const auto Known = [this](std::wstring_view Caption) -> std::optional<int> {
        const auto Width = Widths_.find(std::wstring(Caption));
        if (Width == Widths_.end()) return std::nullopt;
        return Width->second;
    };
    switch (Item.Kind) {
    case TItemKind::Layout: return Known(Content_.Layout->Caption);
    case TItemKind::Separator: return SeparatorWidth_;
    case TItemKind::RunNewTask: return Known(RunNewTask_.GetCaption());
    case TItemKind::Command: return Known(Content_.Commands[Item.Command].Caption);
    case TItemKind::More: break;
    }
    return MoreWidth_;
}

// The bar drops buttons from its end, Fewer details last, as WinUI's command bar does.
std::optional<std::size_t> TCommandBar::FittingCount() const
{
    if (!Indent_) return std::nullopt;
    for (auto Kept = CandidateCount();; --Kept) {
        int Needed = *Indent_;
        for (const auto& Item : Plan(Kept)) {
            const auto Width = ItemWidth(Item);
            if (!Width) return std::nullopt;
            Needed += *Width;
        }
        if (Needed <= *Width_ || Kept == 0) return Kept;
    }
}

void TCommandBar::ArrangeItems(bool ContentChanged)
{
    // Buttons built for the previous content show the old labels, so none of them is kept.
    const auto Kept = [this, ContentChanged](const std::vector<TItem>& Items) -> std::size_t {
        if (ContentChanged) return 0;
        return static_cast<std::size_t>(std::ranges::mismatch(Items_, Items).in1 - Items_.begin());
    };
    // Before the bar has its size every button stays on it. Resize arranges the bar again
    // once it has one.
    if (!Width_) {
        const auto Items = Plan(CandidateCount());
        BuildItems(Items, Kept(Items));
        return;
    }
    auto Fitting = FittingCount();
    if (!Fitting) {
        auto Everything = Plan(CandidateCount());
        if (Everything.back().Kind != TItemKind::More) Everything.push_back({TItemKind::More});
        BuildItems(Everything, Kept(Everything));
        MeasureItems();
        // The bar now shows the current labels.
        ContentChanged = false;
        Fitting = FittingCount();
    }
    const auto Items = Plan(Fitting.value());
    if (Items != Items_ || ContentChanged)
        BuildItems(Items, Kept(Items));
    else
        UpdateStates();
}

void TCommandBar::BuildItems(const std::vector<TItem>& Items, std::size_t Kept)
{
    while (GetItemCount() > Kept) Erase(GetItem(GetItemCount() - 1));
    for (const auto& Item : Items | std::views::drop(Kept)) {
        switch (Item.Kind) {
        case TItemKind::Layout:
            AddButton(*Content_.Layout).GetOnClick().BindRuntime(*this, [this](Dcl::TComponent&) { Later(LayoutPressed_); });
            break;
        case TItemKind::Separator: AddItem(Dcl::TToolBarButtonStyle::Separator); break;
        case TItemKind::RunNewTask:
            AddButton({RunNewTask_.GetCaption(), RunNewTask_.GetHint(), Glyphs::RunNewTask, true})
                .GetOnClick()
                .BindRuntime(*this, [this](Dcl::TComponent&) { Later([this] { RunNewTask_.Execute(); }); });
            break;
        case TItemKind::Command: {
            const auto Index = Item.Command;
            AddButton(Content_.Commands[Index]).GetOnClick().BindRuntime(*this, [this, Index](Dcl::TComponent&) {
                Later([this, Index, Caption = Content_.Commands[Index].Caption] {
                    // A snapshot that arrived after the click may have changed the commands.
                    const bool Current = Index < Content_.Commands.size() &&
                                         Content_.Commands[Index].Caption == Caption && Content_.Commands[Index].Enabled;
                    if (Current) CommandChosen_(Index);
                });
            });
            break;
        }
        case TItemKind::More: {
            // The button shows only its icon, so its tooltip text also names it.
            auto& Button = AddButton({{}, UiText(IDS_HINT_SEE_MORE), Glyphs::SeeMore, true});
            Button.SetAccessibleName(Dcl::TExplicitAccessibleText{std::wstring(UiText(IDS_HINT_SEE_MORE))});
            Button.GetOnClick().BindRuntime(*this, [this](Dcl::TComponent&) { Later([this] { ShowOverflowMenu(); }); });
            break;
        }
        }
    }
    Items_ = Items;
}

void TCommandBar::MeasureItems()
{
    for (std::size_t Index = 0; Index < Items_.size(); ++Index) {
        const int Width = GetItemRect(Index).value().Width;
        const auto& Item = Items_[Index];
        switch (Item.Kind) {
        case TItemKind::Layout: Widths_[std::wstring(Content_.Layout->Caption)] = Width; break;
        case TItemKind::Separator: SeparatorWidth_ = Width; break;
        case TItemKind::RunNewTask: Widths_[std::wstring(RunNewTask_.GetCaption())] = Width; break;
        case TItemKind::Command: Widths_[std::wstring(Content_.Commands[Item.Command].Caption)] = Width; break;
        case TItemKind::More: MoreWidth_ = Width; break;
        }
    }
    Indent_ = GetItemRect(0).value().Left;
}

void TCommandBar::UpdateStates()
{
    for (std::size_t Index = 0; Index < Items_.size(); ++Index) {
        if (Items_[Index].Kind != TItemKind::Command) continue;
        auto& Button = GetItem(Index);
        const bool CommandEnabled = Content_.Commands[Items_[Index].Command].Enabled;
        if (Button.GetLocalEnabled() != CommandEnabled) Button.SetLocalEnabled(CommandEnabled);
    }
}

Dcl::TToolBarButton& TCommandBar::AddButton(const TPageCommand& Command)
{
    auto& Button = AddItem(Dcl::TToolBarButtonStyle::Push);
    Button.SetLocalPresentation(Dcl::TToolBarButtonStyle::Push, Command.Caption, Command.Hint, Icons_.Index(Command.Glyph),
                                Command.Enabled, false);
    return Button;
}

void TCommandBar::AddMenuCommand(Dcl::TMenuItem* Submenu, std::size_t Index)
{
    const auto& Command = Content_.Commands[Index];
    auto& Item = AddMenuItem(Submenu, Command);
    Item.SetChecked(Command.Checked);
    // DCL runs a chosen popup item after the menu closed.
    Item.GetOnClick().BindRuntime(*this, [this, Index](Dcl::TComponent&) { CommandChosen_(Index); });
}

// A menu item with the command's caption, hint, state and the icon its button shows.
Dcl::TMenuItem& TCommandBar::AddMenuItem(Dcl::TMenuItem* Submenu, const TPageCommand& Command)
{
    auto& Item = Submenu ? Submenu->AddItem(Dcl::TMenuItemKind::Command) : Menu_.AddItem(Dcl::TMenuItemKind::Command);
    Item.SetCaption(Command.Caption);
    Item.SetHint(Command.Hint);
    Item.SetEnabled(Command.Enabled);
    if (Command.Glyph != Glyphs::None) Item.SetImageIndex(Icons_.Index(Command.Glyph));
    return Item;
}

void TCommandBar::Later(std::function<void()> Action)
{
    GetContext().GetDispatcher().Queue(Dcl::TComponentRef<Dcl::TComponent>(*this), std::move(Action));
}

// The buttons that do not fit come first, then the page's menu commands, as WinUI's command
// bar moves its primary commands to the top of the overflow menu.
void TCommandBar::ShowOverflowMenu()
{
    while (Menu_.GetItemCount() > 0) Menu_.Erase(Menu_.GetItem(Menu_.GetItemCount() - 1));
    const auto Separate = [this] {
        if (Menu_.GetItemCount() > 0) Menu_.AddItem(Dcl::TMenuItemKind::Separator);
    };
    const auto OnBar = [this](const TItem& Item) { return std::ranges::find(Items_, Item) != Items_.end(); };
    if (Content_.Layout && !OnBar({TItemKind::Layout}))
        AddMenuItem(nullptr, *Content_.Layout).GetOnClick().BindRuntime(*this, [this](Dcl::TComponent&) {
            LayoutPressed_();
        });
    if (Content_.RunNewTask && !OnBar({TItemKind::RunNewTask}))
        AddMenuItem(nullptr, {RunNewTask_.GetCaption(), RunNewTask_.GetHint(), Glyphs::RunNewTask, true})
            .GetOnClick()
            .BindRuntime(*this, [this](Dcl::TComponent&) { RunNewTask_.Execute(); });
    for (std::size_t Index = 0; Index < Content_.Commands.size(); ++Index) {
        const auto& Command = Content_.Commands[Index];
        if (Command.Placement != TCommandPlacement::Toolbar || OnBar({TItemKind::Command, Index})) continue;
        if (Command.SeparatorBefore) Separate();
        AddMenuCommand(nullptr, Index);
    }
    bool FirstMenuCommand = true;
    for (std::size_t Index = 0; Index < Content_.Commands.size(); ++Index) {
        const auto& Command = Content_.Commands[Index];
        if (Command.Placement != TCommandPlacement::Menu) continue;
        if (FirstMenuCommand || Command.SeparatorBefore) Separate();
        FirstMenuCommand = false;
        AddMenuCommand(nullptr, Index);
    }
    Dcl::TMenuItem* View = nullptr;
    for (std::size_t Index = 0; Index < Content_.Commands.size(); ++Index) {
        if (Content_.Commands[Index].Placement != TCommandPlacement::ViewMenu) continue;
        if (!View) {
            Separate();
            View = &Menu_.AddItem(Dcl::TMenuItemKind::Submenu);
            View->SetCaption(UiText(IDS_VIEW));
            View->SetHint(UiText(IDS_HINT_VIEW));
        }
        AddMenuCommand(View, Index);
    }
    const auto Button = static_cast<std::size_t>(std::ranges::find(Items_, TItem{TItemKind::More}) - Items_.begin());
    const auto Bounds = GetItemRect(Button).value();
    POINT Corner{Bounds.Left, Bounds.Top + Bounds.Height};
    MapWindowPoints(GetHandle(), nullptr, &Corner, 1);
    Menu_.Popup(Form_, Dcl::TPixelPoint{Corner.x, Corner.y});
}

} // namespace TaskMambler
