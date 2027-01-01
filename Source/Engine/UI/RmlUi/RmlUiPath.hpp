#pragma once

#include <Engine/Core/Types.hpp>

#include <algorithm>
#include <cctype>

EE_NAMESPACE_UI_BEGIN

/// @brief Private path helpers shared by the RmlUi SystemInterface / FileInterface.
///
/// RML documents reference assets relative to themselves (`<link href="hud.rcss">`,
/// `<img src="../14.jpg">`). RmlUi's default JoinPath is URL-based; these helpers
/// normalize `.`/`..` segments and separators so that the FileInterface always
/// receives a clean, forward-slash path that can be looked up on disk and in the
/// resource archive.
namespace PathUtil {

/// @brief true for "/x", "\\x", "C:/x", "C:\\x" and UNC paths.
inline bool isAbsolute(const String& path) {
	if (path.empty()) return false;
	if (path[0] == '/' || path[0] == '\\') return true;
	if (path.size() >= 3 && std::isalpha(static_cast<unsigned char>(path[0])) && path[1] == ':' &&
		(path[2] == '/' || path[2] == '\\')) {
		return true;
	}
	return false;
}

/// @brief Normalize separators, collapse `.` and `..` segments. Keeps an absolute
///        prefix (drive letter or leading slash); relative paths never escape
///        above their root (leading "..") unless they were already relative.
inline String normalize(const String& path) {
	String p = path;
	std::replace(p.begin(), p.end(), '\\', '/');
	if (p.empty()) return {};

	String prefix;
	if (p.size() >= 2 && p[1] == ':' && std::isalpha(static_cast<unsigned char>(p[0]))) {
		prefix = p.substr(0, 2);
		p = p.substr(2);
	}
	const bool absolute = !p.empty() && p[0] == '/';

	Vector<String> parts;
	Size start = 0;
	while (start <= p.size()) {
		const Size slash = p.find('/', start);
		const Size end = (slash == String::npos) ? p.size() : slash;
		String segment = p.substr(start, end - start);
		if (segment == "..") {
			if (!parts.empty() && parts.back() != "..") {
				parts.pop_back();
			} else if (!absolute) {
				parts.push_back(segment);
			}
		} else if (!segment.empty() && segment != ".") {
			parts.push_back(std::move(segment));
		}
		if (slash == String::npos) break;
		start = slash + 1;
	}

	String out = prefix;
	if (absolute) out += '/';
	for (Size i = 0; i < parts.size(); ++i) {
		if (i != 0) out += '/';
		out += parts[i];
	}
	if (out.empty()) out = ".";
	return out;
}

/// @brief Join a resource path onto the directory of a document path.
///
/// Absolute resource paths are only normalized. Relative paths are resolved
/// against the directory containing @p document_path, then normalized
/// (`"ui/hud.rml"` + `"../14.jpg"` -> `"14.jpg"`, `"ui/hud.rml"` + `"hud.rcss"`
/// -> `"ui/hud.rcss"`).
inline String join(const String& document_path, const String& path) {
	if (isAbsolute(path)) return normalize(path);

	String dir;
	if (!document_path.empty()) {
		String doc = document_path;
		std::replace(doc.begin(), doc.end(), '\\', '/');
		const Size slash = doc.rfind('/');
		if (slash != String::npos) dir = doc.substr(0, slash + 1);
	}
	return normalize(dir + path);
}

} // namespace PathUtil

EE_NAMESPACE_UI_END
