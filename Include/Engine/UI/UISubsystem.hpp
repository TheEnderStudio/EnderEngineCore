#pragma once

#include <Core/Subsystem.hpp>
#include <Rendering/Render2DSubsystem.hpp>

#include <functional>

EE_NAMESPACE_UI_BEGIN

/**
 * @brief Frame stage at which a UI surface is rendered.
 *
 * The phase is data on the surface, not a hardcoded pass: surfaces are sorted
 * by (phase, zOrder) and every phase is drawn by a single
 * UISubsystem::render(phase, target) call from the pipeline tail.
 */
enum class UIPhase : UInt32 {
	BeforePostProcess = 0, ///< Drawn into the HDR scene target before the post-process stack.
	AfterPostProcess = 1,  ///< Drawn into the final swap-chain target after post-processing.
};

/**
 * @brief Opaque handle identifying a UI surface.
 *
 * A default-constructed handle is invalid (generation == 0). Handles are
 * invalidated when the surface is destroyed; stale handles are rejected by
 * every UISubsystem method.
 */
struct UISurfaceId {
	UInt32 index = 0;      ///< Slot index (internal).
	UInt32 generation = 0; ///< Slot generation; 0 = invalid handle.

	/// @return true if the handle was produced by createSurface().
	EE_NODISCARD bool isValid() const { return generation != 0; }

	/// @return true if the handle was produced by createSurface().
	EE_NODISCARD explicit operator bool() const { return isValid(); }

	friend bool operator==(const UISurfaceId& a, const UISurfaceId& b) {
		return a.index == b.index && a.generation == b.generation;
	}
	friend bool operator!=(const UISurfaceId& a, const UISurfaceId& b) { return !(a == b); }
};

/**
 * @brief Description of one independent UI surface.
 *
 * Each surface owns its own RmlUi context (and therefore its own documents,
 * focus and mouse state). Surfaces are rendered in ascending (phase, zOrder)
 * order and receive input in the reverse order (topmost first).
 *
 * Coordinate conventions:
 *  - position and size are in target (window) pixels. position is the
 *    top-left corner of the surface inside the window.
 *  - size components <= 0 mean "full window" in that axis; the effective size
 *    tracks UISubsystem::setScreenSize().
 *  - scale is the DIP -> pixel ratio. The RmlUi context is laid out in DIPs:
 *    its dimensions are round(effectivePixelSize / scale). At scale 1 a
 *    24px font is 24 target pixels; at scale 2 it is 48 target pixels.
 */
struct UISurfaceDesc {
	String name;                           ///< Unique surface name (also used to name the RmlUi context).
	UIPhase phase = UIPhase::AfterPostProcess; ///< Frame stage the surface is rendered in.
	Int32 zOrder = 0;                      ///< Order inside the phase; higher draws later (on top).
	bool visible = true;                   ///< Hidden surfaces are neither drawn nor given input.
	bool acceptsInput = true;              ///< When false the surface is drawn but skipped by input routing.
	Vec2 position = Vec2(0.0f);            ///< Top-left offset in target pixels (0,0 = top-left of the window).
	Vec2 size = Vec2(0.0f);                ///< Size in target pixels; <= 0 in an axis means the full window.
	F32 scale = 1.0f;                      ///< DIP -> pixel scale (must be > 0).
};

/**
 * @brief Engine-owned key identifiers accepted by processKeyDown()/processKeyUp().
 *
 * These are stable, engine-defined values (not backend constants); the UI
 * implementation maps them to whatever the UI backend uses internally. Pass
 * them as UInt32 to processKeyDown()/processKeyUp().
 *
 * Modifier state (Ctrl/Shift/Alt/Meta/CapsLock) is tracked internally from the
 * modifier key events routed through processKeyDown()/processKeyUp(), so
 * forward those keys as well when text-editing shortcuts are wanted. CapsLock
 * toggles on each CapsLock key-down.
 */
