# Orion Europa

## Update the track assets

The world menu has eleven courses. Each uses its own `.path` and
`.seg` files in [tracks](../europaplay/tracks). Undertow builds
its guide from the path. The other courses use a saved `.guide`.
The update command also checks Canyon and Classic.

Save the guides and the section sheet. From the Silver root run

```sh
./europatrack/update-tracks
```

The command builds both Silver modules, exports the saved roads,
generates the game scenery and checks every course. It keeps the
Blender files, spreadsheet and cars untouched. It exits before
building if EuropaPlay or the track generator is running.

| Course | Additional assets and scenery | Files written for the game |
| --- | --- | --- |
| Coil | Coil.blend | coil.bin and Coil.rgnv |
| Rift | Rift.ag and RiftView.ag | Rift.rgnv |
| Breach | Breach.ag and RiftView.ag | Generated in game |
| Undertow | Undertow.path and Undertow.seg | Generated in game |
| Caldera | Io.ag and IoView.ag | Caldera.rgnv |
| Orbit | Orbit.ag and Jovian.ag | Generated in game |
| Earthrise | Moon.ag and MoonView.ag | Generated in game |
| Moon Hopper | Hopper.ag, MoonView.ag and Impact.ag | Generated in game |
| Valles Marineris | Mars-parts.blend, Mars.ag, Mariner.ag and MarsView.ag | mars.bin |
| Tharsis | Tharsis.ag, Tharsis.land and the Mariner palette | Generated in game |
| Pluto | Pluto.ag, PlutoView.ag and PlutoSea.ag | Generated in game |

The Blender inputs live in `europatrack/outputs/europa`. The Silver
course sources live in `europaplay`. The updater uses the same course
builders as the game. It checks the geometry of every course,
including the two separate launches for Classic and Canyon.

The [visibility tool](pvs/README.md) runs on a hardware GPU using
Vulkan 1.2 or newer. On macOS it uses Silver's MoltenVK installation.
It opens no window. It bakes the three courses that use saved
visibility, checks the camera views, then reloads each file and tests
more views. If any check fails or an input changes during generation,
the installed track files stay in place. Correct the error or finish
saving, then run the same command again.

The road, guides and Mars parts go in `install/share/europa`.
On macOS, the updater writes the three visibility files to
`~/Library/Caches/silver-europaplay` so the shared files in
`europaplay/rgnv` remain usable on Linux. The game checks the
geometry and camera regions before using either copy.
Run the full command after changing the scenery, route, camera
sweep or triangle order.

`./europatrack/play --prepare` also runs the full update on a Mac
if a local visibility file is missing or empty. An ordinary launch
refreshes changed Blender outputs and skips the GPU bake.

## Rebuild the Mars relief

[MarsView.ag](../europaplay/MarsView.ag) builds the cliffs and
valley floor around the course. The landforms are synthetic.
The perspective views of Valles Marineris guided the shapes and
colours. They do not supply surveyed heights.

To regenerate the three maps in `europaplay/textures`, run
[mars_relief.py](mars_relief.py) with Python 3, NumPy and Pillow.

```sh
python3 europatrack/mars_relief.py
silver --build europaplay
```

| Map | Metres per pixel | Surface |
| --- | --- | --- |
| mariner-walls.png | 0.25 | 512 m across the cliff on world X or Y and 256 m down Z |
| mariner-talus.png | 0.15625 | 160 m on world X and 160 m on world Y |
| mariner-basin.png | 2 | 4,096 m on world X and 4,096 m on world Y, centred at the origin |

On the two repeating maps, red and green store the negative
slopes along image X and Y. Subtract 0.5 from each normalised
channel and divide by 0.28 to get metres per metre. Blue stores
the height above the local surface. Subtract 0.5 and multiply
by 40 m for walls or 10 m for talus. Alpha records exposure to
light between neighbouring ridges.

The basin uses 16-bit greyscale. Multiply the normalised value
by 425 m and subtract 550 m to recover world Z. The game samples
the inner basin every 8 m on world X and Y and rounds the mesh
before calculating its lighting.

## Edit a track in the game

Select a world on the main menu. **Race** opens car and paint
selection. **Track Editor** or **E** opens the selected course.
On courses with movable terrain, choose **Segments** or **Path**
to go from the landscape to the road.
During a race press **P**, then **Tab** to open the editor
at the car. **Esc** returns to the world or the paused race.

Click the road to select one whole segment. A faint wireframe marks
both edges and the surface between them. The heading shows its number
and distance along track Y in metres. Step with the arrows or drag
the bottom slider. Left and right follow the direction of travel.
The grid in Segments and Path stays at world Z 0 m. Lines follow
world X and Y at 5, 20, 100 and 500 m intervals. The label also
shows the road height on world Z in metres. Deep below the surface
the grid is overhead. Right or middle drag rotates
the view. Hold **Shift** while dragging to pan. The wheel zooms
and **Home** restores the camera.

Each edge has a **Wall** and an **Extension** button. Click either
to cycle the corresponding model. Hold **Shift** to cycle backwards.
Right-clicking a side also cycles its wall. **Reset segment** restores
both walls, both extension models, both widths and the bank angle
from the module.

