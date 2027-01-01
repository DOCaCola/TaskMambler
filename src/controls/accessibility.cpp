#include "controls/accessibility.hpp"
#include <algorithm>

namespace TaskMambler {

void SetClientBounds(Dcl::TAccessibleSnapshot& Snapshot, HWND Window, RECT Bounds, const RECT& Clip)
{
    Snapshot.Visible = true;
    Snapshot.Enabled = IsWindowEnabled(Window) != FALSE;
    if (!IntersectRect(&Bounds, &Bounds, &Clip) || !IsWindowVisible(Window)) return;
    MapWindowPoints(Window, nullptr, reinterpret_cast<POINT*>(&Bounds), 2);
    Snapshot.Offscreen = false;
    Snapshot.Bounds = {static_cast<double>(Bounds.left), static_cast<double>(Bounds.top),
                       static_cast<double>(Bounds.right - Bounds.left), static_cast<double>(Bounds.bottom - Bounds.top)};
}

TPartListPeer::TPartListPeer(Dcl::TWinControl& Control, TPartListPeer*& Link, std::size_t Count, TDescribe Describe,
                             TPatterns Patterns)
    : TWinControlAccessiblePeer(Control, Dcl::TAccessibleRole::Pane, false, false), Control_(Control), Link_(Link),
      Describe_(std::move(Describe)), Patterns_(std::move(Patterns))
{
    while (Parts_.size() < Count) Parts_.push_back(NewPartId());
    Link_ = this;
}

TPartListPeer::~TPartListPeer()
{
    Link_ = nullptr;
}

void TPartListPeer::Update(std::size_t Count)
{
    if (Count == Parts_.size()) {
        const Dcl::TAccessibleChange Change{0, Dcl::TAccessibleChangeKind::Properties};
        PublishChanges(std::span(&Change, 1));
        return;
    }
    while (Parts_.size() < Count) Parts_.push_back(NewPartId());
    Parts_.resize(Count);
    const Dcl::TAccessibleChange Change{0, Dcl::TAccessibleChangeKind::Structure};
    PublishChanges(std::span(&Change, 1));
}

std::size_t TPartListPeer::IndexOf(Dcl::TAccessiblePartId Part) const
{
    return static_cast<std::size_t>(std::ranges::find(Parts_, Part) - Parts_.begin());
}

Dcl::TAccessiblePatternSet TPartListPeer::GetPatterns(Dcl::TAccessiblePartId Part) const
{
    if (Part == 0) return TWinControlAccessiblePeer::GetPatterns(0);
    return Patterns_(IndexOf(Part));
}

Dcl::TAccessibleSnapshot TPartListPeer::ReadState(Dcl::TAccessiblePartId Part) const
{
    if (Part == 0) return TWinControlAccessiblePeer::ReadState(0);
    Dcl::TAccessibleSnapshot Snapshot;
    const auto Bounds = Describe_(IndexOf(Part), Snapshot);
    RECT Client{};
    GetClientRect(Control_.GetHandle(), &Client);
    SetClientBounds(Snapshot, Control_.GetHandle(), Bounds, Client);
    return Snapshot;
}

std::vector<Dcl::TAccessibleReference> TPartListPeer::Children(Dcl::TAccessiblePartId Part) const
{
    if (Part != 0) return {};
    auto Result = TWinControlAccessiblePeer::Children(0);
    for (const auto Child : Parts_) Result.push_back({Dcl::TComponentRef<Dcl::TComponent>(Control_), Child});
    return Result;
}

std::optional<Dcl::TAccessibleReference> TPartListPeer::Parent(Dcl::TAccessiblePartId Part) const
{
    if (Part == 0) return TWinControlAccessiblePeer::Parent(0);
    return Dcl::TAccessibleReference{Dcl::TComponentRef<Dcl::TComponent>(Control_), 0};
}

} // namespace TaskMambler
