// The VR menu in the TimeSplitters 2 VR "Glass" look: a rail of pages on the left, the page's rows in
// cards (a heading row starts a card), each value changed in its row - pill toggles, segmented choices
// (a stepper when they do not fit), sliders for numbers - buttons for actions, the footer's control
// hints. Its sizes follow the TimeSplitters 2 VR menu's 720-unit design (the window 672 units high), scaled to the canvas.
#include "oot3d_menu_presentation.h"

#include "oot3d_menu_font.h"
#include "oot3d_ui/ui_contract_types.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace Oot3dNativeGame::Menu {
namespace {

using oot3d::ui::UiColor;
using oot3d::ui::UiPrimitive;
using oot3d::ui::UiRect;
using oot3d::ui::UiVertex;

constexpr std::uint32_t kPanel = 0x121821, kPanelEdge = 0x2A3544, kRail = 0x0D1219, kRailEdge = 0x222C39;
constexpr std::uint32_t kCard = 0x18202B, kCardEdge = 0x253141, kSeparator = 0x222D3B, kWell = 0x0F151D;
constexpr std::uint32_t kButton = 0x16202B, kButtonEdge = 0x2E3B4C, kText = 0xE8EDF2, kText2 = 0xC7D0DB;
constexpr std::uint32_t kDim = 0x8B96A5, kCyan = 0x4CC3FF, kCyanText = 0x04121C, kValue = 0xA5E2FF;
constexpr std::uint32_t kFocus = 0x1F2C3B, kOff = 0x2A3544, kError = 0xFF7A7A, kSuccess = 0x7CE3A1;

// Layers, back to front
enum : std::uint32_t {
    kLWindowEdge = 0, kLWindow, kLRail, kLRailItem, kLCardEdge, kLCard, kLSeparator, kLFocusEdge, kLFocus,
    kLControl, kLControlPart, kLKnobEdge, kLKnob, kLText,
    kLModalShade = 20, kLModalEdge, kLModal, kLModalButton, kLModalText,
};

UiColor Hex(std::uint32_t rgb, float alpha = 1.0F) {
    return {static_cast<float>((rgb >> 16) & 255U) / 255.0F, static_cast<float>((rgb >> 8) & 255U) / 255.0F,
            static_cast<float>(rgb & 255U) / 255.0F, alpha};
}

// The design's units on the canvas: x and y from the window's corner
struct Space {
    float X0 = 0.0F, Y0 = 0.0F, K = 1.0F;
    float W = 720.0F;   // The window's width in design units
    float Alpha = 1.0F; // A disabled row's parts
    [[nodiscard]] float X(float v) const noexcept { return X0 + v * K; }
    [[nodiscard]] float Y(float v) const noexcept { return Y0 + v * K; }
    [[nodiscard]] float S(float v) const noexcept { return v * K; }
    [[nodiscard]] Rect R(float x, float y, float w, float h) const noexcept { return {X(x), Y(y), S(w), S(h)}; }
};

void Fill(std::vector<UiPrimitive>& out, float x, float y, float w, float h, const UiColor& color, std::uint32_t layer) {
    if (w <= 0.0F || h <= 0.0F || color.alpha <= 0.0F) return;
    UiPrimitive p;
    p.subsystem = oot3d::ui::UiSubsystem::GameplayHud;
    p.role = oot3d::ui::UiPrimitiveRole::PauseBackground;
    p.destination = {x, y, w, h};
    p.color = color;
    p.layer = layer;
    out.push_back(std::move(p));
}

// One corner's arc as a fan of triangles (each a quad with its last corner repeated)
void Arc(std::vector<UiPrimitive>& out, float cx, float cy, float r, float from, const UiColor& color, std::uint32_t layer) {
    constexpr int kSegments = 6;
    constexpr float kQuarter = 1.5707963F;
    for (int i = 0; i < kSegments; ++i) {
        const float a0 = from + kQuarter * static_cast<float>(i) / kSegments;
        const float a1 = from + kQuarter * static_cast<float>(i + 1) / kSegments;
        const UiVertex c{cx, cy, 0.0F, 0.0F}, p0{cx + r * std::cos(a0), cy + r * std::sin(a0), 0.0F, 0.0F},
            p1{cx + r * std::cos(a1), cy + r * std::sin(a1), 0.0F, 0.0F};
        UiPrimitive p;
        p.subsystem = oot3d::ui::UiSubsystem::GameplayHud;
        p.role = oot3d::ui::UiPrimitiveRole::PauseBackground;
        p.destination = {cx - r, cy - r, 2.0F * r, 2.0F * r};
        p.color = color;
        p.layer = layer;
        p.corners = std::array<UiVertex, 4>{c, p0, p1, p1};
        out.push_back(std::move(p));
    }
}

// A rounded rectangle in canvas units (`squareRight`: its right corners square)
void Round(std::vector<UiPrimitive>& out, float x, float y, float w, float h, float r, const UiColor& color,
           std::uint32_t layer, bool squareRight = false) {
    if (w <= 0.0F || h <= 0.0F || color.alpha <= 0.0F) return;
    r = std::max(0.0F, std::min({r, w * 0.5F, h * 0.5F}));
    if (r < 0.05F) {
        Fill(out, x, y, w, h, color, layer);
        return;
    }
    constexpr float kPi = 3.14159265F;
    if (squareRight) {
        Fill(out, x + r, y, w - r, h, color, layer);
        Fill(out, x, y + r, r, h - 2.0F * r, color, layer);
        Arc(out, x + r, y + r, r, kPi, color, layer);
        Arc(out, x + r, y + h - r, r, 0.5F * kPi, color, layer);
        return;
    }
    Fill(out, x + r, y, w - 2.0F * r, h, color, layer);
    Fill(out, x, y + r, r, h - 2.0F * r, color, layer);
    Fill(out, x + w - r, y + r, r, h - 2.0F * r, color, layer);
    Arc(out, x + r, y + r, r, kPi, color, layer);
    Arc(out, x + w - r, y + r, r, 1.5F * kPi, color, layer);
    Arc(out, x + w - r, y + h - r, r, 0.0F, color, layer);
    Arc(out, x + r, y + h - r, r, 0.5F * kPi, color, layer);
}

// The same in design units, with an edge `edge` units wide in `edgeColor` (drawn a layer below)
void Box(std::vector<UiPrimitive>& out, const Space& s, float x, float y, float w, float h, float r, std::uint32_t fill,
         float fillAlpha, std::uint32_t layer, std::uint32_t edgeColor = 0, float edge = 0.0F, float edgeAlpha = 1.0F) {
    if (edge > 0.0F) {
        Round(out, s.X(x), s.Y(y), s.S(w), s.S(h), s.S(r), Hex(edgeColor, edgeAlpha * s.Alpha), layer - 1);
        Round(out, s.X(x + edge), s.Y(y + edge), s.S(w - 2.0F * edge), s.S(h - 2.0F * edge), s.S(std::max(0.0F, r - edge)),
              Hex(fill, fillAlpha * s.Alpha), layer);
    } else {
        Round(out, s.X(x), s.Y(y), s.S(w), s.S(h), s.S(r), Hex(fill, fillAlpha * s.Alpha), layer);
    }
}

void Circle(std::vector<UiPrimitive>& out, const Space& s, float cx, float cy, float r, std::uint32_t color, std::uint32_t layer) {
    Round(out, s.X(cx - r), s.Y(cy - r), s.S(2.0F * r), s.S(2.0F * r), s.S(r), Hex(color, s.Alpha), layer);
}

// Text in design units: `mid` the line's middle
float Text(std::vector<UiPrimitive>& out, const Space& s, FontStyle font, float size, std::uint32_t color, TextAlign align,
           float x, float mid, const std::string& text, std::uint32_t layer = kLText, bool upper = false, float alpha = 1.0F) {
    TextStyle style{font, s.S(size), Hex(color, alpha * s.Alpha), align, upper, layer};
    return AppendText(out, style, s.X(x), s.Y(mid) + s.S(size) * 0.36F, text) / s.K;
}

float Measure(const Space& s, FontStyle font, float size, const std::string& text, bool upper = false) {
    return MeasureText(font, s.S(size), text, upper) / s.K;
}

constexpr float kRowHeight = 46.0F, kCardPad = 6.0F, kHeadingHeight = 25.0F, kCardGap = 14.0F;
constexpr float kAreaTop = 74.0F, kAreaBottom = 622.0F;

struct Placed {
    std::size_t First = 0, Last = 0; // Rows [First, Last) of one line (several when buttons share it)
    float Y = 0.0F;                  // The line's top (the heading's for a heading)
    bool Heading = false;
};

// The page's rows laid out from `first`: headings, card lines (consecutive actions share one line, up
// to three), the cards' tops and bottoms
struct Laid {
    std::vector<Placed> Lines;
    std::vector<std::pair<float, float>> Cards; // Top, bottom
    std::size_t End = 0;                        // The first row not laid out (it does not fit)
};

Laid Lay(const std::vector<Row>& rows, std::size_t first, float top, float bottom) {
    Laid laid;
    float y = top;
    bool inCard = false;
    float cardTop = 0.0F;
    const auto closeCard = [&] {
        if (!inCard) return;
        laid.Cards.emplace_back(cardTop, y + kCardPad);
        y += kCardPad + kCardGap;
        inCard = false;
    };
    std::size_t index = first;
    while (index < rows.size()) {
        const Row& row = rows[index];
        if (row.Kind == RowKind::Heading) {
            closeCard();
            // An empty heading only starts a new card
            const float headingHeight = row.Key.empty() ? 0.0F : kHeadingHeight;
            if (y + headingHeight + 2.0F * kCardPad + kRowHeight > bottom) break;
            laid.Lines.push_back({index, index + 1, y, true});
            y += headingHeight;
            ++index;
            continue;
        }
        std::size_t end = index + 1;
        if (row.Kind == RowKind::Action)
            while (end < rows.size() && end - index < 3U && rows[end].Kind == RowKind::Action) ++end;
        const float need = (inCard ? 0.0F : kCardPad) + kRowHeight + kCardPad;
        if (y + need > bottom) break;
        if (!inCard) {
            inCard = true;
            cardTop = y;
            y += kCardPad;
        }
        laid.Lines.push_back({index, end, y, false});
        y += kRowHeight;
        index = end;
    }
    closeCard();
    laid.End = index;
    return laid;
}

struct Context {
    Model& M;
    const Space& S;
    std::vector<UiPrimitive>& Out;
    std::vector<HitRegion>& Controls; // The rows' own controls (before the rows: first match wins)
    std::vector<HitRegion>& Regions;
    float Cx0, Cx1;
};

bool Hover(const Model& m, HitKind kind, std::size_t index, int value = 0) {
    return m.Hover().Kind == kind && m.Hover().Index == index && (kind != HitKind::Segment || m.Hover().Value == value);
}

void DrawRow(Context& c, std::size_t index, float ry, bool focused) {
    const Space& s = c.S;
    auto& out = c.Out;
    const Row& row = c.M.Doc().Tabs[c.M.TabIndex()].Rows[index];
    const float mid = ry + 23.0F, right = c.Cx1 - 16.0F;
    float labelEnd = c.Cx0 + 16.0F;
    if (row.Kind == RowKind::Info) {
        labelEnd += Text(out, s, FontStyle::Body, 16.0F, kText2, TextAlign::Left, c.Cx0 + 16.0F, mid, row.Key);
        Text(out, s, FontStyle::Body, 14.0F, kText2, TextAlign::Right, right, mid,
             ElideText(FontStyle::Body, s.S(14.0F), row.Text, s.S(std::max(40.0F, right - labelEnd - 20.0F))));
        return;
    }
    const float alpha = row.Enabled ? 1.0F : 0.4F;
    labelEnd += Text(out, s, FontStyle::Body, 16.0F, kText, TextAlign::Left, c.Cx0 + 16.0F, mid, row.Key, kLText, false, alpha);
    if (!row.Note.empty())
        labelEnd += 10.0F + Text(out, s, FontStyle::Body, 13.0F, kDim, TextAlign::Left, labelEnd + 10.0F, mid, row.Note, kLText,
                                 false, alpha);
    Space dim = s;
    dim.Alpha = alpha;
    switch (row.Kind) {
    case RowKind::Toggle: {
        const bool on = row.Value != 0;
        Box(out, dim, right - 46.0F, mid - 13.0F, 46.0F, 26.0F, 13.0F, on ? kCyan : kOff, 1.0F, kLControl);
        Circle(out, dim, on ? right - 13.0F : right - 33.0F, mid, 10.0F, on ? kCyanText : kDim, kLKnob);
        break;
    }
    case RowKind::Choice: {
        const std::size_t count = row.Choices.size();
        if (count == 0) break;
        std::vector<float> widths;
        float total = 8.0F;
        for (std::size_t i = 0; i < count; ++i) {
            widths.push_back(Measure(s, FontStyle::Body, 13.0F, row.Choices[i]) + 22.0F);
            total += widths.back() + (i == 0 ? 0.0F : 4.0F);
        }
        const float room = right - labelEnd - 24.0F;
        const auto available = [&](int value) { return !row.ChoiceAvailable || row.ChoiceAvailable(value); };
        if (total <= std::min(room, 360.0F)) {
            // Segmented: every value a button in a well, the chosen one lit
            const float x0 = right - total;
            Box(out, dim, x0, mid - 18.0F, total, 36.0F, 10.0F, kWell, 1.0F, kLControl);
            float x = x0 + 4.0F;
            for (std::size_t i = 0; i < count; ++i) {
                const bool chosen = static_cast<int>(i) == row.Value;
                const bool hovered = !chosen && Hover(c.M, HitKind::Segment, index, static_cast<int>(i));
                if (chosen) Box(out, dim, x, mid - 14.0F, widths[i], 28.0F, 7.0F, kCyan, 1.0F, kLControlPart);
                else if (hovered) Box(out, dim, x, mid - 14.0F, widths[i], 28.0F, 7.0F, kFocus, 1.0F, kLControlPart);
                Text(out, dim, FontStyle::Body, 13.0F, chosen ? kCyanText : kText2, TextAlign::Center, x + widths[i] * 0.5F, mid,
                     row.Choices[i], kLText, false, available(static_cast<int>(i)) ? 1.0F : 0.4F);
                c.Controls.push_back({s.R(x, mid - 18.0F, widths[i], 36.0F), HitKind::Segment, index, static_cast<int>(i)});
                x += widths[i] + 4.0F;
            }
        } else {
            // A stepper: the value between arrows that step it on and back
            const float w = 160.0F;
            Box(out, dim, right - w, mid - 18.0F, w, 36.0F, 10.0F, kWell, 1.0F, kLControl);
            const auto next = [&](int direction) {
                int value = row.Value;
                for (std::size_t step = 0; step < count; ++step) {
                    value = (value + direction + static_cast<int>(count)) % static_cast<int>(count);
                    if (available(value)) break;
                }
                return value;
            };
            const int before = next(-1), after = next(1);
            const bool lit = focused;
            Text(out, dim, FontStyle::Body, 18.0F, Hover(c.M, HitKind::Segment, index, before) || lit ? kCyan : kDim, TextAlign::Left,
                 right - w + 12.0F, mid - 1.0F, "\xE2\x80\xB9");
            Text(out, dim, FontStyle::Body, 18.0F, Hover(c.M, HitKind::Segment, index, after) || lit ? kCyan : kDim, TextAlign::Right,
                 right - 12.0F, mid - 1.0F, "\xE2\x80\xBA");
            Text(out, dim, FontStyle::Body, 14.0F, kValue, TextAlign::Center, right - w * 0.5F, mid,
                 ElideText(FontStyle::Body, s.S(14.0F), row.ValueText(), s.S(w - 50.0F)));
            c.Controls.push_back({s.R(right - w, mid - 18.0F, 40.0F, 36.0F), HitKind::Segment, index, before});
            c.Controls.push_back({s.R(right - 40.0F, mid - 18.0F, 40.0F, 36.0F), HitKind::Segment, index, after});
        }
        break;
    }
    case RowKind::Number: {
        const float t1 = right - 84.0F, t0 = std::max(t1 - 300.0F, labelEnd + 24.0F);
        const float span = std::max(1.0F, t1 - t0);
        const float range = static_cast<float>(std::max(1, row.Maximum - row.Minimum));
        const float f = std::clamp(static_cast<float>(row.Value - row.Minimum) / range, 0.0F, 1.0F);
        const float fx = t0 + span * f;
        Box(out, dim, t0, mid - 4.0F, span, 8.0F, 4.0F, kWell, 1.0F, kLControl);
        Box(out, dim, t0, mid - 4.0F, fx - t0, 8.0F, 4.0F, kCyan, 1.0F, kLControlPart);
        Circle(out, dim, fx, mid, 10.0F, kCyan, kLKnobEdge);
        Circle(out, dim, fx, mid, focused ? 6.0F : 7.0F, kText, kLKnob);
        Text(out, dim, FontStyle::Body, 14.0F, kValue, TextAlign::Right, right, mid, row.ValueText());
        c.Controls.push_back({s.R(t0 - 12.0F, mid - 20.0F, span + 24.0F, 40.0F), HitKind::Slider, index, 0});
        // The value from the pointer runs over the track itself
        c.Controls.back().Area = {s.X(t0), s.Y(mid - 20.0F), s.S(span), s.S(40.0F)};
        break;
    }
    case RowKind::Action:
    case RowKind::Heading:
    case RowKind::Info:
        break;
    }
}

void DrawModalGlass(const Model& model, const Space& s, float canvasWidth, float canvasHeight, std::vector<UiPrimitive>& out,
                    Layout& layout) {
    const auto& modal = model.CurrentModal();
    if (!modal.has_value()) return;
    if (!model.CardOnly()) Fill(out, s.X0, s.Y0, s.S(s.W), s.S(672.0F), Hex(0x000000, 0.55F), kLModalShade);
    const float width = std::min(std::max(260.0F, modal->WidthDp * 0.62F), s.W - 60.0F);
    std::vector<std::string> lines;
    for (const auto& text : modal->Lines)
        for (auto& line : WrapText(FontStyle::Body, s.S(15.0F), text, s.S(width - 48.0F))) lines.push_back(std::move(line));
    const float height = 24.0F + 34.0F + 8.0F + 22.0F * static_cast<float>(lines.size()) + 18.0F + 44.0F + 24.0F;
    Space box = s;
    // Centred on the window, or on the canvas for a card alone
    const float areaX = model.CardOnly() ? 0.0F : s.X0, areaW = model.CardOnly() ? canvasWidth : s.S(s.W);
    const float areaY = model.CardOnly() ? 0.0F : s.Y0, areaH = model.CardOnly() ? canvasHeight : s.S(672.0F);
    box.X0 = areaX + (areaW - s.S(width)) * 0.5F;
    box.Y0 = areaY + std::max(0.0F, (areaH - s.S(height)) * 0.5F);
    Box(out, box, 0.0F, 0.0F, width, height, 18.0F, kCard, 0.98F, kLModal, kCyan, 1.5F);
    float y = 24.0F;
    Text(out, box, FontStyle::Heading, 22.0F, kText, TextAlign::Left, 24.0F, y + 17.0F, modal->Title, kLModalText);
    y += 42.0F;
    for (const auto& line : lines) {
        Text(out, box, FontStyle::Body, 15.0F, kText2, TextAlign::Left, 24.0F, y + 11.0F, line, kLModalText);
        y += 22.0F;
    }
    y += 18.0F;
    const auto button = [&](float x, float w, const std::string& label, bool lit, HitKind kind) {
        Box(out, box, x, y, w, 44.0F, 12.0F, lit ? kCyan : kButton, 1.0F, kLModalButton, kButtonEdge, lit ? 0.0F : 1.0F);
        Text(out, box, FontStyle::Body, 16.0F, lit ? kCyanText : kText, TextAlign::Center, x + w * 0.5F, y + 22.0F, label,
             kLModalText);
        layout.Regions.push_back({box.R(x, y, w, 44.0F), kind, 0, 0});
    };
    if (modal->SingleButton()) {
        button((width - 180.0F) * 0.5F, 180.0F, modal->ConfirmLabel, true, HitKind::ModalConfirm);
        return;
    }
    const float w = (width - 48.0F - 12.0F) * 0.5F;
    button(24.0F, w, modal->ConfirmLabel, model.ModalConfirmHighlighted(), HitKind::ModalConfirm);
    button(24.0F + w + 12.0F, w, modal->CancelLabel, !model.ModalConfirmHighlighted(), HitKind::ModalCancel);
}

} // namespace

