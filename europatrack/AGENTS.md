Never make or keep secret plans. Tell the user what you will do before acting. Save project memory only when the user explicitly asks.
# Orion Europa track (Dec 15 2026)

## Building editable cars in Blender (Redemptor, Dec 20 2026)

Use the approved car views for the shape. Use the saved Redemptor
at `/src/silver/Red/Red.blend` as the example of how to build it.
Start a fresh design from its own images when requested.

1. Block out the silhouette in metres. In Blender, X runs across
   the car, the nose points along negative Y and Z points up.
   Work on positive X. Keep the centre seam at X 0 m. Use a live
   X Mirror followed by Catmull-Clark subdivision. Keep both
   editable. Redemptor uses that order on all 146 vehicle meshes.
2. Use a sparse quad cage. Lay out the main curves first. Move
   the smallest set of points that controls each bend. Check
   against the front, top, side and rear views before detailing.
   Keep the dense surface in the subdivision modifier. A row of
   controls should move a whole curve without leaving dents.
3. Split the panels where the reference changes direction. Fit
   their edges together so each part lifts off independently.
   Follow the fender arch into the shoulder and the seam into
   the nose. Keep the glass, seal, intake lips, lamp surrounds,
   slats and fasteners separately editable. Name the edge groups.
4. Use edge creases to control subdivision and Mark Sharp for
   shading breaks. Use local support loops for a rounded return,
   especially at the nose. Check a moving strip of reflected
   light for pinching before adding any more edges.

Redemptor has 704 points and 577 quads across four body cages
before Mirror and subdivision. Use these as a scale reference.
A car with a separate centre body and two outer pods can use a
few more controls at the openings and the joins. Let one half
of the cage drive the opposite pod through Mirror.

| Editable panel | Points | Quads |
| --- | ---: | ---: |
| Nose, canopy frame and vent surrounds | 237 | 189 |
| Headlamp fender | 77 | 60 |
| Side sill | 134 | 104 |
| Tail and full-width wing | 256 | 224 |

These panels use subdivision level 2 in the viewport, level 3
for rendering and 4 mm of Solidify thickness after subdivision.
Keep the wing mounts out at the sides and the neutral jets
parallel on Redemptor. Each jet pivots about its own vertical Z
axis. Sweep both from −9° to +9° and check clearance to the fixed
wing, slats and body. Check the exhaust stays centred on each rim.

Test editability in a disposable Blender session. Moving one
fender point 10 mm up along Z raised the smooth panel 4.44 mm
on both sides. Undo the move and verify the starting shape.
Keep the editable cockpit in the source. Keep reductions for
the racing and reflection meshes in the exporter.

For the EuropaPlay cars, save the working `.blend` and run
`./europatrack/export-cars` from `/src/silver`. It reads the four
saved masters. Check the path and save time before exporting.
Never use a preview, backup or older open Blender window as the
source. Inspect the showroom, race and ice reflection in game.
The exporter omits Redemptor's 34 interior meshes because the
game canopy is opaque. The Blender file keeps all 34.

## Hornet export at 10:25 (Dec 19 2026)

1. CHECKED Hornet/Hornet-Twin.blend saved at 10:25:00.
   Export took 1.74 s. All three assets changed. The counts
   stayed at 2,395,008 showroom triangles, 149,506 race
   triangles and 10,302 triangles for the ice reflection.
2. CHECKED The wing and both exhaust surrounds in the game.
   At image X 400 px in the 1280 by 720 px rear view, the
   wing edge moved from Y 226 to 201 px. The two thrust
   rings stayed within 0.04 mm of their light centres on
   local X and Z in the showroom and race models.
3. CHECKED All three cameras at 300 km/h, acceleration to
   311 km/h and returning to selection. All 117 tests passed
   in default, Canyon and Classic. The Blender save and the
   other cars' nine game assets stayed unchanged.

## Lap speeds (Dec 19 2026)

1. FIXED The camera narrowed as the car accelerated across
   the lap line. The view, edge blur, jets and wake now
   track road speed. The speed bar has one scale per car.
2. CHECKED On Breach from track Y 6,580 m, Rosewing covered
   137.86, 172.32 and 206.76 m along Y in 1.767 s on laps
   1, 2 and 3 with zero impacts. The view at the start of
   those runs measured 66.18, 70.04 and 73.91 degrees.
3. CHECKED At 1280 by 720 px, the speed bar grew along
   image X from 96 to 120 to 144 px. It was 144 px on all
   three laps. The jet pattern ran 25% and 50% faster.
4. CHECKED Both lap lines on Orbit, all three cameras,
   and 15 starts across all five tracks. All 117 checks
   passed in default, Canyon and Classic. Breach kept its
   508 m jump and took 346.175 s over three laps.

## Ocean tunnel visibility (Dec 19 2026)

1. CHECKED At track Y 3,734 m the other purple rail vanished.
   Its bright pixels fell from 231 to zero at image X 0 to
   229 px and Y 210 to 362 px in the 1280 by 720 px view.
2. CHECKED The leviathan now shows above the glass in place
   of the other bend's ice. The glass shares one mesh across
   both draws. GPU memory returned from 1,002 to 986 MB.
3. CHECKED Both spirals, all three racing cameras, the exit
   and switching between Breach, Rift and Coil.
4. FIXED Rift's visibility check hid ice behind distant rails.
   After limiting the depth check to ice, all nine views match
   pixel for pixel with RGNV on and off at 1280 by 720 px.
5. CHECKED All 116 tests in default, Canyon and Classic.
   Three Breach laps took 346.175 s with no impacts.
6. CHECKED At track Y 4,010 m, a hard cutoff left a dark edge.
   Breach now fades the ice into the sea from 75 to 145 m
   along track Y. The same view and both nearby views cleared.
   The glass still shows the scratches and the local lights.

## Rosewing speed arrows (Dec 19 2026)

1. CHECKED Rosewing gains 55% on yellow and 110% on purple
   for 1.65 s. At 78 m/s a yellow pad gives 120.9 m/s.
   All four cars passed both colours on all three laps.
2. CHECKED all 44 Orbit pads in 64.46 s, down from 67.02 s.
   Rosewing reached 199.5 m/s. The Breach launcher kept
   153.56 m/s at the centre of the lip on lap 1.
3. FIXED a false jump crossing the Breach lap line.
   At track X of -12, 0 and 12 m, the largest change along Z
   per 25 cm along track Y was 8.4 mm. In three laps the
   car made three jumps and three landings with no impacts.
4. CHECKED all 116 tests in default, Canyon and Classic.

## Lift-off steering (Dec 19 2026)

1. CHECKED Rosewing turns 15% more on lift-off and Scarab
   20% more. From 60 m/s in 0.45 s the path turned 26.12°
   and 27.26° respectively about world Z in both directions.
2. CHECKED Vesper and Hornet kept 22.71°. Under power
   Rosewing kept 12.59°. The full changes apply from 14 m/s.
3. CHECKED all 114 tests in default, Canyon and Classic.

## Hornet showroom surfaces (Dec 19 2026)

1. IN PROGRESS smooth the dents visible in car selection.
2. IN PROGRESS compare panel widths and gaps with Scarab.
3. IN PROGRESS check the mirrored cages and game views.

## Hornet Twin game export (Dec 19 2026)

1. CHECKED Hornet/Hornet-Twin.blend saved at 07:00:28.
   Export took 1.76 s. The showroom has 2,395,008 triangles,
   the race 149,506 and the reflection on ice 10,302.
   The Blender file and the other three cars stayed unchanged.
2. CHECKED seven fins in each hexagonal jet. Both light
   centres are within 0.04 mm on local X and Z in the race
   and showroom files and 0.5 mm in the ice file.
3. CHECKED all seven paints, selection by V and by mouse,
   the nose, high and chase cameras and C to return.
   At 1280 by 720 pixels the jet centres measured 89 and 86
   on the green channel out of 255 at idle and 253 on both
   at 300 km/h with turbo.
4. CHECKED Hornet passed in all three launch modes. On the
   07:16 build, 110 of 111 checks passed per mode. Breach
   landed 0.67 m from the starting X in default and classic
   and 1.18 m in canyon. The test allows 0.10 m on track X.

## Hornet speed (Dec 19 2026)

1. CHECKED Hornet reaches 323, 404 and 485 km/h on the three laps.
2. CHECKED At cruise, the regular and purple arrows add 30.43%
   and 73.91% on Hornet. Both keep their original speed limits.
3. CHECKED Hornet kept accelerating on lap three. All 18 jumps
   from track X -11.9, 0 and 11.9 m landed without an impact.
4. CHECKED Both extensions at track X -16 and 16 m had no boost.
   Crossing X ±12 m cuts the field and returning restores it.
   Only the first crossing plays the launch sound.
5. CHECKED The chase camera stayed behind Hornet for 1.9 s,
   then swung overhead as the car approached the high point.
6. CHECKED The sky lights up behind the purple exit arrows
   and spills onto the ice. The light fades after launch.
7. CHECKED The edge shading fades in above Z -180 m so the
   dials remain readable against the sunlit ice.
8. CHECKED The blue-white bloom reaches the ice above the arch.
   In the 1280 by 720 pixel chase view, 73 m before launch,
   mean blue rose from 56 to 225 out of 255 at image X 570
   to 699 px and Y 180 to 211 px. The arrows stayed purple.
9. CHECKED All 116 tests passed in each of three launch modes.
   Breach took 346.175 s for three laps with zero impacts.

## Breach launch (Dec 19 2026)

1. CHECKED The lane climbs 360 m on Z over 634 m on track Y.
   It powers all 791 m of the slope up to about 553 km/h.
2. CHECKED Nine straight flights held X at -16, 0 or 16 m.
   A sideways speed of 4 m/s carried 4 m in one second.
   A missed jump now retries on the straight. With no
   steering the car landed within 3 mm of centre on X.
3. CHECKED The 64.33 degree exit clears a 508 m gap on Y
   under 36 m/s² of gravity on Z. Flights lasted 8.12 s
   and peaked 266 to 269 m above the ice. Three laps took
   346.992 s with three landings and zero impacts.
4. CHECKED Twelve normal pads in the main tube, up from six.
5. CHECKED Two rows of purple pads each 7.6 m wide on X.
   All three cameras showed the arrows and the exit gate.
6. CHECKED Aluminum strips flank the climb. Each side has
   36 arrow panels. The last six long panels on each side
   were split in two. Spacing along the slope stays under
   30 m. At 543 km/h in the 1280 by 720 pixel chase view,
   each side had 641 bright amber pixels near the gate.
7. CHECKED All 112 tests passed in default, canyon and
   classic modes. At 12 s on level road the three lap
   speeds were 281, 351 and 421 km/h.

## Breach on Europa (initial build, Dec 19 2026)

1. CHECKED Track 3 runs 10,594.8 m along track Y. It stays
   below world Z -300 m for 9,344 m of that distance.
2. CHECKED The purple exit launches the car 336 m along Y.
   Nine flights from X -16, 0 and 16 m across three speeds
   peaked at world Z 67.2 to 68.9 m. All nine landed.
3. CHECKED Two 540 degree turns span 126 m each on Z.
   The three laps took 341.867 s with three launches, three
   landings and no wall impacts. The largest track Y error
   along the centreline was less than 0.1 mm.
4. CHECKED Rift's carving leaves bare ice for 480 m on the
   climb and 483 m on the dive along track Y. The closest
   sampled rock lies 69 cm outside the glass. Ten Rift
   views matched pixel for pixel at 1280 by 720 pixels.
5. CHECKED All 109 Europa checks passed in each of the
   default, canyon and classic runs. Three driving cameras
   showed the ring on approach. The arrows stayed purple
   at 424 m along track Y from the exit at 245 km/h.

## Rift glass and joints (Dec 18 2026)

1. CHECKED On the left ring at 1,145 m along track Y, moving
   5 cm along Y changed green by 24 levels out of 255 at
   the 99th percentile, down from 61 at 1280 × 720 pixels.
2. CHECKED At 1,121 m along track Y, the lamp pulse changed
   green by up to 57 levels out of 255 on the left glass
   and 52 on the right, up from 14 on each side.
3. CHECKED Glass with average tint now passes 78% of light
   straight through and 56% at 75.5° from the surface normal.
4. CHECKED Scratches vary from 11 cm to 2.72 m along track Y.
   Returning to the same light and view at 991 m along Y
   restored every pixel. Checked the race at 281 km/h.
5. FIXED A call to seed before its definition stopped the
   game during reload. Debug and release both opened Rift.
   Default, Canyon and Classic each passed all 105 tests.
6. CHECKED Scratches catch cyan and amber light from the rings
   and the lap color where the road reflects in the glass.
   At 991 m along track Y and −8 m across X, blue contrast
   fell from 17 to 2 levels out of 255 in shadow and rose
   from 39 to 45 under the cyan bar. Repeating the view
   restored every pixel at 1280 × 720 pixels. Checked at
   281 km/h. All three launch modes passed all 105 tests.

## Rift tunnel bars and wall shocks (Dec 18 2026)

