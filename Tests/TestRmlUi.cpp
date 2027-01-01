// Headless RmlUi smoke test.
//
// This test links RmlUi directly (like the engine does) with mock
// System/File/Render interfaces and no GPU device. It pins down the RmlUi 6.3
// behaviours the EnderEngine UISubsystem facade is built on:
//   - SystemInterface::TranslateString receives every raw RML text node and a
//     non-empty result replaces it (the demo bridges localized keys this way).
//   - A left-click dispatches "click" on the element on mouse-up.
//   - Typing into a focused <input> updates its value and dispatches "change"
//     events carrying the value; pressing Enter dispatches "change" with
//     linebreak=true (the facade's submit listener relies on this).
//   - Context teardown + Rml::Shutdown release all compiled geometry through
//     the render interface.

#include <gtest/gtest.h>

#include <RmlUi/Core.h>
#include <RmlUi/Core/EventListener.h>
#include <RmlUi/Core/FileInterface.h>
#include <RmlUi/Core/RenderInterface.h>
#include <RmlUi/Core/StringUtilities.h>
#include <RmlUi/Core/SystemInterface.h>

#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

// Longer than the small-string optimization limit on purpose: this is the text
// that exposed the engine-pool vs rmlui.dll-CRT heap mismatch. A translated
// label must be allocated inside rmlui.dll and freed there.
constexpr const char* kLongTranslation = "Are You Really to Exit? (long translated label)";

class TestSystemInterface final : public Rml::SystemInterface {
public:
	double GetElapsedTime() override { return time; }

	int TranslateString(Rml::String& translated, const Rml::String& input) override {
		translatedInputs.push_back(input);
		// RmlUi owns `translated` and later frees it inside rmlui.dll. Fill it with
		// Rml::FormatString (implemented in rmlui.dll), never by assigning or
		// moving an engine-allocated string into it: the engine replaces global
		// new/delete with its pools, so rmlui.dll would free a pool pointer.
		if (input == "ui.test.long_label") {
			Rml::FormatString(translated, "%s", kLongTranslation);
			return 1;
		}
		Rml::FormatString(translated, "%s", input.c_str());
		return 0;
	}

	bool LogMessage(Rml::Log::Type type, const Rml::String& message) override {
		// Keep the test output quiet; RmlUi logs a lot of cosmetic messages.
		if (type == Rml::Log::LT_ERROR || type == Rml::Log::LT_ASSERT) errors.push_back(message);
		return true;
	}

	double time = 0.0;
	std::vector<std::string> translatedInputs;
	std::vector<std::string> errors;
};

class TestFileInterface final : public Rml::FileInterface {
public:
	Rml::FileHandle Open(const Rml::String&) override { return 0; }
	void Close(Rml::FileHandle) override {}
	size_t Read(void*, size_t, Rml::FileHandle) override { return 0; }
	bool Seek(Rml::FileHandle, long, int) override { return false; }
	size_t Tell(Rml::FileHandle) override { return 0; }
};

class TestRenderInterface final : public Rml::RenderInterface {
public:
	struct Geometry {
		std::vector<Rml::Vertex> vertices;
		std::vector<int> indices;
	};

	~TestRenderInterface() override {
		for (Geometry* geometry : geometries) delete geometry;
		geometries.clear();
	}

	Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex> vertices, Rml::Span<const int> indices) override {
		auto* geometry = new Geometry();
		geometry->vertices.assign(vertices.begin(), vertices.end());
		geometry->indices.assign(indices.begin(), indices.end());
		geometries.push_back(geometry);
		++compiled;
		return reinterpret_cast<Rml::CompiledGeometryHandle>(geometry);
	}

	void RenderGeometry(Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation, Rml::TextureHandle texture) override {
		if (!geometry) return;
		++drawCalls;
		lastTranslation = translation;
		lastTexture = texture;
	}

	void ReleaseGeometry(Rml::CompiledGeometryHandle handle) override {
		auto* geometry = reinterpret_cast<Geometry*>(handle);
		auto it = std::find(geometries.begin(), geometries.end(), geometry);
		if (it != geometries.end()) geometries.erase(it);
		delete geometry;
		++released;
	}

	Rml::TextureHandle LoadTexture(Rml::Vector2i& dimensions, const Rml::String&) override {
		dimensions = Rml::Vector2i(0, 0);
		return 0;
	}

	Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte>, Rml::Vector2i) override { return 0; }
	void ReleaseTexture(Rml::TextureHandle) override {}
	void EnableScissorRegion(bool enable) override { scissorEnabled = enable; }
	void SetScissorRegion(Rml::Rectanglei region) override { scissorRegion = region; }

	std::vector<Geometry*> geometries;
	int compiled = 0;
	int released = 0;
	int drawCalls = 0;
	bool scissorEnabled = false;
	Rml::Rectanglei scissorRegion;
	Rml::Vector2f lastTranslation;
	Rml::TextureHandle lastTexture = 0;
};