**Auto** interpolates the bank between explicit angles. Use **A**
or click **Auto** above a manual value to return to interpolation.
Click the angle or press **B** to type a segment bank in degrees
around local forward Y. Press **Enter** to apply or **Esc** to
cancel. Use up to three decimal places.
The minus and plus buttons go to the next whole
degree. Hold **Shift** for five degrees. At the segment centre, a
positive angle rolls the whole road around forward Y and raises
the driver's right edge on a level section. Bank adds to the path's
own roll. At 0° the segment follows the orientation of the path.
Every course accepts angles from −180° to +180°.

Drag a handle along local X. Release to preview the new width.
Each side can move 4 m inward or 5 m outward in steps of 1 m.
Beyond 2 m outward the extra width also raises the bank on local Z.
The glass tube limits outward travel on tight bends. Adjacent edges
meet halfway between the two settings. Jump lips stay fixed.

### Edit the path

Choose **Path** or press **F**. The cyan curve and its points appear
on the 3D road. Click a point or use the left and right arrow keys.
Only the selected point turns yellow. Other road points stay cyan.
The camera centres on the selected point. Clicking empty space
doesn't place a point.

* Drag the point along course X and Y in metres. A drag starts
  after 4 pixels of mouse movement.
* Hold **Ctrl** or **Cmd** on a connected point to see two hollow
  purple squares. Drag one to bend the curve entering or leaving
  the point. Release the key to hide the squares.
* Drag the purple **UP** handle around its ring to set the point's
  roll around the path tangent. Click **Roll** or press **R** to
  type an angle from −180° to +180°. Press **Enter** to apply.
  At 0° the up direction follows the slope. At 180° the road
  faces down. Neighbouring points turn through the shorter arc.
  Use 0°, 90°, 180°, −90°, 0° on five points for a full roll.
* Hold **Shift** and drag a point or handle to change its height
  along Z. The green **Z** handle also moves the selected point
  vertically. The up and down keys move it by 1 m.
* Press **Z** or click **Elevation Z**, type a height in metres
  such as `-1550`, and press **Enter**. **Esc** cancels entry.
* Right or middle drag rotates the view. Hold **Shift** with that
  button to pan. Use the wheel to zoom and **Home** to recentre.

**Reset point** restores the point, its roll and both handles.
Choose **Segments** or press **F** again for walls and bank angles.

At a built-in drop, choose **Connect Drop** to put road between
the lip and the landing, or **Restore Drop** to reopen the gap.
For example, use Coil segment 38 or either of points 11 and 12.
This control applies to the drop on Coil, Caldera and Canyon.
It leaves the separate jump pads and their gaps alone.

### Extend the course

Select the last point to keep before the new stretch. Choose
**Disconnect** or press **D**. The section immediately ahead opens.
Its far end stays in place as a green ring marked **Join**.

* To cut out a point instead, click it and press **Delete** or
  choose **Remove**. The gap runs from its previous neighbor to
  its next neighbor. Forks, merges and the ends of a built-in
  drop stay in place. **Cancel** restores the removed points.
* The editor shows 12 whole segments ahead. The first segment is
  gold. Faint lines inside it are drawing guides.
  **Segment Length** shows the fitted model spacing along track Y
  in metres for this section. The path uses that spacing in the
  horizontal X Y plane even when you change the pitch.
* **Turn** rotates around local up and **Pitch** around local right,
  each by up to 10° per segment. **Twist** rotates around local forward
  by up to 4° per segment. Each segment inherits the previous orientation,
  including when upside down. **Straight** sets all three angles to
  0°. **Snap** centres the angle sliders when released
  near the middle.
* **Place** or **Space** advances one whole segment and adds a
  single editable point at the gold line.
* Click another point to edit it while the path is open. This
  includes earlier cyan points and the centre of **Join**.
  **Resume** or **Enter** returns to the open end. **Delete** at
  **Join** moves the ring to the next point, widening the gap.
* Select the last point and drag it to adjust it. Hold **Shift** while
  dragging or press **Z** to set its height along course Z in metres.
  Drag **UP** to change its roll. Drag empty space to orbit the view.
* The gold line ends at the last placed point. **Connect** keeps
  its direction and slope. A dotted green curve shows the return
  to **Join** when it fits. If the ring is behind you, turn back
  toward it with more segments or use **Delete Last**.
* Points need 4 m of separation in 3D and between 0.5 m and 20 km
  in the X Y plane. Red warns of a tight bend or invalid spacing.
* **Delete Last** or **Backspace** takes back the latest point.
  **Cancel** restores the section you disconnected.
* From the open end, drag the last point onto the ring, click
  its green rim, choose **Connect** or press **Enter**.

**Save** keeps an open path in your user folder. Opening the editor
again resumes that draft. Races use the last connected route.
Connecting updates lap length and the positions of jumps and course
items along track Y. The existing segment rows cover the new length
of their section in the same order.

