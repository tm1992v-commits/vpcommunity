// license:GPLv3+
// Export2D: see Export2D.h

#include "core/stdafx.h"
#include "renderer/RenderView.h"
#include "Export2D.h"

#include "core/player.h"
#include "math/ModelViewProj.h"
#include "renderer/RenderDevice.h"
#include "renderer/RenderTarget.h"
#include "renderer/Texture.h"

#include <cstdlib>
#include <fstream>
#include <mutex>

#if defined(ENABLE_BGFX)
#include <bgfx/bgfx.h>
#endif

namespace Export2D
{

static std::filesystem::path s_folder;
static int s_enabled = -1; // -1 unknown, 0 off, 1 on

#if defined(ENABLE_BGFX)
static std::mutex s_mutex;
enum class State { Idle, Waiting, Done };
static State s_state = State::Idle;
static bgfx::TextureHandle s_colorTex = BGFX_INVALID_HANDLE;
static bgfx::TextureHandle s_depthTex = BGFX_INVALID_HANDLE;
static bgfx::TextureFormat::Enum s_colorFormat = bgfx::TextureFormat::Count;
static bgfx::TextureFormat::Enum s_depthFormat = bgfx::TextureFormat::Count;
static std::vector<uint8_t> s_colorData, s_depthData;
static uint32_t s_readyFrame = 0;
static int s_width = 0, s_height = 0;
static Matrix3D s_view, s_proj;
#endif

bool IsEnabled()
{
   if (s_enabled < 0)
   {
      const char* const v = std::getenv("VPX_EXPORT2D");
      s_enabled = (v && *v) ? 1 : 0;
      if (s_enabled)
         s_folder = std::filesystem::path(v);
   }
   return s_enabled == 1;
}

const std::filesystem::path& GetOutputFolder()
{
   IsEnabled();
   return s_folder;
}

#if defined(ENABLE_BGFX)
static uint32_t BytesPerPixel(bgfx::TextureFormat::Enum f)
{
   switch (f)
   {
   case bgfx::TextureFormat::RGBA16F: return 8;
   case bgfx::TextureFormat::RGBA32F: return 16;
   case bgfx::TextureFormat::RGBA8:
   case bgfx::TextureFormat::BGRA8:
   case bgfx::TextureFormat::RGB10A2:
   case bgfx::TextureFormat::D32F:
   case bgfx::TextureFormat::D24S8: return 4;
   default: return 0;
   }
}

static const char* FormatName(bgfx::TextureFormat::Enum f)
{
   switch (f)
   {
   case bgfx::TextureFormat::RGBA16F: return "RGBA16F";
   case bgfx::TextureFormat::RGBA32F: return "RGBA32F";
   case bgfx::TextureFormat::RGBA8: return "RGBA8";
   case bgfx::TextureFormat::BGRA8: return "BGRA8";
   case bgfx::TextureFormat::RGB10A2: return "RGB10A2";
   case bgfx::TextureFormat::D32F: return "D32F";
   case bgfx::TextureFormat::D24S8: return "D24S8";
   default: return "unknown";
   }
}

static float HalfToFloat(uint16_t h)
{
   const uint32_t s = (h >> 15) & 1, e = (h >> 10) & 0x1F, m = h & 0x3FF;
   float v;
   if (e == 0) v = std::ldexp((float)m, -24);
   else if (e == 31) v = m ? NAN : INFINITY;
   else v = std::ldexp((float)(m | 0x400), (int)e - 25);
   return s ? -v : v;
}

static void WriteRaw(const std::filesystem::path& p, const std::vector<uint8_t>& data)
{
   std::ofstream f(p, std::ios::binary | std::ios::trunc);
   f.write(reinterpret_cast<const char*>(data.data()), data.size());
}

static void WriteMatrix(std::ofstream& f, const char* name, const Matrix3D& m, bool last)
{
   f << "  \"" << name << "\": [";
   for (int i = 0; i < 4; i++)
      for (int j = 0; j < 4; j++)
         f << m.m[i][j] << ((i == 3 && j == 3) ? "" : ", ");
   f << "]" << (last ? "\n" : ",\n");
}

// Preview: simple Reinhard tonemap + sRGB, only to look at the export (the runtime uses the raw data)
static void WritePreview(const std::filesystem::path& p)
{
   auto tex = BaseTexture::Create(s_width, s_height, BaseTexture::SRGBA);
   if (!tex)
      return;
   uint8_t* out = static_cast<uint8_t*>(tex->data());
   const uint32_t bpp = BytesPerPixel(s_colorFormat);
   for (int i = 0; i < s_width * s_height; i++)
   {
      float c[3] = { 0.f, 0.f, 0.f };
      const uint8_t* px = s_colorData.data() + (size_t)i * bpp;
      if (s_colorFormat == bgfx::TextureFormat::RGBA16F)
         for (int k = 0; k < 3; k++) c[k] = HalfToFloat(reinterpret_cast<const uint16_t*>(px)[k]);
      else if (s_colorFormat == bgfx::TextureFormat::RGBA32F)
         for (int k = 0; k < 3; k++) c[k] = reinterpret_cast<const float*>(px)[k];
      else if (s_colorFormat == bgfx::TextureFormat::RGBA8 || s_colorFormat == bgfx::TextureFormat::BGRA8)
         for (int k = 0; k < 3; k++) c[k] = px[k] / 255.f;
      for (int k = 0; k < 3; k++)
      {
         float v = c[k] / (1.f + c[k]);
         v = v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.f / 2.4f) - 0.055f;
         out[i * 4 + k] = (uint8_t)std::clamp(v * 255.f + 0.5f, 0.f, 255.f);
      }
      out[i * 4 + 3] = 255;
   }
   tex->Save(p);
}

