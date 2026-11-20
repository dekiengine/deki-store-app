#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace DekiStore
{

/// One value of a JSON text read by ParseCatalogJson.
struct JsonValue
{
    enum class Type : uint8_t
    {
        Null,
        Bool,
        Number,
        String,
        Array,
        Object,
    };

    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::string text;
    std::vector<JsonValue> items;                            // of an Array
    std::vector<std::pair<std::string, JsonValue>> members;  // of an Object, in the file's order

    /// The member named exactly `key`, or nullptr. Names differ by case.
    const JsonValue* Find(const char* key) const;
};

/// Reads JSON the one way every reader agrees on, and refuses the rest.
///
/// The catalog is read by this code on devices and by other JSON readers on
/// the store's site and tools. Where readers disagree about a text, what was
/// reviewed and signed is not what a device acts on. So this refuses what
/// they disagree about: a name used twice in one object, anything after the
/// value, text that is not valid UTF-8, a lone half of a surrogate pair, and
/// a number that is not finite. It also refuses control characters in
/// strings, written out or escaped, because no catalog field holds one, and
/// nesting deeper than a catalog needs.
///
/// Returns false, leaving `out` unspecified, when the text is refused.
bool ParseCatalogJson(const std::string& text, JsonValue& out);

}  // namespace DekiStore
