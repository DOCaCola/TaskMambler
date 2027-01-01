#pragma once
#include <dcl/accessibility.hpp>
#include <dcl/windows_accessibility.hpp>
#include <functional>
#include <string>
#include <vector>

namespace TaskMambler {

// Gives a part of a control the screen bounds of a client rectangle, clipped to Clip, as UI
// Automation expects them. A part outside Clip or in a hidden window stays offscreen with
// empty bounds.
void SetClientBounds(Dcl::TAccessibleSnapshot& Snapshot, HWND Window, RECT Bounds, const RECT& Clip);

// The accessibility peer of a custom control that paints a few read-only elements, such as
// the texts of a caption bar or the segments of a bar: a pane whose children the control
// describes by index.
class TPartListPeer final : public Dcl::TWinControlAccessiblePeer {
public:
    // Sets the role, name and value of the part at an index and returns its client bounds.
    using TDescribe = std::function<RECT(std::size_t Index, Dcl::TAccessibleSnapshot& Snapshot)>;
    // The patterns of the part at an index.
    using TPatterns = std::function<Dcl::TAccessiblePatternSet(std::size_t Index)>;

    // Link is the control's pointer to its peer, which the peer sets and clears when it goes.
    TPartListPeer(Dcl::TWinControl& Control, TPartListPeer*& Link, std::size_t Count, TDescribe Describe,
                  TPatterns Patterns);
    ~TPartListPeer() override;

    // Announces a new structure when the count changed, with elements of their own for added
    // parts, and changed names or values otherwise.
    void Update(std::size_t Count);

    Dcl::TAccessiblePatternSet GetPatterns(Dcl::TAccessiblePartId Part) const override;
    Dcl::TAccessibleSnapshot ReadState(Dcl::TAccessiblePartId Part) const override;
    std::vector<Dcl::TAccessibleReference> Children(Dcl::TAccessiblePartId Part) const override;
    std::optional<Dcl::TAccessibleReference> Parent(Dcl::TAccessiblePartId Part) const override;

private:
    // The part's index in Parts_.
    std::size_t IndexOf(Dcl::TAccessiblePartId Part) const;

    Dcl::TWinControl& Control_;
    TPartListPeer*& Link_;
    TDescribe Describe_;
    TPatterns Patterns_;
    std::vector<Dcl::TAccessiblePartId> Parts_;
};

} // namespace TaskMambler
