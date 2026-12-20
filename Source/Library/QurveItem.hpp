#pragma once
/**
 * A qurve as a suite library item (docs/LIBRARY_SPEC.md in mtilt-suite, kind
 * `qurve`, format `drawnqurve-qurve`). Plain C++, no JUCE, so it can be tested
 * on its own (Source/Library/QurveItemTest.cpp).
 *
 * Every qurve a musicker makes goes into the library once it settles: drawn,
 * recorded, typed with the keys or brought back from the shelf. Its id comes
 * from its shape, so the same qurve is kept once however often it is made.
 *
 *   payload.values    the 256 values, 0 to 1, left to right
 *   payload.lane      which lane it was made in (0-based) and its qurve slot
 *   payload.settings  that lane's settings when it was made (l<n>_ params,
 *                     by name, as their actual values): what it played
 */
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace qurveitem {

struct Setting
{
    std::string name;   // the parameter's name without "l<n>_", e.g. "ccNumber"
    double value = 0;   // its actual value (not 0..1)
};

/** Rounds a value as it is kept (4 decimals is finer than any MIDI step). */
inline double kept (double v)
{
    if (! std::isfinite (v)) return 0;
    return std::round (v * 10000.0) / 10000.0;
}

/** The shape's id: FNV-1a over the kept values, so two makings of one shape share it. */
inline std::string shapeId (const std::vector<float>& values)
{
    std::uint64_t h = 1469598103934665603ULL;
    for (float v : values)
    {
        const long long k = std::llround (kept (v) * 10000.0);
        for (int b = 0; b < 8; ++b)
        {
            h ^= static_cast<std::uint64_t> ((static_cast<unsigned long long> (k) >> (8 * b)) & 0xff);
            h *= 1099511628211ULL;
        }
    }
    char text[17];
    std::snprintf (text, sizeof text, "%016llx", static_cast<unsigned long long> (h));
    return text;
}

/** The library file name this shape is kept under. */
inline std::string fileName (const std::vector<float>& values)
{
    return "drawnqurve-qurve-" + shapeId (values) + ".json";
}

inline std::string quoted (const std::string& s)
{
    std::string out = "\"";
    for (unsigned char c : s)
    {
        switch (c)
        {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) { char u[7]; std::snprintf (u, sizeof u, "\\u%04x", c); out += u; }
                else out += static_cast<char> (c);
        }
    }
    return out + "\"";
}

inline std::string number (double v)
{
    v = kept (v);
    if (v == std::floor (v) && std::fabs (v) < 1e15)
        return std::to_string (static_cast<long long> (v));
    char text[32];
    std::snprintf (text, sizeof text, "%.4f", v);
    std::string s (text);
    while (! s.empty() && s.back() == '0') s.pop_back();
    if (! s.empty() && s.back() == '.') s.pop_back();
    return s;
}

/** True when the qurve has a shape worth keeping (not empty, all numbers). */
inline bool worthKeeping (const std::vector<float>& values)
{
    if (values.size() < 2) return false;
    for (float v : values) if (! std::isfinite (v)) return false;
    return true;
}

/**
 * The item's JSON. `savedAt` is ISO 8601 (UTC); `when` is how the title shows
 * the time, e.g. "2026-12-20 14:32".
 */
inline std::string itemText (const std::vector<float>& values, int lane, int qurve,
                             const std::vector<Setting>& settings,
                             const std::string& savedAt, const std::string& when,
                             const std::string& version)
{
    const std::string id = "qurve-" + shapeId (values);
    std::string vals;
    for (size_t i = 0; i < values.size(); ++i)
        vals += (i ? "," : "") + number (values[i]);
    std::string set;
    for (size_t i = 0; i < settings.size(); ++i)
        set += (i ? "," : "") + quoted (settings[i].name) + ":" + number (settings[i].value);

    std::string generator = "{\"app\":\"drawnqurve\"";
    if (! version.empty()) generator += ",\"version\":" + quoted (version);
    generator += "}";

    std::string text = "{";
    text += "\"envelope\":\"enkerli-library-item\",\"envelopeVersion\":1";
    text += ",\"id\":" + quoted (id);
    text += ",\"kind\":\"qurve\",\"format\":\"drawnqurve-qurve\",\"formatVersion\":1";
    text += ",\"title\":" + quoted ("Qurve, " + when);
    text += ",\"creator\":\"user\",\"app\":\"drawnqurve\"";
    text += ",\"savedAt\":" + quoted (savedAt);
    text += ",\"provenance\":{\"license\":\"NOASSERTION\",\"generator\":" + generator + "}";
    // Your own making: kept here, never published by the library (LIBRARY_SPEC §9).
    text += ",\"facets\":{\"piece\":\"drawnqurve\",\"points\":" + std::to_string (values.size())
          + ",\"localOnly\":true}";
    text += ",\"tags\":[\"qurve\"]";
    text += ",\"payload\":{\"values\":[" + vals + "]"
          + ",\"lane\":" + std::to_string (lane) + ",\"qurve\":" + std::to_string (qurve)
          + ",\"settings\":{" + set + "}}";
    text += "}";
    return text;
}

} // namespace qurveitem
