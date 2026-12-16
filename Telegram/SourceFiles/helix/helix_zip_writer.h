// HelixGram Desktop — ZIP writer supporting plain DEFLATE and WinZip AES-256 (AE-2).
#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QFile>
#include <QtCore/QString>
#include <cstdint>
#include <vector>

namespace Helix {

class ZipWriter final {
public:
	explicit ZipWriter(const QString &filePath, const QString &password = QString());
	~ZipWriter();

	[[nodiscard]] bool open();
	[[nodiscard]] bool addEntry(const QString &entryName, const QByteArray &data);
	[[nodiscard]] bool addFile(const QString &entryName, const QString &diskPath);
	[[nodiscard]] bool finish();

private:
	struct CentralEntry {
		QByteArray nameUtf8;
		uint16_t flags = 0;
		uint16_t method = 0;
		uint32_t crc32 = 0;
		uint32_t compSize = 0;
		uint32_t uncompSize = 0;
		uint32_t localHeaderOffset = 0;
		QByteArray extraField;
	};

	void writeU16(QByteArray &buf, uint16_t v);
	void writeU32(QByteArray &buf, uint32_t v);
	[[nodiscard]] QByteArray deflateRaw(const QByteArray &input, bool &ok);

	QFile _file;
	QByteArray _passwordUtf8;
	std::vector<CentralEntry> _entries;
	uint64_t _offset = 0;
	bool _opened = false;
	bool _finished = false;
};

} // namespace Helix
