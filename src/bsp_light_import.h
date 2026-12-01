#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <optional>
#include <string_view>

namespace BspLightImport
{
using Vector = std::array<float, 3>;

enum class Type
{
    Point,
    Spot,
    Directional,
};

struct Entity
{
    std::string_view classname;
    std::string_view origin;
    std::string_view light;
    std::string_view target;
    std::string_view targetname;
    std::string_view style;
    std::string_view spawnflags;
    std::string_view angles;
    std::string_view angle;
    std::string_view pitch;
    std::string_view innerCone;
    std::string_view outerCone;
    std::string_view fade;
};

struct Light
{
    Type   type{};
    Vector origin{};
    Vector angles{};
    Vector color{};
    float  power{};
    float  diffuse{};
    float  range{};
    float  coneAngle{};
};

struct SunProjection
{
    Vector center{};
    float  width{};
    float  halfDepth{};
};

inline std::string_view Trim(std::string_view value)
{
    constexpr auto space = " \t\r\n";
    const auto     first = value.find_first_not_of(space);
    if (first == std::string_view::npos)
        return {};
    return value.substr(first, value.find_last_not_of(space) - first + 1);
}

template <std::size_t N>
inline std::size_t ReadNumbers(std::string_view value, std::array<float, N>& numbers)
{
    std::size_t count = 0;
    for (value = Trim(value); !value.empty(); value = Trim(value))
    {
        if (count == N)
            return 0;
        if (value.front() == '+')
            value.remove_prefix(1);
        if (value.empty())
            return 0;

        const char* end    = value.data() + value.size();
        const auto  result = std::from_chars(value.data(), end, numbers[count]);
        if (result.ec != std::errc{} || !std::isfinite(numbers[count]) ||
            (result.ptr != end && std::string_view{" \t\r\n"}.find(*result.ptr) == std::string_view::npos))
            return 0;
        value.remove_prefix(static_cast<std::size_t>(result.ptr - value.data()));
        ++count;
    }
    return count;
}

inline std::optional<Vector> ReadVector(std::string_view value)
{
    Vector vector{};
    if (ReadNumbers(value, vector) != vector.size())
        return std::nullopt;
    return vector;
}

inline float ReadScalar(std::string_view value, float fallback)
{
    std::array<float, 1> number{};
    return ReadNumbers(value, number) == 1 ? number.front() : fallback;
}

inline bool IsConstant(const Entity& entity)
{
    if (!entity.targetname.empty() || ReadScalar(entity.style, entity.style.empty() ? 0 : 1) != 0)
        return false;
    const auto flags = Trim(entity.spawnflags);
    if (flags.empty())
        return true;
    unsigned int value{};
    const char*  end    = flags.data() + flags.size();
    const auto   result = std::from_chars(flags.data(), end, value);
    return result.ec == std::errc{} && result.ptr == end && !(value & 1);
}

inline Vector LightAngles(const Entity& entity, const std::optional<Vector>& origin, const std::optional<Vector>& target)
{
    constexpr double toDegrees = 180 / std::numbers::pi;
    if (origin && target)
    {
        const double x          = double((*target)[0]) - (*origin)[0];
        const double y          = double((*target)[1]) - (*origin)[1];
        const double z          = double((*target)[2]) - (*origin)[2];
        const double horizontal = std::hypot(x, y);
        if (horizontal > 0 || z != 0)
            return {static_cast<float>(std::atan2(-z, horizontal) * toDegrees), static_cast<float>(std::atan2(y, x) * toDegrees), 0};
    }

    const auto  angles = ReadVector(entity.angles).value_or(Vector{});
    const float yaw    = ReadScalar(entity.angle, 0);
    if (yaw == -1)
        return {-90, 0, 0};
    if (yaw == -2)
        return {90, 0, 0};

    // RAD's light elevation is positive upward. Renderer pitch is positive down.
    const float pitch = ReadScalar(entity.pitch, 0);
    return {-std::remainder(pitch != 0 ? pitch : angles[0], 360.0f),
            std::remainder(yaw != 0 ? yaw : angles[1], 360.0f), 0};
}

inline std::optional<Light> Convert(const Entity& entity, const std::optional<Vector>& target = {})
{
    if ((entity.classname != "light" && entity.classname != "light_spot" && entity.classname != "light_environment") ||
        !IsConstant(entity))
        return std::nullopt;

    Light      light{};
    const auto origin = ReadVector(entity.origin);
    if (entity.classname == "light_environment")
        light.type = Type::Directional;
    else if (entity.classname == "light_spot" || !entity.target.empty() || target)
        light.type = Type::Spot;
    if (light.type != Type::Directional && !origin)
        return std::nullopt;
    light.origin = origin.value_or(Vector{});

    // RAD accepts uniform brightness, RGB intensities, or RGB plus brightness.
    std::array<float, 4> values{};
    const std::size_t    count = ReadNumbers(entity.light, values);
    if (count == 1)
        values[1] = values[2] = values[0];
    else if (count != 3 && count != 4)
        return std::nullopt;
    if (values[0] < 0 || values[1] < 0 || values[2] < 0)
        return std::nullopt;

    const float peak  = (std::max)({values[0], values[1], values[2]});
    const float power = count == 4 ? (peak / 255.0f) * values[3] : peak;
    if (!(power > 0 && std::isfinite(power)))
        return std::nullopt;
    light.color = {values[0] / peak, values[1] / peak, values[2] / peak};
    light.power = power;
    // A modest direct contribution leaves the BSP lightmap as the base.
    light.diffuse = (std::min)(power / 768.0f, 0.5f);

    if (light.type != Type::Point)
        light.angles = LightAngles(entity, origin, target);
    if (light.type != Type::Directional)
    {
        const float fade = ReadScalar(entity.fade, 1);
        light.range      = static_cast<float>(std::clamp(32 * std::sqrt(double(power) / (fade > 0 ? fade : 1)), 96.0, 1024.0));
    }
    if (light.type == Type::Spot)
    {
        const float inner     = ReadScalar(entity.innerCone, 0);
        const float outer     = ReadScalar(entity.outerCone, 0);
        const float halfAngle = (std::max)(inner > 0 ? inner : 10.0f, outer);
        light.coneAngle       = std::clamp(halfAngle, 1.0f, 89.0f) * (std::numbers::pi_v<float> / 180);
    }
    return light;
}

inline std::optional<SunProjection> FitSunProjection(const Vector& mins, const Vector& maxs)
{
    SunProjection projection{};
    Vector        extent{};
    for (std::size_t i = 0; i < extent.size(); ++i)
    {
        if (!std::isfinite(mins[i]) || !std::isfinite(maxs[i]) || maxs[i] < mins[i])
            return std::nullopt;
        extent[i]            = maxs[i] - mins[i];
        projection.center[i] = mins[i] + extent[i] * 0.5f;
    }

    // A sphere around the BSP bounds encloses it from any sun direction.
    const float diagonal = std::hypot(extent[0], extent[1], extent[2]);
    if (!(diagonal > 0 && std::isfinite(diagonal)))
        return std::nullopt;
    projection.width     = diagonal + 128;
    projection.halfDepth = projection.width * 0.5f;
    return projection;
}
} // namespace BspLightImport
