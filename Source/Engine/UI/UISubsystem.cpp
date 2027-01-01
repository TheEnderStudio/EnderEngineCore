#include <UI/UISubsystem.hpp>

#include <Core/Log.hpp>

#include "RmlUi/RmlUiEventListener.hpp"
#include "RmlUi/RmlUiFileInterface.hpp"
#include "RmlUi/RmlUiRenderInterface.hpp"
#include "RmlUi/RmlUiSystemInterface.hpp"

#include <RmlUi/Core.h>

#include <algorithm>
#include <cmath>
#include <cstring>

EE_NAMESPACE_UI_BEGIN

namespace {

/// @brief Implementation pointer of the one UISubsystem that currently owns the
///        process-global RmlUi state (Rml::Initialise/Shutdown are global).
const void* g_rmlOwner = nullptr;

/// @brief Map an engine-owned UIKey to RmlUi's KeyIdentifier. Unknown values map to KI_UNKNOWN.
Rml::Input::KeyIdentifier toRmlKey(UIKey key) {
	switch (key) {
	case UIKey::Space: return Rml::Input::KI_SPACE;
	case UIKey::Num0: return Rml::Input::KI_0;
	case UIKey::Num1: return Rml::Input::KI_1;
	case UIKey::Num2: return Rml::Input::KI_2;
	case UIKey::Num3: return Rml::Input::KI_3;
	case UIKey::Num4: return Rml::Input::KI_4;
	case UIKey::Num5: return Rml::Input::KI_5;
	case UIKey::Num6: return Rml::Input::KI_6;
	case UIKey::Num7: return Rml::Input::KI_7;
	case UIKey::Num8: return Rml::Input::KI_8;
	case UIKey::Num9: return Rml::Input::KI_9;
	case UIKey::A: return Rml::Input::KI_A;
	case UIKey::B: return Rml::Input::KI_B;
	case UIKey::C: return Rml::Input::KI_C;
	case UIKey::D: return Rml::Input::KI_D;
	case UIKey::E: return Rml::Input::KI_E;
	case UIKey::F: return Rml::Input::KI_F;
	case UIKey::G: return Rml::Input::KI_G;
	case UIKey::H: return Rml::Input::KI_H;
	case UIKey::I: return Rml::Input::KI_I;
	case UIKey::J: return Rml::Input::KI_J;
	case UIKey::K: return Rml::Input::KI_K;
	case UIKey::L: return Rml::Input::KI_L;
	case UIKey::M: return Rml::Input::KI_M;
	case UIKey::N: return Rml::Input::KI_N;
	case UIKey::O: return Rml::Input::KI_O;
	case UIKey::P: return Rml::Input::KI_P;
	case UIKey::Q: return Rml::Input::KI_Q;
	case UIKey::R: return Rml::Input::KI_R;
	case UIKey::S: return Rml::Input::KI_S;
	case UIKey::T: return Rml::Input::KI_T;
	case UIKey::U: return Rml::Input::KI_U;
	case UIKey::V: return Rml::Input::KI_V;
	case UIKey::W: return Rml::Input::KI_W;
	case UIKey::X: return Rml::Input::KI_X;
	case UIKey::Y: return Rml::Input::KI_Y;
	case UIKey::Z: return Rml::Input::KI_Z;
	case UIKey::Backspace: return Rml::Input::KI_BACK;
	case UIKey::Tab: return Rml::Input::KI_TAB;
	case UIKey::Enter: return Rml::Input::KI_RETURN;
	case UIKey::NumPadEnter: return Rml::Input::KI_NUMPADENTER;
	case UIKey::Escape: return Rml::Input::KI_ESCAPE;
	case UIKey::PageUp: return Rml::Input::KI_PRIOR;
	case UIKey::PageDown: return Rml::Input::KI_NEXT;
	case UIKey::End: return Rml::Input::KI_END;
	case UIKey::Home: return Rml::Input::KI_HOME;
	case UIKey::Left: return Rml::Input::KI_LEFT;
	case UIKey::Up: return Rml::Input::KI_UP;
	case UIKey::Right: return Rml::Input::KI_RIGHT;
	case UIKey::Down: return Rml::Input::KI_DOWN;
	case UIKey::Insert: return Rml::Input::KI_INSERT;
	case UIKey::Delete: return Rml::Input::KI_DELETE;
	case UIKey::CapsLock: return Rml::Input::KI_CAPITAL;
	case UIKey::F1: return Rml::Input::KI_F1;
	case UIKey::F2: return Rml::Input::KI_F2;
	case UIKey::F3: return Rml::Input::KI_F3;
	case UIKey::F4: return Rml::Input::KI_F4;
	case UIKey::F5: return Rml::Input::KI_F5;
	case UIKey::F6: return Rml::Input::KI_F6;
	case UIKey::F7: return Rml::Input::KI_F7;
	case UIKey::F8: return Rml::Input::KI_F8;
	case UIKey::F9: return Rml::Input::KI_F9;
	case UIKey::F10: return Rml::Input::KI_F10;
	case UIKey::F11: return Rml::Input::KI_F11;
	case UIKey::F12: return Rml::Input::KI_F12;
	case UIKey::NumLock: return Rml::Input::KI_NUMLOCK;
	case UIKey::ScrollLock: return Rml::Input::KI_SCROLL;
	case UIKey::LeftShift: return Rml::Input::KI_LSHIFT;
	case UIKey::RightShift: return Rml::Input::KI_RSHIFT;
	case UIKey::LeftCtrl: return Rml::Input::KI_LCONTROL;
	case UIKey::RightCtrl: return Rml::Input::KI_RCONTROL;
	case UIKey::LeftAlt: return Rml::Input::KI_LMENU;
	case UIKey::RightAlt: return Rml::Input::KI_RMENU;
	case UIKey::LeftMeta: return Rml::Input::KI_LMETA;
	case UIKey::RightMeta: return Rml::Input::KI_RMETA;
	default: return Rml::Input::KI_UNKNOWN;
	}
}

/// @brief Find the first form control in a subtree (used for form submit payloads).
Rml::Element* findFirstFormControl(Rml::Element* root) {
	if (!root) return nullptr;
	if (rmlui_dynamic_cast<Rml::ElementFormControl*>(root)) return root;
	for (int i = 0; i < root->GetNumChildren(); ++i) {
		if (Rml::Element* found = findFirstFormControl(root->GetChild(i))) return found;
	}
	return nullptr;
}

/// @brief Escape plain text for RmlUi's SetInnerRML(). Engine-side on purpose:
///        Rml::StringUtilities::EncodeRml() returns an Rml::String allocated in
///        rmlui.dll, whose temporary would be destroyed here with the engine's
///        pooled delete (EE_POOL_GLOBAL_NEW) -> heap corruption.
String escapeRmlText(const String& text) {
	String escaped;
	escaped.reserve(text.size());
	for (const char c : text) {
		switch (c) {
		case '&': escaped += "&amp;"; break;
		case '<': escaped += "&lt;"; break;
		case '>': escaped += "&gt;"; break;
		default: escaped += c; break;
		}
	}
	return escaped;
}

/// @brief Copy a string Variant into an engine String.
///
/// Never use Variant::Get<Rml::String>() / Element::GetAttribute<Rml::String>()
/// for this: they return an Rml::String by value whose buffer belongs to
/// rmlui.dll and would be freed by the engine's allocator. GetReference()
/// only borrows the DLL-owned string; the engine String below owns a copy made
/// with the engine allocator.
String variantToString(const Rml::Variant* variant) {
	if (!variant || variant->GetType() != Rml::Variant::STRING) return {};
	const Rml::String& value = variant->GetReference<Rml::String>();
	return String(value.data(), value.size());
}

/// @brief Read an element's "value" attribute (kept in sync by RmlUi's form
///        controls on every edit and by SetValue()) without crossing string
///        ownership. Avoids ElementFormControl::GetValue(), which returns an
///        RmlUi-allocated Rml::String by value.
String elementValueAttribute(const Rml::Element* element) {
	if (!element) return {};
	return variantToString(element->GetAttribute("value"));
}

} // namespace

