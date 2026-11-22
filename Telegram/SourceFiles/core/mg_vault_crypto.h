/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

// Included rather than left to stdafx.h: the unit test builds this pair alone,
// without the application's precompiled header.
#include <QtCore/QByteArray>
#include <QtCore/QString>

#include <optional>
#include <vector>

namespace MG {

// The crypto and the formats of the encrypted vault: a private broadcast
// channel whose message texts are AES-256-GCM ciphertext under a key derived
// from a passphrase with scrypt. The Android client reads and writes the same
// bytes; the format is specified in MercurygramVault.md at the root of the
// Android repository (Mercurygram/Mercurygram), which is the single source
// for it, together with a known-answer vector both clients reproduce.
//
// Nothing here knows about sessions or Telegram types, which is what lets the
// format be unit-tested on its own.

inline constexpr auto kVaultKeySize = 32;
inline constexpr auto kVaultSaltSize = 16;
inline constexpr auto kVaultNonceSize = 12;

// The longest note JSON one message carries: "mgv1:" plus the base64url of
// nonce, ciphertext and tag then stays within Telegram's 4096 characters.
inline constexpr auto kVaultPartBudget = 3000;

// The about field of the vault channel.
struct VaultHeader {
	QByteArray salt;
	int logN = 17;
	int r = 8;
	int p = 1;
	QByteArray check; // Seal of "mgvault-check".
};

// Empty for anything that is not a header with parameters a phone can run.
[[nodiscard]] std::optional<VaultHeader> ParseVaultHeader(
	const QString &about);
[[nodiscard]] QString FormatVaultHeader(const VaultHeader &header);

// scrypt over the NFC-normalized UTF-8 passphrase. Slow by design (about
// 128 MiB and most of a second), so keep it off the main thread. Empty on
// failure.
[[nodiscard]] QByteArray DeriveVaultKey(
	const QString &passphrase,
	const VaultHeader &header);

// nonce || ciphertext || tag, with "mgvault1" as additional data. An empty
// nonce picks a random one, which is what every caller but the test wants.
[[nodiscard]] QByteArray SealVault(
	const QByteArray &key,
	const QByteArray &plain,
	const QByteArray &nonce = QByteArray());
[[nodiscard]] std::optional<QByteArray> OpenVault(
	const QByteArray &key,
	const QByteArray &sealed);

// A fresh header for a new vault: random salt, the default parameters, and
// the check sealed under the key the passphrase derives to, returned too.
struct NewVault {
	VaultHeader header;
	QByteArray key;
};
[[nodiscard]] std::optional<NewVault> MakeNewVault(const QString &passphrase);

[[nodiscard]] QByteArray SealVaultCheck(
	const QByteArray &key,
	const QByteArray &nonce = QByteArray());
[[nodiscard]] bool CheckVaultKey(
	const QByteArray &key,
	const VaultHeader &header);

// A formatting entity, Bot API names: "bold", "pre", "text_link", ...
// Offsets and lengths are UTF-16 units, as in QString.
struct VaultEntity {
	QString type;
	int offset = 0;
	int length = 0;
	QString language; // pre
	QString url; // text_link
	qint64 userId = 0; // text_mention
	qint64 customEmojiId = 0; // custom_emoji

	friend inline bool operator==(
		const VaultEntity &,
		const VaultEntity &) = default;
};

struct VaultNote {
	QString text;
	std::vector<VaultEntity> entities;

	friend inline bool operator==(
		const VaultNote &,
		const VaultNote &) = default;
};

[[nodiscard]] QByteArray SerializeVaultNote(const VaultNote &note);

// Entities of an unknown type, or that do not fit the text, are dropped.
[[nodiscard]] std::optional<VaultNote> ParseVaultNote(const QByteArray &json);

// The text starts with "mgv1:".
[[nodiscard]] bool IsVaultMessage(const QString &text);

// The message text for one note; it must fit kVaultPartBudget.
[[nodiscard]] QString EncryptVaultNote(
	const QByteArray &key,
	const VaultNote &note,
	const QByteArray &nonce = QByteArray());
[[nodiscard]] std::optional<VaultNote> DecryptVaultNote(
	const QByteArray &key,
	const QString &text);

// Cuts a note into parts whose JSON stays within budget bytes, preferably
// after a newline or a space and never inside a surrogate pair. Entities are
// clipped to their part; a custom emoji the cut goes through is dropped.
[[nodiscard]] std::vector<VaultNote> SplitVaultNote(
	const VaultNote &note,
	int budget = kVaultPartBudget);

} // namespace MG
