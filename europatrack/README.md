# Orion Europa

## Choose a course

Run `./europatrack/play` from the Silver project root. On the car
screen, click **Jupiter** at the top right and press Enter to race
on **Orbit**. Press C during a race to return to the car screen.

M cycles through Europa, Io and Jupiter. On Europa, click **Coil**
or **Rift**, press 1 or 2, or use Up and Down to switch tracks.
Your paint stays selected. Each track keeps its own best lap
during the session. Canyon and Classic start separately.

| Course | Command | Lap length |
| --- | --- | --- |
| Coil | `./europatrack/play`, then 1 | 6.81 km by cavern, 6.82 km by rim |
| Rift | `./europatrack/play`, then 2 | 4.19 km |
| Caldera | `./europatrack/play`, then M | 8.45 km by lava tube |
| Orbit | `./europatrack/play`, then M twice | 10.60 km |
| Canyon | `EUROPA_CANYON=1 ./europatrack/play` | 2.56 km by cavern, 2.58 km by rim |
| Classic | `EUROPA_CLASSIC=1 ./europatrack/play` | 768 m |

Orbit is a closed circuit about 400 km above Jupiter's clouds.
Two 4.20 km straights meet at banked left turns. The starting
line sits 120 m into the first straight. Hold W and follow the
arrows. The first pad is 54 m along track Y from the line and
2.5 m right of centre across track X. The pads shift up to 4 m
either side of centre. The pattern mirrors on the way back.

Each straight has 18 purple pads spaced 218 m along track Y.
They double your speed. The first turn begins
4,080 m along track Y from the start. Each turn has four yellow
pads that add 50% to your speed. Both boosts last
1.65 s. Braking ends the boost. Jumping over a pad or braking
as you cross it leaves it unused.

Drive through 50 metal rings spaced 212 m along track Y.
The first ring is blue, 53 m from the starting line. Neon
strips inside the rim and on both faces alternate blue and
yellow from ring to ring. At 684 km/h you pass a ring
every 1.12 seconds.

The first time you select Jupiter, the graphics card draws eight
360° cloud panoramas at 8,192 by 2,048 pixels each and keeps them
in memory. One view blends into the next every 4 seconds. The
clouds cycle over 32 seconds as the horizon drifts. P pauses
both the sky and the lights.

On Coil, hold W from rest and stay in the middle. You cross
two boost pads and reach the fork 632 m along track Y in about
7.7 seconds. In the driving test the next 14 straights average
about 3 seconds each. Braking, drifting and using a turbo
change those times.

Take either route to the ice arch. On Coil, head straight for
226 m after the routes meet, then turn right. Brake before the
tight left hairpin on the way back. Its centre line turns on
a radius of about 44 m in the world XY plane.

On Rift, steer left as you climb the silver road. At the summit,
follow the red lights through the ice. Two bends with a radius of
100 m join a 220 m vertical dive along world Z to the glass tunnel
420 m below the crest. The glass tunnel has 72 sections, each
about 21 m along track Y. The HUD shows depth below the summit
in metres. Look to either side and overhead for the five leviathans.
The return climbs through the ice to the same start line. The
side rails keep the car on the track even during a jump.

A lit arch casts a pool of light on the darker road about every
63 m along track Y. Cyan arrows point ahead on both shoulders.
Glowing amber arrows on the outside of each bend show where to turn.

Rift is generated in [Rift.ag](../europaplay/Rift.ag). Its terrain
and underwater scene are in [RiftView.ag](../europaplay/RiftView.ag).
The Blender export commands below apply to the other courses.

## Drive Rosewing, Vesper, Scarab or Hornet