// ===========================================================================
// Implementation
// ===========================================================================

struct UISubsystem::Impl {
	/// @brief One independent UI: an RmlUi context plus its documents and edit overrides.
	struct Surface {
		UISurfaceDesc desc;
		UISurfaceId id;
		String contextName;
		Rml::Context* context = nullptr;
		Vector<String> documents;     ///< Recorded RML paths, reloaded in order by reloadDocuments().
		Vec2 pixelSize = Vec2(0.0f);  ///< Effective surface size in target pixels.
		Rml::Vector2i contextSize{ 1, 1 }; ///< RmlUi context dimensions in DIPs.
		UInt64 sequence = 0;          ///< Creation order, used as the final sort key.
		HashMap<String, String> textOverrides;    ///< elementId -> plain text set via setText().
		HashMap<String, String> valueOverrides;   ///< elementId -> value set via setValue().
		HashMap<String, HashMap<String, bool>> classOverrides; ///< elementId -> class -> on.
	};

	struct Slot {
		UInt32 generation = 0;
		Uptr<Surface> surface;
	};

	enum class ListenerKind : UInt8 {
		Click,
		Change,
		Submit,
		Generic,
	};

	/// @brief One engine-level listener attached to an element (possibly in a document loaded later).
	struct ListenerEntry {
		int handle = 0;
		UISurfaceId surface;
		String elementId;
		String eventName; ///< Primary RmlUi event name ("change" for Submit; "submit" is attached in addition).
		ListenerKind kind = ListenerKind::Generic;
		std::function<void()> clickCallback;
		std::function<void(const String&)> valueCallback;
		// Attached element, or nullptr while its document is not loaded. Listeners
		// are always detached before a document/context is unloaded or destroyed
		// (the UI is the only owner that unloads documents), so the pointer is
		// valid whenever it is non-null.
		Rml::Element* element = nullptr;
		Rml::EventListener* listener = nullptr; ///< Non-owning alias of ownedListener.
		Uptr<RmlUiEventListener> ownedListener;
	};

	/// @brief A queued listener invocation, dispatched inside update().
	struct PendingEvent {
		int handle = 0;
		String payload;
	};

	// --- attached engine state ------------------------------------------------
	Rendering::Render2DSubsystem* r2d = nullptr;
	UInt32 screenW = 1280;
	UInt32 screenH = 720;
	bool rmlInitialised = false;
	F64 elapsedSeconds = 0.0;
	bool inUpdate = false;
	bool warnedNoTarget = false;

	RmlUiSystemInterface systemInterface;
	RmlUiFileInterface fileInterface;
	Uptr<RmlUiRenderInterface> renderInterface;

	std::function<String(const String&)> translator;

	// --- surfaces -------------------------------------------------------------
	Vector<Slot> slots;
	Vector<Surface*> order; ///< Alive surfaces sorted by (phase, zOrder, sequence).
	Vector<UInt32> freeSlots;
	UInt32 nextGeneration = 0;
	UInt64 nextSequence = 0;

	// --- listeners ------------------------------------------------------------
	HashMap<int, Uptr<ListenerEntry>> listeners;
	int nextListenerHandle = 1;
	Vector<PendingEvent> pendingEvents;

	// --- input state ----------------------------------------------------------
	UISurfaceId mouseTarget;   ///< Surface currently receiving mouse moves (hover/focus owner).
	UISurfaceId pressedSurface;///< Surface that received the last mouse-button press.
	Vec2 lastMouse = Vec2(-1.0f, -1.0f);
	bool mouseInside = false;
	bool shiftDown = false;
	bool ctrlDown = false;
	bool altDown = false;
	bool metaDown = false;
	bool capsLock = false;

	// --- helpers: surfaces ----------------------------------------------------

	Surface* getSurface(UISurfaceId id) const {
		if (!id.isValid() || id.index >= slots.size()) return nullptr;
		const Slot& slot = slots[id.index];
		if (!slot.surface || slot.generation != id.generation) return nullptr;
		return slot.surface.get();
	}

	Vec2 resolvePixelSize(const UISurfaceDesc& desc) const {
		const F32 w = desc.size.x > 0.0f ? desc.size.x : static_cast<F32>(screenW);
		const F32 h = desc.size.y > 0.0f ? desc.size.y : static_cast<F32>(screenH);
		return Vec2(w, h);
	}

