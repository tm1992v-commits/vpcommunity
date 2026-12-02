// license:GPLv3+
// Export2D: see Export2D.h

#include "core/stdafx.h"
#include "renderer/RenderView.h"
#include "Export2D.h"
#include "Export2DWeight.h"

#include "core/player.h"
#include "parts/ball.h"
#include "parts/flipper.h"
#include "parts/gate.h"
#include "parts/spinner.h"
#include "physics/collideex.h"
#include "parts/light.h"
#include "parts/flasher.h"
#include "parts/primitive.h"
#include "physics/hitplunger.h"
#include "physics/PhysicsEngine.h"
#include "parts/plunger.h"
#include "parts/hittarget.h"
#include "parts/trigger.h"
#include "parts/bumper.h"
#include "physics/hitflipper.h"
#include "math/ModelViewProj.h"
#include "renderer/RenderDevice.h"
#include "renderer/RenderTarget.h"
#include "renderer/Renderer.h"
#include "renderer/Texture.h"
#include "utils/BiffWriter.h"

#include <cstdlib>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <ctime>
#include <set>
#include <nlohmann/json.hpp>

#if defined(ENABLE_BGFX)
#include <bgfx/bgfx.h>
#endif

namespace Export2D
{

static std::filesystem::path s_folder;
static int s_enabled = -1; // -1 unknown, 0 off, 1 on
// Step of the baking (VPX_EXPORT2D_PASSO): fondo, palette, luci, pezzi, palla, tutti (the five in a row) or esporta (only
// checks the asset register against the table and says which steps must be redone)
static string s_passo = "tutti"s;
static const char* const PASSI[] = { "fondo", "palette", "luci", "pezzi", "palla" };
static bool Passo(const string& p) { return s_passo == p || (s_passo == "tutti" && p != "esporta"); }
static bool IsMover(const string& kind) { return kind == "spinner" || kind == "cancello"; } // parts with a physical angle
// Parts drawn by state (one number in VPX): bumper ring drop, target drop or hit movement, plunger position
static bool IsState(const string& kind) { return kind == "bumper" || kind == "bersaglio" || kind == "lanciatore" || kind == "trigger"; }
static string PassoDi(const string& kind) { return kind == "flipper" ? "palette"s : (kind == "luce" || kind == "luce_rif") ? "luci"s : (kind == "riposo" || IsMover(kind) || IsState(kind)) ? "pezzi"s : "palla"s; }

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
      {
         s_folder = std::filesystem::path(v);
         if (const char* const ps = std::getenv("VPX_EXPORT2D_PASSO"); ps && *ps)
            s_passo = ps;
         // The baking must not pause when the window loses the focus: VPX would stop the script timers that move decorations
         Player::s_ignoreWndFocus = true;
      }
   }
   return s_enabled == 1;
}

const std::filesystem::path& GetOutputFolder()
{
   IsEnabled();
   return s_folder;
}

// ---------------------------------------------------------------------------------------------------------------------
// Fingerprints of the asset register: tell which baked images must be redone after a change of the table

static constexpr uint64_t FNV_START = 1469598103934665603ull;

static uint64_t Fnv(const void* data, size_t size, uint64_t h = FNV_START)
{
   const uint8_t* const p = static_cast<const uint8_t*>(data);
   for (size_t i = 0; i < size; i++)
      h = (h ^ p[i]) * 1099511628211ull;
   return h;
}

static string HexId(uint64_t h)
{
   char buf[17];
   snprintf(buf, sizeof(buf), "%016llx", (unsigned long long)h);
   return buf;
}

// The table as designed (the played one may be a shallow copy the script modifies)
static PinTable* DesignTable()
{
   PinTable* const t = g_pplayer ? g_pplayer->m_ptable : nullptr;
   return (t && t->m_liveBaseTable) ? t->m_liveBaseTable : t;
}

// Fingerprint of a part = its data as written in the .vpx + the original data of the images and materials it names.
// A name found by mistake inside other data only adds data to the fingerprint (a redo too many, never one missing).
static string ComputeFingerprint(PinTable* table, IEditable* part)
{
   InMemStream stream;
   BiffWriter writer(&stream, nullptr);
   part->Save(writer, false);
   uint64_t h = Fnv(stream.Data(), stream.Size());
   const string bytes(reinterpret_cast<const char*>(stream.Data()), stream.Size());
   for (const Texture* img : table->GetImageList())
      if (!img->GetName().empty() && bytes.find(img->GetName()) != string::npos)
      {
         h = Fnv(img->GetName().data(), img->GetName().size(), h);
         h = Fnv(img->GetFileRaw(), img->GetFileSize(), h);
      }
   for (Material* mat : table->GetMaterialList())
      if (!mat->m_name.empty() && bytes.find(mat->m_name) != string::npos)
      {
         InMemStream ms;
         BiffWriter mw(&ms, nullptr);
         mat->Save(mw, false);
         h = Fnv(ms.Data(), ms.Size(), h);
      }
   return HexId(h);
}

// Taken before the script starts (it changes timers, lights, decorations...): the table as it is in the file
static std::map<string, string> s_startFingerprints;
static string s_startScript;

void SnapshotFingerprints(PinTable* table)
{
   if (!IsEnabled() || !table)
      return;
   PinTable* const design = table->m_liveBaseTable ? table->m_liveBaseTable : table;
   s_startFingerprints.clear();
   for (IEditable* part : design->GetParts())
      if (part->GetItemType() != eItemTimer) // timers draw nothing
         s_startFingerprints[part->GetName()] = ComputeFingerprint(design, part);
   s_startScript = HexId(Fnv(design->m_script_text.data(), design->m_script_text.size()));
   PLOGI << "Export2D: fingerprints of " << s_startFingerprints.size() << " parts taken before the script starts";
}

static string PartFingerprint(const string& name)
{
   const auto it = s_startFingerprints.find(name);
   return it != s_startFingerprints.end() ? it->second : string();
}

static string ScriptFingerprint() { return s_startScript; }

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

// ---------------------------------------------------------------------------------------------------------------------
// Sprite baking of the moving parts

struct SpriteJob
{
   IEditable* part;
   string name;
   string kind;
   int step;     // -1 = probe job (no image: snapshot of the primitives to find the ones linked to the part)
   float value;  // flipper: angle (radians)
   int group;    // index in s_groups: the part and the parts the script moves with it
};
struct SpriteGroup
{
   IEditable* part;
   std::vector<std::vector<float>> probes; // primitive transforms at the probe states
   std::vector<IEditable*> drawn;          // parts rendered for the images (the part if visible + the linked primitives)
   // Linked primitives driven by the baking itself (not by the script): their transform at the 'down' and 'up' probes
   std::vector<size_t> linkIdx;
   std::vector<std::vector<float>> linkDown, linkUp;
   bool resolved = false;
};
static std::vector<SpriteGroup> s_groups;
static std::vector<Primitive*> s_primitives;
static std::map<IEditable*, std::pair<float, float>> s_flipperAngles; // original start / end angles
static std::map<IEditable*, float> s_moverRest; // spinners and gates: angle at rest (held there while baking the others)
static std::map<IEditable*, float> s_stateRest; // bumpers, targets, plunger: state at rest (held there while baking the others)

static void SetPartState(IEditable* part, float v)
{
   switch (part->GetItemType())
   {
   case eItemBumper:
      if (BumperHitCircle* const hc = static_cast<Bumper*>(part)->GetHitCircle())
      {
         hc->m_bumperanim_ringAnimOffset = v;
         hc->m_bumperanim_hitEvent = false;
      }
      break;
   case eItemHitTarget: static_cast<HitTarget*>(part)->SetAnimOffsetForExport2D(v); break;
   case eItemTrigger: static_cast<Trigger*>(part)->SetAnimOffsetForExport2D(v); break;
   case eItemPlunger:
      if (HitPlunger* const hp = static_cast<Plunger*>(part)->GetHitPlunger())
      {
         hp->m_plungerMover.m_pos = v;
         hp->m_plungerMover.m_speed = 0.f;
      }
      break;
   default: break;
   }
}
static int s_stepsSpinner = 24, s_stepsGate = 12;
static std::vector<Light*> s_lights;
static std::vector<Vertex3Ds> s_ballPos; // ball baking positions (playfield)
static Ball* s_bakeBall = nullptr;
static std::vector<float> s_firstSnapshot;   // primitives at the start of the sprite phase
static std::vector<bool> s_everMoved;        // primitives that moved at any time during the baking (never in the rest layer)
static constexpr int WAIT_PROBE = 30;        // probes wait longer: scripts may move decorations from timers
static int s_waitFrames = 0;
static constexpr int WAIT_FRAMES = 4; // frames for the script to follow the new state before capturing
static bool s_retrying = false;       // the current job came out empty once and is being redone, waiting longer

enum class SPhase { Off, Build, Ready, Capturing, Done };
static SPhase s_sphase = SPhase::Off;
static std::vector<SpriteJob> s_jobs;
static size_t s_jobIdx = 0;
static IEditable* s_onlyPart = nullptr; // part of the current job (sprite baking in progress)
static std::vector<IEditable*> s_drawn;  // parts rendered for the current job
static bool s_captureFrame = false;
static bgfx::TextureHandle s_sColorTex = BGFX_INVALID_HANDLE, s_sDepthTex = BGFX_INVALID_HANDLE;
static bgfx::TextureFormat::Enum s_sColorFormat = bgfx::TextureFormat::Count, s_sDepthFormat = bgfx::TextureFormat::Count;
static std::vector<uint8_t> s_sColorData, s_sDepthData;
static uint32_t s_sReadyFrame = UINT32_MAX;
static int s_sWidth = 0, s_sHeight = 0;
static std::vector<float> s_prepassDepth;
static std::vector<uint8_t> s_lightRef; // whole table with every part at rest and all lights off: lights are measured against it
static bool s_forceDepth = false; // depth only capture of the parts at rest
static std::map<string, string> s_spritesJson; // step -> sprite list being written (sprite_<step>.json)
static std::map<string, int> s_spritesWritten;
static string s_fondoId, s_visualeId;          // fingerprints of the current static prepass (depth) and view
static int s_stepsFlipper = 24;

static float DepthValue(const uint8_t* data, bgfx::TextureFormat::Enum fmt, size_t i)
{
   if (fmt == bgfx::TextureFormat::D32F)
      return reinterpret_cast<const float*>(data)[i];
   if (fmt == bgfx::TextureFormat::D24S8)
      return (float)(reinterpret_cast<const uint32_t*>(data)[i] & 0xFFFFFFu) / 16777215.f;
   return 1.f;
}

static void UpdateRegister();

static void StartSpritePhase()
{
   const char* const v = std::getenv("VPX_EXPORT2D_SPRITE");
   if (v && *v == '0')
   {
      UpdateRegister();
      if (g_pplayer)
         g_pplayer->SetCloseState(Player::CS_CLOSE_APP);
      return;
   }
   if (const char* const n = std::getenv("VPX_EXPORT2D_PASSI"); n && *n)
      s_stepsFlipper = std::clamp(std::atoi(n), 2, 128);
   s_prepassDepth.resize((size_t)s_width * s_height);
   for (size_t i = 0; i < s_prepassDepth.size(); i++)
      s_prepassDepth[i] = DepthValue(s_depthData.data(), s_depthFormat, i);
   std::lock_guard lock(s_mutex);
   s_sphase = SPhase::Build;
}

static std::vector<float> SnapshotPrimitives()
{
   std::vector<float> v;
   v.reserve(s_primitives.size() * 16);
   for (const Primitive* p : s_primitives)
   {
      v.push_back(p->m_d.m_vPosition.x);
      v.push_back(p->m_d.m_vPosition.y);
      v.push_back(p->m_d.m_vPosition.z);
      v.push_back(p->m_d.m_vSize.x);
      v.push_back(p->m_d.m_vSize.y);
      v.push_back(p->m_d.m_vSize.z);
      for (int k = 0; k < 9; k++)
         v.push_back(p->m_d.m_aRotAndTra[k]);
      v.push_back(p->m_d.m_visible ? 1.f : 0.f);
   }
   return v;
}

static void TrackMovingPrimitives()
{
   const std::vector<float> now = SnapshotPrimitives();
   if (s_firstSnapshot.size() != now.size())
   {
      s_firstSnapshot = now;
      s_everMoved.assign(s_primitives.size(), false);
      return;
   }
   for (size_t i = 0; i < s_primitives.size(); i++)
      if (!s_everMoved[i])
         for (int k = 0; k < 16; k++)
            if (fabsf(now[i * 16 + k] - s_firstSnapshot[i * 16 + k]) > 1e-4f)
            {
               s_everMoved[i] = true;
               PLOGI << "Export2D: primitive '" << s_primitives[i]->GetName() << "' moves during the baking";
               break;
            }
}

