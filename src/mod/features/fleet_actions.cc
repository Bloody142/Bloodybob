// The selected fleet and the target viewers in space: selecting ships with the number keys, engaging, scanning,
// mining, queueing, warping, recalling and repairing from the keyboard, dismissing viewers with Escape, opening a
// target's cargo when it is scanned, inspecting occupied mining nodes, the action queue switch, re-enabling
// ability buttons whose cooldown ended, and the repair key's stages with [control] repair_speedups.

#include "config.h"
#include "features/features.h"
#include "features/occupied_node_cycle.h"
#include "features/raid.h"
#include "features/repair_stage.h"
#include "features/game_language.h"
#include "features/settings_dialog.h"
#include "features/settings_text_entry.h"
#include "text.h"
#include "features/station_attack.h"
#include "shortcuts.h"
#include "translations.h"

#include "game/app.h"
#include "game/fleet.h"
#include "game/hud.h"
#include "game/mining.h"
#include "game/navigation.h"
#include "game/queues.h"
#include "game/raid.h"
#include "game/ui.h"
#include "game/viewers.h"

#include <il2cpp/hook.h>
#include <spdlog/spdlog.h>
#include <toml++/toml.h>
#include <unity/input.h>
#include <unity/tracker.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <memory>
#include <optional>
#include <vector>
#include <ranges>
#include <span>
#include <string>
#include <utility>

namespace
{
// --- Fleet actions ---

struct FleetPress {
  bool primary       = false;
  bool secondary     = false;
  bool queue         = false;
  bool queue_clear   = false;
  bool recall        = false;
  bool recall_cancel = false;
  bool repair        = false;
  // A replay of last frame's press, see pending_replay.
  bool retry = false;

  bool Any() const
  { return primary || secondary || queue || queue_clear || recall || recall_cancel || repair; }
};

// Orbit has dismissed the map selection. A hidden course widget can still accept a press.
bool awaiting_orbit_target = false;

// Retry after hull data arrives, only for the fleet and target that received the press.
struct DeferredFleetPress {
  FleetRetry       retry;
  int32_t          frame;
  int64_t          fleet_id;
  il2cpp::GcHandle fleet;
  il2cpp::GcHandle viewer;
  il2cpp::GcHandle target;
  il2cpp::GcHandle poi;
};

// Frame and reload paths release the handles on the game thread.
auto&                                 pending_replay = *new std::optional<DeferredFleetPress>;
std::chrono::steady_clock::time_point fleet_last_press{};
int32_t                               fleet_last_index = -1;

POI* ViewerPoi(ObjectViewerBaseWidget* viewer)
{
  auto* context = viewer->Context();
  return context ? context->Poi() : nullptr;
}

// The previous card can still be visible while the map has already selected another player.
bool StationSelected(PreScanTargetWidget* viewer, BattleTargetData* target, NavigationInteractionUIContext* context,
                     POI* poi)
{
  if (!context || !unity::Alive(viewer) || !unity::Alive(poi))
    return false;
  for (auto* navigation : unity::Instances<NavigationInteractionUIViewController>()) {
    if (navigation->CanvasContext() != context)
      continue;
    auto* loader = navigation->objectViewerLoadAndShow();
    return loader && loader->activeViewer() == viewer && loader->activePOI() == poi && viewer->Context() == context
           && context->Poi() == poi && viewer->battleTargetData() == target;
  }
  return false;
}

std::optional<FleetRetry> FleetRetryForCard(bool primary, bool queue, PreScanTargetWidget* viewer,
                                            BattleTargetData* target, POI* poi)
{
  const auto target_id = primary && target ? target->TargetID() : 0;
  const auto poi_id    = poi ? poi->TryID() : il2cpp::CallResult<int64_t>{};
  if (queue && !poi_id)
    return {};
  std::optional<StationCard> station;
  if (primary && queue && target && target->IsStarbase()) {
    auto*      context = viewer->Context();
    const auto own     = target->TryIsOwnStation();
    station            = StationCard{.valid         = target->IsValid(),
                                     .foreign       = own && !own.value,
                                     .without_add   = viewer->HasInactiveOrMissingAddButton(),
                                     .selected      = StationSelected(viewer, target, context, poi),
                                     .owner         = target->TargetUserID(),
                                     .selected_user = context ? context->UserId() : std::string{}};
  }
  return ChooseFleetRetry(primary, queue, target_id, poi_id.value, station);
}

void DeferFleetPress(const FleetPress& press, FleetPlayerData* fleet, PreScanTargetWidget* viewer,
                     BattleTargetData* target)
{
  const auto frame    = unity::Time::frameCount();
  const auto fleet_id = fleet->Id();
  if (frame < 0 || fleet_id <= 0)
    return;

  auto* poi   = press.queue ? ViewerPoi(viewer) : nullptr;
  auto  retry = FleetRetryForCard(press.primary, press.queue, viewer, target, poi);
  if (!retry)
    return;
  DeferredFleetPress request{std::move(*retry),
                             frame,
                             fleet_id,
                             il2cpp::GcHandle::Strong(fleet),
                             il2cpp::GcHandle::Strong(viewer),
                             il2cpp::GcHandle::Strong(target),
                             il2cpp::GcHandle::Strong(poi)};
  request.retry.primary = request.retry.primary && request.target;
  if (request.fleet && request.viewer && (!press.queue || request.poi)
      && (request.retry.primary || request.retry.queue))
    pending_replay = std::move(request);
}

bool ControllerShown(VisibilityController* controller)
{ return controller && controller->IsShown(); }

template <typename T> bool TargetShown(T* widget, const FleetPress& pressed)
{
  if (!widget || !ControllerShown(widget->visibilityController()))
    return false;
  if (!pressed.primary || !Config::Get().control.primary_requires_visible_target)
    return true;
  auto* parent = widget->Parent();
  return parent && parent->IsShowing();
}

// The cards that show a target or a place in space.
template <typename... Viewers> struct ViewerList {
  static bool AnyShown()
  { return (std::ranges::any_of(unity::Instances<Viewers>(), Shown<Viewers>) || ...); }

  // Hides the shown viewers of the first type that has any.
  static bool HideFirst()
  { return (Hide<Viewers>() || ...); }

private:
  template <typename T> static bool Shown(T* widget)
  { return ControllerShown(widget->visibilityController()); }

  template <typename T> static bool Hide()
  {
    bool hid = false;
    for (auto* widget : unity::Instances<T>())
      if (Shown(widget)) {
        widget->HideAllViewers();
        hid = true;
      }
    return hid;
  }
};

using TargetViewers = ViewerList<AllianceStarbaseObjectViewerWidget, ArmadaObjectViewerWidget,
                                 CelestialObjectViewerWidget, EmbassyObjectViewer, HousingObjectViewerWidget,
                                 MiningObjectViewerWidget, MissionsObjectViewerWidget, PreScanTargetWidget>;

HullType TargetHullType(BattleTargetData* context)
{
  auto* deployed = context ? context->TargetFleetDeployedData() : nullptr;
  auto* hull     = deployed ? deployed->Hull() : nullptr;
  return hull ? hull->Type() : HullType::Any;
}

// A viewer without a visibility controller counts as visible.
bool ArmadaViewerShown(ArmadaObjectViewerWidget* armada)
{
  if (!armada)
    return false;
  if (auto* controller = armada->visibilityController()) {
    const auto state = controller->State();
    return state == VisibilityState::Visible || state == VisibilityState::Show;
  }
  static bool reported = false;
  if (!std::exchange(reported, true))
    spdlog::warn("[Hotkeys] the armada viewer has no visibility controller; treating it as shown");
  return true;
}

// The primary action joins a wave defense first: through the set-course widget's join button when it listens, else
// through the primary button of a shown wave defense viewer. Both press the game's own button, so its checks run.
bool JoinWaveDefense()
{
  if (auto* navigation = unity::Newest<NavigationInteractionUIViewController>();
      navigation && navigation->TryPressJoinWaveDefense())
    return true;
  // A scene query rather than a tracked type, which would add constructor detours for this popup and its subclasses.
  for (auto* viewer : il2cpp::Items(unity::FindObjectsOfType<WaveDefenseObjectViewerWidget>())) {
    auto* parent = viewer && ControllerShown(viewer->visibilityController()) ? viewer->Parent() : nullptr;
    if (parent && parent->IsShowing()) {
      viewer->PressPrimaryButton();
      return true;
    }
  }
  return false;
}

// Requests `type` on the fleet when it is in one of `states`.
bool RequestFleetAction(FleetLocalViewController* panel, FleetPlayerData* fleet, ActionType type,
                        std::span<const FleetState> states)
{
  bool requested = false;
  if (std::ranges::contains(states, fleet->CurrentState())) {
    NavigationSectionManager::HideInteraction();
    requested = panel->RequestAction(fleet, type, 0, ActionBehaviour::Default);
  }
  spdlog::trace("[Hotkeys] action {} on fleet {} in state {}: {}", type.flagValue, fleet->Id(),
                std::to_underlying(fleet->CurrentState()), requested);
  return requested;
}

// --- Repair ---

// Each repair press does one stage: start the repair, ask the alliance for help, open the speedup popup, press its
// one-click button, whose speedups stop at the free time, and take the free repair. It never spends latinum: the
// speedup asks for the popup rather than the instant price, and the popup's instant button is never pressed.
struct RepairPress {
  using Clock = std::chrono::steady_clock;

