Never make or keep secret plans. Tell the user what you will do before acting. Save project memory only when the user explicitly asks.
# flightsim

flightsim's own memory (root AGENTS.md's rules hold here).

## The jet on the curved Earth, over earth_terrain — live list (Dec 4 2026)

his: flightsim flies over earth_terrain's world (the WGS84 ground,
its plants), with the clouds, on the correct Earth: the physics
module's WGS84 frame and gravity, as the rocket demo flies.
Design: the sim's world stays a Cartesian frame (x west, y up, z
north), now the exact east-north-up frame at an anchor on the
ellipsoid; the anchor follows the jet (moved when it is over a km
away: every object turned and moved into the new one), so y stays
the local up within a hundredth of a degree and the flat-floor
code (wheels, deck, crash) holds. Gravity is physics' J2 gravity
plus the Earth turn's centrifugal and Coriolis, turned into the
frame; height is the geodetic height. The carrier keeps its own
frame at the old fixed origin (368500 E, 6630000 N), turned into
the jet's when used. In order:
1. DONE earth_terrain LandGround.frame_view (a whole view, roll),
   own_sky (false: cleared for the clouds behind). The sea is its
   own (the clouds' sea read its water as the bottom: surf
   everywhere). earth_terrain alone draws as before (shot).
2. DONE flightsim/World.ag FsWorld: the anchor, ECEF to and from
   the frame, J2 gravity with the spin's centrifugal and Coriolis,
   height, the carrier's fixed frame, move (old frame in new).
3. BUILT flightsim on it: gravity, air by geodetic height, the
   ground (or sea) under the jet from earth_terrain's heights
   (land_under: wheels, floor, wing strike), move_world past 1 km
   (jet, MiG, missiles, flyby, camera), carrier through its frame
   (deck, catapult, wake), the MiG's paths laid in it.
4. BUILT LandGround drawn in place of Terrain, its depth to the
   clouds' composite.
5. BUILT the clouds' weather place continuous over moves (run_x,
   run_z). OPEN: the haze at the horizon is earth_terrain's own
   colour, whiter than the clouds' sky.
7. DONE (his: no flat ground) earth is the only world: the
   terrain module, its tours (shores, cliffs, meadows, grass, tree
   walk, ground test), their props and scenarios (Trees, Meadow)
   gone from flightsim; flightsim's Part is FsPart (physics has
   Part). OPEN: replays record frame places (a move between rows
   is not carried); the clouds' shadow and env map on the land.
6. OPEN checked hidden: take-off from the carrier, flight inland,
   a landing on the ground; fps.

## Grass as blades — live list (Dec 2 2026)

his: the grass layer thrown away; dense blades everywhere, the
same tech near and far, larger elements far; plain dirt under.
1. DONE the old grass gone: GrassShell (voxel march), the baked
   patch (grass_field, grass_voxels export), the bluejoint
   carpets near the eye.
2. WRONG, to redo: GrassBlade (Terrain.ag): a blade an instance, a strip
   foot to tip, soft edge over a pixel, dark foot to light tip,
   folded, specular (GGX), AO, translucent from behind, wind.
   Rings round the eye: spacing 3 cm and reach 6 m first, each
   ring twice both, to 3 km; a ring grows in over the finer one
   and thins out blade by blade (no narrowing). Each ring is cut
   to the drawn tiles' parts; blades sit on the land's own
   triangles, morphed as the mesh is.
3. DONE the ground under the grass plain dark dirt (no normal
   map); past the blades' reach the meadow's green. Each table
   row says how much grass it holds (GroundBrush.grass); the
   mats pass stores the share per post (page 1, w).
4. Seen hidden: dense at 1.6, 15 and 70 m; 250 m mostly
   covered. Meadow view GPU 26 ms (25 fps, as before).
   OPEN: a dirt band at the forest edge (~100 m); far strokes
   read as straight strokes from 250 m.
5. DONE (Dec 2), replacing 2 (his: rendered on the faces
   extruded from the ground by the grass's height): GrassShell
   draws the land's tiles again, lifted by the grass's height
   (TerrainLit's vertex, sward.y); each pixel marches its ray
   down the layer. Blades are gradient splats on their own
   vertical planes (Gaussian across the face, pointed at the
   tip), found exactly where the ray's stretch crosses each
   plane; three sets of blades, each laid its own way (a slow
   field, the wind). The cell (3.1 cm finest, doubled per
   level) chosen by the pixel's size, two levels blended: one
   fragment shader near and far. Seen hidden at 1.6, 15, 70,
   250 m: dense, blades crossing. Meadow view GPU 30-48 ms
   (22 fps; was 25). OPEN: that cost; sun sparkle specks.
   Then (his: far grass as specks; larger, fewer blades by
   depth, at once): the cell is the depth / 1.5 m (doubling,
   two levels blended), the layer 3x taller at most with depth,
   a blade's lean at least 2.5 cells (far ones lie long); the
   skirts drawn; grazing rays over a rise marched, not dropped.
   Seen hidden: large far blades, the ground covered at 1.6,
   15, 70, 250 m; meadow GPU 27 ms.
   The instanced splat try (14.7 s a frame) is gone.
6. (was 5) the spec: his first words: "dense, gradient splats for
   grass"): item 2 drew hard-edged triangle strips, not splats.
   The grass must be Gaussian splats, drawn as flora's SplatLit
   draws them (flora/flora.ag): each splat a 3D Gaussian (middle,
   three axes, colour, opacity) projected to its screen ellipse,
   alpha exp(-0.5 r^2): a gradient, no hard edge. A blade is a
   chain of thin splats stretched along it (so blades read as
   blades, never smudges), dark at the foot to light at the tip.
   Dense: the ground fully covered. Far: the same splats, fewer
   and larger a tuft; the level switched inside one unified
   fragment shader. Keep: the plain dirt ground under, the rings
   round the eye cut to tiles, the grass share per post, the
   specular, AO and shading.

7. REPLACED (Dec 2): the splat march (swirls, then noise) is gone.
   The sward is its own module now, `terrain/` (the ground, the
   sward, the forest placement; flightsim imports it; `silver
   terrain` is the preview: a meadow's middle orbited, drag turns,
   the wheel nears, [ ] the next meadow, 1-4 the eye 2 12 70 250 m
   off, g the sward, n the near patches, h the shell, d the debug
   views, --profile true the pass times). His design, as built:
   - MeadowPatch plants (grass + meadow modules, four mixes: mid,
     tall, each with and without flowers) baked once as impostors
     (flora's field mode, 12 compass views x 12 heights) at 2 m
     (256 px tiles, 8 variants), 8 m and 32 m cells (128 px); the
     bake's colour, normal, depth and extras.
   - GrassShell: the land's tiles lifted by the grass height;
     each pixel's ray marched through the slab (the real ground
     found in the height map along it, as the mesh's two triangles
     a quad); each point reads the cell under it, projected along
     the one nearest baked view (never a blend of views) into the
     picture; where the ray goes behind the picture's depth the
     crossing is bisected and read, laid under what was met before.
     The cell size follows the pixel's distance (2 m to 30 m,
     doubled an octave), two sizes blended across the octave's
     middle. A cell's mix is the ground's top brush at its middle
     (TerrainMats's rule, the same on the CPU), bent by slow fields.
     Lit as flora lights the same bake. The depth written is the
     slab's top (the land morphs with distance; a depth down in the
     slab fell behind it and was cut).
   - Within 12 m of the eye the cells are the real plants: a
     PlantStand of the same 8 patches on the mesh's own triangle
     heights, levels by distance (level 0 to 2.5 m, else 1); the
     shell fades out over 9.6-12 m of ground distance and writes
     the ground's depth there. flora's caps are set by the host
     (t_gmax 12 M Gaussians, t_imax 30 M tile entries: the old 3 M
     cut the ring entirely at grazing views).
   Seen hidden at 2, 6, 12, 70, 250 m: the ring continuous with
   the shell, no band, no void, no seams at 70 m. Cost at 1280 x
   800: terrain pass 22-39 ms (the ring's 4.8 M Gaussians near,
   the march far). OPEN: the far mid-grass cells read as bare
   squares (that mix's 32 m picture is a quarter ground); cells
   of different mixes meet at a hard square edge; the shell past
   the ring is still blurrier than the splats (a 1.2 cm texel);
   the cost on a 2560 x 1440 screen.

## Alaska ground from the ref photos — live list (Dec 1 2026)

the user's photos are flightsim/ref (12, some AVIF and WebP). What each
shows, and what our generator (flightsim/Terrain.ag) must change.
Today the ground is grey (no colour), lit by Poly Haven normal maps
(2 to 8 m: invisible past 200 m) and the ground's curvature (hollows
darker, ridges lighter: seen from miles). GPT is making cliff normal
maps and albedos (name, size, tiling: see the Dec 1 talk).
Photos, one by one:
1. aerial.jpg (an island from the air): a flat green tundra plateau
   ends at a cliff edge; the cliff below is bare brown rock with
   gullies, and the plateau's green runs right to its edge. Grey
   gravel beach in a thin curve, a white surf line on it, teal water
   near shore to deep blue. Small ponds on the plateau. Change: a
   cliff is where the slope breaks, so its top edge is sharp and the
   flat above keeps its cover; ponds in flat hollows; a white surf
   line along the waterline; the water teal near shore.
2. alaska-mountains-eklutna-lake: a long glacial lake, milky
   turquoise, lighter at its shallow edges; the slopes forest below,
   brush and tundra above, bare rock and snow in the gullies on top.
   Change: lakes turquoise and milky (not the sea's blue); the
   tree line by height and slope, following the land's shape.
3. cliff2.JPG (sea stacks, a gravel beach, driftwood): sheer dark
   grey stacks with flat grassy tops; grey overcast light. Change:
   steep faces bare, any flat top green; stacks need their
   flat-topped shape (the heights give it: no change there).
4. f766ee7c (Eklutna in spring): snow on the peaks down to a clear
   line, broken by dark rock ribs (snow stays in hollows, ridges
   melt out first); dark forest on the lower slopes; light
   yellow-green brush on the near slope; a pale gravel delta at the
   lake's end. Change: snow by height, then curvature (hollows keep
   it, ribs bare), then slope (steep faces bare); brush lighter than
   forest; the gravel flats where a river meets the lake.
5. images.jpeg (Kenai: a rock island with trees on top): grey
   granite, lit faces and dark joints, trees on every ledge and the
   top. Change: trees on cliff tops and ledges (not only on gentle
   ground); rock faces in big lit slabs with dark cracks.
6. images2.jpeg (a fjord wall, a waterfall): a dark wet face with
   white streaks; an orange-brown band at the waterline, dark below
   it; trees right down to the water where the face eases. Change:
   at the waterline of a cliff, a dark wet band and an orange
   (lichen) band above it; streaks down the fall line.
7. images3.jpeg (a sea stack in mist): a tall column with vertical
   joints, moss and one tree on top, a dark band at its foot.
   Change: vertical joints on steep rock; the dark band at the foot.
8. kodiak (a layered sea cliff): rock in steep layers tilted, dark
   streaks of water and lichen down it, trees on top. Change: rock
   layers in bands on cliffs (tilted, not level); streaks.
9. misty-fjords: a huge granite wall, smooth grey slabs streaked
   dark and light top to bottom, forest on every ledge and gentler
   part, snow at the top. Seen from far, the wall reads by its
   streaks and the forest's patches on it. Change: long vertical
   streaks along the fall line (the main feature from far); forest
   wherever the slope eases, even on a cliff.
10. public.jpg (Misty Fjords, a granite dome): bare grey slabs above
   a forest that stops at a sharp line where the rock steepens; snow
   on the far peak in patches. Change: the forest's edge by slope,
   sharp; granite slabs lighter than other rock.
11. rock-cliffs-and-mountains-in-kenai-fjords: a near cliff in tall
   columns (lit faces, deep dark cracks), orange and brown stains,
   dark at the waterline; far mountains blue in the haze, forest
   dark on their lower slopes, green brush above, bare rock and snow
   patches on top. Change: columns (vertical joints) on near cliffs;
   the far land bluer and softer with distance (haze); the bands
   forest, brush, rock, snow by height.
12. waterfall-forest-places-alaska: a waterfall over bare pale rock
   at the water, moss bright green on the wet rock, dense bright
   green brush round it. Change: wet rock by streams darker, with
   moss; brush bright green.
What the generator needs, in order (grey first, the user's order):
a. DONE (Dec 1) curvature: hollows darker, ridges lighter.
b. OPEN cliffs: long streaks down the fall line, big lit slabs and
   dark cracks (columns where steep), rock bands; large enough to
   read from far (GPT's maps at several sizes, 8 / 60 / 300 m).
c. OPEN snow: height, then curvature (hollows), then slope (bare
   steep faces), north faces lower.
d. OPEN the waterline under cliffs: dark wet band, orange band.
e. OPEN vegetation by slope too: forest and trees on ledges and
   cliff tops wherever the slope eases; brush lighter above the
   forest; tundra; a sharp forest edge where rock steepens.
f. OPEN water: lakes milky turquoise; sea teal near shore, deep
   blue out; a white surf line; gravel beaches pale grey.
g. OPEN colour on all of it, then the far land bluer in the haze.
h. OPEN the cliff tour: it sticks at its first stop (loading is
   gated on, never done there) and that stop is 0 0 (the search's
   first result is all zero: not found yet).

## F-14 in flightsim — live list (Oct 27 2026)

the user: a realistic F-14 cockpit in flightsim, live instruments
(Maverick and Goose: both seats). Model: Grumman F-14D "Super
Tomcat" by KOG_THORNS, CC BY 4.0 (https://skfb.ly/pCz6Z), copied
to flightsim/models/f14/f14.glb (flightsim/ is git-ignored);
THIRD_PARTY.md "Aircraft models". In metres, nose toward +z.
1. DONE gltf reads .glb (GltfModel.open_glb: JSON chunk, BIN as
   buffer 0, embedded pictures written once to <cache>/gltf/<stem>-
   <mtime>/ so texture_uri finds them). GltfImage.bufferView added.
2. DONE trinity mat_tex follows the glTF sampler's wrap (glTF
   default repeat; GltfModel.texture_repeats): every texture was
   clamped, and this model's v runs -1..0 (it drew black).
3. DONE flightsim `--aircraft f14|p40` (f14 default; --model
   still overrides): F-14 figures (52.5 m2 wing, 19.54 m span,
   27 t, inertias, two F110 FsJet: 73.4 kN dry, 120.1 kN reheat
   past 0.85 throttle, density lapse; aero slopes estimates), no
   subdivision, its nose fixed (the size guess put it backwards),
   C cycles chase, pilot (eye 0, 1.30, 6.95), RIO (0, 1.32, 5.35).
   Wing strike uses the wing's own span. The model default
   `path [ path '..' ]` no longer parsed: fixed.
   Seen hidden: textured from behind, the pilot's panel and HUD
   frame, the RIO's TID and keypad; full reheat to 769 km/h and
   760 m climbing.
4. DONE (Oct 27) the standby dials and the HUD.
   Dials (rig_dials / pose_dials): each needle's own node (Knots
   airspeed, Feet vertical speed, Altitude altimeter, RadarAltitude
   radar altimeter, CompassClock heading pointer) turned about its
   hub on the panel's way (0, -0.14, 0.99) through the printed
   scales read off the faces (scale_at); the hubs are F-14 data (a
   needle's node origin is its middle); ArtificialHorizon pitched
   and banked. Seen zoomed: each reads the air data.
   HUD: element HudView, drawn after the jet in the pilot's seat
   through the pilot's camera, clipped to the combiner's outline as
   seen (stays on the glass looking round or zooming): waterline,
   velocity vector, pitch ladder (dashed below the horizon, ticks
   toward it), heading tape, airspeed and altitude boxes, Mach, G,
   AOA, radar altitude under 5000 ft. NATOPS-style, not the real
   F-14D software (not public). Seen hidden at two zooms.
   Also: the wheel zooms a seat's view (8 to 100 degrees); the jet
   and its eye drawn about the aircraft (only the sky gets the
   height: the jitter climbing high); roll and yaw keys and the
   heading were mirrored for this model (body +x is its left
   wing): fixed, seen in the chase view.
   OPEN: the MFDs (black), the RIO's displays, the HUD's own
   modes (landing, air to air).
5. DONE the gear retracts (flightsim rig_gear / leg_turn /
   pose_gear): each part's node origin is its pivot (War Thunder
   rig, no animation in the file). A leg swings its axle to its
   stowed way and moves to its place in the well (well_at /
   stow_dir, nose_at / nose_dir; the trunnion moves on the real
   jet); a main wheel turns flat (mirrored per side); the nose's
   side doors and two plates fold on their own top edges
   (door_of); the main doors are shut both ways in the file. A
   stowed leg part is not drawn. r4 is a well fitting, not a leg
   part. `--air_start true` (now the default) starts at 1500 m,
   200 m/s, gear up; the zoom keeps the chase camera's angle.
   Seen hidden from below, side, front, above. Left: a thin gap at
   the nose doors; main doors do not open during the swing.
5b. DONE (Oct 27) the moving surfaces (rig_surfaces /
   pose_surfaces): these parts' node origins are their middles, so
   each hinge is read off the part's own edges (F-14 data, left
   side; the right mirrors): stabilators about (2.0, 0.06, -5.6)
   along x, pitch together (0.6 x the elevator) and roll apart;
   rudders about their front edge line; spoilers (the model's
   aileron_interceptor) about their front edge, up on the falling
   wing; the wings sweep about (2.7, 0.58, 0.2) with Mach (20 deg
   to 0.4, 68 by 1.2, 15 deg/s), carrying their slat, flaps and
   spoiler (the sweep_lim flaps stay). Seen hidden: about 36 deg at
   740 km/h, about 50 at 993; a pull and right roll tilt the
   stabilators apart and raise the right spoilers.
   The wheel zoom is a quarter step a notch, eased (filter_n 0.15).
   B opens and shuts the speed brakes (about a second): the
   upper panel (airbrake_r) up, the lower (airbrake_l) down, each
   about its front edge; drag + brake_cd 0.05 (an estimate); the
   HUD says SPD BRK. Seen: the upper panel up, its red inside.
   C's last camera is the flyby: placed 3 s ahead on the path
   (velocity), aside by half the span plus 12 m, 4 m up; it stands
   and turns to follow, sky up; C again goes back to the chase.
   Seen: the jet coming in, passing close, going off.
   OPEN: flaps and slats on keys; the aero does not know the
   sweep yet.
