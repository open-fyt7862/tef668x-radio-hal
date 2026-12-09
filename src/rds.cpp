// SPDX-License-Identifier: Apache-2.0
#include "tef668x/rds.h"

#include <algorithm>

namespace tef668x {

namespace {
constexpr uint16_t kRtPlusAid = 0x4BD7;
constexpr uint8_t kRtPlusTitle = 1;
constexpr uint8_t kRtPlusAlbum = 2;
constexpr uint8_t kRtPlusArtist = 4;

std::string trimRight(std::string s) {
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

// Bytes 0x80-0xFF of the RDS character set (EN 50067:1998 annex E, IEC 62106), as UTF-8. The same table as
// LibreHU-FM's RdsText (after redsea's reproduction of the annex).
const char* const kHigh[128] = {
    "\xC3\xA1", "\xC3\xA0", "\xC3\xA9", "\xC3\xA8", "\xC3\xAD", "\xC3\xAC", "\xC3\xB3", "\xC3\xB2",  // 0x80
    "\xC3\xBA", "\xC3\xB9", "\xC3\x91", "\xC3\x87", "\xC5\x9E", "\xCE\xB2", "\xC2\xA1", "\xC4\xB2",  // 0x88
    "\xC3\xA2", "\xC3\xA4", "\xC3\xAA", "\xC3\xAB", "\xC3\xAE", "\xC3\xAF", "\xC3\xB4", "\xC3\xB6",  // 0x90
    "\xC3\xBB", "\xC3\xBC", "\xC3\xB1", "\xC3\xA7", "\xC5\x9F", "\xC7\xA7", "\xC4\xB1", "\xC4\xB3",  // 0x98
    "\xC2\xAA", "\xCE\xB1", "\xC2\xA9", "\xE2\x80\xB0", "\xC7\xA6", "\xC4\x9B", "\xC5\x88", "\xC5\x91",  // 0xA0
    "\xCF\x80", "\xE2\x82\xAC", "\xC2\xA3", "\x24", "\xE2\x86\x90", "\xE2\x86\x91", "\xE2\x86\x92", "\xE2\x86\x93",  // 0xA8
    "\xC2\xBA", "\xC2\xB9", "\xC2\xB2", "\xC2\xB3", "\xC2\xB1", "\xC4\xB0", "\xC5\x84", "\xC5\xB1",  // 0xB0
    "\xC2\xB5", "\xC2\xBF", "\xC3\xB7", "\xC2\xB0", "\xC2\xBC", "\xC2\xBD", "\xC2\xBE", "\xC2\xA7",  // 0xB8
    "\xC3\x81", "\xC3\x80", "\xC3\x89", "\xC3\x88", "\xC3\x8D", "\xC3\x8C", "\xC3\x93", "\xC3\x92",  // 0xC0
    "\xC3\x9A", "\xC3\x99", "\xC5\x98", "\xC4\x8C", "\xC5\xA0", "\xC5\xBD", "\xC3\x90", "\xC4\xBF",  // 0xC8
    "\xC3\x82", "\xC3\x84", "\xC3\x8A", "\xC3\x8B", "\xC3\x8E", "\xC3\x8F", "\xC3\x94", "\xC3\x96",  // 0xD0
    "\xC3\x9B", "\xC3\x9C", "\xC5\x99", "\xC4\x8D", "\xC5\xA1", "\xC5\xBE", "\xC4\x91", "\xC5\x80",  // 0xD8
    "\xC3\x83", "\xC3\x85", "\xC3\x86", "\xC5\x92", "\xC5\xB7", "\xC3\x9D", "\xC3\x95", "\xC3\x98",  // 0xE0
    "\xC3\x9E", "\xC5\x8A", "\xC5\x94", "\xC4\x86", "\xC5\x9A", "\xC5\xB9", "\xC5\xA6", "\xC3\xB0",  // 0xE8
    "\xC3\xA3", "\xC3\xA5", "\xC3\xA6", "\xC5\x93", "\xC5\xB5", "\xC3\xBD", "\xC3\xB5", "\xC3\xB8",  // 0xF0
    "\xC3\xBE", "\xC5\x8B", "\xC5\x95", "\xC4\x87", "\xC5\x9B", "\xC5\xBA", "\xC5\xA7", "\x20",  // 0xF8
};
}  // namespace

std::string RdsDecoder::charToUtf8(uint8_t c) {
    // 0x20-0x7E stay ASCII, as encoders send them (the annex has a few other signs there). 0x1F is the soft hyphen;
    // other control codes become spaces.
    if (c >= 0x20 && c <= 0x7E) return std::string(1, static_cast<char>(c));
    if (c == 0x1F) return "\xC2\xAD";
    if (c < 0x80) return " ";
    return kHigh[c - 0x80];
}

std::string RdsDecoder::bytesToUtf8(const uint8_t* p, size_t n) {
    std::string s;
    for (size_t i = 0; i < n; ++i) s += charToUtf8(p[i]);
    return s;
}

void RdsDecoder::reset() {
    state_ = RdsState{};
    psBuf_.fill(0);
    psMask_ = 0;
    rtBuf_.fill(0);
    rtMask_ = 0;
    rtAbFlag_ = -1;
    rtPlusGroupType_ = -1;
    rtPlusTags_ = {};
    rtText_.fill(0);
    rtLen_ = 0;
}

bool RdsDecoder::feed(const uint16_t block[4], const uint8_t error[4]) {
    bool changed = false;
    if (ok(error, 0) && (!state_.pi || *state_.pi != block[0])) {
        state_.pi = block[0];
        changed = true;
    }
    if (!ok(error, 1)) return changed;  // block B carries the group type
    const uint16_t b = block[1], c = block[2], d = block[3];
    const uint8_t groupType = static_cast<uint8_t>(b >> 12);
    const bool versionB = (b >> 11) & 1;
    const uint8_t code = static_cast<uint8_t>((b >> 11) & 0x1F);

    const bool tp = (b >> 10) & 1;
    const uint8_t pty = static_cast<uint8_t>((b >> 5) & 0x1F);
    if (tp != state_.tp || pty != state_.pty) {
        state_.tp = tp;
        state_.pty = pty;
        changed = true;
    }

    switch (groupType) {
        case 0:
            changed |= groupPs(b, d, error);
            if (!versionB && ok(error, 2)) changed |= groupAf(c);
            break;
        case 2:
            changed |= groupRt(versionB, b, c, d, error);
            break;
        case 3:
            if (!versionB && ok(error, 3)) changed |= groupOda(b, d);
            break;
        case 4:
            if (!versionB && ok(error, 2) && ok(error, 3)) changed |= groupCt(b, c, d);
            break;
        default:
            break;
    }
    if (rtPlusGroupType_ >= 0 && code == rtPlusGroupType_ && ok(error, 2) && ok(error, 3))
        changed |= groupRtPlus(b, c, d);
    return changed;
}

bool RdsDecoder::groupPs(uint16_t b, uint16_t d, const uint8_t e[4]) {
    bool changed = false;
    const bool ta = (b >> 4) & 1, ms = (b >> 3) & 1;
    if (ta != state_.ta || ms != state_.music) {
        state_.ta = ta;
        state_.music = ms;
        changed = true;
    }
    if (!ok(e, 3)) return changed;
    const int seg = b & 0x3;
    psBuf_[2 * seg] = static_cast<uint8_t>(d >> 8);
    psBuf_[2 * seg + 1] = static_cast<uint8_t>(d & 0xFF);
    psMask_ |= 1u << seg;
    if (psMask_ == 0xF) {
        const std::string ps = bytesToUtf8(psBuf_.data(), psBuf_.size());
        psMask_ = 0;
        if (ps != state_.ps) {
            state_.ps = ps;
            changed = true;
        }
    }
    return changed;
}

bool RdsDecoder::groupAf(uint16_t c) {
    bool changed = false;
    for (uint8_t code : {static_cast<uint8_t>(c >> 8), static_cast<uint8_t>(c & 0xFF)}) {
        if (code >= 1 && code <= 204) {
            changed |= state_.afKhz.insert(87500u + 100u * code).second;
        }
    }
    return changed;
}

bool RdsDecoder::groupRt(bool versionB, uint16_t b, uint16_t c, uint16_t d, const uint8_t e[4]) {
    const int ab = (b >> 4) & 1;
    if (ab != rtAbFlag_ || versionB != rtVersionB_) {
        // A/B flag toggled: a new text starts.
        rtBuf_.fill(0);
        rtMask_ = 0;
        rtAbFlag_ = ab;
        rtVersionB_ = versionB;
    }
    const int seg = b & 0xF;
    const int width = versionB ? 2 : 4;
    uint8_t chars[4];
    int n = 0;
    if (!versionB) {
        if (!ok(e, 2) || !ok(e, 3)) return false;
        chars[n++] = static_cast<uint8_t>(c >> 8);
        chars[n++] = static_cast<uint8_t>(c & 0xFF);
    } else if (!ok(e, 3)) {
        return false;
    }
    chars[n++] = static_cast<uint8_t>(d >> 8);
    chars[n++] = static_cast<uint8_t>(d & 0xFF);
    for (int i = 0; i < width; ++i) rtBuf_[seg * width + i] = chars[i];
    rtMask_ |= static_cast<uint16_t>(1u << seg);

    const int maxLen = 16 * width;
    int len = maxLen;
    for (int i = 0; i < maxLen; ++i) {
        if (rtBuf_[i] == 0x0D) {
            len = i;
            break;
        }
    }
    const int segsNeeded = len == 0 ? 1 : (len + width - 1) / width;
    const uint16_t need = static_cast<uint16_t>(segsNeeded >= 16 ? 0xFFFF : ((1u << segsNeeded) - 1));
    if ((rtMask_ & need) != need) return false;
    while (len > 0 && rtBuf_[len - 1] == ' ') --len;
    const std::string rt = bytesToUtf8(rtBuf_.data(), static_cast<size_t>(len));
    if (rt == state_.radioText) return false;
    state_.radioText = rt;
    rtLen_ = len;
    rtText_ = rtBuf_;
    publishRtPlus();
    return true;
}

bool RdsDecoder::groupOda(uint16_t b, uint16_t d) {
    if (d != kRtPlusAid) return false;
    const int code = b & 0x1F;
    if (code == rtPlusGroupType_) return false;
    rtPlusGroupType_ = code;
    return false;
}

bool RdsDecoder::groupRtPlus(uint16_t b, uint16_t c, uint16_t d) {
    const bool running = (b >> 3) & 1;
    RtPlusTag t1, t2;
    t1.contentType = static_cast<uint8_t>(((b & 0x7) << 3) | (c >> 13));
    t1.start = static_cast<uint8_t>((c >> 7) & 0x3F);
    t1.length = static_cast<uint8_t>(((c >> 1) & 0x3F) + 1);
    t2.contentType = static_cast<uint8_t>(((c & 0x1) << 5) | (d >> 11));
    t2.start = static_cast<uint8_t>((d >> 5) & 0x3F);
    t2.length = static_cast<uint8_t>((d & 0x1F) + 1);
    rtPlusTags_ = {t1, t2};
    const std::string title = state_.rtPlusTitle, artist = state_.rtPlusArtist, album = state_.rtPlusAlbum;
    const bool wasRunning = state_.rtPlusRunning;
    state_.rtPlusRunning = running;
    publishRtPlus();
    return wasRunning != running || title != state_.rtPlusTitle || artist != state_.rtPlusArtist ||
           album != state_.rtPlusAlbum;
}

void RdsDecoder::publishRtPlus() {
    // Tag positions count RDS characters (bytes), not UTF-8 bytes: cut the bytes of the published text, then convert.
    for (const auto& t : rtPlusTags_) {
        if (t.contentType == 0 || t.start >= rtLen_) continue;
        const size_t n = std::min<size_t>(t.length, static_cast<size_t>(rtLen_ - t.start));
        std::string v = trimRight(bytesToUtf8(rtText_.data() + t.start, n));
        if (t.contentType == kRtPlusTitle) state_.rtPlusTitle = v;
        if (t.contentType == kRtPlusArtist) state_.rtPlusArtist = v;
        if (t.contentType == kRtPlusAlbum) state_.rtPlusAlbum = v;
    }
}

bool RdsDecoder::groupCt(uint16_t b, uint16_t c, uint16_t d) {
    const long mjd = (static_cast<long>(b & 0x3) << 15) | (c >> 1);
    const int hour = ((c & 0x1) << 4) | (d >> 12);
    const int minute = (d >> 6) & 0x3F;
    const int offset = (d & 0x1F) * (((d >> 5) & 1) ? -1 : 1);
    if (mjd == 0 || hour > 23 || minute > 59) return false;
    const int yp = static_cast<int>((mjd - 15078.2) / 365.25);
    const int mp = static_cast<int>((mjd - 14956.1 - static_cast<int>(yp * 365.25)) / 30.6001);
    const int day = static_cast<int>(mjd - 14956 - static_cast<int>(yp * 365.25) - static_cast<int>(mp * 30.6001));
    const int k = (mp == 14 || mp == 15) ? 1 : 0;
    RdsClock ck;
    ck.year = 1900 + yp + k;
    ck.month = mp - 1 - k * 12;
    ck.day = day;
    ck.hour = hour;
    ck.minute = minute;
    ck.offsetHalfHours = offset;
    state_.clock = ck;
    return true;
}

}  // namespace tef668x
