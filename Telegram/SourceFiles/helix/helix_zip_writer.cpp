// HelixGram Desktop — ZIP writer (DEFLATE + WinZip AES-256 AE-2 via zlib & OpenSSL).
#include "helix/helix_zip_writer.h"

#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <zlib.h>

#include <cstring>

namespace Helix {
namespace {

constexpr uint16_t kMethodStore = 0;
constexpr uint16_t kMethodDeflate = 8;
constexpr uint16_t kMethodAes = 99;
constexpr uint16_t kFlagEncrypted = 0x0001;
constexpr uint16_t kFlagUtf8 = 0x0800;

QByteArray BuildAesExtraField(uint16_t realMethod) {
	QByteArray extra;
	extra.reserve(11);
	auto push16 = [&](uint16_t v) {
		extra.append(static_cast<char>(v & 0xFF));
		extra.append(static_cast<char>((v >> 8) & 0xFF));
	};
	push16(0x9901);     // WinZip AES extra field header ID
	push16(7);          // Data size (7 bytes)
	push16(2);          // AE-2 vendor version (CRC32 set to 0)
	extra.append('A');
	extra.append('E');
	extra.append(static_cast<char>(3)); // 3 = AES-256
	push16(realMethod); // Actual compression method
	return extra;
}

bool EncryptWinZipAes256(
		const QByteArray &password,
		const QByteArray &plaintext,
		QByteArray &outSalt,
		QByteArray &outPwdVerify,
		QByteArray &outCiphertext,
		QByteArray &outAuthCode) {
	// WinZip AES-256: 16-byte salt, PBKDF2-HMAC-SHA1 (1000 iter) -> 32B encKey + 32B hmacKey + 2B pwdVerify.
	unsigned char salt[16];
	if (RAND_bytes(salt, sizeof(salt)) != 1) {
		return false;
	}
	unsigned char derived[66];
	if (PKCS5_PBKDF2_HMAC_SHA1(
			password.constData(),
			static_cast<int>(password.size()),
			salt,
			sizeof(salt),
			1000,
			sizeof(derived),
			derived) != 1) {
		return false;
	}
	const unsigned char *encKey = derived;
	const unsigned char *hmacKey = derived + 32;
	const unsigned char *pwdVerify = derived + 64;

	outSalt = QByteArray(reinterpret_cast<const char*>(salt), 16);
	outPwdVerify = QByteArray(reinterpret_cast<const char*>(pwdVerify), 2);
	outCiphertext.resize(plaintext.size());

	// WinZip AES-CTR uses little-endian 128-bit counter starting at 1.
	EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
	if (!ctx) {
		return false;
	}
	bool ok = (EVP_EncryptInit_ex(ctx, EVP_aes_256_ecb(), nullptr, encKey, nullptr) == 1);
	if (ok) {
		EVP_CIPHER_CTX_set_padding(ctx, 0);
	}
	uint64_t counter = 1;
	unsigned char counterBlock[16];
	unsigned char keystream[16];
	int outLen = 0;
	const auto total = plaintext.size();
	qsizetype pos = 0;
	while (ok && pos < total) {
		std::memset(counterBlock, 0, sizeof(counterBlock));
		uint64_t c = counter++;
		for (int i = 0; i < 8; ++i) {
			counterBlock[i] = static_cast<unsigned char>((c >> (8 * i)) & 0xFF);
		}
		if (EVP_EncryptUpdate(ctx, keystream, &outLen, counterBlock, 16) != 1) {
			ok = false;
			break;
		}
		const auto block = std::min<qsizetype>(16, total - pos);
		for (qsizetype i = 0; i < block; ++i) {
			outCiphertext[pos + i] = static_cast<char>(
				static_cast<unsigned char>(plaintext[pos + i]) ^ keystream[i]);
		}
		pos += block;
	}
	EVP_CIPHER_CTX_free(ctx);
	if (!ok) {
		return false;
	}

	unsigned char mac[EVP_MAX_MD_SIZE];
	unsigned int macLen = 0;
	if (!HMAC(
			EVP_sha1(),
			hmacKey,
			32,
			reinterpret_cast<const unsigned char*>(outCiphertext.constData()),
			static_cast<size_t>(outCiphertext.size()),
			mac,
			&macLen) || macLen < 10) {
		return false;
	}
	outAuthCode = QByteArray(reinterpret_cast<const char*>(mac), 10);
	return true;
}

} // namespace

ZipWriter::ZipWriter(const QString &filePath, const QString &password)
: _file(filePath)
, _passwordUtf8(password.toUtf8()) {
}

ZipWriter::~ZipWriter() {
	if (_opened && !_finished) {
		[[maybe_unused]] const auto ok = finish();
	}
}

bool ZipWriter::open() {
	if (_opened) {
		return true;
	}
	_opened = _file.open(QIODevice::WriteOnly | QIODevice::Truncate);
	return _opened;
}

void ZipWriter::writeU16(QByteArray &buf, uint16_t v) {
	buf.append(static_cast<char>(v & 0xFF));
	buf.append(static_cast<char>((v >> 8) & 0xFF));
}

void ZipWriter::writeU32(QByteArray &buf, uint32_t v) {
	buf.append(static_cast<char>(v & 0xFF));
	buf.append(static_cast<char>((v >> 8) & 0xFF));
	buf.append(static_cast<char>((v >> 16) & 0xFF));
	buf.append(static_cast<char>((v >> 24) & 0xFF));
}

QByteArray ZipWriter::deflateRaw(const QByteArray &input, bool &ok) {
	ok = false;
	if (input.isEmpty()) {
		ok = true;
		return QByteArray();
	}
	z_stream strm{};
	if (deflateInit2(&strm, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
		return QByteArray();
	}
	strm.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(input.constData()));
	strm.avail_in = static_cast<uInt>(input.size());

	QByteArray out;
	out.resize(static_cast<qsizetype>(deflateBound(&strm, static_cast<uLong>(input.size()))) + 64);
	strm.next_out = reinterpret_cast<Bytef*>(out.data());
	strm.avail_out = static_cast<uInt>(out.size());

	const int ret = deflate(&strm, Z_FINISH);
	deflateEnd(&strm);
	if (ret != Z_STREAM_END) {
		return QByteArray();
	}
	out.resize(static_cast<qsizetype>(strm.total_out));
	ok = true;
	return out;
}

bool ZipWriter::addFile(const QString &entryName, const QString &diskPath) {
	QFile f(diskPath);
	if (!f.open(QIODevice::ReadOnly)) {
		return false;
	}
	return addEntry(entryName, f.readAll());
}

bool ZipWriter::addEntry(const QString &entryName, const QByteArray &data) {
	if (!_opened || _finished) {
		return false;
	}
	auto normalized = entryName;
	normalized.replace('\\', '/');
	while (normalized.startsWith('/')) {
		normalized.remove(0, 1);
	}
	const auto nameUtf8 = normalized.toUtf8();
	const auto uncompSize = static_cast<uint32_t>(data.size());
	const auto crc = static_cast<uint32_t>(::crc32(
		0L,
		reinterpret_cast<const Bytef*>(data.constData()),
		static_cast<uInt>(data.size())));

	bool deflateOk = false;
	QByteArray deflated = deflateRaw(data, deflateOk);
	uint16_t realMethod = kMethodStore;
	QByteArray payload = data;
	if (deflateOk && deflated.size() < data.size()) {
		realMethod = kMethodDeflate;
		payload = std::move(deflated);
	}

	CentralEntry ce;
	ce.nameUtf8 = nameUtf8;
	ce.uncompSize = uncompSize;
	ce.localHeaderOffset = static_cast<uint32_t>(_offset);

	QByteArray writeBody;
	if (!_passwordUtf8.isEmpty()) {
		QByteArray salt, pwdVerify, cipher, auth;
		if (!EncryptWinZipAes256(_passwordUtf8, payload, salt, pwdVerify, cipher, auth)) {
			return false;
		}
		ce.flags = kFlagUtf8 | kFlagEncrypted;
		ce.method = kMethodAes;
		ce.crc32 = 0; // Required by AE-2 spec
		ce.extraField = BuildAesExtraField(realMethod);
		writeBody.reserve(salt.size() + pwdVerify.size() + cipher.size() + auth.size());
		writeBody.append(salt);
		writeBody.append(pwdVerify);
		writeBody.append(cipher);
		writeBody.append(auth);
		ce.compSize = static_cast<uint32_t>(writeBody.size());
	} else {
		ce.flags = kFlagUtf8;
		ce.method = realMethod;
		ce.crc32 = crc;
		writeBody = std::move(payload);
		ce.compSize = static_cast<uint32_t>(writeBody.size());
	}

	QByteArray hdr;
	hdr.reserve(30 + ce.nameUtf8.size() + ce.extraField.size());
	writeU32(hdr, 0x04034B50); // Local file header signature
	writeU16(hdr, _passwordUtf8.isEmpty() ? 20 : 51);
	writeU16(hdr, ce.flags);
	writeU16(hdr, ce.method);
	writeU16(hdr, 0); // mod time
	writeU16(hdr, 0x5821); // mod date
	writeU32(hdr, ce.crc32);
	writeU32(hdr, ce.compSize);
	writeU32(hdr, ce.uncompSize);
	writeU16(hdr, static_cast<uint16_t>(ce.nameUtf8.size()));
	writeU16(hdr, static_cast<uint16_t>(ce.extraField.size()));
	hdr.append(ce.nameUtf8);
	hdr.append(ce.extraField);

	if (_file.write(hdr) != hdr.size() || _file.write(writeBody) != writeBody.size()) {
		return false;
	}
	_offset += static_cast<uint64_t>(hdr.size() + writeBody.size());
	_entries.push_back(std::move(ce));
	return true;
}

bool ZipWriter::finish() {
	if (!_opened || _finished) {
		return _finished;
	}
	_finished = true;
	const auto cdOffset = static_cast<uint32_t>(_offset);
	QByteArray cd;
	for (const auto &ce : _entries) {
		writeU32(cd, 0x02014B50); // Central directory header signature
		writeU16(cd, _passwordUtf8.isEmpty() ? 20 : 51);
		writeU16(cd, _passwordUtf8.isEmpty() ? 20 : 51);
		writeU16(cd, ce.flags);
		writeU16(cd, ce.method);
		writeU16(cd, 0);
		writeU16(cd, 0x5821);
		writeU32(cd, ce.crc32);
		writeU32(cd, ce.compSize);
		writeU32(cd, ce.uncompSize);
		writeU16(cd, static_cast<uint16_t>(ce.nameUtf8.size()));
		writeU16(cd, static_cast<uint16_t>(ce.extraField.size()));
		writeU16(cd, 0); // comment len
		writeU16(cd, 0); // disk number
		writeU16(cd, 0); // internal attrs
		writeU32(cd, 0); // external attrs
		writeU32(cd, ce.localHeaderOffset);
		cd.append(ce.nameUtf8);
		cd.append(ce.extraField);
	}

	QByteArray eocd;
	writeU32(eocd, 0x06054B50);
	writeU16(eocd, 0);
	writeU16(eocd, 0);
	writeU16(eocd, static_cast<uint16_t>(_entries.size()));
	writeU16(eocd, static_cast<uint16_t>(_entries.size()));
	writeU32(eocd, static_cast<uint32_t>(cd.size()));
	writeU32(eocd, cdOffset);
	writeU16(eocd, 0);

	const bool ok = (_file.write(cd) == cd.size())
		&& (_file.write(eocd) == eocd.size())
		&& _file.flush();
	_file.close();
	return ok;
}

} // namespace Helix
