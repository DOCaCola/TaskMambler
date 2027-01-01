#pragma once
#include "system/handles.hpp"

namespace TaskMambler {

// Gives the calling thread the rights that the user's account has without elevation. An elevated
// process uses it for files in folders the user can change, where a redirected folder could
// otherwise turn a write into one the user is not allowed to make.
class TStandardUserAccess {
public:
    TStandardUserAccess();
    TStandardUserAccess(const TStandardUserAccess&) = delete;
    TStandardUserAccess& operator=(const TStandardUserAccess&) = delete;
    ~TStandardUserAccess();
};

} // namespace TaskMambler