// Data to animate a baked trigger (play2d.json "animazione", 2026-12-02): shape, position, VPX animation limit and speed
static nlohmann::json TriggerAnimation(const Trigger* const tr)
{
   static const char* const SHAPES[] = { "None", "WireA", "Star", "WireB", "Button", "WireC", "WireD", "Inder" };
   return { { "forma", SHAPES[std::clamp((int)tr->m_d.m_shape, 0, 7)] }, { "centro", { tr->m_d.m_vCenter.x, tr->m_d.m_vCenter.y } }, { "raggio", tr->m_d.m_radius },
      { "rotazione_gradi", tr->m_d.m_rotation }, { "altezza_urto", tr->m_d.m_hit_height }, { "spessore_filo", tr->m_d.m_wireThickness }, { "limite", tr->GetAnimLimit() },
      { "velocita", tr->m_d.m_animSpeed }, { "superficie", tr->m_d.m_szSurface } };
}

static void BuildJobs()
{
   s_jobs.clear();
   s_groups.clear();
   s_primitives.clear();
   s_flipperAngles.clear();
   s_lights.clear();
   for (IEditable* part : g_pplayer->m_ptable->GetParts())
      if (part->GetItemType() == eItemPrimitive)
         s_primitives.push_back(static_cast<Primitive*>(part));
   // Flippers: first the probes of all of them (early, while the table script surely runs), then the images
   std::vector<std::pair<IEditable*, int>> flippers;
   for (IEditable* part : g_pplayer->m_ptable->GetParts())
   {
      if (part->GetItemType() != eItemFlipper || !(Passo("palette") || Passo("pezzi")))
         continue; // flipper probes are needed by 'pezzi' too: decorations moved with the flippers stay out of the rest layer
      HitFlipper* const hf = static_cast<Flipper*>(part)->GetHitFlipper();
      if (!hf)
         continue;
      const float a0 = hf->m_flipperMover.m_angleStart, a1 = hf->m_flipperMover.m_angleEnd;
      s_flipperAngles[part] = { a0, a1 };
      const int g = (int)s_groups.size();
      s_groups.push_back({ part, {}, {} });
      flippers.push_back({ part, g });
      // Probes then images of this flipper (probes all at the start gave worse results: the table script may not run yet)
      for (int rep = 0; rep < 2; rep++)
      {
         s_jobs.push_back({ part, part->GetName(), "flipper"s, -1, a0, g });
         s_jobs.push_back({ part, part->GetName(), "flipper"s, -1, a1, g });
      }
      for (int k = 0; Passo("palette") && k < s_stepsFlipper; k++)
         s_jobs.push_back({ part, part->GetName(), "flipper"s, k, a0 + (a1 - a0) * (float)k / (float)(s_stepsFlipper - 1), g });
   }
   // Spinners and gates: one image per angle (probes first: decorations the script turns with them)
   s_moverRest.clear();
   if (Passo("pezzi"))
      for (IEditable* part : g_pplayer->m_ptable->GetParts())
      {
         float rest, a0, a1;
         int steps;
         string kind;
         if (part->GetItemType() == eItemSpinner)
         {
            const HitSpinner* const hs = static_cast<Spinner*>(part)->GetHitSpinner();
            if (!hs)
               continue;
            rest = hs->m_spinnerMover.m_angle;
            a0 = hs->m_spinnerMover.m_angleMin;
            a1 = hs->m_spinnerMover.m_angleMax;
            steps = s_stepsSpinner;
            if (fabsf(a1 - a0) < 1e-3f) // free spinner: the whole turn
            {
               a0 = 0.f;
               a1 = (float)(2.0 * M_PI) * (float)(steps - 1) / (float)steps;
            }
            kind = "spinner";
         }
         else if (part->GetItemType() == eItemGate)
         {
            const Gate* const gate = static_cast<Gate*>(part);
            const HitGate* const hg = gate->GetHitGate();
            if (!hg)
               continue;
            rest = hg->m_gateMover.m_angle;
            a1 = hg->m_gateMover.m_angleMax;
            a0 = gate->m_d.m_twoWay ? -a1 : hg->m_gateMover.m_angleMin;
            steps = s_stepsGate;
            kind = "cancello";
         }
         else
            continue;
         s_moverRest[part] = rest;
         const int g = (int)s_groups.size();
         s_groups.push_back({ part, {}, {} });
         for (int rep = 0; rep < 2; rep++)
         {
            s_jobs.push_back({ part, part->GetName(), kind, -1, a0, g });
            s_jobs.push_back({ part, part->GetName(), kind, -1, (a0 + a1) * 0.5f, g });
         }
         for (int k = 0; k < steps; k++)
            s_jobs.push_back({ part, part->GetName(), kind, k, a0 + (a1 - a0) * (float)k / (float)(steps - 1), g });
      }
   // Bumpers (ring up and down), targets (drop down, hit movement) and the plunger (its travel): one image per state
   s_stateRest.clear();
   if (Passo("pezzi"))
      for (IEditable* part : g_pplayer->m_ptable->GetParts())
      {
         string kind;
         vector<float> values;
         float rest = 0.f;
         if (part->GetItemType() == eItemBumper)
         {
            const Bumper* const b = static_cast<Bumper*>(part);
            if (!b->GetHitCircle())
               continue;
            const float limit = b->m_d.m_ringDropOffset + b->m_d.m_heightScale * 0.5f;
            kind = "bumper";
            values = { 0.f, -limit * 0.5f, -limit };
         }
         else if (part->GetItemType() == eItemHitTarget)
         {
            const HitTarget* const t = static_cast<HitTarget*>(part);
            const int type = (int)t->m_d.m_targetType;
            kind = "bersaglio";
            if (type == DropTargetBeveled || type == DropTargetSimple || type == DropTargetFlatSimple)
               values = { 0.f, -13.f, -26.f, -39.f, -HitTarget::DROP_TARGET_LIMIT };
            else
               values = { 0.f, 4.333f, 8.667f, 13.f };
            rest = t->GetAnimOffset();
         }
         else if (part->GetItemType() == eItemTrigger)
         {
            // Visible triggers (rollover wires, buttons, stars): one image per state of the VPX animation (up at rest, pressed
            // down by the ball), so that they are no longer painted at rest in the rest layer (2026-12-02)
            Trigger* const tr = static_cast<Trigger*>(part);
            if (!tr->m_d.m_visible || tr->m_d.m_shape == TriggerNone)
               continue;
            const float limit = tr->GetAnimLimit();
            kind = "trigger";
            values = { 0.f, -limit * 0.5f, -limit };
            rest = tr->GetAnimOffset();
         }
         else if (part->GetItemType() == eItemPlunger)
         {
            const HitPlunger* const hp = static_cast<Plunger*>(part)->GetHitPlunger();
            if (!hp)
               continue;
            kind = "lanciatore";
            rest = hp->m_plungerMover.m_pos;
            for (int k = 0; k < 9; k++)
               values.push_back(hp->m_plungerMover.m_frameStart + (hp->m_plungerMover.m_frameEnd - hp->m_plungerMover.m_frameStart) * (float)k / 8.f);
         }
         else
            continue;
         s_stateRest[part] = rest;
         const int g = (int)s_groups.size();
         s_groups.push_back({ part, {}, {} });
         for (size_t k = 0; k < values.size(); k++)
            s_jobs.push_back({ part, part->GetName(), kind, (int)k, values[k], g });
      }
   // All the other moving parts (bumpers, targets, toys, kickers...) at rest, in one layer (lights off)
   if (Passo("pezzi") && !g_pplayer->m_ptable->GetParts().empty())
   {
      const int g = (int)s_groups.size();
      s_groups.push_back({ g_pplayer->m_ptable->GetParts()[0], {}, {} });
      s_jobs.push_back({ g_pplayer->m_ptable->GetParts()[0], "riposo"s, "riposo"s, 0, 0.f, g });
      // Same layer again, depth only, with depth writing forced on (transparent ramps and covers too): the ball passes under them
      s_jobs.push_back({ g_pplayer->m_ptable->GetParts()[0], "riposo"s, "riposo"s, 1, 0.f, g });
   }
   // Lights: each one alone at full intensity (all the others off), as an additive image over the static table
   // Each light is baked with every part at rest in the scene (bumper caps, targets, toys lit by it), against the same
   // scene with all lights off (first job): the image holds the light glow on the moving parts too
   s_lightRef.clear();
   if (const char* const v = std::getenv("VPX_EXPORT2D_LUCI"); Passo("luci") && !(v && *v == '0'))
      for (IEditable* part : g_pplayer->m_ptable->GetParts())
         if (part->GetItemType() == eItemLight && static_cast<Light*>(part)->m_d.m_visible)
         {
            const int g = (int)s_groups.size();
            s_groups.push_back({ part, {}, {} });
            s_jobs.push_back({ part, "luci_spente"s, "luce_rif"s, 0, 0.f, g });
            break;
         }
   if (const char* const v = std::getenv("VPX_EXPORT2D_LUCI"); Passo("luci") && !(v && *v == '0'))
      for (IEditable* part : g_pplayer->m_ptable->GetParts())
         if (part->GetItemType() == eItemLight)
         {
            Light* const light = static_cast<Light*>(part);
            s_lights.push_back(light);
            if (!light->m_d.m_visible)
               continue;
            const int g = (int)s_groups.size();
            s_groups.push_back({ part, {}, { part } });
            s_jobs.push_back({ part, part->GetName(), "luce"s, 0, 1.f, g });
         }
   // Ball: the real VPX ball (metal, reflections) at a grid of playfield positions
   s_ballPos.clear();
   if (Passo("palla"))
   {
      const PinTable* const t = g_pplayer->m_ptable;
      const float fx[3] = { 0.3f, 0.5f, 0.7f }, fy[6] = { 0.15f, 0.3f, 0.45f, 0.6f, 0.75f, 0.88f };
      for (float y : fy)
         for (float x : fx)
         {
            s_ballPos.push_back(Vertex3Ds(t->m_left + (t->m_right - t->m_left) * x, t->m_top + (t->m_bottom - t->m_top) * y, 25.f));
            const int g = (int)s_groups.size();
            s_groups.push_back({ t->GetParts()[0], {}, {} });
            s_jobs.push_back({ t->GetParts()[0], "palla"s, "palla"s, (int)s_ballPos.size() - 1, (float)(s_ballPos.size() - 1), g });
         }
   }
   s_jobIdx = 0;
   // Each step has its own sprite folder and list: redoing one step replaces only its files
   std::error_code ec;
   std::filesystem::remove(s_folder / "sprite.json", ec); // single list of the first version
   s_spritesJson.clear();
   s_spritesWritten.clear();
   for (const char* const passo : PASSI)
      if (string(passo) != "fondo" && Passo(passo))
      {
         std::filesystem::remove_all(s_folder / "sprite" / passo, ec);
         std::filesystem::create_directories(s_folder / "sprite" / passo, ec);
         s_spritesJson[passo] = "{\n  \"formato_versione\": 1,\n  \"larghezza\": " + std::to_string(s_width) + ",\n  \"altezza\": " + std::to_string(s_height) + ",\n  \"sprite\": [\n";
         s_spritesWritten[passo] = 0;
      }
   PLOGI << "Export2D: " << s_jobs.size() << " sprite jobs, " << s_primitives.size() << " primitives watched";
}

static void SetPrimitiveTransform(Primitive* p, const float* v)
{
   p->m_d.m_vPosition = Vertex3Ds(v[0], v[1], v[2]);
   p->m_d.m_vSize = Vertex3Ds(v[3], v[4], v[5]);
   for (int k = 0; k < 9; k++)
      p->m_d.m_aRotAndTra[k] = v[6 + k];
}

static void ApplyJobState(const SpriteJob& job)
{
   // Every flipper at rest, the baked one held at the job angle: start = end = angle, so that the physics keeps it there
   // and the script (flipper animate events, timers) moves its decorations to the same angle
   for (const auto& [part, angles] : s_flipperAngles)
   {
      HitFlipper* const hf = static_cast<Flipper*>(part)->GetHitFlipper();
      const float a = part == job.part ? job.value : angles.first;
      hf->m_flipperMover.SetStartAngle(a);
      hf->m_flipperMover.SetEndAngle(a);
      hf->m_flipperMover.m_angleCur = a;
      hf->m_flipperMover.m_angleSpeed = 0.f;
      hf->m_flipperMover.m_angularMomentum = 0.f;
   }
   for (const auto& [part, rest] : s_moverRest)
   {
      const float a = part == job.part ? job.value : rest;
      if (part->GetItemType() == eItemSpinner)
      {
         if (HitSpinner* const hs = static_cast<Spinner*>(part)->GetHitSpinner())
         {
            hs->m_spinnerMover.m_angle = a;
            hs->m_spinnerMover.m_anglespeed = 0.f;
         }
      }
      else if (HitGate* const hg = static_cast<Gate*>(part)->GetHitGate())
      {
         hg->m_gateMover.m_angle = a;
         hg->m_gateMover.m_anglespeed = 0.f;
      }
   }
   for (const auto& [part, rest] : s_stateRest)
      SetPartState(part, part == job.part ? job.value : rest);
   for (Light* light : s_lights)
      light->m_export2DIntensity = job.kind == "palla" ? -1.f : (job.kind == "luce" && light == job.part) ? light->m_d.m_intensity * light->m_d.m_intensity_scale : 0.f;
   // Flipper image: the linked decorations are placed by the baking, interpolated between their 'down' and 'up' states
   if (job.kind == "flipper" && job.step >= 0)
   {
      const SpriteGroup& grp = s_groups[job.group];
      const auto& ang = s_flipperAngles[job.part];
      const float t = ang.second != ang.first ? (job.value - ang.first) / (ang.second - ang.first) : 0.f;
      for (size_t n = 0; n < grp.linkIdx.size(); n++)
      {
         float v[16];
         for (int k = 0; k < 16; k++)
            v[k] = grp.linkDown[n][k] + (grp.linkUp[n][k] - grp.linkDown[n][k]) * t;
         SetPrimitiveTransform(s_primitives[grp.linkIdx[n]], v);
      }
   }
   if (job.kind == "palla" && s_bakeBall)
   {
      s_bakeBall->SetPosition(s_ballPos[job.step]);
      s_bakeBall->SetVelocity(vec3(0.f, 0.f, 0.f));
   }
}

