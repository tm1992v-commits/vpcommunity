// license:GPLv3+

#include "core/stdafx.h"
#include "EditorChrome.h"
#include "BlueprintPane.h"
#include "EditorTheme.h"
#include "ops/CurveEditOp.h"
#include "ops/SetOriginOp.h"
#include "ui/live/IconsLucide.h"
#include "ViewportPane.h" // GetTargetViewport() (View menu camera actions, status bar hints)

#include "core/player.h"
#include "ui/EditorClipboard.h"
#include "ui/live/EditorUI.h"
#include "ui/live/ImGuiHelpers.h"
#include "ui/live/LiveUI.h"
#include "utils/bulb.h"

#include "parts/light.h" // Light States submenu (light state update)
#include "core/VPApp.h" // Export 2D menu: application folder
#include "renderer/Export2D.h" // Export 2D menu: color sample of the baked table
#include "renderer/Sampler.h"
#include "renderer/Texture.h"

#include <atomic>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <thread>
#include <nlohmann/json.hpp>

// Export 2D menu (private 2D export experiment, not upstream VPX): each step bakes the saved table in a separate VPX
// process (the editor stays open), in the folder '<table>_2d_lavoro'; 'Check & Export' writes '<table>_2d'.
namespace Export2DMenu
{
static std::atomic<bool> s_running { false };
static std::mutex s_mutex;
static string s_status;
static string s_pending; // step waiting for the table save to end

static string StepLabel(const string& step)
{
   return step == "misura" ? "fitting the table"s : step == "anteprima" ? "preview"s : step == "campione" ? "color sample"s : step == "fondo" ? "static table"s : step == "palette" ? "flippers"s : step == "luci" ? "lights"s : step == "pezzi" ? "moving parts"s : step == "palla" ? "ball"s : step == "tutti" ? "all steps"s : "check & export"s;
}

static string Quote(const std::filesystem::path& p)
{
   string o = "'";
   for (const char c : PathToUTF8(p))
      o += c == '\'' ? "'\\''"s : string(1, c);
   return o + "'";
}


// ---------------------------------------------------------------------------------------------------------------------
// Screen & Framing: target screen, top band, table zoom/move, backglass and score view in the band. Saved per table in
// '<table>_2d_lavoro/schermo_2d.json'; each launch writes '<table>_2d_lavoro/schermo_2d.ini' (the export profile with
// these values) and bakes / previews with it. Values are free: the devices only fill in a starting width and height.
struct Device
{
   const char* name;
   int w, h;
};
static const Device s_devices[] = {
   { "Phone 20:9 (1080 x 2400)", 1080, 2400 },
   { "Phone 19.5:9 (1080 x 2340)", 1080, 2340 },
   { "Phone 18:9 (1080 x 2160)", 1080, 2160 },
   { "Phone / monitor 16:9 portrait (1080 x 1920)", 1080, 1920 },
   { "Raspberry Pi 7\" display, portrait (480 x 800)", 480, 800 },
   { "7\" monitor 1024 x 600, portrait (600 x 1024)", 600, 1024 },
   { "Custom", 0, 0 },
};
static constexpr int CUSTOM_DEVICE = (int)(sizeof(s_devices) / sizeof(s_devices[0])) - 1;
static constexpr int MAX_BAKE = 2000; // longest side of the baked images (memory on small devices, window on the PC)

struct Area
{
   bool on;
   float x, y, w, h; // parts (0..1) of the screen: x and w of its width, y and h of its height
};
struct ScreenSetup
{
   int device = 0;
   int width = 1080, height = 2400;
   float band = 0.f; // part of the screen height kept free at the top (0 = the table takes the whole height)
   float zoom = 1.f, moveX = 0.f, moveY = 0.f;
   float viewerZ = 70.f; // viewer height (cm): higher = flatter view, longer table
   float tilt = 0.f;     // screen inclination (VPX setting ScreenInclination, degrees): the table seen more raised or lowered
   float stretchX = 1.f, stretchY = 1.f; // view only stretch of the table width / height (the table's real sizes never change)
   float brightness = 1.f; // VPX camera exposure (TableOverride Exposure), also the brightness of the 2D export
   float contrast = 1.f, saturation = 1.f; // 2D export only (VPX has no such settings): regolazioni_2d.json
   Area backglass { true, 0.3f, 0.f, 0.4f, 0.13f };
   Area score { false, 0.25f, 0.02f, 0.5f, 0.08f };
};

static bool SameArea(const Area& a, const Area& b) { return a.on == b.on && a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h; }
static bool SameSetup(const ScreenSetup& a, const ScreenSetup& b)
{
   return a.device == b.device && a.width == b.width && a.height == b.height && a.band == b.band && a.zoom == b.zoom && a.moveX == b.moveX && a.moveY == b.moveY
      && a.viewerZ == b.viewerZ && a.tilt == b.tilt && a.stretchX == b.stretchX && a.stretchY == b.stretchY && a.brightness == b.brightness && a.contrast == b.contrast
      && a.saturation == b.saturation && SameArea(a.backglass, b.backglass) && SameArea(a.score, b.score);
}

// Standard front 2D view (Reset): no tilt, no stretch, neutral colors, the whole table from the bottom edge to the top of
// the screen, the backglass top center over the table; the viewer height, zoom and move are then set by the fit.
// The screen (device and size) is kept: it is not a view setting.
static ScreenSetup StandardSetup(const ScreenSetup& current)
{
   ScreenSetup ss;
   ss.device = current.device;
   ss.width = current.width;
   ss.height = current.height;
   ss.band = 0.f;
   return ss;
}

static std::filesystem::path WorkFolder(const std::filesystem::path& tablePath) { return tablePath.parent_path() / (tablePath.stem().string() + "_2d_lavoro"); }

static ScreenSetup LoadScreen(const std::filesystem::path& tablePath)
{
   ScreenSetup ss;
   try
   {
      std::ifstream f(WorkFolder(tablePath) / "schermo_2d.json");
      if (!f)
         return ss;
      const nlohmann::json j = nlohmann::json::parse(f);
      ss.device = clamp(j.value("dispositivo", 0), 0, CUSTOM_DEVICE);
      ss.width = clamp(j.value("larghezza", 1080), 100, 8192);
      ss.height = clamp(j.value("altezza", 2400), 100, 8192);
      ss.band = clamp(j.value("fascia", 0.15f), 0.f, 0.4f);
      ss.zoom = clamp(j.value("zoom", 1.f), 0.5f, 2.f);
      ss.moveX = clamp(j.value("sposta_x", 0.f), -0.5f, 0.5f);
      ss.moveY = clamp(j.value("sposta_y", 0.f), -0.5f, 0.5f);
      ss.viewerZ = clamp(j.value("altezza_occhio", 70.f), 30.f, 150.f);
      ss.tilt = clamp(j.value("inclinazione", 0.f), -30.f, 30.f);
      ss.stretchX = clamp(j.value("larghezza_vista", 1.f), 0.5f, 1.5f);
      ss.stretchY = clamp(j.value("altezza_vista", 1.f), 0.5f, 1.5f);
      ss.brightness = clamp(j.value("luminosita", 1.f), 0.2f, 2.f);
      ss.contrast = clamp(j.value("contrasto", 1.f), 0.5f, 2.f);
      ss.saturation = clamp(j.value("saturazione", 1.f), 0.f, 2.f);
      auto area = [&](const char* key, Area& a)
      {
         if (!j.contains(key))
            return;
         const nlohmann::json& ja = j[key];
         a.on = ja.value("attivo", a.on);
         a.x = clamp(ja.value("x", a.x), 0.f, 1.f);
         a.y = clamp(ja.value("y", a.y), 0.f, 1.f);
         a.w = clamp(ja.value("w", a.w), 0.01f, 1.f);
         a.h = clamp(ja.value("h", a.h), 0.01f, 1.f);
      };
      area("backglass", ss.backglass);
      area("punteggio", ss.score);
      if (j.value("formato_versione", 1) < 2)
         for (Area* a : { &ss.backglass, &ss.score }) // version 1: areas were parts of the band height
         {
            a->y *= ss.band;
            a->h *= ss.band;
         }
   }
   catch (const std::exception&) { }
   return ss;
}

static void SaveScreen(const std::filesystem::path& tablePath, const ScreenSetup& ss)
{
   std::error_code ec;
   std::filesystem::create_directories(WorkFolder(tablePath), ec);
   auto area = [](const Area& a) { return nlohmann::json { { "attivo", a.on }, { "x", a.x }, { "y", a.y }, { "w", a.w }, { "h", a.h } }; };
   const nlohmann::json j = { { "formato_versione", 2 }, { "dispositivo", ss.device }, { "larghezza", ss.width }, { "altezza", ss.height }, { "fascia", ss.band },
      { "zoom", ss.zoom }, { "sposta_x", ss.moveX }, { "sposta_y", ss.moveY }, { "altezza_occhio", ss.viewerZ }, { "inclinazione", ss.tilt },
      { "larghezza_vista", ss.stretchX }, { "altezza_vista", ss.stretchY }, { "luminosita", ss.brightness }, { "contrasto", ss.contrast }, { "saturazione", ss.saturation },
      { "backglass", area(ss.backglass) }, { "punteggio", area(ss.score) } };
   {
      std::ofstream f(WorkFolder(tablePath) / "schermo_2d.json", std::ios::trunc);
      f << j.dump(2) << "\n";
   }
   // Picture settings read by the final export step (same file the export writes with its defaults)
   const nlohmann::json pic = { { "luminosita", ss.brightness }, { "contrasto", ss.contrast }, { "saturazione", ss.saturation }, { "tonemap", "agx" } };
   std::ofstream f(WorkFolder(tablePath) / "regolazioni_2d.json", std::ios::trunc);
   f << pic.dump(2) << "\n";
}

// Size of the baked images (the screen, down to MAX_BAKE on the longest side) and of the VPX window that bakes them (half: AA x2)
static void BakeSize(const ScreenSetup& ss, int& bakeW, int& bakeH, int& wndW, int& wndH)
{
   const float scale = std::min(1.f, (float)MAX_BAKE / (float)std::max(ss.width, ss.height));
   wndW = std::max(50, (int)lroundf((float)ss.width * scale * 0.5f));
   wndH = std::max(50, (int)lroundf((float)ss.height * scale * 0.5f));
   bakeW = wndW * 2;
   bakeH = wndH * 2;
}

// Sets 'key = value' in the [section] of an ini text (replaced if present, else added after the section header)
static void IniSet(vector<string>& lines, const string& section, const string& key, const string& value)
{
   string current;
   size_t header = string::npos;
   for (size_t i = 0; i < lines.size(); i++)
   {
      const string& l = lines[i];
      if (!l.empty() && l[0] == '[')
      {
         current = l.substr(1, l.find(']') - 1);
         if (current == section)
            header = i;
         continue;
      }
      if (current != section)
         continue;
      const size_t eq = l.find('=');
      if (eq == string::npos)
         continue;
      string k = l.substr(0, eq);
      while (!k.empty() && (k.back() == ' ' || k.back() == '\t'))
         k.pop_back();
      if (k == key)
      {
         lines[i] = key + " = " + value;
         return;
      }
   }
   if (header == string::npos)
   {
      lines.push_back("[" + section + "]");
      header = lines.size() - 1;
   }
   lines.insert(lines.begin() + (ptrdiff_t)header + 1, key + " = " + value);
}

// Export profile of this table: the shared profile + the Screen & Framing values. 'preview' = bigger window to look at
static std::filesystem::path WriteProfile(const std::filesystem::path& tablePath, const ScreenSetup& ss, const std::filesystem::path& templ, bool preview)
{
   vector<string> lines;
   {
      std::ifstream f(templ);
      string l;
      while (std::getline(f, l))
      {
         if (!l.empty() && l.back() == '\r')
            l.pop_back();
         lines.push_back(l);
      }
   }
   int bakeW, bakeH, wndW, wndH;
   BakeSize(ss, bakeW, bakeH, wndW, wndH);
   if (preview && wndH < 900)
   {
      // Small screens (7" displays): same proportions, bigger window on the PC to look at it
      const float k = 900.f / (float)wndH;
      wndW = (int)lroundf((float)wndW * k);
      wndH = 900;
   }
   auto num = [](float v) { std::ostringstream o; o << v; return o.str(); };
   IniSet(lines, "Player", "BGSet", "1");
   IniSet(lines, "Player", "CabinetAutofitMode", "3");
   IniSet(lines, "Player", "PlayfieldFullScreen", "0");
   IniSet(lines, "Player", "PlayfieldWidth", std::to_string(wndW));
   IniSet(lines, "Player", "PlayfieldHeight", std::to_string(wndH));
   IniSet(lines, "Player", "AAFactor", "2.0");
   IniSet(lines, "Player", "PlayfieldTopBand", num(ss.band));
   IniSet(lines, "Player", "Export2DZoom", num(ss.zoom));
   IniSet(lines, "Player", "Export2DOffsetX", num(ss.moveX));
   IniSet(lines, "Player", "Export2DOffsetY", num(ss.moveY));
   IniSet(lines, "Player", "Play2DMode", "0");
   IniSet(lines, "Player", "ScreenPlayerZ", num(ss.viewerZ));
   IniSet(lines, "Player", "ScreenInclination", num(ss.tilt));
   IniSet(lines, "Player", "Export2DStretchX", num(ss.stretchX));
   IniSet(lines, "Player", "Export2DStretchY", num(ss.stretchY));
   // Brightness: VPX camera exposure, applied after the scene (tonemap pass) so the baked HDR colors do not include it:
   // only the preview uses it, the export applies the same brightness itself (with the AgX tonemapper, as here)
   IniSet(lines, "TableOverride", "Exposure", num(preview ? ss.brightness : 1.f));
   IniSet(lines, "TableOverride", "ToneMapper", "1");
   auto area = [&](const string& section, const string& prefix, const Area& a)
   {
      IniSet(lines, section, prefix + "Output", a.on ? "2" : "0");
      IniSet(lines, section, prefix + "WndX", std::to_string((int)lroundf(a.x * (float)wndW)));
      IniSet(lines, section, prefix + "WndY", std::to_string((int)lroundf(a.y * (float)wndH)));
      IniSet(lines, section, prefix + "Width", std::to_string(std::max(1, (int)lroundf(a.w * (float)wndW))));
      IniSet(lines, section, prefix + "Height", std::to_string(std::max(1, (int)lroundf(a.h * (float)wndH))));
   };
   area("Backglass", "Backglass", ss.backglass);
   area("ScoreView", "ScoreView", ss.score);
   const std::filesystem::path out = WorkFolder(tablePath) / (preview ? "schermo_2d_anteprima.ini" : "schermo_2d.ini");
   std::error_code ec;
   std::filesystem::create_directories(out.parent_path(), ec);
   std::ofstream f(out, std::ios::trunc);
   for (const string& l : lines)
      f << l << "\n";
   return out;
}


static bool s_showScreen = false;
static string s_panelRequest; // step asked by the panel ('anteprima' or 'misura'): EditorChrome saves the table, then launches it
static std::atomic<bool> s_measureDone { false };
static std::filesystem::path s_screenTable;
static ScreenSetup s_ss;      // values on screen (applied at once to the drawing, the preview and the fit)
static ScreenSetup s_saved;   // values saved with "Save preferences" (the bake steps use these)
static bool s_saveAfterFit = false; // first opening or reset: the fitted standard view is saved by itself

// Values used by a step: the ones on screen for the panel steps (preview, fit), the saved ones for the bake steps
static ScreenSetup SetupForStep(const std::filesystem::path& tablePath, const string& step)
{
   if ((step == "anteprima" || step == "misura" || step == "campione") && tablePath == s_screenTable)
      return s_ss;
   return LoadScreen(tablePath);
}

// Percent slider on a 0..1 (or -0.5..0.5) value
static bool SliderPct(const char* label, float* v, float minPct, float maxPct, const char* fmt = "%.0f %%")
{
   float pct = *v * 100.f;
   if (!ImGui::SliderFloat(label, &pct, minPct, maxPct, fmt, ImGuiSliderFlags_AlwaysClamp))
      return false;
   *v = pct / 100.f;
   return true;
}

static bool AreaControls(const char* id, Area& a, const char* showLabel, float band)
{
   bool changed = false;
   ImGui::PushID(id);
   changed |= ImGui::Checkbox(showLabel, &a.on);
   if (a.on)
   {
      changed |= SliderPct("Left", &a.x, 0.f, 100.f, "%.0f %% of the screen width");
      changed |= SliderPct("Top", &a.y, 0.f, 100.f, "%.0f %% of the screen height");
      changed |= SliderPct("Width", &a.w, 1.f, 100.f, "%.0f %% of the screen width");
      changed |= SliderPct("Height", &a.h, 1.f, 100.f, "%.0f %% of the screen height");
      ImGui::BeginDisabled(band <= 0.f);
      if (ImGui::Button("Fill the band"))
      {
         a.x = a.y = 0.f;
         a.w = 1.f;
         a.h = band;
         changed = true;
      }
      ImGui::EndDisabled();
      ImGui::SameLine();
      if (ImGui::Button("Top center, over the table"))
      {
         a.x = 0.3f;
         a.y = 0.f;
         a.w = 0.4f;
         a.h = 0.13f;
         changed = true;
      }
   }
   ImGui::PopID();
   return changed;
}

// Table on screen, measured by the fit (misura.json 'limiti'): playfield and raised parts in clip space of the table
// area, before the zoom / move / stretch of the panel. Missing (older fit): the table is drawn as the whole area.
struct TableBounds
{
   bool valid = false;
   float x0 = -1.f, x1 = 1.f, y0 = -1.f, y1 = 1.f;
};
static TableBounds s_bounds;

static void LoadBounds(const std::filesystem::path& tablePath)
{
   s_bounds = TableBounds();
   try
   {
      std::ifstream f(WorkFolder(tablePath) / "misura.json");
      if (!f)
         return;
      const nlohmann::json j = nlohmann::json::parse(f);
      if (!j.contains("limiti") || j["limiti"].size() != 4)
         return;
      const auto& l = j["limiti"];
      s_bounds = { true, l[0].get<float>(), l[1].get<float>(), l[2].get<float>(), l[3].get<float>() };
   }
   catch (const std::exception&) { s_bounds = TableBounds(); }
}

// Drawing of the screen: band, backglass, score display and the table, placed exactly as RenderView does it
// (zoom, move, then width stretch around the center and height stretch from the bottom edge of the table area)
static void DrawLayout(const ScreenSetup& ss, float maxW, float maxH)
{
   float boxH = maxH, boxW = boxH * (float)ss.width / (float)ss.height;
   if (boxW > maxW)
   {
      boxW = maxW;
      boxH = boxW * (float)ss.height / (float)ss.width;
   }
   const ImVec2 p0 = ImGui::GetCursorScreenPos();
   const float x0 = p0.x + std::max(0.f, (ImGui::GetContentRegionAvail().x - boxW) * 0.5f), y0 = p0.y;
   ImDrawList* const dl = ImGui::GetWindowDrawList();
   const float bandH = boxH * ss.band;
   dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + boxW, y0 + boxH), IM_COL32(20, 20, 24, 255));
   // Table area: under the band
   const float aw = boxW, ah = boxH - bandH;
   auto toBox = [&](float px, float py)
   {
      float fx = px * ss.zoom + 2.f * ss.moveX, fy = py * ss.zoom + 2.f * ss.moveY;
      fx *= ss.stretchX;
      fy = (fy + 1.f) * ss.stretchY - 1.f;
      return ImVec2(x0 + (fx + 1.f) * 0.5f * aw, y0 + bandH + (1.f - fy) * 0.5f * ah);
   };
   dl->PushClipRect(ImVec2(x0, y0 + bandH), ImVec2(x0 + boxW, y0 + boxH), true);
   const ImVec2 t0 = toBox(s_bounds.x0, s_bounds.y1), t1 = toBox(s_bounds.x1, s_bounds.y0);
   dl->AddRectFilled(t0, t1, IM_COL32(40, 120, 60, 200));
   dl->AddRect(t0, t1, IM_COL32(120, 220, 140, 255));
   dl->AddText(ImVec2(t0.x + 4.f, std::max(t0.y, y0 + bandH) + 4.f), IM_COL32(230, 255, 230, 255), "Table");
   dl->PopClipRect();
   if (ss.band > 0.f)
      dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + boxW, y0 + bandH), IM_COL32(45, 45, 60, 255));
   auto area = [&](const Area& a, ImU32 col, const char* name)
   {
      if (!a.on)
         return;
      const ImVec2 a0(x0 + a.x * boxW, y0 + a.y * boxH), a1(x0 + std::min(1.f, a.x + a.w) * boxW, y0 + std::min(1.f, a.y + a.h) * boxH);
      dl->AddRectFilled(a0, a1, col);
      dl->AddText(ImVec2(a0.x + 3.f, a0.y + 1.f), IM_COL32(255, 255, 255, 255), name);
   };
   area(ss.backglass, IM_COL32(60, 110, 200, 220), "Backglass");
   area(ss.score, IM_COL32(200, 160, 40, 220), "Score");
   dl->AddRect(ImVec2(x0, y0), ImVec2(x0 + boxW, y0 + boxH), IM_COL32(200, 200, 200, 255));
   ImGui::Dummy(ImVec2(boxW, boxH));
   if (!s_bounds.valid)
      ImGui::TextDisabled("Press \"Fit\" once to draw the table's real shape.");
}

