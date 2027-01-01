#include "system/standard_access.hpp"
#include <array>
#include <cstdlib>

namespace TaskMambler {

TStandardUserAccess::TStandardUserAccess()
{
    HANDLE Opened = nullptr;
    // The restricted token's handle gets the same access as this one.
    constexpr DWORD Access = TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_IMPERSONATE | TOKEN_ADJUST_DEFAULT;
    if (!OpenProcessToken(GetCurrentProcess(), Access, &Opened))
        ThrowLastError("OpenProcessToken");
    const TUniqueHandle Process(Opened);
    HANDLE Filtered = nullptr;
    if (!CreateRestrictedToken(Process.get(), LUA_TOKEN, 0, nullptr, 0, nullptr, 0, nullptr, &Filtered))
        ThrowLastError("CreateRestrictedToken");
    const TUniqueHandle Restricted(Filtered);
    // The filtered token keeps the high integrity level of the process.
    std::array<std::byte, SECURITY_MAX_SID_SIZE> Medium{};
    auto Size = static_cast<DWORD>(Medium.size());
    if (!CreateWellKnownSid(WinMediumLabelSid, nullptr, Medium.data(), &Size)) ThrowLastError("CreateWellKnownSid");
    TOKEN_MANDATORY_LABEL Label{{Medium.data(), SE_GROUP_INTEGRITY}};
    if (!SetTokenInformation(Restricted.get(), TokenIntegrityLevel, &Label, sizeof(Label)))
        ThrowLastError("SetTokenInformation(TokenIntegrityLevel)");
    if (!ImpersonateLoggedOnUser(Restricted.get())) ThrowLastError("ImpersonateLoggedOnUser");
}

TStandardUserAccess::~TStandardUserAccess()
{
    // Nothing may run on with the wrong rights.
    if (!RevertToSelf()) std::abort();
}

} // namespace TaskMambler