static void ResolveGroup(SpriteGroup& grp)
{
   if (grp.resolved)
      return;
   grp.resolved = true;
   grp.drawn.clear();
   const ItemTypeEnum type = grp.part->GetItemType();
   const bool visible = type == eItemFlipper ? static_cast<Flipper*>(grp.part)->m_d.m_visible
                      : type == eItemSpinner ? static_cast<Spinner*>(grp.part)->m_d.m_visible : static_cast<Gate*>(grp.part)->m_d.m_visible;
   if (visible)
      grp.drawn.push_back(grp.part);
   const Flipper* const flipper = type == eItemFlipper ? static_cast<const Flipper*>(grp.part) : nullptr;
   const float reach = flipper ? std::max(flipper->m_d.m_FlipperRadiusMax, flipper->m_d.m_FlipperRadius) + 2.f * flipper->m_d.m_BaseRadius : 0.f;
   if (grp.probes.size() >= 2)
      for (size_t i = 0; i < s_primitives.size(); i++)
      {
         // Linked: changes between any 'down' probe (even index) and any 'up' probe (odd index)
         bool moved = false;
         for (size_t a = 0; a < grp.probes.size(); a += 2)
            for (size_t b = 1; b < grp.probes.size(); b += 2)
               for (int k = 0; k < 16; k++)
                  moved |= fabsf(grp.probes[a][i * 16 + k] - grp.probes[b][i * 16 + k]) > 1e-4f;
         // Fallback: a primitive that moves during the baking and sits on the flipper pivot (script timers may miss the probes)
         if (!moved && flipper && i < s_everMoved.size() && s_everMoved[i])
         {
            const Vertex3Ds& pp = s_primitives[i]->m_d.m_vPosition;
            moved = sqrtf(sqrf(pp.x - flipper->m_d.m_Center.x) + sqrf(pp.y - flipper->m_d.m_Center.y)) < reach;
         }
         if (moved)
         {
            // Probe pair where it changed: drives the decoration during the images
            for (size_t a = 0; a + 1 < grp.probes.size(); a += 2)
            {
               bool d = false;
               for (int k = 0; k < 16; k++)
                  d |= fabsf(grp.probes[a][i * 16 + k] - grp.probes[a + 1][i * 16 + k]) > 1e-4f;
               if (d)
               {
                  grp.linkIdx.push_back(i);
                  grp.linkDown.emplace_back(grp.probes[a].begin() + i * 16, grp.probes[a].begin() + i * 16 + 16);
                  grp.linkUp.emplace_back(grp.probes[a + 1].begin() + i * 16, grp.probes[a + 1].begin() + i * 16 + 16);
                  break;
               }
            }
            grp.drawn.push_back(s_primitives[i]);
            PLOGI << "Export2D: primitive '" << s_primitives[i]->GetName() << "' moves with '" << grp.part->GetName() << "'";
         }
      }
}

// ---------------------------------------------------------------------------------------------------------------------
// Asset register (registro.json): for each step, when it was made, with which view / static table / script, and the
// fingerprint of each object its images come from. The final export checks it and never writes an incomplete table.

static nlohmann::json ReadRegister()
{
   try
   {
      std::ifstream f(s_folder / "registro.json");
      if (f)
         return nlohmann::json::parse(f);
   }
   catch (const std::exception& e)
   {
      PLOGE << "Export2D: registro.json not readable: " << e.what();
   }
   return nlohmann::json::object();
}

static void UpdateRegister()
{
   nlohmann::json reg = ReadRegister();
   reg["formato_versione"] = 1;
   if (const PinTable* const t = DesignTable())
      reg["tavolo"] = PathToUTF8(std::filesystem::path(t->m_filename).filename());
   char date[32];
   const time_t now = time(nullptr);
   strftime(date, sizeof(date), "%Y-%m-%d %H:%M:%S", localtime(&now));
   auto section = [&](const string& passo) -> nlohmann::json&
   {
      nlohmann::json& sec = reg["passi"][passo];
      sec = nlohmann::json::object();
      sec["data"] = date;
      sec["impronta_visuale"] = s_visualeId;
      sec["impronta_fondo"] = s_fondoId;
      sec["impronta_script"] = ScriptFingerprint();
      sec["oggetti"] = nlohmann::json::object();
      sec["file"] = passo == "fondo" ? "fondo.json"s : "sprite_" + passo + ".json";
      return sec;
   };
   auto add = [](nlohmann::json& sec, const string& name) { sec["oggetti"][name] = PartFingerprint(name); };
   if (Passo("fondo"))
   {
      nlohmann::json& sec = section("fondo");
      for (IEditable* part : g_pplayer->m_ptable->GetParts())
         if (part->GetItemType() != eItemTimer)
            add(sec, part->GetName());
   }
   if (s_sphase == SPhase::Done)
      for (const auto& [passo, json] : s_spritesJson)
      {
         nlohmann::json& sec = section(passo);
         for (const SpriteJob& job : s_jobs)
            if (PassoDi(job.kind) == passo && job.step >= 0)
            {
               if (job.kind == "flipper" || job.kind == "luce" || IsMover(job.kind))
                  add(sec, job.name);
               if (job.kind == "flipper" || job.kind == "riposo" || IsMover(job.kind)) // decorations moved with a flipper / parts of the rest layer
                  for (const IEditable* part : s_groups[job.group].drawn)
                     add(sec, part->GetName());
            }
      }
   std::ofstream f(s_folder / "registro.json", std::ios::trunc);
   f << reg.dump(2) << "\n";
   PLOGI << "Export2D: asset register updated (step " << s_passo << ")";
}

// Step 'esporta': compares the register with the table as it is now. Writes controllo.json (ok, steps to redo, reasons)
static bool CheckRegister()
{
   const nlohmann::json reg = ReadRegister();
   std::set<string> redo;
   nlohmann::json reasons = nlohmann::json::array();
   auto why = [&](const string& passo, const string& msg)
   {
      redo.insert(passo);
      reasons.push_back(passo + ": " + msg);
   };
   const string script = ScriptFingerprint();
   const bool hasSteps = reg.contains("passi") && reg["passi"].is_object();
   for (const char* const pc : PASSI)
   {
      const string passo = pc;
      if (!hasSteps || !reg["passi"].contains(passo))
      {
         why(passo, "mai fatto");
         continue;
      }
      const nlohmann::json& sec = reg["passi"][passo];
      if (sec.value("impronta_visuale", ""s) != s_visualeId)
         why(passo, "visuale cambiata");
      if (sec.value("impronta_fondo", ""s) != s_fondoId)
         why(passo, passo == "fondo" ? "tavolo fisso cambiato"s : "fatto con un fondo diverso da quello di adesso"s);
      if ((passo == "palette" || passo == "luci") && sec.value("impronta_script", ""s) != script)
         why(passo, "script cambiato");
      if (sec.contains("oggetti"))
         for (const auto& [name, fp] : sec["oggetti"].items())
         {
            const string cur = PartFingerprint(name);
            if (cur != fp.get<string>())
               why(passo, (cur.empty() ? "tolto: "s : "cambiato: "s) + name);
         }
      // Files
      const std::filesystem::path list = s_folder / sec.value("file", ""s);
      if (!std::filesystem::exists(list))
      {
         why(passo, "file mancante: " + sec.value("file", ""s));
         continue;
      }
      if (passo == "fondo")
      {
         for (const char* const f : { "fondo_colore.bin", "fondo_profondita.bin" })
            if (!std::filesystem::exists(s_folder / f))
               why(passo, "file mancante: "s + f);
         continue;
      }
      try
      {
         std::ifstream f(list);
         const nlohmann::json j = nlohmann::json::parse(f);
         for (const auto& e : j["sprite"])
            if (const string file = e.value("file", ""s); !file.empty() && !std::filesystem::exists(s_folder / file))
               why(passo, "file mancante: " + file);
      }
      catch (const std::exception&)
      {
         why(passo, "elenco non leggibile: " + sec.value("file", ""s));
      }
   }
   // Objects added to the table after the steps
   if (hasSteps && reg["passi"].contains("fondo") && reg["passi"]["fondo"].contains("oggetti"))
      for (IEditable* part : g_pplayer->m_ptable->GetParts())
         if (const string name = part->GetName(); part->GetItemType() != eItemTimer && !reg["passi"]["fondo"]["oggetti"].contains(name))
         {
            why("fondo", "nuovo: " + name);
            const ItemTypeEnum t = part->GetItemType();
            why(t == eItemFlipper ? "palette"s : t == eItemLight ? "luci"s : "pezzi"s, "nuovo: " + name);
         }
   nlohmann::json out;
   out["ok"] = redo.empty();
   out["da_rifare"] = nlohmann::json::array();
   for (const char* const pc : PASSI)
      if (redo.count(pc))
         out["da_rifare"].push_back(pc);
   out["motivi"] = reasons;
   std::ofstream f(s_folder / "controllo.json", std::ios::trunc);
   f << out.dump(2) << "\n";
   for (const auto& r : reasons)
      PLOGI << "Export2D: da rifare, " << r.get<string>();
   PLOGI << "Export2D: check " << (redo.empty() ? "OK, everything up to date" : "FAILED, steps to redo listed in controllo.json");
   return redo.empty();
}

// ---------------------------------------------------------------------------------------------------------------------
// Final export (step 'esporta', only after a successful check): writes the folder read by the 2D runtime (Play2D) from
// the baked steps, without baking anything again. Same result as the first prototype script cuoci_2d.py.

static std::filesystem::path FinalFolder()
{
   if (const char* const v = std::getenv("VPX_EXPORT2D_USCITA"); v && *v)
      return std::filesystem::path(v);
   const std::filesystem::path t = DesignTable()->m_filename;
   return t.parent_path() / (t.stem().string() + "_2d");
}

static bool ReadBinary(const std::filesystem::path& p, std::vector<uint8_t>& out, size_t expected)
{
   std::ifstream f(p, std::ios::binary | std::ios::ate);
   if (!f)
      return false;
   const size_t n = (size_t)f.tellg();
   if (n != expected)
      return false;
   out.resize(n);
   f.seekg(0);
   f.read(reinterpret_cast<char*>(out.data()), (std::streamsize)n);
   return (bool)f;
}

// Linear HDR color -> 8 bits sRGB (Reinhard, as the preview). TODO: the same tonemap as VPX
// Picture settings of the final export (file regolazioni_2d.json in the work folder, written with the defaults the
// first time): brightness (exposure), contrast and saturation, and the tonemapper (agx as VPX by default, or reinhard).
// Only the final step uses them: changing them redoes the export only (a few seconds), not the baking steps
struct PictureSettings
{
   float luminosita = 1.f, contrasto = 1.f, saturazione = 1.f;
   bool agx = true;
};
static PictureSettings s_pic;

static void LoadPictureSettings()
{
   s_pic = PictureSettings();
   const std::filesystem::path file = s_folder / "regolazioni_2d.json";
   try
   {
      std::ifstream f(file);
      if (f)
      {
         const nlohmann::json j = nlohmann::json::parse(f);
         s_pic.luminosita = std::clamp(j.value("luminosita", 1.f), 0.1f, 8.f);
         s_pic.contrasto = std::clamp(j.value("contrasto", 1.f), 0.2f, 3.f);
         s_pic.saturazione = std::clamp(j.value("saturazione", 1.f), 0.f, 3.f);
         s_pic.agx = j.value("tonemap", "agx"s) != "reinhard";
         PLOGI << "Export2D: picture settings brightness " << s_pic.luminosita << " contrast " << s_pic.contrasto << " saturation " << s_pic.saturazione << (s_pic.agx ? " AgX" : " Reinhard");
         return;
      }
   }
   catch (const std::exception&)
   {
      PLOGE << "Export2D: regolazioni_2d.json not readable, defaults used";
      return;
   }
   std::ofstream f(file, std::ios::trunc);
   f << "{\n  \"luminosita\": 1.0,\n  \"contrasto\": 1.0,\n  \"saturazione\": 1.0,\n  \"tonemap\": \"agx\"\n}\n";
}

