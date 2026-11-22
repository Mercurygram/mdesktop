/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "data/data_chat_participant_status.h"
#include "data/data_msg_id.h"

class ChannelData;
class HistoryItem;
class PeerData;

namespace Api {
struct MessageToSend;
} // namespace Api

namespace Main {
class Session;
} // namespace Main

namespace MG {

// The encrypted vault: a private broadcast channel created by this account
// whose message texts are AES-256-GCM ciphertext under a key derived from a
// passphrase (core/mg_vault_crypto.h, MercurygramVault.md in the Android
// repository). The channel id and the derived key are kept in the account
// prefs, which the local key encrypts, so the passphrase is typed once per
// device.
//
// Everything that goes out to the vault is ciphertext: text sends and edits
// are encrypted right before the request, every other kind of send is
// refused, and the composer stops naming links, inline queries or quotes to
// the server there. A locked vault shows a placeholder and refuses to send.

// The vault channel of the peer's account.
[[nodiscard]] bool IsVaultPeer(const PeerData *peer);

[[nodiscard]] ChannelData *VaultChannel(not_null<Main::Session*> session);
[[nodiscard]] bool VaultUnlocked(not_null<Main::Session*> session);
// This device knows which channel is the vault, unlocked or not.
[[nodiscard]] bool VaultKnown(not_null<Main::Session*> session);

// Fires when the vault is found, created, unlocked or locked.
[[nodiscard]] rpl::producer<> VaultChanges(not_null<Main::Session*> session);

// Looks the vault up: the cached channel first, else the account's dialogs
// for a broadcast channel this user created with the vault title. done gets
// nullptr when there is none; fail when the server could not be asked, so a
// lookup that failed never reads as "no vault". The header is checked on the
// way, so a channel handed to done carries a vault about field.
void FindVault(
	not_null<Main::Session*> session,
	Fn<void(ChannelData*)> done,
	Fn<void()> fail);

// Creates the channel with a fresh header and keeps the key. fail gets the
// server error type, or an empty string for a local failure.
void CreateVault(
	not_null<Main::Session*> session,
	const QString &passphrase,
	Fn<void(not_null<ChannelData*>)> done,
	Fn<void(QString)> fail);

// Derives the key off the main thread and keeps it when the check blob
// opens. done(false) for a wrong passphrase or an unreadable header, fail
// when the header could not be fetched.
void UnlockVault(
	not_null<ChannelData*> channel,
	const QString &passphrase,
	Fn<void(bool)> done,
	Fn<void()> fail);

// Forgets the key on this device.
void LockVault(not_null<Main::Session*> session);

// Hook at the top of HistoryItem::setText: a vault note is replaced by its
// plaintext, or a placeholder while locked, and its ciphertext remembered so
// a later unlock or lock re-renders the message.
void TransformVaultText(
	not_null<HistoryItem*> item,
	TextWithEntities &text);

// Hook in ApiWrap::sendMessage. True when the message was handled here: a
// text for the vault is encrypted and sent again as ciphertext parts, which
// pass through (false) on their way back in. The first part takes the local
// id the composer reserved for its send animation.
[[nodiscard]] bool SendVaultNote(
	Api::MessageToSend &message,
	std::optional<MsgId> localMessageId);

// Hook in Api::EditMessage. Empty optional outside the vault; an empty
// string when the edit is refused (locked, media, too long), else the
// ciphertext to send instead of the text.
[[nodiscard]] std::optional<QString> VaultEditText(
	not_null<HistoryItem*> item,
	const TextWithEntities &text,
	bool withMedia);

// The last guard before a send request leaves for the vault: anything but a
// messages.sendMessage (media, forwards, inline results, albums) is refused.
// The only sendMessage that reaches the vault is the one SendVaultNote()
// let through with a ciphertext, rich messages being refused before.
[[nodiscard]] bool VaultRefusesRequest(
	not_null<PeerData*> peer,
	bool sendMessage);

// Hooks in Data::CanSendAnyOf and Data::RestrictionError: in the vault only
// text (ChatRestriction::SendOther) may be sent.
[[nodiscard]] bool VaultForbids(
	not_null<const PeerData*> peer,
	ChatRestrictions rights);
[[nodiscard]] std::optional<QString> VaultRestrictionError(
	not_null<const PeerData*> peer,
	ChatRestriction restriction);

// Hook in GetErrorForSending, which the composer asks before it clears the
// field: a forward, story share or rich message (other) is refused in the
// vault, and a text while the vault is locked. Empty elsewhere.
[[nodiscard]] QString VaultSendError(
	not_null<const PeerData*> peer,
	bool hasText,
	bool other);

} // namespace MG
