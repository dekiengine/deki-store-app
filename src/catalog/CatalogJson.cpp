#include "CatalogJson.h"

#include <cmath>
#include <cstdlib>

namespace DekiStore
{

namespace
{

// A catalog is five deep: the catalog, its apps, an app, its files, a file.
// One more is allowed; a device's stack is small.
constexpr int kMaxDepth = 6;

// True when `text` is valid UTF-8: no byte out of place, no character
// written longer than it needs, none past U+10FFFF and no surrogate.
bool IsValidUtf8(const std::string& text)
{
    const size_t size = text.size();
    size_t i = 0;
    while (i < size)
    {
        const uint8_t lead = static_cast<uint8_t>(text[i]);
        size_t extra = 0;
        uint32_t code = 0;
        uint32_t smallest = 0;
        if (lead < 0x80)
        {
            ++i;
            continue;
        }
        if (lead >= 0xc2 && lead <= 0xdf)
        {
            extra = 1;
            code = lead & 0x1f;
            smallest = 0x80;
        }
        else if (lead >= 0xe0 && lead <= 0xef)
        {
            extra = 2;
            code = lead & 0x0f;
            smallest = 0x800;
        }
        else if (lead >= 0xf0 && lead <= 0xf4)
        {
            extra = 3;
            code = lead & 0x07;
            smallest = 0x10000;
        }
        else
        {
            return false;
        }
        if (size - i <= extra)
        {
            return false;
        }
        for (size_t k = 1; k <= extra; ++k)
        {
            const uint8_t next = static_cast<uint8_t>(text[i + k]);
            if ((next & 0xc0) != 0x80)
            {
                return false;
            }
            code = (code << 6) | (next & 0x3f);
        }
        if (code < smallest || code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff))
        {
            return false;
        }
        i += extra + 1;
    }
    return true;
}

void AppendUtf8(std::string& out, uint32_t code)
{
    if (code < 0x80)
    {
        out += static_cast<char>(code);
    }
    else if (code < 0x800)
    {
        out += static_cast<char>(0xc0 | (code >> 6));
        out += static_cast<char>(0x80 | (code & 0x3f));
    }
    else if (code < 0x10000)
    {
        out += static_cast<char>(0xe0 | (code >> 12));
        out += static_cast<char>(0x80 | ((code >> 6) & 0x3f));
        out += static_cast<char>(0x80 | (code & 0x3f));
    }
    else
    {
        out += static_cast<char>(0xf0 | (code >> 18));
        out += static_cast<char>(0x80 | ((code >> 12) & 0x3f));
        out += static_cast<char>(0x80 | ((code >> 6) & 0x3f));
        out += static_cast<char>(0x80 | (code & 0x3f));
    }
}

// Reads one JSON text front to back. Every Read function leaves m_At just
// past what it read, and returns false at the first thing it refuses.
class Reader
{
public:
    explicit Reader(const std::string& text)
        : m_Text(text)
    {
    }

    bool ReadDocument(JsonValue& out)
    {
        SkipSpace();
        if (!ReadValue(out, 1))
        {
            return false;
        }
        SkipSpace();
        return m_At == m_Text.size();
    }

private:
    bool AtEnd() const { return m_At >= m_Text.size(); }
    char Peek() const { return AtEnd() ? '\0' : m_Text[m_At]; }

    void SkipSpace()
    {
        while (!AtEnd() &&
               (m_Text[m_At] == ' ' || m_Text[m_At] == '\t' || m_Text[m_At] == '\n' || m_Text[m_At] == '\r'))
        {
            ++m_At;
        }
    }

    bool Take(char expected)
    {
        if (AtEnd() || m_Text[m_At] != expected)
        {
            return false;
        }
        ++m_At;
        return true;
    }

    bool TakeWord(const char* word)
    {
        size_t length = 0;
        while (word[length] != '\0')
        {
            ++length;
        }
        if (m_Text.compare(m_At, length, word) != 0)
        {
            return false;
        }
        m_At += length;
        return true;
    }

    bool ReadValue(JsonValue& out, int depth)
    {
        if (depth > kMaxDepth)
        {
            return false;
        }
        switch (Peek())
        {
            case '{': return ReadObject(out, depth);
            case '[': return ReadArray(out, depth);
            case '"': out.type = JsonValue::Type::String; return ReadString(out.text);
            case 't':
                out.type = JsonValue::Type::Bool;
                out.boolean = true;
                return TakeWord("true");
            case 'f':
                out.type = JsonValue::Type::Bool;
                out.boolean = false;
                return TakeWord("false");
            case 'n': out.type = JsonValue::Type::Null; return TakeWord("null");
            default: return ReadNumber(out);
        }
    }