// Folder of the color sample: a quick bake of the static table only, kept apart from the real bake ('campione')
static std::filesystem::path SampleFolder(const std::filesystem::path& tablePath) { return WorkFolder(tablePath) / "campione"; }

// Color sample: the static table (the real bake, or the quick sample bake when newer) with brightness, contrast and
// saturation, as the export makes them. Made again at once when a slider moves (small image)
static void ColorSample(const std::filesystem::path& tablePath, const ScreenSetup& ss, float maxW, float maxH)
{
   static std::filesystem::path loadedFrom;
   static std::filesystem::file_time_type loadedTime;
   static std::vector<float> hdr;
   static int w = 0, h = 0;
   static std::shared_ptr<Sampler> sampler;
   static float lastB = -1.f, lastC = -1.f, lastS = -1.f;
   std::error_code e1, e2;
   const std::filesystem::path work = WorkFolder(tablePath), sample = SampleFolder(tablePath);
   // fondo.json is written last by the bake step (after the colors): a complete bake has it
   const auto tWork = std::filesystem::last_write_time(work / "fondo.json", e1);
   const auto tSample = std::filesystem::last_write_time(sample / "fondo.json", e2);
   if (e1 && e2)
   {
      ImGui::TextDisabled("Color sample: being made...");
      sampler.reset();
      loadedFrom.clear();
      return;
   }
   const bool useSample = e1 || (!e2 && tSample > tWork);
   const std::filesystem::path from = useSample ? sample : work;
   const auto t = useSample ? tSample : tWork;
   if (loadedFrom != from || loadedTime != t)
   {
      loadedFrom = from;
      loadedTime = t;
      Export2D::LoadColorSample(from, 400, hdr, w, h);
      sampler.reset();
   }
   if (hdr.empty() || !g_pplayer)
      return;
   if (!sampler || lastB != ss.brightness || lastC != ss.contrast || lastS != ss.saturation)
   {
      std::vector<uint8_t> rgba;
      Export2D::TonemapColorSample(hdr, ss.brightness, ss.contrast, ss.saturation, rgba);
      auto tex = BaseTexture::Create(w, h, BaseTexture::SRGBA);
      if (!tex)
         return;
      memcpy(tex->data(), rgba.data(), rgba.size());
      sampler = std::make_shared<Sampler>(g_pplayer->m_renderer->m_renderDevice, "Export2DColorSample"s, tex, false);
      lastB = ss.brightness;
      lastC = ss.contrast;
      lastS = ss.saturation;
   }
   float dispH = maxH, dispW = dispH * (float)w / (float)std::max(1, h);
   if (dispW > maxW)
   {
      dispW = maxW;
      dispH = dispW * (float)h / (float)std::max(1, w);
   }
   ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.f, (ImGui::GetContentRegionAvail().x - dispW) * 0.5f));
   ImGui::Image(ImTextureRef(sampler), ImVec2(dispW, dispH));
}

