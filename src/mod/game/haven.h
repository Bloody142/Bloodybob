#pragma once

// Haven (the planetary base): its help history, and the arc of actions shown round a selected building. Haven's
// camera uses the bindings in camera.h.

#include "fleet.h"
#include "ui.h"

#include <il2cpp/il2cpp.h>
#include <unity/core.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

struct PlanetaryHelpHistoryContext : il2cpp::Object {
  using Class = il2cpp::Class<"Assembly-CSharp", "Digit.Prime.PlanetaryBase", "PlanetaryHelpHistoryContext">;
};

// The fog over the ground that is still locked. Its material knows where the fog has been cleared.
struct FogVolume : unity::Component {
  using Class = il2cpp::Class<"Assembly-CSharp", "", "FogVolume">;

  // Null while no Haven is loaded.
  static FogVolume* Instance()
  { return Class::Get<"Instance", FogVolume*>(); }
  unity::Component* fogParticleSystem()
  { return Field<"fogParticleSystem", unity::Component*>(); }
};

enum class PlanetaryMapInteractionMode : int32_t {
  Idle = 0,
  SelectedBuilding = 1,
  DraggingBuilding = 2,
  PanningMap = 3,
};

struct PlanetaryCameraInteractionCoordinator : unity::Behaviour {
  using Class = il2cpp::Class<"Assembly-CSharp", "Digit.Prime.PlanetaryBase.PlanetaryBaseMap",
                              "PlanetaryCameraInteractionCoordinator">;

  void ApplyInteractionMode(PlanetaryMapInteractionMode mode)
  { Call<"ApplyInteractionMode", void(PlanetaryMapInteractionMode)>(mode); }
};

struct PlanetaryBaseModuleDragDriver : unity::Behaviour {
  using Class = il2cpp::Class<"Assembly-CSharp", "Digit.Prime.PlanetaryBase.PlanetaryBaseMap",
                              "PlanetaryBaseModuleDragDriver">;

  float thresholdSquared()
  { return Field<"_dragThresholdPow", float>(); }
};

struct PlanetaryMapInteractionController : unity::Behaviour {
  using Class = il2cpp::Class<"Assembly-CSharp", "Digit.Prime.PlanetaryBase.PlanetaryBaseMap",
                              "PlanetaryMapInteractionController">;

  PlanetaryCameraInteractionCoordinator* cameraCoordinator()
  { return Field<"_cameraInteractionCoordinator", PlanetaryCameraInteractionCoordinator*>(); }
  PlanetaryBaseModuleDragDriver* dragDriver()
  { return Field<"_dragDriver", PlanetaryBaseModuleDragDriver*>(); }
  PlanetaryMapInteractionMode mode()
  { return Get<"Mode", PlanetaryMapInteractionMode>(); }
};

struct PlanetaryBuildingPlacementContext : il2cpp::Object {
  using Class = il2cpp::Class<"Assembly-CSharp", "Digit.Prime.PlanetaryBase.PlanetaryStarbase",
                              "PlanetaryBuildingPlacementContext">;
  int64_t buildingId()
  { return Get<"BuildingId", int64_t>(); }
  bool valid()
  { return Get<"IsPlacementValid", bool>(); }
};

// The arrow and footprint effect is separate from the manager's building selection.
struct PlanetarySelectedBuildingVfxController : unity::Behaviour {
  using Class = il2cpp::Class<"Assembly-CSharp", "Digit.Prime.PlanetaryBase.PlanetaryStarbase",
                              "PlanetarySelectedBuildingVfxController">;

  void SetScale(unity::Vector2 scale, int32_t footprint)
  { Call<"SetScale", void(unity::Vector2, int32_t)>(scale, footprint); }
  unity::Transform* particleRoot()
  { return Field<"_particleRoot", unity::Transform*>(); }
  void SetPlacementValidity(bool valid)
  { Call<"SetPlacementValidity">(valid); }
};

