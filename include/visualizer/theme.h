#ifndef CRIX_THEME_H
#define CRIX_THEME_H

#include <imgui.h>

// Shared ImGui colour tokens for the CRIX chrome (panels, buttons, labels).
// World-space canvas colours live with the layout code (layout_builders.cpp).
namespace theme {

inline constexpr ImVec4 Accent     = ImVec4(0.337f, 0.710f, 0.940f, 1.0f); // cyan labels / headings
inline constexpr ImVec4 Blue       = ImVec4(0.110f, 0.560f, 0.920f, 1.0f); // primary / active
inline constexpr ImVec4 Red        = ImVec4(0.957f, 0.278f, 0.340f, 1.0f); // errors / mutations
inline constexpr ImVec4 Teal       = ImVec4(0.306f, 0.788f, 0.690f, 1.0f); // types / success
inline constexpr ImVec4 ButtonIdle = ImVec4(0.185f, 0.200f, 0.235f, 1.0f); // inactive toggle

// Button whose background shows an on/off state. Returns true when clicked.
inline bool ToggleButton(const char *label, bool on, const ImVec4 &onColor,
                         const ImVec2 &size = ImVec2(0, 0)) {
  ImGui::PushStyleColor(ImGuiCol_Button, on ? onColor : ButtonIdle);
  bool clicked = ImGui::Button(label, size);
  ImGui::PopStyleColor();
  return clicked;
}

} // namespace theme

#endif // CRIX_THEME_H
