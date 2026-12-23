// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables)

#include <algorithm>
#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <complex>
#include <juce_dsp/juce_dsp.h>
#include <qs/qs.h>

using namespace juce;

const float epsilon = 0.0001f;
const float sampleRate = 44100.0f;

const auto fftOrder = 12;
const auto fftSize = 1 << fftOrder;

static Catch::Approx approx(float value) { return Catch::Approx(value).margin(epsilon); }

static std::vector<float>::size_type vecst_f(int i) { return static_cast<std::vector<float>::size_type>(i); }

static void sine(float *out, float frequency, int samples) {
    float deltaTime = 1.0f / sampleRate;
    float time = 0.0f;
    for (auto i = 0; i < samples; ++i) {
        out[i] = sinf(2.0f * float(M_PI) * frequency * time);
        time += deltaTime;
    }
}

using Phasor = std::complex<double>;

// phasorOf measures the level and phase of a tone by comparing it to a complex sinusoid of the same frequency.
static Phasor phasorOf(const float *samples, double frequency, double rate, int start, int end) {
    Phasor sum;
    for (auto i = start; i < end; ++i) {
        const auto angle = 2.0 * M_PI * frequency * i / rate;
        sum += double(samples[i]) * std::polar(1.0, -angle);
    }
    return sum * 2.0 / double(end - start);
}

TEST_CASE("hilbert: prepare sample rates") {
    qs::dsp::HilbertTransform t;

    t.prepare(11025.0f);
    t.prepare(22050.0f);
    t.prepare(44100.0f);
    t.prepare(48000.0f);
    t.prepare(96000.0f);
    t.prepare(192000.0f);
}

TEST_CASE("constants: encoder channels") {
    REQUIRE((int)qs::encode::Channel::LF == 0);
    REQUIRE((int)qs::encode::Channel::RF == 1);
    REQUIRE((int)qs::encode::Channel::LB == 2);
    REQUIRE((int)qs::encode::Channel::RB == 3);
}

TEST_CASE("constants: decoder channels") {
    REQUIRE((int)qs::decode::Channel::LF == 0);
    REQUIRE((int)qs::decode::Channel::RF == 1);
    REQUIRE((int)qs::decode::Channel::LB == 2);
    REQUIRE((int)qs::decode::Channel::RB == 3);
}

TEST_CASE("constants: controller channels") {
    REQUIRE((int)qs::decode::CtrlChannel::A == 0);
    REQUIRE((int)qs::decode::CtrlChannel::B == 1);
}

TEST_CASE("envelope: timing") {
    const int n = 50;
    AudioBuffer<float> buffer = AudioBuffer<float>(4, n);
    auto env = qs::dsp::Envelope({1.0f, 1.0f}, 1);

    auto b = buffer.getWritePointer(0);
    FloatVectorOperations::fill(b, 1.0f, n);

    env.prepare(sampleRate);
    env.process(buffer);

    REQUIRE(b[n - 1] == approx(0.9973f));
}

TEST_CASE("envelope: resting state") {
    const int n = 44100;
    AudioBuffer<float> buffer = AudioBuffer<float>(1, n);

    auto ch = buffer.getWritePointer(0);
    sine(ch, 100.0f, n);

    auto env = qs::dsp::Envelope({10.0f, 10.0f}, 1);
    env.prepare(sampleRate);
    env.process(buffer);

    REQUIRE(ch[n / 2] == approx(0.65409f));
}

TEST_CASE("envelope: attack and release follow the sample rate") {
    for (auto rate : {44100.0f, 48000.0f, 96000.0f}) {
        const auto samplesAt = [&](float ms) { return int(std::lround(ms * rate / 1000.0f)); };

        // A step up that lasts long enough to settle, followed by silence.
        const auto stepEnd = samplesAt(200.0f);
        auto buffer = AudioBuffer<float>(1, samplesAt(220.0f));
        buffer.clear();
        FloatVectorOperations::fill(buffer.getWritePointer(0), 1.0f, stepEnd);

        qs::dsp::Envelope env({10.0f, 40.0f}, 1);
        env.prepare(rate);
        env.process(buffer);

        // The mean square covers 99% of the distance in the time given, so it covers 90% of it in half the time.
        INFO("sample rate " << rate);
        CHECK(buffer.getSample(0, samplesAt(5.0f) - 1) == Catch::Approx(std::sqrt(0.9f)).margin(0.002f));
        CHECK(buffer.getSample(0, stepEnd + samplesAt(20.0f) - 1) == Catch::Approx(std::sqrt(0.1f)).margin(0.002f));
    }
}

TEST_CASE("math: fastPow follows pow") {
    // Every ratio the controller can see, for widths of 1dB to 24dB.
    double worst = 0.0;
    for (auto exponent : {7.66f, 2.0f, 1.0f, 0.77f, 0.32f}) {
        for (auto dB = -240.0f; dB <= 240.0f; dB += 0.01f) {
            const auto ratio = powf(10.0f, dB / 20.0f);
            const auto expected = std::pow(static_cast<double>(ratio), static_cast<double>(exponent));

            // The controller clamps everything outside of this range.
            if (expected < 0.25 || expected > 4.0) {
                continue;
            }
            const auto actual = static_cast<double>(qs::dsp::fastPow(ratio, exponent));
            worst = std::max(worst, std::abs(actual / expected - 1.0));
        }
    }
    CHECK(worst < 1e-6);

    CHECK(qs::dsp::fastPow(1.0f, 1.0f) == 1.0f);
    CHECK(qs::dsp::fastPow(1.0f, 1000.0f) == 1.0f);
}

TEST_CASE("math: fastPow stays finite outside of its range") {
    for (auto exponent : {10.0f, 1000.0f, 1e9f}) {
        const auto large = qs::dsp::fastPow(1e12f, exponent);
        CHECK(std::isfinite(large));
        CHECK(large > 1e30f);

        const auto small = qs::dsp::fastPow(1e-12f, exponent);
        CHECK(small > 0.0f);
        CHECK(small < 1e-30f);
    }
}

