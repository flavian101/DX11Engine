#include "dxpch.h"
#include "scene/rock/RockJson.h"
#include "scene/ComponentSerialization.h"
#include <cmath>

namespace DXEngine
{
    using Json::Value;
    using namespace SceneJson;

    namespace
    {
        constexpr float kMoveUnit = 16384.0f;

        template<class T> struct Field { const char* key; float T::* field; };
        const Field<RockShape> kShapeFields[] = {
            { "lumps", &RockShape::lumps }, { "lumpScale", &RockShape::lumpScale }, { "roughness", &RockShape::roughness },
            { "cuts", &RockShape::cuts }, { "cracks", &RockShape::cracks }, { "crackScale", &RockShape::crackScale },
            { "strata", &RockShape::strata }, { "strataSpacing", &RockShape::strataSpacing }, { "strataTilt", &RockShape::strataTilt },
            { "taper", &RockShape::taper }, { "erosion", &RockShape::erosion }, { "flatBase", &RockShape::flatBase } };
        const Field<RockLook> kLookFields[] = {
            { "variation", &RockLook::variation }, { "cavity", &RockLook::cavity }, { "edgeWear", &RockLook::edgeWear },
            { "cover", &RockLook::cover }, { "coverSoftness", &RockLook::coverSoftness }, { "tile", &RockLook::tile } };

        uint32_t Count(const Value& v, uint32_t fallback)
        {
            const double n = v.AsNumber(-1.0);
            return n >= 0.0 && n <= 4294967295.0 && std::isfinite(n) ? static_cast<uint32_t>(n) : fallback;
        }
    }

    namespace RockJson
    {
        Value ToJson(const RockComponent& rock)
        {
            const RockShape& s = rock.shape;
            Value o = Value::MakeObject();
            if (!rock.preset.empty()) o.Set("preset", rock.preset);
            o.Set("size", Floats(&s.size.x, 3)).Set("seed", static_cast<double>(s.seed)).Set("detail", s.detail).Set("faces", s.faces);
            for (const auto& f : kShapeFields) o.Set(f.key, s.*f.field);
            o.Set("faceted", s.faceted);

            const RockLook& l = rock.look;
            Value look = Value::MakeObject();
            look.Set("color", Floats(&l.color.x, 3)).Set("coverColor", Floats(&l.coverColor.x, 3));
            for (const auto& f : kLookFields) look.Set(f.key, l.*f.field);
            o.Set("look", std::move(look));

            if (!rock.sculpt.Empty())
            {
                std::vector<uint32_t> points;
                std::vector<int32_t> moves;
                for (size_t i = 0; i < rock.sculpt.offsets.size(); ++i)
                {
                    const DirectX::XMFLOAT3& m = rock.sculpt.offsets[i];
                    const auto q = [](float v) { return static_cast<int32_t>(std::lround(std::clamp(v, -100000.0f, 100000.0f) * kMoveUnit)); };
                    const int32_t x = q(m.x), y = q(m.y), z = q(m.z);
                    if (x == 0 && y == 0 && z == 0) continue;
                    points.push_back(static_cast<uint32_t>(i));
                    moves.insert(moves.end(), { x, y, z });
                }
                Value sculpt = Value::MakeObject();
                sculpt.Set("detail", rock.sculpt.detail)
                      .Set("points", ToBase64(points.data(), points.size() * sizeof(uint32_t)))
                      .Set("moves", ToBase64(moves.data(), moves.size() * sizeof(int32_t)));
                o.Set("sculpt", std::move(sculpt));
            }
            return o;
        }

        RockComponent FromJson(const Value& j, std::string* warning)
        {
            RockComponent rock;
            RockShape& s = rock.shape;
            rock.preset = j["preset"].AsString();
            ReadFloats(j["size"], &s.size.x, 3);
            s.seed = Count(j["seed"], s.seed);
            s.detail = Count(j["detail"], s.detail);
            s.faces = Count(j["faces"], s.faces);
            for (const auto& f : kShapeFields) ReadFloat(j[f.key], s.*f.field);
            s.faceted = j["faceted"].AsBool(s.faceted);
            Rocks::Sanitize(s);

            const Value& look = j["look"];
            RockLook& l = rock.look;
            ReadFloats(look["color"], &l.color.x, 3);
            ReadFloats(look["coverColor"], &l.coverColor.x, 3);
            for (const auto& f : kLookFields) ReadFloat(look[f.key], l.*f.field);
            Rocks::Sanitize(l);

            const Value& sculpt = j["sculpt"];
            if (sculpt.IsObject())
            {
                const uint32_t detail = Count(sculpt["detail"], 0);
                const std::vector<uint32_t> points = FromBase64<uint32_t>(sculpt["points"].AsString());
                const std::vector<int32_t> moves = FromBase64<int32_t>(sculpt["moves"].AsString());
                const bool fits = detail >= Rocks::kMinDetail && detail <= Rocks::kMaxDetail && moves.size() == points.size() * 3;
                const size_t n = fits ? Rocks::BallAt(detail)->directions.size() : 0;
                bool inRange = fits;
                for (const uint32_t p : points) inRange = inRange && p < n;
                if (inRange)
                {
                    rock.sculpt.detail = detail;
                    rock.sculpt.offsets.assign(n, DirectX::XMFLOAT3{ 0, 0, 0 });
                    for (size_t k = 0; k < points.size(); ++k)
                        rock.sculpt.offsets[points[k]] = { moves[k * 3] / kMoveUnit, moves[k * 3 + 1] / kMoveUnit, moves[k * 3 + 2] / kMoveUnit };
                }
                else if (warning) *warning = "its sculpting could not be read and was left out";
            }
            return rock;
        }
    }
}