struct PlanetarySelectedBuildingVfxVisual : il2cpp::Object {
  using Class = il2cpp::Class<"Assembly-CSharp", "Digit.Prime.PlanetaryBase.PlanetaryStarbase",
                              "PlanetarySelectedBuildingVfxVisual">;

  bool EnsureInstance()
  { return Call<"EnsureInstance", bool>(); }
  unity::GameObject* instance()
  { return Field<"_instance", unity::GameObject*>(); }
  PlanetarySelectedBuildingVfxController* controller()
  { return Field<"_vfxController", PlanetarySelectedBuildingVfxController*>(); }
  void Dispose()
  { Call<"Dispose">(); }
};

// Trees and flowers on the ground that is still locked, all of one mesh and material. They are drawn without objects.
struct ClearableBatchBuilder : il2cpp::Object {
  using Class = il2cpp::Class<"Assembly-CSharp", "Digit.Prime.PlanetaryBase.PlanetaryStarbase",
                              "ClearableInstancedRenderer/RenderBatchBuilder">;
  // What the game draws, up to 1023 pieces at once.
  struct Batch : il2cpp::Object {
    using Class = il2cpp::Class<"Assembly-CSharp", "Digit.Prime.PlanetaryBase.PlanetaryStarbase",
                                "ClearableInstancedRenderer/RenderBatch">;

    unity::Mesh* mesh()
    { return Field<"Mesh", unity::Mesh*>(); }
    void SetMesh(unity::Mesh* mesh)
    { SetField<"Mesh">(mesh); }
  };

  unity::Material* material()
  { return Field<"Material", unity::Material*>(); }
  // The batches are made with this mesh again whenever the player clears ground.
  unity::Mesh* mesh()
  { return Field<"Mesh", unity::Mesh*>(); }
  void SetMesh(unity::Mesh* mesh)
  { SetField<"Mesh">(mesh); }
  int32_t subMeshIndex()
  { return Field<"SubMeshIndex", int32_t>(); }
  il2cpp::List<Batch*>* batches()
  { return Field<"RenderBatches", il2cpp::List<Batch*>*>(); }
};

// Every kind of growth, in a Dictionary`2 whose key is a struct that the mod's calls into it cannot name. Read on its
// runtime class.
struct ClearableBatchBuilders : il2cpp::Object {
  // The game's own mesh stays the key when the builder gets another.
  struct Growth {
    unity::Mesh*           mesh;
    ClearableBatchBuilder* builder;
  };
  std::vector<Growth> All()
  {
    // Dictionary`2.Entry.
    struct Entry {
      int32_t                hash, next;
      unity::Mesh*           mesh;
      unity::Material*       material;
      int32_t                sub_mesh;
      ClearableBatchBuilder* builder;
    };
    std::vector<Growth> all;
    auto*               entries = Field<"_entries", il2cpp::Array<std::byte>*>();
    Entry               entry{};
    // Entries without a builder are free.
    for (int64_t i = 0; il2cpp::ReadStructElement(entries, i, entry); ++i)
      if (entry.builder && entry.mesh)
        all.push_back({entry.mesh, entry.builder});
    return all;
  }
};

struct ClearableInstancedRenderer : il2cpp::Object {
  using Class =
      il2cpp::Class<"Assembly-CSharp", "Digit.Prime.PlanetaryBase.PlanetaryStarbase", "ClearableInstancedRenderer">;

  ClearableBatchBuilders* builders()
  { return Field<"_builders", ClearableBatchBuilders*>(); }
};

// The effects of the growth on the locked ground, such as the haze above its flowers.
struct ClearablePooledVfxRenderer : il2cpp::Object {
  using Class =
      il2cpp::Class<"Assembly-CSharp", "Digit.Prime.PlanetaryBase.PlanetaryStarbase", "ClearablePooledVfxRenderer">;

  // What all of them are below. Null until there are some.
  unity::GameObject* runtimeRoot()
  { return Field<"_runtimeRoot", unity::GameObject*>(); }
};

// Draws the sand that the growth stands on, without objects.
struct ClearableDirtRenderer : il2cpp::Object {
  using Class =
      il2cpp::Class<"Assembly-CSharp", "Digit.Prime.PlanetaryBase.PlanetaryStarbase", "ClearableDirtRenderer">;