	static F32 resolveScale(const UISurfaceDesc& desc) {
		return (desc.scale > 0.0f && std::isfinite(desc.scale)) ? desc.scale : 1.0f;
	}

	static Rml::Vector2i computeContextSize(const Vec2& pixelSize, F32 scale) {
		return Rml::Vector2i(
			std::max(1, static_cast<int>(std::lround(pixelSize.x / scale))),
			std::max(1, static_cast<int>(std::lround(pixelSize.y / scale))));
	}

	void syncSurfaceSize(Surface& surface) {
		surface.pixelSize = resolvePixelSize(surface.desc);
		const Rml::Vector2i size = computeContextSize(surface.pixelSize, resolveScale(surface.desc));
		if (surface.contextSize != size) {
			surface.contextSize = size;
			if (surface.context) surface.context->SetDimensions(size);
		}
	}

	void sortOrder() {
		std::stable_sort(order.begin(), order.end(), [](const Surface* a, const Surface* b) {
			if (a->desc.phase != b->desc.phase) return static_cast<UInt32>(a->desc.phase) < static_cast<UInt32>(b->desc.phase);
			if (a->desc.zOrder != b->desc.zOrder) return a->desc.zOrder < b->desc.zOrder;
			return a->sequence < b->sequence;
		});
	}

	/// @return The topmost visible, input-accepting surface containing the target-space point.
	Surface* pickSurfaceAt(F32 x, F32 y) const {
		for (auto it = order.rbegin(); it != order.rend(); ++it) {
			Surface* s = *it;
			if (!s->desc.visible || !s->desc.acceptsInput || !s->context) continue;
			const Vec2& pos = s->desc.position;
			if (x >= pos.x && y >= pos.y && x < pos.x + s->pixelSize.x && y < pos.y + s->pixelSize.y) return s;
		}
		return nullptr;
	}

	void releaseMouseTarget() {
		if (Surface* s = getSurface(mouseTarget)) {
			if (s->context) s->context->ProcessMouseLeave();
		}
		mouseTarget = {};
	}

	// --- helpers: elements ----------------------------------------------------

	Rml::Element* findElement(Surface& surface, const char* elementId) const {
		if (!surface.context || !elementId || !*elementId) return nullptr;
		const String id(elementId);
		for (int i = 0; i < surface.context->GetNumDocuments(); ++i) {
			Rml::ElementDocument* document = surface.context->GetDocument(i);
			if (!document) continue;
			if (Rml::Element* element = document->GetElementById(id)) return element;
		}
		return nullptr;
	}

	bool applyTextOverride(Surface& surface, const String& elementId, const String& text) {
		Rml::Element* element = findElement(surface, elementId.c_str());
		if (!element) return false;
		const String escaped = escapeRmlText(text);
		element->SetInnerRML(escaped);
		return true;
	}

	bool applyValueOverride(Surface& surface, const String& elementId, const String& value) {
		Rml::Element* element = findElement(surface, elementId.c_str());
		if (!element) return false;
		// Only form controls have a UI value. SetValue() runs inside rmlui.dll,
		// which copies the engine String into its own "value" attribute storage.
		auto* control = rmlui_dynamic_cast<Rml::ElementFormControl*>(element);
		if (!control) return false;
		control->SetValue(value);
		return true;
	}

	bool applyClassOverride(Surface& surface, const String& elementId, const String& cls, bool on) {
		Rml::Element* element = findElement(surface, elementId.c_str());
		if (!element) return false;
		element->SetClass(String(cls), on);
		return true;
	}

	/// @brief Re-apply recorded setText/setClass/setValue overrides after (re)loading documents.
	void reapplyOverrides(Surface& surface) {
		for (const auto& [elementId, text] : surface.textOverrides) applyTextOverride(surface, elementId, text);
		for (const auto& [elementId, classes] : surface.classOverrides) {
			for (const auto& [cls, on] : classes) applyClassOverride(surface, elementId, cls, on);
		}
		for (const auto& [elementId, value] : surface.valueOverrides) applyValueOverride(surface, elementId, value);
	}

	// --- helpers: listeners ---------------------------------------------------

	bool attachListener(ListenerEntry& entry, Surface& surface) {
		if (entry.element) return true; // Already attached to a live element.
		Rml::Element* element = findElement(surface, entry.elementId.c_str());
		if (!element) return false;

		element->AddEventListener(entry.eventName, entry.listener);
		if (entry.kind == ListenerKind::Submit) element->AddEventListener("submit", entry.listener);
		entry.element = element;
		return true;
	}

	void detachListener(ListenerEntry& entry) {
		if (entry.element) {
			entry.element->RemoveEventListener(entry.eventName, entry.listener);
			if (entry.kind == ListenerKind::Submit) entry.element->RemoveEventListener("submit", entry.listener);
		}
		entry.element = nullptr;
	}

	void attachAllListeners(Surface& surface) {
		for (auto& pair : listeners) {
			ListenerEntry& entry = *pair.second;
			if (entry.surface == surface.id && !entry.element) attachListener(entry, surface);
		}
	}

	void detachAllListeners(Surface& surface) {
		for (auto& pair : listeners) {
			ListenerEntry& entry = *pair.second;
			if (entry.surface == surface.id) detachListener(entry);
		}
	}

	void removeListenersForSurface(UISurfaceId surfaceId) {
		for (auto it = listeners.begin(); it != listeners.end();) {
			if (it->second->surface == surfaceId) {
				detachListener(*it->second);
				it = listeners.erase(it);
			} else {
				++it;
			}
		}
	}

