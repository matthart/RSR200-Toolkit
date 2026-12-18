// IQ recording for rsr200_server: what the RSR200 delivers (before the
// resampler and the 8-bit conversion of the rtl_tcp stream), as WAV files with
// 16-bit I and Q (left = I, right = Q) at the receiver's sample rate.
//
// File names follow HDSDR's, which many programs read the frequency from:
//   RSR200_20261218_064500Z_7074kHz_RF.wav      (channel 1)
//   RSR200-CH2_20261218_064500Z_14074kHz_RF.wav (channel 2 with two receivers)
// A new file starts at 2 GiB, and when the frequency or the rate changes.
//
// Start and stop by hand, or at a time with a duration (scheduled).
//
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <vector>

#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#endif

namespace rsr200 {

class Recorder {
public:
    static constexpr uint64_t SPLIT_BYTES = 2ull << 30; // 2 GiB of samples per file

    ~Recorder() { closeFiles(); }

    // Folder for the files (created when the first one is written).
    void setDir(const std::string &dir)
    {
        std::lock_guard<std::mutex> lock(_m);
        _dir = dir;
    }
    std::string dir() const
    {
        std::lock_guard<std::mutex> lock(_m);
        return _dir;
    }

    // "1", "2" or "both" (2 and both need two receivers; without them channel 1 is recorded).
    std::string setChannels(const std::string &c)
    {
        if (c != "1" && c != "2" && c != "both") return "1, 2 or both";
        std::lock_guard<std::mutex> lock(_m);
        _channels = c;
        return "";
    }
    std::string channels() const
    {
        std::lock_guard<std::mutex> lock(_m);
        return _channels;
    }

    void start()
    {
        std::lock_guard<std::mutex> lock(_m);
        if (_on) return;
        _on = true;
        _error.clear();
        _seconds = 0;
        _bytes = 0;
        _startedAt = std::time(nullptr);
        if (_minutes > 0) _stopAt = _startedAt + std::time_t(_minutes * 60);
        else _stopAt = 0;
    }

    void stop()
    {
        std::lock_guard<std::mutex> lock(_m);
        stopLocked();
    }

    // Scheduled start: "YYYY-MM-DD HH:MM" or "HH:MM" (the next time it comes), local time; "" = none.
    std::string setStartAt(const std::string &text)
    {
        std::time_t t = 0;
        if (!text.empty() && !parseLocal(text, t)) return "YYYY-MM-DD HH:MM or HH:MM (local time)";
        std::lock_guard<std::mutex> lock(_m);
        _startAt = t;
        _startText = text.empty() ? "" : formatLocal(t);
        return "";
    }
    std::string startAt() const
    {
        std::lock_guard<std::mutex> lock(_m);
        return _startText;
    }

    // Length of a recording in minutes, 0 = until stopped.
    std::string setMinutes(const std::string &text)
    {
        char *end = nullptr;
        double m = std::strtod(text.c_str(), &end);
        if (text.empty() || *end || m < 0 || m > 7 * 24 * 60) return "minutes, 0 = until stopped";
        std::lock_guard<std::mutex> lock(_m);
        _minutes = m;
        if (_on) _stopAt = m > 0 ? _startedAt + std::time_t(m * 60) : 0;
        return "";
    }
    double minutes() const
    {
        std::lock_guard<std::mutex> lock(_m);
        return _minutes;
    }

    // Starts and stops by the schedule. Call it now and then (every block is fine).
    void tick(std::time_t now)
    {
        std::lock_guard<std::mutex> lock(_m);
        if (!_on && _startAt && now >= _startAt) {
            _startAt = 0;
            _startText.clear();
            _on = true;
            _error.clear();
            _seconds = 0;
            _bytes = 0;
            _startedAt = now;
            _stopAt = _minutes > 0 ? now + std::time_t(_minutes * 60) : 0;
            _note = "scheduled recording started";
        }
        if (_on && _stopAt && now >= _stopAt) {
            stopLocked();
            _note = "recording finished";
        }
    }

    // True while recording, or when a scheduled start is due: the stream must run.
    bool wantsStream(std::time_t now) const
    {
        std::lock_guard<std::mutex> lock(_m);
        return _on || (_startAt && now >= _startAt);
    }
    bool on() const
    {
        std::lock_guard<std::mutex> lock(_m);
        return _on;
    }

