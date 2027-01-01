/**
 * @copyright 2026-present Brian Cairl
 *
 * @file game_objects.cpp
 *
 * The characters, items, trees, doors and lights of the project's levels: placing, drawing and picking
 * them. The window that lists them is game_object_list.cpp, and the fields of one game_object_fields.cpp.
 *
 * They are the project's and each is assigned to a level (see level/game_object.hpp). What is placed is
 * drawn on the map as the game first draws it -- the first frame of the sequence it stands still in -- by
 * the same lookups the game makes, so a placement can be judged here rather than by running the game.
 *
 * There may be thousands in a level, and all of this runs every frame: what an object looks like is
 * worked out once a frame for all that look alike (<code>look_of</code>), and what is out of view is left
 * out before anything is sorted or drawn.
 */

// C++ Standard Library
#include <algorithm>
#include <cmath>
#include <cstdint>

// Dear ImGui
#include <imgui.h>
#include <imgui_internal.h>

// LVL
#include "internal.hpp"
#include "lvl/core/logging.hpp"
#include "lvl/level/accumulation.hpp"
#include "lvl/project/game_objects.hpp"
#include "lvl/project/paths.hpp"

namespace lvl::editor
{
namespace
{

using namespace level;

/// Reads an image a project names into the jobs arena
Status load_image(App& app, const Path& path, image::Image& out)
{
  Path absolute;
  const Status s = project::resolve(app.project->root.view(), path.view(), absolute);
  return s.ok ? image::load(absolute.c_str(), app.memory.jobs, out) : s;
}

/// The texture of an atlas, or of the snow on it if there is a mask, uploaded once; nullptr while it cannot be
const Texture* cached_texture(App& app, const Path& atlas, const Path& mask)
{
  SpriteTexture* free_slot = nullptr;
  for (SpriteTexture& slot : app.sprite_textures)
  {
    if (slot.atlas == atlas and slot.mask == mask)
    {
      return slot.texture.valid() and !slot.failed ? &slot.texture : nullptr;
    }
    if (free_slot == nullptr and slot.atlas.empty())
    {
      free_slot = &slot;
    }
  }
  // The decode borrows the jobs arena, which a running job has carved up; the next idle frame does it
  if (free_slot == nullptr or atlas.empty() or busy(app))
  {
    return nullptr;
  }
  free_slot->atlas = atlas;
  free_slot->mask = mask;
  free_slot->failed = true;
  const Path& named = mask.empty() ? atlas : mask;
  memory::Scope scope{app.memory.jobs};
  image::Image image;
  Status status = load_image(app, atlas, image);
  if (status.ok and !mask.empty())
  {
    image::Image kept;
    status = load_image(app, mask, kept);
    if (status.ok and (kept.width != image.width or kept.height != image.height))
    {
      status = Status::error("it is not as big as the atlas it is the mask for");
    }
    if (status.ok)
    {
      std::transform(
        image.pixels,
        image.pixels + image.size(),
        kept.pixels,
        image.pixels,
        [](const image::Rgba& art, const image::Rgba& m) { return accumulation_pixel(accumulation_on(art, m)); });
    }
  }
  if (status.ok)
  {
    upload(free_slot->texture, image);
    free_slot->failed = false;
  }
  else
  {
    LVL_LOG_WARN() << "Sprite atlas '" << named.c_str() << "': " << status.message.c_str();
  }
  return free_slot->failed ? nullptr : &free_slot->texture;
}

/// What of a frame stands on the ground, from its middle: its collision box, or all of it where that is empty
GroundBox ground_of(const SpriteFrame& frame)
{
  // The box is from the frame's corner in the file and from its middle in the game, which does not scale it
  const PixelRect& box = frame.aabb.empty() ? frame.rect : frame.aabb;
  return GroundBox{
    static_cast<float>((frame.aabb.empty() ? 0 : box.x) - frame.rect.w / 2),
    static_cast<float>((frame.aabb.empty() ? 0 : box.y) - frame.rect.h / 2),
    static_cast<float>(box.w),
    static_cast<float>(box.h)};
}

/// Works out what <code>look_of</code> keeps
void find_look(App& app, const GameObject& object, ObjectLook& out)
{
  const project::Project& pr = *app.project;
  out.well_formed = known_type(object.kind, object.type.view()) and
    (object.animations.empty() or object.animations.view().find('/') != std::string_view::npos or
     project::find_animation_set(pr, object.animations.view()) != project::kNoAnimationSet);
  const project::RestSprite rest = project::rest_sprite(pr, object, view_season(app));
  if (!rest.found())
  {
    return;
  }
  const SpriteSheet& sheet = pr.sprites[rest.sequence.sheet];
  SpriteFrame frame;
  if (!sequence_frame(sheet, sheet.sequences[rest.sequence.sequence], 0, frame) or frame.rect.empty())
  {
    return;
  }
  out.sized = true;
  out.half = ImVec2{
    static_cast<float>(frame.rect.w) * 0.5F * rest.entry.frame_scaling,
    static_cast<float>(frame.rect.h) * 0.5F * rest.entry.frame_scaling};
  out.offset = ImVec2{frame.offset.x * rest.entry.frame_scaling, frame.offset.y * rest.entry.frame_scaling};
  // The ground is what it stands on all year: what is scattered around it is there in every season, and is not to
  // depend on the one being looked at
  SpriteFrame standing = frame;
  if (const project::RestSprite all_year = project::rest_sprite(pr, object); all_year.found())
  {
    const SpriteSheet& of = pr.sprites[all_year.sequence.sheet];
    if (SpriteFrame first;
        sequence_frame(of, of.sequences[all_year.sequence.sequence], 0, first) and !first.rect.empty())
    {
      standing = first;
    }
  }
  out.ground = ground_of(standing);
  out.texture = sprite_texture(app, sheet.atlas);
  if (out.texture == nullptr)
  {
    return;
  }
  // The game lies snow on nothing that moves
  if (app.view.snow and object.kind == GameObjectKind::kStatic)
  {
    out.snow = sprite_snow_texture(app, sheet.atlas, sheet.accumulation_mask);
  }
  const int w = out.texture->width;
  const int h = out.texture->height;
  texture_corners(frame.rect, frame.flip_x, frame.flip_y, w, h, out.uv0, out.uv1);
  out.has_beneath = !frame.beneath.empty();
  texture_corners(frame.beneath, frame.flip_x, frame.flip_y, w, h, out.beneath0, out.beneath1);
  // gft's tint is 0xRRGGBBAA, and ImGui's has its channels the other way round
  const std::uint32_t t = rest.entry.frame_tint;
  out.tint = IM_COL32((t >> 24) & 0xFFU, (t >> 16) & 0xFFU, (t >> 8) & 0xFFU, t & 0xFFU);
}

/// Half the size of what an object is drawn as, in world pixels
ImVec2 half_extent(const App& app, const GameObject& object, const ObjectLook& look)
{
  if (look.sized)
  {
    return look.half;
  }
  const Settings& s = app.level->settings;
  const float shrink = (object.kind == GameObjectKind::kLight) ? 0.35F : 0.5F;
  return ImVec2{static_cast<float>(s.cell_width) * shrink, static_cast<float>(s.cell_height) * shrink};
}

/// Where on the screen an object's sprite is drawn
struct SpriteQuad
{
  SpriteQuad(const GameObject& object, const ObjectLook& look, ImVec2 half, ImVec2 center, ImVec2 scale)
  {
    // Rotated about its middle, as the game does, which is wherever its frame is offset to
    const ImVec2 middle{center.x + look.offset.x * scale.x, center.y + look.offset.y * scale.y};
    const ImVec2 reach{half.x * scale.x, half.y * scale.y};
    const float c = std::cos(object.angle);
    const float s = std::sin(object.angle);
    const auto corner = [&](float x, float y) {
      return ImVec2{middle.x + x * reach.x * c - y * reach.y * s, middle.y + x * reach.x * s + y * reach.y * c};
    };
    p = {corner(-1, -1), corner(1, -1), corner(1, 1), corner(-1, 1)};
  }