The editor uses the course's X, Y and Z coordinates before any world
transform, including Rift's dive. Each line in `.path` gives the
absolute position of one control point in metres. The matching
`.guide` stores the original curve sampled every 0.5 m, shared
junctions, jumps, shortcuts and control point distances. The editor
uses the sampled curve to set each initial handle. It applies cubic
Bézier offsets to that curve so untouched spans retain their shape.
Moving a point preserves the original segment numbers. Keep the
original control points in order.
Connected additions appear at the end of the file. For example,
`after 1 2 4.4 -605.3 0` inserts a point between points 1 and 2
at X 4.4 m, Y −605.3 m and Z 0 m. Its line number identifies it
for later connections. Up to five optional fields follow the coordinates.
The first two are the incoming and outgoing handle offsets in
X,Y,Z millimetres. The third is 1 for a connected drop or 0 for the
original surface. The fourth is point roll in degrees, defaulting to
0°. The fifth is 1 for a removed point and defaults to 0. Keeping its
row preserves the file IDs of all later points. The editor counts
only connected points after a removal.
For example, `39 151 0 0,0,0 0,0,8000 1 180` connects the drop
at Coil point 11, moves its outgoing handle up 8 m on Z and turns
the path upside down there. The segment bank is unchanged.

### Move mountains, volcanoes and ridges

Choose **Track Editor** on Pluto, Io or Mars to see the terrain.
From Segments or Path, click **Terrain** or press **T**.
The lines follow the course, including both branches.
Grid lines are 50 m apart along world X and Y. Each dot marks a
movable object. A ridge has one dot near the jump landing.

On Mars, **1** selects the original Valles Marineris valley with
two movable landing ridges. **2** selects Tharsis. The game builds
its plains, craters and 32 movable mountains, mesas and shield
volcanoes from the terrain data. Move a peak across the road or
lower a path point into the ground to create a tunnel. **Terrain
Test** moves the first shield volcano and the second object, a mesa,
to change the first tunnel.

* Drag a dot to move the object in whole metres on world X and Y.
  Its height on Z and the shape of the rock stay fixed. Press **Esc**
  during a drag to cancel it. The selected dot is gold.
* Use **<** and **>** or the arrow keys to find another object.
  **Focus** or **Home** centres the camera on the selected dot.
  **Reset** returns that object to the layout's starting position.
* Use the wheel to zoom, right drag to rotate and Shift with right
  drag to pan. **T** goes back to the road controls.
* **Undo** reverses one drag. **Save** writes the edits. The editor
  shows the solid objects so you can move them again. Returning to
  the race rebuilds the openings, shadows and collision surfaces.

On the world menu, **Terrain Test** or **T** loads a test layout.
Choose **Race** to drive it or **Track Editor** to move its objects.
**Original** returns to your regular course. Test saves use
`Pluto-Test.seg`, `Caldera-Test.seg`, `Mars-Test.seg` or
`Tharsis-Test.seg` in the user folder. The merge command reads
only regular course saves.

In a `.land` file, each `mountain`, `volcano`, `mesa` or `shield`
row gives the kind,
original X and Y, height on Z, radii on X and Y, rust flag, then
offsets on X and Y. All distances are in metres. Io volcano centres
stay within −2,048 to 2,048 m on both world X and Y. A ridge row
uses `ridge first_landing` or `ridge last_landing` followed by
the X and Y offsets in metres. Valles Marineris keeps its cliff shape.
Each `.test` row gives a one-based object number and its test
offsets on X and Y in metres.

### Undo and save your work

Click **Undo** or press **Ctrl+Z** or **Cmd+Z** to undo the last
change on this track. Path and segment edits share the last 100
steps. Each drag counts once. Selecting a point and moving the
camera take no steps. Undoing **Connect** reopens the gap with
the placed points intact.

Changes stay in memory until **Save**, **Ctrl+S** or **Cmd+S**.
The asterisk marks unsaved changes. After undoing a saved change,
save again to update the file. Discarding changes or reloading
the track from disk clears its undo history.
When leaving the editor with changes, choose **Save**, **Discard**
or **Keep editing**.

### Edit a course file

The heading gives the file and line in [tracks](../europaplay/tracks).
The first segment is line 1. The columns in order are the left and
right wall identifiers, left and right extensions along local X in
metres, bank around local Y in degrees or `auto`, then the left and
right extension model identifiers. Positive extension moves outward
on either side. Older rows default to zero width adjustment, Auto
bank and the first available extension model for missing fields.

```text
dust_screen open_edge -2 4 12.5 basalt_deck dust_grate
open_edge open_edge 0 0 auto rim_deck taper
```

Save the file to update the editor or paused race. An unsaved draft
blocks conflicting reloads. The editor draws its own view. A modified
race can draw the original groups of triangles until the next
visibility update.

Keep the rows in driving order. On a split route the lower route
comes first, followed by the upper branch alone. The two routes
share the approach and return rows. Keep `branch_gap` on the side
where the roads join. That side has no separate wall or handle.

[Palettes.txt](../europaplay/tracks/Palettes.txt) lists the wall and
extension choices in cycling order. Each course entry names a wall
palette, maximum absolute angle around forward Y in degrees and
extension palette.

| Palette | Course files | Segment spacing along local Y |
| --- | --- | --- |
| ice | Coil, Rift, Breach, Caldera, Orbit, Earthrise, Hopper | About 21 m |
| mariner | Mars, Pluto | About 36 m |

Canyon is a separate launch mode. It uses the ice walls and its own
extension list. The merge tool reads only courses registered in
`Palettes.txt`.

