#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace AdaptiveFlashlight
{
struct Sample
{
    std::array<float, 3> origin{};
    float                die{};
    float                radius{};
    float                decay{};
    std::uint32_t        rgb{};
};

struct Match
{
    std::size_t index;
    float       reach;
};

class Tracker
{
public:
    void OnImpulse(double now)
    {
        UpdateTime(now);
        m_ImpulseUntil = now + 1.5;
    }

    void OnHudState(double now, bool on)
    {
        UpdateTime(now);
        if (!on)
        {
            if (m_HudOn || m_Confirmed)
                m_ImpulseUntil = -1;
            ClearSamples();
        }
        m_HudOn = on;
    }

    void ClearSamples()
    {
        m_LastSample = {};
        m_LastReach  = 0;
        m_Confirmed  = false;
        m_Refreshes  = 0;
        m_Recent     = {};
        m_NextSample = 0;
    }

    std::optional<Match> Select(double now, std::span<const Sample> samples, const float* eye, const float* forward)
    {
        UpdateTime(now);
        if (m_Refreshes && now - m_LastRefresh > 0.35)
            ClearSamples();

        if (!m_HudOn && !m_Confirmed && now > m_ImpulseUntil)
        {
            if (m_Refreshes)
                ClearSamples();
            return std::nullopt;
        }

        std::optional<Match> selected;
        for (std::size_t i = 0; i < samples.size(); ++i)
        {
            const auto& sample = samples[i];
            float       reach  = ReachIfAligned(sample, now, eye, forward);
            // Reuse the last identified sample between network updates
            // while the local camera turns and the sample is still live.
            if (reach <= 0 && m_Confirmed && sample.die > now && SameSample(sample, m_LastSample))
                reach = m_LastReach;
            if (reach <= 0 || sample.die < m_LastSample.die)
                continue;
            if (m_Refreshes && (sample.rgb != m_LastSample.rgb || sample.decay != m_LastSample.decay))
                continue;
            if (!selected || sample.die > samples[selected->index].die ||
                (sample.die == samples[selected->index].die && SameSample(sample, m_LastSample)))
                selected = Match{i, reach};
        }

        if (!selected)
            return std::nullopt;

        const auto& sample = samples[selected->index];
        // The same light slot can be visible for many rendered frames. Count
        // newly expiring samples, including updates allocated into other slots.
        if (!m_Refreshes || (sample.die > m_LastSample.die && (m_Confirmed || now - m_LastRefresh >= 0.025)))
        {
            m_LastSample           = sample;
            m_LastReach            = selected->reach;
            m_LastRefresh          = now;
            m_Recent[m_NextSample] = sample;
            m_NextSample           = (m_NextSample + 1) % m_Recent.size();
            if (!m_Confirmed)
                m_Confirmed = ++m_Refreshes >= (m_HudOn ? 2 : 3);
        }

        if (m_Confirmed && WasObserved(sample))
            return selected;

        return std::nullopt;
    }

    bool WasObserved(const Sample& sample) const
    {
        if (!sample.rgb)
            return false;
        for (const auto& recent : m_Recent)
        {
            if (SameSample(sample, recent))
                return true;
        }
        return false;
    }

private:
    void UpdateTime(double now)
    {
        if (now < m_LastTime)
            *this = {};
        m_LastTime = now;
    }

    static bool SameSample(const Sample& sample, const Sample& observed)
    {
        return sample.radius > 0 && sample.die == observed.die && sample.rgb == observed.rgb && sample.decay == observed.decay &&
            sample.origin == observed.origin && (sample.radius == observed.radius || (sample.decay > 0 && sample.radius < observed.radius));
    }

    static float ReachIfAligned(const Sample& sample, double now, const float* eye, const float* forward)
    {
        const double remaining = sample.die - now;
        // TE_DLIGHT beam endpoints are small, short-lived world lights.
        if (!sample.rgb || !(remaining > 0 && remaining <= 0.401) || !(sample.radius > 0 && sample.radius <= 512))
            return 0;

        const float x     = sample.origin[0] - eye[0];
        const float y     = sample.origin[1] - eye[1];
        const float z     = sample.origin[2] - eye[2];
        const float depth = x * forward[0] + y * forward[1] + z * forward[2];
        if (!(depth >= 32 && depth <= 8192))
            return 0;

        // Allow some displacement due to breathing, recoil and network delay.
        const float tolerance      = 20 + depth * 0.06f;
        const float lateralSquared = x * x + y * y + z * z - depth * depth;
        if (!(lateralSquared <= tolerance * tolerance))
            return 0;

        return depth + sample.radius;
    }

    // A few samples can overlap when a server refreshes early. Keep their
    // values so a reused light slot cannot suppress a different effect.
    std::array<Sample, 16> m_Recent{};
    Sample                 m_LastSample{};
    float                  m_LastReach{};
    std::size_t            m_NextSample{};
    double                 m_ImpulseUntil = -1;
    double                 m_LastTime{};
    double                 m_LastRefresh{};
    int                    m_Refreshes{};
    bool                   m_HudOn{};
    bool                   m_Confirmed{};
};
} // namespace AdaptiveFlashlight
