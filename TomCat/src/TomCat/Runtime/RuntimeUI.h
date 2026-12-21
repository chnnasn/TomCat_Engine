#pragma once

#include "TomCat/Core/UUID.h"
#include "TomCat/Renderer/Font.h"
#include "TomCat/Scene/Components.h"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string_view>
#include <vector>

#include "TomCat/Scene/SceneWorld.h"
#include <glm/glm.hpp>

namespace TomCat {

	class Entity;
	class Scene;

	struct UIRect
	{
		float X = 0.0f;
		float Y = 0.0f;
		float Width = 0.0f;
		float Height = 0.0f;

		bool IsEmpty() const { return Width <= 0.0f || Height <= 0.0f; }
		bool Contains(const glm::vec2& point) const;
		glm::vec4 ToVector() const { return { X, Y, Width, Height }; }
		static UIRect Intersect(const UIRect& first, const UIRect& second);
	};

	struct TextGlyphQuad
	{
		uint32_t Codepoint = 0;
		UIRect Rect;
		glm::vec2 UVMin{ 0.0f };
		glm::vec2 UVMax{ 0.0f };
		bool UsesFallback = false;
		// Byte offset of the glyph's cluster into the utf8 view passed to
		// TextLayoutEngine::Build, so rich-text spans can resolve per glyph.
		size_t SourceBegin = 0;
	};

	struct UIImageGeometry
	{
		UIRect Rect;
		glm::vec2 UVMin{ 0.0f };
		glm::vec2 UVMax{ 1.0f };
	};

	struct TextLayoutResult
	{
		float Width = 0.0f;
		float Height = 0.0f;
		uint32_t LineCount = 0;
		std::vector<TextGlyphQuad> Glyphs;
        std::map<size_t, glm::vec2> Carets;
	};

	class TextLayoutEngine final
	{
	public:
		// Results are memoized in a bounded LRU keyed by every input, including
		// the immutable atlas identity and content hash.
		static TextLayoutResult Build(const FontAtlasData& atlas,
			std::string_view utf8, float fontSize, float maximumWidth,
			TextAlignment alignment, float lineSpacing = 1.0f);
		static TextLayoutResult BuildUncached(const FontAtlasData& atlas,
			std::string_view utf8, float fontSize, float maximumWidth,
			TextAlignment alignment, float lineSpacing = 1.0f);
		struct CacheStats { uint64_t Hits = 0, Misses = 0; size_t Entries = 0; };
		static CacheStats GetCacheStats();
		static void ClearCache();
	};

	// Minimal rich-text color markup shared by UIText and TextRenderer, in the
	// spirit of Unity's TMP tags. Only well-formed tags are consumed:
	// <color=#RRGGBB> and <color=#RRGGBBAA> open a span (tag and hex are
	// case-insensitive), </color> closes the most recent span, and an unclosed
	// span runs to the end of the string. Nested spans restore the enclosing
	// color when they close. Everything else - malformed tags included -
	// renders as literal text. A span's color replaces the component color
	// while it is active; it never multiplies into it.
	struct RichTextStyleSpan
	{
		size_t Begin = 0;
		size_t End = 0;
		glm::vec4 Color{ 1.0f };
		bool Bold = false;
		float SizeScale = 1.0f;
		std::string LinkId;
	};

	struct RichTextInlineIcon
	{
		size_t VisibleOffset = 0;
		std::string Name;
		float SizeScale = 1.0f;
	};

	struct RichTextMarkup
	{
		// Tags stripped, literal text kept, ready for shaping.
		std::string Visible;
		// Non-overlapping byte ranges into Visible with their resolved colors.
		std::vector<std::pair<std::pair<size_t, size_t>, glm::vec4>> Spans;
		// Rich style spans (color, bold, font size scale, interactive link id).
		std::vector<RichTextStyleSpan> StyleSpans;
		// Inline icons positioned at visible byte offsets.
		std::vector<RichTextInlineIcon> InlineIcons;
		// Maps each visible byte index back to its source byte offset in the original string.
		std::vector<size_t> VisibleToSourceOffset;
		bool HasSpans() const { return !Spans.empty() || !StyleSpans.empty() || !InlineIcons.empty(); }
	};