1. CHECKED Cyan and amber bars on Rift's rings doubled along
   track Y from 96 to 192 mm and from 42.24 to 84.48 mm.
   At 991 m along track Y the inner cyan bar on the left
   went from 2.2 to 4.3 pixels across image X at 1280 × 720.
2. FIXED The car flashed on the wrong side after a U-turn or
   a hit from outside the rail. The car and the road now
   remember their own sides of the impact for 0.32 s.
   At 50 m/s along track Y, the rebound still leaves 42 m/s
   in either direction. All 16 contact cases passed.
3. CHECKED Both sides in 12 impacts on Rift and 8 on Coil.
   Reflections on ice matched all four cars on both sides.
   Default, Canyon and Classic each passed 105 of 105 tests.

## Europa engines (Dec 18 2026)

1. CHECKED the original game was silent from rest to 101 m/s.
2. DONE Three new 48 kHz stereo loops for motor, turbine and jets.
   Speed sets the pulse rate, load changes the tone and the
   turbine coasts on lift-off. No samples from Orion or the two
   reference files. Measured 6.5 to 8.5 Hz in the Racer excerpt.
3. CHECKED Scarab lifted at 52 m/s. After 0.19 s of drift, back
   on the throttle, the boost had 0.805 s left. Its pulse went
   from 7.0 to 8.2 Hz. Hornet reached 10.4 Hz on lap three.
   All four cars played with no clipping in three test drives.
4. CHECKED Pause, mute, finish and selection fell silent.
   Half volume cut the level by 6 dB. Restart restored idle.
5. FIXED Silver clamp now reads the inherited volume field's
   value type. Compiler ABI 6. Spectra joins its mixer before
   unload. The debugger showed a normal exit on the same drive.
6. CHECKED Spectra tests passed. Europa passed all 100 tests
   in each of the default, Canyon and Classic configurations.
   Captured the Linux game output privately. No speaker test.
7. CHECKED The oscillating turbine now plays at quarter gain
   throughout the race. Scarab's idle measured 24.9% of its
   earlier gain and 140 Hz instead of 280 Hz. The motor and
   exhaust levels stayed within 0.01 dB of their old levels.
8. CHECKED The pitch multiplier rises from 0.5 to 2 at 117 m/s,
   the first lap's 78 m/s cruise times the arrow factor of 1.5.
   On the second pad at 130 m/s the tone rose from 824 Hz to
   1,653 Hz in matching drives. Neither clipped. All 100 tests
   passed in each of the three game configurations.
9. CHECKED Scarab's motor climbed from 60 to 275 Hz instead of
   60 to 114 Hz on the same drive at 130 m/s. It follows speed,
   thrust and boost. Hornet reached 281 Hz with manual turbo.
10. CHECKED Filtered stereo white noise replaced the exhaust
    whistle. The 323 to 333 Hz band fell from 43.4% to 1.3%
    of its mono signal power. The turbine is unchanged.
11. CHECKED No clipping or short writes on the two Linux drives.
    Drift, manual turbo and both speed pads changed the sound.
    Default, Canyon and Classic each passed 100 of 100 tests.
12. CHECKED Replaced the bright roar, fast pulse and hiss with
    three original loops. On the same two pads the drive fell
    from -20.3 to -27.0 LUFS. Energy above 1 kHz on the second
    pad fell from 21% to 0.33%. The strongest tone was 79 Hz.
13. FIXED The software mixer stepped between volume levels in
    one sample. It now ramps both channels over one block.
    At 48 kHz the 1,024 samples take 21 ms. The largest jump in
    sample slope in the debug test fell from -30 to -72 dBFS.
14. CHECKED Spectra passed. Each of the three Europa runs passed
    all 100 tests. Captured Scarab on two pads and in a drift,
    then Hornet on lap three at 142.5 m/s with turbo. No clipped
    samples or short writes. Tested through Linux audio capture.
15. CHECKED Speed and yaw rate drive the turn sound. The car's
    share of metal blends two stereo loops. At about 64 m/s,
    no shocks in matching turns at track X 1.2 m on plasma
    and 16.8 m on metal. Surface sounds stop in the air.
16. CHECKED Landing on plasma played a low impact at 2.1 s.
    Strength follows closing speed along Z relative to the road.
    Landing at track X 16.4 m on metal did not play it.
17. CHECKED Space at rest and again in midair gave one jump.
    One copy of the rising hop measured at 1.30 s in the mix.
18. CHECKED The charge rises in the last 0.4 s approaching an
    unused arrow. The first pad still fired at track Y 18 m.
    Tested braking, steering away, an already spent arrow,
    missing the pad laterally and jumping over it.
19. FIXED The jump test left race mode enabled for the car
    selector. Restored the previous mode. All 102 tests passed
    in each of the default, Canyon and Classic configurations.
20. CHECKED Eight dry sources in the plasma sound. Rebuilding
    from the generator matched the installed WAV byte for byte.
21. CHECKED Crackling High Voltage #4 on plasma. Pitch follows
    turn rate. At 64 m/s the sound above 2 kHz was 24 dB louder
    on plasma than metal. Both turns cleared the barriers.
    All 103 tests passed in the default configuration.
22. CHECKED The first wind-up starts on approach. All 44
    Orbit pads triggered once on a valid pass and stayed
    silent on a miss. Accelerating from the grid gave
    0.35 s between the charge and the first boost.
23. CHECKED Steady Air #2 replaces the high voltage loop.
    The 8 s loop crossed two seams in 11.6 s at 1.5 times
    normal pitch. Checked the join at four playback rates.
24. CHECKED Impact With Plasma #4 runs on entering laps two
    and three. The grid and finish do not trigger it.
    All 103 Europa checks passed in the module alone.
25. CHECKED Detonation From Distance #3 fades from 0.55 s
    to 0.80 s. A scrape lasting 120 physics steps gave one
    sound. A separate hit played it again.
26. CHECKED All 104 Europa tests passed in each of Default,
    Canyon and Classic. The compiled mixer played one boost,
    one wall hit and one lap cue in a 9.28 s scripted test.
    Peak was -9.53 dBFS. At 78 m/s the turn sound rose from
    528 Hz to 662 Hz on the tighter bend. No clipping.
    The final windowed drive remains unverified.
27. CHECKED Jet Idle #4 replaces Steady Air on plasma only.
    Matched the previous 8 s loop's level within 0.01 dB.
    Checked the join at four playback rates. At 78 m/s the
    mixer gave 341 Hz on the gentle turn and 471 Hz on the
    tight turn. Neither recording clipped. All 104 module
    tests passed in Default, Canyon and Classic.
28. CHECKED Lift-off slides raise the Jet Idle plasma pitch
    by up to six semitones. At 78 m/s the recorded turn rose
    from 477 Hz to 659 Hz. After throttle returned, pitch was
    within 1% of normal in 0.27 s. The filter matched at 30,
    60 and 120 frames per second. All three runs passed 104
    tests each. Silver reported a product link error. The
    link pointed to the tested library. The game was running,
    so the open session and a build retry remain unchecked.
29. CHECKED Low-frequency sci-fi #2 replaces Jet Idle on plasma.
    Raised the source by one octave and matched its level to
    Jet Idle. At 78 m/s the mixer played the base tone at
    76 Hz on a gentle turn, 105 Hz on a tight turn and 148 Hz
    sliding off throttle. Checked the loop at five speeds.
    The first capture stopped early. Both full clips passed
    on retry. All three configurations passed 104 tests each.
30. CHECKED Pure stereo white noise replaces the plasma drone.
    Matched the tight turn at -32.5 LUFS by lowering the noise
    by 2.7 dB. The slide still changes playback speed, but
    white noise has no clear pitch. Both mixer recordings had
    zero clipped samples. All three runs passed 104 tests each.
31. CHECKED Crackling Plasma Arc #2 loops over 4.8 s. The
    200 Hz tone rose to 319 Hz on a full turn and 452 Hz on
    lift-off. The tight turn matched white noise at -32.5 LUFS.
    Both mixer clips had zero clipped samples.
32. CHECKED Detonation From Distance #4 plays for 0.8 s at
    the lava surface, 0.09 m on world Z. All 54 misses cued
    once and all 36 successful jumps stayed clear. The engine
    had faded to silence before the hull reached the lava.
33. CHECKED Powerful Rocket Boost #4 fades over the 1.65 s
    purple boost. The regular arrow mix was unchanged. The
    purple recording matched the expected swap within two
    sample values out of 32,768. Tested all 44 Orbit pads.
34. CHECKED Restored the exact 8 s Jet Idle #4 plasma loop.
    At 78 m/s the turn rose from 477 Hz to 659 Hz on lift-off.
    The slide, lava and arrow clips had no clipped samples.
    All 104 tests passed in Default, Canyon and Classic.
35. CHECKED Plasma now starts at 1.00 times the recorded speed
    instead of 0.70. A full turn reaches 2.28 times and a full
    slide 3.23 times. Pitch rose 43% in both directions. No
    clipping in either mixer recording. All three game
    configurations passed 104 tests each.
36. CHECKED Jet Idle now starts at 1.2 times recorded speed,
    reaches 1.4 in a full turn and 1.98 on full lift-off.
    At 78 m/s the plasma gain fell 30% in turns and slides.
    Metal gain was unchanged. Both mixer recordings had zero
    clipped samples. All three configurations passed 104 tests.

## Europa static visibility (Dec 18 2026)

1. CHECKED 64 regions along track Y for each standard track.
   The two routes share the approach and the return. The bake
   excludes moving objects and stores each winning triangle
   once per region and view.
2. CHECKED europatrack/pvs on the RTX 3060. With three views
   per region at 256 by 144 pixels, the four files total
   1,752,810 bytes. Baking each took 50 to 596 ms after
   generating the original meshes and starting OpenGL.
3. CHECKED 4,608 independent views for each of two sweeps.
   The saved lists alone miss scenery. The GPU depth check
   and final triangle selection matched every tested pixel
   for triangle ID and depth after loading the lists.
4. CHECKED Coil walls in 384 independent main views. With
   five positions and three lateral cameras per region, the
   original 746,075 triangles averaged 33,744 after checking
   depth and 12,745 after keeping the visible triangles.
5. DONE The installed game reads 64 RGNV regions for Coil,
   Caldera and Rift. The three files total 3,670,345 bytes.
   Orbit and the moving scenery stay on the old path.
6. FIXED The plasma shared a list with static scenery.
   Caldera's reflected lava needs the colors of earlier
   layers. Only solid banks and frames hide its reflection.
7. CHECKED The 192 game views at 1024 by 576 pixels matched
   with RGNV on and off. Both canyon reflections followed
   the main region while driving. Orbit used neither list.
   Default, Canyon and Classic passed 105 of 105 tests each.
8. CHECKED 4,481 frame intervals on the RTX 3060, with
   another game running. At 2560 by 1440 pixels the mean
   frame time fell from 14.22 to 12.64 ms on Coil, 13.86
   to 13.38 ms on Caldera and 11.94 to 11.61 ms on Rift.
   Eight positions per track. Some views were slower.
9. CHECKED 30 more views at 1024 by 768 pixels and 30 at
   1024 by 1024 pixels. All matched the original renderer.

## EuropaPlay at 2560 by 1440 pixels (Dec 18 2026)

1. CHECKED 11 views on the RTX 3060. The 4096 by 2304 pixel
   scene cost 16.57 ms on Coil. With Hornet boost the wake
   alone took 10.89 ms. Ten views ran below 60 fps.
2. CHECKED the separate 1280 by 720 pixel wake. Coil reached
   69 fps. In seven images at most 0.02% of pixels changed by
   more than 10 levels out of 255 in any colour channel.
3. CHECKED the 3072 by 1728 pixel scene still exceeds screen
   width and height by 20%. The car uses up to two samples on
   each scene axis. Shading the road before the walls cut wall
   time at the tunnel entrance from 4.41 to 2.62 ms. Keeping
   the same boost streak length with up to 96 samples cut
   motion blur from 2.39 to 1.19 ms.
4. CHECKED the 720p image matched after changing to 1440p,
   1080p and back. Pause and camera return matched exactly.
5. CHECKED the first 69 locations. At 1700 m along track Y
   the Hornet at full boost averaged 58.9 fps. Drawing the
   nearer rows of ice first in 64 m squares on world X and Y
   brought it to 74.1 fps in the repeat at that location.
6. CHECKED the repeat at 95 m/s every 100 m along track Y.
   The slowest of 69 locations averaged 69.0 fps. Five of
   3311 frame intervals exceeded 16.67 ms. In 11 matched
   views mean GPU time fell from 19.86 to 7.74 ms per frame.
7. CHECKED seven short drives. All 1466 measured intervals
   finished in under 16.67 ms in the hidden game. All 100
   tests passed in standard, canyon and classic.

## Race drawing time (Dec 18 2026)

1. CHECKED the live Rift race and 15 fixed views across
   Coil, Rift, Caldera and Orbit. At 1280 by 720 pixels
   the jet wake took 2.79 ms on Coil at 78 m/s.
2. CHECKED the wake now takes 1.60 ms on Coil. Tunnel walls
   fell from 4.68 to 2.37 ms and the reflection from 1.79 to
   0.97 ms. The open Coil sky fell from 0.33 to 0.07 ms.
