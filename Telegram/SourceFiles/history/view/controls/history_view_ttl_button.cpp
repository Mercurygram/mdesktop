/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "history/view/controls/history_view_ttl_button.h"

#include "api/api_encrypted_chats.h"
#include "data/data_changes.h"
#include "data/data_peer.h"
#include "data/data_secret_chat.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "menu/menu_ttl_validator.h"
#include "ui/text/format_values.h"
#include "ui/text/text_utilities.h"
#include "ui/widgets/popup_menu.h"
#include "window/window_peer_menu_secret.h"

#include "styles/style_chat_helpers.h"
#include "styles/style_menu_icons.h"

namespace HistoryView::Controls {

TTLButton::TTLButton(
	not_null<Ui::RpWidget*> parent,
	std::shared_ptr<Ui::Show> show,
	not_null<PeerData*> peer)
: _peer(peer)
, _button(parent, st::historyMessagesTTL) {

	if (const auto secret = peer->asSecretChat()) {
		// The secret-chat timer is a per-chat E2E setting with its own
		// presets, not messages.setHistoryTTL: reuse the peer menu list.
		_button.setClickedCallback([=] {
			_menu = base::make_unique_q<Ui::PopupMenu>(
				parent,
				st::popupMenuWithIcons);
			Window::FillSecretChatTtlMenu(_menu.get(), secret);
			// Below the button rather than at the cursor, so it lands in the
			// right place when the button is pressed from the keyboard.
			_menu->popup(_button.mapToGlobal(QPoint(0, _button.height())));
		});
	} else {
		const auto validator = TTLMenu::TTLValidator(std::move(show), peer);
		_button.setClickedCallback([=] {
			if (!validator.can()) {
				validator.showToast();
				return;
			}
			validator.showBox();
		});
	}

	peer->session().changes().peerFlagsValue(
		peer,
		Data::PeerUpdate::Flag::MessagesTTL
	) | rpl::on_next([=] {
		// Secret chat with the timer off: bare clock icon, no "0s". Its
		// sub-hour presets need the seconds/minutes form, the badge phrases
		// start at hours.
		const auto ttl = peer->messagesTTL();
		_button.setText(!ttl
			? QString()
			: (ttl < 3600)
			? Ui::FormatTTLTiny(ttl)
			: Ui::FormatTTLBadge(ttl));
		if (peer->isSecretChat()) {
			// The text is the button's accessible name, and it is empty
			// with the timer off: say what the button is in any case.
			_button.setAccessibleDescription(
				tr::lng_secret_chat_ttl_menu(tr::now)
				+ u", "_q
				+ (ttl
					? Api::SecretChatTtlDuration(ttl)
					: tr::lng_secret_chat_ttl_off(tr::now)));
		}
	}, _button.lifetime());
}

TTLButton::~TTLButton() = default;

void TTLButton::show() {
	_button.show();
}

void TTLButton::hide() {
	_button.hide();
}

void TTLButton::setVisible(bool visible) {
	_button.setVisible(visible);
}

bool TTLButton::isVisible() const {
	return _button.isVisible();
}

void TTLButton::move(int x, int y) {
	_button.move(x, y);
}

int TTLButton::width() const {
	return _button.width();
}

} // namespace HistoryView::Controls
