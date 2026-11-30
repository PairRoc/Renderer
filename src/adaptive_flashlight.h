#pragma once

#include <algorithm>
#include <array>
#include <cmath>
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

struct Beam
{
    std::uint32_t        rgb;
    std::optional<float> reach;
    float                strength;
};

class Tracker
{
public:
    void OnImpulse(double now)
    {
        UpdateTime(now);
        if (!m_HudState)
        {
            m_Resume.reset();
            m_ImpulseUntil = now + 1.5;
        }
    }

    void OnHudState(double now, bool on)
    {
        UpdateTime(now);
        if (on)
        {
            if (!m_HudState.value_or(false))
                m_HudColor = m_Confirmed ? m_LastSample.rgb : 0xffffff;
            m_HudState = true;
            m_Resume.reset();
            m_ImpulseUntil = -1;
        }
        else if (m_HudState)
        {
            m_HudState = false;
            ClearSamples();
        }
    }

    void ClearSamples()
    {
        m_LastSample = {};
        m_Reach      = 0;
        m_Period     = 0.1;
        m_Jitter     = 0;
        m_Confirmed  = false;
        m_Refreshes  = 0;
        for (auto& recent : m_Recent)
        {
            if (!recent.replaced)
                recent = {};
        }
    }

    std::optional<Beam> Update(double now, std::span<const Sample> samples, const float* eye, const float* forward)
    {
        UpdateTime(now);
        const bool hudOn = m_HudState.value_or(false);
        if (m_HudState && !hudOn)
            return std::nullopt;

        RecordAim(now, eye, forward);

        const double sinceRefresh = now - m_LastRefresh;
        const double timeout      = m_Confirmed ? HoldTime() + FadeTime : 0.35;
        if (m_Refreshes && sinceRefresh >= timeout)
            ClearSamples();

        const bool recentImpulse = now <= m_ImpulseUntil;
        const bool canResume     = m_Resume && now <= m_Resume->until;
        if (!hudOn && !m_Confirmed && !recentImpulse && !canResume)
        {
            if (m_Refreshes)
                ClearSamples();
            return std::nullopt;
        }

        const Sample* selected = nullptr;
        float         reach    = 0;
        if (!m_Refreshes || sinceRefresh >= 0.025)
        {
            for (const auto& sample : samples)
            {
                // Re-rendering the same slot or finding a previously hidden
                // duplicate cannot renew the beam.
                if (!IsLiveCandidate(sample, now) || sample.die <= m_LastSample.die ||
                    (m_Refreshes && !SameStyle(sample, m_LastSample)) ||
                    (selected && sample.die <= selected->die) || ShouldSuppress(sample, now))
                    continue;
                // After a gap, require a new sequence of the previously
                // confirmed anonymous style before showing the beam again.
                if (!hudOn && !m_Confirmed && !recentImpulse && canResume &&
                    (sample.die <= m_Resume->sample.die || !SameStyle(sample, m_Resume->sample)))
                    continue;

                const float alignedReach = MatchAim(sample, now, eye, forward);
                if (alignedReach > 0)
                {
                    selected = &sample;
                    reach    = alignedReach;
                }
            }
        }

        if (selected)
            Observe(now, *selected, reach, samples);

        // An older overlapping sample can become visible in a later frame.
        // Remember it without extending the time the beam stays on.
        if (m_Confirmed && !selected)
        {
            for (const auto& sample : samples)
            {
                if (sample.die <= m_LastSample.die && IsLiveCandidate(sample, now) && Overlaps(sample, m_LastSample))
                    Remember(sample);
            }
        }

        if (hudOn)
            return Beam{m_HudColor, std::nullopt, 1};
        if (!m_Confirmed)
            return std::nullopt;

        const auto fade = std::clamp((now - m_LastRefresh - HoldTime()) / FadeTime, 0.0, 1.0);
        return Beam{m_LastSample.rgb, m_Reach, static_cast<float>(1.0 - fade)};
    }

    bool ShouldSuppress(const Sample& sample, double now) const
    {
        // Match the engine light pass, which includes the expiry tick.
        if (!sample.rgb || sample.die < static_cast<float>(now))
            return false;
        for (const auto& recent : m_Recent)
        {
            if (recent.replaced && SameSample(sample, recent.sample))
                return true;
        }
        return false;
    }

private:
    struct Aim
    {
        double               time = -1;
        std::array<float, 3> eye{};
        std::array<float, 3> forward{};
    };

    static constexpr double FadeTime = 0.1;

    double HoldTime() const
    {
        return std::clamp(2 * m_Period + 2 * m_Jitter, 0.18, 0.45);
    }

    void RecordAim(double now, const float* eye, const float* forward)
    {
        // Sample at most 120 poses per second so high render rates do not
        // shorten the history window.
        const auto& last = m_AimHistory[(m_NextAim + m_AimHistory.size() - 1) % m_AimHistory.size()];
        if (now - last.time < 1.0 / 120)
            return;
        m_AimHistory[m_NextAim] = {now, {eye[0], eye[1], eye[2]}, {forward[0], forward[1], forward[2]}};
        m_NextAim               = (m_NextAim + 1) % m_AimHistory.size();
    }