3. CHECKED 15 views at 1280 by 720 pixels. Mean GPU time
   fell from 7.88 to 5.30 ms per frame, 5.44 ms on repeat.
   Six views at 1920 by 1080 pixels fell from 14.94 to
   10.65 ms per frame, 10.86 ms on repeat. In 13 image pairs
   the wake pattern and ice shading changed by 0.22 to 0.49
   levels out of 255 per colour channel on average.
4. CHECKED pause stopped all 120 redraws per second. Drawing
   after the camera moved fixed the last step back to chase.
   All three paused chase images matched. Resume reached
   120 frames per second. Restart and showroom return passed.
5. CHECKED 99 of 99 tests and moving races in each of the
   standard, canyon and classic modes on the RTX 3060.

## Hornet in EuropaPlay (Dec 18 2026)

1. CHECKED all four jet centres in the showroom, race and
   ice meshes. The shared exporter kept Scarab identical.
2. CHECKED selection by mouse and V, all seven paints and
   C to return. The first dock view cut 41 pixels off the
   bottom of the selected car on image Y.
3. CHECKED the four cameras, dark intake blades and 15 pixels
   clear below the selected car on image Y. A full turn at
   1280 by 720 pixels fits above the dock.
4. CHECKED two banks of four blades. Between the rear glass
   and Y 2542 mm the centre drops 15 mm on Blender Z.
5. CHECKED the smooth rear shoulders above the upper jets.
6. CHECKED the inner cheeks and outside corners follow the
   two wing mounts. No crossings in 190 panel pairs.
7. CHECKED both jet stacks, back plates and oval openings
   moved up 100 mm on Blender Z before scaling. Each lip
   grew from 19 to 119 mm and measures 137 mm after scaling.
8. CHECKED the 15% increase on X, Y and Z. The Blender model
   is 5560 by 6667 by 2511 mm. The race model is 3580 by
   4294 by 1615 mm. All four cameras fit.
9. CHECKED both radiators use Scarab's amber lighting.
   Trimming the underbody cleared all 124 blocked samples
   in the lower grille. At 1280 by 720 pixels, upper and
   lower green levels out of 255 averaged 113 and 104 at
   idle, 204 and 200 on throttle and 227 and 232 on boost.
   Reset restored 113 and 104. All three modes passed 98/98.

## Europa tunnel lighting (Dec 18 2026)

1. CHECKED At 2,012 m along track Y, median road brightness
   fell from 48 to 20, 85 to 31 and 63 to 25 out of 255
   across the three laps. At the lit arch, brightness went
   from 35 to 61 out of 255 in 1.2 seconds.
2. CHECKED The glow beside the amber bend arrows rose from
   41 to 88 out of 255. Checked cyan forward arrows on both
   sides, all three driving cameras and a run at 280 km/h.
   All 98 checks passed in each of the three launch modes.

## Lap speeds and extension rumble (Dec 18 2026)

1. CHECKED Orbit reached 281, 422 and 562 km/h on laps 1,
   2 and 3. R reset the speed and lap at the finish.
2. CHECKED 25% contact rolls the hull 8.17° around car Y.
   The original 24.9 cm bounce along Z moved the whole car.
3. CHECKED With power at 60 m/s, the path turned 12.6°,
   13.2° and 13.8° around Z in 0.45 s at 0%, 50% and
   100% contact. Lift-off gave 22.7°, 23.8° and 25.0°.
4. CHECKED The first side kick matched all 18 samples on
   both sides at 1,280 by 720 pixels. At full contact the
   pivot about local X kept the nose at 0 cm of lift and
   raised the tail 12.43 cm along Z on all four cars.
5. CHECKED All 97 tests passed in the default, Canyon
   and Classic launch modes. The hood camera stayed steady.
6. CHECKED The rear now travels 8.29 cm along car Z,
   one third less. The nose stayed level on all four cars.
7. CHECKED Half the previous rate. On Orbit the car rocked
   3.41 times per second on lap 1 and 3.82 on laps 2 and 3.
   All 36 first-contact poses matched the previous side kick.
   All 97 tests passed in each of the three launch modes.
8. CHECKED The new lap gains of 25% and 50% gave 281,
   351 and 422 km/h at cruise on Orbit. The road stayed
   purple, green and orange on laps 1, 2 and 3.
9. CHECKED The lap bonus to steering about Z and sideways
   grip is halved. Steering rose by 12.5% and 25% at cruise
   and stayed capped at 190 m/s. All 98 tests passed in
   the default, Canyon and Classic launch modes.

## Plasma light on the cars (Dec 18 2026)

1. CHECKED Light follows the gaps on both wings of all
   three cars. At track X 8 m on Rift the right wing
   gained 96 green levels out of 255 beside the cyan
   strip and zero at the middle of the gap.
2. CHECKED Returning to Coil left its mirror out of the
   draw list. Refilling a cleared Silver map entry now
   updates the list too. Three 1280 by 720 pixel views
   matched exactly after switching to Rift and back.
3. CHECKED Only the light cast on the car mixes 50% white
   with the lap colour. On Rift at track X 8 m and Y
   4,007.3 m, green on Scarab's right wing rose from 51
   to 96 out of 255 on lap 1. The strip and road samples
   matched on all three laps. Checked Rosewing and Vesper.

## Three laps in Europa (Dec 18 2026)

1. CHECKED Purple, green and orange on the beams, plasma
   and car. On Rift at track X 8 m, Scarab's right wing
   reached 242/56/165, 240/105/111 and 245/69/109 in RGB
   levels out of 255. At the gap all three read 238/52/106.
   Classic uses its existing wall lights and strips.
2. CHECKED All six courses end on lap three. Coil, Rift,
   Caldera and Orbit time the checkered stripe at track Y
   4.72 m. At 64 m/s the car held within 54 cm of centre.
3. CHECKED Three staged crossings on Rift gave 3:47.15
   total and 1:14.72 best. R reset both times and kept the
   course record. C returned to selection on all courses.
4. CHECKED The finish camera circles about world Z every
   12 s. Q cycles through chase, hood, high and orbit.
   On Rift the orbit ran at 60 frames per second.
5. CHECKED All 92 checks in each of the three launch
   modes passed. Nine full lap tests had zero rail hits.

## Europa side lighting (Dec 18 2026)

1. CHECKED Light spreads from the plasma strips. At 20 m
   the peak weight for cyan glow rose from 30% to 95%.
   Just above the right strip in the Rift tunnel, green
   rose from 89 to 179 out of 255. Canyon's pink beam also
   casts a glow. Classic has no road plasma strip.
2. CHECKED Doubled the turn arrows and side markers along
   road Z. At track Y 4,010 m on Rift, the right arrow went
   from 26 to 52 pixels on image Y at 1,280 by 720 pixels.
   All four plasma layers meet the 81.6 cm lens. Checked
   144 lit ends. No extra road triangles.
3. CHECKED The bank test now measures the rise along Z
   separately from the lens taper at a fork. It keeps the
   2 mm tolerance. All 90 checks passed in each of the
   three launch modes. All nine lap tests had no rail hits.
4. CHECKED Amber signs and the light they cast on the car
   share a five-sign cycle. The peak moved one sign every
   125 ms at all seven steps across Rift's finish line.
   Adjacent tunnel signs also peaked 125 ms apart.
5. CHECKED Reflective arrow faces at track Y 4,080 m on
   Rift. The closest sign ranged from 125 to 226 out of
   255 in brightness. Pause and the speed pad matched
   pixel for pixel. All 104 checks passed in three modes.
6. CHECKED The clear coat on Hornet's upper nose, sides
   and tail at six angles and in three driving cameras.
   The game preview reached 60 frames per second.

## Europa car dock (Dec 18 2026)

1. CHECKED All four cars share the dock. A click selects
   a car. Its preview lifts over 0.23 s.
2. CHECKED Seven paints at the upper left. Hover keeps
   the selection. A and D still cycle through the colors.
3. CHECKED Each car kept its own color on relaunch.
   The app saves all four choices in its colors.txt.
4. CHECKED Race and Enter both start the selected car.
   Dragging off Race before release cancels the click.
5. CHECKED COLOR and CAR at 1280 by 720 and 960 by 540
   pixels. The shortcut letters are gone.
6. CHECKED Two simulated builds on successive frames
   started one reload. All 97 values survived a 7 ms
   switch. One debug exit timed out after 25 s. Both
   repeat tests closed in 0.26 s.
7. CHECKED Rift's steel moved down 579 mm on road Z.
   The smallest gap at ten samples on the dive and
   ascent went from 430.5 mm of overlap to 148.5 mm
   of clearance. The side markers stayed in place.
   At 265 m depth the green strip on the left grew
   from 11 to 30 pixels on screen Y at 1280 by 720.
   All 105 checks passed in each of three modes.

## Europa lift-off drift (Dec 18 2026)

1. CHECKED In 0.45 s from 60 m/s, the path turned 12.6°
   under power and 22.7° on lift-off about world Z. The grip
   change was identical at track X 0 m, −14 m and +14 m.
2. CHECKED Removed the extra shoulder turn about car Z.
   At 78 m/s it added 19.4°. With Rosewing's heading fixed
   over the steel, all 51,800 pixels around it now match.
3. CHECKED Lift off and steer to drift. Past the white mark
   a charge stays ready when the steering straightens. W or
   Up takes the boost. Shift no longer drifts. Tested both
   throttle keys together. Checked the HUD and jets in all
   three cars. All 90 checks passed in each launch mode.

## Europa roads (Dec 18 2026)

1. CHECKED Repeated sections along track Y doubled. Coil has
   21.07 m panels on approach. Rift has 72 glass sections.
   Orbit has 50 rings every 212 m. Classic keeps all 24
   layout rows and doubles the length of repeating pieces.
2. CHECKED The road meshes went from 16,513,102 triangles
   to 8,915,250 across all six courses. These counts exclude
   scenery and the separate Orbit rings. Ice and lava use
   six reflection resolutions. Looked at all six courses at
   1,280 by 720 pixels. Moving samples ran at 59 to 60 fps.
3. CHECKED Across track X the four main courses went from
   28 to 42 m, Canyon from 24 to 36 m. Classic's wall spacing
   grew by 50% with all 3,072 guide samples unchanged.
   All 90 player checks passed in all three launch modes.
4. CHECKED The wider forks, jumps and tunnels. The chase
   camera cleared Canyon's roof by 2.92 m on world Z. The
   nine lap tests finished with no rail shocks. The track
   generator passed all eight checks. Preparing the game
   left all three cars' export files identical.

## Europa paint, lighting, handling and cameras (Dec 18 2026)

1. CONFIRMED All three exports gave both surfaces roughness
   0.26. Blender has 0.152 on the enamel, 0.25 inside the
   vents and 0.108 on the canopy.
2. CHECKED All three exports carry the Blender finish values.
   The showroom and race use both enamel finishes. The ice
   reflection omits the inner vents.
3. CHECKED Scarab's preview used metallic paint and smoked
   glass. The race ran at 60 frames per second on Coil.
4. CHECKED The shared finish changed all seven dock images
   for Rosewing and Vesper. In the 1280 by 720 pixel chase
   view 8,273 and 4,138 pixels changed by over 12 of 255.
   The Scarab canopy sample matched. All 89 tests passed.
5. CHECKED Both wells under the ten yellow ribs light up.
   At 1280 by 720 pixels the two wells had 828 pixels below
   40 of 255 in all channels. At idle they now have 158.
   Throttle, boost, coast and reset passed. All 89 tests passed.
6. CHECKED Keep the close car image at screen size. Its
   depth stops the road blur at the hood. At 1280 by 720
   pixels near 270 km/h the left yellow rib's edge at Y 673
   narrowed from 27 to 2 pixels along X. All 89 tests passed.
7. CHECKED Vesper's opaque light box clears the hatch and floor.
   All 13,455 rays hit in Blender and each of the three exports.
   The ruby light shows through the top and rear slats at rest.
   The Coil test ran at 57 frames per second. All 89 tests passed.
8. CHECKED Yellow adds 50% and purple adds 100% for 1.65 s.
   At 78 m/s a yellow pad gave 117 m/s. All 44 Orbit pads
   registered. Peak speed fell from 285 to 190 m/s.
9. CHECKED Car tilt follows sideways acceleration. In a
   straight jump at 45 m/s after 0.25 s, roll about car Y
   fell from 3.48 degrees to zero with either arrow held.
   The two ground turns each tilted 2.83 degrees. All 90
   tests passed, including grip without a steering key.
10. CHECKED At normal top speed the road blur covers 25% of
    its former distance. Boost keeps the full effect. Checked
    all three close views at 303 to 304 km/h and 57 to 58
    frames per second. All 90 player and 8 track tests passed.

## Scarab in EuropaPlay (Dec 17 2026)

1. CONFIRMED V went from Rosewing to Vesper and back.
   At 1280 by 720 pixels, clicking X 507, Y 43 pixels kept
   Rosewing selected. The launcher exported only two cars.
2. CHECKED The three Scarab exports had zero empty or
   backward triangles. All 8 track tests passed.