TEST_CASE("controller: a = b") {
    const int n = 2048;
    AudioBuffer<float> buffer = AudioBuffer<float>(2, n);

    buffer.clear();

    auto a = buffer.getWritePointer(0);
    auto b = buffer.getWritePointer(1);
    FloatVectorOperations::fill(a, Decibels::decibelsToGain(-3.0f), n);
    FloatVectorOperations::fill(b, Decibels::decibelsToGain(-3.0f), n);

    qs::decode::Controller ctrl({1.0f, 1.0f}, 12.0f);
    ctrl.prepare(sampleRate);
    ctrl.process(buffer);

    CHECK(a[n - 1] == approx(0.2929f));
    CHECK(b[n - 1] == approx(0.2929f));
}

TEST_CASE("controller: a > b") {
    const int n = 2048;
    AudioBuffer<float> buffer = AudioBuffer<float>(2, n);

    auto a = buffer.getWritePointer(0);
    auto b = buffer.getWritePointer(1);
    FloatVectorOperations::fill(a, Decibels::decibelsToGain(-3.0f), n);
    FloatVectorOperations::fill(b, Decibels::decibelsToGain(-6.0f), n);

    qs::decode::Controller ctrl({1.0f, 1.0f}, 12.0f);
    ctrl.prepare(sampleRate);
    ctrl.process(buffer);

    CHECK(a[n - 1] == approx(0.4161f));
    CHECK(b[n - 1] == approx(0.1940f));
}

TEST_CASE("controller: a < b") {
    const int n = 2048;
    AudioBuffer<float> buffer = AudioBuffer<float>(2, n);

    auto a = buffer.getWritePointer(0);
    auto b = buffer.getWritePointer(1);
    FloatVectorOperations::fill(a, Decibels::decibelsToGain(-6.0f), n);
    FloatVectorOperations::fill(b, Decibels::decibelsToGain(-3.0f), n);

    qs::decode::Controller ctrl({1.0f, 1.0f}, 12.0f);
    ctrl.prepare(sampleRate);
    ctrl.process(buffer);

    CHECK(a[n - 1] == approx(0.1940f));
    CHECK(b[n - 1] == approx(0.4161f));
}

TEST_CASE("controller: a < b (max)") {
    const int n = 2048;
    AudioBuffer<float> buffer = AudioBuffer<float>(2, n);

    auto a = buffer.getWritePointer(0);
    auto b = buffer.getWritePointer(1);
    FloatVectorOperations::fill(a, Decibels::decibelsToGain(-12.0f), n);
    FloatVectorOperations::fill(b, 1.0f, n);

    qs::decode::Controller ctrl({1.0f, 1.0f}, 12.0f);
    ctrl.prepare(sampleRate);
    ctrl.process(buffer);

    // Dealing with epsilon around zero is an issue so just round it.
    float roundedA = fabs((a[n - 1] * 1000.0f) / 1000.0f);
    CHECK(roundedA == approx(0.0f));
    CHECK(b[n - 1] == approx(1.0f));
}

TEST_CASE("controller: a > b (max)") {
    const int n = 2048;
    AudioBuffer<float> buffer = AudioBuffer<float>(2, n);

    auto a = buffer.getWritePointer(0);
    auto b = buffer.getWritePointer(1);
    FloatVectorOperations::fill(a, 1.0f, n);
    FloatVectorOperations::fill(b, Decibels::decibelsToGain(-12.0f), n);

    qs::decode::Controller ctrl({1.0f, 1.0f}, 12.0f);
    ctrl.prepare(sampleRate);
    ctrl.process(buffer);

    CHECK(a[n - 1] == approx(1.0f));
    CHECK(b[n - 1] == approx(0.0f));
}

TEST_CASE("controller: differences beyond the width are clamped") {
    const int n = 2048;
    AudioBuffer<float> buffer = AudioBuffer<float>(2, n);

    auto a = buffer.getWritePointer(0);
    auto b = buffer.getWritePointer(1);
    FloatVectorOperations::fill(a, 1.0f, n);
    FloatVectorOperations::fill(b, Decibels::decibelsToGain(-40.0f), n);

    qs::decode::Controller ctrl({1.0f, 1.0f}, 12.0f);
    ctrl.prepare(sampleRate);
    ctrl.process(buffer);

    CHECK(a[n - 1] == approx(1.0f));
    CHECK(b[n - 1] == approx(0.0f));
}

TEST_CASE("encoder: smoke") {
    const int n = 2048;
    AudioBuffer<float> buffer = AudioBuffer<float>(4, n);

    auto a = buffer.getWritePointer(0);
    auto b = buffer.getWritePointer(1);
    auto c = buffer.getWritePointer(2);
    auto d = buffer.getWritePointer(3);
    FloatVectorOperations::fill(a, 1.0f, n);
    FloatVectorOperations::fill(b, Decibels::decibelsToGain(-10.0f), n);
    FloatVectorOperations::fill(c, 1.0f, n);
    FloatVectorOperations::fill(d, Decibels::decibelsToGain(-10.0f), n);

    qs::encode::Encoder encoder;
    encoder.prepare(sampleRate, n);
    encoder.process(buffer);

    auto l = buffer.getReadPointer(0);
    CHECK(l[n - 1] != approx(0.0f));

    auto r = buffer.getReadPointer(1);
    CHECK(r[n - 1] != approx(0.0f));
}