The game opens with Rosewing selected. Press **V** to cycle through
**Rosewing**, **Vesper**, **Scarab** and **Hornet**, or click a name
at the top left. Scarab starts in green with yellow slats and an
orange fin. Hornet starts in gold with navy stripes and four jets.
Each remembers its own paint until you close the game.
All four cars use glossy metallic paint. The lamps under Scarab's
yellow ribs and behind Hornet's two rear grilles glow amber at
idle and brighten with thrust. Boost turns the centres warm white.
Vesper has a ruby light behind the slats between its engines.
Hover over one of the seven cars or press Left and Right to
preview the paint.
Drag across the large car to turn it around its vertical Z axis.
Click a dock car or press Enter to start a time trial in that car.
The large car, its reflection and all seven previews share one
mesh. Starting a race keeps the paint and uses a lighter mesh.
Press C or Escape to return to the showroom.

W applies thrust in the direction the car faces. When the car is
moving, A and D or the left and right arrows turn it around world Z.
At 0 km/h the heading stays fixed. On Scarab, the fin and divider
turn on one front pivot. Both nozzles follow up to 9 degrees each
way about the car's vertical Z axis. The plume starts in the throat
of each jet, expands at the rim and trails with the airflow.
Release the steering key to keep that heading. The car can slide
while its grip pulls it into the turn. S brakes and then backs up.

On level ground the car accelerates to each lap's higher speed
when you hold the throttle. Crossing the line keeps your current
velocity. The table shows speeds in km/h.

| Lap | Cruise | Turbo or drift limit | Yellow limit | Purple limit |
| --- | ---: | ---: | ---: | ---: |
| 1 | 281 | 342 | 513 | 684 |
| 2 | 351 | 427.5 | 641.25 | 855 |
| 3 | 422 | 513 | 769.5 | 1,026 |

Lap 2 adds 25% to lap 1 speed and lap 3 adds 50%. As your
speed rises above 78 m/s, the steering rate about Z and
sideways grip increase by half the speed bonus. They top
out at 12.5% extra on lap 2 and 25% extra on lap 3. Boosts
can push your speed higher without adding more steering.

Moving onto a metal shoulder adds up to 10% to your steering
rate. The effect builds with the fraction of the hull over the
shoulder. It works under power and during a lift-off drift.
At first the touching wing kicks up, rolling the car about
its local Y axis. Fully on the shoulder, the car pivots at
the nose about its local X axis. The rear rises and falls
about 8.3 cm along car Z. At cruising speed the car rocks
3.4 times a second on lap 1 and 3.8 times a second on laps
2 and 3. The motion stops at rest and during jumps.
Canyon has plasma across the full width between the rails.

To drift, let go of W or Up and steer into the turn. The car
turns more sharply and grips harder across the whole road.
At a forward speed of 14 m/s or more the steering rate rises
by 55% and the sideways grip by 50%. Both ease in at low speed.

Above 14 m/s, the DRIFT meter fills while the tail slides out.
After 0.15 s of sliding you reach the white mark. Press W or Up
again to boost, even while steering. If you straighten first,
READY shows that the charge is yours until you accelerate,
brake, leave the ground, hit an obstacle or slow to 14 m/s.

The gold jets and BOOST meter show the bonus. A full charge
takes 0.75 s of sliding and gives 1.7 s of extra thrust.
Braking or hitting a rail or rock cancels the bonus.

Coil has gold arrows, red mines and two kinds of power-up.
The first arrows are 26 m along track Y. Cross them forwards
on the road to add 50% to your speed. The boost lasts
1.65 s. Braking or jumping over the arrows leaves them unused.

At 60 m along track Y, take the cyan shield on the left or
the green lightning bolt on the right. The shield blocks one
mine automatically. The bolt stores a turbo. Hold W or Up
and tap E while driving forwards on the ground for an extra
18, 22.5 or 27 m/s on laps 1, 2 or 3. The boost lasts 1.7 s.

The first two mines sit 5 m off centre along track X, one on
the left at 180 m along track Y and one on the right at 286 m.
The centre stays clear to the second pad at 380 m and on to
the fork. Avoid a mine or jump about 30 m before it at racing
speed. A hit takes 40% off your speed and ends your boost.
You can carry one shield and one turbo into the next lap.
Used arrows, mines and pickups return after a complete lap.
Pressing R resets the course and clears both power-ups.

