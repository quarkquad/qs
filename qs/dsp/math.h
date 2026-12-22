// Copyright 2024 dublab, et al.
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <juce_audio_basics/juce_audio_basics.h>

namespace qs::dsp {

inline constexpr float root2 = 1.41421356f;

// fastLog2 approximates the base 2 logarithm of a positive number.
inline float fastLog2(float x) {
    std::int32_t bits = 0;
    std::memcpy(&bits, &x, sizeof(bits));

    // Split the number into a power of two and a remainder between sqrt(0.5) and sqrt(2).
    const std::int32_t power = (bits - 0x3f3504f3) >> 23;
    bits -= power * (1 << 23);
    float m = 0.0f;
    std::memcpy(&m, &bits, sizeof(m));

    const float t = (m - 1.0f) / (m + 1.0f);
    const float t2 = t * t;
    const float log2m = t * (2.88539008f + t2 * (0.96179669f + t2 * (0.57707802f + t2 * 0.41219859f)));
    return static_cast<float>(power) + log2m;
}

// fastExp2 approximates 2 to the power of x. Results are limited to the range of 2^-126 to 2^126.
inline float fastExp2(float x) {
    x = x < -126.0f ? -126.0f : x;
    x = x > 126.0f ? 126.0f : x;

    // Split the exponent into the nearest integer and a remainder between -0.5 and 0.5. The offset keeps the number
    // positive, so that the conversion to an integer rounds down.
    const auto biased = static_cast<std::int32_t>(x + 127.5f);
    const float f = x - static_cast<float>(biased - 127);

    const std::int32_t bits = biased * (1 << 23);
    float power = 0.0f;
    std::memcpy(&power, &bits, sizeof(power));

    // This is a 6th order polynomial.
    const float high = 0.00961812911f + f * (0.00133335581f + f * 0.000154035304f);
    const float low = 0.693147181f + f * (0.240226507f + f * (0.0555041087f + f * high));
    return power * (1.0f + f * low);
}

// fastPow approximates powf for a positive base. It has no branches or function calls, so compilers can vectorize loops
// that use it.
inline float fastPow(float base, float exponent) { return fastExp2(exponent * fastLog2(base)); }

inline float safeLog10(float v) { return log10f(v + 1e-12f); }

inline void log10Channels(juce::AudioBuffer<float> &buffer) {
    const int numChannels = buffer.getNumChannels();
    const int numSamples = buffer.getNumSamples();

    for (auto channel = 0; channel < numChannels; ++channel) {
        auto samples = buffer.getWritePointer(channel);

        for (auto i = 0; i < numSamples; ++i) {
            samples[i] = safeLog10(samples[i]);
        }
    }
}

} // namespace qs::dsp
