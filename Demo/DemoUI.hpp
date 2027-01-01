#pragma once

/// @file DemoUI.hpp
/// @brief Demo-side RmlUi content, localization bridge and GLFW input routing for the UI facade.
///
/// The Demo UI is data-driven: two RmlUi documents live under Demo/ui/ and are copied next to
/// the executable as ui/ by the build.
///  - HUD  (ui/hud.rml,  ui/hud.rcss):  pre-post-process phase. Crosshair (#crosshair) and the Exit
///    button (#exit_button containing the label span #exit_label).
///  - Menu (ui/menu.rml, ui/menu.rcss): after-post-process phase, initially hidden. Dim backdrop
///    (#menu_backdrop), 14.jpg (#menu_picture), the Confirm button (#confirm_button containing the
///    label span #confirm_label), a single-line text input (#chat_input) and a second #crosshair
///    (last child, pointer-events: none) so the crosshair stays on top while the menu is open.
///
/// Localization: RmlUi 6.3 has no `{{key}}` translation syntax (`{{...}}` is reserved for data
/// bindings). Every raw RML text node is passed verbatim to the translator installed with
/// UISubsystem::setTranslator(), so the RML text nodes are the bare keys
/// `ui.hud.exit_button`, `ui.hud.changed_exit_button` and `ui.menu.confirm_button`, mapped here to
/// the generated LocalizedString values. RmlUi translates while parsing, so a language switch
/// reloads the documents and refreshes the setText override of the Exit label.
///
/// Input: GLFW callbacks route keys, Unicode code points, wheel and button edges to the facade;
/// the mouse move is polled once per frame in Demo.cpp. UI input is only delivered while the
/// cursor is visible (F2), matching the old Demo's mouse policy.

#include <Engine/UI/UISubsystem.hpp>
#include <Engine/Core/I18n.hpp>
#include <Engine/Core/Log.hpp>
#include <Engine/Input/InputSubsystem.hpp>

#include <GLFW/glfw3.h>

#include "LocalizationGenerated.hpp"

using namespace EnderEngine;
using namespace EnderEngine::UI;
using namespace EnderEngine::Input;

/// @brief State shared with the static GLFW callbacks (stored as the GLFW window user pointer).
struct DemoUiInput {
	UISubsystem* ui = nullptr;                 ///< UI facade receiving the events.
	const InputSubsystem* input = nullptr;     ///< Source of the cursor-visibility gating policy.
	bool buttonsDown[3] = { false, false, false }; ///< Mouse buttons currently reported as held (UIMouseButton order).
	bool pointerActive = false;                ///< True while a surface is receiving mouse moves.
};

/// @brief Map a GLFW key code to the engine-owned UIKey values; UIKey::Unknown when not routed.
inline UIKey DemoUiMapGlfwKey(int key) {
	if (key >= GLFW_KEY_A && key <= GLFW_KEY_Z) {
		return static_cast<UIKey>(static_cast<UInt32>(UIKey::A) + static_cast<UInt32>(key - GLFW_KEY_A));
	}
	if (key >= GLFW_KEY_0 && key <= GLFW_KEY_9) {
		return static_cast<UIKey>(static_cast<UInt32>(UIKey::Num0) + static_cast<UInt32>(key - GLFW_KEY_0));
	}
	if (key >= GLFW_KEY_F1 && key <= GLFW_KEY_F12) {
		return static_cast<UIKey>(static_cast<UInt32>(UIKey::F1) + static_cast<UInt32>(key - GLFW_KEY_F1));
	}
	switch (key) {
	case GLFW_KEY_SPACE: return UIKey::Space;
	case GLFW_KEY_BACKSPACE: return UIKey::Backspace;
	case GLFW_KEY_TAB: return UIKey::Tab;
	case GLFW_KEY_ENTER: return UIKey::Enter;
	case GLFW_KEY_KP_ENTER: return UIKey::NumPadEnter;
	case GLFW_KEY_ESCAPE: return UIKey::Escape;
	case GLFW_KEY_PAGE_UP: return UIKey::PageUp;
	case GLFW_KEY_PAGE_DOWN: return UIKey::PageDown;
	case GLFW_KEY_END: return UIKey::End;
	case GLFW_KEY_HOME: return UIKey::Home;
	case GLFW_KEY_LEFT: return UIKey::Left;
	case GLFW_KEY_UP: return UIKey::Up;
	case GLFW_KEY_RIGHT: return UIKey::Right;
	case GLFW_KEY_DOWN: return UIKey::Down;
	case GLFW_KEY_INSERT: return UIKey::Insert;
	case GLFW_KEY_DELETE: return UIKey::Delete;
	case GLFW_KEY_CAPS_LOCK: return UIKey::CapsLock;
	case GLFW_KEY_NUM_LOCK: return UIKey::NumLock;
	case GLFW_KEY_SCROLL_LOCK: return UIKey::ScrollLock;
	case GLFW_KEY_LEFT_SHIFT: return UIKey::LeftShift;
	case GLFW_KEY_RIGHT_SHIFT: return UIKey::RightShift;
	case GLFW_KEY_LEFT_CONTROL: return UIKey::LeftCtrl;
	case GLFW_KEY_RIGHT_CONTROL: return UIKey::RightCtrl;
	case GLFW_KEY_LEFT_ALT: return UIKey::LeftAlt;
	case GLFW_KEY_RIGHT_ALT: return UIKey::RightAlt;
	case GLFW_KEY_LEFT_SUPER: return UIKey::LeftMeta;
	case GLFW_KEY_RIGHT_SUPER: return UIKey::RightMeta;
	default: return UIKey::Unknown;
	}
}

