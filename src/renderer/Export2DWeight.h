// license:GPLv3+
// Export2DWeight: "table weight" summary printed by the 2D export (Export2D).
//
// The Pinball Editor 2D (Godot plugin) shows the same summary in its CHECK (ControlliEditor.peso / riassunto_peso):
// traffic lights for memory, lights, images on the playfield and collision shapes, plus a one-line text. This file
// computes the SAME counts and thresholds from what the export already knows, and writes the SAME one-line text, so
// that who exports a table from VPX knows at once if it will be light or heavy on a phone or a Raspberry Pi 4 (1 GB)
// and the two numbers can be compared.
//
// This file is original code of the fork (it reads the fork's own export data and a few VPX part properties). It
// holds only plain logic: no VPX types, so it can be tested alone (tests/misc/test-export2d-weight.cpp). The code that
// reads the table and fills the inputs is in Export2D.cpp.
//
// What is EXACT and what is an ESTIMATE (the same words are written to peso.json):
//  - collision shapes ("forme d'urto"): exact. It is the number of hit objects of the physics engine, the same list the
//    export writes as "urti_tutti" in editor2d.json, which the editor counts.
//  - lights: equal to the editor when every visible light is baked (the usual case). The editor counts the lights it
//    imports as inserts (small, visible, not on a surface) plus the baked lights it turns into "big lights".
//  - images on the playfield: ESTIMATE, from above. The editor keeps only the script-moved parts that its script
//    analysis recognises; here every script part with an image counts.
//  - memory: ESTIMATE of the editor's formula (own images + 3 baked layers + music) from the sizes of the baked images
//    with the editor's reductions (table crop limited to 2048 px, big lights at 1/4 size, light masks, flasher
//    images). Music is not known to the export (counted as 0).
// The thresholds are the editor's (ControlliEditor.gd): an ESTIMATE tuned on one measured table.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace Export2DWeight
{

// ---- thresholds (same values as the editor: ControlliEditor.PESO_BENE ... SOGLIE_FORME) ----
constexpr double MEM_GREEN = 150.0, MEM_RED = 300.0;      // MB
constexpr double LIGHTS_GREEN = 250.0, LIGHTS_RED = 400.0; // lights
constexpr double PLANE_GREEN = 80.0, PLANE_RED = 160.0;    // images on the playfield
constexpr double SHAPES_GREEN = 90000.0, SHAPES_RED = 180000.0; // collision shapes

constexpr double MM_PER_UNIT = 0.53975; // 1 VPX unit in mm (ImportaVPX.MM)
constexpr double MB = 1024.0 * 1024.0;

enum class Level
{
   Good,  // "bene"    (green)
   Heavy, // "pesante" (yellow)
   Too    // "troppo"  (red)
};

inline Level Judge(const double v, const double green, const double red) { return v <= green ? Level::Good : (v <= red ? Level::Heavy : Level::Too); }
inline const char* LevelId(const Level l) { return l == Level::Good ? "bene" : (l == Level::Heavy ? "pesante" : "troppo"); }
inline const char* LevelColour(const Level l) { return l == Level::Good ? "verde" : (l == Level::Heavy ? "giallo" : "rosso"); }
inline Level Worst(const Level a, const Level b) { return (int)a >= (int)b ? a : b; }

// ---- inputs (filled from the table and from the baked parts) ----
struct LightIn
{
   std::string name;
   bool visible = true;
   bool onSurface = false;   // sits on a wall/ramp ("Surface" not empty): the editor does not import it as an insert
   bool hasShape = false;    // the light has a drawn shape (drag points)
   double x0 = 0, y0 = 0, x1 = 0, y1 = 0; // bounding box of the shape, in mm
   double falloffMm = 0.0;   // light radius ("Falloff" x MM)
   bool bulb = false;
   double cx = 0, cy = 0;    // centre in mm
};

struct FlasherIn
{
   std::string name;
   bool visible = true;
   bool additive = false;    // luminous flasher: never an image on the playfield
   bool hasImage = false;
   int imgW = 0, imgH = 0;   // size of its image (0 = image not found in the table)
   double w = 0, h = 0, cx = 0, cy = 0; // bounding box size and centre, in mm
};

struct PartIn
{
   std::string name, type;                  // as in play2d.json "parti": "luce", "script", "script_rot", "flipper"...
   std::vector<std::pair<int, int>> frames; // size in pixels of every non empty frame
};

struct Inputs
{
   double tableWmm = 0, tableHmm = 0;   // table size in mm, rounded as the editor does (desc "dimensioni")
   double cropW = 0, cropH = 0;         // table rectangle inside the baked picture, in pixels
   double pxPerMm = 0;                  // pixels of the baked picture per mm of table
   bool aboveLayerNotEmpty = false;     // the layer above the ball ("sopra.png") has something inside the table rectangle
   double musicMb = 0.0;                // not known by the export
   uint64_t hitShapes = 0;              // all hit objects of the physics engine
   std::vector<LightIn> lights;
   std::vector<FlasherIn> flashers;
   std::vector<PartIn> parts;
};

struct Result
{
   double imagesMb = 0, bakedMb = 0, musicMb = 0, totalMb = 0; // images of the table, 3 baked layers, music, sum
   int lights = 0, planeImages = 0;
   uint64_t shapes = 0;
   Level memory = Level::Good, lightsLevel = Level::Good, planeLevel = Level::Good, shapesLevel = Level::Good, overall = Level::Good;
   // detail of the memory estimate (MB), to see what weighs
   double detailBackground = 0, detailParts = 0, detailBigLights = 0, detailInserts = 0, detailFlashers = 0, detailMasks = 0;
   int scriptParts = 0, flashers = 0;
};

// ---- the editor's one-line summary: same words, same order, same separators ----
inline std::string Summary(const Result& r)
{
   char b[512];
   const char* general = r.overall == Level::Good ? "VERDE" : (r.overall == Level::Heavy ? "GIALLO" : "ROSSO");
   std::snprintf(b, sizeof(b), "Peso del tavolo: %s \xC2\xB7 memoria %.0f MB (%s) \xC2\xB7 luci %d (%s) \xC2\xB7 immagini sul piano %d (%s) \xC2\xB7 forme d'urto %llu (%s)", general,
      r.totalMb, LevelColour(r.memory), r.lights, LevelColour(r.lightsLevel), r.planeImages, LevelColour(r.planeLevel), (unsigned long long)r.shapes, LevelColour(r.shapesLevel));
   return b;
}

namespace detail
{
inline double Clamp(const double v, const double a, const double b) { return v < a ? a : (v > b ? b : v); }

inline std::string Lower(std::string s)
{
   for (char& c : s)
      if (c >= 'A' && c <= 'Z')
         c = (char)(c - 'A' + 'a');
   return s;
}

// Godot nearest_po2: smallest power of two >= v (0 -> 1)
inline int64_t NearestPo2(const int64_t v)
{
   int64_t p = 1;
   while (p < v)
      p <<= 1;
   return p;
}

// Image reduced so that its longest side is at most `side` pixels (Image.resize in ImportaCottura._adatta, with int truncation)
inline std::pair<int64_t, int64_t> FitSide(const double w, const double h, const double side)
{
   const double m = std::max(w, h);
   if (m <= side)
      return { (int64_t)w, (int64_t)h };
   const double k = side / m;
   return { std::max<int64_t>(1, (int64_t)(w * k)), std::max<int64_t>(1, (int64_t)(h * k)) };
}

// Size of the light mask atlas the editor makes (MaschereLuci.genera): shelves of at most 2048 px, one mask per light.
// boxes = size of each mask box in mm. Returns the size in bytes counted by the editor (width x height x 4).
inline double MaskAtlasBytes(const std::vector<std::pair<double, double>>& boxes)
{
   constexpr int LATO_MAX = 2048, BORDO = 2;
   constexpr double LATO_GRANDE = 160.0;
   struct V { int w, h; };
   std::vector<V> v;
   for (const auto& [bw, bh] : boxes)
   {
      if (bw < 1.0 || bh < 1.0)
         continue;
      double pxmm = 1.0;
      if (std::max(bw, bh) * pxmm > LATO_GRANDE)
         pxmm = LATO_GRANDE / std::max(bw, bh);
      v.push_back({ std::max(1, (int)std::ceil(bw * pxmm)), std::max(1, (int)std::ceil(bh * pxmm)) });
   }
   if (v.empty())
      return 0.0;
   std::stable_sort(v.begin(), v.end(), [](const V& a, const V& b) { return a.h > b.h; });
   int x = 0, y = 0, tall = 0;
   for (const V& e : v)
   {
      if (x + e.w + BORDO * 2 > LATO_MAX)
      {
         x = 0;
         y += tall;
         tall = 0;
      }
      x += e.w + BORDO * 2;
      tall = std::max(tall, e.h + BORDO * 2);
   }
   const int64_t H = std::min<int64_t>(LATO_MAX, NearestPo2(y + tall));
   const int64_t W = y > 0 ? LATO_MAX : NearestPo2(x);
   return (double)(W * H * 4);
}
} // namespace detail

// ---- the evaluation: same counts, same thresholds as the editor ----
inline Result Evaluate(const Inputs& in)
{
   using namespace detail;
   Result r;
   // lights baked with at least one non empty frame
   std::set<std::string> bakedLights;
   for (const PartIn& p : in.parts)
      if (p.type == "luce" && !p.frames.empty())
         bakedLights.insert(Lower(p.name));

   // lights: an "insert" is a visible light, not on a surface, at most 70 mm wide (ImportaVPX.converti); the other
   // baked lights become "big lights". Both are counted.
   std::set<std::string> counted, inserts;
   std::vector<std::pair<double, double>> maskBoxes;
   for (const LightIn& l : in.lights)
   {
      double w = l.hasShape ? l.x1 - l.x0 : 0.0, h = l.hasShape ? l.y1 - l.y0 : 0.0;
      if (w == 0.0 && h == 0.0)
         w = h = 2.0 * l.falloffMm;
      const bool insert = l.visible && !l.onSurface && std::max(w, h) <= 70.0;
      const std::string key = Lower(l.name);
      if (insert)
         inserts.insert(key);
      if (insert || bakedLights.count(key))
      {
         if (counted.insert(key).second)
         {
            // mask box: shape box, widened to the halo of a bulb
            double bx0 = l.hasShape ? l.x0 : l.cx - w * 0.5, by0 = l.hasShape ? l.y0 : l.cy - h * 0.5;
            double bx1 = bx0 + w, by1 = by0 + h;
            if (l.bulb)
            {
               bx0 = std::min(bx0, l.cx - l.falloffMm);
               by0 = std::min(by0, l.cy - l.falloffMm);
               bx1 = std::max(bx1, l.cx + l.falloffMm);
               by1 = std::max(by1, l.cy + l.falloffMm);
            }
            maskBoxes.push_back({ bx1 - bx0, by1 - by0 });
         }
      }
   }
   r.lights = (int)counted.size();

   // the baked frames of every part: what the editor imports as images
   double partsBytes = 0, bigBytes = 0, insertBytes = 0;
   std::set<std::string> scriptNames;
   for (const PartIn& p : in.parts)
   {
      if (p.type == "palla")
         continue; // the ball is the 128 x 128 picture counted below
      if (p.type == "script" || p.type == "script_rot")
         scriptNames.insert(Lower(p.name));
      if (p.type == "luce")
      {
         const std::string key = Lower(p.name);
         if (inserts.count(key))
         {
            // the editor keeps only the zone around the insert: (max side x 0.75 + 10) mm each way
            const LightIn* li = nullptr;
            for (const LightIn& l : in.lights)
               if (Lower(l.name) == key)
               {
                  li = &l;
                  break;
               }
            double w = li && li->hasShape ? li->x1 - li->x0 : 0.0, h = li && li->hasShape ? li->y1 - li->y0 : 0.0;
            if (w == 0.0 && h == 0.0 && li)
               w = h = 2.0 * li->falloffMm;
            const double rad = std::max(Clamp(w, 8.0, 60.0), Clamp(h, 8.0, 60.0)) * 0.75 + 10.0;
            const double zone = 2.0 * rad * in.pxPerMm;
            for (const auto& [fw, fh] : p.frames)
               insertBytes += std::min((double)fw * fh, zone * zone) * 4.0;
         }
         else if (bakedLights.count(key))
         {
            // big light: the brightest frame only, reduced to 1/4 on each side (ImportaCottura.SCALA_LUCI_GRANDI)
            std::pair<int, int> best { 0, 0 };
            for (const auto& f : p.frames)
               if ((int64_t)f.first * f.second > (int64_t)best.first * best.second)
                  best = f;
            bigBytes += (double)std::max(1, best.first / 4) * std::max(1, best.second / 4) * 4.0;
         }
         continue;
      }
      for (const auto& [fw, fh] : p.frames)
         partsBytes += (double)fw * fh * 4.0;
   }

   // flashers that become images on the playfield (ImportaCottura._flasher)
   double flasherBytes = 0;
   int flashers = 0;
   for (const FlasherIn& f : in.flashers)
   {
      if (!f.visible || f.additive || !f.hasImage || f.imgW <= 0 || f.imgH <= 0 || Lower(f.name).find("shadow") != std::string::npos)
         continue;
      if (f.w < 2.0 || f.h < 2.0 || f.cx < 0.0 || f.cy < 0.0 || f.cx > in.tableWmm || f.cy > in.tableHmm)
         continue;
      const auto [w, h] = FitSide(f.imgW, f.imgH, std::max(f.w, f.h) > 300.0 ? 2048.0 : 1024.0);
      flasherBytes += (double)w * h * 4.0;
      flashers++;
   }

   // background (table rectangle limited to 2048 px) and the layer above the ball (same size), plus the ball picture
   const auto [bw, bh] = FitSide(in.cropW, in.cropH, 2048.0);
   const double bgBytes = (double)bw * bh * 4.0 * (in.aboveLayerNotEmpty ? 2.0 : 1.0) + 128.0 * 128.0 * 4.0;
   const double maskBytes = MaskAtlasBytes(maskBoxes);

   r.detailBackground = bgBytes / MB;
   r.detailParts = partsBytes / MB;
   r.detailBigLights = bigBytes / MB;
   r.detailInserts = insertBytes / MB;
   r.detailFlashers = flasherBytes / MB;
   r.detailMasks = maskBytes / MB;
   r.imagesMb = r.detailBackground + r.detailParts + r.detailBigLights + r.detailInserts + r.detailFlashers + r.detailMasks;
   // the three baked layers the game keeps in memory: (table + 16) x 2 px per mm, 4 bytes, three layers
   r.bakedMb = 3.0 * ((in.tableWmm + 16.0) * 2.0) * ((in.tableHmm + 16.0) * 2.0) * 4.0 / MB;
   r.musicMb = in.musicMb;
   r.totalMb = r.imagesMb + r.bakedMb + r.musicMb;

   r.scriptParts = (int)scriptNames.size();
   r.flashers = flashers;
   r.planeImages = (in.aboveLayerNotEmpty ? 1 : 0) + flashers + r.scriptParts;
   r.shapes = in.hitShapes;

   r.memory = Judge(r.totalMb, MEM_GREEN, MEM_RED);
   r.lightsLevel = Judge(r.lights, LIGHTS_GREEN, LIGHTS_RED);
   r.planeLevel = Judge(r.planeImages, PLANE_GREEN, PLANE_RED);
   r.shapesLevel = Judge((double)r.shapes, SHAPES_GREEN, SHAPES_RED);
   r.overall = Worst(Worst(r.memory, r.lightsLevel), Worst(r.planeLevel, r.shapesLevel));
   return r;
}

// ---- peso.json: the same keys as the editor's dictionary (ControlliEditor.peso) + what is exact and what is an estimate ----
inline nlohmann::json ToJson(const Result& r)
{
   nlohmann::json j;
   j["formato_versione"] = 1;
   j["origine"] = "VPCommunity Export2D";
   j["riassunto"] = Summary(r);
   j["totale"] = r.totalMb;
   j["immagini"] = r.imagesMb;
   j["cotto"] = r.bakedMb;
   j["musica"] = r.musicMb;
   j["luci"] = r.lights;
   j["immagini_sul_piano"] = r.planeImages;
   j["forme_urto"] = r.shapes;
   j["semafori"] = { { "memoria", LevelId(r.memory) }, { "luci", LevelId(r.lightsLevel) }, { "immagini_sul_piano", LevelId(r.planeLevel) }, { "forme_urto", LevelId(r.shapesLevel) } };
   j["giudizio_generale"] = LevelId(r.overall);
   j["soglie"] = { { "memoria_mb", { MEM_GREEN, MEM_RED } }, { "luci", { LIGHTS_GREEN, LIGHTS_RED } }, { "immagini_sul_piano", { PLANE_GREEN, PLANE_RED } },
      { "forme_urto", { SHAPES_GREEN, SHAPES_RED } } };
   j["esattezza"] = { { "forme_urto", "esatto" }, { "luci", "uguale all'editor se ogni luce visibile e' cotta" }, { "immagini_sul_piano", "stima per eccesso (conta tutti i pezzi dello script con immagine)" },
      { "memoria", "stima (formula dell'editor sulle immagini cotte; musiche non note)" } };
   j["dettaglio_memoria_mb"] = { { "fondo_e_sopra_e_pallina", r.detailBackground }, { "pezzi_mobili", r.detailParts }, { "luci_piccole", r.detailInserts },
      { "luci_grandi", r.detailBigLights }, { "flasher", r.detailFlashers }, { "maschere_luci", r.detailMasks } };
   j["dettaglio_immagini_sul_piano"] = { { "strato_sopra", r.planeImages - r.flashers - r.scriptParts }, { "flasher", r.flashers }, { "pezzi_script", r.scriptParts } };
   return j;
}

} // namespace Export2DWeight