For a U-turn, slow to a roll and hold A or D until you face back
down the canyon, then accelerate. From a stop, start moving
before you turn. Release the throttle for a tighter turn.

On Canyon the fork comes earlier, 170 m from the start along
track Y. On either course you can change your mind while the
two paths are still open to each other.

- Turn left for the rim. The ice climbs 21.2 m above the start
  along world Z on Coil and 20 m on Canyon.
- Turn right for the cavern. Straighten out before the lip,
  157 m beyond the fork. Drive over it to fall 20 m down world Z.
  The fall lasts about 1.08 seconds. You can turn around below
  the ledge, but the cliff blocks the way back up.

The routes meet before the ice arch. On the return, the canyon
walls come down to about 1.55 m above the road along world Z.
Press Space to jump. The car keeps its velocity along world X
and Y at takeoff, including when you hold an arrow key. Line up
before jumping a beam or a lava gap. The shelf starts about
17.5 m from the centre along track X on Coil and 15.5 m on Canyon.
To return, build speed towards the road and jump the beam.
You can stay outside as long as you like. Watch for rocks and
steep banks.

Every race lasts three laps. The beam, plasma, wake and light
on the car follow the colours from Hyper Race. Lap 1 is purple,
lap 2 is green and lap 3 is orange. Classic uses those colours
on its strips and walls. Boost pads keep their own colours.

The timer records a lap after you pass all three quarter marks
in order and cross the line in the forward direction. Backing
over the line and driving forward again keeps the clock running.
On Coil, Rift, Caldera and Orbit the centre of the checkered
stripe is 4.72 m ahead of the grid centre along track Y.

After lap 3 the car holds at the finish. The display shows
the total time and fastest lap of this race. The camera circles
the car once every 12 seconds. Q cycles through chase, hood,
high and orbit views. R starts a new race. C returns to
selection. Your best lap on the course stays saved for the
session.

The plasma road banks into each turn by up to 24° about track Y.
The road takes its tilt and height from the bends ahead and
behind along track Y. On the fork routes it smooths the tilt
over 44 m in each direction. Height uses the same stretch on
Coil and 72 m on Canyon. On the return, both use 76 m each way.
The outside rail rises and the inside rail drops. Gravity pulls
the car towards the inside. The ice keeps its own slope. Each
beam face stays 1 m tall along the bank's Z axis.

| Course | Rail spacing on bank X | Rise on world Z at 24° |
| --- | --- | --- |
| Coil | 42 m | 17.08 m |
| Canyon | 36 m | 14.64 m |

Coil, Rift, Caldera and Orbit span 42 m across road X. The
plasma occupies the middle 24 m, with a 9 m metal shoulder on
each side. Deck panels and rail sections run about 21 m along
road Y. Their lengths vary to fit between junctions. The game
keeps the half-metre mesh spacing where a pad meets the deck.

At the Coil start, the centre sits at −0.60 m on world Z.
The road rises 5.33 m from the centre to each rail. The curve
flattens where the two routes meet and gets shallower near
the open ice for jumps.

The silver inner channel stands 110 cm along road Z with an
11 cm bevel across road X. The opening is 90.9 cm high along
Z and reaches 29.1 cm into the deck along X. All four plasma
layers meet the 81.6 cm lens on each side of the road. The
light spreads from the lens onto the edge of the deck.

As the car passes a gap in the strip, the light fades from
nose to tail. The nearer side catches the stronger highlight.
On Rift a strip repeats every 41.9 m along track Y. Its long
gap spans about 10.5 m, or 0.14 seconds at 265 km/h. The
short joints soften at speed. The metal shoulder blocks the
light behind the strip.

At the grid, each side has twin rails and cyan light tiles.
Follow the red sills to the tapered divider at the fork. On
open bends, look for three amber arrows on each outer fin.
The inside has a low curb with cyan lamps. The cavern uses
dark deck plates, a red light strip and a bowed glass screen.

After the routes meet, both climb the first hairpin and
descend through a second tunnel. It starts 480 m past the
merge on track Y and runs for 340 m. Look through the glass
on the right for the Leviathan. It uses the same model and
glow as the standalone viewer. P pauses the swim and the race.

