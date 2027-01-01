#pragma once
#include "model/settings.hpp"
#include "model/ui_text.hpp"
#include <dcl/windows_menus.hpp>
#include <array>
#include <cstdint>
#include <string_view>

namespace TaskMambler {

// The Resource values submenu, which the menu of a process row and the column header menus of the
// Processes and Users pages offer: Percents or Values for Memory, Disk and Network, as radio
// choices that both pages share.
class TResourceValuesItems {
public:
    explicit TResourceValuesItems(TResourceValues& Values) : Values_(Values) {}

    // Makes Item the submenu. The two menus give Disk different access keys. The choices'
    // clicks go to Method of Receiver, which passes the clicked item to Choose.
    template <auto Method, class TReceiver>
    void Build(Dcl::TMenuItem& Item, std::wstring_view DiskCaption, TReceiver& Receiver)
    {
        Item.SetCaption(UiText(IDS_RESOURCE_VALUES));
        const std::array<std::wstring_view, 3> ResourceCaptions{UiText(IDS_MEMORY_MENU), DiskCaption, UiText(IDS_NETWORK_MENU)};
        static const std::array<std::wstring_view, 2> ChoiceCaptions{UiText(IDS_PERCENTS), UiText(IDS_VALUES)};
        for (std::size_t Resource = 0; Resource < ResourceCaptions.size(); ++Resource) {
            auto& Submenu = Item.AddItem(Dcl::TMenuItemKind::Submenu);
            Submenu.SetCaption(ResourceCaptions[Resource]);
            for (std::size_t Choice = 0; Choice < ChoiceCaptions.size(); ++Choice) {
                auto& ChoiceItem = Submenu.AddItem(Dcl::TMenuItemKind::Command);
                ChoiceItem.SetCaption(ChoiceCaptions[Choice]);
                ChoiceItem.SetRadioItem(true);
                ChoiceItem.SetGroupIndex(static_cast<std::int64_t>(Resource) + 1);
                ChoiceItem.GetOnClick().template Bind<Method>(Receiver);
                Items_[Resource][Choice] = &ChoiceItem;
            }
        }
    }

    // Checks the current choices.
    void Show()
    {
        const auto Percents = PercentSettings();
        for (std::size_t Resource = 0; Resource < Percents.size(); ++Resource)
            Items_[Resource][*Percents[Resource] ? 0 : 1]->SetChecked(true);
    }

    // Applies the choice of a clicked item.
    void Choose(const Dcl::TComponent& Item)
    {
        const auto Percents = PercentSettings();
        for (std::size_t Resource = 0; Resource < Percents.size(); ++Resource)
            for (std::size_t Choice = 0; Choice < 2; ++Choice)
                if (&Item == Items_[Resource][Choice]) *Percents[Resource] = Choice == 0;
    }

private:
    // The settings of Memory, Disk and Network: whether they show percents.
    std::array<bool*, 3> PercentSettings()
    {
        return {&Values_.MemoryPercents, &Values_.DiskPercents, &Values_.NetworkPercents};
    }

    TResourceValues& Values_;
    // Per resource: its Percents and Values items.
    std::array<std::array<Dcl::TMenuItem*, 2>, 3> Items_{};
};

} // namespace TaskMambler
