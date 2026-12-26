#pragma once

#include <array>
#include <cstdint>

namespace haven
{
// Accept, Cancel, Rotate, Remove. The game owns native confirmation and cancellation.
constexpr std::array<bool, 4> ActionButtons(bool editing, bool selected, bool native)
{
  if (native) return {false, false, true, false};
  return {editing, editing, editing, selected && !editing};
}

struct PlacementFeedback {
  bool accept, blocked, showParticles;
};

constexpr PlacementFeedback Feedback(bool editing, bool visible, bool free)
{
  const bool blocked = editing && visible && !free;
  return {editing && visible && free, blocked, visible && !blocked};
}

// A decoration selection can dismiss a building menu, never a pending deployment.
constexpr bool DismissBuilding(bool decoration, bool nativePlacement, bool hasSelection, bool menuVisible)
{
  return decoration && !nativePlacement && (hasSelection || menuVisible);
}

constexpr float ActionSlot(int index, bool editing, bool native)
{
  return native ? 1.f : editing ? static_cast<float>(index) - 1.f : 0.f;
}

// The first placement owns map input until it ends.
constexpr bool BlockMapPress(bool localEditing, bool grabbingGate, bool nativePlacement)
{
  return !nativePlacement && (localEditing || grabbingGate);
}

struct PreviewRotation {
  int64_t id = 0;
  int degrees = 0;
  bool changed = false;

  void Begin(int64_t building, int saved)
  {
    if (id == building) return;
    id = building;
    degrees = saved;
    changed = false;
  }

  void Rotate()
  {
    degrees = (degrees + 90) % 360;
    changed = true;
  }
};

// Keep the pixel offset to the projected base. Only the drop target is quantized.
struct GateGrab {
  float dx = 0, dy = 0;

  void Start(float pointerX, float pointerY, float baseX, float baseY)
  {
    dx = baseX - pointerX;
    dy = baseY - pointerY;
  }

  std::array<float, 2> Base(float pointerX, float pointerY) const
  {
    return {pointerX + dx, pointerY + dy};
  }
};

struct DecorationSelection {
  int32_t index = -1;
  bool armed = false;
  float startX = 0, startY = 0;

  // Only a new press on an already selected decoration can start a drag.
  void Press(int32_t hit, float x, float y)
  {
    Arm(hit >= 0 && hit == index, x, y);
    index = hit;
  }

  // A fixed preview is already selected. Only grabbing its footprint can reposition it.
  void Arm(bool onPreview, float x, float y)
  {
    armed = onPreview;
    startX = x;
    startY = y;
  }

  bool BeginDrag(bool held, float x, float y, float thresholdSquared = 36.f)
  {
    if (!held) armed = false;
    const float dx = x - startX, dy = y - startY;
    if (!armed || dx * dx + dy * dy < (thresholdSquared > 0 ? thresholdSquared : 36.f)) return false;
    armed = false;
    return true;
  }
};
}