On Canyon, the plasma spans the full 36 m along road X.
A continuous strip glows along the centre of each beam face. The
road starts 2.15 m above the ice along world Z and lowers to
95 cm for surface jumps. On both courses the anchors lean
forward 45° in side view, about 48 m apart along track Y.

The ice and lava use six resolutions for the reflected scene,
starting at 832 by 468 pixels. The shaders fade fine scratches
and lamp seams as they get smaller than a screen pixel.

The car follows the bank of the road. Its extra tilt about
local Y follows sideways acceleration in the world XY plane.
Turning the nose during a straight jump leaves the car level.
The camera follows the direction of travel so you can see
the side of the car as its nose turns into a drift. At low
speed and in reverse it eases back behind the nose. It sits
9.4 m behind the car at rest and 10.3 m back at cruising
speed, measured in the world XY plane. It moves closer near
rock and looks down over the drop at low speed. The car and
camera adjust 120 times a second.
The road blur reaches its normal maximum at each lap's cruising
speed. A boost adds stronger streaks that fade in its last 0.24 s.

The plasma brightens from the centre towards the edges.
An exponential curve makes the change faster near each
edge. Together the four layers have
about 46% opacity at the centre and 68% near the edges.
You can see the ice and finish line through the glow.
Its 24 m Perlin pattern drifts at 1.5 m/s along world Y even
when parked. Pausing the game freezes the glow.
The car brightens a broad bow and a wake down the middle of
the field as it gains speed. At the centre the bow follows
the car's heading and direction of travel equally. At either
rail it follows the direction of travel. The wake fades during
a jump. As the car sinks into the field on landing, a pulse of
light spreads out from the hull.

Each beam's contact area spans 55.2 cm along the bank's X axis.
Touch one with the hull and that side flashes blue. The shock
pushes you away from the beam, takes 16% off your speed along
it and limits forward thrust to 18% for 0.32 seconds. You can
touch either side of a beam. Clearing it avoids the shock.

| Action | Keys |
| --- | --- |
| Switch between Rosewing, Vesper, Scarab and Hornet | V on the car screen |
| Switch between Europa, Io and Jupiter | M on the car screen |
| Choose Coil or Rift on Europa | 1 or 2, or Up and Down |
| Change the camera during the race or at the finish | Q |
| Choose a paint finish | A and D or Left and Right |
| Take the selected car to the start | Enter |
| Leave the run and return to the dock | C or Escape |
| Accelerate | W or Up |
| Turn left or right | A and D or Left and Right |
| Brake, then reverse | Hold S or Down |
| Drift | Release W or Up and steer |
| Drift boost | Press W or Up again after the white mark |
| Use a stored turbo on Coil, Rift or Caldera | Hold W or Up and tap E |
| Jump | Space |
| Pause or resume | P |
| Restart at the line | R |

Gravity pulls the car down along world Z at 36 m/s². A normal
jump adds 14 m/s upward relative to the road. On level ground
the car rises about 2.66 m above its usual 48 cm hover height
along world Z. When your momentum would carry you across a rail,
the jump adds 2.4 m/s more upward speed and extra lift in the trough.
Caldera adds height over lava gaps without changing your aim.

In the Coil landing test the car dipped 71 cm below hover
along world Z after a normal jump, rebounded 26 cm above it
and settled within 5 mm of hover after 1.25 seconds. The field
slows a fast fall as soon as the car enters it. In the air you
can turn the nose while momentum carries you along your original
path.

Gravity slows the car uphill. The timer starts with forward or
reverse thrust. It shows hundredths of a second. Restarting
keeps the best lap.

Run `./europatrack/play --prepare` to build without opening a window.
A live update keeps the car, position, heading, velocity, route,
drift charge, boost time, lap, timer and pause state.
With manual reload enabled, press
Ctrl+Shift+R or Cmd+Shift+R to apply the update.

