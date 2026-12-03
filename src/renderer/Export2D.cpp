// license:GPLv3+
// Export2D: see Export2D.h

#include "core/stdafx.h"
#include "renderer/RenderView.h"
#include "Export2D.h"
#include "Export2DWeight.h"
#include "core/vpversion.h"

#include "core/player.h"
#include "parts/ball.h"
#include "parts/flipper.h"
#include "parts/gate.h"
#include "parts/spinner.h"
#include "physics/collideex.h"
#include "physics/PhysicsEngine.h"
#include "parts/light.h"
#include "parts/primitive.h"
#include "physics/hitplunger.h"
#include "physics/PhysicsEngine.h"
#include "parts/plunger.h"
#include "parts/hittarget.h"
#include "parts/bumper.h"
#include "parts/kicker.h"
#include "parts/ramp.h"
#include "parts/rubber.h"
#include "parts/surface.h"
#include "parts/trigger.h"
#include "parts/flasher.h"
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
// Parts changed by the table script (2026-12-01, full export): shown / hidden («script»), image swapped by the script
// («script_img», one image per image name written in the script), turned on itself by the script («script_rot», 12
// frames over 360 degrees)
static bool IsScriptKind(const string& kind) { return kind == "script" || kind == "script_img" || kind == "script_rot"; }
static string PassoDi(const string& kind) { return kind == "flipper" ? "palette"s : (kind == "luce" || kind == "luce_rif") ? "luci"s : (kind == "riposo" || kind == "trasparente" || IsScriptKind(kind) || IsMover(kind) || IsState(kind)) ? "pezzi"s : "palla"s; }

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
      // Measurement mode (VPX_MISURA2D, 2026-11-29): no pause either when the window loses the focus (the shots would stop)
      if (const char* const m = std::getenv("VPX_MISURA2D"); m && *m)
         Player::s_ignoreWndFocus = true;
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
static int s_restGroup = -1; // group of the rest layer: transparent parts are baked only when they are in it

// Opacity of a part seen from above (2026-12-03, transparency map): the material alpha VPX uses when it draws the part
// (Shader: alpha = opacity active ? opacity : 1). 1 = opaque or not visible. Only ramps, walls (top), primitives and
// rubbers: the parts of the rest layer that can be see-through. Image alpha is not counted (see trasparenza.bin notes).
static float PartOpacity(IEditable* part)
{
   string mat;
   bool visible = false;
   switch (part->GetItemType())
   {
   case eItemRamp: { const Ramp* const r = static_cast<Ramp*>(part); visible = r->m_d.m_visible; mat = r->m_d.m_szMaterial; break; }
   case eItemSurface: { const Surface* const s = static_cast<Surface*>(part); visible = s->m_d.m_topBottomVisible; mat = s->m_d.m_szTopMaterial; break; }
   case eItemPrimitive: { const Primitive* const p = static_cast<Primitive*>(part); visible = p->m_d.m_visible; mat = p->m_d.m_szMaterial; break; }
   case eItemRubber: { const Rubber* const r = static_cast<Rubber*>(part); visible = r->m_d.m_visible; mat = r->m_d.m_szMaterial; break; }
   default: return 1.f;
   }
   const Material* const m = visible ? g_pplayer->m_ptable->GetMaterial(mat) : nullptr;
   if (!m || !m->m_bOpacityActive)
      return 1.f;
   return std::clamp(m->m_fOpacity, 0.f, 1.f);
}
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
static bool WriteEditorInfo(const std::filesystem::path& out);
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

// Parts the TABLE SCRIPT shows / hides or drops / raises (2026-11-29, point C of the editor plan): «NAME.Visible = …» or
// «NAME.IsDropped = …» anywhere in the script, also through «For Each x In COLLECTION … x.Visible = … Next». Each one gets
// its own images (shown, hidden) even when it is invisible at the start, and stays out of the rest layer: the 2D game
// switches it. The same rule for every table: only the script text is read, nothing of it is run here. Lights and the
// parts with their own images (flippers, spinners, gates, bumpers, targets, plunger) keep their own baking. Parts drawn
// in the static prepass never change on screen in VPX either: their images come out empty and they are left out.
struct ScriptPart
{
   IEditable* part;
   bool visible = false, dropped = false, collidable = false; // properties the script writes
   bool startVisible = true, startDropped = false, startCollidable = true;
   // 2026-12-01 (full export): properties that MOVE the part (RotX, TransY…) and image names the script gives it
   std::vector<string> moved;
   std::vector<string> images;
   string imageProp;                 // "Image" or "ImageA" (the property the script writes)
   string startImage;
   std::map<string, float> startMoved;
   string spinProp;                  // RotX / RotY: the part turns on itself (frames), "" = moved as one image by the game
};
static std::vector<ScriptPart> s_scriptParts;

static IDispatch* PartDispatch(IEditable* part) { return part && part->GetIScriptable() ? part->GetIScriptable()->GetIDispatch() : nullptr; }

static bool GetBoolProp(IEditable* part, const wchar_t* name, bool& out)
{
   IDispatch* const d = PartDispatch(part);
   DISPID id;
   LPOLESTR n = const_cast<LPOLESTR>(name);
   if (!d || FAILED(d->GetIDsOfNames(IID_NULL, &n, 1, 0, &id)))
      return false;
   DISPPARAMS none = { nullptr, nullptr, 0, 0 };
   VARIANT v;
   VariantInit(&v);
   if (FAILED(d->Invoke(id, IID_NULL, 0, DISPATCH_PROPERTYGET, &none, &v, nullptr, nullptr)) || V_VT(&v) != VT_BOOL)
      return false;
   out = V_BOOL(&v) != VARIANT_FALSE;
   return true;
}

static void SetBoolProp(IEditable* part, const wchar_t* name, bool val)
{
   IDispatch* const d = PartDispatch(part);
   DISPID id;
   LPOLESTR n = const_cast<LPOLESTR>(name);
   if (!d || FAILED(d->GetIDsOfNames(IID_NULL, &n, 1, 0, &id)))
      return;
   VARIANT a;
   VariantInit(&a);
   V_VT(&a) = VT_BOOL;
   V_BOOL(&a) = val ? VARIANT_TRUE : VARIANT_FALSE;
   DISPID put = DISPID_PROPERTYPUT;
   DISPPARAMS prm = { &a, &put, 1, 1 };
   d->Invoke(id, IID_NULL, 0, DISPATCH_PROPERTYPUT, &prm, nullptr, nullptr, nullptr);
}

static bool GetVariantProp(IEditable* part, const wchar_t* name, VARIANT& out)
{
   IDispatch* const d = PartDispatch(part);
   DISPID id;
   LPOLESTR n = const_cast<LPOLESTR>(name);
   VariantInit(&out);
   if (!d || FAILED(d->GetIDsOfNames(IID_NULL, &n, 1, 0, &id)))
      return false;
   DISPPARAMS none = { nullptr, nullptr, 0, 0 };
   return SUCCEEDED(d->Invoke(id, IID_NULL, 0, DISPATCH_PROPERTYGET, &none, &out, nullptr, nullptr));
}

static void SetVariantProp(IEditable* part, const wchar_t* name, VARIANT& val)
{
   IDispatch* const d = PartDispatch(part);
   DISPID id;
   LPOLESTR n = const_cast<LPOLESTR>(name);
   if (!d || FAILED(d->GetIDsOfNames(IID_NULL, &n, 1, 0, &id)))
      return;
   DISPID put = DISPID_PROPERTYPUT;
   DISPPARAMS prm = { &val, &put, 1, 1 };
   d->Invoke(id, IID_NULL, 0, DISPATCH_PROPERTYPUT, &prm, nullptr, nullptr, nullptr);
}

static std::wstring Wide(const string& s) { return std::wstring(s.begin(), s.end()); }

static float GetFloatProp(IEditable* part, const string& name, float def = 0.f)
{
   VARIANT v;
   if (!GetVariantProp(part, Wide(name).c_str(), v))
      return def;
   VARIANT r;
   VariantInit(&r);
   const float f = SUCCEEDED(VariantChangeType(&r, &v, 0, VT_R4)) ? V_R4(&r) : def;
   VariantClear(&v);
   return f;
}

static void SetFloatProp(IEditable* part, const string& name, float f)
{
   VARIANT v;
   VariantInit(&v);
   V_VT(&v) = VT_R4;
   V_R4(&v) = f;
   SetVariantProp(part, Wide(name).c_str(), v);
}

static string GetStringProp(IEditable* part, const string& name)
{
   VARIANT v;
   if (!GetVariantProp(part, Wide(name).c_str(), v) || V_VT(&v) != VT_BSTR || !V_BSTR(&v))
      return string();
   const std::wstring w(V_BSTR(&v));
   VariantClear(&v);
   return string(w.begin(), w.end());
}

static void SetStringProp(IEditable* part, const string& name, const string& s)
{
   VARIANT v;
   VariantInit(&v);
   V_VT(&v) = VT_BSTR;
   V_BSTR(&v) = SysAllocString(Wide(s).c_str());
   SetVariantProp(part, Wide(name).c_str(), v);
   VariantClear(&v);
}

static const char* const MOVE_PROPS[] = { "rotx", "roty", "rotz", "transx", "transy", "transz", "objrotx", "objroty", "objrotz" };