TEST_CASE("decoder: static smoke") {
    const int n = 2048;
    AudioBuffer<float> buffer = AudioBuffer<float>(4, n);

    auto a = buffer.getWritePointer(0);
    auto b = buffer.getWritePointer(1);
    FloatVectorOperations::fill(a, 1.0f, n);
    FloatVectorOperations::fill(b, Decibels::decibelsToGain(-10.0f), n);

    // Empty spec is a decoder without controller action (static).
    qs::decode::Decoder decoder(qs::decode::Decoder::Spec{});
    decoder.prepare(sampleRate, n);
    decoder.process(buffer);

    auto o = buffer.getReadPointer(0);
    CHECK(o[n - 1] != approx(0.0f));
}

TEST_CASE("decoder: dualband smoke") {
    const int n = 2048;
    AudioBuffer<float> buffer = AudioBuffer<float>(4, n);

    // ; script/coefficients/generate --stops 2000 --order 1
    // 2000.0 [[0.11633650601051981, 0.11633650601051981, 0.0, 1.0, -0.7673269879789604, 0.0]]
    // 2000.0 [[0.8836634939894802, -0.8836634939894802, 0.0, 1.0, -0.7673269879789604, 0.0]]

    qs::decode::BandSpec low = {
        100.0f,
        100.0f,
        12.0f,
        12.0f,
        Decibels::decibelsToGain(0.0f),
        qs::decode::FilterCoefficients(0.11633650601051981, 0.11633650601051981, 0.0, 1.0, -0.7673269879789604, 0.0),
    };

    qs::decode::BandSpec high = {
        10.0f,
        10.0f,
        12.0f,
        12.0f,
        Decibels::decibelsToGain(0.0f),
        qs::decode::FilterCoefficients(0.8836634939894802, -0.8836634939894802, 0.0, 1.0, -0.7673269879789604, 0.0),
    };

    auto a = buffer.getWritePointer(0);
    auto b = buffer.getWritePointer(1);
    FloatVectorOperations::fill(a, 1.0f, n);
    FloatVectorOperations::fill(b, Decibels::decibelsToGain(-10.0f), n);

    qs::decode::MultiBandDecoder decoder({
        std::vector<qs::decode::BandSpec>({
            low,
            high,
        }),
    });
    decoder.prepare(sampleRate, n);
    decoder.process(buffer);

    auto o = buffer.getReadPointer(0);
    CHECK(o[n - 1] != approx(0.0f));
}

// panned fills the first two channels with a tone that jumps between front left and front right. The movement keeps the
// decoder's controllers busy, so any state corrupted between blocks shows up in the output.
static AudioBuffer<float> panned(int samples) {
    auto buffer = AudioBuffer<float>(4, samples);
    buffer.clear();

    std::vector<float> tone(vecst_f(samples));
    sine(tone.data(), 1000.0f, samples);

    for (auto i = 0; i < samples; ++i) {
        const auto major = tone[vecst_f(i)];
        const auto minor = major * qs::encode::coeff;
        const auto left = (i / 1500) % 2 == 0;
        buffer.setSample(0, i, left ? major : minor);
        buffer.setSample(1, i, left ? minor : major);
    }
    return buffer;
}

// decodeInBlocks decodes the panned signal by feeding it to the decoder one block at a time.
template <typename Decoder>
static AudioBuffer<float> decodeInBlocks(Decoder &decoder, int samples, int preparedSize, int blockSize) {
    auto buffer = panned(samples);
    decoder.prepare(sampleRate, preparedSize);

    for (auto start = 0; start < samples; start += blockSize) {
        AudioBuffer<float> block(buffer.getArrayOfWritePointers(), buffer.getNumChannels(), start,
                                 jmin(blockSize, samples - start));
        decoder.process(block);
    }
    return buffer;
}

static float maxDifference(const AudioBuffer<float> &a, const AudioBuffer<float> &b) {
    auto difference = 0.0f;
    for (auto channel = 0; channel < a.getNumChannels(); ++channel) {
        for (auto i = 0; i < a.getNumSamples(); ++i) {
            difference = jmax(difference, std::abs(a.getSample(channel, i) - b.getSample(channel, i)));
        }
    }
    return difference;
}

// Hosts are free to send blocks that are shorter or longer than the size they prepared us for.
static const std::vector<int> blockSizes = {1, 64, 500, 511, 512, 513, 1024, 1300, 6000};

TEST_CASE("decoder: output is independent of block size") {
    const int n = 6000;
    const auto spec = qs::decode::Decoder::Spec{{20.0f, 20.0f}, 10.0f, 10.0f};

    qs::decode::Decoder reference(spec);
    const auto expected = decodeInBlocks(reference, n, n, n);
    REQUIRE(expected.getMagnitude(0, n) > 0.5f);

    for (auto blockSize : blockSizes) {
        qs::decode::Decoder decoder(spec);
        const auto actual = decodeInBlocks(decoder, n, 512, blockSize);

        INFO("block size " << blockSize);
        CHECK(maxDifference(actual, expected) < epsilon);
    }
}

// dualBand splits at 1kHz.
//
// script/coefficients/generate --stops 1000
static std::vector<qs::decode::BandSpec> dualBand(float widthDB) {
    return {
        {20.0f,
         20.0f,
         widthDB,
         widthDB,
         1.0f,
         {0.061511768503621556, 0.061511768503621556, 0.0, 1.0, -0.8769764629927568, 0.0}},
        {20.0f,
         20.0f,
         widthDB,
         widthDB,
         1.0f,
         {0.9384882314963784, -0.9384882314963784, 0.0, 1.0, -0.8769764629927568, 0.0}},
    };
}

TEST_CASE("decoder: multiband output is independent of block size") {
    const int n = 6000;
    const auto specs = dualBand(10.0f);

    qs::decode::MultiBandDecoder reference(specs);
    const auto expected = decodeInBlocks(reference, n, n, n);
    REQUIRE(expected.getMagnitude(0, n) > 0.5f);

    for (auto blockSize : blockSizes) {
        qs::decode::MultiBandDecoder decoder(specs);
        const auto actual = decodeInBlocks(decoder, n, 512, blockSize);

        INFO("block size " << blockSize);
        CHECK(maxDifference(actual, expected) < epsilon);
    }
}

