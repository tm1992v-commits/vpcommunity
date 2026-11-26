// license:GPLv3+
// Export2D: saves the fully accumulated static prepass (color + depth) of the playfield view to files, so that a
// 2D runtime can reuse it instead of rendering the static parts. Activated by the VPX_EXPORT2D environment variable
// (value = output folder). Part of the private 2D pinball export experiment (not upstream VPX).

#pragma once

#include <filesystem>

class RenderDevice;
class RenderTarget;
class ModelViewProj;

namespace Export2D
{
   // True when VPX_EXPORT2D is set (read once)
   bool IsEnabled();
   const std::filesystem::path& GetOutputFolder();

   // Called from the logic thread when the static prepass accumulation is complete
   void RequestCapture(RenderDevice* rd, RenderTarget* staticPrepass, const ModelViewProj& mvp);

   // Called by the render device after each bgfx::frame() (render thread)
   void OnFrameSubmitted(uint32_t frameIdx);
}
