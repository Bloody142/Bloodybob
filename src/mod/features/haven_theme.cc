// [graphics] haven_theme selects reversible scenery. Winter adds snowy ground, frozen water, firs and Christmas
// trees in place of the purple and golden growth, a snowstorm in place of the fog, falling snowflakes, and snow on
// buildings, roads and rocks. That last part is painted on the game's own textures, on threads of its own, from the
// asset bundles the game has downloaded; the rest is built into the mod. Nothing on disk changes: the theme goes onto
// the game's objects while the Haven is open, and comes off when the setting is turned off. The Haven's loading screen
// waits for it.

#include "config.h"
#include "features/features.h"
#include "features/haven_actions.h"
#include "file.h"
#include "haven/decoration_selection.h"
#include "haven/snow.h"
#include "haven/theme_file.h"
#include "haven/winter_files.h"
#include "text.h"

#include "game/app.h"
#include "game/haven.h"
#include "game/settings.h"
#include "settings/native_boolean_callback.h"
#include <unity/ui.h>

#include <il2cpp/hook.h>
#include <il2cpp/il2cpp.h>
#include <spdlog/spdlog.h>
#include <unity/core.h>
#include <unity/input.h>
#include <fstream>
#include <functional>
#include <sstream>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <exception>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <numbers>
#include <optional>
#include <random>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>
#if _WIN32
#include <Windows.h>
#include <mmsystem.h>
#endif

namespace
{
// --- What changes ---

struct HavenThemeValue {
  std::string_view property;
  bool             vector = false;
  unity::Vector4   value{};
};
constexpr HavenThemeValue HavenNumber(std::string_view property, float value)
{ return {property, false, {value}}; }
constexpr HavenThemeValue HavenVector(std::string_view property, unity::Vector4 value)
{ return {property, true, value}; }

struct HavenThemeTexture {
  std::string_view property;
  std::string_view file;
};

// A mesh of the game, and the model that replaces it: moved to the mesh's middle and scaled to its width, which are in
// the mesh's own space. Without a file the mesh is hidden.
struct HavenThemeMesh {
  std::string_view mesh;
  std::string_view file;
  float            x = 0.0f, z = 0.0f, scale = 1.0f;
};

// What changes on everything drawn with one of the game's materials. All names of the game's are in lower case.
struct HavenThemeMaterial {
  std::string_view                   name;
  std::span<const HavenThemeValue>   values;
  std::span<const HavenThemeTexture> textures;
  std::span<const HavenThemeMesh>    meshes;
  // Only for when snow cannot be painted on the material's own texture.
  bool unpainted = false;
};

constexpr HavenThemeTexture kHavenGroundTextures[] = {{"_MainTex", "snow_ground.dds"}};

// Custom/WaterLite as ice. It draws its foam texture over the water near the shore; a huge foam range spreads that over
// all of it, which makes room for cracks and drifts.
constexpr HavenThemeTexture kHavenIceTextures[] = {{"_FoamTex", "ice.dds"}};
constexpr HavenThemeValue   kHavenIceValues[]   = {
    HavenVector("_ShallowColor", {0.62f, 0.80f, 0.95f, 1.0f}),
    HavenVector("_DeepColor", {0.34f, 0.56f, 0.80f, 1.0f}),
    HavenVector("_FoamColor", {0.90f, 0.95f, 1.0f, 1.0f}),
    HavenNumber("_FoamTiling", 1500.0f),
    HavenNumber("_FoamSpeed", 0.0f),
    HavenNumber("_FoamRange", 1000000.0f),
    HavenNumber("_FoamIntensity", 1.0f),
    HavenNumber("_FoamContactWidth", 12.0f),
    HavenNumber("_FoamContactIntensity", 1.3f),
    HavenNumber("_FoamContactSharpness", 1.5f),
    HavenNumber("_CrestIntensity", 0.0f),
    HavenNumber("_WaveAmplitude", 0.0f),
    HavenNumber("_WaveSpeed", 0.0f),
    HavenVector("_ScrollSpeed1", {}),
    HavenVector("_ScrollSpeed2", {}),
    HavenNumber("_NormalStrength", 0.03f),
    HavenNumber("_FresnelMin", 0.05f),
    HavenNumber("_FresnelMax", 0.35f),
    HavenNumber("_ReflIntensity", 1.2f),
};

// The fog's particles are purple, which the tint multiplies: this one drives every channel to white.
constexpr HavenThemeTexture kHavenFogTextures[] = {{"_MainTex", "snow_cloud.dds"}};
constexpr HavenThemeValue   kHavenFogValues[]   = {HavenVector("_TintColor", {6.0f, 9.0f, 5.0f, 0.30f})};

// Purple growth becomes Christmas trees, and the golden trees plain firs. The clearable trees and the golden ones share
// their meshes, but not their material.
constexpr HavenThemeTexture kHavenTreeTextures[] = {{"_MainTex", "christmas_tree.dds"},
                                                    {"_MSAETex", "christmas_tree_msae.dds"},
                                                    {"_BumpMap", "flat_normal.dds"}};
constexpr HavenThemeMesh    kHavenCrystals[]     = {
    {"model_pb_crystals_01", "christmas_tree_1.mesh", 0.0f, 0.0f, 27.7f},
    {"model_pb_crystals_02", "christmas_tree_2.mesh", 0.0f, 1.4f, 25.4f},
    {"model_pb_crystals_03", "christmas_tree_3.mesh", 1.5f, 8.0f, 31.3f},
    {"model_pb_crystals_04", "christmas_tree_4.mesh", -3.0f, 0.8f, 36.7f},
};
constexpr HavenThemeMesh kHavenCrystalPits[] = {
    {"model_pb_ground_crystal_01", "christmas_tree_2.mesh", -15.5f, 192.2f, 2834.0f},
    {"model_pb_ground_crystal_02", "christmas_tree_3.mesh", 75.9f, 269.4f, 2129.0f},
    {"model_pb_ground_crystal_03", "christmas_tree_4.mesh", 111.5f, 344.6f, 2101.0f},
};
constexpr HavenThemeMesh kHavenFlowers[] = {
    {"model_pb_toxicflower_01", "christmas_tree_1.mesh", -2.2f, 4.3f, 38.7f},
    {"model_pb_toxicflower_02", "christmas_tree_2.mesh", 6.5f, 3.0f, 31.5f},
    {"model_pb_toxicflower_03", "christmas_tree_3.mesh", -0.6f, 2.9f, 40.2f},
    {"model_pb_toxicflower_04", "christmas_tree_4.mesh", 3.1f, -1.8f, 43.8f},
};
constexpr HavenThemeMesh kHavenPurpleTrees[] = {
    {"model_pb_env_tree_02", "christmas_tree_1.mesh", 1.6f, 1.3f, 48.6f},
    {"model_pb_env_tree_03", "christmas_tree_4.mesh", -15.2f, 6.4f, 46.8f},
    {"model_pb_env_tree_04", "christmas_tree_3.mesh", 0.3f, -1.3f, 30.4f},
};
constexpr HavenThemeMesh kHavenGoldenTrees[] = {
    {"model_pb_env_tree_02", "fir_1.mesh", 1.6f, 1.3f, 48.6f},
    {"model_pb_env_tree_03", "fir_2.mesh", -15.2f, 6.4f, 46.8f},
    {"model_pb_env_tree_04", "fir_3.mesh", 0.3f, -1.3f, 30.4f},
};
// These cut holes in the ground for the crystal pits.
constexpr HavenThemeMesh kHavenPitMasks[] = {{"model_pb_ground_crystal_01_mask"},
                                             {"model_pb_ground_crystal_02_mask"},
                                             {"model_pb_ground_crystal_03_mask"}};
// Flat pictures of golden mushrooms and of rocks in sand, lying on the ground: the snow buries them.
constexpr HavenThemeMesh kHavenMushrooms[]   = {{"model_pb_env_mushroom_01"},
                                                {"model_pb_env_mushroom_02"},
                                                {"model_pb_env_mushroom_03"},
                                                {"model_pb_env_mushroom_04"}};
constexpr HavenThemeMesh kHavenGroundRocks[] = {{"model_pb_groundrock_01"},
                                                {"model_pb_groundrock_02"},
                                                {"model_pb_groundrock_03"},
                                                {"model_pb_groundrock_04"}};
// The glow and steam above the crystals, which add their colour to the picture.
constexpr HavenThemeValue kHavenNoGlow[] = {HavenVector("_Color", {})};

constexpr HavenThemeMaterial kHavenThemeMaterials[] = {
    {"mat_pb_ground", {}, kHavenGroundTextures, {}, true},
    {"mat_pb_water", kHavenIceValues, kHavenIceTextures, {}},
    {"cloud_2x2_soft_ab", kHavenFogValues, kHavenFogTextures, {}},
    {"mat_pb_crystals", {}, kHavenTreeTextures, kHavenCrystals},
    {"mat_pb_ground_crystals", {}, kHavenTreeTextures, kHavenCrystalPits},
    {"mat_pb_ground_crystals_mask", {}, {}, kHavenPitMasks},
    {"mat_pb_toxic_flower", {}, kHavenTreeTextures, kHavenFlowers},
    {"mat_pb_co_tree", {}, kHavenTreeTextures, kHavenPurpleTrees},
    {"mat_pb_env_tree_02", {}, kHavenTreeTextures, kHavenGoldenTrees},
    {"mat_pb_env_mushroom", {}, {}, kHavenMushrooms, true},
    {"mat_pb_env_groundrocks", {}, {}, kHavenGroundRocks, true},
    {"mat_fx_crystals", kHavenNoGlow, {}, {}},
    {"fx_smoke_wispy_add_02", kHavenNoGlow, {}, {}},
};

// --- State ---

// A texture of a material, or the mesh of a MeshFilter when `property` is empty, that is now the theme's.
struct HavenThemeSwap {
  il2cpp::GcHandle owner;
  std::string_view property;
  il2cpp::GcHandle original;
  il2cpp::GcHandle replacement;
};

// A material whose values are now the theme's, and what they were.
struct HavenThemeRepaint {
  il2cpp::GcHandle             material;
  std::string                  name;
  std::vector<HavenThemeValue> originals;
};

// What the game thread and the painting threads share.
struct HavenPainting {
  // Where the game may keep its bundles; fixed before the threads start.
  std::vector<std::filesystem::path> caches;

  std::mutex              mutex;
  std::condition_variable changed;
  // From here on guarded by the mutex.
  bool                                    stop    = false;
  bool                                    scan    = true; // a thread must look for bundles
  bool                                    scanned = false;
  std::set<std::string>                   names; // what can be painted
  std::deque<std::string>                 wanted;
  std::map<std::string, HavenThemeImage>  done;
  std::shared_ptr<const HavenSnowPainter> painter;
  std::set<std::string>                   claimed; // painted or being painted
  std::set<std::string>                   failed;
  int                                     busy = 0; // threads that are searching or painting

  // Nothing asked for is still to come.
  bool Settled() const
  { return scanned && !scan && busy == 0 && wanted.empty() && done.empty(); }
};

// The gate is scenery owned by the deck. Never insert it into the game's
// inventory, placement grid, selection manager or pending building actions.
struct GateCell {
  int x = -1, y = -1;
  bool operator==(const GateCell&) const = default;
};
il2cpp::GcHandle haven_manager;
std::string gate_command;

struct GateGrid {
  il2cpp::Object *buildings, *locked;
  int width, height;

  bool Fits(GateCell c) const
  {
    return c.x >= 2 && c.y >= 2 && c.x < width-2 && c.y < height-2;
  }
  bool Free(GateCell c) const
  {
    return Fits(c) && locked->Call<"AreAllUnlocked", bool>(c.x-2,c.y-2,5,5)
           && buildings->Call<"CanPlace", bool>(c.x-2,c.y-2,5,5);
  }
};

struct GateAnimation {
  il2cpp::GcHandle rotor, surge, surface, ripples;
  std::array<il2cpp::GcHandle, 7> locks;
  int lit = -1;
  float seconds = 0;
  int phase = -1;
};

struct GateInstance {
  GateCell cell;
  int degrees = 0;
  il2cpp::GcHandle root;
  GateAnimation animation;
  bool visible = false;
};

struct LocalDecorations {
  std::filesystem::path file;
  std::vector<GateInstance> gates;
  std::map<int64_t,int> rotations;
  struct Original {
    il2cpp::GcHandle transform;
    unity::Vector3 angles;
  };
  std::map<int64_t,Original> originals;
  Original ghost;
  haven::PreviewRotation rotation;
  il2cpp::GcHandle anchor, marker, tint, selectionEffect;
  GateInstance preview;
  haven::PlacementFeedback feedback{};
  haven::DecorationSelection selection;
  haven::GateGrab grab;
  std::optional<unity::Vector3> dragPosition;
  bool dragging = false;
  il2cpp::GcHandle pointerController;
  bool dragCamera = false;
  float dragThresholdSquared = 36.f;
  int moving = -1;
  bool editing = false, fixed = false;
  // Match the settled Haven view, never the rotating camera during section load.
  static constexpr float yaw = -130.f;
  il2cpp::GcHandle camera;
};

void SaveDecorations(const LocalDecorations& local)
{
  auto temp = local.file;
  temp += ".tmp";
  std::ofstream out(temp);
  out << "# Local Haven layout v1: stargate x y degrees, rotate buildingId degrees\n";
  for (const auto& g : local.gates)
    out << "stargate " << g.cell.x << ' ' << g.cell.y << ' ' << g.degrees << '\n';
  for (auto [id,angle] : local.rotations)
    if (angle)
      out << "rotate " << id << ' ' << angle << '\n';
  out.close();
  std::error_code ec;
  if (out)
    std::filesystem::rename(temp,local.file,ec);
  if (!out || ec)
    spdlog::warn("[LocalGate] unable to save local layout {}",ec.message());
}

bool Overlaps(GateCell a, GateCell b, int radius)
{
  return std::abs(a.x-b.x)<=radius && std::abs(a.y-b.y)<=radius;
}

void ReadDecorations(LocalDecorations& local, const GateGrid& grid)
{
  std::ifstream in(local.file);
  std::string line;
  while (std::getline(in,line)) {
    std::istringstream row(line);
    std::string kind;
    int angle;
    int64_t id;
    GateCell c;
    row >> kind;
    if (kind == "stargate" && row >> c.x >> c.y >> angle && grid.Fits(c) &&
        !std::ranges::any_of(local.gates,[&](const auto& g){return Overlaps(g.cell,c,4);}))
      local.gates.push_back({c,angle%360});
    if (kind == "rotate" && row >> id >> angle && id > 0)
      local.rotations[id] = angle%360;
  }
}

struct HavenTheme {
  LocalDecorations local;
  il2cpp::GcHandle preview_sprite;
  il2cpp::GcHandle alloy, horizon, glow, unlit, floor, ink;
  std::map<std::string_view, il2cpp::GcHandle> parts;
  std::vector<std::pair<il2cpp::GcHandle, il2cpp::GcHandle>> decor;
  std::vector<il2cpp::GcHandle> gate_renderers;

