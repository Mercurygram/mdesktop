/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/

// Unit tests for the encrypted vault crypto and formats: the known-answer
// vector of MercurygramVault.md, round trips, tampering and splitting. Same
// tiny self-contained harness as test_mg_unicode_fold.
//
// Built only with -DDESKTOP_APP_TEST_APPS=ON; run the produced
// ./test_mg_vault.

#include "core/mg_vault_crypto.h"

#include <iostream>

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

[[nodiscard]] QByteArray Range(int from, int count) {
	auto result = QByteArray();
	for (auto i = 0; i != count; ++i) {
		result.push_back(char(from + i));
	}
	return result;
}

const auto kAbout = QStringLiteral(
	"mgvault1 s=AAECAwQFBgcICQoLDA0ODw== n=17 r=8 p=1 "
	"c=oKGio6SlpqeoqaqrJArWCay9q2eIJiPXPCsRFok4Cnf00fNiQ8HGDT0=");
const auto kMessage = QStringLiteral(
	"mgv1:sLGys7S1tre4ubq7mOoDab7OVMs8l8t55nPDKwEhqveDQ9gQNQr_8sRjB57o_4hg"
	"-Yqg8z39GluZmTN9XVNhlK7RrCW7C3158rydw4O7n3HAuEbzvB0wrurgCR9C");
const auto kNoteJson = QByteArray(
	R"({"t":"Hello, vault!","e":[{"type":"bold","offset":0,"length":5}]})");

