// HelixGram Desktop — HelixArchive ZIP chat/selection exporter (HTML/JSON/Markdown + AES-256).
#pragma once

#include "data/data_msg_id.h"
#include <vector>

class PeerData;
class HistoryItem;

namespace Window {
class SessionController;
} // namespace Window

namespace Helix {

// Exports either the full chat history (when selectedIds is empty) or only selected messages
// into a .zip archive (including noforwards/restricted chats, local deleted/edited history,
// cached media, HTML/JSON/Markdown renderers, and optional WinZip AES-256 encryption).
void ShowArchiveBox(
	not_null<Window::SessionController*> controller,
	not_null<PeerData*> peer,
	std::vector<FullMsgId> selectedIds = {});

// Copies selected messages as a formatted timestamped transcript to clipboard.
void CopyFormattedTranscript(
	not_null<Window::SessionController*> controller,
	const std::vector<not_null<HistoryItem*>> &items);

} // namespace Helix
