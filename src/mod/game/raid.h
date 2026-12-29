#pragma once

// Read-only raid loadout access. No fleet action or skill selection calls.
#include "scan.h"

namespace raid_game
{
struct Skin : il2cpp::Object {
  using Class = il2cpp::Class<"Digit.Client.PrimeLib.Runtime", "Digit.PrimeServer.Models", "Cosmetic">;
  int64_t HullId()
  { return Get<"HullId", int64_t>(); }
  std::string Name()
  { return il2cpp::ToUtf8(Get<"Name", Il2CppString*>()); }
};

struct Inventory : il2cpp::Object {
  using Class = il2cpp::Class<"Digit.Client.PrimeLib.Runtime", "Digit.PrimeServer.Services", "InventoryService">;

  il2cpp::List<InventoryItem*>* OwnedSkins()
  {
    // CosmeticType.COSMETICTYPE_SHIPSKIN, ownedOnly.
    return Call<"GetAllCosmeticsOfType", il2cpp::List<InventoryItem*>*>(int32_t{3}, true);
  }
};

inline Inventory* SkinInventory(FleetService* fleets)
{ return fleets->Get<"InventoryService", Inventory*>(); }

inline Skin* ShipSkin(FleetService* fleets, InventoryItem* item)
{
  auto* specs = fleets->Get<"_specService", SpecService*>();
  const auto id = item ? item->Get<"RefId", int64_t>() : 0;
  return specs && id ? specs->Call<"GetCosmetic", Skin*>(id) : nullptr;
}

// Research metadata is available before the cosmetics screen has been opened.
struct RefitTree : il2cpp::Object {
  using Class = il2cpp::Class<"Digit.Client.PrimeLib.Runtime", "Digit.PrimeServer.Models", "ResearchTreeSpec">;
  il2cpp::List<int64_t>* Projects()
  { return Get<"Projects", il2cpp::List<int64_t>*>(); }
};

struct RefitLevel : il2cpp::Object {
  using Class = il2cpp::Class<"Digit.Client.PrimeLib.Runtime", "Digit.PrimeServer.Models", "ResearchProjectLevel">;
  il2cpp::List<InventoryItem*>* Rewards()
  { return Get<"Rewards", il2cpp::List<InventoryItem*>*>(); }
};

struct RefitSpec : il2cpp::Object {
  using Class = il2cpp::Class<"Digit.Client.PrimeLib.Runtime", "Digit.PrimeServer.Models", "ResearchProjectSpec">;
  il2cpp::List<int64_t>* Effects()
  { return Get<"BuffEffectsIds", il2cpp::List<int64_t>*>(); }
  il2cpp::List<RefitLevel*>* Levels()
  { return Get<"Levels", il2cpp::List<RefitLevel*>*>(); }
};

inline SpecService* ResearchSpecs(FleetService* fleets)
{ return fleets->Get<"_specService", SpecService*>(); }

inline il2cpp::List<RefitTree*>* ResearchTrees(SpecService* specs)
{ return specs->Call<"GetResearchTreeSpecs", il2cpp::List<RefitTree*>*>(); }

inline RefitSpec* ResearchSpec(SpecService* specs, int64_t id)
{
  RefitSpec* project = nullptr;
  return specs->Call<"TryGetResearchProjectSpec", bool(int64_t, RefitSpec*&)>(id, project) ? project : nullptr;
}

inline Skin* CosmeticReward(SpecService* specs, InventoryItem* item)
{
  // InventoryItemType.INVENTORYITEMTYPE_INVENTORYCOSMETICS
  if (!item || item->Get<"ItemType", int32_t>() != 12)
    return nullptr;
  if (auto* cosmetic = item->Get<"Cosmetic", Skin*>())
    return cosmetic;
  const auto id = item->Get<"RefId", int64_t>();
  return id ? specs->Call<"GetCosmetic", Skin*>(id) : nullptr;
}

struct BuffSpec : il2cpp::Object {
  using Class = il2cpp::Class<"Digit.Client.PrimeLib.Runtime", "Digit.PrimeServer.Models", "BuffSpec">;

  il2cpp::List<HullSpec*>* Hulls()
  { return Get<"HullSpecs", il2cpp::List<HullSpec*>*>(); }
  il2cpp::List<int64_t>* Conditions()
  { return Get<"ConditionCodes", il2cpp::List<int64_t>*>(); }
  std::string ArtName()
  {
    auto* refs = Get<"IdRefs", IdRefs*>();
    return refs ? il2cpp::ToUtf8(refs->Get<"ArtFileReference", Il2CppString*>()) : std::string{};
  }

