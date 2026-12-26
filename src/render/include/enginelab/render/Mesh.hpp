#pragma once

#include <enginelab/render/Math3D.hpp>

#include <cstdint>
#include <vector>

namespace enginelab::render {

struct MeshVertex final {
    Vec3 position;
    Vec3 normal;
};

/** Indexed triangle list. Builders append, so one mesh can hold several primitives. */
struct Mesh final {
    std::vector<MeshVertex> vertices;
    std::vector<std::uint32_t> indices;

    [[nodiscard]] bool empty() const noexcept { return indices.empty(); }
};

struct Vec2 final {
    float x {};
    float y {};
};

/** Cylinder or cone along local +Y, from y = 0 to y = height, placed by `frame`. */
void appendCylinder(Mesh&, const Mat4& frame, float bottomRadius, float topRadius, float height,
                    int segments, bool capBottom = true, bool capTop = true);
/** The pleated wall of a cone along local +Y (an air filter's element), from
    y = 0 to y = height, its folds between the given radii and `depth` of them
    inside. Open at both ends. */
void appendPleatedCone(Mesh&, const Mat4& frame, float bottomRadius, float topRadius, float height, int pleats,
                       float depth);
/** Axis-aligned box centred on the frame origin. */
void appendBox(Mesh&, const Mat4& frame, Vec3 size);
/** Ring around local +Y, in the local XZ plane. */
void appendTorus(Mesh&, const Mat4& frame, float ringRadius, float tubeRadius, int segments, int tubeSegments);
/** Sphere centred on the frame origin. */
void appendSphere(Mesh&, const Mat4& frame, float radius, int segments, int rings);
/** Tube swept along a polyline with parallel-transported frames. `radii` is
    either one radius for the whole tube or one radius per point. */
void appendTube(Mesh&, const std::vector<Vec3>& points, const std::vector<float>& radii,
                int radialSegments, bool capStart = false, bool capEnd = false);
/** Prism from the convex hull of `outline` (local XY), extruded from z = -depth/2
    to z = +depth/2 and placed by `frame`. A flank whose sides turn by under
    25 degrees at a time is lit as one curve. */
void appendConvexExtrusion(Mesh&, const Mat4& frame, std::vector<Vec2> outline, float depth);

/** A closed outline, counter-clockwise, with the outward normal at each point. */
struct Outline final {
    std::vector<Vec2> points;
    std::vector<Vec2> normals;
    /** Its tightest outward corner's radius: how far it can be inset. */
    float cornerRadius {};
};
/** `polygon` (simple, either way round) with its corners rounded to `radius`,
    or as much of it as their sides leave room for. */
[[nodiscard]] Outline roundedOutline(std::vector<Vec2> polygon, float radius, int stepsPerQuarter = 4);
/** Prism from `outline` (local XY), z = -depth/2 to depth/2, its two ends'
    edges rounded over `bevel` (at most the outline's own corners), placed by
    `frame`. It stays within the sharp prism. */
void appendRoundedExtrusion(Mesh&, const Mat4& frame, const Outline& outline, float depth, float bevel,
                            int bevelSteps = 3);
/** Box centred on the frame origin, every edge and corner rounded. */
void appendRoundedBox(Mesh&, const Mat4& frame, Vec3 size, float radius, int stepsPerQuarter = 3);

/** Smooth Catmull-Rom curve through `controls`, sampled `samplesPerSpan` times per span. */
[[nodiscard]] std::vector<Vec3> catmullRom(const std::vector<Vec3>& controls, int samplesPerSpan);
/** Total length of a polyline. */
[[nodiscard]] float polylineLength(const std::vector<Vec3>& points) noexcept;

} // namespace enginelab::render