	int addListener(UISurfaceId surfaceId, const char* elementId, const char* eventName, ListenerKind kind,
		std::function<void()> clickCallback, std::function<void(const String&)> valueCallback) {
		Surface* surface = getSurface(surfaceId);
		if (!surface || !elementId || !*elementId) return 0;

		auto entry = std::make_unique<ListenerEntry>();
		entry->handle = nextListenerHandle++;
		entry->surface = surfaceId;
		entry->elementId = elementId;
		entry->kind = kind;
		entry->clickCallback = std::move(clickCallback);
		entry->valueCallback = std::move(valueCallback);

		switch (kind) {
		case ListenerKind::Click:
			entry->eventName = "click";
			if (!entry->clickCallback) return 0;
			break;
		case ListenerKind::Change:
			entry->eventName = "change";
			if (!entry->valueCallback) return 0;
			break;
		case ListenerKind::Submit:
			// Single-line inputs report Enter as "change" with linebreak=true; forms fire "submit".
			entry->eventName = "change";
			if (!entry->valueCallback) return 0;
			break;
		case ListenerKind::Generic:
			if (!eventName || !*eventName || !entry->valueCallback) return 0;
			entry->eventName = eventName;
			break;
		}

		entry->ownedListener = std::make_unique<RmlUiEventListener>();
		entry->listener = entry->ownedListener.get();
		const int handle = entry->handle;
		entry->ownedListener->onEvent = [this, handle](Rml::Event& event) { onElementEvent(handle, event); };

		ListenerEntry* raw = entry.get();
		listeners.emplace(handle, std::move(entry));
		attachListener(*raw, *surface);
		return handle;
	}

	String extractEventValue(const ListenerEntry& entry, Rml::Event& event) {
		const Rml::String& type = event.GetType();
		const Rml::Dictionary& parameters = event.GetParameters();
		if (type == "change") {
			// RmlUi's change event carries the new control value as a "value"
			// parameter. Borrow the DLL-owned string and copy it into an engine String.
			const auto it = parameters.find("value");
			if (it != parameters.end()) return variantToString(&it->second);
		}

		Rml::Element* target = event.GetTargetElement();
		if (!target) target = entry.element;
		if (!target) return {};

		// RmlUi keeps typed/edited text and programmatic values in the element's
		// "value" attribute, so reading it avoids ElementFormControl::GetValue()'s
		// RmlUi-allocated Rml::String return value.
		if (rmlui_dynamic_cast<Rml::ElementFormControl*>(target)) return elementValueAttribute(target);
		if (type == "submit") {
			if (Rml::Element* control = findFirstFormControl(target)) {
				if (rmlui_dynamic_cast<Rml::ElementFormControl*>(control)) return elementValueAttribute(control);
			}
		}
		return elementValueAttribute(target);
	}

	/// @brief Called synchronously by RmlUi during event dispatch: queues the engine callback.
	void onElementEvent(int handle, Rml::Event& event) {
		auto it = listeners.find(handle);
		if (it == listeners.end()) return;
		ListenerEntry& entry = *it->second;

		const Rml::String& type = event.GetType();
		if (entry.kind == ListenerKind::Submit) {
			if (type == "change") {
				if (!event.GetParameter<bool>("linebreak", false)) return; // Only Enter submits; edits do not.
			} else if (type != "submit") {
				return;
			}
		}

		String payload;
		if (entry.kind != ListenerKind::Click) payload = extractEventValue(entry, event);
		pendingEvents.push_back(PendingEvent{ handle, std::move(payload) });
	}

	/// @brief Invoke queued callbacks. Copies the callback out of the table first so
	///        callbacks may remove listeners or destroy surfaces safely.
	void dispatchPendingCallbacks() {
		if (pendingEvents.empty()) return;
		Vector<PendingEvent> events;
		events.swap(pendingEvents);

		for (const PendingEvent& queued : events) {
			auto it = listeners.find(queued.handle);
			if (it == listeners.end()) continue;
			ListenerEntry& entry = *it->second;
			if (entry.kind == ListenerKind::Click) {
				auto callback = entry.clickCallback;
				if (callback) callback();
			} else {
				auto callback = entry.valueCallback;
				if (callback) callback(queued.payload);
			}
		}
	}

	// --- helpers: input modifiers --------------------------------------------

	void updateModifiersForKeyDown(UIKey key) {
		switch (key) {
		case UIKey::LeftShift:
		case UIKey::RightShift: shiftDown = true; break;
		case UIKey::LeftCtrl:
		case UIKey::RightCtrl: ctrlDown = true; break;
		case UIKey::LeftAlt:
		case UIKey::RightAlt: altDown = true; break;
		case UIKey::LeftMeta:
		case UIKey::RightMeta: metaDown = true; break;
		case UIKey::CapsLock: capsLock = !capsLock; break;
		default: break;
		}
	}

	void updateModifiersForKeyUp(UIKey key) {
		switch (key) {
		case UIKey::LeftShift:
		case UIKey::RightShift: shiftDown = false; break;
		case UIKey::LeftCtrl:
		case UIKey::RightCtrl: ctrlDown = false; break;
		case UIKey::LeftAlt:
		case UIKey::RightAlt: altDown = false; break;
		case UIKey::LeftMeta:
		case UIKey::RightMeta: metaDown = false; break;
		default: break;
		}
	}

	int currentModifiers() const {
		int modifiers = 0;
		if (ctrlDown) modifiers |= Rml::Input::KM_CTRL;
		if (shiftDown) modifiers |= Rml::Input::KM_SHIFT;
		if (altDown) modifiers |= Rml::Input::KM_ALT;
		if (metaDown) modifiers |= Rml::Input::KM_META;
		if (capsLock) modifiers |= Rml::Input::KM_CAPSLOCK;
		return modifiers;
	}
};

// ===========================================================================
// Lifetime
// ===========================================================================

UISubsystem::UISubsystem() : Subsystem("UI"), m_impl(std::make_unique<Impl>()) {}

UISubsystem::~UISubsystem() = default;

void UISubsystem::initialize(Rendering::Render2DSubsystem* r2d, UInt32 screenW, UInt32 screenH) {
	m_impl->r2d = r2d;
	m_impl->screenW = screenW;
	m_impl->screenH = screenH;

	// Runs onInitialize(): validates the 2D renderer, initializes RmlUi and binds
	// the private interfaces. The Running state is what lets the render pipeline
	// know this subsystem is usable.
	const Result<void, CoreError> result = Subsystem::initialize();
	if (result.isErr()) EError("UI: initialization failed: {}", ToString(result.error()));
}

