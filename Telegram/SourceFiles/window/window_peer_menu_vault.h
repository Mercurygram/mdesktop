/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "window/window_peer_menu.h"

class PeerData;

namespace Window {

class SessionController;

// "Unlock vault" or "Lock on this device" in the menu of the encrypted
// vault chat (core/mg_vault.h). No-op for any other peer. Kept out of
// window_peer_menu.cpp, which churns upstream every release.
void AddVaultActions(
	not_null<SessionController*> controller,
	PeerData *peer,
	const PeerMenuCallback &addAction);

} // namespace Window