**Save** writes changes in the user's `europaplay` folder next
to `segments.txt`. On Linux this is `$XDG_STATE_HOME/europaplay/`
or `~/.local/state/europaplay/`. Each edit in the user's copy of the
course file records the line, field, original value and new value.
The `x_mm`, `y_mm` and `z_mm` fields use the point number in the
path file and integer millimetres. The `extend` field records a new
point number, the two points it joins and X,Y,Z in millimetres.
The `incoming` and `outgoing` fields record Bézier handle offsets
in X,Y,Z millimetres. The `bridge` field records the drop setting
at the point where the drop starts. The `roll` field records point
roll in degrees. An open end with a nonzero roll stores it after
the X,Y,Z millimetres in its `head` record.
An unfinished path uses `cut` and `head` records. Connect or cancel
and save before merging. Wall, extension and bank fields use segment
numbers.

```text
454 right landing_curb turn_marker
454 right_x 0 4
1 bank auto 12.5
1 right_deck basalt_deck dust_grate
1 z_mm 356000 358000
2 terrain 0,0 220,71
```

The terrain edit moves object 2 from zero offset to 220 m on
world X and 71 m on world Y. It leaves the road in place.

From the project root, preview a merge with
`./europatrack/merge-segments Pluto`. Run
`./europatrack/merge-segments Pluto --apply` to update the module's
`Pluto.seg`, `Pluto.path` and `Pluto.land` and clear the merged edits. Omit the
track name to include all registered tracks. Use `--store PATH`
to read another designer's folder.
If the same field has changed to a different value in the module,
the script stops before writing. Resolve that line in the saved
edits and preview again.

### Rumble strips

Rumble strips use only extra width along track X on their own side.
Zero and negative width adjustments leave the strip off. On ice
courses this also applies to a selected `rumble_strip` wall.

On Mariner courses the rail must move past the full panel's outer
edge. The panel grows into half the gap along track X. The strip
fills the other half up to the rail. The texture keeps its scale
in metres. Open edges and launch and landing panels have no
automatic strip.

### Mariner walls

Every Mariner wall uses the unlit **Open edge** in **01 Barriers**.
This steel side drops 2.84 m along local Z below the road. Choosing
`open_edge` alone leaves it driveable up to the edge, with no
raised barrier, lamps or rumble strip.

The last argument of `fit_palette` sets `lane.edge_x`. It measures
the distance in metres from the road centre to an open edge along
local X. Pluto uses `RAIL_X` (21 m) and Mars uses `MARS_EDGE`
(23.87 m). The steel under a raised wall reaches `MARS_EDGE`.
In [Mariner.ag](../europaplay/Mariner.ag), `edge_span` gives the
width on each side at the start, middle and end of a segment.
The open side widens smoothly to meet a wall or a jump lip.
The deck and steel side follow the same curve on banked turns.

[Mariner.ag](../europaplay/Mariner.ag) lists the `Part` names.
Ice, Mariner and Nacre use `BAY_Y`, a target of 21 m along track Y.
The game fits whole groups between jumps and spreads saved rows
over the resulting groups. Mariner and Nacre source groups span
12 m on Blender Y. Signs stand about 4 m tall along local Z.
Wall height, light placement and collision follow the same scale.

### Edit a model in Blender

Open [Mars-parts.blend](outputs/europa/Mars-parts.blend). The scene
**01 Barriers** contains A through I and S. **02 Shoulders** contains J
through R. Select a collection's parent to move the assembly on its
sheet. Select a mesh inside to change the part on the track.

Each group has 12 metres of space along local Y. Parts inside a
group can be shorter or overlap. For example, the three low rails
in the landing curb overlap by 126 mm along local Y. Local X runs
across the track and Z points up. Keep the group title, parent,
material slots and sector names intact. The exporter reads mesh
children relative to the parent. Keep paint, glass, fasteners and
lenses separate. The game places the 07 once on the left on the
first approach. The fork divider stays in the library because the
route has no split.

Bevels and screw meshes stay in Blender. The Mariner exporter
keeps 12 of the 24 wire sections per spring turn. Both exporters
store local surface coordinates in the existing vertex records.
To regenerate the shared surface map from the Silver root, run

```sh
blender -b --factory-startup -P europatrack/bake_palette.py
```

This bakes four Blender models into the 1024 by 1024 pixel
[palette map](../europaplay/textures/palette-normal.png).
Each quadrant covers 256 mm along each surface axis plus padding.
Red and green hold the normal along the two surface axes.
Blue holds reflectance. Alpha selects the metal screw or lamp.
The game fits the details in metres on each face at all three
distances.

Walls, shoulders and grooved curb groups share the same spacing
along track Y. Keep the grooves parallel on the Blender sheet.
Both strips follow the panel in the same direction along track Y.
The left and right stripes start with opposite colours. All three
detail levels bend the strip and panel at the same positions along
track Y. Collision heights are sampled every 0.25 m along local Y.

The game draws one of three versions of each part. Signs, curbs
and shoulders use simplified shapes even up close. The turn marker
uses 12, 8 or 2 triangles. All three versions share the same metal
frame and reflective lens on the front face.

