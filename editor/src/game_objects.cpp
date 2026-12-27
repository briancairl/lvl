/**
 * @copyright 2026-present Brian Cairl
 *
 * @file game_objects.cpp
 *
 * The Game objects window: the characters, items, trees, doors and lights of the project's levels.
 *
 * They are the project's and each is assigned to a level (see level/game_object.hpp), so what this
 * lists is the open level's by default and every level's on request. What is placed is drawn on the
 * map as the game first draws it -- the first frame of the sequence it stands still in -- by the same
 * lookups the game makes, so a placement can be judged here rather than by running the game.
 *
 * What an object carries is a tree and is drawn as one, in the listing and in the properties alike:
 * rows are dragged onto each other to hand things over, which is the same edit wherever it is made.
 */

// C++ Standard Library
#include <algorithm>
#include <cmath>
#include <cstdint>

// Dear ImGui
#include <imgui.h>

// LVL
#include "internal.hpp"
#include "lvl/core/logging.hpp"
#include "lvl/project/game_objects.hpp"
#include "lvl/project/paths.hpp"

namespace lvl::editor
{
namespace
{

using namespace level;

constexpr ImVec4 kBad{1.0F, 0.45F, 0.4F, 1.0F};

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
    /// Drop the name in slot <code>slot</code> of <code>carrier</code>, which names nothing
    kForget,
  };
  What what = What::kNone;
  std::size_t child = kNoGameObject;
  std::size_t carrier = kNoGameObject;
  std::size_t slot = kMaxEquipment;
};

bool is_character(const GameObject& object)
{
  return object.type.view() == "Player" or object.type.view() == "NonPlayer";
}

/// "RangedWeapon1" as "ranged_weapon1": what an object of a type is called until it is given a name
Name snake_case(std::string_view type)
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

/// The combo of the types gft has for a kind, keeping one it does not
bool type_combo(const char* label, GameObjectKind kind, Name& type)
{
  if (kind == GameObjectKind::kLight)
  {
    return false;
  }
  bool changed = false;
  const bool unknown = !known_type(kind, type.view());
  if (unknown)
  {
    ImGui::PushStyleColor(ImGuiCol_Text, kBad);
  }
  const bool open = ImGui::BeginCombo(label, type.empty() ? "(none)" : type.c_str());
  if (unknown)
  {
    ImGui::PopStyleColor();
  }
  if (open)
  {
    const auto offer = [&](std::string_view name) {
      if (ImGui::Selectable(name.data(), type == name))
      {
        type.assign(name);
        changed = true;
      }
    };
    if (kind == GameObjectKind::kObject)
    {
      std::for_each(kObjectTypeNames.begin(), kObjectTypeNames.end(), offer);
    }
    else
    {
      std::for_each(kStaticTypeNames.begin(), kStaticTypeNames.end(), offer);
    }
    ImGui::EndCombo();
  }
  return changed;
}

/// The combo of the project's animation sets of the shape a kind plays, keeping one it does not have
bool animations_combo(App& app, const char* label, GameObjectKind kind, Path& animations)
{
  if (kind == GameObjectKind::kLight)
  {
    return false;
  }
  const project::Project& pr = *app.project;
  bool changed = false;
  const bool missing =
    !animations.empty() and project::find_animation_set(pr, animations.view()) == project::kNoAnimationSet;
  if (missing)
  {
    ImGui::PushStyleColor(ImGuiCol_Text, kBad);
  }
  const bool open = ImGui::BeginCombo(label, animations.empty() ? "(none)" : animations.c_str());
  if (missing)
  {
    ImGui::PopStyleColor();
    if (!open)
    {
      ImGui::SetItemTooltip(
        "This project has no animation set of that name, so there is nothing to draw it with here.\n"
        "A path is read by the game as it is; import the file in Object animations to see it.");
    }
  }
  if (open)
  {
    if (ImGui::Selectable("(none)", animations.empty()))
    {
      animations.clear();
      changed = true;
    }
    const AnimationKind wanted = (kind == GameObjectKind::kStatic) ? AnimationKind::kStatic : AnimationKind::kObject;
    std::size_t offered = 0;
    for (const AnimationSet& set : pr.animations)
    {
      if (set.kind != wanted)
      {
        continue;
      }
      ++offered;
      if (ImGui::Selectable(set.name.c_str(), animations == set.name.view()))
      {
        animations.assign(set.name.view());
        changed = true;
      }
      if (ImGui::IsItemHovered())
      {
        GameObject shown = make_game_object(kind);
        shown.animations.assign(set.name.view());
        if (ImGui::BeginTooltip())
        {
          game_object_image(app, shown, 64.0F);
          ImGui::EndTooltip();
        }
      }
    }
    if (offered == 0)
    {
      ImGui::TextDisabled("No %s animation sets: make or import one in Object animations", enum_name(kind).data());
    }
    ImGui::EndCombo();
  }
  return changed;
}

