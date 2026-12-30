/**
 * @copyright 2026-present Brian Cairl
 *
 * @file tileset.cpp
 */

// C++ Standard Library
#include <algorithm>
#include <array>

// LVL
#include "lvl/level/tileset.hpp"

namespace lvl::level
{

Extents slice_grid(const SliceParams& p, int image_width, int image_height)
{
  if (p.tile_width <= 0 or p.tile_height <= 0 or image_width <= 0 or image_height <= 0)
  {
    return Extents{0, 0};
  }
  const auto fit = [](int size, int margin, int tile, int spacing) {
    const int usable = size - margin;
    return (usable < tile) ? 0 : 1 + (usable - tile) / (tile + spacing);
  };
  int columns = fit(image_width, p.margin_x, p.tile_width, p.spacing_x);
  int rows = fit(image_height, p.margin_y, p.tile_height, p.spacing_y);
  if (p.columns > 0)
  {
    columns = std::min(columns, p.columns);
  }
  if (p.rows > 0)
  {
    rows = std::min(rows, p.rows);
  }
  // Tile indices are 16 bits
  while (columns * rows > 0xFFFF and rows > 0)
  {
    --rows;
  }
  return Extents{columns, rows};
}

TileRect tile_rect(const SliceParams& p, int image_width, int image_height, TileIndex index)
{
  const Extents grid = slice_grid(p, image_width, image_height);
  if (grid.width == 0)
  {
    return TileRect{};
  }
  const int col = static_cast<int>(index) % grid.width;
  const int row = static_cast<int>(index) / grid.width;
  return TileRect{
    p.margin_x + col * (p.tile_width + p.spacing_x),
    p.margin_y + row * (p.tile_height + p.spacing_y),
    p.tile_width,
    p.tile_height};
}

void reslice(TileSet& tileset)
{
  const Extents grid = slice_grid(tileset.slice, tileset.image_width, tileset.image_height);
  tileset.tiles.resize(grid.count());
  const auto count = static_cast<TileIndex>(grid.count());
  std::erase_if(tileset.properties, [count](const TileProperty& p) { return p.tile >= count; });
  std::erase_if(
    tileset.seasonal, [count](const SeasonalVariant& v) { return v.tile >= count or v.alternate >= count; });
  // A cycle with a frame the atlas no longer has would stutter on a tile that is not there, which
  // is worse than the still it was before, so the whole entry goes rather than the one frame
  std::erase_if(tileset.animations, [count](const TileAnimation& a) {
    if (a.tile >= count)
    {
      return true;
    }
    for (std::size_t i = 0; i < a.count; ++i)
    {
      if (a.frames[i] >= count)
      {
        return true;
      }
    }
    return false;
  });
  // A group keeps its shape across a re-slice: a cell naming a tile the atlas no longer has becomes
  // a hole, rather than the whole group going away. Re-slicing is how a tile size is corrected, and
  // the correction usually brings the tiles back
  for (TileIndex& cell : tileset.group_cells)
  {
    cell = (cell >= count) ? kNoTileIndex : cell;
  }
  // The same for a tile's split-out ground part and its mask, which are indices into this same tileset
  for (TileInfo& info : tileset.tiles)
  {
    info.beneath_tile = (info.beneath_tile >= count) ? kNoTileIndex : info.beneath_tile;
    info.accumulation_mask = (info.accumulation_mask >= count) ? kNoTileIndex : info.accumulation_mask;
  }
}

GroupId find_group(const TileSet& tileset, std::string_view name)
{
  for (std::size_t i = 0; i < tileset.groups.size(); ++i)
  {
    if (tileset.groups[i].name == name)
    {
      return static_cast<GroupId>(i);
    }
  }
  return kNoGroup;
}

const TileIndex* group_cells_of(const TileSet& tileset, const TileGroup& group)
{
  const std::size_t count = group.size.count();
  if (count == 0 or group.first + count > tileset.group_cells.size())
  {
    return nullptr;
  }
  return tileset.group_cells.data() + group.first;
}

TileIndex group_cell(const TileSet& tileset, const TileGroup& group, int x, int y)
{
  const TileIndex* cells = group_cells_of(tileset, group);
  if (cells == nullptr or !group.size.contains(x, y))
  {
    return kNoTileIndex;
  }
  return cells[group.size.index(x, y)];
}

GroupId set_group(TileSet& tileset, std::string_view name, Extents size, const TileIndex* cells)
{
  if (
    name.empty() or cells == nullptr or size.width <= 0 or size.height <= 0 or size.width > kMaxGroupExtent or
    size.height > kMaxGroupExtent)
  {
    return kNoGroup;
  }
  const auto tiles = static_cast<TileIndex>(std::min<std::size_t>(tileset.tiles.size(), kNoTileIndex));
  const std::size_t count = size.count();
  const bool any = std::any_of(cells, cells + count, [tiles](TileIndex t) { return t < tiles; });
  if (!any)
  {
    return kNoGroup;
  }
  // Replacing a group of the same name removes it first, so a footprint that changed size does not
  // leave its old cells stranded in the table. Where it was filed is kept, since re-taking a group
  // from the palette changes its tiles and not where it belongs
  Name folder;
  if (const GroupId existing = find_group(tileset, name); existing != kNoGroup)
  {
    folder = tileset.groups[existing].folder;
    remove_group(tileset, existing);
  }
  if (tileset.groups.size() >= kNoGroup)
  {
    return kNoGroup;
  }
  TileGroup group;
  group.name = name;
  group.folder = folder;
  group.size = size;
  group.first = static_cast<std::uint32_t>(tileset.group_cells.size());
  for (std::size_t i = 0; i < count; ++i)
  {
    tileset.group_cells.push_back((cells[i] < tiles) ? cells[i] : kNoTileIndex);
  }
  tileset.groups.push_back(group);
  return static_cast<GroupId>(tileset.groups.size() - 1);
}

std::size_t validate_groups(TileSet& tileset)
{
  const auto tiles = static_cast<TileIndex>(std::min<std::size_t>(tileset.tiles.size(), kNoTileIndex));
  for (TileIndex& cell : tileset.group_cells)
  {
    cell = (cell >= tiles) ? kNoTileIndex : cell;
  }
  // The table is always written packed and in the order the groups are listed, so anything else is
  // a file that cannot say which cells belong to which group -- and a group reading another's cells
  // is worse than a tileset with no groups, so the lot goes
  std::size_t next = 0;
  bool packed = true;
  for (const TileGroup& group : tileset.groups)
  {
    const std::size_t count = group.size.count();
    packed = packed and count > 0 and group.size.width <= kMaxGroupExtent and group.size.height <= kMaxGroupExtent and
      group.first == next;
    next += count;
  }
  if (packed and next == tileset.group_cells.size())
  {
    return 0;
  }
  const std::size_t dropped = tileset.groups.size();
  tileset.groups.clear();
  tileset.group_cells.clear();
  return dropped;
}

void remove_group(TileSet& tileset, GroupId index)
{
  if (index >= tileset.groups.size())
  {
    return;
  }
  const TileGroup group = tileset.groups[index];
  const std::size_t count = group.size.count();
  const std::size_t first = group.first;
  const std::size_t last = std::min(first + count, tileset.group_cells.size());
  tileset.group_cells.erase(
    tileset.group_cells.begin() + static_cast<std::ptrdiff_t>(std::min(first, tileset.group_cells.size())),
    tileset.group_cells.begin() + static_cast<std::ptrdiff_t>(last));
  tileset.groups.erase(tileset.groups.begin() + static_cast<std::ptrdiff_t>(index));
  const auto removed = static_cast<std::uint32_t>(last - std::min(first, last));
  for (TileGroup& g : tileset.groups)
  {
    g.first -= (g.first > first) ? removed : 0;
  }
}

namespace
{

std::string_view trimmed(std::string_view s)
{
  while (!s.empty() and s.front() == ' ')
  {
    s.remove_prefix(1);
  }
  while (!s.empty() and s.back() == ' ')
  {
    s.remove_suffix(1);
  }
  return s;
}

/// The last '/'-separated segment of a tidy folder
std::string_view last_segment(std::string_view folder)
{
  const std::size_t slash = folder.rfind('/');
  return (slash == std::string_view::npos) ? folder : folder.substr(slash + 1);
}

}  // namespace

Name normalize_folder(std::string_view folder)
{
  // Built in a buffer of the input's own size, which a tidied folder never outgrows
  std::array<char, Name::kMaxLength + 1> out{};
  std::size_t length = 0;
  std::size_t at = 0;
  while (at <= folder.size())
  {
    const std::size_t slash = std::min(folder.find('/', at), folder.size());
    const std::string_view segment = trimmed(folder.substr(at, slash - at));
    const std::size_t need = segment.size() + ((length > 0) ? 1 : 0);
    if (!segment.empty() and length + need <= Name::kMaxLength)
    {
      if (length > 0)
      {
        out[length++] = '/';
      }
      std::copy(segment.begin(), segment.end(), out.begin() + static_cast<std::ptrdiff_t>(length));
      length += segment.size();
    }
    at = slash + 1;
  }
  return Name{std::string_view{out.data(), length}};
}

bool in_folder(std::string_view folder, std::string_view ancestor)
{
  if (ancestor.empty())
  {
    return true;
  }
  return folder.size() >= ancestor.size() and folder.substr(0, ancestor.size()) == ancestor and
    (folder.size() == ancestor.size() or folder[ancestor.size()] == '/');
}

bool file_group(TileSet& tileset, const GroupId index, std::string_view folder)
{
  if (index >= tileset.groups.size())
  {
    return false;
  }
  tileset.groups[index].folder = normalize_folder(folder);
  return true;
}

Status move_group_folder(TileSet& tileset, std::string_view from_, std::string_view into_, std::size_t* moved)
{
  if (moved != nullptr)
  {
    *moved = 0;
  }
  const Name from = normalize_folder(from_);
  const Name into = normalize_folder(into_);
  if (from.empty())
  {
    return Status::error("the top level is not a folder that can be moved");
  }
  if (in_folder(into.view(), from.view()))
  {
    return Status::error("a folder cannot be moved into itself");
  }
  // "nature/trees/oaks" moved with "nature/trees" into "props" is "props/trees/oaks": what goes is
  // the moved folder's own name and everything after it
  const std::string_view keep = last_segment(from.view());
  const std::size_t parent = from.size() - keep.size();
  const auto destination = [&](std::string_view folder, Name& out) {
    const std::string_view rest = folder.substr(parent);
    const std::string_view head = into.view();
    const std::size_t length = head.size() + (head.empty() ? 0 : 1) + rest.size();
    if (length > Name::kMaxLength)
    {
      return false;
    }
    std::array<char, Name::kMaxLength + 1> buffer{};
    auto end = std::copy(head.begin(), head.end(), buffer.begin());
    if (!head.empty())
    {
      *end++ = '/';
    }
    std::copy(rest.begin(), rest.end(), end);
    out = Name{std::string_view{buffer.data(), length}};
    return true;
  };
  // Every new folder is worked out before any is written, so a refusal moves nothing
  Name scratch;
  for (const TileGroup& group : tileset.groups)
  {
    if (in_folder(group.folder.view(), from.view()) and !destination(group.folder.view(), scratch))
    {
      return Status::error(
        "moving folder '%s' would make a folder name longer than %zu characters",
        from.c_str(),
        static_cast<std::size_t>(Name::kMaxLength));
    }
  }
  std::size_t count = 0;
  for (TileGroup& group : tileset.groups)
  {
    if (in_folder(group.folder.view(), from.view()))
    {
      destination(group.folder.view(), scratch);
      group.folder = scratch;
      ++count;
    }
  }
  if (moved != nullptr)
  {
    *moved = count;
  }
  return Status::okay();
}

void apply_group_baselines(TileSet& tileset, const GroupId index)
{
  if (index >= tileset.groups.size())
  {
    return;
  }
  const TileGroup& group = tileset.groups[index];
  const auto rows = static_cast<std::size_t>(group.size.height);
  const auto columns = static_cast<std::size_t>(group.size.width);
  const auto tile_height = tileset.slice.tile_height;
  for (std::size_t row = 0; row < rows; ++row)
  {
    // How far below THIS row the group's bottom row ends, which is where the thing it draws
    // meets the ground
    const auto below = static_cast<std::int16_t>((rows - 1 - row) * static_cast<std::size_t>(tile_height));
    for (std::size_t column = 0; column < columns; ++column)
    {
      const std::size_t cell = group.first + row * columns + column;
      if (cell >= tileset.group_cells.size())
      {
        continue;
      }
      const TileIndex tile = tileset.group_cells[cell];
      // A hole is not one of the group's tiles, so it gets no say
      if (tile == kNoTileIndex or tile >= tileset.tiles.size())
      {
        continue;
      }
      tileset.tiles[tile].y_sort_offset = below;
    }
  }
}

namespace
{

const SeasonalVariant* find_variant(const TileSet& tileset, TileIndex tile, std::string_view season)
{
  for (const auto& v : tileset.seasonal)
  {
    if (v.tile == tile and v.season == season)
    {
      return &v;
    }
  }
  return nullptr;
}

}  // namespace

TileIndex seasonal_tile(const TileSet& tileset, TileIndex tile, std::string_view season)
{
  const auto* v = find_variant(tileset, tile, season);
  return (v == nullptr) ? tile : v->alternate;
}

const TileAnimation* find_animation(const TileSet& tileset, const TileIndex tile)
{
  for (const TileAnimation& a : tileset.animations)
  {
    if (a.tile == tile)
    {
      return &a;
    }
  }
  return nullptr;
}

const TileAnimation* find_animation_with_frame(const TileSet& tileset, const TileIndex tile)
{
  // The keyed one first, so a tile that is frame 0 of its own cycle and a later frame of another
  // answers with its own -- the one a cell holding it is drawn through
  if (const auto* own = find_animation(tileset, tile); own != nullptr)
  {
    return own;
  }
  for (const TileAnimation& a : tileset.animations)
  {
    for (std::size_t i = 0; i < a.count; ++i)
    {
      if (a.frames[i] == tile)
      {
        return &a;
      }
    }
  }
  return nullptr;
}

TileIndex animation_frame(const TileSet& tileset, const TileIndex tile, const std::size_t frame)
{
  const auto* a = find_animation(tileset, tile);
  // A tile with no cycle is itself at every frame, so a caller can ask for every cell of a layer
  // without first asking whether this one animates
  if (a == nullptr or a->count < 2)
  {
    return tile;
  }
  return a->frames[frame % a->count];
}

void set_animation(TileSet& tileset, const TileIndex* frames, const std::size_t count)
{
  if (frames == nullptr or count == 0)
  {
    return;
  }
  // Frame 0 is the tile as painted: it is what the level's cells hold, so it is also what the
  // cycle is found by. Fewer than two frames is a still, and a still is the absence of an entry
  // rather than an entry saying nothing -- otherwise every lookup pays for rows that do nothing.
  const TileIndex tile = frames[0];
  remove_animation(tileset, tile);
  if (count < 2)
  {
    return;
  }
  TileAnimation added;
  added.tile = tile;
  added.count = static_cast<std::uint8_t>(std::min(count, kMaxAnimationFrames));
  for (std::size_t i = 0; i < added.count; ++i)
  {
    added.frames[i] = frames[i];
  }
  tileset.animations.push_back(added);
}

namespace
{

/// True where some OTHER cycle is keyed on <code>tile</code>
bool keyed_elsewhere(const TileSet& tileset, const std::size_t index, const TileIndex tile)
{
  for (std::size_t i = 0; i < tileset.animations.size(); ++i)
  {
    if (i != index and tileset.animations[i].tile == tile)
    {
      return true;
    }
  }
  return false;
}

}  // namespace

bool move_animation_frame(TileSet& tileset, const std::size_t index, const std::size_t from, const std::size_t to)
{
  if (index >= tileset.animations.size())
  {
    return false;
  }
  TileAnimation& a = tileset.animations[index];
  if (from >= a.count or to >= a.count or from == to)
  {
    return false;
  }
  // Moving a frame into first place re-keys the cycle, since frame 0 is what the cells hold and
  // what it is found by. Two cycles keyed on one tile is a coin toss over which a cell runs, so
  // the move is refused rather than making one.
  const TileIndex moved = a.frames[from];
  const TileIndex new_first = (to == 0) ? moved : ((from == 0) ? a.frames[1] : a.frames[0]);
  if (new_first != a.tile and keyed_elsewhere(tileset, index, new_first))
  {
    return false;
  }
  if (from < to)
  {
    std::rotate(a.frames.begin() + from, a.frames.begin() + from + 1, a.frames.begin() + to + 1);
  }
  else
  {
    std::rotate(a.frames.begin() + to, a.frames.begin() + from, a.frames.begin() + from + 1);
  }
  a.tile = a.frames[0];
  return true;
}

bool insert_animation_frame(TileSet& tileset, const std::size_t index, const std::size_t at, const TileIndex frame)
{
  if (index >= tileset.animations.size())
  {
    return false;
  }
  TileAnimation& a = tileset.animations[index];
  if (a.count >= kMaxAnimationFrames)
  {
    return false;
  }
  const std::size_t where = std::min(at, static_cast<std::size_t>(a.count));
  if (where == 0 and frame != a.tile and keyed_elsewhere(tileset, index, frame))
  {
    return false;
  }
  for (std::size_t i = a.count; i > where; --i)
  {
    a.frames[i] = a.frames[i - 1];
  }
  a.frames[where] = frame;
  ++a.count;
  a.tile = a.frames[0];
  return true;
}

void erase_animation_frame(TileSet& tileset, const std::size_t index, const std::size_t at)
{
  if (index >= tileset.animations.size())
  {
    return;
  }
  TileAnimation& a = tileset.animations[index];
  if (at >= a.count)
  {
    return;
  }
  // Down to one frame is a still, and a still is the absence of an entry rather than one saying
  // nothing -- the same rule set_animation keeps
  if (a.count <= 2)
  {
    tileset.animations.erase(tileset.animations.begin() + static_cast<std::ptrdiff_t>(index));
    return;
  }
  for (std::size_t i = at; i + 1 < a.count; ++i)
  {
    a.frames[i] = a.frames[i + 1];
  }
  --a.count;
  a.frames[a.count] = 0;
  a.tile = a.frames[0];
}

void remove_animation(TileSet& tileset, const TileIndex tile)
{
  std::erase_if(tileset.animations, [tile](const TileAnimation& a) { return a.tile == tile; });
}

MaterialId seasonal_material(const TileSet& tileset, TileIndex tile, std::string_view season)
{
  const MaterialId base = (tile < tileset.tiles.size()) ? tileset.tiles[tile].material : kNoMaterial;
  const auto* v = find_variant(tileset, tile, season);
  return (v == nullptr or v->material == kNoMaterial) ? base : v->material;
}

void resolve_season(const TileSet& tileset, std::string_view season, memory::Vector<TileIndex>& out)
{
  out.resize(tileset.tiles.size());
  for (std::size_t i = 0; i < out.size(); ++i)
  {
    out[i] = static_cast<TileIndex>(i);
  }
  for (const auto& v : tileset.seasonal)
  {
    if (v.season == season and v.tile < out.size())
    {
      out[v.tile] = v.alternate;
    }
  }
}

void set_seasonal_variant(TileSet& tileset, const SeasonalVariant& variant)
{
  std::erase_if(tileset.seasonal, [&variant](const SeasonalVariant& v) {
    return v.tile == variant.tile and v.season == variant.season;
  });
  if (variant.alternate != variant.tile or variant.material != kNoMaterial)
  {
    tileset.seasonal.push_back(variant);
  }
}

const Name* find_property(const TileSet& tileset, TileIndex tile, std::string_view key)
{
  for (const auto& p : tileset.properties)
  {
    if (p.tile == tile and p.key == key)
    {
      return &p.value;
    }
  }
  return nullptr;
}

void set_property(TileSet& tileset, TileIndex tile, std::string_view key, std::string_view value)
{
  for (auto& p : tileset.properties)
  {
    if (p.tile == tile and p.key == key)
    {
      p.value.assign(value);
      return;
    }
  }
  tileset.properties.push_back(TileProperty{.tile = tile, .key = Name{key}, .value = Name{value}});
}

void remove_property(TileSet& tileset, TileIndex tile, std::string_view key)
{
  std::erase_if(tileset.properties, [tile, key](const TileProperty& p) { return p.tile == tile and p.key == key; });
}

std::size_t apply_edit(TileSet& tileset, const TileEdit& edit, const TileIndex* tiles, std::size_t count)
{
  std::size_t edited = 0;
  for (std::size_t i = 0; i < count; ++i)
  {
    const TileIndex tile = tiles[i];
    if (tile >= tileset.tiles.size())
    {
      continue;
    }
    TileInfo& info = tileset.tiles[tile];
    info.semantic = edit.set_semantic ? edit.semantic : info.semantic;
    info.material = edit.set_material ? edit.material : info.material;
    info.collision = edit.set_collision ? edit.collision : info.collision;
    info.hidden = edit.set_hidden ? edit.hidden : info.hidden;
    info.scatter_weight = edit.set_scatter_weight ? edit.scatter_weight : info.scatter_weight;
    info.beneath = edit.set_beneath ? edit.beneath : info.beneath;
    info.beneath_tile = edit.set_beneath_tile ? edit.beneath_tile : info.beneath_tile;
    info.accumulation_mask = edit.set_accumulation_mask ? edit.accumulation_mask : info.accumulation_mask;
    if (edit.set_property and !edit.property_key.empty())
    {
      set_property(tileset, tile, edit.property_key.view(), edit.property_value.view());
    }
    if (edit.clear_property and !edit.property_key.empty())
    {
      remove_property(tileset, tile, edit.property_key.view());
    }
    ++edited;
  }
  return edited;
}

bool load(json::Reader& r, const Json& j, SliceParams& p)
{
  r.object(j, "slice");
  r.get(j, "tile_width", p.tile_width);
  r.get(j, "tile_height", p.tile_height);
  r.get_optional(j, "margin_x", p.margin_x);
  r.get_optional(j, "margin_y", p.margin_y);
  r.get_optional(j, "spacing_x", p.spacing_x);
  r.get_optional(j, "spacing_y", p.spacing_y);
  r.get_optional(j, "columns", p.columns);
  r.get_optional(j, "rows", p.rows);
  if (r.ok() and (p.tile_width <= 0 or p.tile_height <= 0))
  {
    return r.fail("tile size must be positive");
  }
  return r.ok();
}

void save(Json& j, const SliceParams& p)
{
  j = Json::object();
  json::write(j, "tile_width", p.tile_width);
  json::write(j, "tile_height", p.tile_height);
  json::write(j, "margin_x", p.margin_x);
  json::write(j, "margin_y", p.margin_y);
  json::write(j, "spacing_x", p.spacing_x);
  json::write(j, "spacing_y", p.spacing_y);
  json::write(j, "columns", p.columns);
  json::write(j, "rows", p.rows);
}

}  // namespace lvl::level