When a course loads, the game reads the nine road extension
models in **02 Shoulders** from `mars.bin`. It records their
materials and heights along local Z in a shared texture. That
keeps the fasteners, seams, lights and grates on the surface
at all three distances. The two tapered halves and the plasma
channel with its adjoining plate each use one continuous surface.
The complete panel and inner lip take 36, 18 or 12 triangles.
Every version meets the next panel at the same three positions
across local X, at 0 m, 1.7 m and 3.4 m before fitting the width.

The camera measures distance from the nearest edge of each part's
bounds. It switches to medium detail as it approaches within 420 m
and full detail within 200 m. When moving away, the camera travels
another 32 m past each boundary before dropping detail.
Edit the shapes in `MarinerLod.ag` and the materials in `Mariner.ag`.

Save the Blender file. To export only the Mars sides, run

```sh
./europatrack/update-tracks --mars
```

This checks the solids, measures occlusion and installs
`install/share/europa/mars.bin`. The usual launcher picks up newer
Blender saves automatically. The game loads the parts when it
builds the Mars or Pluto scene. The plasma surface comes from the game.

## Choose a course

Run `./europatrack/play` from the Silver project root. Select a
track, press Enter to choose a car, then press Enter to race.
Press C during a race to return to the track menu.

On a Retina Mac, `DEVICE_SCALE=1 ./europatrack/play` uses one
pixel per window point. The launcher also accepts `DEVICES_SCALE`,
which takes precedence if both variables are set. Omit both for
Retina text and controls. The Mac draws the 3D race at the window's
pixel size up to about 2.1 million pixels (1920 × 1080 at 16:9).
For larger windows, it scales the 3D view down to that target,
keeping at least half the window's width and height in pixels.

M cycles through Europa, Io, Jupiter, the Moon, Mars and Pluto.
On Europa, choose **Coil**, **Rift**, **Breach** or **Undertow**
with keys 1 through 4 or the Up and Down arrows.
Your paint stays selected. Each track keeps its own best lap
during the session. Canyon and Classic start separately.

| Course | Command | Lap length |
| --- | --- | --- |
| Coil | `./europatrack/play`, then 1 | 6.81 km by cavern, 6.82 km by rim |
| Rift | `./europatrack/play`, then 2 | 4.19 km |
| Breach | `./europatrack/play`, then 3 | 10.59 km |
| Undertow | `./europatrack/play`, then 4 | 6.773 km by cavern, 6.775 km by rim |
| Caldera | `./europatrack/play`, then M | 8.45 km by lava tube |
| Orbit | `./europatrack/play`, then M twice | 10.60 km |
| Earthrise | `./europatrack/play`, then M three times and 1 | 6.87 km |
| Moon Hopper | `./europatrack/play`, then M three times and 2 | 8.94 km |
| Valles Marineris | `./europatrack/play`, then Mars and 1 | 11.21 km |
| Tharsis | `./europatrack/play`, then Mars and 2 | 8.40 km |
| Sputnik Planitia | `./europatrack/play`, then Pluto | 23.55 km |
| Canyon | `EUROPA_CANYON=1 ./europatrack/play` | 2.56 km by cavern, 2.58 km by rim |
| Classic | `EUROPA_CLASSIC=1 ./europatrack/play` | 768 m |

In Valles Marineris, the suspended spiral starts 1,996 metres along track Y.
Each full turn climbs 64 metres on world Z. The 45 red arrows sit
about 63 metres apart along track Y. Each gives 75% of the usual
speed increase and renews the boost for 0.65 seconds. About half
the inside of the turns has an open steel edge. Driving off
the edge costs time.

For either valley crossing, drive over the launch arrow 114 metres
before the lip and keep the throttle open. Steering and braking
still work in the air. If you miss, the car returns 50 metres
before that arrow.

The first drop starts 380 metres along track Y after the north
landing edge. Press **Space** at the amber arrows and aim for the
blue lights. The four gaps span 149, 168, 183 and 196 metres along
track Y. Their landing decks sit 14, 18, 22 and 26 metres lower
on world Z, respectively. The hops use the Moon's gravity of
18 m/s². A miss puts you 110 metres back on the approach.
All four drops are in open air. After the fourth landing, the road
climbs over two hills to the south launch. The eastern cave covers
760 metres along track Y on those hills. Space is inactive under
either roof and on approaches where a hop would enter a cave.

Choose **Moon**, press **2** for **Moon Hopper** and press Enter.
The sun breaks over a crescent Earth above the first straight.
The road winds past 26 craters. Its six gaps measure 52, 58, 46,
64, 48 and 52 m along track Y, in that order. Approach at speed.
Press Space at the amber chevrons and aim between the blue posts.

Two tight turns curl around parallel straights in the world XY
plane. Follow the walls for the full lap. For the shortcuts, line
up with the cyan chevrons at 3,016 and 6,797 m along track Y.
Aim straight ahead at 320 km/h or faster and press Space when
prompted. Each shortcut covers 160 m along world Y. Together
they save about 1.43 km. The full route has eight speed pads.

On both Moon courses the car explodes on contact with the ground
below the road. After 1.28 seconds the car returns to the centre
of the road. A missed jump puts you 104 m before takeoff along
track Y. Your lap, elapsed time and used pads carry over.

