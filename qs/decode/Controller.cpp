// Copyright 2024 dublab, et al.
// SPDX-License-Identifier: Apache-2.0

#include "Controller.h"

using namespace juce;

namespace qs::decode {

// cornerRatio is the level ratio between the two input signals when all of the sound comes from one corner.
static constexpr float cornerRatio = 1.0f + dsp::root2;
static constexpr float cornerDB = 7.65551f;

// restingPoint is the control coefficient of both signals when their levels are equal.
static constexpr float restingPoint = 1.0f - 0.5f * dsp::root2;

// toCoefficients turns level ratios into control coefficients. They move from 0 to 1 between opposite corners and
// follow the curve that makes the VariableMatrix cancel a sound in the pair of channels opposite of it.
static void toCoefficients(float *ratios, int numSamples) {
    FloatVectorOperations::add(ratios, 1.0f - dsp::root2, numSamples);
    FloatVectorOperations::multiply(ratios, 0.5f, numSamples);
}

Controller::Controller(dsp::EnvelopeTiming timing, float initWidthDB) : env(timing, 2), widthDB(initWidthDB) {}

void Controller::process(AudioBuffer<float> &buffer) {
    const auto numSamples = buffer.getNumSamples();
    auto a = buffer.getWritePointer((int)CtrlChannel::A);
    auto b = buffer.getWritePointer((int)CtrlChannel::B);

    if (widthDB <= 0.0f) {
        FloatVectorOperations::fill(a, restingPoint, numSamples);
        FloatVectorOperations::fill(b, restingPoint, numSamples);
        return;
    }

    // Calculate an envelope that follows the signal.
    env.process(buffer);

    // Scale the difference between the signals (in decibels), so that the width becomes the difference of a corner.
    const auto exponent = cornerDB / widthDB;

    // Calculate the level ratio of A over B. The offset keeps silence at the resting point.
    for (auto i = 0; i < numSamples; ++i) {
        a[i] = dsp::fastPow((a[i] + 1e-12f) / (b[i] + 1e-12f), exponent);
    }
    FloatVectorOperations::clip(a, a, 1.0f / cornerRatio, cornerRatio, numSamples);

    // B moves in the opposite direction, so it uses the inverse.
    for (auto i = 0; i < numSamples; ++i) {
        b[i] = 1.0f / a[i];
    }

    toCoefficients(a, numSamples);
    toCoefficients(b, numSamples);
}

void Controller::prepare(float rate) { env.prepare(rate); }

void Controller::reset() { env.reset(); }

} // namespace qs::decode
