#include "../src/adaptive_flashlight.h"
#include <cassert>

using AdaptiveFlashlight::Sample;
using AdaptiveFlashlight::Tracker;

constexpr float eye[]     = {0, 0, 28};
constexpr float forward[] = {1, 0, 0};
constexpr float turned[]  = {0, 1, 0};

static void TestImpulseAndRepeatedRefreshes()
{
    Tracker tracker;
    Sample  lights[] = {
        {{256, 0, 28}, 10.2f, 80, 0, 0xd8c080},
        {},
        {{256, 120, 28}, 10.3f, 80, 0, 0xd8c080},
    };

    assert(!tracker.Update(10, lights, eye, forward));
    tracker.OnImpulse(10);
    tracker.OnHudState(10, false);
    assert(!tracker.Update(10, lights, eye, forward));
    assert(!tracker.Update(10.06, lights, eye, forward));

    lights[1] = {{259, 0, 28}, 10.3f, 80, 0, 0xd8c080};
    assert(!tracker.Update(10.1, lights, eye, forward));
    assert(!tracker.Update(10.14, lights, eye, forward));

    lights[2]        = {{263, 0, 28}, 10.4f, 80, 0, 0xd8c080};
    const auto match = tracker.Update(10.2, lights, eye, forward);
    assert(match && match->rgb == lights[2].rgb && match->reach == 343);
    assert(tracker.ShouldSuppress(lights[1], 10.2));

    // A different effect that reuses the slot must still render as a point.
    lights[1].origin[1] = 60;
    assert(!tracker.ShouldSuppress(lights[1], 10.2));

    const auto held = tracker.Update(10.25, lights, eye, turned);
    assert(held && held->strength == 1 && held->reach == 343);

    // A fresh sample can follow the local aim as it turns.
    lights[0]        = {{0, 260, 28}, 10.5f, 80, 0, 0xd8c080};
    const auto moved = tracker.Update(10.3, lights, eye, turned);
    assert(moved && moved->strength == 1);
    assert(tracker.Update(10.51, lights, eye, turned));

    // A gap stops the previous sequence even when later points look similar.
    lights[0].die = 12.2f;
    assert(!tracker.Update(12, lights, eye, turned));
}

static void TestHudAndClientTimeReset()
{
    Tracker tracker;
    Sample  light = {{200, 0, 28}, 25.2f, 100, 30, 0xa8e0ff};
    tracker.OnHudState(25, true);
    assert(tracker.Update(25, {&light, 1}, eye, forward));
    assert(!tracker.ShouldSuppress(light, 25));

    light.die = 25.3f;
    assert(tracker.Update(25.1, {&light, 1}, eye, forward));

    tracker.OnHudState(25.11, false);
    assert(!tracker.Update(25.12, {&light, 1}, eye, forward));
    assert(tracker.ShouldSuppress(light, 25.12));
    assert(!tracker.ShouldSuppress(light, 25.31));

    tracker.OnHudState(25.2, true);
    light.die = 1.2f;
    assert(!tracker.Update(1, {&light, 1}, eye, forward));
    light.die = 1.3f;
    assert(!tracker.Update(1.1, {&light, 1}, eye, forward));
}

static void TestRejectedLights()
{
    Tracker tracker;
    tracker.OnImpulse(50);

    Sample lights[] = {
        {{-250, 0, 28}, 50.2f, 80, 0, 0xffffff},
        {{250, 80, 28}, 50.2f, 80, 0, 0xffffff},
        {{250, 0, 28}, 50.2f, 600, 0, 0xffffff},
        {{250, 0, 28}, 52, 80, 0, 0xffffff},
        {{250, 0, 28}, 49.9f, 80, 0, 0xffffff},
        {{20, 0, 28}, 50.2f, 80, 0, 0xffffff},
        {{250, 0, 28}, 50.2f, 80, 0, 0},
    };

    for (int i = 0; i < 3; ++i)
    {
        assert(!tracker.Update(50 + i * 0.05, lights, eye, forward));
        for (auto& light : lights)
        {
            assert(!tracker.ShouldSuppress(light, 50.2));
            light.die += 0.05f;
        }
    }

    Sample light = {{250, 0, 28}, 50.3f, 80, 0, 0xcccccc};
    assert(!tracker.Update(50.15, {&light, 1}, eye, forward));
    light.die = 50.4f;
    light.rgb = 0x00aaff;
    assert(!tracker.Update(50.2, {&light, 1}, eye, forward));
    tracker.ClearSamples();
    assert(!tracker.ShouldSuppress(light, 50.2));
}