    float MatchAim(const Sample& sample, double now, const float* eye, const float* forward) const
    {
        if (const float reach = ReachIfAligned(sample, eye, forward); reach > 0)
            return reach;

        for (std::size_t i = 0; i < m_AimHistory.size(); ++i)
        {
            const auto& aim = m_AimHistory[(m_NextAim + m_AimHistory.size() - 1 - i) % m_AimHistory.size()];
            if (now - aim.time > 0.3)
                break;
            if (const float reach = ReachIfAligned(sample, aim.eye.data(), aim.forward.data()); reach > 0)
                return reach;
        }
        return 0;
    }

    void Observe(double now, const Sample& sample, float reach, std::span<const Sample> samples)
    {
        const auto previous = m_LastSample;
        if (m_Refreshes)
        {
            const double elapsed = now - m_LastRefresh;
            m_Jitter += (std::abs(elapsed - m_Period) - m_Jitter) * 0.25;
            m_Period += (elapsed - m_Period) * 0.25;
        }

        m_LastSample  = sample;
        m_LastRefresh = now;
        // A near wall shortens the observed ray. It does not establish a
        // shorter beam for the next view direction.
        if (reach > m_Reach)
            m_Reach = reach;

        const bool hudOn = m_HudState.value_or(false);
        if (!m_Confirmed && ++m_Refreshes >= (hudOn ? 2 : 3))
        {
            m_Confirmed = true;
            if (hudOn)
                m_HudColor = sample.rgb;
            for (auto& recent : m_Recent)
                recent.replaced = recent.sample.rgb != 0;
        }
        Remember(sample);

        if (m_Confirmed)
        {
            if (!hudOn)
                m_Resume = Resume{sample, now + 10};
            // A server can deliver overlapping refreshes between frames.
            for (const auto& other : samples)
            {
                if (IsLiveCandidate(other, now) && (Overlaps(other, sample) || Overlaps(other, previous)))
                    Remember(other);
            }
        }
    }

    struct Observation
    {
        Sample sample{};
        bool   replaced{};
    };

    struct Resume
    {
        Sample sample;
        double until;
    };

    void Remember(const Sample& sample)
    {
        auto* oldest = &m_Recent.front();
        for (auto& recent : m_Recent)
        {
            if (SameSample(sample, recent.sample))
            {
                recent.replaced |= m_Confirmed;
                return;
            }
            if (recent.sample.die < oldest->sample.die)
                oldest = &recent;
        }
        *oldest = {sample, m_Confirmed};
    }

    void UpdateTime(double now)
    {
        if (now < m_LastTime)
            *this = {};
        m_LastTime = now;
    }

    static bool SameStyle(const Sample& sample, const Sample& observed)
    {
        return sample.rgb == observed.rgb && sample.decay == observed.decay;
    }

    static bool SameSample(const Sample& sample, const Sample& observed)
    {
        return sample.radius > 0 && sample.die == observed.die && SameStyle(sample, observed) &&
            sample.origin == observed.origin && (sample.radius == observed.radius || (sample.decay > 0 && sample.radius < observed.radius));
    }

    static bool Overlaps(const Sample& sample, const Sample& anchor)
    {
        const float expiryDelta = sample.die - anchor.die;
        // Compare the visible radius and the radius projected at expiry.
        // An older copy may already have lost radius to engine decay.
        const float radiusDelta        = sample.radius - anchor.radius;
        const float decayAdjustedDelta = radiusDelta - anchor.decay * expiryDelta;
        const bool  sameRadius         = radiusDelta == 0 ||
            (anchor.decay > 0 && decayAdjustedDelta >= -1 && decayAdjustedDelta <= 1);
        const float x = sample.origin[0] - anchor.origin[0];
        const float y = sample.origin[1] - anchor.origin[1];
        const float z = sample.origin[2] - anchor.origin[2];
        return sample.rgb == anchor.rgb && sameRadius && sample.decay == anchor.decay &&
            expiryDelta >= -0.125f && expiryDelta <= 0.125f && x * x + y * y + z * z <= 48 * 48;
    }

    static bool IsLiveCandidate(const Sample& sample, double now)
    {
        const double remaining = sample.die - now;
        return sample.rgb && remaining > 0 && remaining <= 0.401 && sample.radius > 0 && sample.radius <= 512;
    }

    static float ReachIfAligned(const Sample& sample, const float* eye, const float* forward)
    {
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

    // Match values instead of slot indices so a reused slot cannot suppress a
    // different effect. Replaced samples stay hidden until their own expiry.
    std::array<Observation, 32> m_Recent{};
    Sample                      m_LastSample{};
    std::array<Aim, 48>         m_AimHistory{};
    std::size_t                 m_NextAim{};
    float                       m_Reach{};
    double                      m_Period = 0.1;
    double                      m_Jitter{};
    double                      m_ImpulseUntil = -1;
    double                      m_LastTime{};
    double                      m_LastRefresh{};
    int                         m_Refreshes{};
    std::optional<Resume>       m_Resume{};
    // Some plugins send only a HUD off value to suppress the stock effect.
    // An affirmative message establishes that this server reports the state.
    std::optional<bool> m_HudState{};
    std::uint32_t       m_HudColor = 0xffffff;
    bool                m_Confirmed{};
};
} // namespace AdaptiveFlashlight
