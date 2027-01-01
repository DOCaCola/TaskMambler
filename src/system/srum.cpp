#include "system/srum.hpp"
#include "system/handles.hpp"

namespace TaskMambler::Srum {
namespace {

template <class T>
T Export(HMODULE Module, const char* Name)
{
    const auto Address = GetProcAddress(Module, Name);
    if (!Address) ThrowLastError(Name);
    return reinterpret_cast<T>(Address);
}

} // namespace

std::optional<std::uint64_t> Number(const TRecord& Record, std::uint16_t Id)
{
    for (std::uint16_t Index = 0; Index < Record.FieldCount; ++Index) {
        const auto& Field = Record.Fields[Index];
        if (Field.Id != Id) continue;
        if (Field.Type == 0) return Field.Value.U32;
        if (Field.Type == 1) return Field.Value.U64;
        return std::nullopt;
    }
    return std::nullopt;
}

TLibrary::TLibrary() : Module_(LoadLibraryExW(L"srumapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
{
    if (!Module_) ThrowLastError("srumapi.dll");
    Register_ = Export<TRegister>(Module_, "SruRegisterRealTimeStats");
    Unregister_ = Export<TUnregister>(Module_, "SruUnregisterRealTimeStats");
    Free_ = Export<TFree>(Module_, "SruFreeRecordSet");
}

TLibrary::~TLibrary()
{
    FreeLibrary(Module_);
}

TSubscription::TSubscription(const TLibrary& Library, TProvider Provider, const FILETIME& StartUtc, DWORD Flags,
                             IRecordSink& Sink)
    : Library_(Library)
{
    SYSTEMTIME Start{};
    if (!FileTimeToSystemTime(&StartUtc, &Start)) ThrowLastError("FileTimeToSystemTime");
    TRecordSet* Initial = nullptr;
    const auto Status = Library_.Register_(Provider, &Start, Flags, &Sink, &TSubscription::Deliver, &Registration_,
                                           &Initial);
    if (Status != ERROR_SUCCESS)
        throw std::system_error(static_cast<int>(Status), std::system_category(), "SruRegisterRealTimeStats");
    if (Initial) {
        Sink.Receive(*Initial);
        Library_.Free_(Initial);
    }
}

TSubscription::~TSubscription()
{
    Library_.Unregister_(Registration_);
}

void CALLBACK TSubscription::Deliver(void* Context, TRecordSet* Records)
{
    static_cast<IRecordSink*>(Context)->Receive(Records ? *Records : TRecordSet{});
}

} // namespace TaskMambler::Srum
