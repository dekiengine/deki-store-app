#include "Installed.h"

#include "../catalog/CatalogJson.h"
#include "StoreFiles.h"

#include <cstdio>

namespace Store
{

namespace
{
constexpr size_t kMaxListBytes = 1024 * 1024;

std::string Quoted(const std::string& text)
{
    std::string out = "\"";
    for (const char c : text)
    {
        if (c == '"' || c == '\\')
        {
            out += '\\';
            out += c;
        }
        else if (static_cast<unsigned char>(c) < 0x20)
        {
            char escaped[8];
            std::snprintf(escaped, sizeof(escaped), "\\u%04x", static_cast<unsigned char>(c));
            out += escaped;
        }
        else
        {
            out += c;
        }
    }
    return out + "\"";
}

std::string TextMember(const DekiStore::JsonValue& object, const char* name)
{
    const DekiStore::JsonValue* value = object.Find(name);
    return value && value->type == DekiStore::JsonValue::Type::String ? value->text : std::string();
}
}  // namespace

InstalledList::InstalledList(std::string path)
    : m_Path(std::move(path))
{
}

void InstalledList::Load()
{
    m_Apps.clear();
    std::string text;
    DekiStore::JsonValue root;
    if (!ReadFile(m_Path, kMaxListBytes, text) || !DekiStore::ParseCatalogJson(text, root) ||
        root.type != DekiStore::JsonValue::Type::Object)
    {
        return;
    }
    const DekiStore::JsonValue* apps = root.Find("apps");
    if (!apps || apps->type != DekiStore::JsonValue::Type::Array)
    {
        return;
    }
    for (const DekiStore::JsonValue& item : apps->items)
    {
        if (item.type != DekiStore::JsonValue::Type::Object)
        {
            continue;
        }
        InstalledApp app;
        app.id = TextMember(item, "id");
        app.name = TextMember(item, "name");
        app.version = TextMember(item, "version");
        app.target = TextMember(item, "target");
        app.place = TextMember(item, "place");
        const DekiStore::JsonValue* code = item.Find("versionCode");
        if (code && code->type == DekiStore::JsonValue::Type::Number && code->number >= 1 && code->number <= 2000000000)
        {
            app.versionCode = static_cast<int32_t>(code->number);
        }
        if (!app.id.empty() && !app.place.empty() && !Find(app.id))
        {
            m_Apps.push_back(app);
        }
    }
}

bool InstalledList::Save() const
{
    std::string text = "{\"apps\":[";
    for (size_t i = 0; i < m_Apps.size(); ++i)
    {
        const InstalledApp& app = m_Apps[i];
        text += (i ? ",\n" : "\n") + std::string("{\"id\":") + Quoted(app.id) + ",\"name\":" + Quoted(app.name) +
                ",\"versionCode\":" + std::to_string(app.versionCode) + ",\"version\":" + Quoted(app.version) +
                ",\"target\":" + Quoted(app.target) + ",\"place\":" + Quoted(app.place) + "}";
    }
    text += "\n]}\n";
    return WriteFileWhole(m_Path, text);
}

const InstalledApp* InstalledList::Find(const std::string& id) const
{
    for (const InstalledApp& app : m_Apps)
    {
        if (app.id == id)
        {
            return &app;
        }
    }
    return nullptr;
}

void InstalledList::Put(const InstalledApp& app)
{
    for (InstalledApp& existing : m_Apps)
    {
        if (existing.id == app.id)
        {
            existing = app;
            return;
        }
    }
    m_Apps.push_back(app);
}

void InstalledList::Remove(const std::string& id)
{
    for (size_t i = 0; i < m_Apps.size(); ++i)
    {
        if (m_Apps[i].id == id)
        {
            m_Apps.erase(m_Apps.begin() + static_cast<std::ptrdiff_t>(i));
            return;
        }
    }
}

}  // namespace Store