	RichTextMarkup ParseRichTextColorTags(std::string_view text,
		const glm::vec4& baseColor);
	glm::vec4 RichTextColorAt(const RichTextMarkup& markup, size_t byteOffset,
		const glm::vec4& baseColor);
	RichTextStyleSpan RichTextStyleAt(const RichTextMarkup& markup, size_t byteOffset,
		const glm::vec4& baseColor);

	struct RuntimeUIClipRegion
	{
		UIRect Rectangle;
		glm::mat4 Transform{ 1.0f };
		UIMaskShape Shape = UIMaskShape::Rect;
		float CornerRadius = 0.0f;

		bool ContainsLocalPoint(const glm::vec2& localPoint) const;
	};

	enum class UINavigationDirection : uint8_t
	{
		Up = 0,
		Down,
		Left,
		Right
	};

	struct WorldCanvasHit
	{
		bool Hit = false;
		UUID CanvasEntity{ 0 };
		UUID HitElement{ 0 };
		glm::vec2 CanvasLocalPoint{ 0.0f };
		float Distance = 0.0f;
	};

	struct RuntimeUILayoutSnapshot
	{
		uint32_t ViewportWidth = 0;
		uint32_t ViewportHeight = 0;
		float DPI = 96.0f;
		std::map<UUID, UIRect> Rectangles;
		// Layout-space compatibility/diagnostic rectangles. Transformed rendering
		// and hit testing use ClipRegions, where every mask keeps its own transform.
		std::map<UUID, UIRect> Clips;
		std::map<UUID, float> Scales;
		// Maps the authored, unrotated screen rectangle into its accumulated
		// RectTransform rotation/scale space. Translation remains anchor driven.
		std::map<UUID, glm::mat4> Transforms;
		// Ordered ancestor masks in the coordinate space where each mask was
		// authored. Rendering and hit testing apply every region after transforms,
		// so a rotated child remains clipped by its parent's visible rectangle.
		std::map<UUID, std::vector<RuntimeUIClipRegion>> ClipRegions;
		std::vector<UUID> RenderOrder;
		std::vector<std::string> LayoutDiagnostics;
	};

	enum class RuntimeUIVisibilityMode : uint8_t
	{
		Gameplay = 0,
		Editor
	};

	// Deterministic, viewport-local input used by both the live ScriptEngine
	// snapshot and headless regressions. PointerPosition uses a top-left origin.
	struct RuntimeUIInputFrame
	{
		glm::vec2 PointerPosition{ -1.0f, -1.0f };
		bool WindowFocused = true;
		bool MousePressed = false;
		bool MouseHeld = false;
		bool MouseReleased = false;
		glm::vec2 ScrollDelta{ 0.0f };
		std::string TextInput;
        bool Composing = false;
        std::string Preedit;
        uint32_t PreeditCaret = 0;
		bool Backspace = false;
		bool Delete = false;
		bool CaretLeft = false;
		bool CaretRight = false;
		bool CaretHome = false;
		bool CaretEnd = false;
		bool SelectAll = false;
		bool ExtendSelection = false;
		bool Cancel = false;
		bool FocusNext = false;
		bool FocusPrevious = false;
		bool Copy = false;
		bool Cut = false;
		bool Paste = false;
		std::string ClipboardText;
		// Live input binds the platform clipboard; tests can supply an isolated sink.
		std::function<bool(const std::string&)> WriteClipboard;
		// Zero treats each injected frame as a distinct transaction. Live updates
		// carry Input's display frame ID to avoid replaying text on repeated Update.
		uint64_t DisplayFrame = 0;
		bool KeyboardMoveNext = false;
		bool KeyboardMoveNextHeld = false;
		bool KeyboardMoveNextReleased = false;
		bool KeyboardMovePrevious = false;
		bool KeyboardMovePreviousHeld = false;
		bool KeyboardMovePreviousReleased = false;
		bool KeyboardSubmit = false;
		bool KeyboardSubmitHeld = false;
		bool KeyboardSubmitReleased = false;
		bool GamepadMoveNext = false;
		bool GamepadMoveNextHeld = false;
		bool GamepadMoveNextReleased = false;
		bool GamepadMovePrevious = false;
		bool GamepadMovePreviousHeld = false;
		bool GamepadMovePreviousReleased = false;
		bool GamepadSubmit = false;
		bool GamepadSubmitHeld = false;
		bool GamepadSubmitReleased = false;
		bool NavUp = false;
		bool NavDown = false;
		bool NavLeft = false;
		bool NavRight = false;
	};

