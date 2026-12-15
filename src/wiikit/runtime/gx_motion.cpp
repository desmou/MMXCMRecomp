#include "gx_motion.h"
#include "video.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_map>

namespace {
void hash_word(uint64_t& hash, uint32_t w) { hash = (hash ^ w) * 1099511628211ull; }
// A plane is judged by 7 of its vertices, scenery by up to 17.
size_t samples(const GxPose& pose) { return pose.flat ? 6 : std::min<size_t>(pose.vertices.size() - 1, 16); }
const GxClip& sample(const GxPose& pose, size_t k) {
    const size_t n = samples(pose);
    return pose.vertices[n ? k * (pose.vertices.size() - 1) / n : 0];
}
// Scenery none of whose samples are near the screen and in front of the camera in both frames.
constexpr float unseen = -1;
// How far a pose moved on the screen: the largest change in a sample's position or depth. A point beside or behind
// the camera moves far across the screen while the camera barely turns, so scenery is measured only by samples near
// the screen in both frames. A plane off the screen counts as a jump.
float displacement(const GxPose& a, const GxPose& b) {
    if (a.vertices.size() != b.vertices.size()) return std::numeric_limits<float>::infinity();
    float worst = 0;
    bool visible = false;
    for (size_t k = 0; k <= samples(a); ++k) {
        const auto& p = sample(a, k);
        const auto& q = sample(b, k);
        if (p.w < 0.01f && q.w < 0.01f) continue;
        if (p.w < 0.01f || q.w < 0.01f) {
            if (a.flat) return 1;
            continue;
        }
        const float px = p.x / p.w, py = p.y / p.w, x = q.x / q.w, y = q.y / q.w;
        const bool on_screen = std::fabs(x) < 1.5f && std::fabs(y) < 1.5f;
        if (!a.flat && !(on_screen && std::fabs(px) < 1.5f && std::fabs(py) < 1.5f)) continue;
        visible |= on_screen;
        const float delta = std::max({std::fabs(x - px), std::fabs(y - py), std::fabs(p.w - q.w) / std::max(p.w, q.w)});
        if (!std::isfinite(delta)) return 1;
        worst = std::max(worst, delta);
    }
    if (visible) return worst;
    return a.flat ? 1 : unseen;
}
// The median turn of a pose's samples as seen from the camera, in radians. It stays small for points beside or behind
// the camera while the camera pans, and grows when the camera cuts to another view.
float turn(const GxPose& a, const GxPose& b) {
    std::array<float, 17> angles;
    size_t n = 0;
    for (size_t k = 0; k <= samples(a); ++k) {
        const auto& p = sample(a, k);
        const auto& q = sample(b, k);
        const float lengths = std::hypot(p.x, p.y, p.w) * std::hypot(q.x, q.y, q.w);
        if (!(lengths > 0) || !std::isfinite(lengths)) continue;
        angles[n++] = std::acos(std::clamp((p.x * q.x + p.y * q.y + p.w * q.w) / lengths, -1.f, 1.f));
    }
    if (!n) return std::numeric_limits<float>::infinity();
    std::nth_element(angles.begin(), angles.begin() + n / 2, angles.begin() + n);
    return angles[n / 2];
}
}