enum class UIKey : UInt32 {
	Unknown = 0,
	Space = 1,
	Num0 = 2, Num1 = 3, Num2 = 4, Num3 = 5, Num4 = 6, Num5 = 7, Num6 = 8, Num7 = 9, Num8 = 10, Num9 = 11,
	A = 12, B = 13, C = 14, D = 15, E = 16, F = 17, G = 18, H = 19, I = 20, J = 21, K = 22, L = 23, M = 24,
	N = 25, O = 26, P = 27, Q = 28, R = 29, S = 30, T = 31, U = 32, V = 33, W = 34, X = 35, Y = 36, Z = 37,
	Backspace = 40,  ///< Backspace key (text editing).
	Tab = 41,
	Enter = 42,      ///< Return / Enter key (text submit, form submit).
	NumPadEnter = 43,
	Escape = 44,
	PageUp = 45,
	PageDown = 46,
	End = 47,
	Home = 48,
	Left = 49,
	Up = 50,
	Right = 51,
	Down = 52,
	Insert = 53,
	Delete = 54,
	CapsLock = 55,
	F1 = 60, F2 = 61, F3 = 62, F4 = 63, F5 = 64, F6 = 65,
	F7 = 66, F8 = 67, F9 = 68, F10 = 69, F11 = 70, F12 = 71,
	NumLock = 72,
	ScrollLock = 73,
	LeftShift = 80, RightShift = 81,
	LeftCtrl = 82, RightCtrl = 83,
	LeftAlt = 84, RightAlt = 85,
	LeftMeta = 86, RightMeta = 87,
};

/// @brief Mouse button indices accepted by processMouseButton().
enum class UIMouseButton : UInt32 {
	Left = 0,   ///< Primary button.
	Right = 1,  ///< Secondary button.
	Middle = 2, ///< Middle button.
};

/**
 * @brief RmlUi-backed UI subsystem, hidden behind a renderer-agnostic facade.
 *
 * The custom UI controls were replaced by RmlUi 6.3 documents (RML/RCSS). No
 * RmlUi type or header is exposed here: all RmlUi integration lives privately
 * under Source/Engine/UI/. A surface is an independent RmlUi context rendered
 * by Rendering::Render2DSubsystem.
 *
 * Usage:
 *  - initialize(&render2d, width, height) after Render2D has a device/context.
 *  - createSurface() for each independent UI (e.g. HUD and menu), then
 *    loadDocument()/setText()/setClass()/add*Listener() to build it.
 *  - processMouseMove/processMouseButton/processMouseWheel/processKeyDown/
 *    processKeyUp/processTextInput from the window callbacks, in target
 *    (framebuffer) pixels, before update().
 *  - the pipeline tail calls update(deltaTime) once per frame and
 *    render(phase, target) for every phase it owns.
 *
 * Callbacks registered through add*Listener() are queued when RmlUi raises the
 * event and dispatched inside update(), never re-entrantly from an input call
 * or a destructor, so callbacks may freely call setText()/setSurfaceVisible()/
 * destroySurface().
 *
 * Localization: SystemInterface::TranslateString() forwards every raw RML text
 * node to the translator installed with setTranslator(). RmlUi 6.3 has no
 * re-translate API (translation happens at parse time), so call
 * reloadDocuments()/reloadAllDocuments() after switching language. Reloading
 * re-loads the recorded RML paths, re-attaches listeners and re-applies the
 * setText()/setClass()/setValue() overrides that were set before the reload.
 *
 * Fonts: initialize() loads "msyh.ttc" through the FileInterface (disk and
 * resource archive) with the explicit family "EnderUI" and registers it as a
 * fallback face. Use `font-family: EnderUI;` in RCSS (e.g. on `body`).
 *
 * Threading: all methods must be called on the main/render thread.
 */
class EE_API UISubsystem : public Subsystem {
public:
	/// @brief Construct an uninitialized UISubsystem (safe without initialize()).
	UISubsystem();
	/// @brief Destroy the UISubsystem; shuts RmlUi down if still initialized.
	~UISubsystem() override;

