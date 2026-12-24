# RGNV triangle visibility in EuropaPlay

Run `./europatrack/update-tracks` from the Silver root for the complete
update. It builds the tool, checks all thirteen courses and installs the
three visibility files used by EuropaPlay.

Each file has 64 regions total along track Y in metres. Both routes use
the same regions before the split and after the merge. The two paths
have their own regions between those points. Coil and Caldera have
separate main and reflected views. Rift has one view.

EuropaPlay checks the three files under `europaplay/rgnv` on Coil,
Caldera and Rift. If a file is missing or incompatible, it checks the
app cache with the same criteria. Mac builds write their files to
`~/Library/Caches/silver-europaplay`. Earthrise, Moon Hopper, Mars,
Tharsis, Pluto, Orbit, Breach, Undertow, Classic and Canyon have
no RGNV files. The generator and game use Vulkan. On the Linux
host `europa`, both require NVIDIA.

The generator needs a discrete or integrated GPU with Vulkan 1.2,
graphics and compute on the same queue, and 256 threads per group.
It prints the selected GPU and exits if no suitable hardware is found.
On macOS it looks for Silver's MoltenVK driver under
`install/etc/vulkan/icd.d` unless you already selected a Vulkan driver.
The command is the same on Linux and macOS.

## Check one course separately

Build EuropaPlay first. From the Silver root, use the build directory
for `visibility`, `visibility-shaders.hpp` and `europa-native.o`.
The script uses Python 3, Trinity's shader compiler, a C compiler
and a C++20 compiler. It links EuropaPlay, Trinity, Au, the Vulkan
loader, zlib and Zstandard. It opens no window.

```sh
export SILVER_ROOT="$PWD"
mkdir -p install/build/europa-tracks
cd install/build/europa-tracks
sh "$SILVER_ROOT/europatrack/pvs/build-visibility.sh"
./visibility --geometry Breach
./visibility --geometry Undertow
./visibility --geometry Earthrise
./visibility --geometry "Moon Hopper"
./visibility --geometry Mars
./visibility --geometry Tharsis
./visibility --geometry Pluto
./visibility Coil Coil.rgnv 3072 5 3 check
./visibility Coil Coil.rgnv 3072 5 3 reload
```

`--geometry` accepts any of the thirteen courses and needs no graphics
device. It uses installed guides and Mars parts by default. During an update,
`EUROPA_ASSETS` points the checker at the new files in
`install/build/europa-tracks` until the batch passes.
The tool uses the installed module's `tracks/Palettes.txt` and
`.seg` files. Merge the desired edits before running the update.

The game expects a 3072 by 1728 pixel bake with five positions
along track Y per region and three cameras per position. These sit
at 0 m and 18 m to either side along local track X. Reflections
use 832 by 468 pixels. The tool defaults to a smaller experimental
sweep if the three arguments are omitted. Both the game and the
tool verify the settings. Rebuild the files after changing the
geometry, triangle order, camera sweep or material opacity.

The default command writes and reads the file and compares every
decoded triangle ID. `check` also redraws the sample views and six
independent views per region. `reload` reads the saved file and tests
six other poses per region including backward and sideways views.
Each test compares the final triangle ID and depth of every pixel to
the original tile draw. Independent views use 3072 by 1728 pixels
and 832 by 468 pixels for reflections.

## What is in the lists

The tool links the game’s track builders and follows its tile order.
The main view covers the solid walls or Rift terrain, banks, metal
frames and ground where present. Reflections omit the ground.
Caldera's reflected lava blends with colors already drawn. Only the
banks and metal frames can hide other faces in that reflection. The
wall still draws in the original order. The moving Leviathan, racers,
pickups, sky, glass and effects stay out.
The camera poses approximate the driving cameras using the track
functions. Material colors and live frame rates are outside this test.

The ID image stores the original triangle number plus one in a 32-bit
integer. Zero means empty. Only the nearest triangle at each pixel
survives. Each region and camera pass has its own set of bits. Multiple
samples of the same triangle set the same bit. The sorted list keeps
one entry per selected triangle. No vertex positions are copied into
the file.

The file is a Zstandard frame with a checksum. Its decompressed
header starts with `RGNV` and four zero bytes. The little-endian
version 1 header in `rgnv.hpp` identifies the track, mesh, sweep
settings and every branch interval. Then come the lists in region
order, main first. The first integer gives the triangle count. Each
following integer gives the gap from the next expected ID in its high
bits and the run length minus one in its low two bits. A low value of
three adds one more integer for the length beyond four. Integers use
seven bits per byte, least significant first, with the high bit set
when more bytes follow. The reader expands one list at a time.

## In the game

The current distance along track Y and route select one of the 64
regions. The baked list supplies depth from the actual camera at the
current render size. The GPU tests triangles in the original tiles
against the farthest depth in each 4 by 4 pixel block. It keeps
uncertain triangles. The resulting index list preserves draw order.
Vulkan reads the draw counts directly from the same buffer. The
actual materials, lighting and reflection resolution stay unchanged.

The game uses the original tiles when a file is missing or stale,
when the device cannot run the shaders or when the selected tiles
exceed the available working space. The showroom uses the original
view. During a race, use the Trinity socket commands `set rgnv false`
and `set rgnv true` at the same camera to compare. Read `get rgnv_region`
and `get rgnv_mirror` for the active regions from 0 to 63. A value of
-1 means the pass is absent or using the original tiles.

## Offline verification

The test draws the baked triangle depths from the current camera.
It checks the other triangles in the original camera tiles against the
farthest depth in each 4 by 4 pixel block. It keeps uncertain triangles
and compacts the original indices on the GPU in draw order. For the
shortest final draw it renders these candidates to an ID image, keeps
only the triangles that won pixels, then redraws them. Each of those
triangles owns at least one pixel of the reference image.

When GPU timestamps are available, the tool reports two elapsed times.
The first ends when the
depth-checked indices are ready. The second includes the ID image and
the final compaction. Both exclude the CPU work, buffer uploads,
reference draw, final shading and validation. They measure the cost of
selecting triangles, and do not establish a speedup in the game.

The source uses the local Silver native layout. The C bridge uses Au's
own header and the reader checks class field offsets at startup.
The build disables fused multiply-add contraction so a different CPU
target cannot silently shift a region boundary in the same build.
Rebake when the mesh, triangle order or sweep changes.