/// The combo of the levels an object can be in: the project's, and the open one before it is saved
bool level_combo(App& app, const char* label, Name& level)
{
  const project::Project& pr = *app.project;
  const Name here = open_level_name(app);
  const bool missing = project::find_level(pr, level.view()) == project::kNoLevel and level != here;
  bool changed = false;
  if (missing)
  {
    ImGui::PushStyleColor(ImGuiCol_Text, kBad);
  }
  const bool open = ImGui::BeginCombo(label, level.empty() ? "(none)" : level.c_str());
  if (missing)
  {
    ImGui::PopStyleColor();
  }
  if (open)
  {
    const auto offer = [&](const Name& name) {
      if (ImGui::Selectable(name.c_str(), level == name))
      {
        level = name;
        changed = true;
      }
    };
    if (project::find_level(pr, here.view()) == project::kNoLevel)
    {
      offer(here);
    }
    for (const project::LevelEntry& entry : pr.levels)
    {
      offer(entry.name);
    }
    ImGui::EndCombo();
  }
  return changed;
}

bool drag_count(const char* label, std::uint32_t& value, float speed = 1.0F)
{
  return ImGui::DragScalar(label, ImGuiDataType_U32, &value, speed);
}

/// A row of 0-255 sliders, one per name
template <std::size_t N>
bool amount_sliders(const std::array<std::string_view, N>& names, std::array<std::uint8_t, N>& values)
{
  bool changed = false;
  for (std::size_t i = 0; i < N; ++i)
  {
    constexpr std::uint8_t kLow = 0;
    constexpr std::uint8_t kHigh = 255;
    changed |= ImGui::SliderScalar(names[i].data(), ImGuiDataType_U8, &values[i], &kLow, &kHigh);
  }
  return changed;
}

/**
 * @brief One of the blocks gft has a default for: a checkbox saying whether this object has its own
 *
 * Off leaves it out of the file, so the object follows the game's default rather than a copy of what
 * that was on the day it was made.
 */
template <typename T, typename FieldsT>
bool optional_block(const char* label, const char* help, std::optional<T>& value, FieldsT&& fields)
{
  ImGui::PushID(label);
  bool on = value.has_value();
  bool changed = false;
  if (ImGui::Checkbox(label, &on))
  {
    value = on ? std::optional<T>{T{}} : std::nullopt;
    changed = true;
  }
  ImGui::SetItemTooltip("%s", help);
  if (value.has_value())
  {
    ImGui::Indent();
    changed |= fields(*value);
    ImGui::Unindent();
  }
  ImGui::PopID();
  return changed;
}

bool light_fields(LightData& light)
{
  bool changed = ImGui::DragFloat("Radius (px)", &light.radius, 0.5F, 0.0F, 4096.0F, "%.0f");
  changed |= ImGui::SliderFloat("Intensity", &light.intensity, 0.0F, 1.0F, "%.2f");
  return changed;
}

/// The blocks only an object has
bool object_blocks(GameObject& object)
{
  bool changed = optional_block("Health", "Without it: 100 of 100.", object.health, [](HealthData& v) {
    bool c = drag_count("Value", v.value);
    c |= drag_count("Total", v.total);
    return c;
  });
  changed |= optional_block(
    "Stamina", "Without it: 1000, used 10 and recovered 5 at a time.", object.stamina, [](StaminaData& v) {
      bool c = drag_count("Total", v.total, 5.0F);
      c |= drag_count("Used", v.used, 5.0F);
      c |= drag_count("Use rate", v.use_rate);
      c |= drag_count("Cooling", v.cooling);
      c |= drag_count("Cooling rate", v.cooling_rate);
      return c;
    });
  changed |=
    optional_block("Speeds", "In world pixels a second. Without it: 10, 25 and 50.", object.speed, [](SpeedData& v) {
      bool c = ImGui::DragFloat("Slow", &v.slow_speed, 0.5F, 0.0F, 4096.0F, "%.1f");
      c |= ImGui::DragFloat("Move", &v.move_speed, 0.5F, 0.0F, 4096.0F, "%.1f");
      c |= ImGui::DragFloat("Fast", &v.fast_speed, 0.5F, 0.0F, 4096.0F, "%.1f");
      return c;
    });
  changed |=
    optional_block("Body", "What the physics pushes. Without it: 1 and 1.", object.physical, [](PhysicalData& v) {
      bool c = drag_count("Mass", v.mass);
      c |= drag_count("Inertia", v.inertia);
      return c;
    });
  changed |= optional_block(
    "Attributes", "Its resistances, and what it lends to whoever carries it.", object.attributes, [](AttributeData& v) {
      bool c = ImGui::DragFloat("Speed bonus", &v.speed_bonus, 0.005F, -1.0F, 4.0F, "%.2f");
      ImGui::SetItemTooltip("Added to the wearer's speed: 0.1 is a tenth faster");
      c |= ImGui::DragScalar("Bonus slots", ImGuiDataType_U8, &v.bonus_equipment_slots, 0.1F);
      ImGui::SetItemTooltip("Equipment slots this unlocks for whoever carries it, as far as their type allows");
      ImGui::SeparatorText("Resistances");
      c |= amount_sliders(kResistanceNames, v.resistances);
      return c;
    });
  changed |= optional_block("Gives off light", "A light that moves with it.", object.light, light_fields);
  changed |= optional_block("Starts moving", "In world pixels a second.", object.velocity, [](VelocityData& v) {
    bool c = ImGui::DragFloat2("Velocity", &v.x, 0.5F);
    c |= ImGui::DragFloat("Spin", &v.angular, 0.01F);
    return c;
  });
  return changed;
}