  int64_t           fleet_id = 0;
  int32_t           job_id   = 0;
  RepairStage       stage    = RepairStage::kNone;
  Clock::time_point at{};
  // Kept for the job: the game may refuse the help, and later presses must get past it.
  bool asked_help = false;
};

RepairPress last_repair_press;

// Whether the stage was done. RequestAction's answer does not say: it is false for repair requests it did send, and
// asking again sends them again. Only the speedup button can be too early to press.
bool DoRepairStage(FleetLocalViewController* panel, FleetPlayerData* fleet, RepairStage stage)
{
  // As the game's speedup button does: with RequestConfirmation the repair job opens the speedup popup, or finishes
  // a repair within the free time. A bare Speedup asks to pay the instant price in latinum instead.
  constexpr auto kSpeedup = static_cast<ActionBehaviour>(std::to_underlying(ActionBehaviour::Speedup)
                                                         | std::to_underlying(ActionBehaviour::RequestConfirmation));
  switch (stage) {
    case RepairStage::kStart:
      NavigationSectionManager::HideInteraction();
      panel->RequestAction(fleet, ActionType::Repair, 0, ActionBehaviour::Default);
      return true;
    case RepairStage::kAskHelp:
      panel->RequestAction(fleet, ActionType::Repair, 0, ActionBehaviour::AskHelp);
      return true;
    case RepairStage::kSpendSpeedups:
      if (!PressOneClickSpeedup())
        return false;
      spdlog::info("[Hotkeys] spending speedups on the repair of fleet {}", fleet->Id());
      return true;
    case RepairStage::kOpenSpeedups:
    case RepairStage::kFinish: {
      auto* fleets = FleetsManager::Instance();
      if (!fleets)
        return false;
      fleets->RequestAction(fleet, ActionType::Repair, 0, kSpeedup);
      return true;
    }
    case RepairStage::kNone:
      break;
  }
  return false;
}

// The server answers a repair of an undamaged ship with an error window.
bool CanStartRepair(FleetPlayerData* fleet, FleetState state)
{ return state == FleetState::Destroyed || (state == FleetState::Docked && fleet->IsDamaged()); }

void RepairFleet(FleetLocalViewController* panel, FleetPlayerData* fleet)
{
  const auto state     = fleet->CurrentState();
  const bool repairing = state == FleetState::Repairing;
  auto*      job       = repairing ? fleet->Job() : nullptr;
  const auto job_id    = job ? job->Id() : 0;
  const auto status    = repairing ? fleet->GetActionStatus(ActionType::Repair) : ActionStatus::Unknown;
  const bool same_job  = last_repair_press.fleet_id == fleet->Id() && last_repair_press.job_id == job_id;
  const bool asked     = same_job && last_repair_press.asked_help;

  // A repair whose job has yet to arrive can be neither helped nor sped up.
  if (repairing && !job)
    return;

  const auto stage = NextRepairStage({
      .can_start = CanStartRepair(fleet, state),
      .repairing = repairing,
      .free      = status == ActionStatus::InProgress_Free || status == ActionStatus::Complete,
      .help_open = status == ActionStatus::InProgress_AskForHelp && !asked,
      .popup     = job && SpeedupPopupJob() == job_id,
      .speedups  = Config::Get().control.repair_speedups,
  });
  const auto now   = RepairPress::Clock::now();
  // A start has no job to compare yet, or no longer has one.
  const bool same_repair = stage == RepairStage::kStart ? last_repair_press.fleet_id == fleet->Id() : same_job;
  const bool waiting     = same_repair && now - last_repair_press.at < RepairWait(last_repair_press.stage, stage);
  if (stage == RepairStage::kNone || waiting)
    return;

  const bool done = DoRepairStage(panel, fleet, stage);
  spdlog::trace("[Hotkeys] repair stage {} on fleet {} with status {}: {}", std::to_underlying(stage), fleet->Id(),
                std::to_underlying(status), done);
  if (done)
    last_repair_press = {.fleet_id   = fleet->Id(),
                         .job_id     = job_id,
                         .stage      = stage,
                         .at         = now,
                         .asked_help = asked || stage == RepairStage::kAskHelp};
}

// Acts on a shown pre-scan card. Returns true when the press was used, including when it was deferred to the next
// frame.
bool ActOnPreScan(PreScanTargetWidget* pre_scan, const FleetPress& pressed, FleetPlayerData* fleet,
                  ActionQueueManager* queue, const DeferredFleetPress* replay = nullptr)
{
  auto* buttons = pre_scan->scanEngageButtonsWidget();

  // A mining node's card sits on top of the pre-scan: scan it or start mining.
  if (auto* mine = unity::Newest<MiningObjectViewerWidget>(); TargetShown(mine, pressed)) {
    if (pressed.retry)
      return true;
    if (pressed.secondary && buttons) {
      buttons->OnScanButtonClicked();
      return true;
    }
    if (pressed.primary) {
      mine->MineClicked();
      return true;
    }
  }

  // The Add widget can arrive a frame after its card. Remember the queue press even while Add is missing.
  const bool wants_queue = pressed.queue && queue->IsQueueUnlocked();
  if (wants_queue && buttons) {
    const auto type = TargetHullType(buttons->Context());
    if (type == HullType::Any && !pressed.retry && !pressed.primary && !pressed.secondary) {
      DeferFleetPress(pressed, fleet, pre_scan, nullptr);
      return true;
    }
    auto* add_to_queue = pre_scan->addToQueueButtonWidget();
    if (type != HullType::ArmadaTarget && (type != HullType::Any || pressed.retry) && add_to_queue
        && add_to_queue->isActiveAndEnabled()) {
      if (auto* listener = add_to_queue->semaphoreButtonListener(); listener && !queue->IsQueueFull(fleet)) {
        if (auto* button = listener->button()) {
          button->Press();
          TargetViewers::HideFirst();
        }
      }
      return true;
    }
  }

  if (pressed.secondary && buttons) {
    buttons->OnScanButtonClicked();
    return true;
  }

  if (pressed.primary && buttons && buttons->enabled()) {
    auto*      context = buttons->Context();
    const auto type    = TargetHullType(context);
    // Re-evaluate the original shared press. A newly available Add must cancel this retry, not receive it.
    if (replay && !replay->retry.station_user.empty()
        && (type != HullType::Any || context != replay->target.Get()
            || FleetRetryForCard(true, true, pre_scan, context, replay->poi.Get<POI>()) != replay->retry
            || pre_scan->scanEngageButtonsWidget() != buttons || buttons->Context() != context))
      return true;
    // Let an unresolved queue press expire if Add was unavailable on the replay.
    if (pressed.retry && pressed.queue && type == HullType::Any)
      return true;
    // An armada target whose armada card is already open is joined from that card instead.
    const bool joins_from_card =
        type == HullType::ArmadaTarget && ArmadaViewerShown(unity::Newest<ArmadaObjectViewerWidget>());
    if (!joins_from_card && (type != HullType::Any || pressed.retry)) {
      if (type != HullType::ArmadaTarget) {
        buttons->OnEngageButtonClicked();
      } else if (auto* attack = pre_scan->armadaAttackButton(); attack && attack->isActiveAndEnabled()) {
        if (auto* button = attack->UnityButton())
          button->Press();
      } else {
        buttons->OnArmadaButtonClicked();
      }
      return true;
    }
    if (!pressed.retry && type == HullType::Any) {
      auto deferred  = pressed;
      deferred.queue = wants_queue;
      DeferFleetPress(deferred, fleet, pre_scan, context);
      return true;
    }
  }
  return false;
}

// Acts on whatever other viewer is open: a mining node, a system node, or an empty spot in space. Returns true
// when the press was used.
bool ActOnViewer(const FleetPress& pressed)
{
  if (auto* mine = unity::Newest<MiningObjectViewerWidget>(); TargetShown(mine, pressed)) {
    if (auto* buttons = mine->scanEngageButtonsWidget(); pressed.secondary && buttons) {
      if (!buttons->Context())
        return false;
      buttons->OnScanButtonClicked();
      return true;
    }
    if (pressed.primary) {
      mine->MineClicked();
      return true;
    }
    return false;
  }

  // A hidden system card can keep its context object after the selection in it has been cleared.
  auto* node    = unity::Newest<StarNodeObjectViewerWidget>();
  auto* context = node ? node->Context() : nullptr;
  if (context && (TargetShown(node, pressed)
                  || ((!pressed.primary || !Config::Get().control.primary_requires_visible_target)
                      && (context->Poi() || context->TreeNode())))) {
    if (pressed.secondary) {
      node->OnViewButtonActivation();
      return true;
    }
    if (pressed.primary) {
      node->InitiateWarp();
      return true;
    }
    return false;
  }

  auto* navigation = unity::Newest<NavigationInteractionUIViewController>();
  if (!navigation || !pressed.primary)
    return false;

  auto* armada = unity::Newest<ArmadaObjectViewerWidget>();
  if (!ArmadaViewerShown(armada)) {
    if (Config::Get().control.primary_requires_visible_target && !navigation->IsSetCourseVisible())
      return false;
    navigation->OnSetCourseButtonClick();
    return true;
  }
  if (auto* join = armada->joinContext(); join && join->Interactable()) {
    armada->ValidateThenJoinArmada();
    return true;
  }
  return false;
}

bool FleetHasQueuedActions(ActionQueueManager* manager, FleetPlayerData* fleet)
{
  if (!manager || !fleet)
    return false;
  // Zero is a valid dock. A missing index binding must not be treated as dock zero.
  static const bool has_index = FleetPlayerData::Class::HasProperty<"Index", int32_t>();
  if (!has_index)
    return false;
  const auto id = fleet->Id();
  if (id <= 0)
    return false;

  // The dock can be rebound while its native queue is stale. Require the selected fleet's ownership.
  auto* queue   = il2cpp::At(manager->battleQueue(), fleet->Index());
  auto* actions = queue && queue->PlayerFleetId() == id ? queue->actionQueue() : nullptr;
  return actions && actions->Count() > 0;
}

void ActOnSelectedFleet(FleetPress pressed, const DeferredFleetPress* replay = nullptr)
{
  auto* panel = FleetBarViewController::NewestPanel();
  auto* fleet = panel ? panel->fleet() : nullptr;
  auto* queue = fleet ? ActionQueueManager::Instance() : nullptr;
  // Only block Primary. The same press can still add a target or cancel warp.
  if (pressed.primary && Config::Get().control.primary_protects_queue && FleetHasQueuedActions(queue, fleet))
    pressed.primary = false;
  if (awaiting_orbit_target && (pressed.primary || pressed.secondary || pressed.queue)) {
    auto* sections = Hub::Sections();
    auto* ui       = unity::Newest<NavigationInteractionUIViewController>();
    auto* loader   = ui ? ui->objectViewerLoadAndShow() : nullptr;
    if (sections && !sections->IsSectionChangeInProgress()
        && ((loader && loader->activeViewer()) || (ui && ui->IsSetCourseVisible()))) {
      awaiting_orbit_target = false;
    } else {
      pressed.primary = pressed.secondary = pressed.queue = false;
    }
  }
  if (!pressed.retry && pressed.primary && JoinWaveDefense())
    return;
  if (!fleet || !queue || !pressed.Any())
    return;

  if (replay) {
    const auto frame = unity::Time::frameCount();
    if (frame != static_cast<int64_t>(replay->frame) + 1 || replay->fleet.Get() != fleet
        || fleet->Id() != replay->fleet_id)
      return;
    PreScanTargetWidget* pre_scan = nullptr;
    for (auto* candidate : unity::Instances<PreScanTargetWidget>()) {
      if (TargetShown(candidate, pressed)) {
        // An overlap leaves no unambiguous card to retry on.
        if (candidate != replay->viewer.Get() || pre_scan)
          return;
        pre_scan = candidate;
      }
    }
    if (!pre_scan)
      return;
    if (pressed.primary) {
      auto* buttons   = pre_scan->scanEngageButtonsWidget();
      auto* target    = buttons ? buttons->Context() : nullptr;
      pressed.primary = target && replay->target.Get() == target && target->TargetID() == replay->retry.target_id;
    }
    if (pressed.queue) {
      auto* poi = ViewerPoi(pre_scan);
      // Losing the queue target must not turn a shared press into Engage.
      if (!poi || replay->poi.Get() != poi || poi->ID() != replay->retry.poi_id)
        return;
    }
    if (pressed.Any())
      ActOnPreScan(pre_scan, pressed, fleet, queue, replay);
    return;
  }

  if (pressed.queue_clear) {
    queue->ClearQueue(fleet);
    return;
  }
  const auto state = fleet->CurrentState();
  if (pressed.recall_cancel && (state == FleetState::WarpCharging || state == FleetState::Warping)) {
    panel->CancelButtonClicked();
    return;
  }

  for (auto* pre_scan : unity::Instances<PreScanTargetWidget>())
    if (TargetShown(pre_scan, pressed) && ActOnPreScan(pre_scan, pressed, fleet, queue))
      return;

  if (ActOnViewer(pressed))
    return;

  static constexpr std::array kRecallable{FleetState::IdleInSpace, FleetState::Impulsing, FleetState::Mining,
                                          FleetState::Capturing};
  if (pressed.recall && RequestFleetAction(panel, fleet, ActionType::Recall, kRecallable))
    return;
  if (pressed.repair)
    RepairFleet(panel, fleet);
}

void ViewSelectedFleet(FleetPlayerData* fleet)
{
  NavigationSectionManager::HideInteraction();
  if (auto* fleets = FleetsManager::Instance())
    fleets->RequestViewFleet(fleet, true);
}

// --- Target cargo ---

// Frames left in which to show the cargo of a pre-scanned target. The rewards widget can appear a few frames
// after the pre-scan itself, so a request keeps trying for a while.
int show_cargo_frames = 0;

// The cargo panel of a pre-scan card that is showing, or null.
VisibilityController* ShownTargetCargo(PreScanTargetWidget* pre_scan, int64_t expected_fleet = 0)
{
  auto* rewards = pre_scan->rewardsButtonWidget();
  if (expected_fleet > 0) {
    auto* context = rewards ? rewards->Context() : nullptr;
    auto* target  = context ? context->TargetFleetDeployedData() : nullptr;
    if (!target || target->Id() != expected_fleet)
      return nullptr;
  }
  auto* cargo = rewards ? rewards->rewardsController() : nullptr;
  return cargo && ControllerShown(pre_scan->visibilityController()) ? cargo : nullptr;
}

// --- Occupied mining-node inspection ---

occupied_node::Cycle occupied_cycle;
using InspectionPhase = occupied_node::Cycle::Phase;
occupied_node::AutoOpen occupied_auto_open;
bool                    InspectOccupiedNode();

std::optional<occupied_node::Address> InspectionAddress(NodeAddress* address)
{
  // Zero is a valid galaxy/instance. A missing property must not impersonate either.
  if (!address || !NodeAddress::Class::HasProperty<"Galaxy", int64_t>()
      || !NodeAddress::Class::HasProperty<"Instance", int32_t>())
    return std::nullopt;
  occupied_node::Address value{address->Galaxy(), address->System(), address->Instance()};
  return value.system > 0 ? std::optional(value) : std::nullopt;
}

NavigationManager* InspectionNavigation()
{
  if (Hub::CurrentSection() != SectionID::Navigation_System)
    return nullptr;
  auto* section = NavigationSectionManager::Instance();
  return section ? section->NavigationManager() : nullptr;
}

FleetDeployedData* InspectionFleet(ScanEngageButtonsWidget* buttons)
{
  auto* context = buttons ? buttons->Context() : nullptr;
  return context ? context->TargetFleetDeployedData() : nullptr;
}

struct InspectionSelection {
  MiningObjectViewerWidget* mine = nullptr;
  PreScanTargetWidget*      ship = nullptr;
  int64_t                   poi = 0, fleet = 0;
};

InspectionSelection SelectedInspectionTarget()
{
  for (auto* mine : unity::Instances<MiningObjectViewerWidget>())
    if (ControllerShown(mine->visibilityController())) {
      auto* poi = ViewerPoi(mine);
      return {mine, nullptr, poi ? poi->ID() : 0, 0};
    }
  for (auto* ship : unity::Instances<PreScanTargetWidget>())
    if (ControllerShown(ship->visibilityController())) {
      auto* poi   = ViewerPoi(ship);
      auto* fleet = InspectionFleet(ship->scanEngageButtonsWidget());
      return {nullptr, ship, poi ? poi->ID() : 0, fleet ? fleet->Id() : 0};
    }
  return {};
}

// --- Occupied node mining data on the occupant's card ---

// The node's slot, as its mining card showed it when the inspection began. Identities only, never the pooled card.
int64_t occupied_mining_node = 0, occupied_mining_slot = 0;
// The resource name last localized, so a refresh does not localize it again.
int64_t     occupied_resource_id = 0;
std::string occupied_resource_name;
// When the line is next rebuilt; the game updates the slot about once a second.
occupied_node::Cycle::Clock::time_point occupied_mining_refresh{};

// The rewards label this file set, so it is only cleared while it still reads that.
struct MiningInfoLabel {
  il2cpp::GcHandle handle;
  std::string      text;

  TextLocalizer* Get() const
  { return handle.Get<TextLocalizer>(); }

  void Clear()
  {
    auto*      label    = Get();
    const auto previous = std::exchange(text, {});
    handle.Reset();
    if (unity::Alive(label) && label->textOverride() && il2cpp::ToUtf8(label->CurrentText()) == previous)
      label->ClearTextOverride();
  }

