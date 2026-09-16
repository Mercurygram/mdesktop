/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "core/mg_paste_text.h"

#include "core/mg_url_cleaner.h"

#include <QtCore/QRegularExpression>

#include <algorithm>
#include <optional>
#include <vector>

namespace MG {
namespace {

struct HtmlToken {
	enum class Type {
		Text,
		Tag,
		Other,
	};
	Type type = Type::Other;
	QString source;
	QString name;
	int nameEnd = 0;
	bool closing = false;
	bool selfClosing = false;
};

struct Range {
	int from = 0;
	int till = 0;
};

[[nodiscard]] int FindTagEnd(const QString &html, int from) {
	auto quote = QChar();
	for (auto i = from, size = int(html.size()); i < size; ++i) {
		const auto ch = html[i];
		if (!quote.isNull()) {
			if (ch == quote) {
				quote = QChar();
			}
		} else if (ch == '\'' || ch == '"') {
			quote = ch;
		} else if (ch == '>') {
			return i;
		}
	}
	return -1;
}

// Splits the markup the way ScanHtml() of lib_ui does, keeping every byte.
[[nodiscard]] std::vector<HtmlToken> Tokenize(const QString &html) {
	using Type = HtmlToken::Type;
	auto result = std::vector<HtmlToken>();
	const auto size = int(html.size());
	const auto push = [&](Type type, int from, int till) {
		result.push_back({ type, html.mid(from, till - from) });
	};
	for (auto i = 0; i < size;) {
		const auto found = int(html.indexOf(u'<', i));
		const auto open = (found < 0) ? size : found;
		if (open > i) {
			push(Type::Text, i, open);
		}
		if (open == size) {
			break;
		}
		i = open;
		if (QStringView(html).mid(i).startsWith(u"<!--")) {
			const auto end = int(html.indexOf(u"-->"_q, i + 4));
			const auto till = (end < 0) ? size : (end + 3);
			push(Type::Other, i, till);
			i = till;
			continue;
		} else if (i + 1 < size
			&& (html[i + 1] == '!' || html[i + 1] == '?')) {
			const auto end = FindTagEnd(html, i + 2);
			const auto till = (end < 0) ? size : (end + 1);
			push(Type::Other, i, till);
			i = till;
			continue;
		}
		const auto closing = (i + 1 < size) && (html[i + 1] == '/');
		auto from = i + (closing ? 2 : 1);
		const auto end = FindTagEnd(html, from);
		if (end < 0) {
			push(Type::Text, i, size);
			break;
		}
		while (from != end && html[from].isSpace()) {
			++from;
		}
		auto nameEnd = from;
		if (html[from].isLetter()) {
			while (nameEnd != end
				&& (html[nameEnd].isLetterOrNumber()
					|| html[nameEnd] == '-')) {
				++nameEnd;
			}
		}
		if (nameEnd == from) {
			push(Type::Text, i, i + 1);
			++i;
			continue;
		}
		auto last = end - 1;
		while (html[last].isSpace()) {
			--last;
		}
		push(Type::Tag, i, end + 1);
		auto &tag = result.back();
		tag.name = html.mid(from, nameEnd - from).toLower();
		tag.nameEnd = nameEnd - i;
		tag.closing = closing;
		tag.selfClosing = (html[last] == '/');
		i = end + 1;
	}
	return result;
}

[[nodiscard]] QString Join(const std::vector<HtmlToken> &tokens) {
	auto result = QString();
	for (const auto &token : tokens) {
		result.append(token.source);
	}
	return result;
}

// Position of the still escaped attribute value, without the quotes.
[[nodiscard]] std::optional<Range> FindAttribute(
		const HtmlToken &tag,
		const QString &name) {
	const auto &source = tag.source;
	const auto nameChar = [](QChar ch) {
		return ch.isLetterOrNumber() || ch == '-' || ch == '_' || ch == ':';
	};
	auto i = tag.nameEnd;
	auto till = int(source.size()) - 1;
	while (till > i && source[till - 1].isSpace()) {
		--till;
	}
	if (till > i && source[till - 1] == '/') {
		--till;
	}
	const auto skipSpaces = [&] {
		while (i < till && source[i].isSpace()) {
			++i;
		}
	};
	while (i < till) {
		if (!nameChar(source[i])) {
			++i;
			continue;
		}
		const auto start = i;
		while (i < till && nameChar(source[i])) {
			++i;
		}
		const auto matches = !source.mid(start, i - start).compare(
			name,
			Qt::CaseInsensitive);
		skipSpaces();
		if (i == till || source[i] != '=') {
			continue;
		}
		++i;
		skipSpaces();
		auto value = Range{ i, i };
		if (i < till && (source[i] == '"' || source[i] == '\'')) {
			const auto quote = source[i++];
			value.from = i;
			while (i < till && source[i] != quote) {
				++i;
			}
			value.till = i;
			++i;
		} else {
			while (i < till && !source[i].isSpace()) {
				++i;
			}
			value.till = i;
		}
		if (matches) {
			return value;
		}
	}
	return std::nullopt;
}

[[nodiscard]] std::optional<QString> DecodeEntity(const QString &name) {
	if (name.startsWith(u'#')) {
		const auto hex = name.startsWith(u"#x"_q, Qt::CaseInsensitive);
		auto ok = false;
		const auto code = name.mid(hex ? 2 : 1).toUInt(&ok, hex ? 16 : 10);
		if (!ok
			|| !code
			|| code > 0x10FFFF
			|| (code >= 0xD800 && code <= 0xDFFF)) {
			return std::nullopt;
		}
		const auto point = char32_t(code);
		return QString::fromUcs4(&point, 1);
	}
	return (name == u"amp"_q)
		? u"&"_q
		: (name == u"lt"_q)
		? u"<"_q
		: (name == u"gt"_q)
		? u">"_q
		: (name == u"quot"_q)
		? u"\""_q
		: (name == u"apos"_q)
		? u"'"_q
		: std::optional<QString>();
}

[[nodiscard]] QString Escape(QString text) {
	return text.toHtmlEscaped().replace(u'\'', u"&#39;"_q);
}

// Rewrites the escaped text through a callback that sees it unescaped. An
// entity this file can't decode splits the text and is kept as it was.
template <typename Callback>
[[nodiscard]] QString RewriteEscaped(
		const QString &source,
		Callback &&callback) {
	static const auto kEntity = QRegularExpression(
		u"&(#[0-9]+|#[xX][0-9a-fA-F]+|[a-zA-Z][a-zA-Z0-9]*);"_q);
	auto result = QString();
	auto decoded = QString();
	auto from = 0;
	auto position = 0;
	const auto flush = [&](int till) {
		const auto rewritten = callback(decoded);
		result.append((rewritten == decoded)
			? source.mid(from, till - from)
			: Escape(rewritten));
		decoded.clear();
	};
	auto i = kEntity.globalMatch(source);
	while (i.hasNext()) {
		const auto match = i.next();
		const auto start = int(match.capturedStart());
		const auto end = int(match.capturedEnd());
		decoded.append(QStringView(source).mid(position, start - position));
		if (const auto entity = DecodeEntity(match.captured(1))) {
			decoded.append(*entity);
		} else {
			flush(start);
			result.append(match.capturedView());
			from = end;
		}
		position = end;
	}
	decoded.append(QStringView(source).mid(position));
	flush(source.size());
	return result;
}

// A link without a protocol is not a link for the field, and completing it
// with one would make it so.
[[nodiscard]] QString CleanLink(const QString &link) {
	const auto trimmed = link.trimmed();
	const auto web = trimmed.startsWith(u"http://"_q, Qt::CaseInsensitive)
		|| trimmed.startsWith(u"https://"_q, Qt::CaseInsensitive);
	const auto cleaned = web ? StripTrackingFromUrl(trimmed) : trimmed;
	return (cleaned == trimmed) ? link : cleaned;
}

} // namespace

QString CleanLinksInHtml(const QString &html) {
	auto tokens = Tokenize(html);
	for (auto &token : tokens) {
		if (token.type == HtmlToken::Type::Text) {
			token.source = RewriteEscaped(token.source, StripTrackingInText);
		} else if (token.name == u"a"_q && !token.closing) {
			if (const auto href = FindAttribute(token, u"href"_q)) {
				const auto length = href->till - href->from;
				token.source.replace(
					href->from,
					length,
					RewriteEscaped(
						token.source.mid(href->from, length),
						CleanLink));
			}
		}
	}
	return Join(tokens);
}

TextWithTags CleanLinksInTags(const TextWithTags &text) {
	const auto edits = TrackingLinksInText(text.text);
	const auto moved = [&](int position) {
		auto shift = 0;
		for (const auto &edit : edits) {
			const auto length = int(edit.cleaned.size());
			if (position <= edit.offset) {
				break;
			} else if (position < edit.offset + edit.length) {
				return edit.offset
					+ shift
					+ std::min(position - edit.offset, length);
			}
			shift += length - edit.length;
		}
		return position + shift;
	};
	auto result = TextWithTags{ StripTrackingInText(text.text) };
	for (const auto &tag : text.tags) {
		const auto from = moved(tag.offset);
		const auto till = moved(tag.offset + tag.length);
		if (from == till) {
			continue;
		}
		auto parts = QStringList();
		auto changed = false;
		for (const auto &part : TextUtilities::SplitTags(tag.id)) {
			parts.push_back(CleanLink(part.toString()));
			changed = changed || (parts.back() != part);
		}
		const auto views = QList<QStringView>(parts.begin(), parts.end());
		result.tags.push_back({
			from,
			till - from,
			changed ? TextUtilities::JoinTag(views) : tag.id,
		});
	}
	return result;
}

} // namespace MG
