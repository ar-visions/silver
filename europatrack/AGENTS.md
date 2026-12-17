# Orion Europa track (Dec 15 2026)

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
89. DONE The plasma shader curls a sheet over the wings.
    The crest fades from 4 cm to 1.08 m above hover along Z.
    Checked both slide directions, both course edges and a
    526 m drive along track Y at 60 frames per second, with
    no shocks. At 4.48 m above the road along Z all 921,600
    pixels matched the original 1280 by 720 pixel jump view.
    The first shader compile failed during a live reload.
    Using the local Perlin function fixed it. A hidden reload
    kept 69 saved values and the same race readings. All 55
    tests passed on Coil and all 55 passed on Canyon.