	EE_NO_COPY(UISubsystem)
	EE_NO_MOVE(UISubsystem)

	// ---------------------------------------------------------------
	// Lifetime / layout
	// ---------------------------------------------------------------

	/**
	 * @brief Initialize RmlUi and bind the UI to a Render2DSubsystem.
	 *
	 * Requires the 2D renderer to have been initialized with a device and
	 * context (the UI creates its textures through Render2DSubsystem::getDevice()).
	 * RmlUi is initialized once globally; only one UISubsystem may be
	 * initialized at a time. Call shutdown() before the renderer/device is torn
	 * down.
	 *
	 * @param r2d     2D renderer used for all UI drawing and texture uploads.
	 * @param screenW Window/target width in pixels.
	 * @param screenH Window/target height in pixels.
	 */
	void initialize(Rendering::Render2DSubsystem* r2d, UInt32 screenW, UInt32 screenH);

	/**
	 * @brief Update the window size in pixels.
	 *
	 * Surfaces with size 0 (full window) resize their RmlUi context accordingly;
	 * explicit-size surfaces keep their pixel size. Does not touch Render2D.
	 */
	void setScreenSize(UInt32 w, UInt32 h);

	// ---------------------------------------------------------------
	// Surfaces
	// ---------------------------------------------------------------

	/**
	 * @brief Create an independent UI surface (its own RmlUi context).
	 * @param desc Surface description; name must be non-empty and unique.
	 * @return A handle, or an invalid handle on failure (also logs the reason).
	 * @note Requires initialize() to have succeeded first.
	 */
	UISurfaceId createSurface(const UISurfaceDesc& desc);

	/// @brief Destroy a surface, its context, documents, listeners and overrides. Invalidates the handle.
	void destroySurface(UISurfaceId surface);

	/// @brief Show or hide a surface. Hidden surfaces are neither drawn nor given input.
	bool setSurfaceVisible(UISurfaceId surface, bool visible);

	/// @brief Change the z-order inside the surface's phase; re-sorts the draw/input order.
	bool setSurfaceZOrder(UISurfaceId surface, Int32 zOrder);

	/// @brief Allow or block input routing to a surface (it is still drawn).
	bool setSurfaceAcceptsInput(UISurfaceId surface, bool acceptsInput);

	/// @brief Find a surface by name.
	/// @return The surface handle, or an invalid handle when no surface has that name.
	EE_NODISCARD UISurfaceId findSurface(const String& name) const;

	// ---------------------------------------------------------------
	// Documents
	// ---------------------------------------------------------------

	/**
	 * @brief Load an RML document into a surface's context.
	 *
	 * The path is resolved by the private FileInterface: disk relative to the
	 * working directory (and an "Assets/" fallback), then the mounted
	 * ResourcesManager archive (full path, then basename). Several documents may
	 * be loaded on the same surface; they are all recorded and reloaded by
	 * reloadDocuments().
	 *
	 * @return true when the document was loaded; false (with a log) otherwise.
	 */
	bool loadDocument(UISurfaceId surface, const String& rmlPath);

	/**
	 * @brief Unload and reload all documents of one surface.
	 *
	 * Used after a language switch because RmlUi translates text while parsing.
	 * Detaches and re-attaches this surface's listeners and re-applies its
	 * setText()/setClass()/setValue() overrides. Surface visibility, z-order and
	 * the listener/override tables themselves are preserved. The RML paths are
	 * reloaded in the order they were first loaded.
	 *
	 * @return true when every recorded document reloaded successfully.
	 */
	bool reloadDocuments(UISurfaceId surface);

	/// @brief reloadDocuments() for every live surface, in draw order.
	void reloadAllDocuments();

	// ---------------------------------------------------------------
	// Element model access
	// ---------------------------------------------------------------

	/**
	 * @brief Replace an element's text content with plain text.
	 *
	 * The text is XML-escaped first, so it is shown literally (no RML parsing).
	 * The override is remembered and re-applied after reloadDocuments().
	 * @return false when the surface or element does not exist.
	 */
	bool setText(UISurfaceId surface, const char* elementId, const String& text);

