// Temporary diagnostics for locating model and portrait targets while developing local visual overrides. Disabled
// by default; enable debug_visual_officer or debug_visual_ship to log only that category's visual details.

#include "config.h"
#include "features/features.h"
#include "file.h"

#include "game/fleet.h"
#include "game/officers.h"
#include "game/scan.h"

#include <il2cpp/hook.h>
#include <il2cpp/il2cpp.h>
#include <spdlog/spdlog.h>
#include <unity/core.h>
#include <unity/tracker.h>
#include <unity/ui.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <format>
#include <string>
#include <string_view>
#include <vector>
#include <unordered_map>
#include <unordered_set>

namespace
{
Throttle scan_throttle{std::chrono::seconds(3)};
constexpr size_t kRuntimeCallCapacity = 1'000'000;
std::array<std::atomic<const MethodInfo*>, kRuntimeCallCapacity> runtime_calls{};
std::array<std::atomic<uint8_t>, kRuntimeCallCapacity> runtime_call_phases{};
std::atomic_size_t runtime_call_count{};
std::atomic_size_t runtime_call_dropped{};
size_t runtime_call_written{};
bool runtime_capture_active{};
bool metadata_dumped{};
bool runtime_trace_created{};
std::ofstream runtime_call_file;
std::ofstream model_dump_file;
bool model_dump_created{};
std::unordered_set<unity::GameObject*> logged_ship_roots;
std::unordered_set<unity::GameObject*> logged_vengeance_models;
std::unordered_map<unity::GameObject*, int> officer_screen_scans;
std::unordered_map<OfficerWidget*, std::string> logged_officer_widgets;
size_t traced_widget_calls = 0;
bool widget_call_trace_truncated = false;

struct MeshFilterBinding : unity::Component {
  using Class = il2cpp::Class<"UnityEngine.CoreModule", "UnityEngine", "MeshFilter">;
  Il2CppObject* sharedMesh()
  { return Get<"sharedMesh", Il2CppObject*>(); }
};
struct SkinnedMeshRendererBinding : unity::Renderer {
  using Class = il2cpp::Class<"UnityEngine.CoreModule", "UnityEngine", "SkinnedMeshRenderer">;
  Il2CppObject* sharedMesh()
  { return Get<"sharedMesh", Il2CppObject*>(); }
};
struct SpriteBinding : unity::Sprite {
  using Class = il2cpp::Class<"UnityEngine.CoreModule", "UnityEngine", "Sprite">;
  unity::Texture2D* texture()
  { return Get<"texture", unity::Texture2D*>(); }
};
struct SpriteRendererBinding : unity::Renderer {
  using Class = il2cpp::Class<"UnityEngine.CoreModule", "UnityEngine", "SpriteRenderer">;
  SpriteBinding* sprite()
  { return Get<"sprite", SpriteBinding*>(); }
  int32_t sortingOrder()
  { return Get<"sortingOrder", int32_t>(); }
  int32_t sortingLayerId()
  { return Get<"sortingLayerID", int32_t>(); }
};

struct PlanetaryModuleLoadInput : il2cpp::Object {
  using Class = il2cpp::Class<"Assembly-CSharp", "Digit.Prime.PlanetaryBase", "PlanetaryModuleLoadInput">;
  int64_t BuildingId()
  { return Get<"BuildingId", int64_t>(); }
  int64_t SpecId()
  { return Get<"SpecId", int64_t>(); }
  int64_t PrefabId()
  { return Get<"PrefabId", int64_t>(); }
  int32_t Level()
  { return Get<"Level", int32_t>(); }
  int32_t Rarity()
  { return Get<"Rarity", int32_t>(); }
};

using PlanetaryModulePopulation = il2cpp::Class<"Assembly-CSharp", "Digit.Prime.PlanetaryBase",
                                                "PlanetaryModulePopulation">;
using PlanetaryBaseDefinition = il2cpp::Class<"Assembly-CSharp", "Digit.Prime.PlanetaryBase",
                                              "PlanetaryBaseDefinition">;

std::unordered_map<ShipAssetBundleResource*, std::string> logged_haven_resources;
std::unordered_set<unity::GameObject*> logged_haven_buildings_roots;
std::unordered_set<unity::GameObject*> logged_haven_scenery_roots;
bool logged_haven_resource_limit_reported = false;

void BeginModelDump(std::string_view scope, std::string_view root)
{
  if (!model_dump_file.is_open()) {
    model_dump_file.open(File::Path("community_patch_model_runtime.txt", true),
                         std::ios::out | (model_dump_created ? std::ios::app : std::ios::trunc));
    if (!model_dump_file) {
      spdlog::warn("[VisualDebug] could not open model runtime dump");
      return;
    }
    model_dump_created = true;
  }
  model_dump_file << "\n=== scope=" << scope << " root='" << root << "' ===\n";
}

void DumpRendererAssets(unity::GameObject* object, std::string_view path)
{
  if (!model_dump_file.is_open())
    return;
  auto* renderer = object->GetComponent<unity::Renderer>();
  if (!unity::Alive(renderer))
    return;
  const std::string_view type_name = renderer->klass && renderer->klass->name ? renderer->klass->name : "Renderer";
  Il2CppObject* mesh = nullptr;
  if (type_name.find("SkinnedMeshRenderer") != std::string_view::npos)
    mesh = static_cast<SkinnedMeshRendererBinding*>(renderer)->sharedMesh();
  else if (auto* filter = object->GetComponent<MeshFilterBinding>(); unity::Alive(filter))
    mesh = filter->sharedMesh();

  model_dump_file << "renderer type=" << type_name << " object='" << object->Name() << "' path='" << path << "'";
  if (unity::Alive(mesh)) {
    auto* mesh_object = static_cast<il2cpp::Object*>(mesh);
    model_dump_file << " mesh='" << il2cpp::ToUtf8(mesh_object->Get<"name", Il2CppString*>()) << "'"
                    << " mesh_ptr=" << mesh << " vertices=" << mesh_object->Get<"vertexCount", int32_t>()
                    << " submeshes=" << mesh_object->Get<"subMeshCount", int32_t>();
  } else {
    model_dump_file << " mesh=<none>";
  }
  model_dump_file << " materials=[";
  bool first = true;
  for (auto* material : il2cpp::Items(renderer->sharedMaterials())) {
    if (!unity::Alive(material))
      continue;
    if (!first)
      model_dump_file << ", ";
    first = false;
    model_dump_file << "'" << material->Name() << "'";
  }
  model_dump_file << "]";
  if (type_name.find("SpriteRenderer") != std::string_view::npos) {
    auto* sprite_renderer = static_cast<SpriteRendererBinding*>(renderer);
    auto* sprite = sprite_renderer->sprite();
    const auto sprite_name = unity::Alive(sprite) ? il2cpp::ToUtf8(sprite->Get<"name", Il2CppString*>())
                                                   : std::string{"<none>"};
    model_dump_file << " sprite='" << sprite_name
                    << "' sorting_layer_id=" << sprite_renderer->sortingLayerId()
                    << " sorting_order=" << sprite_renderer->sortingOrder();
    if (unity::Alive(sprite)) {
      auto* texture = sprite->texture();
      model_dump_file << " pixels_per_unit=" << sprite->pixelsPerUnit();
      if (unity::Alive(texture))
        model_dump_file << " texture_size=" << texture->width() << "x" << texture->height();
    }
  }
  if (auto* transform = renderer->transform(); unity::Alive(transform)) {
    const auto position = transform->localPosition();
    const auto rotation = transform->localEulerAngles();
    const auto scale = transform->localScale();
    model_dump_file << " local_pos=(" << position.x << "," << position.y << "," << position.z << ")"
                    << " local_rot=(" << rotation.x << "," << rotation.y << "," << rotation.z << ")"
                    << " local_scale=(" << scale.x << "," << scale.y << "," << scale.z << ")";
  }
  model_dump_file << '\n';
}

void DumpModelTree(unity::Transform* transform, std::string path, size_t& budget)
{
  if (!transform || !budget)
    return;
  auto* object = transform->gameObject();
  if (!unity::Alive(object))
    return;
  --budget;
  path += "/" + object->Name();
  const auto pos = transform->localPosition();
  const auto scale = transform->localScale();
  model_dump_file << "node path='" << path << "' local_pos=(" << pos.x << "," << pos.y << "," << pos.z
                  << ") local_scale=(" << scale.x << "," << scale.y << "," << scale.z << ")\n";
  DumpRendererAssets(object, path);
  const auto children = transform->childCount();
  for (int32_t i = 0; i < children && budget; ++i)
    DumpModelTree(transform->GetChild(i), path, budget);
}

void RecordRuntimeMethod(const MethodInfo* method, uint8_t phase)
{
  if (!method)
    return;
  const auto index = runtime_call_count.fetch_add(1, std::memory_order_relaxed);
  if (index >= kRuntimeCallCapacity) {
    runtime_call_dropped.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  runtime_call_phases[index].store(phase, std::memory_order_relaxed);
  runtime_calls[index].store(method, std::memory_order_release);
}

void RuntimeMethodEnter(const MethodInfo* method)
{ RecordRuntimeMethod(method, 0); }
void RuntimeMethodLeave(const MethodInfo* method)
{ RecordRuntimeMethod(method, 1); }

void FlushRuntimeCalls()
{
  if (!runtime_call_file)
    return;
  const auto available = std::min(runtime_call_count.load(std::memory_order_acquire), kRuntimeCallCapacity);
  while (runtime_call_written < available) {
    const auto* method = runtime_calls[runtime_call_written].load(std::memory_order_acquire);
    if (!method)
      break;
    runtime_call_file << (runtime_call_phases[runtime_call_written].load(std::memory_order_relaxed) ? "leave " : "enter ")
                      << il2cpp::MethodName(method) << '\n';
    ++runtime_call_written;
  }
  runtime_call_file.flush();
}

void SetRuntimeCapture(bool enabled)
{
  if (enabled == runtime_capture_active)
    return;
  runtime_capture_active = enabled;
  if (enabled) {
    runtime_call_count.store(0, std::memory_order_relaxed);
    runtime_call_dropped.store(0, std::memory_order_relaxed);
    runtime_call_written = 0;
    for (auto& event : runtime_calls)
      event.store(nullptr, std::memory_order_relaxed);
    runtime_call_file.open(File::Path("community_patch_runtime_calls.txt", true),
                           std::ios::out | (runtime_trace_created ? std::ios::app : std::ios::trunc));
    if (!runtime_call_file) {
      spdlog::warn("[VisualDebug] could not open runtime call dump");
      runtime_capture_active = false;
      return;
    }
    runtime_trace_created = true;
    runtime_call_file << "IL2CPP method enter/leave trace. Capture is active only in a view enabled by debug_visual_officer or debug_visual_ship.\n";
    il2cpp::SetProfilerEnabled(true);
    spdlog::info("[VisualDebug] runtime call capture started: community_patch_runtime_calls.txt (limit={} events)",
                 kRuntimeCallCapacity);
  } else {
    il2cpp::SetProfilerEnabled(false);
    FlushRuntimeCalls();
    runtime_call_file << "\nCapture ended; dropped_events=" << runtime_call_dropped.load() << '\n';
    runtime_call_file.close();
    spdlog::info("[VisualDebug] runtime call capture ended; dropped_events={}", runtime_call_dropped.load());
  }
}

bool ShipTargetViewOpen()
{
  for (auto* controller : unity::Instances<ShipManagementViewController>()) {
    auto* object = controller ? controller->gameObject() : nullptr;
    if (unity::Alive(object) && object->activeInHierarchy())
      return true;
  }
  return false;
}

bool OfficerTargetViewOpen()
{
  for (auto* controller : unity::Instances<OfficerAssignmentViewController>()) {
    auto* object = controller ? controller->gameObject() : nullptr;
    if (unity::Alive(object) && object->activeInHierarchy())
      return true;
  }
  for (const auto* path : {"ScreenManager/CanvasRoot/MainFrame/OfficerShowcase_Canvas", "ObjectViewerTemplate_Canvas"}) {
    auto* object = unity::GameObject::Find(path);
    if (unity::Alive(object) && object->activeInHierarchy())
      return true;
  }
  return false;
}

void DumpShipTree(unity::Transform* transform, unity::Transform* root_transform, const std::string& path, size_t& budget)
{
  if (!transform || !budget)
    return;
  auto* object = transform->gameObject();
  if (!unity::Alive(object))
    return;
  --budget;
  const auto name = object->Name();
  const auto pos  = transform->localPosition();
  const auto rot  = transform->localEulerAngles();
  const auto size = transform->localScale();
  spdlog::info("[VisualDebug] ship node {}{} active_self={} pos=({:.3f},{:.3f},{:.3f}) rot=({:.1f},{:.1f},{:.1f}) "
               "scale=({:.3f},{:.3f},{:.3f})",
               path, name, object->activeSelf(), pos.x, pos.y, pos.z, rot.x, rot.y, rot.z, size.x, size.y, size.z);
  if (auto* renderer = object->GetComponent<unity::Renderer>(); unity::Alive(renderer)) {
    const auto bounds = renderer->bounds();
    unity::Vector3 minimum{}, maximum{};
    for (int32_t corner = 0; corner < 8; ++corner) {
      const unity::Vector3 world{bounds.center.x + ((corner & 1) ? bounds.extents.x : -bounds.extents.x),
                                 bounds.center.y + ((corner & 2) ? bounds.extents.y : -bounds.extents.y),
                                 bounds.center.z + ((corner & 4) ? bounds.extents.z : -bounds.extents.z)};
      const auto local = root_transform->InverseTransformPoint(world);
      if (corner == 0)
        minimum = maximum = local;
      else {
        minimum.x = std::min(minimum.x, local.x);
        minimum.y = std::min(minimum.y, local.y);
        minimum.z = std::min(minimum.z, local.z);
        maximum.x = std::max(maximum.x, local.x);
        maximum.y = std::max(maximum.y, local.y);
        maximum.z = std::max(maximum.z, local.z);
      }
    }
    spdlog::info("[VisualDebug] ship renderer {}{} world_center=({:.3f},{:.3f},{:.3f}) "
                 "world_extents=({:.3f},{:.3f},{:.3f}) root_min=({:.3f},{:.3f},{:.3f}) "
                 "root_max=({:.3f},{:.3f},{:.3f})",
                 path, name, bounds.center.x, bounds.center.y, bounds.center.z, bounds.extents.x, bounds.extents.y,
                 bounds.extents.z, minimum.x, minimum.y, minimum.z, maximum.x, maximum.y, maximum.z);
  }
  const auto children = std::min(transform->childCount(), 64);
  for (int32_t i = 0; i < children && budget; ++i)
    DumpShipTree(transform->GetChild(i), root_transform, path + name + "/", budget);
}

std::string TransformPath(unity::Transform* transform)
{
  std::vector<std::string> names;
  for (int32_t depth = 0; transform && depth < 16; ++depth) {
    auto* object = transform->gameObject();
    if (unity::Alive(object))
      names.push_back(object->Name());
    transform = transform->parent();
  }
  std::string path;
  for (auto it = names.rbegin(); it != names.rend(); ++it)
    path += "/" + *it;
  return path;
}

std::string OfficerWidgetPath(OfficerWidget* widget)
{
  auto* component = widget ? widget->As<unity::Component>() : nullptr;
  auto* transform = unity::Alive(component) ? component->transform() : nullptr;
  return TransformPath(transform);
}

void TraceOfficerWidgetCall(std::string_view call, std::string_view phase, OfficerWidget* widget,
                            Il2CppObject* provider = nullptr, Il2CppObject* context_arg = nullptr)
{
  if (!Config::Get().graphics.debug_visual_officer)
    return;
  constexpr size_t kTraceLimit = 50000;
  if (traced_widget_calls >= kTraceLimit) {
    if (!widget_call_trace_truncated) {
      spdlog::info("[VisualTrace] officer widget call limit={} reached; suppressing further widget calls", kTraceLimit);
      widget_call_trace_truncated = true;
    }
    return;
  }
  ++traced_widget_calls;
  auto* officer = widget ? widget->Context() : nullptr;
  auto* component = widget ? widget->As<unity::Component>() : nullptr;
  auto* object = unity::Alive(component) ? component->gameObject() : nullptr;
  spdlog::info("[VisualTrace] call={} phase={} widget={:p} officer_id={} active={} provider={:p} context_arg={:p} path='{}'",
               call, phase, static_cast<void*>(widget), officer ? officer->Id() : 0,
               unity::Alive(object) && object->activeInHierarchy(),
               static_cast<void*>(provider), static_cast<void*>(context_arg), OfficerWidgetPath(widget));
}

void OfficerWidget_RefreshAppearance_Trace_Hook(auto original, OfficerWidget* widget)
{
  auto* object = static_cast<il2cpp::Object*>(widget);
  if (!object || !object->Is<OfficerWidget>()) {
    original(widget);
    return;
  }
  TraceOfficerWidgetCall("OfficerWidget.RefreshAppearance", "enter", widget);
  original(widget);
  TraceOfficerWidgetCall("OfficerWidget.RefreshAppearance", "return", widget);
}

void OfficerWidget_BindDataContext_Trace_Hook(auto original, OfficerWidget* widget, Il2CppObject* provider,
                                              Il2CppObject* context)
{
  auto* object = static_cast<il2cpp::Object*>(widget);
  if (!object || !object->Is<OfficerWidget>()) {
    original(widget, provider, context);
    return;
  }
  TraceOfficerWidgetCall("OfficerWidget.BindDataContext", "enter", widget, provider, context);
  original(widget, provider, context);
  TraceOfficerWidgetCall("OfficerWidget.BindDataContext", "return", widget, provider, context);
}

void PlanetaryModulePopulation_LoadSingleModule_Debug_Hook(auto original, Il2CppObject* self,
                                                            PlanetaryModuleLoadInput* input,
                                                            Il2CppObject* locator_manager,
                                                            Il2CppObject* load_callback,
                                                            Il2CppObject* state_changed_callback)
{
  if (Config::Get().graphics.debug_visual_haven_buildings && input)
    spdlog::info("[HavenBuildingDebug] load begin population={:p} building_id={} spec_id={} prefab_id={} level={} rarity={} locator_manager={:p}",
                 static_cast<void*>(self), input->BuildingId(), input->SpecId(), input->PrefabId(), input->Level(),
                 input->Rarity(), static_cast<void*>(locator_manager));
  original(self, input, locator_manager, load_callback, state_changed_callback);
}

Il2CppObject* PlanetaryModulePopulation_WaitForStreamingCompletion_Debug_Hook(
    auto original, Il2CppObject* self, Il2CppObject* metadata, Il2CppObject* active_trackers,
    Il2CppObject* state_changed_callback, int32_t generation)
{
  if (Config::Get().graphics.debug_visual_haven_buildings)
    spdlog::info("[HavenBuildingDebug] stream wait population={:p} metadata={:p} trackers={:p} generation={}",
                 static_cast<void*>(self), static_cast<void*>(metadata), static_cast<void*>(active_trackers), generation);
  return original(self, metadata, active_trackers, state_changed_callback, generation);
}

void PlanetaryModulePopulation_ModuleResourceFailed_Debug_Hook(
    auto original, Il2CppObject* self, ShipAssetBundleResource* resource, Il2CppString* error,
    Il2CppObject* metadata, Il2CppObject* state_changed_callback, int32_t generation)
{
  if (Config::Get().graphics.debug_visual_haven_buildings && unity::Alive(resource))
    TraceVisualHavenAssetResource(resource, resource->ResourcePath(), "PlanetaryModulePopulation.resource-failed");
  if (Config::Get().graphics.debug_visual_haven_buildings)
    spdlog::warn("[HavenBuildingDebug] resource failed population={:p} metadata={:p} generation={} error='{}'",
                 static_cast<void*>(self), static_cast<void*>(metadata), generation,
                 error ? il2cpp::ToUtf8(error) : "<none>");
  original(self, resource, error, metadata, state_changed_callback, generation);
}

Il2CppObject* PlanetaryBaseDefinition_CreateInstance_Debug_Hook(
    auto original, int64_t key, ShipAssetBundleResource* resource,
    il2cpp::Array<ShipAssetBundleResource*>* level_resources)
{
  auto* definition = original(key, resource, level_resources);
  if (Config::Get().graphics.debug_visual_haven_scenery) {
    spdlog::info("[HavenSceneryDebug] base definition key={} result={:p} level_resources={}", key,
                 static_cast<void*>(definition), level_resources ? level_resources->size() : 0);
    if (unity::Alive(resource))
      TraceVisualHavenAssetResource(resource, resource->ResourcePath(), "PlanetaryBaseDefinition.base");
    size_t index = 0;
    for (auto* level_resource : il2cpp::Items(level_resources)) {
      if (unity::Alive(level_resource))
        TraceVisualHavenAssetResource(level_resource, level_resource->ResourcePath(),
                                      std::format("PlanetaryBaseDefinition.level[{}]", index));
      ++index;
    }
  }
  return definition;
}

void DumpOfficerModelRenderers(std::string_view scope)
{
  size_t total_active = 0, skinned = 0, logged = 0, generic_logged = 0;
  constexpr size_t kLogLimit = 200;
  for (auto* renderer : il2cpp::Items(unity::FindObjectsOfTypeAll<unity::Renderer>())) {
    if (!unity::Alive(renderer))
      continue;
    auto* object = renderer->gameObject();
    auto* transform = unity::Alive(object) ? object->transform() : nullptr;
    if (!unity::Alive(object) || !object->activeInHierarchy() || !transform)
      continue;
    ++total_active;
    const std::string_view type_name = renderer->klass && renderer->klass->name ? renderer->klass->name : "";
    const bool is_skinned = type_name.find("SkinnedMeshRenderer") != std::string_view::npos;
    if (is_skinned)
      ++skinned;
    const auto path = TransformPath(transform);
    auto lower_path = path;
    std::ranges::transform(lower_path, lower_path.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    const bool officer_path = lower_path.find("officer") != std::string::npos
                              || lower_path.find("character") != std::string::npos
                              || lower_path.find("avatar") != std::string::npos
                              || lower_path.find("viewmodel") != std::string::npos;
    const bool viewer_path = lower_path.find("objectviewer") != std::string::npos
                             || lower_path.find("prescanview") != std::string::npos
                             || lower_path.find("officershowcase") != std::string::npos;
    const bool diagnostic_match = is_skinned || officer_path || viewer_path;
    if ((!diagnostic_match && generic_logged >= 30) || logged >= kLogLimit)
      continue;
    if (!diagnostic_match)
      ++generic_logged;
    ++logged;
    const auto bounds = renderer->bounds();
    const auto position = transform->localPosition();
    const auto scale = transform->localScale();
    spdlog::info("[VisualDebug] officer-screen renderer scope='{}' type='{}' object='{}' path='{}' "
                 "local_pos=({:.3f},{:.3f},{:.3f}) local_scale=({:.3f},{:.3f},{:.3f}) "
                 "world_center=({:.3f},{:.3f},{:.3f}) world_extents=({:.3f},{:.3f},{:.3f})",
                 scope, type_name, object->Name(), path, position.x, position.y, position.z, scale.x, scale.y, scale.z,
                 bounds.center.x, bounds.center.y, bounds.center.z, bounds.extents.x, bounds.extents.y,
                 bounds.extents.z);
    DumpRendererAssets(object, path);
  }
  spdlog::info("[VisualDebug] officer-screen renderer scan scope='{}' active_renderers={} skinned={} logged={} generic_sample={} limit={}",
               scope, total_active, skinned, logged, generic_logged, kLogLimit);
}

std::string OfficerVisuals(OfficerWidget* widget)
{
  std::string result;
  auto*       officer = widget ? widget->Context() : nullptr;
  auto* component = widget ? widget->As<unity::Component>() : nullptr;
  auto* object    = component ? component->gameObject() : nullptr;
  result = "id=" + (officer ? std::to_string(officer->Id()) : std::string("<none>")) + " widget="
           + std::to_string(reinterpret_cast<uintptr_t>(widget)) + " path=";
  std::vector<std::string> parents;
  auto* transform = unity::Alive(object) ? object->transform() : nullptr;
  for (int32_t depth = 0; transform && depth < 8; ++depth) {
    auto* node = transform->gameObject();
    if (unity::Alive(node))
      parents.push_back(node->Name());
    transform = transform->parent();
  }
  for (auto it = parents.rbegin(); it != parents.rend(); ++it)
    result += "/" + *it;
  auto* images    = unity::Alive(object) ? object->GetComponentsInChildren<unity::Image>(true) : nullptr;
  for (auto* image : il2cpp::Items(images)) {
    if (!unity::Alive(image))
      continue;
    auto* sprite = image->sprite();
    auto* override_sprite = image->overrideSprite();
    const auto sprite_name = unity::Alive(sprite) ? il2cpp::ToUtf8(sprite->Get<"name", Il2CppString*>()) : "<none>";
    const auto override_name = unity::Alive(override_sprite)
                                   ? il2cpp::ToUtf8(override_sprite->Get<"name", Il2CppString*>())
                                   : "<none>";
    auto* image_object = image->gameObject();
    result += " [" + std::string(unity::Alive(image_object) ? image_object->Name() : "<destroyed>") + ":sprite="
              + sprite_name + ",override=" + override_name + ",image="
              + std::to_string(reinterpret_cast<uintptr_t>(image)) + "]";
  }
  return result;
}

void VisualDebugFrame()
{
  const auto& graphics = Config::Get().graphics;
  const bool officer_debug = graphics.debug_visual_officer;
  const bool ship_debug = graphics.debug_visual_ship;
  const bool haven_buildings_debug = graphics.debug_visual_haven_buildings;
  const bool haven_scenery_debug = graphics.debug_visual_haven_scenery;
  if (!officer_debug && !ship_debug && !haven_buildings_debug && !haven_scenery_debug) {
    SetRuntimeCapture(false);
    return;
  }

  if (!metadata_dumped) {
    metadata_dumped = true;
    std::ofstream metadata(File::Path("community_patch_game_metadata.txt", true), std::ios::out | std::ios::trunc);
    if (metadata) {
      il2cpp::DumpMetadata(metadata);
      spdlog::info("[VisualDebug] wrote loaded game class/method metadata to community_patch_game_metadata.txt");
    } else {
      spdlog::warn("[VisualDebug] could not open game metadata dump");
    }
  }

  SetRuntimeCapture((ship_debug && ShipTargetViewOpen()) || (officer_debug && OfficerTargetViewOpen()));
  FlushRuntimeCalls();
  if (!scan_throttle.Due()) {
    model_dump_file.flush();
    return;
  }

  if (ship_debug) {
    for (auto* selector : unity::Instances<FleetMeshSelector>()) {
      auto* root = selector ? selector->LoadedObject() : nullptr;
      if (!unity::Alive(root) || !logged_ship_roots.insert(root).second)
        continue;
      const auto name = root->Name();
      spdlog::info("[VisualDebug] loaded ship root '{}'", name);
      if (name.find("Vengeance") != std::string::npos || name.find("Badgey") != std::string::npos) {
        BeginModelDump("fleet-mesh-selector", name);
        size_t model_budget = 4096;
        DumpModelTree(root->transform(), "", model_budget);
      }
      size_t budget = 256;
      DumpShipTree(root->transform(), root->transform(), "", budget);
      if (budget == 0)
        spdlog::info("[VisualDebug] ship hierarchy '{}' truncated at 256 nodes", name);
    }

    for (auto* transform : il2cpp::Items(unity::FindObjectsOfTypeAll<unity::Transform>())) {
      auto* object = unity::Alive(transform) ? transform->gameObject() : nullptr;
      if (!unity::Alive(object) || !object->activeInHierarchy()
          || !object->Name().starts_with("model_ship_USS_Vengeance")
          || !logged_vengeance_models.insert(object).second)
        continue;
      spdlog::info("[VisualDebug] active Vengeance model '{}' object={}", object->Name(),
                   reinterpret_cast<uintptr_t>(object));
      BeginModelDump("vengeance-model", object->Name());
      size_t model_budget = 4096;
      DumpModelTree(transform, "", model_budget);
      size_t budget = 512;
      DumpShipTree(transform, transform, "", budget);
      if (budget == 0)
        spdlog::info("[VisualDebug] Vengeance hierarchy '{}' truncated at 512 nodes", object->Name());
    }
  }

  const auto dump_haven_root = [](unity::GameObject* root, std::string_view scope, size_t max_nodes,
                                  auto& logged_roots) {
    if (!unity::Alive(root) || !root->activeInHierarchy() || !logged_roots.insert(root).second)
      return;
    const auto name = root->Name();
    spdlog::info("[HavenVisualDebug] scanning {} root='{}' object={}", scope, name,
                 reinterpret_cast<uintptr_t>(root));
    BeginModelDump(scope, name);
    size_t budget = max_nodes;
    DumpModelTree(root->transform(), "", budget);
    model_dump_file.flush();
    if (budget == 0)
      spdlog::info("[HavenVisualDebug] {} hierarchy '{}' reached its {} node limit", scope, name, max_nodes);
  };
  if (haven_buildings_debug)
    dump_haven_root(unity::GameObject::Find("StarbaseRoot/StarbaseManager/StarbasePlanetaryVisualsHolder"),
                    "haven-buildings", 30000, logged_haven_buildings_roots);
  if (haven_scenery_debug)
    dump_haven_root(unity::GameObject::Find("StarbaseRoot"), "haven-scenery", 60000,
                    logged_haven_scenery_roots);

  if (officer_debug) {
    const auto scan_officer_view = [](unity::GameObject* object, std::string_view scope) {
      if (!unity::Alive(object) || !object->activeInHierarchy())
        return;
      auto& scans = officer_screen_scans[object];
      if (scans >= 3)
        return;
      spdlog::info("[VisualDebug] officer model screen scan scope='{}' scan={} root='{}' object={}", scope, ++scans,
                   object->Name(), reinterpret_cast<uintptr_t>(object));
      BeginModelDump(scope, object->Name());
      DumpOfficerModelRenderers(scope);
      model_dump_file.flush();
    };
    for (auto* controller : unity::Instances<OfficerAssignmentViewController>())
      scan_officer_view(controller ? controller->gameObject() : nullptr, "assignment");
    scan_officer_view(unity::GameObject::Find("ScreenManager/CanvasRoot/MainFrame/OfficerShowcase_Canvas"),
                      "officer-showcase");
    scan_officer_view(unity::GameObject::Find("ObjectViewerTemplate_Canvas"), "object-viewer");

    for (auto* widget : unity::Instances<OfficerWidget>()) {
      if (!widget || !widget->IsActive())
        continue;
      const auto visuals = OfficerVisuals(widget);
      if (visuals.empty())
        continue;
      auto [found, inserted] = logged_officer_widgets.try_emplace(widget, visuals);
      if (inserted || found->second != visuals) {
        found->second = visuals;
        spdlog::info("[VisualDebug] officer widget {}", visuals);
      }
    }
  }
  model_dump_file.flush();
}

bool InstallVisualDebug()
{
  const auto& graphics = Config::Get().graphics;
  const bool officer_debug = graphics.debug_visual_officer;
  const bool ship_debug = graphics.debug_visual_ship;
  const bool haven_buildings_debug = graphics.debug_visual_haven_buildings;
  const bool haven_scenery_debug = graphics.debug_visual_haven_scenery;
  if (!officer_debug && !ship_debug && !haven_buildings_debug && !haven_scenery_debug)
    return true;
  if (officer_debug || ship_debug) {
    il2cpp::InstallProfiler(RuntimeMethodEnter, RuntimeMethodLeave);
    il2cpp::SetProfilerEnabled(false);
  }
  if (!officer_debug && !haven_buildings_debug && !haven_scenery_debug)
    return true;
  il2cpp::HookSet hooks("VisualDebug");
  if (officer_debug) {
    IL2CPP_STAGE(hooks, OfficerWidget::Class::Method<void(Il2CppObject*, Il2CppObject*)>("BindDataContext"),
                 OfficerWidget_BindDataContext_Trace_Hook);
    IL2CPP_STAGE(hooks, OfficerWidget::Class::Method("RefreshAppearance"),
                 OfficerWidget_RefreshAppearance_Trace_Hook);
  }
  if (haven_buildings_debug) {
    IL2CPP_STAGE(hooks, PlanetaryModulePopulation::Method("LoadSingleModule", 4),
                 PlanetaryModulePopulation_LoadSingleModule_Debug_Hook);
    IL2CPP_STAGE(hooks, PlanetaryModulePopulation::Method("WaitForStreamingCompletion", 4),
                 PlanetaryModulePopulation_WaitForStreamingCompletion_Debug_Hook);
    IL2CPP_STAGE(hooks, PlanetaryModulePopulation::Method("ModuleResourceFailedEventHandler", 5),
                 PlanetaryModulePopulation_ModuleResourceFailed_Debug_Hook);
  }
  if (haven_scenery_debug) {
    IL2CPP_STAGE(hooks, PlanetaryBaseDefinition::Method("CreateInstance", 3),
                 PlanetaryBaseDefinition_CreateInstance_Debug_Hook);
  }
  return hooks.Commit();
}
} // namespace

void TraceVisualHavenAssetResource(ShipAssetBundleResource* resource, std::string_view path,
                                   std::string_view source, bool deferred)
{
  const auto& graphics = Config::Get().graphics;
  if ((!graphics.debug_visual_haven_buildings && !graphics.debug_visual_haven_scenery) || !unity::Alive(resource))
    return;

  const auto guid = resource->Guid();
  const auto asset_name = resource->LoadedAssetName();
  const auto bundle_name = il2cpp::ToUtf8(resource->Get<"LoadedBundleName", Il2CppString*>());
  const auto bundle_id = resource->Get<"LoadedBundleID", uint16_t>();
  const auto signature = std::string(path) + "\n" + guid + "\n" + asset_name + "\n" + bundle_name + "\n"
                         + std::to_string(bundle_id) + "\n" + (deferred ? "deferred" : "required");
  const auto found = logged_haven_resources.find(resource);
  if (found != logged_haven_resources.end() && found->second == signature)
    return;
  if (found == logged_haven_resources.end() && logged_haven_resources.size() >= 50000) {
    if (!logged_haven_resource_limit_reported) {
      logged_haven_resource_limit_reported = true;
      spdlog::warn("[HavenAssetDebug] resource log cap reached; further unique assets are suppressed");
    }
    return;
  }
  logged_haven_resources.insert_or_assign(resource, signature);
  spdlog::info("[HavenAssetDebug] source='{}' resource={:p} bundle_id={} path='{}' guid='{}' bundle='{}' asset='{}' deferred={} buildings_debug={} scenery_debug={}",
               source, static_cast<void*>(resource), bundle_id, path, guid, bundle_name, asset_name, deferred,
               graphics.debug_visual_haven_buildings, graphics.debug_visual_haven_scenery);
}

const Feature kVisualDebug{"VisualDebug", &Config::Patches::testpatches, InstallVisualDebug, VisualDebugFrame};