Result<void, CoreError> UISubsystem::onInitialize() {
	Impl& p = *m_impl;
	if (!p.r2d) {
		EError("UI: initialize() requires a Render2DSubsystem");
		return CoreError::OperationFailed;
	}
	if (p.rmlInitialised) return {};

	if (g_rmlOwner && g_rmlOwner != m_impl.get()) {
		EError("UI: only one UISubsystem can be initialized at a time (RmlUi is process-global)");
		return CoreError::OperationFailed;
	}

	// Render2D owns the Diligent device; cache the raw pointer for the RmlUi
	// render interface while Render2D is alive (it clears it on its shutdown).
	void* device = p.r2d->getDevice();
	if (!device) {
		EError("UI: Render2DSubsystem has no device; call Render2DSubsystem::setDevice()/initialize() before initializing the UI");
		return CoreError::OperationFailed;
	}

	p.elapsedSeconds = 0.0;
	p.systemInterface.setElapsedTime(0.0);
	p.systemInterface.setTranslator(p.translator);
	p.renderInterface = std::make_unique<RmlUiRenderInterface>(p.r2d, device, &p.fileInterface);

	Rml::SetSystemInterface(&p.systemInterface);
	Rml::SetFileInterface(&p.fileInterface);
	Rml::SetRenderInterface(p.renderInterface.get());

	if (!Rml::Initialise()) {
		EError("UI: Rml::Initialise() failed");
		Rml::SetSystemInterface(nullptr);
		Rml::SetFileInterface(nullptr);
		Rml::SetRenderInterface(nullptr);
		p.renderInterface.reset();
		return CoreError::OperationFailed;
	}

	p.rmlInitialised = true;
	g_rmlOwner = m_impl.get();

	// UI font: Microsoft YaHei (CJK-capable), loaded through the private
	// FileInterface (resource archive basename fallback or disk). Registered
	// under the explicit family "EnderUI" and also as a fallback face so that
	// any document can use `font-family: EnderUI;` and missing glyphs in other
	// families fall back to it. face_index 0 is the first face of the TTC.
	const String fontPath = "msyh.ttc";
	const String fontFamily = "EnderUI";
	const bool fontLoaded = Rml::LoadFontFace(fontPath, fontFamily, Rml::Style::FontStyle::Normal,
		Rml::Style::FontWeight::Normal, /*fallback_face=*/true, /*face_index=*/0);
	if (!fontLoaded) {
		EError("UI: failed to load UI font '{}' (expected on disk or in the mounted resource archive); text will not render", fontPath);
	}

	// Literal on purpose: Rml::GetVersion() returns an Rml::String by value whose
	// buffer belongs to rmlui.dll and must not be destroyed by an engine module.
	EInfo("UI ready (RmlUi 6.3)");
	return {};
}

void UISubsystem::onShutdown() {
	Impl& p = *m_impl;

	p.pendingEvents.clear();
	p.releaseMouseTarget();
	p.pressedSurface = {};

	// Destroy every surface: detaches listeners, unloads documents and removes the
	// RmlUi contexts while the interfaces are still installed.
	Vector<UISurfaceId> ids;
	ids.reserve(p.order.size());
	for (auto* surface : p.order) ids.push_back(surface->id);
	for (const UISurfaceId id : ids) destroySurface(id);

	p.listeners.clear();
	p.freeSlots.clear();
	p.slots.clear();

	if (p.rmlInitialised) {
		// Rml::Shutdown() clears the contexts/render managers and calls back into
		// our render interface to release textures and compiled geometry.
		Rml::Shutdown();
		p.rmlInitialised = false;

		if (p.renderInterface) {
			p.renderInterface->releaseAll();
			p.renderInterface.reset();
		}

		Rml::SetSystemInterface(nullptr);
		Rml::SetFileInterface(nullptr);
		Rml::SetRenderInterface(nullptr);
		if (g_rmlOwner == m_impl.get()) g_rmlOwner = nullptr;
	}

	p.r2d = nullptr;
}

// ===========================================================================
// Screen size
// ===========================================================================

void UISubsystem::setScreenSize(UInt32 w, UInt32 h) {
	Impl& p = *m_impl;
	p.screenW = w;
	p.screenH = h;
	for (auto* surface : p.order) p.syncSurfaceSize(*surface);
}

// ===========================================================================
// Surfaces
// ===========================================================================

UISurfaceId UISubsystem::createSurface(const UISurfaceDesc& desc) {
	Impl& p = *m_impl;
	if (!p.rmlInitialised) {
		EError("UI: createSurface('{}') called before initialize()", desc.name);
		return {};
	}
	if (desc.name.empty()) {
		EError("UI: createSurface() requires a non-empty surface name");
		return {};
	}
	for (const auto& slot : p.slots) {
		if (slot.surface && slot.surface->desc.name == desc.name) {
			EError("UI: surface '{}' already exists", desc.name);
			return {};
		}
	}

	UISurfaceDesc resolved = desc;
	if (!(resolved.scale > 0.0f) || !std::isfinite(resolved.scale)) {
		EWarn("UI: surface '{}' has invalid scale {}; using 1.0", desc.name, desc.scale);
		resolved.scale = 1.0f;
	}
	if (resolved.size.x < 0.0f) resolved.size.x = 0.0f;
	if (resolved.size.y < 0.0f) resolved.size.y = 0.0f;

	const Vec2 pixelSize = p.resolvePixelSize(resolved);
	const Rml::Vector2i contextSize = Impl::computeContextSize(pixelSize, resolved.scale);
	const String contextName = "UI:" + resolved.name;

	Rml::Context* context = Rml::CreateContext(contextName, contextSize);
	if (!context) {
		EError("UI: failed to create RmlUi context '{}'", contextName);
		return {};
	}
	// Context coordinates are DIPs: the DIP -> pixel scale is applied as the
	// per-surface Render2D transform, so RmlUi's dp ratio stays at 1.
	context->SetDensityIndependentPixelRatio(1.0f);

	auto surface = std::make_unique<Impl::Surface>();
	surface->desc = std::move(resolved);
	surface->contextName = contextName;
	surface->context = context;
	surface->pixelSize = pixelSize;
	surface->contextSize = contextSize;
	surface->sequence = p.nextSequence++;

	UInt32 index = 0;
	if (!p.freeSlots.empty()) {
		index = p.freeSlots.back();
		p.freeSlots.pop_back();
		p.slots[index].generation = ++p.nextGeneration;
		p.slots[index].surface = std::move(surface);
	} else {
		index = static_cast<UInt32>(p.slots.size());
		p.slots.push_back(Impl::Slot{});
		p.slots[index].generation = ++p.nextGeneration;
		p.slots[index].surface = std::move(surface);
	}

	Impl::Surface* raw = p.slots[index].surface.get();
	raw->id = UISurfaceId{ index, p.slots[index].generation };
	p.order.push_back(raw);
	p.sortOrder();
	return raw->id;
}

