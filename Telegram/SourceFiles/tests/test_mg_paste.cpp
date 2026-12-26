/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/

// Unit tests for the clipboard rewriting done before a paste, with the same
// self-contained harness as test_mg_url_cleaner.
//
// Built only with -DDESKTOP_APP_TEST_APPS=ON; run the produced
// ./test_mg_paste.

#include "core/mg_paste_text.h"

#include "ui/text/text_html_tags.h"

#include <rpl/never.h>
#include <rpl/producer.h>

#include <iostream>

// See test_mg_url_cleaner.cpp: lib_ui calls back into this hook, and a
// headless test runs no animation.
namespace crl {

rpl::producer<> on_main_update_requests() {
	return rpl::never<>();
}

} // namespace crl

namespace {

int gChecks = 0;
int gFailures = 0;

void Check(bool condition, const QString &what) {
	++gChecks;
	if (!condition) {
		++gFailures;
		std::cerr << "  FAIL: " << what.toStdString() << std::endl;
	}
}

void CleansHtml(const QString &html, const QString &expected) {
	const auto cleaned = MG::CleanLinksInHtml(html);
	Check(
		cleaned == expected,
		html + " -> \"" + cleaned + "\", expected \"" + expected + '"');
	Check(MG::CleanLinksInHtml(cleaned) == cleaned, "twice: " + html);
}

void KeepsHtml(const QString &html) {
	CleansHtml(html, html);
}

void CleansTags(const TextWithTags &text, const TextWithTags &expected) {
	const auto cleaned = MG::CleanLinksInTags(text);
	auto got = cleaned.text;
	for (const auto &tag : cleaned.tags) {
		got += u" [%1, %2, %3]"_q
			.arg(tag.offset)
			.arg(tag.length)
			.arg(tag.id);
	}
	Check(cleaned == expected, "tags: " + got);
	Check(MG::CleanLinksInTags(cleaned) == cleaned, "tags twice: " + got);
}

void Pastes(const QString &html, const QString &expected) {
	const auto kept = MG::KeepHtmlWhitespace(html);
	const auto parsed = TextUtilities::TextWithTagsFromHtml(kept);
	auto got = parsed ? parsed->text : u"(no formatting)"_q;
	const auto printable = [](QString text) {
		return text.replace('\n', "\\n").replace(QChar(0xA0), "~");
	};
	Check(
		got == expected,
		printable(html)
			+ " -> \"" + printable(got)
			+ "\", expected \"" + printable(expected) + '"');
	Check(MG::KeepHtmlWhitespace(kept) == kept, "twice: " + printable(html));
}

void Untouched(const QString &html) {
	Check(MG::KeepHtmlWhitespace(html) == html, "untouched: " + html);
}

void TestLinksInHtml() {
	CleansHtml(
		"<a href=\"https://a.com/?id=1&amp;fbclid=x\">b</a>",
		"<a href=\"https://a.com/?id=1\">b</a>");
	CleansHtml(
		"<a href=\"https://a.com/?id=1&amp;fbclid=x&amp;q=2\">b</a>",
		"<a href=\"https://a.com/?id=1&amp;q=2\">b</a>");
	CleansHtml(
		"<A class='c' HREF = 'https://a.com/?utm_source=x' id=d>b</A>",
		"<A class='c' HREF = 'https://a.com/' id=d>b</A>");
	CleansHtml(
		"<a href=https://a.com/?gclid=x>b</a>",
		"<a href=https://a.com/>b</a>");
	CleansHtml(
		"<a href=\"https://a.com/?id&#x3D;1&#38;fbclid&#61;x\">b</a>",
		"<a href=\"https://a.com/?id=1\">b</a>");
	CleansHtml(
		"<b>x</b> https://a.com/?id=1&amp;q=2&amp;utm_source=n&nbsp;y",
		"<b>x</b> https://a.com/?id=1&amp;q=2&nbsp;y");
	CleansHtml(
		"<a href=\"https://a.com/?fbclid=x\">https://a.com/?fbclid=x</a>",
		"<a href=\"https://a.com/\">https://a.com/</a>");
}

void TestCleanHtmlStays() {
	KeepsHtml("<a href=\"https://a.com/?id=1&amp;q=2\">b &lt;&eacute;</a>");
	KeepsHtml("<!--StartFragment--><p title='a>b'>1 < 2 & 3</p\n><br/>");
	KeepsHtml("<a href=\"a.com/?utm_source=x\">b</a>");
	KeepsHtml("<a href=\"mailto:a@b.com?utm_source=x\">b</a>");
	KeepsHtml("<a name=x>b</a> <a href>c</a> <unfinished");
	KeepsHtml(QString());
}

void TestLinksInTags() {
	CleansTags(
		{ "see it", { { 4, 2, "https://a.com/?id=1&fbclid=x" } } },
		{ "see it", { { 4, 2, "https://a.com/?id=1" } } });
	CleansTags(
		{ "see it", { { 4, 2, "**\\https://a.com/?fbclid=x" } } },
		{ "see it", { { 4, 2, "**\\https://a.com/" } } });
	// "https://a.com/?fbclid=x" is 23 characters, 14 once cleaned.
	CleansTags(
		{
			"a https://a.com/?fbclid=x b c",
			{ { 0, 1, "**" }, { 2, 23, "__" }, { 26, 1, "**" } },
		},
		{
			"a https://a.com/ b c",
			{ { 0, 1, "**" }, { 2, 14, "__" }, { 17, 1, "**" } },
		});
	// A tag that covers nothing but the removed part goes away with it.
	CleansTags(
		{ "https://a.com/?fbclid=x b", { { 16, 7, "**" }, { 24, 1, "__" } } },
		{ "https://a.com/ b", { { 15, 1, "__" } } });
	const auto clean = TextWithTags{
		"see https://a.com/?id=1",
		{ { 0, 3, "**\\__" }, { 4, 3, "mention://1.2" } },
	};
	CleansTags(clean, clean);
}

void TestWhitespaceStyles() {
	const auto wrap = [](const QString &style, const QString &inner) {
		return "<div style=\"" + style + "\">" + inner + "</div>";
	};
	const auto sample = u"<b>a</b>\n\n  b"_q;
	const auto kept = u"a\n\n\u00A0\u00A0b"_q;
	Pastes(wrap("white-space: pre", sample), kept);
	Pastes(wrap("color: red; WHITE-SPACE:pre-wrap !important", sample), kept);
	Pastes(wrap("white-space: break-spaces", sample), kept);
	Pastes(wrap("white-space-collapse: preserve", sample), kept);
	Pastes(wrap("white-space: nowrap preserve", sample), kept);
	Pastes(wrap("font: &quot;A&quot;; white-space: pre", sample), kept);
	Pastes(wrap("white-space: pre-line", sample), "a\n\nb");
	Pastes(wrap("white-space: normal", sample), "a b");
	Pastes(wrap("white-space: pre; white-space: normal", sample), "a b");
	Pastes(wrap("white-space: pre", "<b>a</b>\r\nb\rc"), "a\nb\nc");
	Pastes(
		wrap("white-space: pre", "<b>a</b> b   c\n\td"),
		u"a b \u00A0\u00A0c\n\u00A0\u00A0\u00A0\u00A0d"_q);
	Pastes(wrap("white-space: pre", "<b>a </b> b"), u"a \u00A0b"_q);
	Pastes(wrap("white-space: pre", "<b>a</b>\n") + "<p>b</p>", "a\nb");
}

void TestWhitespaceNesting() {
	Pastes(
		"<div style='white-space:pre'><p><b>a</b>\nb</p></div>\n <p>c\nd</p>",
		"a\nb\nc d");
	Pastes(
		"<div style='white-space:pre'><b>a</b>\nb"
		"<p style='white-space:normal'>c\nd</p>e\nf</div>",
		"a\nb\nc d\ne\nf");
	Pastes(
		"<div style='white-space:pre'><b>a</b><br>  b<img src=x>\nc</div>",
		u"a\n\u00A0\u00A0b\nc"_q);
	Pastes(
		"<table style='white-space:pre'>\n<tr>\n<td><b>a</b>\nb</td>\n</tr>"
		"\n</table>",
		"a\nb");
}

void TestPreEdges() {
	Pastes("<b>a</b><pre>\nb\n\n  c\n</pre><p>d</p>", "a\nb\n\n  c\nd");
	Pastes("<b>a</b><pre><code>\n\nb\n</code>\n</pre>d", "a\nb\nd");
	Pastes("<b>a</b><pre style='white-space:pre'>b\n  c</pre>", "a\nb\n  c");
}

void TestWhitespaceUntouched() {
	Untouched("<b>a</b>\n\n  b");
	Untouched("<pre>a\n  b</pre>\n c");
	Untouched("<p style='white-space: normal'>a\n\n  b</p>");
	Untouched("<div style='white-space: pre-wrap'>a b <b>c</b></div>\n");
	Untouched("white-space: pre\n\n a <p title='white-space: pre'>\n</p>");
}

} // namespace

int main(int argc, char *argv[]) {
	TestLinksInHtml();
	TestCleanHtmlStays();
	TestLinksInTags();
	TestWhitespaceStyles();
	TestWhitespaceNesting();
	TestPreEdges();
	TestWhitespaceUntouched();

	std::cout << "\n" << (gChecks - gFailures) << "/" << gChecks
		<< " checks passed" << std::endl;
	if (gFailures > 0) {
		std::cerr << gFailures << " check(s) FAILED" << std::endl;
		return 1;
	}
	std::cout << "OK" << std::endl;
	return 0;
}
