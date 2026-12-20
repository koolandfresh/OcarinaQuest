#include "oot3d_native_preparation_screen.h"

#include "fast/vr/vr_head.h"

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cstdio>

namespace Oot3dNativeGame {

PreparationView NativePreparationScreen::DescribePhase(Phase phase, const Fast::Renderer3ds::PicaPreparationStatus& status,
                                                      bool firstTime, double rate) {
    PreparationView view;
    view.Title = "Preparing OcarinaQuest";
    if (phase == Phase::Programs && !status.ProgramsReady) {
        view.Subtitle = "Getting the renderer ready.";
        view.Step = "Preparing the renderer";
        view.Done = status.PreparedParts, view.Total = status.Parts;
        view.Fraction = status.Parts == 0U ? 1.0F
            : static_cast<float>(status.PreparedParts) / static_cast<float>(status.Parts);
        return view;
    }
    if (phase == Phase::Programs) {
        view.Subtitle = "Getting the renderer ready.";
        view.Step = "Preparing the upscaler";
        view.Indeterminate = true;
        return view;
    }
    if (phase == Phase::FirstFrames) {
        // The first frames run under the screen: which shaders this session draws with is learned from them
        view.Subtitle = "Getting the shaders ready.";
        view.Step = "Finding the shaders the game uses";
        view.Indeterminate = true;
        return view;
    }
    view.Done = status.PipelinesDone, view.Total = status.PipelinesTotal;
    view.Fraction = status.PipelinesTotal == 0U ? 0.0F
        : static_cast<float>(status.PipelinesDone) / static_cast<float>(status.PipelinesTotal);
    view.Indeterminate = status.PipelinesTotal == 0U;
    if (rate > 0.0 && status.PipelinesTotal > status.PipelinesDone)
        view.SecondsLeft = static_cast<double>(status.PipelinesTotal - status.PipelinesDone) / rate;
    if (!firstTime) {
        view.Subtitle = "Getting the shaders ready.";
        view.Step = "Preparing shaders";
        return view;
    }
    // Many compiled on a start that is not the first: the driver's cache lacks this session's variants - a setting
    // that changes the programs (Edge detail, the foveation) or a system update. Told as that, not as a first start.
    view.Long = true;
    view.Step = "Compiling shaders";
    if (!status.PipelinesFirstStart) {
        view.Title = "Compiling shaders for the new settings";
        view.Subtitle = "A graphics setting or a system update changed them. This happens once.";
    } else {
        view.Title = "Compiling shaders";
        view.Subtitle = "First time setup - please wait";
    }
    // The headset going to sleep stops the app, and the compilation with it
    view.Notes = {"It can take several minutes. The game starts by itself when it is done.",
                  "Keep the headset on until then."};
    return view;
}

void NativePreparationScreen::Draw(const Fast::Renderer3ds::PicaPreparationStatus& status) const {
    if (!CoversFrame()) return;
    const PreparationView view = Describe(status);
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImDrawList* draw = ImGui::GetForegroundDrawList(const_cast<ImGuiViewport*>(viewport));
    const ImVec2 origin = viewport->Pos;
    const ImVec2 size = viewport->Size;
    draw->AddRectFilled(origin, ImVec2(origin.x + size.x, origin.y + size.y), IM_COL32(0, 0, 0, 255));

    char detail[160];
    if (view.Total != 0U)
        std::snprintf(detail, sizeof(detail), "%s  %zu of %zu", view.Step.c_str(), view.Done, view.Total);
    else
        std::snprintf(detail, sizeof(detail), "%s", view.Step.c_str());

    ImFont* font = ImGui::GetFont();
    // In a headset the window is a small panel: its words a little larger
    const float scale = std::max(1.0F, size.y / 720.0F) * (Fast::Vr::Active() ? 1.25F : 1.0F);   // A scale of 2 is too large for the panel
    const float titleSize = ImGui::GetFontSize() * 1.6F * scale;
    const float detailSize = ImGui::GetFontSize() * 1.1F * scale;
    const ImVec2 titleExtent = font->CalcTextSizeA(titleSize, FLT_MAX, 0.0F, view.Title.c_str());
    const ImVec2 detailExtent = font->CalcTextSizeA(detailSize, FLT_MAX, 0.0F, detail);
    const float centerX = origin.x + size.x * 0.5F;
    const float centerY = origin.y + size.y * 0.5F;
    draw->AddText(font, titleSize, ImVec2(centerX - titleExtent.x * 0.5F, centerY - titleExtent.y * 2.0F),
                  IM_COL32(235, 235, 235, 255), view.Title.c_str());
    draw->AddText(font, detailSize, ImVec2(centerX - detailExtent.x * 0.5F, centerY - detailExtent.y * 0.5F),
                  IM_COL32(170, 170, 170, 255), detail);

    const float barWidth = std::min(size.x * 0.4F, 640.0F * scale);
    const float barHeight = 6.0F * scale;
    const ImVec2 barMin(centerX - barWidth * 0.5F, centerY + detailExtent.y * 1.5F);
    const ImVec2 barMax(barMin.x + barWidth, barMin.y + barHeight);
    draw->AddRectFilled(barMin, barMax, IM_COL32(50, 50, 50, 255));
    draw->AddRectFilled(barMin, ImVec2(barMin.x + barWidth * std::clamp(view.Indeterminate ? 0.0F : view.Fraction, 0.0F, 1.0F), barMax.y),
                        IM_COL32(200, 200, 200, 255));
    float y = barMax.y + detailExtent.y * 1.2F;
    std::vector<std::string> lines;
    if (view.Long) lines.push_back(view.Subtitle);
    lines.insert(lines.end(), view.Notes.begin(), view.Notes.end());
    for (const auto& line : lines) {
        const ImVec2 extent = font->CalcTextSizeA(detailSize, FLT_MAX, 0.0F, line.c_str());
        draw->AddText(font, detailSize, ImVec2(centerX - extent.x * 0.5F, y), IM_COL32(170, 170, 170, 255), line.c_str());
        y += extent.y * 1.3F;
    }
}

} // namespace Oot3dNativeGame