3. CHECKED Clicking X 507, Y 43 pixels now chose green
   Scarab. The V key test passed. Coil reached 18.2 m/s.
4. CHECKED the lamps, slats, fin and both jets in the player.
   Scarab's nose camera now clears the fin on turns.
5. CHECKED The car test left blue Vesper selected for the
   track test. Restoring the starting paints fixed it.
6. CHECKED All three cars showed bright cores at rest and
   plumes starting inside both nozzles at 85 to 88 km/h.
   Two drives ran at 57 and 58 frames per second at 1280 by
   720 pixels.
7. CHECKED Scarab uses 2,567,728 triangles in the showroom,
   129,614 in the race and 8,234 for the ice reflection.
8. CHECKED The shorter fin and divider share a front pivot.
9. CHECKED The plume turns with each nozzle at the opening
   and bends with the airflow as it leaves.
10. CHECKED At 22.5 m/s on Coil, Space with either arrow
    redirected the car by 49.9 degrees. At rest the right arrow
    and Space added 26.36 m/s on world X. Caldera also changed
    the direction at takeoff. All 24 checks now keep X and Y
    velocity. Aiming before takeoff passed all 36 Io landings.
    Both arrow tests in the player stayed within 0.04 degrees
    of the original direction around world Z.
11. CHECKED Holding the left arrow at rest for 1.2 s gave
    0 rad of heading change and 0 rad/s about Z in the player.
    Right held for 1.25 s also kept the heading fixed. After
    0.4 s in reverse the car had turned 0.67 rad around Z.
12. CHECKED The pivot moved forward to Y 0.887 m in Blender.
    At 9 degrees about Z, the back of the fin and divider
    moved 359 and 254 mm along X. The front moved 29 mm.
    The 92 moving jet parts cleared the divider on both turns.
13. CHECKED All 89 player tests passed in 19.276 s. The
    selector, nose camera and both turns passed in the game.

## Vesper in EuropaPlay (Dec 17 2026)

1. CHECKED Vesper and Rosewing share the seven paint options.
   Press V or select a car by name. Each keeps its own paint.
2. CHECKED Vesper uses 6,028 triangles on the road, 924 on
   ice and 4 for effects. The showroom uses 32,888. Neither
   export includes the tubes, fittings or hidden cockpit.
3. CHECKED The first return to Rosewing lost its mesh. Keeping
   each car's mesh fixed switching in both directions. All 87
   player tests passed. Coil reached 26.4 m/s with both jets.
4. CHECKED All seven paints, three cameras and both jets in
   EuropaPlay at 1280 by 720 pixels. Checked the car selector
   at 960 by 540 pixels. Drove Coil, Rift, Caldera and Orbit.
5. CHECKED The first race export had 1,138 reversed triangles.
   All three meshes now have zero reversed or empty triangles.
   The front seals no longer cross the fenders in the nose view.
6. CHECKED Classic and Canyon ran at 60 frames per second.
   The launcher took 0.80 s after a Vesper edit and 0.22 s
   on the next run. All 8 track tests passed.
7. CHECKED After 12 car swaps on Coil, graphics memory rose
   to 826 MB. With both race buffers reused it held at 822 MB
   and 60 frames per second after both cars loaded. Switching
   courses briefly dropped below 60 frames per second.
8. CHECKED The 17:00:19 panel edits in Vesper/Vesper.blend
   changed all three exports at 17:00:54. Export took 0.21 s.
   Checked front and rear in the showroom and drove on Coil.
9. CHECKED Vesper is 20% larger on X, Y and Z in races.
   In the 1280 by 720 pixel chase view its width on image X
   grew from 168 to 210 pixels. Rosewing stayed at 218.
   Moving the nose camera with the glass put the hood at
   image Y 613 pixels from the top, close to the original 609.
   Both jets stayed centred. All 87 player tests passed.
10. CHECKED Caldera's side lamps use Vesper's violet. At 234 km/h
    in the 1280 by 720 pixel bend view, mean brightness just below
    the left lens rose from 119 to 148 out of 255 (image X 425–504,
    Y 285–308 pixels). All 34,200 road centre pixels sampled matched
    in four views. The plasma colour and opacity are unchanged.
    Coil's side lamps matched. Near the car 360 pixels differed by
    one level out of 255. Both runs passed all 87 player tests.
11. IN PROGRESS Make the violet emission visible on the plasma
    at both sides of Caldera. Check the road at racing speed.

The Silver module is `europatrack`. The Blender file and section
sheet are in [outputs/europa](outputs/europa). See [README.md](README.md)
for editing and refresh steps. Local X measures distance across the
road, Y runs forward along the track and Z measures height, all in
metres. Angles are in degrees.

## Track and palette

1. DONE Side lane. Use fewer, wider plasma chevrons to reduce
   aliasing. The Arrow panel repeats every 4 m along local Y.
   /home/kalen/Desktop/backup/preview.png
2. DONE Use one raised rumble strip per lane. Where two or three
   strips are visible, each belongs to a different lane. Each
   kerb is 76 cm wide along local X and 9 cm high along local Z.
3. DONE Centre parts are optional. As a side lane closes, cut
   back the road panel across local X. Let the kerbs overlap
   at full width. Reverse the transition when the lane opens.
   Centre channel reference
   /home/kalen/Desktop/backup/exec-ebd7e921-59cf-4fe6-9bb1-0f9d45a26b2d.png
4. DONE In Europa.blend, edit the Guide Bézier spline in the
   Europa scene to change the route. The Palette scene holds
   the editable meshes and their subdivision modifiers.
5. DONE Each row in Sections.xlsx selects palette parts for one
   section. Column C is the centre, D through I are the left
   side and J through O are the right. The supplied 768 m route
   has 24 sections, each 32 m long along local Y.
6. DONE Palette.ag defines the pieces and europatrack.ag places
   them. The game assigns materials and textures in code using
   the surface IDs. Keep Blender focused on mesh review.
7. DONE Use one plasma strip profile, 55.2 cm wide along local X.
   Use a single strip at each active edge and in the centre
   channel when present.

## Surface references for later

8. NOTED Rumble pad texture reference for the game. Keep the
   current long pads along local Y, one per metre. Use the worn
   red and white paint, grooves across local X, recessed fasteners
   and dark scuffs in the close-up when texturing later.
   /home/kalen/.codex/generated_images/01a07a61-ca87-71b0-b4de-2adb4fbfeaf3/exec-359b11b0-3abd-49dc-9111-efb742ae1657.png
9. NOTED Lane extension references for later. Leave the current
   palette unchanged. The images show the following patterns.
   Staggered hexagonal plates with recessed seams.
   /home/kalen/.codex/generated_images/01a07a61-ca87-71b0-b4de-2adb4fbfeaf3/exec-9e7736f2-b29c-4cac-91ad-dff9e791ce48.png
   Interlocking angular plates with branching seams.
   /home/kalen/.codex/generated_images/01a07a61-ca87-71b0-b4de-2adb4fbfeaf3/exec-a4ef0b26-5084-47e3-aaf4-001e98643f72.png
   Wide panels with wavy seams across local X.
   /home/kalen/.codex/generated_images/01a07a61-ca87-71b0-b4de-2adb4fbfeaf3/exec-75269995-b78c-415f-b969-d0faee697a31.png

## Extension joints

10. DONE Set the left and right angles independently in columns
    P and R of Sections.xlsx. The middle in Q stays at 0° across
    local X. Both sides can rise to form a shallow U.
    Each extension pivots about local Y at the outside edge of
    its road kerb. The panel, outer kerb, plasma strip and wall
    rotate together. Keep one angle across the full lane width.
    Ease the angle to 0° as the extension closes so the kerbs
    meet flat. Banking changes the joints in the assembled track.
    Keep the palette meshes unchanged.

## Tunnel and surface jump for later

11. NOTED Track and tunnel references for later. Exclude the cars
    and race displays. Keep the tunnel and road as separate meshes.
    Leave clearance for the banked extensions and use soft shadow
    in the gap along the road edges.
    Interior view. Broad segmented arches frame a ceiling spine.
    Red light strips and recessed road grooves follow local Y.
    /home/kalen/.codex/generated_images/01a0701f-1e70-7b30-9b03-f377ee159e4c/exec-95792a77-97a6-46f6-91ea-7c51a985837a.png
    Exit view. The final arch frames Jupiter as the road climbs
    along local Z beyond the tunnel. Red edge lights continue
    outside and warm light reflects along the road.
    /home/kalen/.codex/generated_images/01a0701f-1e70-7b30-9b03-f377ee159e4c/exec-72f803b3-7d92-40be-a91f-8104247bab97.png

12. NOTED The racer blasts out of the ground, rises above
    Europa's exposed ice and falls back toward the track.
    Keep the surface visible below the racer during the jump.
    Continue the track's Bézier spline through the gap. In the
    air, the spline guides the racer toward the re-entry point.
    The racer can stray from the spline and rise and fall freely
    along local Z. The image is a rough reference. The openings,
    flight path and strength of the guidance are undecided.
    /home/kalen/.codex/generated_images/01a0701f-1e70-7b30-9b03-f377ee159e4c/exec-985b74c9-8682-41f7-8c3c-8f6889c91e46.png

## Glass walls and ice caves for later

13. NOTED Glass walls. In the cave image, the glass on the right
    curves inward toward the ceiling as it rises along local Z.
    Space the dark arched ribs far enough apart along local Y
    to give the racer a broad, clear view through each panel.
14. NOTED Generate the ice cave sides procedurally. Vary the
    depth of the ice along local X and the height of its ledges
    along local Z as the track follows the spline. In the image,
    rough ice forms the opposite wall and frames the glass above
    and below. Keep the cave and glass separate from the road
    and leave room for the banked extensions.

Reference for both the glass and the ice
/home/kalen/.codex/generated_images/01a0701f-1e70-7b30-9b03-f377ee159e4c/exec-f5ba9ad6-2ad9-490a-befd-b1be939f3bde.png

## Play the circuit

15. DONE Run `./europatrack/play` from the Silver root. The
    launcher builds europatrack and europaplay. Blender reads
    the saved Europa guide and applies Silver's placement of the
    parts in Sections.xlsx. Game files go in install/share/europa.
    Steer with A/D, accelerate with W and brake with S. Arrow
    keys also work. Space jumps, P pauses and R restarts.
    Keep the glass and ice for later.
16. DONE Use Rosewing/Rosewing.blend. Both exhausts use the
    rotating noise, pale core and blue and pink glow from the
    Aura shader in avatar/avatar.ag. Throttle extends the jets
    toward the rear along the car's local negative Y axis.
17. DONE The game uses 12 m/s² of downward acceleration on
    world Z and an 8 m/s jump. The spline guides the car in
    the air. The suspension settles to 48 cm above the road.
18. DONE Match the engine detail in Rosewing/Rear.png. Keep
    the core bright, narrow the glow at both nozzles and let
    the jets spread farther behind the car. At full throttle,
    the share of rim pixels with red at 253 or more out of 255
    fell from about 76% to 5% in the 1280 × 720 game view.

## Car selection

19. DONE Rosewing hovers 38 to 46 cm above the ice along world Z.
    The floor reflects the moving car through a second view.
    Cracks, frost and a soft blur break up the reflection. Drag
    across the car to turn it about Z. The view faces Jupiter.
20. DONE The seven dock cars share the Rosewing mesh and handling.
    Choose pearl, gold, red, rose, violet, blue or turquoise.
    Hover or use A/D or Left/Right. Left-click a car or press
    Enter to take its finish into a race. C or Escape ends the
    run and returns to the dock. The best lap stays.
21. DONE Only the scene and dock appear during selection. Each
    preview uses its own 448 × 252 pixel texture. At 1280 × 720
    the selection rises 31 pixels on screen Y in 0.23 seconds.
    The car turns 23° about local Z and tilts 11° about local Y.
    Checked all seven choices on track and four window sizes.
    Browsing and driving ran at 60 frames per second at 1280 × 720.

## Rosewing canyon course (Dec 15 2026)

22. DONE Silver joins six curves from Canyon.blend within 5 cm
    in world XYZ. The fork is 170 m along track Y. The right
    path drops 20 m down Z into the cavern. The left path
    climbs 20 m up Z. They meet before the arch. The hidden
    game finished the cavern lap in 42.79 s and the rim lap
    in 43.03 s. A slow approach lifts the camera above the
    lip until the rear clears it. Fall time is 1.825 s.
23. DONE Ice ledges, frost, mineral seams, reflective ice
    and spray follow Rosewing/concept/Europa.png. Silver cut
    the cliffs and cavern in 94 ms. Checked the fork, both
    routes and the landing through the game socket. The race
    ran at 60 frames per second in a 1280 × 720 point window.
24. DONE Plasma rails at local X = ±6 m leave both exits open.
    Each shock flashes on the side that touched the beam,
    pushes inward, takes 16% off speed and cuts power for
    0.32 s. Saw both sides in the game. The tests passed for
    europaplay (13/13) and europatrack (8/8).
25. DONE Long sloping faces replace the repeating triangles.
    Checked the right wall after the arch, 804 m along track Y
    from the start. The ice has 741,832 triangles. The carve
    took 120 ms. Both routes cleared the ice in 10,287 checks.
