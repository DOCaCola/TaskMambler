#include "model/format.hpp"
#include "model/ui_text.hpp"
#include <cmath>
#include <span>
#include <string>

namespace TaskMambler {
namespace {

TScaledValue Scale(double Value, double Step, std::span<const std::wstring_view> Units)
{
    std::size_t Unit = 0;
    while (Value >= Step && Unit + 1 < Units.size()) {
        Value /= Step;
        ++Unit;
    }
    return {Value, Units[Unit]};
}

const std::array<std::wstring_view, 5> ByteUnits{UiText(IDS_BYTES), UiText(IDS_KB), UiText(IDS_MB), UiText(IDS_GB), UiText(IDS_TB)};
const std::array<std::wstring_view, 4> ByteRateUnits{UiText(IDS_BYTES_PER_SECOND), UiText(IDS_KB_S), UiText(IDS_MB_S), UiText(IDS_GB_S)};
const std::array<std::wstring_view, 4> BitRateUnits{UiText(IDS_BPS), UiText(IDS_KBPS), UiText(IDS_MBPS), UiText(IDS_GBPS)};

// The rate units with the largest raw value each one shows.
struct TRateUnit {
    double Largest, Factor;
    std::wstring_view Name;
};
const std::array<TRateUnit, 3> ByteRateUnitTable{
    {{999'999, 1e-3, UiText(IDS_KB_S)}, {999'999'999, 1e-6, UiText(IDS_MB_S)}, {999'999'999'999, 1e-9, UiText(IDS_GB_S)}}};
const std::array<TRateUnit, 3> BitRateUnitTable{
    {{999'999, 1e-3, UiText(IDS_KBPS)}, {999'999'999, 1e-6, UiText(IDS_MBPS)}, {999'999'999'999, 1e-9, UiText(IDS_GBPS)}}};

// The first unit whose largest value holds the rate. The application falls back to the first unit
// for a rate above all of them.
TUnitScale PickRateUnit(double PerSecond, std::span<const TRateUnit> Units)
{
    const auto Found = std::find_if(Units.begin(), Units.end(),
                                    [PerSecond](const TRateUnit& Unit) { return PerSecond <= Unit.Largest; });
    const auto& Unit = Found == Units.end() ? Units.front() : *Found;
    return {Unit.Factor, Unit.Name};
}

// Formats a number without digit grouping, with the user's decimal separator.
class TDecimalPunctuation final : public std::numpunct<wchar_t> {
public:
    explicit TDecimalPunctuation(wchar_t Point) : Point_(Point) {}

protected:
    wchar_t do_decimal_point() const override { return Point_; }
    std::string do_grouping() const override { return {}; }

private:
    wchar_t Point_;
};

} // namespace

// Writes into the buffer and drops what exceeds the capacity, as format_to_n does.
void TShortText::FormatPattern(const std::locale& Locale, std::wstring_view Pattern, std::wformat_args Arguments)
{
    class TCappedOutput {
    public:
        using difference_type = std::ptrdiff_t;
        TCappedOutput(TShortText& Text) : Text_(&Text) {}
        TCappedOutput& operator*() { return *this; }
        TCappedOutput& operator++() { return *this; }
        TCappedOutput operator++(int) { return *this; }
        TCappedOutput& operator=(wchar_t Character)
        {
            if (Text_->Size_ < Capacity) Text_->Buffer_[Text_->Size_++] = Character;
            return *this;
        }

    private:
        TShortText* Text_;
    };
    Size_ = 0;
    std::vformat_to(TCappedOutput(*this), Locale, Pattern, Arguments);
}

const std::locale& UserLocale()
{
    static const std::locale Locale("");
    return Locale;
}

const std::locale& DecimalLocale()
{
    static const std::locale Locale(
        UserLocale(), new TDecimalPunctuation(std::use_facet<std::numpunct<wchar_t>>(UserLocale()).decimal_point()));
    return Locale;
}

TScaledValue ScaleBytes(double Bytes)
{
    return Scale(Bytes, 1024, ByteUnits);
}

TScaledValue ScaleByteRate(double BytesPerSecond)
{
    return Scale(BytesPerSecond, 1000, ByteRateUnits);
}

TScaledValue ScaleBitRate(double BitsPerSecond)
{
    return Scale(BitsPerSecond, 1000, BitRateUnits);
}

void FormatScaled(TShortText& Text, TScaledValue Value)
{
    if (Value.Value < 100)
        Text.Format(L"{:.1Lf} {}", Value.Value, Value.Unit);
    else
        Text.Format(L"{:.0Lf} {}", Value.Value, Value.Unit);
}

void FormatUpTime(TShortText& Text, std::uint64_t Seconds)
{
    Text.Format(L"{}:{:02}:{:02}:{:02}", Seconds / 86400, Seconds / 3600 % 24, Seconds / 60 % 60, Seconds % 60);
}

TUnitScale ByteRateScale(double BytesPerSecond)
{
    return PickRateUnit(BytesPerSecond, ByteRateUnitTable);
}

TUnitScale BitRateScale(double BitsPerSecond)
{
    return PickRateUnit(BitsPerSecond, BitRateUnitTable);
}

TUnitScale SizeScale(double Bytes)
{
    constexpr double Mebibyte = 1 << 20;
    const double Mebibytes = std::round(Bytes / Mebibyte);
    if (Mebibytes < 1024) return {1 / Mebibyte, UiText(IDS_MB)};
    if (Mebibytes < 1024.0 * 1024) return {1 / (Mebibyte * 1024), UiText(IDS_GB)};
    if (Mebibytes < 1024.0 * 1024 * 1024) return {1 / (Mebibyte * 1024 * 1024), UiText(IDS_TB)};
    return {1 / (Mebibyte * 1024 * 1024 * 1024), UiText(IDS_PB)};
}

int RateDecimals(double Scaled)
{
    return Scaled >= 0.05 && Scaled < 100 ? 1 : 0;
}

int SizeDecimals(double Scaled, const TUnitScale& Unit)
{
    const double Minimum = Unit.Name == UiText(IDS_MB) ? 0.1 : 0;
    return Scaled > Minimum && Scaled < 100 ? 1 : 0;
}

double RoundForDisplay(double Value, int Decimals)
{
    const double Tenths = std::round(Value * 10) / 10;
    return Decimals == 0 ? std::floor(Tenths + 0.5) : Tenths;
}

void FormatNumber(TShortText& Text, double Value, int Decimals, std::wstring_view Unit)
{
    Text.FormatIn(DecimalLocale(), L"{:.{}Lf} {}", RoundForDisplay(Value, Decimals), Decimals, Unit);
}

void FormatByteRate(TShortText& Text, double BytesPerSecond)
{
    const auto Unit = ByteRateScale(BytesPerSecond);
    const double Scaled = BytesPerSecond * Unit.Factor;
    FormatNumber(Text, Scaled, RateDecimals(Scaled), Unit.Name);
}

void FormatBitRate(TShortText& Text, double BitsPerSecond)
{
    const auto Unit = BitRateScale(BitsPerSecond);
    const double Scaled = BitsPerSecond * Unit.Factor;
    FormatNumber(Text, Scaled, RateDecimals(Scaled), Unit.Name);
}

void FormatSize(TShortText& Text, double Bytes)
{
    const auto Unit = SizeScale(Bytes);
    const double Scaled = Bytes * Unit.Factor;
    FormatNumber(Text, Scaled, SizeDecimals(Scaled, Unit), Unit.Name);
}

void FormatSizePair(TShortText& Text, double Used, double Limit)
{
    const auto Unit = SizeScale(Limit);
    const double UsedScaled = Used * Unit.Factor, LimitScaled = Limit * Unit.Factor;
    const int Decimals = SizeDecimals(LimitScaled, Unit);
    const int UsedDecimals = UsedScaled < 1 ? 1 : Decimals;
    Text.FormatIn(DecimalLocale(), L"{:.{}Lf}/{:.{}Lf} {}", RoundForDisplay(UsedScaled, UsedDecimals), UsedDecimals,
                  RoundForDisplay(LimitScaled, Decimals), Decimals, Unit.Name);
}

} // namespace TaskMambler