Use `silver --test europaplay` to check free turns, coasting,
reverse, drift, the timer, dock, both routes, drop, ice mesh,
rail slopes and contacts, camera motion in both directions,
surface jumps, the original circuit, track selection, Rift and
Orbit. The Orbit tests check the rings, the position and speed
of every pad and a lap through all 44 pads. Use
`EUROPA_CANYON=1 silver --test europaplay` to check Canyon.
The player code is in [europaplay](../europaplay).

## Inspect Coil parts

[Coil-parts.blend](outputs/europa/Coil-parts.blend) has two scenes.
Choose **01 Barriers** for parts A to I or **02 Decks** for
J to R. Each part has its own collection. Local X goes across
the road, Y points forward and Z goes up. Units are metres.

The Blender collections are editable studio models. EuropaPlay
builds the racing meshes along the banked curves in
[Barriers.ag](../europaplay/Barriers.ag) and
[Glacier.ag](../europaplay/Glacier.ag). The game draws the
small fittings and lights in [Alloy.ag](../europaplay/Alloy.ag)
and [Frozen.ag](../europaplay/Frozen.ag). Editing a studio
collection does not alter the live course.

To make a fresh copy, pass an output file to the generator.

```sh
blender -b --factory-startup --python-exit-code 1 \
    -P europatrack/parts.py -- /tmp/Coil-review.blend
```

An optional second argument names the existing folder where
Blender should render the two PNG previews.

## Edit Coil or Canyon

Open [Coil.blend](outputs/europa/Coil.blend) or
[Canyon.blend](outputs/europa/Canyon.blend) and edit the six
open Bézier curves. Keep each object's `section` property.
In Coil the pink Return curve forms the bends after the arch.
Gold marks the rim and blue marks the cavern. The hidden
`Road width preview` object in Blender shows the original
24 m across local X. Allow another 9 m on each side for Coil
and 6 m for Canyon. The game reads only the centre lines.
On the first 950 m of the return along track Y,
[Network.ag](../europaplay/Network.ag) adds a 14 m rise and
a 28 m descent along world Z, then returns to the guide.
World X and Y are the horizontal plane in metres. World Z is
height in metres. The start faces positive Y.

| Section | Where the curve goes |
| --- | --- |
| Approach | Start to fork |
| Rim | Fork to the merge via the left ridge |
| Lip | Fork to the cliff on the right |
| Drop | Cliff to the lower ice, from Z = 0 m to Z = −20 m |
| Cavern | Lower ice back to the merge |
| Return | Merge to the start through the arch |

Point each curve in the direction of travel. Match endpoints
within 5 cm in 3D and line up their handles for a smooth turn.
Keep Drop straight for the 130 m across the horizontal plane.
Its last anchor sets the ice height below the cliff. The car
falls under gravity as soon as the rear clears the lip.
The roof slopes down between 100 m and 246 m beyond the lip
along track Y so a boosted jump clears the ceiling.

Save the curves and run `./europatrack/play` again. Blender
exports the world positions of the anchors and handles to
`install/share/europa/coil.bin` or `install/share/europa/canyon.bin`.
Silver samples the curves every 50 cm along the horizontal
route and follows their joins.
When drawing a hairpin, allow 42 m across road X on Coil and
36 m on Canyon. With 54 m between the centre lines in world XY,
the gap between the two inner rail centres is 12 m on Coil and
18 m on Canyon. Both roads can share the same ice wall.

The ground at each point uses the shortest horizontal distance
to any section of either route, including the opposite side of
the same turn. Both roads share one ice floor. Snow can rise
in the gap as it widens, then rock once there is room. This
works for roads beside each other in world XY. A crossing with
one road directly above another would need two floor heights.

The main cliffs use 2 m cells along world X, Y and Z. Near the
road, the game shapes snow and rock at 1 m intervals along
world X and Y. The cliffs and floor share the same snow and
the shadows cast by the peaks. The Golden Kenai height map
gives the large stone slabs their relief. Each tile spans 32 m
along world X or Y and 40 m along world Z. Sea Pinnacle adds
smaller chips and snow texture. The depth of the grooves fades
between 85 m and 195 m from the camera.

