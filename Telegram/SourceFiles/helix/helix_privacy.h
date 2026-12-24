// HelixGram Desktop — Channel Ad Filter, Duress PIN, Anti-Misclick Guards & Privacy Blur.
#pragma once

#include "data/data_msg_id.h"
#include "data/data_peer_id.h"

#include <QtCore/QByteArray>
#include <QtCore/QString>
#include <rpl/producer.h>

class HistoryItem;
class PeerData;
class UserData;

namespace Window {
class SessionController;
} // namespace Window

namespace Helix::Privacy {

// --- Channel Ad & Keyword/Regex Filter ---
[[nodiscard]] bool MatchesChannelAdFilter(not_null<const HistoryItem*> item);
[[nodiscard]] bool ShouldHideAdMessage(not_null<const HistoryItem*> item);
[[nodiscard]] bool ShouldCollapseAdMessage(not_null<const HistoryItem*> item);
void RevealAdMessage(FullMsgId id);
void ClearRevealedAds();
void ShowAdFilterRulesBox(not_null<Window::SessionController*> controller);

// --- Duress Passcode (salted SHA-256 decoy unlock) ---
[[nodiscard]] bool HasDuressPin();
[[nodiscard]] bool VerifyDuressPin(const QByteArray &passcode);
[[nodiscard]] bool IsDuressActive();
void ActivateDuressMode();
void ResetDuressMode();
[[nodiscard]] bool IsFolderHiddenByDuress(int filterId);
void SetDuressPin(const QString &pin);
void ClearDuressPin();
void ShowDuressSettingsBox(not_null<Window::SessionController*> controller);

// --- Anti-Misclick Guards ---
void ConfirmOutgoingCall(
	not_null<UserData*> user,
	bool video,
	Fn<void()> proceed);
void ConfirmLeavePrivateChat(
	not_null<Window::SessionController*> controller,
	not_null<PeerData*> peer,
	Fn<void()> proceed);

// --- Quick Privacy Blur ("Metro Mode") ---
[[nodiscard]] bool IsBlurActive();
void SetBlurActive(bool active);
void ToggleBlur();
[[nodiscard]] rpl::producer<bool> BlurChanges();

} // namespace Helix::Privacy
