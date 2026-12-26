// [graphics] ui_scale, ui_scale_viewer and ui_scale_ship: the interface, object viewer and system ship scales, and the
// shortcuts that adjust them during play. A ui_scale or ui_scale_viewer of 0 leaves the game's own scale alone, and
// the shortcuts do not switch it on.

#include "config.h"
#include "features/features.h"

#include "game/fleet.h"
#include "game/ui.h"

#include <il2cpp/hook.h>
#include <il2cpp/il2cpp.h>
#include <spdlog/spdlog.h>
#include <toml++/toml.h>
#include <unity/tracker.h>
#include <unity/ui.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

#if _WIN32
#include <Windows.h>
#endif

namespace
{
constexpr std::string_view kVengeanceSlimResourceGuid = "023023830783b8b4db18e8afdf69cf44";
constexpr std::string_view kBorgCubeSlimResourceGuid  = "720116b66ad0c1f45826ba7cdfc63b3c";
std::mutex                 ship_model_resource_mutex;
std::mutex                 system_view_trace_mutex;
std::unordered_map<std::uintptr_t, std::string> system_view_trace_signatures;
il2cpp::GcHandle           borg_cube_slim_resource;
bool                       logged_vengeance_redirect = false;
bool                       logged_missing_borg_resource = false;

bool HasVengeanceExternalModelOverride()
{
  for (const auto& [selector, path] : Config::Get().graphics.ship_model_overrides) {
    (void)path;
    std::string normalized;
    for (const unsigned char character : selector)
      if (std::isalnum(character))
        normalized += static_cast<char>(std::tolower(character));
    if (normalized.find("vengeance") != std::string::npos)
      return true;
  }
  return false;
}

// Ships already in the system keep the scale they were loaded with, so rescale them by the change.
void RescaleLoadedShips(float old_multiplier, float new_multiplier)
{
  if (old_multiplier <= 0.0f || new_multiplier <= 0.0f)
    return;

  const auto ratio = new_multiplier / old_multiplier;
  for (auto* selector : unity::Instances<FleetMeshSelector>()) {
    auto* object    = selector->LoadedObject();
    auto* transform = object ? object->transform() : nullptr;
    if (!transform)
      continue;
    transform->SetLocalScale(transform->localScale() * ratio);
  }
}

// Scale system-view models, and optionally replace the Vengeance resource after the base Cube resource is cached.
bool SystemViewShip_TryGetShipAssetBundleResource_Hook(auto original, il2cpp::Object* _this, float* scale,
                                                       void** asset_bundle_resource)
{
  const float scale_before = scale ? *scale : 0.0f;
  const auto result     = original(_this, scale, asset_bundle_resource);
  const auto multiplier = Config::Get().graphics.ui_scale_ship;

  if (result && asset_bundle_resource && Config::Get().graphics.vengeance_borg_cube_model_test
      && !HasVengeanceExternalModelOverride()) {
    auto* resource = static_cast<ShipAssetBundleResource*>(*asset_bundle_resource);
    if (resource) {
      const auto resource_guid = resource->Guid();
      if (std::string_view(resource_guid) == kBorgCubeSlimResourceGuid) {
        bool first_cache = false;
        {
          const std::lock_guard lock(ship_model_resource_mutex);
          if (borg_cube_slim_resource.Get() != resource) {
            borg_cube_slim_resource = il2cpp::GcHandle::Strong(static_cast<Il2CppObject*>(resource));
            first_cache = true;
          }
        }
        if (first_cache && Config::Get().graphics.ship_visual_debug)
          spdlog::info("[ShipModelOverride] cached base Borg Cube system resource path='{}' guid='{}'",
                       resource->ResourcePath(), resource_guid);
      } else if (std::string_view(resource_guid) == kVengeanceSlimResourceGuid) {
        ShipAssetBundleResource* replacement = nullptr;
        bool                    missing_target = false;
        {
          const std::lock_guard lock(ship_model_resource_mutex);
          replacement = borg_cube_slim_resource.Get<ShipAssetBundleResource>();
          if (!replacement && !logged_missing_borg_resource) {
            logged_missing_borg_resource = true;
            missing_target = true;
          }
        }
        if (replacement) {
          *asset_bundle_resource = replacement;
          bool first_redirect = false;
          {
            const std::lock_guard lock(ship_model_resource_mutex);
            if (!logged_vengeance_redirect) {
              logged_vengeance_redirect = true;
              first_redirect = true;
            }
          }
          if (first_redirect && Config::Get().graphics.ship_visual_debug)
            spdlog::info("[ShipModelOverride] redirected Vengeance system resource to base Borg Cube path='{}' guid='{}'",
                         replacement->ResourcePath(), replacement->Guid());
        } else if (missing_target && Config::Get().graphics.ship_visual_debug) {
          spdlog::info("[ShipModelOverride] Vengeance resource seen before the base Borg Cube resource; keeping Vengeance for now");
        }
      }
    }
  }

  if (result && scale && multiplier > 0.0f)
    *scale *= multiplier;
  if (Config::Get().graphics.ship_visual_debug) {
    auto* trace_resource = asset_bundle_resource && unity::Alive(static_cast<ShipAssetBundleResource*>(*asset_bundle_resource))
                               ? static_cast<ShipAssetBundleResource*>(*asset_bundle_resource)
                               : nullptr;
    const auto trace_path = trace_resource ? trace_resource->ResourcePath() : "<none>";
    const auto trace_guid = trace_resource ? trace_resource->Guid() : "<none>";
    const auto trace_asset = trace_resource ? trace_resource->LoadedAssetName() : "<none>";
    const auto signature = std::string(result ? "true" : "false") + "\n"
                           + std::to_string(reinterpret_cast<std::uintptr_t>(trace_resource)) + "\n"
                           + trace_guid + "\n" + trace_asset;
    bool should_log = false;
    {
      const std::lock_guard lock(system_view_trace_mutex);
      auto& previous = system_view_trace_signatures[reinterpret_cast<std::uintptr_t>(_this)];
      if (previous != signature) {
        previous = signature;
        should_log = true;
      }
    }
    if (should_log) {
      spdlog::info("[VisualTrace] call=SystemViewShip.TryGetShipAssetBundleResource this={:p} result={} "
                   "scale_ptr={:p} scale_before={} scale_after={} bundle_out={:p} bundle={:p} "
                   "resource_path='{}' resource_guid='{}' loaded_asset='{}' multiplier={}",
                   static_cast<void*>(_this), result, static_cast<void*>(scale), scale_before,
                   scale ? *scale : 0.0f, static_cast<void*>(asset_bundle_resource),
                   asset_bundle_resource ? *asset_bundle_resource : nullptr, trace_path, trace_guid, trace_asset,
                   multiplier);
    }
  }
  return result;
}

void ScreenManager_UpdateCanvasRootScaleFactor_Hook(auto original, ScreenManager* _this)
{
  original(_this);

  // allow_cursor = false, as in window.cc: rescaling canvases makes the game set its own cursor again.
#if _WIN32
  static auto cursor = LoadCursor(nullptr, IDC_ARROW);
  if (!Config::Get().graphics.allow_cursor)
    SetCursor(cursor);
#endif

  const auto ui_scale = Config::Get().graphics.ui_scale;
  if (ui_scale == 0.0f)
    return;

  // The canvas scale factor counts physical pixels per UI unit. Multiplying by the monitor's display scale keeps
  // ui_scale meaning the same size on a 100% and a 150% monitor.
  const auto factor = ui_scale * WindowDpiScale();
  if (auto* scaler = _this->canvasRootScaler())
    scaler->SetScaleFactor(std::isnan(factor) ? 1.0f : std::clamp(factor, 0.1f, 5.0f));
}

void CanvasController_Show_Hook(auto original, CanvasController* _this, int32_t entry_point, bool instant)
{
  const auto viewer_scale = Config::Get().graphics.ui_scale_viewer;
  if (viewer_scale != 0.0f && il2cpp::Equals(_this->name(), "ObjectViewerTemplate_Canvas"))
    if (auto* transform = _this->transform())
      transform->SetLocalScale({viewer_scale, viewer_scale, viewer_scale});
  original(_this, entry_point, instant);
}

bool InstallUiScale()
{
  il2cpp::HookSet hooks("UiScale");
  IL2CPP_STAGE(hooks, SystemViewShip::Method("TryGetShipAssetBundleResource", 2),
               SystemViewShip_TryGetShipAssetBundleResource_Hook);
  IL2CPP_STAGE(hooks, ScreenManager::Class::Method("UpdateCanvasRootScaleFactor"),
               ScreenManager_UpdateCanvasRootScaleFactor_Hook);
  IL2CPP_STAGE(hooks, CanvasController::Class::Method("Show", {"System.Int32", "System.Boolean"}),
               CanvasController_Show_Hook);
  return hooks.Commit();
}
} // namespace