/// @brief Convert the GLFW cursor position (window coordinates) to target pixels (framebuffer).
///        UI surfaces and Render2D targets are in framebuffer pixels; on HiDPI displays this differs.
inline bool DemoUiCursorToPixels(GLFWwindow* win, F32& outX, F32& outY) {
	int winW = 0, winH = 0, fbW = 0, fbH = 0;
	double cx = 0.0, cy = 0.0;
	glfwGetWindowSize(win, &winW, &winH);
	glfwGetFramebufferSize(win, &fbW, &fbH);
	glfwGetCursorPos(win, &cx, &cy);
	if (winW <= 0 || winH <= 0 || fbW <= 0 || fbH <= 0) return false;
	outX = static_cast<F32>(cx) * static_cast<F32>(fbW) / static_cast<F32>(winW);
	outY = static_cast<F32>(cy) * static_cast<F32>(fbH) / static_cast<F32>(winH);
	return true;
}

/// @brief UI input is only delivered while the cursor is visible (F2 toggles it, like before).
inline bool DemoUiInputEnabled(const DemoUiInput* ctx) {
	return ctx && ctx->ui && ctx->input && ctx->input->isCursorVisible();
}

/// @brief GLFW char callback: type full Unicode code points into the focused RmlUi text input.
inline void DemoUiCharCallback(GLFWwindow* win, unsigned int codepoint) {
	auto* ctx = static_cast<DemoUiInput*>(glfwGetWindowUserPointer(win));
	if (!DemoUiInputEnabled(ctx)) return;
	ctx->ui->processTextInput(static_cast<UInt32>(codepoint));
}

/// @brief GLFW key callback: text editing/navigation keys and modifier keys.
///        Presses and repeats are gated on cursor visibility; releases are always forwarded so the
///        facade's tracked modifier state cannot stick when the cursor is hidden mid-press.
inline void DemoUiKeyCallback(GLFWwindow* win, int key, int /*scancode*/, int action, int /*mods*/) {
	auto* ctx = static_cast<DemoUiInput*>(glfwGetWindowUserPointer(win));
	if (!ctx || !ctx->ui) return;
	const UIKey uiKey = DemoUiMapGlfwKey(key);
	if (uiKey == UIKey::Unknown) return;
	const UInt32 code = static_cast<UInt32>(uiKey);
	if (action == GLFW_RELEASE) {
		ctx->ui->processKeyUp(code);
		return;
	}
	if (!DemoUiInputEnabled(ctx)) return;
	ctx->ui->processKeyDown(code);
}

