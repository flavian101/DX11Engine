#include "dxpch.h"
#include "ParticleSerialization.h"
#include <cmath>

namespace DXEngine
{
    namespace ParticleSerialization
    {
        using Json::Value;
        using namespace Particles;

        namespace
        {
            template<class E> struct Name { E value; const char* name; };
            const Name<ParticleBlend> kBlend[] = { { ParticleBlend::Alpha, "alpha" }, { ParticleBlend::Additive, "additive" } };
            const Name<ParticleSort> kSort[] = { { ParticleSort::Auto, "auto" }, { ParticleSort::Always, "always" }, { ParticleSort::Never, "never" } };
            const Name<ShapeType> kShape[] = { { ShapeType::Point, "point" }, { ShapeType::Box, "box" }, { ShapeType::Cone, "cone" }, { ShapeType::Line, "line" } };

            template<class E, size_t N> const char* NameOf(const Name<E> (&table)[N], E v) { for (const auto& r : table) if (r.value == v) return r.name; return table[0].name; }
            template<class E, size_t N> bool Parse(const Name<E> (&table)[N], const std::string& s, E& out) { for (const auto& r : table) if (s == r.name) { out = r.value; return true; } return false; }

            Value Floats(const float* v, size_t n) { Value a = Value::MakeArray(); for (size_t i = 0; i < n; ++i) a.Push(v[i]); return a; }
            Value Vec3(const Float3& v) { return Floats(&v.x, 3); }

            bool ReadNumbers(const Value& v, float* out, size_t n)
            {
                if (!v.IsArray() || v.Size() != n) return false;
                for (size_t i = 0; i < n; ++i) if (!v.At(i).IsNumber() || !std::isfinite(v.At(i).AsNumber())) return false;
                for (size_t i = 0; i < n; ++i) out[i] = v.At(i).AsFloat();
                return true;
            }

            struct Reader
            {
                const std::string& who;
                std::vector<std::string>& warnings;
                void Warn(const std::string& key, const char* what) const { warnings.push_back(who + ": particles '" + key + "' " + what + ", kept the default"); }

                void Num(const Value& o, const char* key, float& dst) const { if (o.Has(key)) { if (o[key].IsNumber() && std::isfinite(o[key].AsNumber())) dst = o[key].AsFloat(); else Warn(key, "is not a number"); } }
                void Int(const Value& o, const char* key, int& dst) const { if (o.Has(key)) { if (o[key].IsNumber() && std::isfinite(o[key].AsNumber())) dst = o[key].AsInt(dst); else Warn(key, "is not a number"); } }
                void Bool(const Value& o, const char* key, bool& dst) const { if (o.Has(key)) { if (o[key].IsBool()) dst = o[key].AsBool(); else Warn(key, "is not true or false"); } }
                void Vec(const Value& o, const char* key, Float3& dst) const { if (o.Has(key)) { float t[3]; if (ReadNumbers(o[key], t, 3)) dst = { t[0], t[1], t[2] }; else Warn(key, "is not 3 numbers"); } }
                void Pair(const Value& o, const char* key, float& a, float& b) const { if (o.Has(key)) { float t[2]; if (ReadNumbers(o[key], t, 2)) { a = t[0]; b = t[1]; } else Warn(key, "is not 2 numbers"); } }
                template<class E, size_t N> void Enum(const Value& o, const char* key, const Name<E> (&table)[N], E& dst) const
                { if (o.Has(key)) { if (!o[key].IsString() || !Parse(table, o[key].AsString(), dst)) Warn(key, "is not a known name"); } }

                void CurveOf(const Value& o, const char* key, Curve& dst) const
                {
                    if (!o.Has(key)) return;
                    Curve c;
                    const Value& a = o[key];
                    bool ok = a.IsArray() && a.Size() <= static_cast<size_t>(EmitterSettings::kCurveKeysMax);
                    for (size_t i = 0; ok && i < a.Size(); ++i) { float t[2]; ok = ReadNumbers(a.At(i), t, 2); if (ok) c.keys.push_back({ t[0], t[1] }); }
                    if (ok) dst = std::move(c); else Warn(key, "is not a list of [t, value] pairs");
                }
                void GradientOf(const Value& o, const char* key, Gradient& dst) const
                {
                    if (!o.Has(key)) return;
                    Gradient g;
                    const Value& a = o[key];
                    bool ok = a.IsArray() && a.Size() <= static_cast<size_t>(EmitterSettings::kCurveKeysMax);
                    for (size_t i = 0; ok && i < a.Size(); ++i) { float t[4]; ok = ReadNumbers(a.At(i), t, 4); if (ok) g.keys.push_back({ t[0], { t[1], t[2], t[3] } }); }
                    if (ok) dst = std::move(g); else Warn(key, "is not a list of [t, r, g, b]");
                }
            };