    // Samples: c1 = channel 1, c2 = channel 2 or null, n interleaved float I/Q
    // pairs (full scale 1.0) each; rate in Hz; f1/f2 the channels' frequencies.
    void write(const float *c1, const float *c2, size_t n, double rate, double f1, double f2)
    {
        std::lock_guard<std::mutex> lock(_m);
        if (!_on || n == 0) return;
        const bool want1 = _channels != "2" || !c2, want2 = _channels != "1" && c2;
        if (!writeOne(_f[0], want1 ? c1 : nullptr, n, rate, f1, "RSR200") ||
            !writeOne(_f[1], want2 ? c2 : nullptr, n, rate, f2, "RSR200-CH2")) {
            stopLocked();
            return;
        }
        _seconds += double(n) / rate;
    }

    // What the control port shows.
    std::string file() const
    {
        std::lock_guard<std::mutex> lock(_m);
        std::string s = _f[0].name;
        if (!_f[1].name.empty()) s += (s.empty() ? "" : "|") + _f[1].name;
        return s;
    }
    double seconds() const
    {
        std::lock_guard<std::mutex> lock(_m);
        return _seconds;
    }
    uint64_t bytes() const
    {
        std::lock_guard<std::mutex> lock(_m);
        return _bytes;
    }
    std::string error() const
    {
        std::lock_guard<std::mutex> lock(_m);
        return _error;
    }
    // A line for the log once ("" if nothing new): started, finished, a new file, an error.
    std::string takeNote()
    {
        std::lock_guard<std::mutex> lock(_m);
        std::string n;
        n.swap(_note);
        return n;
    }

    static bool parseLocal(const std::string &text, std::time_t &out)
    {
        int y = 0, mo = 0, d = 0, h = 0, mi = 0;
        std::time_t now = std::time(nullptr);
        std::tm tm = localTm(now);
        if (std::sscanf(text.c_str(), "%d-%d-%d %d:%d", &y, &mo, &d, &h, &mi) == 5 ||
            std::sscanf(text.c_str(), "%d-%d-%dT%d:%d", &y, &mo, &d, &h, &mi) == 5) {
            tm.tm_year = y - 1900;
            tm.tm_mon = mo - 1;
            tm.tm_mday = d;
        } else if (std::sscanf(text.c_str(), "%d:%d", &h, &mi) == 2 && text.find('-') == std::string::npos) {
            // today, or tomorrow if that time has passed
        } else {
            return false;
        }
        if (h < 0 || h > 23 || mi < 0 || mi > 59) return false;
        tm.tm_hour = h;
        tm.tm_min = mi;
        tm.tm_sec = 0;
        tm.tm_isdst = -1;
        std::time_t t = std::mktime(&tm);
        if (t == std::time_t(-1)) return false;
        if (y == 0 && t <= now) t += 24 * 3600;
        out = t;
        return true;
    }

private:
    struct File {
        std::FILE *f = nullptr;
        std::string name;
        uint64_t dataBytes = 0;
        double rate = 0, freq = 0;
        std::time_t headerAt = 0;
    };

    static std::tm localTm(std::time_t t)
    {
        std::tm tm{};
#ifdef _WIN32
        localtime_s(&tm, &t);
#else
        localtime_r(&t, &tm);
#endif
        return tm;
    }
    static std::tm utcTm(std::time_t t)
    {
        std::tm tm{};
#ifdef _WIN32
        gmtime_s(&tm, &t);
#else
        gmtime_r(&t, &tm);
#endif
        return tm;
    }
    static std::string formatLocal(std::time_t t)
    {
        std::tm tm = localTm(t);
        char b[32];
        std::strftime(b, sizeof(b), "%Y-%m-%d %H:%M", &tm);
        return b;
    }