TEST_CASE("decoder: prepare clears state from earlier use") {
    const int n = 6000;

    // decodeInBlocks prepares the decoder each time, so decoding the same signal twice should give the same output.
    qs::decode::Decoder decoder(qs::decode::Decoder::Spec{{100.0f, 100.0f}, 10.0f, 10.0f});
    const auto first = decodeInBlocks(decoder, n, 512, 512);
    const auto second = decodeInBlocks(decoder, n, 512, 512);
    CHECK(maxDifference(first, second) < epsilon);

    qs::decode::MultiBandDecoder multiBand({{100.0f, 100.0f, 10.0f, 10.0f, 1.0f, qs::decode::FilterCoefficients()}});
    const auto multiBandFirst = decodeInBlocks(multiBand, n, 512, 512);
    const auto multiBandSecond = decodeInBlocks(multiBand, n, 512, 512);
    CHECK(maxDifference(multiBandFirst, multiBandSecond) < epsilon);
}

TEST_CASE("decoder: prepared with an empty block size") {
    const int n = 256;
    const auto spec = qs::decode::Decoder::Spec{{20.0f, 20.0f}, 10.0f, 10.0f};

    qs::decode::Decoder reference(spec);
    const auto expected = decodeInBlocks(reference, n, n, n);

    qs::decode::Decoder decoder(spec);
    const auto actual = decodeInBlocks(decoder, n, 0, n);
    CHECK(maxDifference(actual, expected) < epsilon);
}

// Totals are the left and right total levels and phases of a QS signal.
struct Totals {
    Phasor left, right;
};

using Quad = std::array<Phasor, 4>;

static const Phasor j = {0.0, 1.0};
static const auto leak = std::sqrt(2.0) - 1.0;

// addTone adds a tone to the first two channels.
static void addTone(AudioBuffer<float> &buffer, Totals totals, double frequency, double rate) {
    for (auto i = 0; i < buffer.getNumSamples(); ++i) {
        const auto carrier = std::polar(1.0, 2.0 * M_PI * frequency * i / rate);
        buffer.addSample(0, i, float(std::real(totals.left * carrier)));
        buffer.addSample(1, i, float(std::real(totals.right * carrier)));
    }
}

// measure returns the level and phase of a tone in each output channel. It skips the first half of the buffer so the
// filters and envelopes have time to settle. The all-pass filters delay every output by the same frequency-dependent
// phase, so that's removed. A sound passes through them once in the decoder and once in the encoder.
static Quad measure(const AudioBuffer<float> &buffer, double frequency, double rate, int passes = 1) {
    const auto n = buffer.getNumSamples();

    auto delayed = AudioBuffer<float>(4, n);
    delayed.clear();
    addTone(delayed, {1.0, 0.0}, frequency, rate);
    qs::dsp::HilbertTransform ht;
    ht.prepare(float(rate));
    ht.process(delayed, 0, 1, 0);
    const auto reference = std::pow(phasorOf(delayed.getReadPointer(0), frequency, rate, n / 2, n), passes);

    Quad out;
    for (auto channel = 0; channel < 4; ++channel) {
        out[size_t(channel)] = phasorOf(buffer.getReadPointer(channel), frequency, rate, n / 2, n) / reference;
    }
    return out;
}

// decodeTone decodes half a second of a tone.
template <typename Decoder>
static Quad decodeTone(Decoder &&decoder, Totals totals, double frequency = 1000.0, double rate = 48000.0) {
    auto buffer = AudioBuffer<float>(4, int(rate / 2.0));
    buffer.clear();
    addTone(buffer, totals, frequency, rate);
    decoder.prepare(float(rate), 512);
    decoder.process(buffer);
    return measure(buffer, frequency, rate);
}

static qs::decode::Decoder singleBand(float lrWidthDB, float fbWidthDB) {
    return qs::decode::Decoder({{20.0f, 20.0f}, lrWidthDB, fbWidthDB});
}

static void checkQuad(const Quad &actual, const Quad &expected, double margin = 0.01) {
    for (size_t channel = 0; channel < 4; ++channel) {
        INFO("channel " << channel << ": " << actual[channel] << " should be " << expected[channel]);
        CHECK(std::abs(actual[channel] - expected[channel]) < margin);
    }
}

// The totals come from the QS encoding matrix instead of our encoder, so a mistake in the encoder can't hide a matching
// one in the decoder.
static const Totals frontLeft = {1.0, leak};
static const Totals frontRight = {leak, 1.0};
static const Totals backLeft = {j, -j * leak};
static const Totals backRight = {j * leak, -j};
static const Totals frontCenter = {1.0 + leak, 1.0 + leak};
static const Totals backCenter = {j * (1.0 + leak), -j * (1.0 + leak)};
static const Totals leftCenter = {1.0 + j, leak * (1.0 - j)};

TEST_CASE("decoder: static output matches the QS decoding matrix") {
    // Without steering the decoder is linear, so each total gives us one column of the matrix. The published matrix is
    // normalized differently.
    const auto scale = std::sqrt(2.0);
    const auto major = scale;
    const auto cross = scale * leak;

    INFO("left total");
    checkQuad(decodeTone(singleBand(0.0f, 0.0f), {1.0, 0.0}), {major, cross, -j * major, -j * cross});
    INFO("right total");
    checkQuad(decodeTone(singleBand(0.0f, 0.0f), {0.0, 1.0}), {cross, major, j * cross, j * major});
}

// cornerWidthDB is the difference between the inputs of both controllers when all of the sound comes from one corner.
static const auto cornerWidthDB = 7.66f;

