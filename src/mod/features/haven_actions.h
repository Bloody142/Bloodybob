#pragma once

#include "game/haven.h"

void UpdateHavenDecorationName(unity::RectTransform* button, PlanetaryActionsWidget* widget,
                               std::string_view name);

void AddHavenActionCaption(unity::RectTransform* button, unity::Transform* source, unity::Transform* fallback,
                           std::string_view caption, bool useSourceText);

// The action widget is shared by the selection arc and the placement dialog.
// Observe its visual and building ID without retaining the game's action delegates.
struct HavenActions {
  il2cpp::GcHandle widget, visual;
  int64_t building = 0;
  bool placing = false;
};

inline HavenActions& CurrentHavenActions()
{
  static auto& actions = *new HavenActions;
  return actions;
}
