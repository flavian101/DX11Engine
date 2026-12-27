#include "ParticleRenderPack.h"
#include <algorithm>
#include <cmath>

namespace DXEngine::Particles {

float FlipbookFrame(const FlipbookSettings& f, float age, float lifetime, float random)
{
    const int frames = std::max(1, f.frames);
    if (frames <= 1) return 0.0f;
    if (!std::isfinite(age) || !std::isfinite(lifetime) || !std::isfinite(random) || !std::isfinite(f.fps)) return 0.0f;
    const float count = static_cast<float>(frames);
    float position;
    if (f.overLife) {
        const float t = lifetime > 0.0f ? std::clamp(age / lifetime, 0.0f, 1.0f) : 0.0f;
        position = t * count;
    } else {
        position = std::max(0.0f, age) * f.fps;
    }
    if (f.randomStart) position += std::clamp(random, 0.0f, 1.0f) * count;
    const bool wraps = !f.overLife || f.randomStart;     // one pass through the frames never goes past the last; a loop or an offset start wraps round
    if (wraps) position = std::fmod(position, count);
    return std::clamp(position, 0.0f, std::nextafter(count, 0.0f));   // strictly below `frames`: the cell index is never out of the sheet
}

bool ShouldSort(const ParticleRenderSettings& render)
{
    switch (render.sort) {
    case ParticleSort::Always: return true;
    case ParticleSort::Never: return false;
    case ParticleSort::Auto: break;
    }
    return render.blend == ParticleBlend::Alpha;
}

ParticleDrawConstants InstancePacker::MakeConstants(const ParticleRenderSettings& render, bool hasTexture)
{
    ParticleDrawConstants c{};
    c.flipbook[0] = static_cast<float>(std::max(1, render.flipbook.columns));
    c.flipbook[1] = static_cast<float>(std::max(1, render.flipbook.rows));
    c.flipbook[2] = static_cast<float>(std::max(1, render.flipbook.frames));
    c.flipbook[3] = render.flipbook.blendFrames ? 1.0f : 0.0f;
    c.flags[0] = hasTexture ? 1.0f : 0.0f;
    c.flags[1] = render.blend == ParticleBlend::Additive ? 1.0f : 0.0f;
    c.flags[2] = render.softness;
    c.flags[3] = render.lighting;
    return c;
}

PackResult InstancePacker::Pack(const Emitter& emitter, const CameraView& camera)
{
    PackResult result;
    const EmitterSettings& settings = emitter.Settings();
    const ParticleRenderSettings& render = settings.render;
    emitter.SampleAppearance(appearance_);

    const std::size_t n = emitter.Count();
    depth_.resize(n);
    order_.clear();
    order_.reserve(n);
    const std::vector<Float3>& positions = emitter.Positions();
    for (std::size_t i = 0; i < n; ++i) {
        const float size = render.size * appearance_.sizes[i];
        const float alpha = appearance_.alphas[i];
        if (!(size > 0.0f) || !(alpha > 0.0f)) continue;     // nothing to see: not sent
        const Float3& p = positions[i];
        const float depth = (p.x - camera.position.x) * camera.forward.x + (p.y - camera.position.y) * camera.forward.y + (p.z - camera.position.z) * camera.forward.z;
        if (depth < -size * 0.7071f) continue;               // wholly behind the camera (the quad's half diagonal is 0.7071 x its size)
        depth_[i] = depth;
        order_.push_back(static_cast<std::uint32_t>(i));
    }

    if (ShouldSort(render)) {
        // Far to near. The index breaks ties, so this is a total order: the result does not depend on how std::sort happens to arrange equal keys.
        std::sort(order_.begin(), order_.end(), [this](std::uint32_t a, std::uint32_t b) {
            if (depth_[a] != depth_[b]) return depth_[a] > depth_[b];
            return a < b;
        });
    }

    instances_.resize(order_.size());
    const float turn = 6.28318530717959f * render.randomRotation;
    const std::vector<float>& ages = emitter.Ages();
    const std::vector<float>& lifetimes = emitter.Lifetimes();
    const std::vector<float>& randoms = emitter.Randoms();
    for (std::size_t k = 0; k < order_.size(); ++k) {
        const std::uint32_t i = order_[k];
        ParticleInstance& out = instances_[k];
        const Float3& p = positions[i];
        out.position[0] = p.x; out.position[1] = p.y; out.position[2] = p.z;
        out.size = render.size * appearance_.sizes[i];
        out.color[0] = appearance_.colors[i].x; out.color[1] = appearance_.colors[i].y; out.color[2] = appearance_.colors[i].z;
        out.color[3] = appearance_.alphas[i];
        out.frame = FlipbookFrame(render.flipbook, ages[i], lifetimes[i], randoms[i]);
        out.rotation = randoms[i] * turn;
        out.pad[0] = out.pad[1] = 0.0f;

        const float h = out.size * 0.7071f;
        if (k == 0) {
            result.boundsMin = { p.x - h, p.y - h, p.z - h };
            result.boundsMax = { p.x + h, p.y + h, p.z + h };
        } else {
            result.boundsMin = { std::min(result.boundsMin.x, p.x - h), std::min(result.boundsMin.y, p.y - h), std::min(result.boundsMin.z, p.z - h) };
            result.boundsMax = { std::max(result.boundsMax.x, p.x + h), std::max(result.boundsMax.y, p.y + h), std::max(result.boundsMax.z, p.z + h) };
        }
    }
    result.count = instances_.size();

    trails_.clear();
    trailPoints_ = 0;
    if (settings.trail.seconds > 0.0f && settings.trail.width > 0.0f) {
        trailPoints_ = static_cast<std::uint32_t>(settings.trail.points + 1);
        trails_.reserve(order_.size() * trailPoints_);
        for (std::size_t k = 0; k < order_.size(); ++k) {
            emitter.TrailOf(order_[k], trail_);
            for (std::uint32_t n = 0; n < trailPoints_; ++n) {
                const float left = 1.0f - static_cast<float>(n) / static_cast<float>(trailPoints_ - 1);
                ParticleInstance out = instances_[k];
                const Float3& p = trail_[n];
                out.position[0] = p.x; out.position[1] = p.y; out.position[2] = p.z;
                out.size *= settings.trail.width * (0.25f + 0.75f * left);
                out.color[3] *= left;
                trails_.push_back(out);
                result.boundsMin = { std::min(result.boundsMin.x, p.x), std::min(result.boundsMin.y, p.y), std::min(result.boundsMin.z, p.z) };
                result.boundsMax = { std::max(result.boundsMax.x, p.x), std::max(result.boundsMax.y, p.y), std::max(result.boundsMax.z, p.z) };
            }
        }
    }
    return result;
}

}  // namespace DXEngine::Particles