6. OPEN the bogey (Cougar's fight).
6b. DONE (Oct 27) the carrier: "Gerald R Ford aircraft Carrier"
   by waelXcm, CC BY 4.0 (flightsim/models/ford/ford.glb;
   THIRD_PARTY.md). Its model is 12.04 units long, bow +z, island
   aft to starboard (-x): 28 m a unit (337 m), the waterline 0.52
   up, the deck at 1.2. It steams along +z at 30 knots and moves
   as a big ship in a swell: heave to 0.7 m, pitch ~0.5 deg, roll
   ~1 deg, each two slow sines (6 to 16 s) (ship_step, ship_mat).
   Drawn by its own PlanePBR in the jet's render, about the jet.
   PlanePBR's `sea` drops what lies under the sea (the hull below
   the waterline; the clouds' sea is behind the layer).
   The F-14 starts on bow catapult 1 (the starboard track, its
   nose wheel at the track's start: cat_x -0.635, cat_z 1.82),
   riding the deck (hold_on_cat); space fires it: a steady pull
   to 72 m/s over the deck in 92 m, throttles to full reheat
   (cat_step). R puts it back; --air_start true is the old start.
   Seen hidden: on the track, the shot, off at 71.8 m/s (337
   km/h), settling 21 -> 13 m, climbing to 54 m in 6 s with the
   stick back. OPEN: the deck is not solid after the shot (no
   landing, no taxi), the swell not measured on screen.
6c. BUILT, not flown (Oct 27: the joystick, a Thrustmaster
   T.16000M on /dev/input/js0) flightsim reads joystick 0 each
   step through devices (platform_joystick_axes / _buttons; it
   imports devices and <host.h>): X roll, Y pitch (back is nose
   up), twist rudder, a 4% dead band; the slider sets the throttle
   when it moves (forward full); buttons on press: trigger the
   catapult, 2 gear, 3 speed brakes, 4 the next camera. A held key
   wins over the stick. Until it first reports, the driver gives
   every axis as -1: an axis counts only once it has moved from
   its first reading (checked: 6 axes read, all -1 at rest, no
   deflection). NOT checked: the stick moved (the user's hand);
   which way the slider and twist run is assumed.
6d. DONE (Oct 27: rolls far too slow, ~5 s at 500) the roll
   was a guessed aileron coefficient against the sim's own
   per-step fade (rate / (1 + 3.2 V/50 dt)), which capped it near
   34 deg/s. FsBody now: the stabilators' differential (ail_pow
   0.0425 a rad of ail_d), the spoilers (spoil_pow 0.03, fading
   out as the wings sweep from 50 to 57 deg; AirState.sweep), and
   roll damping from the air, Clp 0.3 x (p b / 2V) (roll_damp; the
   old fade only when it is 0, the P-40). Steady rate grows with
   true airspeed. Measured hidden: 2.7 s a roll at 248 m/s, 2.5 s
   at 263 m/s. The figures are estimates tuned to that, not data.
6e. DONE (Oct 27: the stall, and shake; lots on take off)
   FsBody: past the angle that reaches cl_max ((cl_max - cl0) /
   cla, 24 deg on the F-14) the flow leaves over 6 deg: lift goes
   to a flat plate's (0.9 sin 2a), drag + 1.8 sin^2 a; the nose
   drops, one wing lets go first (a slow random side), ailerons
   lose three quarters, roll damping turns over (a spin can
   start). Buffet from three quarters of that angle: wing, roll
   and pitch noise at 9-14 Hz (AirState.t, buffet out).
   The eye shakes (seats 1.2 cm, 0.3 deg; chase 4 cm), eased
   (filter_n 0.3): buffet by the air's push (four tenths even
   slow), the deck under the wheels, held at full power on the
   catapult, the stroke itself (strongest), reheat, gear and brakes
   in the wind; the head goes back 7 cm in the stroke. Measured
   hidden: idle, aft stick from 200 m/s: buffet from 19 deg, stall
   past 24, a falling roll to 70 deg at 188 km/h, back to 22 deg
   with the stick let go; seat shots 50 ms apart in the stroke
   differ (the canopy bow moves). Figures are estimates.
6f. DONE (Oct 27: a nose bounce at the launch; the oleo squeezes
   while the shuttle holds it, a joint needed) the nose leg's
   piston, fork, links and wheel (c2 c3 c6 c7 c8 c, wheel_c) slide
   up the strut (from the wheel to c1) by strut_c (pose_gear).
   strut_step: a 2.2 Hz spring with 0.3 damping, knelt 0.30 m on
   the shuttle, 0.36 in the stroke, let go it stretches, tops out
   at -0.03 and bounces; the jet sits nose down about its main
   wheels (7.07 m back) by that squeeze (hold_on_cat); at release
   the nose is thrown up (rate_p -= c x 5 / 7.07). Measured
   hidden: 0.36 -> 0.03 in 0.2 s, pitch rate -0.25 rad/s at the
   release; the knelt nose seen. The figures are estimates.
6g. DONE (Oct 27: Cougar went through the deck; the hook to
   slow it; the hook out with the wheels, not on a cat shot) the
   deck is a floor: deck_x, the flight deck's sides each half unit
   from the stern, read off the carrier model's up-facing triangles
   at 1.178 (ship_deck was 1.2: the jet sat 0.6 m high on the
   cat); floor_under (the jet over it and not below it) gives
   floor_h, the wheels roll on the ship (friction against its 30
   knots), a sinking deck takes the jet down with it. The hook
   (hook_195) swings 52 deg tip down about its front end (z -5.0)
   with the gear (hook_pos, a second each way); after a catapult
   start it stays up until the wheels have been up once
   (hook_armed). Its tip at the deck between wire_from and wire_to
   (-4.5..-3.5 ship units, 45-73 m from the stern: an estimate;
   the model has no wires) takes a wire: 3.5 g against the motion
   over the deck, then held. Measured hidden: a touchdown 63 m/s
   over the deck took a wire and stopped in 2.5 s, then rode the
   heave; the hook seen down in a side view, up on the catapult.
6g2. DONE (Oct 27: the wire let him roll 250 m; too fast the
   hook should tear off, whatever would happen; the jet falls off
   the deck's edge) the wire is the Mk 7's fixed run (wire_run 105
   m): its pull, set at the catch, is v^2 / 2 x run, acting at the
   hook's tip (nose down). Past hook_limit (1 MN, an estimate) it
   pulls that for 0.12 s, then the hook tears off: it keeps the
   jet's speed, flung up and back, tumbling; it bounces and scrapes
   on the deck, sinks in the sea (tear_hook, hook_fall, pose_hook
   by its world place). On the deck the hook's damper presses it
   down to the deck, up to 23 deg past its stop (hook_drop): on
   three wheels its tip was 30 cm up and never caught. Each wheel
   has its own floor (wheel_surf; under the deck's edge by 0.3 m
   it stays off), its push turns the jet in roll too; held level
   only with all three on; over the side the cable slips off; a
   wheel in the sea is a ditching. Checked hidden: 60 m/s over the
   deck stopped in 93 m; 100 m/s tore the hook (seen tumbling
   under the tail), ran off the bow into the sea; driven off the
   side at 10 m/s the nose and outer wing went over, it rolled ~50
   deg and fell. The wires' place is still an estimate.
6h. DONE (Oct 27: start in a carrier landing, a bit fast for
   the gear and a bit high) `--approach true`: 6 km behind the
   wire zone, 470 m above the deck, 151 m/s, gear and hook up
   (hook armed), throttle 0.12; trim_level sets the stabilators'
   trim_i to hold 1 g at that speed (the F-14 had none: hands
   off it dove into the sea). Seen hidden: 525 km/h, 301 m at
   30 s, the carrier dead ahead. R starts there again.
6i. DONE (Oct 27: the engines' sound) flightsim/sounds/ (cut by
   player from the user's Heatblur recording: idle and spool loops).
   Each loop plays forward then backward (mirrored), per engine at
   its own nozzle, the right half a loop on; mixed by rpm (idle 0.6
   to spool 1.6 pitch), equal-power panned by the camera's right,
   full within 12 m; doppler (343 m/s air) from the listener's speed
   (the jet's plus the eye's own move, frame to frame) against the
   engine's; from a seat 1600 Hz low-passed copies, the bass at full
   level. The afterburner: made noise (a 25-90 Hz rumble, the roar
   60-450 Hz, hiss over 2 kHz, pops, flutter), in with reheat.
   `--thrust_bias b`: thrust x (1 + b), the roar with it (Launch,
   Live). Checked hidden on a null ALSA device: doppler 1.0 riding
   along, 2.0 / 0.68 past the flyby; 409 vs 344 m/s at bias 0.5 / 0.
   Not heard by me.
   E shuts the engines down (spool to 0, time constant 3 s; the
   throttle ignored; the sound fades and drops in pitch with it)
   and lights them again. Checked hidden: rpm 0.8 to 0.003 off, back
   to 0.8 lit.
6j. DONE (Oct 27: from 150k ft the jet fell to the sea nose up,
   engines off) the tail and fins returned when vfwd < 2 (and
   clamped to 0.35 rad), the wing's alpha was 0 backward and its
   drag always along -z. Now air from any way: the wing's alpha a
   full turn (atan2), lift across the flow, drag against it; tail
   and fins by surface_cn (their slope near the flow, a flat plate's
   1.2 sin beyond 15-30 deg), their own local q. Checked hidden: from
   nose straight up at rest at 3 km, nose level by 18 s, settled
   about 27 deg down gliding; the approach start flies as before.
   Then (his: falling from 100 km at 1660 km/h, still nose up):
   the rotation damping (rates / (1 + k x speed/50 x dt)) went by
   true speed alone, so falling fast it froze every turn even in
   thick air. It goes by equivalent airspeed now (speed x sqrt(rho /
   1.225)). Checked hidden: from 40 km nose up falling 900 m/s, the
   nose over by 32 km (9 s), a dive near 60 deg, rounding out low.
   In near vacuum nothing turns it (true: no air, no thrusters).
   Then (Oct 27): the air is the US Standard Atmosphere 1976
   (std_density, std_temp: seven layers to 86 km by geopotential
   height, the gas law; above, the standard's density table to 500
   km, log interpolated); the aero, the dials' and HUD's airspeed
   and the HUD's Mach use it. flightsim t_std_atmosphere: 0 to 100
   km within 1% of the published values (by geometric height). The
   air's shake (stall buffet, gear, brakes) x (rho / 1.225)^0.68:
   half at 30,000 ft, none in near vacuum.
   Then (Oct 27: Mach 2 kept too long) wave drag: cd0 x 2.2
   through Mach 0.85-1.1, easing to 1.85x by Mach 2 (a fighter's
   usual curve; the F-14's own is not published); AirState.mach
   from the standard air's speed of sound. Checked hidden: 12 km,
   Mach 2, engines off: drag 112 kN, 4.1 m/s2 (the hand figure);
   Mach 2 to 1.25 in 90 s gliding. A climb from Mach 2 is mostly
   gravity's 9.8 m/s2 (60 s to stop going straight up): true.
   Then (Oct 27: record the whole flight to validate) flightsim
   writes every flight, ten rows a sim second, to install/tmp/
   flightsim-flight.csv (new each start): t, x y z, alt, speed,
   vel_y, mach, rho, throttle, rpm, engines_off, thrust_bias,
   thrust_n, drag_n, lift_n (AirState, set by FsJet / FsBody), aoa,
   pitch, g, on_floor. flightsim/tools/flight_check.py <csv>: the
   speed change along the path measured against (thrust cos aoa -
   drag) / m - g sin(climb). Checked hidden: they agree to tenths of
   a m/s2 through full throttle, E, and the wind down.
   His first record (Oct 27, 1269 rows): measured = predicted all
   through (no energy from nowhere); Mach 1.1 to 0.45 in 130 s at
   1-1.5 km engines off, about 2 kt/s at 300 kt (real fighters ~2-3
   at idle): close, perhaps slippery; offered --drag_bias or cd0
   0.025-0.028, his call.
   Fixed (his: a giant green polygon, then a crash looking back):
   the HUD clipped to the combiner's corners as seen, and a corner
   behind the eye (seen's z -1, used as 0, 0) or nearly beside it
   projected off toward infinity: a huge clip, the text at 830 px
   (font open crashed). HudView.draw skips the frame when a corner
   is behind the eye or more than 2 screens off. Seen hidden: the
   seat turned to look back in six steps, no polygon, no crash.
6k. DONE (Oct 27: from the left rear the right burner's fire
   vanished) each fire's volume wrote depth and hid the other behind
   it: PlumeFire [ transparent: true ] (no depth write, drawn after
   the solid jet; still tested against it). Seen hidden: both fires
   from the left side at full reheat.
6l. DONE (Oct 27: the wheels clip through the carrier) one floor for
   the jet's middle (the lowest point level, ground_h) let any pitch
   sink a wheel (nose up 10 deg: the mains ~0.5 m in). Now gear
   down, each wheel's bottom (F-14 data: mains +-2.42, -2.367,
   -0.68; nose 0.1, -2.072 + the oleo's squeeze, 6.40) against the
   floor: a damped spring each (3e6 N/m, 2e5 N s/m), its push lifting
   and tipping the jet about its middle, a hard stop 25 cm in; gear
   up, the old floor. Checked hidden: a drop 2 m nose up onto the
   deck lands on the mains (9 cm in), the nose down 0.3 s later, at
   rest both 1.5-2 cm in at 2.4 deg nose down (the model's own
   gear); off the bow it fell to the sea on its wheels.
   Then (his shot: the wheels still in the deck) the deck
   height itself was low: the visible top surface of the carrier
   model is 1.2139 ship units everywhere sampled (under the catapult,
   the wire zone, mid deck; up-facing triangles hit at x, z), not
   1.178 (a layer under it): a metre in. ship_deck 1.2139. Seen
   hidden from the flyby camera: the wheels on the deck at the cat.
   Then (his shot: the nose wheel hovering on the cat): the
   kneel tipped the nose down by the squeeze alone; the model's nose
   wheel reaches 0.295 m less than the mains, so it floated that
   much. hold_on_cat tips by (0.295 + squeeze) / 7.08 m. Seen hidden:
   the nose knelt onto the deck.
6m. IN PROGRESS (Oct 27: all the cockpit's screens and the
   buttons he can press; both cockpits; live sim data, F-14 style,
   our own pages) the model has two 13 cm DISPLAY squares and
   painted panels only: every screen and control is found on the
   cockpit atlases (pilot image13 4096, RIO image14 2048), mapped
   to 3D through the triangles whose uvs fall there. In order:
   a. DONE the finder (session scratchpad gl/uvfind.py: uv box ->
      the triangles there -> a fitted quad, grouped by place). Found:
      pilot's two MFDs (the model's DISPLAY squares, 12.8 cm), the
      RIO's TID (from its bezel on image15) and right MFD (from the
      bezel strips on image13); the DDD placed by eye between its
      arrow columns. Atlases are reused and mirrored: fit only from
      pieces nothing else shares, check each on a seat view.
   b. DONE CockpitView (HudView's projection): a page drawn in the
      screen's 0..1 through its seen corners (lines exact, text
      upright, sized by the screen), clipped to it, on a dark
      phosphor ground; the seat's screens only. Seen hidden: all
      six in place from both seats.
   c. DONE pages FLT (ladder by pitch and bank, kt, ft, Mach, G,
      AOA, VS), NAV (rose heading up, the carrier at bearing and
      range, 20 nm), ENG (L / R spool bars, rpm, throttle, thrust,
      RUN / REHEAT / ENG OFF, bias), TID (heading up, rings 5 10 20
      nm, the carrier and its course), CHK (catapult / landing /
      cruise lines, OK or --). Defaults: pilot FLT, NAV; RIO DDD
      NAV, TID TID, MFD ENG.
   d. PARTLY DONE pressing: a click (release within 4 px of the
      press) in a seat: each screen's five page buttons; on CHK the
      gear, hook, speed brake, engines and launch lines; on ENG the
      state line (engines). Checked hidden: DDD to TID, MFD to CHK,
      the gear line lowered the gear (LANDING). Found: a release
      arrives twice (window and app): one click per press.
      OPEN: the physical controls on the panels (gear and hook
      handles, speed brake, master arm, the RIO's keypad and radar
      buttons): the pilot atlas is mirrored and in many pieces;
      what the keypad / radar buttons do is his call.
   Silver met on the way: a method parameter named `a` is the
   object (the first corner read as 0, 0, 0).
6n. IN PROGRESS (Oct 28) four AIM-54 Phoenix on the belly pallets
   (cs11115's model, CC BY 4.0, models/aim54/aim54.glb; 149.75 of its
   units = 3.96 m): at x +-0.42, y -0.65, z 1.7 / -2.5 model units,
   fins rolled into an X, fins 3-6 cm under the tunnel roof. Built,
   not seen. OPEN: their mass (453 kg each) and drag.
6o. IN PROGRESS (Oct 28: a reload keeps the exact flight) the live
   instance writes ~95 values by name and size into persist slots
   every frame (carry_out); the next instance takes them on its first
   frame owning the screen (carry_in, after w.defer_swap). Built. A
   hidden reload test crashed after the switch (mutex_lock in libAu);
   the optimised build also crashes at startup (Au_hold_members on
   FlightView), the debug build does not: likely the persist slots
   mid-class (the open static-overlap bug). OPEN.
6p. DONE, not flown (Oct 28: launch weighed down into the sea; the
   nose jerk on hard traps) a wheel pressed over 0.3 m into the deck
   counted as under its edge and got the sea: the nose oleo's 0.36 m
   stretch at release dropped the nose off the deck. Now a wheel over
   the deck keeps it; only one gone below beside it stays under
   (wheel_low).
6s. BUILT, seen hidden (Oct 28: a MiG to lock onto, enemy only)
   bohmerang's MiG-29 (CC BY-NC-SA 4.0: never ship it), 176.7 units
   = 17.3 m (mig_scale 0.098), its nose +x turned to our +z, gear-down
   parts scaled away. It flies a 5 km circle 3 km up, 12 km ahead of
   the carrier at 220 m/s, banked for the turn (mig_step, pose_mig).
   L locks it within 65 degrees of the nose and 150 km (can_lock);
   the lock breaks outside. HUD: a box on it, LOCK nm, C closure kt;
   TID: a caret when the radar sees it, boxed when locked. Seen: lock
   on at 8.4 nm, closure 809 kt head on; the model up close the right
   way round. OPEN: the HUD box off the glass (a locator line); it
   does not fight or evade; Phoenix shots.
6t. BUILT, seen hidden (Oct 28) `--intercept true`: the F-14 at
   20,000 ft heading north at 250 m/s, gear up, trimmed level for that
   air (trim_level takes the density now); the MiG 20 nm (37,040 m)
   ahead at the same height flying straight at it, 250 m/s (mig_t0).
   R starts it again. Seen: lock on at once, box on the MiG at the
   horizon, LOCK 15 nm and C 1032 kt 15 s in.
6u. BUILT, seen hidden (Oct 28: use the radar BVR) an RDR page
   (page 5) on the screens, the pilot's left MFD and the RIO's DDD
   start on it: a B-scope, across 65 degrees each way off the nose,
   up range (RNG button: 10 20 50 100 nm); the MiG a bar with its
   altitude while the radar sees it (can_lock); a click on it locks
   (cockpit 'lock'), boxed then with LOCK nm and closure. The page
   row is six buttons: FLT NAV ENG RDR TID CHK. Seen: the bar at 19
   nm ahead, a click locked it, LOCK 16.7 NM C 1021.
6v. BUILT, seen hidden (Oct 28) the radar warning receiver: on the
   plate right of the HUD (node 412, 5 x 4 cm, corners in add_scr; a
   fixed screen: one page, no buttons) and as an RWR page (6) on the
   MFDs. The nose up; the MiG as 29 at its bearing, nearer the middle
   the closer (60 nm at the rim); its radar locks us within 25 nm
   with us inside 60 degrees of its nose (mig_lock_step): a diamond
   and LOCK flashing twice a second. Seen in --intercept: locked from
   the start, 29 dead ahead. OPEN: the warning tone.
6w. BUILT, seen hidden (Oct 28: fire with the trigger) the stick's
   trigger (button 0) and Space launch on the catapult, else fire the
   next Phoenix (front pair first), only with our lock (fire). It
   drops 0.5 s, burns 30 s at 45 m/s2 to 1600 m/s, then slows; it
   steers for where the MiG will be, 25 g at most, while the lock
   holds (aim_step); a pass within 15 m (the nearest point of the step,
   both moving) kills: the MiG falls rolling into the sea (mig_dead),
   its radar and our lock off. HUD: PH left, TOF, SPLASH 4 s. R puts
   all four back. Seen: unlocked "no lock, no shot"; locked at 20 nm
   head on, splash at 29.7 s. OPEN: the motor's flame and smoke, an
   explosion, the missiles' mass, Sparrow / Sidewinder / gun.
6x. BUILT, seen hidden (Oct 28: the camera on the MiG, the missile)
   C goes chase, pilot, RIO, flyby, then 4 the MiG (40 m behind, 9 up)
   and 5 a flying Phoenix (the last fired; 12 m behind), along its
   path, a drag turns round it; when the Phoenix ends it moves on to
   the MiG. No shake there. Seen: the Phoenix from behind, then the
   MiG rolled over falling after the splash.
6y. BUILT (Oct 28: the camera jumped as the mouse came back in) a
   move over 80 px since the last re-anchors; a move with no button
   held ends the drag (a release outside the window). Seen: a 600 px
   jump did not turn the view; a drag did.
6z. BUILT, seen hidden (Oct 28: the carrier's wake, the user's photo of
   USS Intrepid under way) the clouds sea draws a ship's wake (NubisSky
   vessel_a: middle and heading, vessel_b: speed, waterline length and
   beam, bow wave height; speed 0 none; SkyView passes them on).
   Kelvin waves from the bow by stationary phase (both systems, the
   19.5 degree wedge, cusp pile-up, cut at the pixel footprint), as
   slopes on the sea's normal; white water down the hull, widest at
   the bow; behind the stern a churned trail, whitest down the middle,
   thinning to streaks fixed to the water, and a slick (the sea's own
   waves flattened, smoother reflection) for km. flightsim feeds the
   Ford: 317 x 41 m waterline, 30 kt, 0.5 m. Seen from the approach at
   ~350 m: bright churn astern breaking into patches, faint Kelvin
   arms. NOT seen: the bow and hull white water up close (under the
   flight deck from the deck view). OPEN: real wave geometry near us.
6q. BUILT, seen hidden (Oct 28) the canopy mirrors show what is
   behind at a quarter of the screen's pixels, no texture; the rims
   polished metal. The three glasses are faces of the canopy frame
   (node 63), boxes in model metres (PlanePBR mir_a/b/c, mir_h) facing
   the pilot. The model's glasses face 14 degrees up (they reflected
   only sky): aimed back, the sides 15 degrees out (mir_na/nb/nc). The
   view: the eye mirrored through the middle glass, near plane on it,
   the same models drawn again (draw_views; copies doubled GPU memory,
   2.8 GB -> 1.7 GB without). A render target with no owner becomes the
   window's backdrop, which the window holds (the mirrors' showed only
   its clear): owned now.
