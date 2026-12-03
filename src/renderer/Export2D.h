// license:GPLv3+
// Export2D: saves the fully accumulated static prepass (color + depth) of the playfield view to files, so that a
// 2D runtime can reuse it instead of rendering the static parts. Activated by the VPX_EXPORT2D environment variable
// (value = output folder). Part of the VPCommunity 2D export (not upstream VPX).

#pragma once

#include <filesystem>
#include <vector>
#include <cstdint>

class RenderDevice;
class RenderTarget;
class ModelViewProj;

namespace Export2D
{
   // True when VPX_EXPORT2D is set (read once)
   bool IsEnabled();

   // Side-by-side measurement for Pinball Editor 2D (VPX_MISURA2D): called after each physics step (logic thread)
   void MeasureStep();
   // Measurement mode: called right before the movers and the ball cycle of each physics step (after the timers): keeps
   // the state of the VPX random generator, written for each ms of a test ("caso"), so a replay makes the same choices
   void MeasureBeforeCycle();
   const std::filesystem::path& GetOutputFolder();

   // Fingerprints of the parts for the asset register, taken at the start of the session before the script runs
   void SnapshotFingerprints(class PinTable* table);

   // Called from the logic thread when the static prepass accumulation is complete
   void RequestCapture(RenderDevice* rd, RenderTarget* staticPrepass, const ModelViewProj& mvp);

   // Called by the render device after each bgfx::frame() (render thread)
   void OnFrameSubmitted(uint32_t frameIdx);

   // Sprite baking of the moving parts (after the static prepass): each part is rendered alone in each of its states,
   // and the pixels that are in front of the static prepass are saved (cropped) with their state.
   bool ForceDepthWrite();                     // Depth only capture of the parts at rest: transparent parts write depth too
   bool IsBakingSprites();                     // A sprite job is being rendered: only its part is drawn
   bool IsBakingLight();                       // The current sprite job is a light (its bulb buffer is needed)
   bool SkipPart(class IEditable* part);       // True for the parts not drawn while baking a sprite
   void BeforeRender();                        // Logic thread, start of the playfield view render: applies the job state
   void AfterDynamics(RenderDevice* rd, RenderTarget* backBuffer); // Logic thread, after the dynamic parts: schedules the readback

   // Color sample for the editor (Screen & Framing panel): the baked static table of a work folder, reduced to
   // maxSide pixels (linear HDR rgb, top row first), then turned to 8 bits RGBA with the picture settings of the export
   bool LoadColorSample(const std::filesystem::path& workFolder, int maxSide, std::vector<float>& rgb, int& width, int& height);
   void TonemapColorSample(const std::vector<float>& rgb, float brightness, float contrast, float saturation, std::vector<uint8_t>& rgba);
}
