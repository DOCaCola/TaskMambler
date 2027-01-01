#pragma once
#include <windows.h>
#include <new>
#include <system_error>

namespace TaskMambler {

// Whether a Win32 error or an HRESULT says that Windows ran out of memory or of another shared
// resource. The same call can succeed a moment later, so nothing can be concluded from it about
// the object it asked for.
inline bool IsResourceShortage(long Code)
{
    // An HRESULT made from a Win32 error carries it in its lower half.
    if (FAILED(Code) && HRESULT_FACILITY(Code) == FACILITY_WIN32) Code = HRESULT_CODE(Code);
    switch (Code) {
    case ERROR_NOT_ENOUGH_MEMORY:
    case ERROR_OUTOFMEMORY:
    case ERROR_NO_SYSTEM_RESOURCES:
    case ERROR_WORKING_SET_QUOTA:
    case ERROR_COMMITMENT_LIMIT:
    case ERROR_NOT_ENOUGH_QUOTA:
    case RPC_S_OUT_OF_RESOURCES:
    case RPC_S_SERVER_TOO_BUSY:
        return true;
    default:
        return false;
    }
}

inline bool IsResourceShortage(const std::error_code& Code)
{
    // The standard library reports a thread that cannot start with this code.
    if (Code == std::make_error_code(std::errc::resource_unavailable_try_again)) return true;
    return Code.category() == std::system_category() && IsResourceShortage(static_cast<long>(Code.value()));
}

// Raises a shortage, so the caller does not take the failed call for a missing or empty value.
inline void ThrowIfShortage(long Code, const char* Operation)
{
    if (IsResourceShortage(Code)) throw std::system_error(static_cast<int>(Code), std::system_category(), Operation);
}

// Runs an operation and returns false when a shortage ended it. Other errors pass through. The
// caller keeps what it had before and tries again on its next occasion.
template <class TOperation>
bool TryWithResources(const TOperation& Operation)
{
    try {
        Operation();
        return true;
    } catch (const std::bad_alloc&) {
        return false;
    } catch (const std::system_error& Error) {
        if (!IsResourceShortage(Error.code())) throw;
        return false;
    }
}

} // namespace TaskMambler
