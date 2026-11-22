/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "core/mg_vault_crypto.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QStringList>

#include <openssl/evp.h>
#include <openssl/rand.h>

#include <memory>

namespace MG {
namespace {

constexpr auto kMagic = "mgvault1";
constexpr auto kAad = "mgvault1";
constexpr auto kCheck = "mgvault-check";
constexpr auto kMessagePrefix = "mgv1:";
constexpr auto kTagSize = 16;

// 128 * r * N for n = 20 at r = 8 is 1 GiB: a phone cannot do that, so a
// header asking for more than this is refused rather than tried.
constexpr auto kMaxMemory = quint64(256) * 1024 * 1024;

[[nodiscard]] bool ValidParameters(int logN, int r, int p) {
	return (logN >= 10 && logN <= 20)
		&& (r >= 1 && r <= 16)
		&& (p >= 1 && p <= 4)
		&& (quint64(128) * quint64(r) * (quint64(1) << logN) <= kMaxMemory);
}

[[nodiscard]] QByteArray RandomBytes(int size) {
	auto result = QByteArray(size, Qt::Uninitialized);
	if (RAND_bytes(
			reinterpret_cast<unsigned char*>(result.data()),
			size) != 1) {
		return QByteArray();
	}
	return result;
}

[[nodiscard]] QByteArray Aad() {
	return QByteArray(kAad);
}

struct CipherContextDeleter {
	void operator()(EVP_CIPHER_CTX *context) const {
		EVP_CIPHER_CTX_free(context);
	}
};
using CipherContext = std::unique_ptr<EVP_CIPHER_CTX, CipherContextDeleter>;

[[nodiscard]] auto Bytes(const QByteArray &data) {
	return reinterpret_cast<const unsigned char*>(data.constData());
}

[[nodiscard]] auto Bytes(QByteArray &data) {
	return reinterpret_cast<unsigned char*>(data.data());
}

// Types that carry no extra field.
[[nodiscard]] bool IsPlainType(const QString &type) {
	static const auto types = QStringList{
		QStringLiteral("bold"),
		QStringLiteral("italic"),
		QStringLiteral("underline"),
		QStringLiteral("strikethrough"),
		QStringLiteral("spoiler"),
		QStringLiteral("code"),
		QStringLiteral("blockquote"),
		QStringLiteral("expandable_blockquote"),
	};
	return types.contains(type);
}

[[nodiscard]] QJsonObject SerializeEntity(const VaultEntity &entity) {
	auto result = QJsonObject{
		{ QStringLiteral("type"), entity.type },
		{ QStringLiteral("offset"), entity.offset },
		{ QStringLiteral("length"), entity.length },
	};
	if (entity.type == QStringLiteral("pre") && !entity.language.isEmpty()) {
		result.insert(QStringLiteral("language"), entity.language);
	} else if (entity.type == QStringLiteral("text_link")) {
		result.insert(QStringLiteral("url"), entity.url);
	} else if (entity.type == QStringLiteral("text_mention")) {
		result.insert(QStringLiteral("user_id"), QString::number(entity.userId));
	} else if (entity.type == QStringLiteral("custom_emoji")) {
		result.insert(
			QStringLiteral("custom_emoji_id"),
			QString::number(entity.customEmojiId));
	}
	return result;
}

// Ids are decimal strings, so no reader rounds one through a double.
[[nodiscard]] qint64 ParseId(const QJsonValue &value) {
	auto ok = false;
	const auto result = value.toString().toLongLong(&ok);
	return ok ? result : 0;
}

[[nodiscard]] std::optional<VaultEntity> ParseEntity(
		const QJsonObject &object,
		int textLength) {
	auto result = VaultEntity{
		.type = object.value(QStringLiteral("type")).toString(),
		.offset = object.value(QStringLiteral("offset")).toInt(-1),
		.length = object.value(QStringLiteral("length")).toInt(0),
	};
	if (result.offset < 0
		|| result.length <= 0
		|| result.offset > textLength - result.length) {
		return std::nullopt;
	}
	if (IsPlainType(result.type)) {
		return result;
	} else if (result.type == QStringLiteral("pre")) {
		result.language = object.value(QStringLiteral("language")).toString();
		return result;
	} else if (result.type == QStringLiteral("text_link")) {
		result.url = object.value(QStringLiteral("url")).toString();
		return result.url.isEmpty()
			? std::nullopt
			: std::make_optional(result);
	} else if (result.type == QStringLiteral("text_mention")) {
		result.userId = ParseId(object.value(QStringLiteral("user_id")));
		return (result.userId > 0)
			? std::make_optional(result)
			: std::nullopt;
	} else if (result.type == QStringLiteral("custom_emoji")) {
		result.customEmojiId = ParseId(object.value(QStringLiteral("custom_emoji_id")));
		return result.customEmojiId
			? std::make_optional(result)
			: std::nullopt;
	}
	return std::nullopt;
}

// The part [from, till) of the note, entities clipped to it.
[[nodiscard]] VaultNote Slice(const VaultNote &note, int from, int till) {
	auto result = VaultNote{ .text = note.text.mid(from, till - from) };
	for (const auto &entity : note.entities) {
		const auto start = std::max(entity.offset, from);
		const auto end = std::min(entity.offset + entity.length, till);
		if (start >= end) {
			continue;
		}
		const auto cut = (start != entity.offset)
			|| (end != entity.offset + entity.length);
		if (cut && entity.type == QStringLiteral("custom_emoji")) {
			continue;
		}
		auto clipped = entity;
		clipped.offset = start - from;
		clipped.length = end - start;
		result.entities.push_back(std::move(clipped));
	}
	return result;
}

} // namespace

std::optional<VaultHeader> ParseVaultHeader(const QString &about) {
	const auto tokens = about.trimmed().split(QChar(' '), Qt::SkipEmptyParts);
	if (tokens.isEmpty() || tokens.front() != QString::fromLatin1(kMagic)) {
		return std::nullopt;
	}
	auto result = VaultHeader();
	auto seen = 0;
	for (const auto &token : tokens.mid(1)) {
		const auto split = token.indexOf(QChar('='));
		if (split <= 0) {
			continue;
		}
		const auto key = token.left(split);
		const auto value = token.mid(split + 1);
		const auto base64 = [&] {
			const auto decoded = QByteArray::fromBase64Encoding(
				value.toLatin1(),
				QByteArray::AbortOnBase64DecodingErrors);
			return decoded ? *decoded : QByteArray();
		};
		const auto number = [&] {
			auto ok = false;
			const auto result = value.toInt(&ok);
			return ok ? result : -1;
		};
		if (key == QStringLiteral("s")) {
			result.salt = base64();
			seen |= 1;
		} else if (key == QStringLiteral("n")) {
			result.logN = number();
			seen |= 2;
		} else if (key == QStringLiteral("r")) {
			result.r = number();
			seen |= 4;
		} else if (key == QStringLiteral("p")) {
			result.p = number();
			seen |= 8;
		} else if (key == QStringLiteral("c")) {
			result.check = base64();
			seen |= 16;
		}
	}
	if (seen != 31
		|| result.salt.isEmpty()
		|| result.check.size() <= kVaultNonceSize + kTagSize
		|| !ValidParameters(result.logN, result.r, result.p)) {
		return std::nullopt;
	}
	return result;
}

QString FormatVaultHeader(const VaultHeader &header) {
	return QStringLiteral("%1 s=%2 n=%3 r=%4 p=%5 c=%6").arg(
		QString::fromLatin1(kMagic),
		QString::fromLatin1(header.salt.toBase64()),
		QString::number(header.logN),
		QString::number(header.r),
		QString::number(header.p),
		QString::fromLatin1(header.check.toBase64()));
}

QByteArray DeriveVaultKey(
		const QString &passphrase,
		const VaultHeader &header) {
	if (!ValidParameters(header.logN, header.r, header.p)) {
		return QByteArray();
	}
	const auto password = passphrase.normalized(
		QString::NormalizationForm_C).toUtf8();
	auto result = QByteArray(kVaultKeySize, Qt::Uninitialized);
	const auto n = quint64(1) << header.logN;
	// scrypt needs 128 * r * (N + p) bytes and a little more; OpenSSL refuses
	// anything past maxmem, whose 32 MiB default is too small for n = 17.
	const auto maxmem = quint64(128) * header.r * (n + header.p)
		+ quint64(1024) * 1024;
	if (EVP_PBE_scrypt(
			password.constData(),
			size_t(password.size()),
			Bytes(header.salt),
			size_t(header.salt.size()),
			n,
			uint64_t(header.r),
			uint64_t(header.p),
			maxmem,
			Bytes(result),
			size_t(result.size())) != 1) {
		return QByteArray();
	}
	return result;
}

QByteArray SealVault(
		const QByteArray &key,
		const QByteArray &plain,
		const QByteArray &nonce) {
	const auto iv = nonce.isEmpty() ? RandomBytes(kVaultNonceSize) : nonce;
	if (key.size() != kVaultKeySize || iv.size() != kVaultNonceSize) {
		return QByteArray();
	}
	const auto context = CipherContext(EVP_CIPHER_CTX_new());
	const auto aad = Aad();
	auto out = QByteArray(plain.size() + kTagSize, Qt::Uninitialized);
	auto length = 0;
	auto total = 0;
	if (!context
		|| EVP_EncryptInit_ex(
			context.get(),
			EVP_aes_256_gcm(),
			nullptr,
			Bytes(key),
			Bytes(iv)) != 1
		|| EVP_EncryptUpdate(
			context.get(),
			nullptr,
			&length,
			Bytes(aad),
			aad.size()) != 1
		|| EVP_EncryptUpdate(
			context.get(),
			Bytes(out),
			&length,
			Bytes(plain),
			plain.size()) != 1) {
		return QByteArray();
	}
	total = length;
	if (EVP_EncryptFinal_ex(
			context.get(),
			Bytes(out) + total,
			&length) != 1) {
		return QByteArray();
	}
	total += length;
	if (EVP_CIPHER_CTX_ctrl(
			context.get(),
			EVP_CTRL_GCM_GET_TAG,
			kTagSize,
			Bytes(out) + total) != 1) {
		return QByteArray();
	}
	out.resize(total + kTagSize);
	return iv + out;
}

std::optional<QByteArray> OpenVault(
		const QByteArray &key,
		const QByteArray &sealed) {
	if (key.size() != kVaultKeySize
		|| sealed.size() < kVaultNonceSize + kTagSize) {
		return std::nullopt;
	}
	const auto iv = sealed.left(kVaultNonceSize);
	const auto body = sealed.mid(
		kVaultNonceSize,
		sealed.size() - kVaultNonceSize - kTagSize);
	auto tag = sealed.right(kTagSize);
	const auto context = CipherContext(EVP_CIPHER_CTX_new());
	const auto aad = Aad();
	auto out = QByteArray(body.size() + kTagSize, Qt::Uninitialized);
	auto length = 0;
	if (!context
		|| EVP_DecryptInit_ex(
			context.get(),
			EVP_aes_256_gcm(),
			nullptr,
			Bytes(key),
			Bytes(iv)) != 1
		|| EVP_DecryptUpdate(
			context.get(),
			nullptr,
			&length,
			Bytes(aad),
			aad.size()) != 1
		|| EVP_DecryptUpdate(
			context.get(),
			Bytes(out),
			&length,
			Bytes(body),
			body.size()) != 1) {
		return std::nullopt;
	}
	auto total = length;
	if (EVP_CIPHER_CTX_ctrl(
			context.get(),
			EVP_CTRL_GCM_SET_TAG,
			kTagSize,
			Bytes(tag)) != 1
		|| EVP_DecryptFinal_ex(
			context.get(),
			Bytes(out) + total,
			&length) != 1) {
		return std::nullopt;
	}
	total += length;
	out.resize(total);
	return out;
}

QByteArray SealVaultCheck(const QByteArray &key, const QByteArray &nonce) {
	return SealVault(key, QByteArray(kCheck), nonce);
}

bool CheckVaultKey(const QByteArray &key, const VaultHeader &header) {
	const auto opened = OpenVault(key, header.check);
	return opened && (*opened == QByteArray(kCheck));
}

std::optional<NewVault> MakeNewVault(const QString &passphrase) {
	auto result = NewVault();
	result.header.salt = RandomBytes(kVaultSaltSize);
	if (result.header.salt.isEmpty()) {
		return std::nullopt;
	}
	result.key = DeriveVaultKey(passphrase, result.header);
	if (result.key.isEmpty()) {
		return std::nullopt;
	}
	result.header.check = SealVaultCheck(result.key);
	if (result.header.check.isEmpty()) {
		return std::nullopt;
	}
	return result;
}

QByteArray SerializeVaultNote(const VaultNote &note) {
	auto object = QJsonObject{ { QStringLiteral("t"), note.text } };
	if (!note.entities.empty()) {
		auto entities = QJsonArray();
		for (const auto &entity : note.entities) {
			entities.push_back(SerializeEntity(entity));
		}
		object.insert(QStringLiteral("e"), entities);
	}
	return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

std::optional<VaultNote> ParseVaultNote(const QByteArray &json) {
	auto error = QJsonParseError();
	const auto document = QJsonDocument::fromJson(json, &error);
	if (error.error != QJsonParseError::NoError || !document.isObject()) {
		return std::nullopt;
	}
	const auto object = document.object();
	const auto text = object.value(QStringLiteral("t"));
	if (!text.isString()) {
		return std::nullopt;
	}
	auto result = VaultNote{ .text = text.toString() };
	for (const auto &value : object.value(QStringLiteral("e")).toArray()) {
		if (auto entity = ParseEntity(
				value.toObject(),
				int(result.text.size()))) {
			result.entities.push_back(std::move(*entity));
		}
	}
	return result;
}

bool IsVaultMessage(const QString &text) {
	return text.startsWith(QString::fromLatin1(kMessagePrefix));
}

QString EncryptVaultNote(
		const QByteArray &key,
		const VaultNote &note,
		const QByteArray &nonce) {
	const auto sealed = SealVault(key, SerializeVaultNote(note), nonce);
	if (sealed.isEmpty()) {
		return QString();
	}
	return QString::fromLatin1(kMessagePrefix)
		+ QString::fromLatin1(sealed.toBase64(
			QByteArray::Base64UrlEncoding
				| QByteArray::OmitTrailingEquals));
}

std::optional<VaultNote> DecryptVaultNote(
		const QByteArray &key,
		const QString &text) {
	if (!IsVaultMessage(text)) {
		return std::nullopt;
	}
	const auto decoded = QByteArray::fromBase64Encoding(
		text.mid(int(qstrlen(kMessagePrefix))).trimmed().toLatin1(),
		QByteArray::Base64UrlEncoding
			| QByteArray::AbortOnBase64DecodingErrors);
	if (!decoded) {
		return std::nullopt;
	}
	const auto opened = OpenVault(key, *decoded);
	return opened ? ParseVaultNote(*opened) : std::nullopt;
}

std::vector<VaultNote> SplitVaultNote(const VaultNote &note, int budget) {
	const auto size = int(note.text.size());
	const auto fits = [&](int from, int till) {
		return SerializeVaultNote(Slice(note, from, till)).size() <= budget;
	};
	auto result = std::vector<VaultNote>();
	auto from = 0;
	while (true) {
		if (fits(from, size)) {
			result.push_back(Slice(note, from, size));
			break;
		}
		// The JSON only grows with the slice, so the longest one that fits
		// is found by bisection over its end.
		auto good = from + 1;
		auto bad = size;
		while (bad - good > 1) {
			const auto middle = good + (bad - good) / 2;
			(fits(from, middle) ? good : bad) = middle;
		}
		auto till = good;
		// Cut after a newline, else after a space, if one sits in the second
		// half of the part: a word or a line stays whole when it can.
		const auto floor = from + (till - from) / 2;
		for (const auto separator : { QChar('\n'), QChar(' ') }) {
			const auto found = note.text.lastIndexOf(separator, till - 1);
			if (found >= floor) {
				till = found + 1;
				break;
			}
		}
		if (till - from > 1 && note.text[till - 1].isHighSurrogate()) {
			--till;
		}
		result.push_back(Slice(note, from, till));
		from = till;
	}
	return result;
}

} // namespace MG
