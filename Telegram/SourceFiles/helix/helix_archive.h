// HelixGram Desktop — HelixArchive v2 (ZIP Export, Incremental, Auto-Schedules & Built-in Viewer).
#pragma once

#include "data/data_msg_id.h"
#include <QtCore/QString>
#include <vector>

class PeerData;
class HistoryItem;

namespace Window {
class SessionController;
} // namespace Window

namespace Helix {

// Exports either the full chat history (when selectedIds is empty), a single forum topic
// (when topicRootId != 0), or only selected messages into a .zip archive (including
// incremental export from last msgId, noforwards/restricted chats, local deleted/edited history,
// cached media, HTML/JSON/Markdown renderers, custom archive name, and optional WinZip AES-256).
void ShowArchiveBox(
	not_null<Window::SessionController*> controller,
	not_null<PeerData*> peer,
	std::vector<FullMsgId> selectedIds = {},
	MsgId topicRootId = 0,
	QString topicTitle = {});

// Built-in ZIP & AES-256 Archive Viewer (searchable messages.json + open HTML in browser).
void ShowArchiveViewerBox(
	not_null<Window::SessionController*> controller,
	const QString &initialZipPath = {});

// Manage periodic automatic chat archive schedules (or add current peer to schedule).
void ShowArchiveSchedulesBox(
	not_null<Window::SessionController*> controller,
	PeerData *preselectPeer = nullptr);

// Checks due auto-archive schedules (safe to invoke periodically on a timer).
void RunDueArchiveSchedules(not_null<Window::SessionController*> controller);

// Copies selected messages as a formatted timestamped transcript to clipboard.
void CopyFormattedTranscript(
	not_null<Window::SessionController*> controller,
	const std::vector<not_null<HistoryItem*>> &items);

} // namespace Helix
