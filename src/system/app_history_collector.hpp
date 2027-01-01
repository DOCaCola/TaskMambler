#pragma once
#include "model/snapshot.hpp"
#include "system/handles.hpp"
#include "system/srum.hpp"
#include <array>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace TaskMambler {

// The usage history of the App history page. Subscriptions to SRUM's network, CPU and
// notification providers deliver the usage since the begin time per app identity, an executable
// path, a service name or a package. A collection resolves the identities to apps: services to
// their executables and packages to the packages of the immersive apps in the Start menu's app
// list, which also lists the installed apps without usage. Desktop programs are hidden unless
// Show history for all processes is checked. The collector is created and destroyed on the
// snapshot thread, in the multithreaded apartment, where SRUM delivers on COM worker threads.
class TAppHistoryCollector {
public:
    // Begin is a UTC FILETIME. The processor's maximum clock converts cycles into time.
    TAppHistoryCollector(const Srum::TLibrary& Library, bool Administrator, std::uint64_t Begin,
                         double MaximumMegahertz);

    std::uint64_t Begin() const;
    // Forgets the usage so far, so the history begins now. Returns the new begin.
    std::uint64_t Clear();
    // The rows of the usage so far. Returns the previous rows while no usage has arrived
    // and the history hasn't been cleared since.
    TSharedRows<TAppHistoryRow> Collect();

private:
    // The usage of one identity, in the units SRUM reports.
    struct TUsage {
        std::uint64_t Cycles = 0;
        std::uint64_t Network = 0, Metered = 0, NonMetered = 0;
        std::uint64_t TileUpdates = 0, Downloads = 0, Uploads = 0;
    };
    // Notification payloads that Explorer or a service host also received as network traffic,
    // which the application takes off their Network, Downloads and cost columns.
    struct TCorrection {
        std::uint64_t Bytes = 0, Metered = 0, NonMetered = 0;
    };
    class TSink final : public Srum::IRecordSink {
    public:
        TSink(TAppHistoryCollector& Owner, Srum::TProvider Provider) : Owner_(Owner), Provider_(Provider) {}
        void Receive(const Srum::TRecordSet& Records) noexcept override { Owner_.Receive(Provider_, Records); }

    private:
        TAppHistoryCollector& Owner_;
        Srum::TProvider Provider_;
    };
    // An identity resolved to the app whose row shows its usage.
    struct TApp {
        std::uint64_t Key;
        std::wstring Name;
        TAppHistoryKind Kind;
        std::wstring Target;
        TLogo Logo;
        // The lowercase file name of a desktop program, for the notification correction.
        std::wstring FileName;
        bool Hidden;
    };
    // An installed package of immersive apps in the app list: a package of one app as that app, a
    // package of several apps under the package's name with the logo its manifest names.
    struct TPackage {
        std::wstring Family, FullName, Name;
        TLogo Logo;
        // The only app's user model ID, empty for a package of several apps.
        std::wstring UserModelId;
    };

    void Receive(Srum::TProvider Provider, const Srum::TRecordSet& Records) noexcept;
    void Add(Srum::TProvider Provider, const Srum::TRecordSet& Records);
    bool Accepts(const Srum::TRecord& Record) const;
    const TApp& Resolve(const std::wstring& Identity);
    TApp ResolveProgram(std::wstring Path);
    TApp ResolvePackage(std::wstring_view Package) const;
    TApp PackageRow(const TPackage& Package) const;
    std::wstring DrivePath(std::wstring_view DevicePath) const;
    std::wstring ServiceImage(std::wstring_view Service) const;
    void ListPackages();

    double MaximumMegahertz_;
    std::vector<std::byte> UserSid_;
    std::array<std::vector<std::byte>, 5> ServiceSids_;
    // The NT device names of the drive letters, for example \Device\HarddiskVolume3 for C:.
    std::vector<std::pair<std::wstring, std::wstring>> Devices_;
    TServiceHandle ServiceManager_;
    std::vector<TPackage> Packages_;
    // By identity: the provider's identity type as a digit followed by the identity.
    std::unordered_map<std::wstring, TApp> Apps_;
    TSharedRows<TAppHistoryRow> Latest_;
    // The value of Generation_ that Latest_ was built from.
    std::uint64_t LatestGeneration_ = 0;

    // Shared with the COM worker threads that deliver the records.
    mutable std::mutex Mutex_;
    std::uint64_t Begin_;
    std::unordered_map<std::wstring, TUsage> Usage_;
    TCorrection ExplorerCorrection_, ServiceHostCorrection_;
    // Counts the changes to the usage, starting above LatestGeneration_ so the first
    // collection builds the rows.
    std::uint64_t Generation_ = 1;

    std::array<TSink, 3> Sinks_;
    // Last, so they are unregistered before the members their deliveries use are destroyed.
    std::array<std::optional<Srum::TSubscription>, 3> Subscriptions_;
};

// The default begin of the usage history: the stored begin, otherwise the time Windows was
// installed, but at most 30 days ago. A UTC FILETIME.
std::uint64_t AppHistoryBegin(std::optional<std::uint64_t> Stored);

} // namespace TaskMambler