TEST_CASE("decoder: steers toward the dominant direction") {
    struct Case {
        const char *name;
        Totals totals;
        Quad expected;
    };

    // A corner has a 7.66dB difference between the inputs of both controllers. With a width of the same size steering
    // reaches its limits there, which leaves the sound in one channel. Center sounds only reach the limit of one
    // controller and the other one rests, which leaves the sound in one pair of channels.
    const auto corner = 2.0 * std::sqrt(2.0);
    const std::vector<Case> cases = {
        {"front left", frontLeft, {corner, 0.0, 0.0, 0.0}},
        {"front right", frontRight, {0.0, corner, 0.0, 0.0}},
        {"back left", backLeft, {0.0, 0.0, corner, 0.0}},
        {"back right", backRight, {0.0, 0.0, 0.0, corner}},
        {"front center", frontCenter, {corner, corner, 0.0, 0.0}},
        {"back center", backCenter, {0.0, 0.0, corner, corner}},
        {"left center", leftCenter, {2.242 + 0.586 * j, 0.586 - 0.586 * j, 2.242 - 0.586 * j, 0.586 + 0.586 * j}},
    };

    for (const auto &c : cases) {
        INFO(c.name);
        checkQuad(decodeTone(singleBand(cornerWidthDB, cornerWidthDB), c.totals), c.expected, 0.02);
    }
}

TEST_CASE("controller: coefficients match the patent at each direction") {
    // US patent 3,825,684 lists the control values for these directions. It measures them from 0 to 2 + sqrt(2) and
    // rests at 1, so ours are scaled to match. Balanced sound is two unrelated tones of the same level.
    struct Case {
        const char *name;
        Totals totals;
        std::array<double, 4> expected; // left, right, front, back
    };

    const auto full = 2.0 + std::sqrt(2.0);
    const std::vector<Case> cases = {
        {"front left", frontLeft, {full, 0.0, full, 0.0}},
        {"front right", frontRight, {0.0, full, full, 0.0}},
        {"back left", backLeft, {full, 0.0, 0.0, full}},
        {"front center", frontCenter, {1.0, 1.0, full, 0.0}},
        {"back center", backCenter, {1.0, 1.0, 0.0, full}},
        {"left center", leftCenter, {full, 0.0, 1.0, 1.0}},
        {"right center", {leak * (1.0 + j), 1.0 - j}, {0.0, full, 1.0, 1.0}},
        {"balanced", {0.0, 0.0}, {1.0, 1.0, 1.0, 1.0}},
    };

    const auto rate = 48000.0;
    const auto n = int(rate / 2.0);

    // settled returns the average of a coefficient after the envelopes have settled.
    const auto settled = [&](const AudioBuffer<float> &buffer, int channel) {
        auto sum = 0.0;
        for (auto i = n / 2; i < n; ++i) {
            sum += double(buffer.getSample(channel, i));
        }
        return full * sum / (n - n / 2);
    };

    for (const auto &c : cases) {
        auto lr = AudioBuffer<float>(2, n);
        lr.clear();
        addTone(lr, c.totals, 1000.0, rate);
        if (std::string(c.name) == "balanced") {
            addTone(lr, {1.0, 0.0}, 1000.0, rate);
            addTone(lr, {0.0, 1.0}, 3700.0, rate);
        }

        auto fb = AudioBuffer<float>(2, n);
        for (auto i = 0; i < n; ++i) {
            fb.setSample(0, i, lr.getSample(0, i) + lr.getSample(1, i));
            fb.setSample(1, i, lr.getSample(0, i) - lr.getSample(1, i));
        }

        for (auto *buffer : {&lr, &fb}) {
            qs::decode::Controller controller({20.0f, 20.0f}, cornerWidthDB);
            controller.prepare(float(rate));
            controller.process(*buffer);
        }

        const std::array<double, 4> actual = {settled(lr, 0), settled(lr, 1), settled(fb, 0), settled(fb, 1)};
        for (size_t i = 0; i < actual.size(); ++i) {
            INFO(c.name << ", coefficient " << i << ": " << actual[i] << " should be " << c.expected[i]);
            CHECK(std::abs(actual[i] - c.expected[i]) < 0.05);
        }
    }
}

TEST_CASE("decoder: two equal sounds keep the separation Sansui published") {
    // Itoh and Takahashi (AES preprint 904, 1972) give a theoretical separation of 11.8dB for sounds of the same level
    // in front left and back left. Unrelated frequencies let us tell the sounds apart.
    const auto rate = 48000.0;
    auto buffer = AudioBuffer<float>(4, int(rate / 2.0));
    buffer.clear();
    addTone(buffer, frontLeft, 1000.0, rate);
    addTone(buffer, backLeft, 3700.0, rate);

    auto decoder = singleBand(cornerWidthDB, cornerWidthDB);
    decoder.prepare(float(rate), 512);
    decoder.process(buffer);

    const auto front = measure(buffer, 1000.0, rate);
    const auto loudestLeak = std::max({std::abs(front[1]), std::abs(front[2]), std::abs(front[3])});
    const auto separation = 20.0 * std::log10(std::abs(front[0]) / loudestLeak);
    INFO("separation " << separation << "dB");
    CHECK(std::abs(separation - 11.8) < 0.5);
}

TEST_CASE("decoder: sounds between two corners stay out of the opposite pair") {
    // Move a sound from left to right in steps of 15 degrees.
    for (auto step = 0; step <= 6; ++step) {
        const auto angle = step * M_PI / 12.0;
        const auto left = std::cos(angle);
        const auto right = std::sin(angle);
        const auto pan = [&](Totals a, Totals b) {
            return Totals{left * a.left + right * b.left, left * a.right + right * b.right};
        };
        INFO("step " << step);

        const auto front = decodeTone(singleBand(cornerWidthDB, cornerWidthDB), pan(frontLeft, frontRight));
        CHECK(std::max(std::abs(front[0]), std::abs(front[1])) > 1.9);
        CHECK(std::abs(front[2]) < 0.01);
        CHECK(std::abs(front[3]) < 0.01);

        const auto back = decodeTone(singleBand(cornerWidthDB, cornerWidthDB), pan(backLeft, backRight));
        CHECK(std::abs(back[0]) < 0.01);
        CHECK(std::abs(back[1]) < 0.01);
        CHECK(std::max(std::abs(back[2]), std::abs(back[3])) > 1.9);
    }
}

