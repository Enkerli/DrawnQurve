// The qurve item, on its own: c++ -std=c++17 -I Source Source/Library/QurveItemTest.cpp && ./a.out
#include "QurveItem.hpp"
#include "../SuiteLibrary.hpp"
#include <cstdio>
#include <fstream>
#include <iterator>

static int failures = 0, checks = 0;
static void check (bool ok, const std::string& what)
{
    ++checks;
    if (! ok) { ++failures; std::printf ("FAIL: %s\n", what.c_str()); }
}

int main()
{
    namespace fs = std::filesystem;
    std::vector<float> ramp (256);
    for (int i = 0; i < 256; ++i) ramp[size_t (i)] = float (i) / 255.0f;

    check (qurveitem::worthKeeping (ramp), "a ramp is worth keeping");
    check (! qurveitem::worthKeeping ({}), "an empty qurve isn't");
    check (! qurveitem::worthKeeping ({ 0.1f, NAN }), "a qurve with a gap isn't");

    auto nudged = ramp;
    nudged[10] += 0.00001f; // below what is kept
    check (qurveitem::shapeId (ramp) == qurveitem::shapeId (nudged), "a change smaller than kept is the same shape");
    nudged[10] += 0.01f;
    check (qurveitem::shapeId (ramp) != qurveitem::shapeId (nudged), "a real change is another shape");
    check (qurveitem::fileName (ramp).rfind ("drawnqurve-qurve-", 0) == 0, "file name starts with the format");
    check (enkerli::suitelib::safeFileName (qurveitem::fileName (ramp)), "file name is a safe library name");

    const std::string text = qurveitem::itemText (ramp, 1, 2, { { "ccNumber", 74 }, { "minOutput", 0.25 } },
                                                  "2026-12-20T14:32:00Z", "2026-12-20 14:32", "1.0.0");
    check (text.find ("\"kind\":\"qurve\"") != std::string::npos, "kind qurve");
    check (text.find ("\"format\":\"drawnqurve-qurve\"") != std::string::npos, "format");
    check (text.find ("\"localOnly\":true") != std::string::npos, "kept local");
    check (text.find ("\"settings\":{\"ccNumber\":74,\"minOutput\":0.25}") != std::string::npos, "settings by name");
    check (text.find ("\"values\":[0,0.0039,") != std::string::npos, "values kept to 4 decimals");
    check (text.find ("\"lane\":1,\"qurve\":2") != std::string::npos, "where it was made");
    check (text.find ("\"title\":\"Qurve, 2026-12-20 14:32\"") != std::string::npos, "title");
    check (qurveitem::quoted ("a\"b\\c\n") == "\"a\\\"b\\\\c\\n\"", "strings are escaped");

    // Into a library: once, however often it is made.
    const fs::path lib = fs::temp_directory_path() / "qurve-item-test";
    fs::remove_all (lib);
    enkerli::suitelib::setLibraryDir (lib);
    std::string why;
    check (enkerli::suitelib::writeNewItem (qurveitem::fileName (ramp), text, why), "kept: " + why);
    check (! enkerli::suitelib::writeNewItem (qurveitem::fileName (ramp), text, why), "the same shape isn't kept twice");
    check (fs::exists (lib / "items" / qurveitem::fileName (ramp)), "it is in items/");
    std::ifstream in (lib / "items" / qurveitem::fileName (ramp));
    const std::string back ((std::istreambuf_iterator<char> (in)), std::istreambuf_iterator<char>());
    check (back == text, "read back as written");
    fs::remove_all (lib);

    std::printf ("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