  void Apply(TextLocalizer* label, const std::string& desired)
  {
    if (Get() != label) {
      Clear();
      // Don't take ownership from an existing text override.
      if (label->textOverride())
        return;
      handle = il2cpp::GcHandle::Weak(label);
    }
    const auto current = il2cpp::ToUtf8(label->CurrentText());
    if (!text.empty() && label->textOverride() && current != text) {
      Clear();
      return;
    }
    if (text == desired && label->textOverride() && current == desired)
      return;
    label->OverrideLocalizedText(il2cpp::NewString(desired));
    text = desired;
  }
};
// Never destroyed: freeing a GC handle in a static destructor can run after the runtime has shut down.
auto& mining_info_label = *new MiningInfoLabel;

void RememberOccupiedSlot(MiningSlotData* slot)
{
  auto* data              = slot ? slot->SlotData() : nullptr;
  occupied_mining_slot    = slot ? slot->ID() : 0;
  occupied_mining_node    = data ? data->ParentID() : 0;
  occupied_mining_refresh = {};
}

// The occupied slot from the client's mining cache, found by the slot the card showed or by the occupying fleet.
MiningSlotData* OccupiedMiningSlot()
{
  auto* manager = MiningManager::Existing();
  if (!manager)
    return nullptr;
  for (const int64_t node_id : {occupied_mining_node, occupied_cycle.node}) {
    auto* node  = node_id > 0 ? manager->GetCachedNodeData(node_id) : nullptr;
    auto* slots = node ? node->MiningSlots() : nullptr;
    if (!slots)
      continue;
    for (auto* slot : il2cpp::Items(slots)) {
      if (!slot)
        continue;
      if (occupied_mining_slot > 0 && slot->ID() == occupied_mining_slot)
        return slot;
      auto* fleet = slot->DockedFleet();
      if (fleet && fleet->Id() == occupied_cycle.occupant)
        return slot;
    }
  }
  return nullptr;
}

// The resource's name in the player's language, or its internal name when no translation is found.
std::string MiningResourceName(ResourceData* resource)
{
  auto*         spec = resource->Spec();
  auto*         refs = spec ? spec->idRefs() : nullptr;
  const int64_t ids[]{refs ? refs->locaId() : 0, resource->ID()};
  for (const int64_t id : ids) {
    if (id <= 0)
      continue;
    const auto identifier = "resource_name_" + std::to_string(id);
    for (const char* category : {"materials", "resources", "resource"}) {
      auto* context = il2cpp::New<LocaleTextContext>(il2cpp::NewString(identifier), il2cpp::NewString(category));
      auto  name    = context ? il2cpp::ToUtf8(Localizer::Localise(context)) : std::string();
      // An unknown identifier localizes to itself.
      if (!name.empty() && name != identifier)
        return name;
    }
  }
  auto* name = spec ? spec->name() : nullptr;
  return name ? il2cpp::ToUtf8(name) : std::string();
}

// --- Station raid estimates ---

// Session-only override. Resolve the real highest-capacity ship before substituting the hold.
int64_t raid_session_capacity = 0;

struct RaidShip {
  int dock = 0;
  int64_t hull_id = 0, game_cargo = 0;
  int64_t cargo = 0;
  std::string name;
  std::optional<double> rate;
  std::string key;
  bool reaver = false;
  raid::ArchiveNodes nodes;
  bool archive_fallback = false;
  std::array<std::optional<double>, 6> automatic{};
  bool refit_fallback = false;
  std::optional<double> final_override;
  double total_bonus = 0;
  bool manual = false;
  bool interpolated = false;
  bool selected = false;
};

struct RaidLoadout {
  RaidShip ordinary;
  std::vector<RaidShip> amalgams;
  std::vector<RaidShip> reavers;
};

// Match only account-wide effects with the same modifier as the Orion raid ability.
std::optional<double> DetectRefit(int64_t hull)
{
  auto* manager = ForbiddenTechManager::Instance();
  auto* fleets = manager ? manager->FleetService() : nullptr;
  auto* inventory = fleets ? raid_game::SkinInventory(fleets) : nullptr;
  auto* skins = inventory ? inventory->OwnedSkins() : nullptr;
  if (!skins || skins->Count() <= 0 || !hull)
    return {};
  bool unresolved = false;
  for (auto* item : *skins) {
    auto* skin = raid_game::ShipSkin(fleets, item);
    if (!skin) {
      unresolved = true;
      continue;
    }
    const auto id = skin->HullId();
    if (id && id != hull)
      continue;
    const auto name = NormalizeShipName(skin->Name());
    if (raid::AssimilatedAmalgam(name, id, hull))
      return raid::kAssimilatedRefit;
    if (id == hull || !id)
      unresolved = true;
  }
  return unresolved ? std::nullopt : std::optional{0.0};
}

// Walk immutable project definitions once per session, in small batches on the Unity thread.
// Retain numeric IDs only after discovery. Ownership is re-read from the player, never cached.
struct RefitLookup {
  il2cpp::GcHandle specs, trees, projects;
  int32_t tree = 0, index = 0, tree_count = 0, project_count = 0;
  int64_t hull = 0;
  bool finished = false;
  raid::RefitProject match;
};
RefitLookup refit_lookup;

void BeginRefitLookup(int64_t hull)
{
  auto& scan = refit_lookup;
  if (!hull || scan.finished || scan.trees)
    return;
  auto* manager = ForbiddenTechManager::Instance();
  auto* fleets = manager ? manager->FleetService() : nullptr;
  auto* specs = fleets ? raid_game::ResearchSpecs(fleets) : nullptr;
  auto* trees = specs ? raid_game::ResearchTrees(specs) : nullptr;
  if (!trees || trees->Count() <= 0)
    return;
  scan.specs = il2cpp::GcHandle::Strong(specs);
  scan.trees = il2cpp::GcHandle::Strong(trees);
  scan.tree_count = trees->Count();
  scan.hull = hull;
}

void CheckRefitProject(SpecService* specs, int64_t id)
{
  auto* spec = raid_game::ResearchSpec(specs, id);
  if (!spec)
    return;
  for (auto effect : il2cpp::Items(spec->Effects())) {
    if (!std::ranges::contains(raid::kThirtyEffects, effect))
      continue;
    auto& scan = refit_lookup;
    bool reward = false;
    for (auto* level : il2cpp::Items(spec->Levels())) {
      for (auto* item : il2cpp::Items(level ? level->Rewards() : nullptr)) {
        auto* skin = raid_game::CosmeticReward(specs, item);
        if (skin && (skin->HullId() == scan.hull
                     || raid::AssimilatedAmalgam(NormalizeShipName(skin->Name()), skin->HullId(), scan.hull)))
          reward = true;
      }
    }
    auto* manager = raid_game::ResearchManager::FromHub();
    auto* project = manager ? manager->Project(id) : nullptr;
    const auto title = project ? NormalizeShipName(project->Title()) : std::string{};
    const bool named = raid::AssimilatedAmalgam(title, 0, scan.hull);
    scan.match.Consider(id, effect, reward || named);
    spdlog::info("[RaidCalculator] refit project={} effect={} reward={} named={} title={}",
                 id, effect, reward, named, title);
  }
}

void RefitLookupFrame()
{
  auto& scan = refit_lookup;
  if (!scan.trees)
    return;
  auto* trees = scan.trees.Get<il2cpp::List<raid_game::RefitTree*>>();
  auto* specs = scan.specs.Get<SpecService>();
  const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(750);
  for (int step = 0; step < 64 && std::chrono::steady_clock::now() < until; ++step) {
    if (scan.index < scan.project_count) {
      auto* projects = scan.projects.Get<il2cpp::List<int64_t>>();
      CheckRefitProject(specs, (*projects)[scan.index++]);
    } else if (scan.tree < scan.tree_count) {
      auto* tree = (*trees)[scan.tree++];
      auto* projects = tree ? tree->Projects() : nullptr;
      scan.projects = il2cpp::GcHandle::Strong(projects);
      scan.project_count = projects ? projects->Count() : 0;
      scan.index = 0;
    } else {
      scan.finished = true;
      scan.projects.Reset();
      scan.trees.Reset();
      scan.specs.Reset();
      spdlog::info("[RaidCalculator] refit lookup trees={} project={} effect={} ambiguous={}",
                   scan.tree_count, scan.match.project, scan.match.effect, scan.match.ambiguous);
      return;
    }
  }
}

void ReadAccountBonuses(RaidShip& ship)
{
  const auto& scan = refit_lookup;
  const auto& nodes = ship.nodes;
  std::optional<double> refit;
  int64_t effect = 0;
  if (scan.finished && scan.hull == ship.hull_id && scan.match.Known()) {
    auto* manager = raid_game::ResearchManager::FromHub();
    auto* project = manager ? manager->Project(scan.match.project) : nullptr;
    if (auto level = project ? project->Researched(scan.match.project) : std::nullopt) {
      refit = *level > 0 ? raid::kAssimilatedRefit : 0.0;
      effect = scan.match.effect;
      spdlog::info("[RaidCalculator] refit research project={} level={}", scan.match.project, *level);
    }
  }
  if (!refit)
    refit = DetectRefit(ship.hull_id);
  ship.refit_fallback = !refit || (!effect && *refit == 0 && nodes.BothThirties());
  ship.automatic[5] = !effect && nodes.BothThirties() ? std::optional{raid::kAssimilatedRefit} : refit;
  const auto archives = nodes.Total(ship.automatic[5], ship.automatic[2], effect);
  ship.archive_fallback = !archives;
  ship.automatic[4] = archives.value_or(Config::Get().ui.raid_archives_percent / 100.0);
  spdlog::info("[RaidCalculator] dock={} Refit={} fallback={} research={} Archives={} fallback={}",
               ship.dock, ship.automatic[5].value_or(-1), ship.refit_fallback, effect != 0,
               *ship.automatic[4], ship.archive_fallback);
}

raid::ArchiveNodes DetectArchives(int64_t sloan_id, int64_t betor_id)
{
  auto* manager = ForbiddenTechManager::Instance();
  auto* fleets = manager ? manager->FleetService() : nullptr;
  auto* reference = fleets ? raid_game::CombatScavengerSpec(fleets) : nullptr;
  const auto code = reference ? reference->ModifierCode() : 0;
  auto* service = code ? raid_game::UserBuffService(fleets) : nullptr;
  auto* effects = service ? service->UserBuffs() : nullptr;
  if (!effects) {
    spdlog::info("[RaidCalculator] Archives unavailable, reference code={}", code);
    return {};
  }
  // Modifier 77 is shared by multiple ship abilities. Require Amalgam-specific evidence.
  std::vector<int64_t> expected;
  for (const auto condition : il2cpp::Items(reference->Conditions()))
    expected.push_back(condition);
  raid::ArchiveNodes nodes;
  for (auto* effect : *effects) {
    auto* spec = effect ? raid_game::Spec(effect) : nullptr;
    if (spec && spec->ModifierCode() == code) {
      bool specifies_hull = false, amalgam = false;
      for (auto* hull : il2cpp::Items(spec->Hulls())) {
        if (!hull)
          continue;
        specifies_hull = true;
        amalgam |= hull->id() == 1492898704;
      }
      const auto art = NormalizeShipName(spec->ArtName());
      const bool named = art.contains("AMALGAM") || art.contains("COMBAT SCAVENGER");
      const bool conditions = !expected.empty() && std::ranges::equal(expected, il2cpp::Items(spec->Conditions()));
      const bool eligible = specifies_hull ? amalgam : named || conditions;
      if (eligible && effect->Id() != betor_id && effect->Id() != 3403048050LL)
        nodes.Observe(effect->Id(), effect->Value());
      spdlog::info("[RaidCalculator] Archives candidate={} value={} hull={} conditions={} art={} eligible={}",
                   effect->Id(), effect->Value(), amalgam, conditions, art, eligible);
    }
  }
  spdlog::info("[RaidCalculator] Archives code={} first={} thirties={} fifties={} SloanId={}",
               code, nodes.first, nodes.thirties[0] + nodes.thirties[1], nodes.fifties[0] + nodes.fifties[1], sloan_id);
  return nodes;
}

std::optional<double> SloanRaidBoost(int64_t& effect_id)
{
  auto* commanders = raid_game::CommanderManager::Instance();
  auto* slots = commanders ? commanders->Slots() : nullptr;
  if (!slots) {
    spdlog::info("[RaidCalculator] Sloan commander slots unavailable");
    return {};
  }
  bool assigned = false;
  for (auto* slot : *slots)
    assigned |= raid_game::Holds(slot, raid::kSloan);
  if (!assigned) {
    spdlog::info("[RaidCalculator] Sloan unassigned");
    return 0;
  }

  auto* manager = raid_game::ResearchManager::FromHub();
  auto* skill = manager ? manager->Project(raid::kCombatScavengerSkill) : nullptr;
  if (!skill) {
    spdlog::info("[RaidCalculator] Sloan assigned, research manager={} skill unavailable", manager != nullptr);
    return {};
  }
  const int level = skill->Level();
  if (level <= 0) {
    spdlog::info("[RaidCalculator] Sloan assigned, Combat Scavenger level={}", level);
    return 0;
  }
  auto* slot = manager->Slot(skill);
  const bool by_group = !slot;
  if (by_group) {
    const auto group = skill->GroupId();
    auto* slot_manager = group ? raid_game::SlotManager::Instance() : nullptr;
    if (slot_manager)
      slot = slot_manager->CommanderSkill(group, raid::kSloan);
  }
  if (!slot) {
    spdlog::info("[RaidCalculator] Sloan level={} skill slot unavailable, group={}", level, skill->GroupId());
    return {};
  }
  const bool active = raid_game::Holds(slot, raid::kCombatScavengerSkill);
  spdlog::info("[RaidCalculator] Sloan assigned, Combat Scavenger level={} selected={} by_group={}",
               level, active, by_group);
  if (!active)
    return 0;
  for (auto* buff : il2cpp::Items(skill->Buffs())) {
    if (buff) {
      effect_id = buff->Id();
      const auto boost = raid::RankedBoost(buff->Value(), buff->MaxValue(), 0.5, 0);
      if (boost > 0)
        return boost;
    }
  }
  return raid::Sloan(level);
}

void ReadRaidAbility(FleetPlayerData* fleet, RaidShip& ship, bool reaver, std::optional<double> sloan,
                     int64_t sloan_id)
{
  ship.final_override = raid::Override(Config::Get().ui.raid_percent_by_dock, ship.dock);
  ship.reaver = reaver;
  auto* model = fleet->Ship();
  ship.key = model && model->Id() ? std::to_string(model->Id()) : fmt::format("dock{}-{}", ship.dock, fleet->HullId());
  for (auto* bonus : il2cpp::Items(model ? model->ShipBonuses() : nullptr)) {
    if (!bonus)
      continue;
    // The Amalgam's ranked ability reports MaxValue=0. Match the actual ability IDs from the client.
    if (!raid::IsRaidAbility(reaver, bonus->Id()))
      continue;
    const auto value = bonus->Value();
    if (value > 0 && value <= 0.001001)
      ship.rate = value;
    break;
  }
  if (!ship.rate) {
    if (reaver) {
      ship.rate = raid::ReaverRate(fleet->RaidTier());
    } else {
      const auto level = std::clamp<int64_t>(fleet->Level(), 1, 45);
      ship.interpolated = level > 1 && level < 45;
      ship.rate = (10.0 + 90.0 * (level - 1) / 44.0) / 100000.0;
    }
  }
  raid::Boosts boosts;
  int64_t betor_id = 0;
  if (!reaver) {
    boosts.sloan = sloan.value_or(0);

    for (auto* officer : raid_game::Bridge(fleet)) {
      if (!officer || officer->Id() != raid::kBetor)
        continue;
      auto* ability = raid_game::OfficerAbility(officer);
      betor_id = ability ? ability->Id() : 0;
      const auto rank = raid_game::Rank(officer);
      boosts.betor = ability ? raid::RankedBoost(ability->Value(), ability->MaxValue(), 0.5, raid::Betor(rank))
                             : raid::Betor(rank);
      spdlog::info("[RaidCalculator] dock={} B'Etor rank={} value={} max={}", ship.dock, rank,
                   ability ? ability->Value() : 0, ability ? ability->MaxValue() : 0);
      break;
    }
  }

  auto* manager = model ? ForbiddenTechManager::Instance() : nullptr;
  auto* slots = manager ? manager->ActiveShipTechSlots(model->Id()) : nullptr;
  for (auto* slot : il2cpp::Items(slots)) {
    if (!slot || slot->SlotSpecId() != (reaver ? EntitySlot::kChaosTechSlot : EntitySlot::kForbiddenTechSlot))
      continue;
    auto* tech = manager->EquippedTech(slot);
    auto* spec = tech ? tech->ForbiddenTechSpec() : nullptr;
    if (!spec || spec->Id() != (reaver ? raid::kTranslocator : raid::kOrion))
      continue;
    const auto level = raid_game::Level(tech);
    const auto tier = raid_game::Tier(tech);
    double boost = reaver ? raid::Translocator(level) : raid::Orion(tier, level);
    // Filter out the other effects on the same item, especially ordinary cargo.
    for (auto* effect : il2cpp::Items(raid_game::ActiveEffects(tech))) {
      if (!effect)
        continue;
      const double current = effect->Value(), maximum = effect->MaxValue();
      spdlog::info("[RaidCalculator] dock={} tech={} L{} T{} buff={} value={} max={}", ship.dock,
                   spec->Id(), level, tier, effect->Id(), current, maximum);
      const auto live = raid::RankedBoost(current, maximum, reaver ? 0.5 : 1.5, 0);
      if (live > 0 && (reaver || tier >= 8))
        boost = live;
    }
    (reaver ? boosts.ct : boosts.ft) = boost;
  }
  ship.automatic[0] = ship.rate;
  if (slots)
    ship.automatic[1] = reaver ? boosts.ct : boosts.ft;
  if (!reaver) {
    ship.automatic[2] = sloan;
    ship.automatic[3] = boosts.betor;
    ship.nodes = DetectArchives(sloan_id, betor_id);
    BeginRefitLookup(ship.hull_id);
    ReadAccountBonuses(ship);
  }
}

RaidLoadout RaidFleets()
{
  RaidLoadout ships;
  auto* manager = FleetsManager::Instance();
  if (!manager || !manager->HasFleetService())
    return ships;
  auto* selected = manager->GetSelectedFleetData();
  int64_t sloan_id = 0;
  const auto sloan = SloanRaidBoost(sloan_id);
  // Same ten indexed slots as fleet sync. Re-read the current crew-adjusted hold every time.
  for (int i = 0; i < 10; ++i) {
    auto* fleet = manager->GetFleetPlayerData(i);
    if (!fleet || !fleet->HasShip())
      continue;
    auto* hold = fleet->CargoHoldData();
    auto* progress = hold ? hold->CurrentCargo() : nullptr;
    const double capacity = progress ? progress->MaxValue() : 0;
    RaidShip ship;
    ship.dock = i + 1;
    ship.selected = selected && selected->Index() == fleet->Index();
    ship.name = fleet->DisplayName();
    auto* hull = fleet->Hull();
    const auto key = NormalizeShipName(ship.name + " " + (hull ? il2cpp::ToUtf8(hull->name()) : ""));
    const bool sigma = fleet->SigmaCargo();
    spdlog::info("[RaidCalculator] dock={} hull={} selected={} cargo={} sigma={}", ship.dock, key,
                 ship.selected, capacity, sigma);
    if (!(capacity >= 1 && capacity < 0x1p63))
      continue;
    ship.hull_id = fleet->HullId();
    ship.cargo = ship.game_cargo = static_cast<int64_t>(capacity);
    const bool reaver = sigma || key.contains("REAVER") || fleet->HullId() == 1227320105;
    if (reaver || key.contains("AMALGAM") || fleet->HullId() == 1492898704) {
      ReadRaidAbility(fleet, ship, reaver, sloan, sloan_id);
      auto& group = reaver ? ships.reavers : ships.amalgams;
      group.push_back(std::move(ship));
    } else if (ship.cargo > ships.ordinary.cargo) {
      ships.ordinary = std::move(ship);
    }
  }
  if (ships.ordinary.dock && raid_session_capacity)
    ships.ordinary.cargo = raid_session_capacity;
  return ships;
}

constexpr std::array<std::string_view, 6> raid_labels{"Base", "FT", "Sloan", "B'Etor", "Archives", "Refit"};
constexpr std::array<std::string_view, 2> sigma_labels{"Base", "CT"};

std::span<const std::string_view> RaidLabels(bool reaver)
{
  if (reaver)
    return sigma_labels;
  return raid_labels;
}

std::string RaidKey(const RaidShip& ship, size_t index)
{ return raid::ManualKey(ship.key, index == 0 ? "base" : RaidLabels(ship.reaver)[index]); }

bool SetRaidRate(RaidShip& ship, const raid::Edits& edits)
{
  auto rates = ship.automatic;
  ship.manual = false;
  ship.total_bonus = 0;
  for (size_t i = 0; i < RaidLabels(ship.reaver).size(); ++i) {
    auto entry = edits.find(RaidKey(ship, i));
    if (entry == edits.end() || entry->second.empty())
      continue;
    rates[i] = raid::Percent(entry->second, i == 0);
    if (!rates[i])
      return false;
    ship.manual = true;
  }
  if (!ship.manual && ship.final_override) {
    ship.rate = ship.final_override;
    if (rates[0].value_or(0) > 0)
      ship.total_bonus = *ship.rate / *rates[0] - 1;
    ship.manual = true;
    return true;
  }
  raid::Boosts boosts;
  if (ship.reaver) {
    boosts.ct = rates[1].value_or(0);
  } else {
    boosts.ft = rates[1].value_or(0);
    boosts.sloan = rates[2].value_or(0);
    boosts.betor = rates[3].value_or(0);
    boosts.archives = rates[4].value_or(0);
    boosts.refit = rates[5].value_or(0);
  }
  ship.total_bonus = boosts.Effective(1.0, ship.reaver) - 1.0;
  ship.rate = rates[0];
  if (ship.rate)
    ship.rate = boosts.Effective(*ship.rate, ship.reaver);
  return !ship.rate || *ship.rate <= 1;
}

struct RaidSection {
  int64_t amount = 0;
  bool reaver = false;
  RaidShip ship, normal;
};

std::string RaidAmount(int64_t amount)
{
  constexpr std::array suffix{"", "K", "M", "B", "T", "Q"};
  double value = static_cast<double>(amount);
  size_t unit = 0;
  while (value >= 999.995 && unit + 1 < suffix.size()) {
    value /= 1000;
    ++unit;
  }
  return unit ? fmt::format("{:.2f}{}", value, suffix[unit]) : std::to_string(amount);
}

std::string RaidSummary(const RaidSection& section, bool compact = false, bool overview = false)
{
  const auto& ship = section.ship;
  const auto& normal = section.normal;
  const auto name = section.reaver ? std::string_view{"Sigma"} : Translate("Regular");
  auto plan = ship.rate ? raid::Calculate(section.amount, ship.cargo, *ship.rate, normal.cargo)
                        : std::optional<raid::Plan>{};
  if (!ship.rate && normal.cargo)
    plan = raid::Plan{0, raid::Trips(section.amount, normal.cargo), std::min(section.amount, normal.cargo)};
  if (!plan)
    return overview ? std::string(Translate("No eligible ship in dock."))
                    : fmt::format("{}   {}\n{}", name, RaidAmount(section.amount), Translate("No eligible ship in dock."));

  auto text = fmt::format("{}   {}   /   {}",
                          name, RaidAmount(section.amount),
                          Translate("{{count}} hits", {{"count", std::to_string(plan->Total())}}));
  if (!compact && ship.rate)
    text += fmt::format("   /   {:.6g}% {}", *ship.rate * 100,
                        ship.manual ? Translate("manual") : ship.interpolated ? Translate("approx.") : Translate("estimated"));
  text += fmt::format("{}{}  ~{}", compact ? "\n" : "     ", Translate("Next"), RaidAmount(plan->next));
  if (overview)
    text = fmt::format("{}     /     {}  ~{}",
                       Translate("{{count}} hits", {{"count", std::to_string(plan->Total())}}),
                       Translate("Next hit"), RaidAmount(plan->next));
  text += "\n";
  if (plan->special)
    text += fmt::format("#{} {} x{}", ship.dock, ship.name, plan->special);
  if (plan->ordinary) {
    if (plan->special)
      text += compact ? "  >  " : "    >    ";
    else if (ship.rate)
      text += std::string(Translate("Switch now")) + "  ";
    text += fmt::format("#{} {} x{}", normal.dock, compact && plan->special ? "" : normal.name, plan->ordinary);
  }
  return text;
}

RaidSection PickRaidSection(int64_t amount, std::vector<RaidShip>& ships, const RaidShip& normal, bool reaver,
                            const raid::Edits& edits)
{
  const RaidShip* best = nullptr;
  raid::Plan plan;
  for (auto& ship : ships) {
    if (!SetRaidRate(ship, edits) || !ship.rate)
      continue;
    const auto result = raid::Calculate(amount, ship.cargo, *ship.rate, normal.cargo);
    if (result && (ship.selected || !best || result->Total() < plan.Total())) {
      best = &ship;
      plan = *result;
    }
    if (ship.selected)
      break;
  }
  if (!best && !ships.empty())
    best = &ships.front();
  return {amount, reaver, best ? *best : RaidShip{}, normal};
}

struct RaidPreview {
  std::string owner, name;
  il2cpp::GcHandle target;
  raid::Edits edits;
  std::vector<RaidSection> sections;
  il2cpp::GcHandle status, capacity_input, overview, setup, font;
  float overview_height = 0, setup_height = 0;
  bool editing = false;
  bool research_checked = false;
  std::array<il2cpp::GcHandle, 2> account_values;
  struct Card {
    il2cpp::GcHandle bonus, plan, cargo;
  };
  std::vector<Card> cards;
  int64_t capacity = raid_session_capacity;
  std::string capacity_text;
  std::vector<il2cpp::GcHandle> summaries;
  struct Box {
    std::string key, last;
    il2cpp::GcHandle input;
  };
  std::vector<Box> fields;
};

BattleTargetData* RaidStation()
{
  for (auto* viewer : unity::Instances<PreScanTargetWidget>()) {
    if (!unity::ActiveAndEnabled(viewer))
      continue;
    auto* target = viewer->battleTargetData();
    auto* context = viewer->Context();
    if (!target || !target->IsValid() || !target->IsStarbase()
        || !StationSelected(viewer, target, context, ViewerPoi(viewer)))
      continue;
    const auto own = target->TryIsOwnStation();
    if (own && !own.value && !target->TargetUserID().empty() && target->TargetUserID() == context->UserId()) {
      return target;
    }
  }
  return nullptr;
}

std::string RaidBalances(BattleTargetData* station, int64_t& regular, int64_t& sigma)
{
  auto* rewards = station->RewardsReady() ? station->RaidRewards() : nullptr;
  if (!rewards || rewards->Count() <= 0)
    return std::string(Translate("Scan the station and try again."));
  bool recognized = false;
  for (auto* item : *rewards) {
    if (!item)
      continue;
    auto* spec = item->Spec();
    const auto key = NormalizeShipName(MiningResourceName(item) + " " +
        (spec ? il2cpp::ToUtf8(spec->resourceId()) + " " + il2cpp::ToUtf8(spec->name()) : ""));
    const auto amount = item->Amount();
    if (!key.contains("PARSTEEL") && !key.contains("PARSTAHL") && !key.contains("TRITANIUM")
        && !key.contains("DILITHIUM"))
      continue;
    recognized = true;
    const auto id = item->ID();
    const bool is_sigma = id == 4275314946LL || id == 733419347 || id == 1734940706
                          || key.contains("SIGMA") || key.contains("Σ");
    auto& balance = is_sigma ? sigma : regular;
    if (amount < 0 || amount > INT64_MAX - balance)
      return std::string(Translate("Invalid resource amount."));
    balance += amount;
  }
  if (!recognized)
    return std::string(Translate("No recognized raid resources."));
  return {};
}

std::string RaidEstimate(RaidPreview& preview)
{
  auto* station = RaidStation();
  if (!station)
    return std::string(Translate("Select another player's station."));
  int64_t regular = 0, sigma = 0;
  preview.owner = station->TargetUserID();
  auto error = RaidBalances(station, regular, sigma);
  if (!error.empty())
    return error;
  preview.target = il2cpp::GcHandle::Weak(station);
  if (auto* user = station->RaidTargetUser())
    preview.name = il2cpp::ToUtf8(user->name());
  auto fleets = RaidFleets();
  if (regular)
    preview.sections.push_back(PickRaidSection(regular, fleets.amalgams, fleets.ordinary, false, preview.edits));
  if (sigma)
    preview.sections.push_back(PickRaidSection(sigma, fleets.reavers, {}, true, preview.edits));
  std::string text;
  for (const auto& section : preview.sections) {
    if (!text.empty())
      text += "\n\n";
    if (!section.reaver && section.ship.rate) {
      const auto& ship = section.ship;
      const auto plan = raid::Calculate(section.amount, ship.cargo, *ship.rate, section.normal.cargo);
      spdlog::info("[RaidCalculator] regular={} cargo={} rate={} next={}",
                   section.amount, ship.cargo, *ship.rate, plan ? plan->next : 0);
    }
    text += RaidSummary(section);
  }
  return text.empty() ? Translate("{{count}} hits", {{"count", "0"}}) : text;
}

bool RaidPinned(const RaidPreview& preview);
void ToggleRaidTracker(const RaidPreview& preview);

void RaidStatus(RaidPreview& preview, std::string_view message, bool error = false)
{
  if (auto* status = preview.status.Get<unity::TMP_Text>(); unity::Alive(status)) {
    status->SetText(message);
    status->SetColor(error ? kDialogWarningColor : kDialogTextColor);
  }
}

bool RefreshRaidPreview(RaidPreview& preview, bool force)
{
  bool changed = force;
  if (preview.capacity_input) {
    auto* input = preview.capacity_input.Get<unity::TMP_InputField>();
    if (!unity::Alive(input))
      return false;
    const auto text = input->text();
    auto capacity = raid::CargoOverride(text);
    if (!capacity) {
      RaidStatus(preview, Translate("Enter a positive whole cargo amount, or clear the field for Auto."), true);
      preview.capacity_text = text;
      return false;
    }
    changed |= text != preview.capacity_text;
    preview.capacity_text = text;
    preview.capacity = *capacity;
    for (auto& section : preview.sections)
      if (!section.reaver && section.normal.dock)
        section.normal.cargo = preview.capacity ? preview.capacity : section.normal.game_cargo;
  }
  for (auto& field : preview.fields) {
    auto* input = field.input.Get<unity::TMP_InputField>();
    if (!unity::Alive(input))
      return false;
    auto value = input->text();
    if (value == field.last)
      continue;
    changed = true;
    field.last = value;
    if (value.empty())
      preview.edits.erase(field.key);
    else
      preview.edits[field.key] = std::move(value);
  }
  if (!changed)
    return true;
  for (size_t i = 0; i < preview.sections.size(); ++i) {
    auto& section = preview.sections[i];
    auto* summary = preview.summaries[i].Get<unity::TMP_Text>();
    if (!unity::Alive(summary))
      return false;
    if (section.ship.dock && !SetRaidRate(section.ship, preview.edits)) {
      RaidStatus(preview, Translate("Enter a nonnegative percentage. The effective rate cannot exceed 100%."), true);
      return false;
    }
  }
  for (size_t i = 0; i < preview.sections.size(); ++i) {
    const auto& section = preview.sections[i];
    const auto& ship = section.ship;
    const auto& card = preview.cards[i];
    preview.summaries[i].Get<unity::TMP_Text>()->SetText(RaidSummary(section));
    auto* bonus = card.bonus.Get<unity::TMP_Text>();
    auto* plan = card.plan.Get<unity::TMP_Text>();
    if (!unity::Alive(bonus) || !unity::Alive(plan))
      return false;
    bonus->SetText(ship.rate ? fmt::format("{}   {}  {:+.5g}%", ship.manual ? Translate("manual") : Translate("Auto"),
                                          Translate("Total bonus"), ship.total_bonus * 100) : std::string{});
    plan->SetText(RaidSummary(section, false, true));
    if (auto* cargo = card.cargo.Get<unity::TMP_Text>(); unity::Alive(cargo))
      cargo->SetText(fmt::format("#{}  {}     /     {}  {}", section.normal.dock, section.normal.name,
                                 preview.capacity ? Translate("Custom Cargo Capacity") : Translate("Cargo"),
                                 RaidAmount(section.normal.cargo)));
  }
  RaidStatus(preview, Translate("Blank uses Auto. 0 disables a bonus. ~ marks a fallback."));
  return true;
}

constexpr unity::Color raid_gold{1.0f, 0.69f, 0.29f, 1};
constexpr unity::Color raid_blue{0.47f, 0.87f, 1.0f, 1};

void RaidPlate(unity::Transform* parent, unity::Vector2 size, unity::Vector2 pos, unity::Color color)
{
  if (auto* image = AddDialogImage(AddDialogPart(parent, "RaidPlate", size, pos), color))
    image->SetRaycastTarget(false);
}

// Reuse a loaded ship tile or the fleet bar sprite. Never copy a widget or change its selector.
unity::Sprite* RaidIcon(const RaidShip& ship)
{
  auto sprite = [](unity::Image* image) -> unity::Sprite* {
    if (!unity::Alive(image))
      return nullptr;
    auto* active = image->overrideSprite();
    return active ? active : image->sprite();
  };
  for (auto* tile : il2cpp::Items(unity::FindObjectsOfTypeAll<ShipTileWidget>())) {
    auto* fleet = unity::Alive(tile) ? tile->Context() : nullptr;
    if (!fleet || !fleet->HasShip() || fleet->HullId() != ship.hull_id)
      continue;
    auto* selector = tile->shipImage();
    auto* icon = sprite(unity::Alive(selector) ? selector->Target() : nullptr);
    if (unity::Alive(icon))
      return icon;
  }
  auto* bar = unity::Newest<FleetBarViewController>();
  auto* component = bar ? bar->As<unity::Component>() : nullptr;
  auto* object = unity::Alive(component) ? component->gameObject() : nullptr;
  auto key = NormalizeShipName(ship.name);
  if (!object || key.size() < 3)
    return nullptr;
  for (auto* image : il2cpp::Items(object->GetComponentsInChildren<unity::Image>(true))) {
    auto* icon = sprite(image);
    if (!unity::Alive(icon))
      continue;
    const auto name = NormalizeShipName(il2cpp::ToUtf8(icon->Get<"name", Il2CppString*>()));
    if (name.contains(key) || (ship.reaver && name.contains("REAVER")))
      return icon;
  }
  return nullptr;
}

void RaidBadge(unity::Transform* parent, const RaidShip& ship, float x, float y, unity::Color accent, bool ordinary)
{
  RaidPlate(parent, {54, 50}, {x, y}, {0.045f, 0.125f, 0.18f, 1});
  if (auto* sprite = RaidIcon(ship)) {
    auto* icon = AddDialogImage(AddDialogPart(parent, "RaidShipIcon", {52, 48}, {x, y}), {1, 1, 1, 1});
    if (icon) {
      icon->SetSprite(sprite);
      icon->SetPreserveAspect(true);
      icon->SetRaycastTarget(false);
      return;
    }
  }
  // Compact schematics for hulls without loaded artwork.
  if (ordinary) {
    for (float dx : {-11.0f, 0.0f, 11.0f})
      RaidPlate(parent, {9, 15}, {x + dx, y + 3}, accent);
    RaidPlate(parent, {36, 3}, {x, y - 9}, accent);
    return;
  }
  RaidPlate(parent, {6, 32}, {x, y + 2}, accent);
  RaidPlate(parent, {10, 12}, {x, y + 5}, accent);
  for (float sign : {-1.0f, 1.0f}) {
    RaidPlate(parent, {13, 4}, {x + sign * 9, y - 3}, accent);
    RaidPlate(parent, {5, ship.reaver ? 28.0f : 20.0f}, {x + sign * 15, y - 2}, accent);
    if (!ship.reaver)
      RaidPlate(parent, {7, 12}, {x + sign * 9, y + 3}, accent);
  }
}

void RaidPage(RaidPreview& preview, bool editing)
{
  preview.editing = editing;
  preview.overview.Get<unity::GameObject>()->SetActive(!editing);
  preview.setup.Get<unity::GameObject>()->SetActive(editing);
  SetModDialogHeight(editing ? preview.setup_height : preview.overview_height);
  if (auto* button = ModDialogButtonOf("RaidSetup"); unity::Alive(button))
    SetDialogButtonText(button, editing ? Translate("Reset") : Translate("Setup"));
  if (auto* button = ModDialogButtonOf("RaidApply"); unity::Alive(button))
    SetDialogButtonText(button, editing ? Translate("APPLY") :
                         RaidPinned(preview) ? Translate("Unpin") : Translate("Pin preview"));
}

bool BuildRaidEditor(RaidPreview& preview, unity::Transform* body, il2cpp::Object* font)
{
  using Align = unity::TMP_Text::Alignment;
  preview.font = il2cpp::GcHandle::Strong(font);
  const float width = WidenModDialog(900);
  const float left = -width / 2;
  auto* overview = AddDialogPart(body, "RaidOverview", {width, 0}, {});
  auto* setup = AddDialogPart(body, "RaidSetupPanel", {width, 0}, {});
  if (!overview || !setup)
    return false;
  preview.overview = il2cpp::GcHandle::Strong(overview);
  preview.setup = il2cpp::GcHandle::Strong(setup);
  auto* main = overview->transform();
  auto* parent = setup->transform();
  float top = 0;
  for (const auto& section : preview.sections) {
    const auto& ship = section.ship;
    const auto accent = section.reaver ? raid_blue : raid_gold;
    const bool ordinary = !section.reaver && section.normal.dock;
    const float h = ordinary ? 176 : 120;
    const unity::Color tint = section.reaver ? unity::Color{0.036f, 0.125f, 0.185f, 1}
                                            : unity::Color{0.145f, 0.105f, 0.066f, 1};
    RaidPlate(main, {width, h}, {0, top - h / 2}, {0.016f, 0.043f, 0.074f, 1});
    RaidPlate(main, {width, 46}, {0, top - 23}, tint);
    RaidPlate(main, {6, h}, {left + 3, top - h / 2}, accent);
    auto* heading = AddDialogText(main, "RaidGroup", font, 24, {width / 2 - 28, 44},
                                  {left / 2 + 11, top - 23}, Align::Left);
    auto* bonus = AddDialogText(main, "RaidTotal", font, 20, {width / 2 - 18, 44},
                                {-left / 2 - 10, top - 23}, Align::Right);
    auto* plan = AddDialogText(main, "RaidPlan", font, 22, {width - 100, 72}, {36, top - 82}, Align::Left);
    if (!heading || !bonus || !plan)
      return false;
    heading->SetColor(accent);
    heading->SetText(fmt::format("{}     {}", section.reaver ? Translate("Sigma") : Translate("Regular"),
                                 RaidAmount(section.amount)));
    bonus->SetColor(accent);
    if (ship.dock)
      RaidBadge(main, ship, left + 44, top - 82, accent, false);
    RaidPreview::Card card{il2cpp::GcHandle::Strong(bonus), il2cpp::GcHandle::Strong(plan), {}};
    if (ordinary) {
      RaidPlate(main, {width - 36, 1}, {0, top - 118}, tint);
      RaidBadge(main, section.normal, left + 44, top - 147, accent, true);
      auto* cargo = AddDialogText(main, "RaidHold", font, 19, {width - 100, 52}, {36, top - 147}, Align::Left);
      if (!cargo)
        return false;
      card.cargo = il2cpp::GcHandle::Strong(cargo);
    }
    preview.cards.push_back(std::move(card));
    top -= h + 18;
  }
  auto* hint = AddDialogText(main, "RaidShortcut", font, 19, {width, 32}, {0, top - 16}, Align::Center);
  if (!hint)
    return false;
  hint->SetText(fmt::format("[{}]  {}", Shortcut::Hint(Action::kRaidCalculator),
                            RaidPinned(preview) ? Translate("Unpin") : Translate("Pin preview")));
  preview.overview_height = 38 - top;
  float y = 0;
  for (const auto& section : preview.sections) {
    const auto& ship = section.ship;
    const auto accent = section.reaver ? raid_blue : raid_gold;
    RaidPlate(parent, {width, 70}, {0, y - 35}, {0.025f, 0.073f, 0.113f, 0.98f});
    RaidPlate(parent, {6, 70}, {left + 3, y - 35}, accent);
    RaidPlate(parent, {44, 4}, {-left - 22, y - 2}, accent);
    if (ship.dock)
      RaidBadge(parent, ship, left + 44, y - 35, accent, false);
    const float inset = ship.dock ? 86.0f : 20.0f;
    auto* summary = AddDialogText(parent, "RaidResult", font, width >= 850 ? 22 : 19,
                                  {width - inset - 8, 70}, {(inset - 8) / 2, y - 35}, Align::Left);
    if (!summary)
      return false;
    summary->SetColor(accent);
    preview.summaries.push_back(il2cpp::GcHandle::Strong(summary));
    y -= 76;
    if (!section.reaver && section.normal.dock) {
      const auto& normal = section.normal;
      RaidPlate(parent, {width, 58}, {0, y - 29}, {0.032f, 0.095f, 0.135f, 1});
      RaidBadge(parent, normal, left + 44, y - 29, raid_blue, true);
      auto* hold = AddDialogText(parent, "RaidCargo", font, 19, {width - 540, 56},
                                 {left + 86 + (width - 540) / 2, y - 29}, Align::Left);
      auto* label = AddDialogText(parent, "RaidCapacity", font, 18, {222, 50},
                                  {-left - 327, y - 29}, Align::Right);
      auto* input = AddDialogInput(parent, font, {190, 40}, {-left - 108, y - 29}, 20);
      if (!hold || !label || !input)
        return false;
      hold->SetText(fmt::format("#{}  {}\n{}   {}", normal.dock, normal.name, Translate("Cargo"), normal.game_cargo));
      label->SetText(Translate("Custom Cargo Capacity"));
      label->SetColor(raid_blue);
      input->SetText(preview.capacity ? std::to_string(preview.capacity) : "");
      preview.capacity_input = il2cpp::GcHandle::Strong(input);
      y -= 66;
    }
    if (!ship.dock)
      continue;
    const auto labels = RaidLabels(ship.reaver);
    const float step = std::min(196.0f, width / static_cast<float>(labels.size()));
    for (size_t i = 0; i < labels.size(); ++i) {
      const auto x = (static_cast<float>(i) - (labels.size() - 1) * 0.5f) * step;
      auto* label = AddDialogText(parent, "Bonus", font, 20, {step, 26}, {x, y - 13}, Align::Center);
      auto* value = AddDialogText(parent, "Detected", font, 18, {step, 26}, {x, y - 39}, Align::Center);
      auto* input = AddDialogInput(parent, font, {step - 10, 42}, {x, y - 76}, 21);
      if (!label || !value || !input)
        return false;
      label->SetColor(accent);
      label->SetText(Translate(labels[i]));
      RaidPlate(parent, {step - 10, 2}, {x, y - 98}, accent);
      const bool fallback = (i == 4 && ship.archive_fallback) || (i == 5 && ship.refit_fallback)
                            || (!i && ship.interpolated);
      if (!ship.reaver && (i == 4 || i == 5))
        preview.account_values[i - 4] = il2cpp::GcHandle::Strong(value);
      const auto automatic = ship.automatic[i];
      value->SetColor(fallback || !automatic ? kDialogWarningColor : kDialogTextColor);
      value->SetText(automatic ? fmt::format("{}{:.5g}%", fallback ? "~" : "", *automatic * 100) : "?");
      const auto key = RaidKey(ship, i);
      const auto found = preview.edits.find(key);
      const auto initial = found == preview.edits.end() ? std::string{} : found->second;
      input->SetText(initial);
      preview.fields.push_back({key, initial, il2cpp::GcHandle::Strong(input)});
    }
    y -= 109;
  }
  auto* status = AddDialogText(parent, "RaidHint", font, 19, {width - 10, 54}, {0, y - 27}, Align::Center);
  if (!status)
    return false;
  preview.status = il2cpp::GcHandle::Strong(status);
  preview.setup_height = 58 - y;
  RefreshRaidPreview(preview, true);
  RaidPage(preview, false);
  return true;
}

void RaidEditorClick(RaidPreview& preview, std::string_view action)
{
  if (action == "RaidCancel")
    return CloseModDialog();
  if (!preview.editing) {
    if (action == "RaidSetup")
      RaidPage(preview, true);
    else if (action == "RaidApply") {
      ToggleRaidTracker(preview);
      CloseModDialog();
    }
    return;
  }
  if (action == "RaidSetup") {
    if (auto* input = preview.capacity_input.Get<unity::TMP_InputField>(); unity::Alive(input))
      input->SetText("");
    for (auto& field : preview.fields)
      if (auto* input = field.input.Get<unity::TMP_InputField>(); unity::Alive(input))
        input->SetText("");
    RefreshRaidPreview(preview, true);
    return;
  }
  if (action != "RaidApply" || !RefreshRaidPreview(preview, true))
    return;
  // Merge only the displayed ships so a settings reload cannot discard other ships' edits.
  auto edits = raid::ReadEdits(Config::Get().ui.raid_bonus_overrides);
  for (const auto& field : preview.fields)
    edits[field.key] = field.last;
  const auto saved = raid::WriteEdits(edits);
  if (saved != Config::Get().ui.raid_bonus_overrides &&
      !Config::SetValue("ui", "raid_bonus_overrides", toml::value<std::string>(saved),
                        [&saved](Config& cfg) { cfg.ui.raid_bonus_overrides = saved; })) {
    RaidStatus(preview, Translate("Could not save raid overrides."), true);
    return;
  }
  raid_session_capacity = preview.capacity;
  RaidPage(preview, false);
}

bool OpenRaidEditor(const std::shared_ptr<RaidPreview>& preview)
{
  if (preview->sections.empty())
    return false;
  ModDialog dialog;
  dialog.title = Translate("Raid calculator");
  dialog.buttons = {{"RaidCancel", GameText("shared_cancel_caps", "shared_common", "CANCEL")},
                    {"RaidSetup", std::string(Translate("Setup"))},
                    {"RaidApply", std::string(RaidPinned(*preview) ? Translate("Unpin") : Translate("Pin preview")), true}};
  dialog.build = [preview](auto* parent, auto* font) { return BuildRaidEditor(*preview, parent, font); };
  dialog.click = [preview](auto id) { RaidEditorClick(*preview, id); };
  dialog.frame = [preview] {
    if (!preview->research_checked && refit_lookup.finished) {
      preview->research_checked = true;
      for (auto& section : preview->sections) {
        auto& ship = section.ship;
        if (section.reaver || !ship.dock || !refit_lookup.match.Known())
          continue;
        ReadAccountBonuses(ship);
        for (size_t i = 0; i < preview->account_values.size(); ++i) {
          auto* label = preview->account_values[i].Get<unity::TMP_Text>();
          if (!unity::Alive(label))
            continue;
          const bool fallback = i ? ship.refit_fallback : ship.archive_fallback;
          const auto automatic = ship.automatic[i + 4];
          label->SetColor(fallback || !automatic ? kDialogWarningColor : kDialogTextColor);
          label->SetText(automatic ? fmt::format("{}{:.5g}%", fallback ? "~" : "", *automatic * 100) : "?");
        }
        RefreshRaidPreview(*preview, true);
      }
    }
    if (unity::Key::Down(unity::KeyCode::Escape))
      return CloseModDialog();
    if (unity::Key::Down(unity::KeyCode::Return) || unity::Key::Down(unity::KeyCode::KeypadEnter))
      return RaidEditorClick(*preview, "RaidApply");
    if (Shortcut::IsDown(Action::kRaidCalculator)) {
      if (!preview->editing || RaidPinned(*preview) || RefreshRaidPreview(*preview, true)) {
        ToggleRaidTracker(*preview);
        CloseModDialog();
      }
      return;
    }
    if (preview->editing)
      RefreshRaidPreview(*preview, false);
  };
  return OpenHudDialog(std::move(dialog));
}

bool OpenPinnedRaid(const RaidPreview& preview, std::string_view message);

void ShowRaidCalculator()
{
  static il2cpp::GcHandle owner;
  if (auto* previous = owner.Get<MessageBoxContext>()) {
    auto* view = GameMessageBox::Showing(previous);
    if (view && CanvasController::OnScreen(view))
      return;
    unity::Destroy(previous);
  }
  auto preview = std::make_shared<RaidPreview>();
  preview->research_checked = refit_lookup.finished;
  preview->edits = raid::ReadEdits(Config::Get().ui.raid_bonus_overrides);
  const auto estimate = RaidEstimate(*preview);
  spdlog::info("[RaidCalculator] {}", estimate);
  owner.Reset();
  if (OpenRaidEditor(preview) || OpenPinnedRaid(*preview, estimate))
    return;
  owner = il2cpp::GcHandle::Strong(MessageBoxContext::New());
  auto* context = owner.Get<MessageBoxContext>();
  auto* close = il2cpp::New<GenericButtonContext>();
  if (!context || !close)
    return;
  close->SetMainText(LocaleTextContext::New(Translate("Close")));
  close->SetAppearance(GenericButtonContext::Appearance::Secondary);
  close->SetInteractable(true);
  context->SetTitle(LocaleTextContext::New(Translate("Raid calculator")));
  context->SetDescription(LocaleTextContext::New(estimate));
  context->SetShowExitButton(true);
  context->SetCustomButtons(close, nullptr);
  GameMessageBox::Show(context);
}

// Only retain the last confirmed balances. A recycled viewer is never evidence of another hit.
struct RaidPin {
  std::string owner, name, overrides;
  raid::Edits edits;
  il2cpp::GcHandle target, panel, line1, line2, font;
  bool waiting = false;
  bool research_checked = false;
  bool dirty = true;
  int64_t regular = -1, sigma = -1;
  int64_t capacity = 0;
  bool selected = false;
  std::string first, second;
};
RaidPin raid_pin;

void RemoveRaidPanel()
{
  auto* panel = raid_pin.panel.Get<unity::GameObject>();
  if (unity::Alive(panel))
    unity::Destroy(panel);
  raid_pin.panel.Reset();
  raid_pin.line1.Reset();
  raid_pin.line2.Reset();
}

void StopRaidTracker()
{
  RemoveRaidPanel();
  raid_pin = {};
}

// Use the visible HUD drawer's own coordinate system. A card can temporarily hide the drawer,
// so keep the same panel and move it to the visible HUD canvas while the drawer is away.
void DrawRaidPanel()
{
  auto& pin = raid_pin;
  auto* nav = ScreenManager::View<HudNavigationViewController>();
  auto* drawer = ScreenManager::View<HudAllianceAndNewsViewController>();
  auto* button = drawer ? drawer->chestPromotion() : nullptr;
  auto* chest = unity::Alive(button) ? button->transform() : nullptr;
  auto* anchor = chest ? chest->parent() : nullptr;
  auto* helper = nav ? nav->factionInformationHelper() : nullptr;
  auto* name = il2cpp::At(helper ? helper->systemName() : nullptr, 0);
  auto* source = unity::Alive(name) ? name->gameObject() : nullptr;
  auto* label = source ? source->GetComponent<unity::TextMeshProUGUI>() : nullptr;
  auto* root = unity::RootCanvasOf(source ? source->transform() : chest);
  auto* parent = anchor && anchor->gameObject()->activeInHierarchy() ? anchor : root ? root->transform() : nullptr;
  auto* panel = pin.panel.Get<unity::GameObject>();
  auto* first = pin.line1.Get<unity::TMP_Text>();
  auto* second = pin.line2.Get<unity::TMP_Text>();
  auto place = [&](unity::RectTransform* rect) {
    if (parent == anchor)
      rect->Place({1, 0}, {1, 0}, {1, 1}, {340, 184}, {-6, -84});
    else
      rect->Place({1, 0.5f}, {1, 0.5f}, {1, 1}, {340, 184}, {-16, 136});
  };
  if (unity::Alive(panel) && unity::Alive(first) && unity::Alive(second)) {
    if (parent && panel->transform()->parent() != parent) {
      auto* rect = panel->GetComponent<unity::RectTransform>();
      rect->SetParent(parent, false);
      place(rect);
      pin.dirty = true;
    }
    if (!panel->activeSelf())
      panel->SetActive(true);
    if (!pin.dirty)
      return;
  } else {
    auto* font = label ? label->font() : nullptr;
    if (!font)
      font = pin.font.Get<il2cpp::Object>();
    if (!parent || !font) {
      if (!std::exchange(pin.waiting, true))
        spdlog::info("[RaidCalculator] tracker waiting parent={} font={}", parent != nullptr, font != nullptr);
      return;
    }
    RemoveRaidPanel();
    auto* rect = unity::CreateUiObject("CommunityMod_RaidTracker", parent, pin.panel);
    if (!rect)
      return;
    panel = pin.panel.Get<unity::GameObject>();
    place(rect);
    if (auto* bg = AddDialogImage(panel, {0.016f, 0.045f, 0.078f, 0.95f}))
      bg->SetRaycastTarget(false);
    il2cpp::GcHandle content;
    auto* top = unity::CreateUiObject("RaidContent", rect, content);
    if (!top)
      return RemoveRaidPanel();
    top->Place({0.5f, 1}, {0.5f, 1}, {0.5f, 0.5f}, {340, 184}, {});
    RaidPlate(top, {340, 3}, {0, -1.5f}, raid_gold);
    using Align = unity::TMP_Text::Alignment;
    auto* header = AddDialogText(top, "RaidHeader", font, 16, {322, 30}, {3, -15}, Align::Left);
    first = AddDialogText(top, "RaidFirst", font, 18, {322, 76}, {3, -68}, Align::Left);
    second = AddDialogText(top, "RaidSecond", font, 18, {322, 76}, {3, -144}, Align::Left);
    if (!header || !first || !second)
      return RemoveRaidPanel();
    header->SetText(fmt::format("{}   /   {:.16}    {}", Translate("RAID"), pin.name, Translate("Last scan")));
    second->SetColor(raid_blue);
    pin.line1 = il2cpp::GcHandle::Strong(first);
    pin.line2 = il2cpp::GcHandle::Strong(second);
    content.Get<unity::GameObject>()->SetActive(true);
    panel->SetActive(true);
    pin.waiting = false;
    spdlog::info("[RaidCalculator] tracker shown drawer={} visible={}", parent == anchor, panel->activeInHierarchy());
  }
  if (auto* rect = panel->GetComponent<unity::RectTransform>())
    rect->SetSizeDelta({340, pin.second.empty() ? 108.0f : 184.0f});
  first->SetColor(pin.regular > 0 ? raid_gold : raid_blue);
  first->SetText(pin.first);
  second->SetText(pin.second);
  pin.dirty = false;
}

void RefreshRaidTracker(BattleTargetData* selected)
{
  auto& pin = raid_pin;
  const bool same = selected && selected->TargetUserID() == pin.owner;
  auto* station = same ? selected : pin.target.Get<BattleTargetData>();
  const bool changed = same && (!pin.selected || station != pin.target.Get<BattleTargetData>());
  if (!same)
    pin.selected = false;
  int64_t regular = 0, sigma = 0;
  if (!station || !station->IsValid() || !station->IsStarbase() || station->TargetUserID() != pin.owner
      || !RaidBalances(station, regular, sigma).empty())
    return;
  if (changed)
    pin.target = il2cpp::GcHandle::Weak(station);
  pin.selected = same;
  const auto& overrides = Config::Get().ui.raid_bonus_overrides;
  if (!changed && regular == pin.regular && sigma == pin.sigma && pin.overrides == overrides
      && pin.capacity == raid_session_capacity && pin.research_checked == refit_lookup.finished)
    return;
  pin.research_checked = refit_lookup.finished;
  pin.capacity = raid_session_capacity;
  pin.regular = regular;
  pin.sigma = sigma;
  if (pin.overrides != overrides) {
    pin.overrides = overrides;
    pin.edits = raid::ReadEdits(overrides);
  }
  const auto& edits = pin.edits;
  auto fleets = RaidFleets();
  pin.first.clear();
  pin.second.clear();
  if (regular)
    pin.first = RaidSummary(PickRaidSection(regular, fleets.amalgams, fleets.ordinary, false, edits), true);
  if (sigma)
    (regular ? pin.second : pin.first) = RaidSummary(PickRaidSection(sigma, fleets.reavers, {}, true, edits), true);
  if (!regular && !sigma)
    pin.first = Translate("Depleted");
  pin.dirty = true;
}

bool RaidPinned(const RaidPreview& preview)
{
  return !preview.owner.empty() && preview.owner == raid_pin.owner;
}

void ToggleRaidTracker(const RaidPreview& preview)
{
  const bool unpin = RaidPinned(preview);
  spdlog::info("[RaidCalculator] tracker requested pin={}", !unpin);
  StopRaidTracker();
  if (unpin)
    return;
  auto& pin = raid_pin;
  pin.capacity = raid_session_capacity = preview.capacity;
  pin.research_checked = preview.research_checked;
  pin.font = il2cpp::GcHandle::Strong(preview.font.Get<il2cpp::Object>());
  pin.owner = preview.owner;
  pin.name = preview.name;
  pin.target = il2cpp::GcHandle::Weak(preview.target.Get<BattleTargetData>());
  pin.selected = true;
  pin.edits = preview.edits;
  pin.overrides = Config::Get().ui.raid_bonus_overrides;
  pin.regular = pin.sigma = 0;
  for (const auto& section : preview.sections) {
    (section.reaver ? pin.sigma : pin.regular) = section.amount;
    (pin.first.empty() ? pin.first : pin.second) = RaidSummary(section, true);
  }
  DrawRaidPanel();
}

// A depleted or vanished station may no longer have an editable scan. Keep the same two-key exit.
bool OpenPinnedRaid(const RaidPreview& preview, std::string_view message)
{
  if (raid_pin.owner.empty() || !preview.sections.empty()
      || (!preview.owner.empty() && !RaidPinned(preview)))
    return false;
  ModDialog dialog;
  dialog.title = Translate("Raid calculator");
  dialog.text = fmt::format("{}\n\n{}   /   [{}] {}", message, raid_pin.name,
                            Shortcut::Hint(Action::kRaidCalculator), Translate("Unpin"));
  dialog.buttons = {{"RaidCancel", std::string(Translate("Close"))}};
  dialog.click = [](auto) { CloseModDialog(); };
  dialog.frame = [] {
    if (Shortcut::IsDown(Action::kRaidCalculator)) {
      StopRaidTracker();
      CloseModDialog();
    }
  };
  return OpenHudDialog(std::move(dialog));
}

void RaidTrackerFrame()
{
  RefitLookupFrame();
  static Throttle throttle(std::chrono::milliseconds(1000));
  if (!throttle.Due())
    return;
  if (raid_pin.owner.empty())
    return;
  RefreshRaidTracker(RaidStation());
  DrawRaidPanel();
}

// Writes the node's mining data into the rewards area of the occupant's card, or restores it when `ship` is null.
void ShowOccupiedMining(PreScanTargetWidget* ship)
{
  if (!ship) {
    mining_info_label.Clear();
    return;
  }
  const auto now = occupied_node::Cycle::Clock::now();
  if (now < occupied_mining_refresh)
    return;
  occupied_mining_refresh = now + std::chrono::seconds(1);

  auto* rewards  = ship->rewardsButtonWidget();
  auto* slot     = rewards ? OccupiedMiningSlot() : nullptr;
  auto* resource = slot ? slot->SlotResourceData() : nullptr;
  // The cargo line when the card shows one, otherwise the rewards title.
  auto* label = rewards ? rewards->cargoInfoLabel() : nullptr;
  if (!label || !unity::ActiveAndEnabled(label))
    label = rewards ? rewards->rewardTitleLabel() : nullptr;
  if (!resource || !label) {
    mining_info_label.Clear();
    return;
  }
  if (const auto id = resource->ID(); id != occupied_resource_id || occupied_resource_name.empty()) {
    occupied_resource_id   = id;
    occupied_resource_name = MiningResourceName(resource);
  }
  auto* data = slot->SlotData();
  mining_info_label.Apply(
      label, occupied_node::MiningLine(occupied_resource_name.empty() ? Translate("Mining") : occupied_resource_name,
                                       resource->Amount(), data ? data->PerHourRate() : 0, slot->TimeToDepletion(),
                                       Translate("{{amount}} left")));
}

void ClearOccupiedInspection()
{
  occupied_cycle.Clear();
  show_cargo_frames = 0;
  mining_info_label.Clear();
  occupied_mining_node = occupied_mining_slot = 0;
  occupied_mining_refresh                     = {};
}

void OccupiedInspectionFrame()
{
  RaidTrackerFrame();
  auto*      navigation = InspectionNavigation();
  auto*      view       = navigation ? navigation->ViewData() : nullptr;
  const auto address    = InspectionAddress(view ? view->ViewingAddress() : nullptr);
  const auto selected   = SelectedInspectionTarget();
  if (!occupied_cycle.Active()) {
    const auto& ui         = Config::Get().ui;
    auto*       fleet      = selected.mine ? InspectionFleet(selected.mine->scanEngageButtonsWidget()) : nullptr;
    auto*       visibility = selected.mine ? selected.mine->visibilityController() : nullptr;
    auto*       parent     = selected.mine ? selected.mine->Parent() : nullptr;
    const bool  eligible   = address && selected.mine && visibility && visibility->state() == VisibilityState::Visible
                             && parent && parent->IsShowing() && fleet && fleet->Id() > 0
                             && selected.mine->occupiedState() == OccupiedState::OtherPlayerOccupied
                             && fleet->FleetType() == DeployedFleetType::Player;
    if (occupied_auto_open.Observe(eligible ? *address : occupied_node::Address{}, eligible ? selected.poi : 0,
                                   eligible ? fleet->Id() : 0,
                                   Config::Get().control.enable_experimental && ui.mining_preview_auto_open
                                       && ui.show_cargo_default && ui.show_player_cargo,
                                   occupied_node::Cycle::Clock::now())) {
      static int32_t trace_remaining = 12;
      if (trace_remaining > 0) {
        --trace_remaining;
        spdlog::info("[OccupiedNodeInspection] delayed fallback: node={} fleet={}", selected.poi, fleet->Id());
      }
      InspectOccupiedNode();
    }
    return;
  }
  if (selected.ship)
    occupied_auto_open = {};
  if (!address || !occupied_cycle.Matches(*address, selected.poi, occupied_node::Cycle::Clock::now())
      || (selected.ship && selected.fleet > 0 && selected.fleet != occupied_cycle.occupant)) {
    if (occupied_cycle.Pending())
      spdlog::debug("[OccupiedNodeInspection] selection changed or viewer timed out");
    ClearOccupiedInspection();
    return;
  }
  // The occupant's card carries the node's mining data until the cycle returns to the node's own card.
  const bool on_occupant =
      selected.ship && selected.poi == occupied_cycle.occupant && selected.fleet == occupied_cycle.occupant
      && occupied_cycle.phase != InspectionPhase::kAwaitMining && occupied_cycle.phase != InspectionPhase::kMining;
  ShowOccupiedMining(on_occupant ? selected.ship : nullptr);
  if (occupied_cycle.phase == InspectionPhase::kAwaitMining && selected.mine && selected.poi == occupied_cycle.node) {
    occupied_cycle.phase = InspectionPhase::kMining;
    return;
  }
  if (occupied_cycle.AwaitingOccupant() && selected.ship && selected.poi == occupied_cycle.occupant
      && selected.fleet == occupied_cycle.occupant) {
    if (auto* cargo = ShownTargetCargo(selected.ship, occupied_cycle.occupant)) {
      const bool want_cargo = occupied_cycle.phase == InspectionPhase::kAwaitLoot;
      if (cargo->IsShown() == want_cargo)
        occupied_cycle.phase = want_cargo ? InspectionPhase::kLoot : InspectionPhase::kStrength;
      else if (want_cargo)
        cargo->Show(true);
      else
        cargo->Hide();
    }
  }
}

bool InspectOccupiedNode()
{
  auto* navigation = InspectionNavigation();
  if (!navigation)
    return false;
  auto*      view    = navigation->ViewData();
  const auto address = InspectionAddress(view ? view->ViewingAddress() : nullptr);
  if (!address)
    return false;
  const auto selected = SelectedInspectionTarget();
  const auto now      = occupied_node::Cycle::Clock::now();
  if (occupied_cycle.Pending()) {
    if (occupied_cycle.Matches(*address, selected.poi, now)
        && (!selected.ship || selected.fleet == 0 || selected.fleet == occupied_cycle.occupant))
      return true;
    ClearOccupiedInspection();
  }
  if (selected.mine) {
    if (selected.mine->occupiedState() != OccupiedState::OtherPlayerOccupied)
      return false;
    auto*      fleet  = InspectionFleet(selected.mine->scanEngageButtonsWidget());
    auto*      poi    = ViewerPoi(selected.mine);
    const auto origin = InspectionAddress(poi ? poi->Address() : nullptr);
    if (!fleet || fleet->FleetType() != DeployedFleetType::Player || origin != address
        || !occupied_cycle.Begin(*address, selected.poi, fleet->Id(), now, Config::Get().ui.mining_preview_cargo_first))
      return true;
    show_cargo_frames = 0;
    RememberOccupiedSlot(selected.mine->nodeSlot());
    if (!navigation->CanSelectPoi(occupied_cycle.occupant)) {
      ClearOccupiedInspection();
      return true;
    }
    navigation->HideInteraction();
    if (!navigation->SelectPoi(occupied_cycle.occupant)) {
      spdlog::debug("[OccupiedNodeInspection] occupant selection failed");
      ClearOccupiedInspection();
    }
    return true;
  }
  if (!occupied_cycle.Active())
    return false;
  if (!selected.ship || !occupied_cycle.Matches(*address, selected.poi, now)
      || selected.fleet != occupied_cycle.occupant) {
    ClearOccupiedInspection();
    return false;
  }
  auto* cargo = ShownTargetCargo(selected.ship, occupied_cycle.occupant);
  if (!cargo) {
    ClearOccupiedInspection();
    return true;
  }
  show_cargo_frames = 0;
  // Use the visible state so clicking the rewards button and the shortcut stay in sync.
  const auto next = occupied_cycle.NextFromOccupant(cargo->IsShown());
  if (next == InspectionPhase::kStrength) {
    occupied_cycle.Wait(InspectionPhase::kAwaitStrength, now);
    cargo->Hide();
  } else if (next == InspectionPhase::kAwaitMining) {
    // Restore the original node after both occupant views.
    if (!navigation->CanSelectPoi(occupied_cycle.node)) {
      ClearOccupiedInspection();
      return true;
    }
    occupied_cycle.Wait(next, now);
    navigation->HideInteraction();
    if (!navigation->SelectPoi(occupied_cycle.node)) {
      spdlog::debug("[OccupiedNodeInspection] mining node selection failed");
      ClearOccupiedInspection();
    }
  } else {
    occupied_cycle.Wait(next, now);
  }
  return true;
}

void ToggleTargetCargo()
{
  for (auto* pre_scan : unity::Instances<PreScanTargetWidget>()) {
    if (auto* cargo = ShownTargetCargo(pre_scan)) {
      if (cargo->IsShown())
        cargo->Hide();
      else
        show_cargo_frames = 5;
    }
  }
}

void ShowPendingTargetCargo()
{
  for (auto* pre_scan : unity::Instances<PreScanTargetWidget>())
    if (auto* cargo = ShownTargetCargo(pre_scan); cargo && !cargo->IsShown())
      cargo->Show(true);
  --show_cargo_frames;
}

// Whether the target's cargo opens by itself, per the show_*_cargo settings for its kind.
bool ShowsCargoByDefault(RewardsButtonWidget* widget)
{
  const auto& config = Config::Get();
  auto*       target = widget && config.ui.show_cargo_default ? widget->Context() : nullptr;
  if (!target)
    return false;

  auto* deployed = target->TargetFleetDeployedData();
  if (!deployed)
    return config.ui.show_station_cargo;
  switch (deployed->FleetType()) {
    case DeployedFleetType::Player:
      return config.ui.show_player_cargo;
    case DeployedFleetType::Marauder: {
      auto* hull = deployed->Hull();
      return hull && hull->Type() == HullType::ArmadaTarget ? config.ui.show_armada_cargo
                                                            : config.ui.show_hostile_cargo;
    }
    default:
      return false;
  }
}

void ShowCargoByDefault(RewardsButtonWidget* widget)
{
  if (occupied_cycle.Active())
    return;
  if (auto* cargo = widget ? widget->rewardsController() : nullptr; cargo && ShowsCargoByDefault(widget)) {
    cargo->Show(true);
    show_cargo_frames = 1;
  }
}

void RewardsButtonWidget_OnDidBindContext_Hook(auto original, RewardsButtonWidget* _this)
{
  original(_this);
  ShowCargoByDefault(_this);
}

void PreScanTargetWidget_ShowWithFleet_Hook(auto original, PreScanTargetWidget* _this, void* fleet)
{
  original(_this, fleet);
  ShowCargoByDefault(_this->rewardsButtonWidget());
}

// --- Queue switch ---

// queue_enabled switches the game's action queue off by telling it the queue is locked.
bool ActionQueueManager_IsQueueUnlocked_Hook(auto original, ActionQueueManager* _this)
{ return Config::Get().control.queue_enabled && original(_this); }

int32_t ActionQueueManager_GetMaxQueueable_Hook(auto, ActionQueueManager*)
{ return 20'010'808; }

bool ActionQueueManager_IsQueueFull_Hook(auto, ActionQueueManager*, FleetPlayerData*)
{ return false; }

bool FleetDeployedData_HasActiveStatusEffect_Hook(auto original, FleetDeployedData* _this, int32_t status_effect)
{
  if (status_effect == std::to_underlying(StatusEffectType::Detected))
    return true;
  if (status_effect == std::to_underlying(StatusEffectType::Cloaked))
    return false;
  return original(_this, status_effect);
}

// --- Ability buttons ---

// The game can leave an ability's button disabled after its cooldown ends; this enables it again once the ability is
// usable. Four checks a second are plenty for a button.
void AbilityButtonsFrame()
{
  static Throttle throttle(std::chrono::milliseconds(250));
  if (!throttle.Due())
    return;
  auto* controller = FleetBarViewController::NewestPanel();
  auto* fleet      = controller ? controller->fleet() : nullptr;
  if (!fleet || (std::to_underlying(fleet->CurrentState()) & std::to_underlying(FleetState::CanActivateAbility)) == 0)
    return;
  auto* manager = ActivatedAbilityManager::Existing();
  auto* panel   = controller->shipActionPanelLocalViewController();
  if (!manager || !panel || !CanvasController::Shows(panel) || panel->HasShipAnActiveAbilityWithActiveEffect())
    return;
  // The panel's ability ids and buttons are parallel arrays.
  auto* ids     = panel->abilityIDs();
  auto* buttons = panel->buttons();
  for (const auto [ability_id, button] : std::views::zip(il2cpp::Items(ids), il2cpp::Items(buttons))) {
    auto* context = button ? button->Context() : nullptr;
    if (!context || !button->isActiveAndEnabled() || context->Interactable())
      continue;
    auto* timer = panel->GetRemainingCooldown(ability_id);
    // TimeSpan is an eight-byte value in 100 ns ticks. Repair at -1 second or below.
    if (timer && timer->RemainingTime().ticks <= -10'000'000 && manager->CanUseAbility(fleet, ability_id))
      context->SetInteractable(true);
  }
}

bool InstallQueueSwitch()
{
  il2cpp::HookSet hooks("QueueSwitch");
  IL2CPP_STAGE(hooks, ActionQueueManager::Class::Method("IsQueueUnlocked"), ActionQueueManager_IsQueueUnlocked_Hook);
  return hooks.Commit();
}

bool InstallQueueCapacityOverride()
{
  il2cpp::HookSet hooks("QueueCapacityOverride");
  IL2CPP_STAGE(hooks, ActionQueueManager::Class::Method<int32_t()>("GetMaxQueueable"),
               ActionQueueManager_GetMaxQueueable_Hook);
  IL2CPP_STAGE(hooks, ActionQueueManager::Class::Method<bool(FleetPlayerData*)>("IsQueueFull"),
               ActionQueueManager_IsQueueFull_Hook);
  return hooks.Commit();
}

bool InstallFleetStatusEffects()
{
  il2cpp::HookSet hooks("FleetStatusEffects");
  IL2CPP_STAGE(hooks, FleetDeployedData::Class::Method<bool(int32_t)>("HasActiveStatusEffect"),
               FleetDeployedData_HasActiveStatusEffect_Hook);
  return hooks.Commit();
}
} // namespace

