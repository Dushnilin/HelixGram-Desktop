// HelixGram Desktop — standard ZIP + WinZip AES-256 (AE-2) archive reader implementation.
#include "helix/helix_zip_reader.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <zlib.h>

#include <algorithm>
#include <cstring>

namespace Helix {
namespace {

quint16 ReadLe16(const uchar *p) {
	return static_cast<quint16>(p[0])
		| (static_cast<quint16>(p[1]) << 8);
}

quint32 ReadLe32(const uchar *p) {
	return static_cast<quint32>(p[0])
		| (static_cast<quint32>(p[1]) << 8)
		| (static_cast<quint32>(p[2]) << 16)
		| (static_cast<quint32>(p[3]) << 24);
}

bool InflateRaw(const QByteArray &in, QByteArray &out) {
	z_stream strm{};
	if (inflateInit2(&strm, -MAX_WBITS) != Z_OK) {
		return false;
	}
	const auto guard = gsl::finally([&] { inflateEnd(&strm); });

	strm.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(in.constData()));
	strm.avail_in = static_cast<uInt>(in.size());

	out.clear();
	char buf[32768];
	int ret = Z_OK;
	while (ret != Z_STREAM_END) {
		strm.next_out = reinterpret_cast<Bytef*>(buf);
		strm.avail_out = sizeof(buf);
		ret = inflate(&strm, Z_NO_FLUSH);
		if (ret != Z_OK && ret != Z_STREAM_END) {
			return false;
		}
		const auto produced = sizeof(buf) - strm.avail_out;
		if (produced > 0) {
			out.append(buf, static_cast<qsizetype>(produced));
		}
		if (strm.avail_in == 0 && produced == 0 && ret != Z_STREAM_END) {
			break;
		}
	}
	return (ret == Z_STREAM_END);
}

// WinZip AES-256 CTR decryption matching helix_zip_writer.cpp (AE-2, 16-byte salt, 10-byte HMAC-SHA1).
bool DecryptWinZipAes256(
		const QByteArray &payload,
		const QString &password,
		QByteArray &outPlain,
		QString &outError) {
	// Layout: [16B salt][2B pwd verify][ciphertext...][10B auth code]
	if (payload.size() < 16 + 2 + 10) {
		outError = u"Truncated AES ZIP entry"_q;
		return false;
	}
	const auto salt = payload.left(16);
	const auto storedVerify = payload.mid(16, 2);
	const auto ciphertext = payload.mid(18, payload.size() - 28);
	const auto storedMac = payload.right(10);

	const auto passUtf8 = password.toUtf8();
	unsigned char derived[66] = {};
	if (PKCS5_PBKDF2_HMAC_SHA1(
			passUtf8.constData(),
			passUtf8.size(),
			reinterpret_cast<const unsigned char*>(salt.constData()),
			salt.size(),
			1000,
			sizeof(derived),
			derived) != 1) {
		outError = u"PBKDF2 derivation failed"_q;
		return false;
	}

	const unsigned char *encKey = derived;      // 32 bytes
	const unsigned char *hmacKey = derived + 32; // 32 bytes
	const unsigned char *pwdVerify = derived + 64; // 2 bytes

	if (CRYPTO_memcmp(pwdVerify, storedVerify.constData(), 2) != 0) {
		outError = u"Wrong archive password"_q;
		return false;
	}

	unsigned char mac[EVP_MAX_MD_SIZE] = {};
	unsigned int macLen = 0;
	if (!HMAC(
			EVP_sha1(),
			hmacKey,
			32,
			reinterpret_cast<const unsigned char*>(ciphertext.constData()),
			static_cast<size_t>(ciphertext.size()),
			mac,
			&macLen)
		|| macLen < 10
		|| CRYPTO_memcmp(mac, storedMac.constData(), 10) != 0) {
		outError = u"AES authentication check failed (wrong password or corrupted file)"_q;
		return false;
	}

	EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
	if (!ctx) {
		outError = u"Failed to allocate AES context"_q;
		return false;
	}
	const auto ctxGuard = gsl::finally([&] { EVP_CIPHER_CTX_free(ctx); });

	if (EVP_EncryptInit_ex(ctx, EVP_aes_256_ecb(), nullptr, encKey, nullptr) != 1) {
		outError = u"Failed to initialize AES-256"_q;
		return false;
	}
	EVP_CIPHER_CTX_set_padding(ctx, 0);

	outPlain.resize(ciphertext.size());
	unsigned char counter[16] = {};
	unsigned char keystream[16] = {};
	quint64 blockIndex = 1;
	qsizetype offset = 0;
	while (offset < ciphertext.size()) {
		std::memset(counter, 0, sizeof(counter));
		quint64 c = blockIndex++;
		for (int i = 0; i < 8; ++i) {
			counter[i] = static_cast<unsigned char>(c & 0xFF);
			c >>= 8;
		}
		int outLen = 0;
		EVP_EncryptUpdate(ctx, keystream, &outLen, counter, 16);
		const auto chunk = std::min<qsizetype>(16, ciphertext.size() - offset);
		for (qsizetype i = 0; i < chunk; ++i) {
			outPlain[offset + i] = static_cast<char>(
				static_cast<unsigned char>(ciphertext[offset + i]) ^ keystream[i]);
		}
		offset += chunk;
	}
	return true;
}

} // namespace