TEST_CASE("decoder: larger widths steer less") {
    // A corner only gets part of the way to the limit, so some of it stays in the adjacent channels.
    checkQuad(decodeTone(singleBand(10.0f, 10.0f), frontLeft), {2.455, 0.282, -0.282 * j, 0.0}, 0.02);
}

TEST_CASE("decoder: steering is independent of level") {
    const auto gain = 0.001;
    const auto loud = decodeTone(singleBand(10.0f, 10.0f), frontLeft);
    auto quiet = decodeTone(singleBand(10.0f, 10.0f), {frontLeft.left * gain, frontLeft.right * gain});
    for (auto &channel : quiet) {
        channel /= gain;
    }
    checkQuad(quiet, loud);
}

TEST_CASE("decoder: left/right and front/back widths are independent") {
    // Front left exercises both controllers, but they act on the front right leakage by different amounts.
    const auto leftRight = decodeTone(singleBand(10.0f, 0.0f), frontLeft);
    const auto frontBack = decodeTone(singleBand(0.0f, 10.0f), frontLeft);
    CHECK(std::abs(leftRight[1]) == Catch::Approx(0.681).margin(0.02));
    CHECK(std::abs(frontBack[1]) == Catch::Approx(0.772).margin(0.02));
}

TEST_CASE("decoder: multiband sums to the single band output") {
    // script/coefficients/generate --stops 1000 4000
    const std::vector<qs::decode::BandSpec> triBand = {
        {20.0f,
         20.0f,
         0.0f,
         0.0f,
         1.0f,
         {0.061511768503621556, 0.061511768503621556, 0.0, 1.0, -0.8769764629927568, 0.0}},
        {20.0f,
         20.0f,
         0.0f,
         0.0f,
         1.0f,
         {0.14981309690156552, 0.0, -0.14981309690156552, 1.0, -1.4543267321823825, 0.506322596981834}},
        {20.0f, 20.0f, 0.0f, 0.0f, 1.0f, {0.7886751345948129, -0.7886751345948129, 0.0, 1.0, -0.5773502691896257, 0.0}},
    };

    // The README promises that the sum of three bands stays within 0.3dB of flat.
    const auto maxDeviationDB = 0.3;

    // Without steering the decoders are linear, so one pass can cover all frequencies.
    const std::vector<double> frequencies = {100.0, 1000.0, 2000.0, 4000.0, 10000.0};
    const auto decodeTones = [&](auto &&decoder, Totals totals, double rate) {
        auto buffer = AudioBuffer<float>(4, int(rate / 2.0));
        buffer.clear();
        for (auto frequency : frequencies) {
            addTone(buffer, totals, frequency, rate);
        }
        decoder.prepare(float(rate), 512);
        decoder.process(buffer);
        return buffer;
    };

    for (auto rate : {44100.0, 48000.0, 96000.0, 192000.0}) {
        // Back left reaches the output through the -90 degree channels and front left through the others.
        for (const auto &totals : {frontLeft, backLeft}) {
            const size_t loudest = totals.left == frontLeft.left ? 0 : 2;
            const auto single = decodeTones(singleBand(0.0f, 0.0f), totals, rate);
            const auto dual = decodeTones(qs::decode::MultiBandDecoder(dualBand(0.0f)), totals, rate);
            const auto tri = decodeTones(qs::decode::MultiBandDecoder(triBand), totals, rate);

            for (auto frequency : frequencies) {
                INFO("sample rate " << rate << ", frequency " << frequency);
                const auto expected = measure(single, frequency, rate);
                checkQuad(measure(dual, frequency, rate), expected);

                const auto actual = measure(tri, frequency, rate);
                const auto deviationDB = 20.0 * std::log10(std::abs(actual[loudest]) / std::abs(expected[loudest]));
                CHECK(std::abs(deviationDB) < maxDeviationDB);
            }
        }
    }
}

TEST_CASE("decoder: multiband with one unfiltered band matches the single band decoder") {
    const int n = 6000;

    // Every setting is different, so mixing any of them up changes the output.
    const auto attackMS = 5.0f;
    const auto releaseMS = 50.0f;
    const auto lrWidthDB = 10.0f;
    const auto fbWidthDB = 20.0f;

    qs::decode::Decoder single({{attackMS, releaseMS}, lrWidthDB, fbWidthDB});
    qs::decode::MultiBandDecoder multi(
        {{attackMS, releaseMS, lrWidthDB, fbWidthDB, 1.0f, {1.0, 0.0, 0.0, 1.0, 0.0, 0.0}}});
    CHECK(maxDifference(decodeInBlocks(multi, n, 512, 512), decodeInBlocks(single, n, 512, 512)) < epsilon);
}

TEST_CASE("decoder: multiband applies each band's filter and gain") {
    // The lowpass is 3dB down at its stop, no matter the sample rate.
    for (auto rate : {44100.0, 48000.0, 96000.0}) {
        for (auto gain : {1.0f, 0.5f}) {
            auto low = dualBand(0.0f).front();
            low.gain = gain;

            const auto full = decodeTone(singleBand(0.0f, 0.0f), frontLeft, 1000.0, rate);
            const auto band = decodeTone(qs::decode::MultiBandDecoder({low}), frontLeft, 1000.0, rate);

            INFO("sample rate " << rate << ", gain " << gain);
            CHECK(std::abs(band[0]) / std::abs(full[0]) == Catch::Approx(double(gain) * std::sqrt(0.5)).margin(0.01));
        }
    }
}

