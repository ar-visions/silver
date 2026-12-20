Never make or keep secret plans. Tell the user what you will do before acting. Save project memory only when the user explicitly asks.
# earth_terrain

## Super clusters — the design (the user's, Dec 10 2026)

- Past the trees' reach the same placement and field drawing goes
  on with the cluster bakes (clusters/<region>/<nn>) in place of
  single trees: one bake a cell, never a second routine.
- Going out into space each level doubles the cell and draws the
  same bakes bigger: representatives, not real size, so detail
  shows from orbit (the user's picture: dense lit crowns, a cartoon).
- Lit by the sun on the bakes' own normals, the ground's colour
  through them. No average colour, no flat top picture (tops.rgba
  is gone, at the user's word).
- A cluster is at most 16 plants (Library.ag).
- DONE (Dec 10) all on the GPU, nothing placed by the CPU
  (Clusters.ag): every current bake a species (the plants' own
  FieldMarch), loaded once; each frame, before any drawing (a
  compute pass mid-frame begins it again), each drawn ground
  tile's cells (its posts split 1-8 ways: a cell ~8 px, less the
  more sideways it is seen) get a root from the tile's heights and
  the cluster map (count, scan, scatter passes); each species
  draws its roots by an indirect draw (trinity Pipeline.indirect).
  Order: far first by 1,024 distance bands, each split four by the
  cell's grid place (neighbours never share one: no flicker, no
  sort). Depth written, no air. 600 km: ~180k roots, 62-76 fps.
- DONE, measured hidden (Dec 10, his: alpha blending, drawn back
  to front, no getting around it) every species in ONE draw: their
  60 bakes laid into one shared picture (8 x 8 bakes, 16384 px a
  side, colour normal extra), each root naming its species, each
  species' own numbers (plant, field size, box, autumn, its place
  in the picture) a root's room at the roots' start (FieldMarch
  many; off for every other user). One order for all: 16,384
  distance steps far first, each split four by the cell's grid
  place; no depth written. One size for every look: the largest
  look's square just past its cell (no look magnified past
  another). Each cluster stands up its own ground's up, on its
  slope. Its look seeded by its cell (FieldMarch chance), never
  its place from the eye (that re-rolled every look every eye
  move: the jitter). 600 km: 184k roots, still flicker 87 px,
  small steps ~300-550 px changed, 91-98 fps.
  OPEN: the near plants seed from their ring's place too.
- OPEN (Dec 10, his: more grassland; most of the USA is 100%
  trees) every look in the library is woody (great_plains: juniper,
  boxelder, chokecherry) and the cluster map gives every land cell
  its nearest look: no grass, crop or open ground anywhere. Needs
  grass looks from each region's grasses, and the map choosing
  woody, grass or crop by a land cover map, not Blue Marble alone.
- OPEN (Dec 10, his) realistic rivers on land: today only the
  seabed knows river mouths.
- OPEN (Dec 10, his) a realistic ocean, beach front and coastal
  effects. His picture, the look to reach: ~/Pictures/Screenshots/
  Screenshot from 2026-12-08 23-34-39.png (from above, a forested
  coast at dusk): the shallows bright turquoise over sand, deepening
  to dark blue off the shelf; white surf in broken lines along the
  shore and round the river's mouth; rivers bright, braided, lit by
  the sky; clouds with their shadows on the land; towns' lights.
  Same order as named: grassland, rivers, ocean and coast.