Choose **Moon**, press **1** for **Earthrise** and press Enter. Follow the
white arrows on the walls around the crater beneath the oversized
Earth. The first roll starts 425 m along track Y. The road stays
upside down from 680 to 925 m and levels out by 1,255 m. The second
roll starts at 5,430 m, stays inverted from 5,770 to 6,220 m and
levels out by 6,560 m. These distances follow the guide in world XY.

Four layers of transparent plasma span the middle 24 m across road X
between two 9 m steel extensions. The starting grid and eight speed
pads each interrupt the plasma for 19 m along track Y. Each of the
nine plasma sections has recessed lights along both sides and six
lights across each end. The plasma changes from jade to blue to coral
over three laps. Steering, camera and jumps follow both rolls.

Look for gold speed arrows at 730, 1,460, 2,240, 3,160, 3,920, 4,620,
5,310 and 6,010 m along track Y. The first and last are upside down.
The extensions alternate between seven steel finishes. Both edges
are open in seven stretches, including one in each inversion. If you
fall off, you return to the centre without losing your lap or getting
another use of a speed pad.

Orbit is a closed circuit about 400 km above Jupiter's clouds.
Two 4.20 km straights meet at banked left turns. The starting
line sits 120 m into the first straight. Hold W and follow the
arrows. The first pad is 54 m along track Y from the line and
2.5 m right of centre across track X. The pads shift up to 4 m
either side of centre. The pattern mirrors on the way back.

Each straight has 18 purple pads spaced 218 m along track Y.
The first turn begins 4,080 m along track Y from the start.
Each turn has four yellow pads. On Rosewing, yellow arrows add
55% of your entry speed and purple arrows add 110%, up to the
lap limits below. Both boosts last 1.65 s. Braking ends the boost.
Jumping over a pad or braking as you cross it leaves it unused.

Drive through 50 metal rings spaced 212 m along track Y.
The first ring is blue, 53 m from the starting line. Neon
strips inside the rim and on both faces alternate blue and
yellow from ring to ring. At 889.2 km/h you pass a ring
every 0.86 seconds.

The first time you select Jupiter, the graphics card draws eight
360° cloud panoramas at 8,192 by 2,048 pixels each and keeps them
in memory. One view blends into the next every 4 seconds. The
clouds cycle over 32 seconds as the horizon drifts. P pauses
both the sky and the lights.

On Coil, hold W from rest and stay in the middle. Rosewing crosses
two boost pads and reaches the fork 632 m along track Y in about
6.1 seconds. In the driving test the next 14 straights average
about 2.35 seconds each. Braking, drifting and using a turbo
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
The Blender track exports apply to Classic, Coil and Canyon.

## Drive Rosewing, Redemptor, Scarab or Hornet

The game opens with Rosewing selected. Press **V** to cycle through
**Rosewing**, **Redemptor**, **Scarab** and **Hornet**, or click a
car at the bottom of the showroom. Redemptor starts in deep red.
Its wing bridges two low pods with steerable round jets.
Scarab starts in green with yellow slats and an orange fin.
Hornet starts in gold with three round Scarab jets at 70% size.
Each jet has 30 vanes and turns on its own pivot. The red tail
lamp sits above the centre jet. All four cars use glossy metallic
paint. Scarab's yellow ribs glow amber and brighten with thrust.
Click a colour or press Left and Right to change the paint.
Choose Rosewing's sixth colour or Redemptor's eighth for paint
that shifts from blue to violet to pink as you turn the car.
Rosewing's seventh colour remains the default teal to violet.
The game saves the colour for each car separately.
Drag across the large car to turn it around its vertical Z axis.
Click **Race** or press Enter to start a time trial in that car.
Starting a race keeps the paint and uses a lighter mesh.
Press C or Escape to return to the showroom.

**Hyperdrive** is muted by default. Set `music_level` to 0.48
for the previous mix. The track loops across laps.
P pauses and resumes the music with the race. R restarts both.
Finishing the race or returning to the showroom silences the music.
The game's volume control adjusts the music and effects together.

W applies thrust in the direction the car faces. When the car is
moving, A and D or the left and right arrows turn it around world Z.
On the Moon they turn it around the road's local Z axis.
The heading stays fixed up to 0.5 km/h. Steering builds gradually
to full strength at 20 km/h, both forward and in reverse. Braking
through that range also slows a turn already in progress.
On Rosewing, Scarab and Redemptor, the two nozzles turn together
up to 9 degrees each way about their own vertical Z axes.
Rosewing's rudder follows them while the side wings bank separately.
Scarab's fin and divider turn on one front pivot.
Redemptor's wing and gold housings stay fixed. The plume starts in the
throat of each jet, expands at the rim and trails with the airflow.
Release the steering key to keep that heading. The car can slide
while its grip pulls it into the turn. S brakes and then backs up.

On level ground the car accelerates to each lap's higher speed
when you hold the throttle. Crossing the line keeps your current
velocity. The table shows target speeds in km/h for Redemptor
and Scarab. Their yellow arrows add 50% and purple
arrows add 100% up to the limits shown.

