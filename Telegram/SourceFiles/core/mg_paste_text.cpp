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

enum class Whitespace {
	Collapse,
	KeepBreaks,
	KeepAll,
};

struct OpenElement {
	QString name;
	Whitespace whitespace = Whitespace::Collapse;
};

template <std::size_t Size>
[[nodiscard]] bool IsOneOf(
		const QString &name,
		const QStringView (&names)[Size]) {
	return std::find(std::begin(names), std::end(names), name)
		!= std::end(names);
}

[[nodiscard]] bool IsVoidElement(const QString &name) {
	static constexpr QStringView kNames[] = {
		u"area", u"base", u"br", u"col", u"embed", u"hr", u"img", u"input",
		u"link", u"meta", u"param", u"source", u"track", u"wbr",
	};
	return IsOneOf(name, kNames);
}

[[nodiscard]] bool IsBlockElement(const QString &name) {
	static constexpr QStringView kNames[] = {
		u"address", u"article", u"aside", u"blockquote", u"dd", u"div",
		u"dl", u"dt", u"footer", u"h1", u"h2", u"h3", u"h4", u"h5", u"h6",
		u"header", u"li", u"main", u"ol", u"p", u"pre", u"section",
		u"table", u"tbody", u"td", u"tfoot", u"th", u"thead", u"tr", u"ul",
	};
	return IsOneOf(name, kNames);
}

// Browsers never render the whitespace between the parts of a table.
[[nodiscard]] bool IsTableStructure(const QString &name) {
	static constexpr QStringView kNames[] = {
		u"table", u"tbody", u"tfoot", u"thead", u"tr", u"colgroup",
	};
	return IsOneOf(name, kNames);
}

[[nodiscard]] Whitespace WhitespaceFromStyle(
		const QString &style,
		Whitespace inherited) {
	static constexpr QStringView kKeepAll[] = {
		u"pre", u"pre-wrap", u"break-spaces", u"preserve",
	};
	static constexpr QStringView kKeepBreaks[] = {
		u"pre-line", u"preserve-breaks",
	};
	static constexpr QStringView kCollapse[] = {
		u"normal", u"nowrap", u"wrap", u"collapse", u"initial",
	};
	auto result = inherited;
	for (const auto &declaration : style.toLower().split(u';')) {
		const auto colon = declaration.indexOf(u':');
		const auto property = declaration.left(colon).trimmed();
		if (colon < 0
			|| (property != u"white-space"_q
				&& property != u"white-space-collapse"_q)) {
			continue;
		}
		const auto value = declaration.mid(colon + 1).replace(u'!', u' ');
		auto parsed = std::optional<Whitespace>();
		for (const auto &word : value.simplified().split(u' ')) {
			if (IsOneOf(word, kKeepAll)) {
				parsed = Whitespace::KeepAll;
			} else if (IsOneOf(word, kKeepBreaks)) {
				parsed = Whitespace::KeepBreaks;
			} else if (word == u"inherit"_q || word == u"unset"_q) {
				parsed = inherited;
			} else if (!parsed && IsOneOf(word, kCollapse)) {
				parsed = Whitespace::Collapse;
			}
		}
		result = parsed.value_or(result);
	}
	return result;
}

// Drops the newlines right after the opening and right before the closing tag
// of every <pre>, looking through the inline tags nested at its edges.
void TrimPreEdges(std::vector<HtmlToken> &tokens) {
	const auto newline = [](QChar ch) {
		return (ch == '\n') || (ch == '\r');
	};
	const auto trim = [&](int from, int step) {
		const auto size = int(tokens.size());
		for (auto i = from; i >= 0 && i < size; i += step) {
			auto &token = tokens[i];
			if (token.type == HtmlToken::Type::Tag) {
				if (token.name == u"pre"_q || token.name == u"br"_q) {
					return;
				}
			} else if (token.type == HtmlToken::Type::Text) {
				auto &text = token.source;
				while (!text.isEmpty()
					&& newline((step > 0) ? text.front() : text.back())) {
					text.remove((step > 0) ? 0 : (text.size() - 1), 1);
				}
				if (!text.isEmpty()) {
					return;
				}
			}
		}
	};
	auto depth = 0;
	for (auto i = 0, size = int(tokens.size()); i != size; ++i) {
		if (tokens[i].type != HtmlToken::Type::Tag
			|| tokens[i].name != u"pre"_q
			|| tokens[i].selfClosing) {
			continue;
		} else if (!tokens[i].closing) {
			++depth;
			trim(i + 1, 1);
		} else if (depth > 0) {
			--depth;
			trim(i - 1, -1);
		}
	}
}

