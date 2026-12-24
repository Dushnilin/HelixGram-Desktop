// HelixGram Desktop — Ghost Mode 2.0 (zero-leak presence/read suppression & per-chat rules).
#pragma once

#include "data/data_peer_id.h"

#include <QtCore/QString>

class History;
class PeerData;

namespace Main {
class Session;
} // namespace Main

namespace Window {
class SessionController;
} // namespace Window

namespace Helix::Ghost {

// Master Ghost switch helpers.
[[nodiscard]] bool IsMasterActive();
void SetMasterEnabled(not_null<Main::Session*> session, bool enabled);
void SendImmediateOffline(not_null<Main::Session*> session);

// Fine-grained leak checks combining Master, global flags, per-chat overrides & manual bypasses.
[[nodiscard]] bool ShouldBlockOnline();
[[nodiscard]] bool ShouldBlockRead(PeerId peerId);
[[nodiscard]] bool ShouldBlockReadContents(PeerId peerId);
[[nodiscard]] bool ShouldBlockTyping(PeerId peerId);
[[nodiscard]] bool ShouldBlockStories(PeerId peerId);
[[nodiscard]] bool ShouldBlockChannelViews(PeerId peerId);

// Temporary one-shot bypass so manual "Mark Read on Server" or "Mark Read After Send" works cleanly.
void AllowReadTemporarily(PeerId peerId, int durationMs = 4000);
void ClearReadBypass(PeerId peerId);

// Manual "Mark Read on Server" action for Ghost Mode users.
void MarkPeerReadOnServer(
	not_null<Window::SessionController*> controller,
	not_null<PeerData*> peer);

// Hook invoked after sending any outgoing message/media.
void OnOutgoingMessageSent(
	not_null<Main::Session*> session,
	not_null<History*> history);

// Per-chat Ghost override dialog (Default / Always Ghost / Always Normal for Read, Typing, Stories).
void ShowPerChatGhostBox(
	not_null<Window::SessionController*> controller,
	not_null<PeerData*> peer);

// Human-readable summary of current Ghost Mode state (for Main Menu & Settings badges).
[[nodiscard]] QString StatusBadgeText();

} // namespace Helix::Ghost
