#include "app/send_message_form.hpp"
#include "model/ui_text.hpp"
#include "app/dialog_layout.hpp"
#define SECURITY_WIN32
#include <security.h>
#include <array>
#include <format>

namespace TaskMambler {
namespace {

// The user's display name, or DOMAIN\user without one.
std::wstring SenderName()
{
    for (const auto Format : {NameDisplay, NameSamCompatible}) {
        std::array<wchar_t, 512> Name{};
        ULONG Size = static_cast<ULONG>(Name.size());
        if (GetUserNameExW(Format, Name.data(), &Size) && Size > 0) return std::wstring(Name.data(), Size);
    }
    return {};
}

std::wstring LocalTime()
{
    std::array<wchar_t, 128> Date{}, Time{};
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, nullptr, nullptr, Date.data(),
                    static_cast<int>(Date.size()), nullptr);
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, 0, nullptr, nullptr, Time.data(), static_cast<int>(Time.size()));
    return std::wstring(Date.data()) + L' ' + Time.data();
}

} // namespace

void TSendMessageForm::Handle_MessageChanged(Dcl::TComponent&)
{
    FormFields.Field_OkButton.Get()->SetEnabled(!FormFields.Field_MessageEdit.Get()->GetText().empty());
}

std::optional<TSessionMessage> AskSessionMessage(Dcl::TForm& Owner)
{
    const auto Adapter = DclForm_SendMessageForm::MakeAdapter<TSendMessageForm>();
    Dcl::TCompiledFormLoadOptions Options;
    Options.RuntimeAdapter = &Adapter;
    auto Loaded = DclForm_SendMessageForm::Load(Owner.GetContext(), Options);
    auto& Form = dynamic_cast<TSendMessageForm&>(Loaded.GetRoot());

    PrepareDialog(Owner, Form, TDialogFont::ShellDlg);

    auto& Title = *Form.FormFields.Field_TitleEdit.Get();
    Title.SetText(FormatUiText(IDS_MESSAGE_FROM, SenderName(), LocalTime()));
    if (Form.ShowModal(Owner) != Dcl::TModalResult::Accepted) return std::nullopt;
    return TSessionMessage{std::wstring(Title.GetText()), std::wstring(Form.FormFields.Field_MessageEdit.Get()->GetText())};
}

} // namespace TaskMambler
