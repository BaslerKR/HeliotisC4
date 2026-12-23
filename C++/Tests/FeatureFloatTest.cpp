#include "Internal/HeliotisFeatureFloat.h"

#include <clocale>
#include <iostream>
#include <limits>
#include <string_view>

int main()
{
    using heliotis::internal::formatFeatureFloat;
    using heliotis::internal::parseFeatureFloat;
    // Set only this test process's locale. The decimal tests still run under
    // C on hosts that do not have any of these optional locale definitions.
    for (const char* locale : {"de_DE.UTF-8", "German_Germany.1252", "fr_FR.UTF-8"}) {
        if (std::setlocale(LC_NUMERIC, locale)) break;
    }
    if (formatFeatureFloat(0.5) != "0.5" || parseFeatureFloat("0.5") != 0.5
        || parseFeatureFloat(" \t\n\r\f\v+1.25e-1") != 0.125 || parseFeatureFloat("-0.5") != -0.5) {
        std::cerr << "Heliotis decimal feature values must not follow LC_NUMERIC.\n";
        return 1;
    }
    for (const double expected : {0.12345678901234567, 1.0000000000000002,
                                   std::numeric_limits<double>::min(),
                                   std::numeric_limits<double>::max()}) {
        if (parseFeatureFloat(formatFeatureFloat(expected)) != expected) {
            std::cerr << "A finite vendor double did not round-trip unchanged.\n";
            return 1;
        }
    }
    for (const double unavailable : {std::numeric_limits<double>::quiet_NaN(),
                                      std::numeric_limits<double>::infinity(),
                                      -std::numeric_limits<double>::infinity()}) {
        if (formatFeatureFloat(unavailable) != "<unavailable>") {
            std::cerr << "A nonfinite feature observation must be unavailable.\n";
            return 1;
        }
    }
    for (const std::string_view invalid : {"", "+", "+-1", "0,5", "0.5x", "0.5 ", "+ 0.5", "\t", "nan", "inf", "1e999"}) {
        if (parseFeatureFloat(invalid)) {
            std::cerr << "Malformed or nonfinite feature value accepted: " << invalid << '\n';
            return 1;
        }
    }
    return 0;
}