std::size_t AppendGlassMenuPresentation(Model& model, float canvasWidth, float canvasHeight,
                                        std::vector<oot3d::ui::UiPrimitive>& output) {
    const auto before = output.size();
    if (!model.IsOpen()) return 0;
    // The window: the canvas's height (a little margin), at most 1.3 times as wide as high
    Space s;
    const float margin = canvasHeight * 0.02F;
    const float height = canvasHeight - 2.0F * margin;
    s.K = height / 672.0F;
    s.W = std::min((canvasWidth - 2.0F * margin) / s.K, 672.0F * 1.3F);
    s.X0 = (canvasWidth - s.S(s.W)) * 0.5F;
    s.Y0 = margin;
    Layout layout;
    if (model.CardOnly()) {
        DrawModalGlass(model, s, canvasWidth, canvasHeight, output, layout);
        model.SetLayout(std::move(layout));
        return output.size() - before;
    }
    // The panel and its rail
    Box(output, s, 0.0F, 0.0F, s.W, 672.0F, 28.0F, kPanel, 0.97F, kLWindow, kPanelEdge, 1.0F);
    Box(output, s, 1.0F, 1.0F, 149.0F, 670.0F, 27.0F, kRail, 1.0F, kLRail);
    Fill(output, s.X(124.0F), s.Y(1.0F), s.S(26.0F), s.S(670.0F), Hex(kRail), kLRail);
    Fill(output, s.X(150.0F), s.Y(1.0F), s.S(1.0F), s.S(670.0F), Hex(kRailEdge), kLRailItem);
    Text(output, s, FontStyle::Heading, 13.0F, kDim, TextAlign::Left, 22.0F, 26.0F, "VR menu", kLText, true);
    const auto& tabs = model.Doc().Tabs;
    for (std::size_t i = 0; i < tabs.size(); ++i) {
        const float y = 52.0F + 48.0F * static_cast<float>(i);
        const bool selected = i == model.TabIndex();
        const bool hovered = !selected && model.Hover().Kind == HitKind::Tab && model.Hover().Index == i;
        if (selected) Box(output, s, 12.0F, y, 126.0F, 42.0F, 12.0F, kCyan, 1.0F, kLRailItem);
        else if (hovered) Box(output, s, 12.0F, y, 126.0F, 42.0F, 12.0F, kFocus, 1.0F, kLRailItem);
        Text(output, s, FontStyle::Body, 15.0F, selected ? kCyanText : kText2, TextAlign::Left, 24.0F, y + 21.0F, tabs[i].Title);
        layout.Regions.push_back({s.R(12.0F, y, 126.0F, 42.0F), HitKind::Tab, i, 0});
    }
    const bool resumeLit = model.Hover().Kind == HitKind::Close;
    Box(output, s, 12.0F, 608.0F, 126.0F, 42.0F, 12.0F, resumeLit ? kFocus : kButton, 1.0F, kLRailItem + 1, resumeLit ? kCyan : kButtonEdge,
        1.0F);
    Text(output, s, FontStyle::Body, 16.0F, kText, TextAlign::Center, 75.0F, 629.0F, kResumeLabel);
    layout.Regions.push_back({s.R(12.0F, 608.0F, 126.0F, 42.0F), HitKind::Close, 0, 0});

    // The page
    const float cx0 = 174.0F, cx1 = s.W - 26.0F;
    if (model.TabIndex() < tabs.size()) {
        const auto& tab = tabs[model.TabIndex()];
        Text(output, s, FontStyle::Heading, 30.0F, kText, TextAlign::Left, cx0, 40.0F, tab.Title);
        if (!tab.Subtitle.empty()) Text(output, s, FontStyle::Body, 13.0F, kDim, TextAlign::Right, cx1, 44.0F, tab.Subtitle);
        const auto& rows = tab.Rows;
        // From the model's first row (it keeps the focused row in view with the count of rows shown)
        std::size_t first = std::min(model.ScrollOffset(), rows.size());
        Laid laid = Lay(rows, first, kAreaTop, kAreaBottom);
        model.SetVisibleRows(std::max<std::size_t>(1U, laid.End - first));
        for (const auto& card : laid.Cards)
            Box(output, s, cx0, card.first, cx1 - cx0, card.second - card.first, 16.0F, kCard, 1.0F, kLCard, kCardEdge, 1.0F);
        std::vector<HitRegion> controls;
        Context c{model, s, output, controls, layout.Regions, cx0, cx1};
        const bool rowsFocused = model.FocusPane() == Pane::Rows;
        for (std::size_t n = 0; n < laid.Lines.size(); ++n) {
            const Placed& line = laid.Lines[n];
            if (line.Heading) {
                Text(output, s, FontStyle::Heading, 12.0F, kDim, TextAlign::Left, cx0 + 4.0F, line.Y + 12.0F, rows[line.First].Key,
                     kLText, true);
                continue;
            }
            // A separator above a line that follows another in its card
            if (n > 0 && !laid.Lines[n - 1].Heading && std::abs(laid.Lines[n - 1].Y + kRowHeight - line.Y) < 0.5F)
                Fill(output, s.X(cx0 + 16.0F), s.Y(line.Y), s.S(cx1 - cx0 - 32.0F), std::max(s.S(1.0F), 0.25F), Hex(kSeparator),
                     kLSeparator);
            const float ry = line.Y;
            if (rows[line.First].Kind == RowKind::Action) {
                // Buttons side by side
                const std::size_t count = line.Last - line.First;
                const float w = (cx1 - cx0 - 32.0F - 10.0F * static_cast<float>(count - 1)) / static_cast<float>(count);
                for (std::size_t k = 0; k < count; ++k) {
                    const std::size_t index = line.First + k;
                    const Row& row = rows[index];
                    const float bx = cx0 + 16.0F + static_cast<float>(k) * (w + 10.0F);
                    const bool focused = rowsFocused && index == model.RowIndex();
                    const bool hovered = !focused && model.Hover().Kind == HitKind::Row && model.Hover().Index == index;
                    Space b = s;
                    b.Alpha = row.Enabled ? 1.0F : 0.4F;
                    Box(output, b, bx, ry + 1.0F, w, 44.0F, 12.0F, focused || hovered ? kFocus : kButton, 1.0F, kLControl,
                        focused ? kCyan : kButtonEdge, focused ? 2.0F : 1.0F);
                    Text(output, b, FontStyle::Body, 16.0F, kText, TextAlign::Center, bx + w * 0.5F, ry + 23.0F,
                         ElideText(FontStyle::Body, s.S(16.0F), row.Key, s.S(w - 16.0F)));
                    layout.Regions.push_back({s.R(bx, ry + 1.0F, w, 44.0F), HitKind::Row, index, 0});
                }
                continue;
            }
            const std::size_t index = line.First;
            const bool focused = rowsFocused && index == model.RowIndex() && rows[index].Focusable();
            const bool hovered = !focused && model.Hover().Kind == HitKind::Row && model.Hover().Index == index;
            if (focused) Box(output, s, cx0 + 5.0F, ry + 3.0F, cx1 - cx0 - 10.0F, 40.0F, 11.0F, kFocus, 1.0F, kLFocus, kCyan, 2.0F);
            else if (hovered) Box(output, s, cx0 + 5.0F, ry + 3.0F, cx1 - cx0 - 10.0F, 40.0F, 11.0F, kFocus, 0.6F, kLFocus);
            DrawRow(c, index, ry, focused);
            if (rows[index].Focusable()) layout.Regions.push_back({s.R(cx0 + 5.0F, ry + 3.0F, cx1 - cx0 - 10.0F, 40.0F), HitKind::Row, index, 0});
        }
        layout.Regions.insert(layout.Regions.begin(), controls.begin(), controls.end());
        // A scrollbar when rows are out of view
        if (first > 0 || laid.End < rows.size()) {
            const float top = kAreaTop, span = kAreaBottom - kAreaTop;
            Box(output, s, cx1 + 8.0F, top, 8.0F, span, 4.0F, kWell, 1.0F, kLControl);
            const float total = static_cast<float>(rows.size());
            const float a = static_cast<float>(first) / total, b = static_cast<float>(laid.End) / total;
            Box(output, s, cx1 + 8.0F, top + span * a, 8.0F, std::max(16.0F, span * (b - a)), 4.0F, kDim, 1.0F, kLControlPart);
        }
    }
    // The footer: the controls, and the last change's word at the right
    float x = cx0;
    for (const auto& [key, action] : {std::pair<const char*, const char*>{"Point", "highlight"}, {"Trigger or A", "select"},
                                      {"Stick", "change"}, {"Grips", "page"}, {"B", "close"}}) {
        x += Text(output, s, FontStyle::Heading, 12.0F, kText, TextAlign::Left, x, 645.0F, key) + 5.0F;
        x += Text(output, s, FontStyle::Body, 12.0F, kDim, TextAlign::Left, x, 645.0F, action) + 16.0F;
    }
    if (!model.Status().empty() && model.Status() != "Saved") {
        const float room = std::max(40.0F, cx1 - x - 8.0F);
        Text(output, s, FontStyle::Body, 12.0F, model.StatusIsError() ? kError : kSuccess, TextAlign::Right, cx1, 645.0F,
             ElideText(FontStyle::Body, s.S(12.0F), model.Status(), s.S(room)));
    }
    // The modal's buttons first: while it is up they are the only targets
    Layout modalLayout;
    DrawModalGlass(model, s, canvasWidth, canvasHeight, output, modalLayout);
    if (model.CurrentModal().has_value()) {
        modalLayout.Regions.insert(modalLayout.Regions.end(), layout.Regions.begin(), layout.Regions.end());
        model.SetLayout(std::move(modalLayout));
    } else {
        model.SetLayout(std::move(layout));
    }
    return output.size() - before;
}

} // namespace Oot3dNativeGame::Menu
