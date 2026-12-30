// Makes every sentence equally loud, as loud as speech gets without clipping.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace h4ck
{

constexpr double kLoudness = -16; // LUFS, the usual level of spoken programs. Louder would cost more than short peaks.
constexpr double kCeiling = 0.84; // -1.5 dB. The curve between two samples can be a little higher than both.

// Loudness as the ear hears it, in LUFS (ITU-R BS.1770, mono). Pauses do not count.
inline double loudnessOf(const std::vector<float>& sound, int rate)
{
    struct Filter
    {
        double b0, b1, b2, a1, a2;
        double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        double next(double x)
        {
            const double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
            x2 = x1;
            x1 = x;
            y2 = y1;
            y1 = y;
            return y;
        }
    };
    const double pi = std::acos(-1.0);
    // High tones sound louder because of the head, and low ones count little.
    const double k = std::tan(pi * 1681.974450955533 / rate), q = 0.7071752369554196;
    const double vh = std::pow(10, 3.999843853973347 / 20), vb = std::pow(vh, 0.4996667741545416), n = 1 + k / q + k * k;
    Filter head{ (vh + vb * k / q + k * k) / n, 2 * (k * k - vh) / n, (vh - vb * k / q + k * k) / n, 2 * (k * k - 1) / n, (1 - k / q + k * k) / n };
    const double kl = std::tan(pi * 38.13547087602444 / rate), ql = 0.5003270373238773, nl = 1 + kl / ql + kl * kl;
    Filter low{ 1, -2, 1, 2 * (kl * kl - 1) / nl, (1 - kl / ql + kl * kl) / nl };

    std::vector<double> sum(sound.size() + 1);
    for (size_t i = 0; i < sound.size(); ++i)
    {
        const double y = low.next(head.next(sound[i]));
        sum[i + 1] = sum[i] + y * y;
    }
    const size_t block = std::min(sound.size(), static_cast<size_t>(rate) * 2 / 5);
    const size_t step = static_cast<size_t>(rate) / 10;
    std::vector<double> powers;
    for (size_t at = 0; block > 0 && at + block <= sound.size(); at += step)
    {
        powers.push_back((sum[at + block] - sum[at]) / static_cast<double>(block));
    }
    const auto level = [](double power) { return -0.691 + 10 * std::log10(std::max(power, 1e-12)); };
    const auto mean = [&](double gate) {
        double total = 0;
        size_t count = 0;
        for (const double power : powers)
        {
            if (level(power) > gate)
            {
                total += power;
                ++count;
            }
        }
        return count > 0 ? level(total / static_cast<double>(count)) : -120.0;
    };
    return mean(mean(-70) - 10);
}

// Turns the sound down for some milliseconds around each peak above the ceiling, without bending the wave itself.
inline void holdPeaks(std::vector<float>& sound, int rate)
{
    const size_t reach = static_cast<size_t>(rate) / 100; // 10 ms to each side.
    const size_t size = sound.size();
    std::vector<double> least(size + 2 * reach, 1);
    // The smallest gain needed within reach of each sample.
    for (size_t i = 0; i < size; ++i)
    {
        const double height = std::abs(sound[i]);
        if (height > kCeiling)
        {
            for (size_t j = i; j <= i + 2 * reach; ++j)
            {
                least[j] = std::min(least[j], kCeiling / height);
            }
        }
    }
    // The mean over the same stretch glides there and never exceeds the gain a peak needs.
    std::vector<double> glide(2 * reach + 1);
    double all = 0;
    for (size_t j = 0; j < glide.size(); ++j)
    {
        all += glide[j] = 1 + std::cos(std::acos(-1.0) * (static_cast<double>(j) / static_cast<double>(reach) - 1) * 0.999);
    }
    size_t held = 0; // Where the next stretch that is turned down ends.
    for (size_t i = 0; i < size; ++i)
    {
        if (least[i + 2 * reach] < 1)
        {
            held = i + 2 * reach + 1;
        }
        if (i >= held)
        {
            continue;
        }
        double gain = 0;
        for (size_t j = 0; j < glide.size(); ++j)
        {
            gain += glide[j] * least[i + j];
        }
        sound[i] = static_cast<float>(sound[i] * gain / all);
    }
}

inline std::vector<float> equallyLoud(const float* samples, size_t count, int rate)
{
    const std::vector<float> quiet(samples, samples + count);
    std::vector<float> loud = quiet;
    double raise = kLoudness - loudnessOf(quiet, rate);
    if (raise > 60)
    {
        return loud; // Silence.
    }
    // Holding the peaks costs a little loudness, which the second and third round give back.
    for (int round = 0; round < 3; ++round)
    {
        const double gain = std::pow(10, std::min(raise, 20.0) / 20);
        std::transform(quiet.begin(), quiet.end(), loud.begin(), [&](float sample) { return static_cast<float>(sample * gain); });
        holdPeaks(loud, rate);
        raise += kLoudness - loudnessOf(loud, rate);
    }
    return loud;
}

} // namespace h4ck