- WRITTEN, not built (Dec 10, his: 4x as dense far, and it
  changes to sparse on a debounce; no visible shuffling of the
  landscape at all) cells sat on the loading ground tiles: a
  tile's split swapped its whole grid in one frame, cells shrank
  to 0.3 seen sideways. Now each cell has a place on its face
  (level, column, row: any tile's the same), its point found down
  kept children to level 22, its size by its distance alone; a
  cell past its size shows only while it keeps a coarser cell's
  point, the rest fading out over the level (alpha as its birth).
- WRITTEN, not built (Dec 10, his: trees in the water) a cluster
  fades out unless the ground under its four edges is land.
- LIVE LIST (Dec 10, his, in his order; "write all of these down
  now and do them all"; "very unpolished in general"):
  1. WRITTEN, not built: no shuffling, one density near and far
     (above).
  2. WRITTEN, not built: no trees in the water (above).
  3. OPEN a coastal shelf: real depth under every sea (ETOPO 2022
     15 arc-second bathymetry, NOAA, public domain, under the
     packs' sea posts, which Copernicus leaves at 0), so the
     shallows read over the shelf and fall off it to deep blue.
  4. OPEN realistic depth under the water: the bottom's colour
     through the water by its depth (sand turquoise in the
     shallows, green-blue over the shelf, dark blue deep), the
     waterline soft over metres to kilometres by the view, never a
     hard land / sea edge with nothing between.
  5. OPEN rivers on land (HydroRIVERS, its licence checked first),
     bright, lit by the sky, widening to their mouths.
  6. OPEN the ocean surface and beach: surf in broken white lines
     along the shore and round river mouths, wet sand, the sea's
     glint and sky by Fresnel; his picture above.
  7. OPEN grassland (above): grass and crop looks, the map by a
     land cover map.
  4b. BUILT, not seen (Dec 11, his: the coast a sawtooth from
     600 km, the sea one colour) outside the 5 m square each post
     is land (+1023) or sea (-1024) alone, so the waterline fell
     at post midpoints and every coast effect saw no distance.
     LandLit shore_d: the posts' land and sea softened over a post
     plus a fractal shore fixed in world metres (each wavelength's
     noise the same at every level); a shelf under it (1.2 m in
     100 by perlin bars, the real depth past it) written as the
     bottom's depth; sand, reef and weed patches by perlin.
     clouds: clearer water (absorption 0.42 0.075 0.04 a metre:
     turquoise over sand to ~10 m), a broken surf line kept from
     orbit (its share of the pixel).
     Then (his shots: the ocean all white; then a sawtooth and a
     white band at the coast): the open sea had a 0.5 m shelf (the
     coast's distance is known half a post out only: past it the
     real depth now; the shore's wander only where land and sea
     meet); a post's own coast only at 256 m posts or finer (the
     1 km coast pack steps land to sea on coarser posts: the
     sawtooth); the clouds' sea, a 6,371 km sphere, sits 10-40 m
     off the WGS84 ground 200 km out, so its measured depth read
     0 over the shelf (all surf): the shelf's depth now rides the
     pixel's alpha (12 + 100 x sqrt(depth / 60 m), of 255; 1-7
     stay the bay's shelter), read by clouds and Compose. Not seen.
     Then (his shot: near land all grey, no trees): inland the
     shore distance was half a post (metres near), so all land
     read as coast (gravel, wet): all land or all sea round it is
     1023 m now. And the clusters stopped 4 km from the eye for the
     single plants, which exist only in the measured square: out of
     it (LandGround.eye_sq) the clusters run to the eye. Not seen.
  8. OPEN polish: each of these seen from 600 km, 50 km, 3 km,
     still and moving, against his picture, before it is called
     done.

## earth_terrain plants on flora's field system — live list (Dec 3 2026)

his: the terrain draws its plants with the system bluejoint uses
(marched Gaussians near, baked projection at most distances; far
out the bake's mips average, a voxel look without cubes). All flora
plants join, without overlap; each plant has its own way of choosing
where it grows (gone through one by one with him).
1. DONE bluejoint's field renderer moved into flora (March.ag:
   FieldMap, FieldMarch; Bins.ag: FieldBins; Light.ag: FieldLight);
   bluejoint keeps its viewer (BluejointField). Checked hidden: the
   bluejoint field draws as before (40,000 plants, 60 fps).
1b. DONE (Dec 3) the land cover: NLCD 2016 Alaska (USGS, 30 m)
   over the square at 25 m, earth_terrain/Cover.ag (export func
   land_cover, his run) into land/cover-2.u8 (8192 x 8192 classes,
   row 0 north). MRLC's coverage service keeps NLCD's own ~30.3 m
   grid whatever is asked: each piece placed by its own GeoTIFF
   georeferencing. Checked: his screenshot spot shrub (52), 4 km
   round it shrub 45%, deciduous 38%, mixed 8% (the hand samples'
   45 / 38 / 8); 95.7% of 100 m WMS samples have their class among
   their 16 cells. land/cover.u8 (the first, misplaced) unread.
1c. IN PROGRESS the spot's plants from taxonomic data (shrub 52
   and deciduous 41 there): new module woody/ (WoodyPlant on
   flora's Plant; book woody.agi by export func woody_book: USDA
   PLANTS' traits (mature height, stems, crown shape, porosity,
   foliage colour, texture) over defaults, then each one's own
   Wikipedia words (height, bark, leaf outline, size, teeth,
   catkins; sentences about catkins, flowers, sprouts skipped)).
   Read: Sitka alder 7.5 m, multi-stem, ovate 5.5 x 4 cm; feltleaf
   willow 9 m, multi-stem vase, 11 cm leaves; paper birch 20 m,
   white bark with lenticels, ovate toothed; quaking aspen 19.8 m,
   round crown, round 5 cm toothed leaves, whitish bark with scars.
   Grown: stems or a trunk, alternate branching to 4 orders (3 a
   shrub's), leaves in pairs on the twigs, catkins on alder and
   birch. Seen hidden (`silver woody --species <ident>`): alder
   110k Gaussians, willow 153k, birch 344k, aspen 612k. NEXT: each
   through flora's field (march and bake) in the bluejoint viewer;
   then each plant's selector reads the cover.
2. OPEN a plant's habitat: each species a selector over the
   ground (height, slope, facing, distance from the water,
   shelter, sky openness, the ground table's rows, perlin); one
   plant a spot, the strongest selector there (no overlap).
3. OPEN the roots on the terrain: placed per tile cell round the
   eye, on the curved ground (each root's place and up from the
   tile's 3 x 3 frame), heights from the posts.
4. OPEN the march and bake on the curved ground in earth_terrain's
   render, with its log depth (the ground hides plants, plants hide
   the ground), the terrain's sun and fog.
5. OPEN every species baked once into the share (grass book,
   meadow book, pine), one atlas, the shader picking by species.
6. OPEN far plants: the bake's mips averaging, no cubes, out to
   where a plant is under a pixel.

## Plants for all of North America — live list (Dec 5 2026)

his: vegetation and trees across North America, every step done by
building the app alone (no command run by hand). His picks: NALCMS
2020 land cover (30 m, Canada, the US, Mexico); species per region
from data, grown as woody grows them; species first, placement after.
1. DONE the regions (the CEC's 15 level I ecoregions) and their
   plants: earth_terrain/Regions.ag, export func land_regions. A box
   inside each region; its seed plant records commonest first (GBIF;
   one under 1/500 of the commonest's count ends the list); each kept
   by growth habit (USDA PLANTS: tree and shrub both a tree from 8 m
   mature height; a shrub never also a herb or vine; else the first
   sentence of its Wikipedia article) and native status (USDA, where
   the box lies: L48, CAN, AK; never also introduced there; Mexico's
   boxes from GBIF alone); 4 trees, 3 shrubs, 4 grasses a region,
   600 species looked at most; regions.agi. First run 108 min, the
   cached rerun about 12. Arctic Cordillera has no tree (right).
   silver: an export's once-stamp hashes the file it is written in
   (aether export_source_hash), not the module's main file: an edit
   of Regions.ag reran it. Every module's exports run once more.
2. DONE (Dec 6) conifers from data: earth_terrain/Conifers.ag,
   export func land_conifers (also run at the end of land_regions):
   each region pick of Pinaceae, Cupressaceae or Taxaceae (21) into
   pine's ConiferKind (pine/Book.ag), conifers.agi in earth_terrain's
   share. Its genus's habits where its data are silent (Pinus:
   bundles, rounded crown, bare trunk by its height; Larix: spur
   tufts, shed; Juniperus, Thuja and the cypresses: scales); USDA's
   traits (crown shape, foliage colour and porosity, mature height:
   typical is 40-70% of it); then its article's first sentence of
   each (height, needle length and arrangement, bundle count, scales
   (an adult's), deciduous said of itself, crown words, drooping or
   upturned branches, bark colour). pine's PineTree gained form
   (single, bundles, spur tufts, scale sprays), needle, clear, dome
   (a round crown as wide as it is deep), bark colour; a spruce with
   none set is drawn as before. `silver pine --species <ident>`
   shows one. Seen alone: ponderosa, Douglas fir, white and red
   cedar, tamarack, Utah and alligator juniper, black spruce,
   pinyon, white and Arizona pine, redwood. grass book_fetch waits
   and backs off (Wikipedia's 429), with a named User-Agent.
   OPEN flora: PlantView drops the right half of the picture (tree
   and ground) for a tree of 3.6 M soft Gaussians (a 48 m ponderosa
   at level 0); 3.1 M draws whole. Not found.
3. DONE (Dec 6) broadleaf trees and shrubs: earth_terrain/Broadleaf.ag,
   export func land_broadleaf (also run by land_regions): the 55
   broadleaf picks (cacti, ocotillo, palms, agaves and red mangrove
   left to item 5) read by woody's own readers into broadleaf.agi
   (WoodyKind); typical height 40-70% of USDA's; a shrub under 2 m a
   clump. woody's text reader gained: compound leaves (leaflet count,
   bipinnate as 9), lobes (palmate fanned, else along the midrib),
   evergreen, scale leaves, leaves from 2 mm, crown words, red bark,
   and the first bark colour said wins (by its place in the
   sentence; inner bark, teas and dyes skipped). woody's grower:
   compound and lobed leaves, a small plant's steps, gaps, branch
   lengths and thinnest wood scale with it (under 6 m), rounded
   crowns wider (0.4 of the height: Alaska's aspen too).
   `silver woody --species <ident>` finds broadleaf.agi's. Seen
   alone: red maple, bur oak, gumbo limbo, madrone, creosote, big
   sagebrush, bog blueberry, salal. Mexico's eight with no USDA
   record and little text keep woody's defaults (5 m tree, 1.5 m
   shrub). The Alaska four read as before.
   OPEN, his call: an export re-runs only when its own file changes;
   a change in an imported reader (woody's) does not re-run the book
   (forced here by `silver --export --build earth_terrain`).
4. OPEN grasses: the grass book per region.
5. OPEN desert and tropical forms woody and pine cannot grow (cacti,
   yuccas and agaves, palms): growers of their own.
6. OPEN each species seen alone in flora's viewer.
7. OPEN placement: NALCMS fetched and baked at the build, the
   regions' map, every region's plants by its cover classes.
8. BUILT, seen hidden (Dec 9: each tile picks its closest baked
   cluster, loaded by region) earth_terrain/Eco.ag, run at the end
   of `--library`: the CEC level I ecoregions (EPA's shapefile,
   drawn at 0.05 degrees: land/ecoregions.u8), every cluster's top
   view cut to its square at 128 px (land/tops.rgba, tops.sq), and
   each cell's closest cluster of its region by Blue Marble's cover
   and green (land/clusters.u16). The ground reads a post's slot
   (canopy_c) and tiles that cluster's picture at its square,
   filtered inside its tile. Seen from 600 km and 3 km over Oregon.
   OPEN: the near Gaussians of a cluster (only its picture now);
   the posts' mixing reads as a fine mottle.

## Coast look, to find (Dec 3 2026)

7. LATER (Dec 3, his: "the one i like") an Aleutian-style coast:
   treeless green slopes (grass, moss) over dark columnar basalt
   sea cliffs, a waterfall onto a cobble beach, kelp beyond (his
   screenshot, ~/Pictures/Screenshots 2026-12-03 01-45-20). Not in
   the Anchorage-Seward square (NLCD 2016 there: no moss or lichen
   class at 100 m; grassland and sedge under half a percent). Its
   place to be found; then a second square baked there, or the
   look as the target for plants and ground.
