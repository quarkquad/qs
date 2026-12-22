// Copyright 2024 dublab, et al.
// SPDX-License-Identifier: Apache-2.0

#include "Controller.h"

using namespace juce;

namespace qs::decode {

// cornerRatio is the level ratio between the two input signals when all of the sound comes from one corner.
static constexpr float cornerRatio = 1.0f + dsp::root2;
static constexpr float cornerDB = 7.65551f;

// coefficient calculates a control coefficient from a level ratio. It moves from 0 to 1 between opposite corners and
// follows the curve that makes the VariableMatrix cancel a sound in the pair of channels opposite of it.
static float coefficient(float ratio) { return 0.5f * (1.0f + ratio - dsp::root2); }

Controller::Controller(dsp::EnvelopeTiming timing, float initWidthDB) : env(timing, 2), widthDB(initWidthDB) {}

void Controller::process(AudioBuffer<float> &buffer) {
    const auto numSamples = buffer.getNumSamples();
    auto a = buffer.getWritePointer((int)CtrlChannel::A);
    auto b = buffer.getWritePointer((int)CtrlChannel::B);

    if (widthDB <= 0.0f) {
        FloatVectorOperations::fill(a, coefficient(1.0f), numSamples);
        FloatVectorOperations::fill(b, coefficient(1.0f), numSamples);
        return;
    }

    // Calculate an envelope that follows the signal.
    env.process(buffer);

    // Scale the difference between the signals (in decibels), so that the width becomes the difference of a corner.
    const auto exponent = cornerDB / widthDB;

    for (auto i = 0; i < numSamples; ++i) {
        // The offset keeps silence at the resting point.
        const auto ratio = powf((a[i] + 1e-12f) / (b[i] + 1e-12f), exponent);
        const auto limited = jlimit(1.0f / cornerRatio, cornerRatio, ratio);
        a[i] = coefficient(limited);
        b[i] = coefficient(1.0f / limited);
    }
}

void Controller::prepare(float rate) { env.prepare(rate); }

void Controller::reset() { env.reset(); }

} // namespace qs::decode