            Value CurveToJson(const Curve& c) { Value a = Value::MakeArray(); for (const CurveKey& k : c.keys) { Value p = Value::MakeArray(); p.Push(k.t).Push(k.value); a.Push(p); } return a; }
            Value GradientToJson(const Gradient& g) { Value a = Value::MakeArray(); for (const ColorKey& k : g.keys) { Value p = Value::MakeArray(); p.Push(k.t).Push(k.rgb.x).Push(k.rgb.y).Push(k.rgb.z); a.Push(p); } return a; }
        }

        Value ToJson(const ParticleEmitterComponent& c)
        {
            const EmitterSettings& s = c.settings;
            Value o = Value::MakeObject();
            o.Set("playing", c.playing).Set("timeScale", c.timeScale);
            if (c.trigger) o.Set("trigger", c.trigger.ToString()).Set("goesOn", c.goesOn);
            o.Set("maxParticles", s.maxParticles).Set("seed", static_cast<double>(s.seed)).Set("spawnRate", s.spawnRate);
            Value bursts = Value::MakeArray();
            for (const Burst& b : s.bursts) { Value bj = Value::MakeObject(); bj.Set("time", b.time).Set("count", b.count); bursts.Push(bj); }
            o.Set("bursts", bursts).Set("duration", s.duration).Set("loop", s.loop);
            const float life[2] = { s.lifetimeMin, s.lifetimeMax };
            o.Set("lifetime", Floats(life, 2)).Set("startVelocity", Vec3(s.startVelocity)).Set("velocityJitter", Vec3(s.velocityJitter));
            o.Set("gravity", Vec3(s.gravity)).Set("drag", s.drag).Set("windInfluence", s.windInfluence);

            Value shape = Value::MakeObject();
            const float launch[2] = { s.shape.launchSpeedMin, s.shape.launchSpeedMax };
            shape.Set("type", NameOf(kShape, s.shape.type)).Set("axis", Vec3(s.shape.axis)).Set("boxSize", Vec3(s.shape.boxSize))
                 .Set("radius", s.shape.radius).Set("length", s.shape.length).Set("spread", s.shape.spreadDegrees).Set("launchSpeed", Floats(launch, 2));
            o.Set("shape", shape);
            o.Set("sizeOverLife", CurveToJson(s.sizeOverLife)).Set("alphaOverLife", CurveToJson(s.alphaOverLife))
             .Set("colorOverLife", GradientToJson(s.colorOverLife)).Set("sizeVariation", s.sizeVariation);

            Value ground = Value::MakeObject();
            ground.Set("on", s.ground.on).Set("bounce", s.ground.bounce).Set("friction", s.ground.friction).Set("dies", s.ground.dies);
            o.Set("ground", ground);
            Value trail = Value::MakeObject();
            trail.Set("seconds", s.trail.seconds).Set("width", s.trail.width).Set("points", s.trail.points);
            o.Set("trail", trail);

            const ParticleRenderSettings& r = s.render;
            Value render = Value::MakeObject();
            render.Set("blend", NameOf(kBlend, r.blend)).Set("sort", NameOf(kSort, r.sort)).Set("texture", r.texture)
                  .Set("size", r.size).Set("randomRotation", r.randomRotation).Set("softness", r.softness).Set("lighting", r.lighting);
            Value fb = Value::MakeObject();
            fb.Set("columns", r.flipbook.columns).Set("rows", r.flipbook.rows).Set("frames", r.flipbook.frames).Set("overLife", r.flipbook.overLife)
              .Set("fps", r.flipbook.fps).Set("randomStart", r.flipbook.randomStart).Set("blendFrames", r.flipbook.blendFrames);
            render.Set("flipbook", fb);
            o.Set("render", render);
            return o;
        }