TEST_CASE("decoder: multiband steers each band separately") {
    const auto rate = 48000.0;
    const auto low = 100.0;
    const auto high = 10000.0;

    // Opposite corners at the same level leave a single band with nothing to steer toward.
    const auto leakage = [&](auto &&decoder) {
        auto buffer = AudioBuffer<float>(4, int(rate / 2.0));
        buffer.clear();
        addTone(buffer, frontLeft, low, rate);
        addTone(buffer, backRight, high, rate);
        decoder.prepare(float(rate), 512);
        decoder.process(buffer);

        const auto lowOut = measure(buffer, low, rate);
        const auto highOut = measure(buffer, high, rate);
        const auto toDB = [](Phasor a, Phasor b) { return 20.0 * std::log10(std::abs(a) / std::abs(b)); };
        return std::make_pair(toDB(lowOut[1], lowOut[0]), toDB(highOut[1], highOut[3]));
    };

    const auto single = leakage(singleBand(10.0f, 10.0f));
    CHECK(single.first == Catch::Approx(-3.0).margin(0.5));
    CHECK(single.second == Catch::Approx(-3.0).margin(0.5));

    const auto multi = leakage(qs::decode::MultiBandDecoder(dualBand(10.0f)));
    CHECK(multi.first < -9.0);
    CHECK(multi.second < -9.0);
}

template <typename Decoder> static AudioBuffer<float> decodeClip(Decoder &decoder, Totals totals, double frequency) {
    auto buffer = AudioBuffer<float>(4, 4800);
    buffer.clear();
    addTone(buffer, totals, frequency, double(sampleRate));
    decoder.process(buffer);
    return buffer;
}

// checkReset compares a decoder that has been used and reset to a new one.
template <typename Decoder> static void checkReset(Decoder used, Decoder fresh) {
    fresh.prepare(sampleRate, 512);
    const auto expected = decodeClip(fresh, frontLeft, 1000.0);
    REQUIRE(expected.getMagnitude(0, expected.getNumSamples()) > 0.5f);

    used.prepare(sampleRate, 512);
    decodeClip(used, backRight, 300.0);
    used.reset();
    CHECK(maxDifference(decodeClip(used, frontLeft, 1000.0), expected) < epsilon);
}

TEST_CASE("decoder: reset clears everything left from earlier audio") {
    SECTION("single band") { checkReset(singleBand(10.0f, 10.0f), singleBand(10.0f, 10.0f)); }
    SECTION("multiband") {
        checkReset(qs::decode::MultiBandDecoder(dualBand(10.0f)), qs::decode::MultiBandDecoder(dualBand(10.0f)));
    }
}

static float normalize(float v, float max) { return juce::jmap(v, 0.0f, juce::jmax(max, 1e-5f), 0.0f, 1.0f); }

static juce::Range<float> forwardFFT(float *inOut) {
    juce::dsp::FFT fft(fftOrder);
    fft.performFrequencyOnlyForwardTransform(inOut);
    auto rng = juce::FloatVectorOperations::findMinAndMax(inOut, fftSize / 2);
    for (auto i = 0; i < fftSize / 2; ++i) {
        inOut[i] = normalize(inOut[i], rng.getEnd());
    }
    return rng;
}

static int maxBin(float *buffer) {
    auto maxBin = 0;
    for (auto i = 0; i < fftSize / 2; ++i) {
        if (buffer[i] > buffer[maxBin]) {
            maxBin = i;
        }
    }
    return maxBin;
}

TEST_CASE("encoder -> decoder: different frequencies in each channel") {
    auto buffer = AudioBuffer<float>(4, fftSize);
    buffer.clear();

    sine(buffer.getWritePointer(0), 300.0f, fftSize);
    sine(buffer.getWritePointer(1), 1000.0f, fftSize);
    sine(buffer.getWritePointer(2), 3000.0f, fftSize);
    sine(buffer.getWritePointer(3), 65.0f, fftSize);

    qs::encode::Encoder encoder;
    encoder.prepare(sampleRate, fftSize);
    encoder.process(buffer);

    auto spec = qs::decode::Decoder::Spec{
        {1.0f, 1.0f},
        12.0f,
        12.0f,
    };
    qs::decode::Decoder decoder(spec);
    decoder.prepare(sampleRate, fftSize);
    decoder.process(buffer);

    // Make a copy of the data buffer, but expand it to 2x FFT size to make room
    // for transformation operations. We'll need that extra space empty for the
    // forward FFT.
    AudioBuffer<float> fftBuffer(buffer);
    fftBuffer.setSize(4, fftSize * 2, true, true);

    // bin == 1 / ((sampleRate / (2^fftOrder) / frequency))
    std::vector<int> maxBins = {28, 93, 279, 6};
    for (auto i = 0; i < 4; ++i) {
        auto ch = fftBuffer.getWritePointer(i);
        forwardFFT(ch);

        INFO("channel " << i);
        CHECK(ch[maxBin(ch)] == 1.0f);
        CHECK(ch[maxBins[vecst_f(i)]] == 1.0f);
        CHECK(maxBins[vecst_f(i)] == maxBin(ch));
    }
}