void UISubsystem::destroySurface(UISurfaceId surfaceId) {
	Impl& p = *m_impl;
	Impl::Surface* surface = p.getSurface(surfaceId);
	if (!surface) return;

	if (p.mouseTarget == surfaceId) p.releaseMouseTarget();
	if (p.pressedSurface == surfaceId) p.pressedSurface = {};

	// Detach listeners while the elements are still alive, then unload documents
	// and remove the context (deferred document destruction happens now).
	p.removeListenersForSurface(surfaceId);

	if (surface->context) {
		surface->context->UnloadAllDocuments();
		Rml::RemoveContext(surface->contextName);
		surface->context = nullptr;
	}

	p.order.erase(std::remove(p.order.begin(), p.order.end(), surface), p.order.end());

	for (UInt32 i = 0; i < p.slots.size(); ++i) {
		if (p.slots[i].surface.get() == surface) {
			p.slots[i].surface.reset();
			p.slots[i].generation = ++p.nextGeneration; // Invalidates the old handle.
			p.freeSlots.push_back(i);
			break;
		}
	}
}

bool UISubsystem::setSurfaceVisible(UISurfaceId surfaceId, bool visible) {
	Impl& p = *m_impl;
	Impl::Surface* surface = p.getSurface(surfaceId);
	if (!surface) return false;

	surface->desc.visible = visible;
	if (!visible) {
		if (p.mouseTarget == surfaceId) p.releaseMouseTarget();
		if (p.pressedSurface == surfaceId) {
			if (surface->context) surface->context->ProcessMouseButtonUp(static_cast<int>(UIMouseButton::Left), p.currentModifiers());
			p.pressedSurface = {};
		}
	}
	return true;
}

bool UISubsystem::setSurfaceZOrder(UISurfaceId surfaceId, Int32 zOrder) {
	Impl& p = *m_impl;
	Impl::Surface* surface = p.getSurface(surfaceId);
	if (!surface) return false;
	surface->desc.zOrder = zOrder;
	p.sortOrder();
	return true;
}

bool UISubsystem::setSurfaceAcceptsInput(UISurfaceId surfaceId, bool acceptsInput) {
	Impl& p = *m_impl;
	Impl::Surface* surface = p.getSurface(surfaceId);
	if (!surface) return false;
	surface->desc.acceptsInput = acceptsInput;
	if (!acceptsInput) {
		if (p.mouseTarget == surfaceId) p.releaseMouseTarget();
		if (p.pressedSurface == surfaceId) {
			if (surface->context) surface->context->ProcessMouseButtonUp(static_cast<int>(UIMouseButton::Left), p.currentModifiers());
			p.pressedSurface = {};
		}
	}
	return true;
}

UISurfaceId UISubsystem::findSurface(const String& name) const {
	const Impl& p = *m_impl;
	for (const auto* surface : p.order) {
		if (surface->desc.name == name) return surface->id;
	}
	return {};
}

// ===========================================================================
// Documents
// ===========================================================================

bool UISubsystem::loadDocument(UISurfaceId surfaceId, const String& rmlPath) {
	Impl& p = *m_impl;
	Impl::Surface* surface = p.getSurface(surfaceId);
	if (!surface || !surface->context || !p.rmlInitialised) {
		EError("UI: loadDocument('{}') on an invalid or uninitialized surface", rmlPath);
		return false;
	}

	Rml::ElementDocument* document = surface->context->LoadDocument(rmlPath);
	if (!document) {
		EError("UI: failed to load RML document '{}' on surface '{}'", rmlPath, surface->desc.name);
		return false;
	}

	// RmlUi loads documents hidden (ProcessHeader sets visibility: hidden); show
	// it so it is laid out, rendered and hit-tested.
	document->Show();
	surface->documents.push_back(rmlPath);
	p.attachAllListeners(*surface);
	p.reapplyOverrides(*surface);
	surface->context->Update();
	return true;
}

bool UISubsystem::reloadDocuments(UISurfaceId surfaceId) {
	Impl& p = *m_impl;
	Impl::Surface* surface = p.getSurface(surfaceId);
	if (!surface || !surface->context || !p.rmlInitialised) return false;

	// Detach while the old elements are alive, then unload and force the
	// deferred document destruction to happen before loading the new copies.
	p.detachAllListeners(*surface);
	surface->context->UnloadAllDocuments();
	surface->context->Update();

	const Vector<String> paths = surface->documents;
	surface->documents.clear();

	bool allLoaded = true;
	for (const String& path : paths) {
		Rml::ElementDocument* document = surface->context->LoadDocument(path);
		if (!document) {
			allLoaded = false;
			EError("UI: failed to reload RML document '{}' on surface '{}'", path, surface->desc.name);
			continue;
		}
		document->Show();
		surface->documents.push_back(path);
	}

	p.attachAllListeners(*surface);
	p.reapplyOverrides(*surface);
	surface->context->Update();
	return allLoaded;
}

void UISubsystem::reloadAllDocuments() {
	Impl& p = *m_impl;
	Vector<UISurfaceId> ids;
	ids.reserve(p.order.size());
	for (auto* surface : p.order) ids.push_back(surface->id);
	for (const UISurfaceId id : ids) reloadDocuments(id);
}

// ===========================================================================
// Element model access
// ===========================================================================

bool UISubsystem::setText(UISurfaceId surfaceId, const char* elementId, const String& text) {
	Impl& p = *m_impl;
	Impl::Surface* surface = p.getSurface(surfaceId);
	if (!surface || !elementId || !*elementId) return false;

	Rml::Element* element = p.findElement(*surface, elementId);
	if (!element) {
		EDebug("UI: setText: element '{}' not found on surface '{}'", elementId, surface->desc.name);
		return false;
	}

	const String escaped = escapeRmlText(text);
	element->SetInnerRML(escaped);
	surface->textOverrides[elementId] = text;
	return true;
}