// Tracks where the parser would drop a space, across the tags in between.
struct LineState {
	bool atStart = true;
	bool afterSpace = false;
};

[[nodiscard]] QString KeepWhitespaceInText(
		const QString &text,
		Whitespace whitespace,
		LineState &line) {
	static const auto kSpace = u"&nbsp;"_q;
	const auto keepAll = (whitespace == Whitespace::KeepAll);
	const auto keepBreaks = (whitespace != Whitespace::Collapse);
	auto result = QString();
	result.reserve(text.size());
	for (auto i = 0, size = int(text.size()); i != size; ++i) {
		const auto ch = text[i];
		if (keepBreaks && (ch == '\n' || ch == '\r')) {
			if (ch == '\r' && i + 1 != size && text[i + 1] == '\n') {
				++i;
			}
			result.append(u"<br>"_q);
			line = LineState();
		} else if (keepAll && ch == ' ') {
			if (line.atStart || line.afterSpace) {
				result.append(kSpace);
			} else {
				result.append(ch);
			}
			line = { .atStart = false, .afterSpace = true };
		} else if (keepAll && ch == '\t') {
			result.append(kSpace.repeated(4));
			line = { .atStart = false, .afterSpace = true };
		} else {
			result.append(ch);
			if (ch == ' '
				|| ch == '\t'
				|| ch == '\n'
				|| ch == '\r'
				|| ch == '\f') {
				line.afterSpace = !line.atStart;
			} else {
				line = { .atStart = false, .afterSpace = false };
			}
		}
	}
	return result;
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

QString KeepHtmlWhitespace(const QString &html) {
	if (!html.contains(u"white-space"_q, Qt::CaseInsensitive)
		&& !html.contains(u"<pre"_q, Qt::CaseInsensitive)) {
		return html;
	}
	auto tokens = Tokenize(html);
	TrimPreEdges(tokens);

	auto open = std::vector<OpenElement>();
	auto line = LineState();
	auto pre = 0;
	for (auto &token : tokens) {
		const auto current = open.empty()
			? Whitespace::Collapse
			: open.back().whitespace;
		if (token.type == HtmlToken::Type::Text) {
			const auto skip = (pre > 0)
				|| (!open.empty()
					&& IsTableStructure(open.back().name)
					&& token.source.trimmed().isEmpty());
			if (!skip) {
				token.source = KeepWhitespaceInText(
					token.source,
					current,
					line);
			}
			continue;
		} else if (token.type != HtmlToken::Type::Tag) {
			continue;
		}
		const auto &name = token.name;
		if (name == u"br"_q || IsBlockElement(name)) {
			line = LineState();
		}
		if (token.selfClosing || IsVoidElement(name)) {
			continue;
		} else if (token.closing) {
			const auto i = std::find_if(open.rbegin(), open.rend(), [&](
					const OpenElement &element) {
				return element.name == name;
			});
			if (i != open.rend()) {
				open.erase(i.base() - 1, open.end());
			}
			if (name == u"pre"_q && pre > 0) {
				--pre;
			}
			continue;
		}
		const auto style = FindAttribute(token, u"style"_q);
		const auto raw = (name == u"style"_q) || (name == u"script"_q);
		open.push_back({ name, raw
			? Whitespace::Collapse
			: style
			? WhitespaceFromStyle(
				token.source.mid(style->from, style->till - style->from),
				current)
			: current });
		if (name == u"pre"_q) {
			++pre;
		}
	}
	return Join(tokens);
}

} // namespace MG