// AgX tonemapper of VPX (shaders/bgfx/fs_pp_tonemap.sc, allenwp curve with the parameters of PrecompAgXTonemap)
static void AgX(const float* in, float* out)
{
   static const float inset[3][3] = { { 0.544814746488245f, 0.140416948464053f, 0.0888104196149096f }, { 0.373787398372697f, 0.754137554567394f, 0.178871756420858f },
      { 0.0813978551390581f, 0.105445496968552f, 0.732317823964232f } };
   static const float outset[3][3] = { { 1.96488741169489f, -0.299313364904742f, -0.164352742528393f }, { -0.855988495690215f, 1.32639796461980f, -0.238183969428088f },
      { -0.108898916004672f, -0.0270845997150571f, 1.40253671195648f } };
   static float prm[4];
   static bool init = false;
   if (!init)
   {
      PrecompAgXTonemap(prm);
      init = true;
   }
   const float cross = 0.18f, shoulderMax = 1.f - cross;
   float c[3], t[3];
   for (int k = 0; k < 3; k++)
      c[k] = std::max(in[k], 0.f);
   for (int j = 0; j < 3; j++) // row vector times matrix (mul(color, M) in the shader)
      t[j] = c[0] * inset[0][j] + c[1] * inset[1][j] + c[2] * inset[2][j];
   for (float& x : t)
   {
      if (x >= cross)
      {
         const float sl = prm[2] * (x - cross);
         x = sl * (1.f + (x - cross) / prm[3]) / (1.f + sl / shoulderMax) + cross;
      }
      else
      {
         const float p = std::pow(x, prm[0]);
         x = p / (p + prm[1]);
      }
      x = std::min(x, 1.f);
   }
   for (int j = 0; j < 3; j++)
      out[j] = t[0] * outset[0][j] + t[1] * outset[1][j] + t[2] * outset[2][j];
}

static void Tonemap(const float* c, uint8_t* o)
{
   float v[3];
   const float in[3] = { c[0] * s_pic.luminosita, c[1] * s_pic.luminosita, c[2] * s_pic.luminosita };
   if (s_pic.agx)
      AgX(in, v);
   else
      for (int k = 0; k < 3; k++)
      {
         const float x = std::max(in[k], 0.f);
         v[k] = x / (1.f + x);
      }
   for (float& x : v) // linear to sRGB
   {
      x = std::clamp(x, 0.f, 1.f);
      x = x <= 0.0031308f ? x * 12.92f : 1.055f * std::pow(x, 1.f / 2.4f) - 0.055f;
   }
   if (s_pic.saturazione != 1.f)
   {
      const float l = 0.2126f * v[0] + 0.7152f * v[1] + 0.0722f * v[2];
      for (float& x : v)
         x = l + (x - l) * s_pic.saturazione;
   }
   for (int k = 0; k < 3; k++)
   {
      const float x = (v[k] - 0.5f) * s_pic.contrasto + 0.5f;
      o[k] = (uint8_t)std::clamp(x * 255.f + 0.5f, 0.f, 255.f);
   }
}

// Color sample for the editor panel (see Export2D.h): read in the editor process, it does not need an export running
bool LoadColorSample(const std::filesystem::path& workFolder, int maxSide, std::vector<float>& rgb, int& width, int& height)
{
   rgb.clear();
   width = height = 0;
   try
   {
      std::ifstream jf(workFolder / "fondo.json");
      if (!jf)
         return false;
      const nlohmann::json j = nlohmann::json::parse(jf);
      const int w = j.value("larghezza", 0), h = j.value("altezza", 0);
      const string fmt = j.value("formato_colore", ""s);
      const bool bottomUp = j.value("origine_y", "alto"s) == "basso";
      const size_t bpp = fmt == "RGBA16F" ? 8 : fmt == "RGBA32F" ? 16 : (fmt == "RGBA8" || fmt == "BGRA8") ? 4 : 0;
      if (w <= 0 || h <= 0 || bpp == 0)
         return false;
      std::ifstream bf(workFolder / "fondo_colore.bin", std::ios::binary);
      std::vector<uint8_t> data((size_t)w * h * bpp);
      if (!bf.read(reinterpret_cast<char*>(data.data()), (std::streamsize)data.size()))
         return false;
      const float k = std::min(1.f, (float)maxSide / (float)std::max(w, h));
      width = std::max(1, (int)((float)w * k));
      height = std::max(1, (int)((float)h * k));
      rgb.resize((size_t)width * height * 3);
      for (int y = 0; y < height; y++)
         for (int x = 0; x < width; x++)
         {
            // Box average of the source pixels under this one
            const int sx0 = x * w / width, sx1 = std::max(sx0 + 1, (x + 1) * w / width);
            const int sy0 = y * h / height, sy1 = std::max(sy0 + 1, (y + 1) * h / height);
            float c[3] = { 0.f, 0.f, 0.f };
            int n = 0;
            for (int sy = sy0; sy < sy1; sy += std::max(1, (sy1 - sy0) / 4))
               for (int sx = sx0; sx < sx1; sx += std::max(1, (sx1 - sx0) / 4))
               {
                  const int row = bottomUp ? h - 1 - sy : sy;
                  const uint8_t* px = data.data() + ((size_t)row * w + sx) * bpp;
                  for (int i = 0; i < 3; i++)
                  {
                     float v;
                     if (bpp == 8)
                        v = HalfToFloat(reinterpret_cast<const uint16_t*>(px)[i]);
                     else if (bpp == 16)
                        v = reinterpret_cast<const float*>(px)[i];
                     else
                     {
                        const float s8 = (float)px[fmt == "BGRA8" ? 2 - i : i] / 255.f; // 8 bits: sRGB, back to linear
                        v = s8 <= 0.04045f ? s8 / 12.92f : std::pow((s8 + 0.055f) / 1.055f, 2.4f);
                     }
                     c[i] += v;
                  }
                  n++;
               }
            for (int i = 0; i < 3; i++)
               rgb[((size_t)y * width + x) * 3 + i] = c[i] / (float)std::max(1, n);
         }
      return true;
   }
   catch (const std::exception&)
   {
      rgb.clear();
      width = height = 0;
      return false;
   }
}

void TonemapColorSample(const std::vector<float>& rgb, float brightness, float contrast, float saturation, std::vector<uint8_t>& rgba)
{
   const PictureSettings keep = s_pic;
   s_pic.luminosita = std::clamp(brightness, 0.1f, 8.f);
   s_pic.contrasto = std::clamp(contrast, 0.2f, 3.f);
   s_pic.saturazione = std::clamp(saturation, 0.f, 3.f);
   s_pic.agx = true;
   const size_t n = rgb.size() / 3;
   rgba.resize(n * 4);
   for (size_t i = 0; i < n; i++)
   {
      Tonemap(&rgb[i * 3], &rgba[i * 4]);
      rgba[i * 4 + 3] = 255;
   }
   s_pic = keep;
}

// 4x4 inverse (row major), Gauss-Jordan with partial pivoting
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
      if (fabs(a[piv][c]) < 1e-30)
         return false;
      if (piv != c)
         for (int j = 0; j < 8; j++)
            std::swap(a[c][j], a[piv][j]);
      const double d = a[c][c];
      for (int j = 0; j < 8; j++)
         a[c][j] /= d;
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

static bool SavePng(const std::filesystem::path& p, int w, int h, const uint8_t* rgba)
{
   auto tex = BaseTexture::Create(w, h, BaseTexture::SRGBA);
   if (!tex)
      return false;
   memcpy(tex->data(), rgba, (size_t)w * h * 4);
   return tex->Save(p);
}

// Baked ball image complete (round and as big as the largest one): the others were partly covered when baked
static bool BallFrameWhole(const nlohmann::json& list, int w, int h)
{
   int maxSide = 0;
   for (const auto& e : list["sprite"])
      if (e.value("tipo", ""s) == "palla")
         maxSide = std::max(maxSide, std::max(e.value("w", 0), e.value("h", 0)));
   const float aspect = (float)w / (float)std::max(h, 1);
   return 0.9f < aspect && aspect < 1.1f && (float)std::min(w, h) >= 0.85f * (float)maxSide;
}

// Table weight summary (PERF-007b, 2026-12-02): same counts and text as the CHECK of the Pinball Editor 2D, see Export2DWeight.h.
// Reads the table (lights, flashers, collision shapes) and the baked parts; the plain logic is in Export2DWeight.h.
static Export2DWeight::Result ComputeWeight(const nlohmann::json& parti, const int W, const int H, const double* const VP, const std::vector<uint8_t>& sopra)
{
   using namespace Export2DWeight;
   const PinTable* const t = g_pplayer->m_ptable;
   Inputs in;
   const double tw = t->m_right - t->m_left, th = t->m_bottom - t->m_top; // VPX units, from the corner (0,0) as the editor does
   in.tableWmm = std::round(tw * MM_PER_UNIT);
   in.tableHmm = std::round(th * MM_PER_UNIT);
   // table corners in the baked picture (row vector convention, as VPX): the rectangle the editor cuts out of fondo.png
   auto px = [&](const double x, const double y, double* o)
   {
      double q[4];
      for (int k = 0; k < 4; k++)
         q[k] = x * VP[k] + y * VP[4 + k] + VP[12 + k];
      o[0] = ((q[0] / q[3]) + 1.0) * 0.5 * W;
      o[1] = (1.0 - (q[1] / q[3])) * 0.5 * H;
   };
   double p00[2], p10[2], p11[2];
   px(0, 0, p00);
   px(tw, 0, p10);
   px(tw, th, p11);
   in.cropW = std::round(p11[0] - p00[0]);
   in.cropH = std::round(p11[1] - p00[1]);
   in.pxPerMm = in.tableWmm > 0.0 ? std::abs(p10[0] - p00[0]) / in.tableWmm : 0.0;
   {
      const int x0 = std::max(0, (int)std::lround(p00[0])), y0 = std::max(0, (int)std::lround(p00[1]));
      const int x1 = std::min(W, x0 + (int)in.cropW), y1 = std::min(H, y0 + (int)in.cropH);
      for (int y = y0; y < y1 && !in.aboveLayerNotEmpty; y++)
         for (int x = x0; x < x1; x++)
            if (sopra[((size_t)y * W + x) * 4 + 3])
            {
               in.aboveLayerNotEmpty = true;
               break;
            }
   }
   for (const HitObject* ho : g_pplayer->m_physics->GetHitObjects())
      if (ho)
         in.hitShapes++;
   auto box = [](const DragPointCurve& c, double& x0, double& y0, double& x1, double& y1)
   {
      x0 = y0 = 1e30;
      x1 = y1 = -1e30;
      bool any = false;
      for (const auto& dp : c.GetPoints())
      {
         const double x = dp->GetX() * MM_PER_UNIT, y = dp->GetY() * MM_PER_UNIT;
         x0 = std::min(x0, x);
         x1 = std::max(x1, x);
         y0 = std::min(y0, y);
         y1 = std::max(y1, y);
         any = true;
      }
      return any;
   };
   for (IEditable* part : t->GetParts())
   {
      if (part->GetItemType() == eItemLight)
      {
         const Light* const l = static_cast<const Light*>(part);
         LightIn li;
         li.name = part->GetName();
         li.visible = l->m_d.m_visible;
         li.onSurface = !l->m_d.m_szSurface.empty();
         li.hasShape = box(l->m_curve, li.x0, li.y0, li.x1, li.y1);
         li.falloffMm = l->m_d.m_falloff * MM_PER_UNIT;
         li.bulb = l->m_d.m_BulbLight;
         li.cx = l->m_d.m_vCenter.x * MM_PER_UNIT;
         li.cy = l->m_d.m_vCenter.y * MM_PER_UNIT;
         in.lights.push_back(li);
      }
      else if (part->GetItemType() == eItemFlasher)
      {
         const Flasher* const f = static_cast<const Flasher*>(part);
         FlasherIn fi;
         fi.name = part->GetName();
         fi.visible = f->m_d.m_isVisible;
         fi.additive = f->m_d.m_addBlend != 0;
         fi.hasImage = !f->m_d.m_szImageA.empty();
         if (fi.hasImage)
            if (const Texture* const img = t->GetImage(f->m_d.m_szImageA))
            {
               fi.imgW = (int)img->m_width;
               fi.imgH = (int)img->m_height;
            }
         double x0, y0, x1, y1;
         if (box(f->m_curve, x0, y0, x1, y1))
         {
            fi.w = x1 - x0;
            fi.h = y1 - y0;
            fi.cx = (x0 + x1) * 0.5;
            fi.cy = (y0 + y1) * 0.5;
         }
         in.flashers.push_back(fi);
      }
   }
   for (const nlohmann::json& p : parti)
   {
      PartIn pi;
      pi.name = p.value("nome", ""s);
      pi.type = p.value("tipo", ""s);
      for (const nlohmann::json& fr : p.value("fotogrammi", nlohmann::json::array()))
         if (fr.value("w", 0) > 0 && fr.value("h", 0) > 0)
            pi.frames.push_back({ fr.value("w", 0), fr.value("h", 0) });
      in.parts.push_back(std::move(pi));
   }
   return Evaluate(in);
}

