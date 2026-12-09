// SPDX-License-Identifier: Apache-2.0
// RDS decoder tests on hand-built groups (IEC 62106 layouts).
#include <gtest/gtest.h>

#include <string>

#include "tef668x/rds.h"

using namespace tef668x;

namespace {

constexpr uint16_t kPi = 0x54A8;
constexpr uint8_t kClean[4] = {0, 0, 0, 0};

uint16_t blockB(int type, bool versionB, bool tp, int pty, int low5) {
    return static_cast<uint16_t>((type << 12) | (versionB << 11) | (tp << 10) | (pty << 5) | (low5 & 0x1F));
}

uint16_t chars(char a, char b) { return static_cast<uint16_t>((static_cast<uint8_t>(a) << 8) | static_cast<uint8_t>(b)); }

bool feed(RdsDecoder& d, uint16_t b, uint16_t c, uint16_t dd, const uint8_t* e = kClean) {
    uint16_t blocks[4] = {kPi, b, c, dd};
    return d.feed(blocks, e);
}

void sendPs(RdsDecoder& d, const std::string& ps, bool ta = false) {
    for (int seg = 0; seg < 4; ++seg)
        feed(d, blockB(0, false, true, 10, (ta << 4) | (1 << 3) | seg), 0xE0CD, chars(ps[2 * seg], ps[2 * seg + 1]));
}

void sendRtA(RdsDecoder& d, const std::string& text, bool ab) {
    std::string t = text + "\r";
    while (t.size() % 4) t += ' ';
    for (size_t seg = 0; seg * 4 < t.size(); ++seg) {
        const char* p = t.data() + seg * 4;
        feed(d, blockB(2, false, true, 10, (ab << 4) | static_cast<int>(seg)), chars(p[0], p[1]), chars(p[2], p[3]));
    }
}

}  // namespace

TEST(Rds, PiPtyTp) {
    RdsDecoder d;
    EXPECT_TRUE(feed(d, blockB(0, false, true, 10, 0), 0, 0));
    ASSERT_TRUE(d.state().pi.has_value());
    EXPECT_EQ(*d.state().pi, kPi);
    EXPECT_EQ(d.state().pty, 10);
    EXPECT_TRUE(d.state().tp);
}

TEST(Rds, PsCompletesAfterAllSegments) {
    RdsDecoder d;
    feed(d, blockB(0, false, false, 0, 0), 0, chars('T', 'E'));
    feed(d, blockB(0, false, false, 0, 1), 0, chars('S', 'T'));
    EXPECT_TRUE(d.state().ps.empty());
    feed(d, blockB(0, false, false, 0, 2), 0, chars('F', 'M'));
    feed(d, blockB(0, false, false, 0, 3), 0, chars(' ', '1'));
    EXPECT_EQ(d.state().ps, "TESTFM 1");
}

TEST(Rds, PsIgnoresCorruptBlockD) {
    RdsDecoder d;
    const uint8_t bad[4] = {0, 0, 0, 3};
    sendPs(d, "GOODNAME");
    feed(d, blockB(0, false, false, 0, 0), 0, chars('X', 'X'), bad);
    sendPs(d, "GOODNAME");
    EXPECT_EQ(d.state().ps, "GOODNAME");
}

TEST(Rds, CorruptBlockBDropsGroup) {
    RdsDecoder d;
    const uint8_t bad[4] = {0, 3, 0, 0};
    feed(d, blockB(0, false, true, 31, 0), 0, 0, bad);
    EXPECT_EQ(d.state().pty, 0);
    EXPECT_TRUE(d.state().pi.has_value()) << "block A still counts";
}

TEST(Rds, TaAndMusic) {
    RdsDecoder d;
    sendPs(d, "TRAFFIC ", true);
    EXPECT_TRUE(d.state().ta);
    EXPECT_TRUE(d.state().music);
}

TEST(Rds, AlternativeFrequencies) {
    RdsDecoder d;
    feed(d, blockB(0, false, false, 0, 0), static_cast<uint16_t>((226 << 8) | 10), chars('A', 'B'));
    feed(d, blockB(0, false, false, 0, 1), static_cast<uint16_t>((205 << 8) | 204), chars('C', 'D'));
    EXPECT_EQ(d.state().afKhz, (std::set<uint32_t>{88500, 107900}));
}

TEST(Rds, RadioTextVersionAWithTerminator) {
    RdsDecoder d;
    sendRtA(d, "HELLO WORLD", false);
    EXPECT_EQ(d.state().radioText, "HELLO WORLD");
}

TEST(Rds, RadioTextAbFlagStartsNewText) {
    RdsDecoder d;
    sendRtA(d, "FIRST TEXT", false);
    feed(d, blockB(2, false, true, 10, (1 << 4) | 1), chars('Z', 'Z'), chars('Z', 'Z'));
    EXPECT_EQ(d.state().radioText, "FIRST TEXT") << "old text kept until the new one completes";
    sendRtA(d, "SECOND", true);
    EXPECT_EQ(d.state().radioText, "SECOND");
}

TEST(Rds, RadioTextVersionB) {
    RdsDecoder d;
    const std::string t = "ABCDEF\r ";
    for (int seg = 0; seg < 4; ++seg)
        feed(d, blockB(2, true, false, 0, seg), kPi, chars(t[2 * seg], t[2 * seg + 1]));
    EXPECT_EQ(d.state().radioText, "ABCDEF");
}