  il2cpp::GcHandle palette, garden;
  HavenStyle style = HavenStyle::Default;
  bool on = false;
  // Snow painted on the game's textures, by their names. An empty handle is still being painted.
  std::shared_ptr<HavenPainting>          painting;
  std::map<std::string, il2cpp::GcHandle> painted;
  // Textures that were not found, and whether some have not been searched for again.
  std::set<std::string> missed;
  bool                  search = false;
  // Created when something first needs them.
  std::unordered_map<std::string_view, il2cpp::GcHandle>      textures;
  std::unordered_map<const HavenThemeMesh*, il2cpp::GcHandle> meshes;
  std::vector<HavenThemeSwap>                                 swaps;
  std::vector<HavenThemeRepaint>                              repaints;
  size_t                                                      reported_swaps = 0;
};
// Leaked on purpose: its GC handles must not be released by static destructors after the runtime is gone.
HavenTheme& haven_theme = *new HavenTheme;

// --- Files ---

unity::Mesh* CreateHavenMesh(const HavenThemeModel& model)
{
  static_assert(sizeof(unity::Vector2) == 8 && sizeof(unity::Vector3) == 12 && sizeof(unity::Vector4) == 16);
  const auto as = []<typename T>(const auto& values, T) {
    return std::span<const T>(reinterpret_cast<const T*>(values.data()), values.size());
  };
  return unity::Mesh::Create(as(model.positions, unity::Vector3{}), as(model.normals, unity::Vector3{}),
                             as(model.tangents, unity::Vector4{}), as(model.uv, unity::Vector2{}), model.triangles);
}

std::span<const uint8_t> HavenFileBytes(std::string_view name)
{
  const auto file = std::ranges::find(HavenWinterFiles(), name, &HavenWinterFile::name);
  return file == HavenWinterFiles().end() ? std::span<const uint8_t>() : file->bytes;
}

// The loaded asset behind `handle`, or the one `create` makes for it, which Unity then keeps while nothing uses it.
template <typename T> T* KeptHavenAsset(il2cpp::GcHandle& handle, auto create)
{
  if (auto* loaded = handle.Get<T>(); unity::Alive(loaded))
    return loaded;
  T* asset = create();
  if (!asset)
    return nullptr;
  asset->SetHideFlags(unity::kDontUnloadUnusedAsset);
  handle = il2cpp::GcHandle::Strong(asset);
  return asset;
}

unity::Texture2D* HavenTexture(std::string_view file)
{
  return KeptHavenAsset<unity::Texture2D>(haven_theme.textures[file], [&]() -> unity::Texture2D* {
    if (file.ends_with(".png")) {
      const auto bytes = HavenFileBytes(file);
      return unity::Texture2D::Decode(bytes.data(), bytes.size(), true);
    }
    const auto image = ReadHavenThemeImage(HavenFileBytes(file));
    return image ? unity::Texture2D::FromDxt(image->width, image->height, image->alpha, image->data.data(),
                                             image->data.size())
                 : nullptr;
  });
}

unity::Mesh* HavenMesh(const HavenThemeMesh& mesh)
{
  return KeptHavenAsset<unity::Mesh>(haven_theme.meshes[&mesh], [&]() -> unity::Mesh* {
    if (mesh.file.empty())
      return CreateHavenMesh({});
    auto file = mesh.file;
    const bool tree = mesh.mesh.starts_with("model_pb_env_tree");
    const bool pit = mesh.mesh.starts_with("model_pb_ground_crystal");
    switch (haven_theme.style) {
      case HavenStyle::Fall: file = tree ? "maple.mesh" : "pumpkin.mesh"; break;
      case HavenStyle::Spring: file = tree || pit ? "sakura.mesh" : "blossom.mesh"; break;
      case HavenStyle::Summer: file = tree ? "palm.mesh" : "pool.mesh"; break;
      case HavenStyle::Stargate: return CreateHavenMesh({});
      default: break;
    }
    auto model = ReadHavenThemeModel(HavenFileBytes(file));
    if (!model)
      return nullptr;
    const float size = mesh.scale * (haven_theme.style == HavenStyle::Winter ? 1.f :
                                     tree ? 1.65f : haven_theme.style == HavenStyle::Summer ? 2.0f : 1.4f);
    for (auto& [x, y, z] : model->positions) {
      x = x * size + mesh.x;
      y = y * size;
      z = z * size + mesh.z;
    }
    return CreateHavenMesh(*model);
  });
}

// --- Swapping ---

unity::Asset* HavenSwapCurrent(Il2CppObject* owner, std::string_view property)
{
  if (property.empty())
    return static_cast<unity::MeshFilter*>(owner)->sharedMesh();
  auto* name     = il2cpp::NewString(property);
  auto* material = static_cast<unity::Material*>(owner);
  return material->HasProperty(name) ? material->GetTexture(name) : nullptr;
}

void SetHavenSwap(Il2CppObject* owner, std::string_view property, Il2CppObject* asset)
{
  if (property.empty())
    static_cast<unity::MeshFilter*>(owner)->SetSharedMesh(static_cast<unity::Mesh*>(asset));
  else
    static_cast<unity::Material*>(owner)->SetTexture(il2cpp::NewString(property), static_cast<unity::Texture*>(asset));
}

// Whether Unity must keep a swap's original while nothing uses it, for ClearHavenTheme to put back.
void KeepHavenOriginal(const HavenThemeSwap& swap, bool keep)
{
  auto* original = swap.original.Get<unity::Asset>();
  if (!unity::Alive(original))
    return;
  const auto flags = original->HideFlags();
  original->SetHideFlags(keep ? flags | unity::kDontUnloadUnusedAsset : flags & ~unity::kDontUnloadUnusedAsset);
}

void SwapHavenAsset(Il2CppObject* owner, std::string_view property, unity::Asset* replacement)
{
  Il2CppObject* original = HavenSwapCurrent(owner, property);
  if (!unity::Alive(original))
    return;
  if (original == replacement) {
    // Either done before, or the game copied a material that wears the theme. The copy's original is the first one's.
    const HavenThemeSwap* first = nullptr;
    for (const auto& swap : haven_theme.swaps) {
      if (swap.property != property || swap.replacement.Get() != replacement)
        continue;
      if (swap.owner.Get() == owner)
        return;
      first = &swap;
    }
    if (!first)
      return;
    original = first->original.Get();
  } else {
    SetHavenSwap(owner, property, replacement);
  }
  haven_theme.swaps.push_back({.owner       = il2cpp::GcHandle::Strong(owner),
                               .property    = property,
                               .original    = il2cpp::GcHandle::Strong(original),
                               .replacement = il2cpp::GcHandle::Strong(replacement)});
  KeepHavenOriginal(haven_theme.swaps.back(), true);
}

void SetHavenValue(unity::Material* material, const HavenThemeValue& value)
{
  auto* property = il2cpp::NewString(value.property);
  if (value.vector)
    material->SetVector(property, value.value);
  else
    material->SetFloat(property, value.value.x);
}

void RepaintHavenMaterial(unity::Material* material, const std::string& name, const HavenThemeMaterial& theme)
{
  if (theme.values.empty())
    return;
  const HavenThemeRepaint* first = nullptr;
  for (const auto& repaint : haven_theme.repaints) {
    if (repaint.material.Get() == material)
      return;
    // A second material of that name is the game's copy of the first, which may wear the theme already.
    if (repaint.name == name)
      first = &repaint;
  }
  HavenThemeRepaint repaint{.material = il2cpp::GcHandle::Strong(material), .name = name};
  if (first)
    repaint.originals = first->originals;
  for (const auto& value : theme.values) {
    auto* property = il2cpp::NewString(value.property);
    if (!material->HasProperty(property))
      continue;
    if (!first)
      repaint.originals.push_back(
          {.property = value.property,
           .vector   = value.vector,
           .value    = value.vector ? material->GetVector(property) : unity::Vector4{material->GetFloat(property)}});
    SetHavenValue(material, value);
  }
  haven_theme.repaints.push_back(std::move(repaint));
}

// Lets go of what the game has unloaded.
void PruneHavenTheme()
{
  std::erase_if(haven_theme.repaints,
                [](const HavenThemeRepaint& repaint) { return !unity::Alive(repaint.material.Get()); });
  const auto pruned = std::erase_if(haven_theme.swaps, [](const HavenThemeSwap& swap) {
    if (unity::Alive(swap.owner.Get()))
      return false;
    KeepHavenOriginal(swap, false);
    return true;
  });
  // Owners can share an original, so one that is still needed may just have been let go.
  if (pruned)
    for (const auto& swap : haven_theme.swaps)
      KeepHavenOriginal(swap, true);
}

// The game adds " (Instance)" to the name of a material it copies for one object.
std::string HavenMaterialName(unity::Material* material)
{
  auto name = AsciiStrToLower(material->Name());
  name.resize(std::min(name.size(), name.find(" (instance)")));
  return name;
}

// --- Painted snow ---

// Where the game's asset cache may be: where Unity says, or else around its default for the platform.
std::vector<std::filesystem::path> HavenCaches()
{
  using unity::Application;
  std::vector<std::filesystem::path> caches{File::FromUtf8(unity::Caching::DefaultPath()),
                                            File::FromUtf8(Application::TemporaryCachePath())};
#if _WIN32
  // The cache is in a folder of LocalLow/Unity named after the company and product, though not to the letter. The
  // player's data is in LocalLow/<company>/<product>.
  caches.push_back(File::FromUtf8(Application::PersistentDataPath()).parent_path().parent_path() / "Unity");
#else
  if (const char* home = std::getenv("HOME"))
    caches.push_back(std::filesystem::path(home) / "Library/Caches" / Application::Identifier());
#endif
  return caches;
}

// Looks for bundles in the first cache that has any.
std::shared_ptr<const HavenSnowPainter> FindHavenPainter(const std::vector<std::filesystem::path>& caches)
{
  for (const auto& place : caches)
    for (const auto& cache : FindHavenCaches(place))
      if (auto painter = std::make_shared<const HavenSnowPainter>(cache); !painter->Names().empty())
        return painter;
  return nullptr;
}

void SearchHavenBundles(HavenPainting& painting, std::unique_lock<std::mutex>& lock)
{
  std::shared_ptr<const HavenSnowPainter> painter;
  std::vector<std::string>                names;
  lock.unlock();
  try {
    painter = FindHavenPainter(painting.caches);
    if (painter)
      names = painter->Names();
  } catch (const std::exception& error) {
    spdlog::warn("[HavenTheme] cannot look for the game's textures: {}", error.what());
  }
  lock.lock();
  if (!painting.scanned && names.empty()) {
    std::string places;
    for (const auto& cache : painting.caches) {
      // Without what comes before, which names the player's account.
      const auto text = (cache.parent_path().filename() / cache.filename()).generic_u8string();
      places += fmt::format("{}\"{}\"", places.empty() ? "" : ", ", std::string(text.begin(), text.end()));
    }
    spdlog::warn("[HavenTheme] no snow on buildings and roads yet: the game's downloaded textures are not in {}",
                 places);
  }
  painting.painter = std::move(painter);
  painting.names   = {names.begin(), names.end()};
  painting.scanned = true;
  for (const auto& name : painting.failed)
    painting.names.erase(name);
}

void PaintNextHavenTexture(HavenPainting& painting, std::unique_lock<std::mutex>& lock)
{
  const auto name = std::move(painting.wanted.front());
  painting.wanted.pop_front();
  // Another thread may have painted it along with one that belongs with it.
  if (painting.claimed.contains(name) || !painting.names.contains(name))
    return;
  const auto painter  = painting.painter;
  const auto together = painter->Together(name);
  painting.claimed.insert(together.begin(), together.end());
  std::vector<std::pair<std::string, HavenThemeImage>> images;
  lock.unlock();
  try {
    images = painter->Paint(name);
  } catch (const std::exception& error) {
    spdlog::warn("[HavenTheme] no snow on {}: {}", name, error.what());
  }
  lock.lock();
  for (const auto& other : together)
    if (std::ranges::find(images, other, &std::pair<std::string, HavenThemeImage>::first) == images.end()) {
      painting.failed.insert(other);
      painting.names.erase(other);
    }
  for (auto& [painted, image] : images)
    painting.done.insert_or_assign(painted, std::move(image));
}

// A painting thread. It never touches the game.
void RunHavenPainting(std::shared_ptr<HavenPainting> painting)
{
  std::unique_lock lock(painting->mutex);
  while (true) {
    painting->changed.wait(
        lock, [&] { return painting->stop || painting->scan || (painting->scanned && !painting->wanted.empty()); });
    if (painting->stop)
      return;
    ++painting->busy;
    if (std::exchange(painting->scan, false)) {
      const bool first = !painting->scanned;
      SearchHavenBundles(*painting, lock);
      painting->changed.notify_all();
      if (first) {
        // Not counted as busy: a painting that needs this waits for it anyway.
        --painting->busy;
        lock.unlock();
        HavenSnowPainter::Warm();
        lock.lock();
        continue;
      }
    } else {
      PaintNextHavenTexture(*painting, lock);
    }
    --painting->busy;
  }
}

void StartHavenPainting()
{
  haven_theme.painting         = std::make_shared<HavenPainting>();
  haven_theme.painting->caches = HavenCaches();
  // Half the processor at most, and no more than is worth the memory.
  const auto threads = std::clamp(std::thread::hardware_concurrency() / 2, 1u, 4u);
  for (unsigned i = 0; i < threads; ++i)
    std::thread(RunHavenPainting, haven_theme.painting).detach();
}

void StopHavenPainting()
{
  if (!haven_theme.painting)
    return;
  {
    const std::lock_guard lock(haven_theme.painting->mutex);
    haven_theme.painting->stop = true;
  }
  haven_theme.painting->changed.notify_all();
  haven_theme.painting.reset();
}

// Turns what has been painted into textures: a few at a time, or all of it behind the loading screen.
void CollectHavenPaintings(bool loading)
{
  constexpr size_t                                     kMost = 8;
  std::vector<std::pair<std::string, HavenThemeImage>> images;
  {
    // The game downloads a building when it first shows it, which may be after the search for bundles.
    static Throttle       throttle(std::chrono::seconds(20));
    const std::lock_guard lock(haven_theme.painting->mutex);
    if (haven_theme.search && (throttle.Due() || loading)) {
      haven_theme.search         = false;
      haven_theme.painting->scan = true;
      haven_theme.painting->changed.notify_one();
    }
    auto& done = haven_theme.painting->done;
    while (!done.empty() && (loading || images.size() < kMost)) {
      auto first = done.extract(done.begin());
      images.emplace_back(first.key(), std::move(first.mapped()));
    }
  }
  for (const auto& [name, image] : images)
    KeptHavenAsset<unity::Texture2D>(haven_theme.painted[name], [&] {
      return unity::Texture2D::FromDxt(image.width, image.height, image.alpha, image.data.data(), image.data.size());
    });
}

// Whether the game's texture `name` can wear painted snow, or may turn out to. Asks for it the first time.
bool WantHavenPainting(const std::string& name)
{
  auto&                 painting = *haven_theme.painting;
  const std::lock_guard lock(painting.mutex);
  if (!painting.scanned)
    return true;
  if (painting.names.contains(name)) {
    if (haven_theme.painted.try_emplace(name).second) {
      painting.wanted.push_back(name);
      painting.changed.notify_one();
    }
    return true;
  }
  // Every building has a number. Other textures are simply not among those that get snow.
  constexpr std::string_view kBuilding = "texture_pb_";
  if (name.starts_with(kBuilding) && name.size() > kBuilding.size() && name[kBuilding.size()] >= '0'
      && name[kBuilding.size()] <= '9' && haven_theme.missed.insert(name).second)
    haven_theme.search = true;
  return false;
}

// Puts painted snow on a material. Whether it has some, or may get some once it is painted.
bool PaintHavenMaterial(unity::Material* material)
{
  bool painted = false;
  for (const std::string_view property : {"_MainTex", "_MSAETex"}) {
    auto* current = HavenSwapCurrent(material, property);
    if (!unity::Alive(current))
      continue;
    // The theme's own textures have no name. Swapping one for itself notes a material that the game copied.
    if (std::ranges::any_of(haven_theme.swaps,
                            [&](const HavenThemeSwap& swap) { return swap.replacement.Get() == current; })) {
      SwapHavenAsset(material, property, current);
      painted = true;
      continue;
    }
    const auto name = AsciiStrToLower(current->Name());
    if (!WantHavenPainting(name))
      continue;
    painted = true;
    if (const auto found = haven_theme.painted.find(name); found != haven_theme.painted.end())
      if (auto* texture = found->second.Get<unity::Texture2D>(); unity::Alive(texture))
        SwapHavenAsset(material, property, texture);
  }
  return painted;
}

// --- Applying ---

// The placement grid is centered on the Haven origin. Keep the last dimensions
// across visits because Unity can reuse the grid without setting its size again.
using GridQuad = il2cpp::Class<"Assembly-CSharp", "Digit.Prime.PlanetaryBase", "PlanetaryStarbaseGridQuad">;
int grid_columns = 60, grid_rows = 60;
float cell_x = 120, cell_z = 120;

void GridSizeHook(auto original, il2cpp::Object* self, int32_t x, int32_t z)
{
  original(self,x,z);
  if (x > 0 && z > 0) {
    grid_columns = x;
    grid_rows = z;
  }
}

void CellSizeHook(auto original, il2cpp::Object* self, float x, float z)
{
  original(self,x,z);
  if (x > 0 && z > 0) {
    cell_x = x;
    cell_z = z;
  }
}

unity::Material* OceanMaterial(il2cpp::GcHandle& handle, unity::Material* source, std::string_view texture)
{
  if (auto* stored = handle.Get<unity::Material>(); unity::Alive(stored))
    return stored;
  auto* base = HavenTexture(texture);
  if (!base)
    return nullptr;
  auto* shader = source ? source->shader() : nullptr;
  if (&handle == &haven_theme.alloy)
    shader = unity::Shader::Find("Unlit/Texture");
  if (!source && !unity::Alive(shader))
    shader = unity::Shader::Find("Sprites/Default");
  if (!unity::Alive(shader))
    return nullptr;
  auto* material = source ? il2cpp::New<unity::Material>(source) : il2cpp::New<unity::Material>(shader);
  if (!material)
    return nullptr;
  material->SetTexture(il2cpp::NewString("_MainTex"), base);
  if (source) {
    material->Set<"mainTextureScale">(unity::Vector2{1,1});
    material->Set<"mainTextureOffset">(unity::Vector2{0,0});
  }
  if (source && material->HasProperty(il2cpp::NewString("_BumpMap")))
    material->SetTexture(il2cpp::NewString("_BumpMap"), HavenTexture("flat_normal.dds"));
  material->Set<"name">(il2cpp::NewString("HavenAlloy"));
  handle = il2cpp::GcHandle::Strong(material);
  return material;
}

unity::Mesh* OceanMesh(std::string_view file)
{
  return KeptHavenAsset<unity::Mesh>(haven_theme.parts[file], [&] {
    if (file == "platform" || file == "sea") {
      HavenThemeModel m;
      m.positions = {{{-.5f,0,-.5f}},{{-.5f,0,.5f}},{{.5f,0,.5f}},{{.5f,0,-.5f}}};
      if (file == "sea")
        for (auto& v : m.positions) { v[0] *= 90; v[2] *= 90; }
      m.normals.resize(4,{0,1,0});
      m.tangents.resize(4,{1,0,0,-1});
      m.uv = {{{0,0}},{{0,1}},{{1,1}},{{1,0}}};
      m.triangles = {0,1,2,0,2,3};
      return CreateHavenMesh(m);
    }
    const auto model = ReadHavenThemeModel(HavenFileBytes(file));
    return model ? CreateHavenMesh(*model) : nullptr;
  });
}

unity::Transform* OceanPart(unity::Transform* parent, std::string_view file, unity::Material* material)
{
  auto* mesh = OceanMesh(file);
  if (!mesh || !material)
    return nullptr;
  auto* object = unity::GameObject::Create(file);
  if (!object)
    return nullptr;
  auto* filter = object->AddComponent<unity::MeshFilter>();
  auto* draw = object->AddComponent<unity::MeshRenderer>();
  if (!filter || !draw) {
    unity::Destroy(object);
    return nullptr;
  }
  filter->SetSharedMesh(mesh);
  draw->SetSharedMaterial(material);
  auto* t = object->transform();
  t->SetParent(parent,false);
  return t;
}

void AnimateGate(GateAnimation& gate)
{
  auto* rotor = gate.rotor.Get<unity::Transform>();
  if (!unity::Alive(rotor))
    return;
  auto* surface = gate.surface.Get<unity::Transform>();
  auto* surge = gate.surge.Get<unity::Transform>();
  auto* ripples = gate.ripples.Get<unity::Transform>();
  if (!unity::Alive(surface) || !unity::Alive(surge) || !unity::Alive(ripples))
    return;
  gate.seconds = std::fmod(gate.seconds + unity::Time::deltaTime(), 62.f);
  const float t = gate.seconds;
  constexpr float step = 1.65f;
  constexpr float lockTime = step * 7;
  constexpr float open = lockTime + .8f;
  constexpr float stable = open + 1.35f;
  constexpr float closing = stable + 8;
  constexpr float idle = closing + .7f;
  const int count = t >= idle ? 0 : std::min(7,static_cast<int>(t/step));
  if (count != gate.lit) {
    for (int i = 0; i < 7; ++i) {
      auto* mark = gate.locks[i].Get<unity::MeshRenderer>();
      auto* lens = (i < count ? haven_theme.glow : haven_theme.unlit).Get<unity::Material>();
      if (unity::Alive(mark) && unity::Alive(lens))
        mark->SetSharedMaterial(lens);
    }
    gate.lit = count;
  }
  const int phase = t < lockTime ? 0 : t < open ? 1 : t < stable ? 2 : t < closing ? 3 : t < idle ? 4 : 5;
  if (phase != gate.phase) {
    gate.phase = phase;
    surge->gameObject()->SetActive(phase == 2);
    surface->gameObject()->SetActive(phase >= 2 && phase <= 4);
    ripples->gameObject()->SetActive(phase >= 2 && phase <= 4);
  }
  if (phase <= 1) {
    constexpr float stops[] = {0, 270, 90, 410, 180, 460, 140, 360};
    const int i = std::min(count,6);
    const float u = std::clamp((t-i*step)/(step-.24f),0.f,1.f);
    rotor->SetLocalEulerAngles({0,0,stops[i]+(stops[i+1]-stops[i])*u*u*(3-2*u)});
  }
  if (phase == 2) {
    const float u = (t-open)/(stable-open);
    const float strength = std::sin(u*std::numbers::pi_v<float>);
    surge->SetLocalScale({1,1,.05f+1.55f*strength*strength});
    surge->SetLocalEulerAngles({0,0,165*u});
  }
  if (phase >= 2 && phase <= 4) {
    const float size = std::clamp(std::min((t-open)*6.f,(idle-t)/.7f),0.f,1.f);
    // Let two translucent wave fields drift past each other at different depths.
    surface->SetLocalScale({size,size,.68f+.14f*std::sin(t*3)});
    surface->SetLocalEulerAngles({0,0,9*t+2*std::sin(t*2)});
    ripples->SetLocalScale({size,size,1.35f+.16f*std::sin(t*4)});
    ripples->SetLocalEulerAngles({0,0,51-6*t+3*std::sin(t*1.7f)});
    auto* material = haven_theme.horizon.Get<unity::Material>();
    if (!haven_theme.ink.Get())
      haven_theme.ink = il2cpp::GcHandle::Strong(reinterpret_cast<Il2CppObject*>(il2cpp::NewString("_Color")));
    if (unity::Alive(material))
      material->SetVector(reinterpret_cast<Il2CppString*>(haven_theme.ink.Get()),{1.f,.95f+.05f*std::sin(t*5),1.f,.91f+.06f*std::sin(t*4)});
  }
}

void MountGate(unity::Transform* t, GateAnimation& instance)
{
  auto* blue = OceanMaterial(haven_theme.horizon,nullptr,"horizon.png");
  auto* crystal = OceanMaterial(haven_theme.glow,nullptr,"alloy.png");
  auto* unlit = OceanMaterial(haven_theme.unlit,nullptr,"alloy.png");
  if (!unlit || !crystal || !blue)
    return;
  unlit->SetVector(il2cpp::NewString("_Color"),{.52f,.42f,.43f,1.f});
  auto* rotor = OceanPart(t,"rotor.mesh",crystal);
  GateAnimation animation;
  // Match the seven sockets in ocean.py, leaving the pedestal clear.
  constexpr int angles[] = {40, -40, 80, -80, 120, -120, 0};
  for (int i = 0; i < 7; ++i) {
    auto* mark = OceanPart(t,"lock.mesh",unlit);
    if (!mark)
      return;
    mark->SetLocalEulerAngles({0,0,static_cast<float>(angles[i])});
    animation.locks[i] = il2cpp::GcHandle::Strong(mark->gameObject()->GetComponent<unity::MeshRenderer>());
  }
  auto* surface = OceanPart(t,"surface.mesh",blue);
  auto* ripples = OceanPart(t,"surface.mesh",blue);
  auto* surge = OceanPart(t,"surge.mesh",blue);
  if (rotor && surface && ripples && surge) {
    animation.rotor = il2cpp::GcHandle::Strong(rotor);
    animation.surge = il2cpp::GcHandle::Strong(surge);
    animation.surface = il2cpp::GcHandle::Strong(surface);
    animation.ripples = il2cpp::GcHandle::Strong(ripples);
    instance = std::move(animation);
    AnimateGate(instance);
  }
}


// Place additional geometry in the source mesh's local coordinates. Its parent
// owns the lifetime when a building streams out or a visit ends.
void DecorateHaven(unity::Renderer* renderer, std::string_view name, unity::Material* source)
{
  const auto style = haven_theme.style;
  const bool city = style == HavenStyle::Stargate && name == "mat_pb_ground";
  const bool garden = name == "mat_pb_env_mushroom" &&
                      (style == HavenStyle::Fall || style == HavenStyle::Spring || style == HavenStyle::Summer);
  const bool leaves = style == HavenStyle::Fall && (name.contains("asphalt") ||
      (name.starts_with("mat_pb_2") && !name.ends_with("_veg") && !name.ends_with("_mask")));
  if (!city && !leaves && !garden)
    return;
  auto* object = renderer->gameObject();
  auto* filter = object ? object->GetComponent<unity::MeshFilter>() : nullptr;
  auto* mesh = filter ? filter->sharedMesh() : nullptr;
  if (!unity::Alive(mesh) || mesh->Name().empty())
    return;
  auto& decor = haven_theme.decor;
  if (std::ranges::any_of(decor, [&](auto& item) { return item.first.Get() == filter && unity::Alive(item.second.Get()); }))
    return;
  if (garden) {
    // These are the game's original shoreline and field vegetation anchors.
    const auto at = object->transform()->localPosition();
    const int seed = static_cast<int>(std::abs(at.x*17.f + at.z*31.f));
    const bool grove = seed%4 == 0;
    const auto file = style == HavenStyle::Spring ? (grove ? "sakura.mesh" : "petalbed.mesh") :
                      style == HavenStyle::Summer ? (grove ? "palm.mesh" : "tropicalbed.mesh") :
                                                    (grove ? "maple.mesh" : "autumnbed.mesh");
    auto* material = OceanMaterial(haven_theme.garden,nullptr,"palette.png");
    if (auto* shrub = OceanPart(object->transform(),file,material)) {
      float size = (grove ? 136.f : 75.f) + (seed%43);
      shrub->SetLocalScale({size,size,size});
      shrub->SetLocalEulerAngles({0,static_cast<float>(seed%360),0});
      decor.emplace_back(il2cpp::GcHandle::Strong(filter),il2cpp::GcHandle::Strong(shrub->gameObject()));
    }
    return;
  }
  const auto [center, extents] = mesh->Get<"bounds", unity::Bounds>();
  const float width = 2 * std::max(extents.x, extents.z);
  if (!(width > 0))
    return;
  auto* shared = OceanMesh(city ? "platform" : "litter.mesh");
  auto* material = city ? OceanMaterial(haven_theme.floor,source,"deck.png") :
                          OceanMaterial(haven_theme.palette,nullptr,"palette.png");
  if (!material)
    return;
  if (!shared)
    return;
  auto* child = unity::GameObject::Create("HavenSeason");
  if (!child)
    return;
  auto* target = child->AddComponent<unity::MeshFilter>();
  auto* draw = child->AddComponent<unity::MeshRenderer>();
  if (!target || !draw) {
    unity::Destroy(child);
    return;
  }
  target->SetSharedMesh(shared);
  draw->SetSharedMaterial(material);
  auto* t = child->transform();
  t->SetParent(object->transform(), false);
  const bool road = name.contains("asphalt");
  if (city) {
    const auto scale = object->transform()->parent()->localScale();
    const float w = grid_columns * cell_x / std::max(.001f,std::abs(scale.x));
    const float h = grid_rows * cell_z / std::max(.001f,std::abs(scale.z));
    t->SetLocalScale({w,std::min(w,h),h});
    t->SetLocalPosition({0,-2.f,0});
    auto* metal = OceanMaterial(haven_theme.alloy,nullptr,"alloy.png");
    for (int edge = 0; edge < 4; ++edge)
      if (auto* wing = OceanPart(t,"piers.mesh",metal))
        wing->SetLocalEulerAngles({0,90.f*edge,0});
    haven_theme.gate_renderers.push_back(il2cpp::GcHandle::Strong(renderer));
    renderer->Set<"enabled">(false);
  } else {
    const float size = width*(road ? .8f : .32f);
    t->SetLocalScale({size,size,size});
    t->SetLocalPosition({center.x + (road ? 0.f : .46f*width),
                         center.y + (road ? extents.y : -extents.y) + width*.004f,center.z});
  }
  decor.emplace_back(il2cpp::GcHandle::Strong(filter), il2cpp::GcHandle::Strong(child));
}

void ApplySeasonMaterial(unity::Material* material, const std::string& name, const HavenThemeMaterial& theme)
{
  const auto style = haven_theme.style;
  if (name == "mat_pb_ground")
    return; // Preserve the native terrain texture and its baked shadows.
  if (name == "cloud_2x2_soft_ab") {
    const auto tint = style == HavenStyle::Stargate ? unity::Vector4{2.8f,2.8f,2.8f,.095f} :
                      style == HavenStyle::Fall ? unity::Vector4{4.f,3.8f,.3f,.21f} :
                      style == HavenStyle::Spring ? unity::Vector4{4.f,4.f,2.f,.20f} :
                      unity::Vector4{2.f,5.f,2.f,.14f};
    const HavenThemeValue mist[] = {HavenVector("_TintColor", tint)};
    RepaintHavenMaterial(material, name, {name, mist, {}, {}});
  } else if (name == "mat_pb_water") {
    constexpr HavenThemeValue water[] = {
        HavenVector("_ShallowColor", {.08f,.84f,.87f,1.f}), HavenVector("_DeepColor", {.015f,.18f,.42f,1.f}),
        HavenNumber("_ReflIntensity", 1.65f), HavenNumber("_CrestIntensity", .85f),
        HavenNumber("_FoamSpeed", .35f), HavenNumber("_NormalStrength", .42f)};
    RepaintHavenMaterial(material, name, {name, water, {}, {}});
  } else if (!theme.meshes.empty() && !theme.textures.empty()) {
    if (auto* texture = HavenTexture("palette.png"))
      SwapHavenAsset(material, "_MainTex", texture);
    if (auto* flat = HavenTexture("flat_normal.dds"))
      SwapHavenAsset(material, "_BumpMap", flat);
  } else if (name == "mat_fx_crystals" || name == "fx_smoke_wispy_add_02")
    RepaintHavenMaterial(material, name, theme);
}

void ApplyHavenThemeTo(unity::Renderer* renderer, std::unordered_map<unity::Material*, bool>& painted)
{
  if (haven_theme.style == HavenStyle::Stargate) {
    auto* object = renderer->gameObject();
    auto* filter = object ? object->GetComponent<unity::MeshFilter>() : nullptr;
    auto* mesh = filter ? filter->sharedMesh() : nullptr;
    const auto key = AsciiStrToLower(unity::Alive(mesh) ? mesh->Name() : object ? object->Name() : "");
    if (key.contains("mushroom") || key.contains("ground_crystal") || key.starts_with("model_pb_crystal")) {
      if (renderer->enabled()) {
        haven_theme.gate_renderers.push_back(il2cpp::GcHandle::Strong(renderer));
        renderer->Set<"enabled">(false);
      }
      return;
    }
  }
  for (auto* material : il2cpp::Items(renderer->sharedMaterials())) {
    if (!unity::Alive(material))
      continue;
    const auto  name  = HavenMaterialName(material);
    const auto* theme = std::ranges::find(kHavenThemeMaterials, name, &HavenThemeMaterial::name);
    const bool  known = theme != std::end(kHavenThemeMaterials);
    // Many objects share a material.
    const auto [seen, first] = painted.try_emplace(material, false);
    if (!haven_theme.painting)
      DecorateHaven(renderer, name, material);
    if (haven_theme.style == HavenStyle::Stargate) {
      if (name == "mat_pb_water") {
        auto* filter = renderer->gameObject()->GetComponent<unity::MeshFilter>();
        if (filter && unity::Alive(filter->sharedMesh()) && filter->sharedMesh()->Name() == "Plane")
          if (auto* plane = OceanMesh("sea"))
            SwapHavenAsset(filter,"",plane);
      }
      const bool hide = name == "mat_pb_terraincorruption" || name == "mat_pb_stones" ||
                        name == "mat_pb_plants" || name.contains("mushroom") || name.contains("crystal") ||
                        name == "mat_pb_toxic_flower" || name == "fx_smoke_wispy_add_02";
      if (hide && renderer->enabled()) {
        haven_theme.gate_renderers.push_back(il2cpp::GcHandle::Strong(renderer));
        renderer->Set<"enabled">(false);
      }
    }
    if (haven_theme.painting && first && (!known || theme->unpainted))
      seen->second = PaintHavenMaterial(material);
    if (!known || seen->second)
      continue;
    if (!theme->meshes.empty()) {
      auto* object = renderer->gameObject();
      auto* filter = object ? object->GetComponent<unity::MeshFilter>() : nullptr;
      auto* mesh   = filter ? filter->sharedMesh() : nullptr;
      if (unity::Alive(mesh)) {
        // The theme's own meshes have no name, so one that is already in place matches nothing here.
        const auto found = std::ranges::find(theme->meshes, AsciiStrToLower(mesh->Name()), &HavenThemeMesh::mesh);
        if (auto* replacement = found == theme->meshes.end() ? nullptr : HavenMesh(*found))
          SwapHavenAsset(filter, "", replacement);
      }
    }
    if (!first)
      continue;
    if (!haven_theme.painting) {
      ApplySeasonMaterial(material, name, *theme);
      continue;
    }
    RepaintHavenMaterial(material, name, *theme);
    for (const auto& [property, file] : theme->textures)
      if (auto* replacement = HavenTexture(file))
        SwapHavenAsset(material, property, replacement);
  }
}

unity::Renderer* HavenFogRenderer()
{
  auto* volume    = FogVolume::Instance();
  auto* particles = unity::Alive(volume) ? volume->fogParticleSystem() : nullptr;
  auto* object    = unity::Alive(particles) ? particles->gameObject() : nullptr;
  return object ? object->GetComponent<unity::Renderer>() : nullptr;
}

// Puts the theme on what the Haven has loaded so far. Whether nothing is left to paint for that.
bool ApplyHavenTheme(unity::GameObject* root, bool loading)
{
  PruneHavenTheme();
  std::erase_if(haven_theme.decor, [](auto& item) { return !unity::Alive(item.second.Get()); });
  if (haven_theme.painting)
    CollectHavenPaintings(loading);
  std::unordered_map<unity::Material*, bool> painted;
  for (auto* renderer : il2cpp::Items(root->GetComponentsInChildren<unity::Renderer>(true)))
    if (renderer)
      ApplyHavenThemeTo(renderer, painted);
  if (auto* fog = HavenFogRenderer())
    ApplyHavenThemeTo(fog, painted);

  if (haven_theme.painting) {
    const std::lock_guard lock(haven_theme.painting->mutex);
    if (haven_theme.search || !haven_theme.painting->Settled())
      return false;
  }
  if (haven_theme.swaps.size() > haven_theme.reported_swaps) {
    haven_theme.reported_swaps = haven_theme.swaps.size();
    const auto meshes          = std::ranges::count(haven_theme.swaps, std::string_view(), &HavenThemeSwap::property);
    spdlog::info("[HavenTheme] replaced {} textures and {} meshes, and changed {} materials",
                 haven_theme.swaps.size() - static_cast<size_t>(meshes), meshes, haven_theme.repaints.size());
  }
  return true;
}

// --- Moving snow ---

// Calm snowfall hangs in front of the camera, in layers that fall at their own pace. The snowstorm drives over the
// ground, drawn with a copy of the fog's material so that it shows only where the fog does.
struct HavenSnowLayer {
  int   flakes; // in an area one screen high and three wide
  float size;   // of a flake, as a share of the screen's height
  float speed;  // screens per second
  float sway;
  float opacity;
};
constexpr std::array kHavenSnowLayers{
    HavenSnowLayer{8, 0.034f, 0.060f, 0.020f, 0.95f},  HavenSnowLayer{16, 0.025f, 0.047f, 0.016f, 0.90f},
    HavenSnowLayer{30, 0.018f, 0.036f, 0.012f, 0.85f}, HavenSnowLayer{54, 0.012f, 0.027f, 0.009f, 0.75f},
    HavenSnowLayer{90, 0.008f, 0.020f, 0.006f, 0.65f},
};
// A layer repeats after a little more than a screen, so that flakes leave the picture before they jump back.
constexpr float kHavenSnowRepeat = 1.2f;
// The storm repeats across the ground in tiles this wide, and crosses it at this many units per second.
constexpr float kHavenStormTile  = 3000.0f;
constexpr int   kHavenStormTiles = 5;
constexpr float kHavenStormSpeed = 750.0f;

struct HavenSnow {
  il2cpp::GcHandle                                      camera;
  std::array<il2cpp::GcHandle, kHavenSnowLayers.size()> layers;
  il2cpp::GcHandle                                      storm;
  il2cpp::GcHandle                                      storm_material;
  unity::Vector3                                        storm_heading{};
  // Everything created for the snow. Unity does not free meshes and materials with the objects that use them.
  std::vector<il2cpp::GcHandle> created;
  float                         time = 0.0f;
};
// Leaked for the same reason as the theme.
HavenSnow& haven_snow = *new HavenSnow;

unity::Vector3 HavenAdd(unity::Vector3 a, unity::Vector3 b)
{ return {a.x + b.x, a.y + b.y, a.z + b.z}; }

unity::Vector3 HavenUnit(unity::Vector3 v)
{ return v * (1.0f / std::max(std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z), 1e-6f)); }

