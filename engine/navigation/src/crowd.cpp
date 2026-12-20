// Item 196 (Phase C3): path following + local avoidance. RVO2 (ORCA half-planes) and the plain
// follower share our own straight-path steering; DetourCrowd runs its own corridor and sampled
// avoidance and is kept for the comparison only.

#include "yunreal/navigation/crowd.hpp"

#include "nav_internal.hpp"

#include <DetourCrowd.h>
#include <RVOSimulator.h>

#include <algorithm>
#include <chrono>
#include <cmath>

namespace yr::nav {

namespace {

constexpr f32 kStallSpeed = 0.08f; ///< m/s below which a moving agent counts as standing

[[nodiscard]] f64 ms_since(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

[[nodiscard]] f32 xz_dist(const Vec3& a, const Vec3& b) {
    return glm::length(Vec2(a.x - b.x, a.z - b.z));
}

} // namespace

struct Crowd::Impl {
    struct Agent {
        Vec3 pos{0.0f};
        Vec3 vel{0.0f};
        Vec3 target{0.0f};
        f32 speed = 0.0f;
        CrowdAgentParams params;
        std::vector<Vec3> corners;
        usize corner = 0;
        f32 replan_timer = 0.0f;
        f32 stall_s = 0.0f; ///< time spent moving-but-standing (blocked or at a partial path's end)
        bool moving = false;
        bool planned = false;
        bool has_path = true;
        bool complete = true;
        i32 dt_index = -1;
    };
    const NavMesh* nav = nullptr;
    CrowdConfig cfg;
    std::vector<Agent> agents;
    std::unique_ptr<RVO::RVOSimulator> rvo;
    dtCrowd* dt = nullptr;
    u64 nav_version = 0;
    CrowdStats stats;
    std::vector<Vec3> pref; ///< per-step scratch

    ~Impl() {
        if (dt != nullptr) dtFreeCrowd(dt);
    }

    void plan(Agent& a) {
        const auto t0 = std::chrono::steady_clock::now();
        const NavPath p = nav->find_path(a.pos, a.target);
        stats.path_ms += ms_since(t0);
        stats.replans += 1;
        a.corners = p.corners;
        a.corner = a.corners.size() > 1 ? 1 : 0;
        a.has_path = p.found;
        a.complete = p.complete;
        a.planned = true;
        a.replan_timer = cfg.replan_s;
    }