bool UISubsystem::setClass(UISurfaceId surfaceId, const char* elementId, const char* cls, bool on) {
	Impl& p = *m_impl;
	Impl::Surface* surface = p.getSurface(surfaceId);
	if (!surface || !elementId || !*elementId || !cls || !*cls) return false;

	Rml::Element* element = p.findElement(*surface, elementId);
	if (!element) {
		EDebug("UI: setClass: element '{}' not found on surface '{}'", elementId, surface->desc.name);
		return false;
	}

	element->SetClass(String(cls), on);
	surface->classOverrides[elementId][cls] = on;
	return true;
}

String UISubsystem::getValue(UISurfaceId surfaceId, const char* elementId) const {
	const Impl& p = *m_impl;
	Impl::Surface* surface = p.getSurface(surfaceId);
	if (!surface || !elementId || !*elementId) return {};

	Rml::Element* element = p.findElement(*surface, elementId);
	if (!element) return {};

	return elementValueAttribute(element);
}

bool UISubsystem::setValue(UISurfaceId surfaceId, const char* elementId, const String& value) {
	Impl& p = *m_impl;
	Impl::Surface* surface = p.getSurface(surfaceId);
	if (!surface || !elementId || !*elementId) return false;

	Rml::Element* element = p.findElement(*surface, elementId);
	if (!element) {
		EDebug("UI: setValue: element '{}' not found on surface '{}'", elementId, surface->desc.name);
		return false;
	}

	// Only form controls have a settable UI value. SetValue() runs inside
	// rmlui.dll and stores the value in its own "value" attribute; building an
	// RmlUi Variant from an engine String here would hand an engine-pooled
	// buffer to rmlui.dll, which would later free it with the CRT allocator.
	auto* control = rmlui_dynamic_cast<Rml::ElementFormControl*>(element);
	if (!control) {
		EDebug("UI: setValue: element '{}' on surface '{}' is not a form control", elementId, surface->desc.name);
		return false;
	}
	control->SetValue(value);
	surface->valueOverrides[elementId] = value;
	return true;
}

// ===========================================================================
// Element events
// ===========================================================================

int UISubsystem::addClickListener(UISurfaceId surfaceId, const char* elementId, std::function<void()> callback) {
	return m_impl->addListener(surfaceId, elementId, nullptr, Impl::ListenerKind::Click, std::move(callback), {});
}

int UISubsystem::addChangeListener(UISurfaceId surfaceId, const char* elementId, std::function<void(const String&)> callback) {
	return m_impl->addListener(surfaceId, elementId, nullptr, Impl::ListenerKind::Change, {}, std::move(callback));
}

int UISubsystem::addSubmitListener(UISurfaceId surfaceId, const char* elementId, std::function<void(const String&)> callback) {
	return m_impl->addListener(surfaceId, elementId, nullptr, Impl::ListenerKind::Submit, {}, std::move(callback));
}

int UISubsystem::addEventListener(UISurfaceId surfaceId, const char* elementId, const char* eventName, std::function<void(const String&)> callback) {
	return m_impl->addListener(surfaceId, elementId, eventName, Impl::ListenerKind::Generic, {}, std::move(callback));
}

void UISubsystem::removeListener(int handle) {
	Impl& p = *m_impl;
	auto it = p.listeners.find(handle);
	if (it == p.listeners.end()) return;
	p.detachListener(*it->second);
	p.listeners.erase(it);
}

// ===========================================================================
// Localization
// ===========================================================================

void UISubsystem::setTranslator(std::function<String(const String& rawText)> translator) {
	m_impl->translator = std::move(translator);
	m_impl->systemInterface.setTranslator(m_impl->translator);
}

// ===========================================================================
// Input routing
// ===========================================================================

bool UISubsystem::processMouseMove(F32 x, F32 y) {
	Impl& p = *m_impl;
	if (!p.rmlInitialised) return false;

	p.lastMouse = Vec2(x, y);
	p.mouseInside = true;

	Impl::Surface* target = p.pickSurfaceAt(x, y);
	const UISurfaceId targetId = target ? target->id : UISurfaceId{};

	if (p.mouseTarget != targetId) {
		if (Impl::Surface* old = p.getSurface(p.mouseTarget)) {
			if (old->context) old->context->ProcessMouseLeave();
		}
		p.mouseTarget = targetId;
	}

	if (!target || !target->context) return false;

	const F32 scale = Impl::resolveScale(target->desc);
	const Vec2 local = (Vec2(x, y) - target->desc.position) / scale;
	const int localX = std::clamp(static_cast<int>(std::floor(local.x)), 0, target->contextSize.x - 1);
	const int localY = std::clamp(static_cast<int>(std::floor(local.y)), 0, target->contextSize.y - 1);
	target->context->ProcessMouseMove(localX, localY, p.currentModifiers());
	return true;
}

bool UISubsystem::processMouseLeave() {
	Impl& p = *m_impl;
	if (!p.rmlInitialised) return false;
	const bool hadTarget = p.mouseTarget.isValid();
	p.mouseInside = false;
	p.releaseMouseTarget();
	return hadTarget;
}

bool UISubsystem::processMouseButton(UInt32 button, bool down) {
	Impl& p = *m_impl;
	if (!p.rmlInitialised) return false;

	// Make sure the context under the pointer knows its hover state even if the
	// application did not send a move first.
	if (p.mouseInside && !p.mouseTarget.isValid() && p.lastMouse.x >= 0.0f && p.lastMouse.y >= 0.0f) {
		processMouseMove(p.lastMouse.x, p.lastMouse.y);
	}

	Impl::Surface* target = nullptr;
	if (down) {
		target = p.getSurface(p.mouseTarget);
		if (!target) target = p.pickSurfaceAt(p.lastMouse.x, p.lastMouse.y);
	} else {
		// Releases go to the surface that received the press so RmlUi can clear
		// its active chain even if the pointer left the surface meanwhile.
		target = p.getSurface(p.pressedSurface);
		if (!target) target = p.getSurface(p.mouseTarget);
		if (!target) target = p.pickSurfaceAt(p.lastMouse.x, p.lastMouse.y);
	}
	if (!target || !target->context || !target->desc.visible || !target->desc.acceptsInput) return false;

	const int modifiers = p.currentModifiers();
	if (down) {
		p.pressedSurface = target->id;
		target->context->ProcessMouseButtonDown(static_cast<int>(button), modifiers);
	} else {
		p.pressedSurface = {};
		target->context->ProcessMouseButtonUp(static_cast<int>(button), modifiers);
	}
	return true;
}

