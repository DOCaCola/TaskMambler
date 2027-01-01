#pragma once
#include "SendMessageForm.hpp"
#include <optional>
#include <string>

namespace TaskMambler {

// The Send Message dialog: a title prefilled with the sender and the time, and a message. OK is
// available while the message is not empty.
class TSendMessageForm final : public Dcl::TForm {
public:
    explicit TSendMessageForm(Dcl::TConstructionKey Key) : TForm(Key) {}
    DclForm_SendMessageForm::Fields FormFields;

    void Handle_MessageChanged(Dcl::TComponent& Sender);
};

struct TSessionMessage {
    std::wstring Title, Text;
};

// Shows the dialog over Owner, placed as the dialog resource places it. Returns nothing when the
// user cancels.
std::optional<TSessionMessage> AskSessionMessage(Dcl::TForm& Owner);

} // namespace TaskMambler