The low surface runs from 48.5% to 75% of the Return curve,
measured along track Y. Each transition takes 22.5% of that
curve. The floor and the plasma beams follow the guide. The
inside rails leave the fork and merge open.

## Drive the original circuit

Run `EUROPA_CLASSIC=1 ./europatrack/play` to drive the 768 m
banked circuit. The launcher also tracks changes to its palette,
spreadsheet and all four cars. It builds both Silver modules and
exports the game files to `install/share/europa`. On all three
axes X, Y and Z, Rosewing and Scarab race at 56% of the exported
size, Vesper at 67.2% and Hornet at 64.4%.

The game export keeps all 24 layout rows and the 768 m centre
line. It widens the road by 50% along local X and doubles the
length of repeating kerb and wall pieces along local Y. The
saved Blender scene and spreadsheet keep their original sizes.

## Inspect the original circuit mesh

Open [Europa.blend](outputs/europa/Europa.blend) in Blender 4.5.
Use the frame number in Layout to switch between six fixed cameras.

| Frame | View |
| --- | --- |
| 1 | Two banked extensions around the flat road |
| 2 | The chevrons at road height |
| 3 | The centre channel at road height |
| 4 | The two full-width kerbs meeting at a lane exit |
| 5 | The whole circuit |
| 6 | Road-height view of the two extension joints |

## Edit the track

- **Route** — In the Europa scene, switch to Modeling and select
  Guide in the Outliner. Press Tab to edit the closed Bézier curve.
  The track follows it immediately. The 24 sections divide its length
  evenly. Each spans 32 m along the supplied 768 m guide. The cameras stay
  at their original positions when you change the route.
- **Shape** — Switch the scene selector to Palette. Edit a named mesh
  in Edit Mode. Its linked copies and cropped panels follow the edit.
  Local X runs from the inner edge to the outer edge in metres,
  Y runs forward from 0 to 32 m, and Z measures height above the road
  in metres. Keep the ends and the outside dimensions aligned.
  A Simple subdivision modifier adds points before bending.
- **Layout** — Save changes to [Sections.xlsx](outputs/europa/Sections.xlsx)
  beside the Blender file. In Blender, return to Object Mode, open
  Scripting, put the pointer in the Refresh.py editor and press Alt+P.
  Review the result before saving the Blender file. Refresh reads the
  workbook and preserves the curve and palette meshes.

Each row is one section. Column C selects the shared centre. Columns
D through I run from the centre to the left wall. J through O run to
the right wall. The side kerbs in G and M follow the side lanes in F
and L. Choose Arrow or Apron to add a lane and Off to close it.

## Bank the extensions

In Sections, enter degrees in column P for the left extension and R
for the right. Column Q shows the fixed middle angle of 0°. Use a
positive value to lift the outside edge, a negative one to lower it,
or zero to keep it flat. The controls accept −90° to 90°. A closed
side ignores its angle. Save the workbook and run Refresh.py.

Section 4 uses P12 = 12° and R12 = 16°. The two hinges run along
local Y at the outside edges of the road kerbs. The panel, outer
kerb, plasma strip and wall turn together. A separate connector
closes the underside of each joint. The palette stays unchanged.

The sheet gives the angle halfway along each section. Neighbours
meet at their average angle. The bank changes smoothly along Y and
eases to zero over the last metre of open width across local X,
before the kerbs overlap. The main road stays level across local X
as the guide climbs and descends.

The outer kerb moves across local X to overlap the road kerb at a
join. Both stay 76 cm wide on X and 9 cm high on Z. The outer piece
sits up to 2 mm lower on Z during the overlap. The panel between them
is cut back along X, keeping the chevrons at their original size.

## Silver and the game

Run `./europatrack/play --prepare` to build the game without opening it.
After a change to `Rosewing/Rosewing.blend`, the launcher exports
`rosewing-showroom.glb` at Blender's render subdivision levels.
It then makes `rosewing.glb`, `rosewing-ice.glb` and
`rosewing-normal.png` for racing. All four files go into
`install/share/europa`. Road edits alone reuse them. The original
Blender file stays intact.

