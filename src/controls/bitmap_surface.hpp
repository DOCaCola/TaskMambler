#pragma once
#include <windows.h>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <system_error>
#include <type_traits>

namespace TaskMambler {

struct TGdiObjectDeleter {
    void operator()(HGDIOBJ Object) const noexcept { DeleteObject(Object); }
};
template<class T>
using TGdiObject = std::unique_ptr<std::remove_pointer_t<T>, TGdiObjectDeleter>;

// A square, top-down 32-bit bitmap selected into its own memory DC.
class TBitmapSurface {
public:
    TBitmapSurface(HDC Target, int Size) : Dc_(CreateCompatibleDC(Target))
    {
        if (!Dc_) throw std::runtime_error("Cannot create the drawing context.");
        BITMAPINFO Info{};
        Info.bmiHeader = {sizeof(BITMAPINFOHEADER), Size, -Size, 1, 32, BI_RGB};
        Bitmap_.reset(CreateDIBSection(Dc_.get(), &Info, DIB_RGB_COLORS, &Bits_, nullptr, 0));
        if (!Bitmap_) throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "CreateDIBSection");
        if (!SelectObject(Dc_.get(), Bitmap_.get())) throw std::runtime_error("Cannot select the drawing bitmap.");
    }

    TBitmapSurface(const TBitmapSurface&) = delete;
    TBitmapSurface& operator=(const TBitmapSurface&) = delete;

    HDC Dc() const noexcept { return Dc_.get(); }
    std::uint32_t* Pixels() const noexcept { return static_cast<std::uint32_t*>(Bits_); }

private:
    struct TDcDeleter {
        void operator()(HDC Dc) const noexcept { DeleteDC(Dc); }
    };

    // Destroy the DC first so the bitmap is no longer selected when deleted.
    TGdiObject<HBITMAP> Bitmap_;
    std::unique_ptr<std::remove_pointer_t<HDC>, TDcDeleter> Dc_;
    void* Bits_ = nullptr;
};

} // namespace TaskMambler
