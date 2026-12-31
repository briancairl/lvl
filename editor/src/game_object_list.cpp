/**
 * @copyright 2026-present Brian Cairl
 *
 * @file game_object_list.cpp
 *
 * The Game objects window: every character, item, tree, door and light of the open level (or of every
 * level) as a tree, and what the Object tool places.
 *
 * The tree is a section for each kind, the folders its objects are filed in, the objects, and under each
 * of those what it carries. Rows are dragged onto each other to hand things over and onto folders to file
 * them, which is the same edit wherever it is made: the properties show the part of it one object carries.
 *
 * A level may have thousands of trees, so the tree is laid out as a flat run of rows, all one height, of
 * which only those on screen are drawn. That is why which rows are open is asked of ImGui's storage here
 * instead of being left to the tree nodes: one that is off screen is never drawn to be asked.
 */

// C++ Standard Library
#include <algorithm>
#include <array>
#include <cstdint>

// Dear ImGui
#include <imgui.h>

// LVL
#include "internal.hpp"
#include "lvl/core/logging.hpp"
#include "lvl/project/game_objects.hpp"

namespace lvl::editor
{
namespace
{

using namespace level;

constexpr ImVec4 kBad{1.0F, 0.45F, 0.4F, 1.0F};
constexpr std::array<GameObjectKind, 3> kKinds = {
  GameObjectKind::kObject,
  GameObjectKind::kStatic,
  GameObjectKind::kLight};
constexpr std::array<const char*, 3> kSectionNames = {"Objects", "Statics", "Lights"};

/// What dragging an object's row carries: its index in the project
constexpr const char* kDragType = "LVL_GAME_OBJECT";

/// What the tree was asked to do; applied once it has been drawn, since each of these moves what it is walking
struct TreeEdit
{
  enum class What : std::uint8_t
  {
    kNone,
    kEquip,
    kPutDown,
    kDuplicate,
    /// Empty slot <code>slot</code> of <code>carrier</code>, which names nothing
    kForget,
    /// File <code>child</code> under <code>group</code>
    kGroup,
  };
  What what = What::kNone;
  std::size_t child = kNoGameObject;
  std::size_t carrier = kNoGameObject;
  std::size_t slot = kMaxEquipment;
  Text group;
};

/// One line of the tree
struct Row
{
  enum class What : std::uint8_t
  {
    /// All of a kind
    kSection,
    /// A folder of objects of one kind
    kGroup,
    kObject,
    /// A slot naming an object that is not there
    kMissing,
  };
  What what = What::kObject;
  GameObjectKind kind = GameObjectKind::kObject;
  std::uint8_t depth = 0;
  std::uint8_t slot = 0;
  bool open = false;
  /// Has rows under it, shown or not
  bool parent = false;
  std::size_t index = kNoGameObject;
  std::size_t carrier = kNoGameObject;
  /// How many a section or folder holds
  std::size_t count = 0;
  Text group;
};

using Rows = memory::Vector<Row>;

bool is_character(const GameObject& object)
{
  return object.type.view() == "Player" or object.type.view() == "NonPlayer";
}

/// @name Where ImGui keeps whether a row is open
/// @{
ImGuiID section_id(GameObjectKind kind) { return ImGui::GetID(format<32>("section%d", static_cast<int>(kind))); }

ImGuiID group_id(GameObjectKind kind, const Text& group)
{
  return ImGui::GetID(format<96>("group%d/%s", static_cast<int>(kind), group.c_str()));
}

ImGuiID carrier_id(const GameObject& object)
{
  // An object and a static may have the same name
  return ImGui::GetID(format<96>("carrier%d/%s", static_cast<int>(object.kind), object.name.c_str()));
}

bool is_open(ImGuiID id, bool by_default) { return ImGui::GetStateStorage()->GetInt(id, by_default ? 1 : 0) != 0; }
/// @}

/// Adds the row of an object and, where it is open, the rows of what it carries
void append_object(
  const project::Project& pr,
  Rows& rows,
  std::size_t index,
  std::size_t carrier,
  std::size_t slot,
  std::size_t depth,
  std::size_t steps = 0)
{
  const GameObject& object = pr.game_objects[index];
  // Two that carry each other, which only a file can say, would otherwise be listed for ever
  const bool parent = object.equipment_count > 0 and steps < 8;
  const bool open = parent and is_open(carrier_id(object), true);
  rows.push_back(Row{
    .what = Row::What::kObject,
    .kind = object.kind,
    .depth = static_cast<std::uint8_t>(depth),
    .slot = static_cast<std::uint8_t>(slot),
    .open = open,
    .parent = parent,
    .index = index,
    .carrier = carrier});
  for (std::size_t i = 0; open and i < object.equipment_count; ++i)
  {
    const std::size_t child = project::find_game_object(pr, GameObjectKind::kObject, object.equipment[i].view());
    if (child != kNoGameObject)
    {
      append_object(pr, rows, child, index, i, depth + 1, steps + 1);
      continue;
    }
    rows.push_back(Row{
      .what = Row::What::kMissing,
      .depth = static_cast<std::uint8_t>(depth + 1),
      .slot = static_cast<std::uint8_t>(i),
      .carrier = index});
  }
}

bool contains_no_case(std::string_view text, std::string_view part)
{
  const auto lower = [](char c) { return (c >= 'A' and c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; };
  return std::search(text.begin(), text.end(), part.begin(), part.end(), [&lower](char a, char b) {
           return lower(a) == lower(b);
         }) != text.end();
}

/// Whether an object, or anything it carries, is what the filter is after
bool passes(const project::Project& pr, std::size_t index, std::string_view filter, std::size_t steps = 0)
{
  const GameObject& object = pr.game_objects[index];
  if (
    contains_no_case(object.name.view(), filter) or contains_no_case(object.type.view(), filter) or
    contains_no_case(object.group.view(), filter) or contains_no_case(object.animations.view(), filter))
  {
    return true;
  }
  for (std::size_t i = 0; i < object.equipment_count and steps < 8; ++i)
  {
    const std::size_t child = project::find_game_object(pr, GameObjectKind::kObject, object.equipment[i].view());
    if (child != kNoGameObject and passes(pr, child, filter, steps + 1))
    {
      return true;
    }
  }
  return false;
}

/// Lays out the whole tree
Rows lay_out(App& app, memory::Arena& arena)
{
  const project::Project& pr = *app.project;
  const GameObjectWindow& w = app.game_object;
  const Name here = open_level_name(app);
  const std::string_view filter = w.filter.view();

  // The folders in use, and which each object is in. There are few, and an object is nearly always in the
  // one the last was in
  struct Folder
  {
    GameObjectKind kind;
    Text group;
    std::size_t count = 0;
    std::size_t next = 0;
  };
  struct Listed
  {
    std::uint32_t index;
    std::uint32_t folder;
  };
  auto listed = memory::make_vector<Listed>(arena);
  listed.reserve(pr.game_objects.size());
  auto folders = memory::make_vector<Folder>(arena);
  std::size_t last = 0;
  for (std::size_t i = 0; i < pr.game_objects.size(); ++i)
  {
    const GameObject& object = pr.game_objects[i];
    if (!stands_in(pr, i, w.all_levels ? object.level : here) or (!filter.empty() and !passes(pr, i, filter)))
    {
      continue;
    }
    const auto same = [&object](const Folder& f) { return f.kind == object.kind and f.group == object.group; };
    if (last >= folders.size() or !same(folders[last]))
    {
      last = static_cast<std::size_t>(std::find_if(folders.begin(), folders.end(), same) - folders.begin());
      if (last == folders.size())
      {
        folders.push_back(Folder{object.kind, object.group});
      }
    }
    ++folders[last].count;
    listed.push_back(Listed{static_cast<std::uint32_t>(i), static_cast<std::uint32_t>(last)});
  }
  // The folders of a kind by name, and what is in none after them
  auto order = memory::make_vector<std::uint32_t>(arena, folders.size());
  for (std::size_t i = 0; i < order.size(); ++i)
  {
    order[i] = static_cast<std::uint32_t>(i);
  }
  std::sort(order.begin(), order.end(), [&folders](std::uint32_t a, std::uint32_t b) {
    const Folder& l = folders[a];
    const Folder& r = folders[b];
    return (l.kind != r.kind)                ? l.kind < r.kind
      : (l.group.empty() != r.group.empty()) ? r.group.empty()
                                             : l.group.view() < r.group.view();
  });
  std::size_t at = 0;
  for (const std::uint32_t f : order)
  {
    folders[f].next = at;
    at += folders[f].count;
  }
  auto sorted = memory::make_vector<std::uint32_t>(arena, listed.size());
  for (const Listed& one : listed)
  {
    sorted[folders[one.folder].next++] = one.index;
  }

  Rows rows = memory::make_vector<Row>(arena);
  rows.reserve(listed.size() + order.size() + kKinds.size());
  for (const GameObjectKind kind : kKinds)
  {
    Row section{.what = Row::What::kSection, .kind = kind, .parent = true};
    for (const Folder& folder : folders)
    {
      section.count += (folder.kind == kind) ? folder.count : 0;
    }
    section.open = is_open(section_id(kind), true) and section.count > 0;
    rows.push_back(section);
    for (const std::uint32_t f : order)
    {
      const Folder& folder = folders[f];
      if (folder.kind != kind or !section.open)
      {
        continue;
      }
      std::size_t depth = 1;
      if (!folder.group.empty())
      {
        // What is being looked for is not to be behind another click
        const bool open = !filter.empty() or is_open(group_id(kind, folder.group), false);
        rows.push_back(Row{
          .what = Row::What::kGroup,
          .kind = kind,
          .depth = 1,
          .open = open,
          .parent = true,
          .count = folder.count,
          .group = folder.group});
        if (!open)
        {
          continue;
        }
        depth = 2;
      }
      for (std::size_t i = folder.next - folder.count; i < folder.next; ++i)
      {
        append_object(pr, rows, sorted[i], kNoGameObject, 0, depth);
      }
    }
  }
  return rows;
}

/// The folders objects of a kind are filed in, by name
memory::Vector<Text> groups_of(const project::Project& pr, GameObjectKind kind, memory::Arena& arena)
{
  auto out = memory::make_vector<Text>(arena);
  for (const GameObject& object : pr.game_objects)
  {
    if (
      object.kind == kind and !object.group.empty() and (out.empty() or out.back() != object.group) and
      std::find(out.begin(), out.end(), object.group) == out.end())
    {
      out.push_back(object.group);
    }
  }
  std::sort(out.begin(), out.end(), [](const Text& a, const Text& b) { return a.view() < b.view(); });
  return out;
}

/// The types of a kind, each of which makes one in the middle of the view
void new_object_items(App& app, GameObjectKind kind)
{
  const auto offer = [&](std::string_view type) {
    if (ImGui::MenuItem(type.data()))
    {
      create_game_object(app, kind, type);
    }
  };
  switch (kind)
  {
  case GameObjectKind::kObject:
    std::for_each(kObjectTypeNames.begin(), kObjectTypeNames.end(), offer);
    return;
  case GameObjectKind::kStatic:
    std::for_each(kStaticTypeNames.begin(), kStaticTypeNames.end(), offer);
    return;
  case GameObjectKind::kLight:
    if (ImGui::MenuItem("Light"))
    {
      create_game_object(app, kind, {});
    }
    return;
  }
}

/// Takes a dropped row on the item just drawn, saying why not where it cannot be
void equip_drop_target(App& app, const Row& row, TreeEdit& edit)
{
  if (!ImGui::BeginDragDropTarget())
  {
    return;
  }
  const project::Project& pr = *app.project;
  const ImVec2 lo = ImGui::GetItemRectMin();
  const ImVec2 hi = ImGui::GetItemRectMax();
  // The top of a carried row means "in front of this one"; the rest of it means "give it to this one"
  const bool before = row.carrier != kNoGameObject and ImGui::GetMousePos().y < lo.y + (hi.y - lo.y) * 0.35F;
  const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(
    kDragType, ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect);
  if (payload != nullptr)
  {
    const std::size_t child = *static_cast<const std::size_t*>(payload->Data);
    const std::size_t to = before ? row.carrier : row.index;
    const Status can = (child == row.index) ? Status::okay() : project::can_equip(pr, to, child);
    ImDrawList* const draw = ImGui::GetWindowDrawList();
    const ImU32 color = ImGui::GetColorU32(ImGuiCol_DragDropTarget);
    if (!can.ok)
    {
      ImGui::SetTooltip("%s", can.message.c_str());
    }
    else if (child != row.index and before)
    {
      draw->AddLine(lo, ImVec2{hi.x, lo.y}, color, 2.0F);
    }
    else if (child != row.index)
    {
      draw->AddRect(lo, hi, color, 0.0F, 0, 2.0F);
    }
    if (payload->IsDelivery() and can.ok and child != row.index)
    {
      edit = TreeEdit{TreeEdit::What::kEquip, child, to, before ? row.slot : kMaxEquipment};
    }
  }
  ImGui::EndDragDropTarget();
}

/// Takes a dropped row into a folder, or out of any on a section
void group_drop_target(App& app, const Row& row, TreeEdit& edit)
{
  if (!ImGui::BeginDragDropTarget())
  {
    return;
  }
  const ImGuiPayload* const dragged = ImGui::GetDragDropPayload();
  const std::size_t child =
    dragged->IsDataType(kDragType) ? *static_cast<const std::size_t*>(dragged->Data) : kNoGameObject;
  if (
    child < app.project->game_objects.size() and app.project->game_objects[child].kind == row.kind and
    ImGui::AcceptDragDropPayload(kDragType) != nullptr)
  {
    edit = TreeEdit{.what = TreeEdit::What::kGroup, .child = child, .group = row.group};
  }
  ImGui::EndDragDropTarget();
}

/// What a right click on an object offers, in the listing and on the map alike
void object_menu(App& app, const Row& row, TreeEdit& edit)
{
  static constexpr const char* kEdit[] = {"Edit object...", "Edit static...", "Edit light..."};
  project::Project& pr = *app.project;
  const std::size_t index = row.index;
  GameObject& object = pr.game_objects[index];
  ImGui::TextDisabled("%s '%s'", enum_name(object.kind).data(), object.name.c_str());
  ImGui::Separator();
  if (ImGui::MenuItem(kEdit[static_cast<std::size_t>(object.kind)]))
  {
    select_game_object(app, index);
    app.properties_window = true;
    ImGui::SetWindowFocus("###Object properties");
  }
  if (object.kind != GameObjectKind::kLight)
  {
    const std::size_t set = project::find_animation_set(pr, object.animations.view());
    if (ImGui::MenuItem(
          "Edit animations...", nullptr, false, !object.animations.empty() and set != project::kNoAnimationSet))
    {
      edit_animation_set(app, set);
    }
  }
  const Name& level = pr.game_objects[project::root_of(pr, index)].level;
  const bool here = level == open_level_name(app);
  if (ImGui::MenuItem("Center the view on it", nullptr, false, here))
  {
    center_view_on_object(app, index);
  }
  if (!here)
  {
    if (const std::size_t at = project::find_level(pr, level.view()); at != project::kNoLevel)
    {
      if (ImGui::MenuItem("Open its level"))
      {
        request_switch(app, at);
      }
    }
    if (row.carrier == kNoGameObject and ImGui::MenuItem("Move it to this level"))
    {
      object.level = open_level_name(app);
      const Settings& s = app.level->settings;
      object.x = (app.view.x + app.view.canvas_w / app.view.cell_pixels * 0.5F) * static_cast<float>(s.cell_width);
      object.y = (app.view.y + app.view.canvas_h / app.view.cell_pixels * 0.5F) * static_cast<float>(s.cell_height);
      select_game_object(app, index);
      app.project_modified = true;
    }
    ImGui::SetItemTooltip("In the middle of what the viewport shows");
  }
  ImGui::Separator();
  if (ImGui::MenuItem("Clone"))
  {
    edit = TreeEdit{TreeEdit::What::kDuplicate, index};
  }
  ImGui::SetItemTooltip("Another just like it, beside it, with copies of everything it carries");
  if (ImGui::MenuItem("Place more like it"))
  {
    place_more_like(app, index);
  }
  ImGui::SetItemTooltip("Wherever the map is clicked, until Escape or a right click");
  if (!is_character(object) and ImGui::MenuItem("Scatter it..."))
  {
    scatter_game_object(app, index);
  }
  if (row.carrier == kNoGameObject and ImGui::BeginMenu("Move to group"))
  {
    if (ImGui::MenuItem("(none)", nullptr, object.group.empty()))
    {
      edit = TreeEdit{.what = TreeEdit::What::kGroup, .child = index};
    }
    memory::Scope scope{app.memory.frame};
    for (const Text& group : groups_of(pr, object.kind, app.memory.frame))
    {
      if (ImGui::MenuItem(group.c_str(), nullptr, object.group == group))
      {
        edit = TreeEdit{.what = TreeEdit::What::kGroup, .child = index, .group = group};
      }
    }
    ImGui::SetNextItemWidth(140.0F);
    input_text("##new_group", app.game_object.new_group);
    ImGui::SameLine();
    ImGui::BeginDisabled(app.game_object.new_group.empty());
    if (ImGui::SmallButton("New"))
    {
      edit = TreeEdit{
        .what = TreeEdit::What::kGroup,
        .child = index,
        .group = project::intern_text(pr, app.game_object.new_group.view())};
      app.game_object.new_group.clear();
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::EndMenu();
  }
  if (row.carrier != kNoGameObject)
  {
    ImGui::Separator();
    if (ImGui::MenuItem("Move up", nullptr, false, row.slot > 0))
    {
      edit = TreeEdit{TreeEdit::What::kEquip, index, row.carrier, row.slot - 1U};
    }
    if (ImGui::MenuItem("Move down", nullptr, false, row.slot + 1U < pr.game_objects[row.carrier].equipment_count))
    {
      // In front of the one after the next, which is where it is once this one has left
      edit = TreeEdit{TreeEdit::What::kEquip, index, row.carrier, row.slot + 2U};
    }
    if (ImGui::MenuItem("Put down"))
    {
      edit = TreeEdit{TreeEdit::What::kPutDown, index};
    }
    ImGui::SetItemTooltip("Leaves it where its carrier stands");
  }
  ImGui::Separator();
  if (ImGui::MenuItem("Delete..."))
  {
    request_delete_game_object(app, index);
  }
}

/// Asks to delete everything in a folder that the listing shows there
void request_delete_group(App& app, const Row& row)
{
  memory::Scope scope{app.memory.frame};
  PendingDelete d{.kind = DeleteKind::kGameObjectGroup, .index = static_cast<std::size_t>(row.kind)};
  d.group = row.group;
  d.every_level = app.game_object.all_levels;
  std::size_t count = 0;
  group_members(app, app.memory.frame, row.kind, row.group.view(), d.every_level, count);
  d.what.assign(format<128>("all %zu of '%s'", count, row.group.c_str()));
  d.detail.assign(
    d.every_level ? "Every object filed there, in every level. Copies made of them stay."
                  : "Every object filed there in this level. The ones in other levels stay, and so do copies of them.");
  request_delete(app, d);
}

/// A section's row or a folder's
void draw_folder(App& app, const Row& row, TreeEdit& edit)
{
  const bool section = row.what == Row::What::kSection;
  ImGui::PushID(section ? "section" : "group");
  ImGui::PushID(static_cast<int>(row.kind));
  ImGui::PushID(row.group.c_str());
  if (!section and delete_button("Delete everything in it"))
  {
    request_delete_group(app, row);
  }
  const char* const name = section ? kSectionNames[static_cast<std::size_t>(row.kind)] : row.group.c_str();
  ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_FramePadding |
    ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_AllowOverlap;
  flags |= (section and row.count == 0) ? ImGuiTreeNodeFlags_Leaf : 0;
  ImGui::SetNextItemOpen(row.open);
  ImGui::TreeNodeEx("##row", flags, "%s (%zu)", name, row.count);
  if (ImGui::IsItemToggledOpen())
  {
    ImGui::PopID();
    ImGui::PopID();
    ImGui::PopID();
    ImGui::GetStateStorage()->SetInt(section ? section_id(row.kind) : group_id(row.kind, row.group), row.open ? 0 : 1);
    return;
  }
  group_drop_target(app, row, edit);
  if (ImGui::BeginPopupContextItem("menu"))
  {
    if (section)
    {
      ImGui::TextDisabled("New");
      ImGui::Separator();
      new_object_items(app, row.kind);
    }
    else
    {
      if (ImGui::IsWindowAppearing())
      {
        app.game_object.new_group.assign(row.group.view());
      }
      ImGui::SetNextItemWidth(140.0F);
      input_text("##rename", app.game_object.new_group);
      ImGui::SameLine();
      ImGui::BeginDisabled(app.game_object.new_group.empty());
      if (ImGui::SmallButton("Rename"))
      {
        rename_group(app, row.kind, row.group.view(), app.game_object.new_group.view(), app.game_object.all_levels);
        app.game_object.new_group.clear();
        ImGui::CloseCurrentPopup();
      }
      ImGui::EndDisabled();
      if (ImGui::MenuItem("Delete everything in it..."))
      {
        request_delete_group(app, row);
      }
    }
    ImGui::EndPopup();
  }
  if (section)
  {
    ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::GetFrameHeight());
    if (ImGui::SmallButton("+"))
    {
      ImGui::OpenPopup("new");
    }
    ImGui::SetItemTooltip("Make one in the middle of the view");
    if (ImGui::BeginPopup("new"))
    {
      new_object_items(app, row.kind);
      ImGui::EndPopup();
    }
  }
  ImGui::PopID();
  ImGui::PopID();
  ImGui::PopID();
}

void draw_object(App& app, const Row& row, const Name& here, TreeEdit& edit)
{
  const project::Project& pr = *app.project;
  const GameObject& object = pr.game_objects[row.index];
  ImGui::PushID(static_cast<int>(row.index));
  if (delete_button("Delete it"))
  {
    request_delete_game_object(app, row.index);
  }
  game_object_image(app, object, ImGui::GetFrameHeight());
  if (ImGui::BeginItemTooltip())
  {
    game_object_image(app, object, 96.0F);
    ImGui::EndTooltip();
  }
  ImGui::SameLine();
  ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth |
    ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_FramePadding;
  flags |= row.parent ? 0 : ImGuiTreeNodeFlags_Leaf;
  flags |= (selected_game_object(app) == row.index) ? ImGuiTreeNodeFlags_Selected : 0;
  const FixedString<192> problem = game_object_problem(app, row.index, here);
  if (!problem.empty())
  {
    ImGui::PushStyleColor(ImGuiCol_Text, kBad);
  }
  const bool elsewhere = row.carrier == kNoGameObject and object.level != here;
  ImGui::SetNextItemOpen(row.open);
  ImGui::TreeNodeEx(
    "##row",
    flags,
    "%s  (%s%s%s)",
    object.name.c_str(),
    object.kind == GameObjectKind::kLight ? "light" : object.type.c_str(),
    elsewhere ? ", in " : "",
    !elsewhere               ? ""
      : object.level.empty() ? "no level"
                             : object.level.c_str());
  const bool toggled = row.parent and ImGui::IsItemToggledOpen();
  if (!problem.empty())
  {
    ImGui::PopStyleColor();
    ImGui::SetItemTooltip("%s", problem.c_str());
  }
  if (ImGui::IsItemClicked() and !toggled)
  {
    select_game_object(app, row.index);
    app.game_object.shown = row.index;
    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
    {
      app.properties_window = true;
    }
  }
  if (ImGui::BeginDragDropSource())
  {
    ImGui::SetDragDropPayload(kDragType, &row.index, sizeof(row.index));
    game_object_image(app, object, 32.0F);
    ImGui::SameLine();
    ImGui::TextUnformatted(object.name.c_str());
    ImGui::EndDragDropSource();
  }
  if (object.kind != GameObjectKind::kLight)
  {
    equip_drop_target(app, row, edit);
  }
  if (ImGui::BeginPopupContextItem())
  {
    object_menu(app, row, edit);
    ImGui::EndPopup();
  }
  ImGui::PopID();
  if (toggled)
  {
    ImGui::GetStateStorage()->SetInt(carrier_id(object), row.open ? 0 : 1);
  }
}

void draw_row(App& app, const Row& row, const Name& here, TreeEdit& edit)
{
  if (row.depth > 0)
  {
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + static_cast<float>(row.depth) * ImGui::GetStyle().IndentSpacing);
  }
  ImGui::AlignTextToFramePadding();
  switch (row.what)
  {
  case Row::What::kSection:
  case Row::What::kGroup:
    draw_folder(app, row, edit);
    return;
  case Row::What::kObject:
    draw_object(app, row, here, edit);
    return;
  case Row::What::kMissing:
    ImGui::PushID("missing");
    ImGui::PushID(static_cast<int>(row.carrier));
    ImGui::PushID(row.slot);
    if (delete_button("Forget it"))
    {
      edit = TreeEdit{TreeEdit::What::kForget, kNoGameObject, row.carrier, row.slot};
    }
    ImGui::TextColored(
      kBad, "%s  (not in this project)", app.project->game_objects[row.carrier].equipment[row.slot].c_str());
    ImGui::PopID();
    ImGui::PopID();
    ImGui::PopID();
    return;
  }
}

void apply_tree_edit(App& app, const TreeEdit& edit)
{
  project::Project& pr = *app.project;
  switch (edit.what)
  {
  case TreeEdit::What::kNone:
    return;
  case TreeEdit::What::kEquip:
    equip_game_object(app, edit.carrier, edit.child, edit.slot);
    return;
  case TreeEdit::What::kPutDown:
    if (project::carrier_of(pr, edit.child) == kNoGameObject)
    {
      return;
    }
    project::unequip(pr, edit.child);
    break;
  case TreeEdit::What::kDuplicate:
    duplicate_game_object(app, edit.child);
    return;
  case TreeEdit::What::kForget:
    project::clear_equipment_slot(pr, edit.carrier, edit.slot);
    break;
  case TreeEdit::What::kGroup:
    // What is carried is listed under its carrier, so filing it is putting it down first
    if (project::carrier_of(pr, edit.child) != kNoGameObject)
    {
      project::unequip(pr, edit.child);
      app.project_modified = true;
    }
    move_to_group(app, edit.child, edit.group.view());
    return;
  }
  app.project_modified = true;
}

/// Opens everything the selected object is inside of, for its row to be there to scroll to
void open_to(const project::Project& pr, std::size_t index)
{
  ImGuiStorage* const storage = ImGui::GetStateStorage();
  std::size_t at = index;
  for (std::size_t steps = 0; steps < 8 and project::carrier_of(pr, at) != kNoGameObject; ++steps)
  {
    at = project::carrier_of(pr, at);
    storage->SetInt(carrier_id(pr.game_objects[at]), 1);
  }
  const GameObject& root = pr.game_objects[at];
  storage->SetInt(section_id(root.kind), 1);
  if (!root.group.empty())
  {
    storage->SetInt(group_id(root.kind, root.group), 1);
  }
}

/// What the Object tool places
void place_section(App& app)
{
  GameObjectWindow& w = app.game_object;
  info_header(
    "Place",
    "The characters, items, trees, doors and lights of the game. Choose what to place, then click the map with the "
    "Object tool (O). Escape or a right click on the map puts the tool down again.\n\n"
    "They belong to the project and are each assigned to a level: the game shows one, and lets it act, only while "
    "the player is in that level, and keeps it as it was meanwhile. Something carried goes where its carrier goes.");
  GameObject& next = w.prototype;
  if (enum_combo("Kind", next.kind))
  {
    next = make_game_object(next.kind);
  }
  if (game_object_type_combo("Type", next.kind, next.type))
  {
    next.action = starting_action(next.kind, next.type.view());
  }
  game_object_animations_combo(app, "Animations", next.kind, next.animations);
  if (next.kind == GameObjectKind::kLight)
  {
    LightData light = next.light.value_or(LightData{});
    if (light_fields(light))
    {
      next.light = light;
    }
  }
  input_text("Name", next.name);
  ImGui::SetItemTooltip("A number is added to one that is taken. Empty names it after its animations or its type.");
  if (ImGui::Button("Stop placing"))
  {
    stop_placing(app);
  }
  ImGui::SetItemTooltip("So does Escape, or a right click on the map");
}

/// "Give it something...": what there is that it could carry or hold, and new things for it to
void give_combo(App& app, std::size_t index)
{
  project::Project& pr = *app.project;
  if (!ImGui::BeginCombo("##give", "Give it something..."))
  {
    return;
  }
  std::size_t given = kNoGameObject;
  for (std::size_t i = 0; i < pr.game_objects.size(); ++i)
  {
    if (
      pr.game_objects[i].kind != GameObjectKind::kObject or project::carrier_of(pr, i) == index or
      !project::can_equip(pr, index, i).ok)
    {
      continue;
    }
    const std::size_t from = project::carrier_of(pr, i);
    ImGui::PushID(static_cast<int>(i));
    if (ImGui::Selectable(
          from == kNoGameObject
            ? format<256>("%s  (in %s)", pr.game_objects[i].name.c_str(), pr.game_objects[i].level.c_str())
            : format<256>("%s  (from %s)", pr.game_objects[i].name.c_str(), pr.game_objects[from].name.c_str())))
    {
      given = i;
    }
    ImGui::PopID();
  }
  ImGui::SeparatorText("A new one");
  for (const std::string_view type : kObjectTypeNames)
  {
    if (type == "Player" or type == "NonPlayer" or !ImGui::Selectable(type.data()))
    {
      continue;
    }
    GameObject made = make_game_object(GameObjectKind::kObject, type);
    made.name = project::unique_game_object_name(pr, GameObjectKind::kObject, object_type_name(type).view());
    given = project::add_game_object(pr, made);
    if (given == kNoGameObject)
    {
      report_full(app);
    }
    else if (!project::can_equip(pr, index, given).ok)
    {
      // Never left behind in no level because there was no room for it
      const Status s = project::can_equip(pr, index, given);
      project::remove_game_object(pr, given);
      given = kNoGameObject;
      report(app, s);
    }
  }
  ImGui::EndCombo();
  if (given != kNoGameObject)
  {
    equip_game_object(app, index, given, kMaxEquipment);
  }
}

}  // namespace

void equipment_section(App& app, std::size_t index)
{
  project::Project& pr = *app.project;
  const std::size_t slots = project::equipment_slots(pr, index);
  const bool is_static = pr.game_objects[index].kind == GameObjectKind::kStatic;
  if (is_static)
  {
    info_header(
      "Items",
      "What is in it, and what those carry. Drag a row onto another to hand it over, onto the top edge of one to "
      "put it in front, or out of the list to take it out.\n\n"
      "A Cache drops all of it when the player interacts with it, and a Chest opens a menu to take from and put in.");
    if (const std::string_view type = pr.game_objects[index].type.view();
        pr.game_objects[index].equipment_count > 0 and type != "Cache" and type != "Chest")
    {
      ImGui::TextColored(kBad, "Nothing gets these out of a %s: make it a Cache or a Chest", type.data());
    }
  }
  else
  {
    info_header(
      "Equipment",
      "What it carries, and what those carry. Drag a row onto another to hand it over, onto the top edge of one to "
      "put it in front, or out of the list to put it down.\n\n"
      "A thing is carried by one object at a time and is wherever its carrier is. How many an object can carry "
      "follows from its type, and what it carries may unlock more.");
  }
  if (slots == 0 and pr.game_objects[index].equipment_count == 0)
  {
    ImGui::TextDisabled("%s carries nothing", pr.game_objects[index].type.c_str());
    return;
  }
  ImGui::TextDisabled("%u of %zu slots", static_cast<unsigned>(pr.game_objects[index].equipment_count), slots);
  ImGui::SameLine();
  ImGui::SetNextItemWidth(-1.0F);
  give_combo(app, index);
  TreeEdit edit;
  memory::Scope scope{app.memory.frame};
  ImGui::PushID("equipment");
  Rows rows = memory::make_vector<Row>(app.memory.frame);
  append_object(pr, rows, index, kNoGameObject, 0, 0);
  const Name here = open_level_name(app);
  for (const Row& row : rows)
  {
    draw_row(app, row, here, edit);
  }
  ImGui::PopID();
  apply_tree_edit(app, edit);
}

void game_object_map_menu(App& app)
{
  const std::size_t index = selected_game_object(app);
  if (index == kNoGameObject or !ImGui::BeginPopup(kMapMenu))
  {
    return;
  }
  TreeEdit edit;
  object_menu(app, Row{.kind = app.project->game_objects[index].kind, .index = index}, edit);
  ImGui::EndPopup();
  apply_tree_edit(app, edit);
}

void game_objects_window(App& app)
{
  GameObjectWindow& w = app.game_object;
  // A field that was being typed in may not have been drawn since, to say that it is done with
  if (w.text.object != kNoGameObject and !ImGui::IsAnyItemActive())
  {
    commit_text_edit(app);
  }
  // Reaching for the tool is asking what to place with it, and this is where that is said
  if (app.tool == Tool::kObject and w.last_tool != Tool::kObject)
  {
    w.open = true;
  }
  w.last_tool = app.tool;
  if (!w.open)
  {
    return;
  }
  ImGui::SetNextWindowSize(ImVec2{380, 520}, ImGuiCond_FirstUseEver);
  if (!ImGui::Begin("Game objects", &w.open))
  {
    ImGui::End();
    return;
  }
  // skip_while_busy ends the window itself, so this must not end it again
  if (skip_while_busy(app))
  {
    return;
  }
  project::Project& pr = *app.project;

  if (ImGui::Button("New..."))
  {
    ImGui::OpenPopup("New object");
  }
  ImGui::SetItemTooltip("Make one in the middle of the view");
  if (ImGui::BeginPopup("New object"))
  {
    for (const GameObjectKind kind : kKinds)
    {
      if (kind == GameObjectKind::kLight)
      {
        new_object_items(app, kind);
      }
      else if (ImGui::BeginMenu(kind == GameObjectKind::kObject ? "Object" : "Static"))
      {
        new_object_items(app, kind);
        ImGui::EndMenu();
      }
    }
    ImGui::EndPopup();
  }
  ImGui::SameLine();
  if (ImGui::Button("Import..."))
  {
    open_file_dialog(app, FileAction::kLoadObjects);
  }
  ImGui::SetItemTooltip("Read objects from a file, or from a game config of gft's that has some");
  ImGui::SameLine();
  ImGui::BeginDisabled(pr.game_objects.empty());
  if (ImGui::Button("Export..."))
  {
    open_file_dialog(app, FileAction::kSaveObjects);
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  ImGui::Checkbox("Every level", &w.all_levels);
  ImGui::SameLine();
  info_button(
    "objects",
    "Everything standing in the level: objects (which move, are carried or act), statics (fixed in place) and "
    "lights. Right-click a row to edit, clone or scatter it, or double-click it for its properties; the same menu is "
    "on the map with the Select tool.\n\n"
    "Drag an object onto another to have it carried, onto the top edge of a carried one to put it in front, and "
    "onto the empty part of the list to put it down. Drag anything onto a folder to file it there. Folders are for "
    "finding things here; the game knows nothing of them.");
  // The section it opens is only worth its room while something is being placed
  if (app.tool == Tool::kObject)
  {
    place_section(app);
  }

  if (app.project_path.empty() and !pr.game_objects.empty())
  {
    // A bare level file has nowhere for them, so saving it alone would leave them behind
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{0.95F, 0.80F, 0.40F, 1.0F});
    ImGui::TextWrapped("Objects are saved with a project, and this level has none yet: File > New project makes one.");
    ImGui::PopStyleColor();
  }
  ImGui::SetNextItemWidth(-1.0F);
  ImGui::InputTextWithHint(
    "##filter", "Filter by name, type, folder or animations", w.filter.data, w.filter.capacity());

  memory::Scope scope{app.memory.frame};
  TreeEdit edit;
  ImGui::BeginChild("##game_object_list", ImVec2{0.0F, 0.0F}, ImGuiChildFlags_Borders);
  ImGui::PushID("game_objects");
  // Picked somewhere else, such as on the map: bring its row into view
  const std::size_t selected = selected_game_object(app);
  const bool reveal = selected != w.shown and selected != kNoGameObject;
  w.shown = selected;
  if (reveal)
  {
    open_to(pr, selected);
  }
  const Rows rows = lay_out(app, app.memory.frame);
  // Tall enough for a picture worth looking at
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2{ImGui::GetStyle().FramePadding.x, 5.0F});
  const float height = ImGui::GetFrameHeightWithSpacing();
  if (reveal)
  {
    const auto found = std::find_if(rows.begin(), rows.end(), [selected](const Row& r) { return r.index == selected; });
    const float top = static_cast<float>(found - rows.begin()) * height;
    if (
      found != rows.end() and
      (top < ImGui::GetScrollY() or top + height > ImGui::GetScrollY() + ImGui::GetWindowHeight()))
    {
      ImGui::SetScrollY(std::max(top - ImGui::GetWindowHeight() * 0.5F, 0.0F));
    }
  }
  const Name here = open_level_name(app);
  ImGuiListClipper clipper;
  clipper.Begin(static_cast<int>(rows.size()), height);
  while (clipper.Step())
  {
    for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
    {
      draw_row(app, rows[static_cast<std::size_t>(i)], here, edit);
    }
  }
  ImGui::PopStyleVar();
  ImGui::PopID();
  w.rows = rows.size();
  // The rest of the list is a drop target too: what is let go of over nothing is put down
  const ImVec2 rest = ImGui::GetContentRegionAvail();
  ImGui::Dummy(ImVec2{std::max(rest.x, 1.0F), std::max(rest.y, ImGui::GetTextLineHeight())});
  if (ImGui::BeginDragDropTarget())
  {
    if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kDragType); payload != nullptr)
    {
      edit = TreeEdit{TreeEdit::What::kPutDown, *static_cast<const std::size_t*>(payload->Data)};
    }
    ImGui::EndDragDropTarget();
  }
  ImGui::EndChild();
  apply_tree_edit(app, edit);
  ImGui::End();
}

}  // namespace lvl::editor
