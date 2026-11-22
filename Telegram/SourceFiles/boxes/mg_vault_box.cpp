/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "boxes/mg_vault_box.h"

#include "core/mg_vault.h"
#include "data/data_channel.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "ui/layers/generic_box.h"
#include "ui/vertical_list.h"
#include "ui/widgets/fields/password_input.h"
#include "ui/widgets/labels.h"
#include "window/window_session_controller.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"

namespace MG {
namespace {

// Short passphrases fall to a dictionary even through scrypt; the rest is
// the user's call.
constexpr auto kMinPassphrase = 8;

[[nodiscard]] not_null<Ui::PasswordInput*> AddPassphraseField(
		not_null<Ui::GenericBox*> box,
		rpl::producer<QString> placeholder) {
	// A masked field is not an RpWidget, so the row is a holder it fills.
	const auto &st = st::defaultInputField;
	auto holder = object_ptr<Ui::RpWidget>(box);
	holder->resize(holder->width(), st.heightMin);
	const auto field = Ui::CreateChild<Ui::PasswordInput>(
		holder.data(),
		st,
		std::move(placeholder));
	holder->widthValue() | rpl::on_next([=](int width) {
		field->resizeToWidth(width);
		field->moveToLeft(0, 0);
	}, field->lifetime());
	box->addRow(std::move(holder));
	return field;
}

void AddAbout(not_null<Ui::GenericBox*> box, rpl::producer<QString> text) {
	box->addRow(object_ptr<Ui::FlatLabel>(
		box,
		std::move(text),
		st::boxLabel));
	Ui::AddSkip(box->verticalLayout());
}

void CreateBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller) {
	box->setTitle(tr::lng_mg_vault_create_title());
	AddAbout(box, tr::lng_mg_vault_create_about());
	const auto first = AddPassphraseField(
		box,
		tr::lng_mg_vault_passphrase());
	const auto second = AddPassphraseField(
		box,
		tr::lng_mg_vault_passphrase_repeat());
	const auto busy = box->lifetime().make_state<bool>(false);
	const auto weak = base::make_weak(box);
	const auto session = &controller->session();
	box->setFocusCallback([=] {
		first->setFocusFast();
	});
	const auto submit = [=] {
		if (*busy) {
			return;
		}
		const auto passphrase = first->getLastText();
		if (passphrase.size() < kMinPassphrase) {
			first->showError();
			controller->showToast(tr::lng_mg_vault_too_short(tr::now));
			return;
		} else if (second->getLastText() != passphrase) {
			second->showError();
			controller->showToast(tr::lng_mg_vault_mismatch(tr::now));
			return;
		}
		*busy = true;
		CreateVault(session, passphrase, [=](not_null<ChannelData*> channel) {
			if (const auto strong = weak.get()) {
				strong->closeBox();
			}
			controller->showPeerHistory(channel);
		}, [=](const QString &) {
			if (weak) {
				*busy = false;
			}
			controller->showToast(tr::lng_mg_vault_failed(tr::now));
		});
	};
	QObject::connect(first, &Ui::MaskedInputField::submitted, [=] {
		second->setFocus();
	});
	QObject::connect(second, &Ui::MaskedInputField::submitted, submit);
	box->addButton(tr::lng_mg_vault_create(), submit);
	box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
}

void UnlockBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller,
		not_null<ChannelData*> channel) {
	box->setTitle(tr::lng_mg_vault_unlock_title());
	AddAbout(box, tr::lng_mg_vault_unlock_about());
	const auto field = AddPassphraseField(
		box,
		tr::lng_mg_vault_passphrase());
	const auto busy = box->lifetime().make_state<bool>(false);
	const auto weak = base::make_weak(box);
	box->setFocusCallback([=] {
		field->setFocusFast();
	});
	const auto submit = [=] {
		const auto passphrase = field->getLastText();
		if (*busy || passphrase.isEmpty()) {
			return;
		}
		*busy = true;
		UnlockVault(channel, passphrase, [=](bool ok) {
			const auto strong = weak.get();
			if (!strong) {
				return;
			} else if (!ok) {
				*busy = false;
				field->showError();
				controller->showToast(tr::lng_mg_vault_wrong(tr::now));
				return;
			}
			strong->closeBox();
			controller->showPeerHistory(channel);
		}, [=] {
			if (weak) {
				*busy = false;
			}
			controller->showToast(tr::lng_mg_vault_failed(tr::now));
		});
	};
	QObject::connect(field, &Ui::MaskedInputField::submitted, submit);
	box->addButton(tr::lng_mg_vault_unlock(), submit);
	box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
}

} // namespace

void OpenOrSetUpVault(not_null<Window::SessionController*> controller) {
	const auto session = &controller->session();
	if (VaultUnlocked(session)) {
		if (const auto channel = VaultChannel(session)) {
			controller->showPeerHistory(channel);
			return;
		}
	}
	controller->showToast(tr::lng_mg_vault_searching(tr::now));
	const auto weak = base::make_weak(controller);
	FindVault(session, [=](ChannelData *channel) {
		const auto strong = weak.get();
		if (!strong) {
			return;
		} else if (!channel) {
			strong->show(Box(CreateBox, strong));
		} else if (VaultUnlocked(session)) {
			strong->showPeerHistory(channel);
		} else {
			ShowVaultUnlockBox(strong, channel);
		}
	}, [=] {
		if (const auto strong = weak.get()) {
			strong->showToast(tr::lng_mg_vault_failed(tr::now));
		}
	});
}

void ShowVaultUnlockBox(
		not_null<Window::SessionController*> controller,
		not_null<ChannelData*> channel) {
	controller->show(Box(UnlockBox, controller, channel));
}

} // namespace MG