6q2. BUILT (Oct 28: the screens trailed the camera) the window drew
   the jet's render before the element set this frame's camera, so the
   3D was a frame behind the screens, HUD and sky. FlightView draws
   both renders itself after setting it (skip set, draw_views).
   The clouds the same (Oct 28: they then trailed): SkyView draws its
   vrender and the history it composes itself, after its camera
   (clouds.ag; skip set on all three).
6q3. BUILT (Oct 28: looking to the rear insanely slow; the "leak")
   every whole-pixel text size is a font with its own 1024 atlas,
   never freed; the screens' and HUD's text followed their size on
   screen, so turning the view made a new one nearly every frame (his
   run: 112 atlases). Sizes now a quarter octave apart (text_px):
   a view sweep 4 -> 45 atlases before, 3 -> 18 after.
6r2. BUILT, seen hidden (Oct 30: a camera with the HUD overlay
   alone, arcade style) C goes chase, arcade (cam_mode 6), pilot,
   RIO, flyby ...: the eye 3.5 m ahead of the pilot's, so none of
   the jet shows; the HUD over the whole view (no glass clip), its
   ladder in the middle 85% of the height, speed and altitude at
   the view's sides, text 2.6% of the height; the wheel zooms.
6r. OPEN (Oct 28) cockpit metals more real: specular, greasy, worn,
   shiny.
