/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "core/mg_paste.h"

#include "core/mg_paste_text.h"
#include "core/mg_settings.h"
#include "core/mg_url_cleaner.h"
#include "core/mime_type.h"
#include "iv/editor/iv_editor_clipboard.h"
#include "ui/text/text_entity.h"
#include "ui/widgets/fields/input_field.h"

#include <QtCore/QMimeData>
#include <QtWidgets/QTextEdit>

namespace MG {
namespace {

struct TextEditAccess : QTextEdit {
	using QTextEdit::insertFromMimeData;
};

} // namespace

bool InsertPreparedPaste(
		not_null<Ui::InputField*> field,
		not_null<const QMimeData*> data) {
	if (data->hasFormat(u"application/x-td-forward"_q)
		|| Core::CanSendFiles(data)) {
		return false;
	}
	const auto strip = StripTracking();
	auto prepared = QMimeData();
	auto changed = false;
	if (data->hasText()) {
		const auto text = data->text();
		const auto cleaned = strip ? StripTrackingInText(text) : text;
		changed = changed || (cleaned != text);
		prepared.setText(cleaned);
	}
	if (data->hasHtml()) {
		const auto html = data->html();
		const auto cleaned = KeepHtmlWhitespace(
			strip ? CleanLinksInHtml(html) : html);
		changed = changed || (cleaned != html);
		prepared.setHtml(cleaned);
	}
	const auto textMime = TextUtilities::TagsTextMimeType();
	const auto tagsMime = TextUtilities::TagsMimeType();
	if (data->hasFormat(textMime) && data->hasFormat(tagsMime)) {
		auto tagged = TextWithTags{ QString::fromUtf8(data->data(textMime)) };
		tagged.tags = TextUtilities::DeserializeTags(
			data->data(tagsMime),
			tagged.text.size());
		const auto cleaned = strip ? CleanLinksInTags(tagged) : tagged;
		changed = changed || (cleaned != tagged);
		prepared.setData(textMime, cleaned.text.toUtf8());
		prepared.setData(tagsMime, TextUtilities::SerializeTags(cleaned.tags));
	}
	if (!changed) {
		return false;
	}
	const auto richMime = Iv::Editor::ClipboardMimeType();
	if (data->hasFormat(richMime)) {
		prepared.setData(richMime, data->data(richMime));
	}
	const auto edit = field->rawTextEdit().get();
	(edit->*&TextEditAccess::insertFromMimeData)(&prepared);
	return true;
}

} // namespace MG