        void FromJson(const Value& j, ParticleEmitterComponent& out, std::vector<std::string>& warnings, const std::string& who)
        {
            const Reader rd{ who, warnings };
            EmitterSettings& s = out.settings;
            s = EmitterSettings();                                   // anything the file does not say is the default

            rd.Bool(j, "playing", out.playing);
            rd.Num(j, "timeScale", out.timeScale);
            if (j.Has("trigger") && !Uuid::Parse(j["trigger"].AsString(), out.trigger)) warnings.push_back(who + ": the trigger the particles wait for is not an id, they wait for none");
            rd.Bool(j, "goesOn", out.goesOn);
            rd.Int(j, "maxParticles", s.maxParticles);
            if (j.Has("seed")) { if (j["seed"].IsNumber() && std::isfinite(j["seed"].AsNumber()) && j["seed"].AsNumber() >= 0.0 && j["seed"].AsNumber() <= 4294967295.0) s.seed = static_cast<std::uint32_t>(j["seed"].AsNumber()); else rd.Warn("seed", "is not a whole number from 0 to 4294967295"); }
            rd.Num(j, "spawnRate", s.spawnRate);
            if (j.Has("bursts"))
            {
                const Value& a = j["bursts"];
                bool ok = a.IsArray() && a.Size() <= static_cast<size_t>(EmitterSettings::kBurstsMax);
                std::vector<Burst> list;
                for (size_t i = 0; ok && i < a.Size(); ++i)
                {
                    const Value& b = a.At(i);
                    ok = b.IsObject() && b["time"].IsNumber() && b["count"].IsNumber() && std::isfinite(b["time"].AsNumber());
                    if (ok) list.push_back({ b["time"].AsFloat(), b["count"].AsInt(0) });
                }
                if (ok) s.bursts = std::move(list); else rd.Warn("bursts", "is not a list of { time, count }");
            }
            rd.Num(j, "duration", s.duration);
            rd.Bool(j, "loop", s.loop);
            rd.Pair(j, "lifetime", s.lifetimeMin, s.lifetimeMax);
            rd.Vec(j, "startVelocity", s.startVelocity);
            rd.Vec(j, "velocityJitter", s.velocityJitter);
            rd.Vec(j, "gravity", s.gravity);
            rd.Num(j, "drag", s.drag);
            rd.Num(j, "windInfluence", s.windInfluence);

            if (j["shape"].IsObject())
            {
                const Value& sj = j["shape"];
                rd.Enum(sj, "type", kShape, s.shape.type);
                rd.Vec(sj, "axis", s.shape.axis);
                rd.Vec(sj, "boxSize", s.shape.boxSize);
                rd.Num(sj, "radius", s.shape.radius);
                rd.Num(sj, "length", s.shape.length);
                rd.Num(sj, "spread", s.shape.spreadDegrees);
                rd.Pair(sj, "launchSpeed", s.shape.launchSpeedMin, s.shape.launchSpeedMax);
            }
            rd.CurveOf(j, "sizeOverLife", s.sizeOverLife);
            rd.CurveOf(j, "alphaOverLife", s.alphaOverLife);
            rd.GradientOf(j, "colorOverLife", s.colorOverLife);
            rd.Num(j, "sizeVariation", s.sizeVariation);

            if (j["ground"].IsObject())
            {
                const Value& gj = j["ground"];
                rd.Bool(gj, "on", s.ground.on); rd.Num(gj, "bounce", s.ground.bounce); rd.Num(gj, "friction", s.ground.friction); rd.Bool(gj, "dies", s.ground.dies);
            }
            if (j["trail"].IsObject())
            {
                const Value& tj = j["trail"];
                rd.Num(tj, "seconds", s.trail.seconds); rd.Num(tj, "width", s.trail.width); rd.Int(tj, "points", s.trail.points);
            }

            if (j["render"].IsObject())
            {
                const Value& rj = j["render"];
                ParticleRenderSettings& r = s.render;
                rd.Enum(rj, "blend", kBlend, r.blend);
                rd.Enum(rj, "sort", kSort, r.sort);
                if (rj.Has("texture")) { if (rj["texture"].IsString()) r.texture = rj["texture"].AsString(); else rd.Warn("texture", "is not a text"); }
                rd.Num(rj, "size", r.size);
                rd.Num(rj, "randomRotation", r.randomRotation);
                rd.Num(rj, "softness", r.softness);
                rd.Num(rj, "lighting", r.lighting);
                if (rj["flipbook"].IsObject())
                {
                    const Value& fj = rj["flipbook"];
                    rd.Int(fj, "columns", r.flipbook.columns); rd.Int(fj, "rows", r.flipbook.rows); rd.Int(fj, "frames", r.flipbook.frames);
                    rd.Bool(fj, "overLife", r.flipbook.overLife); rd.Num(fj, "fps", r.flipbook.fps);
                    rd.Bool(fj, "randomStart", r.flipbook.randomStart); rd.Bool(fj, "blendFrames", r.flipbook.blendFrames);
                }
            }

            if (!(out.timeScale >= 0.0f && out.timeScale <= ParticleEmitterComponent::kTimeScaleMax)) out.timeScale = 1.0f;
            s.Clamp();
            out.settingsChanged = false;
            out.restartRequested = false;
        }
    }
}
