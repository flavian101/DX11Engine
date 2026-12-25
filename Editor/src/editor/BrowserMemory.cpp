#include "dxpch.h"
#include "BrowserMemory.h"
#include "assets/FileOps.h"
#include "serialization/Json.h"
#include <algorithm>
#include <filesystem>

namespace DXEngine
{
    namespace
    {
        bool Same(const std::string& a, const std::string& b) { return a == b || (a.size() == b.size() && FileOps::Lower(a) == FileOps::Lower(b)); }
        auto Find(const std::vector<std::string>& list, const std::string& name) { return std::find_if(list.begin(), list.end(), [&](const std::string& n) { return Same(n, name); }); }

        bool IsName(const std::string& n) { return !FileOps::ToPath(n).empty(); }      // (not one in the letters of an old system: that is no path)

        Json::Value ToJson(const std::vector<std::string>& list) { Json::Value v = Json::Value::MakeArray(); for (const std::string& n : list) v.Push(n); return v; }
        std::vector<std::string> FromJson(const Json::Value& v, size_t most)
        {
            std::vector<std::string> list;
            for (size_t i = 0; v.IsArray() && i < v.Size(); ++i)
                if (const std::string& n = v.At(i).AsString(); IsName(n)) list.push_back(n);
            BrowserMemory::OnlyOnce(list);
            if (list.size() > most) list.resize(most);
            return list;
        }
        float Between(const Json::Value& v, float least, float most, float otherwise)
        {
            const float f = v.AsFloat(otherwise);
            return f >= least && f <= most ? f : otherwise;                  // (not a number: neither)
        }
    }

    void BrowserMemory::OnlyOnce(std::vector<std::string>& names)
    {
        std::unordered_set<std::string> seen;
        std::erase_if(names, [&](const std::string& n) { return !seen.insert(FileOps::Lower(n)).second; });
    }

    void BrowserMemory::NoteStars()
    {
        m_Stars.clear();
        for (const std::string& n : m_Favourites) m_Stars.insert(FileOps::Lower(n));
    }

    bool BrowserMemory::IsFavourite(const std::string& name) const { return !m_Stars.empty() && m_Stars.count(FileOps::Lower(name)) != 0; }

    void BrowserMemory::SetFavourites(const std::vector<std::string>& names, bool favourite)
    {
        const size_t before = m_Stars.size();
        if (favourite) { for (const std::string& n : names) if (!n.empty() && m_Stars.insert(FileOps::Lower(n)).second) m_Favourites.push_back(n); }
        else
        {
            for (const std::string& n : names) m_Stars.erase(FileOps::Lower(n));
            if (m_Stars.size() != before) std::erase_if(m_Favourites, [&](const std::string& n) { return m_Stars.count(FileOps::Lower(n)) == 0; });
        }
        if (m_Stars.size() != before) Noted();
    }

    void BrowserMemory::NoteUsed(const std::string& name)
    {
        if (name.empty() || (!m_Recent.empty() && Same(m_Recent.front(), name))) return;
        if (const auto it = Find(m_Recent, name); it != m_Recent.end()) m_Recent.erase(it);
        m_Recent.insert(m_Recent.begin(), name);
        if (m_Recent.size() > kMostRecent) m_Recent.resize(kMostRecent);
        m_UsedSince.insert(m_UsedSince.begin(), name);
        OnlyOnce(m_UsedSince);
        Noted();
    }

    void BrowserMemory::ForgetRecent()
    {
        if (m_Recent.empty()) return;
        m_Recent.clear();
        m_UsedSince.clear();
        m_Forgot = true;
        Noted();
    }

    std::string BrowserMemory::Text() const
    {
        Json::Value view = Json::Value::MakeObject();
        view.Set("source", m_View.source).Set("folder", m_View.folder).Set("kind", m_View.kind).Set("list", m_View.list).Set("tree", m_View.tree).Set("details", m_View.details)
            .Set("tile", m_View.tile).Set("treeWidth", m_View.treeWidth).Set("detailsWidth", m_View.detailsWidth);
        Json::Value all = Json::Value::MakeObject();
        all.Set("favourites", ToJson(m_Favourites)).Set("recent", ToJson(m_Recent)).Set("view", std::move(view));
        return all.Dump() + "\n";
    }

