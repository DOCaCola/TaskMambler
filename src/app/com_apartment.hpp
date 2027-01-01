#pragma once
#include <windows.h>
#include <objbase.h>
#include <system_error>

namespace TaskMambler {

// A single-threaded COM apartment for the calling thread, which the Shell's icon lookups need.
class TComApartment {
public:
    TComApartment()
    {
        const auto Result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (FAILED(Result)) throw std::system_error(Result, std::system_category(), "COM cannot be initialized");
    }
    TComApartment(const TComApartment&) = delete;
    TComApartment& operator=(const TComApartment&) = delete;
    ~TComApartment() { CoUninitialize(); }
};

} // namespace TaskMambler