    static void put16(uint8_t *p, uint32_t v) { p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); }
    static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = uint8_t(v >> (8 * i)); }

    static void header(File &w)
    {
        uint8_t h[44];
        const uint32_t rate = uint32_t(std::lround(w.rate));
        std::memcpy(h, "RIFF", 4);
        put32(h + 4, uint32_t(36 + w.dataBytes));
        std::memcpy(h + 8, "WAVEfmt ", 8);
        put32(h + 16, 16);
        put16(h + 20, 1);        // PCM
        put16(h + 22, 2);        // I, Q
        put32(h + 24, rate);
        put32(h + 28, rate * 4); // bytes per second
        put16(h + 32, 4);        // bytes per frame
        put16(h + 34, 16);       // bits
        std::memcpy(h + 36, "data", 4);
        put32(h + 40, uint32_t(w.dataBytes));
        std::fseek(w.f, 0, SEEK_SET);
        std::fwrite(h, 1, sizeof(h), w.f);
        std::fseek(w.f, 0, SEEK_END);
        std::fflush(w.f);
    }

    static void makeDir(const std::string &dir)
    {
        // Each level of the path, so recordings\2026 works too
        for (size_t i = 1; i <= dir.size(); i++) {
            if (i < dir.size() && dir[i] != '/' && dir[i] != '\\') continue;
            const std::string part = dir.substr(0, i);
            if (part.empty() || part.back() == ':') continue;
#ifdef _WIN32
            _mkdir(part.c_str());
#else
            mkdir(part.c_str(), 0755);
#endif
        }
    }

    void closeOne(File &w)
    {
        if (!w.f) return;
        header(w);
        std::fclose(w.f);
        w.f = nullptr;
    }

    bool openOne(File &w, double rate, double freq, const char *prefix)
    {
        if (!_dir.empty()) makeDir(_dir);
        std::tm tm = utcTm(std::time(nullptr));
        char stamp[32];
        std::strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%SZ", &tm);
        char name[96];
        std::snprintf(name, sizeof(name), "%s_%s_%.0fkHz_RF.wav", prefix, stamp, freq / 1e3);
        std::string path = _dir.empty() ? name : _dir + ((_dir.back() == '/' || _dir.back() == '\\') ? "" : "/") + name;
        w.f = std::fopen(path.c_str(), "wb");
        if (!w.f) {
            _error = "cannot write " + path;
            _note = "ERROR: recording: " + _error;
            return false;
        }
        w.name = path;
        w.dataBytes = 0;
        w.rate = rate;
        w.freq = freq;
        w.headerAt = std::time(nullptr);
        header(w);
        _note += (_note.empty() ? "" : "\n") + std::string("recording to ") + path;
        return true;
    }

    bool writeOne(File &w, const float *iq, size_t n, double rate, double freq, const char *prefix)
    {
        if (!iq) {
            closeOne(w);
            w.name.clear();
            return true;
        }
        if (w.f && (std::fabs(w.rate - rate) > 0.5 || std::fabs(w.freq - freq) > 0.5 || w.dataBytes + n * 4 > SPLIT_BYTES)) closeOne(w);
        if (!w.f && !openOne(w, rate, freq, prefix)) return false;
        _buf.resize(n * 2);
        for (size_t i = 0; i < n * 2; i++) {
            long v = std::lround(double(iq[i]) * 32767.0);
            _buf[i] = int16_t(std::min(32767L, std::max(-32768L, v)));
        }
        // Little-endian 16 bit, as the machines this runs on
        if (std::fwrite(_buf.data(), 4, n, w.f) != n) {
            _error = "disk full or not writable: " + w.name;
            _note = "ERROR: recording: " + _error;
            closeOne(w);
            return false;
        }
        w.dataBytes += n * 4;
        _bytes += n * 4;
        // Sizes in the header every few seconds: a crash still leaves a file that plays
        std::time_t now = std::time(nullptr);
        if (now - w.headerAt >= 3) {
            header(w);
            w.headerAt = now;
        }
        return true;
    }

    void stopLocked()
    {
        if (!_on) return;
        _on = false;
        closeFiles();
    }

    void closeFiles()
    {
        for (auto &w : _f) {
            closeOne(w);
        }
    }

    mutable std::mutex _m;
    std::string _dir, _channels = "1", _startText, _error, _note;
    bool _on = false;
    double _minutes = 0, _seconds = 0;
    uint64_t _bytes = 0;
    std::time_t _startAt = 0, _stopAt = 0, _startedAt = 0;
    File _f[2];
    std::vector<int16_t> _buf;
};

} // namespace rsr200
