# Graphics enhancements

What was added on top of the original-accurate renderer, how it works, and what was learned
about the game along the way. All of it is optional (see the `[video]` settings in the
[README](../README.md#configuration) or the launcher), and apart from widescreen (with its edge fill) and precise
culling none of it changes what the game itself sees: with every other option on, RAM and VRAM stay
bit-identical to a plain run (checked at several frames of a recorded play session).

| Setting | What it does | Needs |
|---|---|---|
| `upscale = 2..4` | draws everything a second time at 2–4× resolution, for display | |
| `ssaa = 1` | smooth 3D polygon edges: Vulkan draws at twice the upscale and averages 2×2 (see "Smooth edges" below) | vulkan, upscale 2–4 |
| `pgxp = 1` | 3D vertices at their exact sub-pixel position (no wobble), 2D objects placed exactly and scaled with depth like the ground | upscale 2+ |
| `crackfix = 1` | closes the cracks PGXP opens between models (off: precise culling leaves few; only in hmbtn.ini) | pgxp |
| `smoothshading = 0` | turns off smooth shading (on with pgxp): neighbouring 3D polygons facing the same way (within 45°) fade into each other where their colours step by up to 32 (the summit's rock squares, the barn's curved roof); a crease or a bigger step stays sharp | pgxp |
| `depthtest = 0` | turns off the depth test (as DuckStation's PGXP depth buffer; on with pgxp): the game's order everywhere | pgxp |
| `precisecull = 0` | turns off precise culling: thin faces (table legs, lamp bases) culled on whole pixels as on the console (on with pgxp) | pgxp |
| `perspective = 1` | perspective-correct textures (no warping on large polygons) | pgxp |
| `truecolor = 0` | shading in the console's 15-bit colour, in steps (on: 8 bits a channel, smooth; see "True colour" below) | upscale 2+ |
| `widescreen = 16:9` | wider 3D view (also `16:10`, `21:9`) | upscale 2+ for 2D objects |
| `edgefill = 0` | turns off the ground carried on past the edge of the area (on with widescreen): black corners there | widescreen |
| `scaling = sharp-bilinear` | sharp pixels that stay even at any window size | |
| `texturepack = 1` | 2D sprites drawn with replacement images from `textures/` | upscale 2+ |
| `portraits = 1` | Dialogue portraits drawn with redrawn images from `textures/portraits/`, on and off apart from `texturepack` | upscale 2+ |
| `buttonprompts = ps` | The PlayStation buttons in texts and menus drawn as new PS symbols, `xbox` buttons or `pc` key caps (see "Button prompts" below) | upscale 2+ |
| `hdimages = 0` | Pack images at the picture's resolution, not the window's (see "HD images" below) | |
| `smoothsprites = 0` | Pack images drawn with their pixels as they are (nearest), not filtered (see "Smooth edges" below) | |
| `dumptextures = 1` | 2D sprites' textures written to `textures/dump/`, to draw a pack from | upscale 2+ |
| `texturepack3d = 1` | the 3D world drawn with replacement images from `textures/3d/` (see "3D texture packs") | pgxp, upscale 2+ |
| `dumptextures3d = 1` | the 3D world's textures written to `textures/dump/3d/`, to draw a 3D pack from | pgxp, upscale 2+ |

The launcher (`launcher.pyw` in the build folder, needs Python) edits all of these.

## Higher internal resolution: two renderers in one

The PlayStation GPU draws into 1 MB of VRAM, and the game reads that VRAM back (textures
live there, and some effects copy screen areas). So the original-resolution VRAM must stay
exact. The GPU therefore draws every command twice:

- into the native 1024×512 VRAM, exactly as before, and
- into an n-times larger copy that is only ever displayed.

Polygons are rasterized again at the higher resolution (that's what makes 3D edges smooth);
sprites, lines, fills, copies and uploads are mirrored as n×n blocks. Textures are always
read from the native VRAM, so they look as they did.

**Finding: black lines along polygon edges.** At high resolution a pixel can lie very close
to a polygon's edge, and sampling the texture at the pixel centre (+0.5, as the native
rasterizer does) overshoots into the next texel, which is often unused black. The upscaled
pass samples at the pixel's coverage point plus a tiny guard (2⁻¹¹ texel) instead.

**Sharp-bilinear scaling.** 320×240 (or the upscaled picture) almost never fits the screen
by a whole number, and plain nearest-pixel scaling then makes some pixels wider than others,
which shimmers when the picture scrolls. The picture is first enlarged by the largest whole
factor (nearest), then scaled the rest of the way with bilinear filtering: crisp, even
pixels at any size.

## PGXP: precise vertex positions

The GTE (the geometry coprocessor) rounds every projected vertex to a whole pixel, which is
what makes PS1 polygons wobble. The runtime keeps the unrounded result next to the GTE's
screen-coordinate FIFO. When the recompiled code stores a screen coordinate (`swc2`), the
precise value is recorded in a shadow copy of RAM for that word, together with the stored
value. When a polygon arrives at the GPU (the DMA tells the GPU the RAM address of every
word), each vertex whose RAM word still holds the recorded value is drawn at the precise
position, and with its depth for perspective-correct texturing. If the game changed the
word in between, the shadow value no longer matches and the vertex is drawn as usual.

**Finding: black hairlines between models.** With PGXP, thin black lines flickered where models
meet: ground tiles in the town square, the ground at fence posts, bench legs and doorways, the
corners of sheds. Logging every polygon corner at the frames of a recorded session showed that
over 99.5% of the corners were drawn at their precise position (no positions lost on the way),
and that the corners on either side of a line are different 3D points, 8 to 30+ units apart:
the models are not closed (corners that miss each other, and T-junctions, where a corner sits
partway along another polygon's edge). Only 3 of 178 looked like fixed-point rounding. On the
console both sides round to the same or neighbouring pixels and the hole disappears; drawn where
they really are, the screen clear (a black fill) shows through.

**Fix: the console's drawing under the gaps.** Each pixel of the upscaled copy has a tag: what
drew it last (the screen clear, a 3D polygon or anything else) and when (a sequence number of
the drawing commands); see-through pixels leave it. Every 3D polygon is drawn a second time as
the console draws it, at its whole-pixel corners and at native resolution, each of its pixels
only onto the pixels of the n×n it covers that still show the screen clear, in the same order as
everything else: exactly what the console shows there. In the session, the
background showing where the console's picture is not black went from 7537 pixels to 512 (33
frames, upscale 4, 16:9); what is still black is black on the console too (a few seams leave
pixel gaps there as well), apart from pixels next to sprites moved by their sub-pixel anchors.
Pixels drawn by anything else are untouched (the same frames, compared before and after: no
pixel changed outside the background), so textures don't move and black art stays black. It
costs about 0.5 ms per VBlank at upscale 4 (14.8 s over the 27,200 VBlanks of the session).
In an in-between picture the console's corners are moved as far as the precise ones, rounded.
Rounding each moved position instead split corners that meet on the console onto different
pixels: on the farm, every other picture had cracks at door frames and wall corners, which
flickered at 60 Hz (in-between-only hairlines: 1500 pixels in 72-89 pictures, 159 now).
Filling hairlines of background with the native pixel when the picture is shown was tried
first: it needs a guess at what a hairline is, and wherever a sprite is moved or scaled in the
upscaled copy (sub-pixel anchors, depth scaling, the widescreen HUD) it would show a ghost of
its native position.

**Finding: door frames and nameplates let the ground through.** Where parts sit on another model
(a door frame in a house wall, the doghouse's nameplate, a window frame), the gap between their
precise edges shows what was drawn before them, the ground behind the house, not the screen
clear, so the second drawing doesn't reach it. In motion it flickered as a thin line of ground
colour. The console shows some of these gaps too, as single flickering pixels.

**Fix: seams.** When the picture is shown, a run of pixels across or down, narrower than a
console pixel, drawn before the 3D polygons on both sides of it (two different ones: a hole in a
single texture stays), is filled from its two sides. An outline has something drawn before it
on one side only, so object edges stay smooth; the test is about drawing order, not colour, so
dark texels and sprites are left alone. On the farm it fills about 1,900 pixels a frame (door,
window and doghouse frames, ground-tile seams) and changes nothing else. The band workers do it,
all runs across first, then all runs down from a copy of what the first pass left, so the
picture is the same with any number of them: about 0.4 ms per picture at upscale 4 with four
workers (0.9 ms on the game's thread alone).

**Finding: spikes on outlines.** The first version gave some objects pointy pixels along their
edges (the mailbox, bench and table legs). Where an edge between two ground tiles runs within a
console pixel of an object's outline, the strip of ground in between has later 3D drawing on
both sides, the object and the next ground tile, and was filled half with the object's colour.
A gap shows something *behind* both sides; the next ground tile lies in the same plane as the
strip. So each 3D polygon's plane of 1/w (over native pixels) is kept per drawing command, and a
run is filled only where both sides are at least 1% nearer than what shows in it. At the mailbox
the filled pixels went from 1,692 to 123 a frame, the shed's door frame from 1,340 to 22, while the
doghouse nameplate's seams are still filled.

**Finding: faces that vanish.** Table legs, the inn's lamp bases, flower-box rims and door steps
lost a side face now and then, and the lamp base showed a black wedge. The console drops them
too: the game culls back faces with the GTE's NCLIP, the area of the triangle at its whole-pixel
corners, and a thin face seen nearly edge-on rounds to zero or reversed area. On the console the
face is a pixel or two wide and nobody misses it; with precise corners the hole is visible. Over
a 13,600-frame session, 99,453 of 10 million NCLIPs were 0 or negative on whole pixels but
positive on the precise corners (13,971 the other way).

**Fix: precise culling** (`precisecull`, on with pgxp). When all three corners have a precise
position and its area has a different sign, NCLIP returns that sign (1, 0 or -1) instead. This
changes what the game draws, and so its timing: unlike the rest, the game sees it. The setting is
written into recordings (older recordings replay with it off) and a co-op guest uses the host's.
The session still ran the same with it (the memory card identical at the end); frames late in
it differ only where faces came back. `precisecull = 0` in hmbtn.ini turns it off.

**A depth test** (on with pgxp; `depthtest = 0` turns it off), with DuckStation's PGXP depth buffer as the model.
The game sorts by average depth, so now and then it draws the ground over the bamboo shoot by the
waterfall, a shutter's edge in front of the clinic wall, the side of a step over the beach ladder.
With the test, a solid 3D pixel is not drawn where a 3D polygon, or a 2D object at its anchor's
depth, drawn before it is more than 0.2% nearer. As in DuckStation, 2D objects (the tree stumps:
their roots reach below their anchor, in front of the ground; people and their shadows) and
see-through pixels keep the game's order, and a solid polygon at least 4096 farther on average than
the one before starts a new layer (the next frame) that earlier drawing doesn't hide. Depth comes
from a plane per triangle: one plane for a bent quad put the river bank's quads in front of the
water drawn over them. With Vulkan the same test runs per pixel on the GPU: parallel-psx then draws
everything in the game's order (not sorted by state) with a depth buffer of 1/w kept across render
passes. A solid 3D triangle is drawn where the depth there is at most 0.2% above its own and leaves
its depth: as the test value differs from the one left by the margin, that takes two passes (where
it passes, marked in the stencil, then there the depth: the farther of a quad's two planes, divided
by 1.002). 2D objects at a projected point leave their anchor's depth, other solid pixels 0; a new
layer clears the buffer. At 8x it costs about 0.23 ms per VBlank (2.36 to 2.59 ms, a whole recorded
session replayed unthrottled; the per-command moves it replaces cost about as much); with the test
off, parallel-psx runs as before.

## 2D objects on a 3D field

Stumps, rocks, weeds, flowers, villagers and the player are not 3D models. The game
projects each object's 3D position with the GTE and draws a flat sprite (a rectangle or a
few quads) at the resulting whole-pixel position.

**Finding: why field objects "hop" or warp.** With PGXP the 3D ground scrolls smoothly, but
the sprites standing on it still move in whole-pixel steps, so they drift against the ground
by up to a pixel and then jump back. The same happens in emulators (it was reproduced in
DuckStation with every option); it is how the game works, and at native resolution the
ground wobbles too, which hides it.

**Fix: sub-pixel anchors.** Hooks emitted by the recompiler (see
[TECHNICAL.md](TECHNICAL.md#the-recompiler-toolsrecomppy)):

| Address | Routine | Hook |
|---|---|---|
| 8001DFD4 | object projection | records each anchor: whole-pixel position → sub-pixel offset (and depth scale) |
| 80016280 | rectangle sprite builder | looks its anchor up on entry and tags every word it writes |
| 800165D8 | multi-part quad builder (villagers) | same |
| 80016C08 | single-quad builder (the player) | same |
| 800D93C8 | farm field object loop | big stumps and boulders are drawn at the anchor plus a y offset; that point is registered as an alias of the anchor (800D9590) |
| 80024A4C | HUD icons | deliberately not tagged (widescreen tags them as HUD); but the round shadow the festivals and minigames draw under each character with it (800248E8, at the character's point) takes that point's anchor: as HUD it was squeezed towards the middle of the wide picture, away from the feet |
| 800D7144 | item builder | what the player holds over its head (called for it by 800C9F20, the player's held item routine, at the player's position plus an offset) is tagged with the player's anchor; an item put down or thrown (drawn through 800D6F78 by the jal at 800CC3FC, at a point that routine projected) with its own anchor; item icons in menus aren't tagged |

A sprite rectangle whose position word carries a tag, or a quad whose corners all carry the
same tag, is drawn in the upscaled copy shifted by the anchor's offset, rigidly, by whole
upscaled pixels, so the pixel art stays crisp. Untagged sprites and tags that no longer
match are drawn as before.

**Finding: objects seem to grow when you walk away.** The sprites have one fixed size (a
big stump is a single 56×47 rectangle, the boulder 60×42), and the PS1 cannot scale
rectangles, but the ground under them is in perspective. Measured on the farm, a real 3D
object would be about 71% of its mid-screen size at the top of the view and 122% at the
bottom. Walking away from a stump moves it up the screen, where the ground shrinks but the
stump doesn't, so it looks bigger. With the wobbly original ground this was hard to see.

**Fix: depth scaling** (on with `pgxp`; `--no-sprite-depth` on the command line turns it off). Each tagged sprite is also scaled
about its anchor by

    s = depth where the projection centre's ray meets the player's ground level
        ---------------------------------------------------------------------------
                                  depth of the anchor

The numerator comes from the player's anchor while the camera follows the player (the
projection writes each object's screen position through a0, and a0 = 80128B88 is the player's)
and `gte_ground_scale`, which computes
from the GTE's rotation matrix the depth where the centre ray meets the horizontal plane
through a point (the plane normal in view space is row 1 of the matrix's inverse, so a scaled
matrix doesn't matter). Sprites at the centre of the view on the player's level keep their
drawn size, and everything else follows the ground. Checked against the game: for the ~150
ground objects of a farm frame, the depth where the centre ray meets their level came out at
the same value (9866) for every one, and the player's level gives 9866 on the farm, in the
village and on the beach. Scaled sprites are sampled nearest-texel, so they stay sharp; their
pixels become slightly uneven.

**Finding: objects resized when the player climbed or jumped.** The first version used the
centre ray's depth on each object's *own* level. The camera follows the player at a fixed
distance, also up and down: climbing the ladder to the hot spring lifts the camera, so the
centre ray meets the ground below much further away, and a stump down there grew and shrank
as the player went up and down; every jump made all the ground objects grow by up to 5% and
back. Measured against the player's level, which the camera keeps at the same distance, an
object only changes size when its own distance does: in a recorded farm session the
reference stayed at 9866, within 0.6% (the camera lags a jump slightly), through jumps and
the stairs to the beach, and a boulder near a jump now shrinks smoothly as it moves up the
screen instead of pulsing.

**Finding: the player and villagers snapped to their size after area changes and in
cutscenes.** A second version took the smallest reference of the player's last 8 projections
(the player's object also projects its shadow, which lies below the player while it jumps),
and fell back to each object's own level when the player hadn't been projected for a few
frames. Arriving in town, the player is first projected away from the centre with a 4% smaller
reference, which the minimum kept for 8 projections before the size jumped back; in cutscenes
the camera doesn't follow the player, and the switch to the fallback made villagers jump in
size. The reference is the camera's distance to the player's level, so it is now measured only
while the camera follows the player (its anchor within 2 pixels of the projection centre,
which the shadow never is), smoothed (1/8 per projection), and otherwise kept: in cutscenes, at
the edges of a map and while changing areas, objects scale smoothly with their own distance,
like the 3D world. Before the first measurement, each object's own level is used.

## Widescreen

Unlike the other options, widescreen changes what the game sees, because the game has to draw
more of the world. The GTE scales the screen X of every perspective transform by
(4/3) / (W/H) about the projection centre (3/4 for 16:9), so a wider view fits the 320 pixels
the game draws, and the frontend shows the picture stretched to W:H. The game culls and sorts
with the squeezed coordinates, so it draws what a wider screen would show.

- **2D objects keep their shape.** People, stumps and rocks are flat sprites of a fixed size
  at a projected point (see above): the squeeze moves their anchor but not their width, so
  stretched to 16:9 they would look a third too wide. In the upscaled copy every tagged
  sprite is squeezed by the same factor about its anchor (nearest texel, like depth scaling;
  at upscale 4 and 16:9 a texel is exactly 3 pixels wide). This needs upscale 2 or more but
  not PGXP: without PGXP the anchors are recorded with no sub-pixel offset.
- **Screens without 3D stay 4:3,** except the title screen, the full-screen menus and the map
  (below). Videos and "Now Loading" are 2D pictures. The picture is shown wide while the game projected at least 32 vertices in one of the last 10
  frames, and never for 24-bit video. "Any projection" is not enough: with the full-screen
  Start menu open the game still projects one vertex every other frame (against ~2,600 for
  the house), and the menu came out stretched.
- **Area changes stay wide.** Leaving an area, the game stops drawing 3D and fades out the
  last picture, then shows black or "Now Loading" (97% black). Switching to 4:3 as soon as the
  3D stopped squeezed the fading room for a moment. Once wide, the picture now stays wide
  until a picture without 3D that is mostly not black follows a black one (at least 90% of
  the pixels with red, green and blue at 0 or 1): the Start menu is less than 13% black from
  its first frame after the fade. In the new-game intro and the village tour the only
  switches left are for the Start menu, on its first frame and on the black frame after it.
- **Full-screen menus and the title screen fill the wide picture** (upscale 2+), from their
  first frame. Every full-screen menu (toolbox, Start menu, memory card screens) draws the same
  scrolling background of 24 × 24 animal tiles: 800223D4 tiles the screen (x −12…344, 15 tiles a
  row) through a callback that builds each tile with the sprite builder, so the tiles are tagged
  while it calls it (jalr at 80022498). The four animals take turns and each row starts one
  later, so the pattern repeats every 96 pixels across (diagonal stripes, scrolling diagonally
  one pixel every fourth frame). The title screen's background (800B944C in GF_TITLE) is a
  320 × 240 meadow drawn whole at 0,0 and twice more as see-through 3 × 3 grids of itself that
  scroll, so it repeats every 320 pixels; it is tagged the same way. The Natsume logo before it
  (800B9324) is one sprite over a white screen clear, which covers the wide picture as it is: the
  logo is tagged with no background to repeat, so the screen is wide and the logo keeps its 4:3
  shape (the black after it stays wide too, so the intro never switches). The map screen (SELECT)
  is one 320 × 240 picture in quads (the map in its clouds and a row of cloud strips under it),
  drawn by the field code's calls at 8011ED54 and, while it fades in and out, 8011E72C,
  8011E7C4, 8011E86C and 8011E97C: tagged with no background to repeat, it is squeezed like the
  HUD, and the sides beside its quads at the left and right edges are white, modulated by the
  quads' colour so they fade with it. Its edge texels drawn on out to the sides made streaks (the
  clouds' edge is white and light grey, and on the right the sea runs off the picture, cut there
  as it is at 4:3). In the upscaled copy each
  background tile is squeezed about the middle, like the HUD, and drawn again a period, two
  periods, … to the left and right to fill the sides; the drawing area shows the tile where it
  is, the period left of it only the copy one period left, and so on, so every pixel gets
  exactly one copy (the title's see-through grids aren't blended twice) and the sides scroll
  with the middle without seams. Everything drawn after the background (windows, text,
  cursors, icons, selection boxes, the title's logo, flowers and animals) keeps its 4:3 shape in
  the middle, like the HUD (a full-width rectangle, such as a fade, stays full width). The
  native VRAM, and so the game, is unchanged. The game builds a frame while the previous one is
  shown, so the GPU notes, for each drawing buffer (top or bottom of VRAM), whether the frame
  last drawn there had such a background, and the picture is wide when its buffer holds one:
  the toolbox, which opens straight from the room, stays wide throughout. A picture without
  3D after a menu (black, "Now Loading") is 4:3 as before. Before, these screens were shown at
  4:3.
- **The HUD keeps its 4:3 shape, centred.** The clock, dialogue boxes, portraits and text over
  the 3D view are squeezed back by the same factor about the middle of the picture (the drawing
  offset plus half the display's width; not the middle of the drawing area, which the toolbox
  and rucksack narrow to their help box to clip its text: it came out 5 pixels right), in the
  upscaled copy (upscale 2+), so they keep their size and sit in the middle 4:3 area of the
  wide picture. They are found by the routines that build them, traced by recording which
  function wrote each GPU command in a frame with the clock and one with a dialogue: window
  background (800153BC, a gouraud quad), border lines (8001530C, `LINE_F2`), corner pixels
  (8001526C), one text glyph (80019070) and portraits (80019E80) tag everything they write;
  the clock's icon comes from the shared sprite builder, which is tagged while the HUD icon
  routine (80024A4C) calls it (jal at 80024AB8). The full-screen colour tint of the time of
  day (8001316C) is not HUD and stays full width. The same routines draw the full-screen
  menus, which are shown at 4:3, so the HUD is squeezed only while the game is in a 3D scene,
  by the same test that shows the picture wide (32 projections since the last frame, or in
  one of the 10 before), asked when the GPU draws the HUD. Asked when the HUD was built, the
  first frame after every black screen (changing areas, closing a menu) showed the clock
  stretched: the game builds its HUD before it projects the frame's 3D scene. Menus, the Start
  menu's fade in and out, an area change and the way back into 3D were checked frame by frame.
  Without upscaling the HUD stays stretched.

  Some HUD comes from the shared sprite routines that also draw the world: the arrow at the
  end of a dialogue page (the dialogue system, 800225C4, through 80015C50) and the item slots
  of the bag (the field code's bag menu, 800FAB18). Every traced frame draws the world first
  and the HUD last, as one block, so once a HUD-tagged primitive was drawn in a frame, untagged
  rectangles and lines after it are HUD too, except ones covering the whole width (the bag's
  full-screen dimming). So are flat 2D polygons (no projected vertex): the rucksack's selection
  box, shown once an item is picked, is four textured quads. The rule starts over at every
  VBlank and never applies to projected 3D polygons.
- **What the player holds keeps its shape.** An object picked up and held over the head is a
  sprite drawn at the player's position plus an offset, which nothing tagged, so it came out a
  third too wide. It now takes the player's anchor (sub-pixel offset, depth scale and the squeeze
  about the player), like the player's own sprite, so it stays in shape and centred over the
  player, and with PGXP it moves smoothly with the player instead of in whole pixels. Put down
  or thrown, the item is drawn by another routine at a point it projects, so it takes that
  point's anchor, like the objects lying in the field.
- **Balloons, the "Here!" hand and the Harvest Sprites' crops keep their shape.** A character's
  balloon (the hearts, "!", arrows; 80107E2C, called by the routines of the people, the animals
  and the player), the hand pointing at the player hidden behind a wall ("Here!", the player's
  routine, jal at 800CA340) and the crop a Harvest Sprite holds up after harvesting (the
  sprite's routine 800D001C, jal at 800D00FC) are drawn with the sprite builder at the
  character's projected point raised by 16 to 50 pixels, a point that was never projected itself. Its anchor wasn't found, so they were drawn
  untagged, a third too wide at 16:9 (more at 21:9). While these calls build, the builder
  takes the nearest anchor straight below the point (same x, up to 64 pixels lower): the
  character's, so the balloon is squeezed (and depth scaled) about the character like its sprite.
- The PGXP positions and the depth scale use the squeezed coordinates (the ground scale
  undoes the squeeze to get the view ray).

**Finding: saw-tooth gaps at the sides.** With only the squeeze, black wedges appeared at the
left and right edges of the farm (small at 16:9, a saw-tooth down both sides at 21:9). The
model renderer (8001C0D4) skips each part of a model, such as a piece of the ground, unless
its centre (a single point) passes the test at 8001C1C0: the direction from the camera, against
four planes at 80061EA8. Those planes are rebuilt every frame (8001D348) by turning the camera
matrix by four angles at 800491E0. On the farm they are 2156 and −108 (180° + 9.5° and −9.5°,
a little wider than the 4:3 view's 9.1°) for the sides, and 93 and 1962 for top and bottom.
A hook on the two loads of the side angles (8001D45C, 8001D4A4) widens them so that their
tangent grows like the view (−108 → −143 for 16:9). The polygons' own screen test (8001D21C)
is loose (x −20…398) and works on squeezed coordinates, so it needs nothing.

**Finding: field objects popping in at the top corners.** On the farm, weeds, rocks and
branches in the top corners of the wider view appeared and disappeared as the view moved. The
farm's field object loop (800D93C8) draws only the tiles within 3600 units of the view's centre
(a 19 × 19 tile square from 800D92FC, enough for 4:3). A hook where that returns (800D9414)
widens the square like the view: 3 tiles more on each side at 16:9, 7 at 21:9.

**Finding: black sky in the top corners at the summit.** At the summit of Mother's Hill (maps
60–63, one a season, the same model) the top-right or top-left corner of the wider view was
black, with grey bits of see-through cloud in it, depending on which way the camera looked.
Only with widescreen; precise culling and PGXP made no difference. Nothing was culled there:
the sky is a flat wall in the area's model (parts 85–101 of 102: 8 rows of 32 quads, about
17,400 deep, behind the far mountains), made just long enough for the 4:3 view. Looking at
its right end it reached x 279 of the squeezed 320 (319 unsqueezed), at its left end x 23
(−23), and past it there was only the clear colour, under the see-through cloud ring and haze,
which go on further. The wall is regular: its columns are 376 apart along x + z (−12,948 to
−932), its texture repeats every 4 columns (u 0 at the left end, 126 at the right one) and its
vertex colours change by row only. A hook at the end of the renderer's loop over the parts
(the last pass's delay slot, 8001C18C; `runtime/summit.c`) draws the quads of each end's last
4 columns again (a run or two of the polygons of 9 parts), moved out along the wall by 1, 2, …
periods. A period is 748 or 752 in x and in z depending on the row (the vertices are rounded);
moved by 752 the copies left a gap of up to 4 at each joint, which Vulkan's SSAA showed as a
darker line in the sky, so they move 748 a period and overlap by a few units where the texture
is the same. A copy is the part drawn by the renderer's own routine (8001C37C) with
the GTE translation moved and the part's polygon range narrowed (both put back after), and only
once the renderer's test (8001C1C0) finds the middle of its quads in sight; it stops at the first
distance where no copy is. The wall goes on seamless, the picture is the same bit for bit outside
the old holes, and with widescreen off nothing changes. The model in RAM stays as the disc has it,
so a save state made before works the same. In 8 scripted walks around the summit no pixel of
the clear colour is left in the upper half of the sides; with Vulkan the time is the same, and
the CPU renderer at x4 takes 2–3% longer there, for the corners it now draws.

The game draws more, but it doesn't slow down: it flips the same number of frames (30 per
second) at 4:3, 16:9 and 21:9 on the farm and through the village tour.

**Finding: black corners where the area ends.** What remained black at the sides (besides the
summit's sky, above) was the edge of the area (the farm's south bank, the road from the farm, the
town's ends), which a 4:3 camera never shows: the camera stops where a 4:3 view stays inside the
area. It isn't culling: with the parts'
test (8001C1C0) always passing, the black pixels are the same, one for one. The area's ground is
one model (80128818) whose objects are the cells of a grid of 1600 (x, z), and past the last cell
there is nothing to draw.

**Fix: the ground carried on (`edgefill`, on with widescreen; runtime/edgefill.c).** Once the
model renderer has drawn the area (a site hook before its last call, 8001C194), the ground of
each column of cells at the edge is drawn again outside it, one, two, ... cells out (and
diagonally from the corners), where the area has no ground of its own: through the game's own
object renderer 8001C37C, one polygon at a time, with the GTE translation moved by the shift, so
the copies are sorted, PGXP-precise, depth-tested and get in-between pictures like the rest.
- Ground is a polygon at most 45° steep, with no such polygon under its middle and at most 600
  above the column's lowest: grass, roads, water and banks, not walls, fences, lamp posts, hedge
  tops or roofs (a first try copying whole cells repeated lamps, hedges and a house). Worked out
  once per area, which is known by a hash of its objects (every area loads at the same address).
- A copy is raised or lowered by the rise across its column (up to 400 a cell), so it meets a raised
  edge, such as the bank along the farm's south side, instead of leaving a black step under it.
- Only copies whose box can be in the widened picture, one per spot of the grid, nearest first.
- The game's primitive buffer (96,000 bytes a frame, at +292 of the drawing set *8005E3C0, next
  free byte at +280) has no check of its own: the copies stop 16,000 bytes short of its end. The
  area takes 27 to 52 KB, and the rest of the frame only a few hundred bytes (sprites and the HUD
  are built elsewhere).
- Only in the open-air areas (the area's kind, 800A0466: the farm, the road from it, the village
  and the Poultry Farm, the way up the mountain, the town's streets, Rose Square): copies of a
  room's floor would show outside its walls. Areas not seen yet are left as they were.
- No game time is counted, and the registers, the GTE, the polygon count (gp+628) and the stack
  words it uses are put back: only the primitive buffer and the ordering table differ, so the
  game plays the same (a replay with it stays in step, the 4:3 middle of the picture unchanged),
  but recordings and co-op carry `edgefill`, and recordings made before it replay without it.

Replaying a 21:9 recording through the farm, the road, the village, Rose Square and the town at
upscale 4: outdoor pictures with black at the sides went from 82 of 148 to 27, and the black share
of the side strips from 2% to 0.2%. What's left is a hole inside a cell (the town's east end has
ground on part of a cell only) and slivers.

## Frame interpolation (in-between pictures)

The game builds a new frame every other VBlank (30 a second) and shows each one twice. With
`interp = 1` the second VBlank shows a picture halfway to the next frame, so the camera and
the 3D scenery move every VBlank.

- **The next frame is already drawn by then.** The game flips to the frame it drew last and
  sends the next frame's drawing commands right away (DrawOTag after VSync), so on the second
  VBlank of a frame the next one is complete in the other buffer. The in-between picture is
  that next frame redrawn with the camera half a step back: no extra latency, and the real
  frames are shown exactly as before.
- **What is recorded.** For each drawing buffer, the commands of the last frame drawn into it,
  with each word's RAM address and PGXP word, the GPU state when it began, and its camera.
  The camera is the GTE matrix and translation used to project the player's anchor (8001E02C):
  that is the world-to-view transform, whose translation changes as the camera follows the
  player.
- **The redraw.** Every precise vertex (screen x, y and depth) goes back to view space, through
  P' = Rm Rc^-1 (P - Tc) + Tm with the camera halfway between the two frames, and is projected
  again. Sprites at projected points move with their anchor the same way; the player's own
  sprites (the camera follows the player) move by half of the player's step on screen.
  People, animals and animations are still drawn as in the next frame, so they move at 30
  pictures a second.
- **Not for every VBlank.** Menus, videos, camera cuts (rotation, a big jump, a different
  projection) and frames the game took longer than two VBlanks for get no in-between picture.
  When a frame stays up a third or fourth VBlank (the game slowing down), the in-between
  picture stays too, rather than stepping back.
- **Three worker threads.** Redrawing a frame costs about as much as drawing it (about 15 ms
  at upscale 4 on the farm), so three threads draw a third of the picture each while the game
  goes on. Each has a GPU of its own: `gpu_replay*.c` compile `gpu.c` again with the public
  names renamed, and keep their variables in sections of their own, aligned to whole cache
  lines (a worker's sprite offsets had ended up in the same cache line as the GTE registers).
  The game never waits for them: a picture that is not ready in time is replaced by the real
  frame.
- **Where the threads run.** On a hybrid CPU with the Balanced power plan, Windows parked all
  performance cores but one, so the game's thread and the workers took turns on one or two
  cores and every in-between picture cost the game the time of drawing it (slowdowns by the
  waterfall). Each worker now has a performance core of its own and the game's thread the
  others (`cpu_place.c`, hard affinity, which Windows honours on parked cores by waking them).
- **Pacing.** The frontend waits until a VBlank is due before it renders and shows that
  VBlank's picture (it used to show it first and wait afterwards). The pictures then come at
  even intervals however the game's work is spread over its two VBlanks (drawing a frame can
  take longer than one), and an in-between picture has a whole VBlank to be drawn.

Measured with replays paced in real time (the waterfall west of the farm, the heaviest place
found): the game keeps its full speed with `interp` on, and the in-between pictures are ready
in time at upscale 2 and 3. At upscale 4 by the waterfall the game's own drawing already takes
more than a frame's time, so there it shows 30 pictures a second.

## Texture packs

A texture pack is a folder of PNG images, `textures/` next to the game, that the upscaled picture
uses in place of the game's own texels. It covers the 2D sprites: the player, villagers, animals and
items (quads built at a projected point), and every textured rectangle (stumps, rocks, weeds,
branches, water drops, the clock, text, icons, menus, the title screen). The 3D world (ground,
buildings, trees) has packs of its own (see "3D texture packs" below). The native VRAM is drawn as before (the game reads it back and
samples it), so the game sees no difference: with a pack the RAM and VRAM stayed identical to a run
without one, and with no pack the pictures are the same as without the feature.

**Finding: the player's frames move around VRAM.** The player is one textured quad (`POLY_FT4`,
8-bit, opaque, not tinted) built by the single-quad builder (80016C08) and tagged with the player's
anchor. The game uploads the current animation frame for every frame it draws, into one of two
slots of the texture page at 960,256 (x 960 or 992, one per drawing buffer), with its palette in
row 485 or 486. The quad's UVs span the uploaded image, last texel included (`0..35 × 0..44` for a
36×45 frame); facing left swaps the U of the corners. The VRAM address and the palette row change
every frame, so a frame can only be recognised by what it looks like. Field objects are plain
rectangles from texture pages loaded with the area (rocks 32×26, weeds 32×24, branches 24×23 at
704,0 on the farm), text is one 8×12 rectangle per glyph.

**The key.** The GPU reads the texels a sprite is drawn from through its palette and hashes their
size and the 16-bit texels (FNV-1a, 64 bits):

- a quad tagged with a sprite anchor (sprite quads at projected points; recorded whenever upscaling
  and PGXP, widescreen or a pack is on): its UV box, smallest to largest UV, both included;
- a flat 2D quad (no tag, and with `pgxp` no corner projected by the GTE: the title screen's flowers,
  horse, dog and sleeping farmer, its pointer; the HUD's quads), or a quad the widescreen squeeze tags
  as HUD: its UV box the same way. Without `pgxp` such quads can't be told from the 3D world's, and
  stay as they are;
- a textured rectangle: its `w × h` texels from its UV (not flipped ones, see the limits).

The same picture gets the same key wherever it is in VRAM, with whichever palette row holds its
colours, and mirrored or not. Every rock shares one key. A replacement is `textures/<key>.png`, e.g.
`textures/74c3cd670f0ebe99.png`. The recorded session (title screen, house, farm) used 120 different
textures: 33 frames of the player, 43 glyphs, the farm's objects, tools, icons, menu tiles and the
title screen's pictures.

**Making a pack.**

1. Play with `dumptextures = 1` (or `--dumptextures`). Each texture not seen before is written once
   to `textures/dump/<key>.png`: an RGBA image at its original size, transparent where the texel is
   0. Files already there are not written again.
2. Draw the images anew at any size, keeping the shape (4× the dump is exactly one image pixel per
   screen pixel at `upscale = 4`). Pixels with alpha below 128 are transparent. Save as 8-bit RGB or
   RGBA PNG in `textures/`, under the dump's name. Leave out what you don't redraw. A pack can be
   kept in folders of `textures/` (e.g. `textures/sprites/`): every folder is read but `dump/`,
   `portraits/` (the downloaded portrait pack, switched on its own) and `3d/` (the 3D pack).
3. Play with `texturepack = 1`. The images are read when the game starts; the log says how many.
   **Ctrl+R** reads the pack's folders again while playing (the 3D pack's and the portraits' too):
   an image saved since, or new, is shown from the next picture, so a pack can be drawn with the game
   beside it. Only files whose contents changed are read again; a message says how many images
   there are. It happens between pictures, once the drawing threads and the in-between pictures are
   done; then the GPU's and Vulkan's caches of pack images start again (`g_texpack_gen`). The images
   before aren't freed (a picture being shown may still use them): a few MB per reload of a big pack.

**One sprite, several textures.** A replacement covers one texture, and the game often draws what
looks like one sprite from several: each animation frame is its own (Karen walking: about five),
the shipping bin on the ground (36×36, page 704,0) is another picture than the bin the player
carries (32×32, page 960,0), and a wife in the house is drawn from a sheet of her own. Each needs
its own image, or the sprite switches between the new and the original look as it moves.

**A pack from sprite sheets.** `tools/texpack_from_sheets.py SHEETS DUMPS OUT [--scale N]` writes,
for every dump whose shape is a frame of one of the sheets (mirrored or not, within 1% of its pixels,
colours within 20 a channel on average), that frame as `OUT/<key>.png`. The game's people are
16-colour versions of frames that exist in more colours elsewhere; with such sheets, every dumped
frame of them is replaced without drawing anything (a recorded set: 336 of 1345 dumps, all of married
Karen's frames in the house among them). Only dumped frames get one: the sheets on the disc are
compressed, so the keys come from what was played with `dumptextures = 1`. The sheets are not in
the repository.

**Original art fixes** (`artfix = 1`, the default; `--no-artfix`). Some palettes on the disc are
broken: the bin on the ground has a blue entry (`c822`) and a navy one in its weave's holes, which
the carried bin has transparent. When an upload puts such a palette in VRAM (all 16 colours equal
to one in gpu.c's `art_fixes`), its broken entries are made transparent before anything draws with
it, in both renderers. The texture's key changes with it (the bin on the ground: from
`048a1ea1b87622a5` to the fixed picture's). Married Karen in the house cannot be mended this way:
that sheet is drawn anew with fewer colours (no white: eyes and shirt), its white pixels share an
entry with her skin.

Redrawn dialogue portraits (the 80×80 faces in conversations) are a pack of their own in
`textures/portraits/`, same names and format, switched with `portraits = 1` (`--portraits`; launcher:
Video → Redrawn portraits), so they can be turned off without turning off the rest of the pack.
The images (the portraits and the redrawn title logo) are not in the repository: when the option is
switched on, the launcher is opened with it on, or the game is started with it on, the launcher
downloads the pack named by `portraits.json` (at the repository's root, read from `main`), checks the
SHA-256 and puts the images there, with `pack.txt` for the version. Offline, or with a bad file, it
uses the pack written in `launcher.pyw` (`PORTRAITS`).

**Smooth edges.** On the console a texel is drawn or not (colour 0 is see-through), so a pack image
used to be cut the same way: alpha below 128 left out, the rest drawn opaque, each image pixel picked
by the nearest one. An artist's soft edge came out as steps, an image at the game's own size drawn 4×
showed each pixel as a block, and a big image (a 1142×928 weed drawn about 100 pixels wide) lost most
of its pixels, so its outline sparkled as it moved.

- **Semi-transparent pixels are blended** (always): the loader keeps each pixel's alpha (TexImage `a`,
  `pc`), and the upscaled copy mixes what the sprite writes there (its blend, the mask, the depth test
  as usual) with what was there by that alpha (`plot_alpha`). An image without such pixels is drawn as
  before.
- **`smoothsprites = 1`** (the default; `--no-smoothsprites` for pixel art): images are filtered where
  they are drawn scaled. The CPU renderer samples bilinear, weighted by alpha so see-through pixels
  don't darken the edge (`rep_sample`), from the mip level of the size drawn (`make_mips`: halvings,
  colours weighted by alpha), so a cut-out edge too comes out soft. Vulkan's copy of the image is
  averaged over each pixel's area when the image is bigger, premultiplied, and drawn with its own mip
  levels.
- **Vulkan** blends these images only with the depth test on (`depthtest = 1`, the default), where
  primitives are drawn in the game's order (`Renderer::set_ordered`): a replaced sprite marked smooth
  (`HdTexture::smooth`, the shader's `0x1000`) is drawn premultiplied over what is there
  (`ONE, ONE_MINUS_SRC_ALPHA`); the framebuffer's alpha (the mask bit) stays as it was. Without the
  depth test, or on a semi-transparent primitive, it is cut at half alpha as before. The shaders are
  rebuilt with `runtime/vk/build_shaders.py` (glslang 16.6.0 reproduces the committed ones).
- The game's state doesn't change: only the upscaled copy is drawn differently.

**HD images** (`hdimages = 1`, the default). A replaced rectangle whose image has more pixels
than the picture gives it (the 320×320 portraits below upscale 4, the title logo) is shown again
over the picture at the window's own resolution, so it is as sharp at upscale 2 as at 4. The GPU
(gpu.c `HdRect`) keeps where each one was drawn and the boxes of what was drawn over it since (the
text box, a fade): only the parts nothing covered are shown again (`gpu_hd_pieces`); a covered
part, or one under too many boxes, shows as drawn. In the picture itself it is drawn a little
thinner (`texpack_thin`), so none of it shows around the sharp copy. The CPU renderer's window
draws the pieces with SDL; Vulkan composes the picture at the window's size with them over it
(`hd_compose`, the scanout's quad shaders, twice with blending: no shader of its own), then copies
it to the window. Display only: nothing the game reads changes (co-op stays in step).
`HMBTN_HDSHOT=k` (testing) also writes each screenshot k times larger with them over it.

A new pack needs no new launcher:
1. Zip all the images (the old ones too), named `<key>.png`, flat (no folders): `portraits.zip`.
2. Make a release (`portraits-v3`, ...) with it, **not set as the latest release**: the launcher's own
   update looks at the latest.
3. Edit `portraits.json` on `main`: a new `version`, the zip's download `url` and its `sha256`
   (`certutil -hashfile portraits.zip SHA256` on Windows, `sha256sum portraits.zip` elsewhere).
Every launcher then downloads it the next time it is opened with the option on.

`tools/texpack_sample.py` makes a sample pack from dumps: each image enlarged 4× with Scale2x applied
twice (smooth diagonals instead of 4×4 blocks). It is made from your own dump, so no game art is
in the repository: `python tools/texpack_sample.py dist/HarvestMoonBTN-Windows-x64/textures/dump/*.png`.

**How it's drawn.** When the key has an image, the upscaled copy of the sprite is drawn as before,
with the same corners (sub-pixel anchor, depth scale, widescreen squeeze, the HUD's squeeze), colour
and blending; only the texel each pixel takes comes from the image, nearest: for a quad the UV at the
pixel's centre mapped from the UV box onto the image (a mirrored quad shows the image mirrored), for
a rectangle the position in it. The UV box is stretched over the whole image: the original 36-texel
frame, drawn at UV 0..35 on a 36-pixel quad, shows 35 texels with one of them twice, while its
replacement shows every one of its columns.

- The drawing threads draw a replaced quad like any other (the image and its mapping go with it; the
  pictures came out identical with 0 and 4 threads). Rectangles are always drawn by the GPU.
- The in-between pictures redraw the recorded frame with the same keys, so they show the
  replacements too.
- A replaced rectangle's upscaled copy is drawn like a depth-scaled one (each target pixel takes the
  image pixel under its centre). That drawing now works out each column's texel once per rectangle
  instead of for every pixel (the same arithmetic, so the same pictures), which halved its cost.

**Finding: almost every texel is "semi-transparent".** The game sets the semi-transparency bit
(bit 15) on nearly every texel of its sprites; it only matters for the primitives it draws
semi-transparent, like the shadows. A dump that kept the bit (as alpha) would look half see-through
in every image editor. So the images carry colour and transparency only, and a replaced pixel takes
bit 15 from the texture's own texel under it: the shadows stay see-through, with or without a pack.
Vulkan does the same in its shader (`primitive.frag`: the image's colour, the texel's alpha); before,
it took the image's own alpha, so on a semi-transparent polygon every replaced pixel blended (the
summit's far hills, whose see-through texels are only their top rows, came out dark and hazy).
Except a 3D image with alpha of its own (any pixel neither opaque nor wholly see-through) on a
polygon the game draws opaque or half mixed (blend mode 0): there that alpha alone decides, opaque
where the image is (the hills' old ridge was see-through texel by texel, so a new ridge painted over
it showed squares of sky). Where the game adds or subtracts (the clouds, whose black adds nothing)
the texels' bit still decides. Where Vulkan cuts an image at half alpha instead of blending it, it
draws the pixels' own colour, not the premultiplied one (a soft edge came out as a dark outline).

A 3D image's seams are its own: the hills wrap round (u 127 is followed by u 0, and the game never
shows the last texel column), so an image whose right edge doesn't run into its left shows a seam.

**What it costs.** Measured in the recorded session at upscale 4 with every sprite replaced: the
hashing takes about 0.05 ms per frame on the farm and 2 ms on the title screen (its pictures are two
full-screen rectangles, hashed again every frame); drawing the replaced sprites about 0.6–0.9 ms per
frame on the farm and 14 ms on the title screen.

**Limits.**

- Only 2D sprites: the 3D world has its own packs ("3D texture packs" below).
- Quads count as sprites only when tagged with an anchor, so 2D quads drawn without one (the
  rucksack's selection box) aren't replaced.
- Flipped rectangles (`GP0(E1h)` bits 12/13) read from another box and are drawn as usual, and so is
  anything drawn with a texture window (`GP0(E2h)`).
- Upscaled picture only (upscale 2+). With `smoothsprites = 0`, nearest sampling: widescreen squeezes a
  4× image onto 3 pixels per texel, so columns of it are dropped (see "Smooth edges" below).
- Replacement colours are 15-bit, like the VRAM; opaque black is drawn as the darkest grey (0 would be
  transparent).
- A small 3D model (the mailbox, the fences) keeps the stepped edges of any 3D polygon; `ssaa` (Vulkan)
  smooths them.
- The same picture with another palette is another key (a recoloured sprite needs its own image).
- All images are read at start and kept in memory.

### 3D texture packs

`texturepack3d = 1` (`--texturepack3d`; launcher: Video → 3D texture pack) draws the 3D world (floors,
walls, grass, water, furniture, the farm's ground) with images from `textures/3d/`, and
`dumptextures3d = 1` (`--dumptextures3d`) writes its textures to `textures/dump/3d/`. They are apart from
the 2D pack (`textures/`, `texturepack`): either can be on without the other. Both need `pgxp` (that is
how a polygon is known to be 3D) and upscale 2 or more.

**Finding: the 3D world's textures are many small images, uploaded a row at a time.** Measured from
boot to the farm: each material (a wall, a floor, the grass, the TV) is its own image (16×64, 8×32,
48×144 halfwords, 4-bit), sent by the game as one `GP0(A0h)` upload per row (`w × 1`, y, y+1, ...) into
the pages around 320..640, 0; their 16-colour palettes are rows at y 245..255. The same image can sit
at another place in VRAM another time. 3D polygons use no texture window.

**What counts as 3D.** A textured polygon every corner of which has a PGXP depth, and no sprite tag
(sprites, rectangles and the HUD stay with the 2D pack).

**The unit and the key** (DuckStation's "textures from VRAM writes" scheme). The GPU keeps a list of
uploaded images (`Up3` in gpu.c): an upload just below the last one, with the same x and width, makes
it one row taller, and an upload 1 halfword wide just right of the last one, as tall, makes it one
column wider (the summit's sky and far hills are sent a column at a time). Anything written over an
image later (another upload, a fill, a VRAM copy, drawing) punches a hole in it (8 holes and it is
dropped). A 3D polygon is replaced when its texel box lies in one image and touches none of its holes.
When no one image holds the box, the images beside each other there (up to 8, none written over) that
together make a rectangle holding it become one more image (`up3_join`): the river's water is two
uploads 8 halfwords wide, and the mine's dug soil reads one texel of the image next to its own. A
polygon inside one of them keeps that one's key. The key is built from:

- U: 64-bit FNV-1a of the image's halfwords (width, then the rows in order);
- P: 32-bit FNV-1a of the palette colours of only the indices the image uses (0 for 15-bit images): the
  colours of the row it doesn't use don't change its key;
- the mode: 4, 8 or 16 bits.

The same material gets the same key wherever it is in VRAM and in every room.

**Scrolled textures** (`up3_copied`). The river's water and the summit's clouds move because each frame
the game copies a strip of VRAM over the texture with `GP0(80h)`, a few rows further on, as two copies
(the part that wraps round to the top). A copy makes the place copied to an image of the texels copied
from (their key, U and P as above), and the second copy of a scroll, beside the first in both places,
joins it as one image whose rows are turned: its row r is row (r + rot) mod h of the strip. When the
strip is part of a bigger image whose other texels are at the place copied to as well (the river's water
is 32 rows, of which the first 31 scroll; so are the mountain streams'), the image is that whole one and
only the copied band of rows turns. A pack has one image for it, as it is in VRAM at the source (the
dump's x, y are the source's place); it is drawn turned
the same way, on the CPU (`rep3_sample`) and on Vulkan (its override's pixels kept, turned with a row copy
when the scroll moves on).

**Files.** A dump is `textures/dump/3d/<U>-<P>-<bits>-<x>-<y>-<w>x<h>.png`, e.g.
`aa3d4ca998ad97cc-d7cbeb0a-4-320-0-16x64.png` (the farm's grass): the whole image decoded with that
palette (`w × 4` pixels across for 4-bit), RGBA, transparent where the texel is 0. A replacement goes in
`textures/3d/` (folders in it are read too) under the same name, at any size (2×, 4×, ...); pixels
with alpha below 128 are transparent, smooth edges as for the 2D pack (`smoothsprites`). The x, y, w, h
in the name say where the image was in VRAM, in halfwords: a save state holds VRAM but not the uploads
that filled it, so after a state is loaded each place named in `textures/3d/` and `textures/dump/3d/`
is looked at again, and taken as an image when its content hashes to a U one of those names has.

**Making a pack.** Play with `dumptextures3d = 1` through the places to redraw (walking into an area
uploads its textures), draw the images anew in `textures/3d/` under the same names, and play with
`texturepack3d = 1` (Ctrl+R shows images saved since, as for the 2D pack). Keep the dumps: their names are where the images are found after a save state.

**How it's drawn.** The polygon is drawn as before (corners, depth, colour, blending, perspective);
only each pixel's texel comes from the image: the polygon's UV at that pixel (perspective-correct with
`perspective = 1`), held inside the polygon's UV range as the console's texel is, mapped onto the
image (`rep3_sample`), filtered with mips by the pixel's footprint with `smoothsprites`; bit 15 comes
from the texel under it. The drawing threads and the in-between pictures draw them too (an in-between
picture keeps the image list of its frame). Vulkan uses its HD texture override (`set_texture_override`)
over the image's whole place in the page, made once at the image's own integer scale with mips
(`VkRep d3`), so wrapping and texel edges stay where they are, in 4-, 8- and 15-bit modes.

**What it costs.** Measured over 760 frames from a save state on the farm (`--headless --unthrottled`,
pgxp, perspective, interp, 16:9, 148 images replacing every 3D surface):

| | cpu, upscale 2 | cpu, upscale 4 | vulkan, upscale 4 |
|---|---|---|---|
| off (as before) | 0.85 s | 1.9 s | 1.2 s |
| `dumptextures3d = 1` | 0.9 s | 2.0 s | 1.3 s |
| `texturepack3d = 1` | 1.9 s | 5.3 s | 1.4 s |

The CPU renderer pays per pixel for the filtered image: about 1.3 ms a frame at upscale 2 and 4.5 ms
at 4 (with 4 drawing threads); `smoothsprites = 0` (nearest) cuts that to about a quarter. Vulkan hardly notices.

**Limits.**

- An image the game put somewhere no name in the folders gives, before a save state was taken, is
  found again only after the next area change (when the game uploads it again).
- Only copies that scroll (or move) a whole strip are followed: a copy of a part of an image, or
  copies that don't join as above, are images of their own, keyed by what they copied.
- A polygon reading over a hole, or across images that don't make a rectangle, is drawn as the game
  draws it.
- The palette is part of the key: the same material in other colours is another image.
- The affine (non-perspective) drawing ignores the texture window (3D polygons don't use one).

### Button prompts

`buttonprompts = classic | ps | xbox | pc` (`--buttonprompts`; launcher: Video → Button prompts) draws
the PlayStation buttons the game shows in its texts ("× Button: Select Item", "press the □ button")
with other pictures, in the upscaled picture only.

**Finding: the buttons are letters of the font.** ○ × △ □ are four glyphs of the 8×12 font at VRAM
896,0 (4-bit; codes 6Dh ○, 6Eh ×, 6Fh △, 70h □; × selects, ○ cancels, △ explains, □ uses the tool),
drawn like any letter: one 8×12 textured rectangle each, in whichever of the font's inks the text has
(all seen so far: the menus' dark ink, palette row 252). The Japanese font has them too, as 12×12
cells 211 ○, 212 ×, 213 △, 214 □ (its two inks seen). There is no text code or picture for the other
buttons: L1 R1 L2 R2, Start and Select are written as letters ("R1 button", "Start button"), and the
"D Button" is a letter D. The text stays as it is (changing it would change what the game draws, and
with it the co-op's check that both games are the same).

**L1 R1 L2 R2** are only on the bookcase's "How to operate" page, as two letters side by side: L or R
(cells 11, 17), then 1 or 2 (cells 65, 66), 8 texels apart. No other text has one of those letters
just before one of those digits, so such a pair is drawn as one button: `gpu.c letter_pair` keeps the
last 512 8×12 glyph rectangles drawn (where, which glyph), and a letter finds its other half among
them, whichever of the two was drawn first; the style's image is put over both cells (16×12 texels)
and cut in two, a half for each rectangle (texpack.c `pair_img`). The page is drawn again each frame,
so both halves are found from its second frame on. The halves aren't drawn as HD images (the two
copies would leave a seam between them). Start, Select ("SELECT button", "Start : View Farm",
"press the Select Button") stay words: "Select" is also a verb, and a word is many glyphs.

**How.** The texture-pack path (`texpack_box`, both renderers): a 4-bit 8×12 or 12×12 rectangle that no
pack image replaces is hashed by its texel *indices* (`texpack_key` of them, not of their colours), so
one hash per glyph covers every ink; `texpack_glyph` compares it with the eight known ones
(texpack.c `glyphs`) and the four letters above. A match is drawn with the style's image like a pack image (smooth, mips, HD
images at the window's resolution). A pack's own image for the glyph wins. The game's state doesn't
change.

**The images** are in `button-styles/` beside the game, drawn by `tools/button_styles.py` (Pillow;
plain shapes, letters and colours): `ps/<cross|circle|square|triangle|l1|r1|l2|r2>.png`, `xbox/<SDL button>.png`
(a b x y back start leftshoulder ... lefttrigger righttrigger) and `pc/<SDL key>.png` (key caps: letters,
digits, F keys, arrows, Return, Space, Backspace, Tab, Shift, the keypad...). `xbox` and `pc` show the
first `pad_*` / `key_*` binding of each button (`pad_cross = a` → A, `key_cross = X,Space` → X), so
they follow the player's bindings (read when the game starts). A file's name is the binding's: lower
case, a space as `-`, other characters but a-z 0-9 as `_` and their hex code (`Right Shift` →
`right-shift.png`). Each is an 80×80 square; the game puts it over the glyph's box (8 texels wide from
1.5 down in a 8×12 cell, 10 from 1,1 in a 12×12 one, 14 from 1,-1.5 over a letter pair's two cells:
`button_cell`). A binding without an image
(`unknown key`, a missing file) leaves that glyph as it is, with a warning in the log.

**Limits.** Upscale 2 or more (like texture packs). The four face buttons and L1 R1 L2 R2 (see
above). Checked in the USA game (menus' legends, the "How to operate" page, both renderers, upscale 2
to 8) and against the Japanese game's
drawn glyphs (its dumps). The translations' fonts (pt, id, de, es) were not checked: one whose
button glyphs differ from the USA ones (the Spanish font has its own ink order) keeps them as they
are until their hashes are added to `glyphs`.

## True colour (`truecolor`)

The game lights its 3D models per vertex (Gouraud shading) and the GPU multiplies each texel by the
interpolated colour. The console keeps 5 bits a channel of the result, so a gradient across a face
comes out as diagonal bands, one per 5-bit step, broken up by the 4×4 dither when the game turns
dithering on. The original textures are noisy enough to hide it; a texture pack with flat colours
(a fridge redrawn in one grey) shows it plainly. `truecolor = 1` (the default) keeps 8 bits a
channel in the upscaled picture, as DuckStation's True Color does, and doesn't dither it. The native
VRAM the game reads is drawn as before (RAM and VRAM stay bit-identical), and with `truecolor = 0`
the pictures are exactly as before.

- **CPU**: the upscaled copy stays 15-bit; beside it, `Target.lo` holds per pixel the 3 bits below
  each channel's 5 and a 7-bit check worked out from the 15-bit colour (`tc_store`). Gouraud and
  modulated (textured) opaque pixels of polygons write it; everything else (sprites, fills, copies,
  blending, the seam pass) leaves it alone, and the check no longer matches, so those pixels show as
  before (1 in 128 still match: off by less than one 5-bit step). `convert_row` shows a pixel whose
  check matches from its 8 bits. The drawing threads and the in-between pictures (`interp`) carry it
  too. Cost: 4 MB (upscale 2) or 16 MB (3–4) more memory, twice with `interp`; about 0.9 ms a frame
  at upscale 4 on one drawing thread (the house).
- **Vulkan**: parallel-psx already draws into an RGBA8 upscaled framebuffer without dithering; the
  steps came from `scanout_vram_to_texture` copying the picture into a 15-bit image. With true colour
  it copies it into an RGBA8 image (`Renderer::truecolor`; not the seam pass's tag pictures, whose
  colours are tags). No measurable cost.
- Texture pack images (2D, 3D, the HD overlay) keep their own 8 bits a channel too: with true colour
  the loader keeps each pixel's colour (`TexImage c8`, and `m8` for its mips) beside the 15-bit `px`,
  the CPU's samplers give it with the texel (`rep_at` .. `rep3_sample`, `modulate_c8`, smooth edges
  mixed in 8 bits in `plot_alpha`), and Vulkan's override images and the HD overlay are made from it.
  Which pixels show still comes from `px` / `a`. A pack colour shows as its PNG value (before: its 5
  bits widened, up to half a step off).
- Not covered: semi-transparent pixels (blended in 15 bits).
- Gradients come out about half a 5-bit step brighter on average than the console's, which drops
  the bits below the 5; neutral lighting (808080h) is exactly as before.

## Smooth edges (`ssaa`)

At upscale 2–8 the 3D edges are still hard steps, one picture pixel each: small models with
long slanted edges (the mailbox, fences, the roofs) show them most. `ssaa = 1` (Vulkan, upscale
2–4) supersamples: the renderers draw at twice the upscale (x8 at upscale 4) and each picture is
shrunk to the upscale with a linear blit at exactly half the size, which is the average of each
2×2 pixels. Everything else stays at the upscale (sprite moves, texture pack images, HD images,
what gpu.c sees), so the depth test, the seam pass, texture packs, HD images, widescreen and the
in-between pictures work unchanged; only the HUD squeezed in 21:9 gets a little softer where its
texels fall between pixels.

**Why not MSAA.** parallel-psx ships MSAA, but its textured shaders read VRAM per sample
(`gl_SampleID`), so they run per sample, as costly as supersampling; the depth test refuses it
(`set_ordered` needs a single-sample depth buffer and its second pass), and the tag renderers of
the seam pass must not be multisampled.

**What it costs** (Intel UHD 630, a recorded session on the farm, the GPU's time per picture):

| | per picture |
|---|---|
| upscale 3 | 5.3 ms |
| upscale 4 | 6.3 ms |
| upscale 2 + ssaa (drawn at x4) | 5.4 ms |
| upscale 3 + ssaa (x6) | 10.5 ms |
| upscale 4 + ssaa (x8) | 17.5 ms |
| upscale 8 | 23 ms |

With the 60 fps camera (`interp`) a picture must take under 16.7 ms; on such graphics upscale 3 +
ssaa does, upscale 4 + ssaa shows 30. Each picture is copied out of the upscaled VRAM as only its
display area (`scanout_vram_to_texture` with an area): copying the whole of it (4096×2048 at
upscale 4, 8192×4096 with ssaa) took half of the time above before.

## Testing method

- `--record FILE` saves the pad input of a play session; `--input @FILE` replays it
  deterministically (`--headless --unthrottled --shots N --shotstart F --dumpram F` for
  screenshots and RAM/VRAM dumps). The recording starts with `fastcd=` because faster
  loading changes timing: an early wrong diagnosis came from replaying a recording made
  with `fastcd = 1` without it, so the replay went somewhere else entirely.
- Every option was checked for game-state identity (RAM + VRAM dumps compared with a plain
  run) and with unit tests in `runtime/tests/` (upscaled texel sampling, PGXP vertices,
  perspective, sprite shifting and depth scaling, the ground-scale formula, the widescreen
  projection, sprite squeeze and frustum angles, texture pack PNGs, a replaced quad and
  rectangle). Widescreen changes the game state on purpose; with it off the game state is
  unchanged.
- Interpolation only changes what is shown. The in-between pictures were compared frame by
  frame across 1, 2 and 3 worker bands (identical) and checked against the frames before and
  after (the scenery moves halfway); speed was measured with replays paced in real time from a
  given frame, since an unthrottled replay never leaves the game idle and hides when pictures
  are due.