unity::Vector3 HavenCross(unity::Vector3 a, unity::Vector3 b)
{ return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }

// Adds a flat picture: cell `cell` of a texture that holds `cells` by `cells`, reaching `along` and `across` from its
// middle.
void AddHavenFlake(HavenThemeModel& model, unity::Vector3 middle, unity::Vector3 along, unity::Vector3 across, int cell,
                   int cells)
{
  const auto  first = static_cast<int32_t>(model.positions.size());
  const float left = static_cast<float>(cell % cells), bottom = static_cast<float>(cell / cells);
  for (const auto [x, y] : {std::pair{0, 0}, {0, 1}, {1, 1}, {1, 0}}) {
    const auto at = HavenAdd(middle, HavenAdd(across * (x ? 1.0f : -1.0f), along * (y ? 1.0f : -1.0f)));
    model.positions.push_back({at.x, at.y, at.z});
    model.normals.push_back({0.0f, 0.0f, -1.0f});
    model.tangents.push_back({1.0f, 0.0f, 0.0f, -1.0f});
    model.uv.push_back({(left + x) / cells, (bottom + y) / cells});
  }
  for (const int32_t corner : {0, 1, 2, 0, 2, 3})
    model.triangles.push_back(first + corner);
}

template <typename T> T* KeepHavenSnow(T* object)
{
  if (object)
    haven_snow.created.push_back(il2cpp::GcHandle::Strong(object));
  return object;
}