    /// Desired velocity along the straight path (slowing into the last corner).
    [[nodiscard]] Vec3 preferred(Agent& a) {
        if (!a.moving || a.corners.empty()) return Vec3(0.0f);
        while (a.corner + 1 < a.corners.size() && xz_dist(a.pos, a.corners[a.corner]) < 0.15f) ++a.corner;
        const Vec3 goal = a.corners[(std::min)(a.corner, a.corners.size() - 1)];
        Vec3 d = goal - a.pos;
        d.y = 0.0f;
        const f32 len = glm::length(d);
        const bool last = a.corner + 1 >= a.corners.size();
        if (last && len < cfg.arrive_radius_m) {
            a.moving = false;
            return Vec3(0.0f);
        }
        if (len < 1e-4f) return Vec3(0.0f);
        const f32 speed = last ? (std::min)(a.speed, len * 2.0f) : a.speed;
        return d / len * speed;
    }
};

Crowd::Crowd() : impl_(std::make_unique<Impl>()) {}
Crowd::~Crowd() = default;
Crowd::Crowd(Crowd&&) noexcept = default;
Crowd& Crowd::operator=(Crowd&&) noexcept = default;

void Crowd::init(const NavMesh* nav, const CrowdConfig& config) {
    Impl& m = *impl_;
    m.nav = nav;
    m.cfg = config;
    m.agents.clear();
    m.rvo.reset();
    if (m.dt != nullptr) dtFreeCrowd(m.dt);
    m.dt = nullptr;
    m.stats = {};
    m.nav_version = nav != nullptr ? nav->stats().total_rebuilt_tiles : 0;
    if (config.mode == AvoidanceMode::rvo2) {
        m.rvo = std::make_unique<RVO::RVOSimulator>(1.0f / 60.0f, config.neighbor_dist_m, config.max_neighbors,
                                                    config.time_horizon_s, 1.0f, 0.35f, 1.5f);
    } else if (config.mode == AvoidanceMode::detour_crowd && nav != nullptr && nav->valid()) {
        m.dt = dtAllocCrowd();
        if (m.dt != nullptr &&
            !m.dt->init(static_cast<i32>(config.max_agents), 1.0f, static_cast<dtNavMesh*>(nav->detour_navmesh()))) {
            dtFreeCrowd(m.dt);
            m.dt = nullptr;
        }
        if (m.dt != nullptr) m.dt->getEditableFilter(0)->setIncludeFlags(kPolyWalk);
    }
}

u32 Crowd::add_agent(const Vec3& position, const CrowdAgentParams& params) {
    Impl& m = *impl_;
    Impl::Agent a;
    a.pos = m.nav != nullptr ? m.nav->nearest(position).value_or(position) : position;
    a.target = a.pos;
    a.params = params;
    if (m.rvo) {
        const size_t i = m.rvo->addAgent(RVO::Vector2(a.pos.x, a.pos.z));
        m.rvo->setAgentRadius(i, params.radius_m);
        m.rvo->setAgentMaxSpeed(i, params.max_speed_mps);
    }
    if (m.dt != nullptr) {
        dtCrowdAgentParams ap{};
        ap.radius = params.radius_m;
        ap.height = m.nav->config().agent_height;
        ap.maxAcceleration = params.max_accel_mps2;
        ap.maxSpeed = params.max_speed_mps;
        ap.collisionQueryRange = ap.radius * 12.0f;
        ap.pathOptimizationRange = ap.radius * 30.0f;
        ap.separationWeight = 2.0f;
        ap.updateFlags = DT_CROWD_ANTICIPATE_TURNS | DT_CROWD_OPTIMIZE_VIS | DT_CROWD_OPTIMIZE_TOPO |
                         DT_CROWD_OBSTACLE_AVOIDANCE | DT_CROWD_SEPARATION;
        ap.obstacleAvoidanceType = 3; // high quality preset
        a.dt_index = m.dt->addAgent(&a.pos.x, &ap);
    }
    m.agents.push_back(a);
    m.stats.agents = static_cast<u32>(m.agents.size());
    return static_cast<u32>(m.agents.size() - 1);
}

void Crowd::set_target(u32 agent, const Vec3& target, f32 speed_mps) {
    Impl& m = *impl_;
    if (agent >= m.agents.size()) return;
    Impl::Agent& a = m.agents[agent];
    const bool moved = xz_dist(a.target, target) > 0.3f || !a.moving;
    a.target = target;
    a.speed = (std::min)(speed_mps, a.params.max_speed_mps);
    a.moving = true;
    if (m.rvo) m.rvo->setAgentMaxSpeed(agent, a.speed);
    if (m.dt != nullptr && a.dt_index >= 0) {
        dtCrowdAgentParams ap = m.dt->getAgent(a.dt_index)->params;
        ap.maxSpeed = a.speed;
        m.dt->updateAgentParameters(a.dt_index, &ap);
        if (moved) {
            dtPolyRef ref = 0;
            f32 q[3];
            const f32 ext[3] = {1.0f, 2.0f, 1.0f};
            m.dt->getNavMeshQuery()->findNearestPoly(&target.x, ext, m.dt->getFilter(0), &ref, q);
            a.has_path = ref != 0 && m.dt->requestMoveTarget(a.dt_index, ref, q);
        }
        return;
    }
    if (moved) {
        a.planned = false;
        a.stall_s = 0.0f;
    }
}

void Crowd::stop(u32 agent) {
    Impl& m = *impl_;
    if (agent >= m.agents.size()) return;
    m.agents[agent].moving = false;
    if (m.dt != nullptr && m.agents[agent].dt_index >= 0) m.dt->resetMoveTarget(m.agents[agent].dt_index);
}

void Crowd::teleport(u32 agent, const Vec3& position) {
    Impl& m = *impl_;
    if (agent >= m.agents.size()) return;
    Impl::Agent& a = m.agents[agent];
    a.pos = m.nav != nullptr ? m.nav->nearest(position).value_or(position) : position;
    a.vel = Vec3(0.0f);
    a.planned = false;
    if (m.dt != nullptr && a.dt_index >= 0) {
        dtCrowdAgent* da = m.dt->getEditableAgent(a.dt_index);
        da->npos[0] = a.pos.x;
        da->npos[1] = a.pos.y;
        da->npos[2] = a.pos.z;
    }
}

void Crowd::step(f32 dt) {
    Impl& m = *impl_;
    const auto t0 = std::chrono::steady_clock::now();
    m.stats.replans = 0;
    m.stats.path_ms = 0.0;
    m.stats.avoid_ms = 0.0;
    if (m.nav == nullptr || !m.nav->valid() || !(dt > 0.0f)) return;
    if (m.dt != nullptr) {
        const auto ta = std::chrono::steady_clock::now();
        m.dt->update(dt, nullptr);
        m.stats.avoid_ms = ms_since(ta);
        for (Impl::Agent& a : m.agents) {
            if (a.dt_index < 0) continue;
            const dtCrowdAgent* da = m.dt->getAgent(a.dt_index);
            const Vec3 p(da->npos[0], da->npos[1], da->npos[2]);
            a.vel = Vec3(da->vel[0], da->vel[1], da->vel[2]);
            a.pos = p;
            if (a.moving && xz_dist(a.pos, a.target) < m.cfg.arrive_radius_m) {
                a.moving = false;
                m.dt->resetMoveTarget(a.dt_index);
            }
            a.complete = !da->partial;
            a.stall_s = (a.moving && glm::length(Vec3(a.vel.x, 0.0f, a.vel.z)) < kStallSpeed) ? a.stall_s + dt : 0.0f;
        }
        m.stats.step_ms = ms_since(t0);
        return;
    }
    // Tile rebuilds invalidate straight paths: replan everyone once.
    const u64 version = m.nav->stats().total_rebuilt_tiles + m.nav->stats().disabled_polys * 0x10000ull;
    const bool nav_changed = version != m.nav_version;
    m.nav_version = version;
    for (Impl::Agent& a : m.agents) {
        if (!a.moving) continue;
        a.replan_timer -= dt;
        if (!a.planned || nav_changed || a.replan_timer <= 0.0f) m.plan(a);
    }
    std::vector<Vec3>& pref = m.pref;
    pref.resize(m.agents.size());
    for (usize i = 0; i < m.agents.size(); ++i) pref[i] = m.preferred(m.agents[i]);
    if (m.rvo) {
        const auto ta = std::chrono::steady_clock::now();
        m.rvo->setTimeStep(dt);
        for (usize i = 0; i < m.agents.size(); ++i) {
            const Impl::Agent& a = m.agents[i];
            m.rvo->setAgentPosition(i, RVO::Vector2(a.pos.x, a.pos.z));
            m.rvo->setAgentVelocity(i, RVO::Vector2(a.vel.x, a.vel.z));
            m.rvo->setAgentPrefVelocity(i, RVO::Vector2(pref[i].x, pref[i].z));
        }
        m.rvo->doStep();
        for (usize i = 0; i < m.agents.size(); ++i) {
            const RVO::Vector2 v = m.rvo->getAgentVelocity(i);
            pref[i] = Vec3(v.x(), 0.0f, v.y());
        }
        m.stats.avoid_ms = ms_since(ta);
    }
    for (usize i = 0; i < m.agents.size(); ++i) {
        Impl::Agent& a = m.agents[i];
        // Acceleration limit, then a surface-constrained move (walls and closed doors stop it).
        Vec3 dv = pref[i] - Vec3(a.vel.x, 0.0f, a.vel.z);
        const f32 max_dv = a.params.max_accel_mps2 * dt;
        if (glm::length(dv) > max_dv) dv = glm::normalize(dv) * max_dv;
        const Vec3 v = Vec3(a.vel.x, 0.0f, a.vel.z) + dv;
        if (glm::length(v) < 1e-5f) {
            a.vel = Vec3(0.0f);
        } else {
            const Vec3 next = m.nav->move_along_surface(a.pos, a.pos + v * dt);
            a.vel = (next - a.pos) / dt;
            a.pos = next;
        }
        a.stall_s = (a.moving && glm::length(Vec3(a.vel.x, 0.0f, a.vel.z)) < kStallSpeed) ? a.stall_s + dt : 0.0f;
    }
    m.stats.step_ms = ms_since(t0);
}

u32 Crowd::size() const noexcept { return static_cast<u32>(impl_->agents.size()); }
Vec3 Crowd::position(u32 agent) const { return agent < impl_->agents.size() ? impl_->agents[agent].pos : Vec3(0.0f); }
Vec3 Crowd::velocity(u32 agent) const { return agent < impl_->agents.size() ? impl_->agents[agent].vel : Vec3(0.0f); }
bool Crowd::arrived(u32 agent) const { return agent >= impl_->agents.size() || !impl_->agents[agent].moving; }
bool Crowd::stalled(u32 agent, f32 seconds) const {
    return agent < impl_->agents.size() && impl_->agents[agent].moving && impl_->agents[agent].stall_s >= seconds;
}
bool Crowd::has_path(u32 agent) const { return agent < impl_->agents.size() && impl_->agents[agent].has_path; }
bool Crowd::path_complete(u32 agent) const { return agent < impl_->agents.size() && impl_->agents[agent].complete; }
const CrowdStats& Crowd::stats() const noexcept { return impl_->stats; }
AvoidanceMode Crowd::mode() const noexcept { return impl_->cfg.mode; }

} // namespace yr::nav
