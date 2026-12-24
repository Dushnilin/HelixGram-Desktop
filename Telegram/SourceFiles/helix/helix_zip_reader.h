// HelixGram Desktop — standard ZIP + WinZip AES-256 (AE-2) archive reader.
#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QString>
#include <vector>

namespace Helix {

struct ZipEntryInfo {
	QString name;
	quint16 compressionMethod = 0;
	quint16 actualMethod = 0; // when WinZip AES (99)
	quint32 compressedSize = 0;
	quint32 uncompressedSize = 0;
	quint32 localHeaderOffset = 0;
	bool isAesEncrypted = false;
	quint8 aesStrength = 0; // 3 = AES-256
};

class ZipReader final {
public:
	bool open(const QString &filePath);
	[[nodiscard]] bool isEncrypted() const;
	[[nodiscard]] const std::vector<ZipEntryInfo> &entries() const {
		return _entries;
	}
	[[nodiscard]] bool extractEntry(
		const QString &name,
		const QString &password,
		QByteArray &outData,
		QString &outError) const;
	[[nodiscard]] bool extractAllToDir(
		const QString &destDir,
		const QString &password,
		QString &outError) const;

private:
	QString _filePath;
	std::vector<ZipEntryInfo> _entries;
};

} // namespace Helix