unity::Transform* CreateHavenSnowObject(std::string_view name, const HavenThemeModel& model, unity::Material* material)
{
  auto* object   = KeepHavenSnow(unity::GameObject::Create(name));
  auto* mesh     = KeepHavenSnow(CreateHavenMesh(model));
  auto* filter   = object ? object->AddComponent<unity::MeshFilter>() : nullptr;
  auto* renderer = object ? object->AddComponent<unity::MeshRenderer>() : nullptr;
  if (!mesh || !filter || !renderer)
    return nullptr;
  filter->SetSharedMesh(mesh);
  renderer->SetSharedMaterial(material);
  return object->transform();
}

void ClearHavenSnow()
{
  for (const auto& object : haven_snow.created)
    unity::Destroy(object.Get());
  const auto time = haven_snow.time;
  haven_snow      = {};
  haven_snow.time = time;
}

// The camera that draws the Haven: of those that see the ground's layer in perspective, the one that sees furthest.
unity::Camera* HavenCamera()
{
  unity::Camera* best     = nullptr;
  float          furthest = 0.0f;
  for (auto* camera : il2cpp::Items(unity::Camera::All())) {
    if (!unity::Alive(camera) || (camera->cullingMask() & 1) == 0 || camera->orthographic())
      continue;
    if (const auto far_plane = camera->farClipPlane(); far_plane > furthest) {
      best     = camera;
      furthest = far_plane;
    }
  }
  return best;
}

std::optional<unity::Vector3> HavenDeckPoint(unity::Transform* deck, unity::Camera* camera, unity::Vector3 mouse)
{
  if (!unity::Alive(camera))
    return {};
  mouse.z = camera->nearClipPlane();
  const auto a = camera->Call<"ScreenToWorldPoint",unity::Vector3>(mouse);
  mouse.z += 100.f;
  const auto b = camera->Call<"ScreenToWorldPoint",unity::Vector3>(mouse);
  if (std::abs(b.y-a.y) < .001f)
    return {};
  const float y = deck->TransformPoint({0,0,0}).y;
  const float u = (y-a.y)/(b.y-a.y);
  if (!(u > 0))
    return {};
  return unity::Vector3{a.x+u*(b.x-a.x),y,a.z+u*(b.z-a.z)};
}

GateCell HavenCellAt(PlanetaryStarbaseManager* manager, unity::Vector3 hit)
{
  GateCell c;
  if (!manager->Call<"TryGetGridCellAtWorldPosition",bool>(hit,std::ref(c.x),std::ref(c.y)))
    return {};
  return c;
}

GateCell ScreenCell(PlanetaryStarbaseManager* manager, unity::Transform* deck, unity::Camera* camera, unity::Vector3 mouse)
{
  const auto point = HavenDeckPoint(deck, camera, mouse);
  return point ? HavenCellAt(manager, *point) : GateCell{};
}

GateCell CursorCell(PlanetaryStarbaseManager* manager, unity::Transform* deck)
{
  return ScreenCell(manager,deck,haven_theme.local.camera.Get<unity::Camera>(),unity::Input::mousePosition());
}

// Several perspective cameras remain enabled during the transition from the station.
// Accept only a camera whose center ray actually hits the Haven grid.
void FindPlacementCamera(PlanetaryStarbaseManager* manager, unity::Transform* anchor, LocalDecorations& local)
{
  const unity::Vector3 middle{unity::Screen::width()*.5f,unity::Screen::height()*.5f,0};
  float best = 0;
  for (auto* camera : il2cpp::Items(unity::Camera::All())) {
    if (!unity::Alive(camera) || camera->orthographic() || !(camera->cullingMask() & 1) ||
        camera->farClipPlane() <= best)
      continue;
    const auto c = ScreenCell(manager,anchor,camera,middle);
    if (c.x < 0 || c.y < 0) continue;
    local.camera = il2cpp::GcHandle::Weak(camera);
    best = camera->farClipPlane();
  }
}

void ReleasePlacementVisual(LocalDecorations& local)
{
  if (auto* t = local.ghost.transform.Get<unity::Transform>(); unity::Alive(t))
    t->SetLocalEulerAngles(local.ghost.angles);
  local.ghost = {};
  local.rotation = {};
}

// Use Haven's camera policy without assigning a real building to its placement controller.
void SetGateDragCamera(LocalDecorations& local, bool capture)
{
  if (!capture && !local.dragCamera) return;
  auto* controller = local.pointerController.Get<PlanetaryMapInteractionController>();
  if (capture && !unity::Alive(controller)) {
    for (auto* candidate : il2cpp::Items(unity::FindObjectsOfTypeAll<PlanetaryMapInteractionController>())) {
      if (!unity::Alive(candidate) || !candidate->isActiveAndEnabled()) continue;
      controller = candidate;
      local.pointerController = il2cpp::GcHandle::Weak(candidate);
      break;
    }
  }
  auto* coordinator = unity::Alive(controller) ? controller->cameraCoordinator() : nullptr;
  if (!unity::Alive(coordinator)) {
    local.dragCamera = false;
    return;
  }
  if (capture && !local.dragCamera) {
    auto* driver = controller->dragDriver();
    local.dragThresholdSquared = unity::Alive(driver) ? driver->thresholdSquared() : 36.f;
  }
  // The controller can refresh its idle mode while a UI-owned pointer is down.
  coordinator->ApplyInteractionMode(capture ? PlanetaryMapInteractionMode::DraggingBuilding : controller->mode());
  local.dragCamera = capture;
}

void ResetDecorations()
{
  auto& local = haven_theme.local;
  SetGateDragCamera(local, false);
  if (auto* effect = local.selectionEffect.Get<PlanetarySelectedBuildingVfxVisual>())
    effect->Dispose();
  ReleasePlacementVisual(local);
  for (auto& [id,original] : local.originals)
    if (auto* t = original.transform.Get<unity::Transform>(); unity::Alive(t))
      t->SetLocalEulerAngles(original.angles);
  if (auto* t = local.anchor.Get<unity::Transform>(); unity::Alive(t))
    unity::Destroy(t->gameObject());
  if (local.tint.Get())
    unity::Destroy(local.tint.Get());
  local = {};
  gate_command.clear();
}

PlanetaryActionsWidget* ActiveHavenMenu()
{
  auto* widget = CurrentHavenActions().widget.Get<PlanetaryActionsWidget>();
  return unity::Alive(widget) && widget->isShowing() ? widget : nullptr;
}

void ApplyBuildingRotations(PlanetaryStarbaseManager* manager, LocalDecorations& local)
{
  const auto& actions = CurrentHavenActions();
  auto* current = ActiveHavenMenu() ? actions.visual.Get<unity::Transform>() : nullptr;
  const bool placing = manager->hasActivePlacement();
  for (auto [id,degrees] : local.rotations) {
    if (placing && id == local.rotation.id) continue;
    auto& saved = local.originals[id];
    il2cpp::Object* visual = nullptr;
    const bool found = manager->Call<"TryGetBuildingVisualByBuildingId",bool>(id,std::ref(visual));
    auto* t = found && visual ? visual->Get<"transform",unity::Transform*>() : nullptr;
    if (!unity::Alive(t) && id == actions.building && !actions.placing)
      t = current;
    if (!unity::Alive(t))
      continue;
    if (saved.transform.Get() != t) {
      saved.transform = il2cpp::GcHandle::Weak(t);
      saved.angles = local.ghost.transform.Get() == t ? local.ghost.angles : t->localEulerAngles();
    }
    auto target = saved.angles;
    target.y += degrees;
    if (std::abs(std::remainder(t->localEulerAngles().y-target.y,360.f)) > .1f)
      t->SetLocalEulerAngles(target);
  }
}

// The widget may be rebound after opening. Read the manager's current deployment visual each frame.
void UpdatePlacementRotation(PlanetaryStarbaseManager* manager, LocalDecorations& local, bool rotate)
{
  auto* context = manager->placement();
  const auto id = context ? context->buildingId() : CurrentHavenActions().building;
  if (local.rotation.id != id) ReleasePlacementVisual(local);
  auto saved = local.rotations.find(id);
  local.rotation.Begin(id, saved == local.rotations.end() ? 0 : saved->second);
  if (rotate) local.rotation.Rotate();
  if (!local.rotation.changed && !local.rotation.degrees) return;

  auto* module = manager->deployingModule();
  auto* widget = ActiveHavenMenu();
  if (!unity::Alive(module) && widget) module = widget->trackedModule();
  auto* current = unity::Alive(module) ? module->transform() : nullptr;
  if (!unity::Alive(current)) {
    il2cpp::Object* visual = nullptr;
    if (id > 0 && manager->Call<"TryGetBuildingVisualByBuildingId",bool>(id,std::ref(visual)) && visual)
      current = visual->Get<"transform",unity::Transform*>();
  }
  if (!unity::Alive(current)) return;
  if (local.ghost.transform.Get() != current) {
    auto original = local.originals.find(id);
    local.ghost.transform = il2cpp::GcHandle::Weak(current);
    local.ghost.angles = original != local.originals.end() && original->second.transform.Get() == current
                            ? original->second.angles : current->localEulerAngles();
  }
  auto target = local.ghost.angles;
  target.y += local.rotation.degrees;
  if (std::abs(std::remainder(current->localEulerAngles().y-target.y,360.f)) > .1f)
    current->SetLocalEulerAngles(target);
}