/// The fields only a static has
bool static_blocks(GameObject& object)
{
  bool changed = false;
  if (ImGui::BeginCombo("Starts", object.action.empty() ? "Active" : object.action.c_str()))
  {
    for (const std::string_view name : kActivityNames)
    {
      if (ImGui::Selectable(name.data(), object.action == name))
      {
        object.action.assign(name);
        changed = true;
      }
    }
    ImGui::EndCombo();
  }
  ImGui::SetItemTooltip("The state it is in when the game starts, and so the sprite drawn for it here");
  char text[decltype(object.description)::capacity() + 1] = {};
  std::copy_n(object.description.c_str(), object.description.size(), text);
  if (ImGui::InputTextMultiline("Description", text, sizeof(text), ImVec2{0.0F, ImGui::GetTextLineHeight() * 4.0F}))
  {
    object.description.assign(text);
    changed = true;
  }
  ImGui::SetItemTooltip("What the player reads when looking at it");
  changed |= optional_block(
    "Applies statuses", "What touching it does to whoever does.", object.status_applied, [](StatusData& v) {
      bool c = drag_count("Charge-up", v.chargeup);
      c |= amount_sliders(kStatusNames, v.effects);
      return c;
    });
  return changed;
}

/// Takes a dropped row on the item just drawn, saying why not where it cannot be
void equip_drop_target(App& app, std::size_t index, std::size_t carrier, std::size_t slot, TreeEdit& edit)
{
  if (!ImGui::BeginDragDropTarget())
  {
    return;
  }
  const ImVec2 lo = ImGui::GetItemRectMin();
  const ImVec2 hi = ImGui::GetItemRectMax();
  // The top of a carried row means "in front of this one"; the rest of it means "give it to this one"
  const bool before = carrier != kNoGameObject and ImGui::GetMousePos().y < lo.y + (hi.y - lo.y) * 0.35F;
  const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(
    kDragType, ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect);
  if (payload != nullptr)
  {
    const std::size_t child = *static_cast<const std::size_t*>(payload->Data);
    const std::size_t to = before ? carrier : index;
    const Status can = (child == index) ? Status::okay() : project::can_equip(*app.project, to, child);
    ImDrawList* const draw = ImGui::GetWindowDrawList();
    const ImU32 color = ImGui::GetColorU32(ImGuiCol_DragDropTarget);
    if (!can.ok)
    {
      ImGui::SetTooltip("%s", can.message.c_str());
    }
    else if (child != index and before)
    {
      draw->AddLine(lo, ImVec2{hi.x, lo.y}, color, 2.0F);
    }
    else if (child != index)
    {
      draw->AddRect(lo, hi, color, 0.0F, 0, 2.0F);
    }
    if (payload->IsDelivery() and can.ok and child != index)
    {
      edit = TreeEdit{TreeEdit::What::kEquip, child, to, before ? slot : kMaxEquipment};
    }
  }
  ImGui::EndDragDropTarget();
}