bool TargetViewerShown()
{ return TargetViewers::AnyShown(); }

void ClearOrbitTarget()
{
  awaiting_orbit_target = true;
  pending_replay.reset();
  ClearOccupiedInspection();
  occupied_auto_open = {};

  auto* section = NavigationSectionManager::Instance();
  if (auto* navigation = unity::Alive(section) ? section->NavigationManager() : nullptr) {
    navigation->ClearPoiToSelect();
    navigation->HideInteraction();
  }
  // Hiding a card alone can leave a pending viewer or the previous POI available in the next view.
  if (auto* ui = unity::Newest<NavigationInteractionUIViewController>()) {
    if (auto* loader = ui->objectViewerLoadAndShow(); loader && (loader->activeViewer() || loader->activePOI()))
      loader->HideAndReset();
    ui->ClearPreviousPOI();
    if (auto* context = ui->CanvasContext()) {
      context->ClearPOI();
      context->ClearTreeNode();
    }
  }
}

void RetireFleetReplay()
{
  if (pending_replay) {
    const auto frame = unity::Time::frameCount();
    if (frame < pending_replay->frame || frame > static_cast<int64_t>(pending_replay->frame) + 1)
      pending_replay.reset();
  }
}

void ResetFleetShortcuts()
{
  raid_session_capacity = 0;
  refit_lookup = {};
  StopRaidTracker();
  awaiting_orbit_target = false;
  ClearOccupiedInspection();
  occupied_auto_open = {};
  pending_replay.reset();
  last_repair_press = {};
  fleet_last_press  = {};
  fleet_last_index  = -1;
}

