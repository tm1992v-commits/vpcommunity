// license:GPLv3+
// Play2D: see Play2D.h

#include "core/stdafx.h"
#include "Play2D.h"

#include "core/player.h"
#include "parts/ball.h"
#include "parts/flasher.h"
#include "parts/flipper.h"
#include "parts/light.h"
#include "physics/hitflipper.h"
#include "parts/pintable.h"
#include "renderer/RenderDevice.h"
#include "renderer/Renderer.h"
#include "renderer/RenderView.h"
#include "renderer/Texture.h"

#include <chrono>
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
static Layer s_atlas;
static float s_bakedW = 1.f, s_bakedH = 1.f; // Pixel size of the baked images (sprite rectangles are given in these pixels)

// One baked frame of a moving part: its state value, where it goes on screen (baked pixels) and where it is in the atlas
struct Frame
{
   float value, x, y, w, h, u0, v0, u1, v1;
   float bx = 0.f, by = 0.f; // ball frames: playfield position where the ball was baked
};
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
         LoadLayer(s_atlas, folder / "atlas.png");
         try
         {
            std::ifstream f(folder / "play2d.json");
            const nlohmann::json j = nlohmann::json::parse(f);
            s_soglia = j.value("soglia_sopra", s_soglia);
            s_bakedW = j.value("larghezza", 1.f);
            s_bakedH = j.value("altezza", 1.f);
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
                     sp.frames.push_back({ jf.value("valore", 0.f), jf.value("x", 0.f), jf.value("y", 0.f), jf.value("w", 0.f), jf.value("h", 0.f), jf.value("u0", 0.f),
                        jf.value("v0", 0.f), jf.value("u1", 0.f), jf.value("v1", 0.f), jf.value("bx", 0.f), jf.value("by", 0.f) });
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
   s_parts.clear();
   s_flashers.clear();
   for (Layer* l : { &s_fondo, &s_sopra, &s_palla, &s_atlas })
   {
      if (l->tex && g_pplayer && g_pplayer->m_renderer)
         g_pplayer->m_renderer->m_renderDevice->m_texMan.UnloadTexture(l->tex);
      delete l->tex;
      l->tex = nullptr;
      l->sampler = nullptr;
   }
   s_state = -1;
   s_table = nullptr;
}

