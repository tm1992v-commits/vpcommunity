// license:GPLv3+
// Play2D: lightweight 2D runtime of the Export2D experiment (not upstream VPX).
// Physics, script and events stay the normal VPX ones; only the drawing changes: instead of the 3D pipeline (HDR targets,
// static prepass blits, post processing), the frame is composed directly on the output from images baked on the PC:
//  - fondo.png : the whole static table, already tonemapped (8 bits)
//  - sopra.png : the parts of the static table above the ball (ramps, wire rails...), drawn over balls on the playfield
//  - palla.png : ball sprite
//  - play2d.json : baking parameters (height threshold of the 'sopra' layer, ...)
// The baked folder is '<table name>_2d' next to the table file. Enabled with the setting Player.Play2DMode = 2.

#pragma once

class RenderView;
class PinTable;

namespace Play2D
{
   // True when the baked folder of the table is present and its images are loaded
   bool IsReady(PinTable* table);

   // Records the whole frame of the view (game logic included). The caller adds the LiveUI.
   void Render(RenderView* view, bool runGameLogic);
   void TestGrid(); // test only: balls held still on a grid (PLAY2D_PROVA_GRIGLIA), in 2D and in 3D

   // Releases the loaded images (end of play)
   void Release();
}