  int64_t ModifierCode()
  { return Get<"ModifierCode", int64_t>(); }
};

struct BuffService : il2cpp::Object {
  using Class = il2cpp::Class<"Digit.Client.PrimeLib.Runtime", "Digit.PrimeServer.Services", "BuffService">;

  il2cpp::List<BuffData*>* UserBuffs()
  { return Call<"GetAllActiveUserBuffs", il2cpp::List<BuffData*>*>(); }
};

inline BuffSpec* CombatScavengerSpec(FleetService* fleets)
{
  // Use the known Orion Cargo Transporter raid effect as a reference for the modifier code.
  auto* specs = fleets->Get<"_specService", SpecService*>();
  return specs ? specs->Call<"GetBuffSpec", BuffSpec*>(int64_t{3403048050}, true) : nullptr;
}

inline BuffSpec* Spec(BuffData* buff)
{ return buff->Get<"Spec", BuffSpec*>(); }

inline BuffService* UserBuffService(FleetService* fleets)
{ return fleets->Get<"_buffService", BuffService*>(); }

struct CommanderManager : MonoSingleton<CommanderManager> {
  using Class = il2cpp::Class<"Assembly-CSharp", "Digit.Prime.FleetCommander", "FleetCommanderManager">;

  il2cpp::List<EntitySlot*>* Slots()
  { return Call<"GetSortedCommanderSlots", il2cpp::List<EntitySlot*>*>(); }
};

struct Skill : il2cpp::Object {
  using Class = il2cpp::Class<"Digit.Client.PrimeLib.Runtime", "Digit.PrimeServer.Models", "ResearchProject">;

  std::string Title()
  {
    const auto id = Call<"GetLocaId", int64_t>();
    if (id <= 0)
      return {};
    auto* context = il2cpp::New<LocaleTextContext>(
        il2cpp::NewString("research_project_name_" + std::to_string(id)), il2cpp::NewString("research"));
    return context ? il2cpp::ToUtf8(Localizer::Localise(context)) : std::string{};
  }
  std::optional<int32_t> Researched(int64_t id)
  {
    if (Get<"Id", int64_t>() != id)
      return {};
    const auto value = TryCall<"get_CurrentLevel", int32_t>();
    if (!value || value.value < 0 || value.value > Get<"MaxLevel", int32_t>())
      return {};
    return value.value;
  }
  int64_t GroupId()
  { return Get<"SkillGroupId", int64_t>(); }
  int32_t Level()
  { return Get<"CurrentLevel", int32_t>(); }
  il2cpp::Array<BuffData*>* Buffs()
  { return Get<"Buffs", il2cpp::Array<BuffData*>*>(); }
};

struct ResearchManager : il2cpp::Object {
  using Class = il2cpp::Class<"Assembly-CSharp", "Digit.Prime.Research", "ResearchManager">;

  // ResearchManager belongs to Hub. It has no Instance property.
  static ResearchManager* FromHub()
  { return Hub::Class::Get<"ResearchManager", ResearchManager*>(); }

  Skill* Project(int64_t id)
  { return Call<"GetResearchProject", Skill*>(id); }
  EntitySlot* Slot(Skill* skill)
  { return Call<"GetAssociatedSlotIfAvailable", EntitySlot*>(skill); }
};

struct SlotManager : MonoSingleton<SlotManager> {
  using Class = il2cpp::Class<"Assembly-CSharp", "Digit.Prime.Slots", "SlotManager">;

  EntitySlot* CommanderSkill(int64_t group, int64_t officer)
  { return Call<"GetCommanderSkillSlotFromGroupId", EntitySlot*>(group, officer); }
};

inline bool Holds(EntitySlot* slot, int64_t id)
{
  if (!slot)
    return false;
  const auto item = slot->SlotItemId();
  return item.has_value && item.value == id;
}

inline std::array<Officer*, 3> Bridge(FleetPlayerData* fleet)
{
  return {fleet->Get<"Captain", Officer*>(), fleet->Get<"FirstOfficer", Officer*>(),
          fleet->Get<"SecondOfficer", Officer*>()};
}

inline BuffData* OfficerAbility(Officer* officer)
{ return officer->Get<"OfficerAbility", BuffData*>(); }

inline int32_t Rank(Officer* officer)
{ return officer->Get<"CurrentRank", int32_t>(); }

inline int32_t Level(ForbiddenTech* tech)
{ return tech->Get<"Level", int32_t>(); }

inline int32_t Tier(ForbiddenTech* tech)
{ return tech->Get<"Tier", int32_t>(); }

inline il2cpp::List<BuffData*>* ActiveEffects(ForbiddenTech* tech)
{ return tech->Call<"GetActiveBuffs", il2cpp::List<BuffData*>*>(); }
} // namespace raid_game