// Script text, line by line, without comments, lower case: the names and properties written by it
static void FindScriptParts()
{
   s_scriptParts.clear();
   PinTable* const t = g_pplayer->m_ptable;
   std::map<string, std::set<string>> props; // lower case name -> "visible" / "isdropped" / "collidable"
   const string src = lowerCase(t->m_script_text.empty() ? DesignTable()->m_script_text : t->m_script_text);
   std::vector<std::pair<string, string>> loops; // For Each variable -> collection
   auto isWord = [](char c) { return std::isalnum((unsigned char)c) || c == '_'; };
   size_t pos = 0;
   while (pos < src.size())
   {
      size_t end = src.find('\n', pos);
      if (end == string::npos)
         end = src.size();
      string line = src.substr(pos, end - pos);
      pos = end + 1;
      bool inText = false;
      for (size_t i = 0; i < line.size(); i++)
      {
         if (line[i] == '"')
            inText = !inText;
         else if (line[i] == '\'' && !inText)
         {
            line.resize(i);
            break;
         }
      }
      // statements of the line (split on ':' outside texts)
      std::vector<string> parts;
      {
         string cur;
         inText = false;
         for (char c : line)
         {
            if (c == '"')
               inText = !inText;
            if (c == ':' && !inText)
            {
               parts.push_back(cur);
               cur.clear();
            }
            else
               cur += c;
         }
         parts.push_back(cur);
      }
      for (string st : parts)
      {
         const size_t a = st.find_first_not_of(" \t\r");
         if (a == string::npos)
            continue;
         st = st.substr(a);
         if (st.rfind("for each ", 0) == 0)
         {
            std::istringstream is(st.substr(9));
            string var, in, coll;
            is >> var >> in >> coll;
            if (in == "in" && !var.empty() && !coll.empty())
               loops.push_back({ var, coll });
            continue;
         }
         if ((st == "next" || st.rfind("next ", 0) == 0 || st.rfind("next\r", 0) == 0) && !loops.empty())
         {
            loops.pop_back();
            continue;
         }
         // 2026-12-01: «FlashForMs NAME, …» blinks a light or shows / hides a flasher (the script builds the flasher
         // timer at run time, «Me.Visible»: its name is only in the call)
         if (st.rfind("flashforms ", 0) == 0)
         {
            std::istringstream is(st.substr(11));
            string nm;
            std::getline(is, nm, ',');
            nm.erase(std::remove_if(nm.begin(), nm.end(), [](char c) { return c == ' ' || c == '\t' || c == '\r'; }), nm.end());
            if (!nm.empty())
               props[nm].insert("visible");
         }
         // NAME.PROPERTY = (spaces allowed around the dot and the sign); «If … Then NAME.Visible = 1» too
         static const char* const PROPS[] = { "visible", "isdropped", "collidable", "rotx", "roty", "rotz", "transx", "transy", "transz",
            "objrotx", "objroty", "objrotz", "image", "imagea" };
         for (const char* pr : PROPS)
         {
            const string key = string(".") + pr;
            for (size_t k = st.find(key); k != string::npos; k = st.find(key, k + 1))
            {
               size_t e = k + key.size();
               if (e < st.size() && isWord(st[e]))
                  continue;
               while (e < st.size() && (st[e] == ' ' || st[e] == '\t'))
                  e++;
               if (e >= st.size() || st[e] != '=' || (e + 1 < st.size() && st[e + 1] == '='))
                  continue;
               size_t b = k;
               while (b > 0 && (st[b - 1] == ' ' || st[b - 1] == '\t'))
                  b--;
               size_t w = b;
               while (w > 0 && isWord(st[w - 1]))
                  w--;
               if (w == b || (w > 0 && st[w - 1] == '.'))
                  continue; // no name, or a member of something else (a.b.Visible)
               const string name = st.substr(w, b - w);
               // image written by the script: keep the image NAME (a text in quotes) to bake the part with it
               if (string(pr) == "image" || string(pr) == "imagea")
               {
                  const size_t q1 = st.find('"', e + 1), q2 = q1 == string::npos ? string::npos : st.find('"', q1 + 1);
                  if (q2 != string::npos && q2 > q1 + 1)
                     props[name].insert(string(pr) + "=" + st.substr(q1 + 1, q2 - q1 - 1));
               }
               bool viaLoop = false;
               for (const auto& [var, coll] : loops)
                  if (var == name)
                  {
                     props["@" + coll].insert(pr); // every part of the collection
                     viaLoop = true;
                  }
               if (!viaLoop)
                  props[name].insert(pr);
            }
         }
      }
   }
   std::map<IEditable*, std::set<string>> byPart;
   for (IEditable* part : t->GetParts())
      if (const auto it = props.find(lowerCase(part->GetName())); it != props.end())
         byPart[part].insert(it->second.begin(), it->second.end());
   for (auto* coll : t->GetCollections())
      if (const auto it = props.find("@" + lowerCase(static_cast<IScriptable*>(coll)->get_Name())); it != props.end())
         for (IEditable* part : coll->GetParts())
            byPart[part].insert(it->second.begin(), it->second.end());
   for (const auto& [part, pr] : byPart)
   {
      const ItemTypeEnum it = part->GetItemType();
      if (it == eItemLight || it == eItemFlipper || it == eItemSpinner || it == eItemGate || it == eItemBumper || it == eItemHitTarget
         || it == eItemPlunger || it == eItemBall || it == eItemTimer || it == eItemTextbox || it == eItemDispReel || it == eItemLightSeq)
         continue;
      ScriptPart sp { part };
      sp.visible = pr.count("visible") != 0;
      sp.dropped = pr.count("isdropped") != 0;
      sp.collidable = pr.count("collidable") != 0;
      GetBoolProp(part, L"Visible", sp.startVisible);
      GetBoolProp(part, L"IsDropped", sp.startDropped);
      GetBoolProp(part, L"Collidable", sp.startCollidable);
      for (const char* mp : MOVE_PROPS)
         if (pr.count(mp))
         {
            sp.moved.push_back(mp);
            sp.startMoved[mp] = GetFloatProp(part, mp);
            if ((string(mp) == "rotx" || string(mp) == "roty") && sp.spinProp.empty())
               sp.spinProp = mp;
         }
      for (const string& x : pr)
         for (const char* ip : { "image=", "imagea=" })
            if (x.rfind(ip, 0) == 0)
            {
               sp.imageProp = string(ip) == "image=" ? "Image"s : "ImageA"s;
               const string im = x.substr(strlen(ip));
               if (std::find(sp.images.begin(), sp.images.end(), im) == sp.images.end())
                  sp.images.push_back(im);
            }
      if (!sp.imageProp.empty())
         sp.startImage = GetStringProp(part, sp.imageProp);
      if (!sp.visible && !sp.dropped && !sp.collidable && sp.moved.empty() && sp.images.empty())
         continue;
      s_scriptParts.push_back(sp);
   }
   PLOGI << "Export2D: " << s_scriptParts.size() << " parts changed by the table script (Visible / IsDropped / Collidable)";
}

static const ScriptPart* ScriptPartOf(const IEditable* part)
{
   for (const ScriptPart& sp : s_scriptParts)
      if (sp.part == part)
         return &sp;
   return nullptr;
}

// A part of the script is drawn in a state: 1 = shown (visible, raised), 0 = hidden (invisible or dropped)
static void SetScriptState(const ScriptPart& sp, bool shown)
{
   if (sp.visible)
      SetBoolProp(sp.part, L"Visible", shown);
   if (sp.dropped)
      SetBoolProp(sp.part, L"IsDropped", !shown);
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
      // ONE image at rest, full quality: the 2D game turns it around the real pivot (owner 2026-11-28, D-030: no frame series)
      if (Passo("palette"))
         s_jobs.push_back({ part, part->GetName(), "flipper"s, 0, a0, g });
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
         // TWO images (D-030): step 0 = plate / wire flat (seen whole from above: the sprite the 2D game squeezes across the
         // axis), step 1 = hanging at rest (only measured: how thin the part looks from above, then dropped by the export)
         const bool free = kind == "spinner" && a1 - a0 > (float)M_PI;
         const float flat = free ? (float)(M_PI * 0.5) : std::clamp((float)(M_PI * 0.5), std::min(a0, a1), std::max(a0, a1));
         const float hang = free ? 0.f : std::clamp(0.f, std::min(a0, a1), std::max(a0, a1));
         (void)steps;
         s_jobs.push_back({ part, part->GetName(), kind, 0, flat, g });
         s_jobs.push_back({ part, part->GetName(), kind, 1, hang, g });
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
   // Parts shown / hidden by the table script (2026-11-29): two images each, 0 = hidden (empty), 1 = shown, also when the
   // part is invisible at the start (pieces that appear only in some missions)
   FindScriptParts();
   if (Passo("pezzi"))
      for (const ScriptPart& sp : s_scriptParts)
      {
         const int g = (int)s_groups.size();
         bool any = false;
         if (sp.visible || sp.dropped || !sp.moved.empty())
         {
            // shown / hidden; a part only MOVED by the script gets its «shown» image (moved as one image by the game)
            s_groups.push_back({ sp.part, {}, { sp.part } });
            any = true;
            if (sp.visible || sp.dropped)
               s_jobs.push_back({ sp.part, sp.part->GetName(), "script"s, 0, 0.f, g });
            s_jobs.push_back({ sp.part, sp.part->GetName(), "script"s, 1, 1.f, g });
         }
         if (!sp.images.empty())
         {
            const int gi = any ? g : (int)s_groups.size();
            if (!any)
               s_groups.push_back({ sp.part, {}, { sp.part } });
            any = true;
            for (size_t k = 0; k < sp.images.size(); k++)
               s_jobs.push_back({ sp.part, sp.part->GetName(), "script_img"s, (int)k, (float)k, gi });
         }
         if (!sp.spinProp.empty())
         {
            const int gr = any ? g : (int)s_groups.size();
            if (!any)
               s_groups.push_back({ sp.part, {}, { sp.part } });
            for (int k = 0; k < 12; k++)
               s_jobs.push_back({ sp.part, sp.part->GetName(), "script_rot"s, k, k * 30.f, gr });
         }
      }
   // All the other moving parts (bumpers, targets, toys, kickers...) at rest, in one layer (lights off)
   if (Passo("pezzi") && !g_pplayer->m_ptable->GetParts().empty())
   {
      const int g = (int)s_groups.size();
      s_groups.push_back({ g_pplayer->m_ptable->GetParts()[0], {}, {} });
      s_jobs.push_back({ g_pplayer->m_ptable->GetParts()[0], "riposo"s, "riposo"s, 0, 0.f, g });
      // Same layer again, depth only, with depth writing forced on (transparent ramps and covers too): the ball passes under them
      s_jobs.push_back({ g_pplayer->m_ptable->GetParts()[0], "riposo"s, "riposo"s, 1, 0.f, g });
      // Same layer again, normal depth, without the see-through parts: the top of the opaque parts
      s_jobs.push_back({ g_pplayer->m_ptable->GetParts()[0], "riposo"s, "riposo"s, 2, 0.f, g });
      s_restGroup = g;
      // Each see-through part of the layer alone, depth forced on: where it covers the opaque top and how much (opacity)
      int nt = 0;
      for (IEditable* part : g_pplayer->m_ptable->GetParts())
         if (const float op = PartOpacity(part); op < 0.999f)
         {
            const int gt = (int)s_groups.size();
            s_groups.push_back({ part, {}, {} });
            s_jobs.push_back({ part, part->GetName(), "trasparente"s, nt++, op, gt });
         }
      PLOGI << "Export2D: " << nt << " see-through parts to bake for the transparency map";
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
   for (const ScriptPart& sp : s_scriptParts) // parts of the script: as at the start, the baked one in its state
   {
      const bool mine = job.part == sp.part && IsScriptKind(job.kind);
      if (sp.visible || sp.dropped)
      {
         if (mine && job.kind == "script")
            SetScriptState(sp, job.value > 0.5f);
         else if (mine)
            SetScriptState(sp, true); // image / turn of a part shown by the script: shown
         else
         {
            if (sp.visible)
               SetBoolProp(sp.part, L"Visible", sp.startVisible);
            if (sp.dropped)
               SetBoolProp(sp.part, L"IsDropped", sp.startDropped);
         }
      }
      // moved parts: as at the start (the game moves them), the turning one at the angle of the frame
      for (const auto& [mp, v0] : sp.startMoved)
         SetFloatProp(sp.part, mp, mine && job.kind == "script_rot" && mp == sp.spinProp ? job.value : v0);
      if (!sp.imageProp.empty())
         SetStringProp(sp.part, sp.imageProp, mine && job.kind == "script_img" && job.step >= 0 && job.step < (int)sp.images.size() ? sp.images[job.step] : sp.startImage);
   }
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
         // ...and stays the same when the same state comes again (2026-11-28, every table): a decoration the script moves on
         // its own (timer) changes between probes of the same state too, so it is not linked to this part (before, such a
         // decoration was baked in the images of EVERY flipper, spinner and gate, making them huge)
         bool selfMoving = false;
         for (size_t a = 0; a + 2 < grp.probes.size(); a++)
            for (int k = 0; k < 16; k++)
               selfMoving |= fabsf(grp.probes[a][i * 16 + k] - grp.probes[a + 2][i * 16 + k]) > 1e-4f;
         if (moved && selfMoving)
         {
            PLOGI << "Export2D: primitive '" << s_primitives[i]->GetName() << "' moves by itself (script), not linked to '" << grp.part->GetName() << "'";
            continue;
         }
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


// ---------------------------------------------------------------------------------------------------------------------
// Package manifest (pacchetto.json, 2026-11-29, Pinball Editor 2D BAKE_PACKAGE_FORMAT.md version 1): size and SHA-256 of
// every file of the final folder, so the plugin checks the bake before importing it. SHA-256 written here from the
// FIPS 180-4 description (no library needed).
static string Sha256File(const std::filesystem::path& p, uint64_t& size)
{
   static const uint32_t K[64] = { 0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98,
      0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
      0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351,
      0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
      0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3,
      0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2 };
   uint32_t h[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
   auto rotr = [](uint32_t x, int n) { return (x >> n) | (x << (32 - n)); };
   auto block = [&](const uint8_t* b)
   {
      uint32_t w[64];
      for (int i = 0; i < 16; i++)
         w[i] = (uint32_t)b[i * 4] << 24 | (uint32_t)b[i * 4 + 1] << 16 | (uint32_t)b[i * 4 + 2] << 8 | (uint32_t)b[i * 4 + 3];
      for (int i = 16; i < 64; i++)
      {
         const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3), s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
         w[i] = w[i - 16] + s0 + w[i - 7] + s1;
      }
      uint32_t a = h[0], bb = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
      for (int i = 0; i < 64; i++)
      {
         const uint32_t t1 = hh + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
         const uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & bb) ^ (a & c) ^ (bb & c));
         hh = g; g = f; f = e; e = d + t1; d = c; c = bb; bb = a; a = t1 + t2;
      }
      h[0] += a; h[1] += bb; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
   };
   std::ifstream in(p, std::ios::binary);
   size = 0;
   std::vector<uint8_t> buf(1 << 20);
   uint8_t rest[128];
   size_t nrest = 0;
   while (in)
   {
      in.read(reinterpret_cast<char*>(buf.data()), (std::streamsize)buf.size());
      const size_t n = (size_t)in.gcount();
      size += n;
      size_t i = 0;
      if (nrest)
      {
         while (nrest < 64 && i < n)
            rest[nrest++] = buf[i++];
         if (nrest == 64)
         {
            block(rest);
            nrest = 0;
         }
      }
      for (; i + 64 <= n; i += 64)
         block(&buf[i]);
      while (i < n)
         rest[nrest++] = buf[i++];
   }
   const uint64_t bits = size * 8;
   rest[nrest++] = 0x80;
   if (nrest > 56)
   {
      while (nrest < 64)
         rest[nrest++] = 0;
      block(rest);
      nrest = 0;
   }
   while (nrest < 56)
      rest[nrest++] = 0;
   for (int k = 7; k >= 0; k--)
      rest[nrest++] = (uint8_t)(bits >> (k * 8));
   block(rest);
   char hex[65];
   for (int i = 0; i < 8; i++)
      snprintf(hex + i * 8, 9, "%08x", h[i]);
   return string(hex, 64);
}