  void draw(ImDrawList* to, const Texture& texture, ImVec2 uv0, ImVec2 uv1, ImU32 tint, float alpha) const
  {
    const auto a = static_cast<ImU32>(static_cast<float>(tint >> IM_COL32_A_SHIFT) * alpha);
    to->AddImageQuad(
      texture_id(texture),
      p[0],
      p[1],
      p[2],
      p[3],
      uv0,
      ImVec2{uv1.x, uv0.y},
      uv1,
      ImVec2{uv0.x, uv1.y},
      (tint & ~IM_COL32_A_MASK) | (a << IM_COL32_A_SHIFT));
  }

  std::array<ImVec2, 4> p;
};

/// Stands <code>object</code> in the open level at a point in cells, under a name of its own, and selects it
std::size_t stand(App& app, GameObject object, float cell_x, float cell_y)
{
  project::Project& pr = *app.project;
  const std::string_view base = !object.name.empty() ? object.name.view()
    : !object.animations.empty()                     ? project::stem(object.animations.view())
                                                     : std::string_view{};
  object.name = project::unique_game_object_name(
    pr,
    object.kind,
    !base.empty()                             ? base
      : object.kind == GameObjectKind::kLight ? std::string_view{"light"}
                                              : object_type_name(object.type.view()).view());
  object.level = open_level_name(app);
  object.x = cell_x * static_cast<float>(app.level->settings.cell_width);
  object.y = cell_y * static_cast<float>(app.level->settings.cell_height);
  const std::size_t index = project::add_game_object(pr, object);
  if (index == kNoGameObject)
  {
    report_full(app);
    return index;
  }
  select_game_object(app, index);
  app.project_modified = true;
  return index;
}

}  // namespace

void texture_corners(const PixelRect& rect, bool flip_x, bool flip_y, int width, int height, ImVec2& uv0, ImVec2& uv1)
{
  const float w = static_cast<float>(width);
  const float h = static_cast<float>(height);
  uv0 = ImVec2{static_cast<float>(rect.x) / w, static_cast<float>(rect.y) / h};
  uv1 = ImVec2{static_cast<float>(rect.x + rect.w) / w, static_cast<float>(rect.y + rect.h) / h};
  if (flip_x)
  {
    std::swap(uv0.x, uv1.x);
  }
  if (flip_y)
  {
    std::swap(uv0.y, uv1.y);
  }
}

const Texture* sprite_texture(App& app, const Path& atlas) { return cached_texture(app, atlas, Path{}); }

const Texture* sprite_snow_texture(App& app, const Path& atlas, const Path& mask)
{
  return mask.empty() ? nullptr : cached_texture(app, atlas, mask);
}

/// "RangedWeapon1" as "ranged_weapon1": what an object of a type is called until it is given a name
Name object_type_name(std::string_view type)
{
  char text[Name::capacity() + 1] = {};
  std::size_t n = 0;
  for (std::size_t i = 0; i < type.size() and n + 2 < sizeof(text); ++i)
  {
    const char c = type[i];
    const bool upper = (c >= 'A' and c <= 'Z');
    if (upper and i > 0)
    {
      text[n++] = '_';
    }
    text[n++] = upper ? static_cast<char>(c - 'A' + 'a') : c;
  }
  Name out;
  out.assign(std::string_view{text, n});
  return out;
}

void report_full(App& app)
{
  report(
    app,
    Status::error(
      "the project has no room for more: it holds %zu of at most %zu game objects",
      app.project->game_objects.size(),
      kMaxGameObjects));
}

const ObjectLook& look_of(App& app, const GameObject& object)
{
  LookCache& cache = app.looks;
  const auto mix = [](const Text& text) { return reinterpret_cast<std::uintptr_t>(text.c_str()); };
  std::uint64_t hash = static_cast<std::uint64_t>(object.kind);
  for (const std::uintptr_t part : {mix(object.type), mix(object.animations), mix(object.action)})
  {
    hash = (hash ^ part) * 0x9E3779B97F4A7C15ULL;
    hash ^= hash >> 29;
  }
  LookCache::Entry& entry = cache.entries[hash % cache.entries.size()];
  // Good for a frame: a sheet or a set edited since shows in the next one
  const int frame = ImGui::GetFrameCount();
  if (
    entry.frame != frame or entry.season != app.view.season or entry.kind != object.kind or
    entry.type != object.type.c_str() or entry.animations != object.animations.c_str() or
    entry.action != object.action.c_str())
  {
    entry.frame = frame;
    entry.season = app.view.season;
    entry.kind = object.kind;
    entry.type = object.type.c_str();
    entry.animations = object.animations.c_str();
    entry.action = object.action.c_str();
    entry.look = ObjectLook{};
    find_look(app, object, entry.look);
  }
  return entry.look;
}

GroundBox ground_box(App& app, const GameObject& object)
{
  if (const ObjectLook& look = look_of(app, object); look.sized)
  {
    return look.ground;
  }
  const Settings& s = app.level->settings;
  const float w = static_cast<float>(s.cell_width);
  const float h = static_cast<float>(s.cell_height);
  return GroundBox{-w * 0.5F, -h * 0.5F, w, h};
}

Name open_level_name(const App& app)
{
  // A member keeps the name the project knows it by until it is saved: that is when the project, and
  // the objects in it, take a new one (project::rename_level)
  const project::Project& pr = *app.project;
  Path relative;
  if (!app.path.empty() and project::relativize(pr.root.view(), app.path.view(), relative).ok)
  {
    if (const std::size_t at = project::find_level_by_file(pr, relative.view()); at != project::kNoLevel)
    {
      return pr.levels[at].name;
    }
  }
  return app.level->settings.name;
}

std::size_t selected_game_object(const App& app)
{
  // A marker or portal selected since is what is selected now: there is one selection, not two
  if (app.level->registry.valid(app.entity) or app.game_object.selected >= app.project->game_objects.size())
  {
    return kNoGameObject;
  }
  return app.game_object.selected;
}

void select_game_object(App& app, std::size_t index)
{
  app.entity = kNullEntity;
  app.game_object.selected = index;
}

FixedString<192> game_object_problem(const App& app, std::size_t index)
{
  return game_object_problem(app, index, open_level_name(app));
}

FixedString<192> game_object_problem(const App& app, std::size_t index, const Name& here)
{
  const FixedString<192> problem = project::check_game_object(*app.project, index, here.view());
  return problem.empty() ? path_problem(app, app.project->game_objects[index], here) : problem;
}

GraphId path_of(const App& app, const GameObject& object, const Name& here)
{
  const auto& graphs = app.level->graphs;
  if (object.path.empty() or object.level != here)
  {
    return kNoGraph;
  }
  const auto graph =
    std::find_if(graphs.begin(), graphs.end(), [&](const level::PathGraph& g) { return object.path == g.name.view(); });
  return (graph == graphs.end()) ? kNoGraph : static_cast<GraphId>(graph - graphs.begin());
}

FixedString<192> path_problem(const App& app, const GameObject& object, const Name& here)
{
  FixedString<192> out;
  // Those of another level are not in memory to look at
  if (object.path.empty() or object.level != here)
  {
    return out;
  }
  const GraphId graph = path_of(app, object, here);
  if (graph == kNoGraph)
  {
    out.assign(format<192>("This level has no path graph named '%s' for it to go along.", object.path.c_str()));
  }
  else if (const level::PathShape shape = level::path_shape(app.level->registry, graph); shape.nodes == 0)
  {
    out.assign(format<192>("Its path '%s' has no nodes.", object.path.c_str()));
  }
  else if (shape.forks or shape.in_pieces)
  {
    out.assign(format<192>(
      "Its path '%s' %s, so some of it is never come to. It should be one line or one loop.",
      object.path.c_str(),
      shape.forks ? "forks" : "is in several pieces"));
  }
  return out;
}

void center_view_on_object(App& app, std::size_t index)
{
  const project::Project& pr = *app.project;
  if (index >= pr.game_objects.size())
  {
    return;
  }
  const GameObject& at = pr.game_objects[project::root_of(pr, index)];
  app.view.center = true;
  app.view.center_x = at.x / static_cast<float>(app.level->settings.cell_width);
  app.view.center_y = at.y / static_cast<float>(app.level->settings.cell_height);
  select_game_object(app, index);
}

std::size_t place_game_object(App& app, float cell_x, float cell_y)
{
  return stand(app, app.game_object.prototype, cell_x, cell_y);
}

std::size_t create_game_object(App& app, GameObjectKind kind, std::string_view type)
{
  const Extents& e = app.level->settings.extents;
  const View& v = app.view;
  const float pixels = std::max(v.cell_pixels, 1.0F);
  const float x = std::clamp(v.x + v.canvas_w / pixels * 0.5F, 0.5F, static_cast<float>(e.width) - 0.5F);
  const float y = std::clamp(v.y + v.canvas_h / pixels * 0.5F, 0.5F, static_cast<float>(e.height) - 0.5F);
  const std::size_t index = stand(app, make_game_object(kind, type), std::floor(x) + 0.5F, std::floor(y) + 0.5F);
  if (index != kNoGameObject)
  {
    app.tool = Tool::kSelect;
    app.properties_window = true;
  }
  return index;
}

void place_more_like(App& app, std::size_t index)
{
  if (index >= app.project->game_objects.size())
  {
    return;
  }
  GameObject& prototype = app.game_object.prototype;
  prototype = app.project->game_objects[index];
  // One sword is not in two hands, a marker is the original's, and so may be whatever lvl cannot read
  prototype.equipment = {};
  prototype.equipment_count = 0;
  prototype.spawn = {};
  prototype.extra = {};
  app.tool = Tool::kObject;
}

void stop_placing(App& app)
{
  if (app.tool == Tool::kObject)
  {
    app.tool = Tool::kSelect;
  }
}

std::size_t duplicate_game_object(App& app, std::size_t index)
{
  commit_text_edit(app);
  project::Project& pr = *app.project;
  const std::size_t copy = project::duplicate_game_object(pr, index);
  if (copy == kNoGameObject)
  {
    report_full(app);
    return copy;
  }
  // Beside the original rather than exactly over it, where it would look as if nothing had happened
  pr.game_objects[copy].x += static_cast<float>(app.level->settings.cell_width);
  select_game_object(app, copy);
  app.project_modified = true;
  return copy;
}

bool equip_game_object(App& app, std::size_t carrier, std::size_t child, std::size_t slot)
{
  const Status s = project::equip(*app.project, carrier, child, slot);
  if (!s.ok)
  {
    report(app, s);
    return false;
  }
  app.project_modified = true;
  return true;
}

bool contains_no_case(std::string_view text, std::string_view part)
{
  const auto lower = [](char c) { return (c >= 'A' and c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; };
  return std::search(text.begin(), text.end(), part.begin(), part.end(), [&lower](char a, char b) {
           return lower(a) == lower(b);
         }) != text.end();
}

FixedString<192> door_problem(const App& app, const Portal& portal)
{
  FixedString<192> out;
  if (portal.door.empty())
  {
    return out;
  }
  const project::Project& pr = *app.project;
  const std::size_t index = project::find_game_object(pr, GameObjectKind::kStatic, portal.door.view());
  if (index == kNoGameObject)
  {
    out.assign(format<192>("This project has no static named '%s' to be its door.", portal.door.c_str()));
    return out;
  }
  const GameObject& door = pr.game_objects[index];
  if (door.level != app.level->settings.name)
  {
    out.assign(format<192>(
      "Its door '%s' is in %s, not in this level.",
      door.name.c_str(),
      door.level.empty() ? "no level" : format<96>("'%s'", door.level.c_str())));
    return out;
  }
  // One that starts open has no need to be able to
  const std::size_t set = project::find_animation_set(pr, door.animations.view());
  const bool starts_open = door.action.empty() or door.action == "Active";
  if (
    !starts_open and set != project::kNoAnimationSet and
    level::find_binding(pr.animations[set], "Active", {}) == level::kNoBinding)
  {
    out.assign(format<192>("Its door '%s' never opens: it has no animation for being Active.", door.name.c_str()));
  }
  return out;
}

FixedString<192> portal_problem(const App& app, const Portal& portal)
{
  FixedString<192> out;
  out.assign(link_message(portal_link_of(app, portal), portal));
  return out.empty() ? door_problem(app, portal) : out;
}

bool rename_game_object(App& app, std::size_t index, std::string_view name)
{
  if (index >= app.project->game_objects.size() or app.project->game_objects[index].name == name)
  {
    return true;
  }
  const Name old = app.project->game_objects[index].name;
  const Status s = project::rename_game_object(*app.project, index, name);
  if (!s.ok)
  {
    report(app, s);
    return false;
  }
  if (app.project->game_objects[index].kind == GameObjectKind::kStatic)
  {
    for (auto [e, portal] : app.level->registry.view<Portal>().each())
    {
      if (portal.door == old)
      {
        portal.door.assign(name);
        app.modified = true;
      }
    }
  }
  app.project_modified = true;
  return true;
}

void request_delete_game_object(App& app, std::size_t index)
{
  const project::Project& pr = *app.project;
  if (index >= pr.game_objects.size())
  {
    return;
  }
  const GameObject& object = pr.game_objects[index];
  PendingDelete d{.kind = DeleteKind::kGameObject, .index = index};
  d.what.assign(format<128>("%s '%s'", enum_name(object.kind).data(), object.name.c_str()));
  if (object.equipment_count > 0)
  {
    d.detail.assign(format<256>(
      "The %u thing(s) it carries are left where it stood.", static_cast<unsigned>(object.equipment_count)));
  }
  request_delete(app, d);
}

std::size_t remove_game_objects(App& app, const memory::Vector<std::uint8_t>& doomed)
{
  // What is being typed is for an object by its place in the list, which is about to change
  commit_text_edit(app);
  GameObjectWindow& w = app.game_object;
  const std::size_t selected = w.selected;
  if (selected < doomed.size())
  {
    const auto gone = std::count_if(
      doomed.begin(), doomed.begin() + static_cast<std::ptrdiff_t>(selected), [](std::uint8_t d) { return d != 0; });
    w.selected = (doomed[selected] != 0) ? kNoGameObject : selected - static_cast<std::size_t>(gone);
    // It is where it was in the listing, so there is nothing to bring into view
    w.shown = w.selected;
  }
  w.renaming = kNoGameObject;
  const std::size_t removed = project::remove_game_objects(*app.project, doomed);
  app.project_modified = app.project_modified or removed > 0;
  return removed;
}

memory::Vector<std::uint8_t> group_members(
  const App& app,
  memory::Arena& arena,
  GameObjectKind kind,
  std::string_view group,
  bool every_level,
  std::size_t& count)
{
  const project::Project& pr = *app.project;
  const Name here = open_level_name(app);
  auto out = memory::make_vector<std::uint8_t>(arena, pr.game_objects.size());
  count = 0;
  for (std::size_t i = 0; i < pr.game_objects.size(); ++i)
  {
    const GameObject& object = pr.game_objects[i];
    if (
      object.kind == kind and object.group == group and
      (every_level or pr.game_objects[project::root_of(pr, i)].level == here))
    {
      out[i] = 1;
      ++count;
    }
  }
  return out;
}

void move_to_group(App& app, std::size_t index, std::string_view group)
{
  project::Project& pr = *app.project;
  if (index < pr.game_objects.size() and pr.game_objects[index].group != group)
  {
    pr.game_objects[index].group = project::intern_text(pr, group.substr(0, kMaxObjectWord));
    app.project_modified = true;
  }
}

std::size_t rename_group(App& app, GameObjectKind kind, std::string_view from, std::string_view to, bool every_level)
{
  memory::Scope scope{app.memory.frame};
  std::size_t count = 0;
  const auto members = group_members(app, app.memory.frame, kind, from, every_level, count);
  const Text name = project::intern_text(*app.project, to.substr(0, kMaxObjectWord));
  for (std::size_t i = 0; i < members.size(); ++i)
  {
    if (members[i] != 0)
    {
      app.project->game_objects[i].group = name;
    }
  }
  app.project_modified = app.project_modified or count > 0;
  return count;
}

void commit_text_edit(App& app)
{
  TextEdit& edit = app.game_object.text;
  project::Project& pr = *app.project;
  if (edit.object < pr.game_objects.size() and edit.field != nullptr)
  {
    if (project::can_intern_text(pr, edit.text.size()))
    {
      pr.game_objects[edit.object].*edit.field = project::intern_text(pr, edit.text.view());
      app.project_modified = true;
    }
    else
    {
      report(app, Status::error("the project has no memory left for its text"));
    }
  }
  edit.object = kNoGameObject;
  edit.field = nullptr;
}

void forget_game_objects(App& app)
{
  GameObjectWindow& w = app.game_object;
  w.selected = kNoGameObject;
  w.shown = kNoGameObject;
  w.renaming = kNoGameObject;
  w.text.object = kNoGameObject;
  w.text.field = nullptr;
  // Its strings are the project's that has gone
  w.prototype = make_game_object(GameObjectKind::kObject, "NonPlayer");
  app.generators.scatter_pick = {};
  app.looks = LookCache{};
}

std::size_t game_object_at(App& app, float cell_x, float cell_y)
{
  const project::Project& pr = *app.project;
  const Settings& s = app.level->settings;
  const Name here = open_level_name(app);
  const float x = cell_x * static_cast<float>(s.cell_width);
  const float y = cell_y * static_cast<float>(s.cell_height);
  // The one drawn last of those under the point is the one on top
  std::size_t top = kNoGameObject;
  for (std::size_t i = 0; i < pr.game_objects.size(); ++i)
  {
    const GameObject& object = pr.game_objects[i];
    if (!stands_in(pr, i, here))
    {
      continue;
    }
    const ObjectLook& look = look_of(app, object);
    const ImVec2 half = half_extent(app, object, look);
    if (
      std::abs(object.x + look.offset.x - x) <= half.x and std::abs(object.y + look.offset.y - y) <= half.y and
      (top == kNoGameObject or drawn_before(pr, top, i)))
    {
      top = i;
    }
  }
  return top;
}

bool stands_in(const project::Project& pr, std::size_t index, const Name& level)
{
  // Two that carry each other have no carrier above them; the root is itself, so both are shown
  return pr.game_objects[index].level == level and
    (project::carrier_of(pr, index) == kNoGameObject or project::root_of(pr, index) == index);
}

bool drawn_before(const project::Project& pr, std::size_t a, std::size_t b)
{
  const GameObject& l = pr.game_objects[a];
  const GameObject& r = pr.game_objects[b];
  const bool light_l = l.kind == GameObjectKind::kLight;
  const bool light_r = r.kind == GameObjectKind::kLight;
  return (light_l != light_r) ? light_r : (l.y != r.y) ? l.y < r.y : a < b;
}

memory::Vector<std::size_t> game_object_draw_order(App& app, memory::Arena& arena, ImVec2 lo, ImVec2 hi)
{
  const project::Project& pr = *app.project;
  const Settings& s = app.level->settings;
  const Name here = open_level_name(app);
  const float w = static_cast<float>(s.cell_width);
  const float h = static_cast<float>(s.cell_height);
  auto order = memory::make_vector<std::size_t>(arena);
  order.reserve(pr.game_objects.size());
  for (std::size_t i = 0; i < pr.game_objects.size(); ++i)
  {
    const GameObject& object = pr.game_objects[i];
    // The nearest its light or its sprite comes to the view, whichever way round it is turned
    const ObjectLook& look = look_of(app, object);
    const ImVec2 half = half_extent(app, object, look);
    const float reach = std::max(
      half.x + half.y + std::abs(look.offset.x) + std::abs(look.offset.y),
      object.light.has_value() ? object.light->radius : 0.0F);
    if (
      object.x + reach < lo.x * w or object.x - reach > hi.x * w or object.y + reach < lo.y * h or
      object.y - reach > hi.y * h or !stands_in(pr, i, here))
    {
      continue;
    }
    order.push_back(i);
  }
  // Not a stable sort, which takes memory off the heap; the index settles what is level
  std::sort(order.begin(), order.end(), [&pr](std::size_t a, std::size_t b) { return drawn_before(pr, a, b); });
  return order;
}

float light_shown(const App& app, const GameObject& object)
{
  if (!app.view.animate or !object.light.has_value())
  {
    return 1.0F;
  }
  // By name, which is its own among its kind and stays put while it is dragged about
  return level::light_flicker(object.light->flicker, ImHashStr(object.name.c_str()), ImGui::GetTime());
}

void draw_game_object_ground(
  App& app,
  const GameObject& object,
  ImDrawList* draw,
  ImVec2 center,
  ImVec2 scale,
  float alpha)
{
  const ObjectLook& look = look_of(app, object);
  if (
    !look.has_beneath or look.texture == nullptr or object.kind == GameObjectKind::kLight or
    app.view.split_parts == SplitParts::kHidden)
  {
    return;
  }
  const SpriteQuad quad{object, look, half_extent(app, object, look), center, scale};
  const ImU32 tint = (app.view.split_parts == SplitParts::kColoured) ? kSplitPartTint : look.tint;
  quad.draw(draw, *look.texture, look.beneath0, look.beneath1, tint, alpha);
  if (look.snow != nullptr)
  {
    quad.draw(draw, *look.snow, look.beneath0, look.beneath1, kFullSnow, alpha);
  }
}

void draw_game_object(
  App& app,
  const GameObject& object,
  ImDrawList* draw,
  ImVec2 center,
  ImVec2 scale,
  float alpha,
  ImU32 outline)
{
  const ObjectLook& look = look_of(app, object);
  const ImVec2 half = half_extent(app, object, look);
  const ImVec2 reach{half.x * scale.x, half.y * scale.y};
  if (object.light.has_value() and object.light->radius > 0.0F)
  {
    const ImVec2 radius{object.light->radius * scale.x, object.light->radius * scale.y};
    // The edge flickers with the rest of it: the fill is too faint for that to be seen in it alone
    const float shown = light_shown(app, object) * alpha;
    const float strength = std::clamp(object.light->intensity, 0.0F, 1.0F) * shown;
    draw->AddEllipseFilled(center, radius, IM_COL32(255, 220, 130, static_cast<int>(26.0F * strength)));
    draw->AddEllipse(center, radius, IM_COL32(255, 220, 130, static_cast<int>(150.0F * shown)));
  }
  if (object.kind == GameObjectKind::kLight)
  {
    const float r = std::max(std::min(reach.x, reach.y), 3.0F);
    draw->AddCircleFilled(center, r, IM_COL32(255, 225, 130, static_cast<int>(230.0F * alpha)));
    draw->AddCircle(center, r, IM_COL32(90, 60, 10, static_cast<int>(255.0F * alpha)));
  }
  else
  {
    const SpriteQuad quad{object, look, half, center, scale};
    const auto& p = quad.p;
    if (look.texture != nullptr)
    {
      quad.draw(draw, *look.texture, look.uv0, look.uv1, look.tint, alpha);
      if (look.snow != nullptr)
      {
        quad.draw(draw, *look.snow, look.uv0, look.uv1, kFullSnow, alpha);
      }
    }
    else
    {
      // Nothing to draw it with: a box the size of a cell, so it can still be seen and taken hold of
      const ImU32 color =
        object.kind == GameObjectKind::kStatic ? IM_COL32(170, 190, 120, 255) : IM_COL32(230, 160, 90, 255);
      const auto fill = static_cast<ImU32>(90.0F * alpha);
      draw->AddQuadFilled(p[0], p[1], p[2], p[3], (color & ~IM_COL32_A_MASK) | (fill << IM_COL32_A_SHIFT));
      draw->AddQuad(p[0], p[1], p[2], p[3], color, 1.5F);
    }
    if (outline != 0)
    {
      draw->AddQuad(p[0], p[1], p[2], p[3], outline, 2.0F);
    }
    return;
  }
  if (outline != 0)
  {
    draw->AddCircle(center, std::max(reach.x, reach.y) + 4.0F, outline, 0, 2.0F);
  }
}

std::string_view floating_text_of(const App& app, std::size_t index)
{
  const project::Project& pr = *app.project;
  if (index >= pr.game_objects.size() or pr.game_objects[index].kind != GameObjectKind::kStatic)
  {
    return {};
  }
  const TextEdit& edit = app.game_object.text;
  const bool editing = edit.object == index and edit.field == &GameObject::description;
  return editing ? edit.text.view() : pr.game_objects[index].description.view();
}

void draw_floating_text(std::string_view text, ImDrawList* draw, ImVec2 center, ImVec2 scale)
{
  const ImVec2 lo{
    center.x - 0.5F * kFloatingTextWidth * scale.x, center.y - (kFloatingTextRise + kFloatingTextHeight) * scale.y};
  const ImVec2 hi{lo.x + kFloatingTextWidth * scale.x, lo.y + kFloatingTextHeight * scale.y};
  draw->AddRectFilled(lo, hi, IM_COL32(255, 255, 255, 191));
  draw->AddRect(lo, hi, IM_COL32(0, 0, 0, 191), 0.0F, 0, 2.0F);
  // As wide a letter as the game's, so that as much fits on a line
  constexpr float kMeasured = 100.0F;
  ImFont* const font = ImGui::GetFont();
  const float advance = font->CalcTextSizeA(kMeasured, FLT_MAX, 0.0F, "n").x / kMeasured;
  const float size = kFloatingTextAdvance * scale.x / std::max(advance, 0.01F);
  constexpr float kLegible = 4.0F;
  if (size < kLegible)
  {
    return;
  }
  lay_out_floating_text(text, [&](std::string_view word, float x, float y) {
    draw->AddText(
      font,
      size,
      ImVec2{lo.x + x * scale.x, lo.y + y * scale.y},
      IM_COL32(0, 0, 0, 255),
      word.data(),
      word.data() + word.size());
  });
}

void game_object_image(App& app, const GameObject& object, float height)
{
  const ObjectLook& look = look_of(app, object);
  if (look.texture == nullptr)
  {
    // As the map marks one: a lamp for a light, and a box in the color of its kind
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float in = height * 0.2F;
    ImGui::Dummy(ImVec2{height, height});
    ImDrawList* const draw = ImGui::GetWindowDrawList();
    if (object.kind == GameObjectKind::kLight)
    {
      const ImVec2 mid{at.x + height * 0.5F, at.y + height * 0.5F};
      draw->AddCircleFilled(mid, height * 0.5F - in, IM_COL32(255, 225, 130, 230));
      draw->AddCircle(mid, height * 0.5F - in, IM_COL32(90, 60, 10, 255));
      return;
    }
    const ImU32 color =
      object.kind == GameObjectKind::kStatic ? IM_COL32(170, 190, 120, 255) : IM_COL32(230, 160, 90, 255);
    draw->AddRect(ImVec2{at.x + in, at.y + in}, ImVec2{at.x + height - in, at.y + height - in}, color, 2.0F, 0, 1.5F);
    return;
  }
  const ImVec2 half = half_extent(app, object, look);
  // Fitted to a square, so that rows of them line up whatever shape each is
  const float scale = height * 0.5F / std::max(half.x, half.y);
  const ImVec2 p0 = ImGui::GetCursorScreenPos();
  const ImVec2 mid{p0.x + height * 0.5F, p0.y + height * 0.5F};
  ImGui::Dummy(ImVec2{height, height});
  const ImVec2 from{mid.x - half.x * scale, mid.y - half.y * scale};
  const ImVec2 to{mid.x + half.x * scale, mid.y + half.y * scale};
  ImDrawList* const draw = ImGui::GetWindowDrawList();
  if (look.has_beneath)
  {
    draw->AddImage(texture_id(*look.texture), from, to, look.beneath0, look.beneath1, look.tint);
  }
  draw->AddImage(texture_id(*look.texture), from, to, look.uv0, look.uv1, look.tint);
}

void release_sprite_textures(App& app)
{
  for (SpriteTexture& slot : app.sprite_textures)
  {
    // The texture itself is kept, to be uploaded over
    slot.atlas.clear();
    slot.mask.clear();
    slot.failed = false;
  }
  app.looks = LookCache{};
}

}  // namespace lvl::editor