class RecordingListener final : public Rml::EventListener {
public:
	void ProcessEvent(Rml::Event& event) override {
		const std::string type = event.GetType();
		if (type == "click") {
			++clicks;
		} else if (type == "change") {
			ChangeEvent change;
			// Borrow the DLL-owned value string from the event dictionary and copy
			// it into an engine std::string. GetParameter<Rml::String>() would
			// return an Rml::String by value that the engine module would destroy.
			const Rml::Dictionary& parameters = event.GetParameters();
			const auto it = parameters.find("value");
			if (it != parameters.end() && it->second.GetType() == Rml::Variant::STRING) {
				const Rml::String& value = it->second.GetReference<Rml::String>();
				change.value.assign(value.data(), value.size());
			}
			change.linebreak = event.GetParameter<bool>("linebreak", false);
			changes.push_back(std::move(change));
		}
	}

	struct ChangeEvent {
		std::string value;
		bool linebreak = false;
	};

	int clicks = 0;
	std::vector<ChangeEvent> changes;
};

constexpr const char* kRml =
	"<rml>\n"
	"<head><title>headless</title></head>\n"
	"<body>\n"
	"  <div id=\"btn\" style=\"position: absolute; left: 20px; top: 20px; width: 120px; height: 40px; background-color: #336699;\">ui.test.long_label</div>\n"
	"  <input id=\"inp\" type=\"text\" style=\"position: absolute; left: 20px; top: 80px; width: 200px; height: 30px;\"/>\n"
	"</body>\n"
	"</rml>\n";

/// @brief Read an element's "value" attribute as an engine string without
///        creating an RmlUi-owned temporary (see the heap-ownership notes above).
std::string readValueAttribute(const Rml::Element* element) {
	const Rml::Variant* value = element->GetAttribute("value");
	if (!value || value->GetType() != Rml::Variant::STRING) return {};
	const Rml::String& string = value->GetReference<Rml::String>();
	return std::string(string.data(), string.size());
}

} // namespace

