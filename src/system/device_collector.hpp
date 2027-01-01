#pragma once
#include "model/snapshot.hpp"
#include "system/handles.hpp"
#include "system/query_buffer.hpp"
#include <winioctl.h>
#include <cfgmgr32.h>
#include <setupapi.h>
#include <atomic>
#include <cstdint>
#include <memory>
#include <type_traits>
#include <vector>

namespace TaskMambler {

struct TDeviceSetCloser {
    void operator()(HDEVINFO Set) const noexcept { SetupDiDestroyDeviceInfoList(Set); }
};
// A device information set of SetupDiGetClassDevs.
using TDeviceSet = std::unique_ptr<std::remove_pointer_t<HDEVINFO>, TDeviceSetCloser>;

// Collects the disks of the Performance page: one IOCTL_DISK_PERFORMANCE per disk and collection,
// on handles that stay open. The disks and their volumes are enumerated again when a disk or
// volume arrives or leaves.
class TDiskCollector {
public:
    TDiskCollector();
    TDiskCollector(const TDiskCollector&) = delete;
    TDiskCollector& operator=(const TDiskCollector&) = delete;

    void Collect(std::vector<TDiskSample>& Disks);
    // Called by the device notification on a thread of its own.
    void MarkChanged() { Changed_ = true; }

private:
    struct TDisk {
        std::uint32_t Number;
        TUniqueHandle Handle;
        TDiskSample Sample;
        DISK_PERFORMANCE Previous;
        bool Measured;
    };

    struct TNotificationCloser {
        void operator()(HCMNOTIFICATION Notification) const noexcept { CM_Unregister_Notification(Notification); }
    };
    using TNotification = std::unique_ptr<std::remove_pointer_t<HCMNOTIFICATION>, TNotificationCloser>;

    void Enumerate();

    std::vector<TDisk> Disks_;
    std::atomic<bool> Changed_{true};
    // Last, so they end before the members their callback uses are destroyed.
    TNotification DiskNotification_, VolumeNotification_;
};

// Collects the network adapters of the Performance page. The adapters and their addresses are
// enumerated again when an address changes. Each collection reads the counters of each adapter.
class TAdapterCollector {
public:
    TAdapterCollector();
    TAdapterCollector(const TAdapterCollector&) = delete;
    TAdapterCollector& operator=(const TAdapterCollector&) = delete;

    void Collect(std::vector<TAdapterSample>& Adapters);
    // Called by the address notification on a thread of its own.
    void MarkChanged() { Changed_ = true; }

private:
    struct TAdapter {
        std::uint64_t Luid; // NET_LUID
        TAdapterSample Sample;
        std::uint64_t InOctets, OutOctets;
        std::uint64_t Tick;
        bool Measured;
    };

    struct TNotificationCloser {
        void operator()(HANDLE Notification) const noexcept;
    };

    bool TryEnumerate();

    std::vector<TAdapter> Adapters_;
    TQueryBuffer Addresses_;
    std::atomic<bool> Changed_{true};
    // Last, so it ends before the members its callback uses are destroyed.
    std::unique_ptr<std::remove_pointer_t<HANDLE>, TNotificationCloser> Notification_;
};

} // namespace TaskMambler
