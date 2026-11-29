// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>

#include "animation/anim_math.h"
#include "physics/contact.h"
#include "physics/shapes.h"

// A sphere, capsule or segment moving against a resting shape of a body: the sweep table's sphere, capsule and segment
// pairs (IPhysics `+0x7c`) and their kernels. The moving shape is the own half (`+0x00`), the resting one the other
// (`+0x40`); a hit writes only what its research section names, so a field it does not name keeps what the reused
// contact slot held, as the original's uncleared stack slot does. The original's quirks are kept and named at each
// function: normals taken at the start of the move, the capsule pair's swapped heights and untested circle exit, the
// sphere-capsule normal pointing into the capsule, the kernels' unsorted roots and the missed straight drop.
// Research: docs/research/physics-bodies.md#unit-11

namespace coney::physics {

/// The hit record of the two root kernels (a stack record of the caller, its count cleared first): the roots in the
/// order they were stored. The original also stores a vector per root, always (0, 0, 0, 1), which nothing reads.
struct SweepRoots {
    int count = 0;            ///< `+0x00`: how many roots are stored.
    std::array<float, 2> t{}; ///< `+0x04`: the roots, in units of the move (or of the ray's direction).
};

/// The `t` at which a centre moving from `centre` by `t·move` is `radius` from the fixed point `point`, appended to
/// `hits`: `t = 0` when it starts within `radius` (touching included); nothing when `|move|² < 1e-6`; otherwise both
/// roots, smaller first, or one on a zero discriminant. The roots are not clamped. Returns whether it appended.
/// @orig 0x00349268 Sweep_SphereSphere (unknown)
bool sweepPointSphereRoots(SweepRoots& hits, anim::Vec3 point, anim::Vec3 move, anim::Vec3 centre, float radius);

/// The circle of radius `r1` at `c1` moving by `t·move` against the circle `r2` at `c2` (their z and the move's are
/// ignored by the caller zeroing them): `t0 ≤ t1`, the times the circles touch. With `closingOnly`, a move that does
/// not close in (`move · (c1 − c2) ≥ 0`) misses. Circles already touching give `[0, 1]`. Returns whether they meet.
/// @orig 0x003498c0 Sweep_CircleCircle2D (unknown)
bool sweepCircles(float r1, float r2, float& t0, float& t1, anim::Vec3 c1, anim::Vec3 c2, anim::Vec3 move,
                  bool closingOnly);

/// The interval `[b0, b1]` moving by `v·t` against the fixed `[a0, a1]`: `[lo, hi]` comes in as the allowed times and
/// is narrowed to the times they overlap. Returns **true when they are separated** (never meet in time, or first meet
/// after `maxT`), false when they overlap. Touching counts as overlap. Two overlapping intervals that do not move
/// reset the times to `[0, 1]`.
/// @orig 0x0034a8d0 Sweep_IntervalOverlap (unknown)
bool intervalsSeparated(float& lo, float& hi, float maxT, float v, float a0, float a1, float b0, float b1);

/// Two unit vectors across the unit `w`, from its larger horizontal component: `u` has a zero y (or zero x), and
/// `v = w × u`.
/// @orig 0x00349180 Vec_MakePerpendicularBasis (unknown)
void perpendicularBasis(anim::Vec3 w, anim::Vec3& u, anim::Vec3& v);

/// A ray from `origin` along `direction` (unnormalised) against the capsule of radius `radius` around the segment
/// `start` → `start + axis`, appending at most two roots to `hits` in units of `direction`. Kept as the original
/// computes it: a ray within 0.08° of the axis gives, falling, the entry negated as its first root; the side is tried
/// first and the end caps only when the side does not give two roots, so the roots are not in time order; a ray
/// starting inside gets its exit and a negative entry; a ray that misses the side's cylinder misses the caps too.
/// Returns whether any root is stored.
/// @orig 0x00349a60 Sweep_SphereCapsule (unknown)
bool sweepRayCapsuleRoots(SweepRoots& hits, anim::Vec3 origin, anim::Vec3 direction, anim::Vec3 start, anim::Vec3 axis,
                          float radius);

/// Sphere against sphere (sweep table (2, 2)): `own` moving by `move` first touches `other`. The fraction is the
/// first root from 0 to 1; spheres already touching hit at 0 whatever the move. Writes `+0x10` = unit(other − own) and
/// `+0x50` = unit(own − other), both from the centres at the **start**, `+0x80` the fraction, `+0x90` the own centre
/// at the contact (w 1) and `+0xb0` = 0.
/// @orig 0x003440d0 PhysicsSweep_SphereSphere (unknown)
bool sweepSphereSphere(Contact& contact, const Sphere& own, const Sphere& other, anim::Vec3 move);

/// Capsule against capsule (sweep table (3, 3)), both upright cylinders: the circles across the ground must meet from
/// 0 to 1, and, unless the other body's type mask `otherTypeMask` has 0x200, the heights must overlap as
/// Sweep_IntervalOverlap gives them with the **heights swapped** (the other's base with the own height, the own base
/// with the other's height). The fraction is the later of the circles' entry and the heights' entry, never tested
/// against the circles' exit. The normal `+0x50` is the horizontal unit(own − other) at the **start**, `+0x10` its
/// negation; `+0x90` is the own base at the contact. A capsule coming down onto another from above, already within
/// reach across the ground, takes the start case: normal (0, 0, 1), flags kContactStoreSlide and a slide `+0xa0` of
/// half the overlap plus 0.025 m away across the ground.
/// @orig 0x00343cd8 PhysicsSweep_CapsuleCapsule (unknown)
bool sweepCapsuleCapsule(Contact& contact, const Capsule& own, const Capsule& other, anim::Vec3 move,
                         std::uint32_t otherTypeMask);

/// Sphere against capsule (sweep table (2, 3)): the sphere's centre as a ray against the capsule grown by the sphere's
/// radius, its rounded ends **inside** `[base z, base z + height]`. The fraction is the first stored root from 0 to 1
/// (not always the earliest). `+0x50` = unit(capsule mid-height − sphere start), pointing **into** the capsule,
/// `+0x10` its negation, `+0x90` the sphere centre at the contact, `+0xb0` = 0.
/// @orig 0x00345670 PhysicsSweep_SphereCapsule (unknown)
bool sweepSphereCapsule(Contact& contact, const Sphere& own, const Capsule& other, anim::Vec3 move);

/// The mirror (sweep table (3, 2)): the capsule moving by `move` is the sphere moving by `−move` against it, with the
/// halves swapped after; `+0x90` is the sphere's centre moved by `−f·move`.
/// @orig 0x00345910 PhysicsSweep_CapsuleSphere (unknown)
bool sweepCapsuleSphere(Contact& contact, const Capsule& own, const Sphere& other, anim::Vec3 move);

/// Sphere against segment (sweep table (2, 4)), **not** a first-touch sweep: a hit when the sphere's path comes within
/// both radii of the segment at its closest approach (touching counts). `+0x80` is the path parameter there, `+0x88`
/// the distance there, `+0x90` the centre there, `+0x10` = unit(move), `+0x50` = −unit(move), `+0xb0` = 0.
/// @orig 0x00344320 PhysicsSweep_SphereSegment (unknown)
bool sweepSphereSegment(Contact& contact, const Sphere& own, const Segment& other, anim::Vec3 move);

/// The mirror (sweep table (4, 2)): the segment moving by `move` is the sphere moving by `−move` against it, with the
/// halves swapped after.
/// @orig 0x00344538 PhysicsSweep_SegmentSphere (unknown)
bool sweepSegmentSphere(Contact& contact, const Segment& own, const Sphere& other, anim::Vec3 move);

/// Segment against segment (sweep table (4, 4)): the static overlap, the move ignored; nothing of the sweep is written,
/// so a hit's fraction and flags are what the slot held.
/// @orig 0x00344300 PhysicsSweep_SegmentSegment (unknown)
bool sweepSegmentSegment(Contact& contact, const Segment& own, const Segment& other, anim::Vec3 move);

/// Capsule against segment (sweep table (3, 4)): the static overlap, the move ignored, as sweepSegmentSegment().
/// @orig 0x00345d18 PhysicsSweep_CapsuleSegment (unknown)
bool sweepCapsuleSegment(Contact& contact, const Capsule& own, const Segment& other, anim::Vec3 move);

/// Segment against capsule (sweep table (4, 3)): the static overlap, the move ignored, as sweepSegmentSegment().
/// @orig 0x00345d38 PhysicsSweep_SegmentCapsule (unknown)
bool sweepSegmentCapsule(Contact& contact, const Segment& own, const Capsule& other, anim::Vec3 move);

} // namespace coney::physics