TEST(HeadlessRmlUi, TranslateClickTextInputAndShutdown) {
	TestSystemInterface system;
	TestFileInterface files;
	TestRenderInterface render;

	Rml::SetSystemInterface(&system);
	Rml::SetFileInterface(&files);
	Rml::SetRenderInterface(&render);

	ASSERT_TRUE(Rml::Initialise()) << "Rml::Initialise() failed";

	// Listeners are declared before the session guard so they outlive the
	// documents even if an ASSERT returns early: the guard (destroyed first)
	// tears RmlUi down before the listener objects go away.
	RecordingListener clickListener;
	RecordingListener changeListener;

	// RAII cleanup so an early EXPECT/ASSERT failure never leaves RmlUi initialized.
	struct SessionGuard {
		bool active = true;
		~SessionGuard() {
			if (!active) return;
			Rml::RemoveContext("headless-test");
			Rml::Shutdown();
		}
	} guard;

	Rml::Context* context = Rml::CreateContext("headless-test", Rml::Vector2i(320, 200));
	ASSERT_NE(context, nullptr);

	Rml::ElementDocument* document = context->LoadDocumentFromMemory(kRml, "memory/headless.rml");
	ASSERT_NE(document, nullptr);
	// RmlUi loads documents hidden (ProcessHeader sets visibility: hidden); the
	// engine facade calls Show() after every load, and this test must do the same.
	document->Show();
	ASSERT_TRUE(context->Update());

	// --- Translation: raw text nodes reach TranslateString verbatim, and a
	// non-empty translation replaces the text. The translation is a long string
	// (heap allocated inside rmlui.dll), pinning the allocator boundary.
	EXPECT_NE(std::find(system.translatedInputs.begin(), system.translatedInputs.end(), "ui.test.long_label"), system.translatedInputs.end());
	Rml::Element* button = document->GetElementById("btn");
	ASSERT_NE(button, nullptr);
	Rml::ElementText* buttonText = rmlui_dynamic_cast<Rml::ElementText*>(button->GetChild(0));
	ASSERT_NE(buttonText, nullptr);
	// GetText() returns a const Rml::String& (borrowed from the DLL-owned DOM);
	// no RmlUi-allocated string temporary is created or destroyed here.
	EXPECT_EQ(buttonText->GetText(), kLongTranslation);

	// --- Rendering produces geometry through the render interface.
	const int drawCallsBefore = render.drawCalls;
	ASSERT_TRUE(context->Render());
	EXPECT_GT(render.drawCalls, drawCallsBefore);
	EXPECT_GT(render.compiled, 0);

	// --- Click: press + release over the element dispatches "click" on release.
	button->AddEventListener("click", &clickListener);

	const Rml::Vector2f buttonPos = button->GetAbsoluteOffset(Rml::BoxArea::Border);
	const Rml::Vector2f buttonSize = button->GetBox().GetSize(Rml::BoxArea::Border);
	ASSERT_GT(buttonSize.x, 0.0f);
	ASSERT_GT(buttonSize.y, 0.0f);
	const int buttonX = static_cast<int>(buttonPos.x + buttonSize.x * 0.5f);
	const int buttonY = static_cast<int>(buttonPos.y + buttonSize.y * 0.5f);

	// RmlUi returns true when the mouse is NOT interacting with an element, so a
	// move/press/release over the button all report false ("interacting").
	EXPECT_FALSE(context->ProcessMouseMove(buttonX, buttonY, 0));
	EXPECT_FALSE(context->ProcessMouseButtonDown(0, 0));
	EXPECT_EQ(clickListener.clicks, 0) << "click must not fire on mouse down";
	EXPECT_FALSE(context->ProcessMouseButtonUp(0, 0));
	EXPECT_EQ(clickListener.clicks, 1) << "click should fire on mouse release";
	button->RemoveEventListener("click", &clickListener);

	// --- Text input: click focuses the input, text input updates its value and
	// dispatches "change"; Enter dispatches "change" with linebreak=true.
	Rml::Element* input = document->GetElementById("inp");
	ASSERT_NE(input, nullptr);
	Rml::ElementFormControl* control = rmlui_dynamic_cast<Rml::ElementFormControl*>(input);
	ASSERT_NE(control, nullptr);

	input->AddEventListener("change", &changeListener);

	const Rml::Vector2f inputPos = input->GetAbsoluteOffset(Rml::BoxArea::Border);
	const Rml::Vector2f inputSize = input->GetBox().GetSize(Rml::BoxArea::Border);
	ASSERT_GT(inputSize.x, 0.0f);
	ASSERT_GT(inputSize.y, 0.0f);
	const int inputX = static_cast<int>(inputPos.x + inputSize.x * 0.5f);
	const int inputY = static_cast<int>(inputPos.y + inputSize.y * 0.5f);

	EXPECT_FALSE(context->ProcessMouseMove(inputX, inputY, 0));
	EXPECT_FALSE(context->ProcessMouseButtonDown(0, 0));
	EXPECT_FALSE(context->ProcessMouseButtonUp(0, 0));
	ASSERT_TRUE(context->Update());

	for (const char c : std::string("abc")) {
		// RmlUi returns true when the text was NOT consumed; the focused input consumes it.
		EXPECT_FALSE(context->ProcessTextInput(static_cast<Rml::Character>(c)));
	}
	EXPECT_EQ(readValueAttribute(input), "abc");
	ASSERT_FALSE(changeListener.changes.empty());
	EXPECT_EQ(changeListener.changes.back().value, "abc");
	EXPECT_FALSE(changeListener.changes.back().linebreak);

	const size_t changesBeforeEnter = changeListener.changes.size();
	// RmlUi reports true when the key was NOT consumed; a focused input consumes Enter.
	EXPECT_FALSE(context->ProcessKeyDown(Rml::Input::KI_RETURN, 0));
	ASSERT_GT(changeListener.changes.size(), changesBeforeEnter);
	EXPECT_EQ(changeListener.changes.back().value, "abc");
	EXPECT_TRUE(changeListener.changes.back().linebreak) << "Enter must set linebreak=true (submit listener relies on it)";
	EXPECT_EQ(readValueAttribute(input), "abc");

	input->RemoveEventListener("change", &changeListener);

	// --- Teardown releases every compiled geometry through the render interface.
	EXPECT_TRUE(Rml::RemoveContext("headless-test"));
	guard.active = false;
	Rml::Shutdown();
	EXPECT_EQ(render.geometries.size(), 0u);
	EXPECT_EQ(render.compiled, render.released);
	EXPECT_TRUE(system.errors.empty()) << (system.errors.empty() ? "" : system.errors.front());
}
