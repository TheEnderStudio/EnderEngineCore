#include <PostProcess/PostProcessStack.hpp>

#include <cstring>

EE_NAMESPACE_POSTPROCESS_BEGIN

PostProcessStack::PostProcessStack() = default;
PostProcessStack::~PostProcessStack() = default;

void PostProcessStack::add(Uptr<IPostEffect> effect) {
	if (effect) m_effects.push_back(std::move(effect));
}

void PostProcessStack::insert(UInt32 index, Uptr<IPostEffect> effect) {
	if (!effect) return;
	if (index > (UInt32)m_effects.size()) index = (UInt32)m_effects.size();
	m_effects.insert(m_effects.begin() + (std::ptrdiff_t)index, std::move(effect));
}

bool PostProcessStack::remove(const char* name) {
	if (!name) return false;
	for (size_t i = 0; i < m_effects.size(); ++i) {
		IPostEffect* e = m_effects[i].get();
		if (e && std::strcmp(e->name(), name) == 0) {
			m_effects.erase(m_effects.begin() + (std::ptrdiff_t)i);
			return true;
		}
	}
	return false;
}

bool PostProcessStack::move(const char* name, UInt32 newIndex) {
	if (!name || m_effects.empty()) return false;
	for (size_t i = 0; i < m_effects.size(); ++i) {
		IPostEffect* e = m_effects[i].get();
		if (e && std::strcmp(e->name(), name) == 0) {
			if (newIndex >= (UInt32)m_effects.size()) newIndex = (UInt32)m_effects.size() - 1;
			if ((UInt32)i == newIndex) return true;
			Uptr<IPostEffect> moved = std::move(m_effects[i]);
			m_effects.erase(m_effects.begin() + (std::ptrdiff_t)i);
			m_effects.insert(m_effects.begin() + (std::ptrdiff_t)newIndex, std::move(moved));
			return true;
		}
	}
	return false;
}

IPostEffect* PostProcessStack::find(const char* name) {
	if (!name) return nullptr;
	for (auto& e : m_effects) if (e && std::strcmp(e->name(), name) == 0) return e.get();
	return nullptr;
}

const IPostEffect* PostProcessStack::find(const char* name) const {
	if (!name) return nullptr;
	for (const auto& e : m_effects) if (e && std::strcmp(e->name(), name) == 0) return e.get();
	return nullptr;
}

IPostEffect* PostProcessStack::at(UInt32 index) {
	return index < (UInt32)m_effects.size() ? m_effects[index].get() : nullptr;
}

const IPostEffect* PostProcessStack::at(UInt32 index) const {
	return index < (UInt32)m_effects.size() ? m_effects[index].get() : nullptr;
}

UInt32 PostProcessStack::count() const { return (UInt32)m_effects.size(); }
void PostProcessStack::clear() { m_effects.clear(); }

void PostProcessStack::resize(UInt32 width, UInt32 height) {
	m_width = width;
	m_height = height;
	for (auto& e : m_effects) if (e) e->onResize(width, height);
}

void* PostProcessStack::run(const PostEffectFrame& frame, void* sceneSRV) {
	if (frame.width != m_width || frame.height != m_height) resize(frame.width, frame.height);
	void* color = sceneSRV;
	for (auto& e : m_effects) {
		if (!e || !e->enabled()) continue;
		void* out = e->process(frame, color);
		if (out) color = out;
	}
	return color;
}

EE_NAMESPACE_POSTPROCESS_END