// Writes peso.json in the final folder and prints the summary (same text as the editor's CHECK)
static bool WriteWeight(const std::filesystem::path& out, const nlohmann::json& parti, const int W, const int H, const double* const VP, const std::vector<uint8_t>& sopra)
{
   const Export2DWeight::Result w = ComputeWeight(parti, W, H, VP, sopra);
   std::ofstream f(out / "peso.json", std::ios::trunc);
   f << Export2DWeight::ToJson(w).dump(2) << "\n";
   PLOGI << "Export2D: " << Export2DWeight::Summary(w);
   PLOGI << "Export2D: weight: collision shapes exact, lights as in the editor, images on the playfield and memory are estimates (see peso.json)";
   return (bool)f;
}

static bool BakeFinal()
{
   constexpr float soglia = 60.f; // height above which the old 'sopra' layer covers the ball (kept for old runtimes)
   LoadPictureSettings();
   nlohmann::json info;
   try
   {
      std::ifstream f(s_folder / "fondo.json");
      info = nlohmann::json::parse(f);
   }
   catch (const std::exception&)
   {
      PLOGE << "Export2D: fondo.json not readable";
      return false;
   }
   const int W = info.value("larghezza", 0), H = info.value("altezza", 0);
   if (W <= 0 || H <= 0 || info.value("formato_colore", ""s) != "RGBA16F" || info.value("formato_profondita", ""s) != "D32F")
   {
      PLOGE << "Export2D: unsupported static prepass format";
      return false;
   }
   std::vector<uint8_t> colRaw, depRaw;
   if (!ReadBinary(s_folder / "fondo_colore.bin", colRaw, (size_t)W * H * 8) || !ReadBinary(s_folder / "fondo_profondita.bin", depRaw, (size_t)W * H * 4))
   {
      PLOGE << "Export2D: static prepass files missing or with a wrong size";
      return false;
   }
   const bool bottom = info.value("origine_y", "alto"s) == "basso";
   const size_t N = (size_t)W * H;
   // Screen rows from the top
   std::vector<float> lin(N * 3), dep(N);
   for (int y = 0; y < H; y++)
      for (int x = 0; x < W; x++)
      {
         const size_t si = (size_t)(bottom ? H - 1 - y : y) * W + x, di = (size_t)y * W + x;
         const uint16_t* const c = reinterpret_cast<const uint16_t*>(colRaw.data()) + si * 4;
         for (int k = 0; k < 3; k++)
            lin[di * 3 + k] = HalfToFloat(c[k]);
         dep[di] = reinterpret_cast<const float*>(depRaw.data())[si];
      }
   colRaw.clear();
   depRaw.clear();
   std::vector<uint8_t> rgba(N * 4);
   for (size_t i = 0; i < N; i++)
   {
      Tonemap(&lin[i * 3], &rgba[i * 4]);
      rgba[i * 4 + 3] = 255;
   }

   // Table coordinates of each pixel: inverse of view * projection (row vector convention, as VPX)
   double V[16], P[16], VP[16], inv[16], invV[16];
   for (int k = 0; k < 16; k++)
   {
      V[k] = info["view"][k].get<double>();
      P[k] = info["proj"][k].get<double>();
   }
   for (int i = 0; i < 4; i++)
      for (int j = 0; j < 4; j++)
      {
         VP[i * 4 + j] = 0.0;
         for (int k = 0; k < 4; k++)
            VP[i * 4 + j] += V[i * 4 + k] * P[k * 4 + j];
      }
   if (!Invert4(VP, inv) || !Invert4(V, invV))
   {
      PLOGE << "Export2D: camera matrices not invertible";
      return false;
   }
   auto point = [&inv, W, H](int x, int y, double z, double* out)
   {
      const double X = (x + 0.5) / W * 2.0 - 1.0, Y = 1.0 - (y + 0.5) / H * 2.0;
      double q[4];
      for (int j = 0; j < 4; j++)
         q[j] = X * inv[j] + Y * inv[4 + j] + z * inv[8 + j] + inv[12 + j];
      for (int k = 0; k < 3; k++)
         out[k] = q[k] / q[3];
   };
   // Depth convention: [0,1] -> NDC [-1,1] (OpenGL) or already [0,1] (D3D/Vulkan): the one putting the playfield at ~0
   bool gl;
   {
      const int cx = W / 2, cy = (int)(H * 0.6);
      const double d = dep[(size_t)cy * W + cx];
      double pg[3], pd[3];
      point(cx, cy, d * 2.0 - 1.0, pg);
      point(cx, cy, d, pd);
      gl = fabs(pg[2]) < fabs(pd[2]);
   }
   // Eye position: where the rays of the pixels meet (least squares). Not the view matrix translation: the cabinet
   // view uses an off axis projection, whose eye is elsewhere
   double cam[3];
   {
      double A[9] = {}, bb[3] = {};
      for (const auto& [px, py] : { std::pair { 0, 0 }, { W - 1, 0 }, { 0, H - 1 }, { W - 1, H - 1 }, { W / 2, H / 2 } })
      {
         double n[3], f[3], u[3];
         point(px, py, gl ? -1.0 : 0.0, n);
         point(px, py, 0.5, f);
         const double l = sqrt((f[0] - n[0]) * (f[0] - n[0]) + (f[1] - n[1]) * (f[1] - n[1]) + (f[2] - n[2]) * (f[2] - n[2]));
         for (int k = 0; k < 3; k++)
            u[k] = (f[k] - n[k]) / l;
         for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++)
            {
               const double m = (r == c ? 1.0 : 0.0) - u[r] * u[c];
               A[r * 3 + c] += m;
               bb[r] += m * n[c];
            }
      }
      const double det = A[0] * (A[4] * A[8] - A[5] * A[7]) - A[1] * (A[3] * A[8] - A[5] * A[6]) + A[2] * (A[3] * A[7] - A[4] * A[6]);
      for (int k = 0; k < 3; k++)
      {
         double M[9];
         std::copy(A, A + 9, M);
         for (int r = 0; r < 3; r++)
            M[r * 3 + k] = bb[r];
         cam[k] = (M[0] * (M[4] * M[8] - M[5] * M[7]) - M[1] * (M[3] * M[8] - M[5] * M[6]) + M[2] * (M[3] * M[7] - M[4] * M[6])) / det;
      }
      PLOGI << "Export2D: eye " << cam[0] << ' ' << cam[1] << ' ' << cam[2] << " (view matrix: " << invV[12] / invV[15] << ' ' << invV[13] / invV[15] << ' ' << invV[14] / invV[15] << ')';
   }
   std::vector<float> height(N), dist(N);
   std::vector<uint8_t> empty(N);
   for (int y = 0; y < H; y++)
      for (int x = 0; x < W; x++)
      {
         const size_t i = (size_t)y * W + x;
         double p[3];
         point(x, y, gl ? dep[i] * 2.0 - 1.0 : (double)dep[i], p);
         empty[i] = dep[i] >= 0.999999f;
         height[i] = (float)p[2];
         dist[i] = empty[i] ? 1e9f : (float)sqrt((p[0] - cam[0]) * (p[0] - cam[0]) + (p[1] - cam[1]) * (p[1] - cam[1]) + (p[2] - cam[2]) * (p[2] - cam[2]));
      }

   // Ball sprite (ours): steel sphere 128x128 with a soft edge
   std::vector<uint8_t> ball(128 * 128 * 4);
   {
      const int n = 128;
      float l[3] = { -0.4f, -0.6f, 0.7f };
      const float ll = sqrtf(l[0] * l[0] + l[1] * l[1] + l[2] * l[2]);
      for (float& v : l)
         v /= ll;
      for (int y = 0; y < n; y++)
         for (int x = 0; x < n; x++)
         {
            const float u = (x + 0.5f) / n * 2.f - 1.f, v = (y + 0.5f) / n * 2.f - 1.f, r2 = u * u + v * v;
            const float nz = sqrtf(std::clamp(1.f - r2, 0.f, 1.f));
            const float dif = std::clamp(u * l[0] + v * l[1] + nz * l[2], 0.f, 1.f);
            const float base = 0.25f + 0.55f * dif + 0.9f * std::pow(dif, 40.f) + 0.15f * (1.f - nz);
            uint8_t* const o = &ball[((size_t)y * n + x) * 4];
            o[0] = o[1] = (uint8_t)std::clamp(base * 255.f, 0.f, 255.f);
            o[2] = (uint8_t)std::clamp(base * 1.03f * 255.f, 0.f, 255.f);
            o[3] = (uint8_t)(std::clamp((1.f - sqrtf(r2)) * n / 2.f, 0.f, 1.f) * 255.f);
         }
   }

   // Sprites of the steps: 8 bits images (parts at rest fused in the table, lights as additive images)
   struct Img
   {
      nlohmann::json e;
      int y0, w, h;
      std::vector<uint8_t> px; // RGBA8
   };
   std::vector<Img> imgs;
   std::vector<nlohmann::json> emptyStates;
   std::vector<float> refLin; // lights reference (parts at rest, lights off), linear colors, rows from the top
   for (const char* const passo : { "palette", "luci", "pezzi", "palla" })
   {
      nlohmann::json list;
      try
      {
         std::ifstream f(s_folder / ("sprite_"s + passo + ".json"));
         list = nlohmann::json::parse(f);
      }
      catch (const std::exception&)
      {
         PLOGE << "Export2D: sprite_" << passo << ".json not readable";
         return false;
      }
      for (const auto& e : list["sprite"])
      {
         const int w = e.value("w", 0), h = e.value("h", 0);
         if ((!w || !h) && IsState(e.value("tipo", ""s)))
         {
            emptyStates.push_back(e); // state with nothing to show (target dropped, ring hidden): an empty frame
            continue;
         }
         if (!w || !h)
            continue;
         if (e.value("tipo", ""s) == "luce_rif")
         {
            std::vector<uint8_t> raw;
            if (w != W || h != H || !ReadBinary(s_folder / e.value("file", ""s), raw, N * 8))
            {
               PLOGE << "Export2D: lights reference missing or with a wrong size";
               return false;
            }
            refLin.resize(N * 3);
            for (int y = 0; y < H; y++)
               for (int x = 0; x < W; x++)
               {
                  const uint16_t* const c = reinterpret_cast<const uint16_t*>(raw.data()) + ((size_t)(bottom ? H - 1 - y : y) * W + x) * 4;
                  for (int k = 0; k < 3; k++)
                     refLin[((size_t)y * W + x) * 3 + k] = HalfToFloat(c[k]);
               }
            continue;
         }
         if (e.value("tipo", ""s) == "riposo_prof")
         {
            // Parts at rest in the distance map (opaque and transparent ones): the ball passes under them
            std::vector<uint8_t> rd;
            if (w != W || h != H || !ReadBinary(s_folder / e.value("file", ""s), rd, N * 4))
            {
               PLOGE << "Export2D: depth of the parts at rest missing or with a wrong size";
               return false;
            }
            size_t changed = 0;
            for (int y = 0; y < H; y++)
               for (int x = 0; x < W; x++)
               {
                  const size_t i = (size_t)y * W + x;
                  const float d = reinterpret_cast<const float*>(rd.data())[(size_t)(bottom ? H - 1 - y : y) * W + x];
                  if (!(d < dep[i] - 1e-6f))
                     continue;
                  double p[3];
                  point(x, y, gl ? d * 2.0 - 1.0 : (double)d, p);
                  dep[i] = d;
                  empty[i] = 0;
                  height[i] = (float)p[2];
                  dist[i] = (float)sqrt((p[0] - cam[0]) * (p[0] - cam[0]) + (p[1] - cam[1]) * (p[1] - cam[1]) + (p[2] - cam[2]) * (p[2] - cam[2]));
                  changed++;
               }
            PLOGI << "Export2D: parts at rest in the distance map (" << changed << " pixels)";
            continue;
         }
         std::vector<uint8_t> raw;
         if (!ReadBinary(s_folder / e.value("file", ""s), raw, (size_t)w * h * 8))
         {
            PLOGE << "Export2D: sprite file " << e.value("file", ""s) << " missing or with a wrong size";
            return false;
         }
         const int x0 = e.value("x", 0);
         const int y0 = bottom ? H - (e.value("y", 0) + h) : e.value("y", 0);
         const string kind = e.value("tipo", ""s);
         if (kind == "palla" && !BallFrameWhole(list, w, h))
            continue; // baked ball partly covered by something: stretched to a whole ball it would show half a ball
         Img img { e, y0, w, h, std::vector<uint8_t>((size_t)w * h * 4, 0) };
         uint8_t maxAdd = 0;
         for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
            {
               const uint16_t* const c = reinterpret_cast<const uint16_t*>(raw.data()) + ((size_t)(bottom ? h - 1 - y : y) * w + x) * 4;
               const float cf[3] = { HalfToFloat(c[0]), HalfToFloat(c[1]), HalfToFloat(c[2]) };
               uint8_t t[3];
               Tonemap(cf, t);
               uint8_t* const o = &img.px[((size_t)y * w + x) * 4];
               if (HalfToFloat(c[3]) <= 0.5f)
               {
                  if (kind != "luce" && kind != "riposo")
                     memcpy(o, t, 3); // transparent, but with its color: no dark fringe when the image is filtered
                  continue;
               }
               const size_t ti = (size_t)(y0 + y) * W + (x0 + x);
               if (kind == "riposo")
               {
                  memcpy(&rgba[ti * 4], t, 3); // never changes in the 2D game: fused in the table
               }
               else if (kind == "luce")
               {
                  uint8_t pre[3];
                  Tonemap(refLin.empty() ? &lin[ti * 3] : &refLin[ti * 3], pre);
                  for (int k = 0; k < 3; k++)
                  {
                     o[k] = (uint8_t)std::max(0, (int)t[k] - (int)pre[k]);
                     maxAdd = std::max(maxAdd, o[k]);
                  }
                  o[3] = 255;
               }
               else
               {
                  memcpy(o, t, 3);
                  o[3] = 255;
               }
            }
         if (kind == "riposo" || (kind == "luce" && maxAdd < 3))
            continue;
         imgs.push_back(std::move(img));
      }
   }

   // One ball image only (user test 27/11: the ball changed look while moving between the baked positions): the whole baked
   // ball nearest the middle of the table, cut to a clean disc (no table around it, soft edge) from the baking camera
   {
      int best = -1;
      double bestD = 1e30;
      for (size_t n = 0; n < imgs.size(); n++)
         if (imgs[n].e.value("tipo", ""s) == "palla")
         {
            const double dx = imgs[n].e.value("bx", 0.f) - 476.0, dy = imgs[n].e.value("by", 0.f) - 1269.0;
            if (dx * dx + dy * dy < bestD)
            {
               bestD = dx * dx + dy * dy;
               best = (int)n;
            }
         }
      if (best >= 0)
      {
         const Img src = imgs[best];
         auto proj = [&VP, W, H](double x, double y, double z, double& px, double& py)
         {
            double q[4];
            for (int k = 0; k < 4; k++)
               q[k] = x * VP[k] + y * VP[4 + k] + z * VP[8 + k] + VP[12 + k];
            px = (q[0] / q[3] + 1.0) * 0.5 * W;
            py = (1.0 - q[1] / q[3]) * 0.5 * H;
         };
         const double bx = src.e.value("bx", 0.f), by = src.e.value("by", 0.f);
         double cx, cy, ex, ey;
         proj(bx, by, 25.0, cx, cy);
         proj(bx + 25.0, by, 25.0, ex, ey);
         const double R = fabs(ex - cx) * 0.97; // a hair inside: the baked edge holds a thin ring of table
         const int D = std::max(4, (int)ceil(2.0 * R) + 2);
         const double sc = 2.0 * R / (D - 2), sx0 = src.e.value("x", 0), sy0 = src.y0;
         Img out { src.e, 0, D, D, std::vector<uint8_t>((size_t)D * D * 4, 0) };
         for (int v = 0; v < D; v++)
            for (int u = 0; u < D; u++)
            {
               const double du = (u + 0.5 - D * 0.5) * sc, dv = (v + 0.5 - D * 0.5) * sc;
               // bilinear sample of the baked ball (clamped to its image)
               const double fx = std::clamp(cx + du - sx0 - 0.5, 0.0, (double)src.w - 1.001), fy = std::clamp(cy + dv - sy0 - 0.5, 0.0, (double)src.h - 1.001);
               const int ix = (int)fx, iy = (int)fy;
               const double ax = fx - ix, ay = fy - iy;
               uint8_t* const o = &out.px[((size_t)v * D + u) * 4];
               for (int k = 0; k < 3; k++)
               {
                  auto at = [&src, k](int x, int y) { return (double)src.px[((size_t)y * src.w + x) * 4 + k]; };
                  const int x1 = std::min(ix + 1, src.w - 1), y1 = std::min(iy + 1, src.h - 1);
                  o[k] = (uint8_t)std::lround((at(ix, iy) * (1 - ax) + at(x1, iy) * ax) * (1 - ay) + (at(ix, y1) * (1 - ax) + at(x1, y1) * ax) * ay);
               }
               const double d = sqrt(du * du + dv * dv);
               o[3] = (uint8_t)std::lround(std::clamp(R - d + 0.5, 0.0, 1.0) * 255.0);
            }
         out.e["w"] = D;
         out.e["h"] = D;
         out.e["x"] = (int)std::lround(cx - D * 0.5);
         out.y0 = (int)std::lround(cy - D * 0.5);
         imgs.erase(std::remove_if(imgs.begin(), imgs.end(), [](const Img& im) { return im.e.value("tipo", ""s) == "palla"; }), imgs.end());
         imgs.push_back(std::move(out));
         PLOGI << "Export2D: one clean ball image (" << D << " px, from the one baked at " << bx << ", " << by << ")";
      }
   }

   // Atlas: shelves 2048 wide, tallest images first
   constexpr int LARG = 2048;
   std::stable_sort(imgs.begin(), imgs.end(), [](const Img& a, const Img& b) { return a.h > b.h; });
   std::vector<std::pair<int, int>> pos;
   int ax = 0, ay = 0, rip = 0;
   for (const Img& im : imgs)
   {
      if (ax + im.w + 2 > LARG)
      {
         ax = 0;
         ay += rip + 2;
         rip = 0;
      }
      pos.push_back({ ax, ay });
      ax += im.w + 2;
      rip = std::max(rip, im.h);
   }
   const int AH = std::max(ay + rip, 1);
   std::vector<uint8_t> atlas((size_t)LARG * AH * 4, 0);
   std::vector<std::pair<string, string>> order;
   std::map<std::pair<string, string>, nlohmann::json> frames;
   for (size_t n = 0; n < imgs.size(); n++)
   {
      const Img& im = imgs[n];
      for (int y = 0; y < im.h; y++)
         memcpy(&atlas[((size_t)(pos[n].second + y) * LARG + pos[n].first) * 4], &im.px[(size_t)y * im.w * 4], (size_t)im.w * 4);
      nlohmann::json fr;
      fr["valore"] = im.e.value("valore", 0.f);
      fr["x"] = im.e.value("x", 0);
      fr["y"] = im.y0;
      fr["w"] = im.w;
      fr["h"] = im.h;
      fr["u0"] = (double)pos[n].first / LARG;
      fr["v0"] = (double)pos[n].second / AH;
      fr["u1"] = (double)(pos[n].first + im.w) / LARG;
      fr["v1"] = (double)(pos[n].second + im.h) / AH;
      if (im.e.value("tipo", ""s) == "palla")
      {
         fr["bx"] = im.e.value("bx", 0.f);
         fr["by"] = im.e.value("by", 0.f);
      }
      const std::pair<string, string> key { im.e.value("nome", ""s), im.e.value("tipo", ""s) };
      if (!frames.count(key))
         order.push_back(key);
      frames[key].push_back(fr);
   }
   for (const nlohmann::json& e : emptyStates)
   {
      const std::pair<string, string> key { e.value("nome", ""s), e.value("tipo", ""s) };
      if (frames.count(key)) // parts never visible are left out
         frames[key].push_back({ { "valore", e.value("valore", 0.f) }, { "x", 0 }, { "y", 0 }, { "w", 0 }, { "h", 0 }, { "u0", 0 }, { "v0", 0 }, { "u1", 0 }, { "v1", 0 } });
   }
   // Visible parts drawn by state with no pixel in any state (2026-12-02): completely behind other static parts in the baked
   // view (e.g. a bumper under a lamp and a sphere). Nothing of them can be seen, so no image is made; it is said in the log
   // and in play2d.json ("parti_nascoste"), to tell it apart from a bake that failed
   nlohmann::json hidden = nlohmann::json::array();
   {
      std::set<std::pair<string, string>> seen;
      for (const nlohmann::json& e : emptyStates)
      {
         const std::pair<string, string> key { e.value("nome", ""s), e.value("tipo", ""s) };
         if (frames.count(key) || !IsState(key.second) || !seen.insert(key).second)
            continue;
         for (IEditable* part : g_pplayer->m_ptable->GetParts())
         {
            if (part->GetName() != key.first)
               continue;
            bool visible = false;
            switch (part->GetItemType())
            {
            case eItemBumper: visible = static_cast<Bumper*>(part)->m_d.m_visible; break;
            case eItemHitTarget: visible = static_cast<HitTarget*>(part)->m_d.m_visible; break;
            case eItemTrigger: visible = static_cast<Trigger*>(part)->m_d.m_visible; break;
            case eItemPlunger: visible = static_cast<Plunger*>(part)->m_d.m_visible; break;
            default: break;
            }
            if (visible)
            {
               hidden.push_back({ { "nome", key.first }, { "tipo", key.second }, { "motivo", "completamente dietro altre parti statiche nella vista cotta: nessun pixel visibile in nessuno stato" } });
               PLOGW << "Export2D: visible part '" << key.first << "' (" << key.second << ") is completely behind static parts in the baked view: no image in any state (nothing of it can be seen)";
            }
            break;
         }
      }
   }
   nlohmann::json parti = nlohmann::json::array();
   for (const auto& key : order)
   {
      nlohmann::json fr = frames[key];
      std::stable_sort(fr.begin(), fr.end(), [](const nlohmann::json& a, const nlohmann::json& b) { return a["valore"].get<float>() < b["valore"].get<float>(); });
      nlohmann::json pj = { { "nome", key.first }, { "tipo", key.second }, { "fotogrammi", fr } };
      if (key.second == "trigger")
         for (IEditable* part : g_pplayer->m_ptable->GetParts())
            if (part->GetItemType() == eItemTrigger && part->GetName() == key.first)
            {
               pj["animazione"] = TriggerAnimation(static_cast<Trigger*>(part));
               break;
            }
      parti.push_back(std::move(pj));
   }

   // Old 'sopra' layer (height threshold), kept for runtimes without the exact cover
   const float band = info.value("fascia_alto", 0.f);
   std::vector<uint8_t> sopra = rgba;
   for (size_t i = 0; i < N; i++)
      sopra[i * 4 + 3] = (height[i] > soglia && !empty[i]) ? 255 : 0;
   for (const Img& im : imgs)
      if (im.e.value("tipo", ""s) != "luce")
         for (int y = 0; y < im.h; y++)
            for (int x = 0; x < im.w; x++)
               if (im.px[((size_t)y * im.w + x) * 4 + 3])
                  sopra[((size_t)(im.y0 + y) * W + im.e.value("x", 0) + x) * 4 + 3] = 0;
   const int bandRows = (int)std::lround(H * band);
   for (int y = 0; y < std::min(bandRows, H); y++)
      for (int x = 0; x < W; x++)
         sopra[((size_t)y * W + x) * 4 + 3] = 0;

   // Top band: black (the cabinet above the table is not wanted; the backglass and the score display are drawn there)
   for (int y = 0; y < std::min(bandRows, H); y++)
      for (int x = 0; x < W; x++)
      {
         uint8_t* const px = &rgba[((size_t)y * W + x) * 4];
         px[0] = px[1] = px[2] = 0;
         px[3] = 255;
      }

   // Write the final folder
   const std::filesystem::path out = FinalFolder();
   std::error_code ec;
   std::filesystem::create_directories(out, ec);
   bool ok = SavePng(out / "fondo.png", W, H, rgba.data()) && SavePng(out / "sopra.png", W, H, sopra.data()) && SavePng(out / "palla.png", 128, 128, ball.data());
   if (!imgs.empty())
      ok = ok && SavePng(out / "atlas.png", LARG, AH, atlas.data());
   {
      std::ofstream f(out / "distanza.bin", std::ios::binary | std::ios::trunc);
      f.write(reinterpret_cast<const char*>(dist.data()), (std::streamsize)(N * sizeof(float)));
      ok = ok && (bool)f;
   }
   nlohmann::json j;
   j["formato_versione"] = 1;
   j["larghezza"] = W;
   j["altezza"] = H;
   j["soglia_sopra"] = soglia;
   j["camera"] = { cam[0], cam[1], cam[2] };
   j["inv_vp"] = std::vector<double>(inv, inv + 16);
   j["z_vicino"] = gl ? -1.0 : 0.0;
   j["fascia_alto"] = band;
   {
      // Screen layout chosen in Export 2D > Screen & Framing: embedded backglass / score view as parts (0..1) of the whole
      // screen, so the game puts them in the same place on any screen size (and keeps proportions with side bars)
      nlohmann::json sc;
      sc["fascia"] = band;
      const VPX::Window* const wnd = g_pplayer->m_renderer->m_renderDevice->m_outputWnd.empty() ? nullptr : g_pplayer->m_renderer->m_renderDevice->m_outputWnd[0];
      auto embedded = [&](const char* key, const VPX::RenderOutput& o)
      {
         if (o.GetMode() != VPX::RenderOutput::OM_EMBEDDED || !o.GetEmbeddedWindow() || !wnd || wnd->GetWidth() <= 0 || wnd->GetHeight() <= 0)
            return;
         int x, y;
         o.GetEmbeddedWindow()->GetPos(x, y);
         const double ww = wnd->GetWidth(), wh = wnd->GetHeight();
         sc[key] = { x / ww, y / wh, o.GetEmbeddedWindow()->GetWidth() / ww, o.GetEmbeddedWindow()->GetHeight() / wh };
      };
      embedded("backglass", g_pplayer->m_backglassOutput);
      embedded("punteggio", g_pplayer->m_scoreViewOutput);
      j["schermo"] = sc;
   }
   j["parti"] = parti;
   if (!hidden.empty())
      j["parti_nascoste"] = hidden;
   {
      std::ofstream f(out / "play2d.json", std::ios::trunc);
      f << j.dump(2) << "\n";
      ok = ok && (bool)f;
   }
   ok = ok && WriteWeight(out, parti, W, H, VP, sopra);
   PLOGI << "Export2D: final 2D folder " << (ok ? "written to " : "NOT written (error) to ") << PathToUTF8(out) << " (" << imgs.size() << " images of " << parti.size() << " parts)";
   return ok;
}