  unity::Material* dirtMaterial()
  { return Field<"_dirtMaterial", unity::Material*>(); }
};

// The same for buildings, and for the crystals on open ground.
struct BuildingDirtRenderer : unity::Component {
  using Class = il2cpp::Class<"Assembly-CSharp", "", "BuildingDirtRenderer">;

  // Null while no Haven is loaded.
  static BuildingDirtRenderer* Instance()
  { return Class::Get<"Instance", BuildingDirtRenderer*>(); }
  unity::Material* dirtMaterial()
  { return Field<"dirtMaterial", unity::Material*>(); }
};

// Fills the locked ground with growth.
struct PlanetaryClearablePopulator : unity::Component {
  using Class =
      il2cpp::Class<"Assembly-CSharp", "Digit.Prime.PlanetaryBase.PlanetaryStarbase", "PlanetaryClearablePopulator">;

  // Null until it has something to draw.
  ClearableInstancedRenderer* renderer()
  { return Field<"_renderer", ClearableInstancedRenderer*>(); }
  ClearablePooledVfxRenderer* vfxRenderer()
  { return Field<"_vfxRenderer", ClearablePooledVfxRenderer*>(); }
  ClearableDirtRenderer* dirtRenderer()
  { return Field<"_dirtRenderer", ClearableDirtRenderer*>(); }
};

// Loads and holds the Haven's ground and buildings. The loading screen stays until get_AreInitialVisualsReady says so.
struct PlanetaryStarbaseManager : unity::Component {
  using Class =
      il2cpp::Class<"Assembly-CSharp", "Digit.Prime.PlanetaryBase.PlanetaryStarbase", "PlanetaryStarbaseManager">;

  int64_t selectedBuildingId()
  { return Get<"CurrentSelectedBuildingId", int64_t>(); }
  void ClearSelection()
  { Call<"ClearSelection">(); }
  void HideActionMenu()
  { Call<"HideActionMenu">(); }
  float selectionScale()
  { return Field<"_selectedBuildingVfxScalePerGridCell", float>(); }
  PlanetarySelectedBuildingVfxVisual* NewSelectionEffect()
  {
    auto* resource = Field<"_selectedBuildingVfxResource", ShipAssetBundleResource*>();
    return resource ? il2cpp::New<PlanetarySelectedBuildingVfxVisual>(resource, selectionScale()) : nullptr;
  }
  bool hasActivePlacement()
  { return Get<"HasActivePlacement", bool>(); }
  PlanetaryBuildingPlacementContext* placement()
  { return Field<"_activePlacementContext", PlanetaryBuildingPlacementContext*>(); }
  unity::Component* deployingModule()
  { return Field<"_deployingModuleVisual", unity::Component*>(); }

  // The object that everything visible is loaded under, or null while no Haven is shown.
  static unity::GameObject* Visuals()
  { return unity::GameObject::Find("StarbaseRoot/StarbaseManager/StarbasePlanetaryVisualsHolder"); }
  // Null before the player's first visit to the Haven.
  static PlanetaryStarbaseManager* Existing()
  { return Class::Field<"s_instance", PlanetaryStarbaseManager*>(); }
  PlanetaryClearablePopulator* clearablePopulator()
  { return Field<"_clearablePopulator", PlanetaryClearablePopulator*>(); }
  // On that same object.
  unity::Component* prefabsLoader()
  { return Field<"_prefabsLoader", unity::Component*>(); }
};

// A Haven building's static definition.
struct PlanetaryBaseSpec : il2cpp::Object {
  using Class = il2cpp::Class<"Digit.Client.PrimeLib.Runtime", "Digit.PrimeServer.Models", "PlanetaryBaseSpec">;

  // The building's internal name, in English.
  std::string BuildingName()
  { return il2cpp::ToUtf8(Get<"BuildingName", Il2CppString*>()); }
};

