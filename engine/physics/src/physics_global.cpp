#include "physics_impl.hpp"

#include <mutex>

namespace yr::physics {

namespace {
std::mutex g_jolt_mutex;
int g_jolt_refs = 0;
} // namespace

void acquire_jolt_global() {
    std::scoped_lock lock(g_jolt_mutex);
    if (g_jolt_refs++ == 0) {
        JPH::RegisterDefaultAllocator();
        JPH::Factory::sInstance = new JPH::Factory();
        JPH::RegisterTypes();
    }
}

void release_jolt_global() {
    std::scoped_lock lock(g_jolt_mutex);
    if (--g_jolt_refs == 0) {
        JPH::UnregisterTypes();
        delete JPH::Factory::sInstance;
        JPH::Factory::sInstance = nullptr;
    }
}

void PhysicsWorld::Impl::shutdown() {
    if (!initialized) {
        return;
    }
    for (ConstraintSlot& c : constraints) {
        if (c.alive && system) {
            system->RemoveConstraint(c.constraint);
        }
    }
    constraints.clear();
    free_constraints.clear();
    impacts.clear();
    impact_listener.raw.clear();
    impact_listener.dropped = 0;
    characters.clear();
    free_characters.clear();
    ecs_characters.clear();
    bodies.clear();
    free_bodies.clear();
    id_to_slot.clear();
    ecs_bodies.clear();
    ecs_terrains.clear();
    failed_bodies.clear();
    failed_characters.clear();
    {
        std::scoped_lock lock(shape_mutex);
        shape_cache.clear(); // shapes must die before the Jolt factory is unregistered
    }
    system.reset();
    jobs.reset();
    temp.reset();
    initialized = false;
    release_jolt_global();
}

BodySlot* PhysicsWorld::Impl::find(BodyHandle h) {
    if (h.index >= bodies.size()) {
        return nullptr;
    }
    BodySlot& s = bodies[h.index];
    return (s.alive && s.generation == h.generation) ? &s : nullptr;
}

const BodySlot* PhysicsWorld::Impl::find(BodyHandle h) const {
    return const_cast<Impl*>(this)->find(h);
}

CharSlot* PhysicsWorld::Impl::find(CharacterHandle h) {
    if (h.index >= characters.size()) {
        return nullptr;
    }
    CharSlot& s = characters[h.index];
    return (s.alive && s.generation == h.generation) ? &s : nullptr;
}

const CharSlot* PhysicsWorld::Impl::find(CharacterHandle h) const {
    return const_cast<Impl*>(this)->find(h);
}

} // namespace yr::physics