/// @brief GLFW mouse button callback: deliver press/release edges to the surface under the cursor.
///        Edge-based (not level polling) so quick clicks are never lost between frames.
inline void DemoUiMouseButtonCallback(GLFWwindow* win, int button, int action, int /*mods*/) {
	auto* ctx = static_cast<DemoUiInput*>(glfwGetWindowUserPointer(win));
	if (!DemoUiInputEnabled(ctx)) return;
	UInt32 uiButton = 0;
	switch (button) {
	case GLFW_MOUSE_BUTTON_LEFT: uiButton = static_cast<UInt32>(UIMouseButton::Left); break;
	case GLFW_MOUSE_BUTTON_RIGHT: uiButton = static_cast<UInt32>(UIMouseButton::Right); break;
	case GLFW_MOUSE_BUTTON_MIDDLE: uiButton = static_cast<UInt32>(UIMouseButton::Middle); break;
	default: return;
	}
	if (action != GLFW_PRESS && action != GLFW_RELEASE) return;
	F32 x = 0.0f, y = 0.0f;
	if (!DemoUiCursorToPixels(win, x, y)) return;
	const bool down = (action == GLFW_PRESS);
	// Move first so the button goes to the surface/element currently under the cursor.
	ctx->ui->processMouseMove(x, y);
	ctx->buttonsDown[uiButton] = down;
	ctx->ui->processMouseButton(uiButton, down);
}

/// @brief GLFW scroll callback: wheel input for the surface under the cursor.
inline void DemoUiScrollCallback(GLFWwindow* win, double /*xoffset*/, double yoffset) {
	auto* ctx = static_cast<DemoUiInput*>(glfwGetWindowUserPointer(win));
	if (!DemoUiInputEnabled(ctx)) return;
	// GLFW reports positive yoffset for scrolling up; RmlUi/processMouseWheel expects positive = down.
	ctx->ui->processMouseWheel(static_cast<F32>(-yoffset));
}

/// @brief Demo's RmlUi UI: HUD + menu surfaces, localization bridge and click/submit wiring.
class DemoUI {
public:
	/// @brief Crosshair appearance, computed per frame from the camera bind state and physics raycast.
	enum class CrosshairState : UInt8 { None, Outline, Filled };

	/// @param ui The initialized UI subsystem (must outlive this helper).
	explicit DemoUI(UISubsystem& ui) : m_ui(&ui) {}

	/// @brief Install the translator, create the HUD/menu surfaces, load the RML documents and attach
	///        the click/submit listeners. Safe to call once after UISubsystem::initialize().
	/// @return true when both surfaces and both documents loaded; failures are logged with EError.
	bool initialize() {
		if (!m_ui) return false;

		// Translation hook: RmlUi sends every raw RML text node; the RML files contain bare keys.
		m_ui->setTranslator([this](const String& raw) { return translate(raw); });

		// HUD = old HUD layer (afterPostProcess=false): pre-post-process phase, full window, interactive.
		UISurfaceDesc hudDesc;
		hudDesc.name = "hud";
		hudDesc.phase = UIPhase::BeforePostProcess;
		hudDesc.zOrder = 0;
		hudDesc.visible = true;
		hudDesc.acceptsInput = true;
		hudDesc.position = Vec2(0.0f);
		hudDesc.size = Vec2(0.0f); // <= 0 in an axis = full window; tracks ui.setScreenSize().
		hudDesc.scale = 1.0f;
		m_hud = m_ui->createSurface(hudDesc);
		if (!m_hud.isValid()) {
			EError("DemoUI: failed to create the HUD surface");
			return false;
		}

		// Menu = old Menu layer (afterPostProcess=true): after-post-process phase, hidden at start.
		// The phase already puts it above the HUD for input routing; zOrder 10 keeps that explicit.
		UISurfaceDesc menuDesc;
		menuDesc.name = "menu";
		menuDesc.phase = UIPhase::AfterPostProcess;
		menuDesc.zOrder = 10;
		menuDesc.visible = false;
		menuDesc.acceptsInput = true;
		menuDesc.position = Vec2(0.0f);
		menuDesc.size = Vec2(0.0f);
		menuDesc.scale = 1.0f;
		m_menu = m_ui->createSurface(menuDesc);
		if (!m_menu.isValid()) {
			EError("DemoUI: failed to create the menu surface");
			return false;
		}

		if (!m_ui->loadDocument(m_hud, "ui/hud.rml")) {
			EError("DemoUI: failed to load ui/hud.rml");
			return false;
		}
		if (!m_ui->loadDocument(m_menu, "ui/menu.rml")) {
			EError("DemoUI: failed to load ui/menu.rml");
			return false;
		}

		// Listeners are queued by RmlUi and dispatched inside UISubsystem::update() (pipeline uiPost).
		// The button labels are child spans so the buttons can flex-centre them; a click on the span
		// bubbles to the button, so the listeners stay on the button ids (exit_button / confirm_button).
		if (m_ui->addClickListener(m_hud, "exit_button", [this]() { showMenu(); }) == 0) {
			EError("DemoUI: failed to attach the Exit button click listener");
		}
		if (m_ui->addClickListener(m_menu, "confirm_button", [this]() { confirmExit(); }) == 0) {
			EError("DemoUI: failed to attach the Confirm button click listener");
		}
		if (m_ui->addSubmitListener(m_menu, "chat_input", [](const String& text) {
				EInfo("Text submitted: {}", text);
			}) == 0) {
			EError("DemoUI: failed to attach the chat input submit listener");
		}

		m_ready = true;
		return true;
	}

