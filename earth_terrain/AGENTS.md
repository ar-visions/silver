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
- OPEN (Dec 10): the ring places 7,632 clusters at 600 km and the
  field draw puts no pixel on screen; cause not found.
- OPEN: a cluster's height is the globe's (ground_at), not the
  drawn mesh's; its up is the eye's, not the ground's there.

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