bool SelectShipShortcuts()
{
  using Clock = std::chrono::steady_clock;
  // The number keys select a ship in the fleet bar; pressing the same one again within select_timer flies the
  // camera to it. With disable_preview_locate, the second press only selects while a target card is open.
  constexpr std::array kShips{Action::kSelectShip1, Action::kSelectShip2, Action::kSelectShip3, Action::kSelectShip4,
                              Action::kSelectShip5, Action::kSelectShip6, Action::kSelectShip7, Action::kSelectShip8};

  const auto ship = std::ranges::find_if(kShips, [](Action action) { return Shortcut::IsDown(action); });
  // TODO(tashcan): Shift+ship used to request a tow by the Discovery. Its bindings had drifted, so it never ran on
  // recent clients, and it was disabled until someone verifies it in game. Shift+ship does nothing meanwhile.
  if (ship == kShips.end() || unity::Key::IsInputFocused())
    return false;
  const auto index = static_cast<int32_t>(ship - kShips.begin());

  if (SelectManagedDock(index)) {
    fleet_last_index = -1;
    return true;
  }

  auto* fleet_bar = unity::Newest<FleetBarViewController>();
  if (!fleet_bar)
    return false;

  const auto now        = Clock::now();
  const bool can_locate = !Config::Get().ui.disable_preview_locate || !TargetViewerShown();
  if (can_locate && index == fleet_last_index && fleet_bar->IsIndexSelected(index)
      && now - fleet_last_press < std::chrono::milliseconds(Config::Get().control.select_timer)) {
    auto* fleet = fleet_bar->SelectedFleet();
    if (!fleet)
      return true;
    ViewSelectedFleet(fleet);
  } else {
    fleet_bar->RequestSelect(index);
  }
  fleet_last_index = index;
  fleet_last_press = now;
  return true;
}

