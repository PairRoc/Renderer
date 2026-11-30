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

    assert(!tracker.Select(10, lights, eye, forward));
    tracker.OnImpulse(10);
    tracker.OnHudState(10, false);
    assert(!tracker.Select(10, lights, eye, forward));
    assert(!tracker.Select(10.06, lights, eye, forward));

    lights[1] = {{259, 0, 28}, 10.3f, 80, 0, 0xd8c080};
    assert(!tracker.Select(10.1, lights, eye, forward));
    assert(!tracker.Select(10.14, lights, eye, forward));

    lights[2]        = {{263, 0, 28}, 10.4f, 80, 0, 0xd8c080};
    const auto match = tracker.Select(10.2, lights, eye, forward);
    assert(match && match->index == 2 && match->reach == 343);
    assert(tracker.ShouldSuppress(lights[1], 10.2));

    // A different effect that reuses the slot must still render as a point.
    lights[1].origin[1] = 60;
    assert(!tracker.ShouldSuppress(lights[1], 10.2));

    const auto held = tracker.Select(10.25, lights, eye, turned);
    assert(held && held->index == 2 && held->reach == 343);

    // A fresh sample can follow the local aim as it turns.
    lights[0]        = {{0, 260, 28}, 10.5f, 80, 0, 0xd8c080};
    const auto moved = tracker.Select(10.3, lights, eye, turned);
    assert(moved && moved->index == 0);
    assert(!tracker.Select(10.51, lights, eye, turned));

    // A gap stops the previous sequence even when later points look similar.
    lights[0].die = 12.2f;
    assert(!tracker.Select(12, lights, eye, turned));
}

static void TestHudAndClientTimeReset()
{
    Tracker tracker;
    Sample  light = {{200, 0, 28}, 25.2f, 100, 30, 0xa8e0ff};
    tracker.OnHudState(25, true);
    assert(!tracker.Select(25, {&light, 1}, eye, forward));

    light.die = 25.3f;
    assert(tracker.Select(25.1, {&light, 1}, eye, forward));

    tracker.OnHudState(25.11, false);
    assert(!tracker.Select(25.12, {&light, 1}, eye, forward));
    assert(tracker.ShouldSuppress(light, 25.12));
    assert(!tracker.ShouldSuppress(light, 25.31));

    tracker.OnHudState(25.2, true);
    light.die = 1.2f;
    assert(!tracker.Select(1, {&light, 1}, eye, forward));
    light.die = 1.3f;
    assert(!tracker.Select(1.1, {&light, 1}, eye, forward));
}

static void TestRejectedLights()
{
    Tracker tracker;
    tracker.OnHudState(50, true);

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
        assert(!tracker.Select(50 + i * 0.05, lights, eye, forward));
        for (auto& light : lights)
        {
            assert(!tracker.ShouldSuppress(light, 50.2));
            light.die += 0.05f;
        }
    }

    Sample light = {{250, 0, 28}, 50.3f, 80, 0, 0xcccccc};
    assert(!tracker.Select(50.15, {&light, 1}, eye, forward));
    light.die = 50.4f;
    light.rgb = 0x00aaff;
    assert(!tracker.Select(50.2, {&light, 1}, eye, forward));
    tracker.ClearSamples();
    assert(!tracker.ShouldSuppress(light, 50.2));
}

static void TestOverlappingSamplesDuringTurn(float decay)
{
    Tracker tracker;
    Sample  lights[] = {
        {{256, 0, 28}, 30.2f, 80, decay, 0xd8c080},
        {},
        {},
        {},
        {},
    };
    tracker.OnHudState(30, true);
    assert(!tracker.Select(30, lights, eye, forward));

    // Two refreshes arrive between rendered frames. An older spot lies just
    // outside the current aim tolerance but close to the tracked endpoint.
    lights[1]        = {{259, 0, 28}, 30.3f, 80, decay, 0xd8c080};
    lights[2]        = {{258, 37, 28}, 30.25f, 80 - 0.05f * decay, decay, 0xd8c080};
    lights[3]        = {{258, 96, 28}, 30.25f, 80 - 0.05f * decay, decay, 0xd8c080};
    lights[4]        = {{258, 37, 28}, 30.25f, 120, decay, 0xd8c080};
    const auto match = tracker.Select(30.1, lights, eye, forward);
    assert(match && match->index == 1);
    assert(tracker.ShouldSuppress(lights[2], 30.1));
    assert(!tracker.ShouldSuppress(lights[3], 30.1));
    assert(!tracker.ShouldSuppress(lights[4], 30.1));

    lights[0]        = {{0, 256, 28}, 30.4f, 80, decay, 0xd8c080};
    lights[4]        = {{258, -34, 28}, 30.32f, 80 + 0.02f * decay, decay, 0xd8c080};
    const auto moved = tracker.Select(30.2, lights, eye, turned);
    assert(moved && moved->index == 0);
    assert(tracker.ShouldSuppress(lights[2], 30.2));
    assert(tracker.ShouldSuppress(lights[4], 30.2));

    // Reusing the newest slot can leave a previously identified point alive.
    // If there is no cone this frame, it must still stay hidden until expiry.
    lights[0] = {};
    assert(!tracker.Select(30.21, lights, eye, turned));
    assert(tracker.ShouldSuppress(lights[2], 30.21));
    assert(tracker.ShouldSuppress(lights[2], lights[2].die));
    assert(!tracker.ShouldSuppress(lights[2], 30.26));
}

int main()
{
    TestImpulseAndRepeatedRefreshes();
    TestHudAndClientTimeReset();
    TestRejectedLights();
    TestOverlappingSamplesDuringTurn(0);
    TestOverlappingSamplesDuringTurn(100);
}