26. DONE Blue light spreads along cracks into a broken white
    crust at the tops of the ice walls.
27. DONE The main change in canyon height takes 409 m along
    track Y. The two sides differ by at most 2 m along world Z
    and by at most 16 cm over the low stretch.
28. DONE Space with A or D jumps onto the left or right shelf.
    The low stretch spans 481 m along track Y. Space jumps
    back. The car returns automatically before the walls rise.
    Tested 1,344 jumps at speeds from 5 to 65 m/s.
29. DONE The cavern ceiling reflects blue and teal light.
    Snow and gravel gather in patches outside the beams.
30. DONE A single support profile follows both sides in turns.
    The faces lean out by up to 45° from vertical. The plasma
    sits on the sloping faces. The road height is unchanged.
    Saw both sides shock the car. The tests passed for
    europaplay (16/16) and europatrack (8/8).
31. DONE Snow covers the walls. Blue shows through mostly
    vertical cuts. The bend's right wall went from 54% to 2%
    of pixels with blue over 80 levels brighter than red
    on the 0 to 255 scale.
32. DONE 258 anchors, about 24 m apart along track Y. The
    stems lean 45° forward in the side view. The beam centres
    start 2.85 m above the ice along world Z.
33. DONE The road banks up to 12° about track Y without tilting
    the ice. The two 1 m faces stay 12 m apart across track X.
    Checked 3,152 shocks and 1,344 surface jumps on both routes.
34. DONE Four samples span 1 m along the road's Z axis.
    Perlin noise on a 24 m grid in world X and Y shifts the
    glow by up to 2 cm along local Z. The rails stay fixed.
35. DONE The bow brightens the field. At 63 m/s, 3 m behind
    the car along track Y, each side of the bow spans 3.2 m
    across track X at half strength. The car and road angles
    have equal weight in the middle. At the rails the bow
    follows the road alone. Checked the jump and both shocks.
36. DONE The wake fills the centre of the road. At 63 m/s on
    the straight, the field added 58 blue levels out of 255
    behind the car in the chase view, up from 19.
37. DONE On a normal jump at 63 m/s the car dips 48 cm below
    hover along world Z, rebounds 17 cm and settles within 3 cm
    in 0.85 s. After the 20 m drop the dip is 95 cm and the
    rebound is 31 cm above hover. The camera lets the car move
    in the frame. Checked 3,060 landings and 1,344 shelf jumps.
38. DONE Doubled the plasma field's light, including the bow
    and landing pulse. At 63 m/s the field added 109 blue levels
    out of 255 behind the car, up from 58. Bright highlights
    reached 255. The rail cores and landing physics are unchanged.
39. DONE The wake trails the car's motion along road X and Y.
    At 63 m/s the glow in the overhead view reached 0.43 m
    past the nose and about 20 m behind the car's centre along
    road Y, measured where it added 60 levels out of 255.
    Checked both slide directions and the car at rest.
40. DONE A steady glow fades over 1.8 m along road X from each
    rail, 15% of the road width per side. The 24 m Perlin pattern
    varies its brightness. In the overhead view from 52 m up
    road Z with the car stopped, the glow added 105 red levels
    on the left and 101 on the right out of 255, 30 to 60 cm
    inside each rail. The centre stayed unchanged. All 19 tests
    passed.
41. DONE The 24 m Perlin pattern moves at 1.5 m/s along world Y.
    With Rosewing stopped, the glow on both sides travelled
    about 3 m in 2 s. Pausing held the same image for 1.45 s.
42. DONE Both routes bank twice as far about track Y, up to 24°.
    At 63 m/s in the matched views, the 12 m span along road X
    gives 4.88 m between beam centres along world Z. The road
    centre rises by up to 1.24 m in turns. The approach to the
    drop keeps its centre height and the fall takes 1.825 s.
    The suspension follows the grade at the car's position.
    Stronger centring on banks kept drift under 84 cm across X
    on both laps. All 3,152 rail contacts, 1,344 surface jumps
    and 20 module tests passed.

## Europa landscape (Dec 15 2026)

43. DONE Broken ice ridges frame Jupiter over the road. The
    canyon uses the ivory highlights, blue-green shadows, warm
    sky and print grain of the 1970s painting in eu.jpg. The
    highest ice reaches 84.58 m along world Z.
44. DONE The cliffs use the Sea Pinnacle height map. Up close,
    the view follows grooves in the rock. The texture repeats
    across image X and Y with a mean height change of 12.9
    levels out of 255 at the edges.
45. DONE The cliffs slope into the same snow that covers the
    ground. The peaks cast shadows across both. Rounded the
    cavern openings and checked for detached pieces of ice.
46. DONE Doubled the road from 12 m to 24 m along track X.
    Adjusted the banks, steering and shelf jumps to match.
    Both routes ran without rail contact. All 64 shelf jumps
    and returns passed, with starting speeds from 5 to 65 m/s.
    All 22 game tests and 8 track tests passed. At 1280 by 720
    pixels the first update took 406 ms after Enter. The lap
    ran at 60 frames per second after loading.
47. DONE Matched the stone in the 15-44-49 crop with deep
    cracks and shadow on the cliffs. Golden Kenai covers 32 m
    along world X or Y and 40 m along Z. Sea Pinnacle adds
    chips and the same snow at the foot as on the ground.
    The relief fades from 85 to 195 m from the camera.
48. DONE Broadened the summits and broke the middle and upper
    cliffs into sloping stone faces as in the 15-45-08 crop.
    The highest ice now reaches 76.26 m along world Z. Of the
    2,638 peaks above 45 m in the terrain test, 11 drop over
    5 m on both sides within 2 m along world X or Y, down from
    3,097 of 5,614. All 23 game and 8 track tests passed.
    The cavern lap held 60 frames per second at 1280 by 720
    pixels with no rail contact.

## Europa timer and reload (Dec 16 2026)

49. DONE The clock rounds to hundredths. All 600 tenths in
    the first minute now end in zero. The decimal point in the
    1280 by 720 game view stays at 1199 pixels along screen X.
    It used to move by 7 pixels. At 960 by 540 it stayed at
    900 pixels along screen X.
50. DONE A build keeps Europa running. Silver copies the race
    numbers and flags through the last frame of the old build.
    The paused image matched all 921,600 pixels after the fade.
    During a live update car 1 stayed on the rim, finished in
    43.04 s and kept its best time through a second update.
    The longest gap between timer readings was 0.47 s while
    the canyon loaded. All 24 game, 8 track and 278 language
    tests passed.

## Europa free driving (Dec 16 2026)

51. DONE A and D turn the car about world Z. S brakes and then
    reverses. Shift reduces grip for a drift. Steering does not
    reset the heading. The car keeps momentum across world X and Y.
    A moving U-turn took 2.15 s with no rail contact. Reload kept
    the turn, velocity and timer. The paused 1280 by 720 pixel
    game image matched at every pixel.
52. DONE The camera follows the car in either direction. The ice
    outside the beams uses the rendered snow and rock heights.
    At the merge, crossing between the overlapping roads keeps
    lap distance continuous. The keyboard test drove the cavern
    route in 43.52 s with 276 steering changes and no rail hits.
    The game ran at 60 frames per second between screenshots.
    All 31 game and 8 track tests passed, including both routes,
    the original circuit and 64 jumps across the beams.

## Europa rail and camera motion (Dec 16 2026)

53. DONE Both rails, the road and the collision checks share
    one bank curve. The turn still reaches 24° about track Y.
    The largest rail pitch change is 0.23° per 0.5 m along
    track Y. The low edge clears the ice by at least 53 cm
    along world Z. The start remains 24 m wide along track X.
54. DONE The car and chase camera approach their target angles
    in steps of 1/120 s. In both directions at 60 m/s the camera
    pitch changed by at most 0.40° per frame at 60 frames per
    second. Turning 1.5° near rock moved the camera at most
    0.37 m along the line of sight. The cavern ceiling no longer
    counts as ground. The paused 1280 by 720 pixel game view
    matched after a live update. A keyboard lap took 43.52 s
    with no rail hits. All 35 game and 8 track tests passed.

## Europa speed and drift (Dec 16 2026)

55. DONE At 10 s on level ice the car reached 280 km/h.
    A slide of 0.15 to 0.75 s earns up to 1.7 s of thrust.
    Full boost reached 342 km/h. The later ceiling slope left
    7.72 m along world Z over the boosted jump. A stronger side
    thrust above 65 m/s cleared the rail in 96 jump tests.
56. DONE At 60 m/s after 0.45 s of steering, the path turned
    12.6° about world Z normally and 21.2° drifting both ways.
57. DONE Cyan sparks mark the outside wing during a slide. The
    white tick marks 0.15 s. The jets turn gold during a boost.
    A keyboard lap took 34.91 s with two boosts, no hits and
    a peak of 342 km/h at 60 frames per second. The paused
    1280 by 720 pixel game view matched after a live update.
58. DONE Violet plasma spreads 3.6 m along track X from each
    edge toward the road centre. Drawing each layer in order
    removed diagonal stripes. At the starting line in the
    1280 by 720 pixel view, the band along screen Y grew from
    23 to 53 pixels at X = 110 pixels and from 18 to 48 pixels
    at X = 1170 pixels. All 37 game and 8 track tests passed.

## Europa chase view and plasma (Dec 16 2026)

59. DONE The camera follows the car's motion. Its distance in
    the world XY plane is 9.4 m at rest and 10.3 m at 78 m/s.
    After 0.45 s of drifting at 65 m/s, the angle about world Z
    from camera to nose grew from 7.9° to 20.3° in both turns.
    At rest or in reverse the camera follows the nose. The
    largest move near rock was 0.35 m per 1.5° about world Z.
    The largest pitch change about camera X at 95 m/s fell
    from 0.62° to 0.38° per frame at 60 frames per second.
    A keyboard lap took 35.87 s with no rail hits. Reloading
    mid-drift kept all 12 motion and camera values and every
    pixel in the paused 1280 by 720 view.
60. DONE Plasma spreads 7.2 m inward along road X on each side.
    At medium density the four layers together are 59% opaque.
    The bright streaks stay visible over the ice. At screen X
    of 110 pixels in the 1280 by 720 starting view, the coloured
    band along screen Y grew from 61 to 104 pixels with the
    same camera. All 39 game and 8 track tests passed.

## Europa hairpins (Dec 16 2026)

61. DONE One ice floor and the snow and rock above it use the
    distance to the nearest section of either road in world XY.
    Before the change rock rose 23.7 m along world Z through a
    test hairpin. Both 24 m roads now stay clear at 26 m and
    36 m between centres. The highest snow in the two gaps was
    0 m and 1.63 m respectively. A 204 m drive around the 18 m
    radius turn took 10.26 s with no hits and at most 0.56 m of
    drift from centre along road X. The installed route curves
    are unchanged. Terrain generation took 350 ms, up from
    299 ms. All 40 game and 8 track tests passed.
    A lap with keyboard controls took 35.88 s with no rail hits.
    The game ran at 57 to 60 frames per second during the lap.

## Europa Coil (Dec 16 2026)

62. DONE Coil combines the long straight and folded return
    of the first track with the linked curls of the second.
    The default course is 6.33 km via the cavern or 6.35 km
    via the rim. EUROPA_CANYON=1 selects the previous canyon.
    Coil.blend opens with a preview 24 m wide across road X.
    The six exported curves matched the driving test exactly.
    The tightest hairpin has a 27 m radius in world XY.
    On the return, banks ease over 76 m on either side along
    track Y. Turning 1.5 degrees near rock now moves the camera
    at most 0.33 m along the sight line in the test. After a
    side jump the shelf has smooth slopes up to 70 m out on X.
    A keyboard lap took 106.88 s, reached 280 km/h and had no
    rail hits. The game ran at 57 to 60 frames per second after
    loading. Both courses passed all 40 game tests including
    all 96 jump cases. All 8 track tests passed.

## Coil pickups (Dec 16 2026)

63. DONE Coil has 14 gold speed pads. Drive forwards over one
    for 12 m/s along track Y and 1.1 s of boost. At 27 m along
    track Y the opening pad raised speed from 123 to 173 km/h.
64. DONE Steer around the 23 red mines or press Space to jump
    them. A hit costs 40% of speed and cancels the boost.
    Jumping the first mine at 280 km/h kept the car at speed.
65. DONE 10 cyan shields and 7 green turbos. A shield blocked
    one mine at 279 km/h. Holding W and tapping E used a turbo
    and took the car to 342 km/h. A full lap restores the items.
    All 99 crossings on both routes passed. Coil and Canyon each
    passed all 44 game tests and the track passed all 8 tests.
    A keyboard lap took 105.60 s with no rail hits and a peak of
    342 km/h. A paused reload kept the collected shield, boost
    and timer. All 921,600 pixels in the game view matched.
    Speed pads now fade without clipping individual corners.
    Six views near track Y 501 m confirmed the white streak on
    the right of the cavern is gone.