void ToggleActionQueue()
{
  auto& queue_enabled = Config::Get().control.queue_enabled;
  queue_enabled       = !queue_enabled;
  spdlog::info("[QueueSwitch] action queue {}", queue_enabled ? "on" : "off");
  // Kept through a change to another setting.
  Config::KeepForSession("control", "queue_enabled", toml::value<bool>(queue_enabled));
}

bool FleetShortcuts()
{
  if (Shortcut::IsDown(Action::kSelectCurrent)) {
    auto* panel = FleetBarViewController::NewestPanel();
    if (auto* fleet = panel ? panel->fleet() : nullptr) {
      ViewSelectedFleet(fleet);
      return true;
    }
  }
  if (Shortcut::IsDown(Action::kToggleQueue)) {
    ToggleActionQueue();
    return true;
  }
  return false;
}

bool FleetActionShortcuts()
{
  if (Shortcut::IsDown(Action::kRaidCalculator) && !unity::Key::IsInputFocused() && !Hub::IsInChat()) {
    ShowRaidCalculator();
    return true;
  }
  // A replay lives for exactly the next frame, whatever that frame does.
  const auto replayed = std::exchange(pending_replay, std::nullopt);
  if (unity::Key::IsInputFocused())
    return false;

  if (unity::Key::Pressed(unity::KeyCode::Escape) && TargetViewers::HideFirst())
    return true;

  // Escape or the primary action dismisses the golden rewards screen. Down, not Pressed: a held Escape would go
  // back a section every frame while the screen closes.
  if (Shortcut::IsDown(Action::kActionPrimary) || unity::Key::Down(unity::KeyCode::Escape)) {
    if (auto* rewards = unity::Newest<AnimatedRewardsScreenViewController>(); rewards && rewards->IsActive()) {
      rewards->GoBackToLastSection();
      return true;
    }
  }

  FleetPress pressed{
      .primary     = Shortcut::IsDown(Action::kActionPrimary),
      .secondary   = Shortcut::IsDown(Action::kActionSecondary),
      .queue       = Shortcut::IsDown(Action::kActionQueue),
      .queue_clear = Shortcut::IsDown(Action::kActionQueueClear),
      // With disable_preview_recall, recall only works while no target card is open.
      .recall =
          Shortcut::IsDown(Action::kActionRecall) && (!Config::Get().ui.disable_preview_recall || !TargetViewerShown()),
      .recall_cancel = Shortcut::IsDown(Action::kActionRecallCancel),
      .repair        = Shortcut::IsDown(Action::kActionRepair),
  };
  if ((pressed.Any() || replayed) && Hub::IsInSystemOrGalaxyOrStarbase() && !Hub::IsInChat()) {
    if (pressed.Any())
      ActOnSelectedFleet(pressed);
    else if (replayed)
      ActOnSelectedFleet({.primary = replayed->retry.primary, .queue = replayed->retry.queue, .retry = true},
                         &*replayed);
  }

  const bool mining_cycled = Shortcut::IsDown(Action::kCycleMiningPreview) && InspectOccupiedNode();
  if (!mining_cycled && Shortcut::IsDown(Action::kActionView))
    ToggleTargetCargo();
  if (show_cargo_frames > 0)
    ShowPendingTargetCargo();
  return false;
}

void InstallFleetActions()
{
  il2cpp::HookSet hooks("FleetActions");
  IL2CPP_STAGE(hooks, RewardsButtonWidget::Class::Method("OnDidBindContext"),
               RewardsButtonWidget_OnDidBindContext_Hook);
  IL2CPP_STAGE(hooks, PreScanTargetWidget::Class::Method("ShowWithFleet"), PreScanTargetWidget_ShowWithFleet_Hook);
  hooks.Commit();
}

const Feature kQueueSwitch{"QueueSwitch", &Config::Patches::testpatches, InstallQueueSwitch};
const Feature kQueueCapacityOverride{"QueueCapacityOverride", &Config::Patches::testpatches,
                                      InstallQueueCapacityOverride};
const Feature kFleetStatusEffects{"FleetStatusEffects", &Config::Patches::testpatches, InstallFleetStatusEffects};
// Frame work only, installed with the hotkeys it was introduced with.
const Feature kAbilityButtons{"AbilityButtons", &Config::Patches::hotkeyhooks, nullptr, AbilityButtonsFrame};

const Feature kOccupiedNodeInspection{"OccupiedNodeInspection", &Config::Patches::hotkeyhooks, nullptr,
                                      OccupiedInspectionFrame};