void ShowGate(GateInstance& g, bool show, PlanetaryStarbaseManager* manager,
              unity::Transform* anchor, float unit, float yaw)
{
  auto* root = g.root.Get<unity::Transform>();
  if (!show) {
    if (g.visible && unity::Alive(root))
      root->gameObject()->SetActive(false);
    g.visible = false;
    return;
  }
  if (!unity::Alive(root)) {
    auto* metal = OceanMaterial(haven_theme.alloy,nullptr,"alloy.png");
    root = OceanPart(anchor,"housing.mesh",metal);
    if (!root)
      return;
    g.root = il2cpp::GcHandle::Strong(root);
    MountGate(root,g.animation);
  }
  const auto center = manager->Call<"GetClearableCellWorldPosition",unity::Vector3>(g.cell.x,g.cell.y);
  auto p = anchor->InverseTransformPoint(center);
  const float size = unit*4.4f;
  root->SetLocalScale({size,size,size});
  root->SetLocalEulerAngles({10.f,yaw+g.degrees,0});
  root->SetLocalPosition({p.x,.58f*size,p.z});
  if (!g.visible)
    root->gameObject()->SetActive(true);
  g.visible = true;
}

// Use a dedicated instance of the native selection effect. It never binds a building or a map entry.
bool ShowDecorationEffect(PlanetaryStarbaseManager* manager, LocalDecorations& layout,
                          unity::Transform* anchor, float unit, bool valid)
{
  auto* effect = layout.selectionEffect.Get<PlanetarySelectedBuildingVfxVisual>();
  const int index = layout.selection.index;
  auto* target = layout.editing ? &layout.preview : index >= 0 ? &layout.gates[index] : nullptr;
  auto* gate = target && target->visible ? target->root.Get<unity::Transform>() : nullptr;
  if (!unity::Alive(gate)) {
    auto* instance = effect ? effect->instance() : nullptr;
    if (unity::Alive(instance) && instance->activeSelf()) instance->SetActive(false);
    return false;
  }
  if (!effect) {
    effect = manager->NewSelectionEffect();
    if (!effect) return false;
    layout.selectionEffect = il2cpp::GcHandle::Strong(effect);
  }
  if (!unity::Alive(effect->instance()) && !effect->EnsureInstance()) return false;
  auto* instance = effect->instance();
  auto* controller = effect->controller();
  if (!unity::Alive(instance) || !unity::Alive(controller)) return false;
  auto* root = instance->transform();
  if (root->parent() != anchor) root->SetParent(anchor, false);
  const auto pos = gate->localPosition();
  root->SetLocalPosition({pos.x, .045f*unit, pos.z});
  // Some prefabs keep displaying the green particle texture even after a validity change.
  // Hide only the decoration's particle branch when possible, preserving its arrows.
  const bool particles = layout.feedback.showParticles;
  auto* branch = controller->particleRoot();
  const bool separate = unity::Alive(branch) && branch != root;
  if (!particles && !separate) {
    if (instance->activeSelf()) instance->SetActive(false);
    return false;
  }
  if (separate && branch->gameObject()->activeSelf() != particles)
    branch->gameObject()->SetActive(particles);
  if (!instance->activeSelf()) instance->SetActive(true);
  constexpr int footprint = 5;
  const float scale = manager->selectionScale() * footprint;
  if (scale > 0) controller->SetScale({scale,scale}, footprint);
  controller->SetPlacementValidity(!layout.editing || valid);
  return true;
}

void PreviewFootprint(LocalDecorations& layout, unity::Transform* anchor, float unit, bool valid, bool hasEffect)
{
  auto* marker = layout.marker.Get<unity::Transform>();
  if (!layout.preview.visible || (hasEffect && valid)) {
    if (unity::Alive(marker)) marker->gameObject()->SetActive(false);
    return;
  }
  if (!unity::Alive(marker)) {
    auto* shader = unity::Shader::Find("Sprites/Default");
    auto* mat = shader ? il2cpp::New<unity::Material>(shader) : nullptr;
    if (!mat)
      return;
    layout.tint = il2cpp::GcHandle::Strong(mat);
    marker = OceanPart(anchor,"platform",mat);
    if (!marker)
      return;
    layout.marker = il2cpp::GcHandle::Strong(marker);
    marker->SetLocalScale({5*unit,1,5*unit});
  }
  const auto p = layout.preview.root.Get<unity::Transform>()->localPosition();
  marker->gameObject()->SetActive(true);
  marker->SetLocalPosition({p.x,.045f*unit,p.z});
  if (!haven_theme.ink.Get())
    haven_theme.ink = il2cpp::GcHandle::Strong(reinterpret_cast<Il2CppObject*>(il2cpp::NewString("_Color")));
  layout.tint.Get<unity::Material>()->SetVector(reinterpret_cast<Il2CppString*>(haven_theme.ink.Get()),
      valid ? unity::Vector4{.1f,1.f,.48f,.65f} : unity::Vector4{1.f,.08f,.04f,.7f});
}

bool OwnHaven(PlanetaryStarbaseManager* manager)
{
  return unity::Alive(manager) && !manager->Get<"IsViewingOtherPlayerMap",bool>();
}

// The Deploy canvas owns this extra tab. Its button only enters the local
// preview. No server item, inventory selection or deploy callback is created.
using BuildingMenu = il2cpp::Class<"Assembly-CSharp","Digit.Prime.HUD","PlanetaryBuildingMenuViewController">;
mod_settings::NativeCallback<void> decorationClick;
il2cpp::GcHandle menuView, decorationTab, decorationCard;
std::array<il2cpp::GcHandle,4> placementButtons;
il2cpp::GcHandle decorationContent;
bool decorationSelected = false;

void SelectDecorationTab(bool selected)
{
  decorationSelected = selected;
  if (auto* content = decorationContent.Get<unity::GameObject>(); unity::Alive(content))
    content->SetActive(!selected);
  if (auto* card = decorationCard.Get<unity::GameObject>(); unity::Alive(card))
    card->SetActive(selected);
}

void NativeDecorationTabClick(auto original, il2cpp::Object* self)
{
  SelectDecorationTab(false);
  original(self);
}

void CopyHavenButtonSkin(unity::GameObject* destination, unity::GameObject* source)
{
  if (!destination || !source) return;
  auto* background = destination->GetComponent<unity::Image>();
  auto* native = source->GetComponentInChildren<unity::Image>();
  if (native && background) {
    background->SetSprite(native->sprite());
    background->SetType(native->type());
    background->SetColor(native->color());
  }
  auto* donor = source->GetComponentInChildren<unity::TMP_Text>();
  auto* label = destination->GetComponentInChildren<unity::TMP_Text>();
  if (donor && label) {
    label->SetFont(donor->font());
    label->SetFontSize(donor->fontSize());
    label->SetColor(donor->Get<"color",unity::Color>());
  }
}


void DecorationClicked(Il2CppObject* receiver, const MethodInfo*)
{
  if (!OwnHaven(haven_manager.Get<PlanetaryStarbaseManager>()))
    return;
  for (size_t i=0;i<placementButtons.size();++i)
    if (auto* object = placementButtons[i].Get<unity::GameObject>(); unity::Alive(object) &&
        receiver == object->GetComponent<unity::Button>()) {
      constexpr const char* actions[] = {"confirm","cancel","rotate","remove"};
      gate_command = actions[i];
      return;
    }
  if (haven_theme.local.editing || haven_manager.Get<PlanetaryStarbaseManager>()->hasActivePlacement()) return;
  auto* card = decorationCard.Get<unity::GameObject>();
  if (!unity::Alive(card))
    return;
  auto* tab = decorationTab.Get<unity::GameObject>();
  if (!unity::Alive(tab)) return;
  if (receiver == tab->GetComponent<unity::Button>()) {
    SelectDecorationTab(true);
  } else {
    card->SetActive(false);
    gate_command = "add";
  }
}

unity::RectTransform* DecorationButton(unity::Transform* parent, il2cpp::GcHandle& handle,
                                      il2cpp::Object* font, std::string_view name, std::string_view caption, float size)
{
  auto* rect = unity::CreateUiObject(name,parent,handle);
  if (!rect) return nullptr;
  auto* obj = handle.Get<unity::GameObject>();
  auto* image = obj->AddComponent<unity::Image>();
  auto* button = obj->AddComponent<unity::Button>();
  il2cpp::GcHandle label;
  auto* title = unity::CreateUiObject("Label",rect,label);
  auto* text = title ? label.Get<unity::GameObject>()->AddComponent<unity::TextMeshProUGUI>() : nullptr;
  if (!image || !button || !text)
    return nullptr;
  auto action = il2cpp::GcHandle::Strong(unity::UnityAction::New(button,il2cpp::Method(decorationClick.method())));
  if (!action || !button->AddListener(action.Get<unity::UnityAction>()))
    return nullptr;
  image->SetColor({.035f,.19f,.27f,1.f});
  button->SetTargetGraphic(image);
  title->Place({0,0},{1,1},{.5f,.5f},{0,0},{0,0});
  text->SetFont(font);
  text->SetFontSize(size);
  text->SetColor({.8f,.96f,1,1});
  text->SetAlignment(unity::TMP_Text::Alignment::Center);
  text->SetRaycastTarget(false);
  text->SetText(caption);
  label.Get<unity::GameObject>()->SetActive(true);
  return rect;
}

// Reuse the game's graphics, never its Button, listeners or building widget.
unity::Sprite* HavenActionSprite(size_t index)
{
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"
  static constexpr uint8_t icons[] = {
#embed "../../../assets/haven_seasons/action_icons.png"
  };
#pragma clang diagnostic pop
  static auto& atlas = *new il2cpp::GcHandle;
  static auto& sprites = *new std::array<il2cpp::GcHandle, 5>;
  if (auto* sprite = sprites[index].Get<unity::Sprite>(); unity::Alive(sprite))
    return sprite;
  auto* texture = atlas.Get<unity::Texture2D>();
  if (!unity::Alive(texture)) {
    texture = unity::Texture2D::Decode(icons, sizeof(icons), true);
    if (!texture) return nullptr;
    atlas = il2cpp::GcHandle::Strong(texture);
  }
  auto* sprite = unity::Sprite::Create(texture, {128.f * index, 0, 128, 128}, {.5f, .5f});
  sprites[index] = il2cpp::GcHandle::Strong(sprite);
  return sprite;
}

unity::Transform* HavenDialogButton(unity::Transform* root, bool accept)
{
  if (!root) return nullptr;
  auto* object = root->gameObject();
  const auto name = object ? AsciiStrToLower(object->Name()) : std::string{};
  if (accept ? name.contains("accept") || name.contains("confirm") || name.contains("positive")
             : name.contains("cancel") || name.contains("deny") || name.contains("negative"))
    return root;
  for (auto* child : root->Children())
    if (auto* match = HavenDialogButton(child, accept))
      return match;
  return nullptr;
}

unity::Transform* HavenActionRoot(il2cpp::Object* widget)
{
  auto* component = widget ? widget->As<unity::Component>() : nullptr;
  return unity::Alive(component) ? component->transform() : nullptr;
}

struct HavenButtonArt {
  unity::Image* face = nullptr;
  unity::Image* rim = nullptr;
  unity::Image* icon = nullptr;
};

HavenButtonArt HavenButtonImages(unity::Transform* source)
{
  HavenButtonArt art;
  auto* object = source ? source->gameObject() : nullptr;
  if (!object) return art;
  for (auto* button : il2cpp::Items(object->GetComponentsInChildren<unity::Button>(true))) {
    auto* graphic = button ? button->Get<"targetGraphic",il2cpp::Object*>() : nullptr;
    auto* image = graphic ? graphic->As<unity::Image>() : nullptr;
    if (image && image->sprite() && image->color().a > .1f) {
      art.face = image;
      break;
    }
  }
  for (auto* image : il2cpp::Items(object->GetComponentsInChildren<unity::Image>(true))) {
    if (!image || !image->sprite() || !image->enabled() || image->color().a < .1f) continue;
    auto* layer = image->gameObject();
    if (!layer) continue;
    const auto name = AsciiStrToLower(layer->Name());
    if (name.contains("icon") || name.contains("symbol") || name.contains("glyph")) {
      art.icon = image;
      if (art.face == image) art.face = nullptr;
    } else if (name.contains("border") || name.contains("frame") || name.contains("rim")) {
      art.rim = image;
    } else if (!art.face || name == "bg" || name.contains("background")) {
      art.face = image;
    }
  }
  return art;
}

void ApplyHavenImage(unity::Image* dest, unity::Image* source)
{
  auto* sprite = source->overrideSprite();
  dest->SetSprite(sprite ? sprite : source->sprite());
  dest->SetType(source->type());
  dest->SetColor(source->color());
  dest->SetPreserveAspect(true);
}

bool CreateHavenAction(unity::Transform* parent, size_t index, HavenButtonArt art)
{
  constexpr const char* names[] = {"LocalPlacementACCEPT", "LocalPlacementCANCEL",
                                   "LocalPlacementROTATE", "LocalPlacementREMOVE"};
  il2cpp::GcHandle root;
  auto* rect = unity::CreateUiObject(names[index], parent, root);
  auto* obj = root.Get<unity::GameObject>();
  if (!rect || !obj) return false;
  auto* face = obj->AddComponent<unity::Image>();
  auto* button = obj->AddComponent<unity::Button>();
  auto* action = button ? unity::UnityAction::New(button, il2cpp::Method(decorationClick.method())) : nullptr;
  if (!face || !action || !button->AddListener(action)) {
    unity::Destroy(obj);
    return false;
  }
  rect->Place({.5f,.5f}, {.5f,.5f}, {.5f,.5f}, {68,68}, {});
  if (art.face) {
    ApplyHavenImage(face, art.face);
  } else {
    constexpr unity::Color tints[] = {{.32f,1,.65f,1}, {1,.42f,.35f,1}, {.48f,.85f,1,1}, {1,.55f,.39f,1}};
    face->SetSprite(HavenActionSprite(4));
    face->SetColor(tints[index]);
  }
  button->SetTargetGraphic(face);
  auto add = [&](const char* name, float inset, unity::Image* source) {
    il2cpp::GcHandle child;
    auto* layer = unity::CreateUiObject(name, rect, child);
    auto* image = layer ? child.Get<unity::GameObject>()->AddComponent<unity::Image>() : nullptr;
    if (!image) return false;
    layer->Place({inset,inset}, {1-inset,1-inset}, {.5f,.5f}, {}, {});
    if (source)
      ApplyHavenImage(image, source);
    else {
      image->SetSprite(HavenActionSprite(index));
      image->SetColor({1,1,1,1});
    }
    image->SetRaycastTarget(false);
    child.Get<unity::GameObject>()->SetActive(true);
    return true;
  };
  if (art.rim && art.rim != art.face) add("Frame", 0, art.rim);
  if (!add("Icon", .205f, art.icon)) {
    unity::Destroy(obj);
    return false;
  }
  placementButtons[index] = std::move(root);
  return true;
}