| Lap | Cruise | Turbo or drift limit | Yellow limit | Purple limit |
| --- | ---: | ---: | ---: | ---: |
| 1 | 365.04 | 444.6 | 666.9 | 889.2 |
| 2 | 456.3 | 555.75 | 833.625 | 1,111.5 |
| 3 | 547.56 | 666.9 | 1,000.35 | 1,333.8 |

Rosewing has the same cruise and turbo speeds. Its 10% larger
arrow boost raises the lap 1 limits to 689.13 km/h on yellow
and 933.66 km/h on purple. Hornet shares Redemptor's arrow limits.
Its cruise and turbo limits are 15% higher than Redemptor's.
Breach's launch ramp takes all four cars to about 200 m/s
at the lip of the 508 m gap along track Y.

Lap 2 adds 25% to lap 1 speed and lap 3 adds 50%. As your
speed rises above 101.4 m/s, the steering rate about Z and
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
At 14 m/s forward speed, all cars get 55% faster steering about
world Z and 50% more sideways grip. Rosewing turns 15% faster
than that shared lift-off rate and Scarab turns 20% faster.
These effects ease in at lower speeds.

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
on the road for a 1.65 s yellow arrow boost. Braking or jumping
over the arrows leaves them unused.

At 60 m along track Y, take the cyan shield on the left or
the green lightning bolt on the right. The shield blocks one
mine automatically. The bolt stores a turbo. Hold W or Up
and tap E while driving forwards on the ground for an extra
23.4, 29.25 or 35.1 m/s on laps 1, 2 or 3, up to the turbo
limit. The boost lasts 1.7 s.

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
On Coil, Rift, Caldera, Orbit and both Moon tracks the centre of the checkered
stripe is 4.72 m ahead of the grid centre along track Y.

After lap 3 the car holds at the finish. The display shows
the total time and fastest lap of this race. The camera circles
the car once every 12 seconds. Q cycles through chase, hood,
high, cockpit and orbit views. R starts a new race. C returns to
selection. Your best lap on the course stays saved for the
session.

The supplied Coil and Canyon files bank the road by up to 24°
about track Y. The height follows the bank at nearby segments.
On the fork routes it smooths the height over 44 m in each
direction on Coil and 72 m on Canyon. On the return, both use
76 m each way.
The outside rail rises and the inside rail drops. Gravity pulls
the car towards the inside. The ice keeps its own slope. Each
beam face stays 1 m tall along the bank's Z axis.

| Course | Rail spacing on bank X | Rise on world Z at 24° |
| --- | --- | --- |
| Coil | 42 m | 17.08 m |
| Canyon | 36 m | 14.64 m |

Coil, Rift, Caldera, Orbit and both Moon tracks span 42 m across road X. The
plasma occupies the middle 24 m, with a 9 m metal shoulder on
each side. Deck panels and rail sections run about 21 m along
road Y. Their lengths vary to fit between junctions. The game
keeps the half-metre mesh spacing where a pad meets the deck.

At the Coil start, the centre sits at −0.60 m on world Z.
The road rises 5.33 m from the centre to each rail. The curve
flattens where the two routes meet and gets shallower near
the open ice for jumps.

Along road Z, the steel is 1.14 m deep at the outer rail and
1.10 m deep around the plasma, including the ends of the boost
pads. Moon Hopper's exposed crater ends extend 3.125 m down
along world Z.
The silver bevel spans 11 cm across road X. The opening is
90.9 cm high along Z and reaches 29.1 cm into the deck along X.
All four plasma layers meet the 81.6 cm lens on each side of
the road. The light spreads from the lens onto the edge of
the deck.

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
The chase camera follows the direction of travel so you can see
the side of the car as its nose turns into a drift. At low
speed and in reverse it eases back behind the nose. It sits
9.4 m behind the car at rest and 10.3 m back at cruising
speed, measured in the world XY plane. It moves closer near
rock and looks down over the drop at low speed. The car and
camera adjust 120 times a second.

Press Q three times from chase to drive from the cockpit. Press
Q again during a race to return to chase. The cockpit looks along
the car's nose and banks with it. A and D or the left and right
arrows turn the wheel or yoke up to 55° in either direction.
The gauges light up as speed increases. Rosewing uses the left
seat and both yokes move. The other three cars have one seat.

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
| Cycle through the four cars | V on the car screen |
| Switch between Europa, Io, Jupiter, the Moon, Mars and Pluto | M on the world menu |
| Choose Valles Marineris or Tharsis on Mars | 1 or 2, or Up and Down |
| Choose Coil, Rift or Breach on Europa | 1, 2 or 3, or Up and Down |
| Choose Earthrise or Moon Hopper on the Moon | 1 or 2, or Up and Down |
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

Gravity normally pulls the car down along world Z at 36 m/s².
Both Moon courses use 18 m/s² along the road's local Z axis, even
when the car is upside down on Earthrise. A level Moon jump lasts
1.55 seconds and rises 5.33 m above hover height along local Z.
During the Breach launch it rises to 60.84 m/s² to keep the faster
car on the same arc. A normal jump adds 14 m/s upward
relative to the road. On level ground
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
axes X, Y and Z, Redemptor races at 50.4% of the exported size,
Rosewing and Scarab at 56%, and Hornet at 64.4%.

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

## Export cars from Blender

Save the working Blender files, then run this from `/src/silver`.