static bool WriteManifest(const std::filesystem::path& out)
{
   nlohmann::json files = nlohmann::json::object();
   std::error_code ec;
   for (const auto& de : std::filesystem::directory_iterator(out, ec))
   {
      if (!de.is_regular_file() || de.path().filename() == "pacchetto.json")
         continue;
      uint64_t size = 0;
      const string sha = Sha256File(de.path(), size);
      files[PathToUTF8(de.path().filename())] = { { "byte", size }, { "sha256", sha } };
   }
   char when[32];
   const std::time_t now = std::time(nullptr);
   std::strftime(when, sizeof(when), "%Y-%m-%dT%H:%M:%SZ", std::gmtime(&now));
   nlohmann::json m;
   m["schema"] = "pinball-editor-2d/bake";
   m["versione_schema"] = 1;
   m["creato"] = when;
   const char* const mem = std::getenv("VPX_EXPORT2D_MEMORIA_MB");
   // only the table file name and the program version: never a path of the PC
   m["origine"] = { { "programma", "VPX (export 2D)" }, { "versione", VP_VERSION_STRING_POINTS_FULL }, { "profilo", mem && *mem ? string("memoria ") + mem + " MB" : string("predefinito") },
      { "tavolo", g_pplayer ? PathToUTF8(std::filesystem::path(g_pplayer->m_ptable->m_filename).filename()) : string() } };
   m["file"] = files;
   std::ofstream f(out / "pacchetto.json", std::ios::trunc);
   f << m.dump(2) << "\n";
   PLOGI << "Export2D: manifest pacchetto.json with " << files.size() << " files";
   return (bool)f;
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
   // Transparency map (2026-12-03): depth of the opaque top (static prepass, then the opaque parts at rest) and the
   // see-through parts with their opacity, combined after the sprite lists are read
   std::vector<float> depOpaque = dep;
   std::vector<std::pair<string, float>> seeThrough; // depth file, opacity
   bool haveOpaque = false;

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
         if ((!w || !h) && (IsState(e.value("tipo", ""s)) || IsScriptKind(e.value("tipo", ""s))))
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
         if (e.value("tipo", ""s) == "trasparente_prof")
         {
            if (w == W && h == H)
               seeThrough.emplace_back(e.value("file", ""s), e.value("valore", 1.f));
            continue;
         }
         if (e.value("tipo", ""s) == "riposo_prof_opaca")
         {
            std::vector<uint8_t> rd;
            if (w != W || h != H || !ReadBinary(s_folder / e.value("file", ""s), rd, N * 4))
            {
               PLOGE << "Export2D: opaque depth of the parts at rest missing or with a wrong size, no transparency map";
               continue;
            }
            for (int y = 0; y < H; y++)
               for (int x = 0; x < W; x++)
               {
                  const size_t i = (size_t)y * W + x;
                  depOpaque[i] = std::min(depOpaque[i], reinterpret_cast<const float*>(rd.data())[(size_t)(bottom ? H - 1 - y : y) * W + x]);
               }
            haveOpaque = true;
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

   // Flippers, spinners and gates = ONE full quality sprite each (owner 2026-11-28, D-030), the same rule for every table.
   // The 2D game moves it: flippers turn around the real pivot, spinner plates and gate wires are squeezed across their
   // axis (seen from above a plate turning on its axis gets thinner, then shows on the other side). Pivot and axis are
   // projected here with the baking camera, so they match the baked pixels exactly.
   std::map<string, nlohmann::json> spriteInfo; // part name -> pivot / axis / sense / minimum squeeze
   {
      auto projPx = [&VP, W, H](double x, double y, double z, double& px, double& py)
      {
         double q[4];
         for (int k = 0; k < 4; k++)
            q[k] = x * VP[k] + y * VP[4 + k] + z * VP[8 + k] + VP[12 + k];
         px = (q[0] / q[3] + 1.0) * 0.5 * W;
         py = (1.0 - q[1] / q[3]) * 0.5 * H;
      };
      PinTable* const t = g_pplayer->m_ptable;
      std::vector<size_t> drop;
      for (size_t n = 0; n < imgs.size(); n++)
      {
         const string kind = imgs[n].e.value("tipo", ""s), name = imgs[n].e.value("nome", ""s);
         if ((kind != "flipper" && !IsMover(kind)) || imgs[n].e.value("passo", 0) != 0)
            continue;
         IEditable* part = nullptr;
         for (IEditable* q : t->GetParts())
            if (q->GetName() == name)
               part = q;
         if (!part)
            continue;
         nlohmann::json si;
         if (kind == "flipper")
         {
            const Flipper* const f = static_cast<Flipper*>(part);
            const double z = t->GetSurfaceHeight(f->m_d.m_szSurface, f->m_d.m_Center.x, f->m_d.m_Center.y);
            double px, py, ax, ay, bx, by;
            projPx(f->m_d.m_Center.x, f->m_d.m_Center.y, z, px, py);
            // sense of the screen rotation for a growing VPX angle, with VPX's own rotation of the flipper mesh
            const float a = imgs[n].e.value("valore", 0.f);
            const Vertex3Ds d0 = Matrix3D::MatrixRotateZ(a).MultiplyVectorNoTranslate(Vertex3Ds(0.f, -100.f, 0.f));
            const Vertex3Ds d1 = Matrix3D::MatrixRotateZ(a + 0.1f).MultiplyVectorNoTranslate(Vertex3Ds(0.f, -100.f, 0.f));
            projPx(f->m_d.m_Center.x + d0.x, f->m_d.m_Center.y + d0.y, z, ax, ay);
            projPx(f->m_d.m_Center.x + d1.x, f->m_d.m_Center.y + d1.y, z, bx, by);
            const double s0 = atan2(ay - py, ax - px), s1 = atan2(by - py, bx - px);
            double ds = s1 - s0;
            while (ds > M_PI) ds -= 2.0 * M_PI;
            while (ds < -M_PI) ds += 2.0 * M_PI;
            si = { { "modo", "ruota" }, { "perno", { px, py } }, { "verso", ds / 0.1 } };
         }
         else
         {
            Vertex2D c;
            float h, rot;
            const char* surf;
            if (part->GetItemType() == eItemSpinner)
            {
               const Spinner* const sp = static_cast<Spinner*>(part);
               c = sp->m_d.m_vCenter; h = sp->m_d.m_height; rot = sp->m_d.m_rotation; surf = sp->m_d.m_szSurface.c_str();
            }
            else
            {
               const Gate* const g = static_cast<Gate*>(part);
               c = g->m_d.m_vCenter; h = g->m_d.m_height; rot = g->m_d.m_rotation; surf = g->m_d.m_szSurface.c_str();
            }
            const double z = t->GetSurfaceHeight(surf, c.x, c.y) + h;
            const Vertex3Ds u = Matrix3D::MatrixRotateZ(ANGTORAD(rot)).MultiplyVectorNoTranslate(Vertex3Ds(100.f, 0.f, 0.f));
            double px, py, qx, qy;
            projPx(c.x, c.y, z, px, py);
            projPx(c.x + u.x, c.y + u.y, z, qx, qy);
            const double l = std::max(1e-9, sqrt((qx - px) * (qx - px) + (qy - py) * (qy - py)));
            const double ux = (qx - px) / l, uy = (qy - py) / l, nx = -uy, ny = ux;
            // How far from the axis the part reaches across it (pixels): flat image vs image hanging at rest
            auto reach = [&](const Img& im)
            {
               double r = 0.0;
               for (int y = 0; y < im.h; y++)
                  for (int x = 0; x < im.w; x++)
                     if (im.px[((size_t)y * im.w + x) * 4 + 3] > 127)
                        r = std::max(r, fabs((im.e.value("x", 0) + x + 0.5 - px) * nx + (im.y0 + y + 0.5 - py) * ny));
               return r;
            };
            const double rFlat = reach(imgs[n]);
            double rRest = 0.0;
            for (size_t m = 0; m < imgs.size(); m++)
               if (imgs[m].e.value("nome", ""s) == name && imgs[m].e.value("tipo", ""s) == kind && imgs[m].e.value("passo", 0) == 1)
               {
                  rRest = reach(imgs[m]);
                  drop.push_back(m);
               }
            const double smin = rFlat > 0.0 ? std::clamp(rRest / rFlat, 0.02, 1.0) : 1.0;
            si = { { "modo", "stringi" }, { "perno", { px, py } }, { "asse", { ux, uy } }, { "scala_min", smin } };
         }
         spriteInfo[name + "|" + kind] = si;
      }
      // Old bakes (frame series) or extra images: only the sprite image stays
      for (size_t n = 0; n < imgs.size(); n++)
      {
         const string kind = imgs[n].e.value("tipo", ""s);
         if ((kind == "flipper" || IsMover(kind)) && (imgs[n].e.value("passo", 0) != 0 || !spriteInfo.count(imgs[n].e.value("nome", ""s) + "|" + kind)))
            drop.push_back(n);
      }
      std::sort(drop.begin(), drop.end());
      drop.erase(std::unique(drop.begin(), drop.end()), drop.end());
      for (size_t k = drop.size(); k-- > 0;)
         imgs.erase(imgs.begin() + (std::ptrdiff_t)drop[k]);
      PLOGI << "Export2D: " << spriteInfo.size() << " flippers / spinners / gates as one sprite each";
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

   // Atlas: pages of at most 2048 x 2048 (D-010, the limit of the Raspberry Pi 4 and of many phones), shelves, tallest
   // images first. An image larger than a page is an error: never shrunk without saying it
   constexpr int LARG = 2048, PAG = 2048;
   std::stable_sort(imgs.begin(), imgs.end(), [](const Img& a, const Img& b) { return a.h > b.h; });
   struct Place { int page, x, y; };
   std::vector<Place> pos;
   std::vector<int> pageH;
   {
      int page = 0, ax = 0, ay = 0, rip = 0;
      pageH.push_back(1);
      for (const Img& im : imgs)
      {
         if (im.w > LARG || im.h > PAG)
         {
            PLOGE << "Export2D: image of '" << im.e.value("nome", ""s) << "' (" << im.w << " x " << im.h << ") larger than an atlas page " << LARG << " x " << PAG;
            return false;
         }
         if (ax + im.w + 2 > LARG)
         {
            ax = 0;
            ay += rip + 2;
            rip = 0;
         }
         if (ay + im.h > PAG)
         {
            page++;
            pageH.push_back(1);
            ax = ay = rip = 0;
         }
         pos.push_back({ page, ax, ay });
         ax += im.w + 2;
         rip = std::max(rip, im.h);
         pageH[page] = std::max(pageH[page], ay + rip);
      }
   }
   std::vector<std::vector<uint8_t>> atlas(pageH.size());
   for (size_t k = 0; k < pageH.size(); k++)
      atlas[k].assign((size_t)LARG * pageH[k] * 4, 0);
   std::vector<std::pair<string, string>> order;
   std::map<std::pair<string, string>, nlohmann::json> frames;
   std::map<string, double> bytesByPart; // memory of the images of each part (budget report)
   for (size_t n = 0; n < imgs.size(); n++)
   {
      const Img& im = imgs[n];
      const int AH = pageH[pos[n].page];
      for (int y = 0; y < im.h; y++)
         memcpy(&atlas[pos[n].page][((size_t)(pos[n].y + y) * LARG + pos[n].x) * 4], &im.px[(size_t)y * im.w * 4], (size_t)im.w * 4);
      nlohmann::json fr;
      fr["valore"] = im.e.value("valore", 0.f);
      fr["x"] = im.e.value("x", 0);
      fr["y"] = im.y0;
      fr["w"] = im.w;
      fr["h"] = im.h;
      fr["pagina"] = pos[n].page;
      fr["u0"] = (double)pos[n].x / LARG;
      fr["v0"] = (double)pos[n].y / AH;
      fr["u1"] = (double)(pos[n].x + im.w) / LARG;
      fr["v1"] = (double)(pos[n].y + im.h) / AH;
      if (im.e.value("tipo", ""s) == "palla")
      {
         fr["bx"] = im.e.value("bx", 0.f);
         fr["by"] = im.e.value("by", 0.f);
      }
      const std::pair<string, string> key { im.e.value("nome", ""s), im.e.value("tipo", ""s) };
      if (const auto it = spriteInfo.find(key.first + "|" + key.second); it != spriteInfo.end())
         for (const auto& [k, v] : it->second.items())
            fr[k] = v;
      bytesByPart[key.second + " " + key.first] += (double)im.w * im.h * 4;
      if (!frames.count(key))
         order.push_back(key);
      frames[key].push_back(fr);
   }
   for (const nlohmann::json& e : emptyStates)
   {
      const std::pair<string, string> key { e.value("nome", ""s), e.value("tipo", ""s) };
      if (frames.count(key)) // parts never visible are left out
         frames[key].push_back({ { "valore", e.value("valore", 0.f) }, { "x", 0 }, { "y", 0 }, { "w", 0 }, { "h", 0 }, { "pagina", 0 }, { "u0", 0 }, { "v0", 0 }, { "u1", 0 }, { "v1", 0 } });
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
   // The layer above the ball is erased under the images of moving parts (the live image replaces it), but NOT under the
   // images of script parts that are HIDDEN at the start (2026-12-02): they are not there when the game starts, so the
   // static surface they will cover must keep covering the ball (a reflection shown only on a hit had erased 37 323 px of a
   // big disc: the ball rolled over it). The editor does the same on import (ImportaCottura._restituisci_sopra).
   if (s_scriptParts.empty())
      FindScriptParts();
   std::set<string> hiddenAtStart;
   for (const ScriptPart& sp : s_scriptParts)
      if (sp.visible && !sp.startVisible)
         hiddenAtStart.insert(sp.part->GetName());
   size_t aboveBefore = 0, keptHidden = 0;
   for (size_t i = 0; i < N; i++)
      aboveBefore += sopra[i * 4 + 3] != 0;
   for (const Img& im : imgs)
      if (im.e.value("tipo", ""s) != "luce")
      {
         const bool keep = IsScriptKind(im.e.value("tipo", ""s)) && hiddenAtStart.count(im.e.value("nome", ""s));
         for (int y = 0; y < im.h; y++)
            for (int x = 0; x < im.w; x++)
               if (im.px[((size_t)y * im.w + x) * 4 + 3])
               {
                  uint8_t& a = sopra[((size_t)(im.y0 + y) * W + im.e.value("x", 0) + x) * 4 + 3];
                  if (keep)
                     keptHidden += a != 0;
                  else
                     a = 0;
               }
      }
   {
      size_t aboveAfter = 0;
      for (size_t i = 0; i < N; i++)
         aboveAfter += sopra[i * 4 + 3] != 0;
      PLOGI << "Export2D: layer above the ball: " << aboveBefore << " px before erasing under moving parts, " << aboveAfter << " after (" << keptHidden
            << " px kept under " << hiddenAtStart.size() << " script parts hidden at the start)";
   }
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

   // Memory budget (owner 2026-11-28, D-030): the images the 2D game keeps in the graphics memory, summed and compared with
   // the limit of the target device (VPX_EXPORT2D_MEMORIA_MB, profile of the device). Over the limit the export stops and
   // says which parts weigh most: the quality is never lowered without telling it. Report: memoria.json (work folder)
   {
      const double MB = 1024.0 * 1024.0;
      double tex = (double)N * 4 * 2 + 128.0 * 128 * 4; // fondo + sopra + palla
      for (int h : pageH)
         tex += !imgs.empty() ? (double)LARG * h * 4 : 0.0;
      const double cpu = (double)N * 4 * 2; // distanza.bin + the CPU copy of the background (ball cover)
      std::map<string, double> byKind;
      for (const auto& [k, v] : bytesByPart)
         byKind[k.substr(0, k.find(' '))] += v;
      std::vector<std::pair<double, string>> heavy;
      for (const auto& [k, v] : bytesByPart)
         heavy.push_back({ v, k });
      std::sort(heavy.rbegin(), heavy.rend());
      double limit = 0.0;
      if (const char* const v = std::getenv("VPX_EXPORT2D_MEMORIA_MB"); v && *v)
         limit = std::atof(v);
      nlohmann::json m;
      m["formato_versione"] = 1;
      m["immagini_mb"] = tex / MB;
      m["cpu_mb"] = cpu / MB;
      m["fondo_px"] = { W, H };
      m["pagine_atlante"] = pageH.size();
      m["pagina_max_px"] = { LARG, PAG };
      m["limite_mb"] = limit;
      m["dentro_il_limite"] = limit <= 0.0 || tex / MB <= limit;
      for (const auto& [k, v] : byKind)
         m["per_tipo_mb"][k] = v / MB;
      for (size_t k = 0; k < heavy.size() && k < 20; k++)
         m["pezzi_piu_pesanti"].push_back({ { "pezzo", heavy[k].second }, { "mb", heavy[k].first / MB } });
      {
         std::ofstream f(s_folder / "memoria.json", std::ios::trunc);
         f << m.dump(2) << "\n";
      }
      PLOGI << "Export2D: memory of the 2D images " << tex / MB << " MB (" << pageH.size() << " atlas pages), CPU " << cpu / MB << " MB, limit " << (limit > 0.0 ? std::to_string(limit) + " MB" : "none"s);
      if (limit > 0.0 && tex / MB > limit)
      {
         for (size_t k = 0; k < heavy.size() && k < 10; k++)
            PLOGE << "Export2D: heavy part " << heavy[k].second << " " << heavy[k].first / MB << " MB";
         PLOGE << "Export2D: OVER THE MEMORY LIMIT (" << tex / MB << " > " << limit << " MB): final folder not written, see memoria.json";
         return false;
      }
      info["memoria_mb"] = tex / MB;
   }

   // Write the final folder
   const std::filesystem::path out = FinalFolder();
   std::error_code ec;
   std::filesystem::create_directories(out, ec);
   bool ok = SavePng(out / "fondo.png", W, H, rgba.data()) && SavePng(out / "sopra.png", W, H, sopra.data()) && SavePng(out / "palla.png", 128, 128, ball.data());
   for (size_t k = 0; k < atlas.size() && !imgs.empty(); k++)
      ok = ok && SavePng(out / (k ? "atlas_" + std::to_string(k) + ".png" : "atlas.png"s), LARG, pageH[k], atlas[k].data());
   for (size_t k = atlas.size(); k < 64; k++) // pages of an older, larger export
      std::filesystem::remove(out / ("atlas_" + std::to_string(k) + ".png"), ec);
   {
      std::ofstream f(out / "distanza.bin", std::ios::binary | std::ios::trunc);
      f.write(reinterpret_cast<const char*>(dist.data()), (std::streamsize)(N * sizeof(float)));
      ok = ok && (bool)f;
   }
   // Transparency map (2026-12-03). distanza_opaca.bin: like distanza.bin, but only the opaque surfaces (the ball under
   // it is hidden). trasparenza.bin: one byte per pixel, how much of the ball shows through the see-through parts that
   // lie between distanza.bin and distanza_opaca.bin: 254 * product of (1 - opacity) over those parts, opacity = the
   // material alpha VPX draws them with. 255 (only) where nothing covers the opaque top; 0 where something covers
   // it that is not a known see-through part (hidden, as before). Not counted: transparency coming from image alpha.
   int transparentPixels = 0;
   std::filesystem::remove(out / "distanza_opaca.bin", ec);
   std::filesystem::remove(out / "trasparenza.bin", ec);
   if (haveOpaque && !seeThrough.empty())
   {
      std::vector<float> vis(N, 1.f);
      std::vector<uint8_t> known(N, 0);
      for (const auto& [file, opacity] : seeThrough)
      {
         std::vector<uint8_t> rd;
         if (!ReadBinary(s_folder / file, rd, N * 4))
         {
            PLOGE << "Export2D: depth of a see-through part missing (" << file << "), skipped";
            continue;
         }
         for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++)
            {
               const size_t i = (size_t)y * W + x;
               const float d = reinterpret_cast<const float*>(rd.data())[(size_t)(bottom ? H - 1 - y : y) * W + x];
               if (d < depOpaque[i] - 1e-6f)
               {
                  vis[i] *= 1.f - opacity;
                  known[i] = 1;
               }
            }
      }
      std::vector<float> distOpaque(N);
      std::vector<uint8_t> trasp(N, 255);
      for (int y = 0; y < H; y++)
         for (int x = 0; x < W; x++)
         {
            const size_t i = (size_t)y * W + x;
            if (depOpaque[i] >= 0.999999f)
               distOpaque[i] = 1e9f;
            else
            {
               double p[3];
               point(x, y, gl ? depOpaque[i] * 2.0 - 1.0 : (double)depOpaque[i], p);
               distOpaque[i] = (float)sqrt((p[0] - cam[0]) * (p[0] - cam[0]) + (p[1] - cam[1]) * (p[1] - cam[1]) + (p[2] - cam[2]) * (p[2] - cam[2]));
            }
            if (dist[i] < distOpaque[i] - 0.5f) // something in front of the opaque top
            {
               trasp[i] = known[i] ? (uint8_t)std::lround(std::clamp(vis[i], 0.f, 1.f) * 254.f) : 0;
               transparentPixels += known[i] && trasp[i] > 0;
            }
         }
      {
         std::ofstream f(out / "distanza_opaca.bin", std::ios::binary | std::ios::trunc);
         f.write(reinterpret_cast<const char*>(distOpaque.data()), (std::streamsize)(N * sizeof(float)));
         ok = ok && (bool)f;
      }
      {
         std::ofstream f(out / "trasparenza.bin", std::ios::binary | std::ios::trunc);
         f.write(reinterpret_cast<const char*>(trasp.data()), (std::streamsize)N);
         ok = ok && (bool)f;
      }
      PLOGI << "Export2D: transparency map written (" << seeThrough.size() << " see-through parts, " << transparentPixels << " pixels where the ball shows through)";
   }
   else
      PLOGI << "Export2D: no transparency map (" << (haveOpaque ? "no see-through parts" : "opaque depth not baked") << ")";
   nlohmann::json j;
   j["formato_versione"] = 1;
   j["larghezza"] = W;
   j["altezza"] = H;
   j["soglia_sopra"] = soglia;
   j["camera"] = { cam[0], cam[1], cam[2] };
   j["inv_vp"] = std::vector<double>(inv, inv + 16);
   j["z_vicino"] = gl ? -1.0 : 0.0;
   j["fascia_alto"] = band;
   if (transparentPixels > 0)
      j["trasparenza"] = { { "file", "trasparenza.bin" }, { "distanza_opaca", "distanza_opaca.bin" }, { "byte_pixel", 1 }, { "pezzi", seeThrough.size() }, { "pixel", transparentPixels } };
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
   j["pagine_atlante"] = pageH.size();
   {
      std::ofstream f(out / "play2d.json", std::ios::trunc);
      f << j.dump(2) << "\n";
      ok = ok && (bool)f;
   }
   ok = ok && WriteWeight(out, parti, W, H, VP, sopra);
   ok = ok && WriteEditorInfo(out);
   ok = ok && WriteManifest(out); // last: it lists the files written above
   PLOGI << "Export2D: final 2D folder " << (ok ? "written to " : "NOT written (error) to ") << PathToUTF8(out) << " (" << imgs.size() << " images of " << parti.size() << " parts)";
   return ok;
}

// Pinball Editor 2D information (editor2d.json, 2026-11-28): a separate file that only the editor reads (the 2D player never
// opens it, so the usual export for phones and Raspberry is unchanged). It tells the editor how the table really behaves
// in VPX: the ball radius used in play (scripts can change it) and the exact static collision shapes with their height
// range (walls, rubbers, posts, ramp and wall floors), so the editor can rebuild the physics as VPX has it.
// Whole table export (format 3, 2026-11-28): every script property of every part, read through the part's own script
// interface with the list generated from the GPL part headers (Export2DProps.inc, genera_export2d_proprieta.py), plus the shape points and the materials.
// Same code for every table: the editor takes what it needs, no new VPX build for each new detail. Values only.
#include "Export2DProps.inc"

static nlohmann::json Colore(COLORREF c) { return { (int)(c & 0xFF), (int)((c >> 8) & 0xFF), (int)((c >> 16) & 0xFF) }; }

static nlohmann::json Proprieta(IDispatch* d, const wchar_t* const* nomi)
{
   nlohmann::json o = nlohmann::json::object();
   if (!d || !nomi)
      return o;
   for (const wchar_t* const* n = nomi; *n; n++)
   {
      DISPID id;
      LPOLESTR nome = const_cast<LPOLESTR>(*n);
      if (FAILED(d->GetIDsOfNames(IID_NULL, &nome, 1, 0, &id)))
         continue;
      DISPPARAMS nessuno = { nullptr, nullptr, 0, 0 };
      VARIANT v;
      VariantInit(&v);
      if (FAILED(d->Invoke(id, IID_NULL, 0, DISPATCH_PROPERTYGET, &nessuno, &v, nullptr, nullptr)))
         continue;
      const string k = MakeString(*n);
      switch (V_VT(&v))
      {
      case VT_BOOL: o[k] = V_BOOL(&v) != VARIANT_FALSE; break;
      case VT_I1: o[k] = (int)V_I1(&v); break;
      case VT_UI1: o[k] = (int)V_UI1(&v); break;
      case VT_I2: o[k] = (int)V_I2(&v); break;
      case VT_UI2: o[k] = (int)V_UI2(&v); break;
      case VT_I4: o[k] = (int64_t)V_I4(&v); break;
      case VT_UI4: o[k] = (int64_t)V_UI4(&v); break;
      case VT_INT: o[k] = (int64_t)V_INT(&v); break;
      case VT_UINT: o[k] = (int64_t)V_UINT(&v); break;
      case VT_R4: o[k] = V_R4(&v); break;
      case VT_R8: o[k] = V_R8(&v); break;
      case VT_BSTR: o[k] = MakeString(V_BSTR(&v)); break;
      default: break; // objects and lists (balls, collections): not values
      }
      // only texts are freed here: objects may come back empty (no ball captured) and clearing them would crash
      if (V_VT(&v) == VT_BSTR)
         SysFreeString(V_BSTR(&v));
   }
   return o;
}

static const wchar_t* const* NomiDi(ItemTypeEnum it)
{
   switch (it)
   {
   case eItemSurface: return PROPS_Surface;
   case eItemFlipper: return PROPS_Flipper;
   case eItemTimer: return PROPS_Timer;
   case eItemPlunger: return PROPS_Plunger;
   case eItemTextbox: return PROPS_Textbox;
   case eItemBumper: return PROPS_Bumper;
   case eItemTrigger: return PROPS_Trigger;
   case eItemLight: return PROPS_Light;
   case eItemKicker: return PROPS_Kicker;
   case eItemDecal: return PROPS_Decal;
   case eItemGate: return PROPS_Gate;
   case eItemSpinner: return PROPS_Spinner;
   case eItemRamp: return PROPS_Ramp;
   case eItemDispReel: return PROPS_DispReel;
   case eItemLightSeq: return PROPS_LightSeq;
   case eItemPrimitive: return PROPS_Primitive;
   case eItemFlasher: return PROPS_Flasher;
   case eItemRubber: return PROPS_Rubber;
   case eItemHitTarget: return PROPS_HitTarget;
   case eItemPartGroup: return PROPS_PartGroup;
   default: return nullptr;
   }
}

static nlohmann::json Punti(const DragPointCurve& c)
{
   nlohmann::json a = nlohmann::json::array();
   for (const auto& dp : c.GetPoints())
   {
      nlohmann::json q = { { "p", { dp->GetX(), dp->GetY(), dp->GetZ(), dp->GetCalcHeight() } } };
      if (dp->IsSmooth())
         q["liscio"] = true;
      if (dp->m_slingshot)
         q["fionda"] = true;
      a.push_back(q);
   }
   return a;
}

static nlohmann::json DumpParts(PinTable* t)
{
   static const char* const TIPI[] = { "muro", "paletta", "timer", "molla", "testo", "bumper", "sensore", "luce", "kicker", "decalcomania",
      "cancello", "spinner", "rampa", "tavolo", "centro_luce", "punto", "collezione", "rullo", "sequenza_luci", "primitiva", "flasher",
      "gomma", "bersaglio", "palla", "gruppo" };
   nlohmann::json all = nlohmann::json::array();
   for (IEditable* part : t->GetParts())
   {
      const ItemTypeEnum it = part->GetItemType();
      nlohmann::json e;
      e["nome"] = part->GetName();
      e["tipo"] = (uint32_t)it < sizeof(TIPI) / sizeof(TIPI[0]) ? TIPI[it] : "altro";
      e["proprieta"] = Proprieta(part->GetIScriptable() ? part->GetIScriptable()->GetIDispatch() : nullptr, NomiDi(it));
      const DragPointCurve* c = nullptr;
      switch (it)
      {
      case eItemRamp: c = &static_cast<const Ramp*>(part)->m_curve; break;
      case eItemSurface: c = &static_cast<const Surface*>(part)->m_curve; break;
      case eItemRubber: c = &static_cast<const Rubber*>(part)->m_curve; break;
      case eItemTrigger: c = &static_cast<const Trigger*>(part)->m_curve; break;
      case eItemLight: c = &static_cast<const Light*>(part)->m_curve; break;
      case eItemFlasher: c = &static_cast<const Flasher*>(part)->m_curve; break;
      default: break;
      }
      if (c)
         e["punti"] = Punti(*c);
      if (it == eItemFlipper) // values the script does not show
      {
         const FlipperData& d = static_cast<const Flipper*>(part)->m_d;
         e["interno"] = { { "lunghezza_min_max", { d.m_FlipperRadiusMin, d.m_FlipperRadiusMax } }, { "fisica_propria", d.m_OverridePhysics } };
      }
      all.push_back(e);
   }
   return all;
}

static nlohmann::json DumpMaterials(PinTable* t)
{
   nlohmann::json a = nlohmann::json::array();
   for (const Material* m : t->GetMaterialList())
      a.push_back({ { "nome", m->m_name }, { "elasticita", m->m_fElasticity }, { "caduta_elasticita", m->m_fElasticityFalloff },
         { "attrito", m->m_fFriction }, { "dispersione_gradi", m->m_fScatterAngle }, { "colore", Colore(m->m_cBase) },
         { "opacity", m->m_fOpacity }, { "opacity_attiva", m->m_bOpacityActive } });
   return a;
}

static bool WriteEditorInfo(const std::filesystem::path& out)
{
   nlohmann::json j;
   j["formato_editor"] = 3;
   float radius = DEFAULT_BALL_SIZE;
   for (const Ball* b : g_pplayer->m_vball)
      if (b && b != s_bakeBall)
         radius = b->GetRadius();
   float ballMass = 1.f;
   for (const Ball* b : g_pplayer->m_vball)
      if (b && b != s_bakeBall)
         ballMass = b->m_hitBall.m_d.m_mass;
   j["pallina"] = { { "raggio", radius }, { "massa", ballMass } };
   // Physics values in play (format 2, 2026-11-28): only the numbers the table uses, so the editor can set its own engine
   // the same way. Units: VPX units (VPU, 50 VPU = 1 1/16 inch ball) and VPX time (VPT = 10 ms); angles in degrees.
   {
      PinTable* const t = g_pplayer->m_ptable;
      const bool ovr = t->m_overridePhysics != 0;
      const Vertex3Ds& g = g_pplayer->m_physics->GetGravity();
      nlohmann::json fis;
      fis["unita"] = { { "lunghezza", "VPU" }, { "tempo", "VPT=10ms" }, { "vpu_per_mm", 50.0 / 26.9875 } };
      fis["pendenza_gradi"] = lerp(ovr ? t->m_fOverrideMinSlope : t->m_angletiltMin, ovr ? t->m_fOverrideMaxSlope : t->m_angletiltMax, t->m_globalDifficulty);
      fis["gravita_forza"] = ovr ? t->m_fOverrideGravityConstant : t->m_Gravity;
      fis["gravita_terra"] = GRAVITYCONST;
      fis["gravita"] = { g.x, g.y, g.z };
      fis["difficolta"] = t->m_globalDifficulty;
      // 2026-11-28 (D-031): what the Godot rewrite of the VPX physics needs to run the same way
      fis["profilo_fisico"] = g_pplayer->m_physics->GetPhysicProfile() == PhysicProfile::V10_9 ? "10.9" : "10.8";
      fis["dispersione_dura_gradi"] = RADTOANG(c_hardScatter);
      fis["vetro"] = { t->m_glassTopHeight, t->m_glassBottomHeight };
      fis["piano_implicito"] = g_pplayer->m_physics->IsPlayfieldImplicit();
      fis["piano"] = { { "attrito", ovr ? t->m_fOverrideContactFriction : t->m_friction }, { "elasticita", ovr ? t->m_fOverrideElasticity : t->m_elasticity },
         { "caduta_elasticita", ovr ? t->m_fOverrideElasticityFalloff : t->m_elasticityFalloff }, { "dispersione_gradi", ovr ? t->m_fOverrideScatterAngle : t->m_scatter } };
      nlohmann::json palette = nlohmann::json::array(), bumper = nlohmann::json::array(), fionde = nlohmann::json::array(), molle = nlohmann::json::array();
      for (const HitObject* ho : g_pplayer->m_physics->GetHitObjects())
      {
         if (!ho || !ho->m_editable)
            continue;
         if (ho->GetType() == eFlipper)
         {
            const FlipperMoverObject& m = static_cast<const HitFlipper*>(ho)->m_flipperMover;
            const Flipper* const f = m.m_pflipper;
            const bool fo = f->m_d.m_OverridePhysics || (t->m_overridePhysicsFlipper && ovr);
            palette.push_back({ { "parte", f->GetName() }, { "centro", { m.m_hitcircleBase.center.x, m.m_hitcircleBase.center.y } },
               { "raggio_base", m.m_hitcircleBase.radius }, { "raggio_punta", m.m_endradius }, { "lunghezza", m.m_flipperradius },
               { "angolo_inizio", RADTOANG(m.m_angleStart) }, { "angolo_fine", RADTOANG(m.m_angleEnd) },
               { "forza", m.GetStrength() }, { "ritorno", m.GetReturnRatio() }, { "massa", m.GetMass() },
               { "elasticita", ho->m_elasticity }, { "caduta_elasticita", ho->m_elasticityFalloff }, { "attrito", ho->m_friction },
               { "dispersione_gradi", RADTOANG(ho->m_scatter) }, { "salita_bobina", fo ? f->m_d.m_OverrideCoilRampUp : f->m_d.m_rampUp },
               { "smorzamento_fine", fo ? f->m_d.m_OverrideTorqueDamping : f->m_d.m_torqueDamping },
               { "angolo_smorzamento", fo ? f->m_d.m_OverrideTorqueDampingAngle : f->m_d.m_torqueDampingAngle } });
         }
         else if (ho->GetType() == eCircle && ho->m_editable->GetItemType() == eItemBumper && ho->m_enabled)
         {
            const Bumper* const b = static_cast<const Bumper*>(ho->m_editable);
            bumper.push_back({ { "parte", b->GetName() }, { "forza", b->m_d.m_force }, { "soglia", ho->m_threshold }, { "dispersione_gradi", RADTOANG(ho->m_scatter) } });
         }
         else if (ho->GetType() == eLineSegSlingshot && ho->m_enabled)
         {
            const LineSegSlingshot* const l = static_cast<const LineSegSlingshot*>(ho);
            fionde.push_back({ { "parte", ho->m_editable->GetName() }, { "p", { l->v1.x, l->v1.y, l->v2.x, l->v2.y } }, { "forza", l->m_force }, { "soglia", ho->m_threshold } });
         }
      }
      for (IEditable* part : t->GetParts())
         if (part->GetItemType() == eItemPlunger)
         {
            const Plunger* const pl = static_cast<const Plunger*>(part);
            molle.push_back({ { "parte", part->GetName() }, { "velocita_lancio", pl->m_d.m_speedFire }, { "forza_meccanica", pl->m_d.m_mechStrength },
               { "corsa", pl->m_d.m_stroke }, { "riposo", pl->m_d.m_parkPosition }, { "trasferimento", pl->m_d.m_momentumXfer },
               { "dispersione_velocita", pl->m_d.m_scatterVelocity }, { "automatica", pl->m_d.m_autoPlunger } });
         }
      fis["palette"] = palette;
      fis["bumper"] = bumper;
      fis["fionde"] = fionde;
      fis["molle"] = molle;
      j["fisica"] = fis;
   }
   nlohmann::json urti = nlohmann::json::array();
   for (const HitObject* ho : g_pplayer->m_physics->GetHitObjects())
   {
      if (!ho || !ho->m_editable || !ho->m_enabled)
         continue;
      const string& name = ho->m_editable->GetName();
      const ItemTypeEnum it = ho->m_editable->GetItemType();
      nlohmann::json u;
      u["parte"] = name;
      u["z"] = { ho->m_hitBBox.zlow, ho->m_hitBBox.zhigh };
      u["elasticita"] = ho->m_elasticity;
      u["attrito"] = ho->m_friction;
      if (ho->m_elasticityFalloff != 0.f)
         u["caduta_elasticita"] = ho->m_elasticityFalloff;
      if (ho->m_scatter != 0.f)
         u["dispersione_gradi"] = RADTOANG(ho->m_scatter);
      switch (ho->GetType())
      {
      case eLineSeg:
      case eLineSegSlingshot:
      {
         const LineSeg* l = static_cast<const LineSeg*>(ho);
         u["tipo"] = ho->GetType() == eLineSegSlingshot ? "fionda" : "linea";
         u["p"] = { l->v1.x, l->v1.y, l->v2.x, l->v2.y };
         break;
      }
      case eCircle:
      {
         const HitCircle* c = static_cast<const HitCircle*>(ho);
         u["tipo"] = "cerchio";
         u["p"] = { c->center.x, c->center.y, c->radius };
         break;
      }
      case eJoint:
      {
         const HitLineZ* z = static_cast<const HitLineZ*>(ho);
         u["tipo"] = "punto";
         u["p"] = { z->m_xy.x, z->m_xy.y };
         break;
      }
      case eTriangle:
      {
         // floors (ramps, walls) and the sides of solid meshes (rubbers, primitives used as walls)
         const HitTriangle* t = static_cast<const HitTriangle*>(ho);
         if (t->m_normal.z >= 0.5f && (it == eItemRamp || it == eItemSurface))
            u["tipo"] = "pavimento";
         else if (fabsf(t->m_normal.z) < 0.5f && (it == eItemRubber || it == eItemPrimitive || it == eItemRamp))
            u["tipo"] = "parete";
         else
            continue;
         u["p"] = { t->m_rgv[0].x, t->m_rgv[0].y, t->m_rgv[0].z, t->m_rgv[1].x, t->m_rgv[1].y, t->m_rgv[1].z, t->m_rgv[2].x, t->m_rgv[2].y, t->m_rgv[2].z };
         break;
      }
      default: continue;
      }
      urti.push_back(u);
   }
   j["urti"] = urti;
   // Every other collision shape (format 3): wires of the wire ramps, polygons, moving parts, sensors... with its box
   nlohmann::json altri = nlohmann::json::array();
   static const char* const OT[] = { "nulla", "punto3d", "linea", "fionda", "punto", "cerchio", "paletta", "molla", "spinner", "palla",
      "poligono", "triangolo", "piano", "filo", "cancello", "testo", "rullo", "sequenza_luci", "primitiva", "bersaglio", "sensore", "kicker" };
   for (const HitObject* ho : g_pplayer->m_physics->GetHitObjects())
   {
      if (!ho)
         continue;
      const int ot = ho->GetType();
      nlohmann::json u;
      u["parte"] = ho->m_editable ? ho->m_editable->GetName() : string();
      u["tipo"] = ot >= 0 && ot < (int)(sizeof(OT) / sizeof(OT[0])) ? OT[ot] : "altro";
      u["attivo"] = ho->m_enabled;
      u["box"] = { ho->m_hitBBox.left, ho->m_hitBBox.top, ho->m_hitBBox.zlow, ho->m_hitBBox.right, ho->m_hitBBox.bottom, ho->m_hitBBox.zhigh };
      u["elasticita"] = ho->m_elasticity;
      u["caduta_elasticita"] = ho->m_elasticityFalloff;
      u["attrito"] = ho->m_friction;
      u["dispersione_gradi"] = RADTOANG(ho->m_scatter);
      u["soglia"] = ho->m_threshold;
      u["eventi"] = ho->m_fe; // the shape fires hit events (drop targets: only the front hit plane does)
      // Role of the shape in VPX (m_ObjType, 2026-11-28 D-031): it changes the physics (sensors, kickers, targets, primitives)
      static const char* const RUOLO[] = { "nulla", "punto3d", "linea", "fionda", "punto", "cerchio", "paletta", "molla", "spinner", "palla",
         "poligono", "triangolo", "piano", "filo", "cancello", "testo", "rullo", "sequenza_luci", "primitiva", "bersaglio", "sensore", "kicker" };
      u["ruolo"] = (int)ho->m_ObjType >= 0 && (int)ho->m_ObjType < (int)(sizeof(RUOLO) / sizeof(RUOLO[0])) ? RUOLO[(int)ho->m_ObjType] : "altro";
      if (ot == eTrigger)
      {
         // sensors are line segments or circles (TriggerLineSeg / TriggerHitCircle): their geometry, as for the others
         if (const LineSeg* const l = dynamic_cast<const LineSeg*>(ho))
            u["p"] = { l->v1.x, l->v1.y, l->v2.x, l->v2.y };
         else if (const HitCircle* const c = dynamic_cast<const HitCircle*>(ho))
            u["p"] = { c->center.x, c->center.y, c->radius };
      }
      if (ot == e3DLine)
      {
         const HitLine3D* l = static_cast<const HitLine3D*>(ho);
         u["p"] = { l->GetV1().x, l->GetV1().y, l->GetV1().z, l->GetV2().x, l->GetV2().y, l->GetV2().z };
      }
      else if (ot == e3DPoly)
      {
         const Hit3DPoly* q = static_cast<const Hit3DPoly*>(ho);
         nlohmann::json pp = nlohmann::json::array();
         for (int i = 0; i < q->GetVertexCount(); i++)
            pp.push_back({ q->GetVertices()[i].x, q->GetVertices()[i].y, q->GetVertices()[i].z });
         u["p"] = pp;
         u["normale"] = { q->GetNormal().x, q->GetNormal().y, q->GetNormal().z };
      }
      else if (ot == eTriangle)
      {
         const HitTriangle* q = static_cast<const HitTriangle*>(ho);
         u["p"] = { q->m_rgv[0].x, q->m_rgv[0].y, q->m_rgv[0].z, q->m_rgv[1].x, q->m_rgv[1].y, q->m_rgv[1].z, q->m_rgv[2].x, q->m_rgv[2].y, q->m_rgv[2].z };
         u["normale"] = { q->m_normal.x, q->m_normal.y, q->m_normal.z };
      }
      else if (ot == eLineSeg || ot == eLineSegSlingshot)
      {
         const LineSeg* l = static_cast<const LineSeg*>(ho);
         u["p"] = { l->v1.x, l->v1.y, l->v2.x, l->v2.y };
      }
      else if (ot == eCircle)
      {
         const HitCircle* c = static_cast<const HitCircle*>(ho);
         u["p"] = { c->center.x, c->center.y, c->radius };
      }
      else if (ot == eJoint)
      {
         const HitLineZ* z = static_cast<const HitLineZ*>(ho);
         u["p"] = { z->m_xy.x, z->m_xy.y };
      }
      altri.push_back(u);
   }
   j["urti_tutti"] = altri;
   // Parts the table script changes (2026-11-29): which properties, and their state at the start of the game. The images
   // of the shown / hidden ones are in the sprites («tipo» script, valore 0 hidden, 1 shown)
   {
      if (s_scriptParts.empty())
         FindScriptParts();
      nlohmann::json ps = nlohmann::json::array();
      for (const ScriptPart& sp : s_scriptParts)
      {
         nlohmann::json pr = nlohmann::json::array();
         if (sp.visible)
            pr.push_back("Visible");
         if (sp.dropped)
            pr.push_back("IsDropped");
         if (sp.collidable)
            pr.push_back("Collidable");
         nlohmann::json q = { { "nome", sp.part->GetName() }, { "proprieta", pr }, { "visibile", sp.startVisible }, { "abbassato", sp.startDropped },
            { "solido", sp.startCollidable } };
         // 2026-12-01: what the script moves (start values), image names it writes, the part's turning axis and pivot
         if (!sp.moved.empty())
         {
            nlohmann::json mv = nlohmann::json::object();
            for (const auto& [mp, v0] : sp.startMoved)
               mv[mp] = v0;
            q["mosso"] = mv;
            if (!sp.spinProp.empty())
               q["gira"] = sp.spinProp;
         }
         if (!sp.images.empty())
         {
            q["immagini"] = sp.images;
            q["immagine_proprieta"] = sp.imageProp;
            q["immagine_avvio"] = sp.startImage;
         }
         if (sp.part->GetItemType() == eItemPrimitive)
         {
            const Vertex3Ds& pp = static_cast<Primitive*>(sp.part)->m_d.m_vPosition;
            q["perno"] = { pp.x, pp.y, pp.z };
         }
         ps.push_back(q);
      }
      j["pezzi_script"] = ps;
   }
   {
      PinTable* const t = g_pplayer->m_ptable;
      j["tavolo"] = { { "proprieta", Proprieta(t->GetIDispatch(), PROPS_PinTable) }, { "bordi", { t->m_left, t->m_top, t->m_right, t->m_bottom } } };
      j["elementi"] = DumpParts(t);
      j["materiali"] = DumpMaterials(t);
   }
   std::ofstream f(out / "editor2d.json", std::ios::trunc);
   f << j.dump() << "\n";
   PLOGI << "Export2D: editor information written (" << urti.size() << " collision shapes, ball radius " << radius << ")";
   return (bool)f;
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
   for (const ScriptPart& sp : s_scriptParts)
   {
      if (sp.visible)
         SetBoolProp(sp.part, L"Visible", sp.startVisible);
      if (sp.dropped)
         SetBoolProp(sp.part, L"IsDropped", sp.startDropped);
   }
   PLOGI << "Export2D: sprites saved (" << s_jobs.size() << ")";
   if (g_pplayer)
      g_pplayer->SetCloseState(Player::CS_CLOSE_APP);
}

bool IsBakingSprites() { return s_onlyPart != nullptr; }

bool ForceDepthWrite() { return s_forceDepth; }

bool IsBakingLight() { return s_onlyPart != nullptr && s_onlyPart->GetItemType() == eItemLight; }

// Parts entirely ABOVE THE GLASS of the table (2026-11-28): a VR room (roof, walls), a topper or a cabinet top are not
// part of the playfield picture. Seen from the front view used for the editor and the 2D game (flat, from above) the
// roof of a VR room covered the whole table (seen on a study table). Same rule for every table: lowest point of the part's
// bounding vertices higher than the top of the glass -> never drawn while baking.
static std::unordered_map<const IEditable*, bool> s_aboveGlass;
static bool AboveGlass(IEditable* part)
{
   const auto it = s_aboveGlass.find(part);
   if (it != s_aboveGlass.end())
      return it->second;
   bool above = false;
   if (g_pplayer && g_pplayer->m_ptable && part->GetItemType() != eItemBall)
   {
      vector<Vertex3Ds> bounds;
      part->GetBoundingVertices(bounds, nullptr);
      if (!bounds.empty())
      {
         float zmin = FLT_MAX;
         for (const Vertex3Ds& v : bounds)
            zmin = std::min(zmin, v.z);
         above = zmin > std::max(g_pplayer->m_ptable->m_glassTopHeight, g_pplayer->m_ptable->m_glassBottomHeight);
         if (above)
            PLOGI << "Export2D: '" << part->GetName() << "' is above the glass (lowest point " << zmin << "), not baked";
      }
   }
   s_aboveGlass[part] = above;
   return above;
}

bool SkipPart(IEditable* part)
{
   if (s_enabled == 1 && AboveGlass(part))
      return true;
   return s_onlyPart != nullptr && std::find(s_drawn.begin(), s_drawn.end(), part) == s_drawn.end();
}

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
      s_forceDepth = (job.kind == "riposo" && job.step == 1) || job.kind == "trasparente";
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
            if (const ScriptPart* sp = ScriptPartOf(part); sp && (sp->visible || sp->dropped || !sp->moved.empty() || !sp->images.empty()))
               continue; // shown / hidden / moved / image changed by the script: its own images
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
      if (IsState(job.kind) || IsScriptKind(job.kind))
         grp.drawn = { job.part };
      if (job.kind == "trasparente")
      {
         // Only a part frozen in the rest layer (a moving or script part has its own images): otherwise nothing to draw
         const std::vector<IEditable*>* const rest = s_restGroup >= 0 ? &s_groups[s_restGroup].drawn : nullptr;
         grp.drawn.clear();
         if (rest && std::find(rest->begin(), rest->end(), job.part) != rest->end())
            grp.drawn = { job.part };
      }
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
      if (job.kind == "riposo" && job.step == 2)
         // Opaque top: without the see-through parts (VPX draws most of them with depth writing on, so a normal
         // capture would put them in the opaque depth too; measured on the pilot table, 2026-12-03)
         s_drawn.erase(std::remove_if(s_drawn.begin(), s_drawn.end(), [](IEditable* p) { return PartOpacity(p) < 0.999f; }), s_drawn.end());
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
   if ((job.kind == "riposo" && job.step == 2) || job.kind == "trasparente")
   {
      // Transparency map inputs (D32F, whole screen, rows as fondo_profondita.bin): the opaque top of the rest layer, and
      // each see-through part alone with its opacity
      if (s_sDepthFormat != bgfx::TextureFormat::D32F)
      {
         PLOGE << "Export2D: depth for the transparency map in " << FormatName(s_sDepthFormat) << ", skipped";
         return true;
      }
      const bool opaque = job.kind == "riposo";
      const string file = opaque ? "sprite/pezzi/riposo_profondita_opaca.bin"s : "sprite/pezzi/trasparente_" + std::to_string(job.step) + ".bin";
      WriteRaw(s_folder / file, s_sDepthData);
      std::ostringstream e;
      e << (s_spritesWritten["pezzi"]++ ? ",\n" : "") << "    {\"nome\": " << nlohmann::json(opaque ? "riposo"s : job.name).dump() << ", \"tipo\": \""
        << (opaque ? "riposo_prof_opaca" : "trasparente_prof") << "\", \"passo\": " << job.step << ", \"valore\": " << job.value
        << ", \"x\": 0, \"y\": 0, \"w\": " << w << ", \"h\": " << h << ", \"file\": \"" << file << "\", \"byte_pixel\": 4}";
      s_spritesJson["pezzi"] += e.str();
      return true;
   }
   const int band = g_pplayer ?(int)((float)h * RenderView::GetPlayfieldTopBand(g_pplayer->m_ptable) + 0.5f) : 0;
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
         if (job.kind == "riposo" || IsScriptKind(job.kind))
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
   // rotation frames and swapped images of a script part have their own names (the «shown» image is name_1 too)
   const string extra = job.kind == "script_rot" ? "_rot"s : job.kind == "script_img" ? "_img"s : ""s;
   const string file = "sprite/" + passo + "/" + job.name + extra + "_" + std::to_string(job.step) + ".bin";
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


// Side-by-side measurement for Pinball Editor 2D (VPX_MISURA2D=spec.json, 2026-11-28). VPX is only a black box here:
// test shots are played in the real table and the results (numbers only) are written to a file, so the editor can set
// its own engine by measuring, without using VPX code. Spec: {"uscita": file, "attesa_ms": ms before the first test,
// "prove": [{"nome", "tipo": "palla"|"paletta", "x", "y", "z", "vx", "vy" (VPU and VPU/VPT), "paletta": name,
// "premi_ms", "lascia_ms", "durata_ms", "passo_ms"}]}. Each test records ball position/speed or flipper angle.
static int s_misura = -1;
static nlohmann::json s_misSpec, s_misOut;
static size_t s_misTest = 0;
static uint32_t s_misStart = 0;
static Ball* s_misBall = nullptr;
static nlohmann::json s_misRec;
static uint64_t s_misCaso = 0;   // VPX random state before the cycle of the current step (MeasureBeforeCycle)

void MeasureBeforeCycle()
{
   if (s_misura == 1)
      s_misCaso = mwc64x_state;
}

static FlipperMoverObject* MisFlipper(const string& name)
{
   for (HitObject* ho : g_pplayer->m_physics->GetHitObjects())
      if (ho && ho->GetType() == eFlipper && ho->m_editable && ho->m_editable->GetName() == name)
         return &static_cast<HitFlipper*>(ho)->m_flipperMover;
   return nullptr;
}

// Spinner or gate of the test (angle and angular speed recorded like a flipper's)
static void MisSwing(const string& name, SpinnerMoverObject*& sm, GateMoverObject*& gm)
{
   sm = nullptr;
   gm = nullptr;
   if (name.empty())
      return;
   for (HitObject* ho : g_pplayer->m_physics->GetHitObjects())
      if (ho && ho->m_editable && ho->m_editable->GetName() == name)
      {
         if (ho->GetType() == eSpinner && dynamic_cast<HitSpinner*>(ho))
            sm = &static_cast<HitSpinner*>(ho)->m_spinnerMover;
         else if (ho->GetType() == eGate && dynamic_cast<HitGate*>(ho))
            gm = &static_cast<HitGate*>(ho)->m_gateMover;
      }
}

// Target of the test (2026-11-29): reset standing at the start, its dropped state and drop offset recorded
static HitTarget* MisTarget(const string& name)
{
   if (name.empty())
      return nullptr;
   for (IEditable* part : g_pplayer->m_ptable->GetParts())
      if (part->GetItemType() == eItemHitTarget && part->GetName() == name)
         return static_cast<HitTarget*>(part);
   return nullptr;
}

// Plunger of the test (pulled at "tira_ms", released at "lascia_ms", tip position recorded)
static HitPlunger* MisPlunger(const string& name)
{
   if (name.empty())
      return nullptr;
   for (HitObject* ho : g_pplayer->m_physics->GetHitObjects())
      if (ho && ho->GetType() == ePlunger && ho->m_editable && ho->m_editable->GetName() == name && dynamic_cast<HitPlunger*>(ho))
         return static_cast<HitPlunger*>(ho);
   return nullptr;
}

void MeasureStep()
{
   if (s_misura < 0)
   {
      const char* const v = std::getenv("VPX_MISURA2D");
      s_misura = 0;
      if (v && *v)
      {
         std::ifstream f(v);
         s_misSpec = nlohmann::json::parse(f, nullptr, false);
         s_misura = s_misSpec.is_object() ? 1 : 0;
         s_misOut = { { "prove", nlohmann::json::array() } };
         PLOGI << "Misura2D: " << (s_misura ? "spec loaded" : "spec unreadable") << " from " << v;
      }
   }
   if (s_misura != 1 || !g_pplayer || !g_pplayer->m_physics)
      return;
   const uint32_t now = g_pplayer->m_time_msec;
   const nlohmann::json& tests = s_misSpec["prove"];
   if (now < s_misSpec.value("attesa_ms", 4000u))
      return;
   if (s_misTest >= tests.size())
   {
      std::ofstream f(s_misSpec.value("uscita", string("misura2d.json")), std::ios::trunc);
      f << s_misOut.dump() << "\n";
      PLOGI << "Misura2D: " << tests.size() << " tests written";
      s_misura = 2;
      g_pplayer->SetCloseState(Player::CS_CLOSE_APP);
      return;
   }
   const nlohmann::json& t = tests[s_misTest];
   const string fname = t.value("paletta", string());
   FlipperMoverObject* const fm = fname.empty() ? nullptr : MisFlipper(fname);
   SpinnerMoverObject* sm;
   GateMoverObject* gm;
   MisSwing(t.value("pezzo", string()), sm, gm);
   HitPlunger* const hp = MisPlunger(t.value("molla", string()));
   HitTarget* const tg = MisTarget(t.value("bersaglio", string()));
   if (s_misStart == 0)
   {
      s_misStart = now;
      s_misRec = { { "nome", t.value("nome", string()) }, { "tipo", t.value("tipo", string()) }, { "campioni", nlohmann::json::array() } };
      if (t.value("tipo", string()) == "kicker")
      {
         // ball created inside a kicker of the table, then kicked with the numbers written in the table script
         for (IEditable* part : g_pplayer->m_ptable->GetParts())
            if (part->GetItemType() == eItemKicker && part->GetName() == t.value("kicker", string()))
            {
               IBall* ib = nullptr;
               static_cast<Kicker*>(part)->CreateBall(&ib);
               if (!g_pplayer->m_vball.empty())
                  s_misBall = g_pplayer->m_vball.back();
               if (ib)
                  ib->Release();
            }
      }
      if (tg)
      {
         tg->m_d.m_isDropped = false;
         tg->SetAnimOffsetForExport2D(0.f);
      }
      if (t.value("tipo", string()) == "palla")
         s_misBall = g_pplayer->CreateBall(t.value("x", 0.f), t.value("y", 0.f), t.value("z", 0.f), t.value("vx", 0.f), t.value("vy", 0.f), 0.f,
            t.value("raggio", 25.f), t.value("massa", 1.f));
      if (fm)
         s_misRec["angolo_inizio"] = RADTOANG(fm->m_angleStart), s_misRec["angolo_fine"] = RADTOANG(fm->m_angleEnd);
   }
   const uint32_t el = now - s_misStart;
   // random state before the cycle of this ms (el 0 = before the test: unused), as two 32 bit halves (JSON readers with
   // doubles lose the low bits of a 64 bit number): the replay sets it before its own step el
   if (el > 0)
   {
      if (!s_misRec.contains("caso"))
         s_misRec["caso"] = nlohmann::json::array();
      s_misRec["caso"].push_back({ el, (uint32_t)(s_misCaso >> 32), (uint32_t)(s_misCaso & 0xFFFFFFFFull) });
   }
   if (s_misBall && std::find(g_pplayer->m_vball.begin(), g_pplayer->m_vball.end(), s_misBall) == g_pplayer->m_vball.end())
   {
      s_misBall = nullptr; // removed by the table script (drain, kicker): the test ends here
      s_misRec["tolta_dallo_script_ms"] = el;
   }
   if (fm && t.contains("premi_ms") && el >= t.value("premi_ms", 0u) && !s_misRec.contains("premuto_ms"))
      fm->SetSolenoidState(true), s_misRec["premuto_ms"] = el;
   if (fm && t.contains("lascia_ms") && el >= t.value("lascia_ms", 0u) && !s_misRec.contains("lasciato_ms"))
      fm->SetSolenoidState(false), s_misRec["lasciato_ms"] = el;
   if (hp && t.contains("tira_ms") && el >= t.value("tira_ms", 0u) && !s_misRec.contains("tirato_ms"))
      static_cast<Plunger*>(hp->m_pplunger)->PullBack(), s_misRec["tirato_ms"] = el;
   if (hp && t.contains("lascia_ms") && el >= t.value("lascia_ms", 0u) && !s_misRec.contains("lasciato_ms"))
      static_cast<Plunger*>(hp->m_pplunger)->Fire(), s_misRec["lasciato_ms"] = el;
   if (t.value("tipo", string()) == "kicker" && el >= t.value("calcio_ms", 300u) && !s_misRec.contains("calciato_ms"))
   {
      for (IEditable* part : g_pplayer->m_ptable->GetParts())
         if (part->GetItemType() == eItemKicker && part->GetName() == t.value("kicker", string()))
            static_cast<Kicker*>(part)->Kick(t.value("angolo", 0.f), t.value("forza", 10.f), t.value("inclinazione", 0.f));
      s_misRec["calciato_ms"] = el;
   }
   if (el % std::max(1u, t.value("passo_ms", 5u)) == 0)
   {
      nlohmann::json c = { el };
      if (s_misBall)
      {
         const vec3& p = s_misBall->GetPosition();
         const vec3& v = s_misBall->GetVelocity();
         c.push_back(p.x), c.push_back(p.y), c.push_back(p.z), c.push_back(v.x), c.push_back(v.y);
      }
      if (fm)
         c.push_back(RADTOANG(fm->m_angleCur)), c.push_back(RADTOANG(fm->m_angleSpeed));
      if (sm)
         c.push_back(RADTOANG(sm->m_angle)), c.push_back(RADTOANG(sm->m_anglespeed));
      if (gm)
         c.push_back(RADTOANG(gm->m_angle)), c.push_back(RADTOANG(gm->m_anglespeed));
      if (hp)
         c.push_back(hp->m_plungerMover.m_pos), c.push_back(hp->m_plungerMover.m_speed);
      if (tg)
         c.push_back(tg->m_d.m_isDropped ? 1 : 0), c.push_back(tg->GetAnimOffset());
      s_misRec["campioni"].push_back(c);
   }
   if (el >= t.value("durata_ms", 1000u))
   {
      if (fm)
         fm->SetSolenoidState(false);
      if (s_misBall)
         g_pplayer->DestroyBall(s_misBall);
      else if (t.value("tipo", string()) == "palla" && !s_misRec.contains("tolta_dallo_script_ms"))
         s_misRec["tolta_dallo_script_ms"] = el;
      s_misBall = nullptr;
      s_misOut["prove"].push_back(s_misRec);
      s_misStart = 0;
      s_misTest++;
      s_misSpec["attesa_ms"] = now + s_misSpec.value("pausa_ms", 400u); // flipper back at rest before the next test
   }
}

}