// Group of settings that can be closed: arrow down = open (content shown), arrow up = closed. Kept open or closed
// for the session (ImGui state storage of the panel window)
static bool Group(const char* title)
{
   ImGuiStorage* const st = ImGui::GetStateStorage();
   const ImGuiID id = ImGui::GetID(title);
   bool open = st->GetBool(id, true);
   ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_Header));
   ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.f, 0.5f));
   const string label = string(open ? ICON_LC_CHEVRON_DOWN : ICON_LC_CHEVRON_UP) + "  " + title + "##grp";
   if (ImGui::Button(label.c_str(), ImVec2(-FLT_MIN, 0.f)))
   {
      open = !open;
      st->SetBool(id, open);
   }
   ImGui::PopStyleVar();
   ImGui::PopStyleColor();
   return open;
}

static bool s_sampleAsked = false; // the color sample of this table was asked once (quick bake when there is none)

static void RenderScreenPanel(PinTable* table)
{
   static const bool openAtStart = [] { s_showScreen = std::getenv("VPX_EXPORT2D_PANNELLO") != nullptr; return true; }(); // test: panel open at start
   (void)openAtStart;
   if (!s_showScreen)
      return;
   // Opened at the center of the window, in front of the editor panes
   static bool wasShown = false;
   if (!wasShown)
   {
      const ImGuiViewport* const vp = ImGui::GetMainViewport();
      ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.5f), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
      ImGui::SetNextWindowFocus();
   }
   wasShown = s_showScreen;
   ImGui::SetNextWindowSize(ImVec2(900.f, std::min(900.f, ImGui::GetMainViewport()->WorkSize.y - 40.f)), ImGuiCond_FirstUseEver);
   if (!ImGui::Begin("Screen and Framing (2D export)", &s_showScreen))
   {
      ImGui::End();
      return;
   }
   if (table->m_filename.empty())
   {
      ImGui::TextWrapped("Save the table first (File > Save As...): the screen settings are kept next to it.");
      ImGui::End();
      return;
   }
   const std::filesystem::path tablePath = table->m_filename;
   bool autoFit = false;
   if (tablePath != s_screenTable)
   {
      autoFit = !std::filesystem::exists(WorkFolder(tablePath) / "schermo_2d.json"); // first time: fit the table to the default screen
      s_ss = LoadScreen(tablePath);
      s_saved = s_ss;
      s_saveAfterFit = autoFit;
      s_screenTable = tablePath;
      s_sampleAsked = false;
      LoadBounds(tablePath);
   }
   ScreenSetup& ss = s_ss;
   if (s_measureDone.exchange(false))
   {
      try
      {
         std::ifstream f(WorkFolder(tablePath) / "misura.json");
         const nlohmann::json j = nlohmann::json::parse(f);
         ss.band = clamp(j.value("fascia", ss.band), 0.f, 0.4f);
         ss.zoom = clamp(j.value("zoom", 1.f), 0.5f, 2.f);
         ss.moveX = clamp(j.value("sposta_x", 0.f), -0.5f, 0.5f);
         ss.moveY = clamp(j.value("sposta_y", 0.f), -0.5f, 0.5f);
         ss.viewerZ = clamp(j.value("altezza_occhio", ss.viewerZ), 30.f, 150.f);
         // Backglass: the whole band, or top center over the table when the table takes the whole height
         if (ss.band >= 0.06f) // a band big enough for it
            ss.backglass = { ss.backglass.on, 0.f, 0.f, 1.f, ss.band };
         else
            ss.backglass = { ss.backglass.on, 0.3f, 0.f, 0.4f, 0.13f };
         if (s_saveAfterFit)
         {
            SaveScreen(tablePath, ss);
            s_saved = ss;
         }
      }
      catch (const std::exception&) { }
      s_saveAfterFit = false;
      LoadBounds(tablePath);
   }
   const bool canRunPanel = !s_running && s_pending.empty() && s_panelRequest.empty();

   // Two columns: the settings (groups that can be closed, scrolling) and, always in view, the layout, the color
   // sample, the preview and the preferences
   const float rightW = 300.f * ImGui::GetIO().FontGlobalScale;
   ImGui::BeginChild("settings", ImVec2(-rightW - ImGui::GetStyle().ItemSpacing.x, 0.f), ImGuiChildFlags_None);

   if (Group("1. Screen"))
   {
      if (ImGui::BeginCombo("Device", s_devices[ss.device].name))
      {
         for (int i = 0; i <= CUSTOM_DEVICE; i++)
            if (ImGui::Selectable(s_devices[i].name, i == ss.device))
            {
               ss.device = i;
               if (s_devices[i].w > 0)
               {
                  ss.width = s_devices[i].w;
                  ss.height = s_devices[i].h;
                  autoFit = true; // new screen: fit the table to it again
               }
            }
         ImGui::EndCombo();
      }
      int size[2] = { ss.width, ss.height };
      if (ImGui::InputInt2("Width x height (pixels)", size))
      {
         ss.width = clamp(size[0], 100, 8192);
         ss.height = clamp(size[1], 100, 8192);
         if (ss.device != CUSTOM_DEVICE && (ss.width != s_devices[ss.device].w || ss.height != s_devices[ss.device].h))
            ss.device = CUSTOM_DEVICE;
      }
      if (ImGui::IsItemDeactivatedAfterEdit())
         autoFit = true;
      int bakeW, bakeH, wndW, wndH;
      BakeSize(ss, bakeW, bakeH, wndW, wndH);
      ImGui::TextDisabled("Baked images: %d x %d pixels%s", bakeW, bakeH, std::max(ss.width, ss.height) > MAX_BAKE ? " (reduced, enough for this screen)" : "");
      if (ss.width > ss.height)
         ImGui::TextWrapped("Note: this is a landscape screen. Pinball tables are tall: if the display can be turned, choose its portrait size.");
      ImGui::BeginDisabled(!canRunPanel);
      if (ImGui::Button(ICON_LC_MOVE " Fit the table to the screen"))
         autoFit = true;
      ImGui::EndDisabled();
      ImGui::SameLine();
      ImGui::TextDisabled("(?)");
      if (ImGui::IsItemHovered())
         ImGui::SetTooltip("Automatic: the table fills the screen width, from the bottom edge up to the band\n(band 0 %% = up to the top edge; the backglass then goes over the top of the table).\nIt chooses the viewer height for that. Done by itself when you choose a screen.");
   }

   if (Group("2. Top band (free space above the table)"))
   {
      SliderPct("Band height", &ss.band, 0.f, 40.f, "%.0f %% of the screen");
      ImGui::TextDisabled("0 %% = the table takes the whole height. Fit keeps this space.");
   }

   if (Group("3. Table view"))
   {
      ImGui::TextWrapped("These settings change only the view: the real sizes of the table and its parts never change.");
      ImGui::SliderFloat("Viewer height", &ss.viewerZ, 30.f, 150.f, "%.0f cm (higher = flatter, longer table)", ImGuiSliderFlags_AlwaysClamp);
      ImGui::SliderFloat("Table tilt", &ss.tilt, -30.f, 30.f, "%.0f degrees", ImGuiSliderFlags_AlwaysClamp);
      if (ImGui::IsItemHovered())
         ImGui::SetTooltip("VPX screen inclination: the table seen more raised or more lowered.\nAfter changing it (or the viewer height), press \"Fit the table to the screen\" again.");
      SliderPct("Zoom", &ss.zoom, 50.f, 150.f);
      SliderPct("Move left / right", &ss.moveX, -25.f, 25.f, "%+.0f %%");
      SliderPct("Move down / up", &ss.moveY, -25.f, 25.f, "%+.0f %%");
      SliderPct("Width", &ss.stretchX, 70.f, 130.f, "%.0f %% (100 = not stretched)");
      if (ImGui::IsItemHovered())
         ImGui::SetTooltip("Stretches the table on screen to the left and right, around its center.\nView only: round parts become a little oval.");
      SliderPct("Height", &ss.stretchY, 70.f, 130.f, "%.0f %% (100 = not stretched)");
      if (ImGui::IsItemHovered())
         ImGui::SetTooltip("Stretches the table on screen upwards, from its bottom edge (the flippers stay in place).\nView only: round parts become a little oval.");
   }

   if (Group("4. Backglass (video / image)"))
   {
      ImGui::TextWrapped("In the band, or over the top of the table when there is no band.");
      AreaControls("bg", ss.backglass, "Show the backglass", ss.band);
      // The backglass shows the table's PUP videos (folder 'pupvideos') or its B2S image ('<table>.directb2s'), next to the table
      std::error_code ec;
      const std::filesystem::path dir = tablePath.parent_path();
      if (ss.backglass.on && !std::filesystem::exists(dir / "pupvideos", ec) && !std::filesystem::exists(dir / (tablePath.stem().string() + ".directb2s"), ec))
      {
         ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.f, 0.75f, 0.3f, 1.f));
         ImGui::TextWrapped("No backglass videos (folder \"pupvideos\") or image (\".directb2s\" file) next to this table: the backglass stays empty. Keep them in the same folder as the table.");
         ImGui::PopStyleColor();
      }
   }

   if (Group("5. Score display (optional)"))
   {
      AreaControls("score", ss.score, "Show the score display", ss.band);
      ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
      ImGui::TextWrapped("Only for tables that send a score display (DMD or alphanumeric). Tables that draw the score on the playfield leave it empty.");
      ImGui::PopStyleColor();
   }

   if (Group("6. Colors"))
   {
      SliderPct("Brightness", &ss.brightness, 20.f, 200.f);
      if (ImGui::IsItemHovered())
         ImGui::SetTooltip("VPX camera exposure: seen in the preview, in the color sample and in the 2D export.");
      SliderPct("Contrast", &ss.contrast, 50.f, 200.f);
      SliderPct("Saturation", &ss.saturation, 0.f, 200.f);
      ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
      ImGui::TextWrapped("The color sample on the right shows all three at once, exactly as the 2D export makes them. The VPX preview shows the brightness only (VPX has no contrast or saturation setting).");
      ImGui::PopStyleColor();
      ImGui::BeginDisabled(!canRunPanel);
      if (ImGui::Button(ICON_LC_REFRESH_CW " Remake the color sample"))
         s_panelRequest = "campione";
      ImGui::EndDisabled();
      if (ImGui::IsItemHovered())
         ImGui::SetTooltip("A quick bake of the table (a few seconds), kept apart from the real bake.\nUseful after changing the table or the framing.");
   }
   ImGui::EndChild();

   ImGui::SameLine();
   ImGui::BeginChild("always", ImVec2(0.f, 0.f), ImGuiChildFlags_None);
   const float availH = ImGui::GetContentRegionAvail().y;
   ImGui::SeparatorText("Layout");
   DrawLayout(ss, rightW - 10.f, std::max(120.f, availH * 0.40f));
   ImGui::SeparatorText("Colors");
   ColorSample(tablePath, ss, rightW - 10.f, std::max(80.f, availH * 0.25f));

   ImGui::Separator();
   const bool canRun = !s_running && s_pending.empty();
   ImGui::BeginDisabled(!canRun);
   if (ImGui::Button(ICON_LC_PLAY " Preview in VPX (play)", ImVec2(-FLT_MIN, 0.f)))
      s_panelRequest = "anteprima";
   ImGui::EndDisabled();
   if (ImGui::IsItemHovered())
      ImGui::SetTooltip("Opens the table in a separate window with these settings (saved or not).\nClose it with Esc, then Quit.");

   const bool unsaved = !SameSetup(ss, s_saved);
   ImGui::BeginDisabled(!unsaved);
   if (ImGui::Button(ICON_LC_SAVE " Save preferences", ImVec2(-FLT_MIN, 0.f)))
   {
      SaveScreen(tablePath, ss);
      s_saved = ss;
   }
   ImGui::EndDisabled();
   if (unsaved)
      ImGui::TextColored(ImVec4(1.f, 0.75f, 0.3f, 1.f), "Changes not saved");
   else
      ImGui::TextDisabled("Saved (kept when the editor closes)");
   ImGui::BeginDisabled(!canRunPanel);
   if (ImGui::Button(ICON_LC_UNDO_2 " Reset to standard front 2D...", ImVec2(-FLT_MIN, 0.f)))
      ImGui::OpenPopup("Reset the view?");
   ImGui::EndDisabled();
   if (ImGui::BeginPopupModal("Reset the view?", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
   {
      ImGui::TextUnformatted("All the view settings go back to the standard front 2D view:\nno tilt, no stretch, neutral colors, the whole table fitted to the screen,\nbackglass top center. The screen (device) is kept.\n\nThe table, its parts and the baked files are not changed.");
      if (ImGui::Button("Reset", ImVec2(120.f, 0.f)))
      {
         ss = StandardSetup(ss);
         s_saveAfterFit = true; // saved once the fit is done
         autoFit = true;
         ImGui::CloseCurrentPopup();
      }
      ImGui::SameLine();
      if (ImGui::Button("Cancel", ImVec2(120.f, 0.f)))
         ImGui::CloseCurrentPopup();
      ImGui::EndPopup();
   }
   ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
   ImGui::TextWrapped("The bake steps (Export 2D menu) use the saved preferences.");
   ImGui::PopStyleColor();
   {
      std::lock_guard lock(s_mutex);
      if (!s_status.empty())
         ImGui::TextDisabled("%s", s_status.c_str());
   }
   ImGui::EndChild();

   if (autoFit && canRunPanel)
      s_panelRequest = "misura";
   else if (!s_sampleAsked && canRunPanel)
   {
      // No color sample yet for this table: a quick bake of the static table (a few seconds), apart from the real bake
      s_sampleAsked = true;
      std::error_code e1, e2;
      if (!std::filesystem::exists(WorkFolder(tablePath) / "fondo.json", e1) && !std::filesystem::exists(SampleFolder(tablePath) / "fondo.json", e2))
         s_panelRequest = "campione";
   }
   ImGui::End();
}

static void Launch(const std::filesystem::path& tablePath, const string& step)
{
   const std::filesystem::path work = WorkFolder(tablePath);
   const std::filesystem::path root = g_app->m_fileLocator.GetAppPath(FileLocator::AppSubFolder::Root);
   std::filesystem::path exe = root / "VPinballX_BGFX";
   std::error_code ec;
#ifdef __linux__
   if (const std::filesystem::path self = std::filesystem::read_symlink("/proc/self/exe", ec); !ec)
      exe = self;
#endif
   const std::filesystem::path prefs = root / "export2d";
   std::filesystem::create_directories(work, ec);
   const std::filesystem::path log = work / ("vpx_" + step + ".log");
   const bool preview = step == "anteprima";
   const ScreenSetup setup = SetupForStep(tablePath, step);
   const std::filesystem::path profile = WriteProfile(tablePath, setup, prefs / "cabinet.ini", preview);
   if (step == "misura")
   {
      std::error_code ec2;
      std::filesystem::remove(work / "misura.json", ec2);
   }
   string fitEnv;
   if (step == "misura")
   {
      std::ostringstream o;
      o << "VPX_EXPORT2D_FASCIA=" << setup.band << " ";
      fitEnv = o.str();
   }
   // Color sample: the static table step, baked in its own folder (the real bake is not touched)
   const bool sample = step == "campione";
   if (sample)
      std::filesystem::create_directories(work / "campione", ec);
   const string env = preview ? ""s
      : fitEnv + "VPX_EXPORT2D=" + Quote(sample ? work / "campione" : work) + " VPX_EXPORT2D_PASSO=" + (sample ? "fondo"s : step) + " timeout 1800 ";
   const string cmd = "cd " + Quote(exe.parent_path()) + " && " + env + Quote(exe) + " -PrefPath "
      + Quote(prefs) + "/ -Ini " + Quote(profile) + " -Play " + Quote(tablePath) + " > " + Quote(log) + " 2>&1";
   s_running = true;
   {
      std::lock_guard lock(s_mutex);
      s_status = "Running: " + StepLabel(step) + "...";
   }
   PLOGI << "Export 2D menu: " << cmd;
   std::thread([cmd, work, log, step, tablePath]()
      {
         (void)std::system(cmd.c_str());
         std::ifstream f(log);
         const string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
         string res;
         if (step == "esporta")
         {
            if (text.find("final 2D folder written") != string::npos)
               res = "Exported to " + tablePath.stem().string() + "_2d";
            else
            {
               res = "Error, see " + PathToUTF8(log.filename());
               try
               {
                  std::ifstream cf(work / "controllo.json");
                  const nlohmann::json c = nlohmann::json::parse(cf);
                  if (!c.value("ok", false))
                  {
                     res = "To redo:";
                     for (const auto& p : c["da_rifare"])
                        res += " " + StepLabel(p.get<string>()) + ",";
                     res.pop_back();
                  }
               }
               catch (const std::exception&) { }
            }
         }
         else if (step == "anteprima")
            res = "Preview closed";
         else if (step == "campione")
            res = text.find("asset register updated") != string::npos ? "Color sample ready"s : "Color sample failed, see " + PathToUTF8(log.filename());
         else if (step == "misura")
         {
            res = std::filesystem::exists(work / "misura.json") ? "Table fitted to the screen" : "Error while fitting, see " + PathToUTF8(log.filename());
            s_measureDone = true;
         }
         else
            res = text.find("asset register updated") != string::npos ? "Done: " + StepLabel(step) : "Error, see " + PathToUTF8(log.filename());
         {
            std::lock_guard lock(s_mutex);
            s_status = res;
         }
         s_running = false;
      }).detach();
}
}

