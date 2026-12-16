// HelixGram Desktop — Content Freedom, Smart Re-upload Forward, URL Cleaner & EXIF Stripper.
#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QString>

class HistoryItem;

namespace Api {
struct SendAction;
} // namespace Api

namespace Helix {

// Strips common tracking query params (utm_*, fbclid, yclid, igshid, si, etc.) from HTTP(S) URLs.
[[nodiscard]] QString CleanTrackingUrl(const QString &url);

// Re-encodes JPEG/PNG/WebP image bytes without EXIF/GPS/XMP metadata when enabled.
[[nodiscard]] QByteArray StripImageMetadataIfNeeded(
	const QByteArray &rawBytes,
	const QString &mimeType);

// Intercepts forwarding of messages from noforwards peers/items and sends a local copy instead.
// Returns true if the message was handled via copy re-upload.
[[nodiscard]] bool SmartForwardIfRestricted(
	not_null<HistoryItem*> item,
	const Api::SendAction &action);

} // namespace Helix