```sh
./europatrack/export-cars
```

| Car | Saved Blender file |
| --- | --- |
| Rosewing | `Rosewing/Rosewing-Swept.blend` |
| Redemptor | `Red/Redemptor.blend` |
| Scarab | `Scarab/Scarab.blend` |
| Hornet | `Hornet/Hornet-Aurea.blend` |

Blender runs in the background. It evaluates each car's modifiers
and writes four models for the showroom, racing, ice reflections
and cockpit view. The command checks the batch before installing
all 16 files in `install/share/europa`.
It leaves the Blender files, tracks and
running game alone. If you save a car during export, the command
discards the batch. Run it again to pick up that save.

`./europatrack/export-cars --changed` exports only cars with newer
inputs or missing or empty outputs. The game launcher uses this
mode automatically. Use the full command after restoring an older
save with its original file date.

`europatrack/cockpit.py` builds each `<car>-cockpit.glb` from the
saved cabin and the front of the race model. It leaves out the
opaque glass and keeps the windshield frame. In that file, the
steering parts store their hub's local X and Z coordinates in
metres in the second set of UV coordinates. Each turns around
its own Y axis. The dashboard and steering column stay fixed.

## Silver and the game

Run `./europatrack/play --prepare` to build the game without opening it.
After a change to `Rosewing/Rosewing-Swept.blend` or
`europatrack/rosewing.py`, the launcher exports four models to
`install/share/europa`. The showroom uses Blender's render subdivision
levels for `rosewing-showroom.glb` (2,289,936 triangles).
`rosewing.glb` has 148,602 triangles and `rosewing-ice.glb` has 12,682.
The racer keeps the separate panels, four blades per intake, glass,
light strip and twin drives. Each part keeps its smooth surface
normals as the exporter reduces its triangle count. The flight deck
and seats go into `rosewing-cockpit.glb`.
Road edits reuse all four models. The original
`Rosewing/Rosewing.blend` stays intact.

In Blender, select **Vertical stabilizer** and press **R**, then
**Z** to steer the rudder and both nozzles up to 9° either way.
Each nozzle turns on its own bearing. The spine, engine collars and
outer housings stay fixed. The exporter centres all three moving
parts for the showroom. During a race the exhaust follows the
nozzles, and their reflections turn with them. The running light
wraps around the nose and ends at the two horizontal wing roots.
Before race scaling, the second set of UV coordinates stores the
rudder pivot at local X 0 mm and Y −2,329 mm and the jet pivots at
X ±698 mm and Y −2,676.8 mm. Each plume starts 393.2 mm behind
its pivot along local Y. The horizontal wings and their fittings
hinge independently at local Y −2,560 mm and Z 540 mm.

After a change to `Scarab/Scarab.blend` or `europatrack/scarab.py`,
the launcher exports `scarab-showroom.glb`, `scarab.glb`,
`scarab-ice.glb` and `scarab-cockpit.glb`. The showroom uses Blender's
render subdivision levels for 2,567,728 triangles. The racer keeps all 30 vanes in
each engine and uses 129,614 triangles, plus 8,234 for the ice
reflection and 4 for screen effects. The second set of UV coordinates
stores the fin and jet pivots in metres along local X and Y.

Edit the mirrored panels in `Hornet/Hornet-Aurea.blend` on the
positive side of Blender's X axis. Mirror runs before subdivision.
Rotate the Steering control around Z to check the three jets on
frame 5. Export starts them straight, even after a steering test.

After changes to that file, `europatrack/hornet.py` or the Scarab
jet material mapping in `europatrack/scarab.py`, the launcher exports
`hornet-showroom.glb` (2,009,248 triangles), `hornet.glb` (148,368),
`hornet-ice.glb` (12,752) and `hornet-cockpit.glb`. The showroom
retains the cockpit. Exterior views shade the glass as opaque.
Before race scaling, the jets
pivot at X −1,292.5, 0 and 1,292.5 mm, Y −3,463.42 mm and Z 587.62 mm.
Both the jets and their plumes turn up to 9 degrees around Z.
A change to the shared exporter
`europatrack/subdivision.py` or `europatrack/cockpit.py` updates all four cars.

Edit Redemptor in `Red/Redemptor.blend`. The exporter checks that file
and `europatrack/redemptor.py`.
It exports `redemptor-showroom.glb` (3,361,856 triangles),
`redemptor.glb` (141,762), `redemptor-ice.glb` (12,758) and
`redemptor-cockpit.glb`.
The seven body panels, wing and canopy glass use two levels of
subdivision for racing. To clear the fixed gold housings, the
exporter reduces the moving nozzles by 9% on X and Z.
The second set of UV coordinates stores one pivot per nozzle at
local X ±1,903.4 mm and Y −3,074 mm before race scaling. Each
plume starts at the same local X as its nozzle, Y −3,177.397 mm
and Z 1,709.166 mm. The rim lies 170 mm farther along negative Y.
Both jets and plumes turn up to 9 degrees around Z.
The exporter leaves the editable Blender cages in the source.

The exporter limits Rosewing, Hornet and Redemptor to 150,000 race
triangles and 13,000 reflection triangles each. The showroom draws
its four previews separately and reuses each image while that
preview is still.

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
