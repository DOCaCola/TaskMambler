#pragma once
#include <windows.h>
#include <cstddef>
#include <memory>

namespace TaskMambler {

// Scratch space for a Windows query that rewrites the entire result on retry.
class TQueryBuffer {
public:
    std::byte* Data() const { return Data_.get(); }
    ULONG Capacity() const { return Capacity_; }

    bool TryGrow(ULONG Size)
    {
        const auto Heap = GetProcessHeap();
        if (!Data_ || !HeapReAlloc(Heap, HEAP_REALLOC_IN_PLACE_ONLY, Data_.get(), Size)) {
            // Discard the incomplete result before requesting its replacement.
            // If that fails, the next sizing query needs a null pointer and zero length.
            Data_.reset();
            Capacity_ = 0;
            Data_.reset(static_cast<std::byte*>(HeapAlloc(Heap, 0, Size)));
            if (!Data_) return false;
        }
        Capacity_ = Size;
        return true;
    }

private:
    struct TDeleter {
        void operator()(std::byte* Data) const noexcept { HeapFree(GetProcessHeap(), 0, Data); }
    };
    std::unique_ptr<std::byte, TDeleter> Data_;
    ULONG Capacity_ = 0;
};

} // namespace TaskMambler