TEST_CASE("encoder -> decoder: each corner keeps its level and phase") {
    const auto rate = 48000.0;

    // Every corner comes back with the same polarity.
    const auto corner = 2.0 * std::sqrt(2.0);
    const std::array<double, 4> levels = {corner, corner, corner, corner};

    for (auto frequency : {100.0, 1000.0, 5000.0, 10000.0}) {
        for (auto channel = 0; channel < 4; ++channel) {
            auto buffer = AudioBuffer<float>(4, int(rate / 2.0));
            buffer.clear();
            for (auto i = 0; i < buffer.getNumSamples(); ++i) {
                buffer.setSample(channel, i, float(std::cos(2.0 * M_PI * frequency * i / rate)));
            }

            qs::encode::Encoder encoder;
            encoder.prepare(float(rate), 512);
            encoder.process(buffer);

            auto decoder = singleBand(cornerWidthDB, cornerWidthDB);
            decoder.prepare(float(rate), 512);
            decoder.process(buffer);

            Quad expected = {};
            expected[size_t(channel)] = levels[size_t(channel)];

            INFO("frequency " << frequency << ", input channel " << channel);
            checkQuad(measure(buffer, frequency, rate, 2), expected, 0.02);
        }
    }
}

TEST_CASE("hilbert transform: phase coherence") {
    using juce::dsp::Complex;

    // Measures the phase of the imaginary component relative to the real component. Returns the range, in degrees, that
    // the phase covers over the length of the buffer.
    auto phaseRange = [&](float frequency) {
        // Channel layout:
        // 0: input
        // 1: HT(input).real
        // 2: HT(input).imag
        // 3: HT(HT(input).real | HT(input).imag).real
        // 4: HT(HT(input).real | HT(input).imag).imag
        auto buffer = AudioBuffer<float>(5, fftSize);
        buffer.clear();
        sine(buffer.getWritePointer(0), frequency, fftSize);

        // Calculate analytical signal of the input.
        qs::dsp::HilbertTransform ht;
        ht.prepare(sampleRate);
        ht.process(buffer, 1, 2, 0);
        juce::HeapBlock<Complex<float>> originalComplex(fftSize);
        for (auto i = 0; i < fftSize; ++i) {
            auto htReal = buffer.getReadPointer(1);
            auto htImag = buffer.getReadPointer(2);
            originalComplex.getData()[i] = Complex<float>(htReal[i], htImag[i]);
        }

        // Calculate analytical signal for the real component of the input's analytical signal.
        ht.reset();
        ht.process(buffer, 3, 4, 1);
        juce::HeapBlock<Complex<float>> realHTComplex(fftSize);
        for (auto i = 0; i < fftSize; ++i) {
            auto htReal = buffer.getReadPointer(3);
            auto htImag = buffer.getReadPointer(4);
            realHTComplex.getData()[i] = Complex<float>(htReal[i], htImag[i]);
        }

        // Calculate analytical signal for the imaginary component of the input's analytical signal.
        ht.reset();
        ht.process(buffer, 3, 4, 2);
        juce::HeapBlock<Complex<float>> imagHTComplex(fftSize);
        for (auto i = 0; i < fftSize; ++i) {
            auto htReal = buffer.getReadPointer(3);
            auto htImag = buffer.getReadPointer(4);
            imagHTComplex.getData()[i] = Complex<float>(htReal[i], htImag[i]);
        }

        // It takes a few samples for the Hilbert Transform to warm up so we aren't
        // really interested in samples before this point. We're also using the
        // structure to test itself so there might be some cascade in the error.
        // This number is arbitrary, but puts us to a reasonably stable region of
        // the buffer.
        size_t startIndex = 100;

        float min(180.0f), max(-180.0f);

        // Compare the arguments of our secondary analytical signals to arrive at
        // some phase difference in degrees. Collect the minimum and maximum phases
        // so we can compare later.
        for (auto i = startIndex; i < fftSize; ++i) {
            auto phase = std::arg(imagHTComplex.getData()[i]) - std::arg(realHTComplex.getData()[i]);
            phase = std::atan2(std::sinf(phase), std::cosf(phase)); // wrap
            auto phaseDegrees = phase * 180 / float(M_PI);

            min = jmin(min, phaseDegrees);
            max = jmax(max, phaseDegrees);
        }

        return juce::Range<float>(min, max);
    };

    // The phase should settle at -90 degrees and stay there. This can't tell which component is trailing, because the
    // transform is measuring itself. The next test covers that.
    auto checkPhase = [&](float frequency, float tolerance) {
        const auto phase = phaseRange(frequency);

        INFO("frequency " << frequency);
        CHECK(phase.getStart() > -90.0f - tolerance);
        CHECK(phase.getEnd() < -90.0f + tolerance);
        CHECK(phase.getLength() < tolerance);
    };

    checkPhase(400.0f, 1.0f);
    checkPhase(1000.0f, 1.0f);
    checkPhase(2000.0f, 1.0f);
    checkPhase(5000.0f, 1.0f);
    checkPhase(10000.0f, 1.0f);
    checkPhase(15000.0f, 2.0f);
}

// phaseOf measures the phase of a tone in degrees.
static float phaseOf(const float *samples, float frequency, int start, int end) {
    return float(std::arg(phasorOf(samples, double(frequency), double(sampleRate), start, end)) * 180.0 / M_PI);
}

TEST_CASE("hilbert transform: imaginary trails real by 90 degrees") {
    const auto n = int(sampleRate);

    for (auto frequency : {100.0f, 1000.0f, 5000.0f, 10000.0f}) {
        auto buffer = AudioBuffer<float>(3, n);
        sine(buffer.getWritePointer(0), frequency, n);

        qs::dsp::HilbertTransform ht;
        ht.prepare(sampleRate);
        ht.process(buffer, 1, 2, 0);

        // Skip the first half of the buffer so the filters have time to settle.
        const auto real = phaseOf(buffer.getReadPointer(1), frequency, n / 2, n);
        const auto imag = phaseOf(buffer.getReadPointer(2), frequency, n / 2, n);
        const auto difference = std::remainder(imag - real, 360.0f);

        INFO("frequency " << frequency);
        CHECK(difference == Catch::Approx(-90.0f).margin(0.5f));
    }
}

// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)
