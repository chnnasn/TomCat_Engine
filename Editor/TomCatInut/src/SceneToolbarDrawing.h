#pragma once
#include "EditorPlayToolbar.h"
#include "EditorVisuals.h"
#include <cmath>
namespace TomCat {
inline float SceneToolbarScale() { return ImGui::GetFontSize()/EditorStyle::FontSize; }
inline float SceneToolbarPadding() { return 2.0f*SceneToolbarScale(); }
inline float SceneToolbarHandleWidth() { return 20.0f*SceneToolbarScale(); }
inline float SceneToolbarItemGap() { return 4.0f*SceneToolbarScale(); }
inline float SceneToolbarDockGap() { return 4.0f*SceneToolbarScale(); }
inline float SceneModeButtonWidth() { return 92.0f*SceneToolbarScale(); }
inline float SceneTransformButtonWidth() { return 28.0f*SceneToolbarScale(); }
inline float SceneModeToolbarWidth() { return 216.0f*SceneToolbarScale(); }
inline float SceneTransformToolbarWidth() { return 152.0f*SceneToolbarScale(); }
inline void DrawSceneToolbarIcon(ImDrawList* draw, const Ref<EditorIconSet>& icons,
  EditorIcon icon, const ImVec2& minimum, const ImVec2& maximum) {
  DrawEditorGlyph(draw,icons,icon,minimum,maximum);
}
}
