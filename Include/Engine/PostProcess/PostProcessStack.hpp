#pragma once
/**
 * @file PostProcessStack.hpp
 * @brief An ordered list of independent post-process layers (IPostEffect).
 */
#include <Engine/Core/Types.hpp>
#include "PostEffect.hpp"

EE_NAMESPACE_POSTPROCESS_BEGIN

/// @brief The post-process layer stack: an ordered list of IPostEffect layers.
///
/// The stack only knows the IPostEffect contract: give the current colour to the next enabled
/// layer and take what it returns. Effects never know what runs before or after them, so the
/// order is free - add, insert, move or remove layers at runtime without touching any effect.
class EE_API PostProcessStack {
public:
	PostProcessStack();
	~PostProcessStack();

	EE_NO_COPY(PostProcessStack)
	EE_NO_MOVE(PostProcessStack)

	/// @brief Append an effect at the end of the stack (takes ownership).
	void add(Uptr<IPostEffect> effect);
	/// @brief Insert an effect before @p index (clamped to [0, count()]).
	void insert(UInt32 index, Uptr<IPostEffect> effect);
	/// @brief Remove the effect called @p name. Returns false when there is no such effect.
	bool remove(const char* name);
	/// @brief Move the effect called @p name to @p newIndex (clamped). Returns false if absent.
	bool move(const char* name, UInt32 newIndex);

	/// @brief Effect by name (nullptr when absent).
	IPostEffect* find(const char* name);
	const IPostEffect* find(const char* name) const;
	/// @brief Effect by position in the stack [0, count()).
	IPostEffect* at(UInt32 index);
	const IPostEffect* at(UInt32 index) const;
	UInt32 count() const;
	/// @brief Remove every effect.
	void clear();

	/// @brief Run every enabled effect in order starting from @p sceneSRV.
	/// @return the SRV produced by the last active layer, or @p sceneSRV when none ran.
	void* run(const PostEffectFrame& frame, void* sceneSRV);

	/// @brief Call onResize() on every effect (also triggered automatically by run()).
	void resize(UInt32 width, UInt32 height);
	EE_NODISCARD UInt32 lastWidth() const { return m_width; }
	EE_NODISCARD UInt32 lastHeight() const { return m_height; }

private:
	Vector<Uptr<IPostEffect>> m_effects;
	UInt32 m_width = 0;
	UInt32 m_height = 0;
};

EE_NAMESPACE_POSTPROCESS_END