	/// @return true when initialize() completed successfully.
	bool isReady() const { return m_ready; }

	/// @brief Show the menu surface (old Demo: push the Menu layer). Called on Exit button click.
	void showMenu() {
		m_ui->setSurfaceVisible(m_menu, true);
	}

	/// @brief Change the HUD Exit label to "Press ESC to Exit" and hide the menu.
	///        Called on Confirm button click (old Demo: button.label = ChangedExitButton; popLayer).
	void confirmExit() {
		m_exitLabelChanged = true;
		applyExitLabel();
		m_ui->setSurfaceVisible(m_menu, false);
	}

	/// @brief Switch the crosshair between hidden, outline ring and filled dot on BOTH surfaces.
	///        The HUD copy is visible during gameplay; the menu copy (drawn after post-process, on
	///        top of the backdrop/controls) keeps it visible while the menu is open, like the old
	///        UI which drew the crosshair in both passes. Only touches RmlUi when the state changes;
	///        the initial state matches class="crosshair--outline" in hud.rml/menu.rml.
	void setCrosshair(CrosshairState state) {
		if (state == m_crosshair || !m_ready) return;
		m_crosshair = state;
		for (const UISurfaceId surface : { m_hud, m_menu }) {
			m_ui->setClass(surface, "crosshair", "crosshair--outline", state == CrosshairState::Outline);
			m_ui->setClass(surface, "crosshair", "crosshair--filled", state == CrosshairState::Filled);
		}
	}

	/// @brief Re-translate the UI after LanguageRegistry::setLanguage().
	///
	/// RmlUi translates text nodes while parsing, so both documents are reloaded. Reloading
	/// re-attaches listeners and re-applies the tracked setText/setClass overrides; the changed
	/// Exit label override still holds the previous language's text, so it is refreshed here.
	void onLanguageChanged() {
		if (!m_ready) return;
		m_ui->reloadAllDocuments();
		applyExitLabel();
	}

	/// @return The HUD surface handle (for tests/inspection).
	UISurfaceId hudSurface() const { return m_hud; }
	/// @return The menu surface handle (for tests/inspection).
	UISurfaceId menuSurface() const { return m_menu; }

private:
	/// @brief RmlUi text translator: maps the three bare RML keys to the generated localized strings.
	///        Returns an empty string for every other raw text node, which leaves it unchanged.
	String translate(const String& raw) const {
		const Size first = raw.find_first_not_of(" \t\r\n");
		if (first == String::npos) return {};
		const Size last = raw.find_last_not_of(" \t\r\n");
		const String key = raw.substr(first, last - first + 1);
		using namespace ::Localization::Generated;
		if (key == "ui.hud.exit_button") return String(Ui::Hud::ExitButton.get());
		if (key == "ui.hud.changed_exit_button") return String(Ui::Hud::ChangedExitButton.get());
		if (key == "ui.menu.confirm_button") return String(Ui::Menu::ConfirmButton.get());
		return {};
	}

	/// @brief Re-apply the changed Exit label (a setText override on the label span) if it is active.
	void applyExitLabel() {
		if (!m_exitLabelChanged) return;
		m_ui->setText(m_hud, "exit_label", String(::Localization::Generated::Ui::Hud::ChangedExitButton.get()));
	}

	UISubsystem* m_ui = nullptr;
	UISurfaceId m_hud;
	UISurfaceId m_menu;
	CrosshairState m_crosshair = CrosshairState::Outline; ///< Matches class="crosshair--outline" in hud.rml.
	bool m_exitLabelChanged = false;
	bool m_ready = false;
};
