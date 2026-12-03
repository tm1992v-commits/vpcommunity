// license:GPLv3+
// Play2D: see Play2D.h

#include "core/stdafx.h"
#include "Play2D.h"

#include "core/player.h"
#include "parts/ball.h"
#include "parts/flasher.h"
#include "parts/flipper.h"
#include "parts/gate.h"
#include "parts/spinner.h"
#include "physics/collideex.h"
#include "parts/light.h"
#include "physics/hitflipper.h"
#include "parts/pintable.h"
#include "physics/hitplunger.h"
#include "parts/hittarget.h"
#include "parts/trigger.h"
#include "parts/bumper.h"
#include "parts/plunger.h"
#include "renderer/RenderDevice.h"
#include "renderer/Renderer.h"
#include "renderer/RenderView.h"
#include "renderer/Texture.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <nlohmann/json.hpp>

namespace Play2D
{

struct Layer
{
   Texture* tex = nullptr;
   std::shared_ptr<Sampler> sampler;
};

static PinTable* s_table = nullptr;
static int s_state = -1; // -1 not tried, 0 missing, 1 ready
static Layer s_fondo, s_sopra, s_palla;
static float s_soglia = 60.f; // Height (VPU) above which a ball is drawn over the 'sopra' layer
static vector<Layer> s_atlas; // atlas pages (atlas.png, atlas_1.png...), each at most 2048 x 2048
// Screen fit: the baked images keep their proportions on any screen (side or top/bottom bars), clip space scale
static float s_fitX = 1.f, s_fitY = 1.f;
// Screen layout of the export (play2d.json 'schermo'): embedded backglass / score view as parts (0..1) of the baked screen
static bool s_haveBackglassRect = false, s_haveScoreRect = false;
static float s_backglassRect[4] = {}, s_scoreRect[4] = {};
static void FitVerts(Vertex3D_NoTex2* v, int n)
{
   for (int i = 0; i < n; i++)
   {
      v[i].x *= s_fitX;
      v[i].y *= s_fitY;
   }
}
static float s_bakedW = 1.f, s_bakedH = 1.f; // Pixel size of the baked images (sprite rectangles are given in these pixels)

// One baked frame of a moving part: its state value, where it goes on screen (baked pixels) and where it is in the atlas
struct Frame
{
   float value, x, y, w, h, u0, v0, u1, v1;
   float bx = 0.f, by = 0.f; // ball frames: playfield position where the ball was baked
   int page = 0;             // atlas page
   // One sprite moved by the game (D-030): 1 = turned around the pivot (flippers), 2 = squeezed across the axis (spinners,
   // gates). Pivot in baked pixels, screen sense of a growing angle, axis direction, thinnest squeeze seen from above
   int mode = 0;
   float px = 0.f, py = 0.f, sense = 1.f, ax = 1.f, ay = 0.f, smin = 0.02f;
};
static const Layer& Page(const Frame& f)
{
   static const Layer none;
   return f.page >= 0 && f.page < (int)s_atlas.size() ? s_atlas[f.page] : none;
}
struct SpritePart
{
   IEditable* part;
   string kind;
   vector<Frame> frames; // sorted by value
};
static vector<SpritePart> s_parts;
static int s_litCount = 0, s_logFrame = 0;
// VPX sorts the draw commands of a pass: ours are all 'transparent' with a decreasing depth, which keeps the submission order
static float s_order = 0.f;
static float NextDepth() { return s_order -= 1.f; }
// Ball cover: where the static table is in front of a ball, a small patch of the table is drawn over it. Exact per pixel
// (baked distance of the table from the camera vs ray / sphere hit), computed on the CPU only in the ball rectangle.
static vector<float> s_dist;                  // distanza.bin: distance of each baked pixel from the camera (rows from the top)
static std::shared_ptr<BaseTexture> s_fondoCpu; // fondo.png as RGBA8, for the patch colors
static float s_cam[3] = { 0.f, 0.f, 0.f }, s_invVP[16] = {}, s_zNear = -1.f;
static double s_vp[16] = {}; // camera of the baking (view * projection): balls are placed with it, so they always match the baked images
static bool s_haveVP = false;

static bool Invert4(const double* m, double* inv)
{
   double a[4][8];
   for (int i = 0; i < 4; i++)
      for (int j = 0; j < 8; j++)
         a[i][j] = j < 4 ? m[i * 4 + j] : (j - 4 == i ? 1.0 : 0.0);
   for (int c = 0; c < 4; c++)
   {
      int piv = c;
      for (int r = c + 1; r < 4; r++)
         if (fabs(a[r][c]) > fabs(a[piv][c]))
            piv = r;
      if (fabs(a[piv][c]) < 1e-12)
         return false;
      std::swap(a[c], a[piv]);
      const double d = a[c][c];
      for (double& v : a[c])
         v /= d;
      for (int r = 0; r < 4; r++)
         if (r != c)
         {
            const double f = a[r][c];
            for (int j = 0; j < 8; j++)
               a[r][j] -= f * a[c][j];
         }
   }
   for (int i = 0; i < 4; i++)
      for (int j = 0; j < 4; j++)
         inv[i * 4 + j] = a[i][j + 4];
   return true;
}

// Ball center and horizontal radius on screen (clip space), with the baking camera when known (else the live one)
static void ProjectBall(const ModelViewProj& mvp, const vec3& p, float r, float& cx, float& cy, float& rx)
{
   if (s_haveVP)
   {
      auto proj = [](double x, double y, double z, double& ox, double& oy)
      {
         double q[4];
         for (int k = 0; k < 4; k++)
            q[k] = x * s_vp[k] + y * s_vp[4 + k] + z * s_vp[8 + k] + s_vp[12 + k];
         ox = q[0] / q[3];
         oy = q[1] / q[3];
      };
      double x, y, ex, ey;
      proj(p.x, p.y, p.z, x, y);
      proj(p.x + r, p.y, p.z, ex, ey);
      cx = (float)x;
      cy = (float)y;
      rx = (float)fabs(ex - x);
      return;
   }
   Vertex3Ds c(p.x, p.y, p.z), e(p.x + r, p.y, p.z);
   mvp.GetModelViewProj(0).MultiplyVector(c);
   mvp.GetModelViewProj(0).MultiplyVector(e);
   cx = c.x;
   cy = c.y;
   rx = fabsf(e.x - c.x);
}
static constexpr int PATCH = 128;
// The GPU reads a texture update straight from the texture memory (no copy) while the next frame is already being
// prepared: rewriting the same memory every frame showed, at high speed, the patch of the NEXT ball position over the
// current one (ball visible where it should be hidden). Each ball has a ring of patches, one per frame in flight
constexpr int COVER_RING = 4;
static unsigned int s_coverFrame = 0;
struct Cover
{
   std::shared_ptr<BaseTexture> tex[COVER_RING];
   vector<uint8_t> pixels;
};
static vector<Cover> s_covers; // one per ball (draws are recorded, so each ball needs its own texture)
static vector<Flasher*> s_flashers; // Drawn live: textured quads with the image the script gives them (DMD digits, flasher effects)

static void LoadLayer(Layer& l, const std::filesystem::path& p)
{
   if (!std::filesystem::exists(p))
      return;
   l.tex = Texture::CreateFromFile(p);
   if (l.tex)
      l.sampler = g_pplayer->m_renderer->m_renderDevice->m_texMan.LoadTexture(l.tex, true /* keep the baked 8 bits values as they are */);
   PLOGI << "Play2D: loaded " << PathToUTF8(p) << (l.sampler ? "" : " (FAILED)");
}

bool IsReady(PinTable* table)
{
   if (table != s_table)
   {
      Release();
      s_table = table;
   }
   if (s_state < 0)
   {
      s_state = 0;
      const std::filesystem::path tablePath = table->m_filename;
      const std::filesystem::path folder = tablePath.parent_path() / (tablePath.stem().string() + "_2d");
      if (std::filesystem::exists(folder / "fondo.png"))
      {
         LoadLayer(s_fondo, folder / "fondo.png");
         LoadLayer(s_sopra, folder / "sopra.png");
         LoadLayer(s_palla, folder / "palla.png");
         for (int k = 0; k < 64; k++)
         {
            const std::filesystem::path pg = folder / (k ? "atlas_" + std::to_string(k) + ".png" : "atlas.png"s);
            if (!std::filesystem::exists(pg))
               break;
            s_atlas.emplace_back();
            LoadLayer(s_atlas.back(), pg);
         }
         try
         {
            std::ifstream f(folder / "play2d.json");
            const nlohmann::json j = nlohmann::json::parse(f);
            s_soglia = j.value("soglia_sopra", s_soglia);
            if (j.contains("camera") && j.contains("inv_vp") && j["inv_vp"].size() == 16 && std::filesystem::exists(folder / "distanza.bin"))
            {
               for (int k = 0; k < 3; k++)
                  s_cam[k] = j["camera"][k].get<float>();
               for (int k = 0; k < 16; k++)
                  s_invVP[k] = j["inv_vp"][k].get<float>();
               s_zNear = j.value("z_vicino", -1.f);
               double inv[16];
               for (int k = 0; k < 16; k++)
                  inv[k] = j["inv_vp"][k].get<double>();
               s_haveVP = Invert4(inv, s_vp);
               const int w = j.value("larghezza", 0), h = j.value("altezza", 0);
               s_dist.resize((size_t)w * h);
               std::ifstream df(folder / "distanza.bin", std::ios::binary);
               df.read(reinterpret_cast<char*>(s_dist.data()), s_dist.size() * sizeof(float));
               s_fondoCpu = BaseTexture::CreateFromFile(folder / "fondo.png");
               if (s_fondoCpu && s_fondoCpu->m_format != BaseTexture::SRGBA && s_fondoCpu->m_format != BaseTexture::RGBA)
                  s_fondoCpu = s_fondoCpu->Convert(BaseTexture::SRGBA);
               if (!df || !s_fondoCpu || (int)s_fondoCpu->width() != w || (int)s_fondoCpu->height() != h)
               {
                  PLOGE << "Play2D: distanza.bin / fondo.png not usable, ball cover off";
                  s_dist.clear();
                  s_fondoCpu = nullptr;
               }
               else
                  PLOGI << "Play2D: exact ball cover on (per pixel)";
            }
            s_bakedW = j.value("larghezza", 1.f);
            s_bakedH = j.value("altezza", 1.f);
            s_haveBackglassRect = s_haveScoreRect = false;
            if (j.contains("schermo"))
            {
               const nlohmann::json& sc = j["schermo"];
               auto rect = [&](const char* key, float* r) -> bool
               {
                  if (!sc.contains(key) || !sc[key].is_array() || sc[key].size() != 4)
                     return false;
                  for (int k = 0; k < 4; k++)
                     r[k] = sc[key][k].get<float>();
                  return true;
               };
               s_haveBackglassRect = rect("backglass", s_backglassRect);
               s_haveScoreRect = rect("punteggio", s_scoreRect);
            }
            if (j.contains("parti"))
               for (const auto& jp : j["parti"])
               {
                  const string name = jp.value("nome", ""s);
                  IEditable* found = (name == "palla" && !table->GetParts().empty()) ? table->GetParts()[0] : nullptr;
                  for (IEditable* part : table->GetParts())
                     if (part->GetName() == name)
                        found = part;
                  if (!found)
                     continue;
                  SpritePart sp { found, jp.value("tipo", ""s), {} };
                  for (const auto& jf : jp["fotogrammi"])
                  {
                     Frame fr { jf.value("valore", 0.f), jf.value("x", 0.f), jf.value("y", 0.f), jf.value("w", 0.f), jf.value("h", 0.f), jf.value("u0", 0.f),
                        jf.value("v0", 0.f), jf.value("u1", 0.f), jf.value("v1", 0.f), jf.value("bx", 0.f), jf.value("by", 0.f) };
                     fr.page = jf.value("pagina", 0);
                     const string mode = jf.value("modo", ""s);
                     fr.mode = mode == "ruota" ? 1 : mode == "stringi" ? 2 : 0;
                     if (fr.mode && jf.contains("perno") && jf["perno"].size() == 2)
                     {
                        fr.px = jf["perno"][0].get<float>();
                        fr.py = jf["perno"][1].get<float>();
                        fr.sense = jf.value("verso", 1.f);
                        if (jf.contains("asse") && jf["asse"].size() == 2)
                        {
                           fr.ax = jf["asse"][0].get<float>();
                           fr.ay = jf["asse"][1].get<float>();
                        }
                        fr.smin = jf.value("scala_min", 0.02f);
                     }
                     else
                        fr.mode = 0;
                     sp.frames.push_back(fr);
                  }
                  if (!sp.frames.empty())
                     s_parts.push_back(std::move(sp));
               }
            for (IEditable* part : table->GetParts())
               if (part->GetItemType() == eItemFlasher)
                  s_flashers.push_back(static_cast<Flasher*>(part));
            PLOGI << "Play2D: " << s_parts.size() << " baked moving parts, " << s_flashers.size() << " live flashers";
         }
         catch (const std::exception& e)
         {
            PLOGE << "Play2D: play2d.json not readable: " << e.what();
         }
         s_state = s_fondo.sampler ? 1 : 0;
      }
      PLOGI << "Play2D: baked folder " << PathToUTF8(folder) << (s_state ? " ready" : " not found, normal 3D rendering");
   }
   return s_state == 1;
}

void Release()
{
   for (Cover& c : s_covers)
      for (auto& t : c.tex)
         if (t && g_pplayer && g_pplayer->m_renderer)
            g_pplayer->m_renderer->m_renderDevice->m_texMan.UnloadTexture(t.get());
   s_covers.clear();
   s_dist.clear();
   s_fondoCpu = nullptr;
   s_parts.clear();
   s_flashers.clear();
   vector<Layer*> layers { &s_fondo, &s_sopra, &s_palla };
   for (Layer& l : s_atlas)
      layers.push_back(&l);
   for (Layer* l : layers)
   {
      if (l->tex && g_pplayer && g_pplayer->m_renderer)
         g_pplayer->m_renderer->m_renderDevice->m_texMan.UnloadTexture(l->tex);
      delete l->tex;
      l->tex = nullptr;
      l->sampler = nullptr;
   }
   s_atlas.clear();
   s_state = -1;
   s_table = nullptr;
}

// Textured quad in clip space ([-1,1], y up), with alpha blending
static void DrawQuad(RenderDevice* rd, const Layer& l, float x0, float y0, float x1, float y1, float u0 = 0.f, float v0 = 0.f, float u1 = 1.f, float v1 = 1.f)
{
   if (!l.sampler)
      return;
   // (x0,y0) bottom left, (x1,y1) top right in clip space; v0 is the top row of the image
   Vertex3D_NoTex2 v[4] = {
      { x1, y1, 0.f, 0.f, 0.f, 1.f, u1, v0 },
      { x0, y1, 0.f, 0.f, 0.f, 1.f, u0, v0 },
      { x1, y0, 0.f, 0.f, 0.f, 1.f, u1, v1 },
      { x0, y0, 0.f, 0.f, 0.f, 1.f, u0, v1 } };
   FitVerts(v, 4);
   Shader* const sh = rd->m_DMDShader;
   const vec4 white(1.f, 1.f, 1.f, 1.f);
   sh->SetVector(ShaderUniform::vColor_Intensity, &white);
   sh->SetTechnique(ShaderTechnique::basic_noDMD);
   sh->SetTexture(ShaderUniform::tex_sprite, l.sampler, SamplerFilter::SF_BILINEAR, SamplerAddressMode::SA_CLAMP, SamplerAddressMode::SA_CLAMP);
   sh->SetVector(ShaderUniform::glassArea, 0.f, 0.f, 1.f, 1.f);
   sh->SetVector(ShaderUniform::glassPad, 0.f, 0.f, 0.f, 0.f);
   rd->DrawTexturedQuad(sh, v, true, NextDepth());
}

static void DrawBall(RenderDevice* rd, const ModelViewProj& mvp, Ball* ball)
{
   const vec3& p = ball->GetPosition();
   const float r = ball->GetRadius();
   Vertex3Ds c;
   float rx;
   ProjectBall(mvp, p, r, c.x, c.y, rx);
   const RenderTarget* const out = g_pplayer->m_renderer->GetPrimaryView()->GetOutput();
   const float ry = s_haveVP ? rx * s_bakedW / s_bakedH : rx * (float)out->GetWidth() / (float)out->GetHeight();
   // Baked VPX ball (metal and reflections) closest to the current position, stretched to the current projected size
   static const bool plain = std::getenv("PLAY2D_PALLA_SEMPLICE") != nullptr; // test: our plain steel ball only
   for (const SpritePart& sp : s_parts)
      if (sp.kind == "palla" && !plain)
      {
         const Frame* best = &sp.frames[0];
         for (const Frame& f : sp.frames)
            if (sqrf(f.bx - p.x) + sqrf(f.by - p.y) < sqrf(best->bx - p.x) + sqrf(best->by - p.y))
               best = &f;
         DrawQuad(rd, Page(*best), c.x - rx, c.y - ry, c.x + rx, c.y + ry, best->u0, best->v0, best->u1, best->v1);
         return;
      }
   DrawQuad(rd, s_palla, c.x - rx, c.y - ry, c.x + rx, c.y + ry);
}

// Patch of the static table drawn over the ball where the table is in front of it (wire rails, ramps, walls, posts)
static void DrawBallCover(RenderDevice* rd, const ModelViewProj& mvp, Ball* ball, size_t idx)
{
   if (s_dist.empty())
      return;
   const int W = (int)s_bakedW, H = (int)s_bakedH;
   const vec3& p = ball->GetPosition();
   const float r = ball->GetRadius();
   Vertex3Ds c;
   float rx;
   ProjectBall(mvp, p, r, c.x, c.y, rx);
   rx *= 1.35f; // margin: perspective silhouette, soft edge and grown cover
   const RenderTarget* const out = g_pplayer->m_renderer->GetPrimaryView()->GetOutput();
   const float ry = s_haveVP ? rx * s_bakedW / s_bakedH : rx * (float)out->GetWidth() / (float)out->GetHeight();
   const int x0 = std::max(0, (int)floorf((c.x - rx + 1.f) * 0.5f * (float)W)), x1 = std::min(W, (int)ceilf((c.x + rx + 1.f) * 0.5f * (float)W));
   const int y0 = std::max(0, (int)floorf((1.f - (c.y + ry)) * 0.5f * (float)H)), y1 = std::min(H, (int)ceilf((1.f - (c.y - ry)) * 0.5f * (float)H));
   const int w = std::min(x1 - x0, PATCH), h = std::min(y1 - y0, PATCH);
   if (w <= 0 || h <= 0)
      return;
   if (s_covers.size() <= idx)
      s_covers.resize(idx + 1);
   Cover& cv = s_covers[idx];
   std::shared_ptr<BaseTexture>& tex = cv.tex[s_coverFrame % COVER_RING];
   if (cv.pixels.empty())
      cv.pixels.assign((size_t)PATCH * PATCH * 4, 0);
   if (!tex)
   {
      tex = BaseTexture::Create(PATCH, PATCH, BaseTexture::SRGBA);
   }
   const float rc = r * 1.12f; // the ball image has a soft edge a bit outside the radius: covered too (no thin ring)
   const float oc[3] = { p.x - s_cam[0], p.y - s_cam[1], p.z - s_cam[2] };
   const float oc2 = oc[0] * oc[0] + oc[1] * oc[1] + oc[2] * oc[2];
   const uint8_t* const fondo = static_cast<const uint8_t*>(s_fondoCpu->data());
   const float* const m = s_invVP; // row vector convention: [x y z 1] * m
   bool any = false;
   static uint8_t hit[PATCH * PATCH];
   for (int y = 0; y < h; y++)
   {
      const float Y = 1.f - ((float)(y0 + y) + 0.5f) / (float)H * 2.f;
      for (int x = 0; x < w; x++)
      {
         const float X = ((float)(x0 + x) + 0.5f) / (float)W * 2.f - 1.f;
         float q[4];
         for (int k = 0; k < 4; k++)
            q[k] = X * m[k] + Y * m[4 + k] + s_zNear * m[8 + k] + m[12 + k];
         float d[3] = { q[0] / q[3] - s_cam[0], q[1] / q[3] - s_cam[1], q[2] / q[3] - s_cam[2] };
         const float len = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
         uint8_t& c = hit[y * PATCH + x];
         c = 0;
         if (len <= 0.f)
            continue;
         const float b = (oc[0] * d[0] + oc[1] * d[1] + oc[2] * d[2]) / len;
         const float disc = b * b - (oc2 - rc * rc);
         if (disc <= 0.f)
            continue; // the ray misses the ball
         const size_t i = (size_t)(y0 + y) * W + (x0 + x);
         if (s_dist[i] < b - sqrtf(disc) - 0.5f) // the table is in front of the ball surface
         {
            c = 1;
            any = true;
         }
      }
   }
   if (!any)
      return;
   // Covered pixels grown by 2 pixels: the soft edge of the ball image and the filtering when the image is scaled to the
   // screen would show a thin dotted ring around a hidden ball (the cover is the table itself: covering a bit more is harmless)
   constexpr int GROW = 2;
   for (int y = 0; y < h; y++)
      for (int x = 0; x < w; x++)
      {
         bool cov = false;
         for (int dy = -GROW; dy <= GROW && !cov; dy++)
            for (int dx = -GROW; dx <= GROW && !cov; dx++)
            {
               const int yy = y + dy, xx = x + dx;
               cov = yy >= 0 && yy < h && xx >= 0 && xx < w && hit[yy * PATCH + xx];
            }
         // Transparent pixels keep the table color too: no dark fringe when the patch is filtered
         uint8_t* const o = &cv.pixels[((size_t)y * PATCH + x) * 4];
         memcpy(o, fondo + ((size_t)(y0 + y) * W + (x0 + x)) * 4, 3);
         o[3] = cov ? 255 : 0;
      }
   BaseTexture::Update(tex, PATCH, PATCH, BaseTexture::SRGBA, cv.pixels.data());
   rd->m_texMan.SetDirty(tex.get());
   Layer l;
   l.sampler = rd->m_texMan.LoadTexture(tex.get(), true);
   DrawQuad(rd, l, (float)x0 / (float)W * 2.f - 1.f, 1.f - (float)(y0 + h) / (float)H * 2.f, (float)(x0 + w) / (float)W * 2.f - 1.f, 1.f - (float)y0 / (float)H * 2.f,
      0.f, 0.f, (float)w / (float)PATCH, (float)h / (float)PATCH);
}

// Plain colored quad in clip space (no texture)
static void DrawRect(RenderDevice* rd, float x0, float y0, float x1, float y1, const vec4& color)
{
   const Vertex3D_NoTex2 v[4] = {
      { x1, y1, 0.f, 0.f, 0.f, 1.f, 1.f, 0.f },
      { x0, y1, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f },
      { x1, y0, 0.f, 0.f, 0.f, 1.f, 1.f, 1.f },
      { x0, y0, 0.f, 0.f, 0.f, 1.f, 0.f, 1.f } };
   Shader* const sh = rd->m_DMDShader;
   sh->SetVector(ShaderUniform::vColor_Intensity, &color);
   sh->SetTechnique(ShaderTechnique::basic_noDMD_notex);
   sh->SetVector(ShaderUniform::glassArea, 0.f, 0.f, 1.f, 1.f);
   sh->SetVector(ShaderUniform::glassPad, 0.f, 0.f, 0.f, 0.f);
   rd->DrawTexturedQuad(sh, v, true, NextDepth());
}

// Tiny FPS counter: 7 segment digits made of plain quads, averaged every half second (almost free to draw)
static void DrawFPS(RenderDevice* rd, const RenderTarget* out)
{
   using clock = std::chrono::steady_clock;
   static clock::time_point s_start = clock::now();
   static int s_frames = 0, s_fps = 0;
   s_frames++;
   const double dt = std::chrono::duration<double>(clock::now() - s_start).count();
   if (dt >= 0.5)
   {
      s_fps = (int)(s_frames / dt + 0.5);
      s_frames = 0;
      s_start = clock::now();
   }
   // Segments: a(top) b(top right) c(bottom right) d(bottom) e(bottom left) f(top left) g(middle)
   static const unsigned char seg[10] = { 0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F };
   const float px = 2.f / (float)out->GetWidth(), py = 2.f / (float)out->GetHeight(); // one pixel in clip space
   // Size relative to the output width, so it reads the same on a phone and on a PC window
   const float k = (float)out->GetWidth() / 450.f;
   const float w = 14.f * k * px, h = 26.f * k * py, t = 3.5f * k * px, ty = 3.5f * k * py, gap = 6.f * k * px;
   const vec4 color = s_fps >= 55 ? vec4(0.f, 1.f, 0.f, 1.f) : s_fps >= 30 ? vec4(1.f, 0.8f, 0.f, 1.f) : vec4(1.f, 0.f, 0.f, 1.f);
   const string txt = std::to_string(std::min(s_fps, 999));
   // Top right corner of the table area (below the band), away from the phone status bar and camera
   float x = 1.f - (float)txt.size() * (w + gap) - 14.f * k * px;
   const float band = RenderView::GetPlayfieldTopBand(g_pplayer->m_ptable);
   const float top = 1.f - 2.f * band - 10.f * k * py;
   DrawRect(rd, x - 6.f * px, top - h - 6.f * py, x + (float)txt.size() * (w + gap) + 2.f * px, top + 6.f * py, vec4(0.f, 0.f, 0.f, 0.6f));
   for (char ch : txt)
   {
      const unsigned char m = seg[ch - '0'];
      const float l = x, r = x + w, yt = top, ym = top - h * 0.5f, yb = top - h;
      if (m & 0x01) DrawRect(rd, l, yt - ty, r, yt, color);
      if (m & 0x02) DrawRect(rd, r - t, ym, r, yt, color);
      if (m & 0x04) DrawRect(rd, r - t, yb, r, ym, color);
      if (m & 0x08) DrawRect(rd, l, yb, r, yb + ty, color);
      if (m & 0x10) DrawRect(rd, l, yb, l + t, ym, color);
      if (m & 0x20) DrawRect(rd, l, ym, l + t, yt, color);
      if (m & 0x40) DrawRect(rd, l, ym - ty * 0.5f, r, ym + ty * 0.5f, color);
      x += w + gap;
   }
}

// Baked moving parts: the frame closest to the current physical state of each part
// Flipper on a raised level (its playfield surface) above a ball passing under it, close to it on the table
static bool FlipperAboveBall(Flipper* flipper)
{
   const float base = g_pplayer->m_ptable->GetSurfaceHeight(flipper->m_d.m_szSurface, flipper->m_d.m_Center.x, flipper->m_d.m_Center.y);
   if (base < 10.f)
      return false; // flipper on the main playfield: balls are never under it
   for (Ball* ball : g_pplayer->m_vball)
   {
      const vec3& p = ball->GetPosition();
      const float dx = p.x - flipper->m_d.m_Center.x, dy = p.y - flipper->m_d.m_Center.y;
      if (ball->m_d.m_visible && p.z + ball->GetRadius() < base + 1.f && dx * dx + dy * dy < 400.f * 400.f)
         return true;
   }
   return false;
}

static bool IsState(const string& kind) { return kind == "bumper" || kind == "bersaglio" || kind == "lanciatore" || kind == "trigger"; }

// Current state of a part drawn by state (bumper ring, target movement, plunger position)
static float PartState(const SpritePart& sp)
{
   switch (sp.part->GetItemType())
   {
   case eItemBumper:
   {
      const BumperHitCircle* const hc = static_cast<Bumper*>(sp.part)->GetHitCircle();
      return hc ? hc->m_bumperanim_ringAnimOffset : 0.f;
   }
   case eItemHitTarget: return static_cast<HitTarget*>(sp.part)->GetAnimOffset();
   case eItemTrigger: return static_cast<Trigger*>(sp.part)->GetAnimOffset();
   case eItemPlunger:
   {
      const HitPlunger* const hp = static_cast<Plunger*>(sp.part)->GetHitPlunger();
      return hp ? hp->m_plungerMover.m_pos : 0.f;
   }
   default: return 0.f;
   }
}

// A part drawn by state hides a ball that is behind it (farther from the eye) and overlaps it on screen: then it is
// drawn after the balls (parts at rest used to be in the distance map; these move, so they are sorted against each ball)
static bool StatePartOverBall(const SpritePart& sp, const ModelViewProj& mvp)
{
   Vertex3Ds a;
   const PinTable* const t = g_pplayer->m_ptable;
   switch (sp.part->GetItemType())
   {
   case eItemBumper:
   {
      const Bumper* const b = static_cast<Bumper*>(sp.part);
      a = Vertex3Ds(b->m_d.m_vCenter.x, b->m_d.m_vCenter.y, t->GetSurfaceHeight(b->m_d.m_szSurface, b->m_d.m_vCenter.x, b->m_d.m_vCenter.y) + 25.f);
      break;
   }
   case eItemHitTarget:
   {
      const HitTarget* const ht = static_cast<HitTarget*>(sp.part);
      a = Vertex3Ds(ht->m_d.m_vPosition.x, ht->m_d.m_vPosition.y, ht->m_d.m_vPosition.z + 25.f);
      break;
   }
   case eItemPlunger:
   {
      const Plunger* const pl = static_cast<Plunger*>(sp.part);
      a = Vertex3Ds(pl->m_d.m_v.x, pl->m_d.m_v.y - pl->m_d.m_stroke, t->GetSurfaceHeight(pl->m_d.m_szSurface, pl->m_d.m_v.x, pl->m_d.m_v.y) + 25.f);
      break;
   }
   default: return false;
   }
   float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f; // screen rectangle of the part (baked pixels), all its frames
   for (const Frame& f : sp.frames)
      if (f.w > 0.f)
      {
         x0 = std::min(x0, f.x);
         y0 = std::min(y0, f.y);
         x1 = std::max(x1, f.x + f.w);
         y1 = std::max(y1, f.y + f.h);
      }
   const float da = sqrtf(sqrf(a.x - s_cam[0]) + sqrf(a.y - s_cam[1]) + sqrf(a.z - s_cam[2]));
   for (Ball* ball : g_pplayer->m_vball)
   {
      if (!ball->m_d.m_visible)
         continue;
      const vec3& p = ball->GetPosition();
      float cx, cy, rx;
      ProjectBall(mvp, p, ball->GetRadius(), cx, cy, rx);
      const float bx = (cx + 1.f) * 0.5f * s_bakedW, by = (1.f - cy) * 0.5f * s_bakedH, br = rx * 0.5f * s_bakedW;
      if (bx + br < x0 || bx - br > x1 || by + br < y0 || by - br > y1)
         continue;
      const float db = sqrtf(sqrf(p.x - s_cam[0]) + sqrf(p.y - s_cam[1]) + sqrf(p.z - s_cam[2]));
      if (db > da)
         return true;
   }
   return false;
}

// One sprite moved by the game (D-030): its four corners (baked pixels) turned around the pivot (flippers) or squeezed
// across the axis (spinners and gates: seen from above the plate gets thinner as it turns, then shows on the other side)
static void DrawMovedSprite(RenderDevice* rd, const Frame& f, float value)
{
   const Layer& l = Page(f);
   if (!l.sampler)
      return;
   const float cx[4] = { f.x + f.w, f.x, f.x + f.w, f.x }, cy[4] = { f.y, f.y, f.y + f.h, f.y + f.h }; // as DrawQuad: TR, TL, BR, BL
   const float uu[4] = { f.u1, f.u0, f.u1, f.u0 }, vv[4] = { f.v0, f.v0, f.v1, f.v1 };
   Vertex3D_NoTex2 v[4];
   float s = 1.f, c = 1.f, k = 1.f;
   if (f.mode == 1)
   {
      const float d = (value - f.value) * f.sense;
      s = sinf(d);
      c = cosf(d);
   }
   else
   {
      const float base = sinf(f.value);
      k = fabsf(base) > 1e-3f ? sinf(value) / base : 1.f;
      if (fabsf(k) < f.smin)
         k = k < 0.f ? -f.smin : f.smin;
   }
   for (int i = 0; i < 4; i++)
   {
      const float dx = cx[i] - f.px, dy = cy[i] - f.py;
      float x, y;
      if (f.mode == 1)
      {
         x = f.px + dx * c - dy * s;
         y = f.py + dx * s + dy * c;
      }
      else
      {
         const float t = dx * f.ax + dy * f.ay, n = -dx * f.ay + dy * f.ax; // along / across the axis
         x = f.px + f.ax * t - f.ay * n * k;
         y = f.py + f.ay * t + f.ax * n * k;
      }
      v[i] = { x / s_bakedW * 2.f - 1.f, 1.f - y / s_bakedH * 2.f, 0.f, 0.f, 0.f, 1.f, uu[i], vv[i] };
   }
   FitVerts(v, 4);
   Shader* const sh = rd->m_DMDShader;
   const vec4 white(1.f, 1.f, 1.f, 1.f);
   sh->SetVector(ShaderUniform::vColor_Intensity, &white);
   sh->SetTechnique(ShaderTechnique::basic_noDMD);
   sh->SetTexture(ShaderUniform::tex_sprite, l.sampler, SamplerFilter::SF_BILINEAR, SamplerAddressMode::SA_CLAMP, SamplerAddressMode::SA_CLAMP);
   sh->SetVector(ShaderUniform::glassArea, 0.f, 0.f, 1.f, 1.f);
   sh->SetVector(ShaderUniform::glassPad, 0.f, 0.f, 0.f, 0.f);
   rd->DrawTexturedQuad(sh, v, true, NextDepth());
}

// overBalls: second pass after the balls: flippers of a raised level with a ball passing under them, and parts drawn by
// state that are in front of a ball
static void DrawParts(RenderDevice* rd, const ModelViewProj& mvp, bool overBalls = false)
{
   for (const SpritePart& sp : s_parts)
   {
      float value;
      if (sp.kind == "riposo" || sp.kind == "palla")
         continue; // drawn by DrawRestLayer / DrawBall
      if (IsState(sp.kind))
      {
         if (StatePartOverBall(sp, mvp) != overBalls)
            continue;
      }
      else if (overBalls && (sp.kind != "flipper" || !FlipperAboveBall(static_cast<Flipper*>(sp.part))))
         continue;
      if (sp.kind == "flipper")
      {
         Flipper* const flipper = static_cast<Flipper*>(sp.part);
         HitFlipper* const hf = flipper->GetHitFlipper();
         if (!hf) // Invisible flippers too: their baked images hold the decorations the script moves with them
            continue;
         value = hf->m_flipperMover.m_angleCur;
      }
      else if (sp.kind == "spinner")
      {
         const HitSpinner* const hs = static_cast<Spinner*>(sp.part)->GetHitSpinner();
         if (!hs)
            continue;
         value = hs->m_spinnerMover.m_angle;
      }
      else if (sp.kind == "cancello")
      {
         const HitGate* const hg = static_cast<Gate*>(sp.part)->GetHitGate();
         if (!hg)
            continue;
         value = hg->m_gateMover.m_angle;
      }
      else if (IsState(sp.kind))
         value = PartState(sp);
      else
         continue; // lights are drawn by DrawLights
      // Closest baked angle (spinners turn freely: the distance goes round the circle)
      auto dist = [&sp, value](const Frame& f)
      {
         float d = fabsf(f.value - value);
         if (sp.kind == "spinner")
         {
            d = fmodf(d, (float)(2.0 * M_PI));
            d = std::min(d, (float)(2.0 * M_PI) - d);
         }
         return d;
      };
      const Frame* best = &sp.frames[0];
      for (const Frame& f : sp.frames)
         if (dist(f) < dist(*best))
            best = &f;
      if (best->w <= 0.f)
         continue; // nothing to show in this state (target dropped)
      if (best->mode)
      {
         // Test only (PLAY2D_PROVA_PEZZI): flippers, spinners and gates swing by themselves, to look at the moved sprites
         static const bool swing = std::getenv("PLAY2D_PROVA_PEZZI") != nullptr;
         if (swing)
         {
            const float w = 0.5f + 0.5f * sinf((float)s_logFrame * 0.05f);
            if (sp.kind == "flipper")
            {
               const HitFlipper* const hf = static_cast<Flipper*>(sp.part)->GetHitFlipper();
               value = hf->m_flipperMover.m_angleStart + (hf->m_flipperMover.m_angleEnd - hf->m_flipperMover.m_angleStart) * w;
            }
            else
               value = (float)s_logFrame * 0.03f;
         }
         DrawMovedSprite(rd, *best, value);
         continue;
      }
      const float x0 = best->x / s_bakedW * 2.f - 1.f, x1 = (best->x + best->w) / s_bakedW * 2.f - 1.f;
      const float yTop = 1.f - best->y / s_bakedH * 2.f, yBot = 1.f - (best->y + best->h) / s_bakedH * 2.f;
      DrawQuad(rd, Page(*best), x0, yBot, x1, yTop, best->u0, best->v0, best->u1, best->v1);
   }
}

// Moving parts at rest (bumpers, targets, toys...) baked in one layer, over the static table
static void DrawRestLayer(RenderDevice* rd)
{
   for (const SpritePart& sp : s_parts)
      if (sp.kind == "riposo")
      {
         const Frame& fr = sp.frames[0];
         DrawQuad(rd, Page(fr), fr.x / s_bakedW * 2.f - 1.f, 1.f - (fr.y + fr.h) / s_bakedH * 2.f, (fr.x + fr.w) / s_bakedW * 2.f - 1.f, 1.f - fr.y / s_bakedH * 2.f, fr.u0, fr.v0, fr.u1, fr.v1);
      }
}

// Baked lights: additive images, scaled by the current light intensity given by VPX (same sequences, blinks and fades)
static void DrawLights(RenderDevice* rd)
{
   if (s_atlas.empty())
      return;
   Shader* const sh = rd->m_DMDShader;
   sh->SetTechnique(ShaderTechnique::basic_noDMD);
   sh->SetVector(ShaderUniform::glassArea, 0.f, 0.f, 1.f, 1.f);
   sh->SetVector(ShaderUniform::glassPad, 0.f, 0.f, 0.f, 0.f);
   rd->SetRenderState(RenderState::SRCBLEND, RenderState::SRC_ALPHA);
   rd->SetRenderState(RenderState::DESTBLEND, RenderState::ONE);
   s_litCount = 0;
   for (const SpritePart& sp : s_parts)
   {
      if (sp.kind != "luce")
         continue;
      const Light* const light = static_cast<const Light*>(sp.part);
      const float full = light->m_d.m_intensity * light->m_d.m_intensity_scale;
      static const bool allOn = std::getenv("PLAY2D_LUCI_TUTTE") != nullptr; // test: every light at full intensity
      const float f = allOn ? 1.f : full > 0.f ? std::min(light->m_currentIntensity / full, 1.f) : 0.f;
      if (f < 0.004f)
         continue;
      s_litCount++;
      const Frame& fr = sp.frames[0];
      const float x0 = fr.x / s_bakedW * 2.f - 1.f, x1 = (fr.x + fr.w) / s_bakedW * 2.f - 1.f;
      const float yTop = 1.f - fr.y / s_bakedH * 2.f, yBot = 1.f - (fr.y + fr.h) / s_bakedH * 2.f;
      Vertex3D_NoTex2 v[4] = {
         { x1, yTop, 0.f, 0.f, 0.f, 1.f, fr.u1, fr.v0 },
         { x0, yTop, 0.f, 0.f, 0.f, 1.f, fr.u0, fr.v0 },
         { x1, yBot, 0.f, 0.f, 0.f, 1.f, fr.u1, fr.v1 },
         { x0, yBot, 0.f, 0.f, 0.f, 1.f, fr.u0, fr.v1 } };
      FitVerts(v, 4);
      const vec4 c(1.f, 1.f, 1.f, f);
      sh->SetTechnique(ShaderTechnique::basic_noDMD);
      if (!Page(fr).sampler)
         continue;
      sh->SetTexture(ShaderUniform::tex_sprite, Page(fr).sampler, SamplerFilter::SF_BILINEAR, SamplerAddressMode::SA_CLAMP, SamplerAddressMode::SA_CLAMP);
      sh->SetVector(ShaderUniform::glassArea, 0.f, 0.f, 1.f, 1.f);
      sh->SetVector(ShaderUniform::glassPad, 0.f, 0.f, 0.f, 0.f);
      sh->SetVector(ShaderUniform::vColor_Intensity, &c);
      rd->SetRenderState(RenderState::ALPHABLENDENABLE, RenderState::RS_TRUE);
      rd->SetRenderState(RenderState::SRCBLEND, RenderState::SRC_ALPHA);
      rd->SetRenderState(RenderState::DESTBLEND, RenderState::ONE);
      rd->DrawTexturedQuad(sh, v, true, NextDepth());
   }
   rd->SetRenderState(RenderState::DESTBLEND, RenderState::INVSRC_ALPHA);
   if ((s_logFrame++ % 300) == 0)
      PLOGI << "Play2D: lights lit this frame " << s_litCount;
}

// Flashers drawn live as projected textured quads (no lighting): current image, color, opacity and blend mode
static void DrawFlashers(RenderDevice* rd, const ModelViewProj& mvp)
{
   Shader* const sh = rd->m_DMDShader;
   sh->SetTechnique(ShaderTechnique::basic_noDMD);
   sh->SetVector(ShaderUniform::glassArea, 0.f, 0.f, 1.f, 1.f);
   sh->SetVector(ShaderUniform::glassPad, 0.f, 0.f, 0.f, 0.f);
   for (Flasher* fl : s_flashers)
   {
      const FlasherData& d = fl->m_d;
      if (!d.m_isVisible || (fl->m_lockedByLS && !fl->m_inPlayState) || d.m_renderMode != FlasherData::RenderMode::FLASHER || d.m_color == 0)
         continue;
      float alpha = (float)d.m_alpha;
      if (!d.m_szLightmap.empty())
         if (const Light* const lm = g_pplayer->m_ptable->GetLight(d.m_szLightmap))
            alpha *= (lm->m_d.m_intensity != 0.f && lm->m_d.m_intensity_scale != 0.f) ? lm->m_currentIntensity / (lm->m_d.m_intensity * lm->m_d.m_intensity_scale) : 0.f;
      const float opacity = std::min(alpha * d.m_intensity_scale / 100.f, 1.f);
      if (opacity <= 0.f)
         continue;
      Texture* const img = g_pplayer->m_ptable->GetImage(d.m_szImageA);
      if (!img)
         continue;
      Vertex3D_NoTex2 q[4];
      if (!fl->GetPlay2DQuad(q))
         continue;
      for (auto& v : q)
      {
         if (s_haveVP)
         {
            // Baking camera, as the balls: always aligned with the baked images
            double c[4];
            for (int k = 0; k < 4; k++)
               c[k] = v.x * s_vp[k] + v.y * s_vp[4 + k] + v.z * s_vp[8 + k] + s_vp[12 + k];
            v.x = (float)(c[0] / c[3]);
            v.y = (float)(c[1] / c[3]);
         }
         else
         {
            Vertex3Ds p(v.x, v.y, v.z);
            mvp.GetModelViewProj(0).MultiplyVector(p);
            v.x = p.x;
            v.y = p.y;
         }
         v.z = 0.f;
      }
      FitVerts(q, 4);
      // Outline order p0 p1 p2 p3 -> triangle strip p0 p1 p3 p2
      const Vertex3D_NoTex2 strip[4] = { q[0], q[1], q[3], q[2] };
      const vec4 color((float)(d.m_color & 0xFF) / 255.f, (float)((d.m_color >> 8) & 0xFF) / 255.f, (float)((d.m_color >> 16) & 0xFF) / 255.f, opacity);
      sh->SetVector(ShaderUniform::vColor_Intensity, &color);
      sh->SetTexture(ShaderUniform::tex_sprite, rd->m_texMan.LoadTexture(img, true), SamplerFilter::SF_BILINEAR, SamplerAddressMode::SA_CLAMP, SamplerAddressMode::SA_CLAMP);
      rd->SetRenderState(RenderState::SRCBLEND, RenderState::SRC_ALPHA);
      rd->SetRenderState(RenderState::DESTBLEND, d.m_addBlend != FlasherData::AB_NONE ? RenderState::ONE : RenderState::INVSRC_ALPHA);
      rd->DrawTexturedQuad(sh, strip, true, NextDepth());
   }
   rd->SetRenderState(RenderState::SRCBLEND, RenderState::SRC_ALPHA);
   rd->SetRenderState(RenderState::DESTBLEND, RenderState::INVSRC_ALPHA);
}

// Test only (PLAY2D_PROVA_GRIGLIA, also in 3D to compare): balls held still on a grid of the playfield, to look at how
// they are covered. PLAY2D_PROVA_GRIGLIA=alto: dense grid on the upper part of the table
void TestGrid()
{
   static vector<std::pair<Ball*, Vertex3Ds>> s_test;
   static bool s_testDone = false;
   if (!g_pplayer)
      return;
   // PLAY2D_LANCIO=speed: a ball shot up from the plunger at start; PLAY2D_REGISTRA=file: every ball position (x y z) of each frame
   if (const char* const rec = std::getenv("PLAY2D_REGISTRA"))
   {
      static std::ofstream s_rec(rec, std::ios::trunc);
      static int s_frame = 0;
      static bool s_launched = false;
      s_frame++;
      if (const char* const v = std::getenv("PLAY2D_LANCIO"); v && !s_launched && s_frame > 120)
      {
         s_launched = true;
         for (IEditable* part : g_pplayer->m_ptable->GetParts())
            if (part->GetItemType() == eItemPlunger)
            {
               const Plunger* const pl = static_cast<Plunger*>(part);
               const float z = g_pplayer->m_ptable->GetSurfaceHeight(pl->m_d.m_szSurface, pl->m_d.m_v.x, pl->m_d.m_v.y) + 25.f;
               g_pplayer->CreateBall(pl->m_d.m_v.x, pl->m_d.m_v.y - pl->m_d.m_stroke - 30.f, z, 0.f, -(float)atof(v), 0.f, 25.f, 1.f);
               break;
            }
      }
      for (Ball* b : g_pplayer->m_vball)
         s_rec << s_frame << ' ' << (size_t)b << ' ' << b->GetPosition().x << ' ' << b->GetPosition().y << ' ' << b->GetPosition().z << '\n';
      s_rec.flush();
      // PLAY2D_CATTURE=folder too: a screenshot every 2 frames while the launched ball moves (60 of them)
      static int s_shots = 0;
      if (const char* const dir = std::getenv("PLAY2D_CATTURE"); dir && s_launched && s_frame % 2 == 0 && s_shots < 60)
      {
         char name[32];
         snprintf(name, sizeof(name), "m%03d_%04d.png", s_shots++, s_frame);
         g_pplayer->m_renderer->m_renderDevice->CaptureScreenshot({ g_pplayer->m_playfieldWnd }, { std::filesystem::path(dir) / name }, [](bool) { }, 1);
      }
   }
   // PLAY2D_RIPRODUCI=file (x y z per line) + PLAY2D_CATTURE=folder: one ball held at each position in turn, a screenshot
   // of each (same images in 3D and in 2D, to compare a recorded launch frame by frame); the app closes at the end
   if (const char* const rep = std::getenv("PLAY2D_RIPRODUCI"))
   {
      static vector<Vertex3Ds> s_pos;
      static Ball* s_ball = nullptr;
      static size_t s_k = 0;
      static int s_settle = 0;
      static std::atomic<bool> s_busy { false };
      if (s_pos.empty())
      {
         std::ifstream f(rep);
         float x, y, z;
         while (f >> x >> y >> z)
            s_pos.emplace_back(x, y, z);
      }
      if (++s_settle < 180 || s_pos.empty())
         return;
      if (!s_ball)
         s_ball = g_pplayer->CreateBall(s_pos[0].x, s_pos[0].y, s_pos[0].z, 0.f, 0.f, 0.f, 25.f, 1.f);
      s_ball->SetPosition(s_pos[std::min(s_k, s_pos.size() - 1)]);
      s_ball->SetVelocity(vec3(0.f, 0.f, 0.f));
      if (s_busy)
         return;
      if (s_k >= s_pos.size())
      {
         g_pplayer->SetCloseState(Player::CS_CLOSE_APP);
         return;
      }
      char name[32];
      snprintf(name, sizeof(name), "f%03d.png", (int)s_k);
      s_busy = true;
      g_pplayer->m_renderer->m_renderDevice->CaptureScreenshot({ g_pplayer->m_playfieldWnd }, { std::filesystem::path(std::getenv("PLAY2D_CATTURE")) / name },
         [](bool) { s_k++; s_busy = false; }, 4);
      return;
   }
   // PLAY2D_COLPO=bumper name: a ball shot at that bumper at start; every frame the lights near it and the ring are logged
   if (const char* const target = std::getenv("PLAY2D_COLPO"))
   {
      static int s_f = 0;
      static Bumper* s_b = nullptr;
      if (++s_f == 120)
         for (IEditable* part : g_pplayer->m_ptable->GetParts())
            if (part->GetItemType() == eItemBumper && part->GetName() == target)
            {
               s_b = static_cast<Bumper*>(part);
               const float z = g_pplayer->m_ptable->GetSurfaceHeight(s_b->m_d.m_szSurface, s_b->m_d.m_vCenter.x, s_b->m_d.m_vCenter.y) + 25.f;
               g_pplayer->CreateBall(s_b->m_d.m_vCenter.x + (float)atof(std::getenv("PLAY2D_COLPO_DX") ? std::getenv("PLAY2D_COLPO_DX") : "0"), s_b->m_d.m_vCenter.y + 110.f, z, 0.f, -(float)atof(std::getenv("PLAY2D_COLPO_V") ? std::getenv("PLAY2D_COLPO_V") : "20"), 0.f, 25.f, 1.f);
            }
      if (const char* const dir = std::getenv("PLAY2D_CATTURE"); dir && (s_f == 115 || s_f == 125))
         g_pplayer->m_renderer->m_renderDevice->CaptureScreenshot({ g_pplayer->m_playfieldWnd }, { std::filesystem::path(dir) / ("colpo_" + std::to_string(s_f) + ".png") }, [](bool) { }, 1);
      if (s_b && s_f < 300)
      {
         std::ostringstream o;
         o << "Play2D test frame " << s_f << " ring " << (s_b->GetHitCircle() ? s_b->GetHitCircle()->m_bumperanim_ringAnimOffset : 0.f);
         for (IEditable* part : g_pplayer->m_ptable->GetParts())
            if (part->GetItemType() == eItemLight)
            {
               const Light* const l = static_cast<Light*>(part);
               const float dx = l->m_d.m_vCenter.x - s_b->m_d.m_vCenter.x, dy = l->m_d.m_vCenter.y - s_b->m_d.m_vCenter.y;
               if (dx * dx + dy * dy < 150.f * 150.f && l->m_currentIntensity > 0.001f)
                  o << ' ' << part->GetName() << '=' << l->m_currentIntensity;
            }
         PLOGI << o.str();
      }
   }
   const char* const mode = std::getenv("PLAY2D_PROVA_GRIGLIA");
   if (!mode)
      return;
   if (!s_testDone)
   {
      s_testDone = true;
      const PinTable* const t = g_pplayer->m_ptable;
      vector<float> ys, xs;
      if (string(mode).rfind("punti:", 0) == 0)
      {
         // Balls held at the positions listed in a file (x y z per line), e.g. taken from a recorded launch
         std::ifstream f(string(mode).substr(6));
         float x, y, z;
         while (f >> x >> y >> z)
            s_test.push_back({ g_pplayer->CreateBall(x, y, z, 0.f, 0.f, 0.f, 25.f, 1.f), Vertex3Ds(x, y, z) });
      }
      else if (string(mode) == "alto")
      {
         for (float f = 0.04f; f < 0.40f; f += 0.045f)
            ys.push_back(f);
         for (float f = 0.07f; f < 0.95f; f += 0.1f)
            xs.push_back(f);
      }
      else
      {
         ys = { 0.08f, 0.16f, 0.24f, 0.32f, 0.42f, 0.55f, 0.7f };
         xs = { 0.12f, 0.27f, 0.42f, 0.57f, 0.72f, 0.87f };
      }
      for (float fy : ys)
         for (float fx : xs)
         {
            const Vertex3Ds pos(t->m_left + (t->m_right - t->m_left) * fx, t->m_top + (t->m_bottom - t->m_top) * fy, 25.f);
            s_test.push_back({ g_pplayer->CreateBall(pos.x, pos.y, pos.z, 0.f, 0.f, 0.f, 25.f, 1.f), pos });
         }
   }
   for (auto& [b, pos] : s_test)
   {
      b->SetPosition(pos);
      b->SetVelocity(vec3(0.f, 0.f, 0.f));
   }
}

void Render(RenderView* view, bool runGameLogic)
{
   Renderer* const r = g_pplayer->m_renderer.get();
   RenderDevice* const rd = r->m_renderDevice;
   RenderTarget* const out = view->GetOutput();

   s_order = 1000000.f;
   // Keep the proportions of the baked images on any screen: fit them inside it (bars on the free sides)
   {
      const float outAspect = (float)out->GetWidth() / (float)std::max(1, out->GetHeight());
      const float bakedAspect = s_bakedW / std::max(1.f, s_bakedH);
      s_fitX = s_fitY = 1.f;
      if (s_bakedW > 1.f && fabsf(outAspect / bakedAspect - 1.f) > 0.005f)
      {
         if (outAspect > bakedAspect)
            s_fitX = bakedAspect / outAspect;
         else
            s_fitY = outAspect / bakedAspect;
      }
   }
   rd->SetRenderTarget("Play2D"s, out, false, true);
   rd->Clear(clearType::TARGET | clearType::ZBUFFER, 0x00000000);

   rd->SetRenderState(RenderState::ZENABLE, RenderState::RS_FALSE);
   rd->SetRenderState(RenderState::ZWRITEENABLE, RenderState::RS_FALSE);
   rd->SetRenderState(RenderState::CULLMODE, RenderState::CULL_NONE);
   rd->SetRenderState(RenderState::ALPHABLENDENABLE, RenderState::RS_TRUE);
   rd->SetRenderState(RenderState::SRCBLEND, RenderState::SRC_ALPHA);
   rd->SetRenderState(RenderState::DESTBLEND, RenderState::INVSRC_ALPHA);
   rd->SetRenderState(RenderState::BLENDOP, RenderState::BLENDOP_ADD);

   // Static table (already lit and tonemapped on the PC)
   // Order: static table, moving parts, balls under the 'sopra' layer (ramps, rails...), lights (they also light the ramps), balls over it
   DrawQuad(rd, s_fondo, -1.f, -1.f, 1.f, 1.f);
   DrawRestLayer(rd);
   const ModelViewProj& mvp = view->GetMVP();
   DrawParts(rd, mvp);

   // Balls on the playfield level go under the 'sopra' layer, balls on ramps over it
   if (!s_dist.empty())
   {
      // Exact cover: each ball, then the patch of the table that is in front of it
      size_t n = 0;
      s_coverFrame++;
      for (Ball* ball : g_pplayer->m_vball)
         if (ball->m_d.m_visible)
         {
            DrawBall(rd, mvp, ball);
            DrawBallCover(rd, mvp, ball, n++);
         }
      DrawParts(rd, mvp, true); // raised flippers and parts in front of a ball cover it
      static int s_camLog = 0;
      if (s_haveVP && !g_pplayer->m_vball.empty() && (s_camLog++ % 600) == 0)
      {
         // How far the live camera puts the ball from the baking camera (pixels of the baked images)
         const vec3& bp = g_pplayer->m_vball[0]->GetPosition();
         Vertex3Ds live(bp.x, bp.y, bp.z);
         mvp.GetModelViewProj(0).MultiplyVector(live);
         float bx, by, brx;
         ProjectBall(mvp, bp, g_pplayer->m_vball[0]->GetRadius(), bx, by, brx);
         PLOGI << "Play2D: live camera vs baking camera, ball off by " << (live.x - bx) * 0.5f * s_bakedW << ", " << (live.y - by) * 0.5f * s_bakedH << " px";
      }
      DrawLights(rd);
   }
   else
   {
      // Old baked folders: 'sopra' layer with a height threshold
      for (Ball* ball : g_pplayer->m_vball)
         if (ball->m_d.m_visible && ball->GetPosition().z < s_soglia)
            DrawBall(rd, mvp, ball);
      DrawQuad(rd, s_sopra, -1.f, -1.f, 1.f, 1.f);
      DrawLights(rd);
      rd->SetRenderState(RenderState::SRCBLEND, RenderState::SRC_ALPHA);
      rd->SetRenderState(RenderState::DESTBLEND, RenderState::INVSRC_ALPHA);
      for (Ball* ball : g_pplayer->m_vball)
         if (ball->m_d.m_visible && ball->GetPosition().z >= s_soglia)
            DrawBall(rd, mvp, ball);
   }

   DrawFlashers(rd, mvp);

   rd->SetRenderState(RenderState::ALPHABLENDENABLE, RenderState::RS_FALSE);

   // Keep latency low: game logic after recording the table
   if (runGameLogic)
      g_pplayer->UpdateGameLogic();

   // Embedded backglass / score view in the top band, where the export put them (same place on any screen)
   if (!r->m_renderDevice->m_outputWnd.empty())
   {
      const VPX::Window* const wnd = r->m_renderDevice->m_outputWnd[0];
      const float cw = (float)wnd->GetWidth(), ch = (float)wnd->GetHeight();
      auto place = [&](VPX::RenderOutput& o, bool have, const float* rc)
      {
         if (!have || o.GetMode() != VPX::RenderOutput::OM_EMBEDDED || !o.GetEmbeddedWindow())
            return;
         const float left = (1.f - s_fitX) * 0.5f, top = (1.f - s_fitY) * 0.5f;
         o.GetEmbeddedWindow()->SetPos((int)lroundf((left + rc[0] * s_fitX) * cw), (int)lroundf((top + rc[1] * s_fitY) * ch));
         o.GetEmbeddedWindow()->SetSize((int)lroundf(rc[2] * s_fitX * cw), (int)lroundf(rc[3] * s_fitY * ch));
      };
      place(g_pplayer->m_backglassOutput, s_haveBackglassRect, s_backglassRect);
      place(g_pplayer->m_scoreViewOutput, s_haveScoreRect, s_scoreRect);
   }
   r->RenderEmbeddedAncillaryWindows(out);

   // FPS counter, top left of the band (setting ShowFPS)
   if (g_pplayer->m_ptable->GetSettings().GetPlayer_ShowFPS() != 0)
   {
      rd->SetRenderTarget("Play2D FPS"s, out, true, true);
      rd->SetRenderState(RenderState::ZENABLE, RenderState::RS_FALSE);
      rd->SetRenderState(RenderState::CULLMODE, RenderState::CULL_NONE);
      rd->SetRenderState(RenderState::ALPHABLENDENABLE, RenderState::RS_TRUE);
      rd->SetRenderState(RenderState::SRCBLEND, RenderState::SRC_ALPHA);
      rd->SetRenderState(RenderState::DESTBLEND, RenderState::INVSRC_ALPHA);
      DrawFPS(rd, out);
      rd->SetRenderState(RenderState::ALPHABLENDENABLE, RenderState::RS_FALSE);
   }
}

}
