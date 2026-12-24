// HelixGram Desktop — Unified Cross-Platform Encrypted Backup (.helixbackup v1, AES-256-GCM).
#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QString>

namespace Window {
class SessionController;
} // namespace Window

namespace Helix {

// Exports all HelixGram settings, notes, vault, filters, per-chat ghost, quick replies,
// bookmarks, schedules (and optionally AI/Whisper keys) into PBKDF2-HMAC-SHA256 + AES-256-GCM
// .helixbackup JSON container, 100% interoperable with HelixGram Android v13.4.6.6+.
[[nodiscard]] QByteArray BuildEncryptedBackup(
	const QString &password,
	bool includeAiSecrets,
	QString &outError);

// Decrypts and imports a .helixbackup container (from Desktop or Android).
[[nodiscard]] bool RestoreEncryptedBackup(
	const QByteArray &rawBytes,
	const QString &password,
	QString &outSummary,
	QString &outError);

void ShowEncryptedBackupBox(not_null<Window::SessionController*> controller);

} // namespace Helix
