#pragma once

#include <Engine/Core/Types.hpp>

#include <RmlUi/Core/FileInterface.h>

#include <unordered_map>

EE_NAMESPACE_UI_BEGIN

/**
 * @brief Private RmlUi FileInterface for EnderEngine (RmlUi-facing header).
 *
 * Serves RML/RCSS documents, fonts and images either from disk or from the
 * engine resource archive. Files are read completely into memory on Open()
 * (the resources manager is synchronous), so Read/Seek/Tell/Length are served
 * from the memory buffer.
 *
 * Path resolution (in order, for each candidate):
 *   1. disk, relative to the process working directory (or absolute);
 *   2. the mounted ResourcesManager archive (virtual path).
 *
 * Candidate paths: the path as given, the normalized path (separators and
 * `.`/`..` collapsed), "Assets/<path>", the basename, "Assets/<basename>".
 * The basename fallbacks let `ui/hud.rml` reference `msyh.ttc` / `14.jpg`,
 * which live at the root of the game resource archive while the RML documents
 * live in `ui/`. `JoinPath` already normalizes `ui/../14.jpg` to `14.jpg`.
 *
 * Font loading (Rml::LoadFontFace) and image loading
 * (RenderInterface::LoadTexture) go through this interface, so both work with
 * the archive and with plain disk files. Failed opens log the path and the
 * places that were tried.
 */
class RmlUiFileInterface final : public Rml::FileInterface {
public:
	RmlUiFileInterface() = default;
	~RmlUiFileInterface() override;

	RmlUiFileInterface(const RmlUiFileInterface&) = delete;
	RmlUiFileInterface& operator=(const RmlUiFileInterface&) = delete;

	// Rml::FileInterface
	Rml::FileHandle Open(const Rml::String& path) override;
	void Close(Rml::FileHandle file) override;
	size_t Read(void* buffer, size_t size, Rml::FileHandle file) override;
	bool Seek(Rml::FileHandle file, long offset, int origin) override;
	size_t Tell(Rml::FileHandle file) override;
	size_t Length(Rml::FileHandle file) override;
	// LoadFile() is intentionally NOT overridden: the base implementation in
	// rmlui.dll calls Open/Read/Length and writes the engine's FileInterface::LoadFile
	// callback on Rml::String&. rmlui.dll allocates that string with its own CRT
	// heap; an override here would allocate it with the engine's pooled new and
	// crash when rmlui.dll frees it (EE_POOL_GLOBAL_NEW).

	/// @brief Read a whole file using the same resolution rules as Open().
	/// @return true and the file bytes when a candidate was found.
	bool readFile(const String& path, Vector<Byte>& out_data) const;

private:
	struct FileEntry {
		Vector<Byte> bytes;
		Size position = 0;
	};

	HashMap<Rml::FileHandle, Uptr<FileEntry>> m_files;
	Rml::FileHandle m_nextHandle = 1;
};

EE_NAMESPACE_UI_END
