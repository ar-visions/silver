Never make or keep secret plans. Tell the user what you will do before acting. Save project memory only when the user explicitly asks.
# Birdsong

Birdsong records and identifies birds with Perch v2. Record
keeps saved takes and their results. Explore browses photos
and plays calls. The top tabs, search, filters, and body text
use the tool font.

## Explore order

- Use the saved latitude and longitude in degrees and the
  current week to put likely nearby birds first.
- The user sets the location in Explore. Save it locally and
  reuse it when the app opens again.
- BirdNET Geomodel v4.0 runs locally. Its scores estimate
  which species are likely present for that place and week.
- Keep all 11,201 eBird species searchable. Location changes
  the Explore order only. Record keeps its global coverage.

## Shared media

- Build export writes the searchable catalogue and photos
  under `install/share/silver-birdsong`. Each species photo
  goes in `bird-photos/<species-code>/` with its source,
  photographer credit, and license.
- Look up species in batches and download available photos
  from Wikimedia Commons. Reuse photos already on disk and
  retry failed downloads on later exports. Allow one photo
  export at a time. GBIF was dropped as a photo source after
  it rate-limited the full export.
- GBIF and optional Xeno-canto provide recordings. Show
  only calls labelled male or female by the source.

## Checked on Dec 6, 2026

- The native module build passed. The app socket test saved a
  location, showed nearby birds first, and found ostriches
  through search.
- The model gave different rankings for Phoenix in summer
  and winter, and a different winter ranking for London.
- The native test verified playback and the male and female
  filters. Phone behavior and full photo coverage are open.
