// SPDX-License-Identifier: GPL-3.0-or-later
#include "world_objects/loose_objects.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>

#include "world_objects/melee_weapons.h"
#include "world_objects/props.h"

// Research: docs/research/physics.md#settle, docs/research/physics.md#movers, docs/research/objects.md#throws,
// docs/research/script-types.md#fade-object

namespace coney::world_objects {

namespace {

// `a · b`: the rotation that applies `b`, then `a`.
anim::Quat multiply(anim::Quat a, anim::Quat b) {
    return anim::Quat{
        (a.w * b.x) + (a.x * b.w) + (a.y * b.z) - (a.z * b.y), (a.w * b.y) - (a.x * b.z) + (a.y * b.w) + (a.z * b.x),
        (a.w * b.z) + (a.x * b.y) - (a.y * b.x) + (a.z * b.w), (a.w * b.w) - (a.x * b.x) - (a.y * b.y) - (a.z * b.z)};
}

// `v` turned by the unit quaternion `q`.
anim::Vec3 turnBy(anim::Quat q, anim::Vec3 v) {
    const anim::Quat r = multiply(multiply(q, anim::Quat{v.x, v.y, v.z, 0.0F}), anim::Quat{-q.x, -q.y, -q.z, q.w});
    return anim::Vec3{r.x, r.y, r.z};
}

// The shortest turn taking unit vector `from` onto unit vector `to`; they are never opposite here (the settle wraps
// its turn to ±90°).
anim::Quat shortestArc(anim::Vec3 from, anim::Vec3 to) {
    const anim::Vec3 axis = anim::cross(from, to);
    return anim::normalise(anim::Quat{axis.x, axis.y, axis.z, 1.0F + anim::dot(from, to)});
}

// `q += ½ ω q dt`, normalised: the rotation after spinning at `omega` for `dt`.
// @orig 0x00335b08 Quat_IntegrateAngular (unknown)
anim::Quat integrateAngular(anim::Quat q, anim::Vec3 omega, float dt) {
    const anim::Quat spin = multiply(anim::Quat{omega.x, omega.y, omega.z, 0.0F}, q);
    const float h = 0.5F * dt;
    return anim::normalise(anim::Quat{q.x + (spin.x * h), q.y + (spin.y * h), q.z + (spin.z * h), q.w + (spin.w * h)});
}

// The local unit axes, by index.
constexpr std::array<anim::Vec3, 3> kAxes{anim::Vec3{1, 0, 0}, anim::Vec3{0, 1, 0}, anim::Vec3{0, 0, 1}};

// A move shorter than this is no move.
constexpr float kMinMove = 1e-6F;

} // namespace

std::optional<int> settleAxis(anim::Quat rotation, anim::Vec3 normal, int axisMask) {
    std::optional<int> best;
    float bestDot = 0.0F;
    for (int i = 0; i < 3; ++i) {
        if ((axisMask & (1 << i)) == 0) {
            continue;
        }
        // The positive direction only: the largest dot product is the smallest angle.
        const float d = anim::dot(turnBy(rotation, kAxes.at(static_cast<std::size_t>(i))), normal);
        if (!best || d > bestDot) {
            best = i;
            bestDot = d;
        }
    }
    return best;
}

anim::Quat settleTarget(anim::Quat rotation, anim::Vec3 normal, int axisMask) {
    const std::optional<int> axis = settleAxis(rotation, normal, axisMask & kSettleAxesMask);
    if (!axis) {
        return rotation;
    }
    anim::Vec3 world = turnBy(rotation, kAxes.at(static_cast<std::size_t>(*axis)));
    // Wrapped to ±90°: an axis pointing away from the normal lines up its negative direction instead.
    if (anim::dot(world, normal) < 0.0F) {
        world = anim::scale(world, -1.0F);
    }
    return anim::normalise(multiply(shortestArc(anim::normalise(world), anim::normalise(normal)), rotation));
}

bool SettleTurn::tick() {
    t = std::min(t + speed, 1.0F);
    speed += kAcceleration;
    return t >= 1.0F;
}

anim::Quat SettleTurn::rotation() const { return anim::slerp(start, end, t); }

std::optional<RayContact> rayUprightCapsule(anim::Vec3 origin, anim::Vec3 direction, float length, anim::Vec3 feet,
                                            float radius, float height) {
    // The capsule's axis runs from radius above the feet to radius below its top.
    const float bottom = feet.z + radius;
    const float top = feet.z + std::max(height - radius, radius);
    // The nearest point of the axis to `p`, for the inside test and the normal.
    const auto axisPoint = [&](anim::Vec3 p) { return anim::Vec3{feet.x, feet.y, std::clamp(p.z, bottom, top)}; };
    const auto inside = [&](anim::Vec3 p) { return anim::length(anim::subtract(p, axisPoint(p))) < radius; };
    if (inside(origin)) {
        return std::nullopt;
    }
    std::optional<float> best;
    // The side: the infinite cylinder, its hit kept when it is between the caps' centres.
    const float ox = origin.x - feet.x;
    const float oy = origin.y - feet.y;
    const float a = (direction.x * direction.x) + (direction.y * direction.y);
    if (a > kMinMove) {
        const float b = (ox * direction.x) + (oy * direction.y);
        const float c = (ox * ox) + (oy * oy) - (radius * radius);
        const float q = (b * b) - (a * c);
        if (q >= 0.0F) {
            const float t = (-b - std::sqrt(q)) / a;
            const float z = origin.z + (direction.z * t);
            if (t >= 0.0F && z >= bottom && z <= top) {
                best = t;
            }
        }
    }
    // The caps: a sphere at each end.
    for (const float centreZ : {bottom, top}) {
        const anim::Vec3 m = anim::subtract(origin, anim::Vec3{feet.x, feet.y, centreZ});
        const float b = anim::dot(m, direction);
        const float c = anim::dot(m, m) - (radius * radius);
        const float q = (b * b) - c;
        if (q < 0.0F) {
            continue;
        }
        const float t = -b - std::sqrt(q);
        if (t >= 0.0F && (!best || t < *best)) {
            best = t;
        }
    }
    if (!best || *best > length) {
        return std::nullopt;
    }
    const anim::Vec3 at = anim::add(origin, anim::scale(direction, *best));
    return RayContact{.distance = *best,
                      .normal = anim::normalise(anim::subtract(at, axisPoint(at))),
                      .body = true,
                      .material = 0,
                      .human = 0};
}

LooseShape LooseShape::of(const ObjectType& type) {
    LooseShape shape;
    shape.centre = anim::Vec3{type.bodyCentre[0], type.bodyCentre[1], type.bodyCentre[2]};
    if (type.bodyShape == kBodyBox) {
        shape.kind = kBodyBox;
        shape.halfExtents = anim::Vec3{type.bodySize[0] / 2.0F, type.bodySize[1] / 2.0F, type.bodySize[2] / 2.0F};
    } else if (type.bodyShape == kBodySphere) {
        shape.kind = kBodySphere;
        shape.halfExtents = anim::Vec3{type.bodySize[0] / 2.0F, 0.0F, 0.0F};
    }
    return shape;
}

float LooseShape::reach(anim::Quat rotation, anim::Vec3 d) const {
    if (kind == kBodySphere) {
        return halfExtents.x;
    }
    if (kind != kBodyBox) {
        return 0.0F;
    }
    // A box reaches along d by the sum of its half-extents, each weighted by how far its axis points along d.
    return (std::fabs(anim::dot(turnBy(rotation, kAxes[0]), d)) * halfExtents.x) +
           (std::fabs(anim::dot(turnBy(rotation, kAxes[1]), d)) * halfExtents.y) +
           (std::fabs(anim::dot(turnBy(rotation, kAxes[2]), d)) * halfExtents.z);
}

LooseObjects::Kind LooseObjects::Kind::of(const ObjectType& type) {
    // A counter of 0 in the type never wears (WorldObject_TakeHit leaves 0xff alone).
    const auto counterOf = [](int value) {
        const auto byte = static_cast<std::uint8_t>(value);
        return byte == 0 ? std::uint8_t{0xff} : byte;
    };
    return Kind{.axisMask = type.axis,
                .restitution = type.restitution,
                .shape = LooseShape::of(type),
                .counter = counterOf(type.value),
                .secondCounter = counterOf(type.secondHits),
                .wearsAlways = type.className == kOverheadWeaponClass || type.material == kGuitarMaterial,
                .fades = type.className == kFadeObjectClass};
}

void LooseObjects::start(double handle, anim::Vec3 position, anim::Quat rotation, const Kind& kind, anim::Vec3 velocity,
                         anim::Vec3 angularVelocity, double thrower) {
    LooseObject object;
    object.position = position;
    object.rotation = rotation;
    object.velocity = velocity;
    object.angularVelocity = angularVelocity;
    object.shape = kind.shape;
    object.axisMask = kind.axisMask;
    object.restitution = kind.restitution;
    object.counter = kind.counter;
    object.secondCounter = kind.secondCounter;
    object.wearsAlways = kind.wearsAlways;
    object.fades = kind.fades;
    object.thrower = thrower;
    object.thrown = thrower != 0;
    m_objects.insert_or_assign(handle, object);
}

void LooseObjects::step(const RayTest& ray, const std::function<void(double, const LooseObject&)>& rested,
                        const std::function<void(double, const LooseObject&)>& broke,
                        const std::function<void(double, const LooseObject&, const LooseImpact&)>& impacted,
                        const HumanTest& humans,
                        const std::function<void(double, const LooseObject&, const LooseHumanHit&)>& humanHit) {
    // The objects' updates first (the wheel), then the physics step's settle ticks, as one 1/30 s step holds them.
    for (auto& [handle, object] : m_objects) {
        if (object.airborne) {
            // The level's ray and the humans' bodies as the one test the move asks: the nearer contact is the one the
            // update meets (update() calls it once, and a contact it returns is always carried out). A body met is
            // kept for the hit: where, and the speed into the contact (after gravity, before the contact's bounce).
            // **Coney stand-ins**: the two kinds ThrownObject_HitHumanTest ends the contact for (0x1d, 0x22) and the
            // knife that sticks in him (Human_StickThrownKnife, whose answer stops the move) are not built.
            std::optional<LooseHumanHit> struck;
            // It passes through its thrower until it has met someone, then through the last human it met.
            const double passes = object.passesHuman != 0 ? object.passesHuman : object.thrower;
            const RayTest meet = [&](anim::Vec3 origin, anim::Vec3 direction,
                                     float length) -> std::optional<RayContact> {
                std::optional<RayContact> hit = ray ? ray(origin, direction, length) : std::nullopt;
                const std::optional<RayContact> body =
                    humans ? humans(origin, direction, length, passes) : std::nullopt;
                if (body && (!hit || body->distance < hit->distance)) {
                    hit = body;
                    struck = LooseHumanHit{.human = body->human,
                                           .point = anim::add(origin, anim::scale(direction, body->distance)),
                                           .speed = anim::length(object.velocity)};
                }
                return hit;
            };
            std::optional<LooseImpact> impact;
            update(object, meet, impact);
            // Its moves pass through the human it met from here.
            if (struck) {
                object.passesHuman = struck->human;
            }
            if (impact && impacted) {
                impacted(handle, object, *impact);
            }
            if (struck && humanHit) {
                humanHit(handle, object, *struck);
            }
        }
    }
    // A broken object leaves the flight: what the break does is its class's.
    for (auto it = m_objects.begin(); it != m_objects.end();) {
        if (it->second.broken) {
            if (broke) {
                broke(it->first, it->second);
            }
            it = m_objects.erase(it);
        } else {
            ++it;
        }
    }
    for (int tick = 0; tick < kTicksPerStep; ++tick) {
        for (auto& [handle, object] : m_objects) {
            if (!object.settle) {
                continue;
            }
            const bool done = object.settle->tick();
            object.rotation = object.settle->rotation();
            if (done) {
                object.settle.reset();
                object.settling = false;
                object.settled = true;
            }
        }
    }
    // An object at rest is no longer in flight.
    for (auto it = m_objects.begin(); it != m_objects.end();) {
        if (!it->second.airborne && !it->second.settle) {
            if (rested) {
                rested(it->first, it->second);
            }
            it = m_objects.erase(it);
        } else {
            ++it;
        }
    }
}

const LooseObject* LooseObjects::find(double handle) const {
    const auto it = m_objects.find(handle);
    return it != m_objects.end() ? &it->second : nullptr;
}

std::size_t LooseObjects::settlesInUse() const {
    return static_cast<std::size_t>(
        std::ranges::count_if(m_objects, [](const auto& entry) { return entry.second.settle.has_value(); }));
}

void LooseObjects::update(LooseObject& object, const RayTest& ray, std::optional<LooseImpact>& impact) {
    // A fade piece's landing, on the update after a level contact: it stops dead and falls from rest from here (on
    // flat ground its next floor contact settles it).
    // @orig 0x003c61d8 FadeObject_Update (unknown)
    if (object.landing) {
        object.landing = false;
        if (object.fades) {
            object.velocity = {};
            object.angularVelocity = {};
        }
    }
    // The update after the holder let go, and every update while a settle turns the object, lasts 1/60 s; the others
    // their interval of 2 ticks.
    const float dt = object.firstUpdate || object.settling ? kShortUpdateSeconds : kUpdateSeconds;
    object.firstUpdate = false;
    // Velocity first, then the move with it.
    object.velocity.z -= kGravity * dt;
    const anim::Vec3 move = anim::scale(object.velocity, dt);
    const float length = anim::length(move);
    if (length > kMinMove) {
        const anim::Vec3 d = anim::scale(move, 1.0F / length);
        const anim::Vec3 centre = anim::add(object.position, turnBy(object.rotation, object.shape.centre));
        const std::optional<RayContact> hit =
            ray ? ray(centre, d, length + object.shape.reach(object.rotation, d)) : std::nullopt;
        if (hit) {
            contact(object, anim::add(centre, anim::scale(d, hit->distance)), *hit, dt, impact);
        } else {
            object.position = anim::add(object.position, move);
        }
    }
    // The spin turns it unless a settle does.
    if (!object.settling && object.airborne) {
        object.rotation = integrateAngular(object.rotation, object.angularVelocity, dt);
    }
}

// The world object's contact handler for a loose object's move: the wear, the break, the impact, the settle and the
// bounce, in its order.
// @orig 0x00394050 WorldObject_OnContact (unknown)
void LooseObjects::contact(LooseObject& object, anim::Vec3 point, const RayContact& contact, float dt,
                           std::optional<LooseImpact>& impact) {
    const anim::Vec3 n = anim::normalise(contact.normal);
    const bool floor = !contact.body && n.z > kFloorNormalZ;
    // The contact vector +0xb0: the normal × the speed into the surface × the update's length (negative when it
    // moves away from the surface, as the original leaves it).
    const float speed = anim::length(object.velocity);
    object.contactVector = anim::scale(n, -anim::dot(object.velocity, n) * dt);
    // Moved back to kBackOff in front of the surface.
    const float reach = object.shape.reach(object.rotation, anim::scale(n, -1.0F));
    const anim::Vec3 centre = anim::add(point, anim::scale(n, reach + kBackOff));
    object.position = anim::subtract(centre, turnBy(object.rotation, object.shape.centre));
    // The wear first, as contactWear() decides it for a loose object: the other side a glass pane, a human or none
    // (the level mesh), its body flag 1 and its last holder (+0x11c, the thrower) given; a flying object's second
    // counter goes first. wearsAlways stands for both of the class and material tests, which contactWear() joins.
    const ContactWear wear = contactWear(ContactWearInput{.overheadWeapon = object.wearsAlways,
                                                          .otherGlassPane = contact.glassPane,
                                                          .throwFlag = object.thrown,
                                                          .lastHolder = object.thrower != 0,
                                                          .otherHuman = contact.human != 0,
                                                          .otherNone = !contact.body});
    if (wear.wears) {
        takeHit(object.counter, object.secondCounter, -1, false, true);
    }
    if (wear.clearsThrowFlag) {
        object.thrown = false;
    }
    // A counter at 0 breaks it (WorldObject_Break): no bounce, its velocity and spin zero.
    if (object.counter == 0 || object.secondCounter == 0) {
        object.broken = true;
        object.breakPoint = point;
        object.breakContact = contact;
        object.velocity = {};
        object.angularVelocity = {};
        object.airborne = false;
        return;
    }
    // A level contact that did not break it: WorldObject_OnImpact's plain bounce (its sound is the caller's), counted,
    // and object flag 0x20000000 for a fade piece's landing.
    // @orig 0x003939a8 WorldObject_OnImpact (unknown)
    if (!contact.body) {
        impact = LooseImpact{.point = point, .contact = contact, .speed = speed, .index = object.impacts};
        // Coney stand-in: +0x13c is counted per flight, not kept with the object between flights.
        ++object.impacts;
        object.landing = true;
    }
    // A settled object's floor contact (answer 0x10003): it stops, at rest.
    if (floor && object.settled) {
        object.velocity = {};
        object.angularVelocity = {};
        object.airborne = false;
        object.settled = false;
        object.grounded = true;
        return;
    }
    // The first floor contact starts a settle onto the nearest face the type allows, while a slot is free; any bit of
    // the axis byte starts it (a byte with no axis bit settles onto the turn it has).
    if (floor && !object.settling && object.axisMask != 0 && settlesInUse() < kSettleSlots) {
        object.settle = SettleTurn{.start = object.rotation,
                                   .end = settleTarget(object.rotation, n, object.axisMask),
                                   .t = 0.0F,
                                   .speed = 0.0F};
        object.settling = true;
        object.angularVelocity = {};
    }
    // Answer 2 (0x20002 on a floor): the velocity bounces off the normal with the type's restitution e: its part d
    // along the normal goes when it is into the surface, and e × d goes whatever its sign (so (1 + e) × d into it).
    // @orig 0x0033d8f0 PhysicsVec_Bounce (physics.cpp)
    const float into = anim::dot(object.velocity, n);
    const float taken = into < 0.0F ? (1.0F + object.restitution) * into : object.restitution * into;
    object.velocity = anim::subtract(object.velocity, anim::scale(n, taken));
    // On a floor the move keeps the mesh's contact scale: the velocity scaled by it, its z only when upward.
    if (floor) {
        object.velocity.x *= kMeshContactScale;
        object.velocity.y *= kMeshContactScale;
        if (object.velocity.z > 0.0F) {
            object.velocity.z *= kMeshContactScale;
        }
    }
}

} // namespace coney::world_objects