GxPose gx_capture_pose(const uint32_t* xf, uint8_t prim, uint8_t flags, uint64_t material,
                       const uint8_t* pieces, uint32_t count) {
    GxPose pose;
    if (!count) return pose;
    // Orthographic planes (menus, the map, the HUD and its text) are posed as perspective geometry is,
    // in the clip space the vertex shader produces. A plane matches only a plane.
    const bool flat = xf[0x1026] != 0;
    pose.flat = flat;
    pose.material = material;
    uint64_t hash = 1469598103934665603ull;
    hash_word(hash, prim | (uint32_t(flags) << 8) | (flat ? 1u << 16 : 0)); hash_word(hash, count);
    hash_word(hash, material); hash_word(hash, material >> 32);
    const auto f = [&](int i) { return std::bit_cast<float>(xf[i]); };
    const float sx = f(0x101a) < 0 ? -1 : 1, sy = f(0x101b) < 0 ? -1 : 1;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t n;
        std::memcpy(&n, pieces, 4); pieces += 4;
        hash_word(hash, n);
        const size_t start = pose.vertices.size();
        pose.vertices.resize(start + n);
        for (uint32_t v = 0; v < n; ++v, pieces += sizeof(GVtx)) {
            GVtx vertex;
            std::memcpy(&vertex, pieces, sizeof vertex);
            const int pm = vertex.mtx[0] * 4;
            const auto row = [&](int r) {
                const int m = pm + 4 * r;
                return vertex.pos[0] * f(m) + vertex.pos[1] * f(m+1) + vertex.pos[2] * f(m+2) + f(m+3);
            };
            const float x = row(0), y = row(1), z = row(2), w = flat ? 1 : -z;
            const float depth = (w * f(0x101f) + (f(0x1024) * z + f(0x1025)) * f(0x101c)) / 16777216.0f;
            pose.vertices[start + v] = {sx * (f(0x1020)*x + (flat ? f(0x1021) : f(0x1021)*z)),
                                        sy * (f(0x1022)*y + (flat ? f(0x1023) : f(0x1023)*z)), 2*depth - w, w};
            if (v == 0 || v == n/2 || v + 1 == n) {
                hash_word(hash, std::bit_cast<uint32_t>(vertex.tc[0][0]));
                hash_word(hash, std::bit_cast<uint32_t>(vertex.tc[0][1]));
            }
        }
    }
    pose.mesh = hash;
    return pose;
}

namespace {
// Planes drawn one after another from the same textures are a line of text, or the pieces of one
// panel. A letter also appears in other words, so such a run moves as a whole or not at all: it
// matches only a run of the same planes in the same order.
struct Run { size_t first, count; uint64_t planes; };
std::vector<Run> runs_of(const std::vector<GxPose>& poses, std::vector<char>& member) {
    std::vector<Run> runs;
    member.assign(poses.size(), 0);
    for (size_t i = 0; i < poses.size();) {
        size_t j = i + 1;
        if (poses[i].flat && !poses[i].vertices.empty())
            while (j < poses.size() && poses[j].flat && !poses[j].vertices.empty() && poses[j].material == poses[i].material) ++j;
        if (j - i >= 2) {
            uint64_t planes = 1469598103934665603ull;
            for (size_t k = i; k < j; ++k) {
                hash_word(planes, uint32_t(poses[k].mesh)); hash_word(planes, uint32_t(poses[k].mesh >> 32));
                member[k] = 1;
            }
            runs.push_back({i, j - i, planes});
        }
        i = j;
    }
    return runs;
}
}

