// SPDX-License-Identifier: GPL-3.0-or-later
#include "physics/shape_sweeps.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>

#include "animation/anim_math.h"
#include "physics/contact.h"
#include "physics/overlaps.h"
#include "physics/segment_kernels.h"
#include "physics/shapes.h"

namespace coney::physics {

namespace {

using anim::Vec3;

// A squared length or move below this is no length (`0x358637bd`).
constexpr float kTiny = 1e-6F;
// A unit direction within this of the capsule's axis runs along it (`0x3f7fffef`).
constexpr float kParallel = 0.99999899F;
// The capsule pair's start case: the slide is half of the overlap plus this (`0x3d4ccccd`).
constexpr float kSlideMargin = 0.05F;
// The other body's type mask bit that skips the capsule pair's height test.
constexpr std::uint32_t kTypeNoHeightTest = 0x200;
// The capsule pair's start case without a direction across the ground (`0x00511730`).
constexpr Vec3 kSlideFallback{0.0F, 1.0F, 0.0F};
// The capsule pair's start-case normal (`0x00511740`).
constexpr Vec3 kUp{0.0F, 0.0F, 1.0F};

// @coney-only helper: the VU0 dot product as the original sums it, (x·x + y·y) + z·z.
float dot3(Vec3 a, Vec3 b) { return ((a.x * b.x) + (a.y * b.y)) + (a.z * b.z); }

// @coney-only `v` times rsqrt(v·v). Coney's choice: a zero vector gives (0, 0, 0); the EE's gives 0 × FLT_MAX.
Vec3 unitOrZero(Vec3 v) {
    const float lengthSq = dot3(v, v);
    return lengthSq > 0.0F ? anim::scale(v, 1.0F / std::sqrt(lengthSq)) : Vec3{};
}

// @coney-only helper: `v` with w 1, as the sweeps write their normals and points.
Vec4 withW1(Vec3 v) { return pointW1(v); }

// @coney-only helper: the negation of x, y and z, as the mirrors pass the move.
Vec3 negated(Vec3 v) { return Vec3{-v.x, -v.y, -v.z}; }

// @coney-only helper: stores one root of a kernel. Coney's choice: the original also stores a vector per root,
// always (0, 0, 0, 1) from 0x005116c0, which nothing reads; it is not kept.
void append(SweepRoots& hits, float t) {
    hits.t.at(static_cast<std::size_t>(hits.count)) = t;
    ++hits.count;
}

// The root filter of the sphere pairs: from the last root to the first, each outside [0, 1] is removed and the rest
// shifted down, so the first kept is the first stored that lies within the move.
// @orig 0x003440d0 PhysicsSweep_SphereSphere (unknown)
// @orig 0x00345670 PhysicsSweep_SphereCapsule (unknown)
void keepWithinMove(SweepRoots& hits) {
    for (int i = hits.count - 1; i >= 0; --i) {
        const float t = hits.t.at(static_cast<std::size_t>(i));
        if (t < 0.0F || t > 1.0F) {
            for (int j = i; j < hits.count - 1; ++j) {
                hits.t.at(static_cast<std::size_t>(j)) = hits.t.at(static_cast<std::size_t>(j) + 1);
            }
            --hits.count;
        }
    }
}

} // namespace

bool sweepPointSphereRoots(SweepRoots& hits, Vec3 point, Vec3 move, Vec3 centre, float radius) {
    // 1. The start: within the radius (touching too) is a root at 0.
    const Vec3 d = anim::subtract(centre, point);
    const float c = dot3(d, d) - (radius * radius);
    const float b = dot3(move, d);
    const float twoB = b + b;
    if (c <= 0.0F) {
        append(hits, 0.0F);
        return true;
    }
    // 2. No move, no root.
    const float a = dot3(move, move);
    if (std::fabs(a) < kTiny) {
        return false;
    }
    // 3. The quadratic's roots, smaller first, unclamped.
    const float discriminant = (twoB * twoB) - (a * c * 4.0F);
    if (discriminant > 0.0F) {
        const float s = std::sqrt(discriminant);
        float first = (-twoB - s) / (a + a);
        float second = (-twoB + s) / (a + a);
        if (second <= first) {
            std::swap(first, second);
        }
        append(hits, first);
        append(hits, second);
        return true;
    }
    if (discriminant != 0.0F) {
        return false;
    }
    append(hits, -twoB / (a + a));
    return true;
}

bool sweepCircles(float r1, float r2, float& t0, float& t1, Vec3 c1, Vec3 c2, Vec3 move, bool closingOnly) {
    // 1. A move that does not close in, when asked.
    const Vec3 d = anim::subtract(c1, c2);
    const float b = dot3(move, d);
    if (closingOnly && b >= 0.0F) {
        return false;
    }
    // 2. Already touching: the whole move.
    const float reach = r1 + r2;
    const float c = dot3(d, d) - (reach * reach);
    if (c <= 0.0F) {
        t0 = 0.0F;
        t1 = 1.0F;
        return true;
    }
    // 3. The two touching times, in order.
    const float twoB = b + b;
    const float a = dot3(move, move);
    const float discriminant = (twoB * twoB) - (a * c * 4.0F);
    if (discriminant > 0.0F) {
        const float lower = (-twoB - std::sqrt(discriminant)) / (a + a);
        const float upper = (-twoB + std::sqrt(discriminant)) / (a + a);
        t0 = upper <= lower ? upper : lower;
        t1 = upper <= lower ? lower : upper;
        return true;
    }
    if (discriminant != 0.0F) {
        return false;
    }
    t0 = -twoB / (a + a);
    t1 = t0;
    return true;
}

bool intervalsSeparated(float& lo, float& hi, float maxT, float v, float a0, float a1, float b0, float b1) {
    // The time `hi` is narrowed to: when the moving interval has passed the fixed one.
    float leave = 0.0F;
    if (b1 < a0) {
        // 1. Below, rising: it enters when its top reaches the bottom.
        if (v <= 0.0F) {
            return true;
        }
        const float enter = (a0 - b1) * (1.0F / v);
        if (lo < enter) {
            lo = enter;
        }
        if (maxT < lo) {
            return true;
        }
        leave = (a1 - b0) * (1.0F / v);
    } else if (b0 <= a1) {
        // 2. Overlapping already: only the leaving time narrows, and a still interval resets the times.
        if (v > 0.0F) {
            leave = (a1 - b0) / v;
        } else if (v >= 0.0F) {
            lo = 0.0F;
            hi = 1.0F;
            return false;
        } else {
            leave = (a0 - b1) / v;
        }
    } else {
        // 3. Above, falling: it enters when its bottom reaches the top.
        if (v >= 0.0F) {
            return true;
        }
        const float enter = (a1 - b0) * (1.0F / v);
        if (lo < enter) {
            lo = enter;
        }
        if (maxT < lo) {
            return true;
        }
        leave = (a0 - b1) * (1.0F / v);
    }
    if (leave < hi) {
        hi = leave;
    }
    return hi < lo;
}

void perpendicularBasis(Vec3 w, Vec3& u, Vec3& v) {
    // `u` lies across the larger of w's horizontal components, so its length is never near 0.
    if (std::fabs(w.y) <= std::fabs(w.x)) {
        const float k = 1.0F / std::sqrt((w.x * w.x) + (w.z * w.z));
        u = Vec3{-w.z * k, 0.0F, w.x * k};
    } else {
        const float k = 1.0F / std::sqrt((w.y * w.y) + (w.z * w.z));
        u = Vec3{0.0F, w.z * k, -w.y * k};
    }
    v = anim::cross(w, u);
}

bool sweepRayCapsuleRoots(SweepRoots& hits, Vec3 origin, Vec3 direction, Vec3 start, Vec3 axis, float radius) {
    // 1. The capsule's frame: W along the axis, U and V across it; the ray's direction and start in it.
    const float length = std::sqrt(dot3(axis, axis));
    const Vec3 w = anim::scale(axis, 1.0F / length);
    Vec3 u;
    Vec3 v;
    perpendicularBasis(w, u, v);
    Vec3 dir{dot3(u, direction), dot3(v, direction), dot3(w, direction)};
    const float dirLength = std::sqrt(dot3(dir, dir));
    const float inv = 1.0F / dirLength;
    dir = anim::scale(dir, inv);
    const Vec3 rel = anim::subtract(origin, start);
    const Vec3 p{dot3(u, rel), dot3(v, rel), dot3(w, rel)};
    const float rr = radius * radius;
    // 2. Along the axis: the entry and exit through the two ends, a falling ray's first root the entry negated (the
    // original's sign slip, kept: docs/research/physics-bodies.md#u11-sphere-capsule-kernel).
    if (std::fabs(dir.z) >= kParallel || dirLength < kTiny) {
        const float g = dot3(direction, axis);
        const float q = (rr - (p.x * p.x)) - (p.y * p.y);
        if (g < 0.0F && q >= 0.0F) {
            append(hits, (p.z + std::sqrt(q)) * inv);
            append(hits, ((length - p.z) + std::sqrt(q)) * inv);
            return true;
        }
        if (g <= 0.0F || q < 0.0F) {
            return false;
        }
        append(hits, -(p.z + std::sqrt(q)) * inv);
        append(hits, ((length - p.z) + std::sqrt(q)) * inv);
        return true;
    }
    // 3. The side: the infinite cylinder's roots whose point lies between the ends. A miss here misses the caps too.
    float b = (p.x * dir.x) + (p.y * dir.y);
    float c = ((p.x * p.x) + (p.y * p.y)) - rr;
    const float a = (dir.x * dir.x) + (dir.y * dir.y);
    const float side = (b * b) - (a * c);
    if (side < 0.0F) {
        return false;
    }
    auto betweenEnds = [&](float s) {
        const float z = p.z + (s * dir.z);
        return 0.0F <= z && z <= length;
    };
    if (side > 0.0F) {
        for (const float sign : {-1.0F, 1.0F}) {
            const float s = (-b + (sign * std::sqrt(side))) * (1.0F / a);
            if (betweenEnds(s)) {
                append(hits, s * inv);
            }
        }
        if (hits.count == 2) {
            return true;
        }
    } else if (const float s = -b / a; betweenEnds(s)) {
        append(hits, s * inv);
        return true;
    }
    // 4-5. The bottom end's sphere, then the top end's, each root kept on its own side of the end, until two are kept.
    auto capRoots = [&](float cb, float cc, auto onCap) {
        const float disc = (cb * cb) - cc;
        if (disc > 0.0F) {
            for (const float sign : {-1.0F, 1.0F}) {
                const float s = -cb + (sign * std::sqrt(disc));
                if (onCap(p.z + (s * dir.z))) {
                    append(hits, s * inv);
                    if (hits.count == 2) {
                        return true;
                    }
                }
            }
        } else if (disc == 0.0F && onCap(p.z + (-cb * dir.z))) {
            append(hits, -cb * inv);
            if (hits.count == 2) {
                return true;
            }
        }
        return false;
    };
    c = c + (p.z * p.z);
    b = b + (p.z * dir.z);
    if (capRoots(b, c, [](float z) { return z <= 0.0F; })) {
        return true;
    }
    const float bTop = b - (dir.z * length);
    const float cTop = c + (length * (length - (p.z + p.z)));
    if (capRoots(bTop, cTop, [length](float z) { return length <= z; })) {
        return true;
    }
    return hits.count != 0;
}

bool sweepSphereSphere(Contact& contact, const Sphere& own, const Sphere& other, Vec3 move) {
    // 1. The own centre moving against the other's, the radii summed; then the roots within the move.
    SweepRoots hits;
    if (!sweepPointSphereRoots(hits, other.centre, move, own.centre, own.radius + other.radius)) {
        return false;
    }
    keepWithinMove(hits);
    if (hits.count == 0) {
        return false;
    }
    // 2. The normals from the centres at the start of the move, not at the contact.
    const float f = hits.t[0];
    const Vec3 n = unitOrZero(anim::subtract(other.centre, own.centre));
    contact.halves[0].normal = withW1(n);
    contact.halves[1].normal = withW1(negated(n));
    contact.fraction = f;
    contact.flags = 0;
    contact.point = withW1(anim::add(anim::scale(move, f), own.centre));
    return true;
}

bool sweepCapsuleCapsule(Contact& contact, const Capsule& own, const Capsule& other, Vec3 move,
                         std::uint32_t otherTypeMask) {
    // 1. Across the ground: the circles must meet within the move. A capsule coming down from above also meets one it
    // moves away from (no closing-in test).
    const Vec3 c1{own.base.x, own.base.y, 0.0F};
    const Vec3 c2{other.base.x, other.base.y, 0.0F};
    const Vec3 across{move.x, move.y, 0.0F};
    const bool descendingFromAbove = move.z <= -kTiny && own.base.z > other.base.z;
    float t0 = 0.0F;
    float t1 = 0.0F;
    if (!sweepCircles(own.radius, other.radius, t0, t1, c1, c2, across, !descendingFromAbove)) {
        return false;
    }
    if (t0 > 1.0F || t0 < 0.0F) {
        return false;
    }
    // 2. The heights, swapped as the original passes them: the other's base with the own height against the own base
    // with the other's height. Skipped for an other body whose type mask has 0x200.
    float lo = 0.0F;
    float hi = 1.0F;
    if ((otherTypeMask & kTypeNoHeightTest) == 0 &&
        intervalsSeparated(lo, hi, 1.0F, move.z, other.base.z, other.base.z + own.height, own.base.z,
                           own.base.z + other.height)) {
        return false;
    }
    // 3. The start case: coming down onto the other, already within reach across the ground. The normal turns up and
    // half the overlap (plus 0.025 m) is kept as a slide away from it.
    Vec3 normalSource = anim::subtract(c1, c2);
    std::uint32_t flags = 0;
    if (t0 < kTiny && move.z <= -kTiny && other.base.z <= own.base.z) {
        const float apartSq = dot3(normalSource, normalSource);
        float overlap = own.radius + other.radius;
        Vec3 away = kSlideFallback;
        if (apartSq < kTiny) {
            const float acrossSq = dot3(across, across);
            if (acrossSq >= kTiny) {
                away = anim::scale(across, 1.0F / std::sqrt(acrossSq));
            }
        } else {
            const float apart = std::sqrt(apartSq);
            overlap = overlap - apart;
            away = anim::scale(normalSource, 1.0F / apart);
        }
        setXyz(contact.slide, anim::scale(away, (overlap + kSlideMargin) * 0.5F));
        flags = kContactStoreSlide;
        normalSource = kUp;
    }
    // 4. The fraction is the later entry; the circles' exit `t1` is never compared with the heights' entry.
    const Vec3 n = unitOrZero(normalSource);
    const float f = lo < t0 ? t0 : lo;
    contact.halves[1].normal = withW1(n);
    contact.halves[0].normal = withW1(negated(n));
    contact.fraction = f;
    contact.flags = flags;
    contact.point = withW1(anim::add(anim::scale(move, f), own.base));
    return true;
}

bool sweepSphereCapsule(Contact& contact, const Sphere& own, const Capsule& other, Vec3 move) {
    // 1. The sphere's centre against the capsule grown by its radius, the rounded ends inside the capsule's height.
    const Vec3 start{other.base.x, other.base.y, other.base.z + other.radius};
    const Vec3 axis{0.0F, 0.0F, (other.height - other.radius) - other.radius};
    SweepRoots hits;
    if (!sweepRayCapsuleRoots(hits, own.centre, move, start, axis, other.radius + own.radius)) {
        return false;
    }
    keepWithinMove(hits);
    if (hits.count == 0) {
        return false;
    }
    // 2. The normal from the sphere's start centre to the capsule's mid-height: into the capsule.
    const float f = hits.t[0];
    const Vec3 mid{other.base.x, other.base.y, other.base.z + (0.5F * other.height)};
    const Vec3 n = unitOrZero(anim::subtract(mid, own.centre));
    contact.flags = 0;
    contact.fraction = f;
    contact.point = withW1(anim::add(anim::scale(move, f), own.centre));
    contact.halves[0].normal = withW1(negated(n));
    contact.halves[1].normal = withW1(n);
    return true;
}

bool sweepCapsuleSphere(Contact& contact, const Capsule& own, const Sphere& other, Vec3 move) {
    // The sphere moving the other way against the capsule, then the halves swapped; the point stays the sphere's.
    if (!sweepSphereCapsule(contact, other, own, negated(move))) {
        return false;
    }
    std::swap(contact.halves[0], contact.halves[1]);
    return true;
}

bool sweepSphereSegment(Contact& contact, const Sphere& own, const Segment& other, Vec3 move) {
    // 1. The closest approach of the centre's path to the segment.
    const Vec3 along = anim::subtract(other.end, other.start);
    const Vec3 rel = anim::subtract(own.centre, other.start);
    const SegmentParams closest = segmentClosestPoints(move, along, rel);
    const Vec3 gap = anim::subtract(anim::add(anim::scale(move, closest.s), rel), anim::scale(along, closest.t));
    // 2. A hit when it comes within both radii there (touching too).
    const float reach = own.radius + other.radius;
    const float gapSq = dot3(gap, gap);
    if (!(gapSq <= reach * reach)) {
        return false;
    }
    // 3. The fraction and point of the closest approach; the normals along the move.
    contact.fraction = closest.s;
    contact.depth = std::sqrt(gapSq);
    contact.flags = 0;
    contact.point = withW1(anim::add(anim::scale(move, closest.s), own.centre));
    const Vec3 n = unitOrZero(move);
    contact.halves[1].normal = withW1(negated(n));
    contact.halves[0].normal = withW1(n);
    return true;
}

bool sweepSegmentSphere(Contact& contact, const Segment& own, const Sphere& other, Vec3 move) {
    // The sphere moving the other way past the segment, then the halves swapped.
    if (!sweepSphereSegment(contact, other, own, negated(move))) {
        return false;
    }
    std::swap(contact.halves[0], contact.halves[1]);
    return true;
}

bool sweepSegmentSegment(Contact& contact, const Segment& own, const Segment& other, Vec3 /*move*/) {
    return overlapSegmentSegment(contact, own, other);
}

bool sweepCapsuleSegment(Contact& contact, const Capsule& own, const Segment& other, Vec3 /*move*/) {
    return overlapCapsuleSegment(contact, own, other);
}

bool sweepSegmentCapsule(Contact& contact, const Segment& own, const Capsule& other, Vec3 /*move*/) {
    return overlapSegmentCapsule(contact, own, other);
}

} // namespace coney::physics