66. DONE Plasma covers all 24 m along road X on Coil and Canyon.
    The colour blends from blue through violet to pink on an
    exponential curve. At average density, the four layers have
    46% opacity at the centre and 68% at the rails.

## Rosewing in EuropaPlay (Dec 16 2026)

67. DONE Rosewing uses 135,119 triangles, down from 692,984.
    The 2048 by 2048 pixel normal map covers 91.6% of the
    surface area. Small trim keeps its mesh normals. The
    Blender source and road files are unchanged. Preparing the
    car took 4.59 s. Unchanged assets skip the bake.
68. DONE The chase view samples the car at higher resolution.
    In eight turns of 0.086° each about world Z at 1280 by
    720 pixels, 653 of 10,072 hull and engine pixels changed
    by over 30 brightness levels out of 255 per turn. The bake
    alone gave 681. Filtering the car brought it down to 29.
    Checked all seven finishes and all three courses. A live
    reload kept all 921,600 pixels identical in Classic. Coil
    and Canyon each passed 45 tests. The track passed 8.
    Tested in software. Hardware frame rate is unverified.
69. DONE Rosewing uses 7,036 triangles, its ice reflection
    960 and the car image and jets two each. The race limit
    is 8,000 in total. Classic skips the ice reflection. The
    showroom draws its seven cached previews separately.
    In mobile mode the same turn test measured 19 brightness
    jumps per step. The tail lamp spans 105 uninterrupted rows
    along image Y at 3840 by 2160 pixels. All seven finishes,
    both jet colours, rail depth and resizing were checked.
    A 35 ms Classic reload kept the same 921,600 pixels.
    Coil and Canyon each passed 45 tests. The track passed 8.
    Preparing the car took 9.70 s, then 0.13 s unchanged.
    Hardware frame rate on a phone remains unverified.
70. DONE Car selection, the reflection and seven paint previews
    share one copy of all 2,254,496 triangles from Blender.
    The three race files are unchanged. Rosewing still draws at
    most 8,000 triangles per race frame. At 1280 by 720 pixels
    the RTX 3060 held 60 frames per second in both views once
    settled. Selection used 158 MB of graphics memory, up from
    91 MB. The full mesh stays loaded while racing. The paused
    Coil frame matched all 921,600 pixels. Checked all paints,
    all three courses and widths from 640 to 1920 pixels.
    Live reload kept blue paint and a turn of 1.23 radians
    about world Z. Software drew 2 frames per second in car
    selection. Phone performance remains unverified.
71. DONE Rewinding the test clock by 50.56 seconds put the
    preview marker at an invalid position along image X.
    The animation now uses zero elapsed time on that frame.
    Black pixels in the 1280 by 175 pixel strip fell from
    193,888 to zero. Coil and Canyon each passed 46 tests.
    The track passed 8.

## Coil straights and road sides (Dec 16 2026)

72. DONE Holding W from rest crosses two speed pads and reaches
    the fork 632 m along track Y in 9.008 s with no steering.
73. DONE After the fork the 14 straights averaged 2.967 s on
    the cavern lap and 2.957 s on the rim lap. The two routes
    span 6.81 km and 6.82 km along track Y.
74. DONE One 16 m plasma centre and two 4 m metal shoulders
    across road X. The centre starts 95 cm above the ice on
    world Z. Both shoulders curve up another 2.85 m.
75. DONE One red light per side runs back along track Y at
    about 11 m/s. Its 11.1 m bars shorten to 5.72 m in bends.
76. DONE Groups of three amber arrows mark the outside of a
    bend. The inside has short amber bars and a longer cyan
    bar every 56 m along track Y. No turn signs on straights.
77. DONE The top cap doubled to 1.20 m across the bank's X
    axis. Its rounded edge spans 42 cm on the bank's Z axis.
    The Blender preview includes the bevels, recessed lights
    and panel undersides. All six guides export unchanged
    after reopening the file.
78. DONE A brushed steel walkway replaces the lower light.
    The lip is 22 cm tall along road Z and the polished bevel
    spans 8 cm across road X.
79. DONE Reload on the starting grid moves the parked car
    from world Y -170 m and Z 2.63 m to Y -632 m and Z 1.43 m.
    A live reload kept the car, route, lap and stored turbo.
80. DONE In the 1280 by 720 pixel chase view at the start,
    the bright upper edge of the left wall went from about
    4 to 13 pixels along image Y near image X 100 pixels.
81. DONE Wall lights reflect on the steel and Rosewing using
    the camera angle and distance to each side. Over five
    frames of the parked red car, colour changed by up to 105
    levels out of 255 on the paint and 162 on the walkway.
    Pausing kept all 921,600 pixels identical. The keyboard
    lap took 94.16 s, reached 342 km/h and had no rail hits.
    While recording images the game ran at 50 to 60 frames
    per second after the start.
82. DONE After the rim and cavern meet, the marker offset
    between routes along track Y fell from 14 m to under
    1 mm. Checked every 50 cm and drove the rim through both
    bends on the shared road. The game passed 51 checks per
    course and the track passed 8. The driving tests include
    96 jumps and 107 item crossings on Coil.

## Coil rail and deck models (Dec 16 2026)

83. DONE Keep the 16 m of plasma across track X. Fit all
    nine barrier types A to I to the banks in Barriers.ag.
    Checked 608 supports and both sides of the shared road.
84. DONE Vary J to R along track Y. Each metal shoulder
    spans 4 m across track X. The inner channel extends
    9.7 cm across X and opens 13 cm along Z.
85. DONE Both routes climb to world Z 14.06 m, turn 170°
    and descend to Z -13.09 m. The 340 m glass tunnel starts
    480 m after the merge on track Y. The right windows
    use Leviathan's model, swim and glow. P freezes all
    921,600 pixels in the 1280 by 720 pixel race view.
86. CHECKED 54 player tests on Coil and 54 on Canyon.
    Coil cavern lap 94.86 s and rim lap 95.47 s, no shocks.
    The hidden game measured 60 frames per second at the
    grid and 50 in the glass tunnel. The recorded drive
    through the hairpin covered 732 m with no shocks.
87. DONE Coil-parts.blend has two scenes and 18 asset
    collections. Reopened in Blender and checked each mesh.
    parts.py builds the studio models. The racing versions
    are generated in Silver. Coil.blend is unchanged.
88. DONE Both Coil edges match part Q at 55.6 cm along
    road Z. The channel is 29.1 cm deep along X and opens
    36.5 cm along Z. Four layers meet a 13.6 cm cyan lens.
    The shader now reads the 8 m plasma half width along X.
    At track Y 3164 m in the 1280 by 720 pixel side view,
    image X 130 px shows light from Y 529 through 536 px.
    Checked both bevels and the glass tunnel. The game ran
    at 60 frames per second on the return. All 54 tests
    passed on Coil and all 54 passed on Canyon.
89. SUPERSEDED The plasma shader curled a sheet over the wings.
    The crest fades from 4 cm to 1.08 m above hover along Z.
    Checked both slide directions, both course edges and a
    526 m drive along track Y at 60 frames per second, with
    no shocks. At 4.48 m above the road along Z all 921,600
    pixels matched the original 1280 by 720 pixel jump view.
    The first shader compile failed during a live reload.
    Using the local Perlin function fixed it. A hidden reload
    kept 69 saved values and the same race readings. All 55
    tests passed on Coil and all 55 passed on Canyon.
90. DONE Draw the track edges, then the car, then plasma.
    Removed 1,377 vertices and 2,560 triangles. The original
    road fragment shader uses the saved car depth and the
    car transform to shade the lower body. The wake shortens
    at rest. At 4.48 m above the track along Z the 1280 by
    720 pixel jump view matches the original in every pixel.
    Checked both shoulders, pause, a live reload and all 54
    tests per course. A 496 m drive along track Y including
    a jump and landing held 60 frames per second.
91. DONE On Coil both shoulders now span 6 m across road X.
    The plasma stays 16 m wide. Deck panels and rail sections
    run about 10.5 m along road Y, 10.53 m on the approach.
    The emitter channel and its bevel keep their dimensions.
    Checked the return at track Y 5654.86 m and drove over
    65 m along track Y on each shoulder with zero shocks.
    The 249 m centre drive ran at 60 frames per second.
92. DONE Raised the glass tunnel roof 2 m on world Z to leave
    2.51 m above the glass. Reset the starting grid test's
    saved race values. It passes after drift, drop and landing.
    All 54 tests passed on Coil and all 54 passed on Canyon.
93. DONE The racing sky keeps half the blue-green haze to
    15.1 degrees above the horizon, up from 4.4 degrees.
    In the 1280 by 720 pixel banked view at image Y 290 px
    the blue level rose from 35 to 73 out of 255. Checked
    the return, Jupiter, the glass tunnel and race reload.
    All 54 tests passed on Coil and all 54 passed on Canyon.
94. DONE The shoulder and fins use a different grain per plate.
    In the 1280 by 720 pixel return view at track Y 6662.48 m,
    the ratio of strongest to weakest grain across the lower
    plate fell from 3.93 to 1.45. Angled light picks out seams
    and bolt seats. The fin ends use both surface axes.
95. DONE The caution film has reflective cells about 48 mm
    apart across track X. In a patch of 5360 amber pixels,
    0 reached full red, down from 5360. The 201 m drive along
    track Y held 60 frames per second through the bend with
    zero shocks. All 54 tests passed on both Coil and Canyon.
96. DONE The amber arrows have recessed lenses and the fins
    have inset vents. At track Y 6651 m on Coil, full red fell
    from 99.3% to 6.5% of 6351 arrow pixels. The next panel
    kept 769 bright pixels versus 763 at 1280 by 720 pixels.
    Checked both sides, the fork and Rift above and below ice.
    The drive reached 69.7 m/s with no shocks. All 57 tests
    passed on both the default and Canyon settings.
97. DONE Side panels, posts, deck lights and the large Rift
    arches light the car. At track Y 1258 m in Rift the change
    between dim and bright arches went from 4 to 42 levels
    out of 255 on the wings. The cycle lasts 2.4 seconds.
98. DONE Pads, mines, shields and turbo pickups light the car.
    At 9 m ahead along track Y, the shield and turbo changed
    the left and right wings by 25 and 43 levels out of 255.
    Both were zero before. Checked all seven finishes, pickup
    flashes and a blocked mine. The Coil and Rift drives held
    60 frames per second with no rail hits at 1280 by 720
    pixels. All 60 tests passed on default and Canyon.
99. DONE The centre of Coil's 16 m plasma surface now sits
    62 cm lower on track Z. The dip eases to 16 cm at the
    drop. The nose cleared the ice by at least 22 cm. Both
    directions across the lap line kept 48 cm of hover.
100. DONE Stored turn sharpness controls the inside climb.
     At 4 m across track X, the rise above the bank went from
     29 cm on the straight to 7 cm inside the right bend
     at track Y 6680 m. The opposite side rose 24 cm.
     The difference changed by at most 2.1 mm per 0.5 m
     along Y. The Coil and Rift drives ran at 60 frames
     per second with no impacts. All 62 tests passed on
     the default and Canyon settings.
101. DONE All 14 Coil pads and four Rift pads sit in steel
     spanning 16 m across track X and about 19 m along Y.
     Each span interrupts all four plasma layers. One pad
     moved 1 m toward the center on X to fit. At 60 frames
     per second, both a center pad and the right pad at Y
     6062 m gave a boost with no impact or jump.
102. DONE Plasma sag on Z grew from 62 cm to 1.55 m. At Y 81 m
     the rise from center to X 8 m grew from 0.92 to 1.85 m.
     The center stays 33 cm above the ice on the straight.
     Eased camera turns below 0.5 m/s of sideways slip.
     Both turns and all 65 tests passed on default and Canyon.
103. DONE Doubled the cyan lens from 13.6 to 27.2 cm along
     track Z, then enlarged it again in item 106.
104. DONE Each pair of panels along Y has six lit bars, then
     two dark slots. Lit faces cover 66% of the run. Checked
     both sides, the fork, the merge, the lap line and Rift.
105. DONE Lit bars feed the lamp blur. Dark slots stay off.
     Verified in two 1280 by 720 pixel drives at 60 frames
     per second, one in daylight and one under the glass.
106. DONE The lens now spans 40.8 cm along Z. All four plasma
     layers meet it. Lowering the bottom of the steel channel
     by 13.6 cm kept the top and both shoulders in place.
107. DONE The car brightens nearby bars. At track Y 3164 m
     their blur raised a color channel by 30 out of 255 or
     more in 39,169 pixels, up from 12,163 with the car's
     effect off. All 65 tests passed on default and Canyon.

## EuropaPlay — Rift (Dec 17 2026)

1. DONE A left turn climbs past the ice cliffs. Silver shoulders,
   amber signs on the right and cyan lights on the left frame
   the 16 m blue center across track X.
2. DONE Two bends with a 100 m radius and a 220 m vertical dive
   reach the ocean at world Z −420 m. Ice walls, glass sides
   and a glass roof surround the road. Five leviathans swim by.
3. DONE The showroom switches between Coil and Rift by click,
   1 and 2, or Up and Down. Each keeps its own best time.