namespace VPX::EditorUI
{

namespace
{
   constexpr float StatusBarHeight = 28.f; // Bottom status bar, in pixels at 100% DPI
}

// Chevron pointing down (open) or right (closed), drawn with lines
void EditorChrome::DrawChevron(ImDrawList *drawList, const ImVec2 &c, const ChevronDir dir, const float size, const ImU32 color)
{
   const float thickness = max(1.f, ImGui::GetFontSize() * 0.09f);
   const float h = size * 0.5f;
   if (dir == ChevronDir::Down)
   {
      drawList->AddLine(ImVec2(c.x - size, c.y - h), ImVec2(c.x, c.y + h), color, thickness);
      drawList->AddLine(ImVec2(c.x, c.y + h), ImVec2(c.x + size, c.y - h), color, thickness);
   }
   else
   {
      drawList->AddLine(ImVec2(c.x - h, c.y - size), ImVec2(c.x + h, c.y), color, thickness);
      drawList->AddLine(ImVec2(c.x + h, c.y), ImVec2(c.x - h, c.y + size), color, thickness);
   }
}

void EditorChrome::Render(bool showFullUI)
{
   // Gives some transparency when positioning camera to better view camera view bounds
   // TODO for some reasons, this breaks the modal background behavior
   //SetupImGuiStyle(m_editor.m_selection.GetType() == Selection::S_CAMERA ? 0.3f : 1.0f);

   m_menuBarHeight = 0.0f;
   m_statusBarHeight = showFullUI ? StatusBarHeight * m_editor.m_liveUI.GetDPI() : 0.f;

   if (!showFullUI)
      return;

   RenderMenuBar();
   RenderPreferences();
   if (!m_editor.IsInspectMode())
   {
      PinTable* const table = m_editor.m_table->m_liveBaseTable ? m_editor.m_table->m_liveBaseTable : m_editor.m_table;
      Export2DMenu::RenderScreenPanel(table);
      if (!Export2DMenu::s_panelRequest.empty() && !Export2DMenu::s_running && Export2DMenu::s_pending.empty())
      {
         m_editor.SaveTable(); // the step reads the saved file
         Export2DMenu::s_pending = Export2DMenu::s_panelRequest;
         Export2DMenu::s_panelRequest.clear();
      }
   }
}

void EditorChrome::RenderMenuBar()
{
   EditorUI &editor = m_editor;
   // Grow the bar beyond the line height so the icon glyphs (whose ink overshoots it) fit with
   // a margin, then drop the item row so labels and icons sit vertically centered in the bar
   const ImVec4 xInk = TextInkBounds(ICON_LC_X);
   const float barExtraY = ImMax(0.f, (xInk.w - xInk.y - ImGui::GetFontSize()) * 0.5f) + ImGui::GetStyle().FramePadding.y;
   ImGui::PushStyleVarY(ImGuiStyleVar_FramePadding, ImGui::GetStyle().FramePadding.y + barExtraY);
   const bool barOpen = ImGui::BeginMainMenuBar();
   ImGui::PopStyleVar();
   if (barOpen)
   {
      ImGui::SetCursorPosY(ImGui::GetCursorPosY() + barExtraY);
      // Menu rows are only the text line height, and the icon glyphs slightly overshoot it: give the
      // rows the extra room the icon ink needs (the pushed spacing applies to the spawned popup windows too)
      const ImVec4 iconInk = TextInkBounds(ICON_LC_SAVE);
      ImGui::PushStyleVarY(ImGuiStyleVar_ItemSpacing, ImGui::GetStyle().ItemSpacing.y + ImMax(0.f, iconInk.w - iconInk.y - ImGui::GetFontSize()) + 2.f * editor.m_liveUI.GetDPI());
      if (!editor.IsInspectMode() && ImGui::BeginMenu("File"))
      {
         if (ImGui::BeginMenu(ICON_LC_FILE_PLUS " New"))
         {
            if (ImGui::MenuItem("New Table", "Ctrl+N"))
               editor.NewTable(EditorUI::NewTableTemplate::Blank);
            if (ImGui::MenuItem("Completely Blank Table"))
               editor.NewTable(EditorUI::NewTableTemplate::Stripped);
            if (ImGui::MenuItem("Full Example Table"))
               editor.NewTable(EditorUI::NewTableTemplate::Example);
            if (ImGui::MenuItem("Light Sequence Demo Table"))
               editor.NewTable(EditorUI::NewTableTemplate::LightSeq);
            ImGui::EndMenu();
         }
         if (ImGui::MenuItem(ICON_LC_FOLDER_OPEN " Open...", "Ctrl+O"))
            editor.LoadTable();
         if (ImGui::MenuItem(ICON_LC_FOLDER " Open Pack Folder...", "Ctrl+Shift+O"))
            editor.LoadTableFolder();
         const auto &recentTables = editor.GetRecentTables();
         if (ImGui::BeginMenu(ICON_LC_TIMER " Open Recent...", !recentTables.empty()))
         {
            for (size_t i = 0; i < recentTables.size(); i++)
            {
               ImGui::PushID(static_cast<int>(i));
               if (ImGui::MenuItem(PathToUTF8(recentTables[i]).c_str()))
                  editor.LoadTable(recentTables[i]);
               ImGui::PopID();
            }
            ImGui::EndMenu();
         }
         if (ImGui::MenuItem(ICON_LC_SAVE " Save", "Ctrl+S"))
            editor.SaveTable();
         if (ImGui::MenuItem(ICON_LC_DISC " Save As..."))
            editor.SaveTableAs();
         if (ImGui::MenuItem(ICON_LC_FOLDER " Save As Pack Folder..."))
            editor.SaveTableAsPackFolder();
         ImGui::Separator();
         if (ImGui::MenuItem(ICON_LC_UPLOAD " Export Selection to a VPZ Pack...", nullptr, false, editor.CanExportPartSelection()))
            editor.ExportPartSelection();
         ImGui::Separator();
         if (ImGui::MenuItem(ICON_LC_PLAY " Play", "F5", false, !editor.m_table->IsLocked()))
            editor.PlayTest();
#ifdef ENABLE_XR
         if (ImGui::MenuItem(ICON_LC_RECTANGLE_GOGGLES " Play in VR", "Shift+F5", false, !editor.m_table->IsLocked()))
            editor.PlayTestVR();
#endif
         ImGui::Separator();
         if (ImGui::MenuItem(ICON_LC_X " Quit"))
            editor.RequestClose(Player::CS_CLOSE_APP);
         ImGui::EndMenu();
      }
      if (!editor.IsInspectMode() && ImGui::BeginMenu("Edit"))
      {
         // Blender style: the menu names the step ("Undo Move: Part1"), cut at 40 characters
         const auto stepTitle = [](const char *verb, const string &step)
         {
            size_t n = 37; // Cut on a code point boundary
            if (step.size() > 40)
               while (n > 0 && (static_cast<unsigned char>(step[n]) & 0xC0) == 0x80)
                  --n;
            return step.empty() ? string(verb) : string(verb) + ' ' + (step.size() > 40 ? step.substr(0, n) + "..." : step);
         };
         if (ImGui::MenuItem((ICON_LC_UNDO_2 " " + stepTitle("Undo", editor.CanUndo() && editor.m_undo.UndoCount() > 0 ? editor.m_undo.UndoLabel(0) : string()) + "###EditUndo").c_str(),
                "Ctrl+Z", false, editor.CanUndo()))
            editor.UndoSteps(1);
         if (ImGui::MenuItem(
                (ICON_LC_SKIP_FORWARD " " + stepTitle("Redo", editor.CanRedo() && editor.m_undo.RedoCount() > 0 ? editor.m_undo.RedoLabel(0) : string()) + "###EditRedo").c_str(),
                "Ctrl+Shift+Z", false, editor.CanRedo()))
            editor.RedoSteps(1);
         const bool canHistory = editor.m_table->m_liveBaseTable == nullptr && (editor.m_undo.HasUndo() || editor.m_undo.HasRedo());
         if (ImGui::BeginMenu(ICON_LC_LIST " Undo History", canHistory))
         {
            // Steps that can be redone, dimmed, the furthest first: picking one redoes that many steps
            // (the ids are keyed since steps often share the same label)
            ImGui::PushStyleColor(ImGuiCol_Text, EditorTheme::V(EditorTheme::TextDim));
            for (size_t i = editor.m_undo.RedoCount(); i-- > 0;)
            {
               ImGui::PushID(static_cast<int>(i) + 1000);
               if (ImGui::MenuItem(editor.m_undo.RedoLabel(i).c_str()))
                  editor.RedoSteps(i + 1);
               ImGui::PopID();
            }
            ImGui::PopStyleColor();
            // Done steps, the newest first: the top one is the current state (marked, grayed out)
            for (size_t i = 0; i < editor.m_undo.UndoCount(); ++i)
            {
               ImGui::PushID(static_cast<int>(i));
               if (ImGui::MenuItem(editor.m_undo.UndoLabel(i).c_str(), nullptr, i == 0, i != 0))
                  editor.UndoSteps(i);
               ImGui::PopID();
            }
            if (ImGui::MenuItem("Original", nullptr, editor.m_undo.UndoCount() == 0, editor.m_undo.UndoCount() > 0))
               editor.UndoSteps(editor.m_undo.UndoCount());
            ImGui::EndMenu();
         }
         if (ImGui::MenuItem(ICON_LC_REFRESH_CW " Adjust Last Operation...", "F9", false, editor.m_lastOp.type != EditorUI::LastOperation::Type::None))
         {
            editor.m_adjustPopupOpen = true;
            editor.m_adjustPopupJustOpened = true;
            editor.m_adjustPopupPos = ImGui::GetMousePos();
         }
         ImGui::Separator();
         // Selection actions of the Esc, Ctrl+C / Ctrl+V and Del shortcuts (the add part picker itself opens in the viewport pane)
         ImGui::BeginDisabled(editor.m_table->IsLocked());
         const bool canCopy
            = editor.m_pointEditPart ? (editor.m_pointEditCenter ? editor.m_centerSelected : editor.m_pointSel.size() == 1) : (editor.m_selection.GetType() == Selection::S_EDITABLE);
         if (ImGui::MenuItem(ICON_LC_COPY " Copy", "Ctrl+C", false, canCopy))
            editor.CopySelection();
         const bool canPaste = editor.m_pointEditPart
            ? (editor.m_pointEditCenter ? editor.m_centerSelected && VPX::EditorClipboard::HasPoint() : editor.m_pointSel.size() == 1 && VPX::EditorClipboard::HasPoint())
            : VPX::EditorClipboard::HasParts();
         if (ImGui::MenuItem(ICON_LC_CLIPBOARD_PASTE " Paste", "Ctrl+V", false, canPaste))
         {
            const ImVec2 center = editor.GetViewportContentCenter();
            editor.PasteSelection(&center);
         }
         if (ImGui::MenuItem(ICON_LC_TRASH_2 " Delete", "Del", false, editor.m_selection.GetType() == Selection::S_EDITABLE))
            editor.DeleteSelection();
         if (ImGui::MenuItem(ICON_LC_PLUS " Add Part...", "Shift+A", false, editor.m_pointEditPart == nullptr))
            editor.RequestAddPartPopup(editor.GetViewportContentCenter());
         ImGui::EndDisabled();
         ImGui::Separator();
         const bool canSelect = !editor.m_table->IsLocked() && editor.m_fileOp == nullptr;
         if (ImGui::MenuItem(ICON_LC_MOUSE_POINTER_2 " Select All", "A", false, canSelect))
            editor.SelectAllParts();
         if (ImGui::MenuItem(ICON_LC_X " Deselect", "Alt+A", false, canSelect && editor.m_selection.GetType() != Selection::S_NONE))
            editor.ClearSelection();
         if (ImGui::MenuItem(ICON_LC_LIST_FILTER " Invert Selection", "Ctrl+I", false, canSelect))
            editor.InvertSelection();
         ImGui::Separator();
         if (ImGui::MenuItem(ICON_LC_MAGNET " Snapping", "Shift+Tab", editor.m_snapEnabled))
            editor.ToggleSnapping();
         if (ImGui::BeginMenu(ICON_LC_MAGNET " Snap Options"))
         {
            Settings &settings = g_settingsService.GetAppSettings();
            if (ImGui::MenuItem("Target: Increment", nullptr, editor.m_snapTarget == 0))
            {
               editor.m_snapTarget = 0;
               settings.SetEditor_SnapTarget(0, false);
            }
            if (ImGui::MenuItem("Target: Points", nullptr, editor.m_snapTarget == 1))
            {
               editor.m_snapTarget = 1;
               settings.SetEditor_SnapTarget(1, false);
            }
            ImGui::Separator();
            if (ImGui::DragFloat("Move Increment", &editor.m_snapMove, 0.1f, 0.01f, 1000.f, "%.2f vpu"))
               settings.SetEditor_SnapMove(editor.m_snapMove, false);
            if (ImGui::DragFloat("Rotate Increment", &editor.m_snapRotate, 0.5f, 0.1f, 180.f, "%.1f deg"))
               settings.SetEditor_SnapRotate(editor.m_snapRotate, false);
            if (ImGui::DragFloat("Scale Increment", &editor.m_snapScale, 0.005f, 0.001f, 10.f, "%.3f"))
               settings.SetEditor_SnapScale(editor.m_snapScale, false);
            ImGui::Separator();
            if (ImGui::MenuItem("Affect Moves", nullptr, editor.m_snapAffectMove))
            {
               editor.m_snapAffectMove = !editor.m_snapAffectMove;
               settings.SetEditor_SnapAffectMove(editor.m_snapAffectMove, false);
            }
            if (ImGui::MenuItem("Affect Rotations", nullptr, editor.m_snapAffectRotate))
            {
               editor.m_snapAffectRotate = !editor.m_snapAffectRotate;
               settings.SetEditor_SnapAffectRotate(editor.m_snapAffectRotate, false);
            }
            if (ImGui::MenuItem("Affect Scales", nullptr, editor.m_snapAffectScale))
            {
               editor.m_snapAffectScale = !editor.m_snapAffectScale;
               settings.SetEditor_SnapAffectScale(editor.m_snapAffectScale, false);
            }
            ImGui::EndMenu();
         }
         ImGui::Separator();
         if (ImGui::BeginMenu(ICON_LC_RULER " Units"))
         {
            Settings &settings = g_settingsService.GetAppSettings();
            if (ImGui::RadioButton("VP Units", editor.m_units == EditorUI::Units::VPX))
               editor.m_units = EditorUI::Units::VPX;
            if (ImGui::RadioButton("Metric", editor.m_units == EditorUI::Units::Metric))
               editor.m_units = EditorUI::Units::Metric;
            if (ImGui::RadioButton("Imperial", editor.m_units == EditorUI::Units::Imperial))
               editor.m_units = EditorUI::Units::Imperial;
            if (static_cast<int>(editor.m_units) != settings.GetLiveEditor_Units())
               settings.SetLiveEditor_Units(static_cast<int>(editor.m_units), false);
            ImGui::EndMenu();
         }
         ImGui::Separator();
         if (ImGui::MenuItem(ICON_LC_SLIDERS_HORIZONTAL " Preferences..."))
            OpenPreferences();
         ImGui::EndMenu();
      }
      if (!editor.IsInspectMode() && ImGui::BeginMenu("Object"))
      {
         // Object menu: actions on the selection (the G/R/S items arm the transform op of the pane under the mouse, like their keys)
         ViewportPane *const vp = editor.GetTargetViewport();
         const bool canTransform = vp != nullptr && editor.m_selection.GetType() == Selection::S_EDITABLE
            && (editor.m_selection.GetPart() == nullptr || !editor.m_selection.GetPart()->GetEditable()->IsUILocked());
         if (ImGui::MenuItem(ICON_LC_COPY " Duplicate", "Shift+D", false, editor.CanDuplicate()))
            editor.DuplicateSelection();
         if (ImGui::MenuItem(ICON_LC_TRASH_2 " Delete", "Del", false, editor.m_selection.GetType() == Selection::S_EDITABLE))
            editor.DeleteSelection();
         if (ImGui::MenuItem(ICON_LC_PLUS " Add Part...", "Shift+A", false, !editor.m_table->IsLocked() && editor.m_pointEditPart == nullptr))
            editor.RequestAddPartPopup(editor.GetViewportContentCenter());
         ImGui::Separator();
         if (ImGui::MenuItem(ICON_LC_MOVE_3D " Move", "G", vp != nullptr && vp->m_gizmoOperation == ImGuizmo::TRANSLATE, canTransform))
            vp->BeginTransformOp(ImGuizmo::TRANSLATE);
         if (ImGui::MenuItem(ICON_LC_ROTATE_3D " Rotate", "R", vp != nullptr && vp->m_gizmoOperation == ImGuizmo::ROTATE, canTransform))
            vp->BeginTransformOp(ImGuizmo::ROTATE);
         if (ImGui::MenuItem(ICON_LC_SCALE_3D " Scale", "S", vp != nullptr && vp->m_gizmoOperation == ImGuizmo::SCALE, canTransform))
            vp->BeginTransformOp(ImGuizmo::SCALE);
         ImGui::Separator();
         if (ImGui::MenuItem(ICON_LC_LAYERS " New Collection from Selection", nullptr, false, editor.m_selection.GetType() == Selection::S_EDITABLE))
            editor.CreateCollection(true);
         if (ImGui::MenuItem(ICON_LC_MOUSE_POINTER_2 " Edit Points", "Tab", false, editor.CanEnterPointEdit()))
            editor.EnterPointEditMode();
         if (editor.m_pointEditPart != nullptr)
            CurveEditOp::RenderMenuItems(editor, true); // Point edit mode tools (bevel,...), labels aligned with the icon'd items
         ImGui::Separator();
         if (ImGui::BeginMenu(ICON_LC_CIRCLE_DOT " Set Origin"))
         {
            const bool canSetOrigin = SetOriginOp::CanApply(editor);
            if (ImGui::MenuItem("Origin to Geometry", nullptr, false, canSetOrigin))
               SetOriginOp::Apply(editor, SetOriginOp::Mode::Geometry);
            if (ImGui::MenuItem("Origin to Geometry Bottom", nullptr, false, canSetOrigin))
               SetOriginOp::Apply(editor, SetOriginOp::Mode::GeometryBottom);
            if (ImGui::MenuItem("Origin to Scene Origin", nullptr, false, canSetOrigin))
               SetOriginOp::Apply(editor, SetOriginOp::Mode::Scene);
            ImGui::EndMenu();
         }
         ImGui::EndMenu();
      }
      if (!editor.IsInspectMode() && ImGui::BeginMenu("Tools"))
      {
         if (ImGui::BeginMenu(ICON_LC_LIGHTBULB " Light States"))
         {
            // The editor does not run the table script (which usually sets the lamp states): set the light state of the table or of a collection here
            // (same update as the State property: persisted value + emitted intensity + live play state)
            const auto setStates = [](const vector<IEditable *> &parts, const float state)
            {
               for (IEditable *const part : parts)
                  if (part->GetItemType() == eItemLight && !part->IsUILocked())
                  {
                     Light *const light = static_cast<Light *>(part);
                     light->m_d.m_state = state;
                     light->m_currentIntensity = light->m_d.m_intensity * light->m_d.m_intensity_scale * light->m_d.m_state;
                     light->m_currentFilamentTemperature = bulb_emission_to_filament_temperature(state);
                     light->setInPlayState(state > 1.f ? (float)LightStateBlinking : state);
                  }
            };
            const float states[] = { 0.f, 0.706f, 1.f };
            const char *stateNames[] = { "Off", "0.706 (lamp top)", "On" };
            if (ImGui::BeginMenu("All Lights"))
            {
               for (int i = 0; i < 3; i++)
                  if (ImGui::MenuItem(stateNames[i]))
                     setStates(editor.m_table->GetParts(), states[i]);
               ImGui::EndMenu();
            }
            for (auto *const collection : editor.m_table->GetCollections())
            {
               bool hasLight = false;
               for (const IEditable *const part : collection->GetParts())
                  hasLight |= part->GetItemType() == eItemLight;
               if (hasLight && ImGui::BeginMenu(collection->m_name.c_str()))
               {
                  for (int i = 0; i < 3; i++)
                     if (ImGui::MenuItem(stateNames[i]))
                        setStates(collection->GetParts(), states[i]);
                  ImGui::EndMenu();
               }
            }
            ImGui::EndMenu();
         }
         ImGui::Separator();
         if (ImGui::MenuItem(ICON_LC_SEARCH " Audit & Fix..."))
            editor.m_auditDialog.Show();
         if (ImGui::MenuItem(ICON_LC_EYE " Inspect Renderer..."))
            editor.m_inspectionModal.Show();
         ImGui::EndMenu();
      }
      if (!editor.IsInspectMode() && ImGui::BeginMenu("Export 2D"))
      {
         PinTable* const table = editor.m_table->m_liveBaseTable ? editor.m_table->m_liveBaseTable : editor.m_table;
         const bool canRun = !Export2DMenu::s_running && Export2DMenu::s_pending.empty() && !table->m_filename.empty();
         if (ImGui::MenuItem(ICON_LC_MONITOR " Screen && Framing...", nullptr, Export2DMenu::s_showScreen, !table->m_filename.empty()))
            Export2DMenu::s_showScreen = true;
         ImGui::Separator();
         static const char* const steps[][2] = { { "fondo", "Bake static table" }, { "palette", "Bake flippers" }, { "luci", "Bake lights" },
            { "pezzi", "Bake moving parts" }, { "palla", "Bake ball" }, { "tutti", "Bake all steps" }, { "esporta", "Check && Export 2D" } };
         for (const auto& st : steps)
         {
            if (string(st[0]) == "tutti" || string(st[0]) == "esporta")
               ImGui::Separator();
            if (ImGui::MenuItem(st[1], nullptr, false, canRun))
            {
               editor.SaveTable(); // the steps read the saved file
               Export2DMenu::s_pending = st[0];
            }
         }
         ImGui::Separator();
         {
            std::lock_guard lock(Export2DMenu::s_mutex);
            ImGui::TextDisabled("%s", table->m_filename.empty() ? "Save the table first" : Export2DMenu::s_status.empty() ? "Steps can be redone one by one" : Export2DMenu::s_status.c_str());
         }
         ImGui::EndMenu();
      }
      if (!Export2DMenu::s_pending.empty() && !editor.IsSaveInProgress())
      {
         PinTable* const table = editor.m_table->m_liveBaseTable ? editor.m_table->m_liveBaseTable : editor.m_table;
         Export2DMenu::Launch(table->m_filename, Export2DMenu::s_pending);
         Export2DMenu::s_pending.clear();
      }
      if (ImGui::BeginMenu("View"))
      {
         // View actions apply to the edit viewport's camera (the bound pane's own camera definition)
         ViewportPane *const vp = editor.GetTargetViewport();
         const auto viewItem = [vp](const char *label, const char *keys, const ViewportPane::PredefinedView view)
         {
            if (ImGui::MenuItem(label, keys, vp != nullptr && vp->m_viewType == ViewMode::EditorCam && vp->m_predefinedView == view, vp != nullptr))
               vp->AnimateViewTo(view);
         };
         viewItem("Top", "Numpad 7", ViewportPane::PredefinedView::Top);
         viewItem("Bottom", "Ctrl+Numpad 7", ViewportPane::PredefinedView::Bottom);
         viewItem("Front", "Numpad 1", ViewportPane::PredefinedView::Front);
         viewItem("Back", "Ctrl+Numpad 1", ViewportPane::PredefinedView::Back);
         viewItem("Left", "Numpad 3", ViewportPane::PredefinedView::Left);
         viewItem("Right", "Ctrl+Numpad 3", ViewportPane::PredefinedView::Right);
         ImGui::Separator();
         if (ImGui::MenuItem(ICON_LC_VIDEO " Perspective / " ICON_LC_VIDEO_OFF " Orthographic", "Numpad 5", false, vp != nullptr))
         {
            vp->SetPerspectiveCam(!vp->m_perspectiveCam);
         }
         if (ImGui::MenuItem(ICON_LC_LOCK " Lock Orbit", "Numpad /", vp != nullptr && vp->m_orbitLock, vp != nullptr))
            vp->m_orbitLock = !vp->m_orbitLock;
         ImGui::Separator();
         if (ImGui::BeginMenu(ICON_LC_LENS " Shading"))
         {
            const auto shadeItem = [vp](const char *label, const Renderer::ShadeMode mode)
            {
               if (ImGui::MenuItem(label, nullptr, vp != nullptr && vp->m_shadeMode == mode) && vp != nullptr)
                  vp->m_shadeMode = mode;
            };
            shadeItem(ICON_LC_GLOBE " Wireframe", Renderer::ShadeMode::NoDepthWireframe);
            shadeItem(ICON_LC_CIRCLE " Solid", Renderer::ShadeMode::Wireframe);
            shadeItem(ICON_LC_LENS " Rendered", Renderer::ShadeMode::Default);
            ImGui::EndMenu();
         }
         ImGui::Separator();
         if (ImGui::MenuItem(ICON_LC_VIDEO " Frame Selected", "Numpad .", false, vp != nullptr && editor.CanFrameSelection()))
            vp->FrameSelection();
         if (ImGui::MenuItem(ICON_LC_GLOBE " Frame All", "Home", false, vp != nullptr))
            vp->FrameAll();
         if (ImGui::MenuItem(ICON_LC_SQUARE " Toggle Maximize Area", "Ctrl+Space"))
            editor.ToggleMaximizeArea();
         if (ImGui::MenuItem(ICON_LC_LAYERS " Tool Shelf", "T", vp != nullptr && vp->IsToolShelfShown(), vp != nullptr))
            vp->ToggleToolShelf();
         if (ImGui::MenuItem(ICON_LC_SLIDERS_HORIZONTAL " Sidebar", "N", vp != nullptr && vp->IsSidebarShown(), vp != nullptr))
            vp->ToggleSidebar();
         ImGui::Separator();
         if (ImGui::MenuItem(ICON_LC_REFRESH_CW " Reset Layouts", nullptr, false, !editor.m_table->IsLocked()))
            editor.ResetAreaLayouts();
         ImGui::EndMenu();
      }
      if (editor.IsInspectMode() && !editor.m_table->IsLocked() && ImGui::BeginMenu("Debug"))
      {
         if (ImGui::MenuItem(ICON_LC_CODE_XML " Open debugger"))
            editor.m_player->m_showDebugger = true;
         if (ImGui::MenuItem(ICON_LC_EYE " Renderer Inspection"))
            editor.m_inspectionModal.Show();
         if (ImGui::MenuItem(editor.m_player->IsPlaying() ? ICON_LC_PAUSE " Pause" : ICON_LC_PLAY " Play"))
            editor.m_player->SetPlayState(!editor.m_player->IsPlaying());
         if (ImGui::MenuItem(ICON_LC_SKIP_FORWARD " Step", nullptr, false, !editor.m_player->IsPlaying()))
            editor.m_player->m_step = true;
         ImGui::EndMenu();
      }
      ImGui::Separator();

      // Layout selection as buttons after the menus (Blender workspaces)
      ImGui::BeginDisabled(editor.m_table->IsLocked());
      static const char *const layoutNames[] = { "Layout", "Library", "Scripting", "Backdrop", "Blueprint" };
      for (int i = 0; i < 5; ++i)
      {
         const char *const label = layoutNames[i];
         const bool active = (editor.m_activeLayoutIndex == i);
         if (active)
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
         if (ImGui::Button(label))
            editor.SetAreaLayoutIndex(i);
         if (active)
            ImGui::PopStyleColor();
         ImGui::SameLine();
      }
      ImGui::EndDisabled();
      float buttonWidth = 0.f;
      if (editor.IsInspectMode())
         buttonWidth += IconButtonInkSize(ICON_LC_REPLY).x;
      buttonWidth += IconButtonInkSize(ICON_LC_X).x;
      // Play buttons, centered in the free space left between the layout buttons and the close buttons
      const float playWidth = IconButtonInkSize(ICON_LC_PLAY).x;
#ifdef ENABLE_XR
      const float playVRWidth = IconButtonInkSize(ICON_LC_RECTANGLE_GOGGLES).x + ImGui::GetStyle().ItemSpacing.x;
#else
      const float playVRWidth = 0.f;
#endif
      const float freeWidth = ImGui::GetContentRegionAvail().x - buttonWidth;
      if (freeWidth > playWidth + playVRWidth)
      {
         ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (freeWidth - playWidth - playVRWidth) * 0.5f);
         ImGui::BeginDisabled(editor.m_table->IsLocked());
         if (BarIconButtonInk(ICON_LC_PLAY, "##PlayTest"))
            editor.PlayTest();
         if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Play test (F5)");
#ifdef ENABLE_XR
         ImGui::SameLine();
         if (BarIconButtonInk(ICON_LC_RECTANGLE_GOGGLES, "##PlayTestVR"))
            editor.PlayTestVR();
         if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Play test in VR (Shift+F5)");
#endif
         ImGui::EndDisabled();
         ImGui::SameLine();
      }
      ImVec2 padding = ImGui::GetCursorScreenPos();
      padding.x += ImGui::GetContentRegionAvail().x - buttonWidth;
      ImGui::SetCursorScreenPos(padding);
      if (editor.IsInspectMode())
      {
         if (BarIconButtonInk(ICON_LC_REPLY, "##BackToPlayer")) // ICON_LC_SQUARE
            editor.Close();
         if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Get back to player");
      }
      if (BarIconButtonInk(ICON_LC_X, "##CloseEditor"))
         editor.RequestClose(editor.IsInspectMode() ? Player::CS_STOP_PLAY : Player::CS_CLOSE_APP);
      if (ImGui::IsItemHovered())
         ImGui::SetTooltip("Close editor");
      m_menuBarHeight = ImGui::GetWindowSize().y;
      ImGui::PopStyleVar();
      ImGui::EndMainMenuBar();
   }
}