// One Haven building, placed or in the inventory.
struct PlanetaryBaseBuildingData : il2cpp::Object {
  using Class = il2cpp::Class<"Assembly-CSharp", "Digit.Prime.PlanetaryBase", "PlanetaryBaseBuildingData">;

  int64_t BuildingId()
  { return Get<"BuildingId", int64_t>(); }
  int64_t SpecId()
  { return Get<"SpecId", int64_t>(); }
  PlanetaryBaseSpec* Spec()
  { return Get<"Spec", PlanetaryBaseSpec*>(); }
};

// The texts Haven's screens share, such as the template of a building's name.
struct PlanetaryBaseLocaleSettings : il2cpp::Object {
  using Class = il2cpp::Class<"Assembly-CSharp", "Digit.Prime.PlanetaryBase", "PlanetaryBaseLocaleSettings">;

  LocaleTextContext* PlanetaryBaseModuleNameContext()
  { return Get<"PlanetaryBaseModuleNameContext", LocaleTextContext*>(); }
};

// What a Haven building's level badge (a StationFloatyDetailsWidget, in starbase.h) is bound to.
struct PlanetaryFloatyDetailsContext : il2cpp::Object {
  using Class = il2cpp::Class<"Assembly-CSharp", "Prime.Starbase.Scripts.UI", "PlanetaryFloatyDetailsContext">;

  int64_t BuildingId()
  { return Get<"BuildingId", int64_t>(); }
};

// What the action arc offers: a selected building's actions, or Confirm and Cancel while one is being placed.
enum class PlanetaryActionMenuMode : int32_t {
  Selection             = 0,
  PlacementConfirmation = 1,
};

// The labels on the placement dialog share a material but can override its spacing and weight.
inline void CopyHavenCaptionMetrics(unity::TMP_Text* label, unity::TMP_Text* source)
{
  label->Set<"fontWeight">(source->Get<"fontWeight", int32_t>());
  label->Set<"characterSpacing">(source->Get<"characterSpacing", float>());
  label->Set<"wordSpacing">(source->Get<"wordSpacing", float>());
  label->Set<"extraPadding">(source->Get<"extraPadding", bool>());
  label->Set<"isRightToLeftText">(source->Get<"isRightToLeftText", bool>());
}

// The arc of buttons (Upgrade, Retrieve, Dismantle, Details) round a selected Haven building, or Confirm and Cancel
// while one is being placed. One instance, opened by ShowActionMenu and closed by HideActionMenu.
struct PlanetaryActionsWidget : Widget<PlanetaryBaseBuildingData> {
  using Class = il2cpp::Class<"Assembly-CSharp", "Digit.Prime.Starbase", "PlanetaryActionsWidget">;

  unity::RectTransform* transformActionMenu()
  { return Field<"_transformActionMenu", unity::RectTransform*>(); }
  unity::Component* trackedModule()
  { return Field<"_cacheModuleVisual", unity::Component*>(); }
  GenericButtonWidget* buttonConfirm()
  { return Field<"_buttonConfirm", GenericButtonWidget*>(); }
  GenericButtonWidget* buttonDenied()
  { return Field<"_buttonDenied", GenericButtonWidget*>(); }
  GenericButtonWidget* buttonDetail()
  { return Field<"_buttonDetail", GenericButtonWidget*>(); }
  GenericButtonWidget* buttonUpgrade()
  { return Field<"_buttonUpgrade", GenericButtonWidget*>(); }
  GenericButtonWidget* buttonRetrieve()
  { return Field<"_buttonRetrieve", GenericButtonWidget*>(); }
  GenericButtonWidget* buttonDismantle()
  { return Field<"_buttonDismantle", GenericButtonWidget*>(); }
  GenericButtonWidget* buttonHelpHistory()
  { return Field<"_buttonHelpHistory", GenericButtonWidget*>(); }
  bool isShowing()
  { return Field<"_isShowing", bool>(); }
  PlanetaryBaseBuildingData* cachedBuildingData()
  { return Field<"_cachedBuildingData", PlanetaryBaseBuildingData*>(); }
};