	/**
	 * @brief Add or remove a CSS class on an element.
	 *
	 * The override is remembered and re-applied after reloadDocuments().
	 * @return false when the surface or element does not exist.
	 */
	bool setClass(UISurfaceId surface, const char* elementId, const char* cls, bool on);

	/**
	 * @brief Read the current value of a form control (e.g. an `<input>`).
	 *
	 * For form controls this is RmlUi's ElementFormControl::GetValue(); for
	 * other elements the "value" attribute, or an empty string if absent.
	 * @return The value, or an empty string when the surface/element is missing.
	 */
	EE_NODISCARD String getValue(UISurfaceId surface, const char* elementId) const;

	/**
	 * @brief Set the value of a form control (e.g. an `<input>`).
	 *
	 * Sets RmlUi's form-control value (its "value" attribute). The override is
	 * remembered and re-applied after reloadDocuments(). Like RmlUi's SetValue(),
	 * a programmatic value change does not dispatch the user "change"/submit
	 * events (RmlUi only dispatches those for user edits); use setText() for
	 * labels. Only form controls (`<input>`, `<textarea>`, `<select>`) have a
	 * settable UI value; use setText()/setClass() for other elements.
	 * @return false when the surface/element does not exist or the element is
	 *         not a form control.
	 */
	bool setValue(UISurfaceId surface, const char* elementId, const String& value);

	// ---------------------------------------------------------------
	// Element events
	// ---------------------------------------------------------------

	/**
	 * @brief Listen for RmlUi "click" (fired on mouse release over the element).
	 * @return A listener handle (> 0), or 0 on failure. removeListener() releases it.
	 * @note If the element is not loaded yet the listener is attached when a
	 *       document containing that id is loaded, and re-attached after
	 *       reloadDocuments().
	 */
	int addClickListener(UISurfaceId surface, const char* elementId, std::function<void()> callback);

	/**
	 * @brief Listen for RmlUi "change" events of an element (for `<input>`:
	 *        fires on every text modification and on Enter).
	 * @param callback Receives the control's current value.
	 * @return A listener handle (> 0), or 0 on failure.
	 */
	int addChangeListener(UISurfaceId surface, const char* elementId, std::function<void(const String& value)> callback);

	/**
	 * @brief Listen for submit of an element.
	 *
	 * For a single-line `<input>` this fires when Enter is pressed (RmlUi
	 * dispatches "change" with linebreak=true); it does not fire on blur or on
	 * ordinary edits. It also listens for RmlUi "submit" events on the element
	 * (e.g. a `<form>`), passing the first form control's value (or empty).
	 *
	 * @param callback Receives the submitted text.
	 * @return A listener handle (> 0), or 0 on failure.
	 */
	int addSubmitListener(UISurfaceId surface, const char* elementId, std::function<void(const String& value)> callback);

	/**
	 * @brief Generic event listener for any RmlUi event name (e.g. "submit",
	 *        "keydown", "mouseover").
	 *
	 * The payload is the event's "value" parameter when present, otherwise the
	 * target element's form-control value (or empty). Callbacks run in
	 * update(), like all other UI listeners.
	 *
	 * @return A listener handle (> 0), or 0 on failure.
	 */
	int addEventListener(UISurfaceId surface, const char* elementId, const char* eventName, std::function<void(const String& payload)> callback);

	/// @brief Remove a listener created by any add*Listener() call. Safe with 0 or a stale handle.
	void removeListener(int handle);

	// ---------------------------------------------------------------
	// Localization
	// ---------------------------------------------------------------

