#pragma once

#include <Engine/Core/Types.hpp>

#include <RmlUi/Core/SystemInterface.h>

#include <functional>

EE_NAMESPACE_UI_BEGIN

/**
 * @brief Private RmlUi SystemInterface for EnderEngine (RmlUi-facing header).
 *
 * - Time: GetElapsedTime() returns the UI clock advanced by
 *   UISubsystem::update(deltaTime), which keeps RmlUi animations/caret blink
 *   in step with the frame loop and makes the time deterministic.
 * - Translation: TranslateString() forwards the raw RML text node (RmlUi has no
 *   special token syntax; `{{...}}` is reserved for data bindings) to the
 *   translator installed on UISubsystem. A non-empty result replaces the text
 *   and counts as one translation; otherwise the raw text is left untouched.
 * - Paths: JoinPath() resolves relative resources against the document
 *   directory and normalizes `.` / `..` segments.
 * - Logging: mapped onto the engine logger with a "RmlUi:" prefix.
 * - Cursor: SetMouseCursor() is a no-op (the application owns the OS cursor).
 * - Clipboard: in-process text clipboard (works for copy/paste inside the UI;
 *   the Win32 clipboard is not touched). RmlUi's default implementation has the
 *   same in-process behaviour.
 *
 * All calls happen on the main/render thread. The object must outlive
 * Rml::Shutdown().
 */
class RmlUiSystemInterface final : public Rml::SystemInterface {
public:
	RmlUiSystemInterface() = default;
	~RmlUiSystemInterface() override = default;

	/// @brief Install the translation callback (empty = pass-through).
	void setTranslator(std::function<String(const String& rawText)> translator) {
		m_translator = std::move(translator);
	}

	/// @brief Set the UI clock value returned by GetElapsedTime() (seconds).
	void setElapsedTime(F64 seconds) { m_elapsedSeconds = seconds >= 0.0 ? seconds : 0.0; }

	// Rml::SystemInterface
	double GetElapsedTime() override;
	int TranslateString(Rml::String& translated, const Rml::String& input) override;
	void JoinPath(Rml::String& translated_path, const Rml::String& document_path, const Rml::String& path) override;
	bool LogMessage(Rml::Log::Type type, const Rml::String& message) override;
	void SetMouseCursor(const Rml::String& cursor_name) override;
	void SetClipboardText(const Rml::String& text) override;
	void GetClipboardText(Rml::String& text) override;

private:
	std::function<String(const String&)> m_translator;
	F64 m_elapsedSeconds = 0.0;
	String m_clipboard;
};

EE_NAMESPACE_UI_END
