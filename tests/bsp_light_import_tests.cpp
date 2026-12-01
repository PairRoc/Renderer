#include "../src/bsp_light_import.h"
#include <cassert>

using BspLightImport::Convert;
using BspLightImport::Entity;
using BspLightImport::Type;
using BspLightImport::Vector;

static void TestPointLight()
{
    Entity entity{};
    entity.classname = "light";
    entity.origin    = "128 -24 +56";
    entity.light     = "255 128 0 200";
    auto light       = Convert(entity);
    assert(light && light->type == Type::Point);
    assert((light->origin == Vector{128, -24, 56}));
    assert(light->color[0] == 1 && light->color[2] == 0);
    assert(std::abs(light->color[1] - 128.0f / 255) < 0.0001f && light->power == 200);
    assert(light->diffuse < 0.5f && light->range > 400);

    entity.fade      = "4";
    const auto faded = Convert(entity);
    assert(faded && faded->range == light->range * 0.5f);

    entity.light = "25";
    light        = Convert(entity);
    assert((light && light->color == Vector{1, 1, 1} && light->power == 25));
    entity.light = "40 80 160";
    light        = Convert(entity);
    assert((light && light->color == Vector{0.25f, 0.5f, 1} && light->power == 160));
}

static void TestSpotDirection()
{
    Entity entity{};
    entity.classname = "light_spot";
    entity.origin    = "10 20 96";
    entity.light     = "200";
    entity.pitch     = "30";
    entity.angle     = "45";
    entity.innerCone = "15";
    entity.outerCone = "30";
    const auto aimed = Convert(entity, Vector{10, 20, 0});
    assert((aimed && aimed->type == Type::Spot && aimed->angles == Vector{90, 0, 0}));
    assert(std::abs(aimed->coneAngle - std::numbers::pi_v<float> / 6) < 0.0001f);

    const auto untargeted = Convert(entity);
    assert((untargeted && untargeted->angles == Vector{-30, 45, 0}));
    entity.angle = "-2";
    assert(Convert(entity)->angles[0] == 90);
    entity.angle = "-1";
    assert(Convert(entity)->angles[0] == -90);

    entity.classname = "light";
    assert(Convert(entity, Vector{10, 20, 0})->type == Type::Spot);
}

static void TestSunFitsMapBounds()
{
    Entity entity{};
    entity.classname = "light_environment";
    entity.light     = "255 220 180 200";
    entity.angles    = "-60 125 0";
    const auto light = Convert(entity);
    assert((light && light->type == Type::Directional && light->angles == Vector{60, 125, 0}));

    const Vector mins{-4700, 340, -440};
    const Vector maxs{1300, 1340, 560};
    const auto   projection = BspLightImport::FitSunProjection(mins, maxs);
    assert((projection && projection->center == Vector{-1700, 840, 60}));
    assert(projection->width > std::hypot(6000, 1000, 1000));
    assert(projection->halfDepth > 2048);
    assert(!BspLightImport::FitSunProjection(maxs, mins));
}

static void TestSkipUnsupportedInputs()
{
    Entity entity{};
    entity.classname = "light";
    entity.origin    = "0 10 20";
    entity.light     = "100";
    entity.style     = "10";
    assert(!Convert(entity));
    entity.style      = "0";
    entity.targetname = "switchable";
    assert(!Convert(entity));
    entity.targetname = {};
    entity.spawnflags = "1";
    assert(!Convert(entity));
    entity.spawnflags = "2";
    assert(Convert(entity));

    for (const auto bad : {"", "nan", "-100", "0 0 0 100", "255 255", "200 broken", "255 255 255 200 0"})
    {
        entity.light = bad;
        assert(!Convert(entity));
    }
    entity.light  = "100";
    entity.origin = "bad origin";
    assert(!Convert(entity));
    entity.origin    = "0 0 0";
    entity.classname = "worldspawn";
    assert(!Convert(entity));
}

int main()
{
    TestPointLight();
    TestSpotDirection();
    TestSunFitsMapBounds();
    TestSkipUnsupportedInputs();
}