	/**
	 * @brief Install the translator used by RmlUi's TranslateString().
	 *
	 * RmlUi sends every raw RML text node to the translator verbatim (it does
	 * not use a special key syntax; `{{...}}` is reserved for RmlUi data
	 * bindings). If the translator returns a non-empty string, that string
	 * replaces the text and counts as one translation; returning an empty
	 * string leaves the raw text unchanged. Pass an empty std::function to
	 * disable translation.
	 *
	 * The generated LocalizedString objects in the demo can be bridged here
	 * without the engine depending on generated code, e.g.:
	 * @code
	 * ui.setTranslator([](const String& raw) -> String {
	 *     if (raw == "ui.hud.exit_button") return String(Ui::Hud::ExitButton.get());
	 *     return {};
	 * });
	 * @endcode
	 */
	void setTranslator(std::function<String(const String& rawText)> translator);

	// ---------------------------------------------------------------
	// Input routing (target/window pixels; call before update())
	// ---------------------------------------------------------------

	/**
	 * @brief Route a mouse move to the topmost input-accepting surface under the point.
	 * @param x Cursor x in target (window) pixels.
	 * @param y Cursor y in target (window) pixels.
	 * @return true if a surface received the move (pointer is over an input surface).
	 */
	bool processMouseMove(F32 x, F32 y);

	/// @brief Tell every context the mouse left the window; clears hover state.
	/// @return true if a surface had been receiving the mouse.
	bool processMouseLeave();

	/**
	 * @brief Route a mouse button transition to the surface that owns the pointer.
	 * @param button UIMouseButton value (0 = left, 1 = right, 2 = middle).
	 * @param down true = button pressed, false = button released.
	 * @return true if a surface received the event.
	 */
	bool processMouseButton(UInt32 button, bool down);

	/**
	 * @brief Route a mouse wheel step to the surface under the pointer.
	 * @param delta Vertical wheel delta; positive scrolls down/right (RmlUi convention).
	 * @return true if a surface received the event.
	 */
	bool processMouseWheel(F32 delta);

	/**
	 * @brief Route a key press topmost-first.
	 * @param key A UIKey value cast to UInt32 (Unknown/out-of-range values are ignored).
	 * @return true if the UI consumed the key.
	 *
	 * @warning While a text input is focused, the UI text widget captures every
	 *          key-down (including Escape and function keys) and this function
	 *          returns true for them. Application-level shortcuts (Escape to
	 *          quit, F-keys, ...) should therefore be handled independently of
	 *          this return value or before routing the key to the UI.
	 */
	bool processKeyDown(UInt32 key);

	/// @brief Route a key release topmost-first.
	/// @return true if the UI consumed the key.
	bool processKeyUp(UInt32 key);

	/**
	 * @brief Route a typed Unicode code point (e.g. from a GLFW char callback)
	 *        to the focused text input.
	 * @param codepoint Unicode scalar value (UTF-32).
	 * @return true if a surface consumed the text.
	 */
	bool processTextInput(UInt32 codepoint);

	// ---------------------------------------------------------------
	// Frame
	// ---------------------------------------------------------------

	/**
	 * @brief Advance RmlUi: advances the UI clock by deltaTime, updates every
	 *        context (layout, hover, animations) and dispatches queued element
	 *        callbacks.
	 *
	 * Call once per frame before render() (the pipeline calls it in uiPost).
	 */
	void update(F32 deltaTime);

	/**
	 * @brief Render every visible surface of a phase, in ascending (phase, zOrder) order.
	 *
	 * Performs one Render2D beginPass(target), selects premultiplied-alpha
	 * blending, and for each surface pushes its clip rectangle (position,size in
	 * target pixels) and DIP->pixel transform (translate(position) * scale),
	 * runs the surface's RmlUi context Render(), then pops and ends the pass.
	 * A phase with no visible surfaces does nothing (no pass is started).
	 *
	 * @param phase  Phase to draw.
	 * @param target Explicit Render2D target (RTV + pixel dimensions + format).
	 */
	void render(UIPhase phase, const Rendering::Render2DTargetDesc& target);

protected:
	Result<void, CoreError> onInitialize() override;
	void onShutdown() override;

private:
	struct Impl;
	Uptr<Impl> m_impl;
};

EE_NAMESPACE_UI_END