void EditorChrome::RenderPreferences()
{
   if (!m_preferencesOpen)
      return;
   EditorUI &editor = m_editor;
   const float dpi = editor.m_liveUI.GetDPI();
   ImGui::SetNextWindowSize(ImVec2(560.f * dpi, 420.f * dpi), ImGuiCond_Appearing);
   if (ImGui::Begin("Preferences", &m_preferencesOpen, ImGuiWindowFlags_NoSavedSettings))
   {
      static const char *pageNames[] = { "Navigation" }; // Page rail entries, matching the content switch below
      if (ImGui::BeginChild("##PrefRail", ImVec2(140.f * dpi, 0.f), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX))
      {
         for (int i = 0; i < IM_ARRAYSIZE(pageNames); ++i)
            if (ImGui::Selectable(pageNames[i], m_preferencesPage == i))
               m_preferencesPage = i;
      }
      ImGui::EndChild();
      ImGui::SameLine();
      if (ImGui::BeginChild("##PrefContent"))
      {
         switch (m_preferencesPage)
         {
         case 0: // Navigation
         {
            Settings &settings = g_settingsService.GetAppSettings();
            ImGui::SeparatorText("Orbit && Zoom");
            if (ImGui::Checkbox("Orbit Around Selection", &editor.m_navOrbitSelection))
               settings.SetEditor_NavOrbitSelection(editor.m_navOrbitSelection, false);
            if (ImGui::Checkbox("Zoom To Mouse Position", &editor.m_navZoomToMouse))
               settings.SetEditor_NavZoomToMouse(editor.m_navZoomToMouse, false);
            if (ImGui::Checkbox("Auto Depth (Orbit Around Point Under Cursor)", &editor.m_navAutoDepth))
               settings.SetEditor_NavAutoDepth(editor.m_navAutoDepth, false);
            if (ImGui::Checkbox("Invert Zoom", &editor.m_navInvertZoom))
               settings.SetEditor_NavInvertZoom(editor.m_navInvertZoom, false);
            if (ImGui::SliderFloat("Orbit Sensitivity", &editor.m_navOrbitSensitivity, 0.1f, 5.f, "%.1f"))
               settings.SetEditor_NavOrbitSensitivity(editor.m_navOrbitSensitivity, false);
            ImGui::SeparatorText("Input");
            if (ImGui::Checkbox("Alt + Drag Acts As Middle Button", &editor.m_navAltMiddleButton))
               settings.SetEditor_NavAltMiddleButton(editor.m_navAltMiddleButton, false);
            if (ImGui::Checkbox("Trackpad (Scroll Pans, Ctrl/Cmd+Scroll Zooms)", &editor.m_navTrackpad))
               settings.SetEditor_NavTrackpad(editor.m_navTrackpad, false);
            if (ImGui::Checkbox("Emulate Numpad (Top Row Digits)", &editor.m_navEmulateNumpad))
               settings.SetEditor_NavEmulateNumpad(editor.m_navEmulateNumpad, false);
            if (ImGui::Checkbox("Blender Transform Keys (G / R / S)", &editor.m_navBlenderTransform))
               settings.SetEditor_NavBlenderTransform(editor.m_navBlenderTransform, false);
            ImGui::SeparatorText("View");
            ViewportPane *const vp = editor.GetTargetViewport();
            float fov = editor.m_navFovY;
            if (ImGui::SliderFloat("Field Of View", &fov, 15.f, 100.f, "%.1f deg"))
            {
               if (vp != nullptr)
                  vp->SetFov(fov);
               else
                  editor.m_navFovY = clamp(fov, 15.f, 100.f);
               settings.SetEditor_NavFovY(editor.m_navFovY, false);
            }
            static const char *selectionModes[] = { "Edges", "Edges + Tint", "Hidden" };
            if (const MenuPopupPadding comboPad; ImGui::BeginCombo("Selection Display", selectionModes[editor.m_navSelectionDisplay]))
            {
               for (int i = 0; i < 3; i++)
                  if (ImGui::Selectable(selectionModes[i], editor.m_navSelectionDisplay == i))
                  {
                     editor.m_navSelectionDisplay = i;
                     settings.SetEditor_NavSelectionDisplay(i, false);
                  }
               ImGui::EndCombo();
            }
            break;
         }
         }
      }
      ImGui::EndChild();
   }
   ImGui::End();
}