After a change to `Vesper/Vesper.blend` or `europatrack/vesper.py`,
the launcher exports `vesper-showroom.glb`, `vesper.glb` and
`vesper-ice.glb`. The exporter samples the subdivided panels at
their control points. The window and slats stay together. The wing
and light share the engine surround. The opaque light box stays
in the engine bay when you lift the hatch. The shader draws the
rings and vanes on the recessed jets. The cockpit, small fittings
and tubes are omitted. The showroom uses 33,368 triangles. The
racer uses 6,508 plus 1,404 for the ice reflection and 4 for
screen effects.

After a change to `Scarab/Scarab.blend` or `europatrack/scarab.py`,
the launcher exports `scarab-showroom.glb`, `scarab.glb` and
`scarab-ice.glb`. The showroom uses Blender's render subdivision
levels for 2,567,728 triangles. The racer keeps all 30 vanes in
each engine and uses 129,614 triangles, plus 8,234 for the ice
reflection and 4 for screen effects. The second set of UV coordinates
stores the fin and jet pivots in metres along local X and Y.

In Blender's Edit Mode, edit the Hornet body on the positive X
side. Mirror runs before subdivision. The nose top, side pods,
outer skirts and spoiler top share the Marigold metallic clear coat.

After a change to `Hornet/Hornet.blend` or `europatrack/hornet.py`,
the launcher exports `hornet-showroom.glb` (2,468,480 triangles),
`hornet.glb` (139,562) and `hornet-ice.glb` (12,792). Each pair of
jets shares one oval opening. Their centres are 609.5 mm apart on
local Z in the exported models. A change to the shared exporter
`europatrack/subdivision.py` updates both Scarab and Hornet.

Rosewing and Vesper each use up to 8,000 triangles per race frame.
This includes the car, its softer reflection in the ice and four
triangles for the car image and jets. The showroom draws its seven
previews separately and reuses each image while that preview is still.

For Rosewing the exporter samples the body and skips the interior
behind the opaque canopy. It bakes the panel seams, fasteners and
engine details into one 2048 by 2048 pixel map for all seven finishes.
Red, green and blue store the surface direction along the car's local
X, Y and Z axes. Alpha marks the paint, dark trim and lights.
The chase camera draws the car once in close-up. It averages the
colour samples and keeps their centre depth so rails can hide the car.
In the nose view, the visible part of the car fills a screen-sized
image. The road blur stops where that image records the hood.

Run `silver --build europatrack` from the Silver root to build the
generator. Run `silver --test europatrack` for the layout and mesh tests.
The saved file opens and bends without the executable. Refresh uses
`install/build/europatrack` or the file named by `EUROPA_GENERATOR`.

`Palette.ag` builds the straight pieces. `europatrack.ag` places them.
With no input the executable writes the palette meshes. With
`EUROPA_ROWS` set, each section has 13 comma-separated choices and
two optional trailing angles in degrees, left then right. Omit both
for a flat road. Separate rows with semicolons. For each slot it writes the section,
column and part, then the entry, middle and exit values. These give
the offset across X in metres, the signed X scale, the Z scale and the
panel cut position on X in metres. The final three values give the
pivot X in metres, signed rotation around local Y in degrees and
open width in metres. A negative X scale mirrors the left side.
Blank side slots are hidden.

For a fresh scene, run this command from the Silver root. It writes
over Europa.blend, so keep edits in a separate copy first.

```sh
blender -b -t 20 --factory-startup --python-exit-code 1 \
  -P europatrack/track.py -- --create
```

Export visible section meshes and their joint connectors from Europa. Skip the Palette
scene, the hidden Panel limits collection and the cameras. Each mesh
carries `surface_id` per face. Its `surface_names` list gives the names
in ID order, starting at zero. The evaluated `part_m` attribute stores
each point's original local X, Y and Z in metres before bending.
`Review` supplies only viewport colours. The file contains no Blender
materials or image textures.