7. DONE (Oct 27: the F-14 in the clouds' world; the
   two codes apart) flightsim imports clouds: FlightView's children
   are the clouds' SkyView ('sunset towers' weather) and
   PlaneLayer (the aircraft's own render, cleared clear, laid
   over). FlightView's draw sets the sky's camera each frame before
   the sky draws (parent first): cam_x / cam_z / cam_h, facing, up,
   fov. clouds' SkyView gained look_fwd, look_up, fov_tan (zero:
   yaw and pitch as before); nothing in clouds knows aircraft. The
   jet is lit by the weather's sun (warm and low at sunset). The
   grid ground and its shader are gone. Seen hidden: chase, cockpit,
   a roll; clouds alone unchanged. Open: clouds never hide the jet
   (drawn over the sky); launch.ag keeps its own Nubis copy.

## Alaska terrain in flightsim — live list (Oct 30 2026)

the user: a state-of-the-art landscape (no cities) for the flight sim,
Alaska; photos rejected (all satellite maps are poor), the land is
composited from height plus our own materials and brushes. His
picks: code inside flightsim, drawn in flightsim under the F-14,
first square Anchorage to Seward (204.8 km). Order:
1. BUILT, seen hidden (Oct 30) the tile quadtree (flightsim/
   Terrain.ag): UTM 6N square east 250,000-454,800, north
   6,620,000-6,824,800; world x = west, z = north, origin (the
   carrier) at 368,500 / 6,630,000 (open water south of Resurrection
   Bay). Levels 0-9 (204.8 km to 400 m tiles), 129 x 129 heights
   each, fetched on demand from USGS 3DEP's image server (5 m IfSAR
   there; posts on edges, bilinear) into ~/.cache/flightsim/
   terrain/<level>_<col>_<row>.f32, 12 fetch threads. A tile splits
   within 3 of its children's widths; a missing child leaves its
   quarter to the parent (quads mask), so a failed fetch never
   blocks detail. 192 GPU slots (a 128 x 128 grid model each with
   its own height texture, R32F), least lately used. CDLOD morph to
   the coarser grid, skirts, log depth per pixel (gl_FragDepth;
   clipping standard), sea below 0.4 m left to the clouds' sea.
   First materials: snow by height, slope and facing, rock on
   steeps, spruce low, tundra, shore; sun and the sky map's light;
   haze by height (1.5 km scale, 75 km at the sea). Own Render
   (fs_ground), drawn under the jet's picture (TerrainLayer).
   Found: 3DEP leaves all-sea blocks out of the TIFF (offset 0);
   an earlier reader stored header bytes as heights (cache wiped).
   Seen: --intercept over the Kenai and Resurrection Bay, Seward's
   valley, snow on the ridges. Terrain's cost ~30 ms a second.
   Then (Oct 30: clouds looked under the terrain) clouds:
   NubisSky takes a host's ground depth (gdepth, log; ground.x on)
   and in that pass marches only to the ground, no sea, and writes
   the cloud alone, premultiplied, coverage in alpha; pixels just
   past the ground's edge are drawn too (no gap to blend in).
   SkyView.ground_depth / ground_far / over_ground[] run it at the
   sky's pass size. flightsim's TerrainLayer joins ground and that
   layer (GroundCompose) where ground was drawn. Seen hidden at
   20,000 ft: cumulus in front of the Kenai, no seam at the coasts.
   Then (Oct 30: the slow start) one TerrainLit and one Model
   for every tile; each tile is a draw (its own ring slot, paint_n
   200) with its heights bound by name (trinity Pipeline and Model
   rebind_named; Pipeline's last members slot_names, slot_ids).
   Pipelines 965 -> 504, samplers ~4,700 -> 1,609; first frame 56
   -> 32 s hidden. Seen: tiles at their own heights.
   Then (Oct 30: no fetching while flying; a build pass for
   export; his pick: down to level 8, 2 bytes a height) `export func
   terrain_bake` (flightsim.ag, TerrainBake in Terrain.ag): level 8
   (800 m tiles, 6.25 m apart) from 3DEP in 256 pieces of 2049 x 2049
   heights, eight at once; levels 7..0 from their children's even
   posts (what CDLOD morphs to). Packs in share/silver-flightsim/
   terrain: L<n>.idx (each tile's lo, hi and place; -1 not made, -2
   all sea) and L<n>.dat (129 x 129 u16 from lo to hi: 6 cm steps
   at most, finer than f16's 2 m near 3 km). A build resumes missing
   pieces; once done it is skipped. Built in 9 min: 2.3 GB, 52,722
   land and 12,814 sea tiles at level 8, heights to 3,439 m. The sim
   reads only the packs (no tls, threads or fetch states); a sea tile
   draws nothing and its quarter is taken. Seen hidden: the whole
   square drawn 3 s after the first frame. The old fetched cache
   (~/.cache/flightsim/terrain) deleted.
   Then (Oct 30: dark edges and aliased pixels where far clouds
   meet the land) the clouds-over-ground pass (quarter size) cut
   each pixel at the nearest of its ground's: blocks of land showed
   dark through the cloud. Now it cuts at the farthest ground round
   it and writes the cloud's front depth (log, as the ground's);
   GroundCompose takes the four cloud texels round each pixel, each
   kept only where it lies before that pixel's own ground (soft over
   3% of the distance), at full size. Seen hidden: no dark holes,
   cloud bottoms follow the ridges.
   Then (Oct 31: the stepped coastlines) the coast was cut where
   the height fell under 0.4 m, and the sea's posts read 0, so it
   hugged the land posts in steps. Each pixel now takes land or sea
   at the 16 posts round it through a cubic B-spline (the coast a
   smooth curve between the posts), plus a small wander by noise at
   the post spacing, soft over one pixel: the ground writes its
   cover as alpha (premultiplied), GroundCompose keeps it. Seen
   hidden: no stairs, the edge soft.
   Then (Oct 31: a dark rim round every cloud's edge) the cloud's
   distance was where its light first fell under half; a thin edge
   never got there and took the march's start (0 inside the layer),
   so it got no haze and stood out dark. The distance is now the
   mean of each step's, weighted by the light it took (NubisSky).
   Seen hidden in clouds alone, sunset towers from 6 km: the rim
   gone. flightsim's own view of it not shot (no edge in frame).
   Then (Oct 31: rings inside a near cloud at startup, "our number
   one distortion") found by turning parts off one at a time: the
   empty-space leap (the island map, the cloud footprints' distance)
   puts every ray on the footprint's edge, which cancels the march's
   per-pixel jitter; the slices lined up into contour rings. The
   jitter is added at the cloud's entry, one fine step (a whole
   coarse step after each leap was tried: heavy noise). Also the history step reads the cloud distance from the
   fresh pass's 32-bit depth image, not its 8-bit alpha (235 m
   steps). Seen hidden at the intercept start: rings gone; the
   Clouds backdrop (orbiter) builds, not run.
   Then (Oct 31: noisy instead of banded, a new noise each frame
   and a pattern) the clouds before the land come from the over
   pass, which has no history, yet took the per-frame jitter: its
   raw pattern flickered. Its jitter now holds still in time, and
   GroundCompose averages its texels under a tent two texels wide
   (each still kept only before its pixel's land). The history's
   jitter steps by the golden ratio a frame (was the same pattern
   shifted every 8); at speed it keeps more history (fresh 0.3 at
   250 m/s, was 0.58: the 32-bit distance reprojects it right).
   Seen hidden after 40 frames: the pattern gone, edges kept.
   Hidden runs draw a frame only on an input event: send moves.
   Then (Oct 31: bands of distortion rolling through near clouds in
   flight, hard far edges) three causes, each measured hidden:
   - the march's jitter was an interleaved gradient noise, whose
     lattice showed as diagonal bands wherever the history could not
     hold (near clouds at speed; a light-march jitter made it a hex
     grid). Now blue noise: CloudBake.bake_blue (void and cluster,
     64^2, baked/blue.png, bake_version 8), sampler `blue` (id 10:
     trinity shader.ag makes id 9 a samplerCube), texelFetch per
     pixel, stepped by the golden ratio a frame. Seen: the hatch in
     the moving near cloud gone, grain only.
   - the light march's five point samples 225 m apart terraced the
     shadow; each now reads the density filtered to the cone's width
     there (cloud_density's new fp: the noise's mip, shape and
     detail textures carry mips 6 / 4; the march passes the pixel's
     footprint t x sea_b.z). Seen: no bands in sunset towers at 2.5
     km, gpu pass 3.3 -> 2.9 ms.
   - the over-ground pass had no history: its own TemporalOver
     compose (rgba, the depth decoded from the ground's log code)
     into ohist_a / ohist_b, the same blend as the sky's; over_ground
     hands the host the history. The footprint mip alone changed the
     far cloud's edge nothing at 20 km (A/B shot).
   Found: a hard contour on a near cloud over land is the land's
   own silhouette seen through thin cloud (the terrain draws no
   anti-aliasing), not a cloud edge.
   Then (Oct 31: huge wiggle at the far edges; nothing rendered
   them soft in distance) a far pixel was all cloud or none: at
   30 km a step is 200 m, any density saturates it, and the jitter
   flipped the edge each frame. Now cloud_density returns vec2: x
   the density over the footprint, y the share of the footprint in
   cloud (the noise the mip averaged away still crosses the
   threshold inside it: sg 0.26 x sqrt(mip level / 5) comp units,
   the share a smoothstep of (comp - thr) / sg, the mean above the
   threshold the Gaussian's positive part); the march's step is
   Ts = 1 - share x (1 - exp(-density / share x ext x dt)), so an
   edge pixel ends part covered. The footprint is never finer than
   the step (fp = max(t x pixel angle, fine)): the noise between
   two samples is what wiggled. A step under 0.02 optical depth
   goes coarse, and one under 1e-3 counts as no cloud. Near (mip
   0) it is the old math exactly. Measured hidden at the intercept:
   the far cloud's top edge changed 693 -> 339 pixels frame to
   frame, its notches gone, round and soft (A/B shots); sunset
   towers at 2.5 km unchanged (40 px), gpu pass 2.9 -> 3.8 ms
   (6.4 before the coarse thin steps).
   Then (Oct 31: still hugely wiggling, 4x the amount): the filter
   footprint is four times the pixel's, never under four steps
   (fp = 4 x max(t x pixel angle, fine)). Far top edge 693 -> 300
   px frame to frame, the far cloud round and smooth; the detail
   noise now softens from about 800 m out (sunset towers at 2.5 km
   visibly smoother); gpu pass 3.8 -> 4.8 ms at 1280 x 800.
   Then (Oct 31: still an opaque cutout dancing by whole pixels;
   soften AT DEPTH, into the cloud, in the alpha range: the cloud
   above right of the plane at the intercept start is the check):
   extinction is 0.016 / m at density 1, 60 m to opaque, and a
   pixel there spans about 60 m; worse, a ray one pixel inside a
   convex silhouette already cuts a chord of hundreds of metres
   (the chord grows as the root of the depth in), so a rim-shape
   fade (tried: base x smoothstep over a comp band; no visible
   change) and a per-footprint cap (0.15 optical depth a footprint;
   no visible change) both stayed opaque one pixel in. Now the
   march holds the rim's density to cap = 1 / (sigma x chord),
   chord = 2 sqrt(2 x 1500 m x 12 footprints), rising to the full
   density over a band (0.5 comp units) of cloud_density's new z
   (comp - thr, how deep inside the shape); none under a 10 m
   footprint (~3 km). The thin-step rule is coarse only under 0.005
   optical depth a coarse step. Seen hidden on that cloud: the
   ridge behind shows through its lower half, its edges fade, the
   core still solid; its pixels changed frame to frame 1330 -> 882.
   Not seen by the user yet.
   OPEN: headless flightsim runs 17 fps (cause not measured: not
   the terrain); the jet always
   draws over the ground (no shared depth); the over-ground cloud
   pass has no temporal history (some flicker likely); no ground
   collision; the coast still moves a little when a tile changes
   level (its posts change); the sea's colour
   is the clouds' (pink at sunset weather).
2. OPEN masks and erosion (GPU, per tile).
3. OPEN the runtime-painted virtual texture, height-blended
   materials.
4. OPEN brushes (outcrops, scree, drifts, moraines, rivers).
5. OPEN placement and trees (about 20 models, impostors).
   Trees (Oct 31, the user's design): real geometry, 1 to 4
   low-poly cones stacked, placed where the forest layer is.
6. OPEN light and water.
   DONE (Nov 30, his: the sea badly aliased; "very pretty")
   clouds' sea: each wave cut by the pixel's footprint along its
   own way (a pixel stretches 1 / sin(angle down) along the view),
   and where the surface turns within a pixel the mirror leans
   flat and widens by that spread (dFdx / dFdy of its normal).
   Water (Oct 31, the user's design): see-through where shallow, the
   bottom seen (mud under it), deep parts dark by depth. Needs the
   ground under the sea (3DEP reads it 0: a bathymetry source, e.g.
   NOAA's coastal relief models) and the sea drawn over the ground
   by depth, not cut away at 0.4 m (it is the clouds' sea now).
   Per vertex on the water's mesh: the wave amount (calm in
   sheltered bays and shallows, full in open water), translucency
   (how clear: glacial silt milky, open sea clear), colour and the
   like. Order: the ground (seabed included) draws first, then the
   water over it, its thickness from the ground's depth there.
   Again (Nov 29, his): the water a mesh that ends at the coast, not
   a plane at sea level everywhere; every shore its own coastal
   product (sand, gravel, eroded rock shelf ...) true to that part of
   the map, seen through the water to a depth in the coastal cut.
   Found with it (Nov 29, all in, seen in a hidden shot from the
   deck): the coastline cut ate cliff faces above the water (the
   cut keeps ground over 4 m now); the sky pass painted black under
   a partly covered shore pixel (it reads the ground's cover now);
   skirts are cut at sea level and hang the tile's whole relief.
   The probe: `app probe x y` logs what ground drew that pixel.
   DONE (Nov 29, his: "looks amazing") the coast, seen in the shore
   tour (`flightsim --shores true`, 60 shores, 12 s each): seabed
   inferred from the land in the bake (seabed-3: depth by each
   shore's steepness and size, sand bars, river silt fans), the
   coast pack C0..C8 (distance to water 16 bits, shelter, river
   mouth), gravel band, cove sand, silt, the bottom seen through
   the water over the clouds' sea, waves turning in toward the
   beach, glint, soft foam, trees thinned within 25 m of the sea.
   Demos: `--demo_rec <name>` / `--demo <name>` (F5 / F6 too),
   control inputs a physics step, replayed exactly.
   OPEN: L8.dat grows each rebake (compact); the shore's stair
   steps (6.25 m posts); grainy sand close up.

1. DONE (an h264 viewer that loads mp4, h264, etc)
   `silver player <file>`: mp4 / mov / m4v (plain or fragmented)
   and raw .h264 / .264 / .h265 / .265 / .hevc on the Vulkan
   decoder, AAC sound on spectra's mixer. A raw stream is cut
   into pictures at its start codes, timed by display order at
   --fps (30). Space or a click pauses, left / right seek 5 s,
   a click on the foot strip seeks there. Seen hidden: clip.mp4,
   a B-frame h264 and an h265 stream, pause holds the frame,
   right arrow lands on the right frame. Sound not heard.
   OPEN: a raw stream's rate from its SPS timing.
   Then : opens with no file (ctrl+o's dialog, at the start
   folder, picks one); our own fragmented takes play.
2. DONE (Oct 21: the player stays a player; recording is
   orbiter's) the side panel's record tab (beside properties,
   instruments, callstack): orbiter or the selected app, then
   record / stop with the take's clock, the take's path under it.
   A take goes to ~/Videos/<name>-<date>/. trinity: an app records
   while its element's `record` is set and stops when it clears
   (record_pump, record_stop), and its socket takes `record <folder
   or file>` / `record stop`. Seen hidden: orbiter's own take (3.5
   s, h.265 + aac), two takes in one player run. NOT driven: an app
   hosted in orbiter (a hidden run hosts none). A take of orbiter
   starts its dictation marks, as --record does.
3. DONE (Oct 21) 4:4:4 takes with a height not a multiple of 64 were
   damaged at the foot (1280x720: 127 of 179 frames); the coded
   height is padded to 64 as the width is (Encoder.coded_h). After:
   0 of 179. trinity tests exit 0.
4. DONE (Oct 27: view a wav; I see and cut sounds by commands)
   player/Wave.ag: a .wav opens as its picture (spectrogram, 20 Hz
   to the top on a log scale, over the waveform: min..max and rms),
   a seconds ruler, the chosen span washed, the play line. Mouse:
   wheel zooms about the pointer, drag chooses, a click plays from
   there; space plays the span, enter zooms to it, escape all.
   Agent words (`app <word>` on the socket; seconds, files beside
   the open one): open f, view a b | all, select a b, play [a [b]],
   halt, crop a b f [fade ms, 10], loop a b f [crossfade ms, 150:
   the tail laid over the head, equal power], stats a b f [step]
   (time, rms and peak dB, centroid and loudest Hz, low/mid/high
   dB). Seen hidden on the F-14 recording; four pieces cut into
   flightsim/sounds (idle and spool loops, both starts), the loop
   seams under a median sample step. The recording is Heatblur's
   (DCS F-14): for this machine only, never shipped.
   Then (Oct 27: work on the selection from the app's menu;
   common edits, volume between channels and the like): the
   selection and view are Live props (sel_from, sel_to,
   view_from, view_to; out_name names the files), so `set
   sel_from 57.5` chooses; every method is an Action (the bar
   menu's rows; `call <name>` on the socket): play_selection,
   stop_playing, zoom_to_selection, show_all, select_view,
   clear_selection, save_selection (<name>-<ms>-<ms>.wav),
   save_as_loop, measure_selection (.txt), normalize (peak -1
   dB), balance_channels (rms to their mean), make_mono,
   swap_channels, louder / quieter (3 dB), fade_in, fade_out,
   silence, reverse, remove_dc, cut_rumble (40 Hz high pass),
   cut_hiss (8 kHz low pass; rbj biquads), delete_selection,
   trim_to_selection, undo (16 deep), save_file (<name>-edit.wav).
   Edits take the selection, else the whole sound. Seen hidden:
   the Actions listed in props; normalize + balance gave L/R rms
   7958 / 7944; delete took 3 s out (68.8 -> 65.8 s); two undos
   gave the original back. NOT seen: the menu itself in orbiter.
   Then (Oct 27: `action` an interface, not meta; agents call
   them, with arguments; an instance says where it was started):
   - silver: `action func f [ .. ]` (interface.action, 12, in Au's
     interface enum). Not a keyword token: `action :` is a member
     named action; `action` then anything but func is refused.
     Au def_func kept no access (every method read public): it
     keeps the one given now. features t_action_func; 267/268
     (t_codegen_resource as before).
   - Au: method_call puts integers and pointers in the six integer
     registers and floats in the eight float ones (System V and
     AAPCS64; our own, no libffi; Windows keeps the old path).
     Au_call_words[ obj, name, words ]: each word converted to its
     parameter's type, a last string takes the rest of the line.
   - trinity: socket `call <name> <args>` runs an action func
     (ok / missing arguments / unknown); `props` lists every action
     with `params: [ 'from: f64', .. ]`, and first `agent:`
     (AI_AGENT) and `session:` (CLAUDE_CODE_SESSION_ID) when the
     app was started from an agent's shell (a `!` there too).
     silver-host's view keeps both variables. The bar menu and the
     properties panel list only actions with no parameters. The
     `[ Action ]` meta and its class are gone (psx, knes, asnes,
     n64 moved to `action func`).
   - player: its own word parser is gone; action funcs with
     arguments: open_sound name, view_span from to, select_span
     from to, play_from t, crop from to fade_ms name, make_loop
     from to xfade_ms name, measure from to step name, gain db,
     normalize_to db, high_pass hz, low_pass hz (and the no
     argument ones above). Checked hidden: crop 3.0 s, gain -6
     gave -6.00 dB in the selection and 0.000 outside, a name
     with a space whole, `call crop 1` missing arguments.
   Then (Oct 27: as modern as possible; the spectrogram
   at most 256 px tall, then the whole centred): two rounded panels
   (10 px, #101018, a #ffffff1a hairline) 20 px in: the spectrogram
   (min 256, 62% of the room) in inferno (matplotlib's polynomial
   fit), 30 Hz to the top on a log scale, a row over several bins
   their loudest, between two the line between them, Hz labels
   (100 Hz, 1 kHz, 10 kHz) with faint lines; the waveform (at most
   140 px) smooth edged (coverage per pixel), cyan at the middle to
   violet at the peaks, the rms brighter; a ruler with seconds and
   fifths; the selection a violet wash, bright edges and a tab; the
   play line pink with a glow. Taller than all that, it centres.
   Mouse x maps through the panel (panel_x, panel_w). With no sound
   device the play line still runs. Seen hidden at 1400 x 800 and
   1000 x 420.
   OPEN (Oct 27, the user's, for later):
   a. Save file, Save selection and Save as loop prompt for the file
      to save as (the navigator's save mode; hosted, orbiter's, which
      shares only that one file writable). Today they write beside
      the open file, which in orbiter is the player's own home
      (install/home/player/<path>): his save landed there.
   b. With nothing selected, Save selection, Save as loop and
      Measure do nothing and say nothing: take the whole sound and
      log what they did.
   c. "Crop selection" may be the name for Trim to selection.
   Rule: in a session I change the instances that session
   started (`session:` equal); any other only when you name it.
   Built: Au (make), trinity, properties, player. NOT built:
   orbiter (its menu filter), psx, knes, asnes, n64.

## flightsim and clouds — live list (Oct 31 2026)

1. BUILT, kept: the clouds lagged the filtered camera. The
   history reprojection (TemporalCompose, TemporalOver) left out the
   camera's x / z travel (cam_pos holds height only; travel is
   sky.world). SkyView keeps prev_pos in world terms, prev_here[]
   gives it relative to this frame's eye. Backdrop Clouds has the
   same code (its camera does not travel: left).
2. OPEN distant cloud edges over the terrain too opaque, aliased,
   moving. Tried and removed: thinning by a surface normal from the
   coarse density gradient: holes and bright flecks all over the
   sheet (a layer seen from the side is all silhouette), 117 -> 36
   fps. Likely cause still to fix: 200-300 m march steps past 20 km
   make a thin edge solid in one step.
3. BUILT, not seen: the arcade HUD cut about half the ladder. It used
   the seat's 60 degree lens (about 36 degrees tall on a wide window)
   for a ladder of 25 degrees either side. Entering arcade now sets
   the lens so 25 degrees fill the 85% box (tan 25 / 0.85 x aspect);
   the seat after it gets 60 degrees back.
4. OPEN every flightsim build's export run ends in SIGSEGV after
   "export: complete" (install/tmp/flightsim.log, several builds).

## Forest trees view (Nov 8 2026)

1. BUILT, seen hidden (Nov 8: a camera beside the trees)
   `flightsim --trees true`, or Trees in the Esc menu: a still
   camera at world x 13300, height 130 m, z 46400, about 35 m over
   the ground at a forest's edge, facing north, no jet, no flight;
   a drag looks round, the wheel zooms. Seen: leaving for the
   catapult and coming back.
2. DONE, seen hidden (Nov 9: every part samples wrong) three
   causes, each found by painting the shader's inputs. The streaks
   on ground and cones: Terrain brush_tile set repeat on the Image;
   the sampler reads the Texture's wrap_u / wrap_v, so tiles clamped.
   Square blocks in snow and rectangles on hills: the rule noise's
   hash2 was fract(sin), which tears at cell edges; integers now.
   Tile edges: only rock was seamless; all twelve are now (a forced
   export rebakes them). Also: cones unrolled flat so the tile keeps
   its scale (6 side rings, seam at the ring's end).
   Tried and removed: slope rules measured over a fixed 50 m.

## Meadow carpets on the ground — live list (Nov 30 2026)

his: patches sat as flat squares off the hills; a grid of species.
1. DONE each patch carries its corners' ground heights (flora
   PlantStand.set_corners, buffer icorn); the shader meets the
   view with the ground's tangent there, the meeting kept on the
   patch's square, slope capped at 1 (grazing rays had bent
   patches into tall sheets).
2. DONE species by their own perlin field each (about 100 m); a
   cell draws its two strongest, the second by its share, off
   centre and turned its own way.
3. DONE no grid: a patch's plants fill 1.5 cells, faded round its
   middle (0.45..0.75 cells), placed off its cell's middle, any
   turn; a meadow's edge cell fades by its ground's share.
   Seen hidden from 130 m, ahead and straight down. NOT seen on
   a hillside (no hidden camera there).
4. DONE (Nov 30, his: no patch edges) a patch fades to nothing
   where its plants end: each bake keeps its plants' reach across
   the ground (info's 6th number), the fade 0.3..0.95 of it; the
   meadow bakes were made again. Seen hidden: no round rims.

## Tree impostors — live list (Nov 29 2026)

his: a tree baked from 64 ways round it, with its surface's way so
every light still works; shown in the pine demo first.
1. BUILT, seen hidden (Nov 29) flora/Impostor.ag ImpostorBake: each
   variant from 8 x 8 views on a hemi-octahedron (side views at the
   edges, straight down in the middle), drawn on the CPU from its
   Gaussians front to back (wood where the view's ray meets its
   ellipsoid), 256 px a tile for one variant (128 for more), from
   level 1 (2 for more). Three pictures: colour unlit (square root)
   and coverage; the surface's way (tree frame) and depth along the
   view; needle share, needle shine, how alike the ways in the pixel
   are. Empty pixels take their neighbours' colour (no black edges at
   filtering). One spruce: 5.5 s. Written beside the app as
   impostor-color / -normal / -extra.png.
2. BUILT, seen hidden: ImpostorLit, one quad a tree facing the eye:
   the four views nearest the eye's way, each read where the eye's
   ray meets its picture (two steps along its depth), blended, then
   lit as the Gaussians are (sun, sky, light through needles, shine,
   cloud shadow, air); where the needles' ways spread the light is
   their mean. Its depth written, so it overlaps as a tree does.
   PlantStand.imp_mode (1 all, 2 every other tree) takes the voxel
   trees' place in the draw.
3. BUILT pine: --impostor 0 / 1 / 2 (Live), --sun_turn (degrees),
   --sun_spin; keys: i cycles, [ and ] turn the sun 15 degrees, s
   spins it. Measured on one spruce, same view: the impostor 7%
   brighter than the real tree; a 90 degree sun turn changes both
   alike (+3%, +4%).
4. DONE (Nov 29, his shot: ghosts round the tree) the nearest view
   finds the one surface point the eye's ray meets (four depth steps
   from the reach's front in) and all four views read that point, so
   they line up; coverage only where the views agree (one view's
   stray branch cut, the edge soft); the quad at the reach's front,
   so close views keep the whole tree. A few specks remain under the
   crown from above.
4b. DONE (Nov 29, his: in flora, for pine and fireweed) PlantView
   holds the impostor state and keys: space on and off, i cycles
   real / all / every other, [ ] the sun 15 degrees, s spins; pine
   and fireweed hand their keys to it. views (views a side, the
   grid is square: 12 = 144 views, his 128 asked) a PlantView and
   PlantStand setting, pine and fireweed --views. One spruce at 144:
   3072 x 3072, 12 s. The pine --impostor / --sun_* flags are gone.
4c. DONE (Nov 29) a view's tile side: --bake_px (PlantView
   bake_px, PlantStand imp_px; 0: 256 for one variant, else 128),
   the pictures kept to 16384 px a side; the level baked from follows
   it (512 px and up level 0, 256 level 1, 128 level 2 ...). One
   spruce, 144 views at 128 px: 1536 x 1536 from level 2, 2.5 s.
4e. DONE (Nov 29, his shot: pieces beside the trees phasing in and
   out at angles) the shared surface point fell back to the middle's
   plane where the nearest view's ray missed the tree, and the other
   views drew tree there. Each view finds its own surface point again
   (four steps from the reach's front), and a pixel is drawn only
   where most views (by weight) see tree, its coverage the seeing
   views' own (edges soft). Seen hidden on 25 spruces from above and
   at 45 degrees: no loose pieces.
4f. DONE (Nov 29, his: softer edges) the outline (coverage) read a
   mip softer than the colour; the views' agreement ramp 25%-75%
   (was 35%-65%). Seen hidden on 25 spruces: soft edges, no pieces.
4d. DONE (Nov 29, his shot: the ground over the impostor trees)
   PlantDraw.draw drew every stand's far trees, then every stand's
   tufts, and tufts write no depth: the ground's covered the far
   trees (voxels too). Now stand by stand, the ground's first. Seen
   hidden: 25 spruces as impostors stand on the ground.
5. PARTLY DONE (Nov 29) a saved bake loads (PlantStand imp_file);
   flightsim's is made at its build. The pine and fireweed viewers
   still bake at each start.
6. DONE (Nov 29, his: Alaska on the baked trees unless nearly
   touching) PlantStand imp_mode 3: every tree past imp_near (m)
   is its impostor, nearer ones real. flightsim's spruces: imp_bake,
   mode 3, 30 m (16 variants, 144 views of 128 px).
   Then (his: the bake an install export) flightsim `export func
   spruce_impostors` bakes them once into share/silver-flightsim/
   spruce-impostors (.bin and three png, 6144 px); the stand's
   imp_file reads them (1.3 s, was a 7.2 s bake). flora
   ImpostorBake bake_all, save, load.
   Seen hidden in --trees: 6,883 of 7,141 trees impostors, the
   forest whole. Frame time about the same as the voxels (hidden).

7. DONE (Nov 29, his: trees come in at half the distance; the
   meadow always seen as its render, mipmapped) spruces to 3000 m
   (were 1500), fireweed to 300 m (150), grass to 90 m (45); the
   fireweed past 20 m and grass past 12 m are baked impostors
   (export meadow_impostors: share fireweed- / grass-impostors).
   Chunks found nearest first (cells_near), keyed by number, a
   chunk out of view skipped whole; past 100 m every 2nd fireweed
   patch, past 200 m every 4th, grown to cover the ground. Hidden
   --trees: 14.5 -> 19 fps; lists 23 + 28 ms -> 10 + 7 ms a frame.
   Then (his: z fighting, the bakes shuffling, clouds over them)
   the impostors were `transparent` (no depth written): what
   showed was draw order, the clouds saw through them. Now two
   passes: every stand's solid core (al >= 0.5, depth written),
   then every faint edge (blended, no depth), then the tufts.
   Hidden --trees: no pixel changes between frames; 16 fps.
   Tufts (fireweed under 20 m, grass under 12 m) still write no
   depth: a cloud nearer than the land can show over them.
   Then (his: the trees keep changing their picture; a much
   higher res one) a tree's "in a forest" shading came from its
   neighbours in this frame's list, which change as trees leave
   the view: the chunk now fixes it (forest brush over 0.7).
   Spruce bake 192 px views, from a level fine enough for twice
   the tile (bake_all), 9216 px square. That ran out of GPU
   memory (11.9 GB): the stands' rooms cut to what they draw
   (spruce 8M, fireweed 6M, grass 6M Gaussians; were 16, 30,
   40M at 32 bytes each): peak 7.2 GB.
   Then (his: the same trees flip to another shape 20-30 times
   as we approach) the variant went to the fragment stage as an
   interpolated whole number, came out a hair under it and floor
   took the variant before: now + 0.5 (impostor and voxel
   shaders). Seen hidden on a walk: every tree keeps its shape.
   With it: tbuf holds 8 copies of the rows, one a frame in
   flight; clouds' env map sealed after its mips (it was never
   sent before the land and trees read it).
   Then (his: grass and meadows packed into quads that grow
   larger, always their summed picture) flightsim Carpet: each
   kind (fireweed, grass) a pyramid of baked patches, 2, 8, 32 m
   cells (bakes <kind>-<n>m-impostors, export meadow_impostors);
   a cell drawn when its own middle is past the size before's
   reach and its parent's within its own (fireweed 80, 320,
   1200 m; grass 60, 240, 1000 m): the sizes tile. Real plants
   within 20 m / 12 m. Big cells: plants in their whole square
   (Fireweed and GrassField `square`), the 2 m density, 4
   variants (grass: blends), quarter turns, filled where the
   ground is mostly the kind; fireweed's big ones at level 2
   (level 3's round blobs baked no normals: cells lit at random).
   The terrain's own blades only the 28 m band now (its flat far
   mounds made the hard edge on hills). Peak 10.1 GB.
   OPEN: a big square sits at its middle's height (slopes);
   faint cell lines; a size change is a pop.
   Then (his: no z between plants, painted far to near; fields
   with no ground showing; mostly baked): impostors one blended
   pass again (tested against the land, never written), every
   stand's together far to near in 41 bands of distance (4 km x
   0.82^k); grass 2 m squares tile too, 44 plants a m2 at every
   size, filled from a quarter grass; real grass within 3 m,
   fireweed 5 m; the 2 m grass baked 384 px, 8 x 8 views; the
   terrain's own blades off (grass_blades). Hidden: 0 pixels
   change between frames; ~15 fps.
   OPEN: clouds nearer than the land can show over plants again.
   Then (his: groups of plants appear and vanish at once) the
   sizes cross-fade: a patch fades in as its cell's middle passes
   the size before's reach and out as its parent's passes its
   own, across 15% of each reach (carpet_shown -> 0..1); the fade
   rides as the variant's fraction (/ 0.98) into the impostor
   row's w (tree_row), the shader scales its alpha by it.
   NOT seen moving (the hidden walk's view is all near grass).
   OPEN: real plants to pictures at 3 m / 5 m is still a switch.

## Alaska in Gaussian splats — live list (Nov 27 2026)

the user (Nov 27): flightsim's Alaska open world rendered as
Gaussian splats (the ground's cover, rocks, grass, plants, trees,
snow); in flightsim, not trinity as a whole. A trained model
outputs 3D Gaussian splats of plants and patches; at generation
time a large area is rendered into 2D projections; only the
immediate area draws live 3D Gaussians. Layers, each its own
splat set over the terrain's heights, placed by the terrain's
masks: grass and meadow, fireweed and lupine, shrub edge, spruce
families of ages, rocks and scree, snow and ice, river gravel. His picture: a fireweed meadow in front, a dark shrub
edge, conifers in families of ages, snow mountains in the haze; each
plant hundreds of shapes (lavender, fireweed).
DECIDED (Nov 28, his: a whole nature simulator this way; splats
for living things only): splats are for life, things of many
thin soft parts that light passes through (needles, leaves,
grass, moss, fur, feathers). Rock, scree, ground, snow, ice,
water and anything built stay meshes. Each species is growth
rules on the pine's base (pine/pine.ag): grown from a seed and a
few settings, its four levels of detail of the one body, shade
baked in, sheen and light through leaves, wind (roots still),
solid depth-tested wood where thick, soft where thin. Next:
birch, alder, fireweed, grass, moss, then animals. In order:
0. BUILT, seen hidden (Nov 27) a first grass field as Gaussian
   splats, made by rules (no capture or model yet): flightsim
   GrassSplat, 8 blades a 0.35 m cell, each 3 long thin Gaussians
   along its bent stem (3 bones; waves, gusts, sway), one instanced
   quad a Gaussian (24 a cell, 614,400 a near tile); each projected
   to its own screen ellipse (the projection's local affine, as
   3DGS), a pixel's blur added with opacity kept (Mip-Splatting);
   lit from the blade's face, sun through it; see-through, no depth
   write, unsorted. Out to 28 m (a hard line there until item 4).
   `flightsim --meadow true` (Esc menu: Meadow) stands in it.
   34 fps there, trees view 37.
   Then (Nov 27) pines as Gaussian splats (PineSplat): standing in
   the cone trees' cells and hashes, a trunk of 16, 14 whorls of 7
   branches, each a limb and 9 needle pads tilted either side
   (996 a tree), the cones' wind; out to 55 m (a window of 24 x 24
   tree cells). His call (z-fighting): only the ground and the
   splats draw now; the cone trees, swath mounds and fireweed
   meshes are made but not drawn, so past 55 m there are no trees.
   WASD walks the still views (shift x5, 4 or 20 m/s); the
   meadow's camera keeps 1.7 m over the ground (Terrain.height_at
   reads the finest pack's tile). Seen hidden: walked 100 m into
   the pines, 23 fps there. The pads read as round blobs: needles
   to come (finer Gaussians or streaks within each).
0b. BUILT, seen hidden (Nov 28, his: "a pine tree alone drawn")
   `silver pine` (pine/pine.ag): one spruce as 27,620 Gaussians
   built once on the CPU (a tapering trunk of 48; 30 whorls of 5-7
   branches, low ones drooping, high ones reaching up, each its own
   height; each branch a limb of 4 and needle tufts every 6 cm, 4
   a step, 6-10 cm long, either side; new growth lighter at the
   tips, darker deep in the crown; a disc of 500 ground
   Gaussians). Each frame sorted far to near (two-pass radix of
   16-bit depth keys) into a host-visible storage buffer; drawn as
   instanced quads, straight alpha, no depth write (true 3DGS
   order: soft edges, no stacking). Drag orbits, wheel zooms;
   --tall, --seed. 60 fps (the hidden cap).
   Then (Nov 28, his: a real tree, everything Perlin, nothing
   perfect, 10% of a real pine's needles) the tree is grown: a
   Perlin gradient noise of its own (CPU); the trunk's centre line
   wanders, its girth tapers, flares at the foot and is bumpy,
   drawn as a shell of furrowed bark plates; whorls a year apart
   (spacing by noise), 4-6 primaries and 2 small ones between,
   each grown step by step (gravity heavier out along it, three
   noise curves of its own wander, the tip turning up), with
   secondaries and shoots alternating either side, each its own
   noise and droop (low ones hang). Needles on the last ~0.9 m of
   growth at 2 a cm (a spruce ~20), on the 137.5 degree spiral,
   forward and swept up; colour by noise, new growth lighter,
   inner darker. Wind on the GPU: trunk sway, each branch on its
   own noise clock (most at the tip), each twig flutters. Sorted
   as an index list, again only when the eye moves. Seed 7, 12 m:
   1,230,452 Gaussians, 1,168,140 needles on 5,842 m of shoot (a
   spruce ~11.7 million), built in 0.67 s, 58-60 fps. At 10% the
   crown is see-through: each needle Gaussian could stand for its
   ten (wider), his call.
   Then (Nov 28, his: branches merge into their parent, never a
   plain crossing; curve into it with Perlin) every axis starts at
   its parent's middle along the parent's way and curves out to
   its own within 2.5 parent radii (the bend rippled by noise),
   swollen there in a collar (to ~2.4x its radius, the swell
   rippled), its colour from the parent's bark to its own wood;
   finer steps through the collar. Trunk to primaries, primaries
   to secondaries. Seed 7: 1,047,406 Gaussians, built in 0.61 s,
   59 fps.
   Then (Nov 28, his: needles 4x larger near the base; more
   merging; refined, not blurry, branch edges): needles 4x long and
   wide at the tree's foot, their own size by 60% up; the bend out
   of the parent over 4 parent radii, the collar to ~3.2x (its
   swell to the 1.5 power, rippled); the trunk swells 24% at each
   whorl (whorl heights now made first). Wood is solid: a flat
   inside to 1.6 sigma, its edge one pixel wide (fwidth), darker
   toward its sides across the stem's own axis; segments 1.1x
   their step long so they join without seams. The trunk a solid
   round core a ring (crisp outline) with soft furrowed bark plates
   just inside it. Seed 7: 769,492 Gaussians (710,451 needles),
   0.43 s, 60 fps.
   Then (Nov 28): bark is flat shards only (five uneven sides, own
   turn and colour, darker rims), drawn on the shard's own axes so
   the outline never swings; the trunk's core and soft plates gone;
   collars wrapped in shards. Branches and the trunk tip sway by
   (share along)^3.17 (a tenth at the middle, roots locked). Shards
   and wood are a solid pass (SolidLit, drawn first, opaque): each
   pixel's depth where its ray meets the shard's plane or the
   wood's ellipsoid, lit by that surface, so overlaps never pop;
   only needles and ground are sorted. Wood segments 2.6x their
   step long: smooth tubes. 57 fps.
   Then (Nov 28): bark back to soft splats; needles 6x, twice that
   by the trunk, a waxy shine; branch ends fade out over their last
   30% (needles 15%); --lift (branches up, 0..1, 0.5); shade baked
   in (low down and in by the trunk darker); the trunk's skin from
   3D noise, bark lit by its own face. Four levels of detail of the
   one tree (same branches: needles and bark keep their own draws):
   level n has 2^1.5n fewer needles, 2^n wider, wood every 2^n-th
   step; 792k, 293k, 95k, 34k Gaussians; picked by the tree's
   height on screen (350, 150, 60 px, a tenth held either way), or
   --detail 0..3. Wood under about a pixel wide is not drawn (it
   was opaque and outdrew the needles far off). Seen hidden: each
   level beside the finer one where they swap; 60 fps.
1. OPEN the splat renderer in trinity: compute passes that project
   each Gaussian (centre, scale, rotation, opacity; albedo and
   surface direction for live light), bin them into 16 x 16 px
   tiles, sort each tile front to back, blend; wind by a few bones
   per plant (skinned Gaussians); hierarchical level of detail
   (Kerbl et al. 2024: parents merge children).
2. OPEN training data: plants as splats, fitted (optimization, on
   ai/grad) to ~100 rendered views each. A: our own procedural
   plants (exact labels: species, height, flowering). B: photo
   captures of real plants, fitted the same way.
3. OPEN the generative model (GS-LRM / TRELLIS / DiffSplat style):
   diffusion or flow over a fixed count of Gaussians a plant or
   patch, conditioned on species, size, season, density (text
   later); trained on ai/grad. TRELLIS (open weights) possible as an
   offline teacher; weak on thin foliage.
4. OPEN generation time: each terrain tile's patches scattered by
   soil, moisture and sun, then its splats rendered from a grid of
   view directions into atlases (colour, surface direction, depth)
   kept with the terrain packs; far tiles draw them lit live.
5. OPEN (Nov 27, his picture: density by distance) level of
   detail on the terrain's own quadtree: full density 0-30 m; about
   1/4 the Gaussians at twice the size 30-120 m; 1/16 120-500 m;
   1/64 500 m-2 km (a few a tree); past 2 km the tile's baked
   projections. A coarse Gaussian stands for its group of finer
   ones (hierarchical 3DGS: merged place, size, colour, coverage);
   each band edge crossfades. Built at generation time, kept with
   the terrain packs. Replaces the hard cuts (grass 28 m, pines
   55 m) and the bare ground past them.
   BUILT, seen hidden (Nov 27), drawn live from rules (not yet
   baked): grass in 3 bands (0.35, 1.4, 5.6 m cells; out to 28,
   112, 448 m): blades near, then 3 low soft mounds a cell in the
   grass's mean colour, leaning with the wind. Pines in 3 bands:
   ~1,000 Gaussians a tree to 55 m, 64 (trunk of 4, 60 branch
   clumps) to 220 m, 8 (trunk, 7 crown discs) to 900 m; each band
   fades in over the last's edge. Splats with an axis end behind
   the eye, or wider than the view, are dropped (a black wedge
   over the trees view). Meadow 28 fps, trees view 16-31 fps
   (terrain pass ~21 ms a frame). Past 900 m: bare ground.
Built before this plan (Nov 27), kept until splats replace them:
- trinity Pipeline.instances (instanced draws; its last member).
- flightsim MeadowLit: a procedural fireweed (make_plant, ~140
  vertices) instanced 78,400 times a near tile out to 60 m, in
  colonies, bent through 4 bones by three layers of wind; the
  bloom patches (bloom, bloom_dots on the ground); the swath mounds
  (ShrubLit) past 30-60 m.

## Alaska terrain textures — live list (Oct 31 2026)

1. DONE three 1024 x 1024 textures: dark rock, sparse forest,
   and moss field.
2. DONE white snow with surface and tone variance.
3. DONE exposed dirt.
4. DONE wet mud.
5. DONE wet land: saturated soil, moss and shallow water.
6. DONE spruce forest seen from above.
7. DONE alpine meadow with alder.
8. DONE glacier ice.
9. DONE grey beach gravel.

## flightsim ground speed — CRITICAL, live list (Nov 30 2026)

the user: the ground alone must draw at 200 fps or more (5 ms at most
a frame); he has flown this ground over 60 fps before. Measured at
2560 x 1440, `--meadow`, hidden (GPU "land" pass, plants included):
1. DONE skirts hung the tile's whole relief (from the coast work):
   now a crack's depth (size / 16 + 2 m). 143 -> 103 ms.
2. DONE gl_FragDepth turned off the early depth test: trinity
   shader `depth_greater` (conservative depth), the vertex writes
   a lower bound. 103 -> 54 ms.
3. OPEN measured with the plants' draw skipped: land 21 ms. The
   ground alone, then, is ~21 ms; the plants ~33 ms of the 54.
   Suspects, in TerrainLit's fragment (not yet timed apart): the
   brush table loop (tri: up to 3 planes of stamps a row), the
   coast branch (3 more tri), the water branch (8 wave trains,
   5 coast reads), cloud_map (5 to 21 reads, twice), sky_at calls,
   90 tile draws. Next: time each part alone, then cut or bake it.
3b. DONE (Nov 30, his: one pass for the ground; normals never
   change; no data baked offline; worked out as the world loads)
   the brush loop (every brush's rules and stamps a pixel) was 17 of
   19 ms. Now a compute pass (TerrainMats) in the terrain's render,
   as each tile's heights go up (startup: all in view; flying: 4
   tiles a frame at most), works out each post from the heights: the
   normal, the two brushes that show most and the second's share,
   the patch tints, the forest's share, into `mats` (rgba8 storage,
   2 pages of the atlas's cells, GroundMap 20: 9 is a cube). No
   files: an offline M pack (20 GB) was made and thrown away (his).
   The fragment reads the 4 posts round it, the strongest brush's
   stamps, the next one's mean colour where they meet, coast gravel,
   sun, sky, haze; water is depth, Fresnel and glint. Gone: puddles,
   flower dots, cloud-shadow taps, wave trains and foam on the
   ground. The grid's indices by quarter; a tile draws only quarters
   no finer tile takes (trinity draw_range: an indexed run when
   count > 0; shader.ag: rgba8 storage images). Hidden, 2560 x 1440,
   ground only: 18.7 -> 1.1-2.4 ms (300+ fps); standing in a meadow
   (ground fills the view) 5.7 ms (~145 fps): post reads 1.8 ms,
   stamps ~3 ms, light and haze 1.5 ms, floor 0.9 ms. `--ground_only`
   (default true for now): no sky, jet or HUD; plants and trees on.
   The bump lighting (dFdx of the stamp height) only made 2 x 2 pixel
   noise: removed. The sea (his Nov 29 rule: a mesh that ends at the
   coast, never a plane; a screen-space plane was made and removed):
   the tiles themselves, vertices under sea level drawn at it, v_h
   the bottom's depth; all-sea tiles drawn from one reserved deep
   cell (sea_slot); the waterline by the coast data's distance to
   the water (smooth between posts). The water: the bottom through
   it, gone by 15-20 m, its own colour, sky by Fresnel, sun glint;
   no waves. With trees: ~95 fps on the coast tour, GPU 3.4 ms (the
   trees' CPU lists). NOT seen on his screen.
3c. BUILT, measured hidden (Nov 30, his: Gaussians only within
   10 m, sprites past; a tile renderer) flora PlantDraw.tiled (on):
   the near Gaussians by 16 x 16 px screen tiles (TileClear, TileBin,
   TileRender, TileShow): each projected one copied once and binned
   into the tiles its box touches (1,024 a tile at most), each tile's
   list sorted near to far in shared memory, each pixel composited
   front to back until covered, Gaussians behind the wood skipped;
   the layer (rgba32f) laid over the picture at the depth where it
   came to half covered. Real plants within 10 m (spruce imp_near
   10, fireweed 10, full detail). Levels merged (flora Plant
   `merged`: each a quarter of the one before) for the fireweed
   patch. Measured in the meadow: near Gaussians ~8 ms -> ~2 ms;
   still ~20 fps: sprites ~26 ms GPU (each pixel searches four baked
   views), CPU lists ~24 ms. OPEN: the 1,024 cap overflows in the
   fireweed viewer's dense field (thin bands); the 8 / 32 m meadow
   stands still build Gaussians and tufts they never draw (load
   40 s+); the rings and blotches on the plants (in the tuft path too).
   Then (Dec 1, his shot: squares clustered at random; the render
   size wrong; not hitting the right data) three faults, each seen:
   - PlantView projected for a picture 2x its own (bounds.h * 2:
     a 2x screen assumed); it takes the render's height now.
   - a tile kept only its first 1,024 Gaussians (the rest dropped:
     the squares). Lists now any length: count, a prefix sum
     (TileScan), fill (TileFill) into one list (t_imax 10M entries,
     a scratch as large); a tile over 2,048 sorts its 2,048 chunks
     in shared memory and merges them by binary search. Measured
     in the viewer: 1.9M Gaussians, 4.6M entries, the fullest tile
     3,214. trinity: writable storage buffers are `coherent`.
   - the viewer's ground Gaussians (large, flat) sorted by their
     centres came in front of the flowers: ground is kind 0.1, its
     projected half height negative, and blended after every plant
     in its tile. The viewer's field now matches the tuft path;
     flightsim's meadow land pass 41 ms (as with the 1,024 cap).
   Then (Dec 1, his shot: the sprites show only a random bottom
   section) two faults in the patch sprites (Mix.ag, Impostor.ag):
   - the ray was bent by the ground's slope (wd.y -= slope . rd):
     on a hill a near level look turned steep and read the
     patch's base as smeared ground. The patch is now lifted by
     the ground's height where the ray passes its middle, the ray
     not bent.
   - each view was a square as tall as the patch is wide (a 32 m
     patch a 48 m square): from the side a 2 m plant was a few
     pixels and its thin spikes faded under the cutoff. A field
     view is now only as tall as the patch from that way
     (field_tall, field_half: reach x sin + half height x cos).
     The meadow bakes were remade (7 min). Seen hidden in the
     meadows: whole plants past 10 m, no streaks.
4. OPEN CPU each frame (Terrain.frame): tree_list 10 ms,
   carpet_list 10 ms, plants.prepare 7 ms.
5. OPEN not the ground: the 60 ms frame every 8th is the clouds
   dome (dome_face's copy_image waits on vkQueueWaitIdle).
