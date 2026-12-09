// SPDX-License-Identifier: Apache-2.0
#include "tef668x/rds.h"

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
}  // namespace

std::string RdsDecoder::charToUtf8(uint8_t c) {
    // Basic Latin matches ASCII except where IEC 62106 differs; only the
    // printable ASCII range is mapped, the rest becomes U+FFFD for now.
    if (c >= 0x20 && c <= 0x7D) return std::string(1, static_cast<char>(c));
    return "\xEF\xBF\xBD";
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
        std::string ps;
        for (uint8_t ch : psBuf_) ps += charToUtf8(ch);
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
    std::string rt;
    for (int i = 0; i < len; ++i) rt += charToUtf8(rtBuf_[i]);
    rt = trimRight(rt);
    if (rt == state_.radioText) return false;
    state_.radioText = rt;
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
    const std::string& rt = state_.radioText;
    for (const auto& t : rtPlusTags_) {
        if (t.contentType == 0 || t.start >= rt.size()) continue;
        std::string v = trimRight(rt.substr(t.start, t.length));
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