bool ZipReader::open(const QString &filePath) {
	_entries.clear();
	_filePath = filePath;

	QFile f(filePath);
	if (!f.open(QIODevice::ReadOnly)) {
		return false;
	}
	const auto fileSize = f.size();
	if (fileSize < 22) {
		return false;
	}

	// Search backwards for End of Central Directory (0x06054b50) within last 65KB.
	const qint64 searchLen = std::min<qint64>(fileSize, 65557);
	f.seek(fileSize - searchLen);
	const auto tail = f.read(searchLen);
	const auto *td = reinterpret_cast<const uchar*>(tail.constData());

	qint64 eocdPos = -1;
	for (qint64 i = tail.size() - 22; i >= 0; --i) {
		if (ReadLe32(td + i) == 0x06054b50u) {
			eocdPos = i;
			break;
		}
	}
	if (eocdPos < 0) {
		return false;
	}

	const auto totalEntries = ReadLe16(td + eocdPos + 10);
	const auto cdSize = ReadLe32(td + eocdPos + 12);
	const auto cdOffset = ReadLe32(td + eocdPos + 16);
	if (static_cast<qint64>(cdOffset) + static_cast<qint64>(cdSize) > fileSize) {
		return false;
	}

	f.seek(cdOffset);
	const auto cd = f.read(cdSize);
	const auto *p = reinterpret_cast<const uchar*>(cd.constData());
	qsizetype pos = 0;

	for (quint16 i = 0; i < totalEntries && pos + 46 <= cd.size(); ++i) {
		if (ReadLe32(p + pos) != 0x02014b50u) {
			break;
		}
		ZipEntryInfo info;
		info.compressionMethod = ReadLe16(p + pos + 10);
		info.actualMethod = info.compressionMethod;
		info.compressedSize = ReadLe32(p + pos + 20);
		info.uncompressedSize = ReadLe32(p + pos + 24);
		const auto nameLen = ReadLe16(p + pos + 28);
		const auto extraLen = ReadLe16(p + pos + 30);
		const auto commentLen = ReadLe16(p + pos + 32);
		info.localHeaderOffset = ReadLe32(p + pos + 42);

		if (pos + 46 + nameLen + extraLen + commentLen > cd.size()) {
			break;
		}
		info.name = QString::fromUtf8(
			reinterpret_cast<const char*>(p + pos + 46),
			nameLen);

		// Parse extra fields for WinZip AES header (0x9901).
		qsizetype ex = pos + 46 + nameLen;
		const qsizetype exEnd = ex + extraLen;
		while (ex + 4 <= exEnd) {
			const auto headerId = ReadLe16(p + ex);
			const auto dataSize = ReadLe16(p + ex + 2);
			ex += 4;
			if (ex + dataSize > exEnd) {
				break;
			}
			if (headerId == 0x9901 && dataSize >= 7) {
				info.isAesEncrypted = true;
				info.aesStrength = p[ex + 4];
				info.actualMethod = ReadLe16(p + ex + 5);
			}
			ex += dataSize;
		}

		if (info.compressionMethod == 99) {
			info.isAesEncrypted = true;
		}
		_entries.push_back(std::move(info));
		pos += 46 + nameLen + extraLen + commentLen;
	}
	return !_entries.empty();
}