static void FinishSprites()
{
   for (auto& [passo, json] : s_spritesJson)
   {
      std::ofstream f(s_folder / ("sprite_" + passo + ".json"), std::ios::trunc);
      f << json << "\n  ]\n}\n";
   }
   UpdateRegister();
   if (bgfx::isValid(s_sColorTex))
      bgfx::destroy(s_sColorTex);
   if (bgfx::isValid(s_sDepthTex))
      bgfx::destroy(s_sDepthTex);
   s_sColorTex = s_sDepthTex = BGFX_INVALID_HANDLE;
   s_onlyPart = nullptr;
   s_forceDepth = false;
   s_drawn.clear();
   for (Light* light : s_lights)
      light->m_export2DIntensity = -1.f;
   PLOGI << "Export2D: sprites saved (" << s_jobs.size() << ")";
   if (g_pplayer)
      g_pplayer->SetCloseState(Player::CS_CLOSE_APP);
}

bool IsBakingSprites() { return s_onlyPart != nullptr; }

bool ForceDepthWrite() { return s_forceDepth; }

bool IsBakingLight() { return s_onlyPart != nullptr && s_onlyPart->GetItemType() == eItemLight; }

bool SkipPart(IEditable* part) { return s_onlyPart != nullptr && std::find(s_drawn.begin(), s_drawn.end(), part) == s_drawn.end(); }