static void TestOverlappingSamplesDuringTurn(float decay)
{
    Tracker tracker;
    Sample  lights[] = {
        {{256, 0, 28}, 30.2f, 90, decay, 0xd8c080},
        {},
        {},
        {},
        {},
    };
    tracker.OnHudState(30, true);
    assert(tracker.Update(30, lights, eye, forward));
    assert(!tracker.ShouldSuppress(lights[0], 30));

    // Two refreshes arrive between rendered frames. An older spot lies just
    // outside the current aim tolerance but close to the tracked endpoint.
    lights[1]        = {{259, 0, 28}, 30.3f, 80, decay, 0xd8c080};
    lights[2]        = {{258, 37, 28}, 30.25f, 80 - 0.05f * decay, decay, 0xd8c080};
    lights[3]        = {{258, 96, 28}, 30.25f, 80 - 0.05f * decay, decay, 0xd8c080};
    lights[4]        = {{258, 37, 28}, 30.25f, 120, decay, 0xd8c080};
    const auto match = tracker.Update(30.1, lights, eye, forward);
    assert(match && !match->reach && match->rgb == lights[1].rgb);
    assert(tracker.ShouldSuppress(lights[2], 30.1));
    assert(!tracker.ShouldSuppress(lights[3], 30.1));
    assert(!tracker.ShouldSuppress(lights[4], 30.1));

    lights[0]        = {{0, 256, 28}, 30.4f, 100, decay, 0xd8c080};
    lights[4]        = {{258, -34, 28}, 30.32f, 80 + 0.02f * decay, decay, 0xd8c080};
    const auto moved = tracker.Update(30.2, lights, eye, turned);
    assert(moved && moved->strength == 1);
    assert(tracker.ShouldSuppress(lights[2], 30.2));
    assert(tracker.ShouldSuppress(lights[4], 30.2));

    // Reusing the newest slot can leave a previously identified point alive.
    // The cone stays on across a missing sample and the old point stays hidden.
    lights[0] = {};
    assert(tracker.Update(30.21, lights, eye, turned));
    assert(tracker.ShouldSuppress(lights[2], 30.21));
    assert(tracker.ShouldSuppress(lights[2], lights[2].die));
    assert(!tracker.ShouldSuppress(lights[2], 30.26));
}

static void TestFlashlightSurvivesMissingRefresh()
{
    Tracker tracker;
    tracker.OnImpulse(59.9);
    Sample light = {{400, 0, 28}, 59.95f, 80, 0, 0xffffff};
    assert(!tracker.Update(59.9, {&light, 1}, eye, forward));
    light.die = 60.05f;
    assert(!tracker.Update(60, {&light, 1}, eye, forward));
    light.die = 60.15f;
    assert(tracker.Update(60.1, {&light, 1}, eye, forward));
    const auto held = tracker.Update(60.16, {}, eye, turned);
    assert(held && held->strength == 1 && held->reach == 480);

    // The camera has turned, but the packet corresponds to the previous aim.
    light.die          = 60.3f;
    const auto renewed = tracker.Update(60.24, {&light, 1}, eye, turned);
    assert(renewed && renewed->strength == 1);
    assert(tracker.ShouldSuppress(light, 60.24));

    // A same-colored point along a much older view cannot renew the beam.
    light.die       = 60.5f;
    const auto full = tracker.Update(60.465, {&light, 1}, eye, turned);
    assert(full && full->strength == 1);
    assert(!tracker.ShouldSuppress(light, 60.465));

    const auto fading = tracker.Update(60.51, {}, eye, turned);
    assert(fading && fading->strength > 0 && fading->strength < 1);
    assert(!tracker.Update(60.60, {}, eye, turned));
}

static void TestLateOverlapDoesNotRenewBeam()
{
    Tracker tracker;
    tracker.OnImpulse(69.9);
    Sample light = {{400, 0, 28}, 70.0f, 80, 0, 0xffffff};
    assert(!tracker.Update(69.9, {&light, 1}, eye, forward));
    light.die = 70.1f;
    assert(!tracker.Update(70, {&light, 1}, eye, forward));
    light.die = 70.3f;
    assert(tracker.Update(70.1, {&light, 1}, eye, forward));

    light = {{400, 30, 28}, 70.29f, 80, 0, 0xffffff};
    assert(tracker.Update(70.25, {&light, 1}, eye, turned));
    assert(tracker.ShouldSuppress(light, 70.25));
    assert(!tracker.Update(70.41, {}, eye, turned));
}

