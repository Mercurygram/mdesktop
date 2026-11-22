/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "core/mg_vault.h"

#include "api/api_common.h"
#include "api/api_text_entities.h"
#include "apiwrap.h"
#include "core/application.h"
#include "core/mg_vault_crypto.h"
#include "data/data_channel.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "data/notify/data_notify_settings.h"
#include "history/history.h"
#include "history/history_item.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "storage/storage_account.h"
#include "ui/item_text_options.h"
#include "ui/text/text_utilities.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"

namespace MG {
namespace {

constexpr auto kChannelPref = "mg-vault-channel";
constexpr auto kKeyPref = "mg-vault-key";
constexpr auto kTitle = "Mercurygram Vault";
constexpr auto kDialogsPerPage = 100;
// Ten thousand dialogs in each list is far past any real account, and a
// bound keeps a misbehaving server from paging us forever.
constexpr auto kMaxDialogPages = 100;

struct State {
	PeerId channel = 0;
	QByteArray key;
	// Every loaded vault message and the ciphertext it arrived with, so a
	// lock or an unlock can render it again.
	base::flat_map<HistoryItem*, QString> ciphertexts;
	// Ciphertexts this device is sending right now: the only texts that
	// pass SendVaultNote() unencrypted, on their way to the request.
	base::flat_set<QString> outgoing;
	rpl::event_stream<> changes;
	rpl::lifetime lifetime;
};

[[nodiscard]] std::map<not_null<Main::Session*>, std::unique_ptr<State>> &States() {
	static auto result = std::map<
		not_null<Main::Session*>,
		std::unique_ptr<State>>();
	return result;
}

[[nodiscard]] State &StateFor(not_null<Main::Session*> session) {
	auto &states = States();
	if (const auto i = states.find(session); i != end(states)) {
		return *i->second;
	}
	auto state = std::make_unique<State>();
	auto &local = session->local();
	auto ok = false;
	const auto raw = local.readPref<QByteArray>(kChannelPref).toULongLong(&ok);
	if (ok && raw) {
		state->channel = PeerId(PeerIdHelper(raw));
	}
	const auto key = local.readPref<QByteArray>(kKeyPref);
	if (key.size() == kVaultKeySize) {
		state->key = key;
	}
	const auto result = state.get();
	session->data().itemRemoved(
	) | rpl::on_next([=](not_null<const HistoryItem*> item) {
		result->ciphertexts.remove(const_cast<HistoryItem*>(item.get()));
	}, state->lifetime);
	session->lifetime().add([=] {
		States().erase(session);
	});
	states.emplace(session, std::move(state));
	return *result;
}

[[nodiscard]] std::shared_ptr<Ui::Show> ShowFor(not_null<PeerData*> peer) {
	if (const auto window = Core::App().windowFor(peer)) {
		if (const auto controller = window->sessionController()) {
			if (&controller->session() == &peer->session()) {
				return controller->uiShow();
			}
		}
	}
	return nullptr;
}

void Toast(not_null<PeerData*> peer, const QString &text) {
	if (const auto show = ShowFor(peer)) {
		show->showToast(text);
	}
}

void Remember(
		not_null<Main::Session*> session,
		PeerId channel,
		const QByteArray &key) {
	auto &state = StateFor(session);
	state.channel = channel;
	state.key = key;
	auto &local = session->local();
	if (channel) {
		local.writePref<QByteArray>(
			kChannelPref,
			QByteArray::number(quint64(channel.value)));
	} else {
		local.clearPref(kChannelPref);
	}
	if (!key.isEmpty()) {
		local.writePref<QByteArray>(kKeyPref, key);
	} else {
		local.clearPref(kKeyPref);
	}
}

// Renders every loaded vault message again after the key changed. setText()
// puts the item back into the map, so it walks a copy.
void Rerender(not_null<Main::Session*> session) {
	auto &state = StateFor(session);
	const auto copy = state.ciphertexts;
	for (const auto &[item, ciphertext] : copy) {
		item->setText({ ciphertext });
		item->invalidateChatListEntry();
	}
	state.changes.fire({});
}

[[nodiscard]] std::vector<VaultEntity> ToVaultEntities(
		not_null<Main::Session*> session,
		const QVector<MTPMessageEntity> &entities) {
	auto result = std::vector<VaultEntity>();
	const auto add = [&](
			const char *type,
			const auto &data,
			auto &&fill) {
		auto entity = VaultEntity{
			.type = QString::fromLatin1(type),
			.offset = data.voffset().v,
			.length = data.vlength().v,
		};
		fill(entity);
		result.push_back(std::move(entity));
	};
	const auto none = [](VaultEntity &) {};
	for (const auto &entity : entities) {
		entity.match([&](const MTPDmessageEntityBold &data) {
			add("bold", data, none);
		}, [&](const MTPDmessageEntityItalic &data) {
			add("italic", data, none);
		}, [&](const MTPDmessageEntityUnderline &data) {
			add("underline", data, none);
		}, [&](const MTPDmessageEntityStrike &data) {
			add("strikethrough", data, none);
		}, [&](const MTPDmessageEntitySpoiler &data) {
			add("spoiler", data, none);
		}, [&](const MTPDmessageEntityCode &data) {
			add("code", data, none);
		}, [&](const MTPDmessageEntityPre &data) {
			add("pre", data, [&](VaultEntity &entity) {
				entity.language = qs(data.vlanguage());
			});
		}, [&](const MTPDmessageEntityTextUrl &data) {
			add("text_link", data, [&](VaultEntity &entity) {
				entity.url = qs(data.vurl());
			});
		}, [&](const MTPDmessageEntityMentionName &data) {
			add("text_mention", data, [&](VaultEntity &entity) {
				entity.userId = qint64(data.vuser_id().v);
			});
		}, [&](const MTPDinputMessageEntityMentionName &data) {
			const auto userId = data.vuser_id().match([&](
					const MTPDinputUser &user) {
				return qint64(user.vuser_id().v);
			}, [&](const MTPDinputUserSelf &) {
				return qint64(session->userId().bare);
			}, [](const auto &) {
				return qint64(0);
			});
			if (userId) {
				add("text_mention", data, [&](VaultEntity &entity) {
					entity.userId = userId;
				});
			}
		}, [&](const MTPDmessageEntityCustomEmoji &data) {
			add("custom_emoji", data, [&](VaultEntity &entity) {
				entity.customEmojiId = qint64(data.vdocument_id().v);
			});
		}, [&](const MTPDmessageEntityBlockquote &data) {
			add(
				data.is_collapsed() ? "expandable_blockquote" : "blockquote",
				data,
				none);
		}, [](const auto &) {
			// Links, mentions, hashtags and the like are found again by the
			// reader; anything else has no place in a note.
		});
	}
	return result;
}

[[nodiscard]] QVector<MTPMessageEntity> ToMTP(
		const std::vector<VaultEntity> &entities) {
	auto result = QVector<MTPMessageEntity>();
	result.reserve(entities.size());
	for (const auto &entity : entities) {
		const auto offset = MTP_int(entity.offset);
		const auto length = MTP_int(entity.length);
		const auto &type = entity.type;
		if (type == u"bold"_q) {
			result.push_back(MTP_messageEntityBold(offset, length));
		} else if (type == u"italic"_q) {
			result.push_back(MTP_messageEntityItalic(offset, length));
		} else if (type == u"underline"_q) {
			result.push_back(MTP_messageEntityUnderline(offset, length));
		} else if (type == u"strikethrough"_q) {
			result.push_back(MTP_messageEntityStrike(offset, length));
		} else if (type == u"spoiler"_q) {
			result.push_back(MTP_messageEntitySpoiler(offset, length));
		} else if (type == u"code"_q) {
			result.push_back(MTP_messageEntityCode(offset, length));
		} else if (type == u"pre"_q) {
			result.push_back(MTP_messageEntityPre(
				offset,
				length,
				MTP_string(entity.language)));
		} else if (type == u"text_link"_q) {
			result.push_back(MTP_messageEntityTextUrl(
				offset,
				length,
				MTP_string(entity.url)));
		} else if (type == u"text_mention"_q) {
			result.push_back(MTP_messageEntityMentionName(
				offset,
				length,
				MTP_long(entity.userId)));
		} else if (type == u"custom_emoji"_q) {
			result.push_back(MTP_messageEntityCustomEmoji(
				offset,
				length,
				MTP_long(entity.customEmojiId)));
		} else if (type == u"blockquote"_q
			|| type == u"expandable_blockquote"_q) {
			using Flag = MTPDmessageEntityBlockquote::Flag;
			result.push_back(MTP_messageEntityBlockquote(
				MTP_flags((type == u"blockquote"_q)
					? Flag()
					: Flag::f_collapsed),
				offset,
				length));
		}
	}
	return result;
}

[[nodiscard]] VaultNote ToNote(
		not_null<Main::Session*> session,
		const TextWithEntities &text) {
	return {
		.text = text.text,
		.entities = ToVaultEntities(
			session,
			Api::EntitiesToMTP(
				session,
				text.entities,
				Api::ConvertOption::SkipLocal).v),
	};
}

[[nodiscard]] bool IsCandidate(not_null<ChannelData*> channel) {
	return channel->isBroadcast()
		&& channel->amCreator()
		&& (channel->name() == QString::fromLatin1(kTitle));
}

// The header in the channel's about field, read fresh from the server. A
// channel that is gone answers std::nullopt; fail is for the network.
void RequestHeader(
		not_null<ChannelData*> channel,
		Fn<void(std::optional<VaultHeader>)> done,
		Fn<void()> fail) {
	const auto session = &channel->session();
	session->api().request(MTPchannels_GetFullChannel(
		channel->inputChannel()
	)).done([=](const MTPmessages_ChatFull &result) {
		session->api().processFullPeer(channel, result);
		const auto about = result.data().vfull_chat().match([](
				const MTPDchannelFull &data) {
			return qs(data.vabout());
		}, [](const auto &) {
			return QString();
		});
		done(ParseVaultHeader(about));
	}).fail([=](const MTP::Error &error) {
		const auto type = error.type();
		if (type == u"CHANNEL_PRIVATE"_q
			|| type == u"CHANNEL_INVALID"_q
			|| type == u"CHANNEL_PUBLIC_GROUP_NA"_q) {
			done(std::nullopt);
		} else {
			fail();
		}
	}).send();
}

// The first candidate whose about field is a vault header.
void CheckCandidates(
		not_null<Main::Session*> session,
		std::vector<not_null<ChannelData*>> candidates,
		Fn<void(ChannelData*)> done,
		Fn<void()> fail) {
	if (candidates.empty()) {
		done(nullptr);
		return;
	}
	const auto channel = candidates.front();
	candidates.erase(begin(candidates));
	RequestHeader(channel, [=](std::optional<VaultHeader> header) {
		if (header) {
			auto &state = StateFor(session);
			if (state.channel != channel->id) {
				// Another vault than the one the key was derived for.
				Remember(session, channel->id, QByteArray());
				Rerender(session);
			}
			done(channel);
		} else {
			CheckCandidates(session, candidates, done, fail);
		}
	}, fail);
}

struct DialogsSearch {
	not_null<Main::Session*> session;
	Fn<void(ChannelData*)> done;
	Fn<void()> fail;
	int folderId = 0;
	int pages = 0;
	TimeId offsetDate = 0;
	MsgId offsetId = 0;
	PeerData *offsetPeer = nullptr;
	std::vector<not_null<ChannelData*>> candidates;
};

void SearchDialogs(std::shared_ptr<DialogsSearch> search) {
	const auto session = search->session;
	const auto finishFolder = [=] {
		if (search->folderId == 0) {
			// The archive is a separate list.
			search->folderId = 1;
			search->pages = 0;
			search->offsetDate = 0;
			search->offsetId = 0;
			search->offsetPeer = nullptr;
			SearchDialogs(search);
		} else {
			CheckCandidates(
				session,
				search->candidates,
				search->done,
				search->fail);
		}
	};
	if (++search->pages > kMaxDialogPages) {
		finishFolder();
		return;
	}
	session->api().request(MTPmessages_GetDialogs(
		MTP_flags(MTPmessages_GetDialogs::Flag::f_folder_id),
		MTP_int(search->folderId),
		MTP_int(search->offsetDate),
		MTP_int(search->offsetId.bare),
		(search->offsetPeer
			? search->offsetPeer->input()
			: MTP_inputPeerEmpty()),
		MTP_int(kDialogsPerPage),
		MTP_long(0)
	)).done([=](const MTPmessages_Dialogs &result) {
		auto more = false;
		result.match([](const MTPDmessages_dialogsNotModified &) {
		}, [&](const auto &data) {
			session->data().processUsers(data.vusers());
			session->data().processChats(data.vchats());
			for (const auto &chat : data.vchats().v) {
				if (chat.type() != mtpc_channel) {
					continue;
				}
				const auto channel = session->data().channel(
					chat.c_channel().vid());
				if (IsCandidate(channel)
					&& !ranges::contains(search->candidates, channel)) {
					search->candidates.push_back(channel);
				}
			}
			const auto &dialogs = data.vdialogs().v;
			const auto &messages = data.vmessages().v;
			if constexpr (std::is_same_v<
					std::decay_t<decltype(data)>,
					MTPDmessages_dialogsSlice>) {
				// Same offset rule as ApiWrap::updateDialogsOffset().
				for (const auto &dialog : ranges::views::reverse(dialogs)) {
					if (dialog.type() != mtpc_dialog) {
						continue;
					}
					const auto &fields = dialog.c_dialog();
					const auto peer = peerFromMTP(fields.vpeer());
					const auto id = MsgId(fields.vtop_message().v);
					for (const auto &message : messages) {
						if (IdFromMessage(message) == id
							&& PeerFromMessage(message) == peer) {
							const auto date = DateFromMessage(message);
							if (date
								&& (date != search->offsetDate
									|| id != search->offsetId)) {
								search->offsetDate = date;
								search->offsetId = id;
								search->offsetPeer = session->data().peer(
									peer);
								more = !dialogs.isEmpty();
							}
							break;
						}
					}
					if (more) {
						break;
					}
				}
			}
		});
		if (more) {
			SearchDialogs(search);
		} else {
			finishFolder();
		}
	}).fail([=] {
		search->fail();
	}).send();
}

} // namespace

bool IsVaultPeer(const PeerData *peer) {
	if (!peer || !peer->isChannel()) {
		return false;
	}
	const auto session = &const_cast<PeerData*>(peer)->session();
	const auto channel = StateFor(session).channel;
	return channel && (peer->id == channel);
}

ChannelData *VaultChannel(not_null<Main::Session*> session) {
	const auto channel = StateFor(session).channel;
	return channel
		? session->data().channelLoaded(peerToChannel(channel))
		: nullptr;
}

bool VaultUnlocked(not_null<Main::Session*> session) {
	const auto &state = StateFor(session);
	return state.channel && !state.key.isEmpty();
}

bool VaultKnown(not_null<Main::Session*> session) {
	return StateFor(session).channel != 0;
}

rpl::producer<> VaultChanges(not_null<Main::Session*> session) {
	return StateFor(session).changes.events();
}

void FindVault(
		not_null<Main::Session*> session,
		Fn<void(ChannelData*)> done,
		Fn<void()> fail) {
	const auto found = [=](ChannelData *channel) {
		if (channel) {
			auto &state = StateFor(session);
			if (state.channel != channel->id) {
				Remember(session, channel->id, QByteArray());
			}
			state.changes.fire({});
		}
		done(channel);
	};
	const auto search = [=] {
		SearchDialogs(std::make_shared<DialogsSearch>(DialogsSearch{
			.session = session,
			.done = found,
			.fail = fail,
		}));
	};
	if (const auto channel = VaultChannel(session)) {
		RequestHeader(channel, [=](std::optional<VaultHeader> header) {
			if (header) {
				found(channel);
			} else {
				// Deleted, left, or its about field changed: look again.
				Remember(session, 0, QByteArray());
				Rerender(session);
				search();
			}
		}, fail);
	} else {
		search();
	}
}

void CreateVault(
		not_null<Main::Session*> session,
		const QString &passphrase,
		Fn<void(not_null<ChannelData*>)> done,
		Fn<void(QString)> fail) {
	crl::async([=] {
		auto created = MakeNewVault(passphrase);
		crl::on_main(session, [=, created = std::move(created)] {
			if (!created) {
				fail(QString());
				return;
			}
			const auto key = created->key;
			session->api().request(MTPchannels_CreateChannel(
				MTP_flags(MTPchannels_CreateChannel::Flag::f_broadcast),
				MTP_string(QString::fromLatin1(kTitle)),
				MTP_string(FormatVaultHeader(created->header)),
				MTPInputGeoPoint(), // geo_point
				MTPstring(), // address
				MTPint() // ttl_period
			)).done([=](const MTPUpdates &result) {
				session->api().applyUpdates(result);
				const auto chats = result.match([](
						const MTPDupdates &data) {
					return data.vchats().v;
				}, [](const MTPDupdatesCombined &data) {
					return data.vchats().v;
				}, [](const auto &) {
					return QVector<MTPChat>();
				});
				const auto i = ranges::find(
					chats,
					mtpc_channel,
					&MTPChat::type);
				if (i == chats.end()) {
					fail(QString());
					return;
				}
				const auto channel = session->data().channel(
					i->c_channel().vid());
				Remember(session, channel->id, key);
				session->data().notifySettings().update(
					channel,
					Data::MuteValue{ .forever = true });
				Rerender(session);
				done(channel);
			}).fail([=](const MTP::Error &error) {
				fail(error.type());
			}).send();
		});
	});
}

void UnlockVault(
		not_null<ChannelData*> channel,
		const QString &passphrase,
		Fn<void(bool)> done,
		Fn<void()> fail) {
	const auto session = &channel->session();
	const auto peerId = channel->id;
	RequestHeader(channel, [=](std::optional<VaultHeader> header) {
		if (!header) {
			done(false);
			return;
		}
		crl::async([=, header = *header] {
			auto key = DeriveVaultKey(passphrase, header);
			const auto ok = !key.isEmpty() && CheckVaultKey(key, header);
			crl::on_main(session, [=, key = std::move(key)] {
				if (ok) {
					Remember(session, peerId, key);
					Rerender(session);
				}
				done(ok);
			});
		});
	}, fail);
}

void LockVault(not_null<Main::Session*> session) {
	auto &state = StateFor(session);
	Remember(session, state.channel, QByteArray());
	Rerender(session);
}

void TransformVaultText(
		not_null<HistoryItem*> item,
		TextWithEntities &text) {
	if (!IsVaultMessage(text.text) || !IsVaultPeer(item->history()->peer)) {
		return;
	}
	const auto session = &item->history()->session();
	auto &state = StateFor(session);
	state.ciphertexts[item.get()] = text.text;
	const auto note = state.key.isEmpty()
		? std::nullopt
		: DecryptVaultNote(state.key, text.text);
	text = note
		? TextWithEntities{
			note->text,
			Api::EntitiesFromMTP(session, ToMTP(note->entities)),
		}
		: TextWithEntities{ tr::lng_mg_vault_locked_note(tr::now) };
}

bool SendVaultNote(
		Api::MessageToSend &message,
		std::optional<MsgId> localMessageId) {
	const auto history = message.action.history;
	const auto peer = history->peer;
	if (!IsVaultPeer(peer)) {
		return false;
	}
	const auto session = &history->session();
	auto &state = StateFor(session);
	if (state.outgoing.remove(message.textWithTags.text)) {
		return false;
	} else if (state.key.isEmpty()) {
		Toast(peer, tr::lng_mg_vault_locked_send(tr::now));
		return true;
	}
	auto text = TextWithEntities{
		message.textWithTags.text,
		TextUtilities::ConvertTextTagsToEntities(message.textWithTags.tags),
	};
	TextUtilities::PrepareForSending(
		text,
		Ui::ItemTextOptions(history, session->user()).flags);
	TextUtilities::Trim(text);
	if (text.empty()) {
		return true;
	}
	auto ciphertexts = QStringList();
	for (const auto &part : SplitVaultNote(ToNote(session, text))) {
		const auto ciphertext = EncryptVaultNote(state.key, part);
		if (ciphertext.isEmpty()) {
			return true;
		}
		ciphertexts.push_back(ciphertext);
	}
	for (const auto &ciphertext : ciphertexts) {
		auto action = message.action;
		// A quote would name the plaintext of the note it quotes.
		action.replyTo.quote = {};
		action.replyTo.quoteOffset = 0;
		action.replyTo.richQuote = nullptr;
		auto part = Api::MessageToSend(action);
		part.textWithTags = { ciphertext };
		part.webPage = { .removed = true };
		state.outgoing.emplace(ciphertext);
		session->api().sendMessage(
			std::move(part),
			std::exchange(localMessageId, std::nullopt));
	}
	return true;
}

std::optional<QString> VaultEditText(
		not_null<HistoryItem*> item,
		const TextWithEntities &text,
		bool withMedia) {
	const auto peer = item->history()->peer;
	if (!IsVaultPeer(peer)) {
		return std::nullopt;
	}
	const auto session = &peer->session();
	const auto &key = StateFor(session).key;
	if (withMedia) {
		Toast(peer, tr::lng_mg_vault_text_only(tr::now));
		return QString();
	} else if (key.isEmpty()) {
		Toast(peer, tr::lng_mg_vault_locked_send(tr::now));
		return QString();
	}
	const auto note = ToNote(session, text);
	if (SerializeVaultNote(note).size() > kVaultPartBudget) {
		Toast(peer, tr::lng_mg_vault_too_long(tr::now));
		return QString();
	}
	return EncryptVaultNote(key, note);
}

bool VaultRefusesRequest(not_null<PeerData*> peer, bool sendMessage) {
	if (sendMessage || !IsVaultPeer(peer)) {
		return false;
	}
	Toast(peer, tr::lng_mg_vault_text_only(tr::now));
	return true;
}

bool VaultForbids(
		not_null<const PeerData*> peer,
		ChatRestrictions rights) {
	return !(rights & ChatRestriction::SendOther) && IsVaultPeer(peer);
}

std::optional<QString> VaultRestrictionError(
		not_null<const PeerData*> peer,
		ChatRestriction restriction) {
	if (restriction == ChatRestriction::SendOther
		|| !(Data::AllSendRestrictions() & restriction)
		|| !IsVaultPeer(peer)) {
		return std::nullopt;
	}
	return tr::lng_mg_vault_text_only(tr::now);
}

QString VaultSendError(
		not_null<const PeerData*> peer,
		bool hasText,
		bool other) {
	if (!IsVaultPeer(peer)) {
		return QString();
	} else if (other) {
		return tr::lng_mg_vault_text_only(tr::now);
	} else if (hasText && !VaultUnlocked(&peer->session())) {
		return tr::lng_mg_vault_locked_send(tr::now);
	}
	return QString();
}

} // namespace MG
