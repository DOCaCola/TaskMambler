#pragma once
#include <windows.h>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>

// The private real-time statistics API of the System Resource Usage Monitor in srumapi.dll, which
// the application reads per-process network traffic and App history from. The record layout is
// the x64 layout used by this collector.
namespace TaskMambler::Srum {

enum class TProvider : std::int32_t { Network = 0, Cpu = 1, Notifications = 2 };

// Registration scopes, mutually exclusive, and the asynchronous initial delivery.
inline constexpr DWORD CallerScope = 0x1;
inline constexpr DWORD AllUsersScope = 0x2;
inline constexpr DWORD AsynchronousStart = 0x100;

struct TField {
    std::uint16_t Id;
    std::uint16_t Padding;
    std::uint32_t Type; // 0 32-bit, 1 64-bit integer, 2 text, 3 blob
    union {
        std::uint32_t U32;
        std::uint64_t U64;
        const wchar_t* Text;
    } Value;
    std::uint64_t Extra;
};

struct TRecord {
    SYSTEMTIME TimestampUtc;
    std::uint32_t IdentityType; // 0 executable path, 1 service name, 2 package full name
    std::uint32_t Padding0;
    const wchar_t* Identity;
    std::uint64_t SidSize;
    PSID Sid;
    std::uint16_t FieldCount;
    std::uint8_t Padding1[6];
    const TField* Fields;
};

struct TRecordSet {
    std::uint32_t RecordCount;
    std::uint32_t Padding;
    const TRecord* Records;
};

static_assert(sizeof(TField) == 24);
static_assert(sizeof(TRecord) == 64);
static_assert(sizeof(TRecordSet) == 16);

// An integer field of a record, if the record has it.
std::optional<std::uint64_t> Number(const TRecord& Record, std::uint16_t Id);

// Receives the records of a subscription on a COM worker thread. The records are borrowed
// for the call. A delivery without records still counts as a delivery.
class IRecordSink {
public:
    virtual void Receive(const TRecordSet& Records) noexcept = 0;

protected:
    ~IRecordSink() = default;
};

// srumapi.dll and its exports, loaded for the lifetime of the object.
class TLibrary {
public:
    TLibrary();
    TLibrary(const TLibrary&) = delete;
    TLibrary& operator=(const TLibrary&) = delete;
    ~TLibrary();

private:
    friend class TSubscription;
    using TCallback = void(CALLBACK*)(void* Context, TRecordSet* Records);
    using TRegister = DWORD(WINAPI*)(TProvider, SYSTEMTIME*, DWORD, void*, TCallback, void**, TRecordSet**);
    using TUnregister = void(WINAPI*)(void*);
    using TFree = void(WINAPI*)(TRecordSet*);

    HMODULE Module_;
    TRegister Register_;
    TUnregister Unregister_;
    TFree Free_;
};

// A real-time subscription from a start time on. A synchronous registration delivers the
// records since the start time to the sink before the constructor returns. The thread that
// creates the subscription must be in the multithreaded apartment, where the records
// arrive on COM worker threads, and must destroy it before it leaves the apartment.
class TSubscription {
public:
    TSubscription(const TLibrary& Library, TProvider Provider, const FILETIME& StartUtc, DWORD Flags,
                  IRecordSink& Sink);
    TSubscription(const TSubscription&) = delete;
    TSubscription& operator=(const TSubscription&) = delete;
    ~TSubscription();

private:
    static void CALLBACK Deliver(void* Context, TRecordSet* Records);

    const TLibrary& Library_;
    void* Registration_ = nullptr;
};

} // namespace TaskMambler::Srum
