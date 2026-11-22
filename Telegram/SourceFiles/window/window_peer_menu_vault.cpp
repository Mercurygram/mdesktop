/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "window/window_peer_menu_vault.h"

#include "boxes/mg_vault_box.h"
#include "core/mg_vault.h"
#include "data/data_channel.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "window/window_session_controller.h"
#include "styles/style_menu_icons.h"

namespace Window {

void AddVaultActions(
		not_null<SessionController*> controller,
		PeerData *peer,
		const PeerMenuCallback &addAction) {
	if (!MG::IsVaultPeer(peer)) {
		return;
	}
	const auto channel = peer->asChannel();
	const auto session = &channel->session();
	if (MG::VaultUnlocked(session)) {
		addAction(tr::lng_mg_vault_lock(tr::now), [=] {
			MG::LockVault(session);
		}, &st::menuIconLock);
	} else {
		addAction(tr::lng_mg_vault_unlock_title(tr::now), [=] {
			MG::ShowVaultUnlockBox(controller, channel);
		}, &st::menuIconLock);
	}
}

} // namespace Window