static void TestHudStateWithoutPointLights()
{
    Tracker tracker;
    tracker.OnHudState(80, true);
    const auto initial = tracker.Update(80, {}, eye, forward);
    assert(initial && initial->rgb == 0xffffff && !initial->reach && initial->strength == 1);

    Sample light = {{400, 0, 28}, 80.2f, 80, 0, 0xa8e0ff};
    assert(tracker.Update(80.03, {&light, 1}, eye, forward));
    assert(!tracker.ShouldSuppress(light, 80.03));
    light.die = 80.3f;
    assert(tracker.Update(80.1, {&light, 1}, eye, forward));
    assert(tracker.ShouldSuppress(light, 80.1));

    const auto openSpace = tracker.Update(85, {}, eye, turned);
    assert(openSpace && openSpace->rgb == light.rgb && !openSpace->reach && openSpace->strength == 1);

    tracker.OnHudState(85.1, false);
    assert(!tracker.Update(85.1, {}, eye, forward));

    tracker.OnImpulse(85.2);
    for (int i = 0; i < 3; ++i)
    {
        const double now = 85.3 + i * 0.1;
        light.die        = static_cast<float>(now + 0.15);
        assert(!tracker.Update(now, {&light, 1}, eye, forward));
        assert(!tracker.ShouldSuppress(light, now));
    }
}

static void TestAnonymousStreamResumesOnMatchingRefreshes()
{
    Tracker tracker;
    tracker.OnImpulse(90);
    Sample light = {{256, 0, 28}, 90.2f, 80, 0, 0xa8e0ff};
    assert(!tracker.Update(90, {&light, 1}, eye, forward));
    light.die = 90.3f;
    assert(!tracker.Update(90.1, {&light, 1}, eye, forward));
    light.die = 90.4f;
    assert(tracker.Update(90.2, {&light, 1}, eye, forward));

    assert(!tracker.Update(93, {}, eye, turned));
    Sample unrelated = light;
    unrelated.rgb    = 0xff6622;
    for (int i = 0; i < 3; ++i)
    {
        const double now = 93.1 + i * 0.1;
        unrelated.die    = static_cast<float>(now + 0.15);
        assert(!tracker.Update(now, {&unrelated, 1}, eye, forward));
        assert(!tracker.ShouldSuppress(unrelated, now));
    }
    light.die = 93.6f;
    assert(!tracker.Update(93.4, {&light, 1}, eye, forward));
    light.die = 93.7f;
    assert(!tracker.Update(93.5, {&light, 1}, eye, forward));
    light.die = 93.8f;
    assert(tracker.Update(93.6, {&light, 1}, eye, forward));
    assert(tracker.ShouldSuppress(light, 93.6));

    assert(!tracker.Update(104, {}, eye, turned));
    for (int i = 0; i < 3; ++i)
    {
        const double now = 104.1 + i * 0.1;
        light.die        = static_cast<float>(now + 0.15);
        assert(!tracker.Update(now, {&light, 1}, eye, forward));
    }
}

static void TestCloseWallImpactPreservesOtherLights()
{
    Tracker tracker;
    tracker.OnHudState(110, true);
    const AdaptiveFlashlight::AimHit wall{{12, 0, 28}, 12};
    Sample                           lights[] = {
        {{12, 2, 28}, 110.2f, 80, 0, 0xffffff},
        {{12, 30, 28}, 110.3f, 80, 0, 0xffffff},
    };

    assert(tracker.Update(110, lights, eye, forward, wall));
    assert(!tracker.ShouldSuppress(lights[0], 110));

    lights[0].die   = 110.31f;
    lights[1].die   = 110.34f;
    const auto beam = tracker.Update(110.1, lights, eye, forward, wall);
    assert(beam && !beam->reach && beam->strength == 1);
    assert(tracker.ShouldSuppress(lights[0], 110.1));
    assert(!tracker.ShouldSuppress(lights[1], 110.1));

    Tracker noContact;
    noContact.OnHudState(110, true);
    assert(noContact.Update(110, lights, eye, forward));
    lights[0].die = 110.4f;
    assert(noContact.Update(110.15, lights, eye, forward));
    assert(!noContact.ShouldSuppress(lights[0], 110.15));
}

static void TestPlayerOriginAtEarlierAim()
{
    Tracker tracker;
    tracker.OnHudState(120, true);
    const AdaptiveFlashlight::AimHit player{{184, 0, 28}, 184, std::array<float, 3>{200, 12, -6}};
    Sample                           light = {{200, 12, -6}, 120.2f, 80, 0, 0xa8e0ff};
    assert(tracker.Update(120, {&light, 1}, eye, forward, player));

    // The server emits at the player's origin, off the aiming ray, and its
    // second update arrives after the local camera has turned.
    light.die       = 120.36f;
    const auto beam = tracker.Update(120.16, {&light, 1}, eye, turned);
    assert(beam && beam->rgb == light.rgb && !beam->reach);
    assert(tracker.ShouldSuppress(light, 120.16));
}

