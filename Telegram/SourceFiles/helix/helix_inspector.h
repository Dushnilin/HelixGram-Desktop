// HelixGram Desktop — Message/User Inspector, Registration Date Estimator, Sticker Pack ZIP, TTL & Story Save.
#pragma once

#include <QtCore/QString>
#include <vector>

class DocumentData;
class HistoryItem;
class PeerData;

namespace Data {
class Story;
} // namespace Data

namespace Window {
class SessionController;
} // namespace Window

namespace Helix {

// Estimates Telegram account registration date (2013–2026) from numeric User ID.
[[nodiscard]] QString EstimateRegistrationDate(quint64 userId);

void ShowMessageInspectorBox(
	not_null<Window::SessionController*> controller,
	not_null<HistoryItem*> item);

void ShowUserInspectorBox(
	not_null<Window::SessionController*> controller,
	not_null<PeerData*> peer);

// Downloads all stickers/custom emoji in a pack and packages them into a ZIP archive with manifest.json.
void ExportStickerSetToZip(
	not_null<Window::SessionController*> controller,
	const QString &shortName,
	const QString &title,
	std::vector<not_null<DocumentData*>> documents);

// Silently saves one-time (TTL) photo/video to helix_data/ttl_saved/ when autoSaveTtlMedia is enabled.
void AutoSaveTtlItemIfEnabled(not_null<HistoryItem*> item);

// Saves a currently viewed story photo/video to user's Downloads folder (even if noforwards).
void SaveStoryMediaToDisk(
	not_null<Window::SessionController*> controller,
	not_null<Data::Story*> story);

} // namespace Helix