4. CHECKED The 4193.4 m lap took 57.41 s with no rail hits.
   The largest error at 1 m intervals was 0.42 mm. All 57 tests
   passed on both the default and Canyon settings.
5. CHECKED The first frame shows the road on both tracks.
   Eight samples at 1280 by 720 pixels showed 60 frames per
   second without screenshot commands. During capture one
   sample fell to 54. Two paused images were identical.
   Reloading the isolated preview at track Y 1681 m kept
   the selected track, car and paused image.

## Rift — glass tube (Dec 17 2026)

1. CHECKED Replace the roof and sides with one round tube.
2. CHECKED Add depth to the ribs and the glass, with fine
   scratches and reflections that move with the view.
3. CHECKED Rift ran 4193.4 m in 57.375 s with zero impacts.
4. CHECKED Smooth ice meets rough, dull rock at the sides.
   The ice curves under the glass where the floor opens.
5. CHECKED Ice backs 49.98% of the glass across 1008 rings.
   The nearest ice vertex is 0.72 m from the tube.
6. CHECKED The median spacing of the ice folds along track Y
   on covered stretches is 67 m.
7. CHECKED Selected arches pulse every 2.4 s. Nearby lamps
   glow across adjacent surfaces in the racing view.
8. CHECKED Arrow lights and some markers have a softer glow
   than the tunnel lights.
9. CHECKED Both engines light up inside the nozzles. Under
   power, bright pixels in the two rings went from 342 to
   2150 of 2712 in a close view, red above 200 out of 255.
10. CHECKED Both fins move farther than the body as it banks.
    At 14.3 degrees of roll about car Y and zero pitch, the
    current hinges turn 20.8 degrees each about car X.
11. CHECKED Across 16 ocean views, visible side rock grew
    2.26 times overall and up to 2.96 times in one view.
    Its height varies along the walls, below the roof.
12. CHECKED Plasma parts around the hull with no travelling
    ripples. Lifting the car clear takes the light away.
13. CHECKED The round tube closes under the see-through lane.
    Cyan lights run above, amber below. A creature swims
    beneath the car near 2250 m along track Y.
14. CHECKED Ice stays on the surface road. The solid road
    under the ice uses the steel shoulder panels.
15. CHECKED The bright ring lasts from the shield pickup to
    the mine that consumes it, while the car skims plasma.
16. CHECKED In the 1280 by 720 pixel view at track Y 1065 m
    the pulse is still 338 pixels wide on image X at rest.
    Side glow is 3.7 times rear glow. At 78 m/s the tail
    reaches image Y 719 px, up from 592 px. It swings
    opposite to the direction of travel in both slides.
17. CHECKED The rear fins turn about car X. At 14.3 degrees
    of right bank, the right rear edge rose 13.8 cm on car Z
    and the left dropped 14.2 cm. At 8.6 degrees nose up,
    both rose 7.9 cm. No sideways motion on car X in 466
    poses of the car and its ice reflection. The two level
    views matched the old frames pixel for pixel. All 62
    tests passed on default and Canyon. Coil ran at 60 frames
    per second. Rift measured 57, then 60 on five checks.

## EuropaPlay — speed arrows and hills (Dec 17 2026)

1. CHECKED An arrow blurs the edges of the racing image. At
   1280 by 720 pixels, the blur reaches 179 pixels along X
   at each side. Four 320 by 294 pixel centre samples and
   the car stayed sharp. A paused reload matched exactly.
2. CHECKED Arrows add 18 m/s along track Y and 1.65 s of
   boost. The speed limit stays at 95 m/s. Coil reached the
   fork at 632 m in 8.57 s. Braking clears the blur.
3. CHECKED Gravity is 36 m/s². On Rift at track Y 360 m
   a stopped car rolled back 1.16 m in 1 s. The grid and
   level ground stayed still. The jump thrusters and plasma
   cushion clear all 96 rail jumps. At 60 m/s a jump 30 m
   before the first Coil mine clears it, 41 m is too early.
   All 65 tests passed on default and Canyon. Full blur
   measured 60 frames per second in three samples.

## EuropaPlay — jets and road plasma (Dec 17 2026)

1. IN PROGRESS Integrate both jets and the road glow in one
   ray march. Wrap a curved saucer around the lower hull.
   Favour the sides and follow the force from the plasma.
2. CHECKED All four cars use triple the jet pattern speed.
   Travel along each plume went from 3.3 to 9.9 noise
   cells per second at idle and from 6.5 to 19.5 at full
   throttle. The plume shape matched at equal travel
   during boost, slide and full throttle. Pause held.
3. CHECKED Lift-off after 60 seconds no longer sends the
   pattern backwards. It moved out 1.17 noise cells over
   the next 66.7 ms. The game held 60 frames per second.
   All 105 checks passed in each of three launch modes.

## EuropaPlay — plasma beside the car (Dec 17 2026)

1. CHECKED Keep the broad plasma from the reference. In the
   matched 1280 by 720 view, the boost glow at half brightness
   spans 41 pixels along image X. The reference spans 28.
2. CHECKED Clouds move through the glow toward the tail at
   1.25 m/s. The measured cycle was 1.78 s over 21 frames.
3. CHECKED With 0.255 rad of roll about the car's Y axis,
   the lower and upper trails span 51 and 34 pixels on a left
   lean, 48 and 41 on a right lean. Tilt follows road height
   under the two wings. The jets stay separate.
4. CHECKED A shield adds one blue bubble. The pink ring under
   the car is gone. All 10 checked views matched the installed
   game. Standard and Canyon passed 65 tests each. A full
   second of boost ran at 60 frames per second.

## EuropaPlay — road connections (Dec 17 2026)

1. CHECKED Both ends of 14 Coil pads, four Rift pads and
   two Rift steel decks have 69.2 cm of steel and a 40.8 cm
   cyan lens along road Z. All four plasma layers meet the
   lens. At track Y 323 m on Rift, both corners have 17 lit
   pixels on image Y at X 404 and 877 of 1280 pixels.
2. CHECKED The outdoor ice is at least 6.33 m below the
   centre of the Rift road on local Z. The ice rolls under
   the steel at each cave opening. The start line stays on
   the road. All 65 tests passed on default and Canyon.
   Both drives held 60 frames per second at 1280 by 720.

## EuropaPlay — carving through plasma (Dec 17 2026)

1. CHECKED At 78 m/s and 0.18 rad of roll to the right
   relative to the road, the left wing glow was 37% dimmer
   and the right 12% brighter than before at 1280 by 720.
2. CHECKED Wisps move through the space under the two jets.
   The original frames at rest, in the air, on a steel
   shoulder and on a speed pad matched pixel for pixel.
3. CHECKED At 0, 0.10, 0.18 and 0.34 rad of roll about car Y,
   the wake at the centre added 7, 10, 11 and 14 out of 255
   in average brightness turning right, 7, 9, 11 and 15 left.
   Both colours and turn directions passed. The installed game
   matched 21 views. Standard and Canyon each passed 65 tests.
   Boost ran at 60 frames per second.

## EuropaPlay — wave speed and radial blur (Dec 17 2026)

1. CHECKED The wing and centre waves now travel 2 m towards
   the tail along car Y for every 25 m driven. At 78 m/s
   on Coil they moved at 6.24 m/s, up from 3.12 m/s.
   The boost run measured 10.67 m of wake in 133.32 m.
   Pause held the waves. R reset them. Both configurations
   passed all 72 tests.
2. CHECKED Side blur is zero at rest, half at 39 m/s and
   full at 78 m/s. In a 1280 by 720 pixel image, the outer
   edge samples 0, 90 and 179 pixels along X. Boost reaches
   538 pixels and fades over the last 0.24 s. All 94,080
   pixels in the centre stayed identical during boost.
3. CHECKED Forward arrows doubled 42, 78 and 95 m/s to 84,
   156 and 190 m/s. Coil reached the 632 m fork in 6.825 s.
   Both installed suites passed 71 of 71 checks. The camera
   moved 0.00179 rad on impact after a right turn on boost.
4. CHECKED With a game already open, another instance recording
   live ran at 50 to 55 frames per second on Rift and 23 to 29
   on Coil. Both drives finished with zero rail hits.

## EuropaPlay — deeper road curve (Dec 17 2026)

1. CHECKED From the centre to X 8 m the plasma rises 50%
   more on Z. Coil rises 2.781 m and Rift rises 2.386 m on
   the straight. The landing stays shallow. All 112 Coil
   side jumps cleared the rails at 5 through 190 m/s.
2. CHECKED Cars can leave over low cyan curbs. In motion
   the car crossed X -14 m, landed and settled to 0.481 m
   over the ice on Z without a shock. The wall still rebounds.
3. CHECKED Shoulder grip rises by up to 50% while turning
   and 20% in a drift. At 60 m/s the change in speed on X
   in one step was 0.314 m/s at centre and 0.464 m/s on steel.
4. CHECKED Only plasma gained depth. The original steel
   profile on both sides matched the car's 0.48 m hover
   setting on Z within 0.02 mm after panel relief.
5. CHECKED The sides use the land's shadow and jet light.
   Matching land and centre frames were unchanged by the
   shader edit. Checked Coil and Rift in the installed game.

## EuropaPlay — Q camera views (Dec 17 2026)

1. CHECKED Q cycles from chase to canopy to high and back
   in 0.55 s per press. A held key switches once. A second
   tap in motion reached the same high view in every pixel.
   Pause, restart, car selection and live reload kept the view.
2. CHECKED On level ground at rest the high camera sits
   8.8 m up the car's Z axis and looks down 32 degrees.
   It clears the ice roof and the glass on Coil and Rift.
   Checked both edges, the cavern drop and the vertical dive.
3. CHECKED The top of the glass is 147 pixels above the
   bottom on the image Y axis at 158 km/h in a 1280 by 720
   frame. All 70 tests passed on Coil and on Canyon.

## EuropaPlay — Rift leviathans (Dec 17 2026)

1. CHECKED Pairs swim on staggered loops over seven sections
   of glass. A separate animal still swims under the tube.
   All paths depend on swim time, independent of car position.
2. CHECKED At track Y 1340 m the car stayed parked while
   swim time went from 19.79 s to 24.26 s. Two paused frames
   matched in all 921,600 pixels. Checked eight views with
   a second arrival 61 s later. Both builds passed 72 tests.

## EuropaPlay — Rift surface canyons (Dec 17 2026)

1. CHECKED The summit and ridge cross a U-shaped valley.
   Across 716 sections the bed is 32.5 to 60.0 m under
   the centre on road Z. All 368 corners of the 46 pier
   feet lie at least 1.08 m into the ice on local Z.
   Both shoes follow the bank. At track Y 92 m the car
   and ice both drop 44.66 cm on Z over 1 m on X beyond
   the low curb. The test lap stayed at 59.35 s, zero shocks.
2. CHECKED The outdoor cliffs blend blue-green ice, exposed
   rock and snow with 50 clusters of embedded crystals.
   The ice pattern on the plasma stops at the steel.
   Six 1280 by 720 pixel frames matched the preview exactly.
   The ocean frame at track Y 1065 m was unchanged. Both
   installed configurations passed all 74 checks.

## EuropaPlay — shoulder drift (Dec 17 2026)

1. CHECKED On steel at 0.92 rad/s steering, the hull turns
   an extra 2.4 degrees about its Z axis at 20 m/s and 19.4
   degrees at 78 m/s. Steering eased out in a live turn.
   At 78 m/s the jets moved out 32.5 pixels on image X in
   both directions in 1280 by 720 pixel chase views. The
   centre, straight and cockpit frames matched exactly.
   Checked Coil and Rift. Both suites passed all 75 tests.

## EuropaPlay — white plasma wake (Dec 17 2026)

1. CHECKED Both waves travel 4 m towards the tail along car Y
   per 25 m driven. The drive measured 4.889 m over 30.555 m.
   Paused frames matched exactly and restart reset travel.
2. CHECKED One eighth of the ripple variation moves through
   a smooth white centre. In seven 1280 by 720 frames at
   78 m/s, the extra green at image X 625 to 654 averaged
   40 out of 255 at Y 500 to 549 and 1 at Y 625 to 651.
   Both configurations passed 75 tests.

## EuropaPlay — Rift outdoor plasma (Dec 17 2026)

1. CHECKED Removed the cracked ice from the plasma surface.
   At track Y 3860 m, the canyon floor and piers show through
   the plasma. The ice on the floor keeps its cracks.
   At track Y 342 m and 1065 m, all 921,600 pixels matched
   the original cave and ocean views. Both suites passed
   75 tests. The Rift lap took 59.35 s with zero rail hits.

## EuropaPlay — four-car starting grids (Dec 17 2026)

1. CHECKED The deck spans 16 m across X and 18.99 m along Y
   on Coil, 19.00 m on Rift. Steel depth on Z is 48 cm in
   the centre and 69.2 cm at each lit end. The grid has no
   boost. Both configurations passed 75 tests. The Rift lap
   stayed at 59.35 s with zero rail hits.
2. CHECKED All four brackets fit the player car on each track.
   Front centre stays at X and Y zero. The side bays are
   4.92 m to either side on deck X and 1.62 m back on Y.
   Rear centre is 5.5 m back on Y. Checked each spot
   separately with the car hovering 48 cm above the deck.

