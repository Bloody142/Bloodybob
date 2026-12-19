// Local model and image overrides for ships and officer portraits. Paths and decal placement live in [graphics].

#include "config.h"
#include "features/features.h"
#include "file.h"

#include "game/fleet.h"

#include <il2cpp/hook.h>
#include <il2cpp/il2cpp.h>
#include <spdlog/spdlog.h>
#include <unity/core.h>
#include <unity/tracker.h>
#include <unity/ui.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <filesystem>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace
{
constexpr std::string_view kVengeanceModelPrefix = "model_ship_USS_Vengeance";
constexpr std::string_view kDecalObjectName      = "ModVengeanceLogoDecal";
constexpr std::string_view kExternalModelName    = "ShipModel";
constexpr std::string_view kExternalModelMarker  = "ModExternalShipModel";
constexpr std::string_view kGameModelReferencePrefix = "ship_override_";

std::string NormalizeOfficerSelector(std::string_view value);

struct AssetBundleCreateRequest;
struct AssetBundleRequest;

struct RuntimeAssetBundle : il2cpp::Object {
  using Class = il2cpp::Class<"UnityEngine.AssetBundleModule", "UnityEngine", "AssetBundle">;

  static AssetBundleCreateRequest* LoadFromFileAsync(std::string_view path);
  AssetBundleRequest* LoadAssetAsync(std::string_view name, Il2CppReflectionType* type)
  {
    return Call<"LoadAssetAsync", AssetBundleRequest*(Il2CppString*, Il2CppReflectionType*)>(
        il2cpp::NewString(name), type);
  }
};

struct AssetBundleCreateRequest : il2cpp::Object {
  using Class = il2cpp::Class<"UnityEngine.AssetBundleModule", "UnityEngine", "AssetBundleCreateRequest">;

  bool IsDone()
  { return Get<"isDone", bool>(); }
  RuntimeAssetBundle* Bundle()
  { return Get<"assetBundle", RuntimeAssetBundle*>(); }
};

struct AssetBundleRequest : il2cpp::Object {
  using Class = il2cpp::Class<"UnityEngine.AssetBundleModule", "UnityEngine", "AssetBundleRequest">;

  bool IsDone()
  { return Get<"isDone", bool>(); }
  unity::GameObject* Prefab()
  { return static_cast<unity::GameObject*>(Get<"asset", Il2CppObject*>()); }
};

struct ShipLight : unity::Behaviour {
  using Class = il2cpp::Class<"UnityEngine.CoreModule", "UnityEngine", "Light">;

  bool Enabled()
  { return Get<"enabled", bool>(); }
};

AssetBundleCreateRequest* RuntimeAssetBundle::LoadFromFileAsync(std::string_view path)
{
  return Class::Call<"LoadFromFileAsync", AssetBundleCreateRequest*(Il2CppString*)>(il2cpp::NewString(path));
}

// Reads a custom PNG once and retains its bytes so Unity can recreate the texture after a scene unload.
class ImageFile
{
public:
  bool Load(const std::string& path, const char* label)
  {
    if (path.empty())
      return false;
    if (loaded_path_ != path) {
      loaded_path_ = path;
      bytes_.clear();
      failed_ = false;
    }
    if (bytes_.empty() && !failed_) {
      std::ifstream file(File::FromUtf8(path), std::ios::binary);
      if (file)
        bytes_.assign(std::istreambuf_iterator<char>(file), {});
      if (bytes_.empty()) {
        spdlog::warn("[VisualOverrides] could not read {} image '{}'", label, path);
        failed_ = true;
        return false;
      }
    }
    if (failed_)
      return false;
    if (!asset_.Load(bytes_.data(), bytes_.size())) {
      spdlog::warn("[VisualOverrides] could not decode {} image '{}'", label, path);
      failed_ = true;
      return false;
    }
    return true;
  }

  unity::ImageAsset& Asset()
  { return asset_; }

private:
  std::string          loaded_path_;
  std::vector<uint8_t> bytes_;
  unity::ImageAsset    asset_;
  bool                 failed_ = false;
};

ImageFile vengeance_decal_image;
std::unordered_map<std::string, ImageFile> officer_images;
il2cpp::GcHandle decal_material;
Throttle          external_model_scan_throttle{std::chrono::seconds(1)};
Throttle          external_bundle_poll_throttle{std::chrono::milliseconds(100)};
Throttle          officer_warning_throttle{std::chrono::seconds(10)};
Throttle          hidden_visual_enforcement_throttle{std::chrono::milliseconds(250)};
std::unordered_set<std::string> logged_duplicate_officer_overrides;
std::unordered_set<std::string> logged_duplicate_ship_overrides;
std::unordered_set<std::string> matched_officer_override_selectors;
std::unordered_set<std::string> warned_unmatched_officer_overrides;
std::unordered_set<std::string> logged_officer_override_redirects;
std::unordered_set<std::string> warned_officer_sprite_apply_failures;
std::unordered_set<std::string> warned_officer_sprite_creation_failures;
std::unordered_set<std::string> matched_ship_override_selectors;
std::unordered_set<std::string> warned_unmatched_ship_overrides;
std::unordered_set<std::string> logged_external_model_failures;
std::unordered_set<std::string> logged_external_model_candidates;
std::unordered_set<std::string> logged_composite_source_cleanups;
std::vector<il2cpp::GcHandle> hidden_original_ship_models;
std::vector<il2cpp::GcHandle> disabled_original_ship_lights;
std::vector<il2cpp::GcHandle> disabled_original_ship_renderers;
bool logged_external_model_scan_summary = false;
const auto visual_override_configured_at = std::chrono::steady_clock::now();
constexpr auto kOverrideMatchWarningDelay = std::chrono::seconds(30);

struct ExternalShipBundle
{
  enum class State { kNotStarted, kLoadingBundle, kLoadingPrefab, kReady, kFailed };

  explicit ExternalShipBundle(std::string source_path)
      : path(std::move(source_path))
  {
  }

  std::string      path;
  State            state = State::kNotStarted;
  il2cpp::GcHandle bundle_request;
  il2cpp::GcHandle bundle;
  il2cpp::GcHandle prefab_request;
  il2cpp::GcHandle prefab;
  std::chrono::steady_clock::time_point next_reference_scan{};
};

std::unordered_map<std::string, std::unique_ptr<ExternalShipBundle>> external_ship_bundles;
size_t visual_sprite_trace_calls = 0;
bool visual_sprite_trace_truncated = false;

std::string SpriteName(unity::Sprite* sprite)
{ return unity::Alive(sprite) ? il2cpp::ToUtf8(sprite->Get<"name", Il2CppString*>()) : "<none>"; }

std::string ImagePath(unity::Image* image)
{
  std::vector<std::string> names;
  auto* transform = unity::Alive(image) ? image->transform() : nullptr;
  for (int32_t depth = 0; transform && depth < 12; ++depth) {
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

void TraceOfficerSpriteSetter(unity::Image* image, std::string_view setter, std::string_view source,
                              std::string_view selector, unity::Sprite* replacement, std::string_view result)
{
  if (!Config::Get().graphics.debug_visual_officer
      || (selector.empty() && source.find("thumbnail_actor") == std::string_view::npos))
    return;
  constexpr size_t kTraceLimit = 20000;
  if (visual_sprite_trace_calls >= kTraceLimit) {
    if (!visual_sprite_trace_truncated) {
      spdlog::info("[VisualTrace] officer sprite call limit={} reached; suppressing further sprite calls", kTraceLimit);
      visual_sprite_trace_truncated = true;
    }
    return;
  }
  ++visual_sprite_trace_calls;
  spdlog::info("[VisualTrace] call=Image.{} image={:p} path='{}' source='{}' selector='{}' replacement='{}' result='{}'",
               setter, static_cast<void*>(image), ImagePath(image), source,
               selector.empty() ? "<none>" : selector, SpriteName(replacement), result);
}

std::string NormalizeOfficerSelector(std::string_view value)
{
  std::string result;
  for (const unsigned char character : value)
    if (std::isalnum(character))
      result += static_cast<char>(std::tolower(character));
  return result;
}

const std::pair<std::string, std::string>* ShipModelOverrideFor(std::string_view model_name)
{
  std::string normalized_model;
  for (const unsigned char character : model_name)
    if (std::isalnum(character))
      normalized_model += static_cast<char>(std::tolower(character));

  const auto& overrides = Config::Get().graphics.ship_model_overrides;
  static const void* cached_data = nullptr;
  static size_t cached_size = 0;
  static std::vector<std::string> normalized_selectors;
  if (cached_data != overrides.data() || cached_size != overrides.size()) {
    cached_data = overrides.data();
    cached_size = overrides.size();
    normalized_selectors.clear();
    normalized_selectors.reserve(overrides.size());
    for (const auto& entry : overrides)
      normalized_selectors.push_back(NormalizeOfficerSelector(entry.first));
  }

  const std::pair<std::string, std::string>* first = nullptr;
  for (size_t i = 0; i < overrides.size(); ++i) {
    const auto& entry = overrides[i];
    const auto& selector = normalized_selectors[i];
    if (selector.empty() || normalized_model.find(selector) == std::string::npos)
      continue;
    matched_ship_override_selectors.insert(entry.first);
    if (!first) {
      first = &entry;
      continue;
    }
    const auto duplicate_key = std::string(model_name) + "\n" + entry.first;
    if (logged_duplicate_ship_overrides.insert(duplicate_key).second)
      spdlog::warn("[ShipModelOverride] skipped '{}' for model '{}'; '{}' matched first",
                   entry.first, model_name, first->first);
  }
  return first;
}

std::array<float, 3> ShipModelOverrideRotationFor(std::string_view selector)
{
  const auto normalized_selector = NormalizeOfficerSelector(selector);
  for (const auto& [configured_selector, rotation] : Config::Get().graphics.ship_model_override_rotations)
    if (NormalizeOfficerSelector(configured_selector) == normalized_selector)
      return rotation;
  return {};
}

float ShipModelOverrideScaleFor(std::string_view selector)
{
  const auto normalized_selector = NormalizeOfficerSelector(selector);
  for (const auto& [configured_selector, scale] : Config::Get().graphics.ship_model_override_scales)
    if (NormalizeOfficerSelector(configured_selector) == normalized_selector)
      return scale;
  return 1.0f;
}

bool IsSystemViewShip(unity::Transform* transform)
{
  for (auto* current = transform; unity::Alive(current); current = current->parent()) {
    auto* object = current->gameObject();
    if (unity::Alive(object) && object->Name().starts_with("prefab_slim_ship_"))
      return true;
  }
  return false;
}

bool IsWithinTransform(unity::Transform* transform, unity::Transform* root)
{
  for (auto* current = transform; unity::Alive(current); current = current->parent())
    if (current == root)
      return true;
  return false;
}

bool IsExternalShipReplacement(unity::Transform* transform)
{
  for (auto* current = transform; unity::Alive(current); current = current->parent()) {
    auto* object = current->gameObject();
    if (unity::Alive(object) && object->Name().starts_with(kExternalModelMarker))
      return true;
  }
  return false;
}

unity::GameObject* ShipVisualCleanupRoot(unity::Transform* model_parent)
{
  for (auto* current = model_parent; unity::Alive(current); current = current->parent()) {
    auto* object = current->gameObject();
    if (unity::Alive(object) && object->Name().starts_with("prefab_slim_ship_"))
      return object;
  }
  return unity::Alive(model_parent) ? model_parent->gameObject() : nullptr;
}

void DisableOriginalShipLights(unity::GameObject* source_parent, unity::Transform* replacement_transform)
{
  if (!unity::Alive(source_parent))
    return;
  for (auto* light : il2cpp::Items(source_parent->GetComponentsInChildren<ShipLight>(true))) {
    if (!unity::Alive(light) || IsWithinTransform(light->transform(), replacement_transform)
        || IsExternalShipReplacement(light->transform()))
      continue;
    bool already_tracked = false;
    for (const auto& hidden : disabled_original_ship_lights)
      if (hidden.Get<ShipLight>() == light) {
        already_tracked = true;
        break;
      }
    if (!already_tracked)
      disabled_original_ship_lights.push_back(il2cpp::GcHandle::Strong(static_cast<Il2CppObject*>(light)));
    if (light->Enabled()) {
      if (Config::Get().graphics.debug_visual_ship)
        spdlog::info("[ShipModelDebug] disabling original Light component on '{}'",
                     unity::Alive(light->gameObject()) ? light->gameObject()->Name() : "<none>");
      light->SetEnabled(false);
    }
  }
}

void DisableOriginalShipRenderers(unity::GameObject* source_parent, unity::Transform* replacement_transform)
{
  if (!unity::Alive(source_parent))
    return;
  size_t disabled_count = 0;
  for (auto* renderer : il2cpp::Items(source_parent->GetComponentsInChildren<unity::Renderer>(true))) {
    if (!unity::Alive(renderer) || IsWithinTransform(renderer->transform(), replacement_transform)
        || IsExternalShipReplacement(renderer->transform()))
      continue;
    bool already_tracked = false;
    for (const auto& hidden : disabled_original_ship_renderers)
      if (hidden.Get<unity::Renderer>() == renderer) {
        already_tracked = true;
        break;
      }
    if (!already_tracked)
      disabled_original_ship_renderers.push_back(il2cpp::GcHandle::Strong(static_cast<Il2CppObject*>(renderer)));
    if (!renderer->Get<"enabled", bool>())
      continue;
    renderer->Set<"enabled">(false);
    ++disabled_count;
    if (Config::Get().graphics.debug_visual_ship) {
      auto* object = renderer->gameObject();
      const auto* type_name = renderer->klass && renderer->klass->name ? renderer->klass->name : "Renderer";
      spdlog::info("[ShipModelDebug] disabling original visual renderer type='{}' object='{}' under '{}'",
                   type_name, unity::Alive(object) ? object->Name() : "<none>", source_parent->Name());
    }
  }
  if (disabled_count && Config::Get().graphics.debug_visual_ship)
    spdlog::info("[ShipModelDebug] disabled {} original renderers outside the replacement under '{}'",
                 disabled_count, source_parent->Name());
}

std::pair<size_t, size_t> ApplyUnlitSystemViewMaterials(unity::GameObject* model)
{
  auto* textured_shader = unity::Shader::Find("Unlit/Texture");
  if (!unity::Alive(textured_shader)) {
    spdlog::warn("[ShipModelOverride] Unity could not find Unlit/Texture; system-view materials keep their original shader");
    return {};
  }

  size_t changed_materials = 0;
  size_t textured_materials = 0;
  for (auto* renderer : il2cpp::Items(model->GetComponentsInChildren<unity::Renderer>(true))) {
    if (!unity::Alive(renderer))
      continue;
    auto* sources = renderer->sharedMaterials();
    if (!sources || sources->size() == 0)
      continue;
    auto* replacements = il2cpp::Array<unity::Material*>::New(unity::Material::Class::Raw(), sources->size());
    if (!replacements)
      continue;
    for (size_t i = 0; i < sources->size(); ++i) {
      auto* source = (*sources)[i];
      auto* replacement = unity::Alive(source) ? il2cpp::New<unity::Material>(source) : nullptr;
      if (!unity::Alive(replacement)) {
        replacements->Set(i, source);
        continue;
      }

      auto* texture = static_cast<unity::Texture2D*>(nullptr);
      std::string texture_property = "<none>";
      auto* texture_properties = source->Call<"GetTexturePropertyNames", il2cpp::Array<Il2CppString*>*>();
      std::string property_names;
      for (auto* property_name : il2cpp::Items(texture_properties)) {
        if (!property_names.empty())
          property_names += ",";
        property_names += il2cpp::ToUtf8(property_name);
        auto* candidate = source->GetTexture(property_name);
        if (unity::Alive(candidate)) {
          texture = candidate;
          texture_property = il2cpp::ToUtf8(property_name);
          break;
        }
      }

      // glTFast's glTF/PbrMetallicRoughness shader graph exposes the base
      // texture as `baseColorTexture`. Some Unity/game builds return an empty
      // GetTexturePropertyNames() array for this shader, so explicitly probe
      // the standard property names before falling back to a flat color.
      if (!unity::Alive(texture)) {
        for (const auto* property : {"baseColorTexture", "_BaseMap", "_MainTex", "_BaseColorMap"}) {
          auto* candidate_name = il2cpp::NewString(property);
          auto* candidate = source->GetTexture(candidate_name);
          if (unity::Alive(candidate)) {
            texture = candidate;
            texture_property = property;
            break;
          }
        }
      }

      if (!unity::Alive(texture)) {
        // Keep the source shader and its serialized texture bindings intact.
        // Converting an unknown material to Unlit/Color makes the whole ship
        // appear as a solid white silhouette in system view.
        spdlog::warn("[ShipModelOverride] system material '{}' shader='{}' has no discoverable base texture (properties='{}'); keeping source material",
                     source->Name(), unity::Alive(source->shader()) ? source->shader()->Name() : "<none>", property_names);
        replacements->Set(i, replacement);
        continue;
      }

      if (!unity::Alive(textured_shader)) {
        replacements->Set(i, source);
        unity::Destroy(replacement);
        continue;
      }
      replacement->Set<"shader">(textured_shader);
      replacement->SetTexture(il2cpp::NewString("_MainTex"), texture);
      for (const auto* property : {"baseColorFactor", "_Color", "_BaseColor", "_BaseColorFactor"}) {
        auto* property_name = il2cpp::NewString(property);
        if (source->HasProperty(property_name)) {
          replacement->SetColor(il2cpp::NewString("_Color"), source->GetColor(property_name));
          break;
        }
      }
      if (Config::Get().graphics.debug_visual_ship)
        spdlog::info("[ShipModelOverride] system material '{}' shader='{}' texture_property='{}' available_properties='{}' texture='{}'",
                     source->Name(), unity::Alive(source->shader()) ? source->shader()->Name() : "<none>",
                     texture_property, property_names,
                     unity::Alive(texture) ? il2cpp::ToUtf8(texture->Get<"name", Il2CppString*>()) : "<none>");
      replacements->Set(i, replacement);
      ++changed_materials;
      ++textured_materials;
    }
    renderer->Set<"sharedMaterials">(replacements);
  }
  return {changed_materials, textured_materials};
}

ExternalShipBundle& GetExternalShipBundle(const std::string& path)
{
  auto [found, inserted] = external_ship_bundles.try_emplace(path);
  if (inserted)
    found->second = std::make_unique<ExternalShipBundle>(path);
  return *found->second;
}

void FailExternalShipBundle(ExternalShipBundle& bundle, std::string_view reason)
{
  bundle.state = ExternalShipBundle::State::kFailed;
  if (logged_external_model_failures.insert(bundle.path).second)
    spdlog::warn("[ShipModelOverride] could not load external model bundle '{}': {}", bundle.path, reason);
}

bool IsGameModelReference(std::string_view path)
{ return path.starts_with(kGameModelReferencePrefix); }

void AdvanceGameModelReference(ExternalShipBundle& bundle)
{
  if (bundle.state == ExternalShipBundle::State::kReady || bundle.state == ExternalShipBundle::State::kFailed)
    return;
  const auto selector = std::string_view(bundle.path).substr(kGameModelReferencePrefix.size());
  const auto wanted = NormalizeOfficerSelector(selector);
  if (wanted.empty()) {
    FailExternalShipBundle(bundle, "model reference must be ship_override_<source name>");
    return;
  }
  const auto now = std::chrono::steady_clock::now();
  if (now < bundle.next_reference_scan)
    return;
  bundle.next_reference_scan = now + std::chrono::seconds(1);

  unity::GameObject* source = nullptr;
  bool source_is_active = false;
  for (auto* transform : il2cpp::Items(unity::FindObjectsOfTypeAll<unity::Transform>())) {
    auto* object = unity::Alive(transform) ? transform->gameObject() : nullptr;
    if (!unity::Alive(object) || !object->Name().starts_with("model_ship_"))
      continue;
    const auto normalized_name = NormalizeOfficerSelector(object->Name());
    if (normalized_name.find(wanted) == std::string::npos)
      continue;
    const bool active = object->activeInHierarchy();
    if (!source || (active && !source_is_active)) {
      source = object;
      source_is_active = active;
    }
    if (active)
      break;
  }
  if (!unity::Alive(source)) {
    if (Config::Get().graphics.debug_visual_ship)
      spdlog::info("[ShipModelOverride] waiting for in-game source model '{}'", selector);
    return;
  }

  auto* source_transform = source->transform();
  if (!unity::Alive(source_transform)) {
    FailExternalShipBundle(bundle, "in-game source model has no Transform");
    return;
  }
  const auto source_position = source_transform->localPosition();
  const auto source_rotation = source_transform->localEulerAngles();
  const auto source_scale = source_transform->localScale();
  auto* template_object = unity::Instantiate(source, static_cast<unity::Transform*>(nullptr), false);
  if (!unity::Alive(template_object)) {
    FailExternalShipBundle(bundle, "Unity could not clone the in-game source model");
    return;
  }
  const auto template_name = std::string("ModShipModelTemplate_") + std::string(selector);
  template_object->Set<"name">(il2cpp::NewString(template_name));
  if (auto* template_transform = template_object->transform(); unity::Alive(template_transform)) {
    template_transform->SetLocalPosition(source_position);
    template_transform->SetLocalEulerAngles(source_rotation);
    template_transform->SetLocalScale(source_scale);
  }
  unity::UnityObject::Class::Call<"DontDestroyOnLoad", void(il2cpp::Object*)>(template_object);
  template_object->SetActive(false);
  bundle.prefab = il2cpp::GcHandle::Strong(static_cast<Il2CppObject*>(template_object));
  bundle.state = ExternalShipBundle::State::kReady;
  spdlog::info("[ShipModelOverride] cached in-game model '{}' as source for '{}' (active={})",
               source->Name(), selector, source_is_active);
}

void AdvanceExternalShipBundle(ExternalShipBundle& bundle)
{
  if (IsGameModelReference(bundle.path)) {
    AdvanceGameModelReference(bundle);
    return;
  }
  if (bundle.state == ExternalShipBundle::State::kNotStarted) {
    std::error_code error;
    if (!std::filesystem::is_regular_file(File::FromUtf8(bundle.path), error)) {
      FailExternalShipBundle(bundle, "path does not point to a readable bundle file");
      return;
    }
    auto* request = RuntimeAssetBundle::LoadFromFileAsync(bundle.path);
    if (!unity::Alive(request)) {
      FailExternalShipBundle(bundle, "Unity returned no AssetBundle load request");
      return;
    }
    bundle.bundle_request = il2cpp::GcHandle::Strong(request);
    bundle.state = ExternalShipBundle::State::kLoadingBundle;
    spdlog::info("[ShipModelOverride] loading external AssetBundle '{}'", bundle.path);
  }

  if (bundle.state == ExternalShipBundle::State::kLoadingBundle) {
    auto* request = bundle.bundle_request.Get<AssetBundleCreateRequest>();
    if (!unity::Alive(request)) {
      FailExternalShipBundle(bundle, "AssetBundle request was destroyed before completion");
      return;
    }
    if (!request->IsDone())
      return;
    auto* asset_bundle = request->Bundle();
    bundle.bundle_request.Reset();
    if (!unity::Alive(asset_bundle)) {
      FailExternalShipBundle(bundle, "Unity could not open the AssetBundle (check Unity version and target platform)");
      return;
    }
    bundle.bundle = il2cpp::GcHandle::Strong(asset_bundle);
    auto* asset_request = asset_bundle->LoadAssetAsync(kExternalModelName, unity::GameObject::Class::TypeObject());
    if (!unity::Alive(asset_request)) {
      FailExternalShipBundle(bundle, "bundle does not expose a GameObject asset named ShipModel");
      return;
    }
    bundle.prefab_request = il2cpp::GcHandle::Strong(asset_request);
    bundle.state = ExternalShipBundle::State::kLoadingPrefab;
  }

  if (bundle.state == ExternalShipBundle::State::kLoadingPrefab) {
    auto* request = bundle.prefab_request.Get<AssetBundleRequest>();
    if (!unity::Alive(request)) {
      FailExternalShipBundle(bundle, "prefab request was destroyed before completion");
      return;
    }
    if (!request->IsDone())
      return;
    auto* prefab = request->Prefab();
    bundle.prefab_request.Reset();
    if (!unity::Alive(prefab)) {
      FailExternalShipBundle(bundle, "bundle has no GameObject asset named ShipModel");
      return;
    }
    // Keep a live native Unity object as the reusable source. The AssetBundle request's asset can become a Unity
    // "fake null" after its request is released or during the game's unused-asset cleanup, even while the managed
    // wrapper is held strongly. A hidden persistent clone survives both cleanup and scene changes.
    auto* template_object = unity::Instantiate(prefab, static_cast<unity::Transform*>(nullptr), false);
    if (!unity::Alive(template_object)) {
      FailExternalShipBundle(bundle, "Unity could not instantiate a persistent source from ShipModel");
      return;
    }
    template_object->Set<"name">(il2cpp::NewString("ModExternalShipTemplate"));
    unity::UnityObject::Class::Call<"DontDestroyOnLoad", void(il2cpp::Object*)>(template_object);
    template_object->SetActive(false);
    bundle.prefab = il2cpp::GcHandle::Strong(template_object);
    bundle.state = ExternalShipBundle::State::kReady;
    spdlog::info("[ShipModelOverride] loaded prefab '{}' and retained hidden persistent template '{}' from '{}'",
                 prefab->Name(), template_object->Name(), bundle.path);
  }
}

bool RendererBounds(il2cpp::Array<unity::Renderer*>* renderers, unity::Vector3& minimum,
                    unity::Vector3& maximum)
{
  bool has_bounds = false;
  for (auto* renderer : il2cpp::Items(renderers)) {
    if (!unity::Alive(renderer))
      continue;
    const auto bounds = renderer->bounds();
    const unity::Vector3 low{bounds.center.x - bounds.extents.x, bounds.center.y - bounds.extents.y,
                             bounds.center.z - bounds.extents.z};
    const unity::Vector3 high{bounds.center.x + bounds.extents.x, bounds.center.y + bounds.extents.y,
                              bounds.center.z + bounds.extents.z};
    if (!has_bounds) {
      minimum = low;
      maximum = high;
      has_bounds = true;
    } else {
      minimum.x = std::min(minimum.x, low.x);
      minimum.y = std::min(minimum.y, low.y);
      minimum.z = std::min(minimum.z, low.z);
      maximum.x = std::max(maximum.x, high.x);
      maximum.y = std::max(maximum.y, high.y);
      maximum.z = std::max(maximum.z, high.z);
    }
  }
  return has_bounds;
}

bool HasMatchedShipAncestor(unity::Transform* transform, const std::pair<std::string, std::string>& override)
{
  for (auto* parent = unity::Alive(transform) ? transform->parent() : nullptr; unity::Alive(parent);
       parent = parent->parent()) {
    auto* object = parent->gameObject();
    if (!unity::Alive(object) || !object->Name().starts_with("model_ship_"))
      continue;
    const auto* parent_override = ShipModelOverrideFor(object->Name());
    if (parent_override && parent_override->first == override.first)
      return true;
  }
  return false;
}

void InstallExternalShipModel(unity::Transform* ship_model, const std::pair<std::string, std::string>& override,
                              ExternalShipBundle& bundle)
{
  auto* model_object = unity::Alive(ship_model) ? ship_model->gameObject() : nullptr;
  auto* model_parent = unity::Alive(ship_model) ? ship_model->parent() : nullptr;
  auto* prefab = bundle.prefab.Get<unity::GameObject>();
  if (!unity::Alive(model_object) || !unity::Alive(model_parent) || !unity::Alive(prefab)) {
    const auto key = bundle.path + "\ninvalid-live-object\n" + override.first;
    if (logged_external_model_failures.insert(key).second)
      spdlog::warn("[ShipModelOverride] matched '{}' but cannot install: model_alive={} parent_alive={} prefab_alive={} bundle_state={}",
                   override.first, unity::Alive(model_object), unity::Alive(model_parent), unity::Alive(prefab),
                   static_cast<int>(bundle.state));
    return;
  }
  auto* cleanup_root = ShipVisualCleanupRoot(model_parent);
  const auto marker_name = std::string(kExternalModelMarker) + "_" + model_object->Name();
  const auto track_original = [&] {
    for (const auto& hidden : hidden_original_ship_models)
      if (hidden.Get<unity::GameObject>() == model_object)
        return;
    hidden_original_ship_models.push_back(il2cpp::GcHandle::Strong(static_cast<Il2CppObject*>(model_object)));
  };
  const auto disable_original = [&] {
    track_original();
    if (!model_object->activeSelf())
      return;
    model_object->SetActive(false);
    const auto key = bundle.path + "\noriginal-reactivated\n" + model_object->Name();
    if (logged_external_model_failures.insert(key).second)
      spdlog::warn("[ShipModelOverride] original model '{}' was reactivated while its replacement existed; disabled it again",
                   model_object->Name());
  };
  for (auto* sibling : model_parent->Children()) {
    auto* sibling_object = unity::Alive(sibling) ? sibling->gameObject() : nullptr;
    if (sibling != ship_model && unity::Alive(sibling_object) && sibling_object->NameIs(marker_name)) {
      disable_original();
      DisableOriginalShipLights(cleanup_root, sibling);
      DisableOriginalShipRenderers(cleanup_root, sibling);
      return;
    }
  }

  auto* base_renderer = model_object->GetComponent<unity::Renderer>();
  if (!unity::Alive(base_renderer)) {
    bool has_replacement_descendant = false;
    std::vector<unity::Transform*> replacements;
    for (auto* child_transform : il2cpp::Items(model_object->GetComponentsInChildren<unity::Transform>(true))) {
      auto* child_object = unity::Alive(child_transform) ? child_transform->gameObject() : nullptr;
      if (unity::Alive(child_object) && child_object->Name().starts_with(kExternalModelMarker)) {
        has_replacement_descendant = true;
        replacements.push_back(child_transform);
      }
    }
    if (has_replacement_descendant) {
      size_t disabled_renderers = 0;
      for (auto* renderer : il2cpp::Items(model_object->GetComponentsInChildren<unity::Renderer>(true))) {
        if (!unity::Alive(renderer))
          continue;
        auto* renderer_transform = renderer->transform();
        const bool inside_replacement = std::ranges::any_of(replacements, [renderer_transform](auto* replacement) {
          return IsWithinTransform(renderer_transform, replacement);
        });
        if (inside_replacement)
          continue;

        bool already_tracked = false;
        for (const auto& hidden : disabled_original_ship_renderers)
          if (hidden.Get<unity::Renderer>() == renderer) {
            already_tracked = true;
            break;
          }
        if (!already_tracked)
          disabled_original_ship_renderers.push_back(
              il2cpp::GcHandle::Strong(static_cast<Il2CppObject*>(renderer)));
        if (renderer->Get<"enabled", bool>()) {
          renderer->Set<"enabled">(false);
          ++disabled_renderers;
          if (Config::Get().graphics.debug_visual_ship) {
            auto* renderer_object = renderer->gameObject();
            spdlog::info("[ShipModelDebug] disabled residual original renderer '{}' under composite source '{}'",
                         unity::Alive(renderer_object) ? renderer_object->Name() : "<none>", model_object->Name());
          }
        }
      }
      const auto cleanup_key = bundle.path + "\n" + model_object->Name();
      if (logged_composite_source_cleanups.insert(cleanup_key).second)
        spdlog::info("[ShipModelOverride] composite source '{}' contains an existing replacement; disabled {} remaining original renderers",
                     model_object->Name(), disabled_renderers);
      return;
    }
  }

  // Some ships are composed of several rendered pieces under one model_ship_ root (for example,
  // the Excelsior saucer and engineering section). Use the full hierarchy bounds so one full
  // replacement can be placed at the ship root instead of attaching a complete model to each piece.
  auto* base_renderers = model_object->GetComponentsInChildren<unity::Renderer>(true);
  unity::Vector3 base_minimum{}, base_maximum{};
  if (!RendererBounds(base_renderers, base_minimum, base_maximum)) {
    if (logged_external_model_failures.insert(bundle.path + "\n" + model_object->Name()).second)
      spdlog::warn("[ShipModelOverride] model '{}' has no Renderer components in its hierarchy; cannot size replacement",
                   model_object->Name());
    return;
  }
  const unity::Bounds3 base_bounds{
      {(base_minimum.x + base_maximum.x) * 0.5f, (base_minimum.y + base_maximum.y) * 0.5f,
       (base_minimum.z + base_maximum.z) * 0.5f},
      {(base_maximum.x - base_minimum.x) * 0.5f, (base_maximum.y - base_minimum.y) * 0.5f,
       (base_maximum.z - base_minimum.z) * 0.5f}};
  const auto base_width = std::max({base_bounds.extents.x, base_bounds.extents.y, base_bounds.extents.z}) * 2.0f;
  if (base_width <= 0.001f) {
    const auto key = bundle.path + "\nzero-base-bounds\n" + model_object->Name();
    if (logged_external_model_failures.insert(key).second)
      spdlog::warn("[ShipModelOverride] model '{}' has unusable root renderer bounds center=({:.3f},{:.3f},{:.3f}) extents=({:.3f},{:.3f},{:.3f})",
                   model_object->Name(), base_bounds.center.x, base_bounds.center.y, base_bounds.center.z,
                   base_bounds.extents.x, base_bounds.extents.y, base_bounds.extents.z);
    return;
  }

  auto* replacement = unity::Instantiate(prefab, model_parent, false);
  if (!unity::Alive(replacement)) {
    spdlog::warn("[ShipModelOverride] Unity could not instantiate '{}' for '{}'", prefab->Name(), model_object->Name());
    return;
  }
  replacement->Set<"name">(il2cpp::NewString(marker_name));
  auto* replacement_transform = replacement->transform();
  if (!unity::Alive(replacement_transform)) {
    spdlog::warn("[ShipModelOverride] instantiated replacement for '{}' but it has no Transform",
                 model_object->Name());
    unity::Destroy(replacement);
    return;
  }
  const auto model_position = ship_model->localPosition();
  const auto model_rotation = ship_model->localEulerAngles();
  const auto asset_rotation = replacement_transform->localEulerAngles();
  const auto model_scale = ship_model->localScale();
  replacement_transform->SetLocalPosition(model_position);
  const auto rotation = ShipModelOverrideRotationFor(override.first);
  replacement_transform->SetLocalEulerAngles({model_rotation.x + asset_rotation.x + rotation[0],
                                               model_rotation.y + asset_rotation.y + rotation[1],
                                               model_rotation.z + asset_rotation.z + rotation[2]});
  replacement_transform->SetLocalScale(model_scale);

  auto* replacement_renderers = replacement->GetComponentsInChildren<unity::Renderer>(true);
  unity::Vector3 replacement_minimum{}, replacement_maximum{};
  if (!RendererBounds(replacement_renderers, replacement_minimum, replacement_maximum)) {
    unity::Destroy(replacement);
    FailExternalShipBundle(bundle, "ShipModel prefab contains no visible Renderer components");
    return;
  }
  const float replacement_width = std::max({replacement_maximum.x - replacement_minimum.x,
                                            replacement_maximum.y - replacement_minimum.y,
                                            replacement_maximum.z - replacement_minimum.z});
  if (replacement_width <= 0.001f) {
    unity::Destroy(replacement);
    FailExternalShipBundle(bundle, "ShipModel prefab has zero-sized renderer bounds");
    return;
  }
  const float fit_scale = base_width / replacement_width;
  const float override_scale = ShipModelOverrideScaleFor(override.first);
  const float scale = fit_scale * override_scale;
  replacement_transform->SetLocalScale({model_scale.x * scale, model_scale.y * scale, model_scale.z * scale});

  const auto replacement_world_center = [&] {
    unity::Vector3 minimum{}, maximum{};
    if (!RendererBounds(replacement_renderers, minimum, maximum))
      return unity::Vector3{};
    return unity::Vector3{(minimum.x + maximum.x) * 0.5f, (minimum.y + maximum.y) * 0.5f,
                          (minimum.z + maximum.z) * 0.5f};
  }();
  const auto base_center_local = model_parent->InverseTransformPoint(base_bounds.center);
  const auto replacement_center_local = model_parent->InverseTransformPoint(replacement_world_center);
  replacement_transform->SetLocalPosition({model_position.x + base_center_local.x - replacement_center_local.x,
                                            model_position.y + base_center_local.y - replacement_center_local.y,
                                            model_position.z + base_center_local.z - replacement_center_local.z});
  const bool system_view_ship = IsSystemViewShip(model_parent);
  const auto [unlit_materials, textured_materials] = system_view_ship
                                                        ? ApplyUnlitSystemViewMaterials(replacement)
                                                        : std::pair<size_t, size_t>{};
  replacement->SetActive(true);

  if (auto* decal = ship_model->FindNamed(kDecalObjectName); unity::Alive(decal))
    decal->SetParent(replacement_transform, true);
  model_object->SetActive(false);
  track_original();
  DisableOriginalShipLights(cleanup_root, replacement_transform);
  DisableOriginalShipRenderers(cleanup_root, replacement_transform);

  if (Config::Get().graphics.debug_visual_ship) {
    auto* lights = unity::Alive(cleanup_root) ? cleanup_root->GetComponentsInChildren<ShipLight>(true) : nullptr;
    spdlog::info("[ShipModelDebug] lights below visual cleanup root='{}' count={}",
                 unity::Alive(cleanup_root) ? cleanup_root->Name() : "<none>",
                 lights ? lights->size() : 0);
    for (auto* light : il2cpp::Items(lights)) {
      if (!unity::Alive(light))
        continue;
      auto* light_object = light->gameObject();
      auto* light_transform = light->transform();
      bool under_source = false;
      for (auto* current = light_transform; unity::Alive(current); current = current->parent())
        if (current == ship_model) {
          under_source = true;
          break;
        }
      spdlog::info("[ShipModelDebug] light object='{}' enabled={} active_self={} under_original={} under_replacement={}",
                   unity::Alive(light_object) ? light_object->Name() : "<none>", light->Enabled(),
                   unity::Alive(light_object) && light_object->activeSelf(), under_source,
                   [&] {
                     for (auto* current = light_transform; unity::Alive(current); current = current->parent())
                       if (current == replacement_transform)
                         return true;
                     return false;
                   }());
    }
  }

  spdlog::info("[ShipModelOverride] replaced '{}' with sibling model '{}' from '{}' "
               "(system_view={}, unlit_materials={}, textured_materials={}, rotation=({:.1f},{:.1f},{:.1f}), "
               "fit_scale={:.5f}, override_scale={:.3f}, uniform_scale={:.5f}); disabled original ship visuals under '{}'",
               model_object->Name(), override.first, bundle.path, system_view_ship, unlit_materials, textured_materials,
               rotation[0], rotation[1], rotation[2], fit_scale, override_scale, scale,
               unity::Alive(cleanup_root) ? cleanup_root->Name() : "<none>");
}

void PlaceVengeanceDecal(unity::Transform* model);

void ShipModelOverrideFrame()
{
  // The game periodically reactivates its source model during LOD and fleet refreshes. Keep
  // each replaced source hidden every 250 ms so it cannot flash over the custom model or leave
  // its source visuals active until the next hierarchy scan.
  if (hidden_visual_enforcement_throttle.Due()) {
    std::erase_if(hidden_original_ship_models, [](il2cpp::GcHandle& hidden) {
      auto* original = hidden.Get<unity::GameObject>();
      if (!unity::Alive(original))
        return true;
      if (original->activeSelf()) {
        const auto key = std::string("frame-original-reactivated\n") + original->Name();
        if (logged_external_model_failures.insert(key).second)
          spdlog::warn("[ShipModelOverride] game reactivated replaced source '{}'; hiding it again",
                       original->Name());
        original->SetActive(false);
      }
      return false;
    });
    std::erase_if(disabled_original_ship_lights, [](il2cpp::GcHandle& hidden) {
      auto* light = hidden.Get<ShipLight>();
      if (!unity::Alive(light))
        return true;
      if (light->Enabled())
        light->SetEnabled(false);
      return false;
    });
    std::erase_if(disabled_original_ship_renderers, [](il2cpp::GcHandle& hidden) {
      auto* renderer = hidden.Get<unity::Renderer>();
      if (!unity::Alive(renderer))
        return true;
      if (renderer->Get<"enabled", bool>())
        renderer->Set<"enabled">(false);
      return false;
    });
  }

  const auto& overrides = Config::Get().graphics.ship_model_overrides;
  const bool decal_enabled = !Config::Get().graphics.ship_decal_image.empty();
  if (overrides.empty() && !decal_enabled)
    return;
  if (decal_enabled)
    vengeance_decal_image.Load(Config::Get().graphics.ship_decal_image, "Vengeance decal");

  // Bundle requests are asynchronous; poll their state every 100 ms rather than on every frame.
  if (!overrides.empty() && external_bundle_poll_throttle.Due())
    for (const auto& [selector, path] : overrides) {
      (void)selector;
      if (!path.empty())
        AdvanceExternalShipBundle(GetExternalShipBundle(path));
    }
  if (!external_model_scan_throttle.Due())
    return;

  size_t ship_model_count = 0;
  size_t matched_model_count = 0;
  size_t transform_count = 0;
  size_t active_transform_count = 0;
  // FleetMeshSelector tracking does not cover every ship-rendering path. The diagnostics
  // independently find system-view models through Unity's live Transform list, so use that
  // same reliable source at a low cadence instead of repeatedly scanning every frame.
  for (auto* transform : il2cpp::Items(unity::FindObjectsOfTypeAll<unity::Transform>())) {
    ++transform_count;
    auto* object = unity::Alive(transform) ? transform->gameObject() : nullptr;
    if (!unity::Alive(object) || !object->activeInHierarchy())
      continue;
    ++active_transform_count;
    const auto model_name = object->Name();
    if (!model_name.starts_with("model_ship_"))
      continue;
    ++ship_model_count;
    const auto* override = ShipModelOverrideFor(model_name);
    if (override && HasMatchedShipAncestor(transform, *override)) {
      if (Config::Get().graphics.debug_visual_ship && logged_external_model_candidates.insert(model_name).second)
        spdlog::info("[ShipModelDebug] model='{}' covered by matching composite ship ancestor; applying override once at the ancestor",
                     model_name);
      continue;
    }
    if (Config::Get().graphics.debug_visual_ship && logged_external_model_candidates.insert(model_name).second)
      spdlog::info("[ShipModelDebug] active model='{}' matched={} selector='{}' bundle='{}'",
                   model_name, override != nullptr, override ? override->first : "<none>",
                   override ? override->second : "<none>");
    if (override) {
      ++matched_model_count;
      auto& bundle = GetExternalShipBundle(override->second);
      if (bundle.state == ExternalShipBundle::State::kReady)
        InstallExternalShipModel(transform, *override, bundle);
      else if (Config::Get().graphics.debug_visual_ship) {
        const auto key = bundle.path + "\nbundle-not-ready\n" + model_name;
        if (logged_external_model_failures.insert(key).second)
          spdlog::info("[ShipModelOverride] candidate '{}' matched '{}' but bundle is still state={}",
                       model_name, override->first, static_cast<int>(bundle.state));
      }
    }
    if (!Config::Get().graphics.ship_decal_image.empty() && model_name.starts_with(kVengeanceModelPrefix))
      PlaceVengeanceDecal(transform);
  }
  if (Config::Get().graphics.debug_visual_ship && !logged_external_model_scan_summary) {
    logged_external_model_scan_summary = true;
    spdlog::info("[ShipModelOverride] initial scene scan transforms={} active={} ship_models={} matched={} selectors={}",
                 transform_count, active_transform_count, ship_model_count, matched_model_count, overrides.size());
  }
  if (ship_model_count > 0
      && std::chrono::steady_clock::now() - visual_override_configured_at >= kOverrideMatchWarningDelay) {
    for (const auto& [selector, path] : overrides) {
      if (matched_ship_override_selectors.contains(selector)
          || !warned_unmatched_ship_overrides.insert(selector).second)
        continue;
      spdlog::warn("[ShipModelOverride] ship_override_{}='{}' has not matched any active model_ship_* object; "
                   "check the selector against runtime model names ({} active ship models seen)",
                   selector, path, ship_model_count);
    }
  }
}

const std::pair<std::string, std::string>* OfficerOverrideFor(std::string_view source_key)
{
  const auto& overrides = Config::Get().graphics.officer_overrides;
  static const void* cached_data = nullptr;
  static size_t cached_size = 0;
  static std::vector<std::string> normalized_selectors;
  static std::unordered_map<std::string, size_t> source_matches;
  if (cached_data != overrides.data() || cached_size != overrides.size()) {
    cached_data = overrides.data();
    cached_size = overrides.size();
    normalized_selectors.clear();
    normalized_selectors.reserve(overrides.size());
    for (const auto& entry : overrides)
      normalized_selectors.push_back(NormalizeOfficerSelector(entry.first));
    source_matches.clear();
    matched_officer_override_selectors.clear();
    logged_duplicate_officer_overrides.clear();
    warned_unmatched_officer_overrides.clear();
  }
  const std::string source(source_key);
  if (const auto cached = source_matches.find(source); cached != source_matches.end())
    return cached->second == overrides.size() ? nullptr : &overrides[cached->second];

  std::string normalized_source = NormalizeOfficerSelector(source_key);
  constexpr std::string_view prefix = "texthumbnailactor";
  if (normalized_source.starts_with(prefix))
    normalized_source.erase(0, prefix.size());
  const std::pair<std::string, std::string>* first = nullptr;
  size_t first_index = overrides.size();
  for (size_t i = 0; i < overrides.size(); ++i) {
    const auto& entry = overrides[i];
    const auto& normalized_selector = normalized_selectors[i];
    if (normalized_selector.empty()
        || !(normalized_source == normalized_selector || normalized_source.ends_with(normalized_selector)))
      continue;
    matched_officer_override_selectors.insert(entry.first);
    if (!first) {
      first = &entry;
      first_index = i;
      continue;
    }
    const auto duplicate_key = std::string(source_key) + "\n" + entry.first;
    if (logged_duplicate_officer_overrides.insert(duplicate_key).second)
      spdlog::warn("[VisualOverrides] skipped officer override '{}' for '{}'; '{}' already matches first",
                   entry.first, source_key, first->first);
  }
  source_matches.emplace(source, first_index);
  return first;
}

void WarnUnmatchedOfficerOverrides()
{
  if (!officer_warning_throttle.Due())
    return;
  if (std::chrono::steady_clock::now() - visual_override_configured_at < kOverrideMatchWarningDelay)
    return;
  for (const auto& [selector, path] : Config::Get().graphics.officer_overrides) {
    if (matched_officer_override_selectors.contains(selector)
        || !warned_unmatched_officer_overrides.insert(selector).second)
      continue;
    spdlog::warn("[OfficerOverride] officer_override_{}='{}' has not matched any observed portrait source; "
                 "check the officer selector and open that officer's UI to verify its runtime sprite name",
                 selector, path);
  }
}

void WarnOfficerSpriteApplyFailure(unity::Image* image, unity::Sprite* source, unity::Sprite* replacement,
                                   std::string_view setter)
{
  if (!unity::Alive(image) || !unity::Alive(replacement) || source == replacement)
    return;
  auto* applied = setter == "sprite" ? image->sprite() : image->overrideSprite();
  if (applied == replacement)
    return;
  const auto source_name = SpriteName(source);
  const auto key = source_name + "\n" + std::string(setter);
  if (warned_officer_sprite_apply_failures.insert(key).second)
    spdlog::warn("[OfficerOverride] custom sprite was not retained by Image.{} for source '{}' (actual='{}')",
                 setter, source_name, SpriteName(applied));
}

unity::Material* DecalMaterial()
{
  if (auto* material = decal_material.Get<unity::Material>(); unity::Alive(material))
    return material;
  auto* texture = vengeance_decal_image.Asset().Texture();
  auto* shader  = unity::Shader::Find("Sprites/Default");
  auto* material = texture && shader ? il2cpp::New<unity::Material>(shader) : nullptr;
  if (!material) {
    spdlog::warn("[VisualOverrides] could not create the Vengeance decal material");
    return nullptr;
  }
  material->SetTexture(il2cpp::NewString("_MainTex"), texture);
  material->Set<"renderQueue">(int32_t{3000});
  decal_material = il2cpp::GcHandle::Strong(material);
  return material;
}

unity::Sprite* RedirectOfficerSprite(unity::Image* image, unity::Sprite* source, std::string_view setter)
{
  if (Config::Get().graphics.officer_overrides.empty() && !Config::Get().graphics.debug_visual_officer)
    return source;
  if (!unity::Alive(image) || !unity::Alive(source))
    return source;
  const auto source_key = SpriteName(source);
  const auto* configured = OfficerOverrideFor(source_key);
  if (!configured) {
    TraceOfficerSpriteSetter(image, setter, source_key, {}, source, "unchanged");
    return source;
  }
  auto& image_file = officer_images[source_key];
  if (!image_file.Load(configured->second, "officer portrait")) {
    TraceOfficerSpriteSetter(image, setter, source_key, configured->first, source, "load-failed");
    return source;
  }
  auto* replacement = image_file.Asset().Sprite();
  if (!unity::Alive(replacement)) {
    if (warned_officer_sprite_creation_failures.insert(source_key + "\n" + configured->second).second)
      spdlog::warn("[OfficerOverride] could not create a Unity sprite from image '{}' for selector '{}'",
                   configured->second, configured->first);
    TraceOfficerSpriteSetter(image, setter, source_key, configured->first, source, "sprite-failed");
    return source;
  }
  if (Config::Get().graphics.debug_visual_officer
      && logged_officer_override_redirects.insert(configured->first + "\n" + configured->second).second)
    spdlog::info("[OfficerOverride] redirecting selector='{}' source='{}' to image='{}'",
                 configured->first, source_key, configured->second);
  TraceOfficerSpriteSetter(image, setter, source_key, configured->first, replacement, "relinked");
  return replacement;
}

void Image_SetSprite_Hook(auto original, unity::Image* _this, unity::Sprite* value)
{
  auto* replacement = RedirectOfficerSprite(_this, value, "sprite");
  original(_this, replacement);
  WarnOfficerSpriteApplyFailure(_this, value, replacement, "sprite");
}

void Image_SetOverrideSprite_Hook(auto original, unity::Image* _this, unity::Sprite* value)
{
  auto* replacement = RedirectOfficerSprite(_this, value, "overrideSprite");
  original(_this, replacement);
  WarnOfficerSpriteApplyFailure(_this, value, replacement, "overrideSprite");
}

Il2CppString* ShipAssetBundleResource_GetResourcePath_Hook(auto original,
                                                            ShipAssetBundleResource* _this)
{
  auto* path = original(_this);
  if (!_this)
    return path;

  const auto path_text = il2cpp::ToUtf8(path);
  const auto& graphics = Config::Get().graphics;
  if (graphics.debug_visual_haven_buildings || graphics.debug_visual_haven_scenery) {
    static Throttle haven_scene_check_throttle{std::chrono::milliseconds(500)};
    static bool haven_scene_active = false;
    if (haven_scene_check_throttle.Due()) {
      auto* holder = unity::GameObject::Find("StarbaseRoot/StarbaseManager/StarbasePlanetaryVisualsHolder");
      haven_scene_active = unity::Alive(holder) && holder->activeInHierarchy();
    }
    if (haven_scene_active)
      TraceVisualHavenAssetResource(_this, path_text, "AssetBundleResource.get_ResourcePath");
  }
  if (!graphics.debug_visual_ship || (path_text.find("ship") == std::string::npos
                                      && path_text.find("Borg") == std::string::npos))
    return path;

  static std::mutex logged_mutex;
  static std::unordered_set<ShipAssetBundleResource*> logged_resources;
  bool first_report = false;
  {
    const std::lock_guard lock(logged_mutex);
    first_report = logged_resources.insert(_this).second;
  }
  if (first_report)
    spdlog::info("[ShipAssetTrace] resource={:p} path='{}' guid='{}' loaded_asset='{}'",
                 static_cast<void*>(_this), path_text, _this->Guid(), _this->LoadedAssetName());
  return path;
}

bool RendererLocalBounds(unity::Transform* root, unity::Renderer* renderer, unity::Vector3& minimum,
                         unity::Vector3& maximum)
{
  if (!unity::Alive(renderer))
    return false;
  const auto bounds = renderer->bounds();
  bool       has_bounds = false;
  for (int32_t corner = 0; corner < 8; ++corner) {
    const unity::Vector3 world{bounds.center.x + ((corner & 1) ? bounds.extents.x : -bounds.extents.x),
                               bounds.center.y + ((corner & 2) ? bounds.extents.y : -bounds.extents.y),
                               bounds.center.z + ((corner & 4) ? bounds.extents.z : -bounds.extents.z)};
    const auto local = root->InverseTransformPoint(world);
    if (!has_bounds) {
      minimum = maximum = local;
      has_bounds        = true;
    } else {
      minimum.x = std::min(minimum.x, local.x);
      minimum.y = std::min(minimum.y, local.y);
      minimum.z = std::min(minimum.z, local.z);
      maximum.x = std::max(maximum.x, local.x);
      maximum.y = std::max(maximum.y, local.y);
      maximum.z = std::max(maximum.z, local.z);
    }
  }
  return has_bounds;
}

void PlaceVengeanceDecal(unity::Transform* model)
{
  auto* model_object = model ? model->gameObject() : nullptr;
  if (!unity::Alive(model_object) || model->Find(kDecalObjectName))
    return;

  auto* texture = vengeance_decal_image.Asset().Texture();
  auto* material = texture ? DecalMaterial() : nullptr;
  if (!material)
    return;

  unity::Vector3 minimum{}, maximum{};
  unity::Vector3 hull_maximum{};
  bool           has_bounds = false;
  float          largest_horizontal_area = 0.0f;
  std::string    surface_renderer_name;
  auto*          renderers  = model_object->GetComponentsInChildren<unity::Renderer>(true);
  for (auto* renderer : il2cpp::Items(renderers)) {
    unity::Vector3 renderer_minimum{}, renderer_maximum{};
    if (!RendererLocalBounds(model, renderer, renderer_minimum, renderer_maximum))
      continue;
    if (!has_bounds) {
      minimum = renderer_minimum;
      maximum = renderer_maximum;
      has_bounds = true;
    } else {
      minimum.x = std::min(minimum.x, renderer_minimum.x);
      minimum.y = std::min(minimum.y, renderer_minimum.y);
      minimum.z = std::min(minimum.z, renderer_minimum.z);
      maximum.x = std::max(maximum.x, renderer_maximum.x);
      maximum.y = std::max(maximum.y, renderer_maximum.y);
      maximum.z = std::max(maximum.z, renderer_maximum.z);
    }
    const float horizontal_area = (renderer_maximum.x - renderer_minimum.x)
                                  * (renderer_maximum.z - renderer_minimum.z);
    if (horizontal_area > largest_horizontal_area) {
      largest_horizontal_area = horizontal_area;
      hull_maximum = renderer_maximum;
      auto* renderer_object = renderer->gameObject();
      surface_renderer_name = unity::Alive(renderer_object) ? renderer_object->Name() : "<destroyed>";
    }
  }
  if (!has_bounds) {
    spdlog::warn("[VisualOverrides] Vengeance model '{}' has no renderers for decal placement", model_object->Name());
    return;
  }

  const auto& graphics = Config::Get().graphics;
  const float span_x   = maximum.x - minimum.x;
  const float span_y   = maximum.y - minimum.y;
  const float span_z   = maximum.z - minimum.z;
  const float width    = std::min(span_x, span_z);
  if (width <= 0.001f || span_y <= 0.001f)
    return;

  auto* decal = unity::GameObject::CreateQuad();
  auto* transform = unity::Alive(decal) ? decal->transform() : nullptr;
  auto* renderer = unity::Alive(decal) ? decal->GetComponent<unity::Renderer>() : nullptr;
  if (!unity::Alive(transform) || !unity::Alive(renderer)) {
    unity::Destroy(decal);
    return;
  }
  decal->Set<"name">(il2cpp::NewString(kDecalObjectName));
  transform->SetParent(model, false);
  const unity::Vector3 position{(minimum.x + maximum.x) * 0.5f + graphics.ship_decal_offset_x * span_x,
                                hull_maximum.y + graphics.ship_decal_lift * std::max({span_x, span_y, span_z}),
                                (minimum.z + maximum.z) * 0.5f + graphics.ship_decal_offset_z * span_z};
  if (graphics.debug_visual_ship) {
    const auto world_position = model->TransformPoint(position);
    spdlog::info("[VisualDebug] Vengeance decal model='{}' surface_renderer='{}' area={:.3f} "
                 "model_min=({:.3f},{:.3f},{:.3f}) model_max=({:.3f},{:.3f},{:.3f}) "
                 "target_local=({:.3f},{:.3f},{:.3f}) target_world=({:.3f},{:.3f},{:.3f}) "
                 "offsets=({:.3f},{:.3f}) lift={:.3f} size={:.3f}",
                 model_object->Name(), surface_renderer_name, largest_horizontal_area,
                 minimum.x, minimum.y, minimum.z, maximum.x, maximum.y, maximum.z,
                 position.x, position.y, position.z, world_position.x, world_position.y, world_position.z,
                 graphics.ship_decal_offset_x, graphics.ship_decal_offset_z, graphics.ship_decal_lift,
                 graphics.ship_decal_size);
  }
  transform->SetLocalPosition(position);
  transform->SetLocalEulerAngles({-90.0f, 0.0f, 0.0f});
  const float size = width * std::clamp(graphics.ship_decal_size, 0.01f, 0.5f);
  transform->SetLocalScale({size, size, 1.0f});
  renderer->Set<"material">(material);
  if (auto* collider = decal->GetComponent<unity::Collider>())
    collider->SetEnabled(false);
  spdlog::info("[VisualOverrides] placed Vengeance decal on '{}' at ({:.3f},{:.3f},{:.3f}), size {:.3f}",
               model_object->Name(), position.x, position.y, position.z, size);
}

void VisualOverridesFrame()
{
  WarnUnmatchedOfficerOverrides();
}

bool InstallVisualOverrides()
{
  il2cpp::HookSet hooks("VisualOverrides");
  IL2CPP_STAGE(hooks, unity::Image::Class::Method<void(unity::Sprite*)>("set_sprite"), Image_SetSprite_Hook);
  IL2CPP_STAGE(hooks, unity::Image::Class::Method<void(unity::Sprite*)>("set_overrideSprite"),
               Image_SetOverrideSprite_Hook);
  return hooks.Commit();
}

bool InstallShipModelOverride()
{
  il2cpp::HookSet hooks("ShipModelOverride");
  IL2CPP_STAGE(hooks, ShipAssetBundleResource::Class::Method("get_ResourcePath", 0),
               ShipAssetBundleResource_GetResourcePath_Hook);
  return hooks.Commit();
}
} // namespace

const Feature kVisualOverrides{"VisualOverrides", &Config::Patches::testpatches, InstallVisualOverrides,
                               VisualOverridesFrame};
const Feature kShipModelOverride{"ShipModelOverride", &Config::Patches::testpatches, InstallShipModelOverride,
                                 ShipModelOverrideFrame};