void EditorChrome::RenderStatusBar(const bool showFullUI)
{
   if (!showFullUI || m_statusBarHeight <= 0.f)
      return;
   EditorUI &editor = m_editor;
   const ImGuiIO &io = ImGui::GetIO();
   const float dpi = editor.m_liveUI.GetDPI();
   const ImGuiViewport *const viewport = ImGui::GetMainViewport();
   const float height = m_statusBarHeight;

   // Key hints of the current context: [key chip] label. The pane owning the active interaction,
   // or the one under the mouse, provides its own helper messages (see EditorAreaView::AppendStatusHints)
   vector<StatusHint> hints;
   const string mod = StatusModKey;
   const ImVec2 mouse = ImGui::GetMousePos();
   if (io.WantTextInput)
      hints = { { "Enter", "Confirm" }, { "Esc", "Cancel" }, { mod + "+A", "Select All Text" } };
   else if (editor.m_areaDrag.active)
      hints = { { "Drag inside the area", "Split" }, { "Drag into a neighbour", "Join" }, { "Esc", "Cancel" } };
   else if (editor.m_areaModal != EditorUI::AreaModalKind::None)
      hints = { { "Move Mouse", editor.m_areaModal == EditorUI::AreaModalKind::Split ? "Place Split" : "Choose Area to Remove" }, { ICON_LC_MOUSE_LEFT, "Confirm" },
         { ICON_LC_MOUSE_RIGHT " / Esc", "Cancel" } };
   else if (editor.m_splitDragNode >= 0)
      hints = { { "Drag", "Resize Areas" }, { "Release " ICON_LC_MOUSE_LEFT, "Confirm" } };
   else
   {
      // Context view: a modal transform op owns the input wherever the mouse is, then an in-flight
      // gizmo or scene drag (the mouse may have left the pane's rect), then the pane under the mouse
      EditorAreaView *contextView = nullptr;
      ViewportPane *const targetVp = editor.GetTargetViewport();
      if (targetVp != nullptr && targetVp->m_op.op != ImGuizmo::OPERATION(0))
         contextView = targetVp;
      else if (targetVp != nullptr && ImGuizmo::IsUsingAny()) // IsUsing() only matches inside a pane's gizmo id scope
         contextView = targetVp;
      else if (editor.m_captureVp != nullptr)
         contextView = editor.m_captureVp;
      else if (editor.m_captureBp != nullptr)
         contextView = editor.m_captureBp;
      else
      {
         const int leaf = AreaLayout::LeafAt(editor.m_leafRects, mouse.x, mouse.y);
         const auto it = leaf >= 0 ? editor.m_areaViews.find(leaf) : editor.m_areaViews.end();
         if (it != editor.m_areaViews.end())
            contextView = it->second.get();
      }
      if (contextView != nullptr)
         contextView->AppendStatusHints(hints);
      else
      {
         bool overSplitter = false;
         for (const SplitterRect &splitter : editor.m_splitterRects)
            overSplitter |= mouse.x >= splitter.grab.x0 && mouse.x <= splitter.grab.x1 && mouse.y >= splitter.grab.y0 && mouse.y <= splitter.grab.y1;
         if (overSplitter)
            hints = { { "Drag", "Resize Areas" } };
         else if (editor.IsInspectMode())
            hints = { { mod + "+S", "Save Changes" } };
         else if (!editor.m_table->IsLocked())
            hints = { { mod + "+S", "Save Table" }, { "F5", "Play Test" } };
      }
   }

   // Last operation report on the right, fading out
   const double age = ImGui::GetTime() - editor.m_reportTime;
   const float reportAlpha = age < 3.5 ? 1.f : age < 4.5 ? static_cast<float>(4.5 - age) : 0.f;
   const bool hasReport = reportAlpha > 0.f && !editor.m_report.empty();

   const float pad = 8.f * dpi;
   ImGui::SetNextWindowPos(ImVec2(viewport->Pos.x, viewport->Pos.y + viewport->Size.y - height));
   ImGui::SetNextWindowSize(ImVec2(viewport->Size.x, height));
   ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f);
   ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.f, 0.f));
   ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.f);
   ImGui::PushStyleColor(ImGuiCol_WindowBg, EditorTheme::V(editor.IsInspectMode() ? EditorTheme::PlayBar : EditorTheme::Bar));
   ImGui::Begin("STATUSBAR", nullptr,
      ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNav
         | ImGuiWindowFlags_NoFocusOnAppearing);
   ImGui::PopStyleColor();
   ImGui::PopStyleVar(3);
   ImDrawList *const draw = ImGui::GetWindowDrawList();
   const ImVec2 barMin = ImGui::GetWindowPos();
   const ImVec2 barMax(barMin.x + viewport->Size.x, barMin.y + height);
   draw->AddLine(barMin, ImVec2(barMax.x, barMin.y), EditorTheme::Border, 1.f); // 1 px top border

   const float textH = ImGui::GetFontSize();
   const float textY = barMin.y + 0.5f * (height - textH);
   float rightLimit = barMax.x - pad;
   if (hasReport)
   {
      const ImVec2 size = ImGui::CalcTextSize(editor.m_report.c_str());
      const float x = barMax.x - pad - size.x;
      const auto fade = [reportAlpha](ImU32 color) { return (color & 0x00FFFFFFu) | (static_cast<ImU32>(static_cast<float>((color >> 24) & 0xFFu) * reportAlpha) << 24); };
      draw->AddText(ImVec2(x, textY), fade(EditorTheme::Text), editor.m_report.c_str());
      rightLimit = x - 2.f * pad;
   }

   // Hints from the left, as many as fit before the report
   const float chipPadX = 4.f * dpi, chipPadY = 1.f * dpi, gap = 4.f * dpi, hintGap = 12.f * dpi;

   // Key chips are sized on the glyphs' ink bounds: CalcTextSize only covers advances and the
   // line height, but the merged icon glyphs are drawn a bit larger than the text and would
   // overflow the chip. One height for the whole row (expands when a key contains icons).
   const auto keyInkBounds = [textH](const string &key, float &x0, float &x1, float &y0, float &y1)
   {
      const ImVec4 ink = TextInkBounds(key.c_str());
      x0 = ink.x;
      x1 = ImMax(ink.z, ImGui::CalcTextSize(key.c_str()).x); // union with the layout box
      y0 = ink.y;
      y1 = ImMax(ink.w, textH);
   };
   float chipTop = 0.f, chipBottom = textH;
   for (const StatusHint &hint : hints)
   {
      float x0, x1, y0, y1;
      keyInkBounds(hint.key, x0, x1, y0, y1);
      chipTop = ImMin(chipTop, y0);
      chipBottom = ImMax(chipBottom, y1);
   }
   float x = barMin.x + pad;
   for (const StatusHint &hint : hints)
   {
      float inkX0, inkX1, inkY0, inkY1;
      keyInkBounds(hint.key, inkX0, inkX1, inkY0, inkY1);
      const ImVec2 labelSize = ImGui::CalcTextSize(hint.label.c_str());
      const float width = (inkX1 - inkX0) + 2.f * chipPadX + gap + labelSize.x;
      if (x + width > rightLimit)
         break;
      const ImVec2 chipMin(x, textY + chipTop - chipPadY);
      const ImVec2 chipMax(x + (inkX1 - inkX0) + 2.f * chipPadX, textY + chipBottom + chipPadY);
      draw->AddRectFilled(chipMin, chipMax, EditorTheme::Rgb(255, 255, 255, 20), 3.f * dpi);
      draw->AddRect(chipMin, chipMax, EditorTheme::Hover, 3.f * dpi);
      draw->AddText(ImVec2(chipMin.x + chipPadX - inkX0, chipMin.y + chipPadY - chipTop), EditorTheme::TextDim, hint.key.c_str());
      draw->AddText(ImVec2(chipMax.x + gap, textY), EditorTheme::TextDim, hint.label.c_str());
      x += width + hintGap;
   }
   ImGui::End();
}
}
