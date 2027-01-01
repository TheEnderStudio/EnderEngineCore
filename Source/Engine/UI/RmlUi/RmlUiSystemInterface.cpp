#include "RmlUiSystemInterface.hpp"
#include "RmlUiPath.hpp"

#include <Core/Log.hpp>

#include <RmlUi/Core/StringUtilities.h>

EE_NAMESPACE_UI_BEGIN

// Heap-ownership rule for the RmlUi boundary
// ------------------------------------------
// EnderEngine replaces global new/delete with its own pools in engine modules
// (EE_POOL_GLOBAL_NEW / pool_allocator), while the prebuilt rmlui.dll uses the
// CRT heap. A std::string buffer allocated in this module must therefore never
// end up owned and freed by rmlui.dll, and a buffer allocated by rmlui.dll must
// never be freed here.
//
// Rml::String is std::string. Any string this interface writes into an
// Rml::String& owned by RmlUi (translated_path, translated, clipboard text) is
// produced by Rml::FormatString(), which runs inside rmlui.dll and allocates
// with rmlui's allocator. We only pass const char* from engine strings into it.

double RmlUiSystemInterface::GetElapsedTime() {
	return m_elapsedSeconds;
}

int RmlUiSystemInterface::TranslateString(Rml::String& translated, const Rml::String& input) {
	// RmlUi passes every raw RML text node here verbatim while parsing. The
	// application translator decides what looks like a key; an empty result
	// means "not a key" and the text is kept as-is.
	if (m_translator && !input.empty()) {
		const String result = m_translator(input);
		if (!result.empty()) {
			Rml::FormatString(translated, "%s", result.c_str());
			return 1;
		}
	}
	Rml::FormatString(translated, "%s", input.c_str());
	return 0;
}

void RmlUiSystemInterface::JoinPath(Rml::String& translated_path, const Rml::String& document_path, const Rml::String& path) {
	const String joined = PathUtil::join(document_path, path);
	Rml::FormatString(translated_path, "%s", joined.c_str());
}

bool RmlUiSystemInterface::LogMessage(Rml::Log::Type type, const Rml::String& message) {
	switch (type) {
	case Rml::Log::LT_ERROR:
	case Rml::Log::LT_ASSERT:
		EError("RmlUi: {}", message);
		break;
	case Rml::Log::LT_WARNING:
		EWarn("RmlUi: {}", message);
		break;
	case Rml::Log::LT_INFO:
	case Rml::Log::LT_ALWAYS:
		EInfo("RmlUi: {}", message);
		break;
	case Rml::Log::LT_DEBUG:
	default:
		EDebug("RmlUi: {}", message);
		break;
	}
	return true;
}

void RmlUiSystemInterface::SetMouseCursor(const Rml::String& cursor_name) {
	// The application owns the OS cursor (ShowCursor / GLFW cursor mode). RmlUi
	// only reports the cursor name requested by the hovered element; tracking it
	// here would not change anything visible, so this stays a no-op.
	EE_UNUSED(cursor_name);
}

void RmlUiSystemInterface::SetClipboardText(const Rml::String& text) {
	// Engine-owned copy; the RmlUi string stays owned by rmlui.dll.
	m_clipboard.assign(text.data(), text.size());
}

void RmlUiSystemInterface::GetClipboardText(Rml::String& text) {
	Rml::FormatString(text, "%s", m_clipboard.c_str());
}

EE_NAMESPACE_UI_END
