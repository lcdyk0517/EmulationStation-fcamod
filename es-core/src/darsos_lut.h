#pragma once

#include <cmath>
#include <cstdint>

namespace DarsosColor {

// Percentages are integers even when ES uses a locale with a decimal comma.
struct Curve {
    int gamma[3]; // hundredths, 100 = 1.00
    int kelvin;
    int contrast;
    int black;

    bool valid() const {
        for (int g : gamma)
            if (g < 60 || g > 150)
                return false;
        return kelvin >= 3000 && kelvin <= 9000 &&
            contrast >= 0 && contrast <= 100 && black >= 0 && black <= 100;
    }

    bool neutral() const {
        return gamma[0] == 100 && gamma[1] == 100 && gamma[2] == 100 &&
            kelvin == 6500 && contrast == 50 && black == 50;
    }

    // RK3562 VOP2 white-point gains, normalized to 6500 K. Interpolate
    // the 250 K samples for the 100 K steps in the display settings.
    double gain(int channel) const {
        static const uint16_t white[][3] = {
            {1000,697,440}, {1000,729,505}, {1000,758,563}, {1000,785,616},
            {1000,810,664}, {1000,834,709}, {1000,856,750}, {1000,877,788},
            {1000,897,824}, {1000,916,857}, {1000,935,889}, {1000,952,919},
            {1000,969,947}, {1000,985,974}, {1000,1000,1000}, {969,955,1000},
            {933,934,1000}, {906,919,1000}, {884,906,1000}, {866,896,1000},
            {851,887,1000}, {837,879,1000}, {826,872,1000}, {815,866,1000},
            {806,860,1000}
        };
        const int i = (kelvin - 3000) / 250;
        const int t = (kelvin - 3000) % 250;
        const int a = white[i][channel];
        const int b = t ? white[i + 1][channel] : a;
        return (a * (250 - t) + b * t) / 250000.0;
    }

    // Shape the three channels independently. Keep a non-zero slope even
    // at minimum contrast so the user can always navigate back to Reset.
    void generate(uint16_t *out, int size, int channel) const {
        const double scale = gain(channel) * 65535;
        const double exponent = 100.0 / gamma[channel];
        for (int i = 0; i < size; ++i) {
            double x = static_cast<double>(i) / (size - 1);
            x = (x - 0.5) * (0.5 + contrast / 100.0) + 0.5 + (black - 50) / 250.0;
            x = x < 0 ? 0 : (x > 1 ? 1 : x);
            out[i] = static_cast<uint16_t>(std::pow(x, exponent) * scale + 0.5);
        }
    }
};

} // namespace DarsosColor
