#pragma once

#include <Engine/Core/Types.hpp>

#include <RmlUi/Core/EventListener.h>

#include <functional>

EE_NAMESPACE_UI_BEGIN

/**
 * @brief Private RmlUi EventListener bridge owned by UISubsystem.
 *
 * The bridge only forwards the RmlUi event to a callback; UISubsystem uses that
 * callback to queue an engine-level listener invocation which is later
 * dispatched inside UISubsystem::update(). The listener object is owned by the
 * UISubsystem listener table and is always detached from its element before it
 * is destroyed.
 */
class RmlUiEventListener final : public Rml::EventListener {
public:
	/// @brief Invoked synchronously by RmlUi while it dispatches an event.
	std::function<void(Rml::Event&)> onEvent;

	void ProcessEvent(Rml::Event& event) override {
		if (onEvent) onEvent(event);
	}
};

EE_NAMESPACE_UI_END