bool ZipReader::isEncrypted() const {
	for (const auto &e : _entries) {
		if (e.isAesEncrypted) {
			return true;
		}
	}
	return false;
}

bool ZipReader::extractEntry(
		const QString &name,
		const QString &password,
		QByteArray &outData,
		QString &outError) const {
	const ZipEntryInfo *target = nullptr;
	for (const auto &e : _entries) {
		if (e.name == name) {
			target = &e;
			break;
		}
	}
	if (!target) {
		outError = u"Entry not found: "_q + name;
		return false;
	}

	QFile f(_filePath);
	if (!f.open(QIODevice::ReadOnly)) {
		outError = u"Cannot open ZIP file"_q;
		return false;
	}
	if (!f.seek(target->localHeaderOffset)) {
		outError = u"Invalid local header offset"_q;
		return false;
	}
	const auto hdr = f.read(30);
	if (hdr.size() < 30) {
		outError = u"Truncated local header"_q;
		return false;
	}
	const auto *h = reinterpret_cast<const uchar*>(hdr.constData());
	if (ReadLe32(h) != 0x04034b50u) {
		outError = u"Invalid local header signature"_q;
		return false;
	}
	const auto nameLen = ReadLe16(h + 26);
	const auto extraLen = ReadLe16(h + 28);
	f.seek(static_cast<qint64>(target->localHeaderOffset) + 30 + nameLen + extraLen);
	const auto raw = f.read(target->compressedSize);
	if (static_cast<quint32>(raw.size()) != target->compressedSize) {
		outError = u"Truncated entry data"_q;
		return false;
	}

	QByteArray payload;
	if (target->isAesEncrypted) {
		if (!DecryptWinZipAes256(raw, password, payload, outError)) {
			return false;
		}
	} else {
		payload = raw;
	}

	const auto method = target->isAesEncrypted
		? target->actualMethod
		: target->compressionMethod;
	if (method == 0) {
		outData = std::move(payload);
		return true;
	}
	if (method == 8) {
		if (!InflateRaw(payload, outData)) {
			outError = u"Deflate decompression failed"_q;
			return false;
		}
		return true;
	}
	outError = QString(u"Unsupported compression method: %1"_q).arg(method);
	return false;
}

bool ZipReader::extractAllToDir(
		const QString &destDir,
		const QString &password,
		QString &outError) const {
	QDir root(destDir);
	if (!root.exists()) {
		root.mkpath(u"."_q);
	}
	const auto canonicalRoot = QDir(destDir).canonicalPath();
	for (const auto &e : _entries) {
		if (e.name.endsWith('/')) {
			continue;
		}
		// Prevent zip-slip path traversal.
		auto cleanName = e.name;
		cleanName.replace('\\', '/');
		if (cleanName.startsWith('/') || cleanName.contains(u".."_q)) {
			continue;
		}
		QByteArray data;
		if (!extractEntry(e.name, password, data, outError)) {
			return false;
		}
		const auto fullPath = root.filePath(cleanName);
		QFileInfo fi(fullPath);
		QDir().mkpath(fi.absolutePath());
		if (!canonicalRoot.isEmpty()
			&& !QDir(fi.absolutePath()).canonicalPath().startsWith(canonicalRoot)) {
			continue;
		}
		QFile out(fullPath);
		if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
			outError = u"Cannot write file: "_q + cleanName;
			return false;
		}
		out.write(data);
	}
	return true;
}

} // namespace Helix
