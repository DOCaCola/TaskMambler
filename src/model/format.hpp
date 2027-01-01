#pragma once
#include "model/ui_text.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <locale>
#include <string_view>

namespace TaskMambler {

// The user's locale. The application writes decimal numbers with its decimal separator and digit
// grouping, which format patterns request with the L option, for example {:.1Lf}.
const std::locale& UserLocale();
// The user's decimal separator without digit grouping (GetNumberFormatW without grouping).
const std::locale& DecimalLocale();

// Text in a fixed buffer. Refreshes and painting format into it without heap memory.
// Longer text is cut at the capacity.
class TShortText {
public:
    static constexpr std::size_t Capacity = 96;

    template <class... TArguments>
    void Format(std::wformat_string<TArguments...> Pattern, TArguments&&... Arguments)
    {
        FormatIn(UserLocale(), Pattern, std::forward<TArguments>(Arguments)...);
    }
    // Formats with the given locale for the L option.
    template <class... TArguments>
    void FormatIn(const std::locale& Locale, std::wformat_string<TArguments...> Pattern, TArguments&&... Arguments)
    {
        const auto Result =
            std::format_to_n(Buffer_.data(), Capacity, Locale, Pattern, std::forward<TArguments>(Arguments)...);
        Size_ = std::min(static_cast<std::size_t>(Result.size), Capacity);
    }
    // Formats a text of the string table used as a pattern, for example "{:.2Lf} GHz".
    template <class... TArguments>
    void FormatText(unsigned Id, const TArguments&... Arguments)
    {
        FormatTextIn(UserLocale(), Id, Arguments...);
    }
    // Formats a text of the string table with the given locale for the L option.
    template <class... TArguments>
    void FormatTextIn(const std::locale& Locale, unsigned Id, const TArguments&... Arguments)
    {
        FormatPattern(Locale, UiText(Id), std::make_wformat_args(Arguments...));
    }
    void Assign(std::wstring_view Text) { Format(L"{}", Text); }
    std::wstring_view View() const { return {Buffer_.data(), Size_}; }
    bool operator==(const TShortText& Other) const { return View() == Other.View(); }

private:
    void FormatPattern(const std::locale& Locale, std::wstring_view Pattern, std::wformat_args Arguments);

    std::array<wchar_t, Capacity> Buffer_{};
    std::size_t Size_ = 0;
};

// A value scaled to a readable unit, for example 1.5 and "MB".
struct TScaledValue {
    double Value;
    std::wstring_view Unit;
};

// Binary multiples with the unit names Windows uses for memory: B, KB, MB, GB, TB.
TScaledValue ScaleBytes(double Bytes);
// Decimal multiples for transfer rates: B/s, KB/s, MB/s, GB/s.
TScaledValue ScaleByteRate(double BytesPerSecond);
// Decimal multiples for network rates: bps, Kbps, Mbps, Gbps.
TScaledValue ScaleBitRate(double BitsPerSecond);

// Formats a scaled value with one decimal below 100 and none above, for example
// "7.6 GB" or "250 Mbps".
void FormatScaled(TShortText& Text, TScaledValue Value);
// Formats up time as days:hours:minutes:seconds, for example "3:04:17:09".
void FormatUpTime(TShortText& Text, std::uint64_t Seconds);

// A unit of the Performance page's figures and the factor from the raw value to it.
struct TUnitScale {
    double Factor;
    std::wstring_view Name;
};

// The rate units on the Performance page: decimal steps from KB/s or Kbps on, chosen by the raw
// value with the ceilings 999,999, 999,999,999 and 999,999,999,999.
TUnitScale ByteRateScale(double BytesPerSecond);
TUnitScale BitRateScale(double BitsPerSecond);
// The memory and storage units: binary steps from MB on, chosen by the amount rounded to whole
// MB.
TUnitScale SizeScale(double Bytes);
// Rates show one decimal from 0.05 to below 100 in their unit.
int RateDecimals(double Scaled);
// Sizes show one decimal below 100 in their unit, in MB only above 0.1.
int SizeDecimals(double Scaled, const TUnitScale& Unit);

// First print the value with one decimal, and GetNumberFormatW rounds that text half up to the
// shown decimals. So 366.46 becomes 366.5 and then 367 with no decimals.
double RoundForDisplay(double Value, int Decimals);
// Writes "number unit" with the given decimals in the DecimalLocale, rounded by
// RoundForDisplay.
void FormatNumber(TShortText& Text, double Value, int Decimals, std::wstring_view Unit);
void FormatByteRate(TShortText& Text, double BytesPerSecond);
void FormatBitRate(TShortText& Text, double BitsPerSecond);
void FormatSize(TShortText& Text, double Bytes);
// Writes "used/limit unit" in the unit and with the decimals of the limit for committed and GPU
// memory. A used amount below 1 in that unit shows one decimal.
void FormatSizePair(TShortText& Text, double Used, double Limit);

} // namespace TaskMambler
