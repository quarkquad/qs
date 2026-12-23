// Copyright 2024 dublab, et al.
// SPDX-License-Identifier: Apache-2.0

#include "VariableMatrix.h"

namespace qs::decode {

VariableMatrix::VariableMatrix(dsp::EnvelopeTiming timing, float lrWidthDB, float fbWidthDB)
    : ctrlLR(timing, lrWidthDB), ctrlFB(timing, fbWidthDB) {
    bufferLR.setSize(2, 256);
    bufferFB.setSize(2, 256);
    bufferLR.clear();
    bufferFB.clear();
}

void VariableMatrix::prepare(float rate, int samplesPerBlock) {
    // Control Buffers
    const auto maxSamples = jmax(1, samplesPerBlock);
    bufferLR.setSize(2, maxSamples);
    bufferLR.clear();
    bufferFB.setSize(2, maxSamples);
    bufferFB.clear();

    ctrlLR.prepare(rate);
    ctrlFB.prepare(rate);
}

void VariableMatrix::reset() {
    // Control Buffers
    bufferLR.clear();
    bufferFB.clear();
    ctrlLR.reset();
    ctrlFB.reset();
}

void VariableMatrix::process(AudioBuffer<float> &buffer) {
    const auto numSamples = buffer.getNumSamples();
    const auto maxSamples = bufferLR.getNumSamples();

    // Decode in pieces that fit the control buffers, because hosts may send more samples than they prepared us for.
    for (auto start = 0; start < numSamples; start += maxSamples) {
        AudioBuffer<float> block(buffer.getArrayOfWritePointers(), buffer.getNumChannels(), start,
                                 jmin(maxSamples, numSamples - start));
        processBlock(block);
    }
}

void VariableMatrix::processBlock(AudioBuffer<float> &buffer) {
    const auto numSamples = buffer.getNumSamples();

    const auto chanLF = (int)Channel::LF;
    const auto chanRF = (int)Channel::RF;
    const auto chanLB = (int)Channel::LB;
    const auto chanRB = (int)Channel::RB;
    const auto ctrlChanA = (int)CtrlChannel::A;
    const auto ctrlChanB = (int)CtrlChannel::B;

    // Limit the control buffers to the samples in this block. Anything beyond that is left over from earlier blocks and
    // must not reach the controllers' envelopes.
    AudioBuffer<float> controlLR(bufferLR.getArrayOfWritePointers(), bufferLR.getNumChannels(), numSamples);
    AudioBuffer<float> controlFB(bufferFB.getArrayOfWritePointers(), bufferFB.getNumChannels(), numSamples);

    // Calculate left/right control coefficients.
    // Input A = L
    // Input B = R
    controlLR.copyFrom(ctrlChanA, 0, buffer, chanLF, 0, numSamples);
    controlLR.copyFrom(ctrlChanB, 0, buffer, chanRF, 0, numSamples);
    ctrlLR.process(controlLR);

    // Calculate front/back control coefficients.
    // Input A = L + R
    // Input B = L - R
    controlFB.copyFrom(ctrlChanA, 0, buffer, chanLF, 0, numSamples);
    controlFB.addFrom(ctrlChanA, 0, buffer, chanRF, 0, numSamples);
    controlFB.copyFrom(ctrlChanB, 0, buffer, chanLF, 0, numSamples);
    controlFB.addFrom(ctrlChanB, 0, buffer, chanRF, 0, numSamples, -1.0);
    ctrlFB.process(controlFB);

    // Scale control coefficients to sqrt(2).
    controlLR.applyGain(dsp::root2);
    controlFB.applyGain(dsp::root2);

    // Decoding
    auto leftFront = buffer.getWritePointer(chanLF);
    auto rightFront = buffer.getWritePointer(chanRF);
    auto leftBack = buffer.getWritePointer(chanLB);
    auto rightBack = buffer.getWritePointer(chanRB);

    // Control coefficient buffers. These will be populated by the controller
    // logic of ctrlLR and ctrlFB.
    auto ctrlLeft = controlLR.getReadPointer(ctrlChanA);
    auto ctrlRight = controlLR.getReadPointer(ctrlChanB);
    auto ctrlFront = controlFB.getReadPointer(ctrlChanA);
    auto ctrlBack = controlFB.getReadPointer(ctrlChanB);

    for (auto i = 0; i < numSamples; ++i) {
        auto lf = leftFront[i];
        auto rf = rightFront[i];
        auto lb = leftBack[i];
        auto rb = rightBack[i];
        auto cf = ctrlFront[i];
        auto cb = ctrlBack[i];
        auto cl = ctrlLeft[i];
        auto cr = ctrlRight[i];

        // QS Vario Matrix
        leftFront[i] = ((1 + cf) * (lf - rf)) + ((1 + cl) * dsp::root2 * rf);
        rightFront[i] = (-(1 + cf) * (lf - rf)) + ((1 + cr) * dsp::root2 * lf);
        leftBack[i] = ((1 + cb) * (lb + rb)) - ((1 + cl) * dsp::root2 * rb);

        // The encoder shifts back left by +90 degrees and back right by -90 degrees, but both arrive here shifted by
        // -90 degrees. Subtracting back right the other way around from back left gives it the same polarity as the
        // other corners.
        //
        // QS worksheet, Wendy Carlos, 1973
        // https://www.wendycarlos.com/surround/qschart.jpg
        //
        // AES preprint 904, Part II, Fig. VIII, Nishimaki and Hirano, 1972
        rightBack[i] = ((1 + cr) * dsp::root2 * lb) - ((1 + cb) * (lb + rb));
    }
}

} // namespace qs::decode
