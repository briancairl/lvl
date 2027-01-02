/**
 * @copyright 2026-present Brian Cairl
 *
 * @file build.hpp
 */
#pragma once

namespace lvl
{

/**
 * @brief Editor version, written into every file so loaders can migrate old ones
 *
 * 0.5 is the version regions came in: a level carries rectangular regions, each with a biome name,
 * reverb/delay parameters and any number of ambient tracks, which is what the game reads to decide
 * what a place is and what it sounds like. In binary they are appended after the layer headers
 * rather than beside the other objects, because the block is positional and putting them where they
 * belong by kind would move every byte after them -- so a 0.4 file simply has none.
 *
 * 0.28 has the cells of a project's levels, and of their sectors, in binary files that the JSON links to
 * (core/grid_blob.hpp) where it had them as arrays. Those still read, layer by layer, and a level handed to
 * somebody on its own still has them. An older editor knows nothing of links, and would say of such a level that it
 * has no data: that it refuses a newer file is what has it say why.
 *
 * 0.27 lets the ground be cut out of sprites as it is out of tiles: a frame group of a sheet may say where on the
 * atlas its ground is, in an optional "beneath" key. Sheets are only ever JSON, so no level file and no binary block
 * changed. The version is what keeps an older editor, which would write a sheet back without that key and so leave
 * its sprites with no ground, from opening such a project.
 *
 * 0.26 lets what an animation set plays be something else in one season or another: an optional "seasons" key of
 * the set's own file, left out where none differs. Sets are only ever JSON, so no level file and no binary block
 * changed. The version is what keeps an older editor, which would write a set back without that key, from opening
 * such a project.
 *
 * 0.25 says what snow does: a weather effect whether it is any, and a season how warm it is as that on the ground
 * melts. The effects are in the manifest alone, as an optional "snow" key there that is left out where it is none. One
 * in an older file has no way to say, and is taken for it if it is called something with "snow" in it. A season's is
 * appended to it in binary and a "thaw_above" key in JSON, and an older file's have the default, which is what the
 * game had for all of them.
 *
 * 0.24 gives a portal the place whoever comes out of it is put, as a way off its middle, and the door that has
 * to be open for it to be gone into. They are the last fields of a portal's binary record, and an
 * "arrival_offset" and a "door" in JSON that are left out where it is the middle and where there is none, which
 * is what every older file's portals have.
 *
 * 0.23 gives a material the rest of the sounds that gft has by material: doors, bows, swords and running out
 * of breath. In binary they follow the five of 0.21, so an older file has those and leaves the others to the
 * game; in JSON they are more keys of the same "audio" object.
 *
 * 0.22 gives a weather effect a sound: an audio file played for as long as it falls, and how loud. It is in the
 * manifest alone, as the effects are, under an optional "sound_track" key. No level file and no binary block
 * changed. The version is what keeps an older editor, which would write the manifest back without that key,
 * from opening such a project.
 *
 * 0.21 gives a material its sounds: what it sounds like to run into it, to stop on it and to walk and run
 * over it, each an audio file with a volume, a pitch and whether it loops. They are appended to the material
 * in binary, so a 0.20 file's materials have none and leave it to the game, as they did; in JSON they are an
 * optional "audio" key.
 *
 * 0.20 lets a tile name a mask for the snow that lies on it: another tile of its tileset, as light as the
 * snow there is deep. It is appended to the tile block in binary, so a 0.19 file's tiles have none and
 * keep all of it, as they did; in JSON it is an optional "accumulation_mask" key.
 *
 * 0.19 lets a level say how much water the game's weather starts with: three kinds of layer, one for what
 * is in the air, one for what lies on the ground and one for what has soaked into it. A layer's kind is a
 * name in JSON and a number in binary, and these are the next three, so no file changed that has none of
 * them. The version is what keeps an older editor from opening one that does. A sectored export has them
 * just before its heightmap.
 *
 * 0.18 is the version game objects could be scattered in: a scatter profile's entries may name one of
 * the project's game objects instead of a tile group, and say whether the copies are set off the grid.
 * In binary both are appended, so a 0.17 profile places tile groups and nothing else, as it did. An
 * object may also be filed in a "group", which is a key of its own in a JSON file and nothing to the game.
 *
 * 0.17 is the version game objects came in: the characters, items, statics and lights of a project's
 * levels, authored here and written to one file in gft's own shape, which the manifest names under
 * an optional "objects" key. No level file and no binary block changed. The version is what keeps an
 * older editor, which would write the manifest back without that key, from opening such a project.
 *
 * 0.16 lets a level say how coarse a grid the game simulates its weather on, in map cells to a
 * weather cell. It is appended to the level's settings in binary, so an older file's level leaves it
 * to the game, as it always did; in JSON it is an optional "weather_cell" key. 0.15 is not here: it
 * was taken by a branch that was still open, and files written by that build have to stay readable.
 *
 * 0.15 lets a project export its levels in sectors, for a game that keeps only the part of a world
 * around the player in memory. No level file and no binary block changed: the manifest gains an
 * optional "sector_size", and an optional "sectors" per level naming its export. The version is what
 * keeps an older editor, which would save a level and leave its export describing the one before,
 * from opening such a project.
 *
 * 0.14 lets a scatter profile hold its objects to one height level: every cell of a placement must
 * be on that terrace of a level layer, so trees go on the plateau and not down the cliff. The test is
 * appended to the profile's settings, which are positional in binary, so a 0.13 profile simply has
 * none -- which is what it had. In JSON it is an optional "level" key, omitted while the test is off.
 *
 * 0.13 lets a region's weather change with the season: beside the pattern it follows all year, it
 * carries a row per season that wants a different one, so "rain all year, arctic in winter" is two
 * patterns reused rather than a third holding both their tiers. A row is its own entity referencing
 * its region, exactly as an ambient track is, and beats the region's own field for the season it
 * names -- the rule a pattern's own tiers already keep. In JSON the rows are nested under the
 * region beside its tracks and omitted entirely where no season differs; in binary they are
 * appended after the 0.5 object block, so a 0.12 file's regions have none, which is what they had.
 *
 * 0.12 gives a region full-screen weather: the project carries named WeatherEffects (a sprite
 * sequence tiled across the view, drifting, at an opacity and a rate) and WeatherPatterns (per
 * season, the `rain_shed` tiers that say which effects draw and what standing in them does), and a
 * region names the pattern it follows. The pattern name is appended to the region's binary record,
 * which is positional, so a 0.11 file's regions all read as having no weather -- which they had.
 * The effects and patterns themselves are the manifest's, so no level file carries them.
 *
 * 0.11 is the version sprites came in: a project carries sprite sheets (named frame sequences cut
 * out of an atlas) and animation sets (which sequence an object plays for each thing it does).
 * Both are written in gft's own file shapes rather than lvl's, so what is authored here is what
 * the game loads with nothing in between -- which is also why neither has a binary counterpart and
 * why no binary block changed: a 0.10 file simply has no sprites, and the manifest's "sprites" and
 * "animations" keys are absent from one written before now.
 *
 * 0.10 gives a tile a cycle of frames (level::TileAnimation, in the tileset beside the seasonal
 * variants) and a tile layer a rate to run them at (Layer::animation_fps): waves on water, flowers
 * in wind. Both are appended -- the frames to the tileset block, the rate to the layer header --
 * so a 0.9 file's tiles have no cycles and its layers read as still, which is what they were.
 *
 * 0.9 lets a tile name the ground part cut out of it: the pale skirt a tree stands on, drawn in
 * the same sixteen pixels as the leaves above it, split into a tile of its own that a game draws
 * beneath its objects at the same cell. The split appends rows to the atlas, which preserves every
 * existing tile index, so no level naming those tiles has to be rewritten. It is appended to the
 * tile block in binary, so a 0.8 file's tiles all read as having nothing split out of them.
 *
 * 0.8 lets a tile say it is drawn BENEATH the game's objects whatever its layer says, for the
 * parts of an object that lie flat on the ground -- the skirt around a tree's base, a doorstep --
 * which a character should walk over rather than be hidden by. It is appended to the tile block in
 * binary, so a 0.7 file's tiles all read as false, which is what they were.
 *
 * 0.7 gives a tile a y_sort_offset: how far below its own bottom edge the thing it draws meets
 * the ground, so the rows of one multi-cell object share a baseline and sort as one thing. It is
 * appended to the tile block in binary, so a 0.6 file's tiles all read as 0 -- their own bottom
 * edge, which is what they were sorted by.
 *
 * 0.6 gives a layer a z_sorted flag: whether a game drawing this level should draw that layer
 * among its objects by depth rather than flat underneath them. It is appended to the layer header
 * in binary, so a 0.5 file's layers are all flat, which is what they were.
 *
 * 0.4 files a tile group under a folder, so a tileset's groups can be picked through as a tree. The
 * folder is appended to each group in binary, so a 0.3 file's groups are all at the top level.
 *
 * 0.3 is the version tile groups came in: a tileset carries named groups of tiles that the editor
 * stamps as one thing. In binary they are appended to the tileset block, so a 0.1 or 0.2 file
 * simply has none -- which the loaders tell from the version in the header (binary::Version).
 *
 * 0.2 is the version projects came in. A level file now says whether it carries the catalogs,
 * seasons, tilesets and rules its cells reference (level::LevelScope) or leaves them to its
 * project's manifest, so a 0.2 level can be one a 0.1 build would read as having no tilesets at
 * all. The loaders refuse a file written by a newer editor, which is what keeps that from
 * happening quietly. Every 0.1 file still loads: it carries them, as they all did.
 */
inline constexpr int kVersionMajor = 0;
inline constexpr int kVersionMinor = 28;
inline constexpr int kVersionPatch = 0;

/// Packed version number: <code>major * 10000 + minor * 100 + patch</code>
inline constexpr int kVersion = kVersionMajor * 10000 + kVersionMinor * 100 + kVersionPatch;

#if defined(__EMSCRIPTEN__)
inline constexpr bool kIsWeb = true;
#else
inline constexpr bool kIsWeb = false;
#endif  // defined(__EMSCRIPTEN__)

#if defined(NDEBUG)
inline constexpr bool kIsDebug = false;
#else
inline constexpr bool kIsDebug = true;
#endif  // defined(NDEBUG)

}  // namespace lvl
