#include "RmlUiFileInterface.hpp"
#include "RmlUiPath.hpp"

#include <Core/Log.hpp>
#include <Resource/ResourcesManager.hpp>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

EE_NAMESPACE_UI_BEGIN

namespace {

/// @brief Try to read a regular file from disk. Returns false when missing/unreadable.
bool readDiskFile(const String& path, Vector<Byte>& out) {
	std::error_code ec;
	const Path fsPath(path);
	if (!std::filesystem::is_regular_file(fsPath, ec) || ec) return false;

	std::ifstream in(fsPath, std::ios::binary);
	if (!in) return false;

	in.seekg(0, std::ios::end);
	const std::streamoff length = in.tellg();
	if (length < 0) return false;
	in.seekg(0, std::ios::beg);

	out.resize(static_cast<Size>(length));
	if (length > 0) {
		in.read(reinterpret_cast<char*>(out.data()), length);
		if (!in) {
			out.clear();
			return false;
		}
	}
	return true;
}

/// @brief Build the ordered list of candidate paths for a resource name.
Vector<String> buildCandidates(const String& path) {
	Vector<String> candidates;
	auto add = [&candidates](String candidate) {
		if (candidate.empty() || candidate == ".") return;
		if (std::find(candidates.begin(), candidates.end(), candidate) == candidates.end()) {
			candidates.push_back(std::move(candidate));
		}
	};

	const String normalized = PathUtil::normalize(path);
	add(path);
	add(normalized);

	if (!PathUtil::isAbsolute(normalized)) {
		const Size slash = normalized.rfind('/');
		const String basename = (slash == String::npos) ? normalized : normalized.substr(slash + 1);
		if (normalized.rfind("Assets/", 0) != 0) add("Assets/" + normalized);
		add(basename);
		add("Assets/" + basename);
	}
	return candidates;
}

} // namespace

RmlUiFileInterface::~RmlUiFileInterface() {
	m_files.clear();
}

bool RmlUiFileInterface::readFile(const String& path, Vector<Byte>& out_data) const {
	out_data.clear();
	if (path.empty()) return false;

	const Vector<String> candidates = buildCandidates(path);
	ResourcesManager& resources = ResourcesManager::getInstance();
	const bool archiveMounted = resources.isMounted();

	for (const String& candidate : candidates) {
		if (readDiskFile(candidate, out_data)) return true;

		if (archiveMounted && !PathUtil::isAbsolute(candidate)) {
			auto result = resources.readFileEx(ResPath(candidate));
			if (result.isOk()) {
				out_data = std::move(result.value());
				return true;
			}
		}
	}
	return false;
}

Rml::FileHandle RmlUiFileInterface::Open(const Rml::String& path) {
	Vector<Byte> bytes;
	if (!readFile(path, bytes)) {
		EError("RmlUi: cannot open '{}' (tried disk and the mounted resource archive)", path);
		return 0;
	}

	auto entry = std::make_unique<FileEntry>();
	entry->bytes = std::move(bytes);
	entry->position = 0;

	const Rml::FileHandle handle = m_nextHandle++;
	m_files.emplace(handle, std::move(entry));
	return handle;
}

void RmlUiFileInterface::Close(Rml::FileHandle file) {
	m_files.erase(file);
}

size_t RmlUiFileInterface::Read(void* buffer, size_t size, Rml::FileHandle file) {
	if (!buffer || size == 0) return 0;
	auto it = m_files.find(file);
	if (it == m_files.end()) return 0;

	FileEntry& entry = *it->second;
	if (entry.position >= entry.bytes.size()) return 0;

	const Size available = entry.bytes.size() - entry.position;
	const Size count = std::min(size, available);
	std::memcpy(buffer, entry.bytes.data() + entry.position, count);
	entry.position += count;
	return count;
}

bool RmlUiFileInterface::Seek(Rml::FileHandle file, long offset, int origin) {
	auto it = m_files.find(file);
	if (it == m_files.end()) return false;

	FileEntry& entry = *it->second;
	Int64 base = 0;
	switch (origin) {
	case SEEK_SET: base = 0; break;
	case SEEK_CUR: base = static_cast<Int64>(entry.position); break;
	case SEEK_END: base = static_cast<Int64>(entry.bytes.size()); break;
	default: return false;
	}

	const Int64 target = base + static_cast<Int64>(offset);
	if (target < 0 || static_cast<Size>(target) > entry.bytes.size()) return false;
	entry.position = static_cast<Size>(target);
	return true;
}

size_t RmlUiFileInterface::Tell(Rml::FileHandle file) {
	auto it = m_files.find(file);
	if (it == m_files.end()) return 0;
	return it->second->position;
}

size_t RmlUiFileInterface::Length(Rml::FileHandle file) {
	auto it = m_files.find(file);
	if (it == m_files.end()) return 0;
	return it->second->bytes.size();
}

EE_NAMESPACE_UI_END