// Step 'misura' (Export 2D > Screen & Framing > Fit): the playfield fills the screen width, its bottom on the bottom edge
// and its top right under the wanted band (0 = the table takes the whole height, the backglass goes over its top). The
// viewer height is searched for that: higher = flatter and longer table. When even the flattest view leaves space, it
// becomes the band; when the most 3D view (30 cm) is still too long, the table fills the height (bars on the sides).
static void Measure()
{
   PinTable* const t = g_pplayer->m_ptable;
   const Settings& st = t->GetSettings();
   const VPX::Window* const wnd = g_pplayer->m_renderer->m_renderDevice->m_outputWnd[0];
   const float screenAspect = (float)wnd->GetWidth() / (float)std::max(1, wnd->GetHeight());
   float wantedBand = 0.f;
   if (const char* const v = std::getenv("VPX_EXPORT2D_FASCIA"); v && *v)
      wantedBand = clamp((float)atof(v), 0.f, 0.4f);
   vec3 playerPos(st.GetPlayer_ScreenPlayerX(), st.GetPlayer_ScreenPlayerY(), st.GetPlayer_ScreenPlayerZ());
   // Raised parts over the playfield (ramps, walls, toys at the back): they make the top of the table on screen.
   // Big primitives (wider than 60% of the table: cabinet, hood, side rails) are left out
   vector<Vertex3Ds> raised;
   for (IEditable* part : t->GetParts())
   {
      vector<Vertex3Ds> b;
      part->GetBoundingVertices(b, nullptr);
      if (b.empty())
         continue;
      float bx0 = 1e9f, bx1 = -1e9f;
      for (const Vertex3Ds& v : b)
      {
         bx0 = std::min(bx0, v.x);
         bx1 = std::max(bx1, v.x);
      }
      if (part->GetItemType() == eItemPrimitive && bx1 - bx0 > 0.6f * (t->m_right - t->m_left))
         continue;
      for (const Vertex3Ds& v : b)
         if (v.x >= t->m_left && v.x <= t->m_right && v.y >= t->m_top && v.y <= t->m_bottom && v.z >= 0.f && v.z < 400.f)
            raised.push_back(v);
   }
   // Playfield rectangle on screen, in clip space of the table area under a band (same layout as RenderView)
   auto bounds = [&](float band, float& x0, float& x1, float& y0, float& y1)
   {
      ViewSetup vs = t->mViewSetups[BG_FULLSCREEN];
      const float aspect = screenAspect / (1.f - band);
      vs.SetWindowAutofit(t, playerPos, aspect, st.GetPlayer_CabinetAutofitPos(), false, true, [](string) { });
      ModelViewProj mvp;
      vs.ComputeMVP(t, aspect, false, mvp);
      x0 = y0 = 1e9f;
      x1 = y1 = -1e9f;
      for (const Vertex3Ds& c : { Vertex3Ds(t->m_left, t->m_top, 0.f), Vertex3Ds(t->m_right, t->m_top, 0.f), Vertex3Ds(t->m_left, t->m_bottom, 0.f), Vertex3Ds(t->m_right, t->m_bottom, 0.f) })
      {
         Vertex3Ds p = c;
         mvp.GetModelViewProj(0).MultiplyVector(p);
         x0 = std::min(x0, p.x);
         x1 = std::max(x1, p.x);
         y0 = std::min(y0, p.y);
         y1 = std::max(y1, p.y);
      }
      // Only the top (sides and bottom stay the playfield edges): 95th percentile of the raised parts, so a few tall
      // pieces (invisible walls, light bars, posts of the cabinet) do not leave the cabinet visible above the table
      vector<float> ys;
      ys.reserve(raised.size());
      for (const Vertex3Ds& v : raised)
      {
         Vertex3Ds p = v;
         mvp.GetModelViewProj(0).MultiplyVector(p);
         ys.push_back(p.y);
      }
      if (!ys.empty())
      {
         const size_t k = (ys.size() * 97) / 100;
         std::nth_element(ys.begin(), ys.begin() + (ptrdiff_t)std::min(k, ys.size() - 1), ys.end());
         y1 = std::max(y1, ys[std::min(k, ys.size() - 1)]);
      }
   };
   // Free space left in the table area when the table fills the width (negative: the table is taller than the area)
   auto spare = [&](float band)
   {
      float x0, x1, y0, y1;
      bounds(band, x0, x1, y0, y1);
      return (1.f - band) * (1.f - (y1 - y0) / (x1 - x0));
   };
   // Viewer height: lower = more 3D and shorter table (wide screens), higher = flatter and longer table (tall screens)
   constexpr float Z_MIN = 30.f, Z_MAX = 150.f; // beyond ~2.5 m VPX shows the sky
   playerPos.z = Z_MIN;
   if (spare(wantedBand) > 0.f)
   {
      playerPos.z = Z_MAX;
      if (spare(wantedBand) < 0.f)
      {
         float lo = Z_MIN, hi = Z_MAX;
         for (int i = 0; i < 24; i++)
         {
            playerPos.z = 0.5f * (lo + hi);
            (spare(wantedBand) > 0.f ? lo : hi) = playerPos.z;
         }
         playerPos.z = hi; // the table just fills the height (never a gap at the top)
      }
   }
   // Band: the wanted one, plus the space the flattest view could not fill
   float band = wantedBand;
   for (int i = 0; i < 12; i++)
   {
      const float s = spare(band);
      if (s <= 0.001f)
         break;
      band = std::min(band + s, 0.4f);
   }
   float x0, x1, y0, y1;
   bounds(band, x0, x1, y0, y1);
   const bool fillHeight = (y1 - y0) > (x1 - x0) * 1.0005f;
   const float zoom = fillHeight ? 2.f / (y1 - y0) : 2.f / (x1 - x0);
   const float moveX = -zoom * (x0 + x1) * 0.25f; // centered (the move is in half area units, see RenderView)
   const float moveY = (-1.f - zoom * y0) * 0.5f;  // playfield bottom on the bottom edge
   PLOGI << "Export2D: fit bounds x " << x0 << " " << x1 << " y " << y0 << " " << y1 << " band " << band << " viewer " << playerPos.z;
   nlohmann::json j = { { "fascia", band }, { "zoom", zoom }, { "sposta_x", moveX }, { "sposta_y", moveY }, { "altezza_occhio", playerPos.z },
      { "riempie", fillHeight ? "altezza" : "larghezza" }, { "limiti", { x0, x1, y0, y1 } } }; // limiti: the table in the area (clip space, before zoom and move)
   std::error_code ec;
   std::filesystem::create_directories(s_folder, ec);
   std::ofstream f(s_folder / "misura.json", std::ios::trunc);
   f << j.dump(2) << "\n";
   PLOGI << "Export2D: screen fit measured " << j.dump();
}

void BeforeRender()
{
   if (s_enabled != 1)
      return;
   if (s_passo == "misura")
   {
      static bool done = false;
      if (!done && g_pplayer)
      {
         done = true;
         Measure();
         g_pplayer->SetCloseState(Player::CS_CLOSE_APP);
      }
      return;
   }
   std::lock_guard lock(s_mutex);
   if (s_sphase == SPhase::Build)
   {
      BuildJobs();
      s_sphase = SPhase::Ready;
   }
   if (s_sphase == SPhase::Ready)
   {
      if (s_jobIdx >= s_jobs.size())
      {
         s_sphase = SPhase::Done;
         FinishSprites();
         return;
      }
      const SpriteJob& job = s_jobs[s_jobIdx];
      SpriteGroup& grp = s_groups[job.group];
      s_forceDepth = job.kind == "riposo" && job.step == 1;
      if (job.step == 0 && (job.kind == "flipper" || IsMover(job.kind)))
         ResolveGroup(grp);
      if (job.kind == "palla")
      {
         if (!s_bakeBall)
            s_bakeBall = g_pplayer->CreateBall(s_ballPos[job.step].x, s_ballPos[job.step].y, s_ballPos[job.step].z, 0.f, 0.f, 0.f, 25.f, 1.f);
         grp.drawn = { s_bakeBall };
      }
      if (job.kind == "riposo")
      {
         // Every part except balls, flippers with their decorations, lights and flashers (drawn live or baked apart)
         auto withSprites = [](const IEditable* p) { const ItemTypeEnum t = p->GetItemType(); return t == eItemFlipper || t == eItemSpinner || t == eItemGate; };
         for (SpriteGroup& other : s_groups)
            if (withSprites(other.part))
               ResolveGroup(other);
         grp.drawn.clear();
         for (IEditable* part : g_pplayer->m_ptable->GetParts())
         {
            const ItemTypeEnum t = part->GetItemType();
            if (t == eItemBall || t == eItemFlipper || t == eItemLight || t == eItemFlasher)
               continue;
            if ((t == eItemBumper || t == eItemHitTarget || t == eItemPlunger || t == eItemTrigger) && s_stateRest.count(part))
               continue; // drawn by state
            bool linked = false;
            for (size_t i = 0; i < s_primitives.size(); i++)
               if (s_primitives[i] == part && i < s_everMoved.size() && s_everMoved[i])
                  linked = true; // moving primitive: never frozen in the rest layer
            for (const SpriteGroup& other : s_groups)
               if (withSprites(other.part) && (other.part == part || std::find(other.drawn.begin(), other.drawn.end(), part) != other.drawn.end()))
                  linked = true; // has its own images (or moves with a part that has them)
            if (!linked)
               grp.drawn.push_back(part);
         }
         PLOGI << "Export2D: rest layer with " << grp.drawn.size() << " parts";
      }
      if (IsState(job.kind))
         grp.drawn = { job.part };
      if (job.kind == "luce" || job.kind == "luce_rif")
      {
         grp.drawn.clear();
         for (IEditable* part : g_pplayer->m_ptable->GetParts())
         {
            const ItemTypeEnum t = part->GetItemType();
            if (t == eItemBall || t == eItemFlasher || (t == eItemLight && (job.kind == "luce_rif" || part != job.part)))
               continue;
            grp.drawn.push_back(part);
         }
      }
      s_onlyPart = job.part;
      s_drawn = job.step < 0 ? std::vector<IEditable*> { job.part } : grp.drawn;
      ApplyJobState(job);
      s_waitFrames = job.step < 0 ? WAIT_PROBE : WAIT_FRAMES;
      s_sphase = SPhase::Capturing;
   }
   else if (s_sphase == SPhase::Capturing && s_sReadyFrame == UINT32_MAX && !s_captureFrame)
   {
      const SpriteJob& job = s_jobs[s_jobIdx];
      TrackMovingPrimitives();
      ApplyJobState(job);
      if (--s_waitFrames > 0)
         return;
      if (job.step < 0)
      {
         s_groups[job.group].probes.push_back(SnapshotPrimitives());
         s_jobIdx++;
         s_sphase = SPhase::Ready;
      }
      else if (s_drawn.empty())
      {
         s_jobIdx++; // Nothing to draw (invisible flipper without decorations)
         s_sphase = SPhase::Ready;
      }
      else
         s_captureFrame = true;
   }
   else if (s_sphase == SPhase::Capturing)
      ApplyJobState(s_jobs[s_jobIdx]);
}

