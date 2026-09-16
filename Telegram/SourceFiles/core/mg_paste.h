/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/basic_types.h"

class QMimeData;

namespace Ui {
class InputField;
} // namespace Ui

namespace MG {

// Pastes a rewritten copy of the clipboard, or returns false when there is
// nothing to rewrite, so that the caller goes on with the stock paste.
[[nodiscard]] bool InsertPreparedPaste(
	not_null<Ui::InputField*> field,
	not_null<const QMimeData*> data);

} // namespace MG
