/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

class ChannelData;

namespace Window {
class SessionController;
} // namespace Window

namespace MG {

// The "Encrypted vault" entry: opens the vault when unlocked here, else
// looks it up and asks for the passphrase, or offers to create one when the
// account has none.
void OpenOrSetUpVault(not_null<Window::SessionController*> controller);

// Asks for the passphrase of a known vault, then opens it.
void ShowVaultUnlockBox(
	not_null<Window::SessionController*> controller,
	not_null<ChannelData*> channel);

} // namespace MG