// The terrain marker can be hidden behind the very building that blocks the move.
// Project its four corners into the HUD, keeping the outline transparent to pointer input.
void UpdateBlockedOutline(unity::RectTransform* parent, LocalDecorations& local)
{
  static auto& edges = *new std::array<il2cpp::GcHandle,4>;
  auto* marker = local.marker.Get<unity::Transform>();
  auto* camera = local.camera.Get<unity::Camera>();
  bool show = parent && unity::Alive(marker) && unity::Alive(camera);
  constexpr std::array<unity::Vector3,4> corners{{
      {-.5f,0,-.5f}, {-.5f,0,.5f}, {.5f,0,.5f}, {.5f,0,-.5f}}};
  std::array<unity::Vector2,4> points{};
  if (show) {
    auto* uiCamera = unity::CanvasCamera(unity::RootCanvasOf(parent));
    const auto bounds = parent->rect();
    for (size_t i = 0; i < corners.size(); ++i) {
      auto point = camera->Call<"WorldToScreenPoint",unity::Vector3>(marker->TransformPoint(corners[i]));
      auto at = unity::RectTransformUtility::ScreenPointToLocalPointInRectangle(parent, {point.x,point.y}, uiCamera);
      if (!at || point.z <= 0) {
        show = false;
        break;
      }
      points[i] = {at->x - bounds.x - bounds.width*.5f, at->y - bounds.y - bounds.height*.5f};
    }
  }
  for (size_t i = 0; i < edges.size(); ++i) {
    auto* obj = edges[i].Get<unity::GameObject>();
    if (!show) {
      if (unity::Alive(obj) && obj->activeSelf()) obj->SetActive(false);
      continue;
    }
    if (!unity::Alive(obj)) {
      if (!unity::CreateUiObject("LocalBlockedEdge", parent, edges[i])) continue;
      obj = edges[i].Get<unity::GameObject>();
      auto* line = obj->AddComponent<unity::Image>();
      if (!line) continue;
      line->SetRaycastTarget(false);
      line->SetColor({1.f,.08f,.04f,1.f});
    }
    auto* rect = obj->GetComponent<unity::RectTransform>();
    if (!rect) continue;
    const auto a = points[i], b = points[(i+1)%points.size()];
    const float dx = b.x-a.x, dy = b.y-a.y;
    rect->Place({.5f,.5f}, {.5f,.5f}, {.5f,.5f}, {std::hypot(dx,dy)+5.f,5.f},
                {(a.x+b.x)*.5f,(a.y+b.y)*.5f});
    rect->SetLocalEulerAngles({0,0,std::atan2(dy,dx)*180.f/std::numbers::pi_v<float>});
    if (!obj->activeSelf()) obj->SetActive(true);
  }
}

void RefreshPlacementButtons()
{
  auto& local = haven_theme.local;
  const bool own = Hub::CurrentSection() == SectionID::Starbase_Planetary &&
                   OwnHaven(haven_manager.Get<PlanetaryStarbaseManager>());
  const bool editing = own && local.editing && !local.dragging;
  const int index = own ? local.selection.index : -1;
  auto* target = editing ? &local.preview : index >= 0 ? &local.gates[index] : nullptr;
  auto* widget = own && !target && !local.dragging ? ActiveHavenMenu() : nullptr;
  const bool native = widget && haven_manager.Get<PlanetaryStarbaseManager>()->hasActivePlacement();
  static auto& panelHandle = *new il2cpp::GcHandle;
  auto* panel = panelHandle.Get<unity::GameObject>();
  if (!own) panelHandle.Reset();
  const bool blocked = own && local.feedback.blocked;
  if ((native || target || blocked) && !unity::Alive(panel)) {
    panel = unity::GameObject::Find("ScreenManager/CanvasRoot/MainFrame/PlanetaryBase_Section_Canvas");
    if (panel) panelHandle = il2cpp::GcHandle::Weak(panel);
  }
  if (!native && !target && !blocked) panel = nullptr;
  auto* parent = panel ? panel->GetComponent<unity::RectTransform>() : nullptr;
  UpdateBlockedOutline(blocked ? parent : nullptr, local);
  auto* menu = widget ? widget->transformActionMenu() : nullptr;
  static auto& dialogHandle = *new il2cpp::GcHandle;
  auto* dialog = dialogHandle.Get<unity::Transform>();
  static Throttle dialogSearch(std::chrono::milliseconds(500));
  if (parent && !unity::Alive(dialog) && dialogSearch.Due()) {
    auto* context = parent->FindNamed("PlanetaryMainHUD_ContextualMenu_Widget");
    dialog = (context ? context : parent)->FindNamed("DialogButtons");
    if (dialog) dialogHandle = il2cpp::GcHandle::Weak(dialog);
  }

  // Haven can instantiate its contextual menu after the first decoration is selected.
  static auto& faceHandle = *new il2cpp::GcHandle;
  static auto& styledWidget = *new il2cpp::GcHandle;
  static auto& styledDialog = *new il2cpp::GcHandle;
  const bool updateArt = (widget && styledWidget.Get() != widget) ||
                         (unity::Alive(dialog) && styledDialog.Get() != dialog);
  if (parent && decorationClick.method() && (updateArt || !unity::Alive(placementButtons[2].Get()))) {
    auto* donor = widget;
    if (!donor)
      for (auto* candidate : il2cpp::Items(panel->GetComponentsInChildren<PlanetaryActionsWidget>(true)))
        if (unity::Alive(candidate)) { donor = candidate; break; }
    if (donor) styledWidget = il2cpp::GcHandle::Weak(donor);
    if (unity::Alive(dialog)) styledDialog = il2cpp::GcHandle::Weak(dialog);
    auto* detail = donor ? HavenActionRoot(donor->buttonDetail()) : nullptr;
    auto* remove = donor ? HavenActionRoot(donor->buttonDismantle()) : nullptr;
    auto* accept = unity::Alive(dialog) ? HavenDialogButton(dialog, true) : nullptr;
    auto* cancel = unity::Alive(dialog) ? HavenDialogButton(dialog, false) : nullptr;
    if (donor) {
      if (auto* button = HavenActionRoot(donor->buttonConfirm())) accept = button;
      if (auto* button = HavenActionRoot(donor->buttonDenied())) cancel = button;
    }
    std::array sources{accept, cancel, detail, remove};
    constexpr std::string_view captions[] = {"ACCEPT", "CANCEL", "ROTATE", "REMOVE"};
    faceHandle.Reset();
    for (size_t i = 0; i < sources.size(); ++i) {
      auto art = HavenButtonImages(sources[i]);
      if (i < 2 && art.face && !faceHandle.Get())
        faceHandle = il2cpp::GcHandle::Weak(art.face->transform());
      if (i == 2) art.icon = nullptr;
      if (!art.face && detail) {
        auto neutral = HavenButtonImages(detail);
        art.face = neutral.face;
        art.rim = neutral.rim;
      }
      auto* old = placementButtons[i].Get<unity::GameObject>();
      if (CreateHavenAction(parent, i, art)) {
        auto* button = placementButtons[i].Get<unity::GameObject>()->GetComponent<unity::RectTransform>();
        if (button) {
          auto* captionSource = i < 2 ? sources[i] : cancel ? cancel : accept;
          AddHavenActionCaption(button, captionSource, detail ? detail : parent, captions[i], i < 2);
        }
        if (unity::Alive(old)) {
          old->SetActive(false);
          unity::Destroy(old);
        }
      }
    }
  }

  std::optional<unity::Vector2> center;
  float diameter = 80.f;
  auto* face = faceHandle.Get<unity::Transform>();
  if (parent && unity::Alive(face)) {
    if (auto* rect = face->As<unity::RectTransform>()) {
      const auto a = parent->InverseTransformPoint(rect->TransformPoint({0,0,0}));
      const auto b = parent->InverseTransformPoint(rect->TransformPoint({rect->rect().width,0,0}));
      const float measured = std::hypot(b.x-a.x,b.y-a.y);
      if (measured >= 48.f && measured <= 110.f) diameter = measured;
    }
  }
  if (parent && target && target->visible) {
    auto* gate = target->root.Get<unity::Transform>();
    auto* camera = local.camera.Get<unity::Camera>();
    if (unity::Alive(gate) && unity::Alive(camera)) {
      auto point = camera->Call<"WorldToScreenPoint",unity::Vector3>(gate->TransformPoint({0,-.55f,0}));
      // Keep the entire row below the projected footprint, independent of gate rotation and zoom.
      if (auto* deck = local.anchor.Get<unity::Transform>(); unity::Alive(deck)) {
        const auto p = gate->localPosition();
        const float radius = gate->localScale().x * (2.5f / 4.4f);
        const auto base = camera->Call<"WorldToScreenPoint",unity::Vector3>(deck->TransformPoint({p.x,0,p.z}));
        float left = base.x, right = base.x;
        for (float dx : {-radius, radius})
          for (float dz : {-radius, radius}) {
            const auto corner = camera->Call<"WorldToScreenPoint",unity::Vector3>(
                deck->TransformPoint({p.x+dx,0,p.z+dz}));
            if (corner.z <= 0) continue;
            left = std::min(left, corner.x);
            right = std::max(right, corner.x);
            point.y = std::min(point.y, corner.y);
          }
        point.x = (left + right) * .5f;
      }
      if (point.z > 0)
        center = unity::RectTransformUtility::ScreenPointToLocalPointInRectangle(
            parent, {point.x,point.y}, unity::CanvasCamera(unity::RootCanvasOf(parent)));
    }
  } else if (parent && native) {
    // All coordinates are in the same canvas. Follow the outermost live button, including during zoom.
    auto consider = [&](unity::Transform* transform) {
      auto* rect = transform ? transform->As<unity::RectTransform>() : nullptr;
      auto* obj = rect ? rect->gameObject() : nullptr;
      if (!obj || !obj->activeInHierarchy()) return;
      const auto box = rect->rect();
      const auto at = parent->InverseTransformPoint(rect->TransformPoint(
          {box.x + box.width*.5f, box.y + box.height*.5f, 0}));
      const auto edge = parent->InverseTransformPoint(rect->TransformPoint(
          {box.x + box.width, box.y + box.height*.5f, 0}));
      const float width = 2.f * std::abs(edge.x - at.x);
      if (width < 1.f || (center && center->x >= at.x)) return;
      if (!unity::Alive(face)) diameter = std::clamp(width, 48.f, 92.f);
      center = unity::Vector2{at.x,at.y};
    };
    consider(HavenActionRoot(widget->buttonConfirm()));
    consider(HavenActionRoot(widget->buttonDenied()));
    if (!center && unity::Alive(dialog))
      for (auto* child : dialog->Children()) consider(child);
    if (!center && unity::Alive(menu)) {
      const auto at = parent->InverseTransformPoint(menu->TransformPoint({0,0,0}));
      center = unity::Vector2{at.x + diameter, at.y};
    }
  }
  const auto visible = haven::ActionButtons(editing, index >= 0, native);
  for (size_t i = 0; i < placementButtons.size(); ++i) {
    auto* button = placementButtons[i].Get<unity::GameObject>();
    if (!unity::Alive(button)) continue;
    const bool show = center && visible[i];
    if (button->activeSelf() != show) button->SetActive(show);
    if (!show) continue;
    if (i == 0)
      if (auto* accept = button->GetComponent<unity::Button>())
        accept->SetInteractable(local.feedback.accept);
    const float slot = haven::ActionSlot(static_cast<int>(i), editing, native);
    if (auto* rect = button->GetComponent<unity::RectTransform>()) {
      rect->SetSizeDelta({diameter, diameter});
      const auto bounds = parent->rect();
      const float spacing = diameter * 1.65f;
      const float rowWidth = diameter * .76f + (editing ? spacing : 0.f);
      const float limit = std::max(0.f, bounds.width * .5f - rowWidth);
      // ScreenPointToLocalPointInRectangle is relative to the pivot. Buttons anchor at the centre.
      const float cx = center->x - (bounds.x + bounds.width * .5f);
      const float cy = center->y - (bounds.y + bounds.height * .5f);
      const float x = native ? cx + spacing : std::clamp(cx, -limit, limit) + slot * spacing;
      const float y = native ? cy : std::max(cy - (editing ? diameter * .68f : 0.f),
                                             -.5f * bounds.height + 1.12f * diameter);
      rect->SetAnchoredPosition({x, y});
      if (i == 3) {
        auto* donor = styledWidget.Get<PlanetaryActionsWidget>();
        UpdateHavenDecorationName(rect, unity::Alive(donor) ? donor : nullptr, "Stargate");
      }
    }
  }
}

void BuildingMenuBound(auto original, unity::Behaviour* view)
{
  original(view);
  menuView = il2cpp::GcHandle::Weak(view);
  SelectDecorationTab(false);
}

void RefreshDecorationMenu()
{
  auto* view = menuView.Get<unity::Behaviour>();
  if (!unity::Alive(view) || !view->isActiveAndEnabled())
    return;
  auto* current = decorationTab.Get<unity::GameObject>();
  if (unity::Alive(current) && current->activeSelf() && OwnHaven(haven_manager.Get<PlanetaryStarbaseManager>()) &&
      current->Get<"activeInHierarchy",bool>())
    return;
  auto* bg = view->transform()->FindNamed("MainBuildingMenuBG");
  if (!bg) {
    auto* panel = unity::GameObject::Find("ScreenManager/CanvasRoot/MainFrame/PlanetaryBases_BuildingMenu_Canvas/MainBuildingMenuBG");
    bg = panel ? panel->transform() : nullptr;
  }
  if (!bg) return;
  auto* tabs = bg->FindNamed("PlanetaryBases_TabPannel");
  auto* scroll = bg->FindNamed("Scroll View");
  if (!tabs || !scroll) return;
  if (auto* content = scroll->FindNamed("Content"))
    decorationContent = il2cpp::GcHandle::Weak(content->gameObject());
  auto* old = decorationTab.Get<unity::GameObject>();
  const bool own = OwnHaven(haven_manager.Get<PlanetaryStarbaseManager>());
  if (unity::Alive(old) && old->transform()->parent() == tabs) {
    if (old->activeSelf() != own)
      old->SetActive(own);
    if (!own && unity::Alive(decorationCard.Get()))
      decorationCard.Get<unity::GameObject>()->SetActive(false);
    return;
  }
  if (!own) return;
  auto* donor = bg->gameObject()->GetComponentInChildren<unity::TMP_Text>();
  if (!donor || !donor->font()) return;
  auto* tab = DecorationButton(tabs,decorationTab,donor->font(),"LocalDecorationTab","Decoration",12.f);
  auto* card = DecorationButton(scroll,decorationCard,donor->font(),"LocalStargate",
      "STARGATE    +    5 x 5\nSelect to place",19.f);
  if (!tab || !card) {
    for (auto* h : {&decorationTab,&decorationCard})
      if (unity::Alive(h->Get())) unity::Destroy(h->Get());
    return;
  }
  tab->Place({0,1},{0,1},{0,1},{64,56},{0,0});
  if (auto* l = tab->gameObject()->AddComponent<unity::LayoutElement>()) {
    l->SetPreferredWidth(64);
    l->SetPreferredHeight(56);
  }
  card->Place({0,1},{0,1},{0,1},{170,210},{12,-8});
  if (auto* content = decorationContent.Get<unity::GameObject>(); unity::Alive(content))
    if (content->transform()->Get<"childCount",int>() > 0) {
      auto* item = content->transform()->GetChild(0)->gameObject();
      CopyHavenButtonSkin(card->gameObject(),item);
    }
  auto* nativeTab = tabs->gameObject()->GetComponentInChildren<unity::Image>();
  if (nativeTab) {
    auto* background = tab->gameObject()->GetComponent<unity::Image>();
    background->SetSprite(nativeTab->sprite());
    background->SetType(nativeTab->type());
    background->SetColor(nativeTab->color());
  }
  il2cpp::GcHandle previewHandle;
  auto* picture = unity::CreateUiObject("StargatePreview",card,previewHandle);
  auto* texture = HavenTexture("gate_preview.png");
  auto* pictureImage = picture ? previewHandle.Get<unity::GameObject>()->AddComponent<unity::Image>() : nullptr;
  if (pictureImage && texture) {
    auto* sprite = unity::Sprite::Create(texture,{0,0,512,512},{.5f,.5f});
    pictureImage->SetSprite(sprite);
    pictureImage->SetPreserveAspect(true);
    pictureImage->SetRaycastTarget(false);
    picture->Place({.5f,.62f},{.5f,.62f},{.5f,.5f},{140,140},{0,0});
    previewHandle.Get<unity::GameObject>()->SetActive(true);
    haven_theme.preview_sprite = il2cpp::GcHandle::Strong(sprite);
  }
  if (auto* title = card->FindNamed("Label"))
    static_cast<unity::RectTransform*>(title)->Place({0,0},{1,.35f},{.5f,.5f},{0,0},{0,0});
  tab->gameObject()->SetActive(true);
}

