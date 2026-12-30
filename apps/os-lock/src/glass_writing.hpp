// Writing made of glass, from the SDK's own parts. Every glyph is taken apart into the largest circles that fit into it (its
// medial axis), so that their union is the glyph again, and GlassGroupView melts them into one piece of Clear glass.
#pragma once

#include "UiUi/Text/Font/Font.h"
#include "UiUi/Views/View/View.h"

#include <memory>
#include <string>
#include <vector>

namespace uiui::detail::glass {
class GlassGroupView;
}

namespace os_lock {

struct Disc {
    double x = 0, y = 0, r = 0;
};

// In points, set as a Label of this font and size sets it. The one traced last is kept: every screen shows the same time.
std::shared_ptr<const std::vector<Disc>> traceWriting(const std::string &text, const uiui::Font &font, ipr::Size size);

// Clear glass in light and in dark alike. What is behind stays sharp in the middle of a stroke and is bent in a narrow band
// along its edges, where one line of light runs all the way round. It draws only when it is given other shapes.
class GlassWriting final : public uiui::View {
public:
    GlassWriting();
    ~GlassWriting() override;
    void assemble();
    void setDiscs(std::shared_ptr<const std::vector<Disc>> discs);

protected:
    void layoutSubviews() override;
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override;

private:
    class Rim;
    void updateMaterial();

    std::shared_ptr<uiui::detail::glass::GlassGroupView> body_;
    std::shared_ptr<Rim> rim_;
    std::shared_ptr<const std::vector<Disc>> discs_;
    double stroke_ = 0;
};

} // namespace os_lock
