#ifndef FEATHEROS_USER_EDITOR_LSP_JSON_H
#define FEATHEROS_USER_EDITOR_LSP_JSON_H

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace FeatherOS::Editor::Lsp
{

class Json
{
public:
    enum class Type
    {
        Null,
        Bool,
        Number,
        String,
        Array,
        Object,
    };

    Json() = default;
    Json(bool value);
    Json(int value);
    Json(int64_t value);
    Json(size_t value);
    Json(double value);
    Json(const char* value);
    Json(std::string value);

    static Json Array();
    static Json Object();

    Type GetType() const;
    bool IsNull() const;
    bool IsNumber() const;
    bool IsString() const;
    bool IsArray() const;
    bool IsObject() const;

    bool AsBool(bool fallback = false) const;
    double AsNumber(double fallback = 0) const;
    int64_t AsInt(int64_t fallback = 0) const;
    const std::string& AsString() const;
    const std::vector<Json>& Items() const;
    const std::vector<std::pair<std::string, Json>>& Members() const;

    // Null for a missing key or a value that is not an object.
    const Json* Find(std::string_view key) const;
    // Adds or replaces a member; the value becomes an object when it is null.
    Json& Set(std::string key, Json value);
    // Appends; the value becomes an array when it is null.
    Json& Push(Json value);

    std::string Dump() const;
    // False for anything but one complete JSON value with only blanks after it.
    static bool Parse(std::string_view text, Json* out);

private:
    Type m_type = Type::Null;
    bool m_bool = false;
    double m_number = 0;
    std::string m_string;
    std::vector<Json> m_items;
    std::vector<std::pair<std::string, Json>> m_members;
};

} // namespace FeatherOS::Editor::Lsp

#endif
