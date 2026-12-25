#include "dxpch.h"
#include "scene/prefab/PrefabText.h"
#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace DXEngine::PrefabText
{
    using Json::Value;

    namespace
    {
        using IdMap = std::unordered_map<std::string, std::string>;

        // Every text in it that is one of the ids becomes the other one.
        void Translate(Value& v, const IdMap& ids)
        {
            if (v.IsString())
            {
                if (v.AsString().size() != 16) return;
                if (const auto it = ids.find(v.AsString()); it != ids.end()) v = Value(it->second);
            }
            else if (v.IsArray()) { for (size_t i = 0; i < v.Size(); ++i) Translate(*v.Element(i), ids); }
            else if (v.IsObject()) { for (const std::string& key : v.Keys()) Translate(*v.Find(key), ids); }
        }

        // The linked copies inside a prefab (LinkedCopies) are linked to each other in every copy, never across copies.
        void TranslateLink(Value& data, Uuid root)
        {
            Uuid group;
            if (Value* link = data.Find("link"); link && Uuid::Parse(link->AsString(), group)) *link = Value(Uuid::Combine(root, group).ToString());
        }

        std::unordered_map<Uuid, int> IndexOf(const PrefabNodes& nodes)
        {
            std::unordered_map<Uuid, int> index;
            for (size_t i = 0; i < nodes.size(); ++i) index.emplace(nodes[i].id, static_cast<int>(i));
            return index;
        }

        std::vector<int> Parents(const PrefabNodes& nodes)
        {
            const auto index = IndexOf(nodes);
            std::vector<int> parents(nodes.size(), -1);
            for (size_t i = 0; i < nodes.size(); ++i)
                if (const auto it = index.find(nodes[i].parent); it != index.end() && it->second != static_cast<int>(i)) parents[i] = it->second;
            return parents;
        }

        // How many roots of copies lie between a node and its owner; 0 when the owner is not above it.
        int RootsBetween(const PrefabNodes& nodes, const std::vector<int>& parents, int node, int owner)
        {
            int roots = 0, steps = 0;
            for (int at = parents[static_cast<size_t>(node)]; at >= 0 && steps < 100000; at = parents[static_cast<size_t>(at)], ++steps)
            {
                if (at == owner) return roots;
                if (!nodes[static_cast<size_t>(at)].file.empty()) ++roots;
            }
            return 0;
        }

        Uuid ReadId(const Value& v)
        {
            Uuid id;
            if (!v.IsString() || !Uuid::Parse(v.AsString(), id)) return Uuid();
            return id;
        }

        // '/' separates the steps of a path: in a key it is written ~1 (and ~ is ~0), as JSON pointers do
        std::string Step(const std::string& path, const std::string& key)
        {
            std::string out = path.empty() ? std::string() : path + "/";
            for (const char c : key)
            {
                if (c == '~') out += "~0";
                else if (c == '/') out += "~1";
                else out += c;
            }
            return out;
        }

        bool ListOfObjects(const Value& v)
        {
            if (!v.IsArray() || v.Size() == 0) return false;
            for (size_t i = 0; i < v.Size(); ++i) if (!v.At(i).IsObject()) return false;
            return true;
        }

        Value Ids(const std::vector<Uuid>& ids)
        {
            Value list = Value::MakeArray();
            for (const Uuid id : ids) list.Push(id.ToString());
            return list;
        }

        // An entity on its own, as a scene file has always written one.
        Value Plain(const PrefabNode& node)
        {
            Value o = Value::MakeObject();
            o.Set("id", node.id.ToString()).Set("name", node.name);
            if (!node.parent.IsNull()) o.Set("parent", node.parent.ToString());
            for (const std::string& key : node.data.Keys()) o.Set(key, node.data[key]);
            return o;
        }
    }

    std::vector<std::string> Split(const std::string& path)
    {
        std::vector<std::string> steps(1);
        for (size_t i = 0; i < path.size(); ++i)
        {
            if (path[i] == '/') steps.emplace_back();
            else if (path[i] == '~' && i + 1 < path.size() && (path[i + 1] == '0' || path[i + 1] == '1')) steps.back() += path[++i] == '0' ? '~' : '/';
            else steps.back() += path[i];
        }
        return steps;
    }

    void Diff(const Value& from, const Value& to, const std::string& path, Value& set, std::vector<std::string>& unset)
    {
        if (from.IsObject() && to.IsObject())
        {
            for (const std::string& key : to.Keys())
            {
                if (from.Has(key)) Diff(from[key], to[key], Step(path, key), set, unset);
                else               set.Set(Step(path, key), to[key]);
            }
            for (const std::string& key : from.Keys())
                if (!to.Has(key)) unset.push_back(Step(path, key));
            return;
        }
        if (from.Size() == to.Size() && ListOfObjects(from) && ListOfObjects(to))
        {
            for (size_t i = 0; i < to.Size(); ++i) Diff(from.At(i), to.At(i), Step(path, std::to_string(i)), set, unset);
            return;
        }
        if (!from.SameAs(to)) set.Set(path, to);
    }

    namespace
    {
        // The value a step leads to; null when there is none.
        Value* Next(Value& in, const std::string& step)
        {
            if (in.IsObject()) return in.Find(step);
            if (!in.IsArray() || step.empty() || step.size() > 6 || step.find_first_not_of("0123456789") != std::string::npos) return nullptr;
            return in.Element(static_cast<size_t>(std::stoul(step)));
        }
    }

    bool Set(Value& in, const std::string& path, const Value& value)
    {
        const std::vector<std::string> steps = Split(path);
        Value* at = &in;
        for (size_t i = 0; i + 1 < steps.size(); ++i)
            if (!(at = Next(*at, steps[i]))) return false;
        if (at->IsObject()) { at->Set(steps.back(), value); return true; }
        Value* element = Next(*at, steps.back());
        if (element) *element = value;
        return element != nullptr;
    }

    bool Unset(Value& in, const std::string& path)
    {
        const std::vector<std::string> steps = Split(path);
        Value* at = &in;
        for (size_t i = 0; i + 1 < steps.size(); ++i)
            if (!(at = Next(*at, steps[i]))) return false;
        return at->Erase(steps.back());
    }

    std::vector<int> Owners(const PrefabNodes& nodes)
    {
        const std::vector<int> parents = Parents(nodes);
        std::vector<int> owners(nodes.size(), -1);
        for (size_t i = 0; i < nodes.size(); ++i)
        {
            if (nodes[i].part.IsNull()) continue;
            int skip = nodes[i].up;
            size_t steps = 0;
            for (int at = parents[i]; at >= 0 && steps <= nodes.size(); at = parents[static_cast<size_t>(at)], ++steps)
                if (!nodes[static_cast<size_t>(at)].file.empty() && skip-- == 0) { owners[i] = at; break; }
        }
        return owners;
    }

    Value ToValue(const PrefabNode& node)
    {
        Value o = Plain(node);
        if (!node.file.empty() || !node.part.IsNull())
        {
            Value marks = Value::MakeObject();
            if (!node.file.empty())    marks.Set("file", node.file);
            if (!node.part.IsNull())   marks.Set("part", node.part.ToString());
            if (node.up > 0)           marks.Set("up", node.up);
            if (!node.missing.empty()) marks.Set("missing", node.missing);
            if (!node.waiting.empty()) marks.Set("waiting", node.waiting);
            o.Set("instance", std::move(marks));
        }
        if (!node.children.empty()) o.Set("children", Ids(node.children));
        return o;
    }

    namespace
    {
        const char* const kOwnPlace[] = { "transform/position", "transform/rotation" };      // what a copy has of its own, also when its file is not there

        // One saying about a copy: "changes", "removed", "ids"; and "of", the id of the copy it was said about when that is another one (this
        // one is its duplicate): the ids in it are that one's.
        struct Said
        {
            const Value* text;
            Uuid of;
            IdMap ids;                                   // the other one's ids -> this one's
            std::unordered_set<std::string> others;      // the parts' ids there
        };

        // What could not be used, to be said again as it was.
        Value Left(const Said& s, Value changes, Value removed, bool someIds)
        {
            Value left = Value::MakeObject();
            if (changes.Size() > 0) left.Set("changes", std::move(changes));
            if (removed.Size() > 0) left.Set("removed", std::move(removed));
            if (left.Size() == 0 && !(someIds && s.of.IsNull())) return left;
            if ((*s.text)["ids"].Size() > 0) left.Set("ids", (*s.text)["ids"]);
            if (!s.of.IsNull()) left.Set("of", s.of.ToString());
            return left;
        }

        // A size of 1 says nothing about something whose file is not there: that has the size.
        void StripUsualScale(Value& data)
        {
            Value* transform = data.Find("transform");
            const Value* scale = transform ? transform->Find("scale") : nullptr;
            if (!scale) return;
            for (size_t i = 0; i < scale->Size(); ++i) if (scale->At(i).AsNumber() != 1.0) return;
            transform->Erase("scale");
        }

        void StripOf(Value& said, Uuid own) { if (said["of"].AsString() == own.ToString()) said.Erase("of"); }
    }

    PrefabNodes Expand(const Value& entry, Uuid id, Uuid parent, const PrefabContent& content, std::vector<std::string>& warnings)
    {
        const PrefabNodes& parts = content.nodes;
        PrefabNodes out;
        if (parts.empty()) return out;
        const std::vector<int> owners = Owners(parts), parents = Parents(parts);
        const auto known = IndexOf(parts);
        // a prefab inside this one could not be read: what is said about parts that are not here may be about its
        const bool lacking = std::any_of(parts.begin(), parts.end(), [](const PrefabNode& p) { return !p.missing.empty() || !p.waiting.empty(); });

        // ---- what is said about this copy: now, and before a file went away (what is said now counts)
        std::vector<Said> all;
        const Value& waited = entry["prefab"]["waiting"];
        all.push_back({ &entry["prefab"], ReadId(entry["prefab"]["of"]), {}, {} });
        for (size_t i = 0; i < waited.Size(); ++i) all.push_back({ &waited.At(i), ReadId(waited.At(i)["of"]), {}, {} });
        for (Said& s : all) if (s.of == id) s.of = Uuid();

        // ---- the ids here (an owner comes before what it owns)
        const auto idsOf = [&](Uuid root, const auto& kept)
        {
            std::vector<Uuid> ids(parts.size());
            for (size_t i = 0; i < parts.size(); ++i)
            {
                const int owner = owners[i];
                if (i == 0) ids[i] = root;
                else if (const Uuid own = kept(parts[i].id.ToString()); !own.IsNull()) ids[i] = own;
                else ids[i] = Uuid::Combine(ids[owner < 0 ? 0 : static_cast<size_t>(owner)], owner < 0 ? parts[i].id : parts[i].part);
            }
            return ids;
        };
        const std::vector<Uuid> ids = idsOf(id, [&](const std::string& part)
        {
            for (const Said& s : all) if (s.of.IsNull()) if (const Uuid own = ReadId((*s.text)["ids"][part]); !own.IsNull()) return own;
            return Uuid();
        });
        IdMap translate;
        std::unordered_set<Uuid> here(ids.begin(), ids.end());
        for (size_t i = 0; i < parts.size(); ++i) translate[parts[i].id.ToString()] = ids[i].ToString();
        for (Said& s : all)
        {
            if (s.of.IsNull()) continue;
            const std::vector<Uuid> theirs = idsOf(s.of, [&](const std::string& part) { return ReadId((*s.text)["ids"][part]); });
            for (size_t i = 0; i < parts.size(); ++i) { s.ids[theirs[i].ToString()] = ids[i].ToString(); s.others.insert(theirs[i].ToString()); }
        }

        // ---- each change to its part; what has none, or cannot be done now, is left
        std::unordered_map<Uuid, Value> changes;
        std::unordered_set<Uuid> removed, putOff;            // putOff: parts that were moved below something that is not here
        Value left = Value::MakeArray();
        for (const Said& s : all)
        {
            Value later = Value::MakeArray(), goneLater = Value::MakeArray();
            const Value& list = (*s.text)["changes"];
            for (size_t i = 0; i < list.Size(); ++i)
            {
                const Uuid part = ReadId(list.At(i)["part"]);
                const auto at = known.find(part);
                if (at == known.end()) { if (lacking) later.Push(list.At(i)); continue; }
                Value change = list.At(i), rest = Value::MakeObject();
                rest.Set("part", part.ToString());
                if (!parts[static_cast<size_t>(at->second)].missing.empty() && at->second > 0)
                {
                    // only the place of it is here, not what it is
                    Value now = Value::MakeObject(), set = Value::MakeObject();
                    for (const std::string& path : change["set"].Keys())
                        (std::find(std::begin(kOwnPlace), std::end(kOwnPlace), path) != std::end(kOwnPlace) ? now : set).Set(path, change["set"][path]);
                    change.Erase("set");
                    if (now.Size() > 0) change.Set("set", std::move(now));
                    if (set.Size() > 0) rest.Set("set", std::move(set));
                    if (change.Has("unset")) { rest.Set("unset", change["unset"]); change.Erase("unset"); }
                }
                if (const Uuid moved = ReadId(change["parent"]); !moved.IsNull())
                {
                    const bool isHere = s.of.IsNull() ? here.count(moved) > 0 : s.others.count(moved.ToString()) > 0;
                    if (!isHere && (lacking || !s.of.IsNull()))                  // below a part that is not there, or something of the other copy's
                    {
                        if (lacking) rest.Set("parent", change["parent"]);
                        change.Erase("parent");
                        putOff.insert(part);
                    }
                }
                if (lacking)                                                 // an order that names what is not there is wanted once it is
                    for (size_t k = 0; k < change["children"].Size() && !rest.Has("children"); ++k)
                        if (const Uuid child = ReadId(change["children"].At(k)); s.of.IsNull() ? !here.count(child) : !s.others.count(child.ToString()))
                            rest.Set("children", change["children"]);
                if (rest.Size() > 1) later.Push(std::move(rest));
                if (!s.of.IsNull()) Translate(change, s.ids);
                const auto [mine, first] = changes.emplace(part, change);
                if (first) continue;
                for (const std::string& key : change.Keys())
                {
                    if (key == "set")
                    {
                        if (!mine->second.Has("set")) mine->second.Set("set", Value::MakeObject());
                        Value& set = *mine->second.Find("set");
                        for (const std::string& path : change["set"].Keys()) if (!set.Has(path)) set.Set(path, change["set"][path]);
                    }
                    else if (key == "unset" && mine->second.Has("unset"))
                        for (size_t k = 0; k < change["unset"].Size(); ++k) mine->second.Find("unset")->Push(change["unset"].At(k));
                    else if (!mine->second.Has(key)) mine->second.Set(key, change[key]);
                }
            }
            const Value& gone = (*s.text)["removed"];
            for (size_t i = 0; i < gone.Size(); ++i)
                if (const Uuid part = ReadId(gone.At(i)); known.count(part)) removed.insert(part);
                else if (lacking) goneLater.Push(gone.At(i));
            bool someIds = false;
            for (const std::string& part : (*s.text)["ids"].Keys()) if (Uuid p; Uuid::Parse(part, p) && !known.count(p)) someIds = lacking;
            Value rest = Left(s, std::move(later), std::move(goneLater), someIds);
            if (rest.Size() == 0) continue;
            if (!rest.Has("of")) rest.Set("of", id.ToString());                 // (a duplicate has another id: then it says whose this is)
            left.Push(std::move(rest));
        }

        std::vector<int> place(parts.size(), -1);            // where each part is in 'out'
        std::vector<int> ownerOut;                           // for each of 'out' the root of the copy it is part of, there
        for (size_t i = 0; i < parts.size(); ++i)
        {
            const auto found = changes.find(parts[i].id);
            static const Value kNothing;
            const Value& change = found == changes.end() ? kNothing : found->second;
            Uuid moved = ReadId(change["parent"]);
            const int above = parents[i];
            // where it was moved to is not there, and where it is in the file was deleted: below the copy it is part of, it is not deleted with that
            const size_t owner = owners[i] < 0 ? 0 : static_cast<size_t>(owners[i]);
            if (moved.IsNull() && putOff.count(parts[i].id) && (above < 0 || place[static_cast<size_t>(above)] < 0) && place[owner] >= 0) moved = ids[owner];
            if (i > 0 && (removed.count(parts[i].id) || (moved.IsNull() && (above < 0 || place[static_cast<size_t>(above)] < 0)))) continue;

            PrefabNode node;
            node.id = ids[i];
            node.parent = i == 0 ? parent : !moved.IsNull() ? moved : ids[static_cast<size_t>(above)];
            node.name = i == 0 && entry["name"].IsString() ? entry["name"].AsString() : change["name"].IsString() ? change["name"].AsString() : parts[i].name;
            node.data = parts[i].data;
            Translate(node.data, translate);
            TranslateLink(node.data, id);
            if (i == 0)
            {
                node.file = content.file;
                for (const char* own : { "position", "rotation" })
                    if (entry["transform"].Has(own)) Set(node.data, std::string("transform/") + own, entry["transform"][own]);
            }
            else
            {
                node.file = parts[i].file;
                node.missing = parts[i].missing;
                node.waiting = parts[i].waiting;
                node.part = owners[i] < 0 ? parts[i].id : parts[i].part;
            }
            for (const std::string& path : change["set"].Keys())
                if (!Set(node.data, path, change["set"][path]))
                    warnings.push_back("'" + node.name + "' in a copy of '" + content.file + "': " + path + " is no longer in the prefab, its change was left out");
            for (size_t k = 0; k < change["unset"].Size(); ++k) Unset(node.data, change["unset"].At(k).AsString());      // gone from the prefab too: fine
            if (i == 0)                                      // what it was given while its file was away (Compact writes nothing else there)
            {
                for (const std::string& key : entry.Keys())
                    if (key != "id" && key != "name" && key != "parent" && key != "prefab" && key != "children" && key != "transform") node.data.Set(key, entry[key]);
                if (entry["transform"].Has("scale")) Set(node.data, "transform/scale", entry["transform"]["scale"]);
            }
            for (size_t k = 0; k < change["children"].Size(); ++k)
                if (const Uuid child = ReadId(change["children"].At(k)); !child.IsNull()) node.children.push_back(child);

            place[i] = static_cast<int>(out.size());
            ownerOut.push_back(i == 0 ? -1 : place[owners[i] < 0 ? 0 : static_cast<size_t>(owners[i])]);
            out.push_back(std::move(node));
        }

        const std::vector<int> parentsOut = Parents(out);
        for (size_t i = 1; i < out.size(); ++i)
        {
            if (ownerOut[i] < 0) { out[i].part = Uuid(); continue; }          // (it was moved out of a prefab inside this one that is not there any more)
            out[i].up = RootsBetween(out, parentsOut, static_cast<int>(i), ownerOut[i]);
        }
        if (left.Size() > 0) out[0].waiting = left.Dump(0);
        return out;
    }

    std::vector<Value> Compact(const PrefabNodes& nodes, const ContentOf& contentOf)
    {
        const std::vector<int> owners = Owners(nodes), parents = Parents(nodes);
        std::vector<size_t> last(nodes.size());                               // one past the last node below each
        for (size_t i = nodes.size(); i-- > 0;)
        {
            last[i] = std::max(last[i], i + 1);
            if (parents[i] >= 0) last[static_cast<size_t>(parents[i])] = std::max(last[static_cast<size_t>(parents[i])], last[i]);
        }

        // What is written, in the order it is read back: that decides the order of children (see the end)
        struct Written { Value entry; std::unordered_map<size_t, std::pair<Uuid, Value>> changes; std::vector<size_t> order; bool copy = false; };
        std::vector<Written> all;
        std::vector<bool> done(nodes.size(), false);
        std::vector<size_t> sequence(nodes.size(), 0), entryOf(nodes.size(), 0);
        size_t next = 0;

        for (size_t root = 0; root < nodes.size(); ++root)
        {
            if (done[root]) continue;
            const PrefabNode& self = nodes[root];
            done[root] = true;
            Written w;
            const std::shared_ptr<const PrefabContent> content = !self.file.empty() && self.missing.empty() ? contentOf(self) : nullptr;
            if (!content || content->nodes.empty())
            {
                w.entry = Plain(self);
                if (!self.missing.empty())
                {
                    // the file is not there: what the scene said about this copy is said again
                    Value said = Json::Parse(self.missing).value;
                    StripOf(said, self.id);
                    if (Value* waiting = said.Find("waiting")) for (size_t i = 0; i < waiting->Size(); ++i) StripOf(*waiting->Element(i), self.id);
                    w.entry.Set("prefab", std::move(said));
                    StripUsualScale(w.entry);
                }
                else if (!self.file.empty()) w.entry = ToValue(self);         // not known: in full, with its marks
                sequence[root] = next++;
                entryOf[root] = all.size();
                all.push_back(std::move(w));
                continue;
            }

            const PrefabNodes& parts = content->nodes;
            const auto partIndex = IndexOf(parts);
            const std::vector<int> partOwners = Owners(parts), partParents = Parents(parts);

            // ---- which entity is which part
            std::vector<int> nodeOf(parts.size(), -1);
            std::unordered_map<size_t, Uuid> idInFile;                         // per node
            idInFile[root] = parts[0].id;
            nodeOf[0] = static_cast<int>(root);
            for (size_t i = root + 1; i < last[root]; ++i)
            {
                if (done[i] || owners[i] < static_cast<int>(root)) continue;
                const auto owner = idInFile.find(static_cast<size_t>(owners[i]));
                if (owner == idInFile.end()) continue;
                const Uuid inFile = static_cast<size_t>(owners[i]) == root ? nodes[i].part : Uuid::Combine(owner->second, nodes[i].part);
                const auto part = partIndex.find(inFile);
                if (part == partIndex.end() || part->second == 0 || nodeOf[static_cast<size_t>(part->second)] >= 0 || parts[static_cast<size_t>(part->second)].file != nodes[i].file) continue;
                nodeOf[static_cast<size_t>(part->second)] = static_cast<int>(i);
                idInFile[i] = inFile;
            }

            // ---- a prefab inside this one that could not be read when the scene was: its place is here, but not its parts, which are not
            // deleted for that (also when the file is there by now). What was said about them waits.
            std::vector<bool> empty(parts.size(), false), asleep(parts.size(), false);
            bool anyEmpty = false;
            for (size_t p = 1; p < parts.size(); ++p)
            {
                if (nodeOf[p] >= 0) { empty[p] = !nodes[static_cast<size_t>(nodeOf[p])].missing.empty(); anyEmpty = anyEmpty || empty[p]; continue; }
                for (const int above : { partOwners[p], partParents[p] })
                    if (above >= 0 && (empty[static_cast<size_t>(above)] || asleep[static_cast<size_t>(above)])) asleep[p] = true;
            }

            // ---- the ids
            std::vector<Uuid> ids(parts.size());
            IdMap translate;
            Value kept = Value::MakeObject(), removed = Value::MakeArray();
            for (size_t p = 0; p < parts.size(); ++p)
            {
                const int owner = partOwners[p];
                const Uuid usual = p == 0 ? self.id : Uuid::Combine(ids[owner < 0 ? 0 : static_cast<size_t>(owner)], owner < 0 ? parts[p].id : parts[p].part);
                ids[p] = nodeOf[p] >= 0 ? nodes[static_cast<size_t>(nodeOf[p])].id : usual;
                if (ids[p] != usual) kept.Set(parts[p].id.ToString(), ids[p].ToString());
                if (nodeOf[p] < 0 && !asleep[p]) removed.Push(parts[p].id.ToString());
                translate[parts[p].id.ToString()] = ids[p].ToString();
            }

            Value waiting = self.waiting.empty() ? Value::MakeArray() : Json::Parse(self.waiting).value;
            const auto waitsForParent = [&](Uuid part)
            {
                for (size_t i = 0; i < waiting.Size(); ++i)
                    for (size_t k = 0; k < waiting.At(i)["changes"].Size(); ++k)
                        if (const Value& change = waiting.At(i)["changes"].At(k); change.Has("parent") && ReadId(change["part"]) == part) return true;
                return false;
            };

            // ---- what is different
            for (size_t p = 0; p < parts.size(); ++p)
            {
                if (nodeOf[p] < 0) continue;
                const size_t n = static_cast<size_t>(nodeOf[p]);
                done[n] = true;
                sequence[n] = next++;
                entryOf[n] = all.size();
                w.order.push_back(n);

                Value expected = parts[p].data, actual = nodes[n].data;
                Translate(expected, translate);
                TranslateLink(expected, self.id);
                if (anyEmpty) Translate(actual, translate);                    // (it can name a part that was not there to be translated)
                if (empty[p])                                                  // it was made with a place and nothing else: what it has now was given to it
                {
                    Value was = Value::MakeObject();
                    for (const char* own : { "position", "rotation" })
                        if (expected["transform"].Has(own)) was.Set(own, expected["transform"][own]);
                    if (parts[p].missing.empty()) { expected = Value::MakeObject(); expected.Set("transform", std::move(was)); }
                    if (!expected["transform"].Has("scale")) StripUsualScale(actual);
                }
                Value change = Value::MakeObject();
                if (p == 0)
                {
                    for (Value* side : { &expected, &actual })
                        for (const char* own : { "transform/position", "transform/rotation" }) Unset(*side, own);
                }
                else
                {
                    if (nodes[n].name != parts[p].name) change.Set("name", nodes[n].name);
                    if ((partParents[p] < 0 || nodes[n].parent != ids[static_cast<size_t>(partParents[p])]) && !(nodes[n].parent == ids[partOwners[p] < 0 ? 0 : static_cast<size_t>(partOwners[p])] && waitsForParent(parts[p].id)))
                        change.Set("parent", nodes[n].parent.ToString());
                }
                Value set = Value::MakeObject();
                std::vector<std::string> unset;
                Diff(expected, actual, "", set, unset);
                if (set.Size() > 0) change.Set("set", std::move(set));
                if (!unset.empty())
                {
                    Value list = Value::MakeArray();
                    for (const std::string& path : unset) list.Push(path);
                    change.Set("unset", std::move(list));
                }
                w.changes[n] = { parts[p].id, std::move(change) };
            }

            w.copy = true;
            w.entry = Value::MakeObject();
            w.entry.Set("id", self.id.ToString()).Set("name", self.name);
            if (!self.parent.IsNull()) w.entry.Set("parent", self.parent.ToString());
            Value transform = Value::MakeObject();
            for (const char* own : { "position", "rotation" })
                if (self.data["transform"].Has(own)) transform.Set(own, self.data["transform"][own]);
            w.entry.Set("transform", std::move(transform));
            Value prefab = Value::MakeObject();
            prefab.Set("file", self.file);
            if (kept.Size() > 0)    prefab.Set("ids", std::move(kept));
            if (removed.Size() > 0) prefab.Set("removed", std::move(removed));
            for (size_t i = 0; i < waiting.Size(); ++i) StripOf(*waiting.Element(i), self.id);
            if (waiting.Size() > 0) prefab.Set("waiting", std::move(waiting));
            w.entry.Set("prefab", std::move(prefab));
            all.push_back(std::move(w));
        }

        // ---- the order of children: reading back appends them in the order they are written, which differs where a copy's own children are
        // mixed with added ones, or were put in another order
        std::vector<std::vector<size_t>> children(nodes.size());
        for (size_t i = 0; i < nodes.size(); ++i)
            if (parents[i] >= 0) children[static_cast<size_t>(parents[i])].push_back(i);
        for (size_t i = 0; i < nodes.size(); ++i)
        {
            if (std::is_sorted(children[i].begin(), children[i].end(), [&](size_t a, size_t b) { return sequence[a] < sequence[b]; })) continue;
            std::vector<Uuid> order;
            for (const size_t child : children[i]) order.push_back(nodes[child].id);
            Written& w = all[entryOf[i]];
            if (w.copy) w.changes[i].second.Set("children", Ids(order));
            else        w.entry.Set("children", Ids(order));
        }

        std::vector<Value> out;
        for (Written& w : all)
        {
            Value changes = Value::MakeArray();
            for (const size_t n : w.order)
            {
                auto& [part, change] = w.changes[n];
                if (change.Size() == 0) continue;
                Value entry = Value::MakeObject();
                entry.Set("part", part.ToString());
                for (const std::string& key : change.Keys()) entry.Set(key, change[key]);
                changes.Push(std::move(entry));
            }
            if (changes.Size() > 0) w.entry.Find("prefab")->Set("changes", std::move(changes));
            out.push_back(std::move(w.entry));
        }
        return out;
    }

    Extracted Extract(PrefabNodes nodes, const PrefabContent* before, const ContentOf& contentOf)
    {
        Extracted result;
        if (nodes.empty()) return result;
        const std::vector<int> owners = Owners(nodes);
        const auto known = before ? IndexOf(before->nodes) : std::unordered_map<Uuid, int>();

        // ---- every entity's id in the file: a part that is already in it keeps its own
        std::unordered_set<Uuid> used;
        IdMap translate;
        for (size_t i = 0; i < nodes.size(); ++i)
        {
            Uuid id;
            if (i == 0) id = before && !before->nodes.empty() ? before->nodes[0].id : Uuid::Generate();
            else if (owners[i] > 0) id = Uuid::Combine(result.parts[static_cast<size_t>(owners[i])], nodes[i].part);
            else if (owners[i] == 0 && known.count(nodes[i].part)) id = nodes[i].part;
            while (id.IsNull() || !used.insert(id).second) id = Uuid::Generate();
            result.parts.push_back(id);
            translate[nodes[i].id.ToString()] = id.ToString();
        }

        // ---- the groups of linked copies: the ones the file has keep their name there; a link to something outside the prefab is none
        std::unordered_map<std::string, int> members;
        for (const PrefabNode& n : nodes) if (n.data.Has("link")) ++members[n.data["link"].AsString()];
        IdMap groups;
        if (before)
            for (const PrefabNode& n : before->nodes)
                if (Uuid group; Uuid::Parse(n.data["link"].AsString(), group)) groups[Uuid::Combine(nodes[0].id, group).ToString()] = group.ToString();

        for (size_t i = 0; i < nodes.size(); ++i)
        {
            PrefabNode& n = nodes[i];
            n.id = result.parts[i];
            const auto parent = translate.find(n.parent.ToString());
            n.parent = Uuid();
            if (i > 0 && parent != translate.end()) Uuid::Parse(parent->second, n.parent);
            Translate(n.data, translate);
            n.data.Erase("editor");                                            // locked and hidden are about this scene
            if (const Value* link = n.data.Find("link"))
            {
                if (members[link->AsString()] < 2) n.data.Erase("link");
                else if (const auto it = groups.find(link->AsString()); it != groups.end()) n.data.Set("link", it->second);
            }
            if (owners[i] <= 0) { n.part = Uuid(); n.up = 0; }                 // its own: no marks
        }
        nodes[0].file.clear();
        nodes[0].missing.clear();
        nodes[0].waiting.clear();
        if (before && !before->nodes.empty())
        {
            nodes[0].name = before->nodes[0].name;
            for (const char* own : { "position", "rotation" })
                Set(nodes[0].data, std::string("transform/") + own, before->nodes[0].data["transform"][own]);
        }
        else
        {
            Value zero = Value::MakeArray();
            zero.Push(0).Push(0).Push(0);
            Set(nodes[0].data, "transform/position", zero);
        }
        result.entities = Compact(nodes, contentOf);
        return result;
    }
}