static void WriteFiles()
{
   std::error_code ec;
   std::filesystem::create_directories(s_folder, ec);
   WriteRaw(s_folder / "fondo_colore.bin", s_colorData);
   WriteRaw(s_folder / "fondo_profondita.bin", s_depthData);
   WritePreview(s_folder / "fondo_anteprima.png");
   std::ofstream f(s_folder / "fondo.json", std::ios::trunc);
   f << "{\n";
   f << "  \"formato_versione\": 1,\n";
   f << "  \"larghezza\": " << s_width << ",\n";
   f << "  \"altezza\": " << s_height << ",\n";
   f << "  \"formato_colore\": \"" << FormatName(s_colorFormat) << "\",\n";
   f << "  \"formato_profondita\": \"" << FormatName(s_depthFormat) << "\",\n";
   f << "  \"byte_colore\": " << s_colorData.size() << ",\n";
   f << "  \"byte_profondita\": " << s_depthData.size() << ",\n";
   f << "  \"origine_y\": \"" << (bgfx::getCaps()->originBottomLeft ? "basso" : "alto") << "\",\n";
   f << "  \"fascia_alto\": " << (g_pplayer ? RenderView::GetPlayfieldTopBand(g_pplayer->m_ptable) : 0.f) << ",\n"; // parte alta libera per il tabellone
   WriteMatrix(f, "view", s_view, false);
   WriteMatrix(f, "proj", s_proj, true);
   f << "}\n";
   PLOGI << "Export2D: static prepass saved to " << PathToUTF8(s_folder);
}
#endif

void RequestCapture(RenderDevice* rd, RenderTarget* staticPrepass, const ModelViewProj& mvp)
{
#if defined(ENABLE_BGFX)
   if (!IsEnabled() || !staticPrepass)
      return;
   {
      std::lock_guard lock(s_mutex);
      if (s_state != State::Idle)
         return;
      s_state = State::Waiting;
      s_readyFrame = UINT32_MAX;
      s_view = mvp.GetView(0);
      s_proj = mvp.GetProj(0);
   }
   PLOGI << "Export2D: capture requested";
   rd->AddEndOfFrameCmd([rd, rt = staticPrepass]()
      {
         const uint16_t w = (uint16_t)rt->GetWidth(), h = (uint16_t)rt->GetHeight();
         s_width = w;
         s_height = h;
         s_colorFormat = rt->GetCoreColorFormat();
         s_depthFormat = rt->GetCoreDepthFormat();
         s_colorTex = bgfx::createTexture2D(w, h, false, 1, s_colorFormat, BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK);
         s_depthTex = bgfx::createTexture2D(w, h, false, 1, s_depthFormat, BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK);
         s_colorData.resize((size_t)w * h * BytesPerPixel(s_colorFormat));
         s_depthData.resize((size_t)w * h * BytesPerPixel(s_depthFormat));
         rd->NextView();
         auto region = [w, h](bgfx::TextureHandle t)
         {
            bgfx::TextureRegion r;
            r.init(t, 0, 0, w, h);
            r.mip = 0;
            r.z = 0;
            r.depth = 1;
            return r;
         };
         bgfx::blit(rd->m_activeViewId, region(s_colorTex), region(rt->GetCoreColorTexture()));
         bgfx::blit(rd->m_activeViewId, region(s_depthTex), region(rt->GetCoreDepthTexture()));
         const uint32_t f1 = bgfx::read(region(s_colorTex), s_colorData.data());
         const uint32_t f2 = bgfx::read(region(s_depthTex), s_depthData.data());
         std::lock_guard lock(s_mutex);
         s_readyFrame = std::max(f1, f2);
         PLOGI << "Export2D: readback scheduled " << w << "x" << h << " color " << FormatName(s_colorFormat) << " depth " << FormatName(s_depthFormat)
               << " ready at frame " << s_readyFrame;
      });
#endif
}

void OnFrameSubmitted(uint32_t frameIdx)
{
#if defined(ENABLE_BGFX)
   if (s_enabled != 1)
      return;
   {
      std::lock_guard lock(s_mutex);
      if (s_state != State::Waiting || frameIdx < s_readyFrame)
         return;
      s_state = State::Done;
   }
   WriteFiles();
   bgfx::destroy(s_colorTex);
   bgfx::destroy(s_depthTex);
   s_colorTex = s_depthTex = BGFX_INVALID_HANDLE;
   if (g_pplayer)
      g_pplayer->SetCloseState(Player::CS_CLOSE_APP);
#endif
}

}