static void TestLearnedProfileUsesAimOnlyForCompetingLights()
{
    Tracker tracker;
    tracker.OnHudState(130, true);
    Sample learning = {{260, 0, 28}, 130.20f, 80, 0, 0xa8e0ff};
    assert(tracker.Update(130, {&learning, 1}, eye, forward));
    assert(tracker.NeedsFullAimTrace(130, {&learning, 1}));
    learning.die = 130.30f;
    assert(tracker.Update(130.1, {&learning, 1}, eye, forward));

    // The only matching sample can be beside or behind the current aim.
    Sample close[] = {
        {{0, 0, 0}, 130.40f, 80, 0, learning.rgb},
        {{260, 0, 28}, 130.42f, 120, 0, learning.rgb},
    };
    assert(!tracker.NeedsFullAimTrace(130.2, close));
    assert(tracker.Update(130.2, close, eye, turned));
    assert(tracker.ShouldSuppress(close[0], 130.2));
    assert(!tracker.ShouldSuppress(close[1], 130.2));

    Sample competing[] = {
        {{300, 0, 28}, 130.50f, 80, 0, learning.rgb},
        {{-280, 0, 28}, 130.53f, 80, 0, learning.rgb},
    };
    assert(tracker.NeedsFullAimTrace(130.3, competing));
    assert(tracker.Update(130.3, competing, eye, forward));
    assert(tracker.ShouldSuppress(competing[0], 130.3));
    assert(!tracker.ShouldSuppress(competing[1], 130.3));

    // A competing light stays visible when the selected light is gone.
    assert(tracker.Update(130.51, {&competing[1], 1}, eye, forward));
    assert(!tracker.ShouldSuppress(competing[1], 130.51));

    // Even a current ray can be ambiguous when it passes through both lights.
    competing[0] = {{300, 0, 28}, 130.77f, 80, 0, learning.rgb};
    competing[1] = {{560, 0, 28}, 130.79f, 80, 0, learning.rgb};
    assert(tracker.Update(130.6, competing, eye, forward));
    assert(!tracker.ShouldSuppress(competing[0], 130.6));
    assert(!tracker.ShouldSuppress(competing[1], 130.6));

    tracker.OnHudState(130.8, false);
    close[0].die = 131.0f;
    assert(!tracker.Update(130.85, {close, 1}, eye, turned));
    assert(!tracker.ShouldSuppress(close[0], 130.85));
    tracker.OnHudState(130.9, true);
    assert(tracker.Update(130.9, {close, 1}, eye, turned));
    assert(tracker.ShouldSuppress(close[0], 130.9));

    // A client-time rewind clears the profile as well as the HUD state.
    tracker.OnHudState(1, true);
    close[0].die = 1.2f;
    assert(tracker.NeedsFullAimTrace(1, {close, 1}));
    assert(tracker.Update(1, {close, 1}, eye, turned));
    assert(!tracker.ShouldSuppress(close[0], 1));
}

static void TestLearnedProfileCompensatesForDecay()
{
    Tracker tracker;
    tracker.OnHudState(140, true);
    Sample light = {{260, 0, 28}, 140.2f, 80, 100, 0xffffff};
    assert(tracker.Update(140, {&light, 1}, eye, forward));
    light.die    = 140.29f;
    light.radius = 79;
    assert(tracker.Update(140.1, {&light, 1}, eye, forward));

    light = {{12, 0, 28}, 140.4f, 75, 100, 0xffffff};
    assert(!tracker.NeedsFullAimTrace(140.25, {&light, 1}));
    assert(tracker.Update(140.25, {&light, 1}, eye, turned));
    assert(tracker.ShouldSuppress(light, 140.25));
}

int main()
{
    TestImpulseAndRepeatedRefreshes();
    TestHudAndClientTimeReset();
    TestRejectedLights();
    TestOverlappingSamplesDuringTurn(0);
    TestOverlappingSamplesDuringTurn(100);
    TestFlashlightSurvivesMissingRefresh();
    TestLateOverlapDoesNotRenewBeam();
    TestHudStateWithoutPointLights();
    TestAnonymousStreamResumesOnMatchingRefreshes();
    TestCloseWallImpactPreservesOtherLights();
    TestPlayerOriginAtEarlierAim();
    TestLearnedProfileUsesAimOnlyForCompetingLights();
    TestLearnedProfileCompensatesForDecay();
}