QByteArray TestVector() {
	auto header = MG::VaultHeader{ .salt = Range(0, 16) };
	const auto key = MG::DeriveVaultKey(
		QStringLiteral("correct horse battery staple"),
		header);
	Check(
		key.toHex() == QByteArray(
			"1b2946da71f41179e83b99dc33842d15"
			"741b87c4121c8c7f3781c1df864fb58b"),
		"vector key");
	header.check = MG::SealVaultCheck(key, Range(0xa0, 12));
	Check(MG::FormatVaultHeader(header) == kAbout, "vector about");

	const auto sealed = MG::SealVault(key, kNoteJson, Range(0xb0, 12));
	const auto message = QStringLiteral("mgv1:") + QString::fromLatin1(
		sealed.toBase64(
			QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
	Check(message == kMessage, "vector message");

	const auto parsed = MG::ParseVaultHeader(kAbout);
	Check(parsed.has_value(), "vector about parses");
	if (parsed) {
		Check(parsed->salt == Range(0, 16), "parsed salt");
		Check(parsed->logN == 17 && parsed->r == 8 && parsed->p == 1,
			"parsed parameters");
		Check(MG::CheckVaultKey(key, *parsed), "vector check opens");
	}
	const auto note = MG::DecryptVaultNote(key, kMessage);
	Check(note.has_value(), "vector message opens");
	if (note) {
		Check(note->text == QStringLiteral("Hello, vault!"), "vector text");
		Check(note->entities.size() == 1
			&& note->entities[0].type == QStringLiteral("bold")
			&& note->entities[0].offset == 0
			&& note->entities[0].length == 5,
			"vector entity");
	}
	return key;
}

void TestWrongKey(const QByteArray &key) {
	const auto other = MG::DeriveVaultKey(
		QStringLiteral("correct horse battery stapler"),
		*MG::ParseVaultHeader(kAbout));
	Check(!other.isEmpty() && other != key, "other passphrase other key");
	Check(!MG::CheckVaultKey(other, *MG::ParseVaultHeader(kAbout)),
		"wrong passphrase rejected");
	Check(!MG::DecryptVaultNote(other, kMessage), "wrong key fails");

	// NFC: a precomposed and a decomposed e-acute are one passphrase.
	const auto header = MG::VaultHeader{ .salt = Range(0, 16), .logN = 10 };
	Check(MG::DeriveVaultKey(QString::fromUtf8("caf\xc3\xa9"), header)
		== MG::DeriveVaultKey(QString::fromUtf8("cafe\xcc\x81"), header),
		"passphrase NFC normalized");
}

void TestTamper(const QByteArray &key) {
	auto flipped = kMessage;
	const auto at = flipped.size() - 10;
	flipped[at] = (flipped[at] == QChar('A')) ? QChar('B') : QChar('A');
	Check(!MG::DecryptVaultNote(key, flipped), "tampered body fails");
	Check(!MG::DecryptVaultNote(key, kMessage.left(kMessage.size() - 4)),
		"truncated fails");
	Check(!MG::DecryptVaultNote(key, QStringLiteral("mgv1:@@@")),
		"bad base64 fails");
	Check(!MG::DecryptVaultNote(key, QStringLiteral("hello")),
		"plain text is not a note");
	Check(!MG::IsVaultMessage(QStringLiteral("mgv2:abc")), "prefix checked");
}

void TestHeader() {
	Check(!MG::ParseVaultHeader(QStringLiteral("hello")), "not a header");
	Check(!MG::ParseVaultHeader(QStringLiteral(
		"mgvault1 s=AAECAwQFBgcICQoLDA0ODw== n=17 r=8 p=1")),
		"missing check");
	auto big = kAbout;
	big.replace(QStringLiteral("n=17"), QStringLiteral("n=21"));
	Check(!MG::ParseVaultHeader(big), "n too large refused");
	auto heavy = kAbout;
	heavy.replace(QStringLiteral("r=8"), QStringLiteral("r=16"));
	heavy.replace(QStringLiteral("n=17"), QStringLiteral("n=18"));
	Check(!MG::ParseVaultHeader(heavy), "memory over 256 MiB refused");
	auto shuffled = kAbout;
	shuffled.replace(QStringLiteral(" n=17 r=8"), QStringLiteral(" r=8 x=1 n=17"));
	Check(MG::ParseVaultHeader(shuffled).has_value(),
		"order free, unknown keys ignored");
	Check(MG::FormatVaultHeader(*MG::ParseVaultHeader(kAbout)) == kAbout,
		"header round trip");
	Check(MG::FormatVaultHeader(*MG::ParseVaultHeader(kAbout)).size() <= 255,
		"header fits the about field");
}

void TestNote(const QByteArray &key) {
	auto note = MG::VaultNote{
		.text = QString::fromUtf8("Bold link code @me \xf0\x9f\x98\x80 \"q\"\n/x"),
	};
	note.entities = {
		{ .type = QStringLiteral("bold"), .offset = 0, .length = 4 },
		{
			.type = QStringLiteral("text_link"),
			.offset = 5,
			.length = 4,
			.url = QStringLiteral("https://example.org/a?b=c"),
		},
		{
			.type = QStringLiteral("pre"),
			.offset = 10,
			.length = 4,
			.language = QStringLiteral("cpp"),
		},
		{
			.type = QStringLiteral("text_mention"),
			.offset = 15,
			.length = 3,
			.userId = 7000000001LL,
		},
		{
			.type = QStringLiteral("custom_emoji"),
			.offset = 19,
			.length = 2,
			.customEmojiId = 5307685888880885312LL,
		},
		{ .type = QStringLiteral("expandable_blockquote"), .offset = 0, .length = 10 },
	};
	const auto text = MG::EncryptVaultNote(key, note);
	Check(MG::IsVaultMessage(text), "encrypted has prefix");
	Check(MG::EncryptVaultNote(key, note) != text, "fresh nonce each seal");
	const auto back = MG::DecryptVaultNote(key, text);
	Check(back.has_value() && *back == note, "note round trip");

	const auto json = MG::SerializeVaultNote(note);
	Check(json.contains("\"5307685888880885312\""), "emoji id as string");
	Check(json.contains("\"7000000001\""), "user id as string");

	const auto lenient = MG::ParseVaultNote(QByteArray(
		R"({"t":"abc","e":[)"
		R"({"type":"bold","offset":0,"length":3},)"
		R"({"type":"weird","offset":0,"length":1},)"
		R"({"type":"italic","offset":2,"length":5},)"
		R"({"type":"text_link","offset":0,"length":1}],"x":1})"));
	Check(lenient.has_value()
		&& lenient->entities.size() == 1
		&& lenient->entities[0].type == QStringLiteral("bold"),
		"unknown, overflowing and incomplete entities dropped");
	Check(MG::ParseVaultNote(R"({"t":"x"})")->entities.empty(), "no e");
	Check(!MG::ParseVaultNote("[]"), "not an object");
	Check(!MG::ParseVaultNote(R"({"e":[]})"), "no text");
}

void TestSplit(const QByteArray &key) {
	const auto shortNote = MG::VaultNote{ .text = QStringLiteral("short") };
	Check(MG::SplitVaultNote(shortNote).size() == 1, "short is one part");

	auto text = QString();
	for (auto i = 0; i != 900; ++i) {
		text += QStringLiteral("word%1 ").arg(i);
		if (i % 37 == 0) {
			text += QChar('\n');
		}
	}
	text += QString::fromUtf8("\xf0\x9f\x98\x80");
	auto note = MG::VaultNote{ .text = text };
	note.entities.push_back({
		.type = QStringLiteral("bold"),
		.offset = 10,
		.length = int(text.size()) - 20,
	});
	const auto parts = MG::SplitVaultNote(note);
	Check(parts.size() > 1, "long note splits");
	auto joined = QString();
	auto boldTotal = 0;
	auto allFit = true;
	auto noBrokenPair = true;
	for (const auto &part : parts) {
		joined += part.text;
		for (const auto &entity : part.entities) {
			boldTotal += entity.length;
		}
		const auto encoded = MG::EncryptVaultNote(key, part);
		allFit = allFit
			&& MG::SerializeVaultNote(part).size() <= MG::kVaultPartBudget
			&& encoded.size() <= 4096;
		noBrokenPair = noBrokenPair
			&& !part.text.isEmpty()
			&& !part.text.back().isHighSurrogate();
	}
	Check(joined == text, "parts join back");
	Check(boldTotal == int(text.size()) - 20, "entity clipped, not lost");
	Check(allFit, "each part fits 4096 encoded");
	Check(noBrokenPair, "no part ends inside a surrogate pair");
	Check(parts[0].text.endsWith(QChar(' '))
		|| parts[0].text.endsWith(QChar('\n')),
		"cut at a separator");

	// Non-ASCII text costs more bytes per unit, the budget is bytes.
	const auto cyrillic = MG::VaultNote{
		.text = QString(5000, QChar(0x0436)),
	};
	auto fits = true;
	for (const auto &part : MG::SplitVaultNote(cyrillic)) {
		fits = fits && MG::EncryptVaultNote(key, part).size() <= 4096;
	}
	Check(fits, "two-byte text fits too");
}

} // namespace

int main() {
	const auto key = TestVector();
	TestWrongKey(key);
	TestTamper(key);
	TestHeader();
	TestNote(key);
	TestSplit(key);
	std::cout
		<< "test_mg_vault: "
		<< (gChecks - gFailures)
		<< "/"
		<< gChecks
		<< " checks passed"
		<< std::endl;
	return gFailures ? 1 : 0;
}
