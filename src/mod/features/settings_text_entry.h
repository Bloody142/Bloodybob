#pragma once

// The Mod Settings pages' text box: a popup where the player types a value.

#include <il2cpp/il2cpp.h>
#include <unity/ui.h>

#include <functional>
#include <optional>
#include <string>

struct TextEntry {
  std::string title, value;
  // Shown under the box until the text is refused.
  std::string help;
  // Why the text cannot be used; empty when it can.
  std::function<std::string(const std::string&)> refuse;
  // A third button, when it has a name, that fills the box: `fill` is called with true when the button is pressed and
  // then with false every frame, and the box takes any text it returns.
  std::string                                           fill_label;
  std::function<std::optional<std::string>(bool press)> fill;
  // Saves the text. False when it could not be saved, which leaves the popup open.
  std::function<bool(const std::string&)> save;
};

// A single-line field on a custom dialog.
unity::TMP_InputField* AddDialogInput(unity::Transform* parent, il2cpp::Object* font, unity::Vector2 size,
                                      unity::Vector2 position, float point_size);

// Opens the popup over the Settings screen that `row`, a component of one of its rows, is on. False when another is
// open.
bool OpenTextEntry(unity::Component* row, TextEntry entry);
// Follows the typed text and the Enter and Escape keys.
void TextEntryFrame();
