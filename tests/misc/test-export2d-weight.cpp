// license:GPLv3+

#include "core/stdafx.h"
#include "../vpx-test.h"

#include "doctest.h"

#include "renderer/Export2DWeight.h"

// Table weight summary of the 2D export: thresholds, the one-line text and the counting rules must stay equal to the
// CHECK of the Pinball Editor 2D (ControlliEditor.peso / riassunto_peso), so that the two numbers can be compared.
using namespace Export2DWeight;

TEST_CASE("Export2DWeight: traffic lights use the editor thresholds")
{
   CHECK(Judge(150.0, MEM_GREEN, MEM_RED) == Level::Good);
   CHECK(Judge(150.1, MEM_GREEN, MEM_RED) == Level::Heavy);
   CHECK(Judge(300.0, MEM_GREEN, MEM_RED) == Level::Heavy);
   CHECK(Judge(300.1, MEM_GREEN, MEM_RED) == Level::Too);
   CHECK(Judge(250, LIGHTS_GREEN, LIGHTS_RED) == Level::Good);
   CHECK(Judge(251, LIGHTS_GREEN, LIGHTS_RED) == Level::Heavy);
   CHECK(Judge(80, PLANE_GREEN, PLANE_RED) == Level::Good);
   CHECK(Judge(161, PLANE_GREEN, PLANE_RED) == Level::Too);
   CHECK(Judge(90000, SHAPES_GREEN, SHAPES_RED) == Level::Good);
   CHECK(Judge(180001, SHAPES_GREEN, SHAPES_RED) == Level::Too);
}

TEST_CASE("Export2DWeight: one-line summary has the editor's text")
{
   Result r;
   r.totalMb = 79.6;
   r.lights = 189;
   r.planeImages = 25;
   r.shapes = 60324;
   CHECK(Summary(r) == "Peso del tavolo: VERDE \xC2\xB7 memoria 80 MB (verde) \xC2\xB7 luci 189 (verde) \xC2\xB7 immagini sul piano 25 (verde) \xC2\xB7 forme d'urto 60324 (verde)");
   r.shapesLevel = Level::Heavy;
   r.overall = Level::Heavy;
   CHECK(Summary(r).find("Peso del tavolo: GIALLO") == 0);
   CHECK(Summary(r).find("forme d'urto 60324 (giallo)") != std::string::npos);
}

TEST_CASE("Export2DWeight: lights, script parts and the worst traffic light")
{
   Inputs in;
   in.tableWmm = 514;
   in.tableHmm = 1142;
   in.cropW = 854;
   in.cropH = 1897;
   in.pxPerMm = 1.66;
   in.hitShapes = 200000; // red
   LightIn insertLight, hiddenLight, bigLight;
   insertLight.name = "L1";
   insertLight.hasShape = true;
   insertLight.x1 = insertLight.y1 = 10.0;
   hiddenLight.name = "L2";
   hiddenLight.visible = false;
   hiddenLight.hasShape = true;
   hiddenLight.x1 = hiddenLight.y1 = 10.0;
   bigLight.name = "GI";
   bigLight.hasShape = true;
   bigLight.x1 = bigLight.y1 = 300.0;
   in.lights = { insertLight, hiddenLight, bigLight };
   in.parts.push_back({ "GI", "luce", { { 400, 400 } } }); // a big light is counted only when baked
   in.parts.push_back({ "FlasherA", "script", { { 50, 50 } } });
   in.parts.push_back({ "FlasherA", "script_rot", { { 50, 50 } } }); // same name: one image
   in.parts.push_back({ "ball", "palla", { { 128, 128 } } });
   const Result r = Evaluate(in);
   CHECK(r.lights == 2); // small insert + baked big light; the hidden small light is not imported
   CHECK(r.planeImages == 1);
   CHECK(r.shapes == 200000);
   CHECK(r.shapesLevel == Level::Too);
   CHECK(r.overall == Level::Too);
   CHECK(r.bakedMb == doctest::Approx(3.0 * (530.0 * 2.0) * (1158.0 * 2.0) * 4.0 / MB));
}