void GatePlacementFrame(bool refresh)
{
  auto& local = haven_theme.local;
  auto command = std::exchange(gate_command,std::string{});
  using Key = unity::KeyCode;
  if (unity::Input::anyKeyDown() && !unity::Input::GetKey(Key::LeftControl) && !unity::Input::GetKey(Key::RightControl)
      && !unity::Input::GetKey(Key::LeftShift) && !unity::Input::GetKey(Key::RightShift)
      && !unity::Input::GetKey(Key::LeftAlt) && !unity::Input::GetKey(Key::RightAlt)) {
    if (unity::Input::GetKeyDown(Key::F6) && local.selection.index < 0) command = local.editing ? "confirm" : "add";
    if (unity::Input::GetKeyDown(unity::KeyCode::F7)) command = "cancel";
    if (unity::Input::GetKeyDown(unity::KeyCode::F8)) command = "remove";
    if (unity::Input::GetKeyDown(unity::KeyCode::F10)) command = "rotate";
  }
  if (local.editing && (command == "add" || command == "move"))
    command.clear();
  static bool mouseWasDown = false;
  const bool mouseDown = unity::Input::GetMouseButton(0);
  const bool pressed = mouseDown && !std::exchange(mouseWasDown,mouseDown);
  if (!mouseDown) mouseWasDown = false;
  auto* events = unity::EventSystem::current();
  const bool overUi = events && events->Call<"IsPointerOverGameObject",bool>();
  const auto mouse = unity::Input::mousePosition();
  if (local.selection.BeginDrag(mouseDown && !overUi && command.empty(), mouse.x, mouse.y,
                                local.dragThresholdSquared))
    command = local.editing ? "redrag" : "drag";
  if (pressed && !overUi && command.empty())
    command = local.editing ? "grab" : "pick";
  auto* manager = haven_manager.Get<PlanetaryStarbaseManager>();
  const bool nativeMove = OwnHaven(manager) && manager->hasActivePlacement();
  if (nativeMove) {
    // A native placement owns clicks even while the menu is hidden during a drag.
    local.selection = {};
    UpdatePlacementRotation(manager, local, command == "rotate" && ActiveHavenMenu());
    if (local.editing) command = "cancel";
    else command.clear();
  } else if (local.ghost.transform.Get() || local.rotation.id || local.rotation.changed) {
    ReleasePlacementVisual(local);
    refresh = true;
  }
  if (!refresh && !local.editing && command.empty())
    return;
  if (!unity::Alive(manager)) {
    auto* visuals = PlanetaryStarbaseManager::Visuals();
    manager = visuals ? visuals->transform()->FindInParents<PlanetaryStarbaseManager>() : nullptr;
    if (manager)
      haven_manager = il2cpp::GcHandle::Weak(manager);
  }
  if (!OwnHaven(manager)) {
    if (!local.file.empty())
      ResetDecorations();
    return;
  }
  auto* map = manager->Call<"GetCurrentMapContext",il2cpp::Object*>();
  auto* context = map ? map->Get<"GridContext",il2cpp::Object*>() : nullptr;
  if (!context)
    return;
  GateGrid grid{context->Get<"BuildingGrid",il2cpp::Object*>(),context->Get<"LockedGrid",il2cpp::Object*>(),
                context->Get<"Width",int>(),context->Get<"Height",int>()};
  if (!grid.buildings || !grid.locked || grid.width < 5 || grid.height < 5)
    return;
  if (refresh || local.file.empty()) {
    const auto owner = il2cpp::ToUtf8(map->Get<"OwnerUserId",Il2CppString*>());
    if (owner.empty())
      return;
    uint64_t key = 14695981039346656037ull;
    for (unsigned char ch : owner)
      key = (key ^ ch) * 1099511628211ull;
    const auto file = File::Path("haven_decorations_" + std::to_string(key) + ".txt");
    if (local.file != file) {
      ResetDecorations();
      local.file = file;
      ReadDecorations(local,grid);
    }
  }
  auto* anchor = local.anchor.Get<unity::Transform>();
  if (!unity::Alive(anchor)) {
    auto* visuals = PlanetaryStarbaseManager::Visuals();
    if (!visuals) return;
    auto* obj = unity::GameObject::Create("LocalHavenDecorations");
    if (!obj) return;
    anchor = obj->transform();
    anchor->SetParent(visuals->transform(),false);
    auto world = manager->Call<"GetClearableCellWorldPosition",unity::Vector3>(0,0);
    anchor->SetLocalPosition(visuals->transform()->InverseTransformPoint(world));
    local.anchor = il2cpp::GcHandle::Strong(anchor);
  }
  if (command == "add" || command == "move" || command == "rotate" || command == "remove" ||
      (local.editing && !local.fixed && refresh && !unity::Alive(local.camera.Get())))
    FindPlacementCamera(manager,anchor,local);
  const auto neighbor = anchor->InverseTransformPoint(manager->Call<"GetClearableCellWorldPosition",unity::Vector3>(1,0));
  const float unit = std::hypot(neighbor.x,neighbor.z);
  if (!(unit > .00001f)) return;

  auto& preview = local.preview;
  auto& gates = local.gates;
  const auto find = [&](GateCell point) {
    for (size_t i=0; i<gates.size(); ++i)
      if (gates[i].visible && Overlaps(gates[i].cell,point,2))
        return static_cast<int>(i);
    return -1;
  };
  auto& selection = local.selection;
  auto grabGate = [&](GateCell center) {
    auto* camera = local.camera.Get<unity::Camera>();
    if (!unity::Alive(camera)) {
      selection.armed = false;
      return;
    }
    const auto world = manager->Call<"GetClearableCellWorldPosition",unity::Vector3>(center.x,center.y);
    auto p = anchor->InverseTransformPoint(world);
    p.y = 0;
    const auto base = camera->Call<"WorldToScreenPoint",unity::Vector3>(anchor->TransformPoint(p));
    local.grab.Start(mouse.x, mouse.y, base.x, base.y);
    local.dragPosition = p;
  };
  if (command == "pick") {
    FindPlacementCamera(manager,anchor,local);
    auto cell = CursorCell(manager,anchor);
    selection.Press(find(cell), mouse.x, mouse.y);
    if (selection.armed) grabGate(gates[selection.index].cell);
  }
  const bool opening = (selection.index >= 0 && command == "pick") ||
                       command == "add" || command == "move";
  if (opening) {
    if (haven::DismissBuilding(opening, manager->hasActivePlacement(), manager->selectedBuildingId() > 0,
                               ActiveHavenMenu() != nullptr)) {
      manager->ClearSelection();
      if (ActiveHavenMenu()) manager->HideActionMenu();
    }
  }
  if (command == "grab" && local.editing) {
    const auto cell = CursorCell(manager,anchor);
    if (!local.fixed && grid.Fits(cell)) {
      preview.cell = cell;
      local.fixed = true;
    }
    const bool hit = local.fixed && grid.Fits(preview.cell) && Overlaps(preview.cell, cell, 2);
    selection.Arm(hit, mouse.x, mouse.y);
    if (hit) grabGate(preview.cell);
  }
  if (command == "redrag" && local.editing) {
    local.fixed = false;
    local.dragging = true;
  }
  if (command == "drag" && selection.index >= 0) {
    local.dragging = true;
    local.moving = selection.index;
    selection = {};
    local.editing = true;
    local.fixed = false;
    preview.cell = gates[local.moving].cell;
    preview.degrees = gates[local.moving].degrees;
  }
  if (command == "move" || command == "add") {
    selection = {};
    local.editing = true;
    local.dragging = false;
    local.fixed = false;
    preview.cell = CursorCell(manager,anchor);
    local.moving = -1;
    preview.degrees = 0;
  }
  // Sample the final pointer position before pinning the preview on release.
  const bool release = local.dragging && !mouseDown;
  if (release) {
    local.dragging = false;
    local.fixed = true;
  }
  if (local.editing && (local.dragging || release)) {
    const auto [x, y] = local.grab.Base(mouse.x, mouse.y);
    auto hit = HavenDeckPoint(anchor, local.camera.Get<unity::Camera>(), {x,y,0});
    if (hit) {
      auto cell = HavenCellAt(manager, *hit);
      if (grid.Fits(cell)) {
        preview.cell = cell;
        local.dragPosition = anchor->InverseTransformPoint(*hit);
      }
    }
  } else if (local.editing && !local.fixed && !overUi) {
    const auto cell = CursorCell(manager, anchor);
    if (command.empty() && !refresh && cell == preview.cell)
      return;
    preview.cell = cell;
  }
  if (command == "rotate" && local.editing)
    preview.degrees = (preview.degrees+45)%360;
  if (command == "remove" || command == "cancel") {
    if (command == "remove") {
      const int i = local.editing ? local.moving : selection.index >= 0 ? selection.index : find(CursorCell(manager,anchor));
      if (i>=0) {
        if (auto* root = gates[i].root.Get<unity::Transform>(); unity::Alive(root))
          unity::Destroy(root->gameObject());
        gates.erase(gates.begin()+i);
        SaveDecorations(local);
      }
    }
    selection = {};
    local.editing = false;
    local.dragging = false;
    local.moving = -1;
  }
  bool free = local.editing && grid.Free(preview.cell);
  for (size_t i=0; free && i<gates.size(); ++i)
    if (static_cast<int>(i)!=local.moving && Overlaps(gates[i].cell,preview.cell,4))
      free = false;
  if (command=="confirm" && free) {
    if (local.moving < 0)
      gates.push_back({preview.cell,preview.degrees});
    else {
      gates[local.moving].cell = preview.cell;
      gates[local.moving].degrees = preview.degrees;
    }
    selection = {};
    local.editing = false;
    local.dragging = false;
    local.moving = -1;
    SaveDecorations(local);
  }
  if (refresh || !command.empty()) {
    ApplyBuildingRotations(manager,local);
    for (size_t i=0; i<gates.size(); ++i) {
      auto& g = gates[i];
      const bool allowed = static_cast<int>(i)!=local.moving && grid.Free(g.cell);
      if (!allowed && selection.index == static_cast<int>(i)) selection = {};
      // Occupancy can change while the scene is open. Leave blocked saves
      // dormant and skip transform writes for unchanged decorations.
      if (allowed != g.visible || !command.empty() || (allowed && !unity::Alive(g.root.Get()))) {
        ShowGate(g,allowed,manager,anchor,unit,local.yaw);
      }
    }
  }
  ShowGate(preview,local.editing && grid.Fits(preview.cell),manager,anchor,unit,local.yaw);
  const bool visible = local.editing ? preview.visible : selection.index >= 0;
  local.feedback = haven::Feedback(local.editing, visible, free);
  const bool hasEffect = ShowDecorationEffect(manager, local, anchor, unit, free);
  PreviewFootprint(local,anchor,unit,free,hasEffect);
  // Keep the grid marker on the proposed cell while the visible gate follows the pointer.
  if (local.dragging && local.dragPosition && preview.visible) {
    if (auto* root = preview.root.Get<unity::Transform>(); unity::Alive(root)) {
      const auto p = *local.dragPosition;
      root->SetLocalPosition({p.x, root->localPosition().y, p.z});
    }
  }
}

void CreateHavenSnowfall(unity::Transform* camera, unity::Texture* flakes)
{
  auto* shader = unity::Shader::Find("Sprites/Default");
  if (!shader) {
    static bool reported = false;
    if (!std::exchange(reported, true))
      spdlog::warn("[HavenTheme] no snowfall: the game has no Sprites/Default shader");
    return;
  }
  std::minstd_rand random(1);
  const auto pick = [&](float low, float high) { return std::uniform_real_distribution<float>(low, high)(random); };
  for (size_t i = 0; i < kHavenSnowLayers.size(); ++i) {
    const auto&     layer = kHavenSnowLayers[i];
    HavenThemeModel model;
    for (int flake = 0; flake < layer.flakes; ++flake) {
      const float x = pick(-1.5f, 1.5f), y = pick(0.0f, kHavenSnowRepeat);
      const float turn = pick(0.0f, 2.0f * std::numbers::pi_v<float>), half = 0.5f * layer.size * pick(0.75f, 1.25f);
      const unity::Vector3 along{-std::sin(turn) * half, std::cos(turn) * half, 0.0f};
      const unity::Vector3 across{std::cos(turn) * half, std::sin(turn) * half, 0.0f};
      const int            cell = std::uniform_int_distribution(0, 15)(random);
      for (const float repeat : {0.0f, kHavenSnowRepeat})
        AddHavenFlake(model, {x, y + repeat, 0.0f}, along, across, cell, 4);
    }
    auto* material = KeepHavenSnow(il2cpp::New<unity::Material>(shader));
    if (!material)
      return;
    material->SetTexture(il2cpp::NewString("_MainTex"), flakes);
    material->SetVector(il2cpp::NewString("_Color"), {1.0f, 1.0f, 1.0f, layer.opacity});
    auto* transform = CreateHavenSnowObject("HavenSnowfall", model, material);
    if (!transform)
      return;
    transform->SetParent(camera, false);
    haven_snow.layers[i] = il2cpp::GcHandle::Strong(transform);
    if (i + 1 == kHavenSnowLayers.size())
      spdlog::info("[HavenTheme] created {} particle layers", i + 1);
  }
}

// The storm's material follows the fog's: the game updates that one as ground is cleared.
void UpdateHavenStormMaterial(unity::Material* fog, unity::Texture* flakes)
{
  auto* material = haven_snow.storm_material.Get<unity::Material>();
  material->CopyPropertiesFrom(fog);
  material->SetTexture(il2cpp::NewString("_MainTex"), flakes);
  // The shader doubles this. The other value fades the flakes only right at the ground.
  material->SetVector(il2cpp::NewString("_TintColor"), {0.5f, 0.5f, 0.5f, 0.5f});
  material->SetFloat(il2cpp::NewString("_InvFade"), 0.2f);
}

void CreateHavenStorm(unity::Transform* camera, unity::Material* fog, unity::Texture* flakes)
{
  // Down and to the left across the screen, level with the ground.
  const auto origin = camera->TransformPoint({}) * -1.0f;
  const auto axis   = [&](unity::Vector3 local) { return HavenUnit(HavenAdd(camera->TransformPoint(local), origin)); };
  const auto right = axis({1.0f, 0.0f, 0.0f}), forward = axis({0.0f, 0.0f, 1.0f});
  const auto away          = HavenUnit({forward.x, 0.0f, forward.z});
  const auto heading       = HavenUnit(HavenAdd(right * -1.0f, away * -0.55f));
  const auto side          = HavenUnit(HavenCross(heading, forward));
  haven_snow.storm_heading = heading;

  std::minstd_rand random(2);
  const auto pick = [&](float low, float high) { return std::uniform_real_distribution<float>(low, high)(random); };
  HavenThemeModel model;
  for (int flake = 0; flake < 500; ++flake) {
    const unity::Vector3 at{pick(0.0f, kHavenStormTile), pick(40.0f, 450.0f), pick(0.0f, kHavenStormTile)};
    // One in six is a long gust of powder, the last cell of the texture.
    const bool gust  = flake % 6 == 0;
    const auto size  = pick(0.7f, 1.3f);
    const auto along = heading * (size * (gust ? 330.0f : 42.0f)), across = side * (size * (gust ? 75.0f : 17.0f));
    for (int x = 0; x < kHavenStormTiles; ++x)
      for (int z = 0; z < kHavenStormTiles; ++z)
        AddHavenFlake(model, HavenAdd(at, {x * kHavenStormTile, 0.0f, z * kHavenStormTile}), along, across,
                      gust ? 3 : flake % 3, 2);
  }
  auto* material = KeepHavenSnow(il2cpp::New<unity::Material>(fog));
  if (!material)
    return;
  haven_snow.storm_material = il2cpp::GcHandle::Strong(material);
  UpdateHavenStormMaterial(fog, flakes);
  if (auto* transform = CreateHavenSnowObject("HavenSnowstorm", model, material))
    haven_snow.storm = il2cpp::GcHandle::Strong(transform);
}

