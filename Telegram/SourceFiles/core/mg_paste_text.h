/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/assertion.h"
#include "ui/text/text_entity.h"

namespace MG {

// All of these return their input unchanged when there is nothing to do, and
// running one on its own output changes nothing.
[[nodiscard]] QString CleanLinksInHtml(const QString &html);
[[nodiscard]] TextWithTags CleanLinksInTags(const TextWithTags &text);
[[nodiscard]] QString KeepHtmlWhitespace(const QString &html);

} // namespace MG