void AdjustUiScale(bool up)
{
  auto& graphics = Config::Get().graphics;
  if (graphics.ui_scale == 0.0f)
    return;
  const auto old_scale = graphics.ui_scale;
  const auto new_scale = old_scale + (up ? 1.0f : -1.0f) * graphics.ui_scale_step;
  graphics.ui_scale    = std::clamp(new_scale, 0.1f, 2.0f);
  spdlog::info("[UiScale] interface scale {} -> {} (asked {}), DPI scale {}", old_scale, graphics.ui_scale, new_scale,
               WindowDpiScale(true));
  Config::KeepForSession("graphics", "ui_scale", toml::value<double>(graphics.ui_scale));
}

void AdjustUiViewerScale(bool up)
{
  auto& graphics = Config::Get().graphics;
  if (graphics.ui_scale_viewer == 0.0f)
    return;
  // Viewers change in quarter steps; a full step is too coarse at their size.
  const auto old_scale     = graphics.ui_scale_viewer;
  const auto new_scale     = old_scale + (up ? 1.0f : -1.0f) * graphics.ui_scale_step * 0.25f;
  graphics.ui_scale_viewer = std::clamp(new_scale, 0.1f, 2.0f);
  spdlog::info("[UiScale] viewer scale {} -> {} (asked {})", old_scale, graphics.ui_scale_viewer, new_scale);
  Config::KeepForSession("graphics", "ui_scale_viewer", toml::value<double>(graphics.ui_scale_viewer));
}

void AdjustUiShipScale(bool up)
{
  auto&      graphics    = Config::Get().graphics;
  const auto old_scale   = graphics.ui_scale_ship;
  const auto new_scale   = old_scale + (up ? 1.0f : -1.0f) * graphics.ui_scale_step;
  graphics.ui_scale_ship = std::clamp(new_scale, 0.1f, 20.0f);
  spdlog::info("[UiScale] ship scale {} -> {} (asked {})", old_scale, graphics.ui_scale_ship, new_scale);
  Config::KeepForSession("graphics", "ui_scale_ship", toml::value<double>(graphics.ui_scale_ship));
  RescaleLoadedShips(old_scale, graphics.ui_scale_ship);
}

const Feature kUiScale{"UiScale", &Config::Patches::uiscalehooks, InstallUiScale};
