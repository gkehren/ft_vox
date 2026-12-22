#pragma once

#include <algorithm>
#include <cstring>
#include <string>
#include <string_view>

struct DeveloperUiFrame;

/// State for the Graphics → Resource pack panel (owned by DeveloperUi).
struct ResourcePackUiState
{
	char pathBuf[512]{};
	/// Full untruncated path when a selected/active path exceeds pathBuf.
	std::string fullPath;
	bool pathTruncated{false};
	/// Last known engine path used to resync the edit buffer (empty = bundled).
	std::string lastActiveRoot;
	std::string status;
	bool statusError{false};
	bool statusWarning{false};
};

/// Copy `path` into `state.pathBuf` without splitting a UTF-8 sequence.
/// Detects truncation instead of silently cutting long paths (issue #495).
/// Returns true if the full path fit in `pathBuf`.
inline bool setResourcePackPath(ResourcePackUiState &state, std::string_view path)
{
	state.fullPath.assign(path);
	const size_t maxBytes = sizeof(state.pathBuf) - 1;
	if (path.size() <= maxBytes)
	{
		std::memcpy(state.pathBuf, path.data(), path.size());
		state.pathBuf[path.size()] = '\0';
		state.pathTruncated = false;
		return true;
	}
	size_t cut = maxBytes;
	while (cut > 0 && (static_cast<unsigned char>(path[cut]) & 0xC0u) == 0x80u)
		--cut;
	std::memcpy(state.pathBuf, path.data(), cut);
	state.pathBuf[cut] = '\0';
	state.pathTruncated = true;
	state.status = "Path exceeds 511-byte input limit; choose a shorter path or pass --resource-pack.";
	state.statusError = true;
	state.statusWarning = false;
	return false;
}

/// Draw path field, Browse, Apply, Use bundled inside an already-open Graphics window.
void drawResourcePackSection(DeveloperUiFrame &frame, ResourcePackUiState &state, bool &showGraphics);

/// Process ImGuiFileDialog for pack directory selection (call every frame).
void displayResourcePackFileDialog(ResourcePackUiState &state, bool &showGraphics);