void row_menu(App& app, std::size_t index, std::size_t carrier, std::size_t slot, TreeEdit& edit)
{
  if (!ImGui::BeginPopupContextItem())
  {
    return;
  }
  project::Project& pr = *app.project;
  GameObject& object = pr.game_objects[index];
  ImGui::TextDisabled("%s '%s'", enum_name(object.kind).data(), object.name.c_str());
  ImGui::Separator();
  const Name& level = pr.game_objects[project::root_of(pr, index)].level;
  const bool here = level == open_level_name(app);
  if (ImGui::MenuItem("Center the view on it", nullptr, false, here))
  {
    center_view_on_object(app, index);
  }
  if (ImGui::MenuItem("Properties..."))
  {
    select_game_object(app, index);
    app.properties_window = true;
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
    if (carrier == kNoGameObject and ImGui::MenuItem("Move it to this level"))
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
  if (ImGui::MenuItem("Duplicate"))
  {
    edit = TreeEdit{TreeEdit::What::kDuplicate, index};
  }
  ImGui::SetItemTooltip("With copies of everything it carries");
  if (ImGui::MenuItem("Place more like it"))
  {
    place_more_like(app, index);
  }
  if (carrier != kNoGameObject)
  {
    ImGui::Separator();
    if (ImGui::MenuItem("Move up", nullptr, false, slot > 0))
    {
      edit = TreeEdit{TreeEdit::What::kEquip, index, carrier, slot - 1};
    }
    if (ImGui::MenuItem("Move down", nullptr, false, slot + 1 < pr.game_objects[carrier].equipment_count))
    {
      // In front of the one after the next, which is where it is once this one has left
      edit = TreeEdit{TreeEdit::What::kEquip, index, carrier, slot + 2};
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
  ImGui::EndPopup();
}

/// One object's row and, under it, what it carries
void tree_row(App& app, std::size_t index, std::size_t carrier, std::size_t slot, std::size_t depth, TreeEdit& edit)
{
  project::Project& pr = *app.project;
  const GameObject& object = pr.game_objects[index];
  ImGui::PushID(static_cast<int>(index));
  if (delete_button("Delete it"))
  {
    request_delete_game_object(app, index);
  }
  if (object.kind != GameObjectKind::kLight)
  {
    game_object_image(app, object, ImGui::GetTextLineHeight());
    ImGui::SameLine();
  }
  ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth |
    ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_OpenOnDoubleClick;
  // Two that carry each other, which only a file can say, would otherwise be drawn for ever
  const bool deeper = object.equipment_count > 0 and depth < 8;
  flags |= deeper ? 0 : (ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen);
  flags |= (selected_game_object(app) == index) ? ImGuiTreeNodeFlags_Selected : 0;
  const FixedString<192> problem = game_object_problem(app, index);
  if (!problem.empty())
  {
    ImGui::PushStyleColor(ImGuiCol_Text, kBad);
  }
  const bool elsewhere =
    carrier == kNoGameObject and app.game_object.all_levels and object.level != open_level_name(app);
  const bool open = ImGui::TreeNodeEx(
    "##row",
    flags,
    "%s  (%s%s%s)",
    object.name.c_str(),
    object.kind == GameObjectKind::kLight ? "light" : object.type.c_str(),
    elsewhere ? ", in " : "",
    !elsewhere               ? ""
      : object.level.empty() ? "no level"
                             : object.level.c_str());
  if (!problem.empty())
  {
    ImGui::PopStyleColor();
    ImGui::SetItemTooltip("%s", problem.c_str());
  }
  if (ImGui::IsItemClicked() and !ImGui::IsItemToggledOpen())
  {
    select_game_object(app, index);
    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
    {
      app.properties_window = true;
    }
  }
  if (object.kind == GameObjectKind::kObject)
  {
    if (!is_character(object) and ImGui::BeginDragDropSource())
    {
      ImGui::SetDragDropPayload(kDragType, &index, sizeof(index));
      game_object_image(app, object, 32.0F);
      ImGui::SameLine();
      ImGui::TextUnformatted(object.name.c_str());
      ImGui::EndDragDropSource();
    }
    equip_drop_target(app, index, carrier, slot, edit);
  }
  row_menu(app, index, carrier, slot, edit);
  if (deeper and open)
  {
    for (std::size_t i = 0; i < object.equipment_count; ++i)
    {
      const std::size_t child = project::find_game_object(pr, GameObjectKind::kObject, object.equipment[i].view());
      if (child != kNoGameObject)
      {
        tree_row(app, child, index, i, depth + 1, edit);
        continue;
      }
      ImGui::PushID("missing");
      ImGui::PushID(static_cast<int>(i));
      if (delete_button("Forget it"))
      {
        edit = TreeEdit{TreeEdit::What::kForget, kNoGameObject, index, i};
      }
      ImGui::TextColored(kBad, "%s  (not in this project)", object.equipment[i].c_str());
      ImGui::PopID();
      ImGui::PopID();
    }
    ImGui::TreePop();
  }
  ImGui::PopID();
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
    project::unequip(pr, edit.child);
    break;
  case TreeEdit::What::kDuplicate:
    duplicate_game_object(app, edit.child);
    return;
  case TreeEdit::What::kForget:
    if (edit.carrier < pr.game_objects.size())
    {
      erase_equipment(pr.game_objects[edit.carrier], edit.slot);
    }
    break;
  }
  app.project_modified = true;
}

/// "Give it something...": what there is that it could carry, and new things to carry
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
    if (project::carrier_of(pr, i) == index or !project::can_equip(pr, index, i).ok)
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
    made.name = project::unique_game_object_name(pr, GameObjectKind::kObject, snake_case(type).view());
    given = project::add_game_object(pr, made);
    if (given == kNoGameObject)
    {
      report(app, Status::error("the project already holds %zu objects", kMaxGameObjects));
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

/// What the object in hand carries, as a tree to rearrange
void equipment_section(App& app, std::size_t index)
{
  project::Project& pr = *app.project;
  const std::size_t slots = project::equipment_slots(pr, index);
  info_header(
    "Equipment",
    "What it carries, and what those carry. Drag a row onto another to hand it over, onto the top edge of one to "
    "put it in front, or out of the list to put it down.\n\n"
    "A thing is carried by one object at a time and is wherever its carrier is. How many an object can carry "
    "follows from its type, and what it carries may unlock more.");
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
  ImGui::PushID("equipment");
  tree_row(app, index, kNoGameObject, 0, 0, edit);
  ImGui::PopID();
  apply_tree_edit(app, edit);
}

/// The indices of what stands in the open level (or, with <code>all</code>, anywhere), carried things left out
memory::Vector<std::size_t> standing(const App& app, memory::Arena& arena, bool all)
{
  const project::Project& pr = *app.project;
  const Name here = open_level_name(app);
  auto carried = memory::make_vector<std::uint8_t>(arena);
  carried.resize(pr.game_objects.size(), 0);
  for (std::size_t i = 0; i < pr.game_objects.size(); ++i)
  {
    for (std::size_t s = 0; s < pr.game_objects[i].equipment_count; ++s)
    {
      const std::size_t child =
        project::find_game_object(pr, GameObjectKind::kObject, pr.game_objects[i].equipment[s].view());
      if (child != kNoGameObject and child != i)
      {
        carried[child] = 1;
      }
    }
  }
  auto out = memory::make_vector<std::size_t>(arena);
  out.reserve(pr.game_objects.size());
  for (std::size_t i = 0; i < pr.game_objects.size(); ++i)
  {
    // Two that carry each other have no carrier above them; the root is itself, so both are listed
    const bool root = carried[i] == 0 or project::root_of(pr, i) == i;
    if (root and (all or pr.game_objects[i].level == here))
    {
      out.push_back(i);
    }
  }
  return out;
}

/// Half the size of what an object is drawn as, in world pixels
ImVec2 half_extent(const App& app, const GameObject& object)
{
  const project::Project& pr = *app.project;
  if (const project::RestSprite rest = project::rest_sprite(pr, object); rest.found())
  {
    const SpriteSheet& sheet = pr.sprites[rest.sequence.sheet];
    SpriteFrame frame;
    if (sequence_frame(sheet, sheet.sequences[rest.sequence.sequence], 0, frame) and !frame.rect.empty())
    {
      return ImVec2{
        static_cast<float>(frame.rect.w) * 0.5F * rest.entry.frame_scaling,
        static_cast<float>(frame.rect.h) * 0.5F * rest.entry.frame_scaling};
    }
  }
  const Settings& s = app.level->settings;
  const float shrink = (object.kind == GameObjectKind::kLight) ? 0.35F : 0.5F;
  return ImVec2{static_cast<float>(s.cell_width) * shrink, static_cast<float>(s.cell_height) * shrink};
}

/// The texture of the image an atlas path names, uploaded once; nullptr while it cannot be
const Texture* sprite_texture(App& app, const Path& atlas)
{
  SpriteTexture* free_slot = nullptr;
  for (SpriteTexture& slot : app.sprite_textures)
  {
    if (slot.atlas == atlas)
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
  free_slot->failed = true;
  Path absolute;
  Status status = project::resolve(app.project->root.view(), atlas.view(), absolute);
  if (status.ok)
  {
    memory::Scope scope{app.memory.jobs};
    image::Image image;
    status = image::load(absolute.c_str(), app.memory.jobs, image);
    if (status.ok)
    {
      upload(free_slot->texture, image);
      free_slot->failed = false;
    }
  }
  if (!status.ok)
  {
    LVL_LOG_WARN() << "Sprite atlas '" << atlas.c_str() << "': " << status.message.c_str();
  }
  return free_slot->failed ? nullptr : &free_slot->texture;
}

/// The still an object is drawn as: its texture and corners in it, already flipped, and its tint
struct Still
{
  const Texture* texture = nullptr;
  ImVec2 uv0;
  ImVec2 uv1;
  ImU32 tint = IM_COL32_WHITE;
};

Still still_of(App& app, const GameObject& object)
{
  Still out;
  const project::Project& pr = *app.project;
  const project::RestSprite rest = project::rest_sprite(pr, object);
  if (!rest.found())
  {
    return out;
  }
  const SpriteSheet& sheet = pr.sprites[rest.sequence.sheet];
  SpriteFrame frame;
  if (!sequence_frame(sheet, sheet.sequences[rest.sequence.sequence], 0, frame) or frame.rect.empty())
  {
    return out;
  }
  out.texture = sprite_texture(app, sheet.atlas);
  if (out.texture == nullptr)
  {
    return out;
  }
  const float w = static_cast<float>(out.texture->width);
  const float h = static_cast<float>(out.texture->height);
  out.uv0 = ImVec2{static_cast<float>(frame.rect.x) / w, static_cast<float>(frame.rect.y) / h};
  out.uv1 =
    ImVec2{static_cast<float>(frame.rect.x + frame.rect.w) / w, static_cast<float>(frame.rect.y + frame.rect.h) / h};
  if (frame.flip_x)
  {
    std::swap(out.uv0.x, out.uv1.x);
  }
  if (frame.flip_y)
  {
    std::swap(out.uv0.y, out.uv1.y);
  }
  // gft's tint is 0xRRGGBBAA, and ImGui's has its channels the other way round
  const std::uint32_t t = rest.entry.frame_tint;
  out.tint = IM_COL32((t >> 24) & 0xFFU, (t >> 16) & 0xFFU, (t >> 8) & 0xFFU, t & 0xFFU);
  return out;
}

}  // namespace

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
  return project::check_game_object(*app.project, index, open_level_name(app).view());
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
  project::Project& pr = *app.project;
  GameObject object = app.game_object.prototype;
  const std::string_view base = !object.name.empty() ? object.name.view()
    : !object.animations.empty()                     ? project::stem(object.animations.view())
                                                     : std::string_view{};
  object.name = project::unique_game_object_name(
    pr,
    object.kind,
    !base.empty()                             ? base
      : object.kind == GameObjectKind::kLight ? std::string_view{"light"}
                                              : snake_case(object.type.view()).view());
  object.level = open_level_name(app);
  object.x = cell_x * static_cast<float>(app.level->settings.cell_width);
  object.y = cell_y * static_cast<float>(app.level->settings.cell_height);
  const std::size_t index = project::add_game_object(pr, object);
  if (index == kNoGameObject)
  {
    report(app, Status::error("the project already holds %zu objects", kMaxGameObjects));
    return index;
  }
  select_game_object(app, index);
  app.project_modified = true;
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
  // One sword is not in two hands, and what this build cannot read lives in the project's memory
  prototype.equipment = {};
  prototype.equipment_count = 0;
  prototype.extra = {};
  app.tool = Tool::kObject;
}

std::size_t duplicate_game_object(App& app, std::size_t index)
{
  project::Project& pr = *app.project;
  const std::size_t copy = project::duplicate_game_object(pr, index);
  if (copy == kNoGameObject)
  {
    report(app, Status::error("the project has no room for another %zu", kMaxGameObjects));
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

std::size_t game_object_at(App& app, float cell_x, float cell_y)
{
  memory::Scope scope{app.memory.frame};
  const Settings& s = app.level->settings;
  const float x = cell_x * static_cast<float>(s.cell_width);
  const float y = cell_y * static_cast<float>(s.cell_height);
  const auto order = game_object_draw_order(app, app.memory.frame);
  // Last drawn first, since that is the one on top
  for (std::size_t n = order.size(); n > 0; --n)
  {
    const GameObject& object = app.project->game_objects[order[n - 1]];
    const ImVec2 half = half_extent(app, object);
    if (std::abs(object.x - x) <= half.x and std::abs(object.y - y) <= half.y)
    {
      return order[n - 1];
    }
  }
  return kNoGameObject;
}

memory::Vector<std::size_t> game_object_draw_order(const App& app, memory::Arena& arena)
{
  auto order = standing(app, arena, false);
  const auto& objects = app.project->game_objects;
  std::stable_sort(order.begin(), order.end(), [&objects](std::size_t a, std::size_t b) {
    const bool light_a = objects[a].kind == GameObjectKind::kLight;
    const bool light_b = objects[b].kind == GameObjectKind::kLight;
    return (light_a != light_b) ? light_b : objects[a].y < objects[b].y;
  });
  return order;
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
  const ImVec2 half = half_extent(app, object);
  const ImVec2 reach{half.x * scale.x, half.y * scale.y};
  if (object.light.has_value() and object.light->radius > 0.0F)
  {
    const ImVec2 radius{object.light->radius * scale.x, object.light->radius * scale.y};
    const float strength = std::clamp(object.light->intensity, 0.0F, 1.0F) * alpha;
    draw->AddEllipseFilled(center, radius, IM_COL32(255, 220, 130, static_cast<int>(26.0F * strength)));
    draw->AddEllipse(center, radius, IM_COL32(255, 220, 130, static_cast<int>(150.0F * alpha)));
  }
  if (object.kind == GameObjectKind::kLight)
  {
    const float r = std::max(std::min(reach.x, reach.y), 3.0F);
    draw->AddCircleFilled(center, r, IM_COL32(255, 225, 130, static_cast<int>(230.0F * alpha)));
    draw->AddCircle(center, r, IM_COL32(90, 60, 10, static_cast<int>(255.0F * alpha)));
  }
  else
  {
    // Rotated about its middle, as the game does
    const float c = std::cos(object.angle);
    const float s = std::sin(object.angle);
    const auto corner = [&](float x, float y) {
      return ImVec2{center.x + x * reach.x * c - y * reach.y * s, center.y + x * reach.x * s + y * reach.y * c};
    };
    const ImVec2 p[4] = {corner(-1, -1), corner(1, -1), corner(1, 1), corner(-1, 1)};
    if (const Still still = still_of(app, object); still.texture != nullptr)
    {
      const ImU32 a = static_cast<ImU32>(static_cast<float>(still.tint >> IM_COL32_A_SHIFT) * alpha);
      draw->AddImageQuad(
        texture_id(*still.texture),
        p[0],
        p[1],
        p[2],
        p[3],
        still.uv0,
        ImVec2{still.uv1.x, still.uv0.y},
        still.uv1,
        ImVec2{still.uv0.x, still.uv1.y},
        (still.tint & ~IM_COL32_A_MASK) | (a << IM_COL32_A_SHIFT));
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

void game_object_image(App& app, const GameObject& object, float height)
{
  const Still still = still_of(app, object);
  if (still.texture == nullptr)
  {
    ImGui::Dummy(ImVec2{height, height});
    return;
  }
  const ImVec2 half = half_extent(app, object);
  // Fitted to a square, so that rows of them line up whatever shape each is
  const float scale = height * 0.5F / std::max(half.x, half.y);
  const ImVec2 p0 = ImGui::GetCursorScreenPos();
  const ImVec2 mid{p0.x + height * 0.5F, p0.y + height * 0.5F};
  ImGui::Dummy(ImVec2{height, height});
  ImGui::GetWindowDrawList()->AddImage(
    texture_id(*still.texture),
    ImVec2{mid.x - half.x * scale, mid.y - half.y * scale},
    ImVec2{mid.x + half.x * scale, mid.y + half.y * scale},
    still.uv0,
    still.uv1,
    still.tint);
}

void release_sprite_textures(App& app)
{
  for (SpriteTexture& slot : app.sprite_textures)
  {
    // The texture itself is kept, to be uploaded over
    slot.atlas.clear();
    slot.failed = false;
  }
}

void game_object_fields(App& app, std::size_t index)
{
  project::Project& pr = *app.project;
  GameObjectWindow& w = app.game_object;
  GameObject& object = pr.game_objects[index];
  bool changed = false;

  if (const FixedString<192> problem = game_object_problem(app, index); !problem.empty())
  {
    ImGui::PushStyleColor(ImGuiCol_Text, kBad);
    ImGui::TextWrapped("%s", problem.c_str());
    ImGui::PopStyleColor();
  }
  game_object_image(app, object, 64.0F);

  // Applied once typing ends rather than per letter: the names on the way to the one meant may be
  // other objects', and everything carrying this one is rewritten with it
  if (w.renaming != index)
  {
    w.rename = object.name;
  }
  input_text("Name", w.rename);
  if (ImGui::IsItemActive())
  {
    w.renaming = index;
  }
  if (ImGui::IsItemDeactivated())
  {
    rename_game_object(app, index, w.rename.view());
    w.renaming = kNoGameObject;
  }

  const std::size_t carrier = project::carrier_of(pr, index);
  if (carrier != kNoGameObject)
  {
    ImGui::Text("Carried by '%s'", pr.game_objects[carrier].name.c_str());
    ImGui::SameLine();
    if (ImGui::SmallButton("Select"))
    {
      select_game_object(app, carrier);
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Put down"))
    {
      project::unequip(pr, index);
      changed = true;
    }
  }
  else
  {
    changed |= level_combo(app, "Level", object.level);
    ImGui::SetItemTooltip("Where it is until something in the game moves it. It is only seen and only acts\n"
                          "while the player is in the same level, and is kept as it was meanwhile.");
    changed |= ImGui::DragFloat2("Position (px)", &object.x, 0.5F, 0.0F, 0.0F, "%.1f");
    ImGui::SetItemTooltip(
      "In world pixels, as the game measures it. Here a cell is %d x %d.",
      app.level->settings.cell_width,
      app.level->settings.cell_height);
    if (object.level == open_level_name(app) and ImGui::SmallButton("Center the view on it"))
    {
      center_view_on_object(app, index);
    }
  }
  if (object.kind == GameObjectKind::kLight)
  {
    LightData light = object.light.value_or(LightData{});
    if (light_fields(light))
    {
      object.light = light;
      changed = true;
    }
  }
  else
  {
    changed |= ImGui::SliderAngle("Rotation", &object.angle, -180.0F, 180.0F);
    changed |= type_combo("Type", object.kind, object.type);
    changed |= animations_combo(app, "Animations", object.kind, object.animations);
    changed |= input_text("Label", object.label);
    ImGui::SetItemTooltip("What the player is shown");
    changed |= input_text("Material", object.material);
    ImGui::SetItemTooltip("One of the game's materials: what it sounds like");
    if (carrier == kNoGameObject)
    {
      changed |= input_text("Spawn at", object.spawn);
      ImGui::SetItemTooltip("The name or type of a marker to start at instead of the position above.\n"
                            "Empty starts it where it is placed.");
    }
    if (object.kind == GameObjectKind::kObject)
    {
      equipment_section(app, index);
      // Handing things about, or renaming, may have moved the list this one is in
      if (index >= pr.game_objects.size())
      {
        return;
      }
      ImGui::SeparatorText("Properties");
      changed |= object_blocks(pr.game_objects[index]);
    }
    else
    {
      ImGui::SeparatorText("Properties");
      changed |= static_blocks(object);
    }
  }
  if (const std::string_view extra = pr.game_objects[index].extra; !extra.empty())
  {
    ImGui::SeparatorText("Also in its file");
    ImGui::TextWrapped("%.*s", static_cast<int>(extra.size()), extra.data());
    ImGui::SetItemTooltip("Settings of the game's that this build of lvl has no field for. They are kept as they are.");
  }
  ImGui::Separator();
  if (ImGui::Button("Delete"))
  {
    request_delete_game_object(app, index);
  }
  app.project_modified |= changed;
}

bool rename_game_object(App& app, std::size_t index, std::string_view name)
{
  if (index >= app.project->game_objects.size() or app.project->game_objects[index].name == name)
  {
    return true;
  }
  const Status s = project::rename_game_object(*app.project, index, name);
  if (!s.ok)
  {
    report(app, s);
    return false;
  }
  app.project_modified = true;
  return true;
}

void game_objects_window(App& app)
{
  GameObjectWindow& w = app.game_object;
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

  info_header(
    "Place",
    "The characters, items, trees, doors and lights of the game. Choose what to place, then click the map with the "
    "Object tool (O).\n\n"
    "They belong to the project and are each assigned to a level: the game shows one, and lets it act, only while "
    "the player is in that level, and keeps it as it was meanwhile. Something carried goes where its carrier goes.");
  GameObject& next = w.prototype;
  if (enum_combo("Kind", next.kind))
  {
    next = make_game_object(next.kind);
  }
  type_combo("Type", next.kind, next.type);
  animations_combo(app, "Animations", next.kind, next.animations);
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
  const bool placing = app.tool == Tool::kObject;
  if (ImGui::Button(placing ? "Stop placing" : "Place on the map"))
  {
    app.tool = placing ? Tool::kSelect : Tool::kObject;
    w.last_tool = app.tool;
  }

  if (app.project_path.empty() and !pr.game_objects.empty())
  {
    // A bare level file has nowhere for them, so saving it alone would leave them behind
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{0.95F, 0.80F, 0.40F, 1.0F});
    ImGui::TextWrapped("Objects are saved with a project, and this level has none yet: File > New project makes one.");
    ImGui::PopStyleColor();
  }
  info_header(
    "Objects",
    "Double-click a row for its properties, or right-click it for more. Drag a row onto another to have it carried, "
    "onto the top edge of a carried one to put it in front, and onto the empty part of the list to put it down.");
  ImGui::Checkbox("Every level", &w.all_levels);
  ImGui::SameLine();
  if (ImGui::SmallButton("Import..."))
  {
    open_file_dialog(app, FileAction::kLoadObjects);
  }
  ImGui::SetItemTooltip("Read objects from a file, or from a game config of gft's that has some");
  ImGui::SameLine();
  ImGui::BeginDisabled(pr.game_objects.empty());
  if (ImGui::SmallButton("Export..."))
  {
    open_file_dialog(app, FileAction::kSaveObjects);
  }
  ImGui::EndDisabled();

  memory::Scope scope{app.memory.frame};
  const auto rows = standing(app, app.memory.frame, w.all_levels);
  TreeEdit edit;
  ImGui::BeginChild("##game_object_list", ImVec2{0.0F, 0.0F}, ImGuiChildFlags_Borders);
  ImGui::PushID("game_objects");
  for (const std::size_t index : rows)
  {
    tree_row(app, index, kNoGameObject, 0, 0, edit);
  }
  ImGui::PopID();
  if (rows.empty())
  {
    ImGui::TextDisabled(pr.game_objects.empty() ? "None yet: the Object tool (O) places one" : "None in this level");
  }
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