// Textured quad in clip space ([-1,1], y up), with alpha blending
static void DrawQuad(RenderDevice* rd, const Layer& l, float x0, float y0, float x1, float y1, float u0 = 0.f, float v0 = 0.f, float u1 = 1.f, float v1 = 1.f)
{
   if (!l.sampler)
      return;
   // (x0,y0) bottom left, (x1,y1) top right in clip space; v0 is the top row of the image
   const Vertex3D_NoTex2 v[4] = {
      { x1, y1, 0.f, 0.f, 0.f, 1.f, u1, v0 },
      { x0, y1, 0.f, 0.f, 0.f, 1.f, u0, v0 },
      { x1, y0, 0.f, 0.f, 0.f, 1.f, u1, v1 },
      { x0, y0, 0.f, 0.f, 0.f, 1.f, u0, v1 } };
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
   Vertex3Ds c(p.x, p.y, p.z), e(p.x + r, p.y, p.z);
   mvp.GetModelViewProj(0).MultiplyVector(c);
   mvp.GetModelViewProj(0).MultiplyVector(e);
   const float rx = fabsf(e.x - c.x);
   const RenderTarget* const out = g_pplayer->m_renderer->GetPrimaryView()->GetOutput();
   const float ry = rx * (float)out->GetWidth() / (float)out->GetHeight();
   // Baked VPX ball (metal and reflections) closest to the current position, stretched to the current projected size
   for (const SpritePart& sp : s_parts)
      if (sp.kind == "palla")
      {
         const Frame* best = &sp.frames[0];
         for (const Frame& f : sp.frames)
            if (sqrf(f.bx - p.x) + sqrf(f.by - p.y) < sqrf(best->bx - p.x) + sqrf(best->by - p.y))
               best = &f;
         DrawQuad(rd, s_atlas, c.x - rx, c.y - ry, c.x + rx, c.y + ry, best->u0, best->v0, best->u1, best->v1);
         return;
      }
   DrawQuad(rd, s_palla, c.x - rx, c.y - ry, c.x + rx, c.y + ry);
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
static void DrawParts(RenderDevice* rd)
{
   for (const SpritePart& sp : s_parts)
   {
      float value;
      if (sp.kind == "riposo" || sp.kind == "palla")
         continue; // drawn by DrawRestLayer / DrawBall
      if (sp.kind == "flipper")
      {
         Flipper* const flipper = static_cast<Flipper*>(sp.part);
         HitFlipper* const hf = flipper->GetHitFlipper();
         if (!hf) // Invisible flippers too: their baked images hold the decorations the script moves with them
            continue;
         value = hf->m_flipperMover.m_angleCur;
      }
      else
         continue; // lights are drawn by DrawLights
      const Frame* best = &sp.frames[0];
      for (const Frame& f : sp.frames)
         if (fabsf(f.value - value) < fabsf(best->value - value))
            best = &f;
      const float x0 = best->x / s_bakedW * 2.f - 1.f, x1 = (best->x + best->w) / s_bakedW * 2.f - 1.f;
      const float yTop = 1.f - best->y / s_bakedH * 2.f, yBot = 1.f - (best->y + best->h) / s_bakedH * 2.f;
      DrawQuad(rd, s_atlas, x0, yBot, x1, yTop, best->u0, best->v0, best->u1, best->v1);
   }
}

// Moving parts at rest (bumpers, targets, toys...) baked in one layer, over the static table
static void DrawRestLayer(RenderDevice* rd)
{
   for (const SpritePart& sp : s_parts)
      if (sp.kind == "riposo")
      {
         const Frame& fr = sp.frames[0];
         DrawQuad(rd, s_atlas, fr.x / s_bakedW * 2.f - 1.f, 1.f - (fr.y + fr.h) / s_bakedH * 2.f, (fr.x + fr.w) / s_bakedW * 2.f - 1.f, 1.f - fr.y / s_bakedH * 2.f, fr.u0, fr.v0, fr.u1, fr.v1);
      }
}

// Baked lights: additive images, scaled by the current light intensity given by VPX (same sequences, blinks and fades)
static void DrawLights(RenderDevice* rd)
{
   if (!s_atlas.sampler)
      return;
   Shader* const sh = rd->m_DMDShader;
   sh->SetTechnique(ShaderTechnique::basic_noDMD);
   sh->SetTexture(ShaderUniform::tex_sprite, s_atlas.sampler, SamplerFilter::SF_BILINEAR, SamplerAddressMode::SA_CLAMP, SamplerAddressMode::SA_CLAMP);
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
      const Vertex3D_NoTex2 v[4] = {
         { x1, yTop, 0.f, 0.f, 0.f, 1.f, fr.u1, fr.v0 },
         { x0, yTop, 0.f, 0.f, 0.f, 1.f, fr.u0, fr.v0 },
         { x1, yBot, 0.f, 0.f, 0.f, 1.f, fr.u1, fr.v1 },
         { x0, yBot, 0.f, 0.f, 0.f, 1.f, fr.u0, fr.v1 } };
      const vec4 c(1.f, 1.f, 1.f, f);
      sh->SetTechnique(ShaderTechnique::basic_noDMD);
      sh->SetTexture(ShaderUniform::tex_sprite, s_atlas.sampler, SamplerFilter::SF_BILINEAR, SamplerAddressMode::SA_CLAMP, SamplerAddressMode::SA_CLAMP);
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
         Vertex3Ds p(v.x, v.y, v.z);
         mvp.GetModelViewProj(0).MultiplyVector(p);
         v.x = p.x;
         v.y = p.y;
         v.z = 0.f;
      }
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

void Render(RenderView* view, bool runGameLogic)
{
   Renderer* const r = g_pplayer->m_renderer.get();
   RenderDevice* const rd = r->m_renderDevice;
   RenderTarget* const out = view->GetOutput();

   s_order = 1000000.f;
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
   DrawParts(rd);

   // Balls on the playfield level go under the 'sopra' layer, balls on ramps over it
   const ModelViewProj& mvp = view->GetMVP();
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

   DrawFlashers(rd, mvp);

   rd->SetRenderState(RenderState::ALPHABLENDENABLE, RenderState::RS_FALSE);

   // Keep latency low: game logic after recording the table
   if (runGameLogic)
      g_pplayer->UpdateGameLogic();

   // Embedded backglass / score view in the top band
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