void AfterDynamics(RenderDevice* rd, RenderTarget* rt)
{
   if (s_enabled != 1 || !s_captureFrame)
      return;
   s_captureFrame = false;
   {
      std::lock_guard lock(s_mutex);
      s_sReadyFrame = UINT32_MAX - 1; // readback pending (set to the ready frame by the end of frame command)
   }
   rd->AddEndOfFrameCmd([rd, rt]()
      {
         const uint16_t w = (uint16_t)rt->GetWidth(), h = (uint16_t)rt->GetHeight();
         if (!bgfx::isValid(s_sColorTex))
         {
            s_sWidth = w;
            s_sHeight = h;
            s_sColorFormat = rt->GetCoreColorFormat();
            s_sDepthFormat = rt->GetCoreDepthFormat();
            s_sColorTex = bgfx::createTexture2D(w, h, false, 1, s_sColorFormat, BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK);
            s_sDepthTex = bgfx::createTexture2D(w, h, false, 1, s_sDepthFormat, BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK);
            s_sColorData.resize((size_t)w * h * BytesPerPixel(s_sColorFormat));
            s_sDepthData.resize((size_t)w * h * BytesPerPixel(s_sDepthFormat));
            PLOGI << "Export2D: sprite readback " << w << "x" << h << " color " << FormatName(s_sColorFormat) << " depth " << FormatName(s_sDepthFormat);
         }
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
         bgfx::blit(rd->m_activeViewId, region(s_sColorTex), region(rt->GetCoreColorTexture()));
         bgfx::blit(rd->m_activeViewId, region(s_sDepthTex), region(rt->GetCoreDepthTexture()));
         const uint32_t f1 = bgfx::read(region(s_sColorTex), s_sColorData.data());
         const uint32_t f2 = bgfx::read(region(s_sDepthTex), s_sDepthData.data());
         std::lock_guard lock(s_mutex);
         s_sReadyFrame = std::max(f1, f2);
      });
}

// Returns false (and writes nothing) when the image is empty and allowEmpty is false
static bool SaveSprite(const SpriteJob& job, bool allowEmpty)
{
   const int w = s_sWidth, h = s_sHeight;
   if (w != s_width || h != s_height || s_sColorFormat != bgfx::TextureFormat::RGBA16F)
   {
      PLOGE << "Export2D: sprite buffer " << w << "x" << h << " " << FormatName(s_sColorFormat) << " does not match the static prepass, skipped";
      return true;
   }
   if (job.kind == "luce_rif")
   {
      // Reference for the lights: whole screen, RGBA16F, rows as fondo_colore.bin
      s_lightRef = s_sColorData;
      const string file = "sprite/luci/luci_spente.bin";
      WriteRaw(s_folder / file, s_sColorData);
      std::ostringstream e;
      e << (s_spritesWritten["luci"]++ ? ",\n" : "") << "    {\"nome\": \"luci_spente\", \"tipo\": \"luce_rif\", \"passo\": 0, \"valore\": 0, \"x\": 0, \"y\": 0, \"w\": " << w
        << ", \"h\": " << h << ", \"file\": \"" << file << "\"}";
      s_spritesJson["luci"] += e.str();
      return true;
   }
   if (job.kind == "riposo" && job.step == 1)
   {
      // Depth of the table with the parts at rest (D32F, whole screen, rows as fondo_profondita.bin)
      if (s_sDepthFormat != bgfx::TextureFormat::D32F)
      {
         PLOGE << "Export2D: depth of the parts at rest in " << FormatName(s_sDepthFormat) << ", skipped";
         return true;
      }
      const string file = "sprite/pezzi/riposo_profondita.bin";
      WriteRaw(s_folder / file, s_sDepthData);
      std::ostringstream e;
      e << (s_spritesWritten["pezzi"]++ ? ",\n" : "") << "    {\"nome\": \"riposo\", \"tipo\": \"riposo_prof\", \"passo\": 1, \"valore\": 0, \"x\": 0, \"y\": 0, \"w\": " << w
        << ", \"h\": " << h << ", \"file\": \"" << file << "\", \"byte_pixel\": 4}";
      s_spritesJson["pezzi"] += e.str();
      return true;
   }
   const int band = g_pplayer ? (int)((float)h * RenderView::GetPlayfieldTopBand(g_pplayer->m_ptable) + 0.5f) : 0;
   const bool flipY = bgfx::getCaps()->originBottomLeft;
   // Pixels of the part = in front of the static prepass
   int x0 = w, y0 = h, x1 = -1, y1 = -1;
   std::vector<uint8_t> mask((size_t)w * h, 0);
   for (int y = 0; y < h; y++)
   {
      const int screenY = flipY ? h - 1 - y : y;
      if (screenY < band)
         continue;
      for (int x = 0; x < w; x++)
      {
         const size_t i = (size_t)y * w + x;
         bool inPart;
         if (job.kind == "riposo")
         {
            // Moving parts at rest: in front of the static table, or changing its color (transparent parts)
            const uint16_t* const a = reinterpret_cast<const uint16_t*>(s_sColorData.data() + i * 8);
            const uint16_t* const b = reinterpret_cast<const uint16_t*>(s_colorData.data() + i * 8);
            float d = 0.f;
            for (int k = 0; k < 3; k++)
               d = std::max(d, fabsf(HalfToFloat(a[k]) - HalfToFloat(b[k])));
            inPart = DepthValue(s_sDepthData.data(), s_sDepthFormat, i) < s_prepassDepth[i] - 1e-6f || d > 0.004f;
         }
         else if (job.kind == "luce")
         {
            // Light: the pixels it brightens (difference with the table at rest with all lights off, else the static table)
            const uint16_t* const a = reinterpret_cast<const uint16_t*>(s_sColorData.data() + i * 8);
            const uint16_t* const b = reinterpret_cast<const uint16_t*>((s_lightRef.size() == s_sColorData.size() ? s_lightRef : s_colorData).data() + i * 8);
            float d = 0.f;
            for (int k = 0; k < 3; k++)
               d = std::max(d, HalfToFloat(a[k]) - HalfToFloat(b[k]));
            inPart = d > 0.004f;
         }
         else
            inPart = DepthValue(s_sDepthData.data(), s_sDepthFormat, i) < s_prepassDepth[i] - 1e-6f;
         if (inPart)
         {
            mask[i] = 1;
            x0 = std::min(x0, x);
            x1 = std::max(x1, x);
            y0 = std::min(y0, y);
            y1 = std::max(y1, y);
         }
      }
   }
   if (x1 < x0 && !allowEmpty)
      return false;
   if (x1 < x0 && job.kind == "luce")
   {
      const Light* const l = static_cast<const Light*>(job.part);
      PLOGI << "Export2D: empty light '" << job.name << "' intensity " << l->m_d.m_intensity << " scale " << l->m_d.m_intensity_scale << " current " << l->m_currentIntensity
            << " locked " << l->m_lockedByLS << " bulb " << l->m_d.m_BulbLight << " visible " << l->m_d.m_visible;
   }
   const string passo = PassoDi(job.kind);
   const string file = "sprite/" + passo + "/" + job.name + "_" + std::to_string(job.step) + ".bin";
   int cw = 0, ch = 0;
   if (x1 >= x0)
   {
      cw = x1 - x0 + 1;
      ch = y1 - y0 + 1;
      // Cropped RGBA16F, alpha = 1 on the part pixels, 0 elsewhere (rows as stored, same origin as fondo_colore.bin)
      std::vector<uint8_t> out((size_t)cw * ch * 8);
      const uint16_t one = 0x3C00, zero = 0;
      for (int y = 0; y < ch; y++)
         for (int x = 0; x < cw; x++)
         {
            const size_t si = (size_t)(y0 + y) * w + (x0 + x), di = (size_t)y * cw + x;
            uint16_t* const d = reinterpret_cast<uint16_t*>(out.data() + di * 8);
            const uint16_t* const src = reinterpret_cast<const uint16_t*>(s_sColorData.data() + si * 8);
            d[0] = src[0];
            d[1] = src[1];
            d[2] = src[2];
            d[3] = mask[si] ? one : zero;
         }
      WriteRaw(s_folder / file, out);
   }
   std::ostringstream e;
   if (job.kind == "palla")
   {
      const Vertex3Ds& bp = s_ballPos[job.step];
      e << (s_spritesWritten[passo]++ ? ",\n" : "") << "    {\"nome\": \"palla\", \"tipo\": \"palla\", \"passo\": " << job.step << ", \"valore\": " << job.value << ", \"bx\": " << bp.x << ", \"by\": " << bp.y
        << ", \"x\": " << x0 << ", \"y\": " << y0 << ", \"w\": " << cw << ", \"h\": " << ch << ", \"file\": \"" << (cw ? file : "") << "\"}";
      s_spritesJson[passo] += e.str();
      return true;
   }
   e << (s_spritesWritten[passo]++ ? ",\n" : "") << "    {\"nome\": \"" << job.name << "\", \"tipo\": \"" << job.kind << "\", \"passo\": " << job.step << ", \"valore\": " << job.value
     << ", \"x\": " << x0 << ", \"y\": " << y0 << ", \"w\": " << cw << ", \"h\": " << ch << ", \"file\": \"" << (cw ? file : "") << "\"}";
   s_spritesJson[passo] += e.str();
   return true;
}

static void OnSpriteFrameSubmitted(uint32_t frameIdx)
{
   std::lock_guard lock(s_mutex);
   if (s_sphase != SPhase::Capturing || s_sReadyFrame == UINT32_MAX || frameIdx < s_sReadyFrame)
      return;
   const SpriteJob& job = s_jobs[s_jobIdx];
   s_sReadyFrame = UINT32_MAX;
   if (!SaveSprite(job, s_retrying || job.kind != "luce"))
   {
      // Empty light: redo it once, waiting longer (state changes may need a few more frames to show)
      s_retrying = true;
      s_waitFrames = WAIT_FRAMES * 4;
      PLOGI << "Export2D: light '" << job.name << "' empty, retrying";
      return;
   }
   s_retrying = false;
   s_jobIdx++;
   s_sphase = SPhase::Ready;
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
   OnSpriteFrameSubmitted(frameIdx);
   {
      std::lock_guard lock(s_mutex);
      if (s_state != State::Waiting || frameIdx < s_readyFrame)
         return;
      s_state = State::Done;
   }
   // Fingerprints of this run: the view (camera matrices + size) and the static table (its depth)
   {
      uint64_t h = Fnv(&s_width, sizeof(s_width));
      h = Fnv(&s_height, sizeof(s_height), h);
      h = Fnv(&s_view.m[0][0], sizeof(float) * 16, h);
      s_visualeId = HexId(Fnv(&s_proj.m[0][0], sizeof(float) * 16, h));
      s_fondoId = HexId(Fnv(s_depthData.data(), s_depthData.size()));
   }
   PLOGI << "Export2D: step " << s_passo << ", view " << s_visualeId << ", static table " << s_fondoId;
   if (Passo("fondo"))
      WriteFiles();
   bgfx::destroy(s_colorTex);
   bgfx::destroy(s_depthTex);
   s_colorTex = s_depthTex = BGFX_INVALID_HANDLE;
   if (s_passo == "esporta" || s_passo == "fondo")
   {
      if (s_passo == "esporta" && CheckRegister())
         BakeFinal();
      else
         UpdateRegister();
      if (g_pplayer)
         g_pplayer->SetCloseState(Player::CS_CLOSE_APP);
      return;
   }
   StartSpritePhase();
#endif
}

}