bool UISubsystem::processMouseWheel(F32 delta) {
	Impl& p = *m_impl;
	if (!p.rmlInitialised) return false;

	if (p.mouseInside && !p.mouseTarget.isValid() && p.lastMouse.x >= 0.0f && p.lastMouse.y >= 0.0f) {
		processMouseMove(p.lastMouse.x, p.lastMouse.y);
	}

	Impl::Surface* target = p.getSurface(p.mouseTarget);
	if (!target) target = p.pickSurfaceAt(p.lastMouse.x, p.lastMouse.y);
	if (!target || !target->context || !target->desc.visible || !target->desc.acceptsInput) return false;

	target->context->ProcessMouseWheel(Rml::Vector2f(0.0f, delta), p.currentModifiers());
	return true;
}

bool UISubsystem::processKeyDown(UInt32 key) {
	Impl& p = *m_impl;
	if (!p.rmlInitialised) return false;

	const UIKey uiKey = static_cast<UIKey>(key);
	const Rml::Input::KeyIdentifier rmlKey = toRmlKey(uiKey);
	if (rmlKey == Rml::Input::KI_UNKNOWN) return false;

	p.updateModifiersForKeyDown(uiKey);
	const int modifiers = p.currentModifiers();

	for (auto it = p.order.rbegin(); it != p.order.rend(); ++it) {
		Impl::Surface* surface = *it;
		if (!surface->desc.visible || !surface->desc.acceptsInput || !surface->context) continue;
		// RmlUi returns true when the event was NOT consumed.
		const bool notConsumed = surface->context->ProcessKeyDown(rmlKey, modifiers);
		if (!notConsumed) return true;
	}
	return false;
}

bool UISubsystem::processKeyUp(UInt32 key) {
	Impl& p = *m_impl;
	if (!p.rmlInitialised) return false;

	const UIKey uiKey = static_cast<UIKey>(key);
	const Rml::Input::KeyIdentifier rmlKey = toRmlKey(uiKey);
	if (rmlKey == Rml::Input::KI_UNKNOWN) return false;

	p.updateModifiersForKeyUp(uiKey);
	const int modifiers = p.currentModifiers();

	for (auto it = p.order.rbegin(); it != p.order.rend(); ++it) {
		Impl::Surface* surface = *it;
		if (!surface->desc.visible || !surface->desc.acceptsInput || !surface->context) continue;
		const bool notConsumed = surface->context->ProcessKeyUp(rmlKey, modifiers);
		if (!notConsumed) return true;
	}
	return false;
}

bool UISubsystem::processTextInput(UInt32 codepoint) {
	Impl& p = *m_impl;
	if (!p.rmlInitialised || codepoint == 0) return false;

	const Rml::Character character = static_cast<Rml::Character>(codepoint);
	for (auto it = p.order.rbegin(); it != p.order.rend(); ++it) {
		Impl::Surface* surface = *it;
		if (!surface->desc.visible || !surface->desc.acceptsInput || !surface->context) continue;
		// RmlUi returns true when the text was NOT consumed; a focused input consumes it.
		const bool notConsumed = surface->context->ProcessTextInput(character);
		if (!notConsumed) return true;
	}
	return false;
}

// ===========================================================================
// Frame
// ===========================================================================

void UISubsystem::update(F32 deltaTime) {
	Impl& p = *m_impl;
	if (!p.rmlInitialised || p.inUpdate) return;
	p.inUpdate = true;

	// RmlUi's clock is driven by deltaTime so that animations/caret blinking stay
	// in step with the frame loop and are deterministic.
	if (deltaTime > 0.0f) p.elapsedSeconds += static_cast<F64>(deltaTime);
	p.systemInterface.setElapsedTime(p.elapsedSeconds);

	for (auto* surface : p.order) {
		if (surface->context) surface->context->Update();
	}

	// Dispatch callbacks after the contexts are updated. The iterator above is
	// not live here, so callbacks may create/destroy surfaces safely.
	p.dispatchPendingCallbacks();

	p.inUpdate = false;
}

void UISubsystem::render(UIPhase phase, const Rendering::Render2DTargetDesc& target) {
	Impl& p = *m_impl;
	if (!p.rmlInitialised || !p.r2d || !p.renderInterface) return;

	Vector<Impl::Surface*> visible;
	for (auto* surface : p.order) {
		if (surface->desc.phase == phase && surface->desc.visible && surface->context) visible.push_back(surface);
	}
	if (visible.empty()) return; // Nothing to draw: do not touch the target / renderer state.

	if (!target.rtv) {
		if (!p.warnedNoTarget) {
			p.warnedNoTarget = true;
			EWarn("UI: render() called for phase {} without a render target; skipping", static_cast<UInt32>(phase));
		}
		return;
	}

	p.r2d->beginPass(target);
	if (!p.r2d->isInPass()) return; // The 2D renderer rejected the target (already logged once).
	p.r2d->setBlendMode(Rendering::Render2DBlend::Premultiplied);

	for (Impl::Surface* surface : visible) {
		const Vec2 position = surface->desc.position;
		const Vec2 size = surface->pixelSize;
		const F32 scale = Impl::resolveScale(surface->desc);

		// Target-pixel surface clip, then the DIP -> pixel transform. RmlUi's own
		// scissor regions are mapped into the same target-pixel space by the
		// render interface and intersect with this outer clip.
		p.r2d->pushClip(position, size);
		const Mat4 transform = glm::translate(Mat4(1.0f), Vec3(position.x, position.y, 0.0f))
			* glm::scale(Mat4(1.0f), Vec3(scale, scale, 1.0f));
		p.r2d->pushTransform(transform);

		RmlUiRenderInterface::SurfaceState state;
		state.origin = position;
		state.size = size;
		state.scale = scale;
		p.renderInterface->beginSurface(state);

		surface->context->Render();

		p.renderInterface->endSurface();
		p.r2d->popTransform();
		p.r2d->popClip();
	}

	p.r2d->endPass();
}

EE_NAMESPACE_UI_END