// Creates what is missing: the game destroys the snow with the camera or the scene. Runs with the theme's check.
void UpdateHavenSnow()
{
  const auto style = haven_theme.style;
  if (style == HavenStyle::Summer || style == HavenStyle::Stargate)
    return;
  auto* snowfall = HavenTexture(style == HavenStyle::Fall ? "fallair.png" :
                                style == HavenStyle::Spring ? "springair.png" : "snowfall.dds");
  auto* snowstorm = style == HavenStyle::Winter ? HavenTexture("snowstorm.dds") : nullptr;
  auto* camera    = snowfall || snowstorm ? HavenCamera() : nullptr;
  auto* component = camera ? camera->As<unity::Component>() : nullptr;
  auto* transform = component ? component->transform() : nullptr;
  if (!transform)
    return;
  if (haven_snow.camera.Get() != camera) {
    ClearHavenSnow();
    haven_snow.camera = il2cpp::GcHandle::Strong(camera);
    if (snowfall)
      CreateHavenSnowfall(transform, snowfall);
  }

  auto* fog       = snowstorm ? HavenFogRenderer() : nullptr;
  auto* object    = fog && fog->enabled() ? fog->gameObject() : nullptr;
  auto* materials = object && object->activeInHierarchy() ? fog->sharedMaterials() : nullptr;
  auto* material  = materials && materials->size() ? (*materials)[0] : nullptr;
  auto* storm     = haven_snow.storm.Get<unity::Transform>();
  // Without its mask the storm would cover the whole base.
  const bool masked = unity::Alive(material) && unity::Alive(material->GetTexture(il2cpp::NewString("_ClearMask")));
  if (unity::Alive(storm)) {
    storm->gameObject()->SetActive(masked);
    if (masked)
      UpdateHavenStormMaterial(material, snowstorm);
  } else if (masked) {
    CreateHavenStorm(transform, material, snowstorm);
  }
}

void MoveHavenSnow()
{
  auto* camera = haven_snow.camera.Get<unity::Camera>();
  if (!unity::Alive(camera))
    return;
  // Starts over once an hour, with a small jump: the movement gets coarser as the number grows.
  haven_snow.time  = std::fmod(haven_snow.time + std::min(unity::Time::deltaTime(), 0.1f), 3600.0f);
  const float time = haven_snow.time;

  // Right behind the near plane, where nothing in the Haven can come between.
  const float distance = std::max(camera->nearClipPlane() * 1.5f, 0.5f);
  const float height   = 2.0f * distance * std::tan(camera->fieldOfView() * std::numbers::pi_v<float> / 360.0f);
  for (size_t i = 0; i < kHavenSnowLayers.size(); ++i) {
    auto* transform = haven_snow.layers[i].Get<unity::Transform>();
    if (!unity::Alive(transform))
      continue;
    const auto& layer = kHavenSnowLayers[i];
    const float fall  = std::fmod(time * layer.speed, kHavenSnowRepeat);
    const float sway  = layer.sway * std::sin(time * (0.35f + 0.07f * i) + 1.7f * i);
    transform->SetLocalScale({height, height, height});
    transform->SetLocalPosition(
        {sway * height, (-0.5f * kHavenSnowRepeat - fall) * height, distance * (1.0f + 0.02f * i)});
  }
  if (auto* storm = haven_snow.storm.Get<unity::Transform>(); unity::Alive(storm)) {
    // The tiles stay centred on the base's middle, which is the origin, to within half a tile.
    const auto at = [&](float heading) {
      const float tiles = heading * kHavenStormSpeed * time / kHavenStormTile;
      return kHavenStormTile * (tiles - std::floor(tiles) - 0.5f - 0.5f * kHavenStormTiles);
    };
    storm->SetLocalPosition({at(haven_snow.storm_heading.x), 0.0f, at(haven_snow.storm_heading.z)});
  }
}

// --- Theme ---

// Puts the game's look back and frees what the theme created.
void ClearHavenTheme()
{
  if (haven_theme.preview_sprite.Get())
    unity::Destroy(haven_theme.preview_sprite.Get());
  ResetDecorations();
  for (auto& handle : haven_theme.gate_renderers)
    if (auto* part = handle.Get<unity::Renderer>(); unity::Alive(part))
      part->Set<"enabled">(true);
  for (auto& [filter, child] : haven_theme.decor)
    if (unity::Alive(child.Get()))
      unity::Destroy(child.Get());
  for (auto& [file,mesh] : haven_theme.parts)
    if (mesh.Get())
      unity::Destroy(mesh.Get());
  for (auto* handle : {&haven_theme.alloy,&haven_theme.floor,&haven_theme.horizon,&haven_theme.glow,&haven_theme.unlit})
    if (handle->Get())
      unity::Destroy(handle->Get());
  if (haven_theme.garden.Get())
    unity::Destroy(haven_theme.garden.Get());
  if (haven_theme.palette.Get())
    unity::Destroy(haven_theme.palette.Get());
  StopHavenPainting();
  ClearHavenSnow();
  PruneHavenTheme();
  for (const auto& repaint : haven_theme.repaints)
    for (const auto& value : repaint.originals)
      SetHavenValue(repaint.material.Get<unity::Material>(), value);
  for (const auto& swap : haven_theme.swaps) {
    // The game may have given the owner another asset since.
    if (unity::Alive(swap.original.Get())
        && HavenSwapCurrent(swap.owner.Get(), swap.property) == swap.replacement.Get())
      SetHavenSwap(swap.owner.Get(), swap.property, swap.original.Get());
    KeepHavenOriginal(swap, false);
  }
  for (const auto& [file, texture] : haven_theme.textures)
    unity::Destroy(texture.Get());
  for (const auto& [name, texture] : haven_theme.painted)
    unity::Destroy(texture.Get());
  for (const auto& [row, mesh] : haven_theme.meshes)
    unity::Destroy(mesh.Get());
  haven_theme = {};
}

// Follows the setting. Whether the theme is on.
bool FollowHavenThemeSetting()
{
  const auto style = Config::Get().graphics.haven_theme;
  if (style != haven_theme.style) {
    ClearHavenTheme();
    haven_theme.style = style;
    haven_theme.on = style != HavenStyle::Default;
    spdlog::info("[HavenTheme] restored original visuals; selected {}", static_cast<int>(style));
    if (style == HavenStyle::Winter)
      StartHavenPainting();
  }
  return haven_theme.on;
}

// --- Loading screen ---

// The roads are made ready here too, with or without the theme.

// The wait for the theme on one visit to the Haven.
struct HavenLoading {
  using Clock = std::chrono::steady_clock;
  Clock::time_point                first, last;
  std::optional<Clock::time_point> ready; // when the game was done
  bool                             over = false;
} haven_loading;

// Whether the loading screen has to wait for the theme. Called every frame once the game has loaded the Haven.
bool WaitForHavenTheme(unity::GameObject* root, HavenLoading::Clock::time_point now)
{
  // The game gives up on a section that loads for too long, after 30 seconds unless it is set otherwise. A Haven
  // without its theme is better than none.
  constexpr std::chrono::seconds kLongestWait(8), kLongestLoad(15);

  static Throttle throttle(std::chrono::milliseconds(100));
  const auto      waited = std::chrono::duration_cast<std::chrono::milliseconds>(now - *haven_loading.ready);
  if (throttle.Due() && ApplyHavenTheme(root, true)) {
    spdlog::info("[HavenTheme] the loading screen waited {} ms for the theme", waited.count());
    return false;
  }
  if (waited < kLongestWait && now - haven_loading.first < kLongestLoad)
    return true;
  spdlog::warn("[HavenTheme] the theme was not ready after {} ms; opening the Haven without all of it", waited.count());
  return false;
}

bool PlanetaryStarbaseManager_get_AreInitialVisualsReady_Hook(auto original, PlanetaryStarbaseManager* _this)
{
  const auto now   = HavenLoading::Clock::now();
  const bool ready = original(_this);
  // The game asks every frame while the Haven loads, so a gap means another visit. So does loading again.
  if (now - haven_loading.last > std::chrono::seconds(5) || (haven_loading.over && !ready))
    haven_loading = {.first = now};
  haven_loading.last = now;
  if (!ready)
    return false;
  if (haven_loading.over)
    return true;
  if (!haven_loading.ready)
    haven_manager = il2cpp::GcHandle::Weak(_this);
  auto* root = PlanetaryStarbaseManager::Visuals();
  if (!root) {
    auto* loader = _this->prefabsLoader();
    root         = unity::Alive(loader) ? loader->gameObject() : nullptr;
  }
  if (!haven_loading.ready)
    haven_loading.ready = now;
  if (root && FollowHavenThemeSetting() && WaitForHavenTheme(root, now))
    return false;
  if (root)
    PrepareHavenRoads(root);
  haven_loading.over = true;
  return true;
}

void PlanetaryMapInteractionController_BeginPointerInteraction_Hook(
    auto original, PlanetaryMapInteractionController* _this, unity::Vector2 point, bool overUi)
{
  auto* manager = haven_manager.Get<PlanetaryStarbaseManager>();
  auto& local = haven_theme.local;
  if (!overUi && Hub::CurrentSection() == SectionID::Starbase_Planetary && OwnHaven(manager)) {
    local.pointerController = il2cpp::GcHandle::Weak(_this);
    bool grabbing = false;
    auto* deck = local.anchor.Get<unity::Transform>();
    const bool nativePlacement = manager->hasActivePlacement();
    if ((local.editing || !local.gates.empty()) && unity::Alive(deck)) {
      auto cell = ScreenCell(manager, deck, local.camera.Get<unity::Camera>(), {point.x,point.y,0});
      if (nativePlacement || !local.editing) {
        overUi = std::ranges::any_of(local.gates, [&](const GateInstance& gate) {
          return gate.visible && Overlaps(gate.cell, cell, 2);
        });
        if (!nativePlacement && local.selection.index >= 0)
          grabbing = Overlaps(local.gates[local.selection.index].cell, cell, 2);
      } else {
        grabbing = !local.fixed || Overlaps(local.preview.cell, cell, 2);
      }
    }
    // Let Haven perform its usual pointer bookkeeping, but keep this press out of map selection.
    overUi = overUi || haven::BlockMapPress(local.editing, grabbing, nativePlacement);
    if (grabbing) SetGateDragCamera(local, true);
  }
  original(_this, point, overUi);
}

void PlanetaryActionsWidget_OnClickConfirm_Hook(auto original, PlanetaryActionsWidget* _this)
{
  auto& local = haven_theme.local;
  auto* manager = haven_manager.Get<PlanetaryStarbaseManager>();
  auto* context = OwnHaven(manager) && manager->hasActivePlacement() ? manager->placement() : nullptr;
  const auto pending = local.rotation;
  const bool save = pending.changed && pending.id > 0 && context && context->valid() &&
                    context->buildingId() == pending.id && ActiveHavenMenu() == _this;
  // Only observe confirmation initiated by the game. A local action never calls this button.
  original(_this);
  if (save && !local.file.empty() && manager == haven_manager.Get() && OwnHaven(manager)) {
    local.rotations[pending.id] = pending.degrees;
    SaveDecorations(local);
  }
}

bool InstallHavenThemeLoading()
{
  il2cpp::HookSet hooks("HavenThemeLoading");
  il2cpp::HookSet placement("HavenPlacement");
  IL2CPP_STAGE(placement, PlanetaryMapInteractionController::Class::Method<void(unity::Vector2, bool)>(
                           "BeginPointerInteraction"), PlanetaryMapInteractionController_BeginPointerInteraction_Hook);
  IL2CPP_STAGE(placement, PlanetaryActionsWidget::Class::Method<void()>("OnClickConfirm"),
               PlanetaryActionsWidget_OnClickConfirm_Hook);
  using SideTab = il2cpp::Class<"Assembly-CSharp","Digit.Prime.PlanetaryBase","PlanetaryBaseInventorySideTabWidget">;
  IL2CPP_STAGE(hooks, SideTab::Method("OnClickForward",0), NativeDecorationTabClick);
  if (decorationClick.Initialize(InstanceMethodLike<unity::Behaviour>(IL2CPP_TYPE_VOID, {}).Info(), DecorationClicked))
    IL2CPP_STAGE(hooks, BuildingMenu::Method("OnDidBindCanvasContext",0), BuildingMenuBound);
  IL2CPP_STAGE(hooks, GridQuad::Method("SetGridSize"), GridSizeHook);
  IL2CPP_STAGE(hooks, GridQuad::Method("SetCellSize"), CellSizeHook);
  IL2CPP_STAGE(hooks, PlanetaryStarbaseManager::Class::Method("get_AreInitialVisualsReady"),
               PlanetaryStarbaseManager_get_AreInitialVisualsReady_Hook);
  if (!hooks.Commit()) return false;
  placement.Commit();
  return true;
}

// --- Frame ---

// Only play the user's own optional profile track during an ocean-city visit.
void FollowHavenMusic(bool active)
{
#if _WIN32
  static bool requested = false;
  static bool playing = false;
  if (requested == active)
    return;
  requested = active;
  if (playing) {
    mciSendStringW(L"close ccmHaven", nullptr, 0, nullptr);
    playing = false;
  }
  std::error_code error;
  const auto path = File::Path("haven_stargate.mp3");
  if (!active || !std::filesystem::is_regular_file(path, error))
    return;
  const auto open = L"open \"" + path.wstring() + L"\" type mpegvideo alias ccmHaven";
  if (mciSendStringW(open.c_str(), nullptr, 0, nullptr) == 0) {
    if (mciSendStringW(L"play ccmHaven repeat", nullptr, 0, nullptr) == 0) {
      playing = true;
      return;
    }
    mciSendStringW(L"close ccmHaven", nullptr, 0, nullptr);
  }
  spdlog::warn("[HavenTheme] unable to play haven_stargate.mp3");
#endif
}

void HavenThemeFrame()
{
  const bool enabled = FollowHavenThemeSetting();
  FollowHavenMusic(haven_theme.style == HavenStyle::Stargate && Hub::CurrentSection() == SectionID::Starbase_Planetary);
  static bool inside = false;
  if (Hub::CurrentSection() != SectionID::Starbase_Planetary) {
    if (inside) ResetDecorations();
    RefreshPlacementButtons();
    inside = false;
    if (haven_snow.camera.Get())
      ClearHavenSnow();
    return;
  }
  // Buildings stream in one by one, and a move or an upgrade loads new ones.
  static Throttle throttle(std::chrono::milliseconds(500));
  const bool refresh = throttle.Due() || !inside;
  if (enabled && refresh) {
    if (auto* root = PlanetaryStarbaseManager::Visuals())
      ApplyHavenTheme(root, false);
    UpdateHavenSnow();
  }
  inside = true;
  if (enabled) MoveHavenSnow();
  auto& local = haven_theme.local;
  const bool hadMenu = local.editing || local.selection.index >= 0;
  GatePlacementFrame(refresh);
  const bool holding = (local.selection.armed || local.dragging) && unity::Input::GetMouseButton(0);
  SetGateDragCamera(local, holding);
  if (refresh) RefreshDecorationMenu();
  static bool hadNativeMenu = false;
  const bool nativeMenu = ActiveHavenMenu() != nullptr;
  if (refresh || hadMenu || local.editing || local.selection.index >= 0 || nativeMenu || hadNativeMenu)
    RefreshPlacementButtons();
  hadNativeMenu = nativeMenu;
  for (auto& g : local.gates)
    if (g.visible) AnimateGate(g.animation);
  if (local.preview.visible) AnimateGate(local.preview.animation);
}
} // namespace


const Feature kHavenTheme{"HavenTheme", nullptr, nullptr, HavenThemeFrame};
const Feature kHavenThemeLoading{"HavenThemeLoading", &Config::Patches::haventhemeloadinghooks,
                                 InstallHavenThemeLoading};