	class RuntimeUISystem final
	{
	public:
		// Screen-space Canvas content is authored on a stable plane in Scene view.
		// Keeping the conversion public gives editor gizmos, framing, rendering and
		// regression tests one shared coordinate contract.
		static constexpr float EditorCanvasPixelsPerUnit = 100.0f;
		static glm::mat4 GetEditorCanvasTransform(
			const glm::vec2& referenceResolution);
		// Diagnostics: actual layout builds, excluding snapshot reuse.
		static uint64_t GetLayoutBuildCount();
		// Registry-owned cache. Direct component writes are detected before reuse.
		// Shared ownership keeps a caller's snapshot valid across nested callbacks.
		static std::shared_ptr<const RuntimeUILayoutSnapshot> AcquireLayout(Scene& scene,
			TomCat::SceneWorld& registry, uint32_t viewportWidth, uint32_t viewportHeight,
			float dpi = 96.0f,
			RuntimeUIVisibilityMode visibility = RuntimeUIVisibilityMode::Gameplay);
		static RuntimeUILayoutSnapshot BuildLayout(Scene& scene,
			TomCat::SceneWorld& registry, uint32_t viewportWidth,
			uint32_t viewportHeight, float dpi = 96.0f,
			RuntimeUIVisibilityMode visibility = RuntimeUIVisibilityMode::Gameplay);
		static RuntimeUILayoutSnapshot BuildLayout(Scene& scene,
			uint32_t viewportWidth, uint32_t viewportHeight, float dpi = 96.0f,
			RuntimeUIVisibilityMode visibility = RuntimeUIVisibilityMode::Gameplay);
		static RuntimeUILayoutSnapshot BuildEditorLayout(Scene& scene,
			TomCat::SceneWorld& registry,
			RuntimeUIVisibilityMode visibility = RuntimeUIVisibilityMode::Editor);
		static RuntimeUILayoutSnapshot BuildEditorLayout(Scene& scene,
			RuntimeUIVisibilityMode visibility = RuntimeUIVisibilityMode::Editor);
		static glm::vec2 MapPointerToViewport(const glm::vec2& screenPosition,
			const glm::vec2& viewportOrigin,
			const glm::vec2& screenToFramebufferScale = glm::vec2(1.0f));
		static bool BuildImageGeometry(const UIRect& rectangle,
			const UIRect& clip, float sourceAspect, const glm::vec2& uvMin,
			const glm::vec2& uvMax, bool preserveAspect, UIImageGeometry& output);
		static std::vector<UIImageGeometry> BuildSlicedImageGeometry(
			const UIRect& rectangle, float sourceWidth, float sourceHeight,
			const glm::vec2& uvMin, const glm::vec2& uvMax,
			const glm::vec4& borderLBRT, bool fillCenter = true);
		static std::string HitTestRichTextLink(const RichTextMarkup& markup,
			const TextLayoutResult& layout, const glm::vec2& origin,
			const glm::vec2& point);
		static UUID FindSpatialNavigationTarget(const RuntimeUILayoutSnapshot& layout,
			Scene& scene, UUID currentId, UINavigationDirection direction,
			const std::vector<Entity>& candidates);
		static void PushModalFocusScope(Scene& scene, UUID modalRootId);
		static void PopModalFocusScope(Scene& scene);
		static glm::mat4 BuildWorldCanvasTransform(Scene& scene, Entity canvasEntity,
			const Canvas& canvas);
		static WorldCanvasHit RaycastWorldCanvas(Scene& scene, Entity canvasEntity,
			const glm::vec3& rayOrigin, const glm::vec3& rayDirection,
			float maxOcclusionDistance = 1.0e9f,
			RuntimeUIVisibilityMode visibility = RuntimeUIVisibilityMode::Gameplay);
		static void RenderWorldCanvases(Scene& scene, const glm::mat4& viewProjection,
			RuntimeUIVisibilityMode visibility = RuntimeUIVisibilityMode::Gameplay);
		static void Reset(TomCat::SceneWorld& registry);
		// Freeze whether Runtime UI owns the fixed input batch that is active on
		// ScriptEngine. Call this after BeginFixedStep and before managed actions.
		// Repeated calls before the next display Update are intentionally idempotent
		// so every catch-up substep observes the same capture decision.
		static void PrepareFixedInputCapture(Scene& scene,
			uint32_t viewportWidth, uint32_t viewportHeight, float dpi = 96.0f,
			glm::vec2 viewportOrigin = glm::vec2(0.0f),
			glm::vec2 screenToFramebufferScale = glm::vec2(1.0f));
		// Deterministic overload for headless regression coverage. This only
		// publishes the fixed capture snapshot; it never dispatches UI events or
		// mutates focus, pressed, hover, click, or control ownership state.
		static void PrepareFixedInputCaptureWithInput(Scene& scene,
			uint32_t viewportWidth, uint32_t viewportHeight, float dpi,
			const RuntimeUIInputFrame& input);
		static void Update(Scene& scene, TomCat::SceneWorld& registry,
			uint32_t viewportWidth, uint32_t viewportHeight, float dpi = 96.0f,
			glm::vec2 viewportOrigin = glm::vec2(0.0f),
			glm::vec2 screenToFramebufferScale = glm::vec2(1.0f));
		static void UpdateWithInput(Scene& scene, TomCat::SceneWorld& registry,
			uint32_t viewportWidth, uint32_t viewportHeight, float dpi,
			const RuntimeUIInputFrame& input);
		static void UpdateWithInput(Scene& scene, uint32_t viewportWidth,
			uint32_t viewportHeight, float dpi, const RuntimeUIInputFrame& input);
		static void RenderWorldText(Scene& scene, TomCat::SceneWorld& registry,
			RuntimeUIVisibilityMode visibility = RuntimeUIVisibilityMode::Gameplay);
		static void RenderWorldText(Scene& scene,
			RuntimeUIVisibilityMode visibility = RuntimeUIVisibilityMode::Gameplay);
		static void RenderScreen(Scene& scene, TomCat::SceneWorld& registry,
			uint32_t viewportWidth, uint32_t viewportHeight, float dpi = 96.0f,
			RuntimeUIVisibilityMode visibility = RuntimeUIVisibilityMode::Gameplay);
		static void RenderScreen(Scene& scene, uint32_t viewportWidth,
			uint32_t viewportHeight, float dpi = 96.0f,
			RuntimeUIVisibilityMode visibility = RuntimeUIVisibilityMode::Gameplay);
		static void RenderEditorCanvas(Scene& scene, TomCat::SceneWorld& registry,
			const glm::mat4& editorViewProjection,
			RuntimeUIVisibilityMode visibility = RuntimeUIVisibilityMode::Editor);
		static void RenderEditorCanvas(Scene& scene,
			const glm::mat4& editorViewProjection,
			RuntimeUIVisibilityMode visibility = RuntimeUIVisibilityMode::Editor);

		static bool IsGameplayInputCaptured();
		// Resolves the nearest enabled localization scope, then its fallback locale.
		// Missing keys retain the authored UIText.Text value.
		static std::string ResolveText(Scene& scene, Entity entity);
		static bool SetSliderValue(Entity entity, float value);
		static bool WasButtonClicked(Entity entity);
		static uint64_t GetButtonClickSerial(Entity entity);
		static bool FocusButton(Scene& scene, TomCat::SceneWorld& registry, Entity entity);
		static bool FocusButton(Scene& scene, Entity entity);
	private:
		static RuntimeUILayoutSnapshot BuildLayoutUncached(Scene& scene,
			TomCat::SceneWorld& registry, uint32_t viewportWidth, uint32_t viewportHeight,
			float dpi, RuntimeUIVisibilityMode visibility);
	};

}