    bool ReadObject(JsonValue& out, int depth)
    {
        out.type = JsonValue::Type::Object;
        ++m_At;  // the '{'
        SkipSpace();
        if (Take('}'))
        {
            return true;
        }
        for (;;)
        {
            SkipSpace();
            std::string name;
            if (Peek() != '"' || !ReadString(name))
            {
                return false;
            }
            // Readers disagree about which of two members with one name
            // counts. A catalog that has two is refused.
            if (out.Find(name.c_str()) != nullptr)
            {
                return false;
            }
            SkipSpace();
            if (!Take(':'))
            {
                return false;
            }
            SkipSpace();
            out.members.emplace_back(std::move(name), JsonValue{});
            if (!ReadValue(out.members.back().second, depth + 1))
            {
                return false;
            }
            SkipSpace();
            if (Take('}'))
            {
                return true;
            }
            if (!Take(','))
            {
                return false;
            }
        }
    }

    bool ReadArray(JsonValue& out, int depth)
    {
        out.type = JsonValue::Type::Array;
        ++m_At;  // the '['
        SkipSpace();
        if (Take(']'))
        {
            return true;
        }
        for (;;)
        {
            SkipSpace();
            out.items.emplace_back();
            if (!ReadValue(out.items.back(), depth + 1))
            {
                return false;
            }
            SkipSpace();
            if (Take(']'))
            {
                return true;
            }
            if (!Take(','))
            {
                return false;
            }
        }
    }

    // Four hex digits, as after "\u".
    bool ReadHex4(uint32_t& out)
    {
        if (m_Text.size() - m_At < 4)
        {
            return false;
        }
        out = 0;
        for (int i = 0; i < 4; ++i)
        {
            const char c = m_Text[m_At++];
            uint32_t digit = 0;
            if (c >= '0' && c <= '9')
            {
                digit = static_cast<uint32_t>(c - '0');
            }
            else if (c >= 'a' && c <= 'f')
            {
                digit = static_cast<uint32_t>(c - 'a' + 10);
            }
            else if (c >= 'A' && c <= 'F')
            {
                digit = static_cast<uint32_t>(c - 'A' + 10);
            }
            else
            {
                return false;
            }
            out = (out << 4) | digit;
        }
        return true;
    }

    bool ReadString(std::string& out)
    {
        out.clear();
        ++m_At;  // the opening quote
        for (;;)
        {
            if (AtEnd())
            {
                return false;
            }
            const uint8_t c = static_cast<uint8_t>(m_Text[m_At++]);
            if (c == '"')
            {
                return true;
            }
            if (c < 0x20 || c == 0x7f)
            {
                return false;
            }
            if (c != '\\')
            {
                out += static_cast<char>(c);
                continue;
            }
            if (AtEnd())
            {
                return false;
            }
            const char escape = m_Text[m_At++];
            if (escape == '"' || escape == '\\' || escape == '/')
            {
                out += escape;
                continue;
            }
            // \b \f \n \r \t are JSON, and are control characters: refused.
            if (escape != 'u')
            {
                return false;
            }
            uint32_t code = 0;
            if (!ReadHex4(code))
            {
                return false;
            }
            if (code >= 0xd800 && code <= 0xdbff)
            {
                // The first half of a pair: the second must follow.
                uint32_t low = 0;
                if (!Take('\\') || !Take('u') || !ReadHex4(low) || low < 0xdc00 || low > 0xdfff)
                {
                    return false;
                }
                code = 0x10000 + ((code - 0xd800) << 10) + (low - 0xdc00);
            }
            else if (code >= 0xdc00 && code <= 0xdfff)
            {
                return false;
            }
            if (code < 0x20 || (code >= 0x7f && code <= 0x9f))
            {
                return false;
            }
            AppendUtf8(out, code);
        }
    }

    bool ReadNumber(JsonValue& out)
    {
        const size_t start = m_At;
        auto digits = [this]()
        {
            const size_t first = m_At;
            while (!AtEnd() && m_Text[m_At] >= '0' && m_Text[m_At] <= '9')
            {
                ++m_At;
            }
            return m_At - first;
        };

        Take('-');
        if (Peek() == '0')
        {
            ++m_At;
        }
        else if (digits() == 0)
        {
            return false;
        }
        if (Take('.') && digits() == 0)
        {
            return false;
        }
        if (Peek() == 'e' || Peek() == 'E')
        {
            ++m_At;
            if (Peek() == '+' || Peek() == '-')
            {
                ++m_At;
            }
            if (digits() == 0)
            {
                return false;
            }
        }
        // The slice is exactly a JSON number, so strtod reads all of it.
        const std::string slice = m_Text.substr(start, m_At - start);
        const double value = std::strtod(slice.c_str(), nullptr);
        if (!std::isfinite(value))
        {
            return false;
        }
        out.type = JsonValue::Type::Number;
        out.number = value;
        return true;
    }

    const std::string& m_Text;
    size_t m_At = 0;
};

}  // namespace

const JsonValue* JsonValue::Find(const char* key) const
{
    for (const auto& member : members)
    {
        if (member.first == key)
        {
            return &member.second;
        }
    }
    return nullptr;
}

bool ParseCatalogJson(const std::string& text, JsonValue& out)
{
    if (!IsValidUtf8(text))
    {
        return false;
    }
    Reader reader(text);
    return reader.ReadDocument(out);
}

}  // namespace DekiStore