bool gx_match_poses(const std::vector<GxPose>& previous, std::vector<GxPose>& current) {
    std::vector<char> previous_member, current_member;
    const auto previous_runs = runs_of(previous, previous_member);
    const auto current_runs = runs_of(current, current_member);
    std::unordered_multimap<uint64_t, size_t> candidates;
    for (size_t i = 0; i < previous.size(); ++i)
        if (!previous[i].vertices.empty() && !previous_member[i]) candidates.emplace(previous[i].mesh, i);
    // Counted apart: the scene's geometry [0] and the planes over it [1].
    size_t posed[2]{}, matched[2]{};
    bool moving[2]{};
    for (auto& pose : current) pose.previous = -1;
    std::unordered_multimap<uint64_t, size_t> run_candidates;
    for (size_t i = 0; i < previous_runs.size(); ++i) run_candidates.emplace(previous_runs[i].planes, i);
    for (const Run& run : current_runs) {
        auto [first, last] = run_candidates.equal_range(run.planes);
        auto best = last;
        float distance = 0.32f;
        for (auto it = first; it != last; ++it) {
            const Run& old = previous_runs[it->second];
            if (old.count != run.count) continue;
            float d = 0;
            for (size_t k = 0; k < run.count && d < distance; ++k)
                d = std::max(d, displacement(previous[old.first + k], current[run.first + k]));
            if (d < distance) { best = it; distance = d; }
        }
        if (best == last) continue;
        const Run& old = previous_runs[best->second];
        for (size_t k = 0; k < run.count; ++k) current[run.first + k].previous = static_cast<int>(old.first + k);
        run_candidates.erase(best);
        matched[1] += run.count;
        moving[1] |= distance > 0.00003f;
    }
    // Scenery seen in both frames decides whether the camera kept going: most of it is found nearby again.
    size_t checked = 0, kept = 0;
    std::vector<size_t> waiting;
    for (size_t index = 0; index < current.size(); ++index) {
        auto& pose = current[index];
        if (pose.vertices.empty()) continue;
        ++posed[pose.flat];
        if (current_member[index]) continue;
        auto [first, last] = candidates.equal_range(pose.mesh);
        auto best = last;
        float distance = 0.32f; // larger jumps snap, including teleports and cut cameras
        bool seen = false;
        for (auto it = first; it != last; ++it) {
            float d = displacement(previous[it->second], pose);
            seen |= d >= 0;
            if (d >= 0 && d < distance) { best = it; distance = d; }
        }
        if (!pose.flat && seen) { ++checked; kept += best != last; }
        if (best != last) {
            pose.previous = static_cast<int>(best->second);
            candidates.erase(best);
            ++matched[pose.flat];
            moving[pose.flat] |= distance > 0.00003f;
        } else if (!pose.flat && first != last) {
            waiting.push_back(index);
        }
    }
    // While the camera keeps going, large scenery close to it can turn quickly across the screen or have no sample
    // near the screen. Each such draw pairs with the draw of the same mesh at the same place in the previous frame's
    // order, provided the view from the camera turned only a little. Small quads, such as particles, are left alone.
    if (!waiting.empty() && checked && kept * 2 >= checked) {
        std::unordered_map<uint64_t, std::vector<size_t>> before, after;
        for (size_t i = 0; i < previous.size(); ++i)
            if (!previous[i].flat && !previous[i].vertices.empty() && !previous_member[i]) before[previous[i].mesh].push_back(i);
        for (size_t i = 0; i < current.size(); ++i)
            if (!current[i].flat && !current[i].vertices.empty() && !current_member[i]) after[current[i].mesh].push_back(i);
        for (size_t index : waiting) {
            auto& pose = current[index];
            const auto& order = after[pose.mesh];
            const auto& earlier = before[pose.mesh];
            if (order.size() != earlier.size()) continue;
            const size_t match = earlier[std::find(order.begin(), order.end(), index) - order.begin()];
            auto [first, last] = candidates.equal_range(pose.mesh);
            auto it = std::find_if(first, last, [&](const auto& item) { return item.second == match; });
            if (it == last) continue;
            const float d = displacement(previous[match], pose);
            if (!(d < 0 ? turn(previous[match], pose) < 0.35f : d < 1 && pose.vertices.size() > 4)) continue;
            pose.previous = static_cast<int>(match);
            candidates.erase(it);
            ++matched[0];
            moving[0] |= d > 0.00003f;
        }
    }
    // A different room or camera can reuse a handful of materials, and a different menu a handful
    // of panels. Each kind moves only when most of it is found again; the other follows the game frame.
    bool found[2], any = false;
    for (int kind = 0; kind < 2; ++kind) {
        found[kind] = matched[kind] * 3 >= posed[kind];
        any |= found[kind] && moving[kind];
    }
    if (!any) return false;
    for (auto& pose : current)
        if (pose.previous >= 0 && !found[pose.flat]) pose.previous = -1;
    return true;
}