## EuropaPlay — Io (Dec 17 2026)

1. CHECKED M switches moons. 1 and 2 select Coil and Rift on
   Europa. Io has Caldera. Each course keeps its lap record.
2. CHECKED Moving arcs and stars in the lava tube and gallery.
3. CHECKED All 25 volcanoes clear the rails by at least 13.1 m
   across world XY. Each vent has a ray-marched plume.
4. CHECKED Moon and Track have separate controls. Returning
   to Europa restores Coil or Rift and keeps the car.
5. CHECKED The car selection shows the actual sky and terrain
   for the chosen track. The summary uses its lap length.
6. CHECKED In the lava tube the glow mask lifted mean red
   from 39 to 123 out of 255 at 3 to 8 pixels from the seams.
7. CHECKED Orange crust and dark rocks with gold highlights.
   In the eastern plain, 132713 of 150000 samples were below
   1 m along world Z. Both edges of the approach are clear.
8. CHECKED On the 3093 m approach to the fork the road
   switches turn direction six times and banks up to 24
   degrees. Caldera's lava tube lap took 111.23 s and its
   rim lap 111.84 s. Both finished with zero rail hits.
9. CHECKED Both configurations passed 79 tests. At 1280 by
   720 pixels the RTX 3060 reported 60 frames per second
   driving from the grid on all three courses. Integrated
   AMD graphics reported 12 on Io and 11 on Coil.

## Orion Europa — Jupiter orbit (Dec 17 2026)

1. CHECKED Jupiter opens Orbit by click or M twice from Europa.
   The 10.60 km circuit sits about 400 km above the clouds.
   Hot reload kept all 13 values checked, including the car,
   camera, lap record and pause. The paused images matched
   at all 1280 by 720 pixels. The switch took 1 ms.
2. CHECKED The first selection renders eight 360° views of
   8192 by 2048 pixels each. The clouds blend over 32 s.
   At all eight changes the mean colour difference over
   1/60 s stayed below 1.2 out of 255 in the cloud image
   from X 10 to 269 pixels and Y 108 to 229 pixels.
3. CHECKED Each 4200 m straight has 18 pads spaced 218 m
   along track Y. The test driver took all 36 in 78.25 s
   with no rail hits and reached 684 km/h. In the game,
   driving over pad 36 dimmed its arrows from 151 to 64 out
   of 255 in the image from X 576 to 703 pixels and Y 362
   to 389 pixels. Jumping over it left it unused.
4. CHECKED One mesh carries 200 blue laser arcs spaced 53 m
   along track Y. The lamp mask controls their glow. Road and
   scenery vertices used 24.79 MB on Orbit and 135.69 MB on
   Coil. At 1280 by 720 pixels the RTX 3060 reported 59 to
   60 frames per second while driving and 56 during capture.
   All 80 game tests passed both normally and with Canyon.
   All eight track tests passed.
5. CHECKED All 200 arches are solid metal rings. Blue lights
   sit 14 cm inside each face along track Y and 18 cm inside
   the inner rim. One mesh of 5,632 triangles serves all 200.
   At the grid the number of bright blue pixels rose from
   7,982 to 13,544 in the image from X 341 to 1099 pixels
   and Y 0 to 278 pixels at 1280 by 720 pixels.
6. CHECKED Each straight has 18 purple pads and each turn has
   four yellow pads. Across track X, 17 are left of centre,
   19 right and eight centred. The largest offset is 4 m.
   Purple triples speed up to 1,026 km/h. Yellow doubles it
   up to 684 km/h. Both last 1.65 s. The test driver took
   all 44 in 47.67 s with zero rail hits. All 82 game tests
   passed normally and with Canyon. All eight track tests passed.
7. CHECKED On AMD, hot reload kept all 15 values checked
   during a boost. The switch took 2 ms. Reloading with the
   same arches kept all 1280 by 720 pixels while paused.
   The RTX 3060 ran at 60 frames per second before the last
   change to the arrow shape. A new Vulkan device then failed
   to start on NVIDIA even in a separate one-queue test.
   AMD drew the final arrows at 18 to 19 frames per second.
8. CHECKED Across a 2048 km square of Jupiter's cloud deck,
   the median peak on Z rose 80 m above the average of its
   four neighbours 2 km away along X and Y, down from 602 m.
   Low, middle and high peaks all rounded off. Fine streaks
   now affect lighting. The tallest sample reached 34.8 km.
9. CHECKED Perlin noise changes the shape of all seven storms
   on X and Y. Across the cloud bands the median shift was
   47 km on X and 45 km on Y. At 1280 by 720 pixels on AMD,
   the largest mean colour change across each of the eight
   transitions was 0.574 out of 255 over 1/60 s in the sky
   from X 10 to 269 pixels and Y 108 to 229 pixels. Four
   captures repeated a frame at first. All 24 times matched
   on retry. Reload kept 15 race values. All 85 tests passed.
10. CHECKED Each neon strip spans 1.02 m across the ring face
    in its XZ plane and 0.88 m inside the rim along track Y.
    At track Y 10,382 m the bright blue band grew from 7 to
    25 pixels along image Y. Peak brightness rose from 183 to
    237 out of 255 at X 596 to 613 pixels in a 1280 by 720
    pixel image. Smoothing the outer glow reduced the steps
    along image X at the yellow edge from 5.3 to 1.3 pixels.
11. CHECKED Orbit has 100 rings 106 m apart along track Y.
    At 1,026 km/h a ring passes every 0.37 s. The test driver
    crossed all 44 pads in 47.67 s with no rail hits.
12. CHECKED The 50 blue and 50 yellow rings alternate across
    the finish. Under blue and yellow the car's left wing
    averaged 158 and 211 out of 255 in red at image X 560 to
    595 pixels and Y 460 to 477 pixels. The RTX 3060 showed
    56 to 57 frames per second while driving. Reload kept
    all 15 race values. All 85 game tests passed normally
    and with Canyon. All eight track tests passed.
13. CHECKED Blue and yellow rings fade in as the camera
    closes from 505 to 285 m from each ring's centre in
    world XYZ. That takes 0.77 s on track Y at 1,026 km/h
    on a straight. The first pattern showed dots.
    Mixing only with sky hid part of a rail. Distant rings
    now blend over the scene with the same setting as pads.
    In a 1280 by 720 pixel view, at X 636 to 643 and Y 292 to
    294 pixels, the old entry dropped up to 91 out of 255 in
    brightness in one frame. The new entry dropped at most 1
    over 4.75 m. Both nearby strips matched the old pixels.
    Reload kept 15 race values. Both runs passed 85 tests.
    The clip ran for 314 frames at 60 frames per second.

## Caldera — hairpin hops (Dec 17 2026)

1. CHECKED Six breaks span 22 to 30 m along track Y on Io.
   Space cleared all six on both routes with zero rail hits.
   36 jumps landed and 54 misses retried 86 m before the lip.
   The slow jump and retry took 2.33 s. The first test stopped
   at 2 s and kept the Io selection for the next test. Both
   checks pass with the full wait and isolated test state.
   At 235 km/h the game showed the car above the lava. Without
   Space it sank and returned with the lap clock running.
2. CHECKED The orange crust fades up the hills. At track Y
   266 m the median change in red across one vertical pixel at
   the base fell from 142 to 2 out of 255 in a 1280 by 720 view.
3. CHECKED Io's 25 volcanoes have rounded spurs and 2,600
   smaller outcrops. Neighbouring height steps on world Z
   varied by 0.56% of plume height, down from 3.41%. At track
   Y 6100 m the central face darkened from 87 to 30 out of
   255. The brightest side highlights still reached 194.
4. CHECKED At the fork after jump six, the steepest drop over
   the last 24 m along track Y fell from 9.5 to 5.7 cm per
   metre. The test laps took 112.14 s through the lava tube
   and 112.82 s around the rim.
5. CHECKED All 85 tests passed on both game configurations
   and all eight layout tests passed. The NVIDIA preview
   could not create a Vulkan device. Checked the views in
   a separate 1280 by 720 game on AMD at 16 frames per second
   during capture. The plume now meets the rock at jump one.

## Caldera — volcanic plumes (Dec 17 2026)

1. DONE All 25 vents send up orange gas that cools into grey
   ash with blue edges. For each 100 m downwind the cloud
   travels 96 m along negative world X and 28 m along
   negative world Y. The vents and rocks stay in place.
2. CHECKED At track Y 7,020 m in the 1280 by 720 view the cloud
   grew from 105 to 198 pixels along screen X. Its outside
   9 pixels averaged red 85, green 90 and blue 121 out of 255.
3. CHECKED Paused shots taken too soon were duplicates. After
   waiting for the new frame, all four times from 3.75 to
   115.75 seconds showed different clouds. With the game running,
   the cloud moved over a stationary car at track Y 7,165 m.
4. CHECKED All 85 game tests passed in each configuration.
   The AMD preview first read 8 frames per second during capture.
   With fewer samples in empty sky it ran at 12 to 14 frames per
   second in close view and 18 to 22 in chase view.

## Caldera — lightning and red plasma (Dec 17 2026)

1. DONE Each vent has its own sequence of lightning bolts.
   A second pulse can light the same branches within 0.19 s.
2. DONE Only Caldera uses crimson plasma. The track centre
   at 30 m along track Y changed from RGB 57, 47, 95 to
   102, 15, 44 out of 255. The lava and rail colours stayed.
3. CHECKED The shader first called seed before its declaration.
   Moving the call into the fragment fixed the compile error.
   At track Y 6,100 m the 4.667 s strike lit the same branches
   again at 4.827 s. At 5.165 s the sky matched the old image.
4. CHECKED The cloud and plasma shaders passed Vulkan checks.
   Both game configurations passed all 85 tests. In 178,500
   pixels sampled away from the car, the largest channel change
   was 0 on Coil and Rift and 2 out of 255 on Orbit.
   The separate Orbit ring change was outside this sample.

## Firewing — Blender companion to Rosewing (Dec 17 2026)

1. DONE Rounded red body, small grille, paired headlights
   and smoked canopy at Rosewing's scale.
2. DONE Red rear arch, four jets, four short light bars,
   rear louvers, panel seams and recessed vents.
3. DONE Fit all 44 flight deck and 26 seat objects from Rosewing
   inside the new shell. Keep the rounded rear outline.
4. CHECKED Firewing/Firewing.blend reopens with eight cameras.
   All 70 cockpit objects match Rosewing. The assembly moved
   50.1 cm rearward along Blender Y without scaling.
5. The first body had a round nose. Across 446 rows of the 449 by
   581 pixel reference, its mean absolute difference in body
   width along image X was 3.1 pixels. Step 10 changed that nose.
6. DONE Fit two rectangular headlights in each front panel.
   The surrounds slope 6 degrees from horizontal in the front view.
7. CHECKED The red arch spans ten slats. The three straight rear
   views at 960 by 640 pixels each show zero pixels of glass.
8. CHECKED Each side wraps flush around its pair of jets. In a
   grid of 5,355 rays along Blender X through each former notch,
   misses dropped from 1,596 to zero. The shell has 20 panel
   objects, 146 hex sockets and 16 catches.
9. CHECKED The angled panes of the front glass have straight
   upper and lower edges. Both follow the headlights at 27.4
   degrees from Blender X in the top view.
10. CHECKED The new straight nose edges follow the same angle.
    At 31 points on one side, the largest difference along
    Blender Y from a straight line was 0.29 mm.
11. CHECKED All ten rear slats sit below the glass. Along
    Blender Z the glass peaks at 212 cm, the highest slat at
    202.9 cm and the backing at 203.8 cm. Both headrests have
    at least 35.5 cm of space above them. The arch stays up.

## EuropaShape — Blender shape review (Dec 17 2026)

1. CHECKED The flip is part of the deck. The leading gap was
   up to 11.3 cm on Blender Z and is closed at all 141 samples.
   The centre rises 6.5 cm on Z. One slat path runs underneath.
2. CHECKED Keep the original nose. All 50,566 vertices in the
   front half match the saved shape on Blender X, Y and Z.
3. CHECKED Both swept headlights show in the front view. One red
   light spans 2.78 m along Blender X in the edge of the flip.
   The file opens on the form. The slats remain a guide.

## Europa GT — finished Blender model (Dec 17 2026)

1. CHECKED On Profiles.png the headlight housings now begin at
   image X 148 px. The rounded inner edges moved from 1.37 m
   apart to 1.55 m apart on Blender X.
2. CHECKED The new car has red body panels, titanium side blades,
   intake vanes and smoked glass. The 70 cockpit and seat objects
   are local copies. Both headrests clear the glass by at least
   16.8 cm on Blender Z.
3. CHECKED Two turbines flank 16 slats on one curve beneath the
   flip. One strip lights its trailing edge. All 141 samples of
   the deck are continuous.
4. CHECKED EuropaShape/EuropaGT.blend reopens with nine cameras,
   the original drawing and no linked files. All 524 exterior
   meshes passed the self-intersection test. The Rosewing file
   has the same SHA-256 hash as before.