TEST(Rds, RtPlusTitleAndArtist) {
    RdsDecoder d;
    // 3A announces RT+ (AID 0x4BD7) carried in group 12A (code 24).
    feed(d, blockB(3, false, false, 0, 24), 0, 0x4BD7);
    sendRtA(d, "HELLO WORLD", false);
    // Tag 1: type 1 (title) start 0 length 5. Tag 2: type 4 (artist) start 6 length 5.
    uint16_t c = static_cast<uint16_t>((1 << 13) | (0 << 7) | (4 << 1) | 0);
    uint16_t dd = static_cast<uint16_t>((4 << 11) | (6 << 5) | 4);
    EXPECT_TRUE(feed(d, blockB(12, false, false, 0, 1 << 3), c, dd));
    EXPECT_TRUE(d.state().rtPlusRunning);
    EXPECT_EQ(d.state().rtPlusTitle, "HELLO");
    EXPECT_EQ(d.state().rtPlusArtist, "WORLD");
}

TEST(Rds, RtPlusIgnoredWithoutAnnouncement) {
    RdsDecoder d;
    sendRtA(d, "HELLO WORLD", false);
    uint16_t c = static_cast<uint16_t>((1 << 13) | (4 << 1));
    feed(d, blockB(12, false, false, 0, 1 << 3), c, 0);
    EXPECT_TRUE(d.state().rtPlusTitle.empty());
}

TEST(Rds, ClockTime) {
    RdsDecoder d;
    const long mjd = 61383;  // 2026-12-09
    const int hour = 9, minute = 45, offset = 12;  // UTC-6 h
    uint16_t b = blockB(4, false, false, 0, static_cast<int>(mjd >> 15) & 0x3);
    uint16_t c = static_cast<uint16_t>(((mjd & 0x7FFF) << 1) | (hour >> 4));
    uint16_t dd = static_cast<uint16_t>(((hour & 0xF) << 12) | (minute << 6) | (1 << 5) | offset);
    ASSERT_TRUE(feed(d, b, c, dd));
    ASSERT_TRUE(d.state().clock.has_value());
    const RdsClock& ck = *d.state().clock;
    EXPECT_EQ(ck.year, 2026);
    EXPECT_EQ(ck.month, 12);
    EXPECT_EQ(ck.day, 9);
    EXPECT_EQ(ck.hour, 9);
    EXPECT_EQ(ck.minute, 45);
    EXPECT_EQ(ck.offsetHalfHours, -12);
}

TEST(Rds, ResetClearsState) {
    RdsDecoder d;
    sendPs(d, "TESTFM 1");
    d.reset();
    EXPECT_FALSE(d.state().pi.has_value());
    EXPECT_TRUE(d.state().ps.empty());
}

TEST(Rds, CharacterSetAnnexE) {
    EXPECT_EQ(RdsDecoder::charToUtf8('A'), "A");
    EXPECT_EQ(RdsDecoder::charToUtf8('~'), "~");
    EXPECT_EQ(RdsDecoder::charToUtf8(0x82), "\xC3\xA9");       // é
    EXPECT_EQ(RdsDecoder::charToUtf8(0x8B), "\xC3\x87");       // Ç
    EXPECT_EQ(RdsDecoder::charToUtf8(0x91), "\xC3\xA4");       // ä
    EXPECT_EQ(RdsDecoder::charToUtf8(0xA9), "\xE2\x82\xAC");   // €
    EXPECT_EQ(RdsDecoder::charToUtf8(0xFE), "\xC5\xA7");       // ŧ
    EXPECT_EQ(RdsDecoder::charToUtf8(0xFF), " ");
    EXPECT_EQ(RdsDecoder::charToUtf8(0x1F), "\xC2\xAD");       // soft hyphen
    EXPECT_EQ(RdsDecoder::charToUtf8(0x0A), " ");
}

TEST(Rds, PsWithAccents) {
    RdsDecoder d;
    sendPs(d, std::string("CAF\x82 FM ", 8));
    EXPECT_EQ(d.state().ps, "CAF\xC3\xA9 FM ");
}

TEST(Rds, RtPlusCutsOnRdsCharactersNotUtf8Bytes) {
    RdsDecoder d;
    feed(d, blockB(3, false, false, 0, 24), 0, 0x4BD7);
    // "CAFé – ÇA VA": accented letters before both tags; each is 2 UTF-8 bytes but one RDS character.
    sendRtA(d, std::string("CAF\x82 - \x8B" "A VA", 12), false);
    EXPECT_EQ(d.state().radioText, "CAF\xC3\xA9 - \xC3\x87" "A VA");
    // Title: start 0 length 4 ("CAFé"). Artist: start 7 length 5 ("ÇA VA").
    uint16_t c = static_cast<uint16_t>((1 << 13) | (0 << 7) | (3 << 1) | 0);
    uint16_t dd = static_cast<uint16_t>((4 << 11) | (7 << 5) | 4);
    EXPECT_TRUE(feed(d, blockB(12, false, false, 0, 1 << 3), c, dd));
    EXPECT_EQ(d.state().rtPlusTitle, "CAF\xC3\xA9");
    EXPECT_EQ(d.state().rtPlusArtist, "\xC3\x87" "A VA");
}

TEST(Rds, RtPlusTagPastTheEndIsClipped) {
    RdsDecoder d;
    feed(d, blockB(3, false, false, 0, 24), 0, 0x4BD7);
    sendRtA(d, std::string("NEWS \x82T\x82", 8), false);
    // Title at 5, length 32: clipped to the 3 characters left, never half a UTF-8 sequence.
    uint16_t c = static_cast<uint16_t>((1 << 13) | (5 << 7) | (31 << 1) | 0);
    feed(d, blockB(12, false, false, 0, 1 << 3), c, 0);
    EXPECT_EQ(d.state().rtPlusTitle, "\xC3\xA9T\xC3\xA9");
}