    bool BrowserMemory::Take(const std::string& text)
    {
        const Json::ParseResult read = Json::Parse(text);
        if (!read.ok || !read.value.IsObject()) return false;
        m_Favourites = FromJson(read.value["favourites"], size_t(-1));
        m_Recent = FromJson(read.value["recent"], kMostRecent);
        const Json::Value& v = read.value["view"];
        const View usual;
        m_View = usual;
        if (v["source"].IsString()) m_View.source = v["source"].AsString();
        if (const std::string& folder = v["folder"].AsString(); IsName(folder)) m_View.folder = folder;
        if (v["kind"].IsString()) m_View.kind = v["kind"].AsString();
        m_View.list = v["list"].AsBool(usual.list);
        m_View.tree = v["tree"].AsBool(usual.tree);
        m_View.details = v["details"].AsBool(usual.details);
        m_View.tile = Between(v["tile"], 72.0f, 220.0f, usual.tile);
        m_View.treeWidth = Between(v["treeWidth"], 120.0f, 600.0f, usual.treeWidth);
        m_View.detailsWidth = Between(v["detailsWidth"], 220.0f, 700.0f, usual.detailsWidth);
        ++m_Version;
        NoteStars();
        return true;
    }

    void BrowserMemory::Open(const std::string& file)
    {
        m_File = file;
        m_Changed = m_Forgot = m_ViewSet = false;
        m_OnDisk.clear();
        m_UsedSince.clear();
        std::error_code ec;
        m_Unread = !FileOps::Read(FileOps::ToPath(file), m_OnDisk) && std::filesystem::exists(FileOps::ToPath(file), ec);
        if (!m_OnDisk.empty() && !Take(m_OnDisk)) FileOps::Write(FileOps::ToPath(file + ".old"), m_OnDisk);
        m_StarsThen = m_Stars;
    }

    bool BrowserMemory::ReadLate()
    {
        if (!m_Unread) return false;
        std::error_code ec;
        std::string text;
        if (!FileOps::Read(FileOps::ToPath(m_File), text)) { m_Unread = std::filesystem::exists(FileOps::ToPath(m_File), ec); return false; }
        m_Unread = false;
        const View left = TakeIn(text);
        m_OnDisk = std::move(text);
        if (m_ViewSet || left == m_View) return false;
        m_View = left;
        return true;
    }

    BrowserMemory::View BrowserMemory::TakeIn(const std::string& text)
    {
        BrowserMemory theirs;
        if (!theirs.Take(text)) { FileOps::Write(FileOps::ToPath(m_File + ".old"), text, nullptr, 1); m_StarsThen.clear(); return m_View; }
        std::vector<std::string> favourites, recent = m_UsedSince;
        for (const std::string& n : theirs.m_Favourites) if (m_StarsThen.count(FileOps::Lower(n)) == 0 || IsFavourite(n)) favourites.push_back(n);       // (not those we took away)
        for (const std::string& n : m_Favourites) if (m_StarsThen.count(FileOps::Lower(n)) == 0) favourites.push_back(n);                               // ... and those we added
        if (!m_Forgot) recent.insert(recent.end(), theirs.m_Recent.begin(), theirs.m_Recent.end());
        OnlyOnce(favourites);
        OnlyOnce(recent);
        if (recent.size() > kMostRecent) recent.resize(kMostRecent);
        m_Favourites = std::move(favourites);
        m_Recent = std::move(recent);
        NoteStars();
        m_StarsThen = std::move(theirs.m_Stars);                             // (what the file says: ours are not in it before they are written)
        ++m_Version;
        return theirs.m_View;
    }

    void BrowserMemory::SaveIfChanged()
    {
        ReadLate();
        if (!m_Changed || m_File.empty() || m_Unread) return;
        const std::filesystem::path file = FileOps::ToPath(m_File);
        std::error_code ec;
        if (std::string there; std::filesystem::exists(file, ec))
        {
            if (!FileOps::Read(file, there)) return;                         // another program holds it
            if (there != m_OnDisk) TakeIn(there);
            m_OnDisk = std::move(there);
        }
        std::string text = Text();
        if (!FileOps::Write(file, text, nullptr, 1)) return;
        m_OnDisk = std::move(text);
        m_StarsThen = m_Stars;
        m_UsedSince.clear();
        m_Changed = m_Forgot = false;
    }
}
